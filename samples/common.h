#pragma once

// --check reads a swap-chain pixel a second after the page said 'ready' (at most 30 s); exit code 0 if it is the
// page's color.
// A renderer for run() has frame(bool read_pixel), read_pixel() as 0xAARRGGBB, destroy() and int pictures.

#ifndef NOMINMAX
#define NOMINMAX
#endif

// SAMPLE_CLIENT: the same sample over yurba-embed.dll (yurba-embed-client), as the SDK builds it
#ifdef SAMPLE_CLIENT
#include <yurba/embed/client.h>
#else
#include <yurba/embed/embed.h>
#endif

#include <windows.h>
#include <windowsx.h>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

namespace sample
{
	namespace embed = yurba::embed;

	// must match the background in ui/style.css
	const int kPageR = 43;
	const int kPageG = 108;
	const int kPageB = 176;
	const int kProbeX = 10;
	const int kProbeY = 10;

#ifndef SAMPLE_UI_DIR // CMakeLists.txt gives the full path
#define SAMPLE_UI_DIR L"samples\\ui"
#endif

#ifdef SAMPLE_CLIENT
	// yurba-embed.dll from the exe's folder, before embed::initialize
	inline bool load_engine()
	{
		wchar_t exe[MAX_PATH] = {};
		GetModuleFileNameW(nullptr, exe, MAX_PATH);
		std::wstring dir = exe;
		return embed::load_engine(dir.substr(0, dir.find_last_of(L'\\')) + L"\\yurba-embed.dll");
	}
#endif

	class client : public embed::view_client
	{
		public:
			client()
			{
				wchar_t exe[MAX_PATH] = {};
				GetModuleFileNameW(nullptr, exe, MAX_PATH);
				std::wstring dir = exe;

				m_dir = dir.substr(0, dir.find_last_of(L'\\')) + L"\\ui";

				if(GetFileAttributesW((m_dir + L"\\index.html").c_str()) == INVALID_FILE_ATTRIBUTES) m_dir = SAMPLE_UI_DIR;
			}

			// also called from loader threads; m_dir never changes
			bool load_resource(const std::string& url, std::string& data, std::string& mime) override
			{
				const std::string host = "https://ui.game/";
				if(url.compare(0, host.size(), host) != 0) return false;

				std::string rel = url.substr(host.size());
				rel = rel.substr(0, rel.find_first_of("?#"));
				if(rel.empty()) rel = "index.html";

				if(rel.contains("..")) return false;

				FILE* f = _wfopen((m_dir + L"\\" + std::wstring(rel.begin(), rel.end())).c_str(), L"rb");
				if(!f) return false;

				char buf[65536];
				for(size_t n; (n = fread(buf, 1, sizeof(buf), f)) > 0;)
					data.append(buf, n);
				fclose(f);

				std::string ext = rel.substr(rel.find_last_of('.') + 1);
				mime = ext == "html"  ? "text/html; charset=utf-8"
				       : ext == "css" ? "text/css; charset=utf-8"
				       : ext == "js"  ? "text/javascript; charset=utf-8"
				                      : "application/octet-stream";
				return true;
			}

			// the page's yurba.on listeners exist only once it sends 'ready'
			void on_message(const std::string& type, const std::string& /*json*/) override
			{
				if(type != "ready") return;

				ready_tick = GetTickCount();
				if(view) view->send("api", "\"" + api + "\"");
			}

			void on_console(int /*level*/, const std::string& text) override { printf("[page] %s\n", text.c_str()); }

			embed::view* view = nullptr;
			std::string api;
			DWORD ready_tick = 0; // when the page sent 'ready'; 0 before

		private:
			std::wstring m_dir;
	};

	struct host
	{
			HWND hwnd = nullptr;
			int width = 1280;
			int height = 720;
			bool resized = false;
			bool check = false;
			bool quit = false;
			client pages;
			std::unique_ptr<embed::view> view;

			bool create(const wchar_t* title, const char* api, PWSTR cmd)
			{
				check = cmd && wcsstr(cmd, L"--check");
				// a WIN32 program has no stdout of its own
				if(GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) == FILE_TYPE_UNKNOWN && AttachConsole(ATTACH_PARENT_PROCESS))
					freopen("CONOUT$", "w", stdout);

				setvbuf(stdout, nullptr, _IONBF, 0); // MSVC treats _IOLBF as full buffering

				WNDCLASSW wc = {};
				wc.lpfnWndProc = proc;
				wc.hInstance = GetModuleHandleW(nullptr);
				wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
				wc.lpszClassName = L"YurbaEmbedSample";
				RegisterClassW(&wc);

				RECT rc = {0, 0, width, height};
				AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);

				hwnd = CreateWindowW(wc.lpszClassName, title, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left,
				                     rc.bottom - rc.top, nullptr, nullptr, wc.hInstance, nullptr);
				if(!hwnd) return false;

				SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR) this);
				ShowWindow(hwnd, check ? SW_SHOWNOACTIVATE : SW_SHOW);

				embed::view_options vo;
				vo.width = width;
				vo.height = height;
				vo.transparent = false; // a game keeps this true and draws its scene behind

				view = embed::view::create(vo, &pages);
				if(!view) return false;

				pages.view = view.get();
				pages.api = api;

				view->load("https://ui.game/index.html");
				return true;
			}

			bool messages()
			{
				MSG msg;
				while(PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
				{
					if(msg.message == WM_QUIT) quit = true;
					TranslateMessage(&msg);
					DispatchMessageW(&msg);
				}
				return !quit;
			}

			// 0 while minimized
			void client_size(int& w, int& h) const
			{
				RECT rc;
				GetClientRect(hwnd, &rc);
				w = rc.right - rc.left;
				h = rc.bottom - rc.top;
			}

		private:
			static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
			{
				host* h = (host*) GetWindowLongPtrW(hwnd, GWLP_USERDATA);
				if(h && h->view) switch(msg)
					{
					case WM_SIZE:
						h->resized = true;
						return 0;
					case WM_MOUSEMOVE:
						h->view->mouse_move(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
						return 0;
					case WM_LBUTTONDOWN:
						h->view->mouse_down(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
						return 0;
					case WM_LBUTTONUP:
						h->view->mouse_up(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
						return 0;
					case WM_MOUSELEAVE:
						h->view->mouse_leave();
						return 0;
					}

				if(msg == WM_DESTROY)
				{
					PostQuitMessage(0);
					return 0;
				}
				return DefWindowProcW(hwnd, msg, wp, lp);
			}
	};

	// exit code: 0 fine, 1 wrong pixel in --check, 3 renderer failure
	template<class Renderer>
	int run(host& h, Renderer& r, const char* api)
	{
		DWORD start = GetTickCount();
		int frames = 0;
		for(;;)

		{
			if(!h.messages())
			{
				r.destroy();
				h.view.reset();
				embed::shutdown();
				return 0;
			}

			// a cold start can take seconds (V8 on battery): wait for the page instead of a fixed time
			DWORD now = GetTickCount();
			bool last = h.check && ((h.pages.ready_tick && now - h.pages.ready_tick > 1000) || now - start > 30000);

			if(!r.frame(last))
			{
				printf("%s: the frame failed\n", api);
				return 3;
			}

			frames++;
			if(!last) continue;

			uint32_t px = r.read_pixel(); // BGRA in memory, so 0xAARRGGBB here
			int red = (px >> 16) & 0xFF;
			int green = (px >> 8) & 0xFF;
			int blue = px & 0xFF;

			bool ok = abs(red - kPageR) <= 2 && abs(green - kPageG) <= 2 && abs(blue - kPageB) <= 2;

			printf("%s: %d frames, %d pictures, pixel %d,%d,%d: %s\n", api, frames, r.pictures, red, green, blue, ok ? "OK" : "FAIL");
			fflush(stdout);

			r.destroy();
			h.view.reset();
			embed::shutdown();
			DestroyWindow(h.hwnd);
			return ok ? 0 : 1;
		}
	}
} // namespace sample
