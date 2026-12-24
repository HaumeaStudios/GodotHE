/**************************************************************************/
/*  editor_splash_macos.mm                                                */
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

#import "../display_server_macos.h"

#include "core/os/os.h"
#include "core/os/thread.h"
#include "editor/gui/editor_splash.h"

#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

static constexpr CGFloat SPLASH_WIDTH = 720;
static constexpr CGFloat SPLASH_HEIGHT = 370;
static constexpr CGFloat ART_HEIGHT = 300;
static constexpr CGFloat ICON_SIZE = 46;
// Give up and show the editor if loading stops reporting progress.
static constexpr uint64_t TIMEOUT_MSEC = 120000;

@interface GodotHESplashView : NSView
@property(strong) NSImage *art;
@property(strong) NSImage *icon;
@property(copy) NSString *title;
@property(copy) NSString *project;
@property(copy) NSString *status;
@end

@implementation GodotHESplashView

- (BOOL)isFlipped {
	return YES;
}

- (void)drawLine:(NSString *)text y:(CGFloat)y font:(NSFont *)font white:(CGFloat)white {
	NSMutableParagraphStyle *style = [[NSMutableParagraphStyle alloc] init];
	style.lineBreakMode = NSLineBreakByTruncatingTail;
	NSDictionary *attributes = @{
		NSFontAttributeName : font,
		NSForegroundColorAttributeName : [NSColor colorWithSRGBRed:white green:white blue:white alpha:1.0],
		NSParagraphStyleAttributeName : style,
	};
	[text drawInRect:NSMakeRect(14, y, SPLASH_WIDTH - 94, 22) withAttributes:attributes];
}

- (void)drawRect:(NSRect)dirtyRect {
	[[NSColor colorWithSRGBRed:0.063 green:0.063 blue:0.071 alpha:1.0] setFill];
	NSRectFill(self.bounds);

	// Scale the art to cover its area, cropping what does not fit.
	const NSSize art_size = self.art.size;
	const CGFloat cover = MAX(SPLASH_WIDTH / art_size.width, ART_HEIGHT / art_size.height);
	const NSSize source_size = NSMakeSize(SPLASH_WIDTH / cover, ART_HEIGHT / cover);
	const NSRect source = NSMakeRect((art_size.width - source_size.width) / 2, (art_size.height - source_size.height) / 2, source_size.width, source_size.height);
	NSDictionary *hints = @{ NSImageHintInterpolation : @(NSImageInterpolationHigh) };
	[self.art drawInRect:NSMakeRect(0, 0, SPLASH_WIDTH, ART_HEIGHT) fromRect:source operation:NSCompositingOperationSourceOver fraction:1.0 respectFlipped:YES hints:hints];

	const CGFloat margin = (SPLASH_HEIGHT - ART_HEIGHT - ICON_SIZE) / 2;
	[self.icon drawInRect:NSMakeRect(SPLASH_WIDTH - ICON_SIZE - margin, ART_HEIGHT + margin, ICON_SIZE, ICON_SIZE) fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1.0 respectFlipped:YES hints:hints];

	[self drawLine:self.title y:ART_HEIGHT + 7 font:[NSFont systemFontOfSize:15 weight:NSFontWeightSemibold] white:0.94];
	[self drawLine:self.project y:ART_HEIGHT + 28 font:[NSFont systemFontOfSize:12] white:0.75];
	[self drawLine:self.status y:ART_HEIGHT + 46 font:[NSFont systemFontOfSize:11] white:0.53];
}

@end

static NSWindow *splash_window = nil;
static GodotHESplashView *splash_view = nil;
static NSTimer *splash_timer = nil;
static uint64_t splash_last_activity = 0;

static NSWindow *_get_main_window() {
	return (__bridge NSWindow *)(void *)DisplayServer::get_singleton()->window_get_native_handle(DisplayServerEnums::WINDOW_HANDLE);
}

// The main thread is busy loading, so nothing reaches the screen unless it is sent right away.
static void _present_splash() {
	[splash_view display];
	[CATransaction flush];
}

void EditorSplash::show(const Ref<Image> &p_art, const Ref<Image> &p_icon, const String &p_title, const String &p_project) {
	ERR_FAIL_COND(splash_window);

	DisplayServerMacOS *ds = static_cast<DisplayServerMacOS *>(DisplayServer::get_singleton());
	NSWindow *main_window = _get_main_window();
	Ref<Image> art = p_art;
	Ref<Image> icon = p_icon;
	NSImage *art_image = art.is_valid() && !art->is_empty() ? ds->_convert_to_nsimg(art) : nil;
	if (!art_image) {
		main_window.alphaValue = 1.0;
		ERR_FAIL_MSG("Can't show the editor splash without artwork.");
	}

	const NSRect rect = NSMakeRect(0, 0, SPLASH_WIDTH, SPLASH_HEIGHT);
	splash_view = [[GodotHESplashView alloc] initWithFrame:rect];
	splash_view.art = art_image;
	splash_view.icon = ds->_convert_to_nsimg(icon);
	splash_view.title = [NSString stringWithUTF8String:p_title.utf8().get_data()];
	splash_view.project = [NSString stringWithUTF8String:p_project.utf8().get_data()];
	splash_view.status = @"Loading...";

	splash_window = [[NSWindow alloc] initWithContentRect:rect styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
	splash_window.releasedWhenClosed = NO;
	splash_window.title = @"Godot HE";
	splash_window.hasShadow = YES;
	splash_window.animationBehavior = NSWindowAnimationBehaviorNone;
	// Stay visible if the editor restores its window in full screen, which has its own space.
	splash_window.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
	splash_window.contentView = splash_view;

	const NSRect area = (main_window.screen ?: [NSScreen mainScreen]).visibleFrame;
	[splash_window setFrameOrigin:NSMakePoint(NSMidX(area) - SPLASH_WIDTH / 2, NSMidY(area) - SPLASH_HEIGHT / 2)];

	main_window.alphaValue = 0.0;
	[splash_window orderFrontRegardless];
	_present_splash();

	splash_last_activity = OS::get_singleton()->get_ticks_msec();
	splash_timer = [NSTimer scheduledTimerWithTimeInterval:1.0
												   repeats:YES
													 block:^(NSTimer *timer) {
														 if (OS::get_singleton()->get_ticks_msec() - splash_last_activity > TIMEOUT_MSEC) {
															 EditorSplash::close();
														 }
													 }];
}

void EditorSplash::set_status(const String &p_status) {
	if (!splash_window || !Thread::is_main_thread()) {
		return;
	}
	splash_view.status = [NSString stringWithUTF8String:p_status.utf8().get_data()];
	splash_last_activity = OS::get_singleton()->get_ticks_msec();
	_present_splash();
}

bool EditorSplash::is_active() {
	return splash_window != nil;
}

void EditorSplash::close() {
	if (!splash_window) {
		return;
	}
	[splash_timer invalidate];
	splash_timer = nil;
	_get_main_window().alphaValue = 1.0;
	[splash_window orderOut:nil];
	splash_window = nil;
	splash_view = nil;
}
