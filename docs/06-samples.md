# Samples

`yurba-embed-d3d11.exe`, `yurba-embed-d3d12.exe` and `yurba-embed-vulkan.exe` show the same page with three output
methods. They are built for x64 only, into `dist\<preset>`. The shared parts are `samples/common.h` (the window,
input, serving files, `--check`) and `samples/ui` (`index.html`, `style.css`, `app.js`); each `main.cpp` holds only its
graphics API:

| Sample | Method | `main.cpp` |
| --- | --- | --- |
| `samples/d3d11` | `render(ID3D11Texture2D*)` | ~150 lines |
| `samples/d3d12` | `render_shared` + `OpenSharedHandle` | ~240 lines |
| `samples/vulkan` | `render_shared` + memory and semaphore import | ~460 lines |

The Direct3D 12 and Vulkan samples have no Direct3D 11 code. The Vulkan headers come from `deps\angle\vulkan-headers`
(or `-DYURBA_VULKAN_HEADERS=<folder>`; without headers the sample is skipped), and `vulkan-1.dll` comes with the GPU
driver.

`yurba-embed-d3d11-client.exe` is the Direct3D 11 sample over `yurba-embed.dll`: the same `main.cpp` with
`SAMPLE_CLIENT` defined includes `yurba/embed/client.h`, links `yurba-embed-client` and loads the DLL from its own
folder before `initialize()`. It is the sample [the SDK](02-building.md#the-sdk) ships.

With `--check` a sample runs until a second after the page sends `ready` (at most 30 seconds), reads a pixel from its
swap chain and prints the frames and new pictures:

```
yurba-embed-vulkan.exe --check
vulkan: 123 frames, 109 pictures, pixel 43,108,176: OK
```

The exit code is 0 if the pixel has the page's colour, 1 if it doesn't, 3 if the renderer failed.
