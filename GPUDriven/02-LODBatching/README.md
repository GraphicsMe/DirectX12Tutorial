# GPU Driven 02 · GPU 选择 LOD 和分组绘制

同一片森林，树的场景编号保持不变。每帧由 GPU 做视锥剔除、按屏幕大小选模型、生成三组可见 ID 和间接参数。一次 `ExecuteIndirect` 执行三条树木绘制命令，天空和调试界面另外绘制。示例独立于 [GPUDriven01](../01-FrustumCulling/README.md)，两者共用 DirectX12Lib。

## 先看中间的 4 号树

默认启动后勾选 **Color by LOD**。屏幕从左到右是 1、4、6 号树，绿色、橙色和蓝色分别表示 LOD 0、1、2。三棵可见树缩放均为 1。左侧 1 号、右侧 6 号、中间 4 号的世界 Z 坐标分别为 8、11、16 米。点 **Camera B** 将相机沿世界 Z 轴后移 0.25 米，再切换 **Fixed / Compact**，看底部的分组和起点。ID 顺序由并行追加决定。

![A 机位，固定分段](Result/camera-a.png)

![B 机位，紧凑分组](Result/camera-b.png)

| 机位 | 各组 ID（0 / 1 / 2） | 固定起点 | 紧凑起点 | 树木输入索引数 |
| --- | --- | --- | --- | ---: |
| A | [1,6] / [4] / [] | 0,8,16 | 0,2,3 | 363 |
| B | [1] / [6] / [4] | 0,8,16 | 0,1,2 | 267 |

B 机位的 LOD 2 只有一个实例。它的组内序号是 0，固定布局从列表下标 16 取数，紧凑布局从下标 2 取数，两者都查到 `Instances[4]`。切布局时模型和位置应保持一致。

## 编译与启动

需要 Windows x64、DX12 Feature Level 12_0、VS 2022 C++ 工具、Windows SDK 和 CMake 3.21 或更高版本。Debug 沿用框架的调试层和 GPU 验证，需要 Windows 图形工具。从仓库根目录打开 PowerShell，保留项目的第三方依赖。

```powershell
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.CMake.Project -property installationPath
$cm = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
& $cm --preset vs2022
& $cm --build --preset debug --target GPUDriven02
& $cm --build --preset release --target GPUDriven02
$bin = (Resolve-Path .\build\vs2022\bin).Path
& "$bin\Release\GPUDriven02.exe" --colors
```

VS Code 中选根目录和 CMake 目标 `GPUDriven02`。程序会切换到编译时指定的 GPUDriven 目录，运行时加载公共资源和 HLSL。移动源码后重新配置编译，单独复制 exe 不够。

| 示例参数 | 用途 |
| --- | --- |
| `--camera-b --compact --colors` | B 机位、紧凑布局、按 LOD 着色 |
| `--article` | 16,384 棵，85 米，延续上一例的截图机位 |
| `--million --colors --overview` | 100 万棵，256 米，冻结剔除和 LOD 相机后俯视 |
| `--forest --trees=65536 --distance=256` | 自定 1～1,000,000 棵和 32～2048 米视距 |
| `--lod0`、`--lod1`、`--lod2` | 强制一个模型，仍做视锥测试 |
| `--all`、`--none`、`--unculled` | 8 棵全可见、8 棵全不可见、关闭视锥测试 |
| `--overview-only` | 直接从俯视相机重新做剔除和 LOD 选择 |
| `--clean`、`--no-vsync` | 隐藏面板并停用树木读回、关闭垂直同步 |

点 **More controls** 或 **Forest** 打开完整面板，可调投影直径阈值、切换强制档位、冻结相机、俯视和查看计时。WASD 平移，QE 升降，右键旋转，Shift 加速，Esc 退出。面板异步读取已完成帧的三条命令，8 棵树时还读回 ID，统计可能滞后。绘制本身不依赖读回。

![冻结原相机后俯视按 LOD 着色的森林](Result/overview.png)

## 跟读代码

1. [Scene.cpp](Scene.cpp) 的 `BuildTrees` 把三档几何合到同一套顶点和索引缓冲区。每档有 144、75、48 个索引，起点为 0、144、219。用全局顶点索引，三组共享材质、PSO 和资源绑定。
2. [CullingCS.hlsl](Shaders/CullingCS.hlsl) 的 `SelectLOD` 先检查包围球，再用 `半径 × 视口高度 / (球心前向深度 × tan(垂直视角 / 2))` 估算屏幕直径。碰到近面时优先 LOD 0。A/B 机位阈值为演示所用的 344 / 238 px，森林为 96 / 40 px。达到高阈值选 0，达到中阈值选 1，其余选 2。每棵树只入一组，没有渐变或滞回。
3. [LODBatching.cpp](LODBatching.cpp) 的 `PrepareInstances` 每帧重置命令模板。Fixed 给每组预留 N 项。Compact 用 Count 保留每个候选的组号和原子加返回的组内序号，剔除项写无效标记。Prefix 用一个线程对三个计数求独占前缀和，[Scatter.hlsl](Shaders/Scatter.hlsl) 据此回填。Count 和 Prefix 之间有 UAV 屏障，后续按读取用途切换资源状态。
4. `BuildPipelines` 创建的签名先写两个根常量，再执行 `DRAW_INDEXED`。每条 28 字节，`InstanceCount` 的三个字节地址为 12、40、68。`DrawScene` 固定执行三条命令，空组的实例数为 0。[Instancing.hlsl](Shaders/Instancing.hlsl) 用 `BatchOffset + SV_InstanceID` 查 ID，再读取实例数据。

百万容量下，固定布局需要 12 MB 的 ID 表，紧凑布局需要 4 MB 的 ID 表和 4 MB 的临时表。为支持实时切换，示例常驻 12 MB 的共享 ID 表和 4 MB 的临时表，切换布局不会释放显存。以上用十进制 MB，未计实例表、测试和其他资源。

## 自动测试和 PIX

```powershell
& "$bin\Debug\GPUDriven02.exe" --test
& "$bin\Release\GPUDriven02.exe" --test
```

成功时退出码为 0，末行 `checked=38 PASS`。[Validation.cpp](Validation.cpp) 在测试模式逐帧等待 fence，独立计算 CPU 参考结果，按集合核对 GPU 输出。检查重置和最终命令、每个有效槽的场景 ID、模型、LOD 和位置。测试专用 TraceVS 使用帧号识别旧记录。覆盖 A/B 切换、空组、所有实例进入同一组、65 个候选、百万场景、冻结相机、阈值相等和同深度不同半径。[本机 Release 日志](Result/verified.txt)

PIX 2104.20 的 `--command-line` 可将多个开关合并成逗号分隔的一个参数，例如 `--command-line=--camera-b,--compact,--colors,--clean`。对照 [A 机位事件](Result/afixed.csv) 和 [B 机位事件](Result/bcompact.csv)，展开一次 ExecuteIndirect。A 的三条 Draw 输入索引数为 288 / 75 / 0，B 为 144 / 75 / 48。森林另有 [强制 LOD 0](Result/forest-lod0.csv)、[固定布局](Result/forest-fixed.csv) 和 [紧凑布局](Result/forest-compact.csv)。事件表看 IA Vertices，VS Invocations 是另一项计数。

## 复现计时

```powershell
& "$bin\Release\GPUDriven02.exe" --benchmark | Set-Content -Encoding utf8 .\samples02.csv
python .\GPUDriven\02-LODBatching\summarize.py .\samples02.csv
```

固定 1280 × 720，关闭垂直同步、UI、调试着色和树木读回。两个场景各跑三种模式，轮换顺序共六轮。每组预热 90 帧，测 240 个完整帧间隔，再用一帧收尾。汇总检查 8,640 个样本的轮次与编号。三种模式都启用 GPU 视锥剔除并执行三条命令，`lod0` 强制最高细节，`fixed` 和 `compact` 自动选档。

本机 i7-8850H、Quadro P1000 的[六轮汇总](Result/timings.csv)如下。时间单位均为 ms。

| 候选数 / 视距 | 模式 | GPU 准备 | GPU 画树 | 平均帧间隔 |
| --- | --- | ---: | ---: | ---: |
| 16,384 / 85 | lod0 | 0.0193 | 0.1995 | 1.5239 |
| 16,384 / 85 | fixed | 0.0193 | 0.1724 | 1.5414 |
| 16,384 / 85 | compact | 0.0244 | 0.1722 | 1.5609 |
| 1,000,000 / 256 | lod0 | 0.5833 | 0.7141 | 1.8717 |
| 1,000,000 / 256 | fixed | 0.5736 | 0.3778 | 1.7722 |
| 1,000,000 / 256 | compact | 0.7336 | 0.3759 | 1.7778 |

百万场景通过视锥测试的 5,033 棵树分为 132、609、4,292 棵，树木输入索引从 724,752 减少到 270,699。自动选档改变了模型轮廓。相同自动档位下，固定与紧凑布局在 A、B 和百万场景三个机位的清洁截图 RGB 差异均为 0 像素。紧凑布局多两次 Dispatch，还需再遍历候选临时表。本次百万场景两种布局的平均帧间隔接近，逐轮有波动，不能据此判断稳定的帧率排名。GPU 准备和画树都是 GPU 时间戳区间，整帧间隔还包含其他工作和等待。
