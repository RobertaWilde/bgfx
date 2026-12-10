# 并行资源描述准备验收报告（UID 80370 / bgfx）

## 结论

新增独立 C++17 组件 `examples/common/resource_preparation.h` 与
`examples/common/resource_preparation.cpp`，配套功能测试、竞争复现、严格基准、
CMake/CTest 和一键脚本。完整执行

```bash
./scripts/verify-resource-preparation.sh
```

最后输出 `VERIFY_RESOURCE_PREPARATION_OK`；C++17 `-Werror` 全量测试、C++20
快速兼容、ASan/UBSan、TSan、旧竞争复现、O2/O3 基准和 CTest 均通过。

## 需求对照

| 需求 | 实现与证据 | 结果 |
| --- | --- | --- |
| 64 线程、单次 10 万份描述不花块，内容与描述逐项一致 | `test100000ResourcesAt64Threads` 使用恰好 64 个持久 worker，跑 3 轮并分别使用 chunk=1/16/64；每轮状态 `Ok`、`report.succeeded=100000`、`batch.verify(handles)` 通过，并重新获取资源逐项调用 `verifyDescriptor`。最终全量测试 `checks=129783 failures=0`，日志 `test-full-o2.txt` 中 `mismatches=0`，中位准备耗时约 `7.26 ms`。基准安全路径 `mismatch=0`。 | 通过 |
| 复现旧问题并证明新路径消除竞争 | `race_repro.cpp` 保留“所有线程写同一 `ResourceDescriptor` 再拷贝”的事故模式；正式脚本参数下 20 轮、每轮 5000 项，`corrupted_total=97764`，输出 `DETECTED_TORN_DESCRIPTORS`。基准中的持久 64 线程旧基线在 21 个计时轮累计检出 `805703` 个不一致描述；新路径为 0。 | 通过 |
| 准备阶段内存峰值不超过基线 1.2 倍 | 基准在 fork 子进程中用 `getrusage(RUSAGE_SELF).ru_maxrss` 采样。O2：安全 `43052 KB` / 旧基线 `41364 KB`，比值 `1.04081`；O3：`43044 / 41224`，比值 `1.04415`；闸门 `limit=1.20 pass=1`。额外租约向量仅保存 10 万个 `shared_ptr`，源内容不复制。 | 通过 |
| 整体耗时不超过基线 1.15 倍 | 以同规模、同 64 持久线程、同内容生成和字段填充工作量的旧共享块路径为基线。O2 中位耗时比 `0.145721`，O3 为 `0.154834`；程序硬闸门 `<=1.15` 通过。相对单线程直接准备的参考比值 O2 `0.394286`、O3 `0.429999`。 | 通过 |
| 帧时间 P99 不超过基线 1.2 倍 | 帧压测在 64 线程持续准备负载下，由渲染线程消费 10 万描述并采样 501 帧。O2 安全 P99 `2.53919 ms`、旧基线 `4.44292 ms`，比值 `0.571513`；O3 比值 `0.664851`；闸门 `<=1.20 pass=1`。 | 通过 |
| 准备中途取消不崩溃、不越界，且可指出资源类别 | `testCancellationMidPreparation` 在完成 5000 项时触发原子取消；10 万规模实际在约 5013 项后返回 `Cancelled`，`batch=nullptr`，随后同一 64 线程池恢复处理 32 项成功；另测取消前取消。所有索引来自固定 batch/handle 大小，公共 `at()` 对越界抛 `std::out_of_range`，测试覆盖 `count+1`。 | 通过 |
| 资源提前释放不崩溃、不越界，失败定位到类别 | `testReleasedResourcesIdentifyKind` 对全部 8 类资源分别释放目标下标 37，断言 `ResourceReleased`、`firstFailure.index=37`、`kind` 与资源类别一致、`resourceId` 正确；世代不匹配返回 `GenerationMismatch`。`testConcurrentEarlyRelease` 用 64 worker 准备同时由另一线程随机释放，5 轮均只返回 `Ok/ResourceReleased/GenerationMismatch`，失败下标和类别合法。ASan/UBSan 与 TSan 完整运行无报告。 | 通过 |
| 连续运行两小时不因未回收资源导致帧时间爬升 | `testRepeatedRecycleAndFrameConsumption` 跑 500 轮、每轮 256 资源，每轮释放全部 registry 句柄并销毁 batch，断言 `liveCount=0`。120 秒加速同路径浸泡完成 `93313` 个准备/回收循环、`1493008` 帧消费，结束 `live_resources=0`，首/末窗口 P99 比值 `0.158326`（末窗口更低）。CTest 的 3 秒浸泡完成 2563 循环、41008 帧，`live_resources=0`。精确两小时命令为 `/tmp/resource_preparation_tests --soak-seconds=7200` 或 `make soak`。 | 代码与加速证据通过；未在本次作业中挂钟等待 7200 秒 |

## 关键实现不变量

- 每个资源 index 拥有独立 `ResourceDescriptor` 槽和独立 `shared_ptr<SourceAsset>` 租约；worker 通过原子分块游标认领区间，不写同一描述块。
- 协调阶段先完成句柄解析和租约绑定；并行阶段只写本项描述，避免 64 线程争抢注册表锁。
- `ResourceBatch` 成功发布后持有全部源资源；调用方提前释放 registry 句柄不会释放仍被批次引用的内容。
- 描述包含 `resourceId`、`kind`、`generation`、尺寸/格式/标志、`contentSize`、`contentHash`、`fieldChecksum` 和版本号；测试会变异字段、哈希和校验和，确认校验闸门能失败。
- 取消使用 `std::atomic<bool>` 和协作检查；`prepare()` 等待整个 worker 代际完成后返回，系统析构再 join 持久线程。
- 错误聚合后按下标排序，`PrepareFailure.kind` 直接给出失败资源类别。
- 线程池和批次路径可长期复用；每轮失败/取消的半成品 batch 随 `shared_ptr` 释放，租约和注册表计数可回到 0。

## 实测日志索引

- `artifacts/resource-preparation/test-full-o2.txt`：C++17 O2 完整功能与 10 万/64 线程压力，`RESULT: PASS`。
- `artifacts/resource-preparation/test-cpp20-quick.txt`：C++20 严格编译并运行快速档，`RESULT: PASS`。
- `artifacts/resource-preparation/test-asan-ubsan.txt`：ASan/UBSan 完整档，无 sanitizer 报告，`RESULT: PASS`。
- `artifacts/resource-preparation/test-tsan.txt`：TSan 完整并发档，无 data race 报告，`RESULT: PASS`。
- `artifacts/resource-preparation/race-repro-o2.txt`：旧共享块模式稳定复现 97764 个撕裂描述。
- `artifacts/resource-preparation/bench-o2.txt`：O2 严格基准，所有阈值闸门 `pass=1`，`RESULT: PASS`。
- `artifacts/resource-preparation/bench-release-o3.txt`：O3/NDEBUG 严格基准，所有阈值闸门 `pass=1`，`RESULT: PASS`。
- `artifacts/resource-preparation/cmake-configure.txt`、`cmake-build.txt`、`ctest.txt`：CMake 配置/构建和 4/4 CTest 通过。
- `artifacts/resource-preparation/soak-smoke.txt`：一键脚本中的 3 秒浸泡冒烟。
- `artifacts/resource-preparation/soak-120s.txt`：额外 120 秒加速浸泡，93313 循环、1493008 帧、`live_resources=0`。

## 复现入口

```bash
cd /home/dev/feedback/uid80370
./scripts/verify-resource-preparation.sh

# 精确两小时浸泡
g++ -std=c++17 -O2 -Wall -Wextra -Wshadow -Werror \
  -Iexamples/common -Itests/resource_preparation \
  tests/resource_preparation/test_resource_preparation.cpp \
  examples/common/resource_preparation.cpp -lpthread \
  -o /tmp/resource_preparation_tests
/tmp/resource_preparation_tests --soak-seconds=7200
```

## 边界说明

本组件验证的是资源描述准备、内容一致性、并发生命周期和帧消费调度；它不直接创建 GPU 资源，
也不替代 bgfx 后端的 fence/命令提交同步。成功批次可按 `ResourceKind` 分派到对应的
bgfx 创建 API；描述中的内容指针由 batch 租约保活，跨 GPU 上传时仍需按 bgfx memory 规则复制。
