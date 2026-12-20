# GPU Driven 01 · 视锥剔除与 ExecuteIndirect

一个独立可执行目标 `GPUDriven01`，依赖仓库里的 DirectX12Lib、ThirdParty 和公共 Shader。使用一条 Direct Command List、一套树的 Mesh 和材质、一个 Batch。树干、三层树冠和脚下的色块共 48 个三角形，场景无需下载模型。背景和 ImGui 有独立的 Draw。

![固定相机下的三棵树](Result/gpu.png)

## 编译与启动

使用 Windows x64、支持 DX12 Feature Level 12_0 的显卡、VS 2022 Build Tools（MSVC v143、Windows SDK、CMake 工具）。Debug 沿用框架的 D3D12 Debug Layer 和 GPU-Based Validation，需要 Windows「图形工具」。如要用预设，CMake 至少为 3.21。保留仓库目录结构和第三方依赖。

在仓库根目录打开 PowerShell。默认构建在 `build/vs2022`，与旧版解决方案分开。

```powershell
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.CMake.Project -property installationPath
$cm = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
& $cm --preset vs2022
& $cm --build --preset debug --target GPUDriven01 Tutorial03 Tutorial08
& $cm --build --preset release --target GPUDriven01
$bin = (Resolve-Path .\build\vs2022\bin).Path
& "$bin\Debug\GPUDriven01.exe"
& "$bin\Release\GPUDriven01.exe" --test
```

本机另有不随项目分发的 `CMakeUserPresets.json`。将上述预设依次换成 `nvme`、`nvme-debug`、`nvme-release`，并将 `$bin` 设为 `D:\DX12Build\gpu-driven-v143\bin` 即可复用 SSD 上的构建。

新示例启动时切换到配置时的 `GPUDriven` 源目录，同时找到 `../Resources` 和 `01-FrustumCulling/Shaders`。搬动源目录后需重新配置和编译。单独拷走 exe 缺少公共 Shader 和 DLL。旧 Tutorial 要指定工作目录，例如：

```powershell
Push-Location .\GPUDriven
& "$bin\Debug\Tutorial03.exe"
& "$bin\Debug\Tutorial08.exe"
Pop-Location
```

## VS Code

1. 打开整个 DirectX12Tutorial 文件夹，安装 Microsoft C/C++ 和 CMake Tools。若扩展没有自动找到 CMake，把上面 `$cm` 的值填入用户设置 `cmake.cmakePath`。
2. 在命令面板选择 `CMake: Select Configure Preset` → `vs2022`（本机也可选 `nvme`），执行 `CMake: Configure`。用 `CMake: Select Build Preset` 选对应的 Debug 或 Release。
3. 在 CMake 项目状态里分别选择构建目标和启动目标，如 `GPUDriven01`、`Tutorial03` 或 `Tutorial08`，再执行 `CMake: Build`。F5 使用 `DX12 | CMake launch target` 和 cppvsdbg，工作目录已设为 `GPUDriven`。
4. 用 Debug，在 `GPUCulling::PrepareInstances`、`DrawScene` 或 `ReadStats` 按 F9 下断点，F10 单步，查看 `cull.CandidateCount`、`args` 和已完成帧的 `result->InstanceCount`。GPU 模式下 CPU 的 `args.InstanceCount` 始终是重置值。C++ 断点不能直接查看 GPU 线程。

## 操作与复现

- Scene 切换 Eight trees、All visible、None visible 和 Forest。前三个机位分别预期集合 {1,4,6}、0～7 和空集。Forest 默认 65,536 棵，Trees 支持 1～1,000,000 棵，也可点 16K、64K、256K、1M。树按方环向外扩展，增加数量时原来的树保持不动。
- Forest 的 View distance 调节透视投影的远平面，默认 256，范围 32～2048 个世界单位。雾随视距缩放。Ctrl + 单击滑块可输入精确数值。点 Article (16K / 85) 恢复文章的 16,384 棵、视距 85 和初始机位，并开启剔除，本机通过 598 棵。
- 用 WASD 平移、QE 升降、鼠标右键旋转，Shift 加速。Reset camera 回到初始机位并解冻，保留树量和视距。Freeze Culling Camera 锁定剔除平面，Show frustum 绘制十二条边。
- Overview 单独切到俯视，保持两个复选框的状态。未冻结时取景覆盖整片森林，剔除跟随相机。已冻结时取景对准锁定的视锥。Freeze + overview 一键锁定、画线并俯视。俯视时观察相机自动设置远平面，仍可自由移动。
- Mode 中两个 CPU 模式共用 CpuCull，GPU 模式按 64 线程一组 Dispatch。关闭 Frustum culling 仍写满列表。Visible 统计包围球通过数量，可能含实际没产生像素的树。面板标出结果对应帧号，Tree draws 只计树的命令，零实例仍有一条。
- 命令行默认 GPU、Eight trees。可组合 `--direct` 或 `--indirect`、`--all` / `--none` / `--forest`、`--unculled`、`--overview-only`（单独俯视）或 `--overview`（冻结并俯视）。`--clean` 隐藏面板并关闭统计读回，保留指定的视锥线。Esc 退出。
- 单独运行 `--test`，60 帧后检查退出码和 `checked=60 PASS`。覆盖 CPU 间接、GPU 全开、部分、全空、全可见、65 / 16,384 / 65,536 / 1,000,000 棵、视距两端、单独俯视和冻结机位。比较整条命令、计数重置、ID 集合以及测试专用 TraceVS 写出的逐槽 ID 和位置。CPU 直接模式另用 PIX 对图。统计、验证与 PIX 均不用于性能测试。

```powershell
& "$bin\Release\GPUDriven01.exe" --forest --trees=1000000 --distance=256
& "$bin\Release\GPUDriven01.exe" --forest --trees=16384 --distance=85 --overview
```

1M 表示 100 万棵。启动时为森林的实例表和可见 ID 表分别预留 48 MB 和 4 MB（按十进制计算），CPU 还保留一份实例表。每棵树最多追加一次，按 64 个线程一组，满容量要调度 15,625 组。候选数无需是 2 的幂，最后一组中超出候选数的线程会直接返回。即使只显示少量树，当前实现也会检查全部候选。独立俯视或关闭剔除时，100 万棵树会提交 4,800 万个三角形。

比较剔除成本时先固定 Forest 初始机位和视距 256，再从 64K 切到 1M。本机两档都通过 5,033 棵，便于观察 CPU Prepare 和 GPU Prepare 如何随候选数量变化。要增加绘制负载，可以固定树量并拉远视距。

![视距 256，锁定剔除并俯视](Result/frustum-panel.png)

## 实时帧率和分项计时

右上角 Frame timing 显示最近最多 240 帧的 FPS、平均帧间隔、帧间隔曲线、峰值和 P95。P95 表示 95% 的帧间隔不超过这个数。切换模式、场景、数量、视距、俯视、剔除开关、冻结、视锥显示或 VSync 后，统计从新设置开始累计。移动相机时保留历史，便于看波动。默认开启 VSync，可以在面板取消勾选或用 `--no-vsync` 启动。

![视距滑块与计时面板，PIX 抓帧仅演示界面](Result/distance-panel.png)

- FPS 用总帧数除以累计时间，帧间隔取两次 BeginFrame 的时间差，包含 Present、消息处理及可能的等待。关闭 VSync 仅把 Present 的同步间隔设为 0。这里测的是应用循环吞吐量，显示器实际显示的帧数可能更少。
- CPU Prepare 用单调时钟测 PrepareInstances 及其屏障提交。CPU 模式包括遍历、收集、写上传内存、录制拷贝，GPU 模式包括重置参数和录制 Dispatch。它不含后续 Draw 录制、队列提交和 Present。
- GPU Scene 从准备开始到树木 Draw 结束，包括准备、清深度、背景和树。GPU Prepare 包括上传拷贝、相关屏障和 GPU 模式下的 Dispatch。Tree draw 单独圈定树的绘制。各项为 Direct 队列时间戳区间，不能理解成单个 Shader 的纯执行时间。CPU 与 GPU 可以重叠，不要把两列相加预测 FPS。
- FrameProfiler 用 16 个槽位接收异步时间戳，按队列频率换算成毫秒，检查 Fence 后再读取。普通模式遇到忙槽会跳过，分项只平均已完成的样本。面板、统计读回和 PIX 都可能影响帧率。沿用 `--clean` 可以完全关闭面板和计时查询，`--test` 只做正确性验证。

## 可重复的性能对照

在仓库根目录运行，沿用前面的 `$bin`。用 Release，关闭 PIX 和其他图形调试器，保持窗口可见。两次运行之间不要改电源模式或移动窗口。Python 汇总脚本只用标准库。

```powershell
& "$bin\Release\GPUDriven01.exe" --benchmark |
    Where-Object { $_ -notlike '***Adapter:*' } |
    Set-Content -Encoding ascii "$bin\timings-run.csv"
if ($LASTEXITCODE -ne 0) { throw "Benchmark failed" }
python GPUDriven/01-FrustumCulling/summarize.py "$bin\timings-run.csv"
```

`--benchmark` 沿用 Forest 初始机位和视距 85，忽略交互模式的树量与视距参数，关闭 VSync、面板绘制和可见数读回，保留时间戳。每次自动跑四轮，每轮分别用 16,384 和 65,536 棵树轮换四条路径的起始顺序。每组预热 90 帧，取 240 个完整帧间隔，多跑一帧确定最后的时间边界。所有结果在结束后写到标准输出，丢样或提前退出返回非零。多次测量可以将不同 CSV 依次传给脚本。

### 本机历史结果（视距 85，扩容和地面着色调整前）

Windows 10，i7-8850H，Quadro P1000，驱动 573.22，1280×720，Release。两次独立运行共八轮，每行 1,920 帧。图上白点为各轮 FPS，横条用全部样本的总时间计算。计时面板截图来自单独的 PIX 抓帧。

![应用帧率与八轮波动](Result/timings.svg)

| 候选数 | 路径 | FPS | 帧均 ms | P95 ms | CPU 准备 ms | GPU 准备 ms | GPU 树木 ms | GPU 场景 ms |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 16,384 | CPU 直接 | 687.5 | 1.455 | 2.953 | 0.270 | 0.001 | 0.190 | 0.363 |
| 16,384 | CPU 间接 | 672.8 | 1.486 | 2.878 | 0.255 | 0.001 | 0.193 | 0.366 |
| 16,384 | GPU 剔除 | 662.7 | 1.509 | 3.108 | 0.048 | 0.019 | 0.203 | 0.393 |
| 16,384 | GPU 关闭剔除 | 590.4 | 1.694 | 3.175 | 0.050 | 0.025 | 1.052 | 1.249 |
| 65,536 | CPU 直接 | 595.9 | 1.678 | 2.958 | 0.990 | 0.001 | 0.189 | 0.362 |
| 65,536 | CPU 间接 | 559.7 | 1.787 | 3.308 | 1.023 | 0.001 | 0.193 | 0.366 |
| 65,536 | GPU 剔除 | 669.8 | 1.493 | 3.023 | 0.047 | 0.047 | 0.203 | 0.421 |
| 65,536 | GPU 关闭剔除 | 239.2 | 4.180 | 4.936 | 0.048 | 0.074 | 3.902 | 4.147 |

同一机位的正确性测试表明，两种规模都留下 598 棵树。增加候选数时主要增加了视锥之外的树，所以这是单 Batch、低可见比例、CPU 逐实例遍历的对照。GPU 关闭剔除时仍执行 Dispatch 并原子追加全部 ID，适合观察少画几何的价值。评估把剔除从 CPU 移到 GPU 时，应与开启剔除的 CPU 两条路径比较。

16,384 棵时 CPU 准备缩短了，但两次运行的平均 FPS 排名有变化。65,536 棵时 GPU 路径相对 CPU 直接绘制平均 FPS 高约 12.4%，GPU 场景时间增加了约 0.059 ms，P95 帧间隔也稍长。不能从这两个点推出规模阈值或其他场景的收益。详见[逐轮汇总](Result/timings.csv)。

## 读代码与抓帧

- `Scene.cpp` 生成两份静态实例表，坐标系左手、Y 向上。行向量乘 View × Projection，HLSL 显式 row_major。平面来自矩阵列 w±x、w±y、z、w−z，法线向内并归一化。树脚为原点，球心高 2，半径 2.21，均乘正的统一缩放。球覆盖半径 0.94、高 0.01 的树底色块。
- `GPUCulling.cpp` 中 PrepareInstances 负责上传或 Dispatch，DrawScene 先画全屏背景再画树。`Shaders/CullingCS.hlsl` 向 Raw UAV 的字节偏移 4 原子加一。`Instancing.hlsl` 用绘制序号查两个 Structured Buffer。单队列按顺序执行，转换屏障在真正使用前提交。每帧 Finish(false)，上传页按 Fence 回收。普通面板有三个读回槽，全部忙时跳过采样。测试才为保证逐帧核对等待槽位，并复制清零后的参数和绘制后的输出。关停前排空队列。
- 在 PIX 中以 `--clean` 启动并抓一帧。看 CopyBufferRegion 后的 IndirectArgs，再看 Dispatch 后的两个 UAV。只读取前 InstanceCount 个 ID，按集合判断。展开 ExecuteIndirect，查子 Draw 的 IA Vertices。再用 `--none --clean` 抓一帧比较。测试版额外插桩，事件号与正常版不同。

本机 Windows 10、Quadro P1000、SDK 10.0.26100.0、PIX 2104.20，1280×720，Debug / Release 各 60 帧通过。Debug 实时日志未见 D3D12 错误或警告。[扩容后的测试输出](Result/forest-verified.stdout) 中，第 28 帧在视距 256 时通过 5,033 棵，第 30 帧独立俯视通过全部 1,000,000 棵，第 58 帧视距 2048 时通过 187,332 棵。另用 `--forest --trees=1000000 --distance=256 --clean` 抓取的 [PIX 事件](Result/million-default.csv) 显示 CS Invocations 为 1,000,000，树木 IA Vertices 为 724,752（5,033 × 144）。加 `--direct` 对照时，两张图的 RGB 差异为 0 像素。

文章原始记录中，关闭面板和计时的 [八棵树](Result/gpu.csv) 的树木 IA Vertices 为 432，[空机位](Result/none.csv) 为 0，[森林](Result/forest.csv) 为 86,112（16,384 棵、视距 85）。见 [原测试输出](Result/verified.stdout) 和 [逐像素比较](Result/report.txt)。不同驱动或相机下不要依赖原子追加的顺序。

Tutorial08 原来用计算队列自己的 Fence 等待图形队列的值，现改成跨队列 Wait。Tutorial03 和 Tutorial08 仍保留原有同步等待。旧代码和 DirectXTex 的转换等编译警告未整体清理。
