/**************************************************************************/
/*  editor_splash_linuxbsd.cpp                                            */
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

#include "core/object/callable_mp.h"
#include "core/os/mutex.h"
#include "core/os/os.h"
#include "core/os/thread.h"
#include "editor/gui/editor_splash.h"
#include "editor/themes/builtin_fonts.gen.h"
#include "main/main.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "servers/display/display_server.h"
#include "servers/rendering/rendering_server.h"
#include "servers/text/text_server.h"

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

namespace {

constexpr int SPLASH_WIDTH = 720;
constexpr int SPLASH_HEIGHT = 370;
constexpr int ART_HEIGHT = 300;
// Give up and show the editor if loading stops reporting progress.
constexpr uint64_t TIMEOUT_MSEC = 120000;
// The splash covers the main window until it has drawn its first frames.
constexpr uint64_t CLOSE_MIN_MSEC = 150;
constexpr uint64_t CLOSE_MAX_MSEC = 10000;

struct Splash {
	Thread thread;
	SplashWindow *window = nullptr;
	int wake_pipe[2] = { -1, -1 };

	Mutex mutex;
	Vector<uint8_t> pixels;
	bool pixels_changed = false;
	uint64_t last_activity = 0;
	uint64_t closing_since = 0; // 0 while loading.
	bool quit = false;
	SafeFlag finished;

	// Only used by the main thread.
	Ref<Image> background;
	Ref<TextServer> text_server;
	TypedArray<RID> title_fonts;
	TypedArray<RID> fonts;
	float scale = 1.0;
	bool closing = false;
	int frames_drawn = 0; // Since the main window is visible.
};

Splash *splash = nullptr;

void wake_thread() {
	const char byte = 0;
	// The pipe being full also wakes it.
	[[maybe_unused]] const ssize_t written = write(splash->wake_pipe[1], &byte, 1);
}

void splash_thread(void *) {
	Thread::set_name("Editor splash");

	bool timed_out = false;
	bool raised = false;
	while (true) {
		Vector<uint8_t> pixels;
		bool raise = false;
		{
			MutexLock lock(splash->mutex);
			const uint64_t now = OS::get_singleton()->get_ticks_msec();
			timed_out = !splash->closing_since && now - splash->last_activity > TIMEOUT_MSEC;
			if (splash->quit || timed_out || (splash->closing_since && now - splash->closing_since > CLOSE_MAX_MSEC)) {
				break;
			}
			raise = splash->closing_since && !raised;
			if (splash->pixels_changed) {
				splash->pixels_changed = false;
				pixels = splash->pixels;
			}
		}
		if (!pixels.is_empty()) {
			splash->window->present(pixels);
		}
		if (raise) {
			raised = true;
			splash->window->raise();
		}

		if (!splash->window->prepare_wait()) {
			break;
		}
		struct pollfd fds[2] = {
			{ splash->window->get_fd(), POLLIN, 0 },
			{ splash->wake_pipe[0], POLLIN, 0 },
		};
		poll(fds, 2, 1000);
		if (fds[1].revents & POLLIN) {
			char bytes[64];
			while (read(splash->wake_pipe[0], bytes, sizeof(bytes)) > 0) {
			}
		}
		if (!splash->window->finish_wait(fds[0].revents & POLLIN) || (fds[0].revents & (POLLERR | POLLHUP))) {
			break;
		}
	}

	memdelete(splash->window);
	splash->window = nullptr;
	splash->finished.set();
	if (timed_out) {
		callable_mp_static(&EditorSplash::close).call_deferred();
	}
}

Ref<TextServer> find_text_server() {
	// The primary one is not selected yet.
	Ref<TextServer> found;
	for (int i = 0; i < TextServerManager::get_singleton()->get_interface_count(); i++) {
		const Ref<TextServer> interface = TextServerManager::get_singleton()->get_interface(i);
		if (interface->has_feature(TextServer::FEATURE_SHAPING)) {
			return interface;
		}
		if (interface->has_feature(TextServer::FEATURE_SIMPLE_LAYOUT)) {
			found = interface;
		}
	}
	return found;
}

void add_font(TypedArray<RID> &r_fonts, const uint8_t *p_data, size_t p_size) {
	const RID font = splash->text_server->create_font();
	splash->text_server->font_set_data_ptr(font, p_data, p_size);
	splash->text_server->font_set_antialiasing(font, TextServer::FONT_ANTIALIASING_GRAY);
	splash->text_server->font_set_hinting(font, TextServer::HINTING_NONE);
	splash->text_server->font_set_subpixel_positioning(font, TextServer::SUBPIXEL_POSITIONING_ONE_QUARTER);
	r_fonts.push_back(font);
}

void draw_glyph(const Ref<Image> &p_canvas, const Glyph &p_glyph, const Vector2 &p_position, const Color &p_color) {
	if (!p_glyph.font_rid.is_valid() || p_glyph.index == 0) {
		return;
	}
	const TextServer *ts = splash->text_server.ptr();
	const float x = p_position.x + 0.125;
	const int64_t index = p_glyph.index | (int64_t((x - Math::floor(x)) * 4) << 27);
	const Vector2i font_size = Vector2i(p_glyph.font_size, 0);
	const int64_t texture_index = ts->font_get_glyph_texture_idx(p_glyph.font_rid, font_size, index);
	if (texture_index < 0) {
		return;
	}
	const Ref<Image> texture = ts->font_get_texture_image(p_glyph.font_rid, font_size, texture_index);
	ERR_FAIL_COND(texture.is_null());

	const Rect2i source = ts->font_get_glyph_uv_rect(p_glyph.font_rid, font_size, index);
	const Vector2 offset = ts->font_get_glyph_offset(p_glyph.font_rid, font_size, index);
	const Point2i target = Point2i(Math::floor(x), Math::floor(p_position.y + 0.5)) + Point2i(offset.floor());
	const Rect2i canvas_rect = Rect2i(Point2i(), p_canvas->get_size());
	for (int j = 0; j < source.size.y; j++) {
		for (int i = 0; i < source.size.x; i++) {
			const Point2i point = target + Point2i(i, j);
			if (!canvas_rect.has_point(point)) {
				continue;
			}
			const float alpha = texture->get_pixelv(source.position + Point2i(i, j)).a;
			if (alpha > 0) {
				p_canvas->set_pixelv(point, p_canvas->get_pixelv(point).lerp(p_color, alpha));
			}
		}
	}
}

void draw_line(const Ref<Image> &p_canvas, const String &p_text, const TypedArray<RID> &p_fonts, int p_y, int p_size, const Color &p_color) {
	if (splash->text_server.is_null() || p_text.is_empty()) {
		return;
	}
	TextServer *ts = splash->text_server.ptr();
	const float max_width = (SPLASH_WIDTH - 94) * splash->scale;
	const RID line = ts->create_shaped_text();

	String text = p_text;
	int length = p_text.length();
	while (true) {
		ts->shaped_text_clear(line);
		ts->shaped_text_add_string(line, text, p_fonts, Math::round(p_size * splash->scale));
		ts->shaped_text_shape(line);
		const float width = ts->shaped_text_get_width(line);
		if (width <= max_width || length <= 1) {
			break;
		}
		length = CLAMP(int(length * max_width / width), 1, length - 1);
		text = p_text.left(length) + String::utf8("…");
	}

	Vector2 position = Vector2(14 * splash->scale, p_y * splash->scale + ts->shaped_text_get_ascent(line));
	const Glyph *glyphs = ts->shaped_text_get_glyphs(line);
	const int glyph_count = ts->shaped_text_get_glyph_count(line);
	for (int i = 0; i < glyph_count; i++) {
		for (int j = 0; j < glyphs[i].repeat; j++) {
			draw_glyph(p_canvas, glyphs[i], position + Vector2(glyphs[i].x_off, glyphs[i].y_off), p_color);
			position.x += glyphs[i].advance;
		}
	}
	ts->free_rid(line);
}

void update_pixels(const String &p_status) {
	const Ref<Image> canvas = splash->background->duplicate();
	draw_line(canvas, p_status, splash->fonts, ART_HEIGHT + 47, 12, Color(0.51, 0.51, 0.54));

	Vector<uint8_t> pixels = canvas->get_data();
	uint8_t *ptr = pixels.ptrw();
	for (int64_t i = 0; i + 3 < pixels.size(); i += 4) {
		SWAP(ptr[i], ptr[i + 2]);
	}

	MutexLock lock(splash->mutex);
	splash->pixels = pixels;
	splash->pixels_changed = true;
	splash->last_activity = OS::get_singleton()->get_ticks_msec();
}

void frame_drawn();

void destroy_splash() {
	if (!splash->closing) {
		SplashWindow::uncloak_windows();
	}
	SplashWindow::uncloak_subwindows();

	const Callable callback = callable_mp_static(&frame_drawn);
	RenderingServer *rs = RenderingServer::get_singleton();
	if (rs && rs->is_connected("frame_post_draw", callback)) {
		rs->disconnect("frame_post_draw", callback);
	}
	if (splash->thread.is_started()) {
		{
			MutexLock lock(splash->mutex);
			splash->quit = true;
		}
		wake_thread();
		splash->thread.wait_to_finish();
	}
	if (splash->window) {
		memdelete(splash->window);
	}
	for (int fd : splash->wake_pipe) {
		if (fd >= 0) {
			::close(fd);
		}
	}
	if (splash->text_server.is_valid()) {
		splash->title_fonts.append_array(splash->fonts);
		for (const Variant &font : splash->title_fonts) {
			splash->text_server->free_rid(font);
		}
	}
	memdelete(splash);
	splash = nullptr;
}

void frame_drawn() {
	if (!splash) {
		return;
	}
	if (splash->frames_drawn > 0 || splash->finished.is_set() || SplashWindow::is_main_window_shown()) {
		splash->frames_drawn++;
	}
	if (splash->frames_drawn == 1) {
		SplashWindow::uncloak_subwindows();
	}
	if (splash->frames_drawn >= 2 && OS::get_singleton()->get_ticks_msec() - splash->closing_since >= CLOSE_MIN_MSEC) {
		destroy_splash();
	} else {
		Main::force_redraw();
	}
}

} // namespace

void EditorSplash::show(const Ref<Image> &p_art, const Ref<Image> &p_icon, const String &p_title, const String &p_project) {
	ERR_FAIL_COND(splash);
	if (p_art.is_null() || p_art->is_empty()) {
		SplashWindow::uncloak_windows();
		SplashWindow::uncloak_subwindows();
		ERR_FAIL_MSG("Can't show the editor splash without artwork.");
	}

	DisplayServer *ds = DisplayServer::get_singleton();
	splash = memnew(Splash);
	splash->window = SplashWindow::create_for_display_server();

	splash->scale = MAX(1.0, ds->screen_get_max_scale());
	int buffer_scale = 1;
	if (ds->get_name() == "Wayland") {
		buffer_scale = Math::ceil(splash->scale);
		splash->scale = buffer_scale;
	}
	const Size2i size = Size2i(SPLASH_WIDTH * splash->scale, SPLASH_HEIGHT * splash->scale);
	const Rect2i area = ds->screen_get_usable_rect(ds->window_get_current_screen());

	if (!splash->window || pipe2(splash->wake_pipe, O_CLOEXEC | O_NONBLOCK) != 0 || !splash->window->create(size, area.position + (area.size - size) / 2, buffer_scale)) {
		destroy_splash();
		WARN_PRINT("Can't create the editor splash.");
		return;
	}

	splash->background = Image::create_empty(size.x, size.y, false, Image::FORMAT_RGBA8);
	splash->background->fill(Color(0.063, 0.063, 0.071));

	// Scale the art to cover its area, cropping what does not fit.
	const Size2i art_area = Size2i(size.x, ART_HEIGHT * splash->scale);
	const Ref<Image> art = p_art->duplicate();
	art->convert(Image::FORMAT_RGBA8);
	const float cover = MAX(art_area.x / float(art->get_width()), art_area.y / float(art->get_height()));
	art->resize(MAX(art_area.x, int(Math::ceil(art->get_width() * cover))), MAX(art_area.y, int(Math::ceil(art->get_height() * cover))), Image::INTERPOLATE_LANCZOS);
	splash->background->blit_rect(art, Rect2i((art->get_size() - art_area) / 2, art_area), Point2i());

	const Ref<Image> icon = p_icon->duplicate();
	icon->convert(Image::FORMAT_RGBA8);
	const int icon_size = 46 * splash->scale;
	icon->resize(icon_size, icon_size, Image::INTERPOLATE_LANCZOS);
	const int margin = (size.y - art_area.y - icon_size) / 2;
	splash->background->blend_rect(icon, Rect2i(0, 0, icon_size, icon_size), Point2i(size.x - icon_size - margin, art_area.y + margin));

	splash->text_server = find_text_server();
	if (splash->text_server.is_valid()) {
		add_font(splash->title_fonts, _font_Inter_Bold, _font_Inter_Bold_size);
#define ADD_FONT(m_name) add_font(splash->fonts, _font_##m_name, _font_##m_name##_size)
		ADD_FONT(Inter_Regular);
		ADD_FONT(Vazirmatn_Regular);
		ADD_FONT(NotoSansBengali_Regular);
		ADD_FONT(NotoSansDevanagari_Regular);
		ADD_FONT(NotoSansGeorgian_Regular);
		ADD_FONT(NotoSansHebrew_Regular);
		ADD_FONT(NotoSansMalayalamUI_Regular);
		ADD_FONT(NotoSansOriya_Regular);
		ADD_FONT(NotoSansSinhala_Regular);
		ADD_FONT(NotoSansTamilUI_Regular);
		ADD_FONT(NotoSansTeluguUI_Regular);
		ADD_FONT(NotoSansThai_Regular);
		ADD_FONT(DroidSansFallback);
		ADD_FONT(DroidSansJapanese);
#undef ADD_FONT
	}

	draw_line(splash->background, p_title, splash->title_fonts, ART_HEIGHT + 7, 16, Color(0.94, 0.94, 0.94));
	draw_line(splash->background, p_project, splash->fonts, ART_HEIGHT + 29, 13, Color(0.75, 0.75, 0.76));
	update_pixels("Loading...");
	splash->thread.start(splash_thread, nullptr);
}

void EditorSplash::set_status(const String &p_status) {
	if (!Thread::is_main_thread() || !is_active()) {
		return;
	}
	update_pixels(p_status);
	wake_thread();
}

bool EditorSplash::is_active() {
	return splash && !splash->closing && !splash->finished.is_set();
}

void EditorSplash::close() {
	if (!splash) {
		return;
	}

	// Without a scene tree the editor is quitting, so there will be no more frames.
	const SceneTree *tree = SceneTree::get_singleton();
	if (splash->closing || !tree || !tree->get_root()) {
		destroy_splash();
		return;
	}

	splash->closing = true;
	{
		MutexLock lock(splash->mutex);
		splash->closing_since = OS::get_singleton()->get_ticks_msec();
	}
	wake_thread();
	SplashWindow::uncloak_windows();
	RenderingServer::get_singleton()->connect("frame_post_draw", callable_mp_static(&frame_drawn));
	Main::force_redraw();
}
