# Architecture

## The pieces

```mermaid
flowchart TD
    V["view (owned by the program's thread)"]
    V --> P["page<br/>yurba::html::render::container (drawing, fonts, media)<br/>+ yurba::html::js::host (scripts' window to the world)"]
    P --> D["yurba::html::document"]
    P --> J["yurba::html::js::engine<br/>(+ one engine per iframe, sharing the page's V8 runtime)"]
    P --> O["frames, images, downloads, file choosers, devtools link"]
    V --> TS["tile_scene: yurba::html::render::tile_store, the kept tiles of the page"]
    V --> RW["raster_worker: replays display lists into tiles on its own thread<br/>(unless raster_thread = false)"]
    V --> OUT["output: the program's texture, shared textures + fences, or memory"]
    V --> DI["dispatch: forwards engine callbacks to the view_client,<br/>routes yurba.native to the bridge"]
    V --> RB["reply_box / task_box: answers and devtools work queued from other threads,<br/>run at the start of update()"]
```

A `page` is where the engine libraries meet: it derives from `yurba::html::render::container` (YurbaHTML-Render: drawing, text,
images, printing) and from `yurba::html::js::host` (YurbaHTML-JS: fetch, sockets, timers, file choosers, printing, messages to the
program). The program's `view_client` sits behind it. `yurba-embed.dll` wraps the same views behind the C API, and
`yurba-embed-client` wraps that API back into C++.

## Source layout

```
include/yurba/embed/embed.h    the C++ API: settings, initialize, view, view_client, output, accessibility, printing
include/yurba/embed/bridge.h   bridge, call, reply: C++ functions for pages
include/yurba/embed/json.h     embed::json and embed::error (src/json.cpp, built into yurba-embed and the client)
include/yurba/embed/curl.h     curl_transport() over YurbaHTML-Net
include/yurba/embed/c.h        the C API (src/c_api.cpp, yurba-embed.dll)
include/yurba/embed/client.h   the C++ interface over the DLL (src/client.cpp, yurba-embed-client)
src/embed.cpp                  initialization, the view's calls, devtools, remote debugging
src/embed_page.h, embed_view.h, embed_util.h   the page and its tiles, view::impl, shared helpers
src/embed_page.cpp, embed_frames.cpp   the page: loading, network, clipboard, console and media; iframes
src/embed_render.cpp, embed_bridge.cpp   drawing and output textures; the bridge and its replies
src/embed_input.cpp, embed_a11y.cpp, embed_print.cpp   input, a view's accessibility calls, printing
src/a11y.*                     the accessibility tree built from the DOM
src/origin.h                   a page URL's origin for bridge::trust, shared by the engine and the client
samples/                       the output samples, one page and one window helper (common.h)
sdk/                           the SDK's README, CMake config and sample CMakeLists.txt
tools/pack-sdk.ps1             packs the SDK
tests/                         embed_test, embed_c_test (with embed_c_header.c), embed_client_test
```

## Threads

- **The view's thread** is the thread that created the view. Every `view` call and every `view_client` callback
  happens on it, inside `update()`, except `load_resource` (loading threads, font loads and workers call it too) and
  `on_select_popup` (from the input call).
- **A loading thread per navigation** fetches the document, parses it, makes its script engine, runs the
  parser-inserted scripts and does the first layout, then marks the page ready and calls `on_wake`. The next
  `update()` moves the engine to the view's thread (`attach_thread`) and shows the page, so a frame never waits for
  the network or for a page's first scripts.
- **The network thread** (YurbaHTML-Net) runs every request; answers are queued for the page.
- **The raster thread** draws tiles from display lists recorded on the view's thread.
- **Workers** run on their own threads with their own V8 isolates.

## One `update()`

1. Run queued answers (`respond` from other threads, deferred bridge replies) and devtools tasks.
2. If a new page is ready, swap it in.
3. Deliver finished downloads and images, run script tasks (`engine::run_tasks`), animation events and
   `requestAnimationFrame` callbacks.
4. Lay out (`document::render`) if anything changed, collect paint damage, schedule tile work.
5. Handle navigations the page asked for (through `on_navigate`).
6. Return true if the picture changed.

## Rendering and output

The view draws with the engine's Direct3D 11 device (through [Direct2D](https://learn.microsoft.com/en-us/windows/win32/direct2d/direct2d-portal)) into tiles, and composes the visible
tiles into a frame when the program asks. The tiles of one paint reach the screen together. The developer tools
highlight is drawn while composing, so no tile is repainted for it.

- `render(ID3D11Texture2D*)`: a texture on the engine's device gets the frame directly. A texture of another device
  gets it through a shared texture with a keyed mutex, copied on the program's immediate context (so `render()` is
  called where the program draws); a device on another adapter gets it through memory (`UpdateSubresource`), slower.
  The view marks the texture that holds its picture with private data, so a new texture (also one at the old one's
  address) gets a full copy; it keeps no reference to the program's texture. The shared texture opened on the
  program's device keeps that device alive until a texture of another device comes, the view's size changes, the
  device is removed or the view is destroyed.
- `render_shared(shared_frame&)`: two NT-shared textures and two shared [`ID3D11Fence`](https://learn.microsoft.com/en-us/windows/win32/api/d3d11_3/nn-d3d11_3-id3d11fence)s. The view signals
  `ready_fence` when a frame is complete; the program signals `release_fence` with the value of the newest frame it
  has shown, and the view reuses the other texture only after that (checked with `GetCompletedValue`, never a CPU
  wait). Both sides are on the same adapter (`settings::adapter_luid`).
- `picture()`: after `set_device`, the frame is composed into a bitmap of the view on the program's device, and the
  changed rectangles are copied into the texture the program samples in one submission (YurbaDisplay's
  `draw::shared_picture`).
- `render(void* bgra, int stride[, changed])`: premultiplied BGRA into memory, optionally with the changed boxes.

## The bridge

`window.yurba` (YurbaHTML-JS's `25-embed.js`) exists only in embedded views. `yurba.send` and `yurba.request` arrive as
`on_message` and `on_request` (and the `_from` forms with the page or frame URL). `yurba.native.a.b(...)` is a
`Proxy` that sends the request type `"yurba.native"` with `{name, args}`; the view's dispatch routes it to the
`embed::bridge`, which looks up the handler given to `expose("a.b", fn)`, converts arguments and results through
`embed::json` (binary data as `Uint8Array`), and resolves or rejects the page's promise. Deferred answers
(`call::defer()` → `reply`) can come from any thread; they are queued and delivered at the start of the next
`update()`, with an `on_wake`.

## Pages, frames and files

- Pages loaded from `https:` (and their `about:blank` frames) cannot read local files; `file:` pages can.
- `<iframe>`s are separate documents with their own engines on the parent's V8 runtime, so same-origin
  `contentDocument` works. Mouse, wheel and keys go to the frame under the cursor.
- `<select>` asks the program (`on_select_popup` → `select_option(index)`) or draws its list inside the page.
- `<input type=file>` asks `on_choose_files`; drag and drop from other programs comes in through `view::drag`.

## The accessibility tree

The tree is built from the DOM: [WAI-ARIA](https://www.w3.org/TR/wai-aria/) roles (explicit, and the implicit HTML roles), accessible names
(`aria-labelledby`, `aria-label`, labels, `alt`, button values, `legend`, `caption`, content for named-by-content
roles, `title`, `placeholder`), states and values, and boxes in view pixels including ancestor transforms. Hidden
content and containers without a role or a name are left out, and their children move up. Frames are document nodes
with their own nodes. Live regions are compared between builds to make the announcements. Text access works in UTF-16
offsets over the page text in reading order, for fields and documents.

Next: [Testing](05-testing.md).
