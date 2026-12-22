#include "embed_view.h"
#include "origin.h"

namespace yurba
{
	namespace embed
	{
		void view::set_bridge(std::shared_ptr<embed::bridge> b)
		{
			m->bridge_ref = std::move(b);
		}

		std::shared_ptr<embed::bridge> view::get_bridge() const
		{
			return m->bridge_ref;
		}

		struct reply::state
		{
				std::shared_ptr<view::impl::reply_box> box;
				uint64_t id = 0;
				std::atomic<bool> done{false};

				void settle(bool ok, std::string payload)
				{
					if(done.exchange(true)) return;

					std::shared_ptr<client_guard> wake;
					{
						std::lock_guard<std::mutex> guard(box->lock);

						if(!box->m) return;

						box->items.emplace_back(id, ok, std::move(payload));
						wake = box->m->guard;
					}

					if(wake) wake->wake();
				}

				~state()
				{
					if(!done) settle(false, "The native function ended without an answer");
				}
		};

		void reply::resolve() const
		{
			if(m) m->settle(true, std::string());
		}

		void reply::resolve(json value) const
		{
			if(m) m->settle(true, value.dump());
		}

		void reply::reject(const std::string& message) const
		{
			if(m) m->settle(false, message);
		}

		bool reply::settled() const
		{
			return !m || m->done;
		}

		reply call::defer()
		{
			m_deferred = true;
			return m_make();
		}

		std::string bridge::origin_of(const std::string& url)
		{
			return detail::origin_of(url);
		}

		void bridge::trust(const std::string& origin)
		{
			std::string o = origin_of(origin);

			if(!o.empty()) m_origins.push_back(o);
		}

		bool bridge::trusted(const std::string& page_url) const
		{
			if(m_origins.empty()) return true;

			std::string o = origin_of(page_url);

			for(const auto& t : m_origins)
			{
				if(t == o) return true;
			}

			return false;
		}

		void bridge::unexpose(const std::string& name)
		{
			if(name.size() > 2 && name.compare(name.size() - 2, 2, ".*") == 0)
			{
				std::string prefix = name.substr(0, name.size() - 1);

				for(auto it = m_handlers.begin(); it != m_handlers.end();)
				{
					if(it->first.compare(0, prefix.size(), prefix) == 0)
						it = m_handlers.erase(it);
					else
						++it;
				}
				return;
			}

			m_handlers.erase(name);
		}

		void bridge::handle(view& v, const std::string& page_url, uint64_t id, const std::string& request)
		{
			if(!trusted(page_url))
			{
				v.reject(id, "yurba.native: " + origin_of(page_url) + " may not call the application's functions");
				return;
			}

			json req = json::parse(request);
			std::string name = req["name"].str();
			json args = req["args"];
			if(!args.is_array()) args = json::array();

			auto it = m_handlers.find(name);

			if(it == m_handlers.end())
			{
				v.reject(id, "yurba.native." + name + " is not a function");
				return;
			}

			std::shared_ptr<reply::state> st;
			std::shared_ptr<view::impl::reply_box> box = v.m->replies;

			call c(v, page_url,
			       [&st, box, id]
			       {
					   if(!st)
					   {
						   st = std::make_shared<reply::state>();
						   st->box = box;
						   st->id = id;
					   }
					   return reply(st);
				   });

			handler h = it->second; // a handler may unexpose itself
			try
			{
				json result = h(args, c);

				if(!c.deferred()) v.respond(id, c.has_result() ? result.dump() : std::string());
			}
			catch(const std::exception& e)
			{
				if(c.deferred())
					reply(st).reject(e.what());
				else
					v.reject(id, e.what());
			}
			catch(...)
			{
				if(c.deferred())
					reply(st).reject("native error");
				else
					v.reject(id, "native error");
			}
		}
	} // namespace embed
} // namespace yurba
