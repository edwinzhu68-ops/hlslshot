# hlslshot

[中文说明](README.zh-CN.md)

Give it meshes, images, your own HLSL shaders and one text file that describes the scene. It renders on the graphics card
and writes a PNG, a numbered sequence of PNGs, or a sprite sheet. No window, no editor, no game engine.

![A windmill landscape with soft shadows](docs/diorama.png)

| `examples/balloon` | `examples/explosion` |
|---|---|
| ![A hot-air balloon on a turntable](docs/balloon.gif) | ![An oil drum explodes](docs/explosion.gif) |

Every picture above comes from this repository: the meshes are built by `examples/generate/generate.cpp`, the textures and
the fireball sheet are painted by shaders in `examples`, and the images are rendered by the tool itself. Only the packing of the
frames into two GIFs was done with another program, [see below](#videos-and-gifs).

It is useful for previewing a shader or an effect from a script, for turntables and sprite sheets, and for checking in an
automated build that a shader still compiles and still looks right.

## What you need

- 64-bit Windows with a Direct3D 11 graphics card. It has been run on Windows 11 with an NVIDIA GeForce RTX 5070 Ti, and
  with the CPU renderer that comes with Windows (`--software`). Windows 10 and AMD or Intel graphics cards have not been tried.
- To build: Visual Studio 2022 or the
  [Build Tools for Visual Studio](https://visualstudio.microsoft.com/downloads/) with the "Desktop development with C++" workload.
  The Build Tools require a Visual Studio license; the Community edition is free for individuals and open source projects.
  Nothing else is downloaded or installed.

## Quick start

```
.\build.cmd
.\run_examples.cmd
```

The pictures appear in the folder `out`. A single scene is rendered like this:

```
.\build\hlslshot.exe examples\diorama\scene.txt -o out\diorama.png
```

```
-o FILE         output file. A clip writes OUTPUT_0000.png, OUTPUT_0001.png, ...
--frame N       render only frame N (counted from 0) to OUTPUT.png
--sheet COLUMNS put all frames of the clip into one image, left to right, top to bottom
--software      use the CPU renderer that comes with Windows instead of the graphics card
```

The exit code is 0 when everything was written and 1 when something is wrong. The reason goes to the error stream, with the
line number for most mistakes in the scene file. **A misspelled parameter or sampler name is only a warning, and the exit code
stays 0**, so an automated build should also look for lines that start with `warning:`.

### Videos and GIFs

The tool writes PNG files only. Hand the frames to a program such as [FFmpeg](https://ffmpeg.org) for a video:

```
ffmpeg -framerate 24 -i out\balloon\frame_%04d.png -pix_fmt yuv420p balloon.mp4
```

The two GIFs on this page were packed with FFmpeg 8.1 from the frames of `run_examples.cmd`. The explosion holds its first and
last frame for a moment:

```
ffmpeg -framerate 24 -i out\balloon\frame_%04d.png -vf "scale=540:-1:flags=lanczos,split[a][b];[a]palettegen=stats_mode=single[p];[b][p]paletteuse=new=1:dither=sierra2_4a" balloon.gif
ffmpeg -framerate 24 -i out\explosion\frame_%04d.png -vf "tpad=start_mode=clone:start_duration=0.5:stop_mode=clone:stop_duration=0.4,scale=640:-1:flags=lanczos,split[a][b];[a]palettegen=stats_mode=single[p];[b][p]paletteuse=new=1:dither=sierra2_4a" explosion.gif
```

## A first scene

`hello.txt`:

```
image width=640 height=480
camera eye=2,1.5,3 target=0,0,0
clip frames=48 fps=24 loop=1

shader paint file=hello.hlsl
draw shader=paint mesh=cube rotation=0,0,0->0,360,0 Tint=1,0.3,0.1
```

`hello.hlsl`:

```hlsl
cbuffer Parameters
{
    float4x4 ViewProjection, World, NormalMatrix;   // filled in by the tool, by name
    float3 LightDirection;
    float3 Tint;                                    // comes from the draw line
    float Dark = 0.15;                              // a default; Dark=0.3 on the draw line would replace it
};

void VSMain(float3 position : POSITION, float3 normal : NORMAL,
            out float4 clip : SV_Position, out float3 worldNormal : NORMAL)
{
    clip = mul(ViewProjection, mul(World, float4(position, 1)));
    worldNormal = mul((float3x3)NormalMatrix, normal);
}

float4 PSMain(float4 clip : SV_Position, float3 worldNormal : NORMAL) : SV_Target
{
    return float4(Tint * max(dot(normalize(worldNormal), LightDirection), Dark), 1);
}
```

`hlslshot hello.txt -o hello.png` writes `hello_0000.png` to `hello_0047.png`.

## The scene file

One command per line, followed by `name=value` options. `#` starts a comment, quotes protect blanks. Paths are relative to
the scene file. The coordinate system is right-handed with y up; triangles are counter-clockwise when seen from the front.
Draws happen in the order they are written, so put transparent things last, back to front.

**Values can move.** `1,0,0->0,1,0` goes from the first value to the second over the clip, and more keys
(`a->b->c`) are spaced evenly. This works for the background color, for `eye`, `target` and `fov` of the camera, for the light,
for everything in `set`, and on a `draw` line for `position`, `rotation`, `scale` and all shader parameters.

| Command | Options (default) |
|---|---|
| `image` | `width` (1280) `height` (720) `supersample` 1 to 4 (2) `background` (0,0,0) or `transparent` |
| `clip` | `frames` (1) `fps` (24) `loop` (0). With `loop=1` the last frame leads back into the first |
| `camera` | `eye` (0,1,5) `target` (0,0,0) `fov` vertical, in degrees (35) `near` (0.1) `far` (100) |
| `light` | `from`: the direction the light comes from (3,5,4). `color` (3,3,3) |
| `shadow` | turns on the shadow map: `size` in pixels (2048), `extent`: width of the covered box (10), `center` (0,0,0) |
| `post` | `exposure` (1) `bloom` (0) `threshold` (1) `saturation` (1) `vignette` (0) `tonemap` = `aces` or `none` (aces) |
| `include DIR` | another directory in which `#include` looks. Only these and the shader's own folder are searched |
| `set` | values for shader parameters of all draws: `set SkyColor=0.3,0.4,0.5` |
| `texture NAME` | `file`, `srgb` (1). PNG, JPEG, BMP and whatever else Windows can decode, as 8 bits per channel |
| `sampler NAME` | settings for the shader's sampler of that name: `filter` = `anisotropic`, `linear`, `point` (anisotropic); `wrap` = `repeat`, `clamp` (repeat) |
| `mesh NAME` | `file`: an OBJ file; or raw data: `file`, `indices` and `layout`, see below |
| `shader NAME` | `file` `vs` (VSMain) `ps` (PSMain) `blend` = `opaque`, `alpha`, `premultiplied`, `additive` (opaque); `cull` = `back`, `front`, `none` (back); `depth` = `write`, `test`, `off` (write for opaque, otherwise test); `define=A,B:2` |
| `draw` | `shader` `mesh` `position` `rotation` in degrees `scale` one or three numbers `billboard` (0) `count` (1) `shadow` `during=START,END` in seconds; every other name is a shader parameter |

`billboard=1` turns the mesh toward the camera. `count` draws that many instances; tell them apart with `SV_InstanceID`.
`shadow=1` or `0` decides whether the draw casts a shadow; by default, opaque draws that write depth do. With `during`, the draw is only
visible in that time span and its values move over that span.

**Meshes.** `quad`, `plane`, `cube` and `sphere` are built in, one unit across. OBJ files provide `POSITION`, `NORMAL`,
`TEXCOORD0`, `TANGENT` (w is the sign of the bitangent) and `COLOR` (from the common `v x y z r g b` extension, otherwise
white). Materials and groups in OBJ files are ignored. Raw files hold 32-bit floats in the order you give, plus 32-bit
indices: `layout=POSITION:3,NORMAL:3,TEXCOORD0:2`. A shader may read any part of what the mesh has.

**Shader parameters** are matched by name, in any constant buffer. `Name=1,2,3` on the draw line comes first, then `set`,
then the default in the shader. A parameter without any value is an error, not a silent zero. Scalars, vectors
and arrays of `float4` can be set. Textures are written
`Albedo=@NAME`; `@white` always exists. The tool provides:

| Name | Meaning |
|---|---|
| `World` `NormalMatrix` | `float4x4`, use `mul(World, float4(position, 1))` |
| `View` `Projection` `ViewProjection` | `float4x4`. While the shadow map is drawn, `ViewProjection` is the light's |
| `CameraPosition` `CameraRange` | `float3`; near and far plane, `float2` |
| `LightDirection` `LightColor` | `float3`, the direction points toward the light |
| `LightViewProjection` `ShadowInfo` | `float4x4`; size in pixels and extent, `float2` |
| `Time` `ClipProgress` `Progress` | seconds; 0 to 1 over the clip; 0 to 1 over the time this draw is visible |
| `RenderSize` | `float4`: width, height, 1/width, 1/height in supersampled pixels, so `SV_Position.xy * RenderSize.zw` is 0 to 1 |
| `ShadowMap` `SceneDepth` | `Texture2D<float>` or `Texture2D`: the shadow map; the depth of everything drawn so far |

**Sample shaders** in `shaders`: `textured.hlsl` (opaque, soft shadows, ambient light, one lamp), `glow.hlsl` (glowing
translucent card or ring), `flipbook.hlsl` (sprite sheet with blended frames and soft edges). They are plain textbook
formulas with their sources in the comments; copy and change them.

**Sprite sheets.** `--sheet` with `background=transparent` turns a clip into a sheet with straight alpha.
`examples/explosion/bake_fireball.txt` does this for the fireball. Bloom is off when the background is transparent.

## Limits

- Windows only. Shader Model 5.0: vertex and pixel shaders with constant buffers, `Texture2D` and samplers. No compute, geometry
  or mesh shaders, no texture arrays, cube maps or structured buffers.
- Draws are not sorted, and transparent things do not cast shadows on their own. The shadow pass does not run the pixel shader,
  so cut-out textures cast the shadow of the whole mesh.
- One directional light with one shadow map. Output is 8-bit sRGB PNG; there is no HDR output.
- No glTF or FBX, no skeletons, no animation files.
- A file that was cut off is noticed when it is a PNG without its end, an OBJ with a face of fewer than three corners, or raw data
  that does not add up. Other image formats, and an OBJ or index file that ends at a clean break, may be drawn incomplete without a message.
- The same machine gives the same pixels every time. Another graphics card or driver may give slightly different ones.

## Similar projects

- [glslViewer](https://github.com/patriciogonzalezvivo/glslViewer): mature, runs without a window, loads models, has shadows and
  exports sequences. It uses GLSL. If you do not need HLSL, look there first.
- [moderngl](https://github.com/moderngl/moderngl) (Python, GLSL) and [compushady](https://github.com/rdeioris/compushady)
  (Python, Rust and the browser; HLSL, WGSL or GLSL): libraries. The better choice if you want to write the scene as code;
  moderngl is the more mature way to render without a window from Python.
- [Amber](https://github.com/google/amber): scripted shader tests on Vulkan, takes HLSL too. Made for testing shaders and drivers.

## Origin and license

MIT, see [LICENSE](LICENSE). The code was written by Claude (Anthropic) under the direction of the repository owner. It has not been
compared exhaustively with code on the internet. The tone curve is Stephen Hill's ACES fit from BakingLab (MIT); see
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
