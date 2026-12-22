# Testing

Build a preset (see [Building](02-building.md)), then run the three tests from its output folder:

```
cd dist\x64-release
.\embed_test.exe
.\embed_c_test.exe
.\embed_client_test.exe
```

`embed_client_test` loads `yurba-embed.dll` from its own folder, and the other two write their pages into `%TEMP%`.
Each prints a `PASS` or `FAIL` line per check.

It checks:

- `embed_test`, the library without a window: `https:` pages (and their `about:blank` frames) can't read local files
  while `file:` pages can; `load_resource` serves program URLs; the client gets no call after `~view`, also when a
  loading thread was inside `load_resource`; a request from a removed frame; printing to a real PDF; devtools;
  accessibility (the tree, actions, text, live regions); drag and drop and file choosers; a view drawn on a program's Direct3D 12
  and Vulkan device, resized, and back on the engine's own; the tiles of a paint
  appearing together; the network answering after `shutdown` and a second `initialize`. Its only network request goes
  to a closed local port.
- `embed_c_test` (x64 only), the DLL through the C API: the header compiled as C, and rendering into a Direct3D 11
  texture on a second thread while the main thread runs `ye_view_update`.
- `embed_client_test`, `yurba-embed-client` over the DLL: loading the engine, handlers, deferred answers,
  `load_resource`, the sender's origin, rendering, input and a refused navigation.

The [samples](06-samples.md) check their own output with `--check`. The workspace check (YurbaBrowser's
`tools/scripts/check.sh`) runs `embed_test` from `dist\x64-release`; `check.sh --build` builds it first.

Next: [Samples](06-samples.md).
