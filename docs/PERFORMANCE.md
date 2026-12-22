# Performance

![Mean frame rate of the emulated GPU and of DesanVK at three resolutions](img/fps.svg)

## Results

GeForce GTX 1650, Ryzen 5 5600, 8 GB of RAM, Windows 11, 21 and 22 December 2026. No vsync, no upscaling, no frame generation.

| Renderer | Resolution | AA | Court | Mean | Median | Worst second | Best second | Simulation steps/s |
|---|---|---|---|---|---|---|---|---|
| Emulated GPU | 1280 × 720 | MSAA 4x | A | 100.9 | 100 | 94 | 116 | 59.95 |
| DesanVK | 1280 × 720 | MSAA 4x | A | **371.6** | 373 | 256 | 431 | 59.60 |
| DesanVK | 1280 × 720 | off | A | **452.6** | 448 | 406 | 523 | 59.94 |
| DesanVK | 1920 × 1080 | MSAA 4x | B | **309.3** | 319 | 244 | 346 | 59.94 |
| DesanVK | 1920 × 1080 | off | B | **339.6** | 343 | 294 | 390 | 59.82 |
| Emulated GPU | 2560 × 1440 | MSAA 4x | A | 37.5 | 37 | 33 | 46 | 59.91 |
| DesanVK | 2560 × 1440 | MSAA 4x | A | **185.2** | 183 | 155 | 214 | 59.65 |
| DesanVK | 2560 × 1440 | off | C | **247.4** | 247 | 208 | 284 | 59.12 |

The last column shows that the game does not speed up: it simulates about 60 steps per second at any frame rate.

## What to keep in mind

- With the game's own MSAA 4x on both sides and on the same court, DesanVK runs at 3.7 times the rate of the emulated GPU at
  720p and 4.9 times at 1440p. The rows without AA show what turning it off gives; the emulated GPU has no such option.
- The runs of the emulated GPU are from 21 December, made with a full port of the same game. Those of DesanVK are from 22
  December, made with the example of this repository.
- The emulated GPU has no 1080p: it scales 720p by whole numbers.
- Each run is a different game, and the demo picks teams and court at random. Courts do not cost the same: A has trees and
  fences all around, B a brick building and tree shadows, C a school wall. Compare rows of the same court only. All the rows of the
  emulated GPU and the MSAA 4x rows of DesanVK at the same resolutions are court A.
- One machine, one game. The GPU is the limit in all of these runs.

## Raw data

One CSV per run in [`docs/data`](data), one row per second. To get the table above:

```powershell
python -I tools/fps_summary.py docs/data/native-720p.csv docs/data/emulated-720p.csv
```

`in_game` is 1 while a game is running, `steps` counts simulation steps and `frames` counts frames. The summary uses only
seconds of a running game and skips the first six, when shaders compile and data loads.

## Measuring it yourself

```powershell
$env:DESANVK_PERF_LOG = "native-720p.csv"
$env:DESANVK_renut_resolution = "720p"
$env:DESANVK_renut_antialiasing = "off"
$env:DESANVK_renut_vsync = "false"
out\example\nbastreet.exe --game_data_root="$PWD\example\nbastreet\game"
```

Do not press anything: the demo starts by itself after about 90 seconds. For the emulated GPU, set
`DESANVK_sa2_renderer=xenos` and add `--gpu.vsync=false`.

## Where the time went

Changes measured on the same GPU:

| Change | Before | After |
|---|---|---|
| Vertex conversions of a frame predicted and run in one batch | 4.04 ms of GPU | 3.47 ms |
| Render passes per frame, once copies stopped ending them | 106 | 52 |
| 179 pipelines created, with specialization constants already written into the SPIR-V | 330 ms | 243 ms |
| Mip levels of resolved textures rebuilt only when read | 0.31 ms of GPU | 0.26 ms |

Cost of the temporal features at 1920 × 1080 with the GPU at 1,200 MHz, where the game itself takes about 4 ms:

| Feature | GPU time |
|---|---|
| FSR 3.1 at native resolution | 5.5 ms |
| FSR 3.1 frame generation | 9.9 ms |

This is the time of the vendor's library. On a small GPU, upscaling **from a lower resolution** gains time; native-resolution FSR and
frame generation cost more than the game. MSAA, FXAA or SMAA are the cheaper choices there.
