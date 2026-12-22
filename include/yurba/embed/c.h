#ifndef YURBA_EMBED_C_H
#define YURBA_EMBED_C_H

/* Strings are UTF-8. A view belongs to the thread that calls ye_view_update; ye_view_render_d3d11,
 * ye_view_respond, ye_view_reject and ye_view_choose_files_answer may run on other threads. */

#include <stdint.h>

#if defined(YURBA_EMBED_BUILD_DLL)
#define YE_API __declspec(dllexport)
#elif defined(YURBA_EMBED_DLL)
#define YE_API __declspec(dllimport)
#else
#define YE_API
#endif

#ifdef __cplusplus
extern "C"
{
#endif

	typedef struct ye_view ye_view;
	typedef struct ye_resource ye_resource;

/* 2 added ye_view_event_origin, 3 ye_view_set_wake_handler, 5 ye_view_trim_memory */
#define YE_API_VERSION 6
	YE_API int ye_api_version(void);

	/* settings_json keys (NULL: defaults): jit, network (curl), cache_dir, storage_dir, adapter_luid (number or "0x...").
	 * Returns 0 if Direct2D or the script engine can't start. */
	YE_API int ye_initialize(const char* settings_json);
	/* after every view is destroyed */
	YE_API void ye_shutdown(void);
	/* 0 before ye_initialize */
	YE_API uint64_t ye_adapter_luid(void);
	/* API 4: the engine's ID3D11Device (with a reference; NULL before ye_initialize). A window made on it gets frames
	 * drawn straight into its texture. Its immediate context is shared: use it between ye_device_enter and ye_device_leave. */
	YE_API void* ye_d3d_device(void);
	YE_API void ye_device_enter(void);
	YE_API void ye_device_leave(void);
	YE_API uint64_t ye_texture_adapter_luid(void* d3d11_texture);

	/* device pixels; scale: device pixels per CSS pixel. NULL before ye_initialize. */
	YE_API ye_view* ye_view_create(int width, int height, float scale, int transparent);
	/* no other thread may be using the view */
	YE_API void ye_view_destroy(ye_view* v);

	YE_API void ye_view_load(ye_view* v, const char* url);
	/* base_url NULL means https://ui.game/ */
	YE_API void ye_view_load_html(ye_view* v, const char* html, const char* base_url);
	/* scale 0 keeps the current one */
	YE_API void ye_view_resize(ye_view* v, int width, int height, float scale);
	YE_API int ye_view_width(ye_view* v);
	YE_API int ye_view_height(ye_view* v);
	YE_API int ye_view_loading(ye_view* v);
	/* valid until the next ye_view_url or ye_view_title call on this view */
	YE_API const char* ye_view_url(ye_view* v);
	YE_API const char* ye_view_title(ye_view* v);

	/* a URL ending in "/" reads its index.html */
	YE_API void ye_view_serve_folder(ye_view* v, const char* url_prefix, const char* folder);

	/* Called before served folders, on worker threads and never inside a ye_view_ call: must be thread-safe.
	 * Return 1 after ye_resource_set, 0 to fall back. */
	typedef int (*ye_resource_handler)(const char* url, ye_resource* out, void* user);
	YE_API void ye_view_set_resource_handler(ye_view* v, ye_resource_handler handler, void* user);
	/* copies data */
	YE_API void ye_resource_set(ye_resource* out, const void* data, int size, const char* mime);

	/* input coordinates are in view device pixels */

	enum
	{
		YE_BUTTON_LEFT = 0,
		YE_BUTTON_MIDDLE = 1,
		YE_BUTTON_RIGHT = 2,
	};

	enum
	{
		YE_MOD_CTRL = 1,
		YE_MOD_SHIFT = 2,
		YE_MOD_ALT = 4,
	};

	YE_API void ye_view_mouse_move(ye_view* v, int x, int y);
	YE_API void ye_view_mouse_down(ye_view* v, int x, int y, int button);
	YE_API void ye_view_mouse_up(ye_view* v, int x, int y, int button);
	/* CSS pixels, positive is down / right; a wheel notch is about 100 */
	YE_API void ye_view_mouse_wheel(ye_view* v, int x, int y, float delta_y, float delta_x);
	YE_API void ye_view_mouse_leave(ye_view* v);
	/* key: KeyboardEvent.key or NULL to derive it from vk. Returns 1 if the page took the key. */
	YE_API int ye_view_key_down(ye_view* v, int vk, const char* key, int mods);
	YE_API void ye_view_key_up(ye_view* v, int vk, const char* key, int mods);
	/* UTF-32, or UTF-16 units one by one */
	YE_API void ye_view_char(ye_view* v, uint32_t ch);
	YE_API void ye_view_set_focus(ye_view* v, int focused);
	YE_API int ye_view_hit_test(ye_view* v, int x, int y);
	/* xywh: x, y, width, height; 0 if no text field is focused */
	YE_API int ye_view_caret_rect(ye_view* v, int* xywh);

	/* data_json NULL means undefined */
	YE_API void ye_view_send(ye_view* v, const char* type, const char* data_json);
	YE_API void ye_view_eval(ye_view* v, const char* script);
	/* collects the page's garbage and gives freed memory back to Windows, tens of ms: for a loading screen */
	YE_API void ye_view_trim_memory(ye_view* v);
	/* any thread; result_json NULL means undefined */
	YE_API void ye_view_respond(ye_view* v, uint64_t id, const char* result_json);
	YE_API void ye_view_reject(ye_view* v, uint64_t id, const char* message);
	/* a JSON array of allowed URL prefixes, NULL: all; a refused one becomes YE_EVENT_NAVIGATE */
	YE_API void ye_view_set_navigation(ye_view* v, const char* allowed_prefixes_json);
	/* any thread; a JSON array of UTF-8 paths, NULL or [] if cancelled */
	YE_API void ye_view_choose_files_answer(ye_view* v, uint64_t id, const char* paths_json);

	enum
	{
		YE_EVENT_MESSAGE = 1, /* name = type, data = JSON, empty for undefined */
		YE_EVENT_REQUEST = 2, /* id, name = type, data = JSON; answer with ye_view_respond */
		YE_EVENT_LOADED = 3,  /* name = URL, data = the error, empty on success */
		YE_EVENT_TITLE = 4,
		YE_EVENT_CURSOR = 5,
		YE_EVENT_CONSOLE = 6,  /* number = level: 0 log, 1 info, 2 warn, 3 error, 4 debug */
		YE_EVENT_NAVIGATE = 7, /* name = the refused URL */
		YE_EVENT_PRINT = 8,
		YE_EVENT_CHOOSE_FILES = 9, /* id, data = {"multiple", "directory", "accept", "patterns"} */
	};

	typedef struct ye_event
	{
			int type; /* YE_EVENT_* */
			int number;
			uint64_t id;
			const char* name; /* never NULL */
			const char* data; /* never NULL */
	} ye_event;

	/* 0 if there are none; the strings stay valid until the next call on this view */
	YE_API int ye_view_poll_event(ye_view* v, ye_event* e);
	/* Origin ("https://host") of the page that sent the last polled message or request, "" for other events and
	 * for a page without one. Valid as long as that event's strings are: it tells the host's own page from a frame. */
	YE_API const char* ye_view_event_origin(ye_view* v);

	/* 1 if the picture changed since the last render */
	YE_API int ye_view_update(ye_view* v);
	/* how long ye_view_update can wait; 0 while answers from other threads wait for it */
	YE_API int ye_view_idle_ms(ye_view* v);
	/* Called on any thread, also inside a ye_view_ call, when ye_view_update has new work: something a page thread
	 * finished, or a ye_view_respond/ye_view_reject from another thread. A host that sleeps for ye_view_idle_ms wakes its
	 * loop from here. The handler must not call the view. NULL stops. */
	typedef void (*ye_wake_handler)(void* user);
	YE_API void ye_view_set_wake_handler(ye_view* v, ye_wake_handler handler, void* user);
	/* premultiplied BGRA, stride >= 4 * width, top row first */
	YE_API int ye_view_render_bgra(ye_view* v, void* bgra, int stride);
	/* Writes only what changed into the same buffer. More than max_rects boxes merge into one. Returns the number of
	 * boxes, -1 on failure. */
	YE_API int ye_view_render_bgra_changed(ye_view* v, void* bgra, int stride, int* rects, int max_rects);
	/* B8G8R8A8_UNORM or _TYPELESS, view-sized; uses the texture device's immediate context, so call on its thread */
	YE_API int ye_view_render_d3d11(ye_view* v, void* d3d11_texture);

#ifdef __cplusplus
}
#endif

#endif
