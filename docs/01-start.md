# Getting started

## A whole program

A window that shows `ui/index.html` from the program's folder as `https://ui.game/`, takes the mouse, and answers
the page's messages. The view renders into a texture that is copied into the swap chain every frame.

```cpp
#include <yurba/embed/embed.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <windowsx.h>
#include <wrl/client.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
using Microsoft::WRL::ComPtr;
namespace embed = yurba::embed;

struct client : embed::view_client
{
    std::filesystem::path ui = std::filesystem::current_path() / "ui";

    // called from several threads: only reads files here
    bool load_resource(const std::string& url, std::string& data, std::string& mime) override
    {
        const std::string prefix = "https://ui.game/";
        if(url.rfind(prefix, 0) != 0) return false;
        std::ifstream f(ui / url.substr(prefix.size()), std::ios::binary);
        if(!f) return false;
        std::ostringstream s;
        s << f.rdbuf();
        data = s.str();
        mime = url.ends_with(".css") ? "text/css" : url.ends_with(".js") ? "text/javascript" : "text/html";
        return true;
    }
    void on_message(const std::string& type, const std::string& json) override
    {
        if(type == "quit") PostQuitMessage(0);   // yurba.send('quit')
    }
};

embed::view* g_view = nullptr;

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if(g_view)
        switch(msg)
        {
            case WM_MOUSEMOVE: g_view->mouse_move(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); return 0;
            case WM_LBUTTONDOWN: g_view->mouse_down(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); return 0;
            case WM_LBUTTONUP: g_view->mouse_up(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); return 0;
            case WM_CHAR: g_view->char_input(uint32_t(wp)); return 0;
        }
    if(msg == WM_DESTROY) PostQuitMessage(0);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int)
{
    const int w = 1280, h = 720;
    WNDCLASSW wc = {.lpfnWndProc = wnd_proc, .hInstance = inst, .hCursor = LoadCursor(nullptr, IDC_ARROW),
                    .lpszClassName = L"embed"};
    RegisterClassW(&wc);
    RECT r = {0, 0, w, h};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME, FALSE);
    HWND hwnd = CreateWindowW(L"embed", L"Hello", WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME, CW_USEDEFAULT, CW_USEDEFAULT,
                              r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);

    if(!embed::initialize()) return 1;   // no network: only load_resource and local files

    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                      D3D11_SDK_VERSION, &dev, nullptr, &ctx);
    ComPtr<IDXGIFactory2> factory;
    CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    DXGI_SWAP_CHAIN_DESC1 sd = {.Width = w, .Height = h, .Format = DXGI_FORMAT_B8G8R8A8_UNORM, .SampleDesc = {1, 0},
                                .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = 2,
                                .SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD};
    ComPtr<IDXGISwapChain1> swap;
    factory->CreateSwapChainForHwnd(dev.Get(), hwnd, &sd, nullptr, nullptr, &swap);
    ComPtr<ID3D11Texture2D> back, ui;
    swap->GetBuffer(0, IID_PPV_ARGS(&back));
    D3D11_TEXTURE2D_DESC td = {.Width = w, .Height = h, .MipLevels = 1, .ArraySize = 1,
                               .Format = DXGI_FORMAT_B8G8R8A8_UNORM, .SampleDesc = {1, 0},
                               .BindFlags = D3D11_BIND_SHADER_RESOURCE};
    dev->CreateTexture2D(&td, nullptr, &ui);

    {
        client c;
        auto view = embed::view::create({.width = w, .height = h, .transparent = false}, &c);
        g_view = view.get();
        view->load("https://ui.game/index.html");
        ShowWindow(hwnd, SW_SHOWNORMAL);

        for(MSG m = {}; m.message != WM_QUIT;)
        {
            while(PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&m);
                DispatchMessageW(&m);
            }
            if(view->update())          // scripts, network, layout; true: the picture changed
                view->render(ui.Get());
            ctx->CopyResource(back.Get(), ui.Get());
            swap->Present(1, 0);
        }
        g_view = nullptr;
    }
    embed::shutdown();
    return 0;
}
```

`ui/index.html`:

```html
<button onclick="yurba.send('quit')">Quit</button>
```

## The main pieces

- `embed::initialize(settings)` starts the engine once per process; `settings::transport` gives it a network
  (`embed::curl_transport()` from `yurba/embed/curl.h`).
- `embed::view::create(view_options, client)` makes a view; its `view_client` serves the program's files
  (`load_resource`) and gets the page's messages, title, cursor and console.
- `view::update()` runs everything due on the view's thread and says whether the picture changed;
  `view::render(texture)` composes it into a `B8G8R8A8_UNORM` texture of the view's size, premultiplied alpha.
- In the page, `window.yurba` talks to the program: `yurba.send`, `yurba.request`, `yurba.on`, and
  `yurba.native.<name>()` for C++ functions given to `view::expose`.

A game draws the texture over its scene with blend `ONE` / `INV_SRC_ALPHA` and a transparent view (the default).
The [SDK](02-building.md#the-sdk) has the engine as `yurba-embed.dll` with a sample to start from.

Next: [Building](02-building.md), then the [API](03-api.md).
