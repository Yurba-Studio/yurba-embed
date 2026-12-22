#pragma once

// The C++ interface of yurba/embed/embed.h on top of yurba-embed.dll: a program links the small yurba-embed-client
// library, and the engine lives in the DLL. Call load_engine() before initialize(); the rest is used as in embed.h.
//
// Do not include yurba/embed/embed.h in the same program: both declare yurba::embed::view.
//
// Not here, because the DLL's C API cannot carry it: render_shared, set_device, picture, printing, accessibility,
// devtools, select popups, drag and drop, drag_region and start_remote_debugging. update() and on_navigate() behave
// differently, see there.

#include <yurba/embed/json.h>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

struct ID3D11Device;
struct ID3D11Texture2D;

namespace yurba
{
	namespace embed
	{
		class view;

		// yurba-embed.dll; false if it is missing, is of another architecture or is older than this header
		bool load_engine(const std::wstring& dll_path);
		bool engine_loaded();

		// once, from any thread; a reply dropped unanswered rejects the call
		class reply
		{
			public:
				reply() = default;
				void resolve() const; // undefined
				void resolve(json value) const;
				void reject(const std::string& message) const;
				bool settled() const;

				struct state;

				explicit reply(std::shared_ptr<state> s) : m(std::move(s)) {}

			private:
				std::shared_ptr<state> m;
		};

		class call
		{
			public:
				view& source;
				const std::string& page_url; // the origin of the calling page, as the DLL reports it
				// call inside the handler; its return value is ignored then
				reply defer();

				bool deferred() const { return m_deferred; }

				// the page gets undefined
				void no_result() { m_no_result = true; }

				bool has_result() const { return !m_no_result; }

				call(view& v, const std::string& url, std::function<reply()> make) : source(v), page_url(url), m_make(std::move(make)) {}

			private:
				std::function<reply()> m_make;
				bool m_deferred = false;
				bool m_no_result = false;
		};

		using handler = std::function<json(const json& args, call& c)>;

		class bridge
		{
			public:
				template<class F>
				void expose(const std::string& name, F&& fn)
				{
					set(name, wrap(std::forward<F>(fn)));
				}

				void set(const std::string& name, handler h) { m_handlers[name] = std::move(h); }

				// "fs.*" removes a whole module
				void unexpose(const std::string& name);

				bool has(const std::string& name) const { return m_handlers.contains(name); }

				// with no origins trusted, every page may call
				void trust(const std::string& origin);
				bool trusted(const std::string& page_url) const;

				// "https://Host:443/a?b" -> "https://host"
				static std::string origin_of(const std::string& url);

				// called by view::update() for a "yurba.native" request
				void handle(view& v, const std::string& page_url, uint64_t id, const std::string& request);

				template<class F>
				static handler wrap(F&& fn)
				{
					using fn_t = std::decay_t<F>;
					if constexpr(std::is_invocable_v<fn_t&, const json&, call&>)
					{
						return [f = std::forward<F>(fn)](const json& a, call& c) mutable -> json
						{
							if constexpr(std::is_void_v<std::invoke_result_t<fn_t&, const json&, call&>>)
							{
								f(a, c);
								c.no_result();
								return json();
							}
							else
							{
								return json(f(a, c));
							}
						};
					}
					else if constexpr(std::is_invocable_v<fn_t&, const json&>)
					{
						return [f = std::forward<F>(fn)](const json& a, call& c) mutable -> json
						{
							if constexpr(std::is_void_v<std::invoke_result_t<fn_t&, const json&>>)
							{
								f(a);
								c.no_result();
								return json();
							}
							else
							{
								return json(f(a));
							}
						};
					}
					else
					{
						static_assert(std::is_invocable_v<fn_t&>, "a handler takes (const json&), (const json&, call&) or nothing");
						return [f = std::forward<F>(fn)](const json&, call& c) mutable -> json
						{
							if constexpr(std::is_void_v<std::invoke_result_t<fn_t&>>)
							{
								f();
								c.no_result();
								return json();
							}
							else
							{
								return json(f());
							}
						};
					}
				}

			private:
				std::map<std::string, handler> m_handlers;
				std::vector<std::string> m_origins;
		};

		struct settings
		{
				bool jit = true;
				// the DLL's own curl transport; false: the pages get no network
				bool network = false;
				// empty: no HTTP disk cache
				std::wstring cache_dir;
				// localStorage, IndexedDB and compiled scripts; empty: in memory only
				std::wstring storage_dir;
				// (HighPart << 32) | LowPart, 0: default adapter
				uint64_t adapter_luid = 0;
		};

		// once, before any view, after load_engine()
		bool initialize(const settings& s = settings());
		// 0 before initialize()
		uint64_t adapter_luid();
		// The engine's Direct3D 11 device (with a reference), null before initialize(): a window made on it gets frames
		// drawn straight into its texture. Its immediate context is the engine's too: use it only while a device_lock lives.
		ID3D11Device* d3d_device();

		class device_lock
		{
			public:
				device_lock();
				~device_lock();
				device_lock(const device_lock&) = delete;
				device_lock& operator=(const device_lock&) = delete;
		};

		// at exit, after all views are destroyed
		void shutdown();

		enum class mouse_button
		{
			left = 0,
			middle = 1,
			right = 2,
		};

		// vk: Windows virtual key; name: KeyboardEvent.key, derived from vk if empty
		struct key
		{
				int vk = 0;
				std::string name;
				bool ctrl = false;
				bool shift = false;
				bool alt = false;
		};

		struct view_options
		{
				int width = 1280; // device pixels
				int height = 720;
				float scale = 1.0f; // device pixels per CSS pixel
				// false: white where the page has no background
				bool transparent = true;
				bool raster_thread = true; // the DLL always rasterizes on its own thread
		};

		// device pixels
		struct rect
		{
				int x = 0;
				int y = 0;
				int width = 0;
				int height = 0;
		};

		struct file_request
		{
				bool multiple = false;
				bool directory = false; // webkitdirectory
				std::string accept;
				std::string patterns; // accept as a file dialog filter; empty: any file
		};

		// Callbacks run on the thread that calls update(), except load_resource.
		class view_client
		{
			public:
				virtual ~view_client() = default;

				virtual void on_loaded(const std::string& /*url*/, const std::string& /*error*/) {}

				virtual void on_title(const std::string& /*title*/) {}

				virtual void on_cursor(const std::string& /*cursor*/) {}

				// level: 0 log, 1 info, 2 warn, 3 error, 4 debug
				virtual void on_console(int /*level*/, const std::string& /*text*/) {}

				// json is empty for undefined
				virtual void on_message(const std::string& /*type*/, const std::string& /*json*/) {}

				// true: answer later with respond() or reject(); false rejects with "no handler"
				virtual bool on_request(uint64_t /*id*/, const std::string& /*type*/, const std::string& /*json*/) { return false; }

				// page_url is the sender's origin here, not its full URL
				virtual void on_message_from(const std::string& /*page_url*/, const std::string& type, const std::string& json)
				{
					on_message(type, json);
				}

				virtual bool on_request_from(const std::string& /*page_url*/, uint64_t id, const std::string& type, const std::string& json)
				{
					return on_request(id, type, json);
				}

				virtual void on_print() {}

				// true: call done with UTF-8 paths, empty if cancelled, now or later from any thread
				virtual bool on_choose_files(const file_request& /*request*/, std::function<void(std::vector<std::string>)> /*done*/)
				{
					return false;
				}

				// update() has new work; any thread, also from inside update(); must not call the view
				virtual void on_wake() {}

				// Only called for a URL the page may not go to, and the answer is ignored: the DLL refuses the
				// navigation itself. load() and load_html() allow the origin they load (see view::load_html).
				virtual bool on_navigate(const std::string& /*url*/) { return true; }

				// Called first for every URL; false falls back to the network or disk. Runs on worker threads,
				// so it must be thread-safe.
				virtual bool load_resource(const std::string& /*url*/, std::string& /*data*/, std::string& /*mime*/) { return false; }
		};

		class view
		{
			public:
				static std::unique_ptr<view> create(const view_options& options, view_client* client = nullptr);
				~view();
				view(const view&) = delete;
				view& operator=(const view&) = delete;

				// url: a URL, a local path, or the HTML text itself
				void load(const std::string& url);
				// The page may then navigate inside base_url's origin; anywhere else is refused and reported
				// to on_navigate (yurba/embed/embed.h instead asks on_navigate about every URL).
				void load_html(const std::string& html, const std::string& base_url = "https://ui.game/");
				// device pixels; scale 0 keeps the current scale
				void resize(int width, int height, float scale = 0);
				// a URL ending in "/" reads its index.html
				void serve_folder(const std::string& url_prefix, const std::wstring& folder);

				// input coordinates are view device pixels
				void mouse_move(int x, int y);
				void mouse_down(int x, int y, mouse_button button = mouse_button::left);
				void mouse_up(int x, int y, mouse_button button = mouse_button::left);
				// CSS pixels, positive is down/right; a wheel notch is about 100
				void mouse_wheel(int x, int y, float delta_y, float delta_x = 0);
				void mouse_leave();
				// true if the page consumed the key
				bool key_down(const key& k);
				void key_up(const key& k);
				// UTF-16 units, as WM_CHAR gives them
				void char_input(uint32_t ch);
				void set_focus(bool focused);
				// for the IME window; committed IME text arrives via char_input
				bool caret_rect(int& x, int& y, int& width, int& height);
				// false: the mouse belongs to the game's world
				bool hit_test(int x, int y);

				// json "" means undefined
				void send(const std::string& type, const std::string& json = "");
				// json "" means undefined; ids from a page that's gone are ignored
				void respond(uint64_t id, const std::string& json = "");
				void reject(uint64_t id, const std::string& text);
				void eval(const std::string& script);

				// Collects the page's garbage and gives freed memory back to Windows, tens of ms: for a loading screen.
				void trim_memory();

				// "yurba.native" requests go to the bridge, not to view_client::on_request
				void set_bridge(std::shared_ptr<embed::bridge> b);
				std::shared_ptr<embed::bridge> get_bridge() const;

				template<class F>
				void expose(const std::string& name, F&& fn)
				{
					if(!get_bridge()) set_bridge(std::make_shared<embed::bridge>());
					get_bridge()->expose(name, std::forward<F>(fn));
				}

				// True if the picture changed since the last render(). Handlers and view_client callbacks run
				// here, right after the engine's own update, so what a handler answers reaches the page with
				// the next update() (in yurba/embed/embed.h it is the same one).
				bool update();
				// How long a host that doesn't draw every frame may wait before the next update(); 0: every frame
				int idle_ms();
				// B8G8R8A8_UNORM, view-sized; pass the same texture each time
				bool render(ID3D11Texture2D* target);
				// premultiplied BGRA, stride >= 4 * width
				bool render(void* bgra, int stride);
				// writes only what changed since the last call, so reuse the buffer
				bool render(void* bgra, int stride, std::vector<rect>& changed);

				std::string url() const;
				std::string title() const;
				bool loading() const;
				int width() const;
				int height() const;

				struct impl;

				impl* internal() const { return m.get(); }

			private:
				view();
				std::unique_ptr<impl> m;
		};
	} // namespace embed
} // namespace yurba
