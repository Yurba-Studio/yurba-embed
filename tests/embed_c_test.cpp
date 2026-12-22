#include <yurba/embed/c.h>
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <vector>

extern "C" int ye_c_header_compiles(void);

using Microsoft::WRL::ComPtr;

namespace
{
	int g_passed = 0;
	int g_total = 0;

	void check(const char* name, bool ok, const std::string& detail = {})
	{
		g_total++;
		if(ok) g_passed++;

		printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", name, ok || detail.empty() ? "" : " | ", ok ? "" : detail.c_str());
	}

	void write_file(const std::wstring& path, const std::string& data)
	{
		if(FILE* f = _wfopen(path.c_str(), L"wb"))
		{
			fwrite(data.data(), 1, data.size(), f);
			fclose(f);
		}
	}

	std::string utf8(const std::wstring& w)
	{
		int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int) w.size(), nullptr, 0, nullptr, nullptr);
		std::string s(n, 0);
		WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int) w.size(), &s[0], n, nullptr, nullptr);

		return s;
	}

	struct seen
	{
			int type;
			uint64_t id;
			int number;
			std::string name;
			std::string data;
	};

	std::vector<seen> g_events;

	bool pump(ye_view* v, const std::function<bool()>& done, int ms = 5000)
	{
		ULONGLONG end = GetTickCount64() + ms;
		while(GetTickCount64() < end)

		{
			ye_view_update(v);

			ye_event e;
			while(ye_view_poll_event(v, &e))
			{
				g_events.push_back({e.type, e.id, e.number, e.name, e.data});
				if(e.type == YE_EVENT_CONSOLE) printf("  console: %s\n", e.name);
			}

			if(done()) return true;
			Sleep(5);
		}
		return false;
	}

	const seen* find(int type, const std::string& name = std::string())
	{
		for(const auto& e : g_events)
			if(e.type == type && (name.empty() || e.name == name)) return &e;

		return nullptr;
	}

	int handler_calls = 0;
	std::atomic<int> wakes{0};

	void wake(void*)
	{
		wakes++;
	}

	int resource(const char* url, ye_resource* out, void*)
	{
		if(strcmp(url, "https://ui.game/data.txt") != 0) return 0;

		handler_calls++;
		const char* text = "from the handler";
		ye_resource_set(out, text, (int) strlen(text), "text/plain");
		return 1;
	}

	// drawing into a texture on a second thread while this one updates
	void texture_on_another_thread(ye_view* v)
	{
		ComPtr<ID3D11Device> dev;
		ComPtr<ID3D11DeviceContext> ctx;
		D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &dev,
		                  nullptr, &ctx);
		ComPtr<ID3D11Texture2D> tex;
		ComPtr<ID3D11Texture2D> staging;

		if(dev)
		{
			D3D11_TEXTURE2D_DESC d = {};
			d.Width = 320;
			d.Height = 200;
			d.MipLevels = 1;
			d.ArraySize = 1;
			d.Format = DXGI_FORMAT_B8G8R8A8_TYPELESS;
			d.SampleDesc.Count = 1;
			d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			dev->CreateTexture2D(&d, nullptr, &tex);

			d.BindFlags = 0;
			d.Usage = D3D11_USAGE_STAGING;
			d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			dev->CreateTexture2D(&d, nullptr, &staging);
		}
		check("the texture's adapter", tex && ye_texture_adapter_luid(tex.Get()) != 0);

		std::atomic<bool> stop{false};
		std::atomic<int> frames{0};
		std::atomic<int> ok_frames{0};

		std::thread render_thread(
			[&]
			{
				while(!stop)
				{
					if(ye_view_render_d3d11(v, tex.Get())) ok_frames++;
					frames++;
					Sleep(2);
				}
			});

		for(int i = 0; i < 100; i++)
		{
			if(i % 20 == 0) ye_view_send(v, "paint", i % 40 == 0 ? "\"rgb(200, 0, 0)\"" : "\"rgb(43, 108, 176)\"");
			pump(v, [] { return true; }, 10);
			Sleep(3);
		}

		ye_view_send(v, "paint", "\"rgb(0, 128, 0)\"");
		pump(v, [] { return false; }, 300);
		stop = true;
		render_thread.join();

		std::string got = "no texture";
		bool green = false;
		if(tex && staging)
		{
			ctx->CopyResource(staging.Get(), tex.Get());
			D3D11_MAPPED_SUBRESOURCE m;
			if(SUCCEEDED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m)))
			{
				const uint8_t* q = (const uint8_t*) m.pData + 150 * m.RowPitch + 200 * 4;
				got = std::to_string(q[0]) + " " + std::to_string(q[1]) + " " + std::to_string(q[2]);
				green = q[0] == 0 && q[1] == 128 && q[2] == 0;
				ctx->Unmap(staging.Get(), 0);
			}
		}

		check("drawing into a texture on another thread", frames > 20 && green,
		      std::to_string(frames.load()) + " frames, " + std::to_string(ok_frames.load()) + " ok, " + got);

		// the view keeps no reference to the game's texture, and a new texture gets the whole picture though nothing
		// changed since the last frame
		ULONG refs = 0;
		if(tex)
		{
			tex->AddRef();
			refs = tex->Release();
		}
		check("the view holds no reference to the game's texture", refs == 1, std::to_string(refs));

		std::string got2 = "no texture";
		if(dev && staging)
		{
			D3D11_TEXTURE2D_DESC d;
			tex->GetDesc(&d);
			tex.Reset();

			ComPtr<ID3D11Texture2D> fresh;
			dev->CreateTexture2D(&d, nullptr, &fresh);

			if(fresh && ye_view_render_d3d11(v, fresh.Get()))
			{
				ctx->CopyResource(staging.Get(), fresh.Get());
				D3D11_MAPPED_SUBRESOURCE m;
				if(SUCCEEDED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m)))
				{
					const uint8_t* q = (const uint8_t*) m.pData + 150 * m.RowPitch + 200 * 4;
					got2 = std::to_string(q[0]) + " " + std::to_string(q[1]) + " " + std::to_string(q[2]);
					ctx->Unmap(staging.Get(), 0);
				}
			}
		}
		check("a new texture gets the whole picture", got2 == "0 128 0", got2);
	}

	// a texture of the engine's own device is drawn into, not copied
	void engine_device_texture(ye_view* v)
	{
		ComPtr<ID3D11Device> dev;
		dev.Attach((ID3D11Device*) ye_d3d_device());
		ComPtr<ID3D11DeviceContext> ctx;
		ComPtr<ID3D11Texture2D> tex;
		ComPtr<ID3D11Texture2D> staging;
		if(dev)
		{
			dev->GetImmediateContext(&ctx);

			D3D11_TEXTURE2D_DESC d = {};
			d.Width = 320;
			d.Height = 200;
			d.MipLevels = 1;
			d.ArraySize = 1;
			d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			d.SampleDesc.Count = 1;
			d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
			dev->CreateTexture2D(&d, nullptr, &tex);

			d.BindFlags = 0;
			d.Usage = D3D11_USAGE_STAGING;
			d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			dev->CreateTexture2D(&d, nullptr, &staging);
		}

		auto pixel = [&]
		{
			std::string got = "no texture";
			if(!tex || !staging || !ye_view_render_d3d11(v, tex.Get())) return got;

			ye_device_enter();
			ctx->CopyResource(staging.Get(), tex.Get());

			D3D11_MAPPED_SUBRESOURCE m;
			if(SUCCEEDED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m)))
			{
				const uint8_t* q = (const uint8_t*) m.pData + 150 * m.RowPitch + 200 * 4;
				got = std::to_string(q[0]) + " " + std::to_string(q[1]) + " " + std::to_string(q[2]);
				ctx->Unmap(staging.Get(), 0);
			}

			ye_device_leave();
			return got;
		};

		std::string first = pixel();
		ye_view_send(v, "paint", "\"rgb(200, 0, 0)\"");
		pump(v, [] { return false; }, 300);
		std::string second = pixel();

		check("a texture of the engine's device", dev && first == "0 128 0" && second == "0 0 200", first + ", then " + second);
	}
} // namespace

int main()
{
	setvbuf(stdout, nullptr, _IONBF, 0); // a crash keeps the lines printed so far
	CoInitializeEx(nullptr, COINIT_MULTITHREADED);

	check("the header compiles as C", ye_c_header_compiles() == YE_API_VERSION);
	check("api version", ye_api_version() == YE_API_VERSION);
	check("initialize", ye_initialize("{\"network\": false}") == 1);

	wchar_t tmp[MAX_PATH];
	GetTempPathW(MAX_PATH, tmp);
	std::wstring dir = std::wstring(tmp) + L"embed_c_test";
	CreateDirectoryW(dir.c_str(), nullptr);

	write_file(dir + L"\\index.html", R"HTML(<!doctype html><title>C API</title><link rel=stylesheet href="style.css">
<button id=b style="position:absolute; left:0; top:0; width:100px; height:40px">Press</button>
<input id=f style="position:absolute; left:0; top:60px; width:150px; height:30px">
<input type=file id=file style="position:absolute; left:0; top:110px; width:150px; height:30px">
<script src="app.js"></script>)HTML");

	write_file(dir + L"\\style.css", "body { margin: 0; background: rgb(43, 108, 176); }");
	write_file(dir + L"\\app.js", R"JS(
yurba.send('hello', { n: 1 });
(async () => {
  yurba.send('answer', await yurba.request('ask', 2));
  yurba.send('answer2', await yurba.request('ask2'));
  yurba.send('fetched', await (await fetch('https://ui.game/data.txt')).text());
})();
document.getElementById('b').addEventListener('click', () => yurba.send('clicked'));
document.getElementById('f').addEventListener('input', (e) => yurba.send('typed', e.target.value));
document.getElementById('file').addEventListener('change', (e) => yurba.send('file', e.target.files[0].name));
yurba.on('paint', (c) => { document.body.style.background = c; });
)JS");

	write_file(dir + L"\\chosen.txt", "x");

	ye_view* v = ye_view_create(320, 200, 1.0f, 0);
	check("view", v != nullptr);
	if(!v) return 1;

	ye_view_serve_folder(v, "https://ui.game/", utf8(dir).c_str());
	ye_view_set_resource_handler(v, resource, nullptr);
	ye_view_load(v, "https://ui.game/");

	pump(v, [] { return find(YE_EVENT_REQUEST, "ask") != nullptr; });

	const seen* loaded = find(YE_EVENT_LOADED);
	check("loaded from the served folder", loaded && loaded->name == "https://ui.game/" && loaded->data.empty(),
	      loaded ? loaded->data : "none");
	check("title", find(YE_EVENT_TITLE, "C API") != nullptr && std::string(ye_view_title(v)) == "C API", ye_view_title(v));

	const seen* hello = find(YE_EVENT_MESSAGE, "hello");
	check("a message", hello && hello->data == "{\"n\":1}", hello ? hello->data : "none");

	const seen* ask = find(YE_EVENT_REQUEST, "ask");
	check("a request", ask && ask->data == "2");
	if(ask) ye_view_respond(v, ask->id, "42");

	pump(v, [] { return find(YE_EVENT_REQUEST, "ask2") != nullptr; });
	const seen* answer = find(YE_EVENT_MESSAGE, "answer");
	check("respond", answer && answer->data == "42", answer ? answer->data : "none");

	const seen* ask2 = find(YE_EVENT_REQUEST, "ask2");
	if(ask2)
	{
		uint64_t id = ask2->id;
		ye_view_set_wake_handler(v, wake, nullptr);
		int before = wakes;

		std::thread([v, id] { ye_view_respond(v, id, "\"from a thread\""); }).join();
		check("an answer from another thread wakes the host", wakes > before && ye_view_idle_ms(v) == 0);
	}

	pump(v, [] { return find(YE_EVENT_MESSAGE, "fetched") != nullptr; });

	const seen* answer2 = find(YE_EVENT_MESSAGE, "answer2");
	check("respond from another thread", answer2 && answer2->data == "\"from a thread\"", answer2 ? answer2->data : "none");

	const seen* fetched = find(YE_EVENT_MESSAGE, "fetched");
	check("the resource handler", fetched && fetched->data == "\"from the handler\"" && handler_calls == 1,
	      fetched ? fetched->data : "none");

	std::vector<uint8_t> pixels(320 * 200 * 4);

	pump(v, [] { return false; }, 200);
	bool drawn = ye_view_render_bgra(v, pixels.data(), 320 * 4) == 1;

	const uint8_t* p = &pixels[(150 * 320 + 200) * 4];
	char px[64];
	snprintf(px, sizeof(px), "%d %d %d %d", p[0], p[1], p[2], p[3]);
	check("render into memory", drawn && p[0] == 176 && p[1] == 108 && p[2] == 43 && p[3] == 255, px);

	int rects[4 * 8];
	int first = ye_view_render_bgra_changed(v, pixels.data(), 320 * 4, rects, 8);

	ye_view_update(v);
	int none = ye_view_render_bgra_changed(v, pixels.data(), 320 * 4, rects, 8);

	ye_view_send(v, "paint", "\"rgb(10, 20, 30)\"");
	pump(v, [] { return false; }, 200);
	int changed = ye_view_render_bgra_changed(v, pixels.data(), 320 * 4, rects, 8);
	// the full render above took the changes so far, so the first call may have none
	check("only what changed", first >= 0 && none == 0 && changed >= 1 && pixels[(150 * 320 + 200) * 4] == 30,
	      std::to_string(first) + " " + std::to_string(none) + " " + std::to_string(changed) + " rect " + std::to_string(rects[0]) + "," +
	          std::to_string(rects[1]) + " " + std::to_string(rects[2]) + "x" + std::to_string(rects[3]) + " pixel " +
	          std::to_string(pixels[(150 * 320 + 200) * 4]));

	ye_view_mouse_move(v, 50, 20);
	ye_view_mouse_down(v, 50, 20, YE_BUTTON_LEFT);
	ye_view_mouse_up(v, 50, 20, YE_BUTTON_LEFT);
	pump(v, [] { return find(YE_EVENT_MESSAGE, "clicked") != nullptr; }, 2000);
	check("a click", find(YE_EVENT_MESSAGE, "clicked") != nullptr);
	check("hit test", ye_view_hit_test(v, 50, 20) == 1);

	ye_view_set_focus(v, 1);
	ye_view_mouse_down(v, 50, 75, YE_BUTTON_LEFT);
	ye_view_mouse_up(v, 50, 75, YE_BUTTON_LEFT);

	ye_view_key_down(v, 'H', nullptr, YE_MOD_SHIFT);
	ye_view_char(v, 'H');
	ye_view_key_up(v, 'H', nullptr, YE_MOD_SHIFT);
	ye_view_char(v, 0x1F600); // outside the BMP: two units inside

	pump(
		v,
		[]
		{
			for(const auto& e : g_events)
				if(e.type == YE_EVENT_MESSAGE && e.name == "typed" && e.data == "\"H\xF0\x9F\x98\x80\"") return true;
			return false;
		},
		2000);

	std::string typed;
	for(const auto& e : g_events)
		if(e.type == YE_EVENT_MESSAGE && e.name == "typed") typed = e.data;
	check("typing, also outside the BMP", typed == "\"H\xF0\x9F\x98\x80\"", typed);

	int caret[4] = {};
	check("the caret", ye_view_caret_rect(v, caret) == 1 && caret[1] >= 60 && caret[3] > 0);

	ye_view_mouse_down(v, 50, 125, YE_BUTTON_LEFT);
	ye_view_mouse_up(v, 50, 125, YE_BUTTON_LEFT);
	pump(v, [] { return find(YE_EVENT_CHOOSE_FILES) != nullptr; }, 2000);
	const seen* choose = find(YE_EVENT_CHOOSE_FILES);
	check("choose files asks", choose && choose->data.contains("\"multiple\":false"), choose ? choose->data : "none");
	if(choose)
	{
		std::string path = utf8(dir + L"\\chosen.txt");
		std::string json = "[\"";
		for(char c : path)
			json += c == '\\' ? std::string("\\\\") : std::string(1, c);
		json += "\"]";
		ye_view_choose_files_answer(v, choose->id, json.c_str());
	}

	pump(v, [] { return find(YE_EVENT_MESSAGE, "file") != nullptr; }, 2000);

	const seen* file = find(YE_EVENT_MESSAGE, "file");
	check("choose files answered", file && file->data == "\"chosen.txt\"", file ? file->data : "none");

	ye_view_eval(v, "window.gone = new WeakRef({ big: new Array(1e6).fill(1.5) })");

	pump(v, [] { return false; }, 50);
	ye_view_trim_memory(v);
	ye_view_eval(v, "yurba.send('trimmed', gone.deref() === undefined)");
	pump(v, [] { return find(YE_EVENT_MESSAGE, "trimmed") != nullptr; }, 2000);

	const seen* trimmed = find(YE_EVENT_MESSAGE, "trimmed");
	check("trim_memory collects garbage", trimmed && trimmed->data == "true", trimmed ? trimmed->data : "none");

	ye_view_set_navigation(v, "[\"https://ui.game/\"]");
	ye_view_eval(v, "location.href = 'https://example.com/away'");
	pump(v, [] { return find(YE_EVENT_NAVIGATE) != nullptr; }, 2000);

	const seen* nav = find(YE_EVENT_NAVIGATE);
	check("navigation refused", nav && nav->name == "https://example.com/away" && std::string(ye_view_url(v)) == "https://ui.game/",
	      nav ? nav->name : ye_view_url(v));

	texture_on_another_thread(v);
	engine_device_texture(v);

	ye_view_destroy(v);
	ye_shutdown();

	for(const wchar_t* f : {L"index.html", L"style.css", L"app.js", L"chosen.txt"})
		DeleteFileW((dir + L"\\" + f).c_str());
	RemoveDirectoryW(dir.c_str());

	printf("passed %d of %d\n", g_passed, g_total);
	return g_passed == g_total ? 0 : 1;
}
