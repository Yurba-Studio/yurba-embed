# API

Namespace `yurba::embed`. A view and its `view_client` callbacks belong to the thread that created the view, except
where a section says otherwise.

| Header | What |
| --- | --- |
| `yurba/embed/embed.h` | settings, views, input, output, accessibility, developer tools, printing |
| `yurba/embed/bridge.h` | C++ functions for pages: `bridge`, `call`, `reply` |
| `yurba/embed/json.h` | `embed::json`, the value the bridge passes around |
| `yurba/embed/curl.h` | `curl_transport()`, the ready network |
| `yurba/embed/client.h` | the same interface over `yurba-embed.dll` ([the client library](#the-client-library)) |
| `yurba/embed/c.h` | [the C API](#the-c-api) of `yurba-embed.dll` |

`yurba/embed/embed.h`, `yurba/embed/bridge.h` and `yurba/embed/curl.h` are the old names: they include the new
headers and alias `yurba::html::embed` to `yurba::embed`.

## Process setup

```cpp
embed::settings s;
s.jit = true;                          // false: V8 --jitless at run time
s.transport = embed::curl_transport(); // null: no network (only load_resource and local files)
s.cache_dir = L"...\\Cache";           // empty: no HTTP disk cache
s.storage_dir = L"...\\Storage";       // localStorage, IndexedDB, compiled scripts; empty: in memory only
s.adapter_luid = 0;                    // the GPU to use; render_shared needs the program's GPU
s.device = nullptr;                    // the program's Direct3D 12 or Vulkan device, see The program's device
embed::initialize(s);                  // once, before any view, from any thread
// ...
embed::shutdown();                     // at exit, after every view is destroyed
```

`initialize` returns false if the engine can't start; after `shutdown` it may be called again. `adapter_luid` is
`(HighPart << 32) | LowPart`, 0 for the default adapter; `embed::adapter_luid()` returns the adapter in use (0
before `initialize`).

`settings::transport` takes any `yurba::html::net::transport` (YurbaHTML-Net's `yurba/html/net/transport.h`): one HTTP exchange or WebSocket
at a time, while cookies, cache, redirects and headers stay in the engine. `embed::curl_transport()` is the ready one
(curl with BoringSSL, HTTP/2); a closed platform plugs in its own.

## The engine's device

| Call | What it does |
| --- | --- |
| `ID3D11Device* d3d_device()` | The engine's Direct3D 11 device, with a reference; null before `initialize`, a new one after a device loss. |
| `device_lock` | Held while the program uses the device's immediate context: Direct2D uses it from other threads. |
| `trim_gpu()` | Gives the driver back the GPU memory the engine can rebuild (a few MB), for when no view is on screen. |
| `view::trim_memory()` | Collects the page's JavaScript garbage, calls `trim_gpu()` and gives the freed heap back to Windows. Takes tens of milliseconds: call it on a loading screen. |

A program that owns its window should make its swap chain and textures on `d3d_device()`: `render(texture)` then
draws straight into the texture. A texture of another device gets the picture through a shared copy, and the second
device holds ~40 MB of driver memory more (on a hybrid laptop, also the other GPU's driver). Copy and `Present` only
while a `device_lock` lives.

## Views

```cpp
embed::view_options o;
auto view = embed::view::create(o, &client);
view->load("https://ui.game/menu.html");               // a URL, a local path or the HTML text itself
view->load_html("<h1>Hi</h1>", "https://ui.game/");     // base URL for relative links, this one by default
view->resize(w, h, scale);                              // scale 0: keep
```

| `view_options` | Default | Meaning |
| --- | --- | --- |
| `width`, `height` | 1280, 720 | device pixels |
| `scale` | 1 | device pixels per CSS pixel |
| `transparent` | true | false: white where the page has no background |
| `raster_thread` | true | false draws tiles on the view's thread, for programs that must not start threads |

State: `url()`, `title()`, `loading()`, `width()`, `height()`.

## `view_client`

| Callback | When |
| --- | --- |
| `load_resource(url, data, mime)` | First for every URL; true serves it, false falls back to the network or disk. Called from several threads. |
| `on_loaded(url, error)`, `on_title`, `on_cursor`, `on_console(level, text)` | Page state; level 0 log, 1 info, 2 warn, 3 error, 4 debug. |
| `on_message(type, json)`, `on_message_from(page_url, ...)` | `yurba.send`; `json` is empty for `undefined`. |
| `on_request(id, type, json)`, `on_request_from(page_url, ...)` | `yurba.request`; return true and answer with `respond` or `reject`; false rejects with "no handler". |
| `on_navigate(url)` | False refuses a navigation, for example to open it in a browser. |
| `on_select_popup(popup)` | True shows the program's own `<select>` list; answer with `select_option(index)`. |
| `on_choose_files(request, done)` | `<input type=file>`; call `done(paths)` now or later, from any thread. |
| `on_print()` | `window.print()`. |
| `on_devtools_command(cmd, arg)` | From a tools view: `"close"`, `"dock"`, `"menu"`. |
| `on_wake()` | Any thread: `update()` has work. |

Callbacks run on the view's thread inside `update()`, except `load_resource` (loading threads, font loads and workers
call it too, so it is thread-safe) and `on_select_popup` (called from the input call that opened the list). After the
view is destroyed the client gets no more calls, also when a loading thread was inside `load_resource`.

`page_url` in the `_from` forms is the sender's URL, or the parent's for an `about:blank` or `srcdoc` frame. The
default `_from` callbacks call the plain ones.

## The frame loop

| Call | What it does |
| --- | --- |
| `bool update()` | Runs everything due; true if the picture changed. While a video plays, every frame changes it. |
| `int idle_ms()` | How long `update()` may be skipped: 0 while anything moves (animations, `requestAnimationFrame`, video, loading, tiles), else the time to the next timer or caret blink, at most 250 ms. |
| `bool render(ID3D11Texture2D*)` | Composes into the program's texture (`B8G8R8A8_UNORM`, view size) on its immediate-context thread. |
| `std::shared_ptr<display::gpu::texture> picture()` | The picture on [the program's device](#the-programs-device). |
| `bool render_shared(shared_frame&)` | Hands the picture to Vulkan, Direct3D 12 or OpenGL: [shared textures](#shared-textures). |
| `bool render(void* bgra, int stride)` | Premultiplied BGRA into memory, top row first, `stride >= 4 * width`. |
| `bool render(void* bgra, int stride, std::vector<rect>& changed)` | The same, writing only what changed since the last call, and the changed boxes. |

Pass the same texture or buffer each time: a new texture gets a full copy. A program that sleeps between frames waits
for `on_wake` and `idle_ms()`; input and `on_wake` need an `update()` at once.

## The program's device

A program that renders through YurbaDisplay's `display::gpu::device` on Direct3D 12 or Vulkan lets the engine draw on that
device. The engine records its own commands and draws into its own textures, and makes no Direct3D 11 device until a
video plays.

```cpp
embed::set_device(device);             // or settings::device
// every frame
view->update();
if(auto p = view->picture(); p && p != shown)
{
    shown = p;
    texture = device->view_of(p);      // premultiplied B8G8R8A8, for sampling
}
```

- `picture()` returns null until the first picture, and another texture after a resize or a device change.
- Call `set_device` on the thread of the program's rendering and the views, between `update()` calls, again for each new device, and with null to
  leave it. The old device may be destroyed afterwards.
- `set_device` returns false on Direct3D 11 or when the device can't be shared; the engine then draws on its own
  device, and `picture()` returns null.
- The other `render` calls work as well; `render(ID3D11Texture2D*)` and `render_shared` make the Direct3D 11 device.

## Shared textures

`render_shared` hands the picture over through two NT-shared textures and two shared fences.

```cpp
embed::shared_frame f;
view->update();
view->render_shared(f);                // true: a new picture
if(f.generation != opened) reopen(f);  // texture[0..1], ready_fence, release_fence: NT handles owned by the view
if(f.ready)
{
    // on the program's GPU: wait until ready_fence >= f.ready, draw texture[f.index] (premultiplied alpha),
    // then signal release_fence = f.ready
}
```

Call it every frame. `f.ready` 0 means no picture yet; the textures are `B8G8R8A8_UNORM`, view-sized, premultiplied.

- One GPU: pass the program's adapter LUID in `settings::adapter_luid` ([`VkPhysicalDeviceIDProperties::deviceLUID`](https://registry.khronos.org/vulkan/specs/latest/man/html/VkPhysicalDeviceIDProperties.html),
  [`ID3D12Device::GetAdapterLuid`](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12device-getadapterluid)) or make the device on `embed::adapter_luid()`.
- Reopen the handles when `generation` changes (first frame, resize, device loss); the view closes them.
- Vulkan: import the textures as `VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT` memory (dedicated allocation,
  `VK_FORMAT_B8G8R8A8_UNORM`) and the fences as timeline semaphores with
  `VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_D3D12_FENCE_BIT` (Vulkan 1.2, [`VK_KHR_external_memory_win32`](https://registry.khronos.org/vulkan/specs/latest/man/html/VK_KHR_external_memory_win32.html),
  [`VK_KHR_external_semaphore_win32`](https://registry.khronos.org/vulkan/specs/latest/man/html/VK_KHR_external_semaphore_win32.html)); take the image from `VK_QUEUE_FAMILY_EXTERNAL` and give it back with barriers.
- Direct3D 12: [`ID3D12Device::OpenSharedHandle`](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12device-opensharedhandle) for textures and fences, `queue->Wait` and `queue->Signal`.
- OpenGL: [`GL_EXT_memory_object_win32`](https://registry.khronos.org/OpenGL/extensions/EXT/EXT_external_objects_win32.txt) (`GL_HANDLE_TYPE_D3D11_IMAGE_EXT`) and `GL_EXT_semaphore_win32`
  (`GL_HANDLE_TYPE_D3D12_FENCE_EXT`).
- Windows 10 1703 or later; on older systems `generation` stays 0: use `render(bgra)`.

The Direct3D 12 and Vulkan [samples](06-samples.md) show the whole exchange.

## Input

```cpp
view->mouse_move(x, y);  view->mouse_down(x, y, embed::mouse_button::left);  view->mouse_up(x, y);
view->mouse_wheel(x, y, delta_y, delta_x);  view->mouse_leave();
bool taken = view->key_down({vk, "", ctrl, shift, alt});   // true: the page took it (a text field...)
view->key_up(k);  view->char_input(U'ё');  view->set_focus(true);
bool ui = view->hit_test(x, y);       // interface under the point; if not, the click goes to the world
int cx, cy, cw, ch; view->caret_rect(cx, cy, cw, ch);   // place the IME candidate window here
bool title = view->drag_region(x, y); // inside app-region: drag (a page-drawn title bar)
```

Coordinates are view device pixels. Wheel deltas are CSS pixels, positive down and right; a wheel notch is about 100.
`key::vk` is the Windows virtual key and `key::name` is `KeyboardEvent.key`, derived from `vk` when empty.
`char_input` takes UTF-16 units as [`WM_CHAR`](https://learn.microsoft.com/en-us/windows/win32/inputdev/wm-char) gives them; IME composition is shown by the IME window and the final
text arrives as `char_input`. In `drag_region`, controls and links are no-drag by default, and frames never drag.

A `<select>` draws its list inside the page, or, when `on_select_popup` returns true, asks the program: the
`select_popup` has the option labels, which are disabled, the selected index and the box in view device pixels; answer
with `select_option(index)`, `-1` if the list was closed.

`view::drag(drag_type::enter|over|leave|drop, x, y, {paths, text})` passes an OS drag (as an [`IDropTarget`](https://learn.microsoft.com/en-us/windows/win32/api/oleidl/nn-oleidl-idroptarget) gets it)
to the page, which sees standard drag events with a `DataTransfer`. Pass the data on enter and drop. The return value
is the accepted `drop_effect`, for the cursor (`none` if no element took it). `on_choose_files` receives `multiple`,
`directory` (`webkitdirectory`), `accept` and a file-dialog filter (`patterns`, empty for any file); `done` takes
UTF-8 paths, empty if cancelled.

## Messages

```cpp
view->send("score", "120");                 // yurba.on('score', ...)
view->respond(id, "true");  view->reject(id, "no money");
view->eval("document.body.classList.add('paused')");
```

JSON `""` means `undefined`. `respond` and `reject` answer an `on_request`; ids from a page that is gone are ignored.

In the page:

```js
yurba.send('buy', { item: 42 });                 // -> on_message("buy", "{\"item\":42}")
const ok = await yurba.request('pay', 100);      // -> on_request(id, "pay", "100")
yurba.on('score', (n) => { /* ... */ });         // <- view->send("score", "120")
const inv = await yurba.native.inventory.get();  // a C++ function given to view->expose
```

## C++ functions for pages

`yurba/embed/bridge.h`:

```cpp
view->expose("inventory.get", [&](const embed::json& args) {
    return embed::json::object({{"gold", player.gold}, {"items", player.item_names()}});
});
view->expose("save", [](const embed::json& args, embed::call& c) {
    embed::reply r = c.defer();                                // answer later, from any thread
    std::thread([r, slot = args[0].integer()] { r.resolve(save_game(slot)); }).detach();
});
```

The page calls them as `await yurba.native.inventory.get()` and `await yurba.native.save(1)`.

- Handlers take `(const json&)`, `(const json&, call&)` or nothing, and return `json`, a number, a string, `bool`, or
  `void` (`undefined` in the page). They run on the view's thread inside `update()`; add and remove them on that thread.
- A thrown exception rejects the page's promise with its text.
- `call::defer()` returns a `reply`, answered once with `resolve` or `reject` from any thread; a reply dropped
  unanswered rejects the call. `call::source` is the view and `call::page_url` the calling page.
- One `embed::bridge` can serve several views (`view::set_bridge`). `bridge::trust("https://ui.game")` accepts calls
  only from those origins; without it every page in the view may call.
- `bridge::unexpose("fs.*")` removes a whole module, `unexpose("a.b")` one function.
- `yurba.native` requests go to the bridge; other `yurba.request` types go to `on_request`.

## `embed::json`

`yurba/embed/json.h`: null, boolean, number, string, array or object, with objects kept in insertion order.

- Build with constructors (`json(42)`, `json("text")`), `json::array(...)`, `json::object({...})`,
  `json::bytes(data, size)`; parse with `json::parse(text, &ok)` (malformed text gives null) and write with `dump()`.
- Read with `boolean()`, `number()`, `integer()`, `int64()`, `str()`, `bytes()`: each takes a default for a value of
  another type. `j["key"]` and `j[0]` read missing members as null.
- Binary data is `{"$bytes": "<base64>"}`, a `Uint8Array` in the page.

## Accessibility

| Call | What it does |
| --- | --- |
| `accessibility_tree(out)` | `a11y_node`s: role, name, value, states, box in view pixels, children (indices in the tree); `out[0]` is the document. A node's `id` is stable while its element lives. |
| `accessibility_version()` | Changes when the tree may have changed. |
| `accessibility_focus()`, `accessibility_hit(x, y)` | The focused node (also inside frames), the node at a point; 0 if none. |
| `accessibility_action(id, action, value)` | `focus`, `invoke` (a real click at the centre after scrolling), `toggle`, `set_value` (typed, fires `input`), `select`, `expand`, `collapse`, `scroll_into_view`. |
| `accessibility_announcements(out)` | What live regions said since the previous `accessibility_tree` call: appended text, replaced text, new alerts. |
| `accessibility_text(id, out)` | The node's text in reading order (a field's value, a password as dots), with the selection, the caret and editability. |
| `accessibility_text_rects`, `_offset_at`, `_node`, `_range`, `_select` | Character boxes (one per line; an empty range gives the caret), the offset at a point, the node owning a character, a child's range, selecting text. Offsets are UTF-16. |

How the tree is built is in [Architecture](04-architecture.md#the-accessibility-tree).

## Developer tools

```cpp
auto tools = embed::view::create(opt, &tools_client);  // a second view: a debug window, another texture...
ui_view->open_devtools(*tools, /*dark*/ false);        // tools loads the inspector and inspects ui_view
ui_view->close_devtools();
```

The tools are in English; the third argument `"ru"` or `"uk"` opens them in Russian or Ukrainian.

Both views live on one thread and both need `update()`. Closing either view ends the session; `devtools_open()` tells
whether one runs. The inspect mode takes the inspected view's mouse. The console shows the messages logged before the
tools opened (the last 1000), and the Network panel also shows files served through `load_resource`. The tools view
sends `"close"`, `"dock"` and `"menu"` to its client's `on_devtools_command`; answer `"menu"` with
`devtools_menu_choice(menu_id, item_id)` on the tools view, `item_id` 0 when the menu was closed.

`embed::start_remote_debugging(port)` serves every view over the [DevTools protocol](https://chromedevtools.github.io/devtools-protocol/) on `127.0.0.1` (port 0: any free
port; returns the port, 0 on failure); commands run inside each view's `update()`. Any local program can then control
the views, so it is for development builds and tests. A build with `YURBA_EMBED_DEVTOOLS=OFF` has neither
([Building](02-building.md)).

## Printing

```cpp
embed::print_options o;
o.headers = true;
view->print(o);                          // the default printer
view->print_dialog(hwnd, o);             // the Windows print dialog first
view->print_to_pdf(L"D:\\invoice.pdf", o);
int sheets = view->print_page_count(o);
auto list = embed::printers(&default_name);
std::wstring pdf = embed::pdf_printer(); // "Microsoft Print to PDF" under its localised name
```

| `print_options` | Default | Meaning |
| --- | --- | --- |
| `paper_w`, `paper_h` | 0 | millimetres; 0 is the printer's paper |
| `margin_left`, `_top`, `_right`, `_bottom` | 10 | millimetres |
| `zoom` | 1 | 0.1 to 2 |
| `backgrounds`, `headers`, `color` | false, false, true | |
| `pages` | all | 1-based inclusive ranges |
| `title` | the page's title | |
| `printer` | the default printer | |

Printing runs on the view's thread for as long as the driver needs; meanwhile the page is laid out for paper and
scripts get `beforeprint` and `afterprint`. `print_dialog` returns false if the user cancelled. `print_to_pdf`
returns false if "Microsoft Print to PDF" is missing (`pdf_printer()` is then empty); it waits until the spooler has
written the file, and the folder must be writable by the print service (`%TEMP%` and Documents are, an app's
`%APPDATA%` folder is not).

## The C API

`yurba-embed.dll` (`yurba/embed/c.h`) is for any language that calls C functions: C#, Rust, Zig, Go, Python, Godot
GDExtension. Strings are UTF-8. A C or C++ program links `yurba-embed-dll.lib` and defines `YURBA_EMBED_DLL`; other
languages load the DLL by name. The header also compiles as C.

```c
ye_initialize("{\"jit\":true,\"network\":true,\"cache_dir\":\"...\",\"storage_dir\":\"...\"}");
ye_view* v = ye_view_create(1280, 720, 1.0f, /*transparent*/ 1);
ye_view_serve_folder(v, "https://ui.game/", "C:/Game/ui");   // a URL ending in "/" reads index.html
ye_view_load(v, "https://ui.game/index.html");

for(;;)                                   // every frame
{
    if(ye_view_update(v))                 // 1: the picture changed
        ye_view_render_bgra(v, pixels, stride);   // or ye_view_render_d3d11(v, texture)
    ye_event e;
    while(ye_view_poll_event(v, &e))
    {
        if(e.type == YE_EVENT_REQUEST) ye_view_respond(v, e.id, "{\"ok\":true}");
        /* YE_EVENT_MESSAGE, _LOADED, _TITLE, _CURSOR, _CONSOLE, _NAVIGATE, _PRINT, _CHOOSE_FILES */
    }
}
ye_view_destroy(v);
ye_shutdown();
```

A view belongs to the thread that calls `ye_view_update`. Rendering into a Direct3D 11 texture may run on the
render thread, because each view has its own lock; that thread stops before `ye_view_destroy`. `ye_view_respond`,
`ye_view_reject` and `ye_view_choose_files_answer` may come from any thread; their answers are delivered at the next
update.

| Group | Functions |
| --- | --- |
| Process | `ye_api_version` (compare with `YE_API_VERSION`, now 6), `ye_initialize(settings_json)` (`jit`, `network`, `cache_dir`, `storage_dir`, `adapter_luid` as a number or `"0x..."`), `ye_shutdown`, `ye_adapter_luid`, `ye_texture_adapter_luid(texture)`, `ye_d3d_device`, `ye_device_enter`, `ye_device_leave` |
| View | `ye_view_create`, `ye_view_destroy`, `ye_view_load`, `ye_view_load_html`, `ye_view_resize`, `ye_view_width`, `_height`, `_loading`, `_url`, `_title` |
| Files | `ye_view_serve_folder(v, prefix, folder)`: a folder served entirely in C++, with no foreign code on worker threads; `ye_view_set_resource_handler(v, fn, user)` with `ye_resource_set` for your own |
| Input | `ye_view_mouse_move`, `_down`, `_up`, `_wheel`, `_leave`, `ye_view_key_down`, `_up(vk, key, mods)`, `ye_view_char`, `ye_view_set_focus`, `ye_view_hit_test`, `ye_view_caret_rect` |
| Messages | `ye_view_send`, `ye_view_eval`, `ye_view_respond` (`NULL` result: `undefined`), `ye_view_reject` |
| Policy | `ye_view_set_navigation(v, allowed_prefixes_json)`, `ye_view_choose_files_answer(v, id, paths_json)` |
| Frames | `ye_view_update`, `ye_view_idle_ms`, `ye_view_set_wake_handler(v, fn, user)`, `ye_view_trim_memory`, `ye_view_render_bgra`, `ye_view_render_bgra_changed`, `ye_view_render_d3d11` |

- `ye_initialize` takes `NULL` for the defaults (`jit` and `network` on) and returns 0 if Direct2D or the script engine
  can't start. `ye_view_create` returns `NULL` before it.
- The strings of `ye_view_url` and `ye_view_title` stay valid until the next of those calls on the view.
- `ye_view_load_html` with a `NULL` base URL uses `https://ui.game/`; `ye_view_resize` with scale 0 keeps the scale.
- A resource handler is called on worker threads before served folders, is thread-safe and is never called inside a
  `ye_view_` call; it returns 1 after `ye_resource_set` (which copies the data), 0 to fall back.
- `ye_view_key_down` takes `KeyboardEvent.key` or `NULL` to derive it from `vk`, and `YE_MOD_CTRL`, `_SHIFT`, `_ALT`
  bits; it returns 1 if the page took the key. `ye_view_char` takes UTF-32, or UTF-16 units one by one.
- `ye_view_caret_rect(v, xywh)` fills x, y, width, height and returns 0 if no text field is focused.
- `ye_view_set_navigation` takes a JSON array of allowed URL prefixes, `NULL` for all; a refused URL arrives as
  `YE_EVENT_NAVIGATE`. `ye_view_choose_files_answer` takes a JSON array of paths, `NULL` or `[]` if cancelled.
- `ye_view_set_wake_handler` (API 3) is called on any thread when `ye_view_update` has new work, including an answer
  given on another thread; a host that sleeps for `ye_view_idle_ms` wakes its loop there and does not call the view
  from it. `ye_view_idle_ms` is 0 while such answers wait.
- `ye_d3d_device` (API 4) returns the engine's `ID3D11Device` with a reference: textures made on it get frames drawn
  straight into them by `ye_view_render_d3d11`. Use its immediate context only between `ye_device_enter` and
  `ye_device_leave` (they nest, per thread).
- `ye_view_render_bgra` writes the top row first, `stride >= 4 * width`. `ye_view_render_bgra_changed` fills up to
  `max_rects` boxes (more merge into one) and returns their number, -1 on failure.
- `ye_view_render_d3d11` takes a view-sized `B8G8R8A8_UNORM` or `_TYPELESS` texture, on its device's
  immediate-context thread.

### Events

Events are queued and polled with `ye_view_poll_event` rather than called back, which suits every language and is
safe under Unity's IL2CPP. The strings of an event are never `NULL` and stay valid until the next call on the view.

| Event | Fields |
| --- | --- |
| `YE_EVENT_MESSAGE` | `name` = type, `data` = JSON (empty for `undefined`) |
| `YE_EVENT_REQUEST` | `id`, `name` = type, `data` = JSON; answer with `ye_view_respond` or `ye_view_reject` |
| `YE_EVENT_LOADED` | `name` = URL, `data` = the error, empty on success |
| `YE_EVENT_TITLE`, `YE_EVENT_CURSOR` | `name` |
| `YE_EVENT_CONSOLE` | `name` = text, `number` = level (0 log, 1 info, 2 warn, 3 error, 4 debug) |
| `YE_EVENT_NAVIGATE` | `name` = the refused URL |
| `YE_EVENT_PRINT` | `window.print()` |
| `YE_EVENT_CHOOSE_FILES` | `id`, `data` = `{multiple, directory, accept, patterns}`; answer with `ye_view_choose_files_answer` |

`ye_view_event_origin(v)` (API 2) gives the origin (`"https://ui.game"`) of the page that sent the message or request
last polled, so a binding can tell its own page from a frame; it is `""` for the other events.

The C API has no `expose`. A page's `yurba.native.a.b(x, y)` arrives as a `YE_EVENT_REQUEST` with the type
`"yurba.native"` and the data `{"name": "a.b", "args": [x, y]}`. A binding keeps its own table of functions, calls the
one named, and answers with `ye_view_respond` (the result as JSON) or `ye_view_reject` (the error text). Binary data
travels as `{"$bytes": "<base64>"}` both ways.

## The client library

`yurba-embed-client` (`yurba/embed/client.h`) is the C API wrapped back into the C++ interface of `yurba/embed/embed.h`:
`view`, `view_client`, `json`, `expose`, `call::defer` and the rest, with the engine in `yurba-embed.dll`. A program
links a library of about a megabyte and keeps one DLL per architecture next to itself, so a launcher ships the engine
once for the several programs it starts.

```cpp
#include <yurba/embed/client.h>
namespace embed = yurba::embed;

if(!embed::load_engine(L"C:\\Games\\MyGame\\yurba-embed-x64.dll")) return;   // before initialize()
embed::settings s;
s.network = true;
embed::initialize(s);
// from here on it is the yurba/embed/embed.h code, unchanged
```

`yurba/embed/embed.h` and `yurba/embed/client.h` both declare `yurba::embed::view`: a program includes one of them.
`load_engine` takes a full path and refuses a DLL that is missing, of another architecture, or whose
`ye_api_version()` is older than the header; `engine_loaded()` tells whether one is loaded.

What differs, because the C API cannot carry it:

- No `render_shared`, `set_device`, `picture`, `trim_gpu`, printing, accessibility, devtools, select popups, drag and drop, `drag_region` or
  `start_remote_debugging`.
- `settings::transport` becomes `settings::network`: the DLL's own curl transport, off by default.
- `view_options::raster_thread` is ignored: the DLL always rasterizes on its own thread.
- `view::serve_folder(prefix, folder)` is added, as `ye_view_serve_folder`.
- Handlers and callbacks run inside `update()`, right after the engine's own update, so their answers reach the page
  with the next one.
- `page_url` in `on_message_from`, `on_request_from` and `call` is the sender's origin, not its full URL.
- `on_navigate` only reports a refusal and its answer is ignored: `load()` and `load_html()` allow the origin they
  load, and the DLL refuses the rest itself.

Next: [Architecture](04-architecture.md).
