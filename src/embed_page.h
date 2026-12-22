#pragma once

#include "embed_util.h"

namespace yurba
{
	namespace embed
	{
		namespace detail
		{
			class page : public html::render::container, public html::js::host
			{
				public:
					view_client* m_client;
					std::shared_ptr<client_guard> m_client_ref;
					std::string m_url; // after redirects
					std::string m_base_url;
					std::string m_js_url; // file: for local files
					std::string m_html;   // load_html text
					bool m_from_html = false;
					html::document::ptr m_doc;
					std::unique_ptr<html::js::engine> m_js;
					html::render::image_cache m_images;
					std::set<std::string> m_requested; // page thread only
					std::vector<std::pair<std::string, bool>> m_image_events;
					// also read by the loading thread
					std::atomic<int> m_width;
					std::atomic<int> m_height;
					std::atomic<float> m_scale;
					float m_scroll_x = 0; // CSS px
					float m_scroll_y = 0;
					double m_click_x = 0;
					double m_click_y = 0;
					std::string m_cursor = "auto";
					std::string m_title;
					std::shared_ptr<dt_link> m_dt; // null in frames
					std::thread m_thread;          // loading
					std::atomic<bool> m_ready{false};
					std::atomic<bool> m_abandoned{false};
					bool m_attached = false;
					std::string m_error;
					std::atomic<bool> m_layout_changed{false};
					std::atomic<bool> m_paint_changed{false};
					std::atomic<bool> m_damage_all{false};
					std::string m_navigate; // performed by update()
					std::string m_navigate_body;
					std::string m_navigate_type;
					bool m_navigate_post = false;
					std::string m_post_body;
					std::string m_post_type;
					std::string m_referer;
					bool m_post = false;
					std::vector<std::weak_ptr<html::el_media>> m_media;
					bool m_media_dirty = true;

					// frames share the parent's script runtime
					page* m_frame_parent = nullptr;
					std::weak_ptr<html::element> m_frame_el;
					float m_frame_w = 300;
					float m_frame_h = 150;

					struct frame_doc
					{
							std::mutex lock;
							bool ready = false;
							std::string html;
							std::string url;
							std::string charset; // from the response's Content-Type
					};

					std::shared_ptr<frame_doc> m_frame_doc;

					struct frame
					{
							std::weak_ptr<html::element> el;
							std::string src; // URL, "srcdoc:" + text, or "about:blank"
							std::unique_ptr<page> p;
					};

					std::vector<frame> m_frames;
					std::shared_ptr<html::render::font_context> m_font_ref;

					bool is_frame() const { return m_frame_parent != nullptr; }

					page* top()
					{
						page* p = this;
						while(p->m_frame_parent)
							p = p->m_frame_parent;

						return p;
					}

					// about:blank and srcdoc frames use their parent's
					const std::string& origin_url() const
					{
						const page* p = this;
						while(p->m_frame_parent && starts_with_nocase(p->m_js_url, "about:"))
							p = p->m_frame_parent;

						return p->m_js_url;
					}

					bool web_font_allowed(const std::string& url) const override
					{
						return !remote_page(origin_url()) || file_path(url).empty();
					}

					// queued from any thread, delivered in update()
					std::mutex m_lock;
					std::deque<std::function<void(view_client*)>> m_events;

					// shared with listeners: a download may finish after the page is gone
					struct net_image
					{
							std::string url;
							std::string body;
							std::string mime;
							bool ok = false;
							std::string final_url;
					};

					struct image_inbox
					{
							std::mutex lock;
							std::vector<net_image> images;
					};

					std::shared_ptr<image_inbox> m_inbox = std::make_shared<image_inbox>();

					page(std::shared_ptr<html::render::font_context> fonts, std::shared_ptr<client_guard> client, int width, int height,
					     float scale)
						: html::render::container(fonts),
						  m_client(client.get()),
						  m_client_ref(std::move(client)),
						  m_width(width),
						  m_height(height),
						  m_scale(scale),
						  m_font_ref(fonts)
					{
					}

					~page() override;

					ULONGLONG m_timer_at = 0; // GetTickCount64 ms, 0: none

					void run_tasks();
					bool moving();
					ULONGLONG timer_at();

					void wake() override { m_client_ref->wake(); }

					void post_event(std::function<void(view_client*)> fn)
					{
						page* t = top();

						std::lock_guard<std::mutex> guard(t->m_lock);
						t->m_events.push_back(std::move(fn));
					}

					float css_width() const { return is_frame() ? m_frame_w : m_width / m_scale; }

					float css_height() const { return is_frame() ? m_frame_h : m_height / m_scale; }

					void start_load()
					{
						m_thread = std::thread([this] { load_thread(); });
					}

					void load_thread();

					void set_caption(const char* caption) override
					{
						std::string t = caption ? caption : "";

						m_title = t;
						post_event([t](view_client* c) { c->on_title(t); });
					}

					void set_base_url(const char* base_url) override
					{
						if(base_url && *base_url) m_base_url = resolve(base_url, m_base_url);
					}

					void make_url(const char* url, const char* basepath, std::string& out) override
					{
						out = resolve(url ? url : "", basepath && *basepath ? basepath : m_base_url);
					}

					void import_css(std::string& text, const std::string& url, std::string& baseurl) override;

					// loads nothing: keeps the link for the import_css() that follows
					bool import_css_async(const html::element::ptr& link, const std::string&,
					                      std::function<void(std::string, std::string)>) override
					{
						m_sheet_link = link;
						return false;
					}

					bool stylesheet_shared(const html::element::ptr& link) override;
					std::string image_final_url(const std::string& url) override;

					void on_anchor_click(const char* url, const html::element::ptr&) override
					{
						if(url) navigate(resolve(url, m_base_url));
					}

					void set_cursor(const char* cursor) override { m_cursor = cursor && *cursor ? cursor : "auto"; }

					void on_mouse_event(const html::element::ptr&, html::mouse_event) override {}

					void get_viewport(html::position& viewport) const override
					{
						if(m_printing)
						{
							viewport = html::position(0, 0, html::pixel_t(m_print_w), html::pixel_t(m_print_h));
							return;
						}

						viewport = html::position(m_scroll_x, m_scroll_y, css_width(), css_height());
					}

					void get_media_features(html::media_features& media) const override
					{
						html::render::container::get_media_features(media);
						if(m_printing) media.type = html::media_type_print;
					}

					bool m_printing = false;
					float m_print_w = 0; // CSS px
					float m_print_h = 0;

					int get_screen_width() const override { return (int) css_width(); }

					int get_screen_height() const override { return (int) css_height(); }

					double get_screen_dpi() const override { return 96.0 * m_scale; }

					html::render::image_ptr get_image(const std::string& url) override { return m_images.get_image(url); }

					void release_image(const std::string& url) override
					{
						if(m_images.release(url)) m_requested.erase(url);
					}

					void load_image(const char* src, const char* baseurl, bool) override;

					std::vector<uint64_t> m_image_ids; // cancelled with the page
					std::map<std::string, std::string> m_image_targets; // where redirected images came from

					html::element::ptr m_sheet_link;
					// links whose sheet passed the CORS check
					std::map<const html::element*, std::weak_ptr<html::element>> m_shared_sheets;

					bool take_net_images();

					void give_image_events()
					{
						if(!m_js || m_image_events.empty()) return;

						auto events = std::move(m_image_events);
						m_image_events.clear();

						m_js->images_loaded(events);
					}

					bool on_element_click(const html::element::ptr& el) override
					{
						return m_js ? m_js->click(el, m_click_x, m_click_y, m_click_x - m_scroll_x, m_click_y - m_scroll_y) : false;
					}

					int pattern_matches(const std::string& pattern, const std::string& value) override
					{
						return m_js ? m_js->pattern_matches(pattern, value) : -1;
					}

					void on_control_event(const html::element::ptr& el, const char* type) override
					{
						if(m_js) m_js->control_event(el, type);
					}

					bool on_control_before_input(const html::element::ptr& el, const char* input_type, const std::string* data) override
					{
						return m_js ? m_js->before_input(el, input_type, data) : false;
					}

					bool on_select_start(const html::element::ptr& node) override { return m_js ? m_js->select_start(node) : false; }

					bool view_active() const override { return !m_client_ref || m_client_ref->view_active; }

					void on_focus_frame(const html::element::ptr& owner) override
					{
						if(m_js) m_js->frame_focus(owner);
					}

					void on_focus_leaving(const html::element::ptr& old_el, const html::element::ptr& next) override
					{
						if(m_js) m_js->focus_leaving(old_el, next);
					}

					void on_focus_changed(const html::element::ptr& old_el, const html::element::ptr& new_el) override
					{
						if(m_js) m_js->focus_changed(old_el, new_el);
					}

					void on_focus_unfocusable() override
					{
						if(m_js) m_js->focus_unfocusable();
					}

					bool on_form_submit(const html::element::ptr& form, const html::element::ptr& submitter) override
					{
						return m_js ? m_js->submit_event(form, submitter) : false;
					}

					void navigate_form(const char* action, const char* method, const char* content_type, const std::string& body,
					                   const html::element::ptr&, const html::element::ptr&) override;

					std::function<bool(page*, const html::element::ptr&)> m_select_handler;

					void show_select_popup(const html::element::ptr& el) override
					{
						page* t = top();
						if(t->m_select_handler && t->m_select_handler(this, el)) return;
						if(m_js) m_js->embed_select(el);
					}

					std::string get_clipboard_text() override;
					void set_clipboard_text(const std::string& text) override;

					html::js::fetch_response fetch(const html::js::fetch_request& req) override;

					bool fetch_start(uint64_t& id, const html::js::fetch_request& req,
					                 std::shared_ptr<html::js::fetch_events> events) override;

					void fetch_cancel(uint64_t id) override
					{
						if(id) html::net::cancel(id);
					}

					bool websocket_open(uint64_t& id, const std::string& url, const std::vector<std::string>& protocols,
					                    std::shared_ptr<html::js::websocket_events> events) override
					{
						id = html::net::ws_open(url, protocols, html::net::js_bridge::origin_of(m_js_url),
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

					std::shared_ptr<html::js::host> worker_host(const std::string&) override
					{
						return std::make_shared<embed_worker_host>(m_client_ref, origin_url());
					}

					void preload_image(const std::string& src) override;

					bool interrupted() override { return m_abandoned.load(); }

					static void collect_iframes(const html::element::ptr& el, std::vector<html::element::ptr>& out);
					static bool content_box(const html::element::ptr& el, html::position& box);
					std::string frame_source(const html::element::ptr& el);
					page* frame_of(const html::element* el) const;
					std::unique_ptr<page> new_frame(const html::element::ptr& el);
					void frame_load(const std::string& src);
					// charset: the response's, else the document's own <meta> or a guess decides
					void frame_document(const std::string& html, const std::string& url, const std::string& charset = {});

					bool loads_frames() override { return true; }

					// about:blank at once: scripts read contentWindow right after appendChild
					bool frame_connected(const html::element::ptr& el) override;

					void update_frames();

					void draw_frame(html::uint_ptr hdc, const std::shared_ptr<html::element>& el, const html::position& box,
					                const html::position* clip) override;

					// x, y are converted to the frame's document
					page* frame_at(html::pixel_t& x, html::pixel_t& y);

					// compares pointers only, so p may be dangling
					bool has_page(const page* p) const;
					page* find_doc(const html::document* d);
					page* page_of(const html::element* el);
					bool box_in_top(html::position& b) const;

					bool run_frames(const std::function<void(page*)>& damaged);

					bool media_playing();
					void playing_videos(const std::function<void(const html::position&)>& box);

					void console_message(html::js::console_level level, const std::string& text) override
					{
						int l = (int) level;
						post_event([l, text](view_client* c) { c->on_console(l, text); });
					}

					void print_page() override
					{
						post_event([](view_client* c) { c->on_print(); });
					}

					// the host may answer from any thread after the page is gone
					struct chosen_box
					{
							std::mutex lock;
							std::vector<std::pair<uint64_t, std::vector<std::string>>> items;
					};

					std::shared_ptr<chosen_box> m_chosen = std::make_shared<chosen_box>();

					bool choose_files(uint64_t id, bool multiple, const std::string& accept, bool directory) override;

					// the page allows one file dialog at a time: a done dropped uncalled answers "cancelled"
					struct chooser_answer
					{
							std::shared_ptr<chosen_box> box;
							std::weak_ptr<client_guard> wake;
							uint64_t id = 0;
							std::atomic<bool> sent{false};

							void send(std::vector<std::string> paths)
							{
								if(sent.exchange(true)) return;

								{
									std::lock_guard<std::mutex> guard(box->lock);
									box->items.push_back({id, std::move(paths)});
								}

								if(auto w = wake.lock()) w->wake();
							}

							~chooser_answer() { send({}); }
					};

					bool has_chosen()
					{
						std::lock_guard<std::mutex> guard(m_chosen->lock);
						return !m_chosen->items.empty();
					}

					void console_message_ex(html::js::console_level level, const std::string& text, const std::string& json) override;

					int devtools_node_id(const html::element::ptr& el) override
					{
						auto dt = m_dt ? m_dt->get() : nullptr;
						return dt ? dt->node_id(el) : 0;
					}

					html::element::ptr devtools_node(int id) override
					{
						auto dt = m_dt ? m_dt->get() : nullptr;
						return dt ? dt->node(id) : nullptr;
					}

					void devtools_event(const std::string& json) override
					{
						if(auto dt = m_dt ? m_dt->get() : nullptr) dt->agent_event(json);
					}

					void devtools_send(const std::string& json) override;

					// only the page that shows devtools may send these
					void devtools_command(const std::string& cmd, const std::string& arg) override;

					void navigate(const std::string& url) override
					{
						m_navigate = url;
						m_navigate_post = false;
					}

					void schedule(double) override {}

					void content_changed(bool layout) override
					{
						if(layout)
						{
							m_layout_changed = true;
							m_media_dirty = true;
						}
						else
							m_paint_changed = true;
					}

					void get_scroll(double& x, double& y) override
					{
						x = m_scroll_x;
						y = m_scroll_y;
					}

					void scroll_to(double x, double y) override;

					double device_pixel_ratio() override { return m_scale; }

					std::string user_agent() override { return html::net::user_agent(); }

					std::string accept_language() override { return html::net::accept_language(); }

					std::string time_zone() override { return html::net::time_zone(); }

					std::string get_cookies(const std::string& url) override
					{
						return html::net::cookie_jar::instance().header_for(url, false);
					}

					void set_cookie(const std::string& url, const std::string& value) override
					{
						html::net::cookie_jar::instance().set(url, value, false);
					}

					void alert(const std::string& text) override { console_message(html::js::console_info, "alert: " + text); }

					bool embedded() override { return true; }

					void embed_message(const std::string& type, const std::string& json) override
					{
						std::string from = origin_url();
						post_event([from, type, json](view_client* c) { c->on_message_from(from, type, json); });
					}

					void embed_request(uint64_t id, const std::string& type, const std::string& json) override;
			};

			// shared by the view's thread and the raster thread
			struct tile_scene : html::render::tile_store
			{
					std::mutex lock;
					// held while the raster thread places a group's tiles, and while a frame is composed: no frame shows part of a
					// group (taken before lock)
					std::mutex group_lock;
					uint64_t generation = 0; // device the bitmaps were created on
					int tile_w = 0;
					int tile_h = 0;
					int tile_left = 0;
					std::vector<html::render::tile> tiles;
					std::vector<RECT> changed; // document device px, drawn since the outputs took them

					// lock held
					yurba::display::draw::bitmap_ptr bitmap_of(int y)
					{
						html::render::tile* t = html::render::find_tile(tiles, y);
						return t ? t->bmp : nullptr;
					}

					bool old_tile(const html::render::tile_geometry& g, int y, uint64_t seq, yurba::display::draw::bitmap_ptr& old) override
					{
						std::lock_guard<std::mutex> guard(lock);

						if(!g.same_tiles(generation, tile_w, tile_h, tile_left)) return false;

						html::render::tile* t = html::render::find_tile(tiles, y);
						if(t && t->seq >= seq) return false;

						if(t) old = t->bmp;

						return true;
					}

					bool place_tile(const html::render::tile_geometry& g, int y, const yurba::display::draw::bitmap_ptr& bmp, uint64_t seq,
					                const RECT& area, yurba::display::draw::bitmap_ptr& replaced) override
					{
						std::lock_guard<std::mutex> guard(lock);

						if(!g.same_tiles(generation, tile_w, tile_h, tile_left) ||
						   !html::render::replace_tile(tiles, y, bmp, seq, replaced))
							return false;

						RECT doc_area = area;
						OffsetRect(&doc_area, tile_left, y);
						changed.push_back(doc_area);

						return true;
					}

					void lock_tiles() override { group_lock.lock(); }

					void unlock_tiles() override { group_lock.unlock(); }
			};

			class null_client : public view_client
			{
			};

			inline null_client g_null_client;
		} // namespace detail

		using namespace detail;
	} // namespace embed
} // namespace yurba
