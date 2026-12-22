# Building

YurbaEmbed is three libraries, three samples over them and three tests, built with CMake and Ninja next to the
Yurba projects it uses:

| Target | Header | What it has |
| --- | --- | --- |
| `yurba-embed` | `yurba/embed/embed.h`, `yurba/embed/bridge.h`, `yurba/embed/json.h`, `yurba/embed/curl.h` | The whole engine as a static C++ library |
| `yurba-embed-dll` | `yurba/embed/c.h` | `yurba-embed.dll`: the same engine behind the [C API](03-api.md#the-c-api) |
| `yurba-embed-client` | `yurba/embed/client.h`, `yurba/embed/json.h` | The C++ interface over that DLL ([client library](03-api.md#the-client-library)), about a megabyte |

A program links `yurba-embed` or `yurba-embed-client`, never both: each of them has the JSON code. A program that
uses only the DLL needs no build: [the SDK](#the-sdk) has it.

## Requirements

| Name | Version | Where |
| --- | --- | --- |
| Visual Studio | 2026 18.11 LTSC or 18.12+ with "Desktop development with C++" (MSVC Build Tools 14.52+, v145; CMake and Ninja come with it) | https://visualstudio.microsoft.com/ |
| CMake | 3.28+ | with Visual Studio |
| YurbaHTML-DevTools | the same preset | a sibling folder, with YurbaHTML, YurbaHTML-JS, YurbaHTML-Net and YurbaDisplay beside it, or downloaded; with `YURBA_EMBED_DEVTOOLS=OFF`, YurbaHTML-Net instead |
| V8 | `deps\v8\out\<cpu>.release` or `.lite` | downloaded into `deps` by the configure step, or built ([YurbaHTML-JS: V8 and ANGLE](https://github.com/Yurba-Studio/yurba-html-js/blob/main/docs/06-v8-and-angle.md)) |
| Vulkan headers | optional, for the Vulkan sample | `deps\angle\vulkan-headers`, or `-DYURBA_VULKAN_HEADERS=<folder>` |

How the projects find each other and how `deps` is filled is in YurbaHTML's
[Build system](https://github.com/Yurba-Studio/yurba-html/blob/main/docs/06-build-system.md).

## Building from source

From a "Developer PowerShell for VS 2026" of the architecture you build (x64, or x86 for `x86-lite`):

```
cmake --preset x64-release
cmake --build --preset x64-release
```

The libraries below YurbaEmbed are linked from their own builds of the same preset in the sibling folders, and
CMake configures and updates them itself. A project that is not beside YurbaEmbed is downloaded from GitHub at
the version this project pins and built inside this build ([How projects find each other](https://github.com/Yurba-Studio/yurba-html/blob/main/docs/06-build-system.md#how-projects-find-each-other)).

| Preset | What it is |
| --- | --- |
| `x64-release` | Release, V8 with the JIT (`YURBA_JS_ENGINE=v8`) |
| `x64-lite`, `x86-lite` | Release, V8 without the JIT and WebAssembly (`YURBA_JS_ENGINE=v8lite`), smaller |
| `x64-debug` | Debug code with the release CRT |
| `x64-memcheck` | [AddressSanitizer](https://learn.microsoft.com/en-us/cpp/sanitizers/asan) |
| `x64-fuzzer` | AddressSanitizer with libFuzzer coverage |
| `x64-ltcg` | Release with link-time code generation |

`-DYURBA_EMBED_DEVTOOLS=OFF` builds without YurbaHTML-DevTools: `open_devtools` returns false and
`start_remote_debugging` returns 0. A shipped game needs neither.

`settings::jit = false` also turns the JIT off at run time. `cmake-build.ps1` loads the right Visual Studio
environment for each preset; all three program variants, libraries only:

```
powershell -File ..\YurbaHTML\cmake\cmake-build.ps1 -Preset x64-release,x64-lite,x86-lite -Target yurba_libs
```

`yurba_libs` builds `yurba-embed`, `yurba-embed-client` and `yurba-embed-dll`.

Every preset uses the DLL release CRT ([`/MD`](https://learn.microsoft.com/en-us/cpp/build/reference/md-mt-ld-use-run-time-library),
in Debug too) and C++23; a program that links the static libraries uses the same CRT. The build copies the CRT DLLs
(`vcruntime140*.dll`, `msvcp140*.dll`, from Visual Studio's redist folder) into `dist\<preset>` next to the programs
and `yurba-embed.dll`.

| Output | Where |
| --- | --- |
| `yurba-embed.lib`, `yurba-embed-client.lib` (debug information inside, `/Z7`), `yurba-embed-dll.lib` (the DLL's import library), `YurbaEmbedConfig.cmake` | `build\<preset>` |
| `yurba-embed.dll`, its [snapshot file](https://github.com/Yurba-Studio/yurba-html-js/blob/main/docs/02-building.md#the-snapshot-file) `yurba-embed.snapshot.bin` and the CRT DLLs | `dist\<preset>` |
| the [samples](06-samples.md) `yurba-embed-d3d11`, `-d3d12`, `-vulkan`, `-d3d11-client` (x64 only) | `dist\<preset>` |
| the [tests](05-testing.md) `embed_test`, `embed_c_test` (x64 only), `embed_client_test` | `dist\<preset>` |

The DLL is built for Win32 too: a launcher that keeps the engine beside itself needs one DLL per architecture of
the programs it starts.

## The SDK

`tools/pack-sdk.ps1` packs what a program needs to use the engine without building it into
`dist\sdk\YurbaEmbed-sdk-<yyyy.MM.dd>-api<C API version>.zip` (about 20 MB). Build the presets first; the default is
`x64-release`, and `-Presets x64-release,x86-lite` adds the x86 DLL.

| Folder | What |
| --- | --- |
| `include` | `yurba/embed/client.h`, `yurba/embed/c.h`, `yurba/embed/json.h` |
| `lib\<cpu>` | `yurba-embed-client.lib`, `yurba-embed-dll.lib` |
| `bin\<cpu>` | `yurba-embed.dll`, `yurba-embed.snapshot.bin`, the CRT DLLs (`vcruntime140*.dll`, `msvcp140*.dll`); `libEGL.dll` and `libGLESv2.dll` from `deps\angle` (x64) |
| `cmake` | `YurbaEmbedConfig.cmake` from `sdk/cmake`: imported `yurba-embed-client` and `yurba-embed-c`, `yurba_embed_copy_runtime(<target>)` |
| `samples` | the Direct3D 11 sample over the DLL and its page, with `sdk/samples/CMakeLists.txt` |

The zip also holds `sdk/README.md`, `LICENSE` and `THIRD_PARTY_NOTICES.txt`. The static `yurba-embed` is built from
source only.

## Using it from another CMake project

Import a build as a package and link one target; the libraries below it come with it:

```cmake
find_package(YurbaEmbed CONFIG REQUIRED PATHS path/to/YurbaEmbed/build/x64-release NO_DEFAULT_PATH)
target_link_libraries(game PRIVATE yurba-embed)          # or yurba-embed-client, never both
```

From the SDK:

```cmake
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
find_package(YurbaEmbed CONFIG REQUIRED PATHS path/to/sdk NO_DEFAULT_PATH)
target_link_libraries(game PRIVATE yurba-embed-client)   # C: yurba-embed-c
yurba_embed_copy_runtime(game)                           # the files of bin\<cpu> next to the exe
```

Without CMake, `yurba-embed` needs every library under it: `yurba-html-devtools.lib` (unless built with
`YURBA_EMBED_DEVTOOLS=OFF`); `yurba-html-net.lib`,
`curl.lib`, `nghttp2.lib`, `zstd.lib`; `yurba-html-js.lib`, `ssl.lib` and `crypto.lib` (BoringSSL),
V8's `v8_monolith.lib`; `yurba-html-render.lib`; `yurba-display.lib`, `yurba-display-d3d11.lib` and `yurba-display-d2d.lib`;
`yurba-html.lib`, `lexbor.lib`, `ada.lib`, `zlib.lib`, `woff2.lib`, `brotli.lib`; `yurba-svg.lib`. `yurba/embed/curl.h` includes
YurbaHTML-Net's `yurba/html/net/curl.h`, so a program that uses it also needs that include folder. A C program links
`yurba-embed-dll.lib` and defines `YURBA_EMBED_DLL`, so the functions are declared `dllimport`.

Ship next to the program:

- `yurba-embed.dll`, for the C API or `yurba-embed-client`;
- `yurba-embed.snapshot.bin`, in the folder of the DLL: the first start is faster and takes less memory with it;
- the CRT DLLs from `dist\<preset>` (or the SDK's `bin\<cpu>`);
- `libEGL.dll` and `libGLESv2.dll` from `deps\angle`, for WebGL.

Next: [API](03-api.md).
