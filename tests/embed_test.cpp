#include <yurba/embed/embed.h>
#include <yurba/embed/curl.h>
#include <yurba/display/gpu/device.h>
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace embed = yurba::embed;

namespace
{
	int g_passed = 0;
	int g_total = 0;

	void check(const char* name, bool ok, const std::string& detail = {})
	{
		g_total++;
		if(ok) g_passed++;

		printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", name, ok || detail.empty() ? "" : " | ", ok ? "" : detail.c_str());
	}

	std::string to_utf8(const std::wstring& w)
	{
		int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int) w.size(), nullptr, 0, nullptr, nullptr);
		std::string s(n, 0);
		WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int) w.size(), &s[0], n, nullptr, nullptr);

		return s;
	}

	void write_file(const std::wstring& path, const std::string& data)
	{
		if(FILE* f = _wfopen(path.c_str(), L"wb"))
		{
			fwrite(data.data(), 1, data.size(), f);
			fclose(f);
		}
	}

	struct test_client : embed::view_client
	{
			std::mutex m;
			std::vector<std::string> messages; // "type json"
			std::atomic<bool> view_alive{true};
			std::atomic<int> calls_after_view{0};
			std::atomic<bool> in_slow{false};
			embed::view* view = nullptr;
			std::vector<uint64_t> requests;

			void call()
			{
				if(!view_alive) calls_after_view++;
			}

			void on_loaded(const std::string&, const std::string&) override { call(); }

			std::vector<std::string> console; // what the page logged

			void on_console(int, const std::string& text) override
			{
				call();
				console.push_back(text);

				// keeps the devtools check's long tree out of the output
				if(!text.starts_with("TREE ")) printf("  console: %s\n", text.c_str());
			}

			void on_message(const std::string& type, const std::string& json) override
			{
				call();

				std::lock_guard<std::mutex> g(m);
				messages.push_back(type + " " + json);
			}

			bool on_request(uint64_t id, const std::string&, const std::string&) override
			{
				call();
				requests.push_back(id);
				return true;
			}

			bool load_resource(const std::string& url, std::string& data, std::string& mime) override
			{
				call();
				if(url == "https://ui.game/data.txt")
				{
					data = "hello";
					mime = "text/plain";
					return true;
				}

				if(url == "https://ui.game/slow.html")
				{
					// on the frame thread; the view is destroyed meanwhile
					in_slow = true;
					Sleep(300);
					data = "<p>slow</p><img src='https://ui.game/after.png'><script>yurba.send('late')</script>";
					mime = "text/html";
					return true;
				}

				return false;
			}

			embed::file_request asked_files;
			bool files_asked = false;
			std::vector<std::string> files_to_choose;
			std::thread chooser;

			bool on_choose_files(const embed::file_request& r, std::function<void(std::vector<std::string>)> done) override
			{
				asked_files = r;
				files_asked = true;

				std::vector<std::string> files = files_to_choose;

				if(chooser.joinable()) chooser.join();
				chooser = std::thread(
					[done, files]
					{
						Sleep(50);
						done(files);
					});

				return true;
			}

			~test_client() override
			{
				if(chooser.joinable()) chooser.join();
			}

			bool has_message(const std::string& type)
			{
				std::lock_guard<std::mutex> g(m);
				for(auto& s : messages)
					if(s.compare(0, type.size() + 1, type + " ") == 0) return true;

				return false;
			}

			std::string message(const std::string& type)
			{
				std::lock_guard<std::mutex> g(m);
				for(auto& s : messages)
				{
					if(s.compare(0, type.size() + 1, type + " ") == 0) return s.substr(type.size() + 1);
				}

				return {};
			}
	};

	bool pump(embed::view& v, const std::function<bool()>& done, int ms = 5000)
	{
		auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);

		while(std::chrono::steady_clock::now() < end)
		{
			v.update();
			if(done()) return true;
			Sleep(5);
		}

		return false;
	}

	std::unique_ptr<embed::view> make_view(test_client& c)
	{
		embed::view_options vo;
		vo.width = 320;
		vo.height = 200;

		auto v = embed::view::create(vo, &c);
		c.view = v.get();

		return v;
	}

	// sends "results" {"name": "ok:text" | "err:message"}
	std::string access_script(const std::string& secret_url)
	{
		return "<body><script>\n"
		       "const SECRET = '" +
		       secret_url +
		       "';\n"
		       "const results = {};\n"
		       "async function t(name, p) {\n"
		       "  try { results[name] = 'ok:' + await p; } catch (e) { results[name] = 'err:' + (e && e.message); }\n"
		       "}\n"
		       "const xhr = url => new Promise((res, rej) => {\n"
		       "  const x = new XMLHttpRequest(); x.open('GET', url);\n"
		       "  x.onload = () => res(x.responseText); x.onerror = () => rej(new Error('xhr error')); x.send();\n"
		       "});\n"
		       "(async () => {\n"
		       "  await t('fetch', fetch(SECRET).then(r => r.text()));\n"
		       "  await t('xhr', xhr(SECRET));\n"
		       "  await t('resource', fetch('https://ui.game/data.txt').then(r => r.text()));\n"
		       "  const f = document.createElement('iframe');\n"
		       "  document.body.append(f);\n"
		       "  await t('frame', f.contentWindow.fetch(SECRET).then(r => r.text()));\n"
		       "  yurba.send('results', results);\n"
		       "})();\n"
		       "</script></body>";
	}

	bool has(const std::string& json, const std::string& part)
	{
		return json.contains(part);
	}

	void local_files(const std::wstring& dir)
	{
		std::wstring secret = dir + L"\\secret.txt";
		write_file(secret, "SECRET-123");
		std::string secret_url = "file:///" + to_utf8(secret);

		for(auto& ch : secret_url)
			if(ch == '\\') ch = '/';

		{
			test_client c;
			auto v = make_view(c);
			v->load_html(access_script(secret_url), "https://ui.game/");

			bool done = pump(*v, [&] { return !c.message("results").empty(); });
			std::string r = c.message("results");
			check("https page: results arrive", done, r);
			check("https page: fetch of a local file refused", has(r, "\"fetch\":\"err:"), r);
			check("https page: XHR of a local file refused", has(r, "\"xhr\":\"err:"), r);
			check("https page: about:blank frame can't read a local file", has(r, "\"frame\":\"err:"), r);
			check("https page: the secret never arrives", !has(r, "SECRET-123"), r);
			check("https page: load_resource serves the game's URL", has(r, "\"resource\":\"ok:hello\""), r);
		}

		{
			test_client c;
			auto v = make_view(c);
			std::wstring page = dir + L"\\page.html";
			write_file(page, access_script(secret_url));
			v->load(to_utf8(page));

			bool done = pump(*v, [&] { return !c.message("results").empty(); });
			std::string r = c.message("results");
			check("file page: results arrive", done, r);
			check("file page: fetch of a local file allowed", has(r, "\"fetch\":\"ok:SECRET-123\""), r);
		}

		DeleteFileW(secret.c_str());
		DeleteFileW((dir + L"\\page.html").c_str());
	}

	std::string repeat(const std::string& text, int times)
	{
		std::string out;
		for(int i = 0; i < times; i++)
			out += text;

		return out;
	}

	void view_destroyed_during_frame_load()
	{
		test_client c;
		auto v = make_view(c);
		v->load_html("<iframe src='https://ui.game/slow.html'></iframe>", "https://ui.game/");

		bool started = pump(*v, [&] { return c.in_slow.load(); });
		check("frame load reached load_resource", started);

		v.reset();
		c.view_alive = false;
		// nothing from the frame thread may reach the client now
		Sleep(800);
		check("no client calls after ~view", c.calls_after_view == 0, std::to_string(c.calls_after_view.load()));
	}

	void request_from_removed_frame()
	{
		test_client c;
		auto v = make_view(c);
		v->load_html("<iframe id=f srcdoc=\"<script>yurba.request('ask', 1); yurba.send('asked')</script>\"></iframe>"
		             "<script>yurba.on('remove', () => document.getElementById('f').remove())</script>",
		             "https://ui.game/");

		bool asked = pump(*v, [&] { return !c.requests.empty(); });
		check("frame request arrives", asked);

		v->send("remove");
		v->update();

		for(uint64_t id : c.requests)
			v->respond(id, "2");

		pump(*v, [] { return false; }, 300);

		std::vector<uint32_t> pixels(320 * 200);
		check("view survives a request of a removed frame", v->render(pixels.data(), 320 * 4));
	}

	void printing(const std::wstring& dir)
	{
		test_client c;
		auto v = make_view(c);
		// more than one A4 sheet; @media print proves the print styles apply
		v->load_html("<style>@media print { .only-print { display: block } } .only-print { display: none }</style>"
		             "<div class='only-print'>printed</div><p>" +
		                 repeat("Строка текста для печати.<br>", 120) + "</p>",
		             "https://ui.game/");
		pump(*v, [&] { return !v->loading(); }, 3000);
		v->update();

		embed::print_options o;
		o.title = "embed_test";
		int pages = v->print_page_count(o);
		check("print: several sheets", pages > 1, std::to_string(pages));

		std::vector<uint32_t> pixels(320 * 200);
		check("print: the view still draws", v->render(pixels.data(), 320 * 4));

		std::wstring pdf = embed::pdf_printer();

		if(pdf.empty())
		{
			printf("SKIP print to PDF: Microsoft Print to PDF isn't installed\n");
			return;
		}

		std::wstring path = dir + L"\\print.pdf";
		bool ok = v->print_to_pdf(path, o);

		std::string head;
		if(FILE* f = _wfopen(path.c_str(), L"rb"))
		{
			char buf[8] = {};
			head.assign(buf, fread(buf, 1, 5, f));
			fclose(f);
		}

		check("print to PDF", ok && head.starts_with("%PDF"), ok ? head : "print_to_pdf failed");
		DeleteFileW(path.c_str());
	}

	void trim_memory()
	{
		test_client c;
		auto v = make_view(c);
		v->load_html("<body><script>window.kept = { a: 1 }; window.gone = new WeakRef({ big: new Array(1e6).fill(1.5) });"
		             "window.held = new WeakRef(window.kept);</script></body>",
		             "https://ui.game/");
		pump(*v, [&] { return !v->loading(); }, 3000);
		v->update();

		v->trim_memory();
		v->eval("console.log('TRIM ' + (gone.deref() === undefined) + ' ' + (held.deref() === kept))");
		v->update();

		std::string got;
		for(const auto& line : c.console)
			if(line.starts_with("TRIM ")) got = line;

		check("trim_memory: garbage is gone, the page's objects stay", got == "TRIM true true", got);
	}

	void devtools()
	{
		test_client tc;
		test_client fc;
		auto t = make_view(tc);
		auto f = make_view(fc);
		t->load_html("<body style='margin:0; background:#fff'><p id=para>Inspected text</p></body>", "https://ui.game/");
		pump(*t, [&] { return !t->loading(); }, 3000);
		t->update();

#if !YURBA_EMBED_DEVTOOLS
		check("devtools: off in this build", !t->open_devtools(*f) && !t->devtools_open() && !embed::start_remote_debugging(0));
#else
		check("devtools: open", t->open_devtools(*f) && t->devtools_open());

		std::string tree;
		for(int i = 0; i < 100 && !tree.contains("para"); i++)
		{
			t->update();
			f->update();
			if(i % 10 == 9)
			{
				fc.console.clear();
				f->eval("console.log('TREE ' + document.body.textContent)");
				f->update();
				for(const auto& line : fc.console)
					if(line.starts_with("TREE ")) tree = line;
			}

			Sleep(20);
		}
		check("devtools: the tree of the page", tree.contains("para"), tree.substr(0, 120));

		std::vector<uint32_t> before(320 * 200);
		std::vector<uint32_t> lit(320 * 200);
		std::vector<uint32_t> after(320 * 200);

		t->update();
		t->render(before.data(), 320 * 4);
		// highlighting the root tints the whole page
		f->eval("DevToolsHost.send(JSON.stringify({id: 9001, method: 'DOM.highlight', params: {nodeId: 1}}))");
		for(int i = 0; i < 20; i++)
		{
			f->update();
			t->update();
			Sleep(10);
		}

		t->render(lit.data(), 320 * 4);
		check("devtools: highlight drawn", before != lit);

		t->close_devtools();
		for(int i = 0; i < 20; i++)
		{
			t->update();
			f->update();
			Sleep(10);
		}

		t->render(after.data(), 320 * 4);
		check("devtools: highlight gone with the tools", !t->devtools_open() && after == before);

		auto tab_text = [&](const char* language)
		{
			t->open_devtools(*f, false, language);

			pump(*f, [&] { return !f->loading(); }, 3000);
			fc.console.clear();
			f->eval("console.log('TAB ' + document.querySelector('.tab').textContent)");
			f->update();

			std::string text;
			for(const auto& line : fc.console)
				if(line.starts_with("TAB ")) text = line.substr(4);

			t->close_devtools();
			return text;
		};
		const std::string en = tab_text("en");
		const std::string ru = tab_text("ru");
		const std::string other = tab_text("fr");

		check("devtools: the language",
		      en == "Elements" && ru == "\xD0\xAD\xD0\xBB\xD0\xB5\xD0\xBC\xD0\xB5\xD0\xBD\xD1\x82\xD1\x8B" && other == en,
		      en + ", " + ru + ", " + other);
#endif
	}

	void accessibility()
	{
		test_client c;
		auto v = make_view(c);
		v->load_html(R"HTML(<title>Form</title><h1>Title</h1>
<button id=b onclick="yurba.send('clicked')">Save <b>file</b></button>
<label for=name>Your name</label> <input id=name value=Ann>
<label><input type=checkbox id=agree checked> I agree</label>
<a href="#x">More</a> <img alt="Logo" width=10 height=10>
<select id=s><option value=a>Apple<option value=b selected>Banana</select>
<div role=status aria-label="Ready"></div>
<div aria-hidden=true><button>Hidden</button></div>
<script>document.getElementById('name').addEventListener('input', e => yurba.send('typed', e.target.value))</script>)HTML",
		             "https://ui.game/");
		pump(*v, [&] { return !v->loading(); }, 3000);
		v->update();

		std::vector<embed::a11y_node> t;
		v->accessibility_tree(t);

		auto find = [&](embed::a11y_role role, const std::string& name) -> const embed::a11y_node*
		{
			for(const auto& n : t)
				if(n.role == role && n.name == name) return &n;

			return nullptr;
		};

		auto describe = [&]()
		{
			std::string d;
			for(const auto& n : t)
				d += n.role_name + ":" + n.name + (n.value.empty() ? "" : "=" + n.value) + " | ";

			return d.substr(0, 400);
		};

		check("a11y: document named by its title", !t.empty() && t[0].role == embed::a11y_role::document && t[0].name == "Form",
		      t.empty() ? "" : t[0].name);

		const embed::a11y_node* h = find(embed::a11y_role::heading, "Title");
		check("a11y: heading with its level", h && h->level == 1, describe());

		const embed::a11y_node* b = find(embed::a11y_role::button, "Save file");
		check("a11y: a button named by its content", b && (b->states & embed::a11y_focusable) && b->width > 0, describe());

		const embed::a11y_node* f = find(embed::a11y_role::textbox, "Your name");
		check("a11y: a field named by its label", f && f->value == "Ann", describe());

		const embed::a11y_node* cb = find(embed::a11y_role::checkbox, "I agree");
		check("a11y: a checkbox in its label", cb && (cb->states & embed::a11y_checked), describe());

		check("a11y: a link", find(embed::a11y_role::link, "More") != nullptr, describe());
		check("a11y: an image by its alt", find(embed::a11y_role::image, "Logo") != nullptr, describe());

		const embed::a11y_node* sel = nullptr;
		for(const auto& n : t)
			if(n.role == embed::a11y_role::combobox) sel = &n;

		check("a11y: a select's choice", sel && sel->value == "Banana", describe());
		check("a11y: aria-label and role", find(embed::a11y_role::status, "Ready") != nullptr, describe());
		check("a11y: aria-hidden is left out", find(embed::a11y_role::button, "Hidden") == nullptr);

		int button_id = b ? b->id : 0;
		int field_id = f ? f->id : 0;

		check("a11y: invoke clicks", v->accessibility_action(button_id, embed::a11y_action::invoke) &&
		                                 pump(*v, [&] { return !c.message("clicked").empty() || c.has_message("clicked"); }, 2000));

		check("a11y: set_value types",
		      v->accessibility_action(field_id, embed::a11y_action::set_value, "Bob") &&
		          pump(
					  *v, [&] { return c.message("typed") == "\"Bob\""; }, 2000),
		      c.message("typed"));

		check("a11y: the focus follows", v->accessibility_focus() == field_id);
		v->update();

		std::vector<embed::a11y_node> after;
		v->accessibility_tree(after);

		bool updated = false;
		for(const auto& n : after)
			if(n.id == field_id && n.value == "Bob" && (n.states & embed::a11y_focused)) updated = true;

		check("a11y: the tree shows the new value and the focus", updated);

		// the caret's blinking writes into the document next to its focused element
		pump(*v, [] { return false; }, 1500);
		check("a11y: the field keeps the focus while its caret blinks", v->accessibility_focus() == field_id);
	}

	void accessibility_text()
	{
		test_client c;
		auto v = make_view(c);
		v->load_html(R"HTML(<title>T</title><body style="margin:0; font: 16px sans-serif">
<p id=p1 style="margin:0">Hello world</p>
<p style="margin:0; user-select:none">Second <a href="#">line</a></p>
<input id=f value="abc def">
<div id=log aria-live=polite></div>
<iframe id=fr title="Inner frame" style="width:200px; height:40px; border:0; display:block"
 srcdoc="<body style='margin:0'><button id=inner onclick=&quot;yurba.send('inner')&quot;>Inside</button></body>"></iframe>
<script>
yurba.on('add', () => { document.getElementById('log').textContent += 'one more'; });
yurba.on('alert', () => { const d = document.createElement('div'); d.setAttribute('role', 'alert'); d.textContent = 'Saved'; document.body.append(d); });
</script></body>)HTML",
		             "https://ui.game/");
		pump(*v, [&] { return !v->loading(); }, 3000);

		for(int i = 0; i < 20; i++)
		{
			v->update();
			Sleep(10);
		}

		std::vector<embed::a11y_node> t;
		v->accessibility_tree(t);

		auto find = [&](embed::a11y_role role, const std::string& name) -> const embed::a11y_node*
		{
			for(const auto& n : t)
				if(n.role == role && n.name == name) return &n;

			return nullptr;
		};

		int doc = t.empty() ? 0 : t[0].id;

		embed::a11y_text text;
		bool got = v->accessibility_text(doc, text);
		std::string utf8 = to_utf8(text.text);
		check("text: the document's text in reading order", got && text.text.starts_with(L"Hello world\nSecond line") && !text.editable,
		      utf8);
		check("text: fields and frames aren't in it", !text.text.contains(L"abc") && !text.text.contains(L"Inside"), utf8);

		std::vector<embed::rect> rects;
		v->accessibility_text_rects(doc, 6, 11, rects);

		std::vector<embed::rect> hello;
		v->accessibility_text_rects(doc, 0, 5, hello);

		check("text: a word's box",
		      rects.size() == 1 && hello.size() == 1 && rects[0].x > hello[0].x + hello[0].width && rects[0].y == hello[0].y &&
		          rects[0].width > 10,
		      rects.empty() ? "none"
		                    : std::to_string(rects[0].x) + "," + std::to_string(rects[0].y) + " " + std::to_string(rects[0].width));

		std::vector<embed::rect> two_lines;
		v->accessibility_text_rects(doc, 0, 18, two_lines);
		check("text: a range over two lines has two boxes", two_lines.size() == 2, std::to_string(two_lines.size()));

		int at = rects.empty() ? -1 : v->accessibility_text_offset_at(doc, rects[0].x + 2, rects[0].y + rects[0].height / 2);
		check("text: the offset at a point", at == 6, std::to_string(at));

		const embed::a11y_node* link = find(embed::a11y_role::link, "line");
		int line_at = (int) text.text.find(L"line");
		int s = -1;
		int e = -1;
		check("text: a character's node", link && v->accessibility_text_node(doc, line_at + 1) == link->id);
		check("text: a node's range", link && v->accessibility_text_range(doc, link->id, s, e) && s == line_at && e == line_at + 4,
		      std::to_string(s) + ".." + std::to_string(e));

		const embed::a11y_node* f = nullptr;
		for(const auto& n : t)
			if(n.html_id == "f") f = &n;

		embed::a11y_text ft;
		check("text: a field's value", f && v->accessibility_text(f->id, ft) && ft.text == L"abc def" && ft.editable);

		bool selected = f && v->accessibility_text_select(f->id, 4, 7);
		v->update();

		embed::a11y_text ft2;
		if(f) v->accessibility_text(f->id, ft2);

		check("text: selecting in a field", selected && ft2.sel_start == 4 && ft2.sel_end == 7,
		      std::to_string(ft2.sel_start) + ".." + std::to_string(ft2.sel_end));

		std::vector<embed::rect> caret;
		if(f) v->accessibility_text_rects(f->id, 2, 2, caret);

		check("text: the caret's box in a field", caret.size() == 1 && caret[0].x >= f->x && caret[0].x < f->x + f->width);

		const embed::a11y_node* frame = find(embed::a11y_role::document, "Inner frame");
		const embed::a11y_node* inner = find(embed::a11y_role::button, "Inside");

		check("frames: the frame is a document in the tree", frame && frame->tag == "iframe");
		check("frames: its nodes inside it",
		      frame && inner && t[inner->parent].id == frame->id && inner->y >= frame->y && inner->x >= frame->x,
		      inner ? std::to_string(inner->x) + "," + std::to_string(inner->y) : "no button");

		bool invoked = inner && v->accessibility_action(inner->id, embed::a11y_action::invoke);
		check("frames: invoke in a frame", invoked && pump(*v, [&] { return c.has_message("inner"); }, 2000));

		std::vector<embed::a11y_announcement> said;
		v->accessibility_announcements(said);
		check("live: nothing at first", said.empty(), said.empty() ? "" : said[0].text);

		v->send("add");
		pump(*v, [&] { return false; }, 100);

		v->accessibility_tree(t);
		v->accessibility_announcements(said);

		check("live: polite text added", said.size() == 1 && said[0].text == "one more" && !said[0].assertive,
		      said.empty() ? "" : said[0].text);

		v->send("alert");
		pump(*v, [&] { return false; }, 100);

		v->accessibility_tree(t);
		v->accessibility_announcements(said);

		check("live: an alert that appears", said.size() == 1 && said[0].text == "Saved" && said[0].assertive,
		      said.empty() ? "" : said[0].text);
	}

	void files_and_drops(const std::wstring& dir)
	{
		std::wstring file = dir + L"\\dropped.txt";
		write_file(file, "file text");
		std::string path = to_utf8(file);

		test_client c;
		auto v = make_view(c);
		v->load_html(R"HTML(<body style="margin:0">
<input type=file id=f accept=".txt,image/*" style="position:absolute; left:0; top:0; width:100px; height:30px">
<div id=zone style="position:absolute; left:0; top:50px; width:320px; height:150px"></div>
<script>
const zone = document.getElementById('zone');
zone.addEventListener('dragenter', e => { e.preventDefault(); yurba.send('enter', [...e.dataTransfer.types].join(',') + '|' + e.dataTransfer.files.length); });
zone.addEventListener('dragover', e => { e.preventDefault(); e.dataTransfer.dropEffect = 'copy'; });
zone.addEventListener('drop', async e => {
  e.preventDefault();
  const f = e.dataTransfer.files[0];
  yurba.send('dropped', f ? f.name + '=' + await f.text() + '|' + f.size : 'none');
});
document.getElementById('f').addEventListener('change', async e => {
  const f = e.target.files[0];
  yurba.send('chosen', f.name + '=' + await f.text());
});
</script></body>)HTML",
		             "https://ui.game/");
		pump(*v, [&] { return !v->loading(); }, 3000);
		v->update();

		embed::drag_data d;
		d.paths.push_back(path);

		embed::drop_effect e1 = v->drag(embed::drag_type::enter, 100, 120, d);
		embed::drop_effect e2 = v->drag(embed::drag_type::over, 110, 125);

		pump(*v, [&] { return c.has_message("enter"); }, 2000);
		check("drag: the zone accepts it", e1 == embed::drop_effect::copy && e2 == embed::drop_effect::copy,
		      std::to_string((int) e1) + " " + std::to_string((int) e2));
		check("drag: only the types before the drop", c.message("enter") == "\"Files|0\"", c.message("enter"));

		embed::drop_effect e3 = v->drag(embed::drag_type::drop, 110, 125, d);
		pump(*v, [&] { return c.has_message("dropped"); }, 2000);

		check("drop: dataTransfer.files with the file's bytes",
		      e3 == embed::drop_effect::copy && c.message("dropped") == "\"dropped.txt=file text|9\"", c.message("dropped"));

		// the file input would take files, so drag over the empty space right of it
		embed::drop_effect e4 = v->drag(embed::drag_type::enter, 250, 10, d);
		v->drag(embed::drag_type::leave, 0, 0);
		check("drag: refused where no element takes it", e4 == embed::drop_effect::none, std::to_string((int) e4));

		c.files_to_choose = {path};
		v->mouse_move(50, 15);
		v->mouse_down(50, 15);
		v->mouse_up(50, 15);

		pump(*v, [&] { return c.has_message("chosen"); }, 3000);
		check("file input: the host is asked",
		      c.files_asked && !c.asked_files.multiple && c.asked_files.accept == ".txt,image/*" &&
		          c.asked_files.patterns.starts_with("*.txt") && c.asked_files.patterns.contains("*.png"),
		      c.asked_files.patterns);
		check("file input: the chosen file reaches the page", c.message("chosen") == "\"dropped.txt=file text\"", c.message("chosen"));

		DeleteFileW(file.c_str());
	}

	// A paint's tiles change on the screen together. The whole page changes colour every frame; a frame with two colours
	// shows tiles from two moments: a view taller than a tile (512 px) split in halves while a menu opened.
	void tiles_change_together()
	{
		test_client c;
		embed::view_options vo;
		vo.width = 64;
		vo.height = 1100; // three tiles

		auto v = embed::view::create(vo, &c);
		c.view = v.get();

		v->load_html("<body style='margin:0'><div id=d style='position:fixed; inset:0; background:#c00'></div><script>"
		             "let n = 0; const d = document.getElementById('d');"
		             "function f() { d.style.background = n++ % 2 ? '#c00' : '#00c'; requestAnimationFrame(f); } requestAnimationFrame(f);"
		             "</script></body>");

		pump(*v, [&] { return !v->loading(); }, 3000);

		std::vector<unsigned char> px((size_t) vo.width * vo.height * 4);

		auto at = [&](int y)
		{
			return std::string((const char*) &px[(size_t) y * vo.width * 4], 3);
		};

		int frames = 0;
		int split = 0;

		auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
		while(std::chrono::steady_clock::now() < end)
		{
			if(!v->update()) continue;
			v->render(px.data(), vo.width * 4);

			// the first paints fill missing tiles, each shown when it is there
			if(++frames <= 3) continue;

			if(at(10) != at(600) || at(10) != at(1090)) split++;
		}

		check("tiles: a paint's tiles appear together", frames > 20 && split == 0,
		      std::to_string(split) + " of " + std::to_string(frames) + " frames split");
	}

	// nothing listens on port 9: the error must arrive, not hang
	bool network_answers()
	{
		test_client c;
		auto v = make_view(c);
		v->load_html("<script>fetch('http://127.0.0.1:9/').then(() => yurba.send('net', 'ok'), e => yurba.send('net', "
		             "JSON.stringify('err')))</script>",
		             "http://ui.game/"); // an https page would block the request as mixed content

		return pump(*v, [&] { return !c.message("net").empty(); }, 10000);
	}

	void initialize_again()
	{
		check("network before shutdown", network_answers());

		embed::shutdown();
		embed::settings s;
		s.transport = embed::curl_transport();
		check("initialize() again", embed::initialize(s));

		check("network after initialize() again", network_answers());
	}
} // namespace

// the view's picture on a game's Direct3D 12 or Vulkan device
static void on_game_device(yurba::display::gpu::api api)
{
	namespace gpu = yurba::display::gpu;
	const std::string name = std::string("a view on the game's device, ") + gpu::api_name(api);

	auto dev = gpu::device::create(api);
	if(!dev)
	{
		printf("SKIP %s: none here\n", name.c_str());
		return;
	}

	embed::view_client client;
	embed::view_options o;
	o.width = 200;
	o.height = 100;

	auto v = embed::view::create(o, &client);
	v->load_html("<body style='margin:0;background:#204060'><div id=a style='width:100px;height:100px;background:#f00'>",
	             "https://x.test/");

	auto settle = [&]
	{
		for(int i = 0; i < 60; i++)
		{
			v->update();
			Sleep(5);
		}
	};

	settle();
	check((name + ": no picture without it").c_str(), !v->picture());

	check((name + ": set_device").c_str(), embed::set_device(dev.get()));
	settle();

	auto t = v->picture();
	check((name + ": picture").c_str(), t && t->desc().width == 200 && t->desc().height == 100);

	std::vector<uint32_t> mem(200 * 100);
	v->render(mem.data(), 800);
	check((name + ": render(memory)").c_str(), mem[50 * 200 + 20] == 0xffff0000u && mem[50 * 200 + 150] == 0xff204060u);

	v->resize(300, 100, 1);
	settle();
	auto wider = v->picture();
	check((name + ": another texture after a resize").c_str(), wider && wider != t && wider->desc().width == 300);

	dev.reset();
	check((name + ": the game's device object went first").c_str(), v->picture() != nullptr);
	check((name + ": back").c_str(), !embed::set_device(nullptr));

	settle();
	check((name + ": no picture after").c_str(), !v->picture());

	v->resize(200, 100, 1);
	settle();

	std::fill(mem.begin(), mem.end(), 0);
	v->render(mem.data(), 800);
	check((name + ": drawn on its own device again").c_str(), mem[50 * 200 + 20] == 0xffff0000u);
}

int main()
{
	setvbuf(stdout, nullptr, _IONBF, 0); // a crash keeps the lines printed so far
	CoInitializeEx(nullptr, COINIT_MULTITHREADED);

	wchar_t tmp[MAX_PATH];
	GetTempPathW(MAX_PATH, tmp);
	std::wstring dir = std::wstring(tmp) + L"embed_test";
	CreateDirectoryW(dir.c_str(), nullptr);

	embed::settings s;
	s.transport = embed::curl_transport();
	if(!embed::initialize(s))
	{
		printf("embed::initialize failed\n");
		return 2;
	}

	local_files(dir);
	printing(dir);
	trim_memory();
	devtools();
	accessibility();
	accessibility_text();
	files_and_drops(dir);
	tiles_change_together();
	view_destroyed_during_frame_load();
	request_from_removed_frame();
	initialize_again();
	on_game_device(yurba::display::gpu::api::d3d12);
	on_game_device(yurba::display::gpu::api::vulkan);

	embed::shutdown();
	RemoveDirectoryW(dir.c_str());
	printf("passed %d of %d\n", g_passed, g_total);
	return g_passed == g_total ? 0 : 1;
}
