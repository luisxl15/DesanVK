# How it works

![One frame, from the recompiled game to the screen and back](img/frame.svg)

## The idea

An Xbox 360 game links Direct3D statically: the library is code inside `default.xex`. That code turns each call into
PM4 command packets for the Xenos GPU. An emulated GPU reads those packets back, rebuilds the Direct3D state from the
registers and reproduces the 10 MB EDRAM: every change of render target can cost a transfer between host images.

DesanVK works one level above. It hooks the Direct3D functions in the executable, so it sees "draw these triangles",
"resolve this surface into that texture" and "present", and calls Vulkan. There is no command ring to parse and no EDRAM
to reproduce: each guest surface is a host image.

## Where the calls are intercepted

rexglue compiles every guest function `sub_XXXXXXXX` as a symbol that can be replaced, and keeps the original as
`__imp__sub_XXXXXXXX`. The macros in [`banjo_renut_select.h`](../src/renut_engine/gpu/banjo_renut_select.h) build on
that:

| Macro | Use |
|---|---|
| `BANJO_RENUT_HOOK(sub, fn)` | replaces the function; calls the original when the renderer is off |
| `BANJO_RENUT_HOOK_SHARED(sub, fn)` | only defines the renderer's side, for functions the program also hooks (Swap, the two draws, the GPU wait) |
| `BANJO_RENUT_HOOK_RAW(sub)` | the same with the raw PowerPC context, to run code around the original |

The renderer is chosen once, at startup (`sa2_renderer`), so one executable holds both renderers and they can be
compared.

These are the functions hooked in NBA Street:

| Group | Functions |
|---|---|
| Command ring | KickOff, KickOffSegment, NewSegment, BeginRingBig, AllocateInlineData, RingBufferDeviceAllocate |
| GPU progress | BlockOnFence, IsFencePending, InsertCallback, `CBlocker::Check` |
| Drawing | DrawVertices, DrawIndexedVertices, ClearF, Resolve, BeginTiling, EndTiling |
| Objects | XGRegisterVertexShader, CreatePixelShader, CreateVertexDeclaration, D3DResource_Destroy |
| Frame | CreateDevice, SynchronizeToPresentationInterval, Swap |

The ring functions still run, but the ring points at a scratch block that is rewound: code inlined in the game may write
packets there and nothing reads them.

## State: the CDevice

The game's Direct3D keeps everything in one structure, the CDevice (22,144 bytes in this XDK): shader constants, fetch
constants, register images grouped in packets, and pointers to the bound textures, streams, shaders and targets.
DesanVK does not track state of its own. It lets the game write its device as always and reads it at each draw.
[`d3d.h`](../src/renut_engine/gpu/d3d/d3d.h) describes the layout, checked with `static_assert`. It changes from one
XDK version to another; see [PORTING-TO-ANOTHER-GAME.md](PORTING-TO-ANOTHER-GAME.md).

## Threads

1. The **game thread** runs the hook. For a draw it records what changed in the device since the previous draw (64-byte
   chunks) and queues it.
2. The **render thread** rebuilds the device from those deltas, translates textures, buffers and state, and records the
   Vulkan commands. Pipelines missing from the cache are compiled in worker threads ahead of use where possible.
3. The **presentation thread** exists only with frame generation. It shows the generated image and the game's image half
   an interval apart, on a second queue.

Guest memory may change after a draw is queued. Fences solve it: the game's fence only completes once the render
thread has read what that draw needs, so the game itself waits before reusing the memory, as it did on the console.

## Shaders

XenosRecomp translates Xenos microcode to HLSL and dxc compiles it to SPIR-V. This happens **at build time**: the result
is `shader_cache.cpp`, found at runtime by a hash of the microcode. State that the console kept outside the shader (alpha
test, output formats and so on) becomes specialization constants. re-spirv writes their values into the SPIR-V before the
driver sees it, so the driver compiles a smaller shader.

Vertices are read in two ways: as ordinary vertex attributes when the format allows it, or converted by a compute
shader (`stream_convert_cs`) that swaps byte order and expands packed formats.

**Memexport.** Some vertex shaders write to memory instead of drawing. NBA Street uses one to apply bones: a prepass
with no render target writes skinned vertices, and the real draw reads them. DesanVK runs those draws with rasterization
disabled, writes to a storage buffer, and copies the result to guest memory after the fence. The conversions the next draws
need are predicted from the previous frame and run in one batch, which keeps the render pass open.

## Textures and resolves

Textures are untiled, byte swapped and uploaded the first time they are used, then kept by address and description.
The physical pages behind them are write protected through the SDK (`EnablePhysicalMemoryAccessCallbacks`): the first
write by the game marks the page as changed, so an unchanged texture costs no hashing.

A resolve copies a surface into a texture that stays on the GPU. Its mip levels are rebuilt only when a draw is about
to read them. Predicated tiling, the trick used on the console to fit large targets in EDRAM, becomes a single
full-size target.

## Resolution and ultrawide

The game keeps believing it draws 1280 × 720. [`RenderScale`](../src/renut_engine/gpu/render/render_scale.h) converts
coordinates when a target, viewport, scissor or copy reaches the host, with ratios from 360p to 4K. Ultrawide adds a
horizontal factor. Two hooks give the world camera and the reflection camera the new aspect ratio, and the game's own culling
follows because it uses the same matrix. The HUD is recognised by its vertex shaders and stays centred at 16:9.

## Upscaling and antialiasing

A temporal upscaler needs colour, depth, motion vectors and a jittered camera. The game provides none of the last two:

- **Jitter** is added to the viewport of the main view's draws.
- **Camera motion** comes from depth and from the view-projection matrix found in the shader constants
  (`kViewProjMatrix`) of this frame and the previous one.
- **Player motion** is drawn again over it: the same mesh with this frame's and the previous frame's vertices. Meshes
  are paired by the address of their indices.
- **Cloth motion** uses a second version of the game's cloth shader, generated by
  [`cloth_motion_variant.py`](../tools/cloth_motion_variant.py), which runs its body with both frames' data.

| Motion vectors | The same frame |
|---|---|
| ![Motion vectors, with two players and the ball moving apart from the camera](img/motion-vectors.webp) | ![The frame those vectors belong to](img/motion-frame.webp) |

Those inputs feed FSR 3.1, FSR 4, XeSS or DLSS. MSAA, FXAA and SMAA work without an upscaler, and FXAA or SMAA can also run over the
upscaler's output.

## Frame generation

FSR or DLSS creates one image between each two of the game's. Two details matter:

- The interpolation must run at the size shown on screen, with vectors and depth no larger than the colour.
- The two images must reach the screen evenly spaced. Submitted together, they appear back to back and the result
  looks worse than no generation. [`paced_present.cpp`](../src/renut_engine/gpu/backend/paced_present.cpp) measures the
  real interval and holds the second image for half of it.

It doubles the images shown, not the simulation rate, and it costs GPU time. If the game already runs above the monitor's
refresh rate, it brings nothing.

## Interface

With the SDK's `null` graphics driver nobody presents the SDK's own windows.
[`ui_layer.cpp`](../src/renut_engine/gpu/overlay/ui_layer.cpp) asks the SDK for its ImGui draw data and draws it over the frame.

## Source map

| Folder | Contents |
|---|---|
| `src/renut_engine/gpu/d3d` | device layout, native Direct3D state code and the hooks |
| `src/renut_engine/gpu/guest` | guest memory, callbacks, command buffers |
| `src/renut_engine/gpu/render` | draws, pipelines, textures, surfaces, upscalers, frame generation |
| `src/renut_engine/gpu/backend` | device, swapchain, queues, threads, presentation |
| `src/renut_engine/gpu/shaders/host` | the renderer's own HLSL |
| `src/renut_compat` | adapters to the rexglue version in use |
| `src/integration` | the connection to this game and SDK: startup, options, cameras |
| `src/desanvk/app.h` | optional contract with the program |

Some names keep the prefix of the game or port in which that part was first written (`banjo_`, `sa2_`, `mgr_`, `nba`).
They are labels only. Comments may also cite documents and scripts of those ports that are not in this repository.
