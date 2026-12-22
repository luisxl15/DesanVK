# Options

Every option can be set in three ways, from the weakest to the strongest:

1. an environment variable: `DESANVK_<name>=<value>`;
2. `desanvk.ini`, next to the SDK's configuration file, with `name=value` lines;
3. from code, with `desanvk::options::Set(name, value)`. This is what an in-game menu would call; it takes effect at the start
   of the next frame.

| Name | Default | Values |
|---|---|---|
| `sa2_renderer` | `renut` | `renut` (DesanVK), `xenos` (the SDK's emulated GPU). Needs a restart |
| `renut_gpu_backend` | `vulkan` | `vulkan`, `d3d12` (needs a DXIL shader cache). Needs a restart |
| `renut_resolution` | `720p` | `360p`, `480p`, `540p`, `720p`, `900p`, `1080p`, `1440p`, `4K` |
| `renut_aspect_ratio` | `auto` (`16:9` on Android) | `auto`, `16:9`, `21:9`, `24:10`, `32:9` |
| `renut_antialiasing` | `msaa4` | `off`, `msaa2`, `msaa4`, `msaa8`, `fxaa`, `smaa`, `fsr`, `fsr4`, `xess`, `dlss` |
| `renut_upscaler` | `off` | `off`, `bilinear`, `fsr`, `fsr4`, `xess`, `dlss` |
| `renut_upscale_quality` | `quality` | `native`, `quality`, `balanced`, `performance`, `ultra_performance` |
| `renut_upscale_sharpness` | `0.3` | 0 to 1 |
| `renut_upscale_aa` | `off` | `off`, `fxaa`, `smaa`, over the upscaler's output |
| `renut_frame_generation` | `off` | `off`, `fsr`, `dlss`. Needs a temporal upscaler |
| `renut_vsync` | `true` | `true`, `false` |
| `renut_unlock_fps` | `true` | above 60 fps while the program says it is safe |

`renut_antialiasing` applies when `renut_upscaler` is `off`. Choosing `fsr`, `xess` or `dlss` there runs that upscaler
at native resolution, only for antialiasing.

DLSS needs an RTX GPU and falls back to FSR elsewhere.

## Diagnostics

| Variable | Effect |
|---|---|
| `DESANVK_PERF_LOG=<file.csv>` | one row per second (example program); read it with `tools/fps_summary.py` |
| `DESANVK_renut_gpu_profile=<seconds>` | GPU time per pass in the log, at that interval |
| `DESANVK_renut_vulkan_debug_layers=1` | Vulkan validation |
| `DESANVK_MV_SHOW=2` | shows the motion vectors as colour |
| `DESANVK_NAN_SCAN=<n>` | every n frames, looks for non-finite pixels going into and out of the upscaler |
| `DESANVK_FG_DUMP=<folder>` | writes the inputs and output of frame generation as raw files |
| `DESANVK_UI_TEST=1` | a test window over the frame |

Many other keys exist in `banjo_renut_tuning.cpp`, each with a description. They switch single optimisations on and
off for A/B measurements.
