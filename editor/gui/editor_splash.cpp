/**************************************************************************/
/*  editor_splash.cpp                                                     */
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

#include "editor_splash.h"

#ifdef WINDOWS_ENABLED

#include "core/os/mutex.h"
#include "core/os/semaphore.h"
#include "core/os/thread.h"
#include "servers/display/display_server.h"

#include <windows.h>

#include <dwmapi.h>

namespace {

constexpr int SPLASH_WIDTH = 720;
constexpr int SPLASH_HEIGHT = 370;
constexpr int ART_HEIGHT = 300;
// Give up and show the editor if loading stops reporting progress.
constexpr uint64_t TIMEOUT_MSEC = 120000;

struct Splash {
	Thread thread;
	Semaphore ready;
	Mutex mutex;
	HWND window = nullptr;
	HWND main_window = nullptr;
	Vector<uint8_t> pixels;
	Size2i size;
	float scale = 1.0;
	String title;
	String project;
	String status;
	uint64_t last_activity = 0;
};

Splash *splash = nullptr;

void set_cloaked(HWND p_window, bool p_cloaked) {
	BOOL cloaked = p_cloaked;
	DwmSetWindowAttribute(p_window, DWMWA_CLOAK, &cloaked, sizeof(cloaked));
}

void draw_line(HDC p_dc, const String &p_text, int p_y, int p_size, bool p_bold, COLORREF p_color) {
	HFONT font = CreateFontW(-int(p_size * splash->scale), 0, 0, 0, p_bold ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
	HGDIOBJ previous = SelectObject(p_dc, font);
	SetTextColor(p_dc, p_color);
	RECT rect = { int(14 * splash->scale), int(p_y * splash->scale), splash->size.x - int(80 * splash->scale), splash->size.y };
	const Char16String text = p_text.utf16();
	DrawTextW(p_dc, (LPCWSTR)text.get_data(), -1, &rect, DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
	SelectObject(p_dc, previous);
	DeleteObject(font);
}

void paint(HWND p_window) {
	PAINTSTRUCT ps;
	HDC window_dc = BeginPaint(p_window, &ps);
	HDC dc = CreateCompatibleDC(window_dc);
	HBITMAP bitmap = CreateCompatibleBitmap(window_dc, splash->size.x, splash->size.y);
	HGDIOBJ previous = SelectObject(dc, bitmap);

	BITMAPINFO info = {};
	info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	info.bmiHeader.biWidth = splash->size.x;
	info.bmiHeader.biHeight = -splash->size.y;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	info.bmiHeader.biCompression = BI_RGB;
	SetDIBitsToDevice(dc, 0, 0, splash->size.x, splash->size.y, 0, 0, 0, splash->size.y, splash->pixels.ptr(), &info, DIB_RGB_COLORS);

	SetBkMode(dc, TRANSPARENT);
	{
		MutexLock lock(splash->mutex);
		draw_line(dc, splash->title, ART_HEIGHT + 8, 17, true, RGB(240, 240, 240));
		draw_line(dc, splash->project, ART_HEIGHT + 30, 13, false, RGB(190, 190, 195));
		draw_line(dc, splash->status, ART_HEIGHT + 48, 12, false, RGB(130, 130, 138));
	}

	BitBlt(window_dc, 0, 0, splash->size.x, splash->size.y, dc, 0, 0, SRCCOPY);
	SelectObject(dc, previous);
	DeleteObject(bitmap);
	DeleteDC(dc);
	EndPaint(p_window, &ps);
}

LRESULT CALLBACK splash_proc(HWND p_window, UINT p_message, WPARAM p_wparam, LPARAM p_lparam) {
	switch (p_message) {
		case WM_PAINT: {
			paint(p_window);
			return 0;
		}
		case WM_TIMER: {
			uint64_t idle = 0;
			{
				MutexLock lock(splash->mutex);
				idle = GetTickCount64() - splash->last_activity;
			}
			if (idle > TIMEOUT_MSEC) {
				set_cloaked(splash->main_window, false);
				DestroyWindow(p_window);
			}
			return 0;
		}
		case WM_DESTROY: {
			PostQuitMessage(0);
			return 0;
		}
	}
	return DefWindowProcW(p_window, p_message, p_wparam, p_lparam);
}

void splash_thread(void *) {
	WNDCLASSW window_class = {};
	window_class.lpfnWndProc = splash_proc;
	window_class.hInstance = GetModuleHandle(nullptr);
	window_class.hCursor = LoadCursor(nullptr, IDC_APPSTARTING);
	window_class.lpszClassName = L"GodotHESplash";
	RegisterClassW(&window_class);

	MONITORINFO monitor = {};
	monitor.cbSize = sizeof(monitor);
	GetMonitorInfoW(MonitorFromWindow(splash->main_window, MONITOR_DEFAULTTOPRIMARY), &monitor);
	const RECT &area = monitor.rcWork;
	const int x = (area.left + area.right - splash->size.x) / 2;
	const int y = (area.top + area.bottom - splash->size.y) / 2;
	splash->window = CreateWindowExW(WS_EX_APPWINDOW, window_class.lpszClassName, L"Godot HE", WS_POPUP | WS_VISIBLE, x, y, splash->size.x, splash->size.y, nullptr, nullptr, window_class.hInstance, nullptr);
	if (splash->window) {
		SetForegroundWindow(splash->window);
		SetTimer(splash->window, 1, 1000, nullptr);
		UpdateWindow(splash->window);
	}
	splash->ready.post();

	MSG message;
	while (splash->window && GetMessageW(&message, nullptr, 0, 0) > 0) {
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
	UnregisterClassW(window_class.lpszClassName, window_class.hInstance);
}

} // namespace

void EditorSplash::show(const Ref<Image> &p_art, const Ref<Image> &p_icon, const String &p_title, const String &p_project) {
	ERR_FAIL_COND(splash);
	ERR_FAIL_COND(p_art.is_null() || p_art->is_empty());

	splash = memnew(Splash);
	DisplayServer *ds = DisplayServer::get_singleton();
	splash->scale = MAX(1.0, ds->screen_get_dpi() / 96.0);
	splash->size = Size2i(SPLASH_WIDTH * splash->scale, SPLASH_HEIGHT * splash->scale);
	splash->title = p_title;
	splash->project = p_project;
	splash->status = "Loading...";
	splash->last_activity = GetTickCount64();
	splash->main_window = (HWND)ds->window_get_native_handle(DisplayServerEnums::WINDOW_HANDLE);

	Ref<Image> canvas = Image::create_empty(splash->size.x, splash->size.y, false, Image::FORMAT_RGBA8);
	canvas->fill(Color(0.063, 0.063, 0.071));

	// Scale the art to cover its area, cropping what does not fit.
	const Size2i art_area = Size2i(splash->size.x, ART_HEIGHT * splash->scale);
	Ref<Image> art = p_art->duplicate();
	art->convert(Image::FORMAT_RGBA8);
	const float cover = MAX(art_area.x / float(art->get_width()), art_area.y / float(art->get_height()));
	art->resize(MAX(art_area.x, int(Math::ceil(art->get_width() * cover))), MAX(art_area.y, int(Math::ceil(art->get_height() * cover))), Image::INTERPOLATE_LANCZOS);
	canvas->blit_rect(art, Rect2i((art->get_size() - art_area) / 2, art_area), Point2i());

	Ref<Image> icon = p_icon->duplicate();
	icon->convert(Image::FORMAT_RGBA8);
	const int icon_size = 46 * splash->scale;
	icon->resize(icon_size, icon_size, Image::INTERPOLATE_LANCZOS);
	const int margin = (splash->size.y - art_area.y - icon_size) / 2;
	canvas->blend_rect(icon, Rect2i(0, 0, icon_size, icon_size), Point2i(splash->size.x - icon_size - margin, art_area.y + margin));

	// GDI expects BGRA.
	splash->pixels = canvas->get_data();
	uint8_t *pixels = splash->pixels.ptrw();
	for (int i = 0; i + 3 < splash->pixels.size(); i += 4) {
		SWAP(pixels[i], pixels[i + 2]);
	}

	set_cloaked(splash->main_window, true);
	splash->thread.start(splash_thread, nullptr);
	splash->ready.wait();
	if (!splash->window) {
		close();
	}
}

void EditorSplash::set_status(const String &p_status) {
	if (!splash) {
		return;
	}
	{
		MutexLock lock(splash->mutex);
		splash->status = p_status;
		splash->last_activity = GetTickCount64();
	}
	InvalidateRect(splash->window, nullptr, FALSE);
}

bool EditorSplash::is_active() {
	return splash && IsWindow(splash->window);
}

void EditorSplash::close() {
	if (!splash) {
		return;
	}
	set_cloaked(splash->main_window, false);
	if (IsWindow(splash->window)) {
		SetForegroundWindow(splash->main_window);
		PostMessageW(splash->window, WM_CLOSE, 0, 0);
	}
	splash->thread.wait_to_finish();
	memdelete(splash);
	splash = nullptr;
}

// See platform/macos/editor/editor_splash_macos.mm and platform/linuxbsd/editor/editor_splash_linuxbsd.cpp.
#elif !defined(MACOS_ENABLED) && !defined(LINUXBSD_ENABLED)

void EditorSplash::show(const Ref<Image> &p_art, const Ref<Image> &p_icon, const String &p_title, const String &p_project) {}
void EditorSplash::set_status(const String &p_status) {}
bool EditorSplash::is_active() {
	return false;
}
void EditorSplash::close() {}

#endif // WINDOWS_ENABLED
