# hlslshot

[English](README.md)

给它模型、图片、你自己写的 HLSL 着色器，再加一份描述场景的文本，它就用显卡画出一张 PNG、一串连续帧，或一张序列帧大图。
不开窗口，不开编辑器，不需要游戏引擎。

![带柔和阴影的风车小景](docs/diorama.png)

| `examples/balloon` | `examples/explosion` |
|---|---|
| ![转台上的热气球](docs/balloon.gif) | ![油桶爆炸](docs/explosion.gif) |

上面的图全部出自本仓库：模型由 `examples/generate/generate.cpp` 用代码搭出来，贴图和火球序列帧由 `examples` 里的着色器现画，
画面由工具自己渲染。只有把连续帧打包成两张动图这一步用了别的工具，做法见下面“视频和动图”。

适合：用脚本预览着色器或特效、出转台图和序列帧、在自动构建里检查着色器还能不能编译、画面有没有变。

## 需要什么

- 64 位 Windows 和支持 Direct3D 11 的显卡。在 Windows 11 加 NVIDIA GeForce RTX 5070 Ti 上跑过，也用 Windows 自带的
  软件渲染（`--software`）跑过。Windows 10、AMD 和 Intel 显卡没试过。
- 编译需要 Visual Studio 2022，或 [Build Tools for Visual Studio](https://visualstudio.microsoft.com/downloads/)，
  勾选“使用 C++ 的桌面开发”。Build Tools 需要 Visual Studio 许可，社区版对个人和开源项目免费。不再下载、安装别的东西。

## 快速开始

```
.\build.cmd
.\run_examples.cmd
```

图在 `out` 文件夹里。只画一个场景：

```
.\build\hlslshot.exe examples\diorama\scene.txt -o out\diorama.png
```

| 参数 | 作用 |
|---|---|
| `-o 文件` | 输出文件。有多帧时写成 `名字_0000.png`、`名字_0001.png`…… |
| `--frame N` | 只画第 N 帧（从 0 数） |
| `--sheet 列数` | 把所有帧拼成一张大图，从左到右、从上到下 |
| `--software` | 不用显卡，用 Windows 自带的软件渲染 |

全部写成功返回 0，出错返回 1 并说明原因；场景文件里的错大多会给出行号。**参数名、采样器名写错只给警告，返回值仍是 0**，
放进自动流程时，还要看输出里有没有 `warning:` 开头的行。

### 视频和动图

工具只写 PNG。要视频就把连续帧交给 [FFmpeg](https://ffmpeg.org) 之类的工具：

```
ffmpeg -framerate 24 -i out\balloon\frame_%04d.png -pix_fmt yuv420p balloon.mp4
```

本页两张动图是用 FFmpeg 8.1 把 `run_examples.cmd` 出的连续帧打包成的，爆炸那张的第一帧和最后一帧多停了一会儿：

```
ffmpeg -framerate 24 -i out\balloon\frame_%04d.png -vf "scale=540:-1:flags=lanczos,split[a][b];[a]palettegen=stats_mode=single[p];[b][p]paletteuse=new=1:dither=sierra2_4a" balloon.gif
ffmpeg -framerate 24 -i out\explosion\frame_%04d.png -vf "tpad=start_mode=clone:start_duration=0.5:stop_mode=clone:stop_duration=0.4,scale=640:-1:flags=lanczos,split[a][b];[a]palettegen=stats_mode=single[p];[b][p]paletteuse=new=1:dither=sierra2_4a" explosion.gif
```

## 场景文件

一行一条命令，后面跟 `名字=值`。`#` 开头是注释，带空格的路径加英文引号，路径相对场景文件。右手坐标系，y 朝上；
三角形从正面看是逆时针。按书写顺序画，半透明的放后面，由远到近。最小的完整例子见英文说明的 “A first scene”。

**值可以动。** `1,0,0->0,1,0` 表示在整段时间里从前一个值变到后一个，可以写多个（`a->b->c`），间隔平均。
背景色、镜头的 `eye`、`target`、`fov`、灯光、`set`，以及 `draw` 行的 `position`、`rotation`、`scale` 和着色器参数都能这样写。

| 命令 | 选项（默认值） |
|---|---|
| `image` | `width`（1280）`height`（720）`supersample` 每边放大倍数 1 到 4（2）`background`（0,0,0）或 `transparent` 透明；透明时不做泛光 |
| `clip` | `frames` 帧数（1）`fps`（24）`loop`（0）；`loop=1` 时最后一帧能接回第一帧 |
| `camera` | `eye` 位置（0,1,5）`target` 看向哪里（0,0,0） `fov` 竖向视角（35）`near`（0.1）`far`（100） |
| `light` | `from` 光从哪个方向来（3,5,4）`color`（3,3,3） |
| `shadow` | 打开阴影：`size` 像素（2048）`extent` 覆盖范围的宽度（10）`center`（0,0,0） |
| `post` | `exposure` 曝光（1）`bloom` 泛光（0）`threshold` 泛光起点（1）`saturation` 饱和（1）`vignette` 暗角（0）`tonemap` = `aces` 或 `none`（aces） |
| `include 目录` | `#include` 还去哪里找。只找着色器所在目录和这里写的目录 |
| `set` | 给所有 `draw` 的着色器参数赋值 |
| `texture 名字` | `file`、`srgb`（1）。PNG、JPEG、BMP 等 Windows 能解的格式，按每通道 8 位读 |
| `sampler 名字` | 着色器里同名采样器的设置：`filter` = `anisotropic`、`linear`、`point`（anisotropic）；`wrap` = `repeat`、`clamp`（repeat） |
| `mesh 名字` | `file` 是 OBJ；或者用 `file`、`indices`、`layout` 读原始数据 |
| `shader 名字` | `file` `vs`（VSMain）`ps`（PSMain）`blend` = `opaque`、`alpha`、`premultiplied`、`additive`（opaque）；`cull` = `back`、`front`、`none`（back）；`depth` = `write`、`test`、`off`（不透明是 write，其余是 test）；`define=A,B:2` |
| `draw` | `shader` `mesh` `position` `rotation`（度）`scale` 一个或三个数 `billboard`（0）`count`（1）`shadow` 是否投影（不透明且写深度的默认投影）`during=开始,结束`（秒）；其余名字都当作着色器参数 |

- 自带网格：`quad`、`plane`、`cube`、`sphere`，大小都是 1。
- OBJ 提供 `POSITION`、`NORMAL`、`TEXCOORD0`、`TANGENT`、`COLOR`，忽略材质和分组。
- 原始数据是 32 位浮点加 32 位索引，格式自己写：`layout=POSITION:3,NORMAL:3,TEXCOORD0:2`。
- 着色器参数按名字对应，`draw` 行优先，其次 `set`，最后是着色器里的默认值。**哪儿都没给值会报错并说出名字，不会悄悄当成 0。** 能赋值的是单个数、向量和 `float4` 数组。
- 贴图写成 `Albedo=@名字`，`@white` 一直可用。
- 工具自动填的参数（`World`、`ViewProjection`、`Time`、`ShadowMap`、`SceneDepth` 等）见英文说明里的表。

## 做不到的

- 只支持 Windows。着色器模型 5.0，只有顶点和像素着色器，资源只支持常量缓冲、`Texture2D` 和采样器。
- 不排序；半透明的默认不投影，要投影写 `shadow=1`；镂空贴图投出的是整块网格的影子。
- 一盏平行光、一张阴影图。只输出 8 位 PNG，没有 HDR 输出。
- 不读 glTF、FBX，没有骨骼和动画文件。
- 文件被截断时，能发现的是：PNG 少了结尾、OBJ 的面不足三个角、原始数据的大小对不上。其他图片格式，以及正好断在整行、
  整三角形处的 OBJ 和索引文件，可能不报错，画出来缺一块。
- 同一台机器每次结果相同；换显卡或驱动，像素可能有细微差别。

## 同类

- [glslViewer](https://github.com/patriciogonzalezvivo/glslViewer)：成熟，无窗口、能读模型、有阴影、能出连续帧，用 GLSL。
  不是非要 HLSL 的话，先看它。
- [moderngl](https://github.com/moderngl/moderngl)（Python、GLSL）和 [compushady](https://github.com/rdeioris/compushady)（Python、Rust、浏览器，收 HLSL、WGSL、GLSL）：
  是库，适合用代码写场景。要用 Python 和 GLSL，moderngl 更成熟。
- [Amber](https://github.com/google/amber)：用脚本在 Vulkan 上测着色器，也吃 HLSL，主要用来测着色器和驱动。

## 来历和许可

MIT，见 [LICENSE](LICENSE)。代码由 Claude（Anthropic）按仓库所有者的要求编写，没有和网上的代码全面比对过。色调曲线是
Stephen Hill 的 ACES 拟合，取自 BakingLab（MIT），见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
