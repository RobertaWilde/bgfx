# 渲染目标池组件验收报告（UID 76671 / bgfx）

## 交付文件

- `examples/common/render_target_pool.h:216`：可直接包含的 C++17 组件接口、描述符、租约、结果码、诊断、配置和 RAII 守卫。
- `examples/common/render_target_pool.cpp:266`：固定容量槽位、精确描述符哈希链、租约代际/池 ID 校验、LRU 驱逐、帧隔离和互斥实现。
- `examples/common/render_target_pool_bgfx.h:34`：bgfx 后端适配，将池内不透明句柄映射为 `bgfx::FrameBufferHandle`，支持 1/2/4/8/16 MSAA 标志映射。
- `tests/render_target_pool/test_render_target_pool.cpp:785`：无第三方依赖的功能、四种内容隔离场景、对抗输入、硬上限和多线程压力测试。
- `tests/render_target_pool/benchmark_render_target_pool.cpp:385`：与带互斥的 `std::unordered_map` 键控池同口径对比，包含时钟采样和 x86 TSC 单项申请测量。
- `tests/render_target_pool/CMakeLists.txt:1`：CMake/CTest 入口。
- `tests/render_target_pool/bgfx_adapter_link_smoke.cpp:5`、`tests/render_target_pool/bgfx_adapter_runtime_smoke.cpp:5`：真实 bgfx 静态库链接和 Noop 运行冒烟。
- `scripts/verify-render-target-pool.sh:1`：一键严格编译、C++20、ASan/UBSan、TSan、基准、bgfx 头检查和 CTest。
- `scripts/verify-render-target-pool-bgfx.sh:1`：构建 bgfx/bimg/bx release 静态库并执行真实链接与 Noop 运行验证。
- `tests/render_target_pool/README.md:1`：管线接入方式、帧同步语义、诊断和复现命令。

## 根因与设计

后处理链串帧的直接原因通常不是“池会复用旧纹理”本身，而是生命周期边界错误：目标仍被某个 pass 或下一帧依赖时就被放回空闲列表；键只包含宽高而漏掉格式/标志/采样；尺寸变化时原地复用；伪造或重复释放破坏槽位状态；多线程申请缺少原子状态转换。

本组件用以下不变量消除这些路径：

1. `RenderTargetDesc` 精确包含宽高、格式、flags、samples、layers 和 depth/stencil 角色；任何一项变化都不会命中旧目标。
2. 每次成功申请返回带池 ID 和单调序列号的 `Lease`；槽位在 release 前始终为 `Leased`，不会再次发给其他申请者。
3. release 校验令牌、池 ID、槽位范围和最近释放令牌；伪造令牌返回 `InvalidLease`，重复副本返回 `DuplicateRelease`，均计数并可通过回调观测。
4. 默认 `Immediate` 策略适合 bgfx 有序命令提交；`RetireOnFrameAdvance` 策略将释放目标隔离到 `advanceFrame(completedFrame)`，供 fence/多队列后端使用。
5. 槽位数量在构造时固定为不超过 `kHardMaxTargets = 1024`；运行期只允许命中、新建空槽或驱逐空闲 LRU 槽。租约中/隔离中的目标不会被驱逐。
6. 所有状态转换和诊断复制都在同一把 `std::mutex` 下完成；哈希链插入和槽位分配不会并发重复。

## 需求对照

| 要求 | 验证结果 |
| --- | --- |
| 单 pass 内容不串 | `testSinglePass` 验证首次创建、第二次精确命中同一 native target；新 pass 写入新 tag 后读取为 `0x2222`，不是上一次 `0x1111`；池 shutdown 后后端 live target 为 0。 |
| 多 pass 复用不提前别名 | `testMultiPassChain` 运行 7 个 pass、240 帧；每帧维护依赖链 tag 预言机和 `ActiveTargetTracker`。16,800 次 pass 租约中未发现同一 native target 同时属于两个活动租约，最终链内容与递推 tag 一致。 |
| 跨帧复用不串 | `testCrossFrameReuseAndBarrier` 的 Immediate 模式连续 120 帧复用同一目标，命中数至少 119，每帧读写唯一 tag。Retire 模式下第 2 帧不会复用仍隔离的第 1 帧目标；`advanceFrame(1)` 后精确复用 frame-one，`advanceFrame(2)` 后复用 frame-two，`quarantineRetirements = 2`。 |
| 尺寸变化不串 | `testSizeChanges` 覆盖 `128x128 -> 256x128 -> 256x256 -> 64x64 -> 128x128`；不同尺寸/格式得到不同描述符和目标，回到原尺寸时命中保存的旧槽。另跑 2,000 个 8 变体尺寸循环，`backend.liveCount()` 始终不超过容量。 |
| 伪造池请求不崩溃且可观测 | 覆盖空 lease、越界 slot、随机 token、错误 token、跨池 token 高位、同 token 重复 release 和 shutdown 后 release。结果分别进入 `InvalidLease`/`DuplicateRelease`/`PoolShutdown`；诊断计数、`lastError` 和错误回调均有记录。 |
| 超尺寸申请拒绝 | 覆盖 0 宽/高、`UINT32_MAX`、`100000x100000`、samples=0/17、layers=0/5000；返回 `InvalidDescriptor` 或 `DimensionTooLarge`，且后端 `createCalls == 0`。 |
| 并发释放不崩溃 | 8 线程 × 1,200 次共同释放同一 lease，外加每线程伪造 lease 和诊断读取线程；恰好 1 次 `Ok`、7,999 次 `DuplicateRelease`，伪造请求全部计数；进程正常退出。 |
| 池内目标总数硬上限 | `testHardCapAndRejection` 使用容量 4：第 5 个不同 key 返回 `CapacityExceeded`；释放一个后新 key 触发 LRU 驱逐，替换后 `targetCount == 4`、后端 live 数仍为 4。`maxTargets=100000` 被钳制到 1024，`maxTargets=0` 使用默认 64。 |
| 多线程无数据竞争/不重复分配 | `testConcurrentAllocation` 为 16 线程 × 700 次 = 11,200 次成功申请/释放，别名检测为 0、失败为 0、release 失败为 0；`targetCount <= 16`，后端 live 数与池计数一致。ThreadSanitizer 完整测试通过，并额外重复运行 5 次 TSan 二进制无 `WARNING: ThreadSanitizer`。 |
| 申请开销 ≤ 现有实现 1.05 倍 | 基准以带互斥的精确 key `std::unordered_map` 缓存为现有实现。最终 O2 TSC 单项申请中位比值 `0.9171`；O3/`-DNDEBUG` TSC 中位比值 `0.9427`；脚本阈值为 1.05，基准退出码 0。容器内 `clock_gettime` 采样粒度为 20ns，时钟中位比值为 `1.0000`，TSC 测量提供更细粒度证据。 |
| 可被渲染管线直接调用 | bgfx 适配头通过 `-Wall -Wextra -Wshadow -Werror -fsyntax-only`；使用仓库生成的 `libbgfxRelease.a`、`libbimgRelease.a`、`libbxRelease.a` 成功链接 `bgfx_adapter_link_smoke`；Noop 运行冒烟输出 `acquires=5 hits=4 creates=1 releases=5` 和 `BGFX_ADAPTER_RUNTIME_SMOKE: PASS`。 |

## 复现结果

一键主验证：

```bash
cd /home/dev/feedback/uid76671
./scripts/verify-render-target-pool.sh
```

最终退出码为 0，关键日志：

- `artifacts/render-target-pool-verify.txt`：C++17 `-O2 -Werror` 全功能/压力/并发，`RESULT: PASS`。
- `artifacts/render-target-pool-cpp20.txt`：C++20 严格编译并运行 `--quick`，`RESULT: PASS`。
- `artifacts/render-target-pool-asan-ubsan.txt`：ASan/UBSan 完整压力，无报告，`RESULT: PASS`。
- `artifacts/render-target-pool-tsan.txt`：TSan 完整并发压力，无 race 报告，`RESULT: PASS`。
- `artifacts/render-target-pool-bench.txt`：最终 O2 基准，TSC median ratio `0.9171`，`RESULT: PASS`。
- `artifacts/render-target-pool-bench-release-o3.txt`：最终 O3 基准，TSC median ratio `0.9427`，`RESULT: PASS`。
- `artifacts/render-target-pool-ctest.txt`：CTest 2/2 通过。
- `artifacts/render-target-pool-bgfx-adapter-check.txt`：bgfx 适配头严格语法检查成功（无输出）。

真实 bgfx 集成：

```bash
./scripts/verify-render-target-pool-bgfx.sh
```

结果：

- `artifacts/render-target-pool-bgfx-link.txt`：真实 bgfx/bimg/bx 静态库链接成功（无错误输出）。
- `artifacts/render-target-pool-bgfx-runtime-build.txt`：Noop 运行冒烟编译/链接成功。
- `artifacts/render-target-pool-bgfx-runtime.txt`：
  `bgfx runtime smoke: acquires=5 hits=4 creates=1 releases=5`
  和 `BGFX_ADAPTER_RUNTIME_SMOKE: PASS`。

额外稳定性：最终功能二进制连续运行 20 次均 `RESULT: PASS`；最终 TSan 二进制连续运行 5 次均无 ThreadSanitizer 报告。

## 接入约束

- 池负责逻辑生命周期和复用安全；GPU 命令完成同步仍由渲染后端/ fence 负责。bgfx 的有序提交路径可使用默认 `Immediate`；多队列或显式 fence 应使用 `RetireOnFrameAdvance` 并在完成帧调用 `advanceFrame()`。
- 复用目标的新 producer 必须通过 `bgfx::setViewClear()` 清屏，或用全屏 pass 完全覆盖目标；池保证不会把仍有活动租约的目标发给他人，但不替代渲染 pass 自身的写入语义。
- `IRenderTargetBackend` 的实现必须是 `noexcept` 且拥有实际图形资源；池析构/`shutdown()` 会调用 `destroy()`，因此后端生命周期必须长于池。
- 本次未修改 bgfx 上游构建文件；组件通过独立 CMake/CTest 和直接 include 接入。真实 bgfx 链接/运行验证使用本机生成的 ignored `.build/` 静态库，不影响仓库源码补丁。
