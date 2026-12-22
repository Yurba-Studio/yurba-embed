#pragma once

// A view and its view_client callbacks belong to the thread that created it, except where noted.

#include <yurba/embed/bridge.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct ID3D11Device;
struct ID3D11Texture2D;

namespace yurba::html::net
{
	class transport;
}

namespace yurba::display::gpu
{
	class device;
	class texture;
} // namespace yurba::display::gpu

namespace yurba
{
	namespace embed
	{
		struct settings
		{
				bool jit = true;
				// null: no network
				std::shared_ptr<html::net::transport> transport;
				// empty: no HTTP disk cache
				std::wstring cache_dir;
				// localStorage, IndexedDB and compiled scripts; empty: in memory only
				std::wstring storage_dir;
				// (HighPart << 32) | LowPart, 0: default adapter. render_shared() needs the game's GPU.
				uint64_t adapter_luid = 0;
				// as with set_device()
				display::gpu::device* device = nullptr;
		};

		// once, before any view, from any thread
		bool initialize(const settings& s = settings());
		// 0 before initialize()
		uint64_t adapter_luid();
		// The engine's Direct3D 11 device (with a reference), null before initialize(). A host showing views in its own
		// window should make its swap chain and textures on it: render(texture) then draws straight into them, while a
		// second device costs ~40 MB of driver memory and a copy of every frame. A new device after a device loss.
		ID3D11Device* d3d_device();

		// The device's immediate context is the engine's too (Direct2D draws on other threads): call it only while one of
		// these is alive.
		class device_lock
		{
			public:
				device_lock();
				~device_lock();
				device_lock(const device_lock&) = delete;
				device_lock& operator=(const device_lock&) = delete;
		};

		// Draws on the game's own Direct3D 12 or Vulkan device from now on, with commands and memory of its own, so the
		// engine needs no second device; null: on its own again. Call it on the game's and the views' thread, between
		// update() calls, when the game makes another device; the old one may be destroyed after it. false: the engine draws
		// on its own device (the game's is Direct3D 11, or couldn't be shared), and view::picture() gives nothing.
		// Video is decoded with Direct3D 11, whose device is then made with the first one played.
		bool set_device(display::gpu::device* device);

		// Gives the driver back the GPU memory the engine can rebuild (Direct2D caches, freed allocations). For a host whose
		// views are all out of sight, e.g. every window minimized; the next frame is a little slower.
		void trim_gpu();

		// The NT handles belong to the view: the game opens them on its device and keeps them until generation changes.
		// Vulkan imports the texture as D3D11_TEXTURE_BIT memory and the fences as D3D12_FENCE_BIT timeline semaphores.
		//   1. before reading texture[index], the game's GPU waits until ready_fence reaches ready;
		//   2. after its last read, it signals release_fence with the ready value of the newest frame it has shown.
		// B8G8R8A8_UNORM, view-sized, premultiplied alpha.
		struct shared_frame
		{
				void* texture[2] = {};         // HANDLE
				void* ready_fence = nullptr;   // HANDLE of an ID3D11Fence the view signals
				void* release_fence = nullptr; // HANDLE of an ID3D11Fence the game signals
				int index = 0;                 // the texture holding the newest frame
				uint64_t ready = 0;            // ready_fence value it's complete at
				int width = 0;
				int height = 0;
				// changes when the handles are recreated: reopen them
				uint64_t generation = 0;
		};

		// at exit, after all views are destroyed
		void shutdown();

		// Devtools protocol on 127.0.0.1:port (0: any free); returns the port, 0 on failure. Commands run in update().
		// Development builds only: any local program can then control the views.
		int start_remote_debugging(int port = 0);

		enum class mouse_button
		{
			left = 0,
			middle = 1,
			right = 2,
		};

		// vk: Windows virtual key; name: KeyboardEvent.key, derived from vk if empty
		struct key
		{
				int vk = 0;
				std::string name;
				bool ctrl = false;
				bool shift = false;
				bool alt = false;
		};

		struct select_popup
		{
				std::vector<std::string> options; // labels
				std::vector<bool> disabled;
				int selected = -1;
				int x = 0; // view device pixels
				int y = 0;
				int width = 0;
				int height = 0;
		};

		struct file_request
		{
				bool multiple = false;
				bool directory = false; // webkitdirectory
				std::string accept;
				std::string patterns; // accept as a file dialog filter; empty: any file
		};

		enum class drag_type
		{
			enter,
			over,
			leave,
			drop,
		};

		enum class drop_effect
		{
			none,
			copy,
			move,
			link,
		};

		struct drag_data
		{
				std::vector<std::string> paths; // UTF-8 file paths
				std::string text;
		};

		// Callbacks run on the view's thread inside update(), except load_resource and on_select_popup.
		class view_client
		{
			public:
				virtual ~view_client() = default;

				virtual void on_loaded(const std::string& /*url*/, const std::string& /*error*/) {}

				virtual void on_title(const std::string& /*title*/) {}

				virtual void on_cursor(const std::string& /*cursor*/) {}

				// level: 0 log, 1 info, 2 warn, 3 error, 4 debug
				virtual void on_console(int /*level*/, const std::string& /*text*/) {}

				// json is empty for undefined
				virtual void on_message(const std::string& /*type*/, const std::string& /*json*/) {}

				// true: answer later with respond() or reject() on the view's thread; false rejects with "no handler"
				virtual bool on_request(uint64_t /*id*/, const std::string& /*type*/, const std::string& /*json*/) { return false; }

				// page_url: the sender, or the parent of an about:blank or srcdoc frame
				virtual void on_message_from(const std::string& /*page_url*/, const std::string& type, const std::string& json)
				{
					on_message(type, json);
				}

				virtual bool on_request_from(const std::string& /*page_url*/, uint64_t id, const std::string& type, const std::string& json)
				{
					return on_request(id, type, json);
				}

				// "close", "dock" or "menu" (answer with devtools_menu_choice)
				virtual void on_devtools_command(const std::string& /*cmd*/, const std::string& /*arg*/) {}

				virtual void on_print() {}

				// true: call done with UTF-8 paths, empty if cancelled, now or later from any thread
				virtual bool on_choose_files(const file_request& /*request*/, std::function<void(std::vector<std::string>)> /*done*/)
				{
					return false;
				}

				// update() has new work; any thread, also from inside update()
				virtual void on_wake() {}

				// false: stay on the current page
				virtual bool on_navigate(const std::string& /*url*/) { return true; }

				// true: the game shows its own list and answers with select_option; called from the input call
				virtual bool on_select_popup(const select_popup& /*popup*/) { return false; }

				// Called first for every URL; false falls back to the network or disk. Also called from worker threads, so it
				// must be thread-safe.
				virtual bool load_resource(const std::string& /*url*/, std::string& /*data*/, std::string& /*mime*/) { return false; }
		};

		struct view_options
		{
				int width = 1280; // device pixels
				int height = 720;
				float scale = 1.0f; // device pixels per CSS pixel
				// false: white where the page has no background
				bool transparent = true;
				bool raster_thread = true;
		};

		// device pixels
		struct rect
		{
				int x = 0;
				int y = 0;
				int width = 0;
				int height = 0;
		};

		// sizes in millimetres
		struct print_options
		{
				// 0: the printer's paper
				float paper_w = 0;
				float paper_h = 0;
				float margin_left = 10;
				float margin_top = 10;
				float margin_right = 10;
				float margin_bottom = 10;
				float zoom = 1; // 0.1 .. 2
				bool backgrounds = false;
				bool headers = false;
				bool color = true;
				// 1-based inclusive; empty: all
				std::vector<std::pair<int, int>> pages;
				std::string title;    // empty: the page's title
				std::wstring printer; // empty: the default printer
		};

		std::vector<std::wstring> printers(std::wstring* default_printer = nullptr);
		// empty if "Microsoft Print to PDF" isn't installed
		std::wstring pdf_printer();

		enum class a11y_role
		{
			document,
			generic,
			group,
			region,
			button,
			link,
			checkbox,
			radio,
			switch_,
			textbox,
			searchbox,
			spinbutton,
			combobox,
			listbox,
			option,
			slider,
			progressbar,
			heading,
			paragraph,
			text,
			image,
			list,
			listitem,
			table,
			row,
			cell,
			columnheader,
			rowheader,
			navigation,
			main,
			banner,
			contentinfo,
			complementary,
			form,
			search,
			article,
			dialog,
			alert,
			status,
			tooltip,
			tablist,
			tab,
			tabpanel,
			menubar,
			menu,
			menuitem,
			tree,
			treeitem,
			separator,
			scrollbar,
			figure,
		};

		enum a11y_state : uint32_t
		{
			a11y_focusable = 1 << 0,
			a11y_focused = 1 << 1,
			a11y_disabled = 1 << 2,
			a11y_checked = 1 << 3,
			a11y_mixed = 1 << 4,
			a11y_expanded = 1 << 5,
			a11y_collapsed = 1 << 6,
			a11y_selected = 1 << 7,
			a11y_readonly = 1 << 8,
			a11y_required = 1 << 9,
			a11y_password = 1 << 10,
			a11y_multiline = 1 << 11,
			a11y_offscreen = 1 << 12,
			a11y_invalid = 1 << 13,
		};

		struct a11y_node
		{
				int id = 0;      // stable while its element lives
				int parent = -1; // index in the tree, -1 for the document
				a11y_role role = a11y_role::generic;
				std::string role_name;
				std::string name;
				std::string value;
				std::string description;
				std::string html_id;
				std::string tag;
				int x = 0; // view device px
				int y = 0;
				int width = 0;
				int height = 0;
				uint32_t states = 0; // a11y_state bits
				int level = 0;
				double range_min = 0;
				double range_max = 0;
				double range_value = 0;
				int live = 0;              // 1 polite, 2 assertive
				std::vector<int> children; // indices in the tree
		};

		// offsets are UTF-16 code units
		struct a11y_text
		{
				std::wstring text;
				int sel_start = -1; // -1: none
				int sel_end = -1;
				bool editable = false;
		};

		struct a11y_announcement
		{
				int node = 0;
				std::string text;
				bool assertive = false;
		};

		enum class a11y_action
		{
			focus,
			invoke,
			toggle,
			set_value,
			select,
			expand,
			collapse,
			scroll_into_view,
		};

		class view
		{
			public:
				static std::unique_ptr<view> create(const view_options& options, view_client* client = nullptr);
				~view();
				view(const view&) = delete;
				view& operator=(const view&) = delete;

				// url: a URL, a local path, or the HTML text itself
				void load(const std::string& url);
				void load_html(const std::string& html, const std::string& base_url = "https://ui.game/");
				// device pixels; scale 0 keeps the current scale
				void resize(int width, int height, float scale = 0);

				// input coordinates are view device pixels
				void mouse_move(int x, int y);
				void mouse_down(int x, int y, mouse_button button = mouse_button::left);
				void mouse_up(int x, int y, mouse_button button = mouse_button::left);
				// CSS pixels, positive is down/right; a wheel notch is about 100
				void mouse_wheel(int x, int y, float delta_y, float delta_x = 0);
				void mouse_leave();
				// true if the page consumed the key
				bool key_down(const key& k);
				void key_up(const key& k);
				// UTF-16 units, as WM_CHAR gives them
				void char_input(uint32_t ch);
				void set_focus(bool focused);
				// for the IME window; committed IME text arrives via char_input
				bool caret_rect(int& x, int& y, int& width, int& height);
				// -1: the list was closed
				void select_option(int index);
				// false: the mouse belongs to the game's world
				bool hit_test(int x, int y);
				// app-region: drag; controls and links are no-drag by default, frames never drag
				bool drag_region(int x, int y);
				// Pass the data on enter and drop; over and leave may pass none. Returns none if no element took it.
				drop_effect drag(drag_type type, int x, int y, const drag_data& data = drag_data());

				// json "" means undefined
				void send(const std::string& type, const std::string& json = "");
				// json "" means undefined; ids from a page that's gone are ignored
				void respond(uint64_t id, const std::string& json = "");
				void reject(uint64_t id, const std::string& text);
				void eval(const std::string& script);

				// Collects the page's garbage and gives freed memory back to Windows, tens of ms: for a loading screen.
				void trim_memory();

				// "yurba.native" requests go to the bridge, not to view_client::on_request
				void set_bridge(std::shared_ptr<embed::bridge> b);
				std::shared_ptr<embed::bridge> get_bridge() const;

				template<class F>
				void expose(const std::string& name, F&& fn)
				{
					if(!get_bridge()) set_bridge(std::make_shared<embed::bridge>());
					get_bridge()->expose(name, std::forward<F>(fn));
				}

				// true if the picture changed since the last render()
				bool update();
				// How long a host that doesn't draw every frame may wait before the next update(); 0: call every frame.
				// Input and on_wake need an update() at once.
				int idle_ms();
				// B8G8R8A8_UNORM, view-sized; call from the game's render code. Pass the same texture each time: a new one gets
				// a full copy.
				bool render(ID3D11Texture2D* target);
				// premultiplied BGRA, stride >= 4 * width
				bool render(void* bgra, int stride);
				// writes only what changed since the last call, so reuse the buffer
				bool render(void* bgra, int stride, std::vector<rect>& changed);
				// Call every frame; frame.ready 0: no picture yet. false: no new picture. frame.generation 0: no shared
				// textures on this system, use render(bgra).
				bool render_shared(shared_frame& frame);
				// Call every frame after set_device(): the view's picture on the game's device, premultiplied B8G8R8A8, null until
				// there is one. The game samples gpu::device::view_of() it, made again when the pointer changes; no fences or
				// copies. A new picture appears between two of the game's frames.
				std::shared_ptr<display::gpu::texture> picture();

				// out[0] is the document; nodes refer to each other by index
				void accessibility_tree(std::vector<a11y_node>& out);
				// what live regions said since the previous accessibility_tree call
				void accessibility_announcements(std::vector<a11y_announcement>& out);
				// false if the node is gone
				bool accessibility_text(int id, a11y_text& out);
				// view device px, one box per line; an empty range gives the caret
				void accessibility_text_rects(int id, int start, int end, std::vector<rect>& out);
				// -1 if there is no text
				int accessibility_text_offset_at(int id, int x, int y);
				int accessibility_text_node(int id, int offset);
				bool accessibility_text_range(int id, int child, int& start, int& end);
				bool accessibility_text_select(int id, int start, int end);
				// changes whenever the tree may have changed
				uint64_t accessibility_version() const;
				// 0: nothing is focused
				int accessibility_focus();
				// view device px; 0 if none
				int accessibility_hit(int x, int y);
				bool accessibility_action(int id, a11y_action action, const std::string& value = std::string());

				// Both views belong to this thread and need update() calls; closing either ends the session.
				bool open_devtools(view& frontend, bool dark = false, const std::string& language = "en");
				void close_devtools();
				bool devtools_open() const;
				// on the frontend; item_id 0: the menu was closed
				void devtools_menu_choice(int menu_id, int item_id);

				// blocks the view's thread for as long as the printer driver takes
				bool print(const print_options& o = print_options());
				// owner: the HWND the dialog is modal to; false if the user cancelled
				bool print_dialog(void* owner, const print_options& o = print_options());
				// false if "Microsoft Print to PDF" isn't installed
				bool print_to_pdf(const std::wstring& path, const print_options& o = print_options());
				int print_page_count(const print_options& o = print_options());

				std::string url() const;
				std::string title() const;
				bool loading() const;
				int width() const;
				int height() const;

				struct impl;

			private:
				friend class bridge;
				friend class reply;
				view();
				std::unique_ptr<impl> m;
		};
	} // namespace embed
} // namespace yurba
