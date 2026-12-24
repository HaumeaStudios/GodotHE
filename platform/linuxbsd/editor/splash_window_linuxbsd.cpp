/**************************************************************************/
/*  splash_window_linuxbsd.cpp                                            */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "splash_window_linuxbsd.h"

#include "core/os/os.h"

#ifdef X11_ENABLED
#include "x11/display_server_x11.h"

#include <X11/Xatom.h>
#endif

#ifdef WAYLAND_ENABLED
#include "wayland/display_server_wayland.h"
#endif

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

namespace {

#ifdef X11_ENABLED
class SplashWindowX11 : public SplashWindow {
	Display *display = nullptr;
	Window window = 0;
	Pixmap pixmap = 0;
	GC gc = nullptr;
	Size2i size;

	void set_atom(const char *p_property, const char *p_value) {
		const Atom value = XInternAtom(display, p_value, False);
		XChangeProperty(display, window, XInternAtom(display, p_property, False), XA_ATOM, 32, PropModeReplace, (const unsigned char *)&value, 1);
	}

public:
	virtual bool create(const Size2i &p_size, const Point2i &p_position, int p_scale) override {
		display = XOpenDisplay(nullptr);
		if (!display) {
			return false;
		}
		const int screen = DefaultScreen(display);
		if (DefaultDepth(display, screen) < 24 || DefaultVisual(display, screen)->red_mask != 0xff0000) {
			return false;
		}

		size = p_size;
		window = XCreateSimpleWindow(display, RootWindow(display, screen), p_position.x, p_position.y, size.x, size.y, 0, 0, 0);
		pixmap = XCreatePixmap(display, window, size.x, size.y, DefaultDepth(display, screen));
		gc = XCreateGC(display, pixmap, 0, nullptr);

		XStoreName(display, window, "Godot HE");
		set_atom("_NET_WM_WINDOW_TYPE", "_NET_WM_WINDOW_TYPE_SPLASH");

		// Window managers that don't know the splash type still have to hide the title bar.
		const long motif_hints[5] = { 2, 0, 0, 0, 0 };
		const Atom motif_property = XInternAtom(display, "_MOTIF_WM_HINTS", False);
		XChangeProperty(display, window, motif_property, motif_property, 32, PropModeReplace, (const unsigned char *)motif_hints, 5);

		XClassHint class_hint;
		char class_instance[] = "Godot_Editor";
		char class_name[] = "Godot";
		class_hint.res_name = class_instance;
		class_hint.res_class = class_name;
		XSetClassHint(display, window, &class_hint);

		XSizeHints *hints = XAllocSizeHints();
		hints->flags = USPosition | PPosition | PSize | PMinSize | PMaxSize;
		hints->x = p_position.x;
		hints->y = p_position.y;
		hints->width = hints->min_width = hints->max_width = size.x;
		hints->height = hints->min_height = hints->max_height = size.y;
		XSetWMNormalHints(display, window, hints);
		XFree(hints);

		// Handling this protocol, even to ignore it, keeps the window manager from killing the editor.
		Atom wm_delete = XInternAtom(display, "WM_DELETE_WINDOW", False);
		XSetWMProtocols(display, window, &wm_delete, 1);
		return true;
	}

	virtual void present(const Vector<uint8_t> &p_pixels) override {
		const int screen = DefaultScreen(display);
		XImage *image = XCreateImage(display, DefaultVisual(display, screen), DefaultDepth(display, screen), ZPixmap, 0, (char *)p_pixels.ptr(), size.x, size.y, 32, 0);
		ERR_FAIL_NULL(image);
		image->byte_order = LSBFirst;
		XPutImage(display, pixmap, gc, image, 0, 0, 0, 0, size.x, size.y);
		image->data = nullptr;
		XDestroyImage(image);

		// As a background, the server repaints it without our help.
		XSetWindowBackgroundPixmap(display, window, pixmap);
		XClearWindow(display, window);
		XMapWindow(display, window);
		XFlush(display);
	}

	virtual void raise() override {
		XEvent event = {};
		event.xclient.type = ClientMessage;
		event.xclient.window = window;
		event.xclient.message_type = XInternAtom(display, "_NET_WM_STATE", False);
		event.xclient.format = 32;
		event.xclient.data.l[0] = 1; // _NET_WM_STATE_ADD
		event.xclient.data.l[1] = XInternAtom(display, "_NET_WM_STATE_ABOVE", False);
		XSendEvent(display, DefaultRootWindow(display), False, SubstructureRedirectMask | SubstructureNotifyMask, &event);
		XFlush(display);
	}

	virtual int get_fd() const override {
		return XConnectionNumber(display);
	}

	virtual bool prepare_wait() override {
		while (XPending(display)) {
			XEvent event;
			XNextEvent(display, &event);
		}
		return true;
	}

	virtual bool finish_wait(bool p_readable) override {
		return true;
	}

	virtual ~SplashWindowX11() override {
		if (!display) {
			return;
		}
		if (window) {
			XFreeGC(display, gc);
			XFreePixmap(display, pixmap);
			XDestroyWindow(display, window);
		}
		XCloseDisplay(display);
	}
};
#endif // X11_ENABLED

#ifdef WAYLAND_ENABLED
class SplashWindowWayland : public SplashWindow {
	struct Buffer {
		struct wl_buffer *buffer = nullptr;
		uint8_t *data = nullptr;
		bool busy = false;
	};

	struct wl_display *display = nullptr;
	struct wl_registry *registry = nullptr;
	struct wl_compositor *compositor = nullptr;
	struct wl_shm *shm = nullptr;
	struct xdg_wm_base *wm_base = nullptr;
	struct zxdg_decoration_manager_v1 *decoration_manager = nullptr;

	struct wl_surface *surface = nullptr;
	struct xdg_surface *shell_surface = nullptr;
	struct xdg_toplevel *toplevel = nullptr;
	struct zxdg_toplevel_decoration_v1 *decoration = nullptr;
	struct wl_callback *frame = nullptr;

	Buffer buffers[2];
	uint8_t *memory = nullptr;
	size_t buffer_size = 0;
	Size2i size;
	bool configured = false;
	Vector<uint8_t> pending;

	static void _registry_global(void *p_data, struct wl_registry *p_registry, uint32_t p_name, const char *p_interface, uint32_t p_version) {
		SplashWindowWayland *self = (SplashWindowWayland *)p_data;
		if (strcmp(p_interface, wl_compositor_interface.name) == 0 && p_version >= 4) {
			self->compositor = (struct wl_compositor *)wl_registry_bind(p_registry, p_name, &wl_compositor_interface, 4);
		} else if (strcmp(p_interface, wl_shm_interface.name) == 0) {
			self->shm = (struct wl_shm *)wl_registry_bind(p_registry, p_name, &wl_shm_interface, 1);
		} else if (strcmp(p_interface, xdg_wm_base_interface.name) == 0) {
			self->wm_base = (struct xdg_wm_base *)wl_registry_bind(p_registry, p_name, &xdg_wm_base_interface, 1);
		} else if (strcmp(p_interface, zxdg_decoration_manager_v1_interface.name) == 0) {
			self->decoration_manager = (struct zxdg_decoration_manager_v1 *)wl_registry_bind(p_registry, p_name, &zxdg_decoration_manager_v1_interface, 1);
		}
	}

	static void _registry_global_remove(void *p_data, struct wl_registry *p_registry, uint32_t p_name) {}

	static void _wm_base_ping(void *p_data, struct xdg_wm_base *p_wm_base, uint32_t p_serial) {
		xdg_wm_base_pong(p_wm_base, p_serial);
	}

	static void _surface_configure(void *p_data, struct xdg_surface *p_surface, uint32_t p_serial) {
		xdg_surface_ack_configure(p_surface, p_serial);
		((SplashWindowWayland *)p_data)->configured = true;
	}

	static void _toplevel_configure(void *p_data, struct xdg_toplevel *p_toplevel, int32_t p_width, int32_t p_height, struct wl_array *p_states) {}
	static void _toplevel_close(void *p_data, struct xdg_toplevel *p_toplevel) {}
	static void _decoration_configure(void *p_data, struct zxdg_toplevel_decoration_v1 *p_decoration, uint32_t p_mode) {}

	static void _buffer_release(void *p_data, struct wl_buffer *p_buffer) {
		((Buffer *)p_data)->busy = false;
	}

	static void _frame_done(void *p_data, struct wl_callback *p_callback, uint32_t p_time) {
		SplashWindowWayland *self = (SplashWindowWayland *)p_data;
		wl_callback_destroy(p_callback);
		self->frame = nullptr;
	}

	static constexpr struct wl_registry_listener registry_listener = { _registry_global, _registry_global_remove };
	static constexpr struct xdg_wm_base_listener wm_base_listener = { _wm_base_ping };
	static constexpr struct xdg_surface_listener surface_listener = { _surface_configure };
	static constexpr struct xdg_toplevel_listener toplevel_listener = { _toplevel_configure, _toplevel_close, nullptr, nullptr };
	static constexpr struct zxdg_toplevel_decoration_v1_listener decoration_listener = { _decoration_configure };
	static constexpr struct wl_buffer_listener buffer_listener = { _buffer_release };
	static constexpr struct wl_callback_listener frame_listener = { _frame_done };

	bool create_buffers() {
		const int stride = size.x * 4;
		buffer_size = size_t(stride) * size.y;
		const size_t total_size = buffer_size * std_size(buffers);

		CharString path = OS::get_singleton()->get_environment("XDG_RUNTIME_DIR").path_join("godot-splash-XXXXXX").utf8();
		const int fd = mkostemp(path.ptrw(), O_CLOEXEC);
		if (fd < 0) {
			return false;
		}
		unlink(path.get_data());

		void *mapped = MAP_FAILED;
		if (ftruncate(fd, total_size) == 0) {
			mapped = mmap(nullptr, total_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		}
		if (mapped == MAP_FAILED) {
			::close(fd);
			return false;
		}
		memory = (uint8_t *)mapped;

		struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, total_size);
		for (size_t i = 0; i < std_size(buffers); i++) {
			buffers[i].data = memory + buffer_size * i;
			buffers[i].buffer = wl_shm_pool_create_buffer(pool, buffer_size * i, size.x, size.y, stride, WL_SHM_FORMAT_XRGB8888);
			wl_buffer_add_listener(buffers[i].buffer, &buffer_listener, &buffers[i]);
		}
		wl_shm_pool_destroy(pool);
		::close(fd);
		return true;
	}

	void commit_pending() {
		// Without frame callbacks the window is not visible, so only the last pixels matter.
		if (!configured || frame || pending.is_empty()) {
			return;
		}
		for (Buffer &buffer : buffers) {
			if (buffer.busy) {
				continue;
			}
			memcpy(buffer.data, pending.ptr(), MIN(buffer_size, size_t(pending.size())));
			pending.clear();
			buffer.busy = true;
			frame = wl_surface_frame(surface);
			wl_callback_add_listener(frame, &frame_listener, this);
			wl_surface_attach(surface, buffer.buffer, 0, 0);
			wl_surface_damage_buffer(surface, 0, 0, size.x, size.y);
			wl_surface_commit(surface);
			return;
		}
	}

public:
	virtual bool create(const Size2i &p_size, const Point2i &p_position, int p_scale) override {
		display = wl_display_connect(nullptr);
		if (!display) {
			return false;
		}
		registry = wl_display_get_registry(display);
		wl_registry_add_listener(registry, &registry_listener, this);
		if (wl_display_roundtrip(display) < 0 || !compositor || !shm || !wm_base) {
			return false;
		}
		xdg_wm_base_add_listener(wm_base, &wm_base_listener, this);

		size = p_size;
		if (!create_buffers()) {
			return false;
		}

		surface = wl_compositor_create_surface(compositor);
		wl_surface_set_buffer_scale(surface, p_scale);
		struct wl_region *region = wl_compositor_create_region(compositor);
		wl_region_add(region, 0, 0, size.x / p_scale, size.y / p_scale);
		wl_surface_set_opaque_region(surface, region);
		wl_region_destroy(region);

		shell_surface = xdg_wm_base_get_xdg_surface(wm_base, surface);
		xdg_surface_add_listener(shell_surface, &surface_listener, this);
		toplevel = xdg_surface_get_toplevel(shell_surface);
		xdg_toplevel_add_listener(toplevel, &toplevel_listener, this);
		xdg_toplevel_set_title(toplevel, "Godot HE");
		xdg_toplevel_set_app_id(toplevel, "org.godotengine.Editor");
		// A fixed size also makes tiling compositors float it.
		xdg_toplevel_set_min_size(toplevel, size.x / p_scale, size.y / p_scale);
		xdg_toplevel_set_max_size(toplevel, size.x / p_scale, size.y / p_scale);
		if (decoration_manager) {
			decoration = zxdg_decoration_manager_v1_get_toplevel_decoration(decoration_manager, toplevel);
			zxdg_toplevel_decoration_v1_add_listener(decoration, &decoration_listener, this);
			zxdg_toplevel_decoration_v1_set_mode(decoration, ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE);
		}
		wl_surface_commit(surface);
		return true;
	}

	virtual void present(const Vector<uint8_t> &p_pixels) override {
		pending = p_pixels;
		commit_pending();
	}

	virtual int get_fd() const override {
		return wl_display_get_fd(display);
	}

	virtual bool prepare_wait() override {
		while (wl_display_prepare_read(display) != 0) {
			if (wl_display_dispatch_pending(display) < 0) {
				return false;
			}
		}
		commit_pending();
		wl_display_flush(display);
		return true;
	}

	virtual bool finish_wait(bool p_readable) override {
		if (p_readable) {
			wl_display_read_events(display);
		} else {
			wl_display_cancel_read(display);
		}
		return wl_display_dispatch_pending(display) >= 0;
	}

	virtual ~SplashWindowWayland() override {
		if (!display) {
			return;
		}
		if (frame) {
			wl_callback_destroy(frame);
		}
		if (decoration) {
			zxdg_toplevel_decoration_v1_destroy(decoration);
		}
		if (toplevel) {
			xdg_toplevel_destroy(toplevel);
		}
		if (shell_surface) {
			xdg_surface_destroy(shell_surface);
		}
		if (surface) {
			wl_surface_destroy(surface);
		}
		for (Buffer &buffer : buffers) {
			if (buffer.buffer) {
				wl_buffer_destroy(buffer.buffer);
			}
		}
		if (memory) {
			munmap(memory, buffer_size * std_size(buffers));
		}
		if (decoration_manager) {
			zxdg_decoration_manager_v1_destroy(decoration_manager);
		}
		if (wm_base) {
			xdg_wm_base_destroy(wm_base);
		}
		if (shm) {
			wl_shm_destroy(shm);
		}
		if (compositor) {
			wl_compositor_destroy(compositor);
		}
		wl_registry_destroy(registry);
		wl_display_disconnect(display);
	}
};
#endif // WAYLAND_ENABLED

} // namespace

SplashWindow *SplashWindow::create_for_display_server() {
#ifdef X11_ENABLED
	if (DisplayServer::get_singleton()->get_name() == "X11") {
		return memnew(SplashWindowX11);
	}
#endif
#ifdef WAYLAND_ENABLED
	if (DisplayServer::get_singleton()->get_name() == "Wayland") {
		return memnew(SplashWindowWayland);
	}
#endif
	return nullptr;
}

void SplashWindow::uncloak_windows() {
	DisplayServer *ds = DisplayServer::get_singleton();
#ifdef X11_ENABLED
	if (ds->get_name() == "X11") {
		static_cast<DisplayServerX11 *>(ds)->uncloak_windows();
	}
#endif
#ifdef WAYLAND_ENABLED
	if (ds->get_name() == "Wayland") {
		static_cast<DisplayServerWayland *>(ds)->uncloak_windows();
	}
#endif
}

bool SplashWindow::is_main_window_shown() {
#ifdef WAYLAND_ENABLED
	const DisplayServer *ds = DisplayServer::get_singleton();
	if (ds->get_name() == "Wayland") {
		return static_cast<const DisplayServerWayland *>(ds)->is_main_window_shown();
	}
#endif
	return true;
}

void SplashWindow::uncloak_subwindows() {
#ifdef WAYLAND_ENABLED
	DisplayServer *ds = DisplayServer::get_singleton();
	if (ds->get_name() == "Wayland") {
		static_cast<DisplayServerWayland *>(ds)->uncloak_subwindows();
	}
#endif
}
