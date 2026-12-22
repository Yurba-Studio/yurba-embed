#pragma once

// Handlers run on the view's thread inside update(); call::defer() answers later from any thread. Add and remove
// functions on the views' thread.

#include <yurba/embed/json.h>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace yurba
{
	namespace embed
	{
		class view;

		// once, from any thread; a reply dropped unanswered rejects the call
		class reply
		{
			public:
				reply() = default;
				void resolve() const; // undefined
				void resolve(json value) const;
				void reject(const std::string& message) const;
				bool settled() const;

				struct state;

				explicit reply(std::shared_ptr<state> s) : m(std::move(s)) {}

			private:
				std::shared_ptr<state> m;
		};

		class call
		{
			public:
				view& source;
				const std::string& page_url;
				// call inside the handler; its return value is ignored then
				reply defer();

				bool deferred() const { return m_deferred; }

				// the page gets undefined
				void no_result() { m_no_result = true; }

				bool has_result() const { return !m_no_result; }

				call(view& v, const std::string& url, std::function<reply()> make) : source(v), page_url(url), m_make(std::move(make)) {}

			private:
				std::function<reply()> m_make;
				bool m_deferred = false;
				bool m_no_result = false;
		};

		using handler = std::function<json(const json& args, call& c)>;

		class bridge
		{
			public:
				template<class F>
				void expose(const std::string& name, F&& fn)
				{
					set(name, wrap(std::forward<F>(fn)));
				}

				void set(const std::string& name, handler h) { m_handlers[name] = std::move(h); }

				// "fs.*" removes a whole module
				void unexpose(const std::string& name);

				bool has(const std::string& name) const { return m_handlers.contains(name); }

				// with no origins trusted, every page may call
				void trust(const std::string& origin);
				bool trusted(const std::string& page_url) const;

				void handle(view& v, const std::string& page_url, uint64_t id, const std::string& request);

				// "https://Host:443/a?b" -> "https://host"
				static std::string origin_of(const std::string& url);

				template<class F>
				static handler wrap(F&& fn)
				{
					using fn_t = std::decay_t<F>;
					if constexpr(std::is_invocable_v<fn_t&, const json&, call&>)
					{
						return [f = std::forward<F>(fn)](const json& a, call& c) mutable -> json
						{
							if constexpr(std::is_void_v<std::invoke_result_t<fn_t&, const json&, call&>>)
							{
								f(a, c);
								c.no_result();
								return json();
							}
							else
							{
								return json(f(a, c));
							}
						};
					}
					else if constexpr(std::is_invocable_v<fn_t&, const json&>)
					{
						return [f = std::forward<F>(fn)](const json& a, call& c) mutable -> json
						{
							if constexpr(std::is_void_v<std::invoke_result_t<fn_t&, const json&>>)
							{
								f(a);
								c.no_result();
								return json();
							}
							else
							{
								return json(f(a));
							}
						};
					}
					else
					{
						static_assert(std::is_invocable_v<fn_t&>, "a handler takes (const json&), (const json&, call&) or nothing");
						return [f = std::forward<F>(fn)](const json&, call& c) mutable -> json
						{
							if constexpr(std::is_void_v<std::invoke_result_t<fn_t&>>)
							{
								f();
								c.no_result();
								return json();
							}
							else
							{
								return json(f());
							}
						};
					}
				}

			private:
				std::map<std::string, handler> m_handlers;
				std::vector<std::string> m_origins;
		};
	} // namespace embed
} // namespace yurba
