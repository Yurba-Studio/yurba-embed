#include "embed_view.h"

namespace yurba
{
	namespace embed
	{
		static void track_live_regions(view::impl* m, const std::vector<a11y_node>& t)
		{
			std::function<void(int, std::string&)> text = [&](int i, std::string& s)
			{
				const a11y_node& n = t[i];

				if(n.children.empty())
				{
					const std::string& part = !n.name.empty() ? n.name : n.value;

					if(part.empty()) return;

					if(!s.empty()) s += ' ';
					s += part;
					return;
				}

				for(int c : n.children)
					text(c, s);
			};

			std::unordered_map<int, std::string> now;
			std::unordered_map<int, size_t> where;

			for(size_t i = 0; i < t.size(); i++)
			{
				if(!t[i].live) continue;

				std::string s;
				text((int) i, s);

				now[t[i].id] = s;
				where[t[i].id] = i;
			}

			if(m->a11y_live_seen)
			{
				for(const auto& [id, s] : now)
				{
					const a11y_node& n = t[where[id]];
					auto it = m->a11y_live.find(id);

					std::string said;

					if(it == m->a11y_live.end())
					{
						if(n.role == a11y_role::alert) said = s;
					}
					else if(it->second != s && !s.empty())
					{
						const std::string& old = it->second;
						// appended text: only the addition
						if(!old.empty() && s.size() > old.size() && s.compare(0, old.size(), old) == 0)
						{
							said = s.substr(old.size());
							said.erase(0, said.find_first_not_of(' '));
						}
						else
						{
							said = s;
						}
					}

					if(!said.empty() && m->a11y_said.size() < 64) m->a11y_said.push_back({id, said, n.live == 2});
				}
			}

			m->a11y_live = std::move(now);
			m->a11y_live_seen = true;
		}

		void view::accessibility_tree(std::vector<a11y_node>& out)
		{
			page* p = m->shown();

			if(!p || !p->m_doc)
			{
				out.assign(1, a11y_node());
				out[0].role = a11y_role::document;
				out[0].role_name = "document";
				out[0].width = m->opt.width;
				out[0].height = m->opt.height;
				return;
			}

			a11y::view_geometry g;
			g.scale = m->opt.scale;
			g.scroll_x = p->m_scroll_x;
			g.scroll_y = p->m_scroll_y;
			g.width = m->opt.width;
			g.height = m->opt.height;

			page* top = p;

			a11y::frame_lookup frames = [top](const html::element::ptr& el, a11y::frame_doc& fd)
			{
				page* parent = top->page_of(el.get());
				page* f = parent ? parent->frame_of(el.get()) : nullptr;
				if(!f || !f->m_doc) return false;

				fd.doc = f->m_doc.get();
				fd.scroll_x = f->m_scroll_x;
				fd.scroll_y = f->m_scroll_y;
				fd.title = f->m_title;

				return true;
			};

			a11y::build(*p->m_doc, g, m->a11y_ids, out, frames);
			if(out[0].name.empty()) out[0].name = p->m_title;

			m->a11y_tree_ids.clear();
			for(const auto& n : out)
				m->a11y_tree_ids.insert(n.id);

			track_live_regions(m.get(), out);
		}

		uint64_t view::accessibility_version() const
		{
			return m->a11y_version;
		}

		void view::accessibility_announcements(std::vector<a11y_announcement>& out)
		{
			out = std::move(m->a11y_said);
			m->a11y_said.clear();
		}

		int view::accessibility_focus()
		{
			page* p = m->focus_page();
			if(!p || !p->m_doc || !p->m_doc->focused()) return 0;

			return m->a11y_ids.id_of(p->m_doc->focused());
		}

		namespace
		{
			// collapse: whitespace runs become one space
			void append_text(std::wstring& t, view::impl::a11y_piece& pc, const std::string& s, bool collapse, bool bullets)
			{
				pc.start = (int) t.size();

				size_t i = 0;
				while(i < s.size())
				{
					size_t at = i;
					unsigned char b = (unsigned char) s[i];
					uint32_t cp = b;

					int extra = b >= 0xF0 ? 3 : b >= 0xE0 ? 2 : b >= 0xC0 ? 1 : 0;
					if(extra) cp = b & (0x3F >> extra);

					i++;
					for(int k = 0; k < extra && i < s.size(); k++, i++)
						cp = (cp << 6) | ((unsigned char) s[i] & 0x3F);

					if(bullets) cp = 0x2022;

					if(collapse && (cp == ' ' || cp == '\n' || cp == '\r' || cp == '\t' || cp == '\f'))
					{
						if(t.empty() || t.back() == L' ' || t.back() == L'\n') continue;
						cp = ' ';
					}

					if(cp >= 0x10000)
					{
						cp -= 0x10000;

						t += (wchar_t) (0xD800 + (cp >> 10));
						pc.bytes.push_back((uint32_t) at);

						t += (wchar_t) (0xDC00 + (cp & 0x3FF));
						pc.bytes.push_back((uint32_t) at);
					}
					else
					{
						t += (wchar_t) cp;
						pc.bytes.push_back((uint32_t) at);
					}
				}

				pc.bytes.push_back((uint32_t) s.size());
				pc.len = (int) t.size() - pc.start;
			}

			int unit_of(const view::impl::a11y_piece& pc, size_t byte)
			{
				int k = 0;
				while(k < pc.len && pc.bytes[k] < byte)
					k++;

				return pc.start + k;
			}
		} // namespace

		view::impl::a11y_text_state* view::impl::text_of_node(int id)
		{
			a11y_text_state& c = a11y_text_cache;
			page* top = shown();
			if(!top || !top->m_doc) return nullptr;

			if(c.id == id && c.version == a11y_version && c.el) return &c;

			html::element::ptr el = a11y_ids.element(id);
			if(!el) return nullptr;

			page* p = top->page_of(el.get());
			if(!p || !p->m_doc) return nullptr;

			c = a11y_text_state();
			c.version = a11y_version;
			c.id = id;
			c.el = el;
			c.p = p;

			std::wstring& t = c.t.text;

			auto* ctl = dynamic_cast<html::el_control*>(el.get());

			if(ctl && ctl->is_text_field())
			{
				c.field = ctl;
				c.t.editable = !ctl->read_only() && !ctl->disabled();

				a11y_piece pc;
				append_text(t, pc, ctl->value(), false, ctl->is_password());
				size_t s = 0;
				size_t e = 0;

				ctl->selection(s, e);
				c.t.sel_start = unit_of(pc, s);
				c.t.sel_end = unit_of(pc, e);
				c.pieces.push_back(std::move(pc));

				return &c;
			}

			std::vector<html::page_text_run> runs;
			p->m_doc->page_text(runs, el == p->m_doc->root() ? nullptr : el);

			auto trim = [&]()
			{
				while(!t.empty() && t.back() == L' ')
					t.pop_back();

				if(!c.pieces.empty())
				{
					a11y_piece& last = c.pieces.back();
					last.len = std::max(0, std::min(last.len, (int) t.size() - last.start));
				}
			};

			html::position prev; // the box of the last run that gave text
			bool has_prev = false;

			for(auto& run : runs)
			{
				if(has_prev)
				{
					bool same_line = prev.y < run.box.bottom() && run.box.y < prev.bottom();
					if(!same_line)
					{
						trim();
						if(!t.empty() && t.back() != L'\n') t += L'\n';
					}
					else if(run.box.x > prev.right() + 1 && !t.empty() && t.back() != L' ' && t.back() != L'\n' && !run.text.empty() &&
					        !isspace((unsigned char) run.text[0]))
					{
						t += L' ';
					}
				}

				a11y_piece pc;
				pc.run = run;

				append_text(t, pc, run.text, true, false);

				if(pc.len <= 0) continue;

				prev = run.box;
				has_prev = true;
				c.pieces.push_back(std::move(pc));
			}

			trim();

			const html::text_range& sel = p->m_doc->selection();

			if(!sel.empty())
			{
				auto at = [&](const html::element::ptr& e, size_t off)
				{
					for(const auto& pc : c.pieces)
					{
						if(pc.run.el == e && off >= pc.run.base && off <= pc.run.base + pc.run.text.size())
							return unit_of(pc, off - pc.run.base);
					}
					return -1;
				};
				int a = at(sel.start_el, sel.start);
				int b = at(sel.end_el, sel.end);

				if(a >= 0 && b >= 0)
				{
					c.t.sel_start = std::min(a, b);
					c.t.sel_end = std::max(a, b);
				}
			}

			return &c;
		}

		namespace
		{
			// at a separator or past the end: the end of the piece before
			bool piece_at(const view::impl::a11y_text_state& c, int off, size_t& piece, int& unit)
			{
				if(c.pieces.empty()) return false;

				for(size_t i = 0; i < c.pieces.size(); i++)
				{
					const auto& pc = c.pieces[i];
					if(off < pc.start)
					{
						if(i == 0)
						{
							piece = 0;
							unit = 0;
						}
						else
						{
							piece = i - 1;
							unit = c.pieces[i - 1].len;
						}
						return true;
					}

					if(off < pc.start + pc.len)
					{
						piece = i;
						unit = off - pc.start;
						return true;
					}
				}

				piece = c.pieces.size() - 1;
				unit = c.pieces.back().len;
				return true;
			}

			bool descends_from(html::element::ptr e, const html::element* ancestor)
			{
				for(; e; e = e->parent())
				{
					if(e.get() == ancestor) return true;
				}

				return false;
			}
		} // namespace

		bool view::accessibility_text(int id, a11y_text& out)
		{
			auto* c = m->text_of_node(id);
			if(!c) return false;

			out = c->t;
			return true;
		}

		void view::accessibility_text_rects(int id, int start, int end, std::vector<rect>& out)
		{
			out.clear();
			auto* c = m->text_of_node(id);
			page* top = m->shown();

			if(!c || !top) return;

			int len = (int) c->t.text.size();
			start = std::max(0, std::min(start, len));
			end = std::max(start, std::min(end, len));

			float s = m->opt.scale;

			auto add = [&](html::position b)
			{
				if(!c->p->box_in_top(b)) return;

				rect r;
				r.x = (int) std::floor(((float) b.x - top->m_scroll_x) * s);
				r.y = (int) std::floor(((float) b.y - top->m_scroll_y) * s);
				r.width = std::max(1, (int) std::ceil((float) b.width * s));
				r.height = std::max(1, (int) std::ceil((float) b.height * s));

				if(!out.empty())
				{
					rect& l = out.back();
					bool same_line = l.y < r.y + r.height && r.y < l.y + l.height;

					if(same_line && r.x <= l.x + l.width + (int) (4 * s) && r.x + r.width >= l.x)
					{
						int x0 = std::min(l.x, r.x);
						int y0 = std::min(l.y, r.y);
						int x1 = std::max(l.x + l.width, r.x + r.width);
						int y1 = std::max(l.y + l.height, r.y + r.height);
						l = rect{x0, y0, x1 - x0, y1 - y0};

						return;
					}
				}

				out.push_back(r);
			};

			if(c->field)
			{
				const impl::a11y_piece& pc = c->pieces[0];
				html::position a;
				html::position b;
				html::position pad;

				if(!c->field->offset_box(pc.bytes[start - pc.start], a)) return;

				if(start == end || !c->field->offset_box(pc.bytes[end - pc.start], b))
				{
					add(a);
					return;
				}

				if(a.y == b.y)
				{
					add(html::position(a.x, a.y, std::max(b.x - a.x, html::pixel_t(1)), a.height));
					return;
				}

				if(!c->field->padding_box(pad)) pad = html::position(a.x, a.y, b.right() - a.x, b.bottom() - a.y);

				add(html::position(a.x, a.y, std::max(pad.right() - a.x, html::pixel_t(1)), a.height));
				if(b.y > a.bottom()) add(html::position(pad.x, a.bottom(), pad.width, b.y - a.bottom()));
				add(html::position(pad.x, b.y, std::max(b.x - pad.x, html::pixel_t(1)), b.height));
				return;
			}

			if(start == end)
			{
				size_t i;
				int k;
				if(!piece_at(*c, start, i, k)) return;

				const impl::a11y_piece& pc = c->pieces[i];
				html::position b = c->p->m_doc->page_text_box(pc.run, 0, pc.bytes[k]);

				add(html::position(b.right(), b.y, 1, b.height));
				return;
			}

			for(const auto& pc : c->pieces)
			{
				int a = std::max(start, pc.start) - pc.start;
				int b = std::min(end, pc.start + pc.len) - pc.start;

				if(a >= b) continue;
				add(c->p->m_doc->page_text_box(pc.run, pc.bytes[a], pc.bytes[b]));
			}
		}

		int view::accessibility_text_offset_at(int id, int x, int y)
		{
			auto* c = m->text_of_node(id);
			page* top = m->shown();

			if(!c || !top || c->pieces.empty()) return -1;

			view_hit h = hit_at(m.get(), x, y);
			html::pixel_t px;
			html::pixel_t py;

			if(h.p == c->p)
			{
				px = h.x;
				py = h.y;
			}
			else if(c->p == top)
			{
				px = m->css(x) + html::pixel_t(top->m_scroll_x);
				py = m->css(y) + html::pixel_t(top->m_scroll_y);
			}
			else
			{
				return -1;
			}

			int best = -1;
			float best_dy = 0;
			float best_dx = 0;

			auto consider = [&](int off, const html::position& caret)
			{
				// clang-format off: it takes `py<...>` for a template
				float dy = (float) py < (float) caret.y        ? (float) caret.y - (float) py
				           : (float) py > (float) caret.bottom() ? (float) py - (float) caret.bottom()
				                                                 : 0;
				// clang-format on
				float dx = std::abs((float) px - (float) caret.x);

				if(best < 0 || dy < best_dy || (dy == best_dy && dx < best_dx))
				{
					best = off;
					best_dy = dy;
					best_dx = dx;
				}
			};

			for(const auto& pc : c->pieces)
			{
				if(c->field)
				{
					for(int k = 0; k <= pc.len && k < 4000; k++)
					{
						html::position b;
						if(c->field->offset_box(pc.bytes[k], b)) consider(pc.start + k, b);
					}

					continue;
				}

				bool on_line = (float) py >= (float) pc.run.box.y && (float) py < (float) pc.run.box.bottom();
				for(int k = 0; k <= pc.len; k++)
				{
					if(!on_line && k != 0 && k != pc.len) continue;

					html::position b = c->p->m_doc->page_text_box(pc.run, 0, pc.bytes[k]);
					consider(pc.start + k, html::position(b.right(), b.y, 0, b.height));
				}
			}

			return best;
		}

		int view::accessibility_text_node(int id, int offset)
		{
			auto* c = m->text_of_node(id);
			if(!c) return 0;

			if(c->field) return id;

			size_t i;
			int k;
			if(!piece_at(*c, offset, i, k)) return id;

			if(m->a11y_tree_ids.empty())
			{
				std::vector<a11y_node> tree;
				accessibility_tree(tree);
				c = m->text_of_node(id);

				if(!c || i >= c->pieces.size()) return id;
			}

			for(html::element::ptr e = c->pieces[i].run.el; e; e = e->parent())
			{
				if(e == c->el) break;

				int nid = m->a11y_ids.id_of(e);
				if(m->a11y_tree_ids.contains(nid)) return nid;
			}

			return id;
		}

		bool view::accessibility_text_range(int id, int child, int& start, int& end)
		{
			auto* c = m->text_of_node(id);
			if(!c) return false;

			if(c->field || child == id)
			{
				start = 0;
				end = (int) c->t.text.size();
				return child == id;
			}

			html::element::ptr ce = m->a11y_ids.element(child);
			if(!ce) return false;

			start = end = -1;

			for(const auto& pc : c->pieces)
			{
				if(!descends_from(pc.run.el, ce.get())) continue;

				if(start < 0) start = pc.start;
				end = pc.start + pc.len;
			}

			return start >= 0;
		}

		bool view::accessibility_text_select(int id, int start, int end)
		{
			auto* c = m->text_of_node(id);
			if(!c || c->pieces.empty()) return false;

			int len = (int) c->t.text.size();
			start = std::max(0, std::min(start, len));
			end = std::max(start, std::min(end, len));

			page* p = c->p;

			if(c->field)
			{
				const impl::a11y_piece& pc = c->pieces[0];

				if(p->m_doc->focused() != c->el && p->m_doc->can_focus(c->el))
				{
					p->m_doc->set_focus(c->el, true, m->redraw(p));
					m->focus_doc = p->m_doc;
				}

				c->field->set_selection(pc.bytes[start], pc.bytes[end]);

				m->damage_all();
				m->after_input(p);

				return true;
			}

			size_t ia;
			size_t ib;
			int ka;
			int kb;
			if(!piece_at(*c, start, ia, ka) || !piece_at(*c, end, ib, kb)) return false;

			const impl::a11y_piece& a = c->pieces[ia];
			const impl::a11y_piece& b = c->pieces[ib];

			html::text_range r;
			r.start_el = a.run.el;
			r.start = a.run.base + a.bytes[ka];
			r.end_el = b.run.el;
			r.end = b.run.base + b.bytes[kb];

			if(start == end)
				p->m_doc->clear_selection(m->redraw(p));
			else
				p->m_doc->set_selection(r, m->redraw(p));

			m->after_input(p);
			return true;
		}

		int view::accessibility_hit(int x, int y)
		{
			std::vector<a11y_node> tree;
			accessibility_tree(tree);

			// children follow their parents; later siblings paint on top
			int found = tree.empty() ? 0 : tree[0].id;

			std::function<void(int)> walk = [&](int i)
			{
				for(int c : tree[i].children)
				{
					const a11y_node& n = tree[c];
					if(x >= n.x && y >= n.y && x < n.x + n.width && y < n.y + n.height)
					{
						found = n.id;
						walk(c);
					}
				}
			};

			if(!tree.empty()) walk(0);

			return found;
		}

		bool view::accessibility_action(int id, a11y_action action, const std::string& value)
		{
			page* top = m->shown();
			if(!top || !top->m_doc) return false;

			html::element::ptr el = m->a11y_ids.element(id);
			if(!el) return false;

			page* p = top->page_of(el.get());
			if(!p || !p->m_doc) return false;

			auto* ctl = dynamic_cast<html::el_control*>(el.get());

			m->a11y_version++;

			auto reveal = [&](page* pg, const html::position& b)
			{
				float view_w = pg->css_width();
				float view_h = pg->css_height();
				float bx = (float) b.x;
				float by = (float) b.y;
				float bw = (float) b.width;
				float bh = (float) b.height;

				if(bx < pg->m_scroll_x || by < pg->m_scroll_y || bx + bw > pg->m_scroll_x + view_w || by + bh > pg->m_scroll_y + view_h)
				{
					pg->scroll_to(std::max(0.0f, bx - view_w / 4), std::max(0.0f, by - view_h / 3));

					if(pg->is_frame()) m->damage_frame(pg);
					m->damage_all();
				}
			};
			// r: view device px
			auto visible_box = [&](RECT& r)
			{
				html::position b;
				if(!a11y::box_of(el, b)) return false;

				reveal(p, b);

				if(!p->box_in_top(b)) return false;

				if(p != top) reveal(top, b);

				float s = m->opt.scale;
				float bx = (float) b.x;
				float by = (float) b.y;
				float bw = (float) b.width;
				float bh = (float) b.height;

				r = {(LONG) ((bx - top->m_scroll_x) * s), (LONG) ((by - top->m_scroll_y) * s), (LONG) ((bx + bw - top->m_scroll_x) * s),
				     (LONG) ((by + bh - top->m_scroll_y) * s)};

				return true;
			};
			auto click = [&]()
			{
				RECT r;
				if(!visible_box(r)) return false;

				int cx = (r.left + r.right) / 2;
				int cy = (r.top + r.bottom) / 2;

				mouse_move(cx, cy);
				mouse_down(cx, cy, mouse_button::left);
				mouse_up(cx, cy, mouse_button::left);

				return true;
			};

			switch(action)
			{
			case a11y_action::focus:
				if(!p->m_doc->can_focus(el)) return false;

				p->m_doc->set_focus(el, true, m->redraw(p));
				m->focus_doc = p->m_doc;

				m->after_input(p);
				return true;
			case a11y_action::scroll_into_view:
			{
				RECT r;
				return visible_box(r);
			}
			case a11y_action::set_value:
				if(!ctl || !ctl->is_text_field() || ctl->disabled() || ctl->read_only()) return false;

				p->m_doc->set_focus(el, true, m->redraw(p));
				m->focus_doc = p->m_doc;

				ctl->set_value(value, true);

				m->after_input(p);
				return true;
			case a11y_action::select:
			{
				std::string tag = el->get_tagName() ? el->get_tagName() : "";

				if(tag == "option")
				{
					for(auto s = el->parent(); s; s = s->parent())
					{
						if(auto* sel = dynamic_cast<html::el_control*>(s.get()))
						{
							const char* v = el->get_attr("value");

							std::string ov;

							if(v)
								ov = v;
							else
								el->get_text(ov);

							sel->set_value(ov, true);

							m->after_input(p);
							return true;
						}
					}
				}
				return click();
			}
			case a11y_action::invoke:
			case a11y_action::toggle:
			case a11y_action::expand:
			case a11y_action::collapse:
				return click();
			}

			return false;
		}
	} // namespace embed
} // namespace yurba
