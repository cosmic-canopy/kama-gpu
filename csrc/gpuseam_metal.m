// gpuseam_metal.m: the layer a surface draws into on macOS (gpuseam.c calls it). It compiles with and without ARC, since a
// program's `objcflags` reach it: nothing here is released by hand but what Core Graphics made.
#import <Cocoa/Cocoa.h>
#import <QuartzCore/CAMetalLayer.h>

#include "gpuseam.h"

static CAMetalLayer *layer_of(NSWindow *window) {
    CALayer *layer = [[window contentView] layer];
    return [layer isKindOfClass:[CAMetalLayer class]] ? (CAMetalLayer *)layer : nil;
}

// The Metal layer of `ns_window`'s content view, which holds it: the one there, or a new one. One a window, so a second
// surface on it takes nothing from the first: a layer put in another's place leaves the other's frames going nowhere.
void *gpuseam_metal_layer(void *ns_window) {
    @autoreleasepool {
        NSWindow *window = (__bridge NSWindow *)ns_window;
        NSView *view = [window contentView];
        CAMetalLayer *layer = layer_of(window);
        if (view != nil && layer == nil) {
            layer = [CAMetalLayer layer];
            [view setLayer:layer];   // before setWantsLayer, so the view hosts this layer and makes none of its own
            [view setWantsLayer:YES];
        }
        return (__bridge void *)layer;
    }
}

// What wgpu-native leaves to the layer's maker, told at every configure: the window's scale, which changes as it moves from
// one screen to another, and the colour space its frames are in. A layer with none is not colour matched, by its header's
// word, so a screen wider than sRGB could show colours stronger than a browser does. Frames of 16-bit floats are linear,
// past 1 too, as wgpu-native's are on Vulkan.
void gpuseam_metal_fit(void *ns_window, int32_t format) {
    @autoreleasepool {
        NSWindow *window = (__bridge NSWindow *)ns_window;
        CAMetalLayer *layer = layer_of(window);
        CGColorSpaceRef space = CGColorSpaceCreateWithName(format == WGPUTextureFormat_RGBA16Float ? kCGColorSpaceExtendedLinearSRGB
                                                                                                  : kCGColorSpaceSRGB);
        [layer setContentsScale:[window backingScaleFactor]];
        [layer setColorspace:space];
        CGColorSpaceRelease(space);
    }
}
