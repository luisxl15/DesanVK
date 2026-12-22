![DesanVK: a native Vulkan renderer for the Rexglue SDK](docs/img/desanvk.webp)

DesanVK draws recompiled Xbox 360 games with Vulkan. It replaces the emulated Xenos GPU of the rexglue SDK by
intercepting the Direct3D calls inside the game itself, so there is no command stream to decode and no EDRAM to
reproduce.

It is complete and running in one game, **NBA Street Homecourt**, on Windows.

![A game drawn by DesanVK](docs/img/game.webp)

## Performance

![Mean frame rate of the emulated GPU and of DesanVK at three resolutions](docs/img/fps.svg)

On a GeForce GTX 1650, with the same MSAA 4x on both sides, DesanVK runs a game at 372 fps at 720p where the emulated GPU
gets 101, and at 185 fps at 1440p where it gets 38. The game logic stays at its normal speed.
Method, raw data and limits of the comparison: [Performance](docs/PERFORMANCE.md).

## Features

- Internal resolution from 360p to 4K
- Native ultrawide: 21:9, 24:10 and 32:9, with the HUD in its original proportions
- MSAA up to 8x, FXAA and SMAA
- FSR 3.1, FSR 4, XeSS and DLSS, with motion vectors for the camera, players, ball and cloth
- FSR and DLSS frame generation, with its own presentation thread
- Frame rate above 60 without speeding the game up
- The SDK's emulated GPU stays available in the same executable, to compare

![Ultrawide, 32:9](docs/img/ultrawide.webp)

## Quick start

```cmake
include(path/to/DesanVK/cmake/desanvk.cmake)
desanvk_add(mygame)
```

```cpp
// OnConfigure: the SDK does not emulate the GPU
if (desanvk::Active()) (void)settings.SetText(rex::SettingLayer::kTitle, "gpu.driver", "null");

desanvk::Start(&GetGraphics());  // OnTitleLaunch
desanvk::Stop();                 // first thing in OnStop
```

You also need the shader cache made from your copy of the game. [Building](docs/BUILDING.md) has every step.

## Documentation

| | |
|---|---|
| [How it works](docs/HOW-IT-WORKS.md) | from the game's Direct3D call to the image on screen |
| [Building](docs/BUILDING.md) | tools, SDK, shader cache, the example, upscaler SDKs |
| [Another rexglue version](docs/PORTING-REXGLUE.md) | what the renderer needs from the SDK and where to adapt it |
| [Another game](docs/PORTING-TO-ANOTHER-GAME.md) | finding the functions, the device layout, the order to work in |
| [Options](docs/OPTIONS.md) | every setting and diagnostic |
| [Performance](docs/PERFORMANCE.md) | results, method and raw data |
| [Solved problems](docs/SOLVED-PROBLEMS.md) | symptoms and their causes |

## Status

| | |
|---|---|
| rexglue 0.13.0 (`d6138745`), no patches | built and run |
| Windows 11, Vulkan, GTX 1650 | tested |
| DLSS and DLSS frame generation | written, not tested: they need an RTX GPU |
| Direct3D 12 | in the code, not tested with this game |
| Linux, Android | code paths exist, not built from this repository |
| Other games | need the work in [Another game](docs/PORTING-TO-ANOTHER-GAME.md) |

## Licence

GPL-3.0, see [LICENSE](LICENSE). The renderer in `src/renut_engine` is a modified version of a GPL-3.0 work. The projects in
`thirdparty/` keep their own licences in their folders, and some of them were modified.

No game file, translated shader or proprietary SDK is included.
