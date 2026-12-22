#include "embed_view.h"

namespace yurba
{
	namespace embed
	{
		void view::mouse_move(int x, int y)
		{
			view_hit h = hit_at(m.get(), x, y);

			if(!h.p) return;

			page* p = h.p;

			if(auto b = m->dt->get(); b && b->inspecting())
			{
				b->inspect_hover(h.x, h.y, h.cx, h.cy);
				return;
			}

			if(m->scrollbar)
			{
				bool pressed = false;

				page* sp = m->resolve(m->scroll_doc);

				if(!sp) sp = p;

				sp->m_doc->scrollbar_move(h.x, h.y, h.cx, h.cy, m->redraw(sp), pressed);
				m->after_input(sp);
				return;
			}

			bool pressed = false;
			p->m_doc->scrollbar_move(h.x, h.y, h.cx, h.cy, m->redraw(p), pressed);

			page* old = m->resolve(m->hover_doc);

			if(old && old != p)
			{
				old->m_doc->on_mouse_leave(m->redraw(old));
				if(old->m_js) old->m_js->mouse_leave();
			}

			m->hover_doc = p->m_doc;
			if(p->m_js) p->m_js->mouse_event("mousemove", (float) h.x, (float) h.y, (float) h.cx, (float) h.cy, 0);

			p->m_doc->on_mouse_over(h.x, h.y, h.cx, h.cy, m->redraw(p));

			m->after_input(p);
		}

		void view::mouse_down(int x, int y, mouse_button button)
		{
			view_hit h = hit_at(m.get(), x, y);

			if(!h.p) return;

			page* p = h.p;

			if(auto b = m->dt->get(); b && b->inspecting() && button == mouse_button::left)
			{
				b->inspect_pick(h.x, h.y, h.cx, h.cy);
				m->dt_inspect_click = true;
				return;
			}

			m->focus_doc = p->m_doc;

			if(button != mouse_button::left)
			{
				if(p->m_js) p->m_js->mouse_event("mousedown", (float) h.x, (float) h.y, (float) h.cx, (float) h.cy, (int) button);

				m->after_input(p);
				return;
			}

			if(p->m_doc->scrollbar_down(h.x, h.y, h.cx, h.cy, m->redraw(p)))
			{
				m->scrollbar = true;
				m->scroll_doc = p->m_doc;
				m->after_input(p);
				return;
			}

			p->m_click_x = (float) h.x;
			p->m_click_y = (float) h.y;

			ULONGLONG now = GetTickCount64();
			const bool quick = now - m->last_down < GetDoubleClickTime() && abs(x - m->last_x) <= 4 && abs(y - m->last_y) <= 4;

			m->clicks = quick ? m->clicks + 1 : 1;
			m->dblclick = m->clicks == 2;

			m->last_down = now;
			m->last_x = x;
			m->last_y = y;

			if(p->m_js && p->m_js->mouse_event("mousedown", (float) h.x, (float) h.y, (float) h.cx, (float) h.cy, 0))
				p->m_doc->keep_focus_once();

			p->m_doc->on_lbutton_down(h.x, h.y, h.cx, h.cy, m->redraw(p));

			if(m->clicks == 2)
				p->m_doc->on_lbutton_dblclick(h.x, h.y, m->redraw(p));
			else if(m->clicks >= 3)
				p->m_doc->on_lbutton_tripleclick(h.x, h.y, m->redraw(p));

			m->caret_toggle = now;
			m->after_input(p);
		}

		void view::mouse_up(int x, int y, mouse_button button)
		{
			if(m->dt_inspect_click && button == mouse_button::left)
			{
				m->dt_inspect_click = false;
				return;
			}
			view_hit h = hit_at(m.get(), x, y);

			if(!h.p) return;

			page* p = h.p;

			if(button != mouse_button::left)
			{
				if(p->m_js)
				{
					p->m_js->mouse_event("mouseup", (float) h.x, (float) h.y, (float) h.cx, (float) h.cy, (int) button);
					if(button == mouse_button::right)
						p->m_js->mouse_event("contextmenu", (float) h.x, (float) h.y, (float) h.cx, (float) h.cy, 2);
				}

				m->after_input(p);
				return;
			}

			if(m->scrollbar)
			{
				m->scrollbar = false;

				page* sp = m->resolve(m->scroll_doc);
				if(!sp) sp = p;

				m->scroll_doc.reset();

				sp->m_doc->scrollbar_up(m->redraw(sp));

				m->after_input(sp);
				return;
			}

			p->m_click_x = (float) h.x;
			p->m_click_y = (float) h.y;

			if(p->m_js) p->m_js->mouse_event("mouseup", (float) h.x, (float) h.y, (float) h.cx, (float) h.cy, 0);

			p->m_doc->on_lbutton_up(h.x, h.y, h.cx, h.cy, m->redraw(p));

			if(m->dblclick && p->m_js) p->m_js->mouse_event("dblclick", (float) h.x, (float) h.y, (float) h.cx, (float) h.cy, 0);

			m->dblclick = false;

			m->after_input(p);
		}

		drop_effect view::drag(drag_type type, int x, int y, const drag_data& data)
		{
			static const char* const names[] = {"dragenter", "dragover", "dragleave", "drop"};

			bool drop = type == drag_type::drop;

			if(type == drag_type::enter || (drop && (!data.paths.empty() || !data.text.empty())))
			{
				m->drag_types.clear();
				if(!data.paths.empty()) m->drag_types.push_back("Files");
				if(!data.text.empty()) m->drag_types.push_back("text/plain");
			}

			page* old = m->resolve(m->drag_doc);

			auto leave = [&](page* p)
			{
				if(p && p->m_js) p->m_js->os_drag("dragleave", 0, 0, 0, 0, m->drag_types);
				if(p) m->after_input(p);
			};
			if(type == drag_type::leave)
			{
				leave(old);
				m->drag_doc.reset();
				m->drag_types.clear();
				return drop_effect::none;
			}

			view_hit h = hit_at(m.get(), x, y);

			if(!h.p)
			{
				leave(old);
				m->drag_doc.reset();
				return drop_effect::none;
			}

			page* p = h.p;
			const char* name = names[(int) type];

			if(old && old != p) leave(old);
			if(type == drag_type::over && old != p) name = "dragenter";

			int effect = 0;
			if(p->m_js)
			{
				static const std::vector<std::string> none;
				effect = p->m_js->os_drag(name, (float) h.x, (float) h.y, (float) h.cx, (float) h.cy, m->drag_types,
				                          drop ? data.paths : none, drop ? data.text : std::string());
			}

			if(drop)
			{
				m->drag_doc.reset();
				m->drag_types.clear();
			}
			else
				m->drag_doc = p->m_doc;

			m->after_input(p);

			return effect >= 1 && effect <= 3 ? (drop_effect) effect : drop_effect::none;
		}

		static bool wheel_page(view::impl* m, page* p, html::pixel_t x, html::pixel_t y, float delta_x, float delta_y)
		{
			html::pixel_t cx = x - html::pixel_t(p->m_scroll_x);
			html::pixel_t cy = y - html::pixel_t(p->m_scroll_y);

			if(p->m_js && p->m_js->wheel_event((float) x, (float) y, (float) cx, (float) cy, delta_x, delta_y))
			{
				m->after_input(p);
				return true;
			}

			auto scrolled = p->m_doc->on_scroll(html::pixel_t(delta_x), html::pixel_t(delta_y), x, y, cx, cy);

			if(!scrolled.empty())
			{
				for(const auto& sv : scrolled)
					m->damage_box(p, sv.scroll_box);

				m->after_input(p);
				return true;
			}

			if(is_one_of(p->m_doc->viewport_overflow_x(), html::overflow_hidden, html::overflow_clip)) delta_x = 0;
			if(is_one_of(p->m_doc->viewport_overflow_y(), html::overflow_hidden, html::overflow_clip)) delta_y = 0;

			if(delta_x == 0 && delta_y == 0) return false;

			float ox = p->m_scroll_x;
			float oy = p->m_scroll_y;
			p->scroll_to(ox + delta_x, oy + delta_y);

			if(p->m_scroll_x == ox && p->m_scroll_y == oy) return false;

			if(p->is_frame()) m->damage_frame(p);
			if(p->m_js) p->m_js->scroll_event();

			m->after_input(p);
			return true;
		}

		void view::mouse_wheel(int x, int y, float delta_y, float delta_x)
		{
			view_hit h = hit_at(m.get(), x, y);

			if(!h.p || wheel_page(m.get(), h.p, h.x, h.y, delta_x, delta_y)) return;

			page* top = m->shown();

			if(h.p != top)
			{
				wheel_page(m.get(), top, m->css(x) + html::pixel_t(top->m_scroll_x), m->css(y) + html::pixel_t(top->m_scroll_y), delta_x,
				           delta_y);
			}
		}

		void view::mouse_leave()
		{
			page* p = m->shown();
			if(!p || !p->m_doc) return;

			page* old = m->resolve(m->hover_doc);

			if(old && old != p)
			{
				old->m_doc->on_mouse_leave(m->redraw(old));
				if(old->m_js) old->m_js->mouse_leave();
			}

			m->hover_doc.reset();

			p->m_doc->on_mouse_leave(m->redraw(p));
			if(p->m_js) p->m_js->mouse_leave();

			m->after_input(p);
		}

		bool view::key_down(const key& k)
		{
			m->key_prevented = false;

			page* p = m->focus_page();
			if(!p || !p->m_doc) return false;

			bool modifier = k.vk == VK_SHIFT || k.vk == VK_CONTROL || k.vk == VK_MENU;
			bool handled = false;

			if(p->m_js && !modifier) handled = m->key_prevented = p->m_js->key_event("keydown", k.vk, key_name(k), k.ctrl, k.shift, k.alt);

			if(!handled)
			{
				html::control_key ck = control_key_of(k.vk, k.ctrl);

				if(ck != html::key_none && p->m_doc->on_key_down(ck, k.ctrl, k.shift, m->redraw(p)))
				{
					handled = m->key_prevented = true;
					m->damage_caret(p);
				}
			}

			bool editing = p->m_doc->editing() || p->m_doc->has_caret();

			m->caret_toggle = GetTickCount64();
			m->after_input(p);

			return handled || editing;
		}

		void view::key_up(const key& k)
		{
			page* p = m->focus_page();
			if(!p || !p->m_js) return;

			if(k.vk != VK_SHIFT && k.vk != VK_CONTROL && k.vk != VK_MENU)
				p->m_js->key_event("keyup", k.vk, key_name(k), k.ctrl, k.shift, k.alt);
		}

		void view::char_input(uint32_t ch)
		{
			if(ch < ' ' || ch == 0x7F) return;

			if(ch >= 0xD800 && ch <= 0xDBFF)
			{
				m->high_surrogate = ch;
				return;
			}

			char32_t cp = ch;

			if(ch >= 0xDC00 && ch <= 0xDFFF)
			{
				if(!m->high_surrogate) return;

				cp = 0x10000 + ((m->high_surrogate - 0xD800) << 10) + (ch - 0xDC00);
				m->high_surrogate = 0;
			}

			if(m->key_prevented) return;

			page* p = m->focus_page();
			if(!p || !p->m_doc) return;

			if(p->m_js && p->m_doc->editing() && p->m_js->text_input(utf8_of(cp)))
			{
				p->m_doc->set_caret_visible(true);
				m->damage_caret(p);
			}
			else if(p->m_doc->on_char(cp, m->redraw(p)))
			{
				p->m_doc->set_caret_visible(true);
				m->damage_caret(p);
			}

			m->caret_toggle = GetTickCount64();
			m->after_input(p);
		}

		void view::set_focus(bool focused)
		{
			const bool changed = m->focused != focused;
			m->focused = focused;

			if(m->guard) m->guard->view_active = focused;

			// the selection turns grey or blue
			if(page* top = m->shown(); changed && top && top->m_doc && top->m_doc->has_selection()) m->damage_all();
			if(page* top = m->shown(); changed && top && top->m_js) top->m_js->view_focus(focused);

			if(page* p = m->focus_page(); p && p->m_doc && p->m_doc->has_caret())
			{
				p->m_doc->set_caret_visible(focused);
				m->damage_caret(p);
			}
		}

		bool view::caret_rect(int& x, int& y, int& width, int& height)
		{
			page* p = m->focus_page();
			if(!p || !p->m_doc || !p->m_doc->has_caret()) return false;

			html::position b = p->m_doc->caret_box();

			if(b.empty() && b.height <= html::pixel_t(0)) return false;
			if(!p->box_in_top(b)) return false;

			page* top = m->shown();
			float s = m->opt.scale;

			x = (int) std::floor(((float) b.x - top->m_scroll_x) * s);
			y = (int) std::floor(((float) b.y - top->m_scroll_y) * s);
			width = std::max(1, (int) std::ceil((float) b.width * s));
			height = std::max(1, (int) std::ceil((float) b.height * s));

			return true;
		}

		void view::select_option(int index)
		{
			auto el = m->popup_select.lock();
			m->popup_select.reset();

			if(!el || index < 0) return;

			page* top = m->shown();
			page* p = top ? top->page_of(el.get()) : nullptr;
			if(!p || !p->m_doc) return;

			p->m_doc->select_option(el, index);
			m->damage_all();
			m->after_input(p);
		}

		bool view::hit_test(int x, int y)
		{
			view_hit h = hit_at(m.get(), x, y);

			page* top = m->shown();

			if(!h.p || !top->m_doc->root_render()) return false;

			if(h.p != top) return true;

			auto el = top->m_doc->root_render()->get_element_by_point(h.x, h.y, h.cx, h.cy, nullptr);
			if(!el) return false;

			auto root = top->m_doc->root();
			if(el == root || el->parent() == root) return el->get_background(true) != nullptr;

			return true;
		}

		bool view::drag_region(int x, int y)
		{
			view_hit h = hit_at(m.get(), x, y);

			page* top = m->shown();

			if(!h.p || h.p != top || !top->m_doc->root_render()) return false;

			auto el = top->m_doc->root_render()->get_element_by_point(h.x, h.y, h.cx, h.cy, nullptr);

			for(; el; el = el->parent())
			{
				auto tag = std::dynamic_pointer_cast<html::html_tag>(el);
				if(!tag) continue;

				const html::property_value& v = tag->cascaded_property(html::_app_region_);

				if(v.is<int>())
				{
					if(v.get<int>() == html::app_region_drag) return true;
					if(v.get<int>() == html::app_region_no_drag) return false;
				}

				// controls and links are no-drag by default
				const char* name = tag->get_tagName();
				if(name && (!strcmp(name, "button") || !strcmp(name, "input") || !strcmp(name, "select") || !strcmp(name, "textarea") ||
				            (!strcmp(name, "a") && tag->get_attr("href")) || tag->get_attr("contenteditable")))
				{
					return false;
				}
			}

			return false;
		}
	} // namespace embed
} // namespace yurba
