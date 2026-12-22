#include "embed_view.h"

namespace yurba
{
	namespace embed
	{
		uint64_t adapter_luid()
		{
			return g_initialized ? yurba::display::draw::device::get().adapter_luid() : 0;
		}

		ID3D11Device* d3d_device()
		{
			if(!g_initialized) return nullptr;

			return yurba::display::frame_device().Detach();
		}

		// the drawing device's lock, held per thread in the order the locks are made
		static thread_local std::vector<std::unique_ptr<yurba::display::draw::device_lock>> t_held;

		device_lock::device_lock()
		{
			t_held.push_back(std::make_unique<yurba::display::draw::device_lock>());
		}

		device_lock::~device_lock()
		{
			t_held.pop_back();
		}

		void trim_gpu()
		{
			if(!g_initialized) return;

			device_lock lock;
			yurba::display::draw::device::get().trim(0);
		}

// on the view's thread
#if YURBA_EMBED_DEVTOOLS
		struct view_devtools_host : html::devtools::host
		{
				view::impl* m;

				explicit view_devtools_host(view::impl* m) : m(m) {}

				bool page(html::devtools::page_info& out) override
				{
					auto* p = m->shown();
					if(!p || !p->m_doc) return false;

					out.m_doc = p->m_doc;
					out.m_js = p->m_js.get();
					out.m_url = p->m_url;
					out.m_caption = widen(p->m_title);
					out.m_base_path = p->m_base_url;
					out.m_source = p->m_html;
					out.m_js_url = p->m_js_url;

					out.make_url_fn = [p](const char* href, const char* base, std::string& o)
					{
						p->make_url(href, base, o);
					};

					return true;
				}

				std::vector<html::devtools::console_entry> console_history() override
				{
					std::lock_guard<std::mutex> guard(m->dt->lock);
					return std::vector<html::devtools::console_entry>(m->dt->console.begin(), m->dt->console.end());
				}

				void relayout() override
				{
					auto* p = m->shown();
					if(!p || !p->m_doc) return;

					p->m_doc->render(html::pixel_t(p->css_width()));

					m->damage_all();
				}

				void redraw(const RECT*) override { m->redraw_overlay(); }

				void redraw_box(const html::position& box) override { m->damage_box(m->shown(), box); }

				void viewport(html::position& view) override
				{
					auto* p = m->shown();

					view = p ? html::position(p->m_scroll_x, p->m_scroll_y, p->css_width(), p->css_height()) : html::position();
				}

				POINT scroll_position() override
				{
					auto* p = m->shown();
					if(!p) return POINT{0, 0};

					return POINT{(LONG) std::lround(p->m_scroll_x * m->opt.scale), (LONG) std::lround(p->m_scroll_y * m->opt.scale)};
				}

				void scroll_to(double x, double y) override
				{
					if(auto* p = m->shown()) p->scroll_to(x, y);
				}

				void reload() override
				{
					auto* p = m->shown();
					if(!p) return;

					if(!p->m_html.empty())
						m->self->load_html(p->m_html, p->m_url);
					else
						m->self->load(p->m_url);
				}

				void navigate(const std::wstring& url) override { m->self->load(narrow(url)); }

				bool fetch(const std::string& url, const std::string& referer, std::string& body, std::string& mime,
				           std::string& error) override
				{
					if(m->client && m->client->load_resource(url, body, mime)) return true;

					html::net::request req;
					req.url = url;
					req.cache = html::net::cache_mode::force_cache;
					req.referer = referer;
					req.site_for_cookies = referer;

					html::net::response resp = html::net::fetch(req);

					if(!resp.error.empty())
					{
						error = resp.error;
						return false;
					}

					body = std::move(resp.body);
					mime = resp.head.content_type;
					return true;
				}

				void timer(bool on) override
				{
					m->dt_timer = on;
					m->dt_timer_at = GetTickCount64() + 400;
				}

				// automation runs on the view's thread inside update()
				double device_scale() override { return m->opt.scale; }

				bool input_mouse(const mouse_event& e) override
				{
					double s = m->opt.scale;
					int x = (int) std::lround(e.x * s);
					int y = (int) std::lround(e.y * s);

					mouse_button b = e.button == 1 ? mouse_button::middle : e.button == 2 ? mouse_button::right : mouse_button::left;

					switch(e.kind)
					{
					case mouse_event::move:
						m->self->mouse_move(x, y);
						break;
					case mouse_event::press:
						m->self->mouse_down(x, y, b);
						break;
					case mouse_event::release:
						m->self->mouse_up(x, y, b);
						break;
					case mouse_event::wheel:
						m->self->mouse_wheel(x, y, (float) e.delta_y, (float) e.delta_x);
						break;
					}

					return true;
				}

				bool input_key(bool down, UINT vk, const std::string& key, int modifiers) override
				{
					embed::key k;
					k.vk = (int) vk;
					k.name = key;
					k.alt = (modifiers & 1) != 0;
					k.ctrl = (modifiers & 2) != 0;
					k.shift = (modifiers & 8) != 0;

					if(down)
						m->self->key_down(k);
					else
						m->self->key_up(k);

					return true;
				}

				bool input_text(const std::wstring& text, bool after_key) override
				{
					// an earlier key's preventDefault must not swallow inserted text
					if(after_key)
					{
						for(wchar_t ch : text)
							m->self->char_input(ch);
						return true;
					}

					// inserted at once (Input.insertText, as an IME commit): one beforeinput and input for all of it, as Chrome
					m->key_prevented = false;
					std::string utf8 = html::codec::wide_to_utf8(text);
					auto* p = m->focus_page();

					if(utf8.empty() || !p || !p->m_doc) return true;

					if((p->m_js && p->m_doc->editing() && p->m_js->text_input(utf8)) || p->m_doc->on_text(utf8, m->redraw(p)))
					{
						p->m_doc->set_caret_visible(true);
						m->damage_caret(p);
					}

					m->caret_toggle = GetTickCount64();
					m->after_input(p);

					return true;
				}

				bool capture(std::vector<uint8_t>& bgra, int& width, int& height) override
				{
					width = m->opt.width;
					height = m->opt.height;

					bgra.assign((size_t) width * height * 4, 0);

					return m->self->render(bgra.data(), width * 4);
				}
		};
#endif

		namespace
		{
			struct remote_view
			{
					int id = 0;
					view::impl* m = nullptr;
					std::string title;
					std::string url;
			};

			std::mutex g_remote_lock;
			std::vector<remote_view> g_remote_views;
			int g_remote_next = 1;
		} // namespace

		namespace detail
		{
			void remote_register(view::impl* m)
			{
				std::lock_guard<std::mutex> guard(g_remote_lock);
				g_remote_views.push_back({g_remote_next++, m});
			}

			void remote_unregister(view::impl* m)
			{
				std::lock_guard<std::mutex> guard(g_remote_lock);

				for(auto it = g_remote_views.begin(); it != g_remote_views.end(); ++it)
				{
					if(it->m != m) continue;

					g_remote_views.erase(it);
					break;
				}
			}

			void remote_publish(view::impl* m, const std::string& title, const std::string& url)
			{
				std::lock_guard<std::mutex> guard(g_remote_lock);

				for(auto& v : g_remote_views)
				{
					if(v.m != m) continue;

					v.title = title;
					v.url = url;
				}
			}
		} // namespace detail

#if YURBA_EMBED_DEVTOOLS
		void view::impl::dt_attach(std::shared_ptr<html::devtools::session> s)
		{
			if(!dt_host) dt_host = std::make_unique<view_devtools_host>(this);

			auto b = std::make_shared<html::devtools::backend>(dt_host.get(), s);
			b->start();

			std::shared_ptr<html::devtools::backend> old;
			{
				std::lock_guard<std::mutex> guard(dt->lock);
				old = dt->backend;
				dt->backend = b;
			}

			if(old) old->detach();
		}
#else
		void view::impl::dt_attach(std::shared_ptr<html::devtools::session>)
		{
		}
#endif

		bool set_device(yurba::display::gpu::device* device)
		{
			{
				// no raster thread draws meanwhile; the next update() starts them again
				std::lock_guard<std::mutex> guard(g_remote_lock);
				for(const remote_view& v : g_remote_views)
				{
					v.m->raster.reset();
					v.m->damage_all();
					v.m->own_picture.reset();
				}
			}

			return yurba::display::draw::device::use_device(device);
		}

		bool initialize(const settings& s)
		{
			if(g_initialized) return true;

			if(s.adapter_luid) yurba::display::draw::device::prefer_adapter(s.adapter_luid);

			html::js::set_jit_enabled(s.jit);
			html::js::set_video_codecs(html::js::media::video_codecs());

			html::js::set_worker_container_factory(
				[]
				{
					static auto fonts =
						std::make_shared<html::render::font_context>([](const std::string&, std::string&) { return false; });
					return html::render::make_offscreen_container(fonts);
				});
			if(!(s.device && set_device(s.device)) && !yurba::display::frame_device()) return false;

			// also null, dropping a previous initialize()'s transport
			html::net::set_transport(s.transport);

			html::net::set_cache_enabled(!s.cache_dir.empty());
			if(!s.cache_dir.empty()) html::net::set_cache_directory(s.cache_dir);

			if(!s.storage_dir.empty())
			{
				std::wstring dir = s.storage_dir;

				while(!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/'))
					dir.pop_back();

				html::js::web_storage::set_directory(dir + L"\\localstorage");
				html::js::idb_store::set_directory(dir + L"\\indexeddb");
				html::js::code_cache::set_directory(dir + L"\\jscache");
				g_storage = true;
			}

			g_initialized = true;
			return true;
		}

		void shutdown()
		{
			if(!g_initialized) return;

			if(g_storage)
			{
				html::js::web_storage::flush();
				html::js::idb_store::flush();
			}

			html::net::shutdown();
			html::js::engine::finish_prepared_runtime();

			if(yurba::display::draw::device::hosted()) set_device(nullptr);

			g_initialized = false;
		}

		view::view() : m(new impl)
		{
			m->self = this;
			m->events_client.m = m.get();
			m->replies->m = m.get();
			m->tasks->m = m.get();

			remote_register(m.get());
		}

		view::~view()
		{
			remote_unregister(m.get());

			if(m->dt_session) m->dt_session->close();
			if(m->dt_shows) m->dt_shows->close();

			{
				std::lock_guard<std::mutex> guard(m->tasks->lock);
				m->tasks->m = nullptr;
				m->tasks->items.clear();
			}

			if(auto b = m->dt->get()) b->detach();

			// raster thread first: it replays the pages' display lists; pages before fonts
			m->raster.reset();
			m->dropped.clear();
			m->next.reset();
			m->cur.reset();

			if(m->guard) m->guard->detach();

			std::lock_guard<std::mutex> guard(m->replies->lock);
			m->replies->m = nullptr;
		}

		std::unique_ptr<view> view::create(const view_options& options, view_client* client)
		{
			if(!g_initialized) return nullptr;

			std::unique_ptr<view> v(new view);

			v->m->opt = options;
			v->m->opt.width = std::max(1, options.width);
			v->m->opt.height = std::max(1, options.height);

			if(v->m->opt.scale <= 0) v->m->opt.scale = 1;

			if(client) v->m->client = client;

			v->m->schedule.set_max_parts(4);

			v->m->guard = std::make_shared<client_guard>(v->m->client);

			{
				// remote sessions may already post from their thread
				std::lock_guard<std::mutex> guard(v->m->tasks->lock);
				v->m->tasks->wake = v->m->guard;
			}

			v->m->fonts = std::make_shared<html::render::font_context>(
				[c = v->m->guard](const std::string& url, std::string& sfnt)
				{
					resource r = fetch_resource(c.get(), url, "font", {});
					return r.ok() && html::decode_web_font(r.body, sfnt);
				});

			return v;
		}

		void view::load(const std::string& url)
		{
			auto p = std::make_unique<page>(m->fonts, m->guard, m->opt.width, m->opt.height, m->opt.scale);

			p->m_url = has_scheme(url) ? url : file_url(url);

			m->begin_page(std::move(p));
		}

		void view::load_html(const std::string& html, const std::string& base_url)
		{
			auto p = std::make_unique<page>(m->fonts, m->guard, m->opt.width, m->opt.height, m->opt.scale);

			p->m_url = base_url;
			p->m_base_url = base_url;
			p->m_js_url = has_scheme(base_url) ? base_url : file_url(base_url);
			p->m_html = html;
			p->m_from_html = true;

			m->begin_page(std::move(p));
		}

		void view::resize(int width, int height, float scale)
		{
			m->opt.width = std::max(1, width);
			m->opt.height = std::max(1, height);

			if(scale > 0) m->opt.scale = scale;

			for(page* p : {m->cur.get(), m->next.get()})
			{
				if(!p) continue;

				p->m_width = m->opt.width;
				p->m_height = m->opt.height;
				p->m_scale = m->opt.scale;
			}

			if(page* p = m->shown(); p && p->m_doc)
			{
				p->m_doc->media_changed();
				if(p->m_js) p->m_js->resize_event();
				p->m_doc->render(html::pixel_t(p->css_width()));
				if(p->m_js) p->m_js->layout_event();

				p->scroll_to(p->m_scroll_x, p->m_scroll_y);
			}

			m->damage_all();
		}

		void view::send(const std::string& type, const std::string& json)
		{
			page* p = m->shown();

			if(p && p->m_js) p->m_js->embed_message(type, json);
		}

		void view::respond(uint64_t id, const std::string& json)
		{
			page* p = m->shown();

			if(p && p->m_js) p->m_js->embed_respond(id, true, json);
		}

		void view::reject(uint64_t id, const std::string& text)
		{
			page* p = m->shown();

			if(p && p->m_js) p->m_js->embed_respond(id, false, text);
		}

		void view::eval(const std::string& script)
		{
			page* p = m->shown();

			if(p && p->m_js) p->m_js->eval(script, "<view::eval>");
		}

		void view::trim_memory()
		{
			page* p = m->shown();
			if(p && p->m_js) p->m_js->collect_garbage();

			trim_gpu();
			_heapmin();
		}

		static void blink_caret(view::impl* m)
		{
			page* fp = m->focus_page();
			if(!m->focused || !fp || !fp->m_doc || !fp->m_doc->has_caret()) return;

			ULONGLONG now = GetTickCount64();
			UINT blink = GetCaretBlinkTime() == INFINITE ? 530 : GetCaretBlinkTime();

			if(now - m->caret_toggle >= blink)
			{
				m->caret_toggle = now;
				fp->m_doc->set_caret_visible(!fp->m_doc->caret_visible());
				m->damage_caret(fp);
			}
		}

		// loads what p asked for with m_navigate
		static void follow_navigation(view::impl* m, page* p)
		{
			std::string url;
			url.swap(p->m_navigate);

			bool post = p->m_navigate_post;
			std::string body = std::move(p->m_navigate_body);
			std::string type = std::move(p->m_navigate_type);
			p->m_navigate_post = false;

			std::string here = p->m_url.substr(0, p->m_url.find('#'));
			bool fragment = !post && url.compare(0, here.size(), here) == 0 && url.size() > here.size() && url[here.size()] == '#';
			std::string referer = p->origin_url();

			m->give_events(p);

			if(!fragment && m->client->on_navigate(url))
			{
				auto np = std::make_unique<page>(m->fonts, m->guard, m->opt.width, m->opt.height, m->opt.scale);
				np->m_url = has_scheme(url) ? url : file_url(url);
				np->m_referer = referer;
				np->m_post = post;
				np->m_post_body = std::move(body);
				np->m_post_type = std::move(type);

				m->begin_page(std::move(np));
			}
		}

		bool view::update()
		{
			m->run_tasks();

			if(m->dt_timer && GetTickCount64() >= m->dt_timer_at)
			{
				m->dt_timer = false;
				if(auto b = m->dt->get()) b->on_timer();
			}

			{
				std::vector<std::tuple<uint64_t, bool, std::string>> answers;
				{
					std::lock_guard<std::mutex> guard(m->replies->lock);
					answers.swap(m->replies->items);
				}

				for(auto& a : answers)
				{
					if(std::get<1>(a))
						respond(std::get<0>(a), std::get<2>(a));
					else
						reject(std::get<0>(a), std::get<2>(a));
				}
			}

			if(g_storage)
			{
				ULONGLONG now = GetTickCount64();
				ULONGLONG last = g_storage_flushed;

				if(now - last > 5000 && g_storage_flushed.compare_exchange_strong(last, now)) html::js::web_storage::flush();
			}

			std::erase_if(m->dropped,
			              [](const std::unique_ptr<page>& p)
			              {
							  p->m_abandoned = true;
							  return p->m_ready.load();
						  });

			m->show_next();

			page* p = m->shown();
			if(p && p->m_doc)
			{
				p->take_net_images();
				p->give_image_events();
				p->run_tasks();

				p->m_doc->update_animations(m->redraw(p));

				std::vector<html::animation_event> events = p->m_doc->take_animation_events();
				if(p->m_js && !events.empty()) p->m_js->animation_events(events);
				if(p->m_js && p->m_js->has_animation_frames()) p->m_js->run_animation_frame();

				if(m->scrollbar)
				{
					page* sp = m->resolve(m->scroll_doc);
					if(sp) sp->m_doc->scrollbar_repeat(m->redraw(sp));
				}

				bool layout = p->m_layout_changed.exchange(false) || p->m_doc->needs_layout();
				if(layout)
				{
					p->m_doc->render(html::pixel_t(p->css_width()));
					p->scroll_to(p->m_scroll_x, p->m_scroll_y);
					p->update_frames();
					m->layout_damage(p);
				}

				if(p->m_paint_changed.exchange(false) || layout) m->paint_damage(p);
				if(p->m_damage_all.exchange(false)) m->damage_all();

				p->run_frames([&](page* f) { m->damage_frame(f); });
				p->playing_videos(m->redraw(p));

				blink_caret(m.get());

				m->after_input(p);

				if(!p->m_navigate.empty())
				{
					follow_navigation(m.get(), p);
					return m->finish();
				}

				m->give_events(p);
			}

			bool changed = m->finish();
			if(changed) m->a11y_version++;
			return changed;
		}

		int view::idle_ms()
		{
			const int most = 250;

			if(m->tasks_pending()) return 0;
			if(m->next || !m->dropped.empty()) return 0;

			{
				std::lock_guard<std::mutex> guard(m->replies->lock);
				if(!m->replies->items.empty()) return 0;
			}

			page* p = m->shown();
			if(!p || !p->m_doc) return most;

			if(m->scrollbar || p->moving()) return 0;

			{
				std::lock_guard<std::mutex> guard(p->m_lock);
				if(!p->m_events.empty()) return 0;
			}

			if(m->raster && m->raster->pending()) return 0;

			{
				std::lock_guard<std::mutex> guard(m->scene->lock);
				if(!m->scene->changed.empty()) return 0;
			}

			ULONGLONG now = GetTickCount64();
			long long wait = most;

			if(ULONGLONG t = p->timer_at()) wait = std::min(wait, t > now ? (long long) (t - now) : 0LL);

			page* fp = m->focus_page();
			if(m->focused && fp && fp->m_doc && fp->m_doc->has_caret())
			{
				UINT blink = GetCaretBlinkTime() == INFINITE ? 530 : GetCaretBlinkTime();
				ULONGLONG due = m->caret_toggle + blink;

				wait = std::min(wait, due > now ? (long long) (due - now) : 0LL);
			}

			return (int) std::max(0LL, wait);
		}

		bool view::render(ID3D11Texture2D* target)
		{
			return m->render_texture(target);
		}

		bool view::render(void* bgra, int stride)
		{
			return m->render_memory(bgra, stride, nullptr, m->out_mem);
		}

		bool view::render(void* bgra, int stride, std::vector<rect>& changed)
		{
			return m->render_memory(bgra, stride, &changed, m->out_mem);
		}

		bool view::render_shared(shared_frame& frame)
		{
			return m->render_shared(frame);
		}

		std::shared_ptr<yurba::display::gpu::texture> view::picture()
		{
			return m->picture();
		}

		bool view::open_devtools(view& frontend, bool dark, const std::string& language)
		{
#if !YURBA_EMBED_DEVTOOLS
			(void) frontend;
			(void) dark;
			(void) language;
			return false;
#else
			if(&frontend == this) return false;

			close_devtools();

			if(frontend.m->dt_shows) frontend.m->dt_shows->close();

			impl* tm = m.get();
			impl* fm = frontend.m.get();
			auto tq = tm->tasks;
			auto fq = fm->tasks;

			// each end runs in its view's update(); a destroyed view's tasks never run
			html::devtools::session::ends e;
			e.post_target = [tq](std::function<void()> fn)
			{
				tq->post(std::move(fn));
			};
			e.post_frontend = [fq](std::function<void()> fn)
			{
				fq->post(std::move(fn));
			};
			e.attach = [tm](std::shared_ptr<html::devtools::session> s)
			{
				tm->dt_attach(std::move(s));
			};
			e.detach = [tm](html::devtools::session* s)
			{
				tm->dt_detach(s);
			};
			e.backend_of = [tm]
			{
				return tm->dt->get();
			};
			e.set_frontend = [fm](std::weak_ptr<html::devtools::session> s)
			{
				std::lock_guard<std::mutex> guard(fm->dt->lock);
				fm->dt->frontend = std::move(s);
			};
			e.deliver = [fm](const std::string& json)
			{
				fm->dt_deliver(json);
			};

			auto s = std::make_shared<html::devtools::session>(std::move(e));

			tm->dt_session = s;
			fm->dt_shows = s;
			fm->dt_inbox.clear();

			// before the load: the page's first message comes from its loader thread
			{
				std::lock_guard<std::mutex> guard(fm->dt->lock);
				fm->dt->frontend = s;
			}

			s->start();

			frontend.load_html(html::devtools::frontend_html(),
			                   std::string("about:devtools?theme=") + (dark ? "dark" : "light") + "&lang=" + language);

			return true;
#endif
		}

		void view::close_devtools()
		{
			if(!m->dt_session) return;

			m->dt_session->close();
			m->dt_session.reset();
		}

		bool view::devtools_open() const
		{
			return m->dt_session && !m->dt_session->closed();
		}

#if YURBA_EMBED_DEVTOOLS
		namespace
		{
			class embed_remote : public html::devtools::remote::provider
			{
				public:
					std::vector<html::devtools::remote::target> targets() override
					{
						std::vector<html::devtools::remote::target> out;

						std::lock_guard<std::mutex> guard(g_remote_lock);

						for(const auto& v : g_remote_views)
						{
							html::devtools::remote::target t;
							t.id = std::to_string(v.id);
							t.url = v.url;
							t.title = v.title.empty() ? v.url : v.title;

							out.push_back(std::move(t));
						}

						return out;
					}

					bool target_ends(const std::string& id, html::devtools::session::ends& e) override
					{
						std::lock_guard<std::mutex> guard(g_remote_lock);

						for(const auto& v : g_remote_views)
						{
							if(std::to_string(v.id) != id) continue;

							view::impl* tm = v.m;
							auto tq = tm->tasks;

							e.post_target = [tq](std::function<void()> fn)
							{
								tq->post(std::move(fn));
							};
							e.attach = [tm](std::shared_ptr<html::devtools::session> s)
							{
								tm->dt_attach(std::move(s));
							};
							e.detach = [tm](html::devtools::session* s)
							{
								tm->dt_detach(s);
							};
							e.backend_of = [tm]
							{
								return tm->dt->get();
							};

							return true;
						}

						return false;
					}

					std::string product() override { return "YurbaEmbed"; }
			};
		} // namespace

		int start_remote_debugging(int port)
		{
			std::string error;
			int got = html::devtools::remote::start(port, std::make_shared<embed_remote>(), &error);

			if(!got) OutputDebugStringA(("YurbaEmbed remote debugging: " + error + "\n").c_str());

			return got;
		}
#else
		int start_remote_debugging(int)
		{
			return 0;
		}
#endif

		void view::devtools_menu_choice(int menu_id, int item_id)
		{
			m->dt_deliver("{\"hostMenu\":" + std::to_string(menu_id) + ",\"choice\":" + std::to_string(item_id) + "}");
		}

		std::string view::url() const
		{
			if(m->next) return m->next_url;
			return m->cur ? m->cur->m_url : std::string();
		}

		std::string view::title() const
		{
			return m->cur ? m->cur->m_title : std::string();
		}

		bool view::loading() const
		{
			return m->next != nullptr;
		}

		int view::width() const
		{
			return m->opt.width;
		}

		int view::height() const
		{
			return m->opt.height;
		}
	} // namespace embed
} // namespace yurba
