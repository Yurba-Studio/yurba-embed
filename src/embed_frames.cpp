#include "embed_page.h"

namespace yurba
{
	namespace embed
	{
		namespace detail
		{
			void page::collect_iframes(const html::element::ptr& el, std::vector<html::element::ptr>& out)
			{
				if(!el) return;

				if(el->tag() == html::_iframe_) out.push_back(el);

				for(const auto& c : el->children())
					collect_iframes(c, out);
			}

			bool page::content_box(const html::element::ptr& el, html::position& box)
			{
				auto ri = el->get_render_item();
				if(!ri) return false;

				box = ri->get_placement();
				return box.width > html::pixel_t(0) || box.height > html::pixel_t(0);
			}

			std::string page::frame_source(const html::element::ptr& el)
			{
				if(const char* d = el->get_attr("srcdoc")) return std::string("srcdoc:") + d;

				const char* src = el->get_attr("src");
				if(!src || !*src) return "about:blank";

				std::string abs;
				make_url(src, nullptr, abs);

				return abs;
			}

			page* page::frame_of(const html::element* el) const
			{
				for(const auto& f : m_frames)
				{
					if(f.el.lock().get() == el) return f.p.get();
				}

				return nullptr;
			}

			std::unique_ptr<page> page::new_frame(const html::element::ptr& el)
			{
				auto f = std::make_unique<page>(m_font_ref, m_client_ref, m_width, m_height, m_scale);

				f->m_frame_parent = this;
				f->m_frame_el = el;
				f->m_attached = true;

				html::position box;
				if(content_box(el, box))
				{
					f->m_frame_w = (float) box.width;
					f->m_frame_h = (float) box.height;
				}

				return f;
			}

			void page::frame_load(const std::string& src)
			{
				if(src.starts_with("srcdoc:"))
				{
					frame_document(src.substr(7), "about:srcdoc");
					return;
				}

				if(src.empty() || src.starts_with("about:"))
				{
					frame_document("<html><head></head><body></body></html>", "about:blank");
					return;
				}

				auto fd = std::make_shared<frame_doc>();
				m_frame_doc = fd;
				std::shared_ptr<client_guard> client = m_client_ref;
				std::string referer = m_frame_parent ? m_frame_parent->origin_url() : std::string();

				std::thread(
					[fd, client, src, referer]
					{
						resource r = fetch_resource(client.get(), src, "document", referer);
						std::string html;
						std::string charset;

						if(!r.body.empty())
						{
							html = std::move(r.body);
							charset = r.charset();
						}
						else
						{
							html = "<html><body style=\"font: 13px sans-serif; color: #888; padding: 8px\">The frame could not be "
						           "loaded: " +
						           html_escape(r.error) + "</body></html>";
						}

						{
							std::lock_guard<std::mutex> guard(fd->lock);
							fd->html = std::move(html);
							fd->charset = std::move(charset);
							fd->url = r.final_url.empty() ? src : r.final_url;
							fd->ready = true;
						}

						client->wake();
					})
					.detach();
			}

			void page::frame_document(const std::string& html, const std::string& url, const std::string& charset)
			{
				auto el = m_frame_el.lock();
				if(!m_frame_parent || !el) return;

				if(m_js) m_js.reset();
				m_frames.clear();

				m_url = url;

				bool about = url.starts_with("about:");
				m_base_url = about ? m_frame_parent->m_base_url : url;
				m_js_url = url;
				m_scroll_x = m_scroll_y = 0;

				html::encoding enc = charset.empty() ? html::encoding::null : html::get_encoding(charset);

				m_doc = html::document::parse(
					html::estring(html, enc, enc == html::encoding::null ? html::confidence::tentative : html::confidence::certain), this);

				if(!m_doc) return;

				if(m_frame_parent->m_js)
				{
					m_js.reset(new html::js::engine(m_doc, this, m_js_url, *m_frame_parent->m_js, el));
					m_js->run_scripts();
				}

				m_doc->render(html::pixel_t(css_width()));

				if(m_js)
				{
					m_js->document_loaded();
					run_tasks();
				}

				// a frame whose scripts still load fires its iframe's load itself, when its own load event fires
				if(m_frame_parent->m_js && !(m_js && m_js->defer_frame_load())) m_frame_parent->m_js->frame_loaded(el);

				update_frames();
				top()->m_damage_all = true;
			}

			bool page::frame_connected(const html::element::ptr& el)
			{
				if(!m_doc || !el || frame_of(el.get())) return true;

				std::string src = frame_source(el);
				if(src != "about:blank") return true;

				frame f;
				f.el = el;
				f.src = src;
				f.p = new_frame(el);

				page* p = f.p.get();

				m_frames.push_back(std::move(f));

				p->frame_load(src);
				return true;
			}

			void page::update_frames()
			{
				if(!m_doc) return;

				std::vector<html::element::ptr> iframes;
				if(m_doc->root()) collect_iframes(m_doc->root(), iframes);

				for(auto it = m_frames.begin(); it != m_frames.end();)
				{
					auto el = it->el.lock();

					bool keep = el && std::ranges::contains(iframes, el) && frame_source(el) == it->src;

					if(keep)
						++it;
					else
						it = m_frames.erase(it);
				}

				for(const auto& el : iframes)
				{
					html::position box;
					bool laid_out = content_box(el, box);

					page* p = frame_of(el.get());

					if(!p)
					{
						// a frame shares this page's runtime, which must be on this thread
						if(m_js && m_js->loading()) continue;

						frame f;
						f.el = el;
						f.src = frame_source(el);
						f.p = new_frame(el);
						p = f.p.get();

						m_frames.push_back(std::move(f));
						p->frame_load(m_frames.back().src);

						continue;
					}

					if(laid_out && ((float) box.width != p->m_frame_w || (float) box.height != p->m_frame_h))
					{
						p->m_frame_w = (float) box.width;
						p->m_frame_h = (float) box.height;

						if(p->m_doc)
						{
							p->m_doc->media_changed();
							p->m_doc->render(html::pixel_t(p->m_frame_w));
							if(p->m_js) p->m_js->resize_event();
						}
					}

					p->update_frames();
				}
			}

			void page::draw_frame(html::uint_ptr hdc, const std::shared_ptr<html::element>& el, const html::position& box,
			                      const html::position* clip)
			{
				page* f = frame_of(el.get());
				if(!f || !f->m_doc) return;

				draw_document(hdc, *f, f->m_doc, box, clip, box.x - html::pixel_t(f->m_scroll_x), box.y - html::pixel_t(f->m_scroll_y));
			}

			page* page::frame_at(html::pixel_t& x, html::pixel_t& y)
			{
				for(const auto& f : m_frames)
				{
					auto el = f.el.lock();
					html::position box;
					if(!el || !f.p->m_doc || !content_box(el, box)) continue;

					if(x < box.left() || x >= box.right() || y < box.top() || y >= box.bottom()) continue;

					html::pixel_t fx = x - box.x + html::pixel_t(f.p->m_scroll_x);
					html::pixel_t fy = y - box.y + html::pixel_t(f.p->m_scroll_y);
					html::pixel_t ix = fx;
					html::pixel_t iy = fy;

					if(page* inner = f.p->frame_at(ix, iy))
					{
						x = ix;
						y = iy;
						return inner;
					}

					x = fx;
					y = fy;
					return f.p.get();
				}

				return nullptr;
			}

			bool page::has_page(const page* p) const
			{
				if(p == this) return true;

				for(const auto& f : m_frames)
				{
					if(f.p->has_page(p)) return true;
				}

				return false;
			}

			page* page::find_doc(const html::document* d)
			{
				if(!d) return nullptr;
				if(m_doc.get() == d) return this;

				for(const auto& f : m_frames)
				{
					if(page* p = f.p->find_doc(d)) return p;
				}

				return nullptr;
			}

			page* page::page_of(const html::element* el)
			{
				if(!el) return nullptr;

				if(m_doc && el->get_document() == m_doc) return this;

				for(const auto& f : m_frames)
				{
					if(page* p = f.p->page_of(el)) return p;
				}

				return nullptr;
			}

			bool page::box_in_top(html::position& b) const
			{
				const page* p = this;
				while(p->m_frame_parent)
				{
					auto el = p->m_frame_el.lock();
					html::position box;
					if(!el || !content_box(el, box)) return false;

					b.x += box.x - html::pixel_t(p->m_scroll_x);
					b.y += box.y - html::pixel_t(p->m_scroll_y);
					p = p->m_frame_parent;
				}

				return true;
			}

			bool page::run_frames(const std::function<void(page*)>& damaged)
			{
				bool any = false;

				// by index: frame scripts may insert an iframe here, growing m_frames
				for(size_t i = 0, n = m_frames.size(); i < n && i < m_frames.size(); i++)
				{
					page* p = m_frames[i].p.get();
					bool dirty = false;

					if(p->m_frame_doc)
					{
						std::string html;
						std::string url;
						std::string charset;
						bool ready = false;
						{
							std::lock_guard<std::mutex> guard(p->m_frame_doc->lock);
							if(p->m_frame_doc->ready)
							{
								ready = true;
								html = std::move(p->m_frame_doc->html);
								url = p->m_frame_doc->url;
								charset = p->m_frame_doc->charset;
							}
						}

						if(ready)
						{
							p->m_frame_doc.reset();
							p->frame_document(html, url, charset);
							dirty = true;
						}
					}

					if(!p->m_doc) continue;

					if(p->take_net_images()) dirty = true;

					p->give_image_events();
					p->run_tasks();

					if(p->m_doc->update_animations([&](const html::position&) { dirty = true; })) dirty = true;

					auto events = p->m_doc->take_animation_events();
					if(p->m_js && !events.empty()) p->m_js->animation_events(events);
					if(p->m_js && p->m_js->has_animation_frames()) p->m_js->run_animation_frame();

					if(p->m_layout_changed.exchange(false) || p->m_doc->needs_layout())
					{
						p->m_doc->render(html::pixel_t(p->css_width()));
						p->update_frames();
						dirty = true;
					}

					if(p->m_paint_changed.exchange(false)) dirty = true;
					if(p->media_playing()) dirty = true;

					if(!p->m_navigate.empty())
					{
						std::string url;
						url.swap(p->m_navigate);
						m_frames[i].src = url;

						p->frame_load(url);
					}

					if(p->run_frames(damaged)) any = true;

					if(dirty)
					{
						damaged(p);
						any = true;
					}
				}

				return any;
			}
		} // namespace detail
	} // namespace embed
} // namespace yurba
