#include "../common.h"
#include <d3d11.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <algorithm>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

using Microsoft::WRL::ComPtr;
namespace embed = yurba::embed;

namespace
{
	struct renderer
	{
			sample::host* h = nullptr;
			int pictures = 0;
			ComPtr<ID3D11Device> device;
			ComPtr<ID3D11DeviceContext> ctx;
			ComPtr<IDXGISwapChain1> swap;
			ComPtr<ID3D11Texture2D> back;
			ComPtr<ID3D11Texture2D> ui;
			ComPtr<ID3D11Texture2D> readback;

			bool init(sample::host& host)
			{
				h = &host;

				// on the view's GPU the copy doesn't go through memory
				uint64_t luid = embed::adapter_luid();
				LUID l = {(DWORD) (luid & 0xFFFFFFFFu), (LONG) (luid >> 32)};

				ComPtr<IDXGIFactory4> factory;
				ComPtr<IDXGIAdapter1> adapter;

				if(FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;

				factory->EnumAdapterByLuid(l, IID_PPV_ARGS(&adapter));

				D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
				if(FAILED(D3D11CreateDevice(adapter.Get(), adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr,
				                            D3D11_CREATE_DEVICE_BGRA_SUPPORT, &level, 1, D3D11_SDK_VERSION, &device, nullptr, &ctx)))
					return false;

				DXGI_SWAP_CHAIN_DESC1 sd = {};
				sd.Width = h->width;
				sd.Height = h->height;
				sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
				sd.SampleDesc.Count = 1;
				sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
				sd.BufferCount = 2;
				sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

				if(FAILED(factory->CreateSwapChainForHwnd(device.Get(), h->hwnd, &sd, nullptr, nullptr, &swap))) return false;

				return make_textures();
			}

			void destroy()
			{
				if(ctx) ctx->ClearState();
			}

			bool make_textures()
			{
				back.Reset();
				ui.Reset();

				if(FAILED(swap->GetBuffer(0, IID_PPV_ARGS(&back)))) return false;

				D3D11_TEXTURE2D_DESC d = {};
				d.Width = h->width;
				d.Height = h->height;
				d.MipLevels = 1;
				d.ArraySize = 1;
				d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
				d.SampleDesc.Count = 1;
				d.Usage = D3D11_USAGE_DEFAULT;
				d.BindFlags = D3D11_BIND_SHADER_RESOURCE;

				return SUCCEEDED(device->CreateTexture2D(&d, nullptr, &ui));
			}

			void resize()
			{
				int w = 0;
				int height = 0;
				h->client_size(w, height);

				if(w <= 0 || height <= 0 || (w == h->width && height == h->height)) return;

				back.Reset();
				ui.Reset();

				swap->ResizeBuffers(2, w, height, DXGI_FORMAT_B8G8R8A8_UNORM, 0);

				h->width = w;
				h->height = height;
				h->view->resize(w, height);

				make_textures();
			}

			bool frame(bool read_back)
			{
				if(h->resized)
				{
					h->resized = false;
					resize();
				}

				h->view->update();

				if(ui && h->view->render(ui.Get())) pictures++;
				if(ui && back) ctx->CopyResource(back.Get(), ui.Get());

				if(read_back) copy_pixel();
				swap->Present(1, 0);
				return true;
			}

			void copy_pixel()
			{
				if(!readback)
				{
					D3D11_TEXTURE2D_DESC d = {};
					d.Width = 1;
					d.Height = 1;
					d.MipLevels = 1;
					d.ArraySize = 1;
					d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
					d.SampleDesc.Count = 1;
					d.Usage = D3D11_USAGE_STAGING;
					d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
					device->CreateTexture2D(&d, nullptr, &readback);
				}

				D3D11_BOX box = {sample::kProbeX, sample::kProbeY, 0, sample::kProbeX + 1, sample::kProbeY + 1, 1};
				ctx->CopySubresourceRegion(readback.Get(), 0, 0, 0, 0, back.Get(), 0, &box);
			}

			uint32_t read_pixel()
			{
				D3D11_MAPPED_SUBRESOURCE m;
				uint32_t v = 0;
				if(readback && SUCCEEDED(ctx->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &m)))
				{
					v = *(uint32_t*) m.pData;
					ctx->Unmap(readback.Get(), 0);
				}

				return v;
			}
	};
} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR cmd, int)
{
#ifdef SAMPLE_CLIENT
	if(!sample::load_engine()) return 2; // no yurba-embed.dll next to the exe
#endif

	embed::settings s;
	if(!embed::initialize(s))
	{
		printf("embed::initialize failed\n");
		return 2;
	}

	sample::host host;
	renderer r;
	if(!host.create(L"YurbaEmbed - Direct3D 11", "Direct3D 11", cmd) || !r.init(host))
	{
		printf("the window or the Direct3D 11 device failed\n");
		return 2;
	}

	return sample::run(host, r, "d3d11");
}
