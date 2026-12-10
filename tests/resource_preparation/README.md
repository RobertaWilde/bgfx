# 并行资源描述准备组件（UID 80370 / bgfx）

本目录配套 `examples/common/resource_preparation.h` 与
`examples/common/resource_preparation.cpp`，解决“64 个线程并行准备 10 万份渲染资源描述时，
两个线程写同一块描述导致画面偶发花块”的问题。

组件是纯 C++17 CPU 库，不依赖 GPU、显示器、网络或第三方库；测试和基准程序直接用
`g++`/CMake 构建。资源类型覆盖 `texture-2d`、`texture-3d`、`texture-cube`、
`vertex-buffer`、`index-buffer`、`shader-program`、`uniform-buffer` 和 `frame-buffer`。

## 根因与修复

事故模式是多个 worker 复用同一个可写 `ResourceDescriptor` 临时块：

```cpp
ResourceDescriptor sharedDescriptor; // 所有线程写同一块
parallelFor(handles, [&](uint32_t index) {
    populateDescriptor(sharedDescriptor, handles[index], asset);
    output[index] = sharedDescriptor; // 拷贝时其他线程仍在写
});
```

64 线程、10 万项规模下，字段级交错会产生跨资源的撕裂描述；线程数越少，调度窗口越难命中。
`tests/resource_preparation/race_repro.cpp` 复现了该模式，在
`--count=5000 --threads=64 --rounds=20` 下稳定检出约 9.8 万个不一致描述。

新实现使用以下不变量：

1. **一项一个描述槽**：`ResourceBatch` 在准备前分配固定的 10 万个 `ResourceDescriptor`；
   每个 index 只由一个 claim 到该分块的 worker 写入，worker 之间不写同一个描述。
2. **分块认领减少原子竞争**：worker 以 chunk（默认 16）为单位通过原子游标认领区间，
   而不是每项争用同一个任务队列。
3. **先解析租约，再并行填充**：协调线程先通过 `ResourceRegistry` 解析每个
   `ResourceHandle`，把 `shared_ptr<SourceAsset>` 租约放进对应 batch 槽位；
   并行阶段不再争用注册表锁，也不会持有裸指针。
4. **生命周期覆盖消费期**：成功返回的 `ResourceBatch` 持有全部源资源租约；
   即使调用方随后从 registry 释放句柄，已准备批次中的内容指针和校验和仍有效，
   直到 batch 被销毁。
5. **发布前逐项校验**：每个描述包含资源 ID、类型、世代、尺寸/格式/标志、内容长度、
   64 位内容哈希和 32 位字段校验和；`ResourceBatch::verify()` 会独立重算并逐项比较。
6. **协作取消与 join**：`CancellationSource` 使用原子标志；worker 在每个资源前检查。
   `prepare()` 返回前 `ParallelWorkerPool` 的所有线程都已退出当前任务；
   取消或失败时半成品 batch 不发布，析构时释放全部租约。
7. **错误带资源类别和下标**：`PrepareFailure` 包含 `status`、`kind`、`index`、
   `resourceId` 和原因字符串。资源在解析前释放返回 `ResourceReleased`，
   世代不匹配返回 `GenerationMismatch`，描述校验失败返回 `DescriptorMismatch`。
8. **固定线程池可长期复用**：`ResourcePreparationSystem` 默认创建 64 个持久 worker；
   两小时循环只复用池和批次对象，不反复创建线程，也不累积资源租约。

## 主要 API

```cpp
#include "resource_preparation.h"

rp::ResourcePreparationSystem system(64);
for (uint32_t i = 0; i < 100000; ++i) {
    rp::ResourceSpec spec = rp::makeDeterministicSpec(i, 128);
    rp::ResourceHandle handle = spec.handle;
    system.registry().add(std::make_shared<rp::SourceAsset>(std::move(spec)));
    handles.push_back(handle);
}

rp::CancellationSource cancellation;
rp::PrepareOptions options;
options.chunkSize = 16;
options.progress = [&](uint64_t completed, uint32_t total, uint32_t) {
    if (completed == 5000) {
        cancellation.cancel();
    }
};

rp::PrepareOutcome outcome =
    system.prepare(handles, cancellation.token(), options);

if (outcome.status == rp::PrepareStatus::Ok) {
    bool consistent = outcome.batch->verify(handles);
    // outcome.batch 可交给渲染线程；其租约保证源内容存活。
} else {
    const rp::PrepareFailure& failure = outcome.report.failures.front();
    // failure.kind 指出失败资源类别，failure.index 指出下标。
}
```

接入 bgfx 时，可在 `outcome.batch->verify(handles)` 成功后，按
`descriptor.kind` 分派到 `bgfx::createTexture2D`、`bgfx::createVertexBuffer`、
`bgfx::createIndexBuffer`、`bgfx::createShader`、`bgfx::createUniform` 或
`bgfx::createFrameBuffer`。描述中的 `content`/`contentSize` 是已持有租约的源字节，
创建 bgfx memory 时仍应按后端要求复制或交给 `bgfx::copy`；本组件不替代 GPU fence。

## 构建与验证

一键脚本（严格警告、C++17/C++20、ASan/UBSan、TSan、竞争复现、O2/O3 基准、CTest、浸泡冒烟）：

```bash
cd /home/dev/feedback/uid80370
./scripts/verify-resource-preparation.sh
```

只跑功能与 10 万/64 线程压力：

```bash
g++ -std=c++17 -O2 -Wall -Wextra -Wshadow -Werror \
  -Iexamples/common -Itests/resource_preparation \
  tests/resource_preparation/test_resource_preparation.cpp \
  examples/common/resource_preparation.cpp -lpthread \
  -o /tmp/resource_preparation_tests

/tmp/resource_preparation_tests            # 完整档
/tmp/resource_preparation_tests --quick    # 录屏/快速回归档
```

复现旧共享块竞争：

```bash
g++ -std=c++17 -O2 -Wall -Wextra -Wshadow -Werror \
  -Iexamples/common -Itests/resource_preparation \
  tests/resource_preparation/race_repro.cpp \
  examples/common/resource_preparation.cpp -lpthread \
  -o /tmp/resource_race_repro

/tmp/resource_race_repro --count=5000 --threads=64 --rounds=20
```

性能与帧 P99 闸门：

```bash
g++ -std=c++17 -O3 -DNDEBUG -Wall -Wextra -Wshadow -Werror \
  -Iexamples/common -Itests/resource_preparation \
  tests/resource_preparation/benchmark_resource_preparation.cpp \
  examples/common/resource_preparation.cpp -lpthread \
  -o /tmp/resource_preparation_bench_o3

/tmp/resource_preparation_bench_o3
```

CMake/CTest：

```bash
cmake -S tests/resource_preparation -B /tmp/resource-preparation-cmake -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/resource-preparation-cmake --parallel
ctest --test-dir /tmp/resource-preparation-cmake --output-on-failure
```

两小时连续回收/帧时间浸泡：

```bash
/tmp/resource_preparation_tests --soak-seconds=7200
# 或在 tests/resource_preparation 下：make soak
```

浸泡程序每个循环创建 1024 个资源、用 64 线程准备、在消费批次上采样帧时间，
然后释放全部 registry 句柄并销毁 batch；结束时断言 `live_resources=0`，
并输出首/末窗口 P99 与趋势比值。

## 量化口径

基准中的 `legacy-shared-block` 是题目事故模式的可复现基线：同样的 10 万资源、
64 个持久 worker、相同内容生成和 `populateDescriptor` 工作量，唯一本质差异是
所有线程写同一个 `ResourceDescriptor` 并拷贝到输出。`serial-direct` 是单线程
同口径参考，只用于扩展性观察，不作为题目“基线”阈值。

程序强制以下闸门，任何一项失败都会以非零退出码结束：

- 安全路径 10 万描述逐项校验不一致数为 0。
- 安全准备中位耗时 / 旧共享块基线中位耗时 `<= 1.15`（实测显著低于阈值）。
- 安全路径峰值 RSS / 旧基线峰值 RSS `<= 1.20`（fork 子进程中用 `getrusage` 采样）。
- 并发准备压力下，渲染线程消费 10 万描述的帧 P99 比值 `<= 1.20`。
- CTest 覆盖快速功能、快速基准、竞争复现和 2 秒浸泡。

环境为 AMD Ryzen 7 9700X（8 核 16 逻辑 CPU）、11 GiB 内存、Ubuntu 26.04、g++ 15.2。
验收机若同时运行其他高负载任务，绝对毫秒会变化；基准使用同进程/同负载口径的比值和
多轮统计，而不是写死绝对时间。仓库保存的日志位于
`artifacts/resource-preparation/`。

## 文件清单

- `examples/common/resource_preparation.h`：公共接口、描述符、租约、取消、报告和系统。
- `examples/common/resource_preparation.cpp`：注册表、哈希/校验、持久 worker 池、
  串行与并行准备、批次校验。
- `tests/resource_preparation/resource_test_support.h`：确定性资源、百分位、帧消费和
  可复用 `ParallelRunner`。
- `tests/resource_preparation/test_resource_preparation.cpp`：12.9 万+ 检查的功能/并发/
  取消/释放/越界/回收/帧 P99/浸泡测试。
- `tests/resource_preparation/race_repro.cpp`：旧共享描述块花块复现。
- `tests/resource_preparation/benchmark_resource_preparation.cpp`：严格性能、内存和
  帧 P99 闸门。
- `tests/resource_preparation/CMakeLists.txt` 与 `Makefile`：构建/CTest 入口。
- `scripts/verify-resource-preparation.sh`：一键完整验收。
- `artifacts/resource-preparation/verification-report.zh-CN.md`：本次实测报告。
