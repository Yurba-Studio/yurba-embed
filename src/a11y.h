#pragma once

#include <yurba/embed/embed.h>
#include <yurba/html.h>
#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

namespace yurba
{
	namespace embed
	{
		namespace a11y
		{
			// ids stay with their elements while they live
			class id_map
			{
				public:
					int id_of(const html::element::ptr& el);
					html::element::ptr element(int id) const;
					void prune();

				private:
					std::unordered_map<const html::element*, int> m_ids;
					std::unordered_map<int, std::weak_ptr<html::element>> m_els;
					int m_next = 1;
			};

			struct view_geometry
			{
					float scale = 1;    // device px per CSS px
					float scroll_x = 0; // CSS px
					float scroll_y = 0;
					int width = 0; // the view, device px
					int height = 0;
					float origin_x = 0; // where the document's viewport is in the view, CSS px (a frame's)
					float origin_y = 0;
			};

			struct frame_doc
			{
					html::document* doc = nullptr;
					float scroll_x = 0; // CSS px
					float scroll_y = 0;
					std::string title;
			};

			using frame_lookup = std::function<bool(const html::element::ptr& iframe, frame_doc& out)>;

			// a frame's nodes go under a document node in place of its iframe
			void build(html::document& doc, const view_geometry& g, id_map& ids, std::vector<a11y_node>& out,
			           const frame_lookup& frames = frame_lookup());

			// document CSS px, after the transforms of the element and its ancestors
			bool box_of(const html::element::ptr& el, html::position& out);
		} // namespace a11y
	} // namespace embed
} // namespace yurba
