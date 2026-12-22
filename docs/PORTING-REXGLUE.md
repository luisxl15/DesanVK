# Using another rexglue version

The renderer was first written against an older rexglue API and runs here on 0.13 through a thin layer:
[`src/renut_compat`](../src/renut_compat). The engine never includes the new API directly. To support another version, change
that layer and `src/integration`, and leave `src/renut_engine` alone.

**Tested:** 0.13.0, commit `d6138745`, unpatched, on Windows. Other versions need the work described here; none has been
tested from this repository.

## How the layer works

`cmake/desanvk.cmake` puts `src/renut_compat` ahead of the SDK in the include path. When the engine asks for
`<rex/cvar.h>` or `<rex/hook.h>`, it gets the adapter, which includes the SDK's real headers under their current names.
`renut_prelude.h` is included before every file.

## What the engine needs

This is the complete list. If you can provide each item, the version is supported.

| Need | Adapter | In 0.13 | In the older API |
|---|---|---|---|
| Replace a guest function | `rex/hook.h` | `REX_HOOK_RAW`, `REX_FUNC`, `REX_EXTERN`, `REX_IMPORT` | the same names |
| Guest calls a C++ function | `rex/hook.h` | `GuestToHostThunk<F>` | `HostToGuestFunction<F>` |
| C++ calls a guest function | `rex/hook.h` | `HostToGuestCall<R>` | `GuestToHostFunction<R>` |
| Function at a guest address | `rex/hook.h` | `GetProcessRuntime()->FindFunction()` | `ResolveIndirectFunction()` |
| Guest memory | `rex/system/kernel_state.h` | `GuestAddressSpace`, from `ThreadState` | `REX_KERNEL_MEMORY()` |
| Guest heaps | `rex/system/kernel_state.h` | `LookupHeapByType`, `BaseHeap` | `Memory::LookupHeapByType` |
| Page write watch | used in `render/draw.cpp` | `RegisterPhysicalMemoryInvalidationCallback`, `EnablePhysicalMemoryAccessCallbacks` | store cards, or neither |
| Options | `rex/cvar.h` | own registry (0.13 uses `rex::Setting`) | `REXCVAR_*` |
| Log | `rex/logging.h` | static `LogCategory` | `RegisterLogCategory(name)` |
| Paths | `rex/filesystem.h` | `rex::platform::GetExecutableFolder` | `rex::filesystem::GetExecutableFolder` |
| Big-endian types | `renut_prelude.h` | `rex::MappedPtr`, `be_u32` | `mapped_u32`, `be_u32` |
| Video mode | `rex/system/xvideo.h` | `rex::kernel::X_VIDEO_MODE` | `rex::system::X_VIDEO_MODE` |
| Text formatting | `fmt/format.h` | `std::format` | `fmt` |

The two conversion names are swapped between versions: in the older one, `HostToGuestFunction` is what 0.13 calls
`GuestToHostThunk`. Getting this backwards still compiles in some cases, so check it first.

The integration needs four more things from the SDK:

| Need | In 0.13 | If your version lacks it |
|---|---|---|
| An idle GPU driver | `gpu.driver = null` | any driver that accepts the calls and never presents; two presenters on one window conflict |
| Startup and shutdown | `TitleApp::OnConfigure`, `OnTitleLaunch`, `OnStop` | call `desanvk::Start` after the window exists and `Stop` before it is destroyed |
| Frame statistics | `IGraphicsSystem::ReportFrame`, `GetFrameStats` | remove the call in `integration.cpp`; only the counters are lost |
| ImGui data | `IUISystem::DrawOverlays` | skip `ui::StartLayer()`; only the SDK's windows disappear |

The game window is found by its SDL window class on Windows and through SDL elsewhere
([`native_window.cpp`](../src/renut_engine/gpu/backend/native_window.cpp)).

## Steps

1. **Build your project without DesanVK** on the target version and make sure the game runs with the SDK's renderer.
   This separates SDK problems from renderer problems.
2. **Check the CMake functions.** `desanvk.cmake` calls `rexglue_setup_host_library(desanvk)` to get the SDK's include
   paths and flags. If your version has no such function, link the SDK targets your executable uses.
3. **Build only the renderer**: `cmake --build <folder> --target desanvk`. Errors in an SDK header or in
   `renut_compat` are the API differences. Fix each in its adapter, using the table above.
4. **Page watch.** If your version does not have it, set `banjo_renut_store_cards` to `false`. The renderer then
   compares contents by hash: correct, with more CPU time. If its API is different, adapt `PagesClean` and
   the registration beside it in `render/draw.cpp`.
5. **Link.** An undefined `__imp__sub_XXXXXXXX` means the recompiler did not create that function. Add the address to the
   manifest as a function.
6. **Keep the library an `OBJECT` library.** As a static library the linker drops the hooks, because nothing refers to
   them by name. The program then builds and runs with no error and draws nothing.
7. **Run** with `DESANVK_UI_TEST=1` to see a small test window over the frame. Then compare the same scene with
   `DESANVK_sa2_renderer=xenos`.

## Behaviour to check besides the names

- **Execution order.** Hooks run on the guest thread. `REX_KERNEL_MEMORY()` must first be called there, since
  the renderer's own threads have no `ThreadState`.
- **Register locals.** Options such as `non_volatile_as_local` change what the context holds at a hook. Hooks may rely
  only on argument registers and the return value.
- **Timebase.** `mftb` must return ticks at the console's 49.875 MHz. The raw host counter breaks frame pacing.
- **Memory barriers.** `sync`, `lwsync` and `eieio` must emit real barriers on ARM.
