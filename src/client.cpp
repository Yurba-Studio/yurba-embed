// The DLL is loaded by hand, so a program has no import of it and may keep it anywhere.

#include <yurba/embed/client.h>
#include "origin.h"

#include <windows.h>

#include <yurba/embed/c.h>

#include <atomic>
#include <cstdio>
#include <mutex>

namespace yurba
{
	namespace embed
	{
		namespace
		{
			// the DLL's functions; a member's name is its symbol without "ye_"
			struct engine
			{
					decltype(&ye_api_version) api_version = nullptr;
					decltype(&ye_initialize) initialize = nullptr;
					decltype(&ye_shutdown) shutdown = nullptr;
					decltype(&ye_adapter_luid) adapter_luid = nullptr;
					decltype(&ye_d3d_device) d3d_device = nullptr;
					decltype(&ye_device_enter) device_enter = nullptr;
					decltype(&ye_device_leave) device_leave = nullptr;
					decltype(&ye_view_create) view_create = nullptr;
					decltype(&ye_view_destroy) view_destroy = nullptr;
					decltype(&ye_view_load) view_load = nullptr;
					decltype(&ye_view_load_html) view_load_html = nullptr;
					decltype(&ye_view_resize) view_resize = nullptr;
					decltype(&ye_view_width) view_width = nullptr;
					decltype(&ye_view_height) view_height = nullptr;
					decltype(&ye_view_loading) view_loading = nullptr;
					decltype(&ye_view_url) view_url = nullptr;
					decltype(&ye_view_title) view_title = nullptr;
					decltype(&ye_view_serve_folder) view_serve_folder = nullptr;
					decltype(&ye_view_set_resource_handler) view_set_resource_handler = nullptr;
					decltype(&ye_resource_set) resource_set = nullptr;
					decltype(&ye_view_mouse_move) view_mouse_move = nullptr;
					decltype(&ye_view_mouse_down) view_mouse_down = nullptr;
					decltype(&ye_view_mouse_up) view_mouse_up = nullptr;
					decltype(&ye_view_mouse_wheel) view_mouse_wheel = nullptr;
					decltype(&ye_view_mouse_leave) view_mouse_leave = nullptr;
					decltype(&ye_view_key_down) view_key_down = nullptr;
					decltype(&ye_view_key_up) view_key_up = nullptr;
					decltype(&ye_view_char) view_char = nullptr;
					decltype(&ye_view_set_focus) view_set_focus = nullptr;
					decltype(&ye_view_hit_test) view_hit_test = nullptr;
					decltype(&ye_view_caret_rect) view_caret_rect = nullptr;
					decltype(&ye_view_send) view_send = nullptr;
					decltype(&ye_view_eval) view_eval = nullptr;
					decltype(&ye_view_trim_memory) view_trim_memory = nullptr;
					decltype(&ye_view_respond) view_respond = nullptr;
					decltype(&ye_view_reject) view_reject = nullptr;
					decltype(&ye_view_set_navigation) view_set_navigation = nullptr;
					decltype(&ye_view_choose_files_answer) view_choose_files_answer = nullptr;
					decltype(&ye_view_poll_event) view_poll_event = nullptr;
					decltype(&ye_view_event_origin) view_event_origin = nullptr;
					decltype(&ye_view_update) view_update = nullptr;
					decltype(&ye_view_idle_ms) view_idle_ms = nullptr;
					decltype(&ye_view_set_wake_handler) view_set_wake_handler = nullptr;
					decltype(&ye_view_render_bgra) view_render_bgra = nullptr;
					decltype(&ye_view_render_bgra_changed) view_render_bgra_changed = nullptr;
					decltype(&ye_view_render_d3d11) view_render_d3d11 = nullptr;
			};

			engine g;
			HMODULE g_module = nullptr;

			std::string narrow(const std::wstring& text)
			{
				if(text.empty()) return std::string();

				int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), (int) text.size(), nullptr, 0, nullptr, nullptr);

				std::string out((size_t) size, '\0');
				WideCharToMultiByte(CP_UTF8, 0, text.data(), (int) text.size(), out.data(), size, nullptr, nullptr);

				return out;
			}
		} // namespace

		bool load_engine(const std::wstring& dll_path)
		{
			if(g_module) return true;

			HMODULE module = LoadLibraryExW(dll_path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
			if(!module) return false;

			engine e;
			bool ok = true;
#define YE_BIND(name)                                                                                                                      \
	e.name = reinterpret_cast<decltype(e.name)>(GetProcAddress(module, "ye_" #name));                                                      \
	if(!e.name) ok = false;

			YE_BIND(api_version)
			YE_BIND(initialize)
			YE_BIND(shutdown)
			YE_BIND(adapter_luid)
			YE_BIND(d3d_device)
			YE_BIND(device_enter)
			YE_BIND(device_leave)
			YE_BIND(view_create)
			YE_BIND(view_destroy)
			YE_BIND(view_load)
			YE_BIND(view_load_html)
			YE_BIND(view_resize)
			YE_BIND(view_width)
			YE_BIND(view_height)
			YE_BIND(view_loading)
			YE_BIND(view_url)
			YE_BIND(view_title)
			YE_BIND(view_serve_folder)
			YE_BIND(view_set_resource_handler)
			YE_BIND(resource_set)
			YE_BIND(view_mouse_move)
			YE_BIND(view_mouse_down)
			YE_BIND(view_mouse_up)
			YE_BIND(view_mouse_wheel)
			YE_BIND(view_mouse_leave)
			YE_BIND(view_key_down)
			YE_BIND(view_key_up)
			YE_BIND(view_char)
			YE_BIND(view_set_focus)
			YE_BIND(view_hit_test)
			YE_BIND(view_caret_rect)
			YE_BIND(view_send)
			YE_BIND(view_eval)
			YE_BIND(view_trim_memory)
			YE_BIND(view_respond)
			YE_BIND(view_reject)
			YE_BIND(view_set_navigation)
			YE_BIND(view_choose_files_answer)
			YE_BIND(view_poll_event)
			YE_BIND(view_event_origin)
			YE_BIND(view_update)
			YE_BIND(view_idle_ms)
			YE_BIND(view_set_wake_handler)
			YE_BIND(view_render_bgra)
			YE_BIND(view_render_bgra_changed)
			YE_BIND(view_render_d3d11)

#undef YE_BIND

			// an older DLL has no ye_view_event_origin, and then the bridge could not tell pages apart
			if(!ok || e.api_version() < YE_API_VERSION)
			{
				FreeLibrary(module);
				return false;
			}

			g = e;
			g_module = module;
			return true;
		}

		bool engine_loaded()
		{
			return g_module != nullptr;
		}

		bool initialize(const settings& s)
		{
			if(!g_module) return false;

			// the LUID goes as hex text: as a JSON number it would lose bits above 2^53
			char luid[32] = {};
			sprintf_s(luid, "0x%llx", (unsigned long long) s.adapter_luid);

			json options = json::object({
				{"jit", s.jit},
				{"network", s.network},
				{"cache_dir", narrow(s.cache_dir)},
				{"storage_dir", narrow(s.storage_dir)},
				{"adapter_luid", std::string(luid)},
			});

			return g.initialize(options.dump().c_str()) != 0;
		}

		uint64_t adapter_luid()
		{
			return g_module ? g.adapter_luid() : 0;
		}

		ID3D11Device* d3d_device()
		{
			return g_module ? (ID3D11Device*) g.d3d_device() : nullptr;
		}

		device_lock::device_lock()
		{
			if(g_module) g.device_enter();
		}

		device_lock::~device_lock()
		{
			if(g_module) g.device_leave();
		}

		void shutdown()
		{
			if(g_module) g.shutdown();
		}

		void bridge::unexpose(const std::string& name)
		{
			if(name.size() > 2 && name.compare(name.size() - 2, 2, ".*") == 0)
			{
				std::string prefix = name.substr(0, name.size() - 1);
				for(auto it = m_handlers.begin(); it != m_handlers.end();)
				{
					if(it->first.compare(0, prefix.size(), prefix) == 0)
						it = m_handlers.erase(it);
					else
						++it;
				}
				return;
			}

			m_handlers.erase(name);
		}

		std::string bridge::origin_of(const std::string& url)
		{
			return detail::origin_of(url);
		}

		void bridge::trust(const std::string& origin)
		{
			std::string o = origin_of(origin);
			if(!o.empty()) m_origins.push_back(o);
		}

		bool bridge::trusted(const std::string& page_url) const
		{
			if(m_origins.empty()) return true;

			std::string o = origin_of(page_url);

			for(const auto& t : m_origins)
			{
				if(t == o) return true;
			}

			return false;
		}

		// What a reply needs after the handler is gone. The view clears the pointer when it dies, so a late answer is dropped.
		struct view_link
		{
				std::mutex lock;
				ye_view* v = nullptr;
		};

		struct reply::state
		{
				std::shared_ptr<view_link> link;
				uint64_t id = 0;
				std::atomic<bool> done{false};

				~state()
				{
					// a dropped reply is a rejected call, as in yurba/embed/embed.h
					if(!done.exchange(true) && link)
					{
						std::lock_guard<std::mutex> g2(link->lock);
						if(link->v) g.view_reject(link->v, id, "the handler never answered");
					}
				}
		};

		struct view::impl
		{
				ye_view* v = nullptr;
				view_client* client = nullptr;
				std::shared_ptr<bridge> br;
				std::shared_ptr<view_link> link = std::make_shared<view_link>();
				std::string origin; // the page of the event being dispatched

				static void wake_trampoline(void* user)
				{
					impl* m = static_cast<impl*>(user);

					if(m && m->client) m->client->on_wake();
				}

				static int resource_trampoline(const char* url, ye_resource* out, void* user)
				{
					impl* m = static_cast<impl*>(user);
					if(!m || !m->client || !url) return 0;

					std::string data;
					std::string mime;
					if(!m->client->load_resource(url, data, mime)) return 0;

					g.resource_set(out, data.data(), (int) data.size(), mime.empty() ? nullptr : mime.c_str());
					return 1;
				}
		};

		void reply::resolve() const
		{
			if(!m || m->done.exchange(true)) return;

			std::lock_guard<std::mutex> g2(m->link->lock);
			if(m->link->v) g.view_respond(m->link->v, m->id, nullptr);
		}

		void reply::resolve(json value) const
		{
			if(!m || m->done.exchange(true)) return;

			const std::string text = value.dump();

			std::lock_guard<std::mutex> g2(m->link->lock);
			if(m->link->v) g.view_respond(m->link->v, m->id, text.c_str());
		}

		void reply::reject(const std::string& message) const
		{
			if(!m || m->done.exchange(true)) return;

			std::lock_guard<std::mutex> g2(m->link->lock);
			if(m->link->v) g.view_reject(m->link->v, m->id, message.c_str());
		}

		bool reply::settled() const
		{
			return !m || m->done.load();
		}

		reply call::defer()
		{
			m_deferred = true;
			return m_make();
		}

		void bridge::handle(view& v, const std::string& page_url, uint64_t id, const std::string& request)
		{
			if(!trusted(page_url))
			{
				v.reject(id, "yurba.native: " + origin_of(page_url) + " may not call the application's functions");
				return;
			}

			json req = json::parse(request);
			const std::string name = req["name"].str();
			json args = req["args"];
			if(!args.is_array()) args = json::array();

			auto it = m_handlers.find(name);
			if(it == m_handlers.end())
			{
				v.reject(id, "yurba.native." + name + " is not a function");
				return;
			}

			std::shared_ptr<reply::state> deferred;

			view::impl* m = v.internal();
			call c(v, page_url,
			       [&deferred, m, id]
			       {
					   if(!deferred)
					   {
						   deferred = std::make_shared<reply::state>();
						   deferred->link = m->link;
						   deferred->id = id;
					   }
					   return reply(deferred);
				   });

			try
			{
				json result = it->second(args, c);

				if(c.deferred()) return; // the handler answers later through its reply

				if(!c.has_result())
					v.respond(id); // undefined
				else
					v.respond(id, result.dump());
			}
			catch(const std::exception& e)
			{
				if(!c.deferred()) v.reject(id, e.what());
			}
		}

		std::unique_ptr<view> view::create(const view_options& options, view_client* client)
		{
			if(!g_module) return nullptr;

			ye_view* raw = g.view_create(options.width, options.height, options.scale, options.transparent ? 1 : 0);
			if(!raw) return nullptr;

			std::unique_ptr<view> out(new view());
			out->m->v = raw;
			out->m->client = client;
			out->m->link->v = raw;

			if(client)
			{
				g.view_set_resource_handler(raw, &impl::resource_trampoline, out->m.get());
				g.view_set_wake_handler(raw, &impl::wake_trampoline, out->m.get());
			}

			return out;
		}

		view::view() : m(new impl())
		{
		}

		view::~view()
		{
			{
				// after this an answer from another thread is dropped, not sent to a dead view
				std::lock_guard<std::mutex> g2(m->link->lock);
				m->link->v = nullptr;
			}

			if(m->v)
			{
				g.view_set_resource_handler(m->v, nullptr, nullptr);
				g.view_set_wake_handler(m->v, nullptr, nullptr);
				g.view_destroy(m->v);
			}
		}

		void view::load(const std::string& url)
		{
			// everything outside this origin is refused and reported to on_navigate
			const std::string origin = bridge::origin_of(url);
			if(!origin.empty()) g.view_set_navigation(m->v, json::array({json(origin + "/")}).dump().c_str());

			g.view_load(m->v, url.c_str());
		}

		void view::load_html(const std::string& html, const std::string& base_url)
		{
			const std::string origin = bridge::origin_of(base_url);
			if(!origin.empty()) g.view_set_navigation(m->v, json::array({json(origin + "/")}).dump().c_str());

			g.view_load_html(m->v, html.c_str(), base_url.empty() ? nullptr : base_url.c_str());
		}

		void view::resize(int width, int height, float scale)
		{
			g.view_resize(m->v, width, height, scale);
		}

		void view::serve_folder(const std::string& url_prefix, const std::wstring& folder)
		{
			g.view_serve_folder(m->v, url_prefix.c_str(), narrow(folder).c_str());
		}

		void view::mouse_move(int x, int y)
		{
			g.view_mouse_move(m->v, x, y);
		}

		void view::mouse_down(int x, int y, mouse_button button)
		{
			g.view_mouse_down(m->v, x, y, (int) button);
		}

		void view::mouse_up(int x, int y, mouse_button button)
		{
			g.view_mouse_up(m->v, x, y, (int) button);
		}

		void view::mouse_wheel(int x, int y, float delta_y, float delta_x)
		{
			g.view_mouse_wheel(m->v, x, y, delta_y, delta_x);
		}

		void view::mouse_leave()
		{
			g.view_mouse_leave(m->v);
		}

		bool view::key_down(const key& k)
		{
			const int mods = (k.ctrl ? YE_MOD_CTRL : 0) | (k.shift ? YE_MOD_SHIFT : 0) | (k.alt ? YE_MOD_ALT : 0);
			return g.view_key_down(m->v, k.vk, k.name.empty() ? nullptr : k.name.c_str(), mods) != 0;
		}

		void view::key_up(const key& k)
		{
			const int mods = (k.ctrl ? YE_MOD_CTRL : 0) | (k.shift ? YE_MOD_SHIFT : 0) | (k.alt ? YE_MOD_ALT : 0);
			g.view_key_up(m->v, k.vk, k.name.empty() ? nullptr : k.name.c_str(), mods);
		}

		void view::char_input(uint32_t ch)
		{
			g.view_char(m->v, ch);
		}

		void view::set_focus(bool focused)
		{
			g.view_set_focus(m->v, focused ? 1 : 0);
		}

		bool view::caret_rect(int& x, int& y, int& width, int& height)
		{
			int xywh[4] = {};
			if(!g.view_caret_rect(m->v, xywh)) return false;

			x = xywh[0];
			y = xywh[1];
			width = xywh[2];
			height = xywh[3];
			return true;
		}

		bool view::hit_test(int x, int y)
		{
			return g.view_hit_test(m->v, x, y) != 0;
		}

		void view::send(const std::string& type, const std::string& json_text)
		{
			g.view_send(m->v, type.c_str(), json_text.empty() ? nullptr : json_text.c_str());
		}

		void view::respond(uint64_t id, const std::string& json_text)
		{
			g.view_respond(m->v, id, json_text.empty() ? nullptr : json_text.c_str());
		}

		void view::reject(uint64_t id, const std::string& text)
		{
			g.view_reject(m->v, id, text.c_str());
		}

		void view::eval(const std::string& script)
		{
			g.view_eval(m->v, script.c_str());
		}

		void view::trim_memory()
		{
			g.view_trim_memory(m->v);
		}

		void view::set_bridge(std::shared_ptr<embed::bridge> b)
		{
			m->br = std::move(b);
		}

		std::shared_ptr<bridge> view::get_bridge() const
		{
			return m->br;
		}

		bool view::update()
		{
			const bool changed = g.view_update(m->v) != 0;

			ye_event event{};

			while(g.view_poll_event(m->v, &event))
			{
				const char* origin = g.view_event_origin(m->v);
				m->origin = origin ? origin : "";
				const std::string name = event.name ? event.name : "";
				const std::string data = event.data ? event.data : "";

				switch(event.type)
				{
				case YE_EVENT_LOADED:
					if(m->client) m->client->on_loaded(name, data);
					break;
				case YE_EVENT_TITLE:
					if(m->client) m->client->on_title(name);
					break;
				case YE_EVENT_CURSOR:
					if(m->client) m->client->on_cursor(name);
					break;
				case YE_EVENT_CONSOLE:
					if(m->client) m->client->on_console(event.number, name);
					break;
				case YE_EVENT_MESSAGE:
					if(m->client) m->client->on_message_from(m->origin, name, data);
					break;
				case YE_EVENT_REQUEST:
					if(name == "yurba.native" && m->br)
					{
						m->br->handle(*this, m->origin, event.id, data);
					}
					else if(!m->client || !m->client->on_request_from(m->origin, event.id, name, data))
					{
						reject(event.id, "No handler for the request \"" + name + "\"");
					}
					break;
				case YE_EVENT_NAVIGATE:
					if(m->client) m->client->on_navigate(name);
					break;
				case YE_EVENT_PRINT:
					if(m->client) m->client->on_print();
					break;
				case YE_EVENT_CHOOSE_FILES:
				{
					const json request = json::parse(data);
					file_request r;
					r.multiple = request["multiple"].boolean();
					r.directory = request["directory"].boolean();
					r.accept = request["accept"].str();
					r.patterns = request["patterns"].str();

					const uint64_t id = event.id;

					// the view may be gone when the answer comes
					auto done = [link = m->link, id](std::vector<std::string> paths)
					{
						json list = json::array();
						for(const std::string& path : paths)
							list.push_back(json(path));
						std::lock_guard<std::mutex> guard(link->lock);
						if(link->v) g.view_choose_files_answer(link->v, id, list.dump().c_str());
					};

					if(!m->client || !m->client->on_choose_files(r, done)) done({});
					break;
				}
				default:
					break;
				}
			}

			return changed;
		}

		int view::idle_ms()
		{
			return g.view_idle_ms(m->v);
		}

		bool view::render(ID3D11Texture2D* target)
		{
			return g.view_render_d3d11(m->v, target) != 0;
		}

		bool view::render(void* bgra, int stride)
		{
			return g.view_render_bgra(m->v, bgra, stride) != 0;
		}

		bool view::render(void* bgra, int stride, std::vector<rect>& changed)
		{
			// more boxes than this merge into one, as in the engine
			constexpr int kMaxRects = 32;
			int boxes[kMaxRects * 4] = {};

			const int count = g.view_render_bgra_changed(m->v, bgra, stride, boxes, kMaxRects);
			if(count < 0) return false;

			changed.clear();
			for(int i = 0; i < count; i++)
			{
				rect r;
				r.x = boxes[i * 4];
				r.y = boxes[i * 4 + 1];
				r.width = boxes[i * 4 + 2];
				r.height = boxes[i * 4 + 3];
				changed.push_back(r);
			}

			return true;
		}

		std::string view::url() const
		{
			const char* text = g.view_url(m->v);
			return text ? text : "";
		}

		std::string view::title() const
		{
			const char* text = g.view_title(m->v);
			return text ? text : "";
		}

		bool view::loading() const
		{
			return g.view_loading(m->v) != 0;
		}

		int view::width() const
		{
			return g.view_width(m->v);
		}

		int view::height() const
		{
			return g.view_height(m->v);
		}
	} // namespace embed
} // namespace yurba
