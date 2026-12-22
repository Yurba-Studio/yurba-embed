#pragma once

// A header of its own: both yurba-embed (the engine) and yurba-embed-client (over yurba-embed.dll) implement it.

#include <cstdint>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace yurba
{
	namespace embed
	{
		// binary data is {"$bytes": base64}, a Uint8Array in the page
		class json
		{
			public:
				enum class type
				{
					null,
					boolean,
					number,
					string,
					array,
					object,
				};

				json() = default;

				json(std::nullptr_t) {}

				json(bool v) : m_type(type::boolean), m_bool(v) {}

				json(int v) : m_type(type::number), m_num(v) {}

				json(unsigned v) : m_type(type::number), m_num(v) {}

				json(long v) : m_type(type::number), m_num((double) v) {}

				json(unsigned long v) : m_type(type::number), m_num((double) v) {}

				json(long long v) : m_type(type::number), m_num((double) v) {}

				json(unsigned long long v) : m_type(type::number), m_num((double) v) {}

				json(float v) : m_type(type::number), m_num(v) {}

				json(double v) : m_type(type::number), m_num(v) {}

				json(const char* v) : m_type(v ? type::string : type::null), m_str(v ? v : "") {}

				json(std::string v) : m_type(type::string), m_str(std::move(v)) {}

				json(std::vector<json> items) : m_type(type::array), m_items(std::move(items)) {}

				json(const std::vector<std::string>& items);

				static json array(std::vector<json> items = {}) { return json(std::move(items)); }

				static json object(std::initializer_list<std::pair<std::string, json>> members = {});
				static json bytes(const void* data, size_t size);

				static json bytes(const std::string& data) { return bytes(data.data(), data.size()); }

				// malformed text gives null and *ok = false
				static json parse(const std::string& text, bool* ok = nullptr);
				std::string dump() const;

				type kind() const { return m_type; }

				bool is_null() const { return m_type == type::null; }

				bool is_bool() const { return m_type == type::boolean; }

				bool is_number() const { return m_type == type::number; }

				bool is_string() const { return m_type == type::string; }

				bool is_array() const { return m_type == type::array; }

				bool is_object() const { return m_type == type::object; }

				bool is_bytes() const;

				// def if it's of another type
				bool boolean(bool def = false) const { return m_type == type::boolean ? m_bool : def; }

				double number(double def = 0) const { return m_type == type::number ? m_num : def; }

				int integer(int def = 0) const
				{
					return m_type == type::number && m_num >= -2147483648.0 && m_num <= 2147483647.0 ? (int) m_num : def;
				}

				long long int64(long long def = 0) const
				{
					return m_type == type::number && m_num >= -9223372036854775808.0 && m_num < 9223372036854775808.0 ? (long long) m_num
					                                                                                                  : def;
				}

				std::string str(const std::string& def = std::string()) const { return m_type == type::string ? m_str : def; }

				// decoded {"$bytes": ...}, or the text of a string
				std::string bytes() const;

				// missing ones read as null
				size_t size() const { return m_type == type::array ? m_items.size() : m_type == type::object ? m_keys.size() : 0; }

				const json& operator[](size_t i) const { return m_type == type::array && i < m_items.size() ? m_items[i] : none(); }

				const json& operator[](int i) const { return i < 0 ? none() : (*this)[(size_t) i]; }

				const json& operator[](const std::string& key) const;

				const json& operator[](const char* key) const { return (*this)[std::string(key)]; }

				// a null becomes an object, a missing member is added
				json& operator[](const std::string& key);

				json& operator[](const char* key) { return (*this)[std::string(key)]; }

				// reading items of a non-const value; j[0] would otherwise be ambiguous with a null key
				const json& operator[](size_t i) { return static_cast<const json&>(*this)[i]; }

				const json& operator[](int i) { return static_cast<const json&>(*this)[i]; }

				bool contains(const std::string& key) const;
				void erase(const std::string& key);
				void push_back(json v);

				const std::vector<json>& items() const { return m_items; }

				const std::vector<std::string>& keys() const { return m_keys; }

				// insertion order
				const json& value_at(size_t i) const { return i < m_items.size() ? m_items[i] : none(); }

				bool operator==(const json& o) const;

				bool operator!=(const json& o) const { return !(*this == o); }

				static const json& none();

			private:
				type m_type = type::null;
				bool m_bool = false;
				double m_num = 0;
				std::string m_str;
				std::vector<json> m_items;       // array items, or object values
				std::vector<std::string> m_keys; // object keys, parallel to m_items
		};

		class error : public std::runtime_error
		{
			public:
				using std::runtime_error::runtime_error;
		};
	} // namespace embed
} // namespace yurba
