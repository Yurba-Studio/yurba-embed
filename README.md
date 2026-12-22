# YurbaEmbed

Web pages as the interface of a game or a program on Windows: HTML, CSS and JavaScript rendered into the program's
texture, with input, messages and C++ functions for the page

[Documentation](docs/index.md) ⋅ [Getting started](docs/01-start.md) ⋅ [Building](docs/02-building.md) ⋅ [API](docs/03-api.md)

```cpp
#include <yurba/embed/embed.h>
namespace embed = yurba::embed;

embed::initialize();
auto view = embed::view::create({.width = 1920, .height = 1080}, &client);
view->load("https://ui.game/menu.html");               // client.load_resource serves it from the program's files
view->expose("inventory.get", [&](const embed::json&) { return embed::json(player.gold); });

// every frame, on the thread that made the view:
if(view->update())
    view->render(ui_texture);   // ID3D11Texture2D, B8G8R8A8_UNORM; draw it with blend ONE / INV_SRC_ALPHA
```

## What it has

- **Views**: a page of any size and scale, loaded from a URL, a local path or HTML text; every URL goes to the
  program first (`load_resource`), so `https://ui.game/...` comes from the program's packs. Pages load on a loading
  thread: a frame never waits for the network or a page's first scripts.
- **Output**: into the program's Direct3D 11 texture, into two shared textures with fences for Vulkan, Direct3D 12
  and OpenGL, or into memory with the changed boxes; transparent where the page is; `idle_ms()` for programs that
  sleep between frames; the engine's own device for a program that owns its window.
- **Input**: mouse, wheel, keys, text and the IME caret; a hit test that tells interface from the scene behind it;
  page-drawn title bars (`app-region`); `<select>` lists drawn by the program; drag and drop from other programs; file
  choosers.
- **Page and program**: `yurba.send` and `yurba.request` to the program, `view::send` and `eval` to the page, C++
  functions called as `await yurba.native.<name>()` with JSON and binary arguments, answered now or later from any
  thread, trusted only from given origins.
- **Accessibility**: a tree from the DOM with roles, names, states and boxes, actions, text in reading order with
  character boxes, live-region announcements.
- **Developer tools** in a second view, and the DevTools remote protocol for tests; `YURBA_EMBED_DEVTOOLS=OFF` leaves
  both out of a shipped build.
- **Printing**: printers, the Windows print dialog, PDF files.
- **Network and storage**: any HTTP transport the program plugs in (curl with HTTP/2 is ready), an HTTP disk cache,
  localStorage and IndexedDB on disk.
- **Other languages**: a C API in `yurba-embed.dll`, the C++ interface over that DLL, and an SDK zip with the DLL, the
  headers, a CMake config and a sample.

A C++ program links `yurba-embed` (the whole engine, static) or `yurba-embed-client` (about a megabyte, with the
engine in `yurba-embed.dll` next to it); other languages call `yurba-embed.dll` through `yurba/embed/c.h`.

## Build and test

```
cmake --preset x64-release
cmake --build --preset x64-release
cd dist\x64-release
.\embed_test.exe
.\embed_c_test.exe
.\embed_client_test.exe
```
