#pragma once

#include "embed_page.h"

namespace yurba
{
	namespace embed
	{
		namespace detail
		{
			// embed.cpp: the views the remote debugging server lists
			void remote_register(view::impl* m);
			void remote_unregister(view::impl* m);
			void remote_publish(view::impl* m, const std::string& title, const std::string& url);
		} // namespace detail

		struct view::impl
		{
				view_options opt;
				view_client* client = &g_null_client;
				view* self = nullptr;
				std::shared_ptr<embed::bridge> bridge_ref; // yurba.native functions

				// deferred native answers from any thread; m is null once the view is gone
				struct reply_box
				{
						std::mutex lock;
						impl* m = nullptr;
						std::vector<std::tuple<uint64_t, bool, std::string>> items;
				};

				std::shared_ptr<reply_box> replies = std::make_shared<reply_box>();

				// routes "yurba.native" requests to the bridge
				struct dispatch : view_client
				{
						impl* m = nullptr;

						void on_loaded(const std::string& url, const std::string& error) override { m->client->on_loaded(url, error); }

						void on_title(const std::string& title) override { m->client->on_title(title); }

						void on_cursor(const std::string& cursor) override { m->client->on_cursor(cursor); }

						void on_console(int level, const std::string& text) override { m->client->on_console(level, text); }

						void on_devtools_command(const std::string& cmd, const std::string& arg) override
						{
							m->client->on_devtools_command(cmd, arg);
						}

						void on_print() override { m->client->on_print(); }

						bool on_choose_files(const file_request& r, std::function<void(std::vector<std::string>)> done) override
						{
							return m->client->on_choose_files(r, std::move(done));
						}

						void on_message_from(const std::string& url, const std::string& type, const std::string& json) override
						{
							m->client->on_message_from(url, type, json);
						}

						bool on_request_from(const std::string& url, uint64_t id, const std::string& type, const std::string& json) override
						{
							if(type == "yurba.native" && m->bridge_ref)
							{
								// the bridge may be replaced by a handler meanwhile
								std::shared_ptr<embed::bridge> b = m->bridge_ref;
								b->handle(*m->self, url, id, json);
								return true;
							}
							return m->client->on_request_from(url, id, type, json);
						}
				};

				dispatch events_client;
				std::shared_ptr<client_guard> guard; // what pages get of client
				std::shared_ptr<html::render::font_context> fonts;
				std::unique_ptr<page> cur;                  // shown
				std::unique_ptr<page> next;                 // loading
				std::vector<std::unique_ptr<page>> dropped; // replaced while loading; they finish on their threads
				bool focused = false;
				bool key_prevented = false;
				uint32_t high_surrogate = 0;
				unsigned selection_version = 0;
				std::string reported_cursor;
				ULONGLONG caret_toggle = 0;
				ULONGLONG last_down = 0;
				int last_x = -100;
				int last_y = -100;
				bool dblclick = false;
				int clicks = 0;         // quick clicks in one place: 2 selects a word, 3 its paragraph
				bool scrollbar = false; // a box's scrollbar took the press
				std::weak_ptr<html::document> focus_doc;
				std::weak_ptr<html::document> hover_doc;
				std::weak_ptr<html::document> scroll_doc;
				std::weak_ptr<html::document> drag_doc;
				std::vector<std::string> drag_types;
				std::weak_ptr<html::element> popup_select;

				page* resolve(const std::weak_ptr<html::document>& w)
				{
					auto d = w.lock();

					return d && cur ? cur->find_doc(d.get()) : nullptr;
				}

				page* focus_page()
				{
					page* p = resolve(focus_doc);

					return p ? p : cur.get();
				}

				bool select_popup_of(page* p, const html::element::ptr& el)
				{
					auto ctl = std::dynamic_pointer_cast<html::el_control>(el);
					if(!ctl) return false;

					select_popup sp;

					for(const auto& option : ctl->options())
					{
						sp.options.push_back(html::el_control::option_label(option));
						sp.disabled.push_back(option->get_attr("disabled") != nullptr);
					}

					sp.selected = ctl->selected_index();

					html::position b = el->get_placement();

					if(p->box_in_top(b) && cur)
					{
						sp.x = (int) std::lround(((float) b.x - cur->m_scroll_x) * opt.scale);
						sp.y = (int) std::lround(((float) b.y - cur->m_scroll_y) * opt.scale);
						sp.width = (int) std::lround((float) b.width * opt.scale);
						sp.height = (int) std::lround((float) b.height * opt.scale);
					}

					if(!client->on_select_popup(sp)) return false;

					popup_select = el;
					return true;
				}

				// top page document device px
				std::vector<RECT> doc_dirty;
				bool all_dirty = true;

				void damage_all()
				{
					all_dirty = true;
					doc_dirty.clear();
				}

				// b: CSS px in pg's document
				void damage_box(page* pg, html::position b)
				{
					if(all_dirty || !pg || !pg->box_in_top(b)) return;

					float s = opt.scale;

					RECT r = {(LONG) std::floor((float) b.left() * s) - 1, (LONG) std::floor((float) b.top() * s) - 1,
					          (LONG) std::ceil((float) b.right() * s) + 1, (LONG) std::ceil((float) b.bottom() * s) + 1};

					if(r.right <= r.left || r.bottom <= r.top) return;

					if(doc_dirty.size() >= 256)
					{
						RECT u = r;
						for(const RECT& d : doc_dirty)
							UnionRect(&u, &u, &d);
						doc_dirty.assign(1, u);
						return;
					}

					doc_dirty.push_back(r);
				}

				void damage_frame(page* f)
				{
					auto el = f ? f->m_frame_el.lock() : nullptr;
					html::position box;
					if(el && f->m_frame_parent && page::content_box(el, box))
						damage_box(f->m_frame_parent, box);
					else
						damage_all();
				}

				void damage_caret(page* pg)
				{
					if(!pg || !pg->m_doc || !pg->m_doc->has_caret()) return;

					html::position b = pg->m_doc->caret_box();
					b.x -= html::pixel_t(2);
					b.y -= html::pixel_t(2);
					b.width += html::pixel_t(4);
					b.height += html::pixel_t(4);

					damage_box(pg, b);
				}

				void layout_damage(page* pg)
				{
					std::vector<html::position> boxes;
					if(!pg->m_doc->take_layout_damage(boxes))
					{
						if(pg->is_frame())
							damage_frame(pg);
						else
							damage_all();
						return;
					}

					for(const auto& b : boxes)
						damage_box(pg, b);
				}

				void paint_damage(page* pg)
				{
					std::vector<html::position> boxes;
					if(pg->m_doc->take_paint_boxes(boxes))
					{
						if(pg->is_frame())
							damage_frame(pg);
						else
							damage_all();
						return;
					}

					for(const auto& b : boxes)
						damage_box(pg, b);
				}

				auto redraw(page* pg)
				{
					return [this, pg](const html::position& b)
					{
						damage_box(pg, b);
					};
				}

				a11y::id_map a11y_ids;
				uint64_t a11y_version = 1;             // bumped by anything that may change the tree
				std::unordered_set<int> a11y_tree_ids; // the nodes of the last accessibility_tree
				std::unordered_map<int, std::string> a11y_live;
				bool a11y_live_seen = false;
				std::vector<a11y_announcement> a11y_said;

				// bytes[i]: UTF-8 byte offset of UTF-16 unit i in the run; bytes[len] is its end
				struct a11y_piece
				{
						int start = 0;
						int len = 0;
						html::page_text_run run;
						std::vector<uint32_t> bytes;
				};

				struct a11y_text_state
				{
						uint64_t version = 0;
						int id = 0;
						html::element::ptr el;
						html::el_control* field = nullptr;
						page* p = nullptr; // valid while version is current
						a11y_text t;
						std::vector<a11y_piece> pieces;
				};

				a11y_text_state a11y_text_cache;
				a11y_text_state* text_of_node(int id);

				std::shared_ptr<dt_link> dt = std::make_shared<dt_link>();
				std::unique_ptr<html::devtools::host> dt_host;       // this view as the backend sees it
				std::shared_ptr<html::devtools::session> dt_session; // the tools of this view, when they're open
				std::shared_ptr<html::devtools::session> dt_shows;   // the session whose tools this view shows
				bool dt_timer = false;
				ULONGLONG dt_timer_at = 0;
				bool dt_inspect_click = false;    // the press picked an element: the release is ours
				std::deque<std::string> dt_inbox; // for the devtools page, until it has loaded

				// devtools work for update(); m is null once the view is gone
				struct task_box
				{
						std::mutex lock;
						impl* m = nullptr;
						std::vector<std::function<void()>> items;
						std::weak_ptr<client_guard> wake; // set by view::create

						void post(std::function<void()> fn)
						{
							std::shared_ptr<client_guard> w;
							{
								std::lock_guard<std::mutex> guard(lock);

								if(!m) return;

								items.push_back(std::move(fn));
								w = wake.lock();
							}

							if(w) w->wake();
						}
				};

				std::shared_ptr<task_box> tasks = std::make_shared<task_box>();

				bool run_tasks()
				{
					std::vector<std::function<void()>> run;
					{
						std::lock_guard<std::mutex> guard(tasks->lock);
						run.swap(tasks->items);
					}

					for(auto& t : run)
						t();

					return !run.empty();
				}

				bool tasks_pending()
				{
					std::lock_guard<std::mutex> guard(tasks->lock);
					return !tasks->items.empty();
				}

				void dt_attach(std::shared_ptr<html::devtools::session> s);

				void dt_detach(html::devtools::session* s)
				{
					std::shared_ptr<html::devtools::backend> b;
					{
						std::lock_guard<std::mutex> guard(dt->lock);
						if(dt->backend && dt->backend->owned_by(s)) b.swap(dt->backend);
					}

					if(b) b->detach();

					dt_timer = false;
					dt_inspect_click = false;
					redraw_overlay();
				}

				void dt_deliver(const std::string& json)
				{
					page* p = shown();

					if(next || !p || !p->m_js)
					{
						dt_inbox.push_back(json);
						return;
					}

					p->m_js->devtools_message(json);
				}

				void redraw_overlay()
				{
					out_shared.full = out_mem.full = out_fallback.full = out_direct.full = out_frame[0].full = out_frame[1].full =
						out_picture.full = true;

					moved = true;
				}

				page* shown() { return cur.get(); }

				html::pixel_t css(int device) const { return html::pixel_t(device / opt.scale); }

				// next->m_url belongs to the loading thread until shown
				std::string next_url;

				void begin_page(std::unique_ptr<page> p)
				{
					if(next) dropped.push_back(std::move(next));

					p->m_dt = dt;
					if(auto b = dt->get()) b->on_navigation_start(widen(p->m_url));

					next_url = p->m_url;

					next = std::move(p);
					next->start_load();
				}

				void give_events(page* p)
				{
					std::deque<std::function<void(view_client*)>> events;
					{
						std::lock_guard<std::mutex> guard(p->m_lock);
						events.swap(p->m_events);
					}

					for(auto& e : events)
						e(&events_client);
				}

				void show_next()
				{
					if(!next || !next->m_ready) return;

					if(next->m_thread.joinable()) next->m_thread.join();

					// raster jobs hold the old page's display lists
					if(raster) raster->drop();

					cur.reset();
					cur = std::move(next);

					focus_doc.reset();
					hover_doc.reset();
					scroll_doc.reset();
					popup_select.reset();
					scrollbar = false;

					page* p = cur.get();
					p->m_attached = true;

					p->m_select_handler = [this](page* pg, const html::element::ptr& el)
					{
						return select_popup_of(pg, el);
					};

					if(p->m_js) p->m_js->attach_thread();

					if(p->m_doc)
					{
						p->m_doc->render(html::pixel_t(p->css_width()));
						if(p->m_js)
						{
							p->m_js->document_loaded();
							p->m_js->layout_event();
						}

						// after attach_thread: frames share the runtime
						p->update_frames();
					}

					reported_cursor.clear();
					selection_version = 0;
					schedule.reset(html::render::tile_geometry());
					damage_all();

					std::string url = p->m_url;
					std::string error = p->m_error;
					p->post_event([url, error](view_client* c) { c->on_loaded(url, error); });
					remote_publish(this, p->m_title, p->m_url);

					if(auto b = dt->get()) b->on_page_ready();

					if(p->m_js && !dt_inbox.empty())
					{
						std::deque<std::string> inbox;
						inbox.swap(dt_inbox);

						for(const std::string& json : inbox)
							p->m_js->devtools_message(json);
					}
				}

				void notify_selection(page* p)
				{
					if(!p->m_doc || !p->m_js) return;

					unsigned v = p->m_doc->selection_version();

					if(v == selection_version) return;

					selection_version = v;
					p->m_js->selection_changed();
				}

				void after_input(page* p)
				{
					a11y_version++;

					if(p->m_doc && p->m_doc->needs_layout())
					{
						p->m_doc->render(html::pixel_t(p->css_width()));
						layout_damage(p);
					}

					notify_selection(p);

					if(p->m_cursor != reported_cursor)
					{
						reported_cursor = p->m_cursor;

						std::string c = reported_cursor == "auto" ? "default" : reported_cursor;
						p->post_event([c](view_client* cl) { cl->on_cursor(c); });
					}

					auto scrolled = p->m_doc ? p->m_doc->take_user_scrolled() : std::vector<html::element::ptr>();

					if(p->m_js && !scrolled.empty()) p->m_js->elements_scrolled(scrolled);
				}

				std::shared_ptr<tile_scene> scene = std::make_shared<tile_scene>();
				std::unique_ptr<html::render::raster_worker> raster; // created on first paint; never with view_options::raster_thread false
				html::render::tile_schedule schedule;                // kept tiles: their geometry and what to redraw
				html::render::tile_pool pool{yurba::display::draw::alpha::premultiplied, 6}; // bitmaps of tiles replaced here
				uint64_t tile_seq = 0;
				uint64_t tile_group = 0; // paint() count: the raster thread shows one paint's tiles together
				int shown_top = 0;       // device px scroll position the tiles are drawn for
				bool shown_valid = false;
				bool moved = false; // page scrolled, so the outputs show everything again

				yurba::display::draw::color clear_color() const
				{
					return opt.transparent ? yurba::display::draw::color{0, 0, 0, 0} : yurba::display::draw::color{1, 1, 1, 1};
				}

				// the targets' pixels
				yurba::display::draw::bitmap_options target_options() const
				{
					yurba::display::draw::bitmap_options o;
					o.target = true;
					o.mode = opt.transparent ? yurba::display::draw::alpha::premultiplied : yurba::display::draw::alpha::ignore;
					return o;
				}

				bool tile_present(int y)
				{
					std::lock_guard<std::mutex> guard(scene->lock);
					return scene->bitmap_of(y) != nullptr;
				}

				void reset_tiles(const html::render::tile_geometry& geo);
				// what stays in place while the page scrolls to top; left: the tiles' left edge, device px
				void damage_fixed_boxes(page* p, int top, int left);
				// start: now_us() of the paint, off-screen tiles stop 3 ms after it
				void draw_tiles(page* p, const html::render::tile_geometry& geo, const std::vector<html::render::tile_schedule::work>& todo,
				                int top, uint64_t start, ULONGLONG now_ms);
				void paint();

				bool finish()
				{
					paint();

					if(moved) return true;

					std::lock_guard<std::mutex> guard(scene->lock);
					return !scene->changed.empty();
				}

				struct output
				{
						bool full = true;         // everything next time
						std::vector<RECT> damage; // document device px
						int top = 0;              // area it shows
						int left = 0;
						int w = 0;
						int h = 0;
				};

				output out_shared;
				output out_mem;
				output out_fallback; // render_texture's memory copy, apart from the host's buffers
				output out_direct;   // render_texture into a texture of the engine's own device
				yurba::display::draw::bitmap_ptr direct_bitmap;
				ID3D11Texture2D* direct_tex = nullptr; // the texture direct_bitmap wraps; compared, not used
				uint64_t direct_generation = 0;
				output out_frame[2]; // render_shared()'s two textures
				output out_picture;

				bool stale(const output& o, int w, int h)
				{
					return o.full || !o.damage.empty() || o.top != shown_top || o.left != schedule.geometry().left || o.w != w || o.h != h;
				}

				static void add_damage(std::vector<RECT>& damage, RECT r);
				void take_changes();
				// viewport device px
				std::vector<RECT> damage_of(output& o, int w, int h);
				// parts in viewport device px
				bool compose(yurba::display::draw::bitmap& target, const std::vector<RECT>& parts);

				struct target
				{
						ComPtr<ID3D11Texture2D> tex;
						ComPtr<IDXGIKeyedMutex> mutex;
						yurba::display::draw::bitmap_ptr bitmap;
						HANDLE handle = nullptr;
						int w = 0;
						int h = 0;
						uint64_t generation = 0;
						ComPtr<ID3D11Device> game_device;
						ComPtr<ID3D11Texture2D> game_tex;
						ComPtr<IDXGIKeyedMutex> game_mutex;
						bool share_failed = false;

						~target()
						{
							if(handle) CloseHandle(handle);
						}
				};

				std::unique_ptr<target> shared;
				// The game texture that holds the picture carries this tag as private data: a new texture at its address has
				// none, and the view holds no reference to the game's texture. A new tag forgets every texture.
				uint64_t game_tex_tag = next_game_tex_tag();

				static uint64_t next_game_tex_tag()
				{
					static std::atomic<uint64_t> counter{0};
					return ++counter;
				}

				// {6F1B8E52-3C0A-4E8B-9C57-1D2A6B0E4F31}
				static constexpr GUID game_tex_guid = {0x6f1b8e52, 0x3c0a, 0x4e8b, {0x9c, 0x57, 0x1d, 0x2a, 0x6b, 0x0e, 0x4f, 0x31}};

				bool holds_picture(ID3D11Texture2D* tex)
				{
					uint64_t tag = 0;
					UINT size = sizeof tag;

					return SUCCEEDED(tex->GetPrivateData(game_tex_guid, &size, &tag)) && size == sizeof tag && tag == game_tex_tag;
				}

				void mark_picture(ID3D11Texture2D* tex) { tex->SetPrivateData(game_tex_guid, sizeof game_tex_tag, &game_tex_tag); }

				yurba::display::draw::bitmap_ptr mem_target;
				yurba::display::draw::bitmap_ptr mem_read;
				int mem_w = 0;
				int mem_h = 0;
				uint64_t mem_generation = 0;
				std::vector<uint8_t> fallback; // pixels when the texture can't be shared, e.g. a different adapter

				bool ensure_shared(int w, int h);
				bool ensure_memory(int w, int h);
				// o: the damage this buffer has not seen yet
				bool render_memory(void* bgra, int stride, std::vector<rect>* changed, output& o);
				// true: game_tex is on the engine's device (yurba::embed::d3d_device) and is drawn into, without a shared copy
				bool wrap_direct(ID3D11Texture2D* game_tex, const ComPtr<ID3D11Device>& game_dev, const D3D11_TEXTURE2D_DESC& td, int vw,
				                 int vh);
				void open_shared(const ComPtr<ID3D11Device>& game_dev);
				bool render_texture(ID3D11Texture2D* game_tex);

				struct frame_set
				{
						ComPtr<ID3D11Texture2D> tex[2];
						yurba::display::draw::bitmap_ptr bitmap[2];
						HANDLE handle[2] = {};
						ComPtr<ID3D11Fence> ready;
						ComPtr<ID3D11Fence> release;
						HANDLE ready_handle = nullptr;
						HANDLE release_handle = nullptr;
						uint64_t ready_value = 0;  // last value signaled on ready
						uint64_t value_of[2] = {}; // ready value of the picture in each texture
						int newest = -1;           // texture with the newest picture
						int w = 0;
						int h = 0;
						uint64_t device_generation = 0;
						uint64_t id = 0; // shared_frame::generation

						~frame_set()
						{
							for(HANDLE h : handle)
								if(h) CloseHandle(h);

							if(ready_handle) CloseHandle(ready_handle);
							if(release_handle) CloseHandle(release_handle);
						}
				};

				std::unique_ptr<frame_set> frames;
				bool frames_unsupported = false; // no ID3D11Device5 (before Windows 10 1703)

				bool ensure_frames(int w, int h);

				// picture()'s: drawn here, then copied into what the game samples
				struct picture_set
				{
						yurba::display::draw::bitmap_ptr drawn;
						std::unique_ptr<yurba::display::draw::shared_picture> shown;
						uint64_t generation = 0;
						int w = 0;
						int h = 0;
						bool complete = false;
				};

				std::unique_ptr<picture_set> own_picture;

				std::shared_ptr<yurba::display::gpu::texture> picture();
				void describe(shared_frame& out);
				bool render_shared(shared_frame& out);

				// takes over the printer DC
				bool print_to(HDC printer, const print_options& o, const std::wstring& to_file);
		};

		// the page and box under a view point; used by input and accessibility
		struct view_hit
		{
				page* p = nullptr;
				html::pixel_t x; // in p's document
				html::pixel_t y;
				html::pixel_t cx; // in its viewport
				html::pixel_t cy;
		};

		inline view_hit hit_at(view::impl* m, int x, int y)
		{
			view_hit h;
			page* top = m->shown();
			if(!top || !top->m_doc) return h;

			html::pixel_t px = m->css(x) + html::pixel_t(top->m_scroll_x);
			html::pixel_t py = m->css(y) + html::pixel_t(top->m_scroll_y);

			h.p = top;
			if(page* f = top->frame_at(px, py)) h.p = f;

			h.x = px;
			h.y = py;

			h.cx = px - html::pixel_t(h.p->m_scroll_x);
			h.cy = py - html::pixel_t(h.p->m_scroll_y);

			return h;
		}
	} // namespace embed
} // namespace yurba
