// yurba-embed-client: the same C++ interface over yurba-embed.dll. The DLL is taken from the folder
// of this exe, so run it where the build puts both (dist\<preset>).
#include <yurba/embed/client.h>

#include <windows.h>

#include <cstdio>
#include <functional>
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

	std::wstring dll_beside_exe()
	{
		wchar_t path[MAX_PATH] = {};
		GetModuleFileNameW(nullptr, path, MAX_PATH);

		std::wstring text = path;
		const size_t slash = text.rfind(L'\\');
		return (slash == std::wstring::npos ? std::wstring() : text.substr(0, slash + 1)) + L"yurba-embed.dll";
	}

	class client final : public embed::view_client
	{
		public:
			std::string loaded_url;
			std::string loaded_error;
			bool loaded = false;
			std::string title;
			std::string cursor;
			std::vector<std::pair<std::string, std::string>> messages;
			std::vector<std::string> console;
			std::vector<std::string> navigations;
			std::string last_origin;
			int resources = 0;

			void on_loaded(const std::string& url, const std::string& error) override
			{
				loaded = true;
				loaded_url = url;
				loaded_error = error;
			}

			void on_title(const std::string& t) override { title = t; }

			void on_cursor(const std::string& c) override { cursor = c; }

			void on_console(int level, const std::string& text) override
			{
				console.push_back(text);
				if(level >= 2) printf("  console(%d): %s\n", level, text.c_str());
			}

			void on_message_from(const std::string& page_url, const std::string& type, const std::string& json) override
			{
				last_origin = page_url;
				messages.push_back({type, json});
			}

			bool on_navigate(const std::string& url) override
			{
				navigations.push_back(url);
				return false;
			}

			bool load_resource(const std::string& url, std::string& data, std::string& mime) override
			{
				if(url != "https://ui.game/data.txt") return false;

				resources++;
				data = "from the handler";
				mime = "text/plain";
				return true;
			}

			const std::string* message(const std::string& type) const
			{
				for(const auto& m : messages)
					if(m.first == type) return &m.second;

				return nullptr;
			}
	};

	// update() runs the handlers, so the test only has to keep calling it
	bool pump(embed::view& v, const std::function<bool()>& done, int ms = 5000)
	{
		const ULONGLONG end = GetTickCount64() + ms;
		while(GetTickCount64() < end)
		{
			v.update();
			if(done()) return true;
			Sleep(5);
		}

		return false;
	}

	const char* kPage = R"HTML(<!doctype html><title>client</title>
<style>body { margin: 0; background: rgb(0, 128, 0); }</style>
<script>
(async () => {
  try { yurba.send('sum', await yurba.native.test.add(2, 3)); } catch (e) { yurba.send('sum-error', String(e)); }
  try { yurba.send('later', await yurba.native.test.later()); } catch (e) { yurba.send('later-error', String(e)); }
  try { await yurba.native.test.fail(); yurba.send('fail', 'no error'); } catch (e) { yurba.send('fail', String(e.message || e)); }
  try { await yurba.native.test.missing(); } catch (e) { yurba.send('missing', String(e.message || e)); }
  yurba.send('fetched', await (await fetch('https://ui.game/data.txt')).text());
  yurba.send('void', await yurba.native.test.nothing());
})();
yurba.on('ping', (data) => yurba.send('pong', data));
</script>)HTML";
} // namespace

int main()
{
	setvbuf(stdout, nullptr, _IONBF, 0); // a crash keeps the lines printed so far
	CoInitializeEx(nullptr, COINIT_MULTITHREADED);

	check("no engine before load_engine", !embed::engine_loaded() && !embed::initialize());
	check("a missing DLL is refused", !embed::load_engine(L"X:\\nowhere\\yurba-embed.dll"));

	const std::wstring dll = dll_beside_exe();
	if(!embed::load_engine(dll))
	{
		printf("FAIL load_engine | %ls is missing or too old\n", dll.c_str());
		return 1;
	}
	check("load_engine", embed::engine_loaded());

	embed::settings settings;
	settings.jit = false;
	settings.network = false;
	check("initialize", embed::initialize(settings));

	embed::view_options options;
	options.width = 320;
	options.height = 240;
	options.transparent = false;

	client page;
	std::unique_ptr<embed::view> view = embed::view::create(options, &page);
	check("create", view != nullptr);
	if(!view) return 1;

	check("size", view->width() == 320 && view->height() == 240);

	auto bridge = std::make_shared<embed::bridge>();
	bridge->trust("https://ui.game");
	view->set_bridge(bridge);

	view->expose("test.add", [](const embed::json& args) { return args[0].number() + args[1].number(); });
	view->expose("test.nothing", [] {});
	view->expose("test.fail", []() -> embed::json { throw embed::error("on purpose"); });
	// answered later from another thread
	view->expose("test.later",
	             [](const embed::json&, embed::call& call)
	             {
					 embed::reply reply = call.defer();
					 std::thread(
						 [reply]
						 {
							 Sleep(60);
							 reply.resolve(embed::json("after the thread"));
						 })
						 .detach();
					 return embed::json();
				 });
	check("the bridge keeps its functions", bridge->has("test.add") && !bridge->has("test.gone"));

	view->load_html(kPage);

	const bool answered = pump(*view,
	                           [&]
	                           {
								   return page.message("sum") && page.message("later") && page.message("fail") && page.message("missing") &&
		                                  page.message("fetched") && page.message("void");
							   });
	check("the page loaded", page.loaded && page.loaded_error.empty(), page.loaded_error);
	check("title", page.title == "client", page.title);
	check("the page's calls were answered", answered);
	const std::string* sum = page.message("sum");
	check("a value from a handler", sum && *sum == "5", sum ? *sum : "none");

	const std::string* later = page.message("later");
	check("an answer from another thread", later && *later == "\"after the thread\"", later ? *later : "none");

	const std::string* fail = page.message("fail");
	check("a thrown error becomes a rejection", fail && fail->contains("on purpose"), fail ? *fail : "none");

	const std::string* missing = page.message("missing");
	check("an unknown function is rejected", missing && missing->contains("not a function"), missing ? *missing : "none");

	const std::string* nothing = page.message("void");
	check("a handler with no result gives undefined", nothing && (nothing->empty() || *nothing == "null"), nothing ? *nothing : "none");

	const std::string* fetched = page.message("fetched");
	check("load_resource", page.resources > 0 && fetched && fetched->contains("from the handler"), fetched ? *fetched : "none");

	check("the sender's origin", page.last_origin == "https://ui.game", page.last_origin);

	// send() -> yurba.on in the page -> back as a message
	view->send("ping", "{\"n\":7}");
	const bool pong = pump(*view, [&] { return page.message("pong") != nullptr; }, 2000);
	const std::string* reply = page.message("pong");
	check("send and receive", pong && reply && reply->contains("\"n\":7"), reply ? *reply : "none");

	// drawing: the page is solid green, so any pixel is green
	std::vector<uint8_t> pixels(320u * 240u * 4u, 0);
	const bool drawn = view->render(pixels.data(), 320 * 4);
	const uint8_t* pixel = pixels.data() + (120 * 320 + 160) * 4;
	check("render to memory", drawn && pixel[0] == 0 && pixel[1] == 128 && pixel[2] == 0,
	      std::to_string(pixel[0]) + " " + std::to_string(pixel[1]) + " " + std::to_string(pixel[2]));

	// only what changed: after a repaint there is at least one box
	view->eval("document.body.style.background = 'rgb(0, 0, 255)';");
	std::vector<embed::rect> changed;
	const bool again = pump(*view, [&] { return view->render(pixels.data(), 320 * 4, changed) && !changed.empty(); }, 3000);
	const uint8_t* blue = pixels.data() + (120 * 320 + 160) * 4;
	check("render of what changed", again && blue[0] == 255 && blue[1] == 0 && blue[2] == 0,
	      std::to_string(changed.size()) + " boxes, " + std::to_string(blue[0]) + " " + std::to_string(blue[1]) + " " +
	          std::to_string(blue[2]));

	// input: nothing to click on this page, so this only shows the calls reach the DLL
	view->mouse_move(10, 10);
	view->mouse_down(10, 10);
	view->mouse_up(10, 10);
	view->mouse_leave();

	embed::key key;
	key.vk = VK_ESCAPE;
	view->key_down(key);
	view->key_up(key);
	view->char_input('x');
	view->set_focus(true);
	check("input calls go through", pump(*view, [] { return true; }, 100));

	view->eval("window.gone = new WeakRef({ big: new Array(1e6).fill(1.5) })");
	pump(*view, [] { return false; }, 50);
	view->trim_memory();
	view->eval("yurba.send('trimmed', gone.deref() === undefined)");
	pump(*view, [&] { return page.message("trimmed") != nullptr; }, 2000);
	const std::string* trimmed = page.message("trimmed");
	check("trim_memory collects garbage", trimmed && *trimmed == "true", trimmed ? *trimmed : "none");

	// navigation outside the page's origin is refused and reported
	view->eval("location.href = 'https://example.com/';");
	const bool refused = pump(*view, [&] { return !page.navigations.empty(); }, 3000);
	check("a foreign page is refused", refused && page.navigations[0].contains("example.com"),
	      page.navigations.empty() ? "none" : page.navigations[0]);

	view.reset();
	embed::shutdown();

	printf("passed %d of %d\n", g_passed, g_total);
	return g_passed == g_total ? 0 : 1;
}
