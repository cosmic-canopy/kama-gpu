// gputests_cocoa.m: gputests.h's questions of the system on macOS, asked of AppKit. It builds with ARC and without, since
// a program's `objcflags` reach it. A window's own program is the one that changes it there, so the change is made at
// once, but what the system shows of it is told at a later pump.
#import <Cocoa/Cocoa.h>
#import <QuartzCore/CAMetalLayer.h>

#include "gputests.h"

static NSWindow *window_of(void *window) { return (__bridge NSWindow *)window; }

// The layer the view hosts: one it was given, and told to show, as AppKit asks of a view that hosts its own.
static CAMetalLayer *layer_of(void *window) {
    NSView *view = [window_of(window) contentView];
    CALayer *layer = [view layer];
    return [view wantsLayer] && [layer isKindOfClass:[CAMetalLayer class]] ? (CAMetalLayer *)layer : nil;
}

int32_t gputests_system_resize(void *window, int32_t width, int32_t height) {
    @autoreleasepool {
        NSWindow *w = window_of(window);
        CGFloat scale = [w backingScaleFactor];
        NSSize want = NSMakeSize((CGFloat)width / scale, (CGFloat)height / scale);
        [w setContentSize:want];
        return NSEqualSizes([[w contentView] frame].size, want) ? 1 : 0;
    }
}

int32_t gputests_system_show(void *window, int32_t shown) {
    @autoreleasepool {
        NSWindow *w = window_of(window);
        if (shown) [w orderFrontRegardless];
        else [w orderOut:nil];
        return [w isVisible] == (shown != 0) ? 1 : 0;
    }
}

int32_t gputests_system_raise(void *window) {
    @autoreleasepool {
        [window_of(window) setLevel:NSFloatingWindowLevel];
        [window_of(window) orderFrontRegardless];
        return 1;
    }
}

int32_t gputests_system_seen(void *window) {
    @autoreleasepool { return ([window_of(window) occlusionState] & NSWindowOcclusionStateVisible) != 0 ? 1 : 0; }
}

void *gputests_layer(void *window) {
    @autoreleasepool { return (__bridge void *)layer_of(window); }
}

void gputests_layer_disturb(void *window) {
    @autoreleasepool {
        CAMetalLayer *layer = layer_of(window);
        CGColorSpaceRef wrong = CGColorSpaceCreateWithName(kCGColorSpaceDisplayP3);   // none would not do: macOS 26 fills it in
        [layer setContentsScale:[window_of(window) backingScaleFactor] + 1];
        [layer setColorspace:wrong];
        CGColorSpaceRelease(wrong);
    }
}

int32_t gputests_layer_scaled(void *window) {
    @autoreleasepool {
        CAMetalLayer *layer = layer_of(window);
        return layer != nil && [layer contentsScale] == [window_of(window) backingScaleFactor] ? 1 : 0;
    }
}

int32_t gputests_layer_space(void *window) {
    @autoreleasepool {
        CAMetalLayer *layer = layer_of(window);
        if (layer == nil || [layer colorspace] == NULL) return 0;
        CFStringRef name = CGColorSpaceCopyName([layer colorspace]);
        int32_t space = 3;
        if (name != NULL && CFEqual(name, kCGColorSpaceSRGB)) space = 1;
        else if (name != NULL && CFEqual(name, kCGColorSpaceExtendedLinearSRGB)) space = 2;
        if (name != NULL) CFRelease(name);
        return space;
    }
}
