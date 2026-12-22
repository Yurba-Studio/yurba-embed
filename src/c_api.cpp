#include <yurba/embed/c.h>
#include <yurba/embed/embed.h>
#include <yurba/embed/curl.h>
#include <yurba/html/codec.h>
#include <yurba/html/js/engine.h>
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <climits>
#include <deque>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <thread>
#include <memory>
#include <vector>

namespace embed = yurba::embed;
using Microsoft::WRL::ComPtr;

struct ye_resource
{
		std::string* data;
		std::string* mime;
};

namespace
{
	std::wstring widen(const std::string& s)
	{
		return yurba::html::codec::utf8_to_wide(s);
	}

	std::string str(const char* s)
	{
		return s ? std::string(s) : std::string();
	}

	const char* mime_of(const std::wstring& path)
	{
		const char* mime = yurba::html::codec::mime_of_extension(yurba::html::codec::wide_to_utf8(path));
		return mime ? mime : "application/octet-stream";
	}

	// false for a path that leaves the folder
	bool url_path(std::string rel, std::string& out)
	{
		size_t cut = rel.find_first_of("?#");
		if(cut != std::string::npos) rel.resize(cut);

		out = yurba::html::codec::percent_decode(rel);

		if(out.empty() || out.back() == '/') out += "index.html";

		size_t start = 0;
		while(start <= out.size())
		{
			size_t end = out.find_first_of("/\\", start);
			std::string part = out.substr(start, end == std::string::npos ? std::string::npos : end - start);

			if(part == ".." || part.contains(':')) return false;
			if(end == std::string::npos) break;

			start = end + 1;
		}

		return true;
	}

	bool read_file(const std::wstring& path, std::string& data)
	{
		std::ifstream f(path, std::ios::binary);
		if(!f) return false;

		data.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());

		return true;
	}
} // namespace

struct ye_view final : embed::view_client
{
		std::mutex lock; // the view: every ye_view_ call and the render thread
		std::unique_ptr<embed::view> view;
		std::atomic<DWORD> owner{0}; // the thread that updates the view; read by ye_view_respond from any thread

		struct event
		{
				int type = 0;
				int number = 0;
				uint64_t id = 0;
				std::string name;
				std::string data;
				std::string origin; // the page that sent a message or request; empty for the rest
		};

		std::deque<event> events; // pushed inside view calls, which hold lock
		std::string ev_name;      // the strings of the last polled event
		std::string ev_data;
		std::string ev_origin;
		std::string text; // ye_view_url / ye_view_title

		// answers from other threads, settled by the next update
		std::mutex answers_lock;
		std::vector<std::tuple<uint64_t, bool, std::string>> answers;

		// any thread; the user is set before the handler
		std::atomic<ye_wake_handler> wake_handler{nullptr};
		std::atomic<void*> wake_user{nullptr};

		void wake()
		{
			if(ye_wake_handler h = wake_handler.load()) h(wake_user.load());
		}

		void on_wake() override { wake(); }

		// read on worker threads
		std::shared_mutex res_lock;
		std::vector<std::pair<std::string, std::wstring>> folders;
		ye_resource_handler handler = nullptr;
		void* handler_user = nullptr;

		bool nav_all = true;
		std::vector<std::string> nav_allowed;

		std::mutex files_lock;
		std::map<uint64_t, std::function<void(std::vector<std::string>)>> files;
		uint64_t next_files = 1;

		void push(int type, std::string name, std::string data = std::string(), uint64_t id = 0, int number = 0,
		          std::string origin = std::string())
		{
			// bounded for games that never poll
			if(events.size() > 100000) events.pop_front();
			events.push_back(event{type, number, id, std::move(name), std::move(data), std::move(origin)});
		}

		void settle_answers()
		{
			std::vector<std::tuple<uint64_t, bool, std::string>> take;
			{
				std::lock_guard<std::mutex> g(answers_lock);
				take.swap(answers);
			}

			for(auto& [id, ok, s] : take)
			{
				if(ok)
					view->respond(id, s);
				else
					view->reject(id, s);
			}
		}

		// these run inside view calls, under lock, except load_resource
		void on_loaded(const std::string& url, const std::string& error) override { push(YE_EVENT_LOADED, url, error); }

		void on_title(const std::string& title) override { push(YE_EVENT_TITLE, title); }

		void on_cursor(const std::string& cursor) override { push(YE_EVENT_CURSOR, cursor); }

		void on_console(int level, const std::string& t) override { push(YE_EVENT_CONSOLE, t, std::string(), 0, level); }

		// _from: the sender's origin goes with the event, so a host can tell its own page from a frame
		void on_message_from(const std::string& page_url, const std::string& type, const std::string& json) override
		{
			push(YE_EVENT_MESSAGE, type, json, 0, 0, embed::bridge::origin_of(page_url));
		}

		bool on_request_from(const std::string& page_url, uint64_t id, const std::string& type, const std::string& json) override
		{
			push(YE_EVENT_REQUEST, type, json, id, 0, embed::bridge::origin_of(page_url));
			return true;
		}

		void on_print() override { push(YE_EVENT_PRINT, std::string()); }

		bool on_navigate(const std::string& url) override
		{
			if(nav_all) return true;

			for(const auto& p : nav_allowed)

				if(url.compare(0, p.size(), p) == 0) return true;

			push(YE_EVENT_NAVIGATE, url);
			return false;
		}

		bool on_choose_files(const embed::file_request& r, std::function<void(std::vector<std::string>)> done) override

		{
			uint64_t id;
			{
				std::lock_guard<std::mutex> g(files_lock);
				id = next_files++;
				files[id] = std::move(done);
			}

			embed::json j =
				embed::json::object({{"multiple", r.multiple}, {"directory", r.directory}, {"accept", r.accept}, {"patterns", r.patterns}});

			push(YE_EVENT_CHOOSE_FILES, std::string(), j.dump(), id);

			return true;
		}

		bool load_resource(const std::string& url, std::string& data, std::string& mime) override
		{
			std::shared_lock<std::shared_mutex> g(res_lock);

			if(handler)
			{
				ye_resource r{&data, &mime};
				if(handler(url.c_str(), &r, handler_user)) return true;

				data.clear();
				mime.clear();
			}

			for(const auto& [prefix, folder] : folders)
			{
				if(url.compare(0, prefix.size(), prefix) != 0) continue;

				std::string rel;
				if(!url_path(url.substr(prefix.size()), rel)) return false;

				std::wstring path = folder + L"\\" + widen(rel);
				std::replace(path.begin(), path.end(), L'/', L'\\');

				if(!read_file(path, data)) continue;

				mime = mime_of(path);
				return true;
			}
			return false;
		}
};

namespace
{
	struct guard
	{
			ye_view* v;
			std::unique_lock<std::mutex> lock;

			explicit guard(ye_view* view) : v(view), lock(view->lock) {}
	};

	embed::key key_of(int vk, const char* name, int mods)
	{
		embed::key k;
		k.vk = vk;
		k.name = str(name);

		k.ctrl = (mods & YE_MOD_CTRL) != 0;
		k.shift = (mods & YE_MOD_SHIFT) != 0;
		k.alt = (mods & YE_MOD_ALT) != 0;

		return k;
	}

	embed::mouse_button button_of(int b)
	{
		return b == YE_BUTTON_RIGHT    ? embed::mouse_button::right
		       : b == YE_BUTTON_MIDDLE ? embed::mouse_button::middle
		                               : embed::mouse_button::left;
	}
} // namespace

extern "C"
{
	YE_API int ye_api_version(void)
	{
		return YE_API_VERSION;
	}

	YE_API int ye_initialize(const char* settings_json)
	{
		embed::json j = embed::json::parse(str(settings_json).empty() ? "{}" : str(settings_json));

		embed::settings s;
		s.jit = j["jit"].boolean(true);
		if(j["network"].boolean(true)) s.transport = embed::curl_transport();

		s.cache_dir = widen(j["cache_dir"].str());
		s.storage_dir = widen(j["storage_dir"].str());

		const embed::json& luid = j["adapter_luid"];
		if(luid.is_number())
			s.adapter_luid = (uint64_t) luid.int64();
		else if(luid.is_string())
			s.adapter_luid = strtoull(luid.str().c_str(), nullptr, 0);

		return embed::initialize(s) ? 1 : 0;
	}

	YE_API void ye_shutdown(void)
	{
		embed::shutdown();
	}

	YE_API uint64_t ye_adapter_luid(void)
	{
		return embed::adapter_luid();
	}

	YE_API void* ye_d3d_device(void)
	{
		return embed::d3d_device();
	}

	namespace
	{
		thread_local std::vector<std::unique_ptr<embed::device_lock>> t_device_locks;
	}

	YE_API void ye_device_enter(void)
	{
		t_device_locks.push_back(std::make_unique<embed::device_lock>());
	}

	YE_API void ye_device_leave(void)
	{
		if(!t_device_locks.empty()) t_device_locks.pop_back();
	}

	YE_API uint64_t ye_texture_adapter_luid(void* d3d11_texture)
	{
		auto* tex = static_cast<ID3D11Texture2D*>(d3d11_texture);
		if(!tex) return 0;

		ComPtr<ID3D11Device> dev;
		tex->GetDevice(&dev);

		ComPtr<IDXGIDevice> dxgi;
		ComPtr<IDXGIAdapter> adapter;

		DXGI_ADAPTER_DESC desc = {};

		if(!dev || FAILED(dev.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&desc))) return 0;

		return ((uint64_t) (uint32_t) desc.AdapterLuid.HighPart << 32) | desc.AdapterLuid.LowPart;
	}

	YE_API ye_view* ye_view_create(int width, int height, float scale, int transparent)
	{
		auto* v = new ye_view();

		embed::view_options o;
		o.width = std::max(1, width);
		o.height = std::max(1, height);
		o.scale = scale > 0 ? scale : 1.0f;
		o.transparent = transparent != 0;

		v->view = embed::view::create(o, v);

		if(!v->view)
		{
			delete v;
			return nullptr;
		}

		v->owner = GetCurrentThreadId();
		return v;
	}

	YE_API void ye_view_destroy(ye_view* v)
	{
		if(!v) return;

		{
			// a render running on another thread finishes first
			std::lock_guard<std::mutex> g(v->lock);
			v->view.reset();
		}

		delete v;
	}

	YE_API void ye_view_load(ye_view* v, const char* url)
	{
		if(!v) return;

		guard g(v);
		v->view->load(str(url));
	}

	YE_API void ye_view_load_html(ye_view* v, const char* html, const char* base_url)
	{
		if(!v) return;

		guard g(v);
		v->view->load_html(str(html), base_url ? std::string(base_url) : std::string("https://ui.game/"));
	}

	YE_API void ye_view_resize(ye_view* v, int width, int height, float scale)
	{
		if(!v) return;

		guard g(v);
		v->view->resize(std::max(1, width), std::max(1, height), scale);
	}

	YE_API int ye_view_width(ye_view* v)
	{
		if(!v) return 0;

		guard g(v);
		return v->view->width();
	}

	YE_API int ye_view_height(ye_view* v)
	{
		if(!v) return 0;

		guard g(v);
		return v->view->height();
	}

	YE_API int ye_view_loading(ye_view* v)
	{
		if(!v) return 0;

		guard g(v);
		return v->view->loading() ? 1 : 0;
	}

	YE_API const char* ye_view_url(ye_view* v)
	{
		if(!v) return "";

		guard g(v);
		v->text = v->view->url();
		return v->text.c_str();
	}

	YE_API const char* ye_view_title(ye_view* v)
	{
		if(!v) return "";

		guard g(v);
		v->text = v->view->title();
		return v->text.c_str();
	}

	YE_API void ye_view_serve_folder(ye_view* v, const char* url_prefix, const char* folder)
	{
		if(!v || !url_prefix || !folder) return;

		std::wstring f = widen(folder);
		std::replace(f.begin(), f.end(), L'/', L'\\');

		while(!f.empty() && f.back() == L'\\')
			f.pop_back();

		std::unique_lock<std::shared_mutex> g(v->res_lock);
		v->folders.push_back({url_prefix, f});
	}

	YE_API void ye_view_set_resource_handler(ye_view* v, ye_resource_handler handler, void* user)
	{
		if(!v) return;

		std::unique_lock<std::shared_mutex> g(v->res_lock);
		v->handler = handler;
		v->handler_user = user;
	}

	YE_API void ye_resource_set(ye_resource* out, const void* data, int size, const char* mime)
	{
		if(!out) return;

		out->data->assign((const char*) data, data && size > 0 ? (size_t) size : 0);
		*out->mime = str(mime);
	}

	YE_API void ye_view_mouse_move(ye_view* v, int x, int y)
	{
		if(!v) return;

		guard g(v);
		v->view->mouse_move(x, y);
	}

	YE_API void ye_view_mouse_down(ye_view* v, int x, int y, int button)
	{
		if(!v) return;

		guard g(v);
		v->view->mouse_down(x, y, button_of(button));
	}

	YE_API void ye_view_mouse_up(ye_view* v, int x, int y, int button)
	{
		if(!v) return;

		guard g(v);
		v->view->mouse_up(x, y, button_of(button));
	}

	YE_API void ye_view_mouse_wheel(ye_view* v, int x, int y, float delta_y, float delta_x)
	{
		if(!v) return;

		guard g(v);
		v->view->mouse_wheel(x, y, delta_y, delta_x);
	}

	YE_API void ye_view_mouse_leave(ye_view* v)
	{
		if(!v) return;

		guard g(v);
		v->view->mouse_leave();
	}

	YE_API int ye_view_key_down(ye_view* v, int vk, const char* key, int mods)
	{
		if(!v) return 0;

		guard g(v);
		return v->view->key_down(key_of(vk, key, mods)) ? 1 : 0;
	}

	YE_API void ye_view_key_up(ye_view* v, int vk, const char* key, int mods)
	{
		if(!v) return;

		guard g(v);
		v->view->key_up(key_of(vk, key, mods));
	}

	YE_API void ye_view_char(ye_view* v, uint32_t ch)
	{
		if(!v) return;

		guard g(v);

		if(ch >= 0x10000 && ch <= 0x10FFFF)
		{
			ch -= 0x10000;
			v->view->char_input(0xD800 + (ch >> 10));
			v->view->char_input(0xDC00 + (ch & 0x3FF));
			return;
		}

		v->view->char_input(ch);
	}

	YE_API void ye_view_set_focus(ye_view* v, int focused)
	{
		if(!v) return;

		guard g(v);
		v->view->set_focus(focused != 0);
	}

	YE_API int ye_view_hit_test(ye_view* v, int x, int y)
	{
		if(!v) return 0;

		guard g(v);
		return v->view->hit_test(x, y) ? 1 : 0;
	}

	YE_API int ye_view_caret_rect(ye_view* v, int* xywh)
	{
		if(!v || !xywh) return 0;

		guard g(v);
		return v->view->caret_rect(xywh[0], xywh[1], xywh[2], xywh[3]) ? 1 : 0;
	}

	YE_API void ye_view_send(ye_view* v, const char* type, const char* data_json)
	{
		if(!v) return;

		guard g(v);
		v->view->send(str(type), str(data_json));
	}

	YE_API void ye_view_eval(ye_view* v, const char* script)
	{
		if(!v) return;

		guard g(v);
		v->view->eval(str(script));
	}

	YE_API void ye_view_trim_memory(ye_view* v)
	{
		if(!v) return;

		guard g(v);
		v->view->trim_memory();
	}

	YE_API void ye_view_respond(ye_view* v, uint64_t id, const char* result_json)
	{
		if(!v) return;

		// scripts belong to the view's thread
		if(GetCurrentThreadId() == v->owner)
		{
			guard g(v);
			v->view->respond(id, str(result_json));
			return;
		}

		{
			std::lock_guard<std::mutex> g(v->answers_lock);
			v->answers.emplace_back(id, true, str(result_json));
		}

		v->wake();
	}

	YE_API void ye_view_reject(ye_view* v, uint64_t id, const char* message)
	{
		if(!v) return;

		if(GetCurrentThreadId() == v->owner)
		{
			guard g(v);
			v->view->reject(id, str(message));
			return;
		}

		{
			std::lock_guard<std::mutex> g(v->answers_lock);
			v->answers.emplace_back(id, false, str(message));
		}

		v->wake();
	}

	YE_API void ye_view_set_navigation(ye_view* v, const char* allowed_prefixes_json)
	{
		if(!v) return;

		guard g(v);

		v->nav_allowed.clear();
		v->nav_all = !allowed_prefixes_json;

		if(!allowed_prefixes_json) return;

		embed::json j = embed::json::parse(allowed_prefixes_json);

		for(size_t i = 0; i < j.size(); i++)
			if(j[i].is_string()) v->nav_allowed.push_back(j[i].str());
	}

	YE_API void ye_view_choose_files_answer(ye_view* v, uint64_t id, const char* paths_json)
	{
		if(!v) return;

		std::function<void(std::vector<std::string>)> done;
		{
			std::lock_guard<std::mutex> g(v->files_lock);
			auto it = v->files.find(id);
			if(it == v->files.end()) return;

			done = std::move(it->second);
			v->files.erase(it);
		}

		std::vector<std::string> paths;

		if(paths_json)
		{
			embed::json j = embed::json::parse(paths_json);
			for(size_t i = 0; i < j.size(); i++)
				if(j[i].is_string()) paths.push_back(j[i].str());
		}

		done(std::move(paths));
	}

	YE_API int ye_view_poll_event(ye_view* v, ye_event* e)
	{
		if(!v || !e) return 0;

		guard g(v);

		if(v->events.empty()) return 0;

		ye_view::event& x = v->events.front();

		v->ev_name = std::move(x.name);
		v->ev_data = std::move(x.data);
		v->ev_origin = std::move(x.origin);

		e->type = x.type;
		e->number = x.number;
		e->id = x.id;
		e->name = v->ev_name.c_str();
		e->data = v->ev_data.c_str();

		v->events.pop_front();
		return 1;
	}

	YE_API const char* ye_view_event_origin(ye_view* v)
	{
		if(!v) return "";

		guard g(v);
		return v->ev_origin.c_str();
	}

	YE_API int ye_view_update(ye_view* v)
	{
		if(!v) return 0;

		guard g(v);

		v->owner = GetCurrentThreadId();
		v->settle_answers();

		return v->view->update() ? 1 : 0;
	}

	YE_API int ye_view_idle_ms(ye_view* v)
	{
		if(!v) return 0;

		{
			std::lock_guard<std::mutex> g(v->answers_lock);
			if(!v->answers.empty()) return 0;
		}

		guard g(v);
		return v->view->idle_ms();
	}

	YE_API void ye_view_set_wake_handler(ye_view* v, ye_wake_handler handler, void* user)
	{
		if(!v) return;

		v->wake_handler = nullptr;
		v->wake_user = user;
		v->wake_handler = handler;
	}

	YE_API int ye_view_render_bgra(ye_view* v, void* bgra, int stride)
	{
		if(!v || !bgra) return 0;

		guard g(v);
		return v->view->render(bgra, stride) ? 1 : 0;
	}

	YE_API int ye_view_render_bgra_changed(ye_view* v, void* bgra, int stride, int* rects, int max_rects)
	{
		if(!v || !bgra) return -1;

		guard g(v);

		std::vector<embed::rect> changed;
		if(!v->view->render(bgra, stride, changed)) return -1;

		if(!rects || max_rects <= 0) return (int) changed.size();

		if((int) changed.size() > max_rects)
		{
			int x0 = INT_MAX;
			int y0 = INT_MAX;
			int x1 = INT_MIN;
			int y1 = INT_MIN;

			for(const auto& r : changed)
			{
				x0 = std::min(x0, r.x);
				y0 = std::min(y0, r.y);
				x1 = std::max(x1, r.x + r.width);
				y1 = std::max(y1, r.y + r.height);
			}

			changed.assign(1, embed::rect{x0, y0, x1 - x0, y1 - y0});
		}

		for(size_t i = 0; i < changed.size(); i++)
		{
			rects[i * 4 + 0] = changed[i].x;
			rects[i * 4 + 1] = changed[i].y;
			rects[i * 4 + 2] = changed[i].width;
			rects[i * 4 + 3] = changed[i].height;
		}

		return (int) changed.size();
	}

	YE_API int ye_view_render_d3d11(ye_view* v, void* d3d11_texture)
	{
		if(!v || !d3d11_texture) return 0;

		guard g(v);
		return v->view->render(static_cast<ID3D11Texture2D*>(d3d11_texture)) ? 1 : 0;
	}
} // extern "C"

// for yurba-snapshot, which makes the file next to this DLL (YurbaHTML-JS/cmake/YurbaSnapshot.cmake)
extern "C" __declspec(dllexport) int yurba_write_snapshot(const wchar_t* file)
{
	return file && yurba::html::js::write_snapshot(file) ? 1 : 0;
}
