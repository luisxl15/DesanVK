# Using DesanVK with another game

What changes from game to game is the address of each Direct3D function, the layout of the CDevice (tied to the XDK
version) and a few optional features that know this game's shaders. This is reverse engineering work: plan on it
taking real time.

## 1. Get a listing

The recompiled code has the original instruction above each line. Turn it into a searchable listing:

```powershell
python -I tools/listing.py 82000000 83000000 generated/default > listing.txt
python -I tools/find.py "db16cyc"
python -I tools/graph.py callers 824CD200
python -I tools/compact.py 82480000 82520000
```

`find.py` lists the functions matching every pattern, `graph.py` shows callers or callees, and `compact.py` prints one
line per function with its size, calls and structure offsets.

## 2. Find the Direct3D functions

Start from what cannot move, such as kernel imports and unusual instructions, and follow the calls. In NBA Street
(XDK 4929):

| Function | Address | How to recognise it |
|---|---|---|
| Swap | `824CDE38` | calls `VdSwap` and `VdGetSystemCommandBuffer` |
| Ring initialisation | `824CFA68` | calls the `Vd*` ring imports |
| CreateDevice | `824CD5D0` | allocates the device; the size is an immediate (22,144) |
| CBlocker::Check | `824CD200` | has `db16cyc`; reads the fence fields |
| BlockOnFence | `824CF0E0` | compares the completed fence with the current one, then calls `CBlocker::Check` |
| IsFencePending | `824CF850` | the same comparison through the global device |
| KickOff | `824CF730` | calls KickOffSegment and returns the ring pointer (`lwz r3,48`) |
| KickOffSegment | `824CF5A8` | stores the ring pointer and calls NewSegment |
| NewSegment | `824CF430` | stores the ring pointer, limit and guarantee (48, 52, 56) |
| AllocateInlineData | `824CEA90` | multiplies the size by 4, checks for a command buffer |
| RingBufferDeviceAllocate | `824CE888` | called by the two above |
| BeginRingBig | `824CF930` | compares the space at 48/52, then KickOff and NewSegment |
| InsertCallback | `824CFA10` | saves three arguments and calls KickOff |
| SynchronizeToPresentationInterval | `824CD990` | writes wait packets, sets a swap flag |
| DrawVertices | `824C88D8` | flushes the dirty masks and writes a draw packet |
| DrawIndexedVertices | `824C8CC0` | the same with one more argument |
| BeginTiling / EndTiling | `824D1D58` / `824D22E0` | call Clear / Resolve |
| ClearF | `824D38E0` | reads the bound targets and draws a quad |
| Resolve | `824D40E8` | very large (913 instructions) |
| XGRegisterVertexShader | `824D5E48` | writes the physical address into the shader object |
| CreatePixelShader | `824D6300` | registration is inlined here, so this one is hooked |
| CreateVertexDeclaration | `824D6128` | scans 12-byte elements up to `0xFF` |
| Resource destroy | `824C91A8` | jump table on the low 4 bits of the type |

Confirm each from two independent facts, for example an offset and a caller. A wrong address that happens to be
another function of the game breaks it in ways that look unrelated.

Then change the hook macros in `src/renut_engine/gpu/d3d/hooks/*.cpp` and the four shared ones in
[`integration.cpp`](../src/integration/integration.cpp). Hooks left at addresses that are not functions in your game are
inert. Check that none of them **is** a function in yours: `D3DDevice_*` lines from other XDKs are still in those files.

## 3. Correct the CDevice layout

[`d3d.h`](../src/renut_engine/gpu/d3d/d3d.h) and [`d3d_native.h`](../src/renut_engine/gpu/d3d/d3d_native.h) hold every
offset. The public part usually moves as a block; the private part moves by region:

| Field | XDK 4929 (this game) | A later XDK | Where to read it |
|---|---|---|---|
| Constants | `0x400` | `0x480` | SetTexture, SetStreamSource |
| Register packets | `0x2800` | `0x2880` | DrawVertices, which flushes each one with its register number |
| Fence completed / current | 10768 / 10780 | 11024 / 11036 | BlockOnFence |
| Vertex declaration | 11684 | n/a | SetVertexDeclaration |
| Render targets / depth | 12304 / 12320 | 12816 / 12832 | SetRenderTarget |
| Streams / textures | 12324 / 12408 | n/a | SetStreamSource, SetTexture |
| Viewport / scissor | 12512 / 12540 | n/a | SetViewport |
| Pixel / vertex shader | 12556 / 12560 | n/a | SetPixelShader, SetVertexShader |
| Command buffer | 13364 | 13920 | AllocateInlineData |
| Device size | 22144 | 24704 | CreateDevice |

Read every offset in **your** executable. A neighbour's shift is only a hint. Use the named constants rather than numbers
in new code: a leftover number compiles and fails silently. This also applies to the ranges compared between draws in
`backend/queued.cpp` and `render/draw.cpp`.

## 4. Translate the shaders

Find where the game keeps its shader containers (they start with `102A11`) and run them through XenosRecomp as in
[BUILDING.md](BUILDING.md#4-shader-cache). `tools/big_extract.py` handles the archive format of this game only. If shaders are embedded in the
executable, scan it for the same signature.

## 5. Bring the picture up in this order

1. **Nothing on screen**: check for `Creating shader ... failed`. It means the cache has no SPIR-V or the backend
   is wrong.
2. **HUD but no scene**: depth. This game uses inverted Z (clear to 0, compare greater or equal), so a depth bias with the
   wrong sign rejects everything. `DESANVK_mgr_renut_diag_raster_override=1` turns depth off and tells you immediately.
3. **Characters missing**: draws without a render target that export to memory.
4. **Lighting wrong on some meshes**: an export or vertex format not handled in `shader_common.h`.
5. **Flicker**: a device range still at another XDK's offsets.

## 6. Replace what belongs to this game

| Feature | Where | If you do nothing |
|---|---|---|
| Ultrawide cameras | `src/integration/wide_camera.cpp` | remove the file and use 16:9 |
| 2D shader list | `kShaders2D` in `render/draw.cpp` | the HUD stretches in ultrawide |
| Player and ball vectors | `kPlayerVs`, `kBallMatrix` | upscalers use camera motion only |
| Cloth vectors | `kClothVs`, `DESANVK_CLOTH_HLSL` | the same, for cloth |
| Camera matrix | `kViewProjMatrix` in `render/upscale.cpp` | no temporal upscaling until it is found |
| Free frame rate | `desanvk::app::Get().frame_rate_is_free` | the game's own frame rate |

Lift the frame limit only if the simulation runs in fixed steps counted by the clock. Otherwise the game speeds up.
