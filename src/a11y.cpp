#include "a11y.h"
#include <yurba/html/el_control.h>
#include <yurba/html/render_item.h>
#include <yurba/html/css_transform.h>
#include <yurba/html/document.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <functional>
#include <unordered_set>

namespace yurba
{
	namespace embed
	{
		namespace a11y
		{
			using namespace yurba::html;

			int id_map::id_of(const element::ptr& el)
			{
				if(!el) return 0;

				auto it = m_ids.find(el.get());

				if(it != m_ids.end())
				{
					auto e = m_els.find(it->second);
					// an element freed and another made at the same address isn't the same node
					if(e != m_els.end() && e->second.lock() == el) return it->second;
				}

				int id = m_next++;

				m_ids[el.get()] = id;
				m_els[id] = el;

				return id;
			}

			element::ptr id_map::element(int id) const
			{
				auto it = m_els.find(id);

				return it == m_els.end() ? nullptr : it->second.lock();
			}

			void id_map::prune()
			{
				for(auto it = m_els.begin(); it != m_els.end();)
				{
					if(it->second.expired())
					{
						for(auto i = m_ids.begin(); i != m_ids.end(); ++i)
						{
							if(i->second == it->first)
							{
								m_ids.erase(i);
								break;
							}
						}

						it = m_els.erase(it);
					}
					else
					{
						++it;
					}
				}
			}

			namespace
			{
				std::string lower(std::string s)
				{
					for(char& c : s)
						c = (char) tolower((unsigned char) c);

					return s;
				}

				std::string attr(const element::ptr& el, const char* name)
				{
					const char* v = el ? el->get_attr(name) : nullptr;

					return v ? v : "";
				}

				bool has_attr(const element::ptr& el, const char* name)
				{
					return el && el->get_attr(name) != nullptr;
				}

				std::string tag_of(const element::ptr& el)
				{
					const char* t = el ? el->get_tagName() : nullptr;

					return t ? lower(t) : std::string();
				}

				std::string squeeze(const std::string& s)
				{
					std::string out;
					bool space = false;
					for(unsigned char c : s)
					{
						if(c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f')
						{
							space = !out.empty();
							continue;
						}

						if(space) out += ' ';
						space = false;
						out += (char) c;
					}

					return out;
				}

				std::vector<std::string> tokens(const std::string& s)
				{
					std::vector<std::string> out;
					std::string cur;
					for(char c : s)
					{
						if(isspace((unsigned char) c))
						{
							if(!cur.empty()) out.push_back(cur);
							cur.clear();
						}
						else
						{
							cur += c;
						}
					}

					if(!cur.empty()) out.push_back(cur);

					return out;
				}

				el_control* control_of(const element::ptr& el)
				{
					return dynamic_cast<el_control*>(el.get());
				}

				bool removed(const element::ptr& el)
				{
					if(el->is_text() || el->is_comment()) return false;
					if(attr(el, "aria-hidden") == "true") return true;
					if(el->css().get_display() == display_none) return true;

					std::string t = tag_of(el);

					return t == "script" || t == "style" || t == "template" || t == "head" || t == "noscript" || t == "meta" ||
					       t == "link" || t == "title";
				}

				// children of a visibility: hidden element may be visible
				bool invisible(const element::ptr& el)
				{
					return !el->is_text() && el->css().get_visibility() != visibility_visible;
				}

				std::string document_title(const element::ptr& root)
				{
					std::string name;

					std::function<void(const element::ptr&)> walk = [&](const element::ptr& e)
					{
						for(const auto& c : e->children())
						{
							if(!name.empty()) return;

							if(tag_of(c) == "title")
							{
								std::string t;
								for(const auto& x : c->children())
								{
									std::string s;
									x->get_text(s);
									t += s;
								}

								name = squeeze(t);
							}
							else if(!c->is_text())
							{
								walk(c);
							}
						}
					};

					if(root) walk(root);

					return name;
				}

				struct role_name
				{
						const char* name;
						a11y_role role;
				};

				const role_name k_roles[] = {
					{"button", a11y_role::button},
					{"link", a11y_role::link},
					{"checkbox", a11y_role::checkbox},
					{"radio", a11y_role::radio},
					{"switch", a11y_role::switch_},
					{"textbox", a11y_role::textbox},
					{"searchbox", a11y_role::searchbox},
					{"spinbutton", a11y_role::spinbutton},
					{"combobox", a11y_role::combobox},
					{"listbox", a11y_role::listbox},
					{"option", a11y_role::option},
					{"slider", a11y_role::slider},
					{"progressbar", a11y_role::progressbar},
					{"meter", a11y_role::progressbar},
					{"heading", a11y_role::heading},
					{"paragraph", a11y_role::paragraph},
					{"img", a11y_role::image},
					{"image", a11y_role::image},
					{"list", a11y_role::list},
					{"listitem", a11y_role::listitem},
					{"table", a11y_role::table},
					{"grid", a11y_role::table},
					{"row", a11y_role::row},
					{"cell", a11y_role::cell},
					{"gridcell", a11y_role::cell},
					{"columnheader", a11y_role::columnheader},
					{"rowheader", a11y_role::rowheader},
					{"navigation", a11y_role::navigation},
					{"main", a11y_role::main},
					{"banner", a11y_role::banner},
					{"contentinfo", a11y_role::contentinfo},
					{"complementary", a11y_role::complementary},
					{"form", a11y_role::form},
					{"search", a11y_role::search},
					{"article", a11y_role::article},
					{"region", a11y_role::region},
					{"group", a11y_role::group},
					{"radiogroup", a11y_role::group},
					{"toolbar", a11y_role::group},
					{"dialog", a11y_role::dialog},
					{"alertdialog", a11y_role::dialog},
					{"alert", a11y_role::alert},
					{"status", a11y_role::status},
					{"log", a11y_role::status},
					{"tooltip", a11y_role::tooltip},
					{"tablist", a11y_role::tablist},
					{"tab", a11y_role::tab},
					{"tabpanel", a11y_role::tabpanel},
					{"menubar", a11y_role::menubar},
					{"menu", a11y_role::menu},
					{"menuitem", a11y_role::menuitem},
					{"menuitemcheckbox", a11y_role::menuitem},
					{"menuitemradio", a11y_role::menuitem},
					{"tree", a11y_role::tree},
					{"treeitem", a11y_role::treeitem},
					{"separator", a11y_role::separator},
					{"scrollbar", a11y_role::scrollbar},
					{"figure", a11y_role::figure},
					{"document", a11y_role::document},
					{"application", a11y_role::group},
				};

				const char* name_of_role(a11y_role r)
				{
					for(const auto& x : k_roles)
						if(x.role == r) return x.name;

					switch(r)
					{
					case a11y_role::text:
						return "text";
					case a11y_role::generic:
						return "generic";
					default:
						return "";
					}
				}

				// accname 4.3.2, step F
				bool named_by_content(a11y_role r)
				{
					switch(r)
					{
					case a11y_role::button:
					case a11y_role::link:
					case a11y_role::checkbox:
					case a11y_role::radio:
					case a11y_role::switch_:
					case a11y_role::heading:
					case a11y_role::option:
					case a11y_role::menuitem:
					case a11y_role::tab:
					case a11y_role::cell:
					case a11y_role::columnheader:
					case a11y_role::rowheader:
					case a11y_role::tooltip:
					case a11y_role::treeitem:
						return true;
					default:
						return false;
					}
				}

				bool inside_landmark(const element::ptr& el)
				{
					for(auto p = el->parent(); p; p = p->parent())
					{
						std::string t = tag_of(p);
						if(t == "article" || t == "aside" || t == "main" || t == "nav" || t == "section") return true;
					}

					return false;
				}

				a11y_role role_of(const element::ptr& el, const std::string& tag, std::string& role_text, int& level)
				{
					level = 0;

					for(const std::string& r : tokens(lower(attr(el, "role"))))
					{
						if(r == "none" || r == "presentation")
						{
							role_text = r;
							return a11y_role::generic;
						}

						for(const auto& x : k_roles)
						{
							if(r == x.name)
							{
								role_text = r;
								if(x.role == a11y_role::heading) level = std::max(1, atoi(attr(el, "aria-level").c_str()));
								return x.role;
							}
						}
					}

					a11y_role role = a11y_role::generic;

					if(tag == "a" || tag == "area")
						role = has_attr(el, "href") ? a11y_role::link : a11y_role::generic;
					else if(tag == "button" || tag == "summary")
						role = a11y_role::button;
					else if(tag == "input")
					{
						std::string t = lower(attr(el, "type"));

						if(t == "button" || t == "submit" || t == "reset" || t == "image" || t == "file")
							role = a11y_role::button;
						else if(t == "checkbox")
							role = has_attr(el, "switch") ? a11y_role::switch_ : a11y_role::checkbox;
						else if(t == "radio")
							role = a11y_role::radio;
						else if(t == "range")
							role = a11y_role::slider;
						else if(t == "number")
							role = a11y_role::spinbutton;
						else if(t == "search")
							role = a11y_role::searchbox;
						else if(t == "hidden")
							role = a11y_role::generic;
						else
							role = a11y_role::textbox;
					}
					else if(tag == "textarea")
						role = a11y_role::textbox;
					else if(tag == "select")
						role = has_attr(el, "multiple") || atoi(attr(el, "size").c_str()) > 1 ? a11y_role::listbox : a11y_role::combobox;
					else if(tag == "option")
						role = a11y_role::option;
					else if(tag == "optgroup" || tag == "fieldset" || tag == "details")
						role = a11y_role::group;
					else if(tag.size() == 2 && tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6')
					{
						role = a11y_role::heading;
						level = tag[1] - '0';
					}
					else if(tag == "img")
						role = has_attr(el, "alt") && attr(el, "alt").empty() ? a11y_role::generic : a11y_role::image;
					else if(tag == "ul" || tag == "ol" || tag == "menu")
						role = a11y_role::list;
					else if(tag == "li")
						role = a11y_role::listitem;
					else if(tag == "table")
						role = a11y_role::table;
					else if(tag == "tr")
						role = a11y_role::row;
					else if(tag == "td")
						role = a11y_role::cell;
					else if(tag == "th")
						role = lower(attr(el, "scope")) == "row" ? a11y_role::rowheader : a11y_role::columnheader;
					else if(tag == "nav")
						role = a11y_role::navigation;
					else if(tag == "main")
						role = a11y_role::main;
					else if(tag == "header")
						role = inside_landmark(el) ? a11y_role::generic : a11y_role::banner;
					else if(tag == "footer")
						role = inside_landmark(el) ? a11y_role::generic : a11y_role::contentinfo;
					else if(tag == "aside")
						role = a11y_role::complementary;
					else if(tag == "form")
						role = a11y_role::form;
					else if(tag == "search")
						role = a11y_role::search;
					else if(tag == "article")
						role = a11y_role::article;
					else if(tag == "section")
						role = has_attr(el, "aria-label") || has_attr(el, "aria-labelledby") ? a11y_role::region : a11y_role::generic;
					else if(tag == "dialog")
						role = a11y_role::dialog;
					else if(tag == "progress" || tag == "meter")
						role = a11y_role::progressbar;
					else if(tag == "p")
						role = a11y_role::paragraph;
					else if(tag == "hr")
						role = a11y_role::separator;
					else if(tag == "figure")
						role = a11y_role::figure;
					else if(tag == "output")
						role = a11y_role::status;

					if(level == 0 && has_attr(el, "aria-level") && role == a11y_role::heading) level = atoi(attr(el, "aria-level").c_str());

					role_text = role == a11y_role::generic ? "" : name_of_role(role);
					return role;
				}

				struct builder
				{
						document& doc;
						view_geometry g;
						id_map& ids;
						std::vector<a11y_node>& out;
						std::unordered_map<std::string, element::ptr> by_id;     // id attribute -> element
						std::unordered_map<std::string, element::ptr> label_for; // <label for> -> the label
						std::unordered_set<const element*> labels_used;          // labels that name a control
						frame_lookup frames;

						void index(const element::ptr& el)
						{
							if(el->is_text() || el->is_comment()) return;

							std::string id = attr(el, "id");
							if(!id.empty() && !by_id.contains(id)) by_id[id] = el;

							if(tag_of(el) == "label")
							{
								std::string f = attr(el, "for");

								if(!f.empty() && !label_for.contains(f)) label_for[f] = el;
							}

							for(const auto& c : el->children())
								index(c);
						}

						void text_of(const element::ptr& el, std::string& s, int depth = 0)
						{
							if(depth > 64) return;

							for(const auto& c : el->children())
							{
								if(c->is_comment()) continue;

								if(c->is_text())
								{
									std::string t;
									c->get_text(t);
									s += t;
									continue;
								}
								if(removed(c) || invisible(c)) continue;

								std::string t = tag_of(c);
								std::string label = attr(c, "aria-label");

								if(!label.empty())
								{
									s += " " + label + " ";
									continue;
								}

								if(t == "img")
								{
									s += " " + attr(c, "alt") + " ";
									continue;
								}

								if(el_control* ctl = control_of(c))
								{
									if(ctl->is_text_field() && !ctl->is_password()) s += " " + ctl->value() + " ";
									continue;
								}

								bool block = c->css().get_display() != display_inline;
								if(block) s += ' ';
								text_of(c, s, depth + 1);
								if(block) s += ' ';
							}
						}

						std::string text_of(const element::ptr& el)
						{
							std::string s;
							text_of(el, s);

							return squeeze(s);
						}

						std::string texts_of_ids(const std::string& list)
						{
							std::string s;

							for(const std::string& id : tokens(list))
							{
								auto it = by_id.find(id);
								if(it == by_id.end()) continue;

								std::string t = attr(it->second, "aria-label");
								if(t.empty()) t = text_of(it->second);

								if(!t.empty()) s += (s.empty() ? "" : " ") + t;
							}

							return s;
						}

						std::string name_of(const element::ptr& el, const std::string& tag, a11y_role role, bool& title_used)
						{
							title_used = false;

							std::string s = squeeze(texts_of_ids(attr(el, "aria-labelledby")));
							if(!s.empty()) return s;

							s = squeeze(attr(el, "aria-label"));
							if(!s.empty()) return s;

							if(control_of(el))
							{
								std::string type = lower(attr(el, "type"));

								if(tag == "input" && (type == "button" || type == "submit" || type == "reset"))
								{
									s = attr(el, "value");

									if(s.empty() && !has_attr(el, "value"))
										s = type == "submit" ? "Submit" : type == "reset" ? "Reset" : "";

									return squeeze(s);
								}

								if(tag == "input" && type == "image") return squeeze(attr(el, "alt"));

								auto it = label_for.find(attr(el, "id"));
								if(it != label_for.end())
								{
									labels_used.insert(it->second.get());
									s = text_of(it->second);
								}

								if(s.empty())
								{
									for(auto p = el->parent(); p; p = p->parent())
									{
										if(tag_of(p) == "label")
										{
											labels_used.insert(p.get());
											std::string t;

											for(const auto& c : p->children())
											{
												if(c == el) continue;

												if(c->is_text())
												{
													std::string x;
													c->get_text(x);
													t += x;
												}
												else if(!removed(c) && !control_of(c))
												{
													t += " " + text_of(c) + " ";
												}
											}

											s = squeeze(t);
											break;
										}
									}
								}

								if(!s.empty()) return s;
							}

							if(tag == "img" || tag == "area")
								s = squeeze(attr(el, "alt"));
							else if(tag == "fieldset" || tag == "table" || tag == "figure")
							{
								const char* inner = tag == "fieldset" ? "legend" : tag == "table" ? "caption" : "figcaption";

								for(const auto& c : el->children())
								{
									if(tag_of(c) == inner)
									{
										s = text_of(c);
										break;
									}
								}
							}

							if(!s.empty()) return s;

							if(named_by_content(role)) s = text_of(el);

							if(!s.empty()) return s;

							s = squeeze(attr(el, "title"));

							if(!s.empty())
							{
								title_used = true;
								return s;
							}

							if(role == a11y_role::textbox || role == a11y_role::searchbox || role == a11y_role::combobox)
								s = squeeze(attr(el, "placeholder"));

							return s;
						}

						void place(a11y_node& n, const element::ptr& el)
						{
							position b;
							if(!box_of(el, b)) return;

							float s = g.scale;

							n.x = (int) std::floor(((float) b.x - g.scroll_x + g.origin_x) * s);
							n.y = (int) std::floor(((float) b.y - g.scroll_y + g.origin_y) * s);

							n.width = (int) std::ceil((float) b.width * s);
							n.height = (int) std::ceil((float) b.height * s);

							if(n.x + n.width <= 0 || n.y + n.height <= 0 || n.x >= g.width || n.y >= g.height) n.states |= a11y_offscreen;
						}

						void states_of(a11y_node& n, const element::ptr& el, const std::string& tag)
						{
							el_control* ctl = control_of(el);

							if(doc.can_focus(el)) n.states |= a11y_focusable;
							if(doc.focused() == el) n.states |= a11y_focused;

							if((ctl && ctl->disabled()) || (tag == "button" && has_attr(el, "disabled")) ||
							   attr(el, "aria-disabled") == "true")
								n.states |= a11y_disabled;

							if(ctl && ctl->is_checkable() && ctl->checked()) n.states |= a11y_checked;

							std::string checked = attr(el, "aria-checked");
							if(checked == "true")
								n.states |= a11y_checked;
							else if(checked == "mixed")
								n.states |= a11y_mixed;

							std::string pressed = attr(el, "aria-pressed");
							if(pressed == "true") n.states |= a11y_checked;

							std::string expanded = attr(el, "aria-expanded");
							if(expanded == "true")
								n.states |= a11y_expanded;
							else if(expanded == "false")
								n.states |= a11y_collapsed;

							if(tag == "details") n.states |= has_attr(el, "open") ? a11y_expanded : a11y_collapsed;

							if(tag == "summary" && el->parent() && tag_of(el->parent()) == "details")
								n.states |= has_attr(el->parent(), "open") ? a11y_expanded : a11y_collapsed;

							if(n.role == a11y_role::combobox && !(n.states & a11y_expanded)) n.states |= a11y_collapsed;

							if(attr(el, "aria-selected") == "true" ||
							   (tag == "option" && el->as_html_tag() && el->as_html_tag()->checked()))
								n.states |= a11y_selected;

							if((ctl && ctl->read_only()) || attr(el, "aria-readonly") == "true") n.states |= a11y_readonly;
							if(has_attr(el, "required") || attr(el, "aria-required") == "true") n.states |= a11y_required;
							if(ctl && ctl->is_password()) n.states |= a11y_password;

							if(tag == "textarea" || attr(el, "aria-multiline") == "true") n.states |= a11y_multiline;
							if(attr(el, "aria-invalid") == "true") n.states |= a11y_invalid;
						}

						void value_of(a11y_node& n, const element::ptr& el, const std::string& tag)
						{
							el_control* ctl = control_of(el);

							std::string valuetext = attr(el, "aria-valuetext");
							if(has_attr(el, "aria-valuenow")) n.range_value = atof(attr(el, "aria-valuenow").c_str());
							if(has_attr(el, "aria-valuemin")) n.range_min = atof(attr(el, "aria-valuemin").c_str());
							if(has_attr(el, "aria-valuemax")) n.range_max = atof(attr(el, "aria-valuemax").c_str());

							switch(n.role)
							{
							case a11y_role::textbox:
							case a11y_role::searchbox:
								if(ctl)
								{
									if(ctl->is_password())
									{
										size_t chars = 0;
										for(unsigned char c : ctl->value())
											if((c & 0xC0) != 0x80) chars++;

										for(size_t i = 0; i < chars; i++)
											n.value += "\xE2\x80\xA2";
									}
									else
									{
										n.value = ctl->value();
									}
								}
								else
								{
									n.value = text_of(el);
								}
								break;
							case a11y_role::combobox:
							case a11y_role::listbox:
								if(tag == "select")
								{
									std::string v = ctl ? ctl->value() : std::string();

									std::function<void(const element::ptr&)> find = [&](const element::ptr& p)
									{
										for(const auto& c : p->children())
										{
											std::string t = tag_of(c);

											if(t == "optgroup")
												find(c);
											else if(t == "option" && n.value.empty())
											{
												std::string ov = has_attr(c, "value") ? attr(c, "value") : text_of(c);
												const auto option = c->as_html_tag();
												if((option && option->checked()) || ov == v) n.value = text_of(c);
											}
										}
									};

									find(el);
								}
								break;
							case a11y_role::slider:
							case a11y_role::spinbutton:
							case a11y_role::progressbar:
								if(tag == "input" || tag == "progress" || tag == "meter")
								{
									n.range_min = has_attr(el, "min") ? atof(attr(el, "min").c_str()) : 0;
									n.range_max = has_attr(el, "max") ? atof(attr(el, "max").c_str()) : (tag == "progress" ? 1 : 100);

									std::string v = ctl ? ctl->value() : attr(el, "value");

									n.range_value = v.empty() ? n.range_min : atof(v.c_str());
								}

								if(valuetext.empty())
								{
									char buf[32];

									snprintf(buf, sizeof(buf), "%g", n.range_value);
									n.value = buf;
								}
								else
								{
									n.value = valuetext;
								}
								break;
							default:
								if(!valuetext.empty()) n.value = valuetext;
								break;
							}
						}

						void add_text(const element::ptr& el, int parent)
						{
							std::string t;
							el->get_text(t);
							t = squeeze(t);

							if(t.empty()) return;

							a11y_node n;
							n.id = ids.id_of(el);
							n.parent = parent;
							n.role = a11y_role::text;
							n.role_name = "text";
							n.name = t;

							place(n, el);

							out.push_back(std::move(n));
							out[parent].children.push_back((int) out.size() - 1);
						}

						// in_name: el's name already reads its text
						void walk_children(const element::ptr& el, int parent, bool in_name, int depth)
						{
							if(depth > 200) return;

							for(const auto& c : el->children())
								walk(c, parent, in_name, depth + 1);
						}

						void walk(const element::ptr& el, int parent, bool in_name, int depth)
						{
							if(el->is_comment()) return;

							if(el->is_text())
							{
								if(!in_name) add_text(el, parent);
								return;
							}

							if(removed(el)) return;

							std::string tag = tag_of(el);

							// pseudo-elements and the engine's control parts aren't in the DOM
							if(tag.empty() || tag[0] == ':' || (tag.size() > 2 && tag[0] == '_' && tag[1] == '_')) return;

							if(invisible(el))
							{
								walk_children(el, parent, in_name, depth);
								return;
							}

							if(tag == "iframe")
							{
								add_frame(el, parent, depth);
								return;
							}

							std::string role_text;
							int level = 0;
							a11y_role role = role_of(el, tag, role_text, level);

							bool focusable = doc.can_focus(el);
							bool named = has_attr(el, "aria-label") || has_attr(el, "aria-labelledby");

							std::string live_attr = lower(attr(el, "aria-live"));
							bool live = live_attr == "polite" || live_attr == "assertive";

							if(role == a11y_role::generic && !focusable && !named && !live)
							{
								bool label_of_control = tag == "label" && labels_used.count(el.get());

								walk_children(el, parent, in_name || label_of_control, depth);
								return;
							}

							a11y_node n;
							n.id = ids.id_of(el);
							n.parent = parent;
							n.role = role == a11y_role::generic ? a11y_role::group : role;
							n.role_name = role_text.empty() ? std::string(name_of_role(n.role)) : role_text;

							n.tag = tag;
							n.html_id = attr(el, "id");
							n.level = level;

							bool title_used = false;
							n.name = name_of(el, tag, n.role, title_used);

							std::string described = squeeze(texts_of_ids(attr(el, "aria-describedby")));
							n.description = !described.empty() ? described : (title_used ? std::string() : squeeze(attr(el, "title")));

							states_of(n, el, tag);
							value_of(n, el, tag);

							if(live_attr == "assertive")
								n.live = 2;
							else if(live_attr == "polite")
								n.live = 1;
							else if(live_attr.empty())
								n.live = n.role == a11y_role::alert ? 2 : n.role == a11y_role::status ? 1 : 0;

							place(n, el);
							out.push_back(std::move(n));

							int index = (int) out.size() - 1;
							out[parent].children.push_back(index);

							// a node named by its content keeps its element children but not its text
							if(control_of(el) && tag != "select") return;

							if(tag == "select")
							{
								walk_children(el, index, false, depth);
								return;
							}

							walk_children(el, index, in_name || named_by_content(out[index].role), depth);
						}

						void fill(const element::ptr& root, int parent, int depth)
						{
							index(root);

							// a first pass finds the labels that name controls
							{
								std::vector<a11y_node> scratch;
								scratch.push_back(a11y_node());

								builder pre{doc, g, ids, scratch};
								pre.by_id = by_id;
								pre.label_for = label_for;

								pre.walk_children(root, 0, false, depth);
								labels_used = std::move(pre.labels_used);
							}

							walk_children(root, parent, false, depth);
						}

						void add_frame(const element::ptr& el, int parent, int depth)
						{
							frame_doc fd;
							if(!frames || !frames(el, fd) || !fd.doc || !fd.doc->root()) return;

							a11y_node n;
							n.id = ids.id_of(el);
							n.parent = parent;
							n.role = a11y_role::document;
							n.role_name = "document";
							n.tag = "iframe";

							n.html_id = attr(el, "id");
							n.name = squeeze(attr(el, "title"));
							if(n.name.empty()) n.name = document_title(fd.doc->root());
							if(n.name.empty()) n.name = squeeze(fd.title);

							place(n, el);

							out.push_back(std::move(n));
							int index = (int) out.size() - 1;
							out[parent].children.push_back(index);

							auto ri = el->get_render_item();
							if(!ri) return;

							position cb = ri->get_placement();

							view_geometry fg = g;
							fg.origin_x = (float) cb.x - g.scroll_x + g.origin_x;
							fg.origin_y = (float) cb.y - g.scroll_y + g.origin_y;
							fg.scroll_x = fd.scroll_x;
							fg.scroll_y = fd.scroll_y;

							builder fb{*fd.doc, fg, ids, out};
							fb.frames = frames;

							fb.fill(fd.doc->root(), index, depth + 1);
						}
				};

				bool transform_of(const element::ptr& e, transform_matrix& m)
				{
					const auto& t = e->css().get_transform();

					if(t.empty() || e->is_text() || e->css().get_display() == display_inline) return false;

					auto ri = e->get_render_item();
					if(!ri) return false;

					position box = ri->border_box_placement();

					double ox = (double) (float) (box.x + e->css().get_transform_origin_x().calc_percent(box.width));
					double oy = (double) (float) (box.y + e->css().get_transform_origin_y().calc_percent(box.height));

					m = transform_matrix::translate(ox, oy) * transform_to_matrix(t, box.width, box.height) *
					    transform_matrix::translate(-ox, -oy);

					return true;
				}
			} // namespace

			bool box_of(const element::ptr& el, position& out)
			{
				if(!el) return false;

				bool any = false;
				float l = 0;
				float t = 0;
				float r = 0;
				float b = 0;

				auto add = [&](const position& p)
				{
					if(p.width <= 0_px && p.height <= 0_px) return;

					float pl = (float) p.x;
					float pt = (float) p.y;
					float pr = (float) p.right();
					float pb = (float) p.bottom();

					if(!any)
					{
						l = pl;
						t = pt;
						r = pr;
						b = pb;
						any = true;
						return;
					}

					l = std::min(l, pl);
					t = std::min(t, pt);
					r = std::max(r, pr);
					b = std::max(b, pb);
				};

				el->run_on_renderers(
					[&](const std::shared_ptr<render_item>& ri)
					{
						bool lines = ri->for_inline_boxes(
							[&](const position& box, bool, bool)
							{
								position p = ri->placement_of(box);
								p.width = box.width;
								p.height = box.height;

								add(p);
								return true;
							});

						if(!lines) add(ri->border_box_placement());

						return true;
					});

				if(!any) return false;

				double xs[4] = {l, r, r, l};
				double ys[4] = {t, t, b, b};

				for(element::ptr e = el; e; e = e->parent())
				{
					transform_matrix m;
					if(!transform_of(e, m)) continue;

					for(int i = 0; i < 4; i++)
					{
						double x = m.a * xs[i] + m.c * ys[i] + m.e;
						double y = m.b * xs[i] + m.d * ys[i] + m.f;

						xs[i] = x;
						ys[i] = y;
					}
				}

				double x0 = *std::min_element(xs, xs + 4);
				double x1 = *std::max_element(xs, xs + 4);
				double y0 = *std::min_element(ys, ys + 4);
				double y1 = *std::max_element(ys, ys + 4);

				out = position(pixel_t((float) x0), pixel_t((float) y0), pixel_t((float) (x1 - x0)), pixel_t((float) (y1 - y0)));

				return true;
			}

			void build(document& doc, const view_geometry& g, id_map& ids, std::vector<a11y_node>& out, const frame_lookup& frames)
			{
				out.clear();

				element::ptr root = doc.root();

				a11y_node d;
				d.role = a11y_role::document;
				d.role_name = "document";
				d.width = g.width;
				d.height = g.height;

				if(!root)
				{
					out.push_back(std::move(d));
					return;
				}

				d.id = ids.id_of(root);
				d.name = document_title(root);

				out.push_back(std::move(d));

				builder b{doc, g, ids, out};
				b.frames = frames;
				b.fill(root, 0, 0);

				ids.prune();
			}
		} // namespace a11y
	} // namespace embed
} // namespace yurba
