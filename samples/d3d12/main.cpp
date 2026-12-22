#include "../common.h"
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <algorithm>

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

using Microsoft::WRL::ComPtr;
namespace embed = yurba::embed;

namespace
{
	const UINT kBuffers = 2;

	struct renderer
	{
			sample::host* h = nullptr;
			int pictures = 0;
			ComPtr<ID3D12Device> device;
			ComPtr<ID3D12CommandQueue> queue;
			ComPtr<IDXGISwapChain3> swap;
			ComPtr<ID3D12Resource> back[kBuffers];
			ComPtr<ID3D12CommandAllocator> alloc;
			ComPtr<ID3D12GraphicsCommandList> list;
			ComPtr<ID3D12Fence> idle;
			uint64_t idle_value = 0;
			HANDLE idle_event = nullptr;
			ComPtr<ID3D12Resource> readback;
			uint64_t opened = 0;
			ComPtr<ID3D12Resource> ui[2];
			ComPtr<ID3D12Fence> ui_ready;
			ComPtr<ID3D12Fence> ui_release;

			// the shared textures don't cross adapters
			bool init(sample::host& host)
			{
				h = &host;
				uint64_t luid = embed::adapter_luid();
				LUID l = {(DWORD) (luid & 0xFFFFFFFFu), (LONG) (luid >> 32)};

				ComPtr<IDXGIFactory4> factory;
				ComPtr<IDXGIAdapter1> adapter;

				if(FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;

				factory->EnumAdapterByLuid(l, IID_PPV_ARGS(&adapter));

				if(FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) return false;

				D3D12_COMMAND_QUEUE_DESC qd = {};
				qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;

				if(FAILED(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)))) return false;

				DXGI_SWAP_CHAIN_DESC1 sd = {};
				sd.Width = h->width;
				sd.Height = h->height;
				sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
				sd.SampleDesc.Count = 1;
				sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
				sd.BufferCount = kBuffers;
				sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

				ComPtr<IDXGISwapChain1> sc1;
				if(FAILED(factory->CreateSwapChainForHwnd(queue.Get(), h->hwnd, &sd, nullptr, nullptr, &sc1)) || FAILED(sc1.As(&swap)))
					return false;

				get_buffers();

				device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
				device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&list));
				list->Close();

				device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&idle));
				idle_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);

				return true;
			}

			void destroy()
			{
				if(queue) wait_idle();
				if(idle_event) CloseHandle(idle_event);

				idle_event = nullptr;
			}

			void wait_idle()
			{
				queue->Signal(idle.Get(), ++idle_value);

				if(idle->GetCompletedValue() < idle_value)
				{
					idle->SetEventOnCompletion(idle_value, idle_event);
					WaitForSingleObject(idle_event, INFINITE);
				}
			}

			void get_buffers()
			{
				for(UINT i = 0; i < kBuffers; i++)
					swap->GetBuffer(i, IID_PPV_ARGS(&back[i]));
			}

			void resize()
			{
				int w = 0;
				int height = 0;
				h->client_size(w, height);

				if(w <= 0 || height <= 0 || (w == h->width && height == h->height)) return;

				wait_idle();
				for(auto& b : back)
					b.Reset();

				swap->ResizeBuffers(kBuffers, w, height, DXGI_FORMAT_B8G8R8A8_UNORM, 0);
				get_buffers();

				h->width = w;
				h->height = height;

				h->view->resize(w, height);
			}

			// valid until shared_frame::generation changes
			bool open(const embed::shared_frame& f)
			{
				for(auto& t : ui)
					t.Reset();

				ui_ready.Reset();
				ui_release.Reset();
				opened = 0;

				if(FAILED(device->OpenSharedHandle(f.texture[0], IID_PPV_ARGS(&ui[0]))) ||
				   FAILED(device->OpenSharedHandle(f.texture[1], IID_PPV_ARGS(&ui[1]))) ||
				   FAILED(device->OpenSharedHandle(f.ready_fence, IID_PPV_ARGS(&ui_ready))) ||
				   FAILED(device->OpenSharedHandle(f.release_fence, IID_PPV_ARGS(&ui_release))))
				{
					return false;
				}

				opened = f.generation;
				return true;
			}

			static D3D12_RESOURCE_BARRIER transition(ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
			{
				D3D12_RESOURCE_BARRIER b = {};
				b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
				b.Transition.pResource = r;
				b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
				b.Transition.StateBefore = from;
				b.Transition.StateAfter = to;
				return b;
			}

			bool frame(bool read_back)
			{
				if(h->resized)
				{
					h->resized = false;
					resize();
				}

				h->view->update();

				embed::shared_frame f;
				if(h->view->render_shared(f)) pictures++;

				if(f.generation && f.generation != opened)
				{
					wait_idle(); // nothing reads the old textures any more
					if(!open(f)) return false;
				}

				UINT bi = swap->GetCurrentBackBufferIndex();
				ID3D12Resource* bb = back[bi].Get();
				bool draw = f.ready && opened == f.generation && f.width == h->width && f.height == h->height;

				alloc->Reset();
				list->Reset(alloc.Get(), nullptr);

				D3D12_RESOURCE_BARRIER b = transition(bb, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_DEST);
				list->ResourceBarrier(1, &b);

				// the shared texture is promoted from COMMON by the copy and decays after it
				if(draw) list->CopyResource(bb, ui[f.index].Get());

				if(read_back)
				{
					b = transition(bb, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
					list->ResourceBarrier(1, &b);
					copy_pixel(bb);
					b = transition(bb, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
					list->ResourceBarrier(1, &b);
				}

				b = transition(bb, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT);
				list->ResourceBarrier(1, &b);
				list->Close();

				// 1. the GPU waits until the view has finished that picture
				if(draw) queue->Wait(ui_ready.Get(), f.ready);

				ID3D12CommandList* lists[] = {list.Get()};
				queue->ExecuteCommandLists(1, lists);
				// 2. after the copy the view may draw into the other texture again
				if(draw) queue->Signal(ui_release.Get(), f.ready);

				swap->Present(1, 0);

				wait_idle(); // one frame in flight keeps the sample simple
				return true;
			}

			void copy_pixel(ID3D12Resource* src)
			{
				if(!readback)
				{
					D3D12_HEAP_PROPERTIES hp = {D3D12_HEAP_TYPE_READBACK};
					D3D12_RESOURCE_DESC rd = {};
					rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
					rd.Width = 256;
					rd.Height = 1;
					rd.DepthOrArraySize = 1;
					rd.MipLevels = 1;
					rd.SampleDesc.Count = 1;
					rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
					device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
					                                IID_PPV_ARGS(&readback));
				}

				D3D12_TEXTURE_COPY_LOCATION dst = {readback.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
				dst.PlacedFootprint.Footprint = {DXGI_FORMAT_B8G8R8A8_UNORM, 1, 1, 1, 256};

				D3D12_TEXTURE_COPY_LOCATION from = {src, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
				D3D12_BOX box = {sample::kProbeX, sample::kProbeY, 0, sample::kProbeX + 1, sample::kProbeY + 1, 1};

				list->CopyTextureRegion(&dst, 0, 0, 0, &from, &box);
			}

			uint32_t read_pixel()
			{
				void* p = nullptr;
				D3D12_RANGE r = {0, 4};

				uint32_t v = 0;
				if(SUCCEEDED(readback->Map(0, &r, &p)))
				{
					v = *(uint32_t*) p;
					readback->Unmap(0, nullptr);
				}

				return v;
			}
	};
} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR cmd, int)
{
	embed::settings s;
	if(!embed::initialize(s))
	{
		printf("embed::initialize failed\n");
		return 2;
	}

	sample::host host;
	renderer r;
	if(!host.create(L"YurbaEmbed - Direct3D 12", "Direct3D 12", cmd) || !r.init(host))
	{
		printf("the window or the Direct3D 12 device failed\n");
		return 2;
	}

	return sample::run(host, r, "d3d12");
}
