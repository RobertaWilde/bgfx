# 背景变换组件验收报告（UID 74599 / bgfx）

## 交付文件

- `examples/common/background_transform.h`：渲染管线可直接包含的公开 C++ 组件接口、输入/输出/诊断结构、标志位和容量常量。
- `examples/common/background_transform.cpp`：无逐帧堆分配的 O(1) 变换、输入清洗、double 归一化、float/bx 兼容矩阵、固定容量直映缓存、投影参数记忆和互斥保护快照。
- `tests/background_transform/test_background_transform.cpp`：无第三方依赖的功能、容错、缓存上限、相机切换、一小时帧数和多线程读取测试。
- `tests/background_transform/benchmark_background_transform.cpp`：同口径矩阵/天空路径对比与帧预算测量。
- `tests/background_transform/CMakeLists.txt`：独立 CMake/CTest 入口。
- `scripts/verify-background-transform.sh`：一键复现严格编译、完整压力、ASan/UBSan、TSan、基准和 `example-36-sky` 集成构建。
- `examples/common/camera.h`、`examples/common/camera.cpp`：新增 `cameraGetOrientationQuaternion()`，返回与 `cameraGetViewMtx()` 旋转部分同 bx 约定的四元数。
- `examples/36-sky/sky.cpp`：天空 pass 改用独立 view id `1`，每帧调用组件并将 `output.matrix/output.projection` 直接交给 `bgfx::setViewTransform()`；地形仍使用 view `0` 的完整相机变换。
- `tests/background_transform/README.md`：接入说明和测试命令。

## 需求对照

| 要求 | 实现与验证结果 |
| --- | --- |
| 静止背景稳定 | 相同输入连续 1000 帧，主矩阵和投影按字节保持一致；首次未命中后缓存命中计数 ≥999。 |
| 慢速旋转稳定 | 216,000 帧（60 FPS 下一小时）使用 `step=0.000833333 rad/frame`，对应约 `0.05 rad/s`。组件矩阵与独立参考最大误差 `1.788e-07`；前后半程误差相同，无随帧数增长。归一化方向后的相邻帧角增量最大偏差 `1.044e-04 rad`，主要来自测试输入四元数的 float 量化。 |
| 快速旋转稳定 | 3600 帧、`0.25 rad/frame`（约 `15 rad/s`）序列全部有限且与参考一致；最大矩阵误差 `1.788e-07`，帧间角增量误差 `3.955e-07`。 |
| NaN 四元数不崩溃且可观测 | 覆盖全 NaN、Inf、全零四元数；组件返回有限矩阵/投影，置 `FlagInvalidQuaternion/FlagFallbackLastValid/FlagDegraded`，增加 `invalidQuaternions/fallbackFrames`，保留最后有效姿态并写入 `lastWarning`。 |
| 极端缩放不崩溃且可观测 | 覆盖 `FLT_MAX`、`-FLT_MAX`、`1e-30`、`0`、NaN、±Inf。缩放分量清洗到 `[1e-6, 1e6]` 并保留符号；无效值回退单位缩放，诊断计数和标志可查询。组合缩放矩阵经静态 `setScaleMatrix()` + `multiplyMatrix()` 验证全部有限。 |
| 零视场角不崩溃且可观测 | `FOV=0`、负值、NaN、Inf 均回退 60° 默认值并置错误标志；正的极端 FOV/aspect/near/far 也有安全钳制。所有输出投影矩阵无 NaN/Inf。 |
| 运行中切换相机 | 2000 次在相机 ID `100/200` 间切换，输出 `cameraId` 和矩阵始终匹配目标姿态，`cameraSwitches=2000`；另验证切换到 NaN 相机后再切回有效相机。新增 128 个水平角 × 5 个俯仰角的四元数与 `mtxLookAt` 旋转矩阵一致性测试，容差 `3e-6`。 |
| 内部缓存有上限 | 默认容量 32，硬上限 256；构造 `0` 取默认值，超大请求钳制到 256。容量 8 的组件连续接收 100,000 个不同 key 后 `cacheSize <= 8`，无动态容器增长。另有固定一条投影参数记忆，不形成无界缓存。 |
| 单帧开销 | 热路径只做固定 16 元素矩阵/投影运算和 O(1) 缓存查询，无逐帧堆分配。C++20/O2 独立基准完整组件中位 `46.706 ns/call`；C++20/O3、`-msse4.2 -fno-rtti -fno-exceptions`（与 bgfx Release 标志接近）三次中位约 `43.0–43.4 ns/call`。按 60 FPS 计算，单次调用约 `0.000043–0.000047 ms`，占 `16.667 ms` 帧预算约 `0.00026–0.00028%`。 |
| 一小时旋转 + 多线程读取无竞争 | 完整 216,000 帧旋转期间启动 8 个读取线程持续调用 `read()` 和 `getDiagnostics()`；普通构建 `readerFailures=0`。ThreadSanitizer 同样跑完整 216,000 帧 + 8 读取线程，退出码 0，日志无 `WARNING: ThreadSanitizer` 或 `data race`。 |
| 不累积偏移 | 组件不保存角速度/积分四元数；每帧从当前绝对输入重建姿态。长序列后半程最大误差不大于前半程；序列结束后输入单位四元数，主矩阵恢复为精确单位矩阵。 |
| 可被渲染管线直接调用 | 输出数组保持 bx/bgfx 的 16 float 布局和 `bx::mtxFromQuaternion` 公式；已在 `examples/36-sky/sky.cpp` 接入 `bgfx::setViewTransform(1, output.matrix, output.projection)`。生成的 gmake/C++20 Release 工程完整链接 `example-36-sky` 成功；从 `examples/runtime` 短时启动 6–8 秒无错误输出。 |

## 复现命令

```bash
cd /home/dev/feedback/uid74599
./scripts/verify-background-transform.sh
```

脚本退出码为 0，关键日志：

- `artifacts/background-transform-verify.txt`：严格 C++20 `-Werror` 完整功能/一小时帧/并发/测量，`BackgroundTransform: RESULT: PASS`。
- `artifacts/background-transform-asan-ubsan.txt`：完整 216k 帧 + 8 读取线程，ASan/UBSan 无报告，`RESULT: PASS`。
- `artifacts/background-transform-tsan.txt`：完整 216k 帧 + 8 读取线程，ThreadSanitizer 无竞争，`RESULT: PASS`。
- `artifacts/background-transform-bench.txt`：O2 基准，组件中位 `46.706 ns/call`，`RESULT: MEASURED PASS`。
- `artifacts/background-transform-bench-release-o3.txt`：接近 bgfx Release 标志的 O3 三次测量，组件中位约 `43 ns/call`。
- `artifacts/background-transform-example-build.txt`：`example-36-sky` C++20 Release 增量构建和链接成功。

也可单独运行 CMake/CTest：

```bash
cmake -S tests/background_transform -B /tmp/bt-cmake-final -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/bt-cmake-final -j
ctest --test-dir /tmp/bt-cmake-final --output-on-failure
```

结果：`100% tests passed`。

## 设计说明

“呼吸/抖动”的根因是背景姿态若依赖逐帧积分、平滑或未规范化四元数，慢速旋转时会把浮点误差和缓存状态差异累积到画面。本组件改为每帧从相机当前绝对姿态重建纯旋转背景视图：

1. 输入先做 finite/范数/范围清洗；非法姿态回退到最近有效姿态，避免 NaN 进入矩阵和 shader。
2. 四元数归一化使用 double 计算范数，矩阵元素使用与 bx 一致的 float 公式输出，兼顾精度和现有管线约定。
3. 输出矩阵平移列为零，去除相机位置对无限远天空方向的无关影响；FOV/aspect/近远平面同时生成有限安全投影。
4. 固定容量直映缓存按规范化后的输入位模式索引，容量由构造参数钳制；互斥锁保护缓存、最近输出快照和诊断计数。
5. 相机 ID 变化只记录切换事件并立即使用新姿态，不携带旧相机的积分偏移。

微基准中与“无状态裸矩阵参考”的比值会包含本组件为满足容错、缓存和并发所增加的固定检查/快照成本；这些成本是 O(1) 且绝对值为几十纳秒。渲染帧级预算和真实 bgfx Release 构建验证表明其开销可忽略，并且没有每帧分配或随运行时间增长的状态。
