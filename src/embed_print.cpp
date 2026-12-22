#include "embed_view.h"

namespace yurba
{
	namespace embed
	{
		namespace
		{
			html::render::print::job print_job_of(const print_options& o)
			{
				html::render::print::job j;
				if(o.paper_w > 0 && o.paper_h > 0)
				{
					j.paper_w = o.paper_w;
					j.paper_h = o.paper_h;
				}

				j.margin[0] = std::max(0.0f, o.margin_left);
				j.margin[1] = std::max(0.0f, o.margin_top);
				j.margin[2] = std::max(0.0f, o.margin_right);
				j.margin[3] = std::max(0.0f, o.margin_bottom);

				j.zoom = o.zoom > 0.1f ? std::min(o.zoom, 2.0f) : 1.0f;
				j.backgrounds = o.backgrounds;
				j.headers = o.headers;
				j.color = o.color;

				j.pages = o.pages;

				return j;
			}

			// the page is laid out for paper while this lives
			struct print_scope
			{
					page* p;

					print_scope(page* p, float css_w, float css_h) : p(p)
					{
						p->m_printing = true;
						p->m_print_w = css_w;
						p->m_print_h = css_h;

						if(p->m_js) p->m_js->print_event(true);
					}

					~print_scope()
					{
						if(p->m_js) p->m_js->print_event(false);

						p->m_printing = false;
						html::render::print::end(p->m_doc.get());
						p->m_doc->render(html::pixel_t(p->css_width()));
						p->scroll_to(p->m_scroll_x, p->m_scroll_y);
					}
			};
		} // namespace

		bool view::impl::print_to(HDC printer, const print_options& o, const std::wstring& to_file)
		{
			page* p = shown();
			if(!p || !p->m_doc || !printer)
			{
				if(printer) DeleteDC(printer);
				return false;
			}

			html::render::print::job j = print_job_of(o);

			html::render::print::labels text;
			text.title = widen(o.title.empty() ? (p->m_title.empty() ? p->m_url : p->m_title) : o.title);
			text.url = widen(p->m_url);

			float css_w = std::max(10.0f, j.content_w()) / 25.4f * 96 / j.zoom;
			float css_h = std::max(10.0f, j.content_h()) / 25.4f * 96 / j.zoom;

			print_scope scope(p, css_w, css_h);

			int printed = html::render::print::to_printer(printer, p->m_doc.get(), j, text, to_file);

			damage_all();
			return printed > 0;
		}

		bool view::print(const print_options& o)
		{
			std::wstring name = o.printer;

			if(name.empty())
			{
				std::wstring def;
				html::render::print::printers(&def);
				name = def;
			}

			return m->print_to(html::render::print::open(name), o, std::wstring());
		}

		bool view::print_dialog(void* owner, const print_options& o)
		{
			html::render::print::job j = print_job_of(o);
			HDC printer = nullptr;

			if(!html::render::print::ask((HWND) owner, j, printer)) return false;

			print_options with_ranges = o;
			with_ranges.pages = j.pages;

			return m->print_to(printer, with_ranges, std::wstring());
		}

		bool view::print_to_pdf(const std::wstring& path, const print_options& o)
		{
			std::wstring pdf = html::render::print::pdf_printer();

			if(pdf.empty() || path.empty()) return false;

			DeleteFileW(path.c_str());

			if(!m->print_to(html::render::print::open(pdf), o, path)) return false;

			// the spooler writes the file later, or silently not at all
			for(int i = 0; i < 300; i++)
			{
				WIN32_FILE_ATTRIBUTE_DATA fd;
				if(GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fd) && (fd.nFileSizeLow || fd.nFileSizeHigh))
				{
					for(int j = 0; j < 300; j++)
					{
						Sleep(100);
						WIN32_FILE_ATTRIBUTE_DATA now;
						if(!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &now)) break;

						if(now.nFileSizeLow == fd.nFileSizeLow && now.nFileSizeHigh == fd.nFileSizeHigh) return true;

						fd = now;
					}
					return true;
				}

				Sleep(100);
			}

			return false;
		}

		int view::print_page_count(const print_options& o)
		{
			page* p = m->shown();
			if(!p || !p->m_doc) return 0;

			html::render::print::job j = print_job_of(o);

			float css_w = std::max(10.0f, j.content_w()) / 25.4f * 96 / j.zoom;
			float css_h = std::max(10.0f, j.content_h()) / 25.4f * 96 / j.zoom;

			print_scope scope(p, css_w, css_h);

			html::render::print::layout l = html::render::print::begin(p->m_doc.get(), j);

			m->damage_all();
			return (int) l.pages();
		}

		std::vector<std::wstring> printers(std::wstring* default_printer)
		{
			return html::render::print::printers(default_printer);
		}

		std::wstring pdf_printer()
		{
			return html::render::print::pdf_printer();
		}
	} // namespace embed
} // namespace yurba
