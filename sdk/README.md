# YurbaEmbed SDK

Web pages as the interface of a game or a program, with the engine prebuilt as `yurba-embed.dll` and used through a
small C++ library or a C API

```cpp
#include <yurba/embed/client.h>
namespace embed = yurba::embed;

embed::load_engine(exe_dir + L"\\yurba-embed.dll");   // a full path, before initialize()
embed::initialize();
auto view = embed::view::create({.width = 1920, .height = 1080}, &client);
view->load("https://ui.game/menu.html");
// every frame: if(view->update()) view->render(texture);
```

## What it has

| Folder | What |
| --- | --- |
| `include` | `yurba/embed/client.h` (C++), `yurba/embed/c.h` (C), `yurba/embed/json.h` |
| `lib\<cpu>` | `yurba-embed-client.lib` (C++ over the DLL), `yurba-embed-dll.lib` (the DLL's import library) |
| `bin\<cpu>` | `yurba-embed.dll` and `yurba-embed.snapshot.bin` (keep them together: a faster first start); the CRT DLLs (`vcruntime140*.dll`, `msvcp140*.dll`); `libEGL.dll` and `libGLESv2.dll` for WebGL (x64) |
| `cmake` | `YurbaEmbedConfig.cmake` for `find_package` |
| `samples` | the Direct3D 11 sample and its page |

## Requirements

| Name | Version | Where |
| --- | --- | --- |
| Windows | 10 or 11 | |
| Visual Studio | 2026 (MSVC v145) or newer, with "Desktop development with C++" | https://visualstudio.microsoft.com/ |

`yurba-embed-client.lib` is built with the DLL release CRT ([`/MD`](https://learn.microsoft.com/en-us/cpp/build/reference/md-mt-ld-use-run-time-library)) and C++23, so a program that links it
builds with `/MD` too.

## Build and run the sample

From a Visual Studio x64 developer prompt in `samples`:

```
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
build\yurba-embed-d3d11.exe
```

## Using it from a CMake project

```cmake
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
find_package(YurbaEmbed CONFIG REQUIRED PATHS C:/sdk/YurbaEmbed NO_DEFAULT_PATH)
target_link_libraries(game PRIVATE yurba-embed-client)   # C and other languages: yurba-embed-c
yurba_embed_copy_runtime(game)                           # the DLLs of bin\<cpu> next to the exe
```

Ship the DLLs from `bin\<cpu>` next to the program, with `LICENSE` and `THIRD_PARTY_NOTICES.txt`. The documentation
and the engine's source are in the YurbaEmbed repository (`docs`).
