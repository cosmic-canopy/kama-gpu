// gputests.h: what the tests ask the system about a window, from outside the package. Declares and never defines (kama
// emits each extern header into one shared header).
#ifndef GPUTESTS_H
#define GPUTESTS_H

#include <stdint.h>

// Minimises `hwnd` (minimised 1) or restores it (0) without activating it: 1 when done, -1 off Windows and on the web.
int32_t gputests_minimise(void *hwnd, int32_t minimised);

// The window's size in pixels set, and the window hidden (shown 0) or shown again, never given the focus: 1 when the
// system says it is so, 0 when it kept it otherwise, -1 off X11 and macOS. On X11 another program than its own does it, so
// it reads of it at its next pump; on macOS AppKit does it at once.
int32_t gputests_system_resize(void *window, int32_t width, int32_t height);
int32_t gputests_system_show(void *window, int32_t shown);

// On macOS, where a window under another gives no frames: the window put over every other program's, without the focus
// (1), and whether the system shows any of it (1 or 0), which it tells at a pump. -1 elsewhere.
int32_t gputests_system_raise(void *window);
int32_t gputests_system_seen(void *window);

// On macOS, the Metal layer the window's view hosts, NULL when it hosts none; its scale and its colour space set wrong; whether
// its scale is its window's (1 or 0); and its colour space: 0 none, 1 sRGB, 2 extended linear sRGB, 3 another. NULL or -1
// elsewhere.
void *gputests_layer(void *window);
void gputests_layer_disturb(void *window);
int32_t gputests_layer_scaled(void *window);
int32_t gputests_layer_space(void *window);

// Natively, the adapters `instance` offers that are not a CPU's (wgpuInstanceEnumerateAdapters on its own backends,
// each `adapterType` read): 0 on a machine whose only adapter runs in software, as a hosted runner's llvmpipe does. -1 on
// the web, which lists no adapters.
int32_t gputests_hardware_adapters(void *instance);

// The bytes the C heap holds in use: on the web, where a program's memory is fixed, what a leak would show first; -1
// natively, where the question is not asked.
int64_t gputests_heap_in_use(void);

// Natively, the command buffers wgpu-native's registry keeps for `instance`'s programs (`wgpuGenerateReport`'s
// `hub.commandBuffers.numKeptFromUser`): one finished and released unsubmitted stays there for good (wgpu-native #638,
// GPU-19). -1 on the web, which has no such registry.
int64_t gputests_command_buffers_kept(void *instance);
int64_t gputests_objects_kept(void *instance);   // every other kind of the same registry's

// The process's private bytes as the system counts them (Windows' PrivateUsage, Linux's resident set, macOS's physical
// footprint): what a leak grows. -1 on the web.
int64_t gputests_private_bytes(void);

// Natively, the adapters `instance` offers on wgpu-native's OpenGL backend (wgpuInstanceEnumerateAdapters): none
// unless its OpenGL backend started, which loads the vendor's OpenGL driver, and some vendors' drivers fail-fast in
// their own unload at the process's exit. -1 on the web. (opengl32.dll itself says nothing: wgpu_native.dll imports it.)
int32_t gputests_opengl_adapters(void *instance);

// wgpu-native's major version natively, as wgpuGetVersion answers it (0 for a build that names none); -1 on the web.
int32_t gputests_wgpu_native_major(void);

// The usage a texture was made with, as the backend holds it: past the package, which reports the usage asked for.
uint64_t gputests_texture_usage(void *texture);

// Natively, the nanoseconds a timestamp's tick is on `queue` (wgpuQueueGetTimestampPeriod); -1 on the web, whose
// timestamps are nanoseconds.
float gputests_timestamp_period(void *queue);

#endif
