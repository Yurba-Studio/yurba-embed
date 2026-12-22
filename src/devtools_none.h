#pragma once

// Stands in for YurbaHTML-DevTools in a build without it (YURBA_EMBED_DEVTOOLS=OFF): nothing creates these, so a
// view's backend is always null.

#include <yurba/html/net/net.h>
#include <yurba/html.h>
#include <memory>
#include <string>

namespace yurba::html::devtools
{
	struct console_entry
	{
			uint64_t seq;
			int level;
			std::string text;
			double time;
	};

	inline uint64_t next_console_seq()
	{
		return 0;
	}

	inline double now_ms()
	{
		return 0;
	}

	class host
	{
		public:
			virtual ~host() = default;
	};

	class session
	{
		public:
			void close() {}

			bool closed() const { return true; }

			void to_target(const std::string&) {}
	};

	class backend
	{
		public:
			void detach() {}

			bool owned_by(const session*) const { return false; }

			void on_navigation_start(const std::wstring&) {}

			void on_page_ready() {}

			void on_timer() {}

			void console(int, const std::string&, const std::string&) {}

			void agent_event(const std::string&) {}

			std::shared_ptr<net::monitor> net() const { return nullptr; }

			int node_id(const html::element::ptr&) { return 0; }

			html::element::ptr node(int) { return nullptr; }

			bool inspecting() const { return false; }

			void inspect_hover(html::pixel_t, html::pixel_t, html::pixel_t, html::pixel_t) {}

			void inspect_pick(html::pixel_t, html::pixel_t, html::pixel_t, html::pixel_t) {}

			bool has_overlay() const { return false; }

			void draw_overlay(yurba::display::draw::context&, double, int, int, float, float) {}
	};
} // namespace yurba::html::devtools
