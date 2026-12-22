#include <yurba/embed/bridge.h>
#include <yurba/html/codec.h>
#include <yurba/html/json.h>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace yurba
{
	namespace embed
	{
		namespace
		{
			struct parser
			{
					const char* p;
					const char* end;
					bool ok = true;

					void ws()
					{
						while(p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
							p++;
					}

					bool fail()
					{
						ok = false;
						return false;
					}

					unsigned hex4()
					{
						unsigned v = 0;
						for(int i = 0; i < 4; i++, p++)
						{
							if(p >= end)
							{
								ok = false;
								return 0xFFFD;
							}

							char c = *p;

							v <<= 4;

							if(c >= '0' && c <= '9')
								v |= c - '0';
							else if(c >= 'a' && c <= 'f')
								v |= c - 'a' + 10;
							else if(c >= 'A' && c <= 'F')
								v |= c - 'A' + 10;
							else
								ok = false;
						}

						return v;
					}

					bool str(std::string& out)
					{
						if(p >= end || *p != '"') return fail();

						p++;

						while(p < end && *p != '"')
						{
							if(*p != '\\')
							{
								if((unsigned char) *p < 0x20) return fail();

								out += *p++;
								continue;
							}

							if(++p >= end) return fail();

							char c = *p++;

							switch(c)
							{
							case '"':
								out += '"';
								break;
							case '\\':
								out += '\\';
								break;
							case '/':
								out += '/';
								break;
							case 'n':
								out += '\n';
								break;
							case 't':
								out += '\t';
								break;
							case 'r':
								out += '\r';
								break;
							case 'b':
								out += '\b';
								break;
							case 'f':
								out += '\f';
								break;
							case 'u':
							{
								unsigned cp = hex4();
								if(cp >= 0xD800 && cp <= 0xDBFF && p + 1 < end && p[0] == '\\' && p[1] == 'u')
								{
									const char* save = p;

									p += 2;
									unsigned lo = hex4();

									if(lo >= 0xDC00 && lo <= 0xDFFF)
										cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
									else
									{
										cp = 0xFFFD; // a lone high surrogate; the next escape is read on its own
										p = save;
									}
								}
								else if(cp >= 0xD800 && cp <= 0xDFFF)
								{
									cp = 0xFFFD;
								}

								html::codec::append_utf8(out, cp);
							}
							break;
							default:
								return fail();
							}
						}

						if(p >= end) return fail();

						p++;

						return ok;
					}

					bool val(json& v, int depth)
					{
						if(depth > 512) return fail();

						ws();

						if(p >= end) return fail();

						char c = *p;

						if(c == '{')
						{
							p++;

							v = json::object();
							ws();

							if(p < end && *p == '}')
							{
								p++;
								return true;
							}

							for(;;)
							{
								ws();

								std::string key;
								if(!str(key)) return false;

								ws();

								if(p >= end || *p != ':') return fail();

								p++;

								json item;
								if(!val(item, depth + 1)) return false;

								v[key] = std::move(item);

								ws();

								if(p < end && *p == ',')
								{
									p++;
									continue;
								}

								if(p < end && *p == '}')
								{
									p++;
									return true;
								}

								return fail();
							}
						}

						if(c == '[')
						{
							p++;

							v = json::array();
							ws();

							if(p < end && *p == ']')
							{
								p++;
								return true;
							}

							for(;;)
							{
								json item;
								if(!val(item, depth + 1)) return false;

								v.push_back(std::move(item));

								ws();

								if(p < end && *p == ',')
								{
									p++;
									continue;
								}

								if(p < end && *p == ']')
								{
									p++;
									return true;
								}

								return fail();
							}
						}

						if(c == '"')
						{
							std::string s;
							if(!str(s)) return false;

							v = json(std::move(s));
							return true;
						}

						auto word = [&](const char* w)
						{
							size_t n = strlen(w);

							if((size_t) (end - p) >= n && !memcmp(p, w, n))
							{
								p += n;
								return true;
							}

							return false;
						};

						if(word("true"))
						{
							v = json(true);
							return true;
						}

						if(word("false"))
						{
							v = json(false);
							return true;
						}

						if(word("null"))
						{
							v = json();
							return true;
						}

						if(c == '-' || (c >= '0' && c <= '9'))
						{
							const char* start = p;

							if(*p == '-') p++;

							while(p < end && ((*p >= '0' && *p <= '9') || *p == '.' || *p == 'e' || *p == 'E' || *p == '+' || *p == '-'))
								p++;

							// from_chars: '.' whatever setlocale() the game made
							double d = 0;
							auto res = std::from_chars(start, p, d);

							if(res.ptr != p || (res.ec != std::errc() && res.ec != std::errc::result_out_of_range)) return fail();

							v = json(d);
							return true;
						}

						return fail();
					}
			};

			void dump_string(std::string& out, const std::string& s)
			{
				out += '"';
				for(unsigned char c : s)
				{
					switch(c)
					{
					case '"':
						out += "\\\"";
						break;
					case '\\':
						out += "\\\\";
						break;
					case '\n':
						out += "\\n";
						break;
					case '\r':
						out += "\\r";
						break;
					case '\t':
						out += "\\t";
						break;
					case '\b':
						out += "\\b";
						break;
					case '\f':
						out += "\\f";
						break;
					default:
						if(c < 0x20)
						{
							char buf[8];
							snprintf(buf, sizeof(buf), "\\u%04x", c);
							out += buf;
						}
						else
						{
							out += (char) c;
						}
					}
				}

				out += '"';
			}

			void dump_value(std::string& out, const json& v)
			{
				switch(v.kind())
				{
				case json::type::null:
					out += "null";
					break;
				case json::type::boolean:
					out += v.boolean() ? "true" : "false";
					break;
				case json::type::number:
				{
					// shortest digits that read back the same, as JavaScript writes numbers
					html::json::detail::put_number(out, v.number());
				}
				break;
				case json::type::string:
					dump_string(out, v.str());
					break;
				case json::type::array:
					out += '[';
					for(size_t i = 0; i < v.size(); i++)
					{
						if(i) out += ',';
						dump_value(out, v[i]);
					}
					out += ']';
					break;
				case json::type::object:
					out += '{';
					for(size_t i = 0; i < v.size(); i++)
					{
						if(i) out += ',';
						dump_string(out, v.keys()[i]);
						out += ':';
						dump_value(out, v.value_at(i));
					}
					out += '}';
					break;
				}
			}
		} // namespace

		json::json(const std::vector<std::string>& items) : m_type(type::array)
		{
			m_items.reserve(items.size());

			for(const auto& s : items)
				m_items.emplace_back(s);
		}

		json json::object(std::initializer_list<std::pair<std::string, json>> members)
		{
			json v;
			v.m_type = type::object;

			for(const auto& m : members)
				v[m.first] = m.second;

			return v;
		}

		json json::bytes(const void* data, size_t size)
		{
			json v = object();

			v["$bytes"] = html::codec::base64_encode(std::string_view((const char*) data, size));

			return v;
		}

		bool json::is_bytes() const
		{
			return m_type == type::object && m_keys.size() == 1 && m_keys[0] == "$bytes" && m_items[0].is_string();
		}

		std::string json::bytes() const
		{
			if(is_bytes()) return html::codec::base64_decode(m_items[0].m_str, true);
			return m_type == type::string ? m_str : std::string();
		}

		json json::parse(const std::string& text, bool* ok)
		{
			parser ps{text.data(), text.data() + text.size()};
			json v;
			bool good = ps.val(v, 0);

			if(good)
			{
				ps.ws();
				good = ps.p == ps.end;
			}

			if(ok) *ok = good;

			return good ? v : json();
		}

		std::string json::dump() const
		{
			std::string out;
			dump_value(out, *this);

			return out;
		}

		const json& json::none()
		{
			static const json n;
			return n;
		}

		const json& json::operator[](const std::string& key) const
		{
			if(m_type != type::object) return none();

			for(size_t i = 0; i < m_keys.size(); i++)
			{
				if(m_keys[i] == key) return m_items[i];
			}

			return none();
		}

		json& json::operator[](const std::string& key)
		{
			if(m_type != type::object)
			{
				*this = json();
				m_type = type::object;
			}

			for(size_t i = 0; i < m_keys.size(); i++)
			{
				if(m_keys[i] == key) return m_items[i];
			}

			m_keys.push_back(key);
			m_items.emplace_back();

			return m_items.back();
		}

		bool json::contains(const std::string& key) const
		{
			if(m_type != type::object) return false;

			for(const auto& k : m_keys)
			{
				if(k == key) return true;
			}

			return false;
		}

		void json::erase(const std::string& key)
		{
			if(m_type != type::object) return;

			for(size_t i = 0; i < m_keys.size(); i++)
			{
				if(m_keys[i] == key)
				{
					m_keys.erase(m_keys.begin() + i);
					m_items.erase(m_items.begin() + i);
					return;
				}
			}
		}

		void json::push_back(json v)
		{
			if(m_type != type::array)
			{
				*this = json();
				m_type = type::array;
			}

			m_items.push_back(std::move(v));
		}

		bool json::operator==(const json& o) const
		{
			if(m_type != o.m_type) return false;

			switch(m_type)
			{
			case type::null:
				return true;
			case type::boolean:
				return m_bool == o.m_bool;
			case type::number:
				return m_num == o.m_num;
			case type::string:
				return m_str == o.m_str;
			case type::array:
				return m_items == o.m_items;
			case type::object:
				if(m_keys.size() != o.m_keys.size()) return false;

				for(size_t i = 0; i < m_keys.size(); i++)
				{
					if(o[m_keys[i]] != m_items[i] || !o.contains(m_keys[i])) return false;
				}
				return true;
			}

			return false;
		}
	} // namespace embed
} // namespace yurba
