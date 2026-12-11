/**************************************************************************/
/*  window_fade_windows.cpp                                               */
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

#include "window_fade_windows.h"

#include <dwmapi.h>

namespace {

constexpr UINT_PTR FADE_TIMER = 0x4845;
constexpr ULONGLONG FADE_IN_MSEC = 140;
constexpr ULONGLONG FADE_OUT_MSEC = 110;
constexpr const wchar_t *START_PROPERTY = L"GodotHEFadeStart";
constexpr const wchar_t *SNAPSHOT_PROPERTY = L"GodotHEFadeSnapshot";
constexpr const wchar_t *SNAPSHOT_CLASS = L"GodotHEFadeSnapshot";

bool animations_enabled() {
	BOOL enabled = TRUE;
	SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0);
	return enabled;
}

float progress(HWND p_window, ULONGLONG p_duration) {
	const ULONGLONG start = (ULONGLONG)GetPropW(p_window, START_PROPERTY);
	const float linear = float(GetTickCount64() - start) / p_duration;
	// Ease out.
	return linear >= 1.0f ? 1.0f : 1.0f - (1.0f - linear) * (1.0f - linear);
}

void CALLBACK fade_in_step(HWND p_window, UINT, UINT_PTR p_timer, DWORD) {
	const float value = progress(p_window, FADE_IN_MSEC);
	if (value < 1.0f) {
		SetLayeredWindowAttributes(p_window, 0, BYTE(value * 255), LWA_ALPHA);
		return;
	}
	KillTimer(p_window, p_timer);
	RemovePropW(p_window, START_PROPERTY);
	SetWindowLongPtrW(p_window, GWL_EXSTYLE, GetWindowLongPtrW(p_window, GWL_EXSTYLE) & ~WS_EX_LAYERED);
}

void CALLBACK fade_out_step(HWND p_window, UINT, UINT_PTR, DWORD) {
	const float value = progress(p_window, FADE_OUT_MSEC);
	if (value < 1.0f) {
		SetLayeredWindowAttributes(p_window, 0, BYTE((1.0f - value) * 255), LWA_ALPHA);
		return;
	}
	DestroyWindow(p_window);
}

LRESULT CALLBACK snapshot_proc(HWND p_window, UINT p_message, WPARAM p_wparam, LPARAM p_lparam) {
	HBITMAP bitmap = (HBITMAP)GetPropW(p_window, SNAPSHOT_PROPERTY);
	if (p_message == WM_PAINT && bitmap) {
		PAINTSTRUCT ps;
		HDC dc = BeginPaint(p_window, &ps);
		HDC memory = CreateCompatibleDC(dc);
		HGDIOBJ previous = SelectObject(memory, bitmap);
		BITMAP info = {};
		GetObjectW(bitmap, sizeof(info), &info);
		BitBlt(dc, 0, 0, info.bmWidth, info.bmHeight, memory, 0, 0, SRCCOPY);
		SelectObject(memory, previous);
		DeleteDC(memory);
		EndPaint(p_window, &ps);
		return 0;
	}
	if (p_message == WM_DESTROY && bitmap) {
		RemovePropW(p_window, SNAPSHOT_PROPERTY);
		RemovePropW(p_window, START_PROPERTY);
		DeleteObject(bitmap);
	}
	return DefWindowProcW(p_window, p_message, p_wparam, p_lparam);
}

} // namespace

void WindowFadeWindows::fade_in(HWND p_window) {
	if (!animations_enabled()) {
		return;
	}
	SetWindowLongPtrW(p_window, GWL_EXSTYLE, GetWindowLongPtrW(p_window, GWL_EXSTYLE) | WS_EX_LAYERED);
	SetLayeredWindowAttributes(p_window, 0, 0, LWA_ALPHA);
	SetPropW(p_window, START_PROPERTY, (HANDLE)GetTickCount64());
	SetTimer(p_window, FADE_TIMER, USER_TIMER_MINIMUM, fade_in_step);
}

void WindowFadeWindows::fade_out_snapshot(HWND p_window, HWND p_owner) {
	RECT rect = {};
	if (!animations_enabled() || !IsWindowVisible(p_window) || IsIconic(p_window) || !GetWindowRect(p_window, &rect)) {
		return;
	}
	const int width = rect.right - rect.left;
	const int height = rect.bottom - rect.top;

	HDC screen = GetDC(nullptr);
	HDC memory = CreateCompatibleDC(screen);
	HBITMAP bitmap = CreateCompatibleBitmap(screen, width, height);
	HGDIOBJ previous = SelectObject(memory, bitmap);
	// PW_RENDERFULLCONTENT, required to capture GPU rendered windows.
	const BOOL captured = PrintWindow(p_window, memory, 2);
	SelectObject(memory, previous);
	DeleteDC(memory);
	ReleaseDC(nullptr, screen);

	WNDCLASSW window_class = {};
	window_class.lpfnWndProc = snapshot_proc;
	window_class.hInstance = GetModuleHandle(nullptr);
	window_class.lpszClassName = SNAPSHOT_CLASS;
	RegisterClassW(&window_class); // Fails harmlessly after the first time.

	HWND snapshot = captured ? CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, SNAPSHOT_CLASS, L"", WS_POPUP, rect.left, rect.top, width, height, p_owner, nullptr, window_class.hInstance, nullptr) : nullptr;
	if (!snapshot) {
		DeleteObject(bitmap);
		return;
	}

	// Same corners as the window it replaces: DWMWA_WINDOW_CORNER_PREFERENCE, square if it fills the screen.
	MONITORINFO monitor = {};
	monitor.cbSize = sizeof(monitor);
	GetMonitorInfoW(MonitorFromWindow(p_window, MONITOR_DEFAULTTONEAREST), &monitor);
	const bool fills_screen = width >= monitor.rcWork.right - monitor.rcWork.left - 4 && height >= monitor.rcWork.bottom - monitor.rcWork.top - 4;
	const DWORD corners = fills_screen ? 1 : 2;
	DwmSetWindowAttribute(snapshot, 33, &corners, sizeof(corners));
	SetPropW(snapshot, SNAPSHOT_PROPERTY, bitmap);
	SetPropW(snapshot, START_PROPERTY, (HANDLE)GetTickCount64());
	SetLayeredWindowAttributes(snapshot, 0, 255, LWA_ALPHA);
	// DWMWA_TRANSITIONS_FORCEDISABLED, the fade is the only animation.
	const BOOL no_transitions = TRUE;
	DwmSetWindowAttribute(snapshot, 3, &no_transitions, sizeof(no_transitions));
	ShowWindow(snapshot, SW_SHOWNOACTIVATE);
	UpdateWindow(snapshot);
	// The snapshot has to be on screen before the original window goes away, or it blinks.
	DwmFlush();
	SetTimer(snapshot, FADE_TIMER, USER_TIMER_MINIMUM, fade_out_step);
}
