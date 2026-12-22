#include "embed_page.h"

namespace yurba
{
	namespace embed
	{
		namespace detail
		{
			page::~page()
			{
				m_abandoned = true;
				if(m_thread.joinable()) m_thread.join();

				for(uint64_t id : m_image_ids)
					html::net::cancel(id);

				// frame engines share this page's runtime, so they go first
				m_frames.clear();

				if(m_js && !m_attached) m_js->attach_thread();

				// script wrappers hold document elements
				m_js.reset();

				// the parent runtime may keep a frame document's wrappers
				if(m_doc) m_doc->detach_container(html::js::inert_container());
				m_doc.reset();
			}

			void page::run_tasks()
			{
				if(!m_js) return;

				std::vector<std::pair<uint64_t, std::vector<std::string>>> chosen;
				{
					std::lock_guard<std::mutex> guard(m_chosen->lock);
					chosen.swap(m_chosen->items);
				}

				for(auto& c : chosen)
					m_js->files_chosen(c.first, c.second);

				double next = m_js->run_tasks();
				m_timer_at = next < 0 ? 0 : GetTickCount64() + (ULONGLONG) std::ceil(next);
			}

			bool page::moving()
			{
				if(m_doc && (m_doc->has_animations() || m_doc->needs_layout())) return true;
				if(m_js && m_js->has_animation_frames()) return true;
				if(m_layout_changed || m_paint_changed || m_damage_all || !m_navigate.empty() || m_frame_doc) return true;
				if(media_playing() || has_chosen()) return true;

				{
					std::lock_guard<std::mutex> guard(m_inbox->lock);
					if(!m_inbox->images.empty()) return true;
				}

				for(auto& f : m_frames)
				{
					if(f.p && f.p->moving()) return true;
				}

				return false;
			}

			ULONGLONG page::timer_at()
			{
				ULONGLONG t = m_timer_at;
				for(auto& f : m_frames)
				{
					if(!f.p) continue;

					ULONGLONG ft = f.p->timer_at();
					if(ft && (!t || ft < t)) t = ft;
				}

				return t;
			}

			void page::load_thread()
			{
				std::string html;
				if(m_from_html)
				{
					html = std::move(m_html);
				}
				else
				{
					resource r = fetch_resource(m_client, m_url, "document", m_referer, m_post ? &m_post_body : nullptr, m_post_type,
					                            m_dt ? m_dt->monitor() : nullptr);
					if(!r.error.empty() && r.body.empty())
					{
						m_error = r.error;
						html = "<!doctype html><html><body style=\"font: 16px sans-serif; color: #fff; background: "
						       "rgba(40,0,0,.85); padding: 20px\">"
						       "<h2>The page can't be loaded</h2><p>" +
						       html_escape(m_url) + "</p><p>" + html_escape(r.error) + "</p></body></html>";
					}
					else
					{
						if(!r.final_url.empty()) m_url = r.final_url;

						html::encoding enc = html::encoding::null;
						std::string charset = r.charset();
						if(!charset.empty()) enc = html::get_encoding(charset);

						html::estring text(r.body, enc,
						                   enc == html::encoding::null ? html::confidence::tentative : html::confidence::certain);
						text.xml = r.mime_type() == "application/xhtml+xml";

						m_base_url = m_url;
						m_js_url = has_scheme(m_url) ? m_url : file_url(m_url);
						m_doc = html::document::parse(text, this);
					}
				}

				if(!m_doc)
				{
					if(m_base_url.empty()) m_base_url = m_url;
					if(m_js_url.empty()) m_js_url = has_scheme(m_url) ? m_url : file_url(m_url);
					m_doc = html::document::parse(html::estring(html), this);
				}

				if(m_doc && !m_abandoned)
				{
					m_js.reset(new html::js::engine(m_doc, this, m_js_url));
					m_js->run_scripts();
					if(!m_abandoned) m_doc->render(html::pixel_t(css_width()));
				}

				m_ready = true;
				m_client_ref->wake();
			}

			bool page::stylesheet_shared(const html::element::ptr& link)
			{
				auto it = m_shared_sheets.find(link.get());
				return it != m_shared_sheets.end() && it->second.lock() == link;
			}

			std::string page::image_final_url(const std::string& url)
			{
				auto it = m_image_targets.find(url);
				return it == m_image_targets.end() ? std::string() : it->second;
			}

			void page::import_css(std::string& text, const std::string& url, std::string& baseurl)
			{
				std::string css_url = resolve(url, baseurl.empty() ? m_base_url : baseurl);

				const html::element::ptr link = std::exchange(m_sheet_link, nullptr);
				const char* cors = link ? link->get_attr("crossorigin") : nullptr;

				resource r = fetch_resource(m_client, css_url, "stylesheet", origin_url(), nullptr, {}, m_dt ? m_dt->monitor() : nullptr, cors);

				if(link)
				{
					std::erase_if(m_shared_sheets, [](const auto& entry) { return entry.second.expired(); });
					if(cors && r.ok())
						m_shared_sheets[link.get()] = link;
					else
						m_shared_sheets.erase(link.get());
				}

				if(r.ok())
				{
					text = std::move(r.body);
					baseurl = r.final_url;
				}
				else
				{
					console_message(html::js::console_warn, "The style sheet " + css_url + " can't be loaded: " +
					                                            (r.error.empty() ? "HTTP " + std::to_string(r.status) : r.error));
				}
			}

			namespace
			{
				struct image_listener : html::net::listener
				{
						std::shared_ptr<page::image_inbox> inbox;
						std::shared_ptr<client_guard> client;
						std::string url;
						std::string body;
						std::string mime;
						std::string final_url;
						int status = 0;

						void on_head(const html::net::response_head& head) override
						{
							status = head.status;
							mime = head.content_type;
							final_url = head.url;
						}

						void on_data(const char* d, size_t len) override { body.append(d, len); }

						void on_finish(const std::string& error) override
						{
							{
								std::lock_guard<std::mutex> guard(inbox->lock);
								inbox->images.push_back({url, std::move(body), mime, error.empty() && status >= 200 && status < 300, final_url});
							}

							client->wake();
						}
				};
			} // namespace

			void page::load_image(const char* src, const char* baseurl, bool)
			{
				std::string url;
				make_url(src, baseurl, url);

				if(starts_with_nocase(url, "data:")) m_images.reserve(url, true);

				if(!m_requested.insert(url).second) return;

				if(starts_with_nocase(url, "blob:"))
				{
					std::string data;
					std::string type;
					bool ok = false;
					if(m_js && m_js->blob_data(url, data, type))
					{
						if(html::render::image_ptr img = html::render::decode_image(data, type, url))
						{
							m_images.add_image(url, img);
							ok = true;
						}
					}

					m_image_events.emplace_back(url, ok);
					return;
				}

				std::string data;
				std::string mime;
				bool served;
				if(from_network(m_client, url, data, mime, served) && !starts_with_nocase(url, "data:"))
				{
					auto l = std::make_shared<image_listener>();
					l->inbox = m_inbox;
					l->client = m_client_ref;
					l->url = url;

					html::net::request req;
					req.url = url;
					req.kind = "image";
					req.monitor = m_dt ? m_dt->monitor() : nullptr;
					req.referer = m_js_url;
					req.site_for_cookies = m_js_url;

					m_image_ids.push_back(html::net::start(req, l));
					return;
				}

				resource r = served ? served_resource(url, std::move(data), std::move(mime), "image", m_dt ? m_dt->monitor() : nullptr)
				                    : fetch_resource(nullptr, url, "image", origin_url(), nullptr, {}, m_dt ? m_dt->monitor() : nullptr);

				if(r.final_url != url) m_image_targets[url] = r.final_url;

				bool ok = false;
				if(r.ok() && !r.body.empty())
				{
					if(html::render::image_ptr img = html::render::decode_image(r.body, r.mime_type(), url))
					{
						m_images.add_image(url, img);
						ok = true;
					}
				}

				m_image_events.emplace_back(url, ok);
			}

			bool page::take_net_images()
			{
				std::vector<net_image> got;
				{
					std::lock_guard<std::mutex> guard(m_inbox->lock);
					got.swap(m_inbox->images);
				}

				if(got.empty()) return false;

				std::set<std::string> urls;
				for(auto& g : got)
				{
					if(!g.final_url.empty() && g.final_url != g.url)
						m_image_targets[g.url] = g.final_url;
					else
						m_image_targets.erase(g.url);

					bool ok = false;
					if(g.ok && !g.body.empty())
					{
						std::string type = lower(g.mime.substr(0, g.mime.find(';')));
						if(html::render::image_ptr img = html::render::decode_image(g.body, type, g.url))
						{
							m_images.add_image(g.url, img);
							ok = true;
						}
					}

					m_image_events.emplace_back(g.url, ok);
					urls.insert(g.url);
				}

				if(m_doc && m_doc->root())
				{
					std::function<void(const html::element::ptr&)> walk = [&](const html::element::ptr& el)
					{
						if(auto img = std::dynamic_pointer_cast<html::el_image>(el))
						{
							std::string u;
							make_url(img->get_src().c_str(), nullptr, u);
							if(urls.contains(u)) m_doc->mark_layout_dirty(el);
						}

						for(auto& c : el->children())
							walk(c);
					};

					walk(m_doc->root());
				}

				return true;
			}

			void page::navigate_form(const char* action, const char* method, const char* content_type, const std::string& body,
			                         const html::element::ptr&, const html::element::ptr&)
			{
				std::string url = resolve(action && *action ? action : m_url, m_base_url);

				url = url.substr(0, url.find('#'));

				if(method && !_stricmp(method, "post"))
				{
					m_navigate = url;
					m_navigate_post = true;
					m_navigate_body = body;
					m_navigate_type = content_type && *content_type ? content_type : "application/x-www-form-urlencoded";
					return;
				}

				url = url.substr(0, url.find('?')) + "?" + body;
				navigate(url);
			}

			std::string page::get_clipboard_text()
			{
				std::string text;
				if(!OpenClipboard(nullptr)) return text;

				if(HANDLE h = GetClipboardData(CF_UNICODETEXT))
				{
					if(const wchar_t* w = (const wchar_t*) GlobalLock(h))
					{
						text = narrow(w);
						GlobalUnlock(h);
					}
				}

				CloseClipboard();
				return text;
			}

			void page::set_clipboard_text(const std::string& text)
			{
				std::wstring w = widen(text);

				if(!OpenClipboard(nullptr)) return;

				EmptyClipboard();

				if(HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t)))
				{
					memcpy(GlobalLock(h), w.c_str(), (w.size() + 1) * sizeof(wchar_t));
					GlobalUnlock(h);

					if(!SetClipboardData(CF_UNICODETEXT, h)) GlobalFree(h);
				}

				CloseClipboard();
			}

			html::js::fetch_response page::fetch(const html::js::fetch_request& req)
			{
				std::string data;
				std::string mime;
				bool served;
				if(from_network(m_client, req.url, data, mime, served))
				{
					html::net::request r = html::net::js_bridge::to_net(req, m_js_url);
					r.monitor = m_dt ? m_dt->monitor() : nullptr;
					return html::net::js_bridge::to_js(html::net::fetch(r));
				}

				const char* kind = req.initiator.empty() ? "fetch" : req.initiator.c_str();
				return to_js(served ? served_resource(req.url, std::move(data), std::move(mime), kind, m_dt ? m_dt->monitor() : nullptr)
				                    : fetch_resource(nullptr, req.url, kind, origin_url(), nullptr, {}, m_dt ? m_dt->monitor() : nullptr));
			}

			bool page::fetch_start(uint64_t& id, const html::js::fetch_request& req, std::shared_ptr<html::js::fetch_events> events)
			{
				std::string data;
				std::string mime;
				bool served;
				if(from_network(m_client, req.url, data, mime, served))
				{
					html::net::request r = html::net::js_bridge::to_net(req, m_js_url);
					r.monitor = m_dt ? m_dt->monitor() : nullptr;
					id = html::net::start(r, std::make_shared<html::net::js_bridge::fetch_listener>(events));
					return true;
				}

				// the engine queues events delivered synchronously
				id = 0;

				const char* kind = req.initiator.empty() ? "fetch" : req.initiator.c_str();
				auto mon = m_dt ? m_dt->monitor() : nullptr;
				deliver_local(served ? served_resource(req.url, std::move(data), std::move(mime), kind, mon)
				                     : fetch_resource(nullptr, req.url, kind, origin_url(), nullptr, {}, mon),
				              events);

				return true;
			}

			void page::preload_image(const std::string& src)
			{
				std::string url;
				make_url(src.c_str(), nullptr, url);

				if(m_requested.contains(url))
					m_image_events.emplace_back(url, m_images.get_image(url) != nullptr);
				else
					load_image(src.c_str(), nullptr, false);
			}

			bool page::media_playing()
			{
				if(!m_doc) return false;

				if(m_media_dirty)
				{
					m_media_dirty = false;
					m_media.clear();
					std::function<void(const html::element::ptr&)> walk = [&](const html::element::ptr& el)
					{
						if(auto media = std::dynamic_pointer_cast<html::el_media>(el)) m_media.push_back(media);

						for(auto& c : el->children())
							walk(c);
					};

					if(m_doc->root()) walk(m_doc->root());
				}

				for(auto& w : m_media)
				{
					auto media = w.lock();
					if(media && media->is_video() && media->player() && !media->player()->status().paused) return true;
				}

				return false;
			}

			void page::playing_videos(const std::function<void(const html::position&)>& box)
			{
				if(!media_playing()) return;

				for(auto& w : m_media)
				{
					auto media = w.lock();
					html::position b;
					if(media && media->is_video() && media->player() && !media->player()->status().paused && content_box(media, b)) box(b);
				}
			}

			bool page::choose_files(uint64_t id, bool multiple, const std::string& accept, bool directory)
			{
				file_request r;
				r.multiple = multiple;
				r.directory = directory;
				r.accept = accept;
				r.patterns = directory ? std::string() : accept_patterns(accept);

				auto a = std::make_shared<chooser_answer>();
				a->box = m_chosen;
				a->wake = m_client_ref;
				a->id = id;

				post_event(
					[r, a](view_client* c)
					{
						std::function<void(std::vector<std::string>)> done = [a](std::vector<std::string> paths)
						{
							a->send(std::move(paths));
						};

						if(!c->on_choose_files(r, std::move(done))) a->send({});
					});
				return true;
			}

			void page::console_message_ex(html::js::console_level level, const std::string& text, const std::string& json)
			{
				console_message(level, text);

				if(!m_dt) return;

				std::shared_ptr<html::devtools::backend> dt;
				{
					std::lock_guard<std::mutex> guard(m_dt->lock);

					m_dt->console.push_back({html::devtools::next_console_seq(), (int) level, text, html::devtools::now_ms()});
					if(m_dt->console.size() > 1000) m_dt->console.pop_front();

					dt = m_dt->backend;
				}

				if(dt) dt->console((int) level, text, json);
			}

			void page::devtools_send(const std::string& json)
			{
				std::shared_ptr<html::devtools::session> s;

				if(m_dt)
				{
					std::lock_guard<std::mutex> guard(m_dt->lock);
					s = m_dt->frontend.lock();
				}

				if(s) s->to_target(json);
			}

			void page::devtools_command(const std::string& cmd, const std::string& arg)
			{
				if(!m_dt) return;

				{
					std::lock_guard<std::mutex> guard(m_dt->lock);
					if(m_dt->frontend.expired()) return;
				}

				if(cmd == "copy")
				{
					set_clipboard_text(arg);
					return;
				}

				post_event([cmd, arg](view_client* c) { c->on_devtools_command(cmd, arg); });
			}

			void page::scroll_to(double x, double y)
			{
				float max_x = m_doc ? std::max(0.0f, (float) m_doc->width() - css_width()) : 0;
				float max_y = m_doc ? std::max(0.0f, (float) m_doc->height() - css_height()) : 0;

				m_scroll_x = (float) std::clamp(x, 0.0, (double) max_x);
				m_scroll_y = (float) std::clamp(y, 0.0, (double) max_y);

				m_paint_changed = true;
			}

			void page::embed_request(uint64_t id, const std::string& type, const std::string& json)
			{
				// the top page outlives its events; this frame may be gone by then
				page* t = top();
				std::string from = origin_url();

				post_event(
					[t, this, from, id, type, json](view_client* c)
					{
						if(!c->on_request_from(from, id, type, json) && t->has_page(this) && m_js)
							m_js->embed_respond(id, false, "No handler for the request \"" + type + "\"");
					});
			}
		} // namespace detail
	} // namespace embed
} // namespace yurba
