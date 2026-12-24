/**************************************************************************/
/*  splash_window_linuxbsd.h                                              */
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

#pragma once

#include "core/math/vector2i.h"
#include "core/templates/vector.h"

// The window has its own connection, so it keeps working while the main thread is busy.
// Pixels are 32 bits in BGRX order.
class SplashWindow {
public:
	virtual bool create(const Size2i &p_size, const Point2i &p_position, int p_scale) = 0;
	virtual void present(const Vector<uint8_t> &p_pixels) = 0;
	// Keep the window above the main one, if possible.
	virtual void raise() {}
	virtual int get_fd() const = 0;
	// Called before and after waiting for events. Return false if the connection is lost.
	virtual bool prepare_wait() = 0;
	virtual bool finish_wait(bool p_readable) = 0;
	virtual ~SplashWindow() {}

	// Returns null if the current display server has no splash.
	static SplashWindow *create_for_display_server();

	// Hidden windows of the display server.
	static void uncloak_windows();
	static bool is_main_window_shown();
	static void uncloak_subwindows();
};
