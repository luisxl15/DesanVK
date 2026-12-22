# Problems found and their causes

What went wrong while adapting the renderer to this game, for whoever meets the same symptoms.

| Symptom | Cause | Fix |
|---|---|---|
| Black window, no error besides failed shaders | the cache only had SPIR-V and the default backend was Direct3D 12 | Vulkan by default |
| Title screen black | Swap receives a second texture header over the memory the frame was resolved to | look up the resolve target of the same memory |
| HUD visible, scene black | a depth bias made for a normal Z range; this game inverts it | bias 0 |
| Players vanish, then HUD visible and scene black, after some minutes; the frame rate goes up | NaN in the game's own simulation (contact between players; look-at target read from an invalid point), not in the renderer | the two hooks at the end of `example/nbastreet/src/game_hooks.cpp` |
| Bodies missing, clothes visible | the bone prepass has no render target, and its draw was dropped before exporting | run export-only draws with rasterization off |
| Skin white, figures look translucent | memexport format 10_11_11 was not packed, so normals were never written | formats 16 and 17 in `shader_common.h` |
| Textures flicker | the ranges compared between draws were from another XDK; 10.5% of the draws reused the previous texture | ranges taken from the named offsets |
| Score bar and ball flicker | the viewport was read outside the copied part of the device, so the stencil clear was cropped at random | correct offset |
| Hidden pixels at another scale, device lost | a copy sized by the guest surface into a larger or smaller host image | sizes in host pixels |
| Frame generation makes motion worse | both images were presented back to back (0.7 ms, then 50 ms) | a second queue and a pacing thread |
| Dots over moving objects with frame generation | the final frame was sampled from mip 1 and the HUD-less copy from mip 0; the difference was taken for HUD | sample level 0 in both |
| Players torn in generated frames | motion vectors larger than the colour image | reduce the vectors and depth to the same size |
| Crash when closing | a static destroyed before the Vulkan objects that depended on it | that state is never destroyed; the system frees it |
