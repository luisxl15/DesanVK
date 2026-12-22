# Building

![From the executable and the shaders to a program](img/build.svg)

The steps below build the example in [`example/nbastreet`](../example/nbastreet) on Windows. You need your own copy of
the game. Nothing from it is in this repository, including its translated shaders.

## 1. Tools

- LLVM/Clang (tested with 22.1), with `llvm-rc` and `lld-link`
- CMake 3.25 or newer, Ninja, Python 3 and Git
- Vulkan SDK, which also provides `dxc`. `VULKAN_SDK` must be set.

## 2. rexglue SDK

DesanVK was built and tested with rexglue 0.13, commit `d6138745`, **without any patch**:

```powershell
git clone https://github.com/rexglue/rexglue-sdk.git sdk
git -C sdk checkout d6138745263cc536a45dab630dc875771e937e9b
git -C sdk submodule update --init --recursive
```

For another version, read [PORTING-REXGLUE.md](PORTING-REXGLUE.md) first.

## 3. Game files

```powershell
python tools/xiso.py extract path\to\game.iso example\nbastreet\game
```

`default.xex` must end up directly in `example\nbastreet\game`.

## 4. Shader cache

Build the translator:

```powershell
cmake -S thirdparty/XenosRecomp -B out/xenosrecomp -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_RC_COMPILER=llvm-rc -DCMAKE_LINKER=lld-link -DXENOS_RECOMP_DXIL=OFF -DXENOS_RECOMP_RENUT=ON
cmake --build out/xenosrecomp
```

Extract the shader containers. In this game they are in two archives:

```powershell
python -I tools/big_extract.py example\nbastreet\game\data\shaders\vso.big out\shaders\vso
python -I tools/big_extract.py example\nbastreet\game\data\shaders\pso.big out\shaders\pso
```

Copy them into a single folder as `<name>_vso.bin` and `<name>_pso.bin`:

```powershell
New-Item -ItemType Directory -Force out\shaders\bin, out\shaders\hlsl | Out-Null
foreach ($k in 'vso','pso') { Get-ChildItem out\shaders\$k -File | ForEach-Object { Copy-Item $_.FullName "out\shaders\bin\$($_.BaseName)_$k.bin" } }
```

Translate them. The arguments are input folder, output file, common header and, optionally, a folder for the HLSL:

```powershell
out\xenosrecomp\XenosRecomp\XenosRecomp.exe out\shaders\bin out\shaders\shader_cache.cpp thirdparty\XenosRecomp\XenosRecomp\shader_common.h out\shaders\hlsl
```

This game has 172 containers and 135 unique shaders. The cache holds SPIR-V only, so use the Vulkan backend. For
Direct3D 12, translate with `XENOS_RECOMP_DXIL=ON`; that path was not tested with this game.

## 5. Configure and build

```powershell
cmake -S example/nbastreet -B out/example -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_RC_COMPILER=llvm-rc -DCMAKE_LINKER=lld-link -DREXSDK_DIR="$PWD/sdk" -DREXGLUE_ENABLE_TRACY=OFF -DDESANVK_SHADER_CACHE="$PWD/out/shaders/shader_cache.cpp" -DDESANVK_CLOTH_HLSL="$PWD/out/shaders/hlsl/dynamiccloth_vso.hlsl"
cmake --build out/example
```

The build runs the recompiler over `default.xex` and writes `example/nbastreet/generated`.
The first build therefore takes the longest.

| Option | Meaning |
|---|---|
| `DESANVK_SHADER_CACHE` | the file from step 4 (required) |
| `DESANVK_CLOTH_HLSL` | HLSL of the cloth vertex shader, for its motion vectors (optional) |
| `DESANVK_VENDOR_DIR` | upscaler SDKs, see below (optional) |
| `DESANVK_FSR4_DIR` | FSR 4 sources, see below (optional) |
| `DESANVK_DXC` | path to `dxc`, when it is not in the Vulkan SDK |

## 6. Run

```powershell
out\example\nbastreet.exe --game_data_root="$PWD\example\nbastreet\game"
```

The log should contain `DesanVK: active`. To compare with the SDK's emulated GPU, set `DESANVK_sa2_renderer=xenos`
before starting.

## Upscaler SDKs (optional)

They have their own licences and are not included. Without them the program builds and runs, and the matching option
falls back or stays off. Put the files from the official packages here (default folder: `thirdparty/vendor`):

```text
vendor/
  ffx/bin/      amd_fidelityfx_{loader,upscaler,framegeneration}_vk.dll and amd_fidelityfx_loader_vk.lib
  ffx/include/  ffx_api*.h, ffx_upscale.h, ffx_framegeneration*.h, vk/
  xess/         libxess.dll, libxess.lib, include/xess.h, include/xess_vk.h
  dlss/bin/     nvngx_dlss.dll, nvngx_dlssg.dll
  dlss/lib/     nvsdk_ngx_d.lib
  dlss/include/ nvsdk_ngx*.h
```

**FSR 4** needs the FidelityFX files above and the `fsr4up-vk` sources
(`https://github.com/auz466/fsr4up-vk`, commit `bef01043`) in `thirdparty/fsr4up-vk`, with
[`patches/fsr4up-vk-windows.patch`](../patches/fsr4up-vk-windows.patch) applied. The network data is read from the AMD DLL
during the build.

## Your own project

```cmake
rexglue_project(mygame OUTPUT_DIR generated/default)
add_executable(mygame WIN32 src/main.cpp)
rexglue_setup_target(mygame)

include(path/to/DesanVK/cmake/desanvk.cmake)
desanvk_add(mygame)
```

Then, in the program ([complete example](../example/nbastreet/src/main.cpp)):

1. in `OnConfigure`, set `gpu.driver` to `null` when `desanvk::Active()`;
2. in `OnTitleLaunch`, call `desanvk::Start(&GetGraphics())`;
3. first thing in `OnStop`, call `desanvk::Stop()`.

The addresses in the hooks belong to NBA Street. For any other game, follow
[PORTING-TO-ANOTHER-GAME.md](PORTING-TO-ANOTHER-GAME.md).
