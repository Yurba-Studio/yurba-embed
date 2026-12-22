#pragma once

#include <yurba/embed/embed.h>
#include <yurba/display/video.h>
#include <yurba/html/render/container.h>
#include <yurba/html/render/print.h>
#if YURBA_EMBED_DEVTOOLS
#include <yurba/html/devtools/devtools.h>
#include <yurba/html/devtools/remote.h>
#else
#include "devtools_none.h"
#endif
#include "a11y.h"
#include <yurba/html/render/tiles.h>
#include <yurba/html/render/offscreen.h>
#include <yurba/html/js/media.h>
#include <yurba/html/render/image_decoder.h>
#include <yurba/html/font_decoder.h>
#include <yurba/html/js/engine.h>
#include <yurba/html/js/cors.h>
#include <yurba/html/net/net.h>
#include <yurba/html/net/js.h>
#include <yurba/html/net/transport.h>
#include <yurba/html/net/cookies.h>
#include <yurba/html/js/web_storage.h>
#include <yurba/html/js/idb_store.h>
#include <yurba/html/js/code_cache.h>
#include <yurba/html/el_image.h>
#include <yurba/html/el_control.h>
#include <yurba/html/el_media.h>
#include <yurba/html/display_list.h>
#include <yurba/html/render_item.h>
#include <yurba/html/url.h>
#include <yurba/html/codec.h>
#include <windows.h>
#include <d3d11_4.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <climits>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace yurba
{
	namespace embed
	{
		namespace detail
		{
			inline std::atomic<bool> g_initialized{false};
			inline bool g_storage = false;
			inline std::atomic<ULONGLONG> g_storage_flushed{0};

			inline std::string lower(const std::string& s)
			{
				return html::codec::ascii_lower(s);
			}

			inline bool starts_with_nocase(const std::string& s, const char* prefix)
			{
				return html::codec::istarts_with(s, prefix);
			}

			inline std::wstring widen(const std::string& s)
			{
				return html::codec::utf8_to_wide(s);
			}

			inline std::string narrow(const std::wstring& w)
			{
				return html::codec::wide_to_utf8(w);
			}

			inline bool has_scheme(const std::string& url)
			{
				size_t colon = url.find(':');

				// a drive letter isn't a scheme
				return colon != std::string::npos && colon > 1 && url.find_first_of("/\\?#") > colon;
			}

			// these pages may not read the disk
			inline bool remote_page(const std::string& page_url)
			{
				return starts_with_nocase(page_url, "http:") || starts_with_nocase(page_url, "https:") ||
				       starts_with_nocase(page_url, "data:") || starts_with_nocase(page_url, "blob:");
			}

			inline std::string file_url(const std::string& path)
			{
				if(has_scheme(path)) return path;

				wchar_t full[MAX_PATH * 4];

				std::wstring w = widen(path);
				if(GetFullPathNameW(w.c_str(), ARRAYSIZE(full), full, nullptr)) w = full;

				std::string u = narrow(w);
				std::replace(u.begin(), u.end(), '\\', '/');

				return "file:///" + u;
			}

			inline std::string resolve(const std::string& url, const std::string& base)
			{
				if(base.empty() || has_scheme(url)) return url;

				return html::resolve_url(base, url);
			}

			inline std::wstring file_path(const std::string& url)
			{
				if(!starts_with_nocase(url, "file:")) return has_scheme(url) ? std::wstring() : widen(url);

				std::string p = url.substr(5);

				while(p.size() > 1 && p[0] == '/' && p[1] == '/')
					p.erase(0, 1);
				if(p.size() > 2 && p[0] == '/' && p[2] == ':') p.erase(0, 1);
				p = p.substr(0, p.find_first_of("?#"));

				std::string d = html::codec::percent_decode(p);
				std::replace(d.begin(), d.end(), '/', '\\');

				return widen(d);
			}

			inline const char* mime_of(const std::wstring& path)
			{
				const char* mime = html::codec::mime_of_extension(narrow(path));

				return mime ? mime : "application/octet-stream";
			}

			struct resource
			{
					int status = 0;
					std::string status_text;
					std::string body;
					std::string mime;
					std::string final_url;
					html::net::header_list headers;
					std::string error;

					bool ok() const { return error.empty() && status >= 200 && status < 300; }

					std::string charset() const
					{
						std::string m = lower(mime);
						size_t p = m.find("charset=");

						if(p == std::string::npos) return {};

						std::string cs = m.substr(p + 8);
						cs = cs.substr(0, cs.find_first_of("; "));
						std::erase(cs, '"');

						return cs;
					}

					std::string mime_type() const { return lower(mime.substr(0, mime.find(';'))); }
			};

			// shared by a view and its pages; pages use it from their loader threads too
			struct dt_link
			{
					std::mutex lock;
					std::shared_ptr<html::devtools::backend> backend;
					std::weak_ptr<html::devtools::session> frontend;
					std::deque<html::devtools::console_entry> console;

					std::shared_ptr<html::devtools::backend> get()
					{
						std::lock_guard<std::mutex> guard(lock);

						return backend;
					}

					std::shared_ptr<html::net::monitor> monitor()
					{
						auto b = get();

						return b ? std::static_pointer_cast<html::net::monitor>(b->net()) : nullptr;
					}
			};

			// load_resource answers never reach the network, so devtools sees them here
			inline void monitor_served(const std::shared_ptr<html::net::monitor>& mon, const std::string& url, const char* kind,
			                           const std::string& data, const std::string& mime)
			{
				if(!mon) return;

				static std::atomic<uint64_t> next_id{1ull << 60};

				uint64_t id = next_id++;

				html::net::request req;
				req.url = url;
				req.kind = kind ? kind : "fetch";

				mon->on_start(id, req);

				html::net::response_head head;
				head.status = 200;
				head.status_text = "OK";
				head.url = url;
				head.content_type = mime;
				head.headers.emplace_back("content-type", mime);

				mon->on_head(id, head);

				if(!data.empty()) mon->on_data(id, data.data(), data.size());

				html::net::timing t;
				t.received = (long long) data.size();

				mon->on_finish(id, std::string(), t);
			}

			// what the client's load_resource gave, as a response
			inline resource served_resource(const std::string& url, std::string&& data, std::string&& mime, const char* kind,
			                                const std::shared_ptr<html::net::monitor>& mon)
			{
				resource r;
				r.final_url = url;

				monitor_served(mon, url, kind, data, mime);

				r.status = 200;
				r.status_text = "OK";
				r.body = std::move(data);
				r.mime = std::move(mime);
				r.headers.emplace_back("content-type", r.mime);

				return r;
			}

			// client: nullptr when it was asked already; crossorigin: the attribute, an answer that fails its check is an error
			inline resource fetch_resource(view_client* client, const std::string& url, const char* kind, const std::string& page_url,
			                               const std::string* post_body = nullptr, const std::string& post_type = {},
			                               const std::shared_ptr<html::net::monitor>& mon = nullptr, const char* crossorigin = nullptr)
			{
				resource r;
				r.final_url = url;
				std::string data;
				std::string mime;
				if(client && client->load_resource(url, data, mime))
					return served_resource(url, std::move(data), std::move(mime), kind, mon);

				if(starts_with_nocase(url, "http:") || starts_with_nocase(url, "https:") || starts_with_nocase(url, "data:"))
				{
					html::net::request req;
					req.url = url;
					if(kind) req.kind = kind;
					req.monitor = mon;
					req.navigation = kind && !strcmp(kind, "document");

					if(!page_url.empty())
					{
						req.referer = page_url;
						req.site_for_cookies = page_url;
					}

					if(post_body)
					{
						req.method = "POST";
						req.body = *post_body;
						req.headers.emplace_back("Content-Type", post_type.empty() ? "application/x-www-form-urlencoded" : post_type);
					}

					const std::string origin = html::js::cors::origin_of(page_url);
					const bool cors = crossorigin && remote_page(page_url) && html::js::cors::origin_of(url) != origin;
					const bool credentials = cors && html::codec::iequals(crossorigin, "use-credentials");

					if(cors)
					{
						html::net::set_anonymous_cors(req, origin);
						req.cookies = credentials;
					}

					html::net::response resp = html::net::fetch(req);

					r.status = resp.head.status;
					r.status_text = resp.head.status_text;
					r.body = std::move(resp.body);
					r.mime = resp.head.content_type;
					r.final_url = resp.head.url.empty() ? url : resp.head.url;
					r.headers = std::move(resp.head.headers);
					r.error = resp.error;

					std::string why;
					if(cors && r.ok() && !html::js::cors::check_response(r.headers, origin, credentials, why))
					{
						r.body.clear();
						r.error = "blocked by CORS policy: " + why;
					}

					return r;
				}

				std::wstring path = file_path(url);

				if(path.empty())
				{
					r.error = "Unsupported URL: " + url;
					return r;
				}

				if(remote_page(page_url))
				{
					r.error = "Not allowed to load local resource: " + url;
					return r;
				}

				HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);

				if(f == INVALID_HANDLE_VALUE)
				{
					r.error = "Cannot open " + url;
					return r;
				}

				LARGE_INTEGER size = {};
				GetFileSizeEx(f, &size);

				r.body.resize((size_t) size.QuadPart);

				DWORD read = 0;
				if(!r.body.empty() && (!ReadFile(f, r.body.data(), (DWORD) r.body.size(), &read, nullptr) || read != r.body.size()))
				{
					r.error = "Cannot read " + url;
				}

				CloseHandle(f);

				if(!r.error.empty())
				{
					r.body.clear();
					return r;
				}

				r.status = 200;
				r.status_text = "OK";
				r.mime = mime_of(path);
				r.headers.emplace_back("content-type", r.mime);

				return r;
			}

			inline html::js::fetch_response to_js(resource&& r)
			{
				html::js::fetch_response ret;
				ret.status = r.status;
				ret.status_text = r.status_text;
				ret.body = std::move(r.body);
				ret.content_type = r.mime;
				ret.final_url = r.final_url;
				ret.headers = std::move(r.headers);
				ret.error = r.error;

				return ret;
			}

			// Asks the client first. True: the request goes to the network. False: served tells whether the client answered
			// (data and mime hold it, for served_resource), else the caller loads it with fetch_resource(nullptr, ...): the
			// client is asked once per request.
			inline bool from_network(view_client* client, const std::string& url, std::string& data, std::string& mime, bool& served)
			{
				served = client && client->load_resource(url, data, mime);

				if(served) return false;

				return starts_with_nocase(url, "http:") || starts_with_nocase(url, "https:") || starts_with_nocase(url, "data:");
			}

			inline void deliver_local(resource&& r, const std::shared_ptr<html::js::fetch_events>& events)
			{
				auto resp = to_js(std::move(r));

				if(!resp.error.empty() && resp.status == 0)
				{
					events->on_finish(resp.error);
					return;
				}

				std::string body = std::move(resp.body);

				events->on_head(resp);
				if(!body.empty()) events->on_data(body.data(), body.size());

				events->on_finish("");
			}

			// the client for page threads; detached frame downloads may outlive the view
			class client_guard : public view_client
			{
					std::shared_mutex m_lock;
					view_client* m_client;

				public:
					explicit client_guard(view_client* client) : m_client(client) {}

					// the view is focused: its pages paint their selection blue, else grey (document_container::view_active)
					std::atomic<bool> view_active{false};

					bool load_resource(const std::string& url, std::string& data, std::string& mime) override
					{
						std::shared_lock<std::shared_mutex> guard(m_lock);

						return m_client && m_client->load_resource(url, data, mime);
					}

					void wake()
					{
						std::shared_lock<std::shared_mutex> guard(m_lock);

						if(m_client) m_client->on_wake();
					}

					void detach()
					{
						std::unique_lock<std::shared_mutex> guard(m_lock);

						m_client = nullptr;
					}
			};

			// used from the worker's thread
			class embed_worker_host : public html::js::host
			{
					std::shared_ptr<client_guard> m_client_ref;
					view_client* m_client;
					std::string m_page_url;

				public:
					embed_worker_host(std::shared_ptr<client_guard> client, std::string page_url)
						: m_client_ref(std::move(client)), m_client(m_client_ref.get()), m_page_url(std::move(page_url))
					{
					}

					html::js::fetch_response fetch(const html::js::fetch_request& req) override
					{
						std::string data;
						std::string mime;
						bool served;
						if(from_network(m_client, req.url, data, mime, served))
							return html::net::js_bridge::to_js(html::net::fetch(html::net::js_bridge::to_net(req, m_page_url)));

						return to_js(served ? served_resource(req.url, std::move(data), std::move(mime), nullptr, nullptr)
						                    : fetch_resource(nullptr, req.url, nullptr, m_page_url));
					}

					bool fetch_start(uint64_t& id, const html::js::fetch_request& req,
					                 std::shared_ptr<html::js::fetch_events> events) override
					{
						std::string data;
						std::string mime;

						bool served;
						if(from_network(m_client, req.url, data, mime, served))
						{
							id = html::net::start(html::net::js_bridge::to_net(req, m_page_url),
							                      std::make_shared<html::net::js_bridge::fetch_listener>(events));
							return true;
						}

						id = 0;

						deliver_local(served ? served_resource(req.url, std::move(data), std::move(mime), nullptr, nullptr)
						                     : fetch_resource(nullptr, req.url, nullptr, m_page_url),
						              events);

						return true;
					}

					void fetch_cancel(uint64_t id) override
					{
						if(id) html::net::cancel(id);
					}

					bool websocket_open(uint64_t& id, const std::string& url, const std::vector<std::string>& protocols,
					                    std::shared_ptr<html::js::websocket_events> events) override
					{
						id = html::net::ws_open(url, protocols, html::net::js_bridge::origin_of(m_page_url),
						                        std::make_shared<html::net::js_bridge::ws_listener>(events));

						return true;
					}

					void websocket_send(uint64_t id, const std::string& data, bool binary) override
					{
						html::net::ws_send(id, data, binary);
					}

					void websocket_close(uint64_t id, int code, const std::string& reason) override
					{
						html::net::ws_close(id, code, reason);
					}

					void websocket_abort(uint64_t id) override { html::net::ws_abort(id); }

					void console_message(html::js::console_level, const std::string&) override {}

					void navigate(const std::string&) override {}

					void schedule(double) override {}

					void content_changed(bool) override {}

					std::string user_agent() override { return html::net::user_agent(); }

					std::string accept_language() override { return html::net::accept_language(); }

					std::string time_zone() override { return html::net::time_zone(); }

					std::shared_ptr<html::js::host> worker_host(const std::string&) override
					{
						return std::make_shared<embed_worker_host>(m_client_ref, m_page_url);
					}
			};

			inline html::control_key control_key_of(int vk, bool ctrl)
			{
				switch(vk)
				{
				case VK_LEFT:
					return html::key_left;
				case VK_RIGHT:
					return html::key_right;
				case VK_UP:
					return html::key_up;
				case VK_DOWN:
					return html::key_down;
				case VK_HOME:
					return html::key_home;
				case VK_END:
					return html::key_end;
				case VK_PRIOR:
					return html::key_page_up;
				case VK_NEXT:
					return html::key_page_down;
				case VK_BACK:
					return html::key_backspace;
				case VK_DELETE:
					return html::key_delete;
				case VK_RETURN:
					return html::key_enter;
				case VK_TAB:
					return html::key_tab;
				case VK_ESCAPE:
					return html::key_escape;
				case 'A':
					return ctrl ? html::key_a : html::key_none;
				case 'C':
					return ctrl ? html::key_c : html::key_none;
				case 'V':
					return ctrl ? html::key_v : html::key_none;
				case 'X':
					return ctrl ? html::key_x : html::key_none;
				case 'Y':
					return ctrl ? html::key_y : html::key_none;
				case 'Z':
					return ctrl ? html::key_z : html::key_none;
				}
				return html::key_none;
			}

			inline std::string key_name(const key& k)
			{
				if(!k.name.empty()) return k.name;

				int vk = k.vk;

				if(vk >= 'A' && vk <= 'Z') return std::string(1, (char) (k.shift ? vk : vk - 'A' + 'a'));
				if(vk >= '0' && vk <= '9') return std::string(1, (char) vk);
				if(vk >= VK_F1 && vk <= VK_F24) return "F" + std::to_string(vk - VK_F1 + 1);
				if(vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return std::string(1, (char) ('0' + vk - VK_NUMPAD0));

				switch(vk)
				{
				case VK_RETURN:
					return "Enter";
				case VK_BACK:
					return "Backspace";
				case VK_TAB:
					return "Tab";
				case VK_ESCAPE:
					return "Escape";
				case VK_SPACE:
					return " ";
				case VK_LEFT:
					return "ArrowLeft";
				case VK_RIGHT:
					return "ArrowRight";
				case VK_UP:
					return "ArrowUp";
				case VK_DOWN:
					return "ArrowDown";
				case VK_HOME:
					return "Home";
				case VK_END:
					return "End";
				case VK_PRIOR:
					return "PageUp";
				case VK_NEXT:
					return "PageDown";
				case VK_DELETE:
					return "Delete";
				case VK_INSERT:
					return "Insert";
				case VK_SHIFT:
				case VK_LSHIFT:
				case VK_RSHIFT:
					return "Shift";
				case VK_CONTROL:
				case VK_LCONTROL:
				case VK_RCONTROL:
					return "Control";
				case VK_MENU:
				case VK_LMENU:
				case VK_RMENU:
					return "Alt";
				case VK_CAPITAL:
					return "CapsLock";
				}
				return "Unidentified";
			}

			inline std::string utf8_of(char32_t cp)
			{
				std::string text;
				html::append_char(text, cp);

				return text;
			}

			inline std::string html_escape(const std::string& s)
			{
				return html::codec::html_escape(s);
			}

			// "image/*,.pdf" -> "*.jpg;...;*.pdf"; empty (any file) if a type is unknown
			inline std::string accept_patterns(const std::string& accept)
			{
				return html::codec::accept_patterns(accept);
			}
		} // namespace detail

		using namespace detail;
	} // namespace embed
} // namespace yurba
