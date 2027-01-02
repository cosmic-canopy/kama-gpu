// gpuseam.h: @kama/gpu's C seam — what kama cannot do itself, kept as small as that allows.
//
// WebGPU's asynchronous steps (an adapter, a device from it, a buffer map) finish in a callback, and a callback may fire
// on a thread of the implementation's own (wgpu-native) or from the browser's event loop between frames (the web). So
// the seam receives them here, into a heap slot of its own, and publishes the outcome with a release-store; kama polls
// it with an acquire-load and never hands WebGPU a kama function. A slot dropped while its callback is still owed is
// abandoned, not freed: the callback frees it when it fires. (kama's design, ROADMAP_DETAIL.md § 8, s8-gpu-wrapper.)
//
// Each device has a state block here, made with its request and given to its error and loss callbacks: a ring of its
// uncaptured errors, kept whole, and its loss. Every handle made from the device holds the block, since wgpu-native
// reports a child's error to its device's callback after the device's last release (tests/facts), and the block is
// freed when the last holder lets it go.
//
// This header reaches every C file of a consumer's build (kama emits each extern header into one shared header), so it
// declares and never defines.
#ifndef GPUSEAM_H
#define GPUSEAM_H

#if defined(__has_include)
#  if !__has_include(<webgpu/webgpu.h>)
#    error "@kama/gpu needs WebGPU's headers: set \"webgpu\": true in your project's kama.json. kama reads that key from the root manifest only, so a dependency cannot set it for you (kama docs/targets.md)."
#  endif
#endif

#include <stddef.h>
#include <stdint.h>
#include <webgpu/webgpu.h>

// The slot states a poll reports.
#define GPUSEAM_PENDING 0
#define GPUSEAM_READY 1
#define GPUSEAM_FAILED 2
// An adapter request webgpu.h answered `WGPURequestAdapterStatus_Unavailable`: no adapter here for it (a browser or
// system without WebGPU, or none matching its options). 3 is the seam's own ABANDONED.
#define GPUSEAM_UNAVAILABLE 4

// A device's state block, and an error scope (below).
typedef struct gpuseam_state gpuseam_state;
typedef struct gpuseam_scope gpuseam_scope;

// ---- an adapter on its way: WebGPU's first step ----

typedef struct gpuseam_adapter_request gpuseam_adapter_request;

// Ask `instance` for an adapter (`compatible` may be NULL: an offscreen one). `power` is a WGPUPowerPreference. The
// slot holds a reference on the instance while it lives. NULL only when the slot cannot be allocated.
gpuseam_adapter_request *gpuseam_request_adapter(WGPUInstance instance, WGPUSurface compatible, int32_t power,
                                                 int32_t fallback);
// GPUSEAM_PENDING, _READY, _FAILED or _UNAVAILABLE, after processing the instance's events.
int32_t gpuseam_adapter_request_poll(gpuseam_adapter_request *request);
// A READY request's adapter, handed over once (NULL after).
WGPUAdapter gpuseam_adapter_request_take(gpuseam_adapter_request *request);
// A FAILED or UNAVAILABLE request's words, copied into `dst` (at most `capacity` bytes, UTF-8, not terminated): their
// length.
int32_t gpuseam_adapter_request_message(gpuseam_adapter_request *request, uint8_t *dst, int32_t capacity);
// Done with the slot: freed now, or abandoned to its callback if one is still owed. An adapter not taken is released.
void gpuseam_adapter_request_drop(gpuseam_adapter_request *request);

// ---- what an adapter answers ----

// One of the adapter's info strings (`which`: 0 vendor, 1 architecture, 2 device, 3 description), copied into `dst` (at
// most `capacity` bytes, UTF-8, not terminated): its length. A browser may leave each one empty.
int32_t gpuseam_adapter_info_text(WGPUAdapter adapter, int32_t which, uint8_t *dst, int32_t capacity);
// Its WGPUBackendType, WGPUAdapterType, vendor id and device id.
void gpuseam_adapter_info_numbers(WGPUAdapter adapter, int32_t *backend, int32_t *kind, uint32_t *vendor_id,
                                  uint32_t *device_id);
// The WGPUFeatureNames an adapter or a device has, at most `capacity` of them into `dst`: how many it has in all.
// Natively an adapter on Metal answers without timestamp queries, which wgpu gets wrong there (gpuseam.c).
int32_t gpuseam_adapter_features(WGPUAdapter adapter, int32_t *dst, int32_t capacity);
int32_t gpuseam_device_features(WGPUDevice device, int32_t *dst, int32_t capacity);

// ---- whether an adapter has given a device ----

// WebGPU gives an adapter one device: once a request is granted the adapter is consumed, and a browser refuses a later
// one. wgpu-native grants it, so the package keeps the rule on every leg (AGENTS.gpu.md item 10, decision 1). A mark is
// shared by an adapter's copies and the requests made of them, counted, and freed with its last holder.
typedef struct gpuseam_adapter_mark gpuseam_adapter_mark;

// A mark not consumed, with one holder. NULL only when it cannot be allocated.
gpuseam_adapter_mark *gpuseam_adapter_mark_new(void);
void gpuseam_adapter_mark_hold(gpuseam_adapter_mark *mark);
void gpuseam_adapter_mark_release(gpuseam_adapter_mark *mark);
// 1 once a device request of the adapter has been granted.
int32_t gpuseam_adapter_mark_consumed(gpuseam_adapter_mark *mark);

// ---- a device on its way: WebGPU's second step ----

typedef struct gpuseam_device_request gpuseam_device_request;

// Ask `adapter` for a device with `limits` (NULL, or a WGPULimits whose undefined fields take WebGPU's defaults) and
// `feature_count` WGPUFeatureNames, its uncaptured errors and its loss kept in a state block of its own. `instance` is the
// one the adapter came from, whose events a poll processes, or NULL for an adapter adopted from elsewhere. `mark` is the
// adapter's: a request of a consumed adapter fails at once without asking WebGPU, a granted one consumes it, and one that
// settles after another consumed it fails, its device released, so every leg keeps WebGPU's rule. The slot holds a
// reference on each while it lives. NULL only when the slot cannot be allocated.
gpuseam_device_request *gpuseam_adapter_request_device(WGPUInstance instance, WGPUAdapter adapter,
                                                       gpuseam_adapter_mark *mark, const WGPULimits *limits,
                                                       const int32_t *features, int32_t feature_count,
                                                       int32_t print_errors);
// GPUSEAM_PENDING, _READY or _FAILED, after processing the instance's events when it has one.
int32_t gpuseam_device_request_poll(gpuseam_device_request *request);
// A READY request's device, handed over once (NULL after).
WGPUDevice gpuseam_device_request_take_device(gpuseam_device_request *request);
// A READY request's device state, with the hold the request kept, handed over once (NULL after).
gpuseam_state *gpuseam_device_request_take_state(gpuseam_device_request *request);
// A FAILED request's words, copied into `dst` (at most `capacity` bytes, UTF-8, not terminated): their length.
int32_t gpuseam_device_request_message(gpuseam_device_request *request, uint8_t *dst, int32_t capacity);
// 1 when a FAILED request failed because its adapter had given a device.
int32_t gpuseam_device_request_consumed(gpuseam_device_request *request);
// Done with the slot: freed now, or abandoned to its callback if one is still owed. A device not taken is released.
void gpuseam_device_request_drop(gpuseam_device_request *request);

// ---- a buffer map ----

typedef struct gpuseam_map gpuseam_map;

// Map `size` bytes of `buffer` from `offset` (`mode` a WGPUMapMode). The slot holds a reference on the buffer until it
// is dropped. NULL only when the slot cannot be allocated.
gpuseam_map *gpuseam_map_async(WGPUBuffer buffer, gpuseam_state *state, uint64_t mode, size_t offset, size_t size);
int32_t gpuseam_map_poll(gpuseam_map *map);
int32_t gpuseam_map_message(gpuseam_map *map, uint8_t *dst, int32_t capacity);
// Done with the slot: a READY map is unmapped, the buffer's reference released, and the slot freed or abandoned.
void gpuseam_map_drop(gpuseam_map *map);
// A READY map's bytes, read-only (the web's GetMappedRange refuses a read-only map, so this is the const range).
const uint8_t *gpuseam_map_bytes(gpuseam_map *map);

// ---- a device's state: its errors and its loss ----

// A report's kind, and a loss's reason.
#define GPUSEAM_KIND_VALIDATION 0
#define GPUSEAM_KIND_OUT_OF_MEMORY 1
#define GPUSEAM_KIND_INTERNAL 2
#define GPUSEAM_KIND_UNKNOWN 3
#define GPUSEAM_LOSS_UNKNOWN 1
#define GPUSEAM_LOSS_DESTROYED 2

typedef struct gpuseam_errors gpuseam_errors;

// A block for a device adopted from elsewhere, whose callbacks were its maker's: nothing reaches it, and it says so.
// NULL only when it cannot be allocated.
gpuseam_state *gpuseam_state_unwatched(void);
// Another holder, or one fewer: the block is freed with its last. Both take NULL.
void gpuseam_state_hold(gpuseam_state *state);
void gpuseam_state_release(gpuseam_state *state);
// Natively, the device and its queue, held by its state: a map flushes the queue first (WebGPU has a map see every
// earlier write; wgpu-native keeps them until the next submit), and every submit asks the device whether it can still
// take work. Kept once; nothing on the web.
void gpuseam_state_keep(gpuseam_state *state, WGPUDevice device, WGPUQueue queue);
// 1 where the package holds a read-only depth-stencil attachment writable, natively, for a backend that would otherwise
// lose the device: on Direct3D 12 below wgpu-native 30, an attachment read-only in every aspect its format has, on a
// texture made without TextureBinding, is begun loaded and stored, and a pipeline writing an aspect so held is refused
// as WebGPU refuses it (AGENTS.gpu.md item 13), as the adapter its device was requested from answers. 0 everywhere
// else: on the web, and for a device adopted from elsewhere, whose adapter the package never saw (NULL `state`).
int32_t gpuseam_read_only_held(gpuseam_state *state);
// A command buffer submitted, natively only once the device is known to take work: a submit to a lost or destroyed
// device goes nowhere, as in a browser, where wgpu-native would end the process, and the loss is recorded.
void gpuseam_queue_submit(WGPUQueue queue, gpuseam_state *state, WGPUCommandBuffer commands);

// What a backend would end the program on, refused by the package and reported as a validation error where WebGPU
// reports one, in `message`'s words (UTF-8, `length` bytes): it rides a call `device` refuses (AGENTS.gpu.md item 12,
// decision 9). And a quiet section, in which what the calls report is dropped: a substitute call that makes the
// refused call's handle, invalid, while the refusal alone is reported.
void gpuseam_refuse(WGPUDevice device, const uint8_t *message, int32_t length);
// A refusal inside a pass (decision 14): reported at its encoder's `finish`, in place of the backend's error unless the
// backend found one earlier in the encoder, and the encoder spoiled. `device` NULL: nothing is reported.
void gpuseam_refuse_in_pass(WGPURenderPassEncoder pass, WGPUDevice device, const uint8_t *message, int32_t length);
void gpuseam_quiet_begin(WGPUDevice device);
void gpuseam_quiet_end(WGPUDevice device);
// How many blocks are alive in the process, for a test that one is freed with its last holder.
int64_t gpuseam_states_alive(void);
// Whether the device's callbacks reach the block: 0 for an adopted device, and for NULL.
int32_t gpuseam_state_watched(gpuseam_state *state);

// The device's uncaptured errors since the last drain, the oldest first, moved out of its ring: at most 64, and how many
// did not fit. NULL when there are none (or no memory for the drain, when they stay for the next).
gpuseam_errors *gpuseam_state_take_errors(gpuseam_state *state);
int32_t gpuseam_errors_count(gpuseam_errors *errors);
int64_t gpuseam_errors_dropped(gpuseam_errors *errors);
// Report `at`'s GPUSEAM_KIND_*, and its words, whole (UTF-8, not terminated; NULL with length 0 when it had none).
int32_t gpuseam_errors_kind(gpuseam_errors *errors, int32_t at);
int32_t gpuseam_errors_length(gpuseam_errors *errors, int32_t at);
const uint8_t *gpuseam_errors_message(gpuseam_errors *errors, int32_t at);
void gpuseam_errors_free(gpuseam_errors *errors);

// ---- a device's error scopes ----

// What a scope catches: the GPUSEAM_KIND_* of the same number.
#define GPUSEAM_FILTER_VALIDATION 0
#define GPUSEAM_FILTER_OUT_OF_MEMORY 1
#define GPUSEAM_FILTER_INTERNAL 2
#define GPUSEAM_SCOPE_OUT_OF_ORDER 1

// Open a scope on the calling thread: natively the seam keeps it, catching the first error its filter matches; on the
// web it is the browser's. It holds the block and a reference on `device`. NULL with no memory, or no block.
gpuseam_scope *gpuseam_scope_push(gpuseam_state *state, WGPUDevice device, int32_t filter);
// Pop it: 0, its answer then polled as a slot's; or GPUSEAM_SCOPE_OUT_OF_ORDER while a scope pushed after it on its
// thread is open, when it is orphaned instead, popped once those are, and what it caught goes to the channel. Either way
// the caller is done with the scope as pushed: a popped one is dropped with gpuseam_scope_drop_popped.
int32_t gpuseam_scope_pop(gpuseam_scope *scope);
// A scope dropped unpopped: orphaned, and popped as soon as it is the innermost on its thread.
void gpuseam_scope_abandon(gpuseam_scope *scope);
// A popped scope: GPUSEAM_PENDING (the web's answer owed), _READY or _FAILED; whether it caught an error, and that
// error's GPUSEAM_KIND_* and words (a FAILED pop's words, too).
int32_t gpuseam_scope_poll(gpuseam_scope *scope);
int32_t gpuseam_scope_caught(gpuseam_scope *scope);
int32_t gpuseam_scope_kind(gpuseam_scope *scope);
int32_t gpuseam_scope_length(gpuseam_scope *scope);
const uint8_t *gpuseam_scope_message(gpuseam_scope *scope);
// Done with a popped scope: freed now, or abandoned to the web's answer if it is still owed.
void gpuseam_scope_drop_popped(gpuseam_scope *scope);

// 0 while the device is not lost, else its GPUSEAM_LOSS_*, and the words it was lost with.
int32_t gpuseam_state_lost(gpuseam_state *state);
int32_t gpuseam_state_lost_length(gpuseam_state *state);
const uint8_t *gpuseam_state_lost_message(gpuseam_state *state);

// ---- finishing an encoder ----

// `wgpuCommandEncoderFinish`, and in *failed whether the finish reported an error to `state`'s device. Natively it is
// reported inside the call (tests/facts, `atfinish`), and a command buffer so marked is never submitted, since
// wgpu-native ends the process on its submit; on the web the error arrives a task later, so *failed is 0 there and the
// browser refuses the submit itself. `state` may be NULL (an encoder adopted from elsewhere): never marked.
WGPUCommandBuffer gpuseam_encoder_finish(WGPUCommandEncoder encoder, gpuseam_state *state, int32_t *failed);

// ---- queries ----

// `wgpuDeviceCreateQuerySet`, and natively every query of the set written once, by commands submitted here: wgpu before
// 30 resolves a query nothing has written by copying it as it is, where WebGPU reads 0, and on NVIDIA's Vulkan driver the
// copy waits for a write that never comes, hanging the GPU (AGENTS.gpu.md item 21). `state` is the device's, or NULL.
WGPUQuerySet gpuseam_create_query_set(WGPUDevice device, gpuseam_state *state, const WGPUQuerySetDescriptor *descriptor);

// `wgpuCommandEncoderBeginComputePass` and `wgpuCommandEncoderBeginRenderPass`, a pass's timestamps left unwritten at one
// end said to a browser as WebGPU says it, where emdawnwebgpu hands it 2^32 - 1 (js/gpuseam.js).
WGPUComputePassEncoder gpuseam_begin_compute_pass(WGPUCommandEncoder encoder, const WGPUComputePassDescriptor *descriptor);
WGPURenderPassEncoder gpuseam_begin_render_pass(WGPUCommandEncoder encoder, const WGPURenderPassDescriptor *descriptor);

// ---- render bundles ----

// A render bundle encoder, natively with the trial that keeps a mistake in it from ending the program (gpuseam.c). `d`'s
// label names both the encoder and its bundle; `has_depth` and `has_stencil` say which aspects its depth-stencil format
// has. `refused`: the caller refused it already, and the encoder is invalid, unreported. What the device refuses is
// reported to it as any error is, and leaves the encoder invalid. NULL only without memory, which every call below takes.
typedef struct gpuseam_bundle gpuseam_bundle;
gpuseam_bundle *gpuseam_bundle_begin(WGPUDevice device, gpuseam_state *state, const WGPURenderBundleEncoderDescriptor *d,
                                     int32_t has_depth, int32_t has_stencil, int32_t refused);
void gpuseam_bundle_set_pipeline(gpuseam_bundle *b, WGPURenderPipeline pipeline);
void gpuseam_bundle_set_bind_group(gpuseam_bundle *b, uint32_t index, WGPUBindGroup group, size_t count, const uint32_t *offsets);
void gpuseam_bundle_set_vertex_buffer(gpuseam_bundle *b, uint32_t slot, WGPUBuffer buffer, uint64_t offset, uint64_t size);
void gpuseam_bundle_set_index_buffer(gpuseam_bundle *b, WGPUBuffer buffer, WGPUIndexFormat format, uint64_t offset, uint64_t size);
void gpuseam_bundle_draw(gpuseam_bundle *b, uint32_t vertices, uint32_t instances, uint32_t first_vertex, uint32_t first_instance);
void gpuseam_bundle_draw_indexed(gpuseam_bundle *b, uint32_t indices, uint32_t instances, uint32_t first_index, int32_t base_vertex,
                                 uint32_t first_instance);
void gpuseam_bundle_draw_indirect(gpuseam_bundle *b, WGPUBuffer buffer, uint64_t offset);
void gpuseam_bundle_draw_indexed_indirect(gpuseam_bundle *b, WGPUBuffer buffer, uint64_t offset);
// A refusal in the package's words, reported at the finish as one inside a pass is.
void gpuseam_bundle_refuse(gpuseam_bundle *b, const uint8_t *message, int32_t length);
// The bundle, its errors reported here, and natively NULL where it was refused, since wgpu-native cannot make an invalid
// one. The encoder is spent: only its drop is left.
WGPURenderBundle gpuseam_bundle_finish(gpuseam_bundle *b);
void gpuseam_bundle_drop(gpuseam_bundle *b);

// ---- driving the callbacks ----

// Natively, let `device` finish queued work and fire its callbacks (`wait`: block until the queue is empty). On the web
// the browser's event loop does that between frames, so it does nothing.
void gpuseam_device_poll(WGPUDevice device, int32_t wait);


// ---- a surface ----

// The outcome of an acquire. OK leaves the texture in *texture, and *suboptimal says whether to reconfigure soon.
#define GPUSEAM_SURFACE_OK 0
#define GPUSEAM_SURFACE_OCCLUDED 1
#define GPUSEAM_SURFACE_OUTDATED 2
#define GPUSEAM_SURFACE_LOST 3
#define GPUSEAM_SURFACE_TIMEOUT 4
#define GPUSEAM_SURFACE_ERROR 5

// A surface on a system window, from @kama/window's native handle: `kind` 1 is Win32 (HINSTANCE, HWND), 2 X11 (Xlib's
// Display*, its Window's number), 4 Cocoa (NULL, NSWindow*), whose view is given a Metal layer, 5 a canvas selector (NULL,
// the selector's C string). NULL for a kind this leg cannot make a surface from.
WGPUSurface gpuseam_create_surface(WGPUInstance instance, int32_t kind, void *display, void *window);
#if defined(__APPLE__)
// gpuseam_metal.m: the Metal layer on an NSWindow's view, made when it has none, and NULL when the window has no view; and
// that layer told its window's scale and the colour space of frames in `format`.
void *gpuseam_metal_layer(void *ns_window);
void gpuseam_metal_fit(void *ns_window, int32_t format);
#endif
// The next texture to draw into. Natively, an occluded window sleeps 32 ms before answering OCCLUDED, the way a
// browser throttles a hidden page (kama's design, decision 4); the web never reports it.
int32_t gpuseam_surface_acquire(WGPUSurface surface, void **texture, int32_t *suboptimal);
// Show what was drawn. On the web the browser presents when the frame returns (emdawnwebgpu aborts on an explicit
// present), so it does nothing there.
void gpuseam_surface_present(WGPUSurface surface);
// A view of every mip level and layer of `texture`, in `format` (a WGPUTextureFormat): the texture's own, or the sRGB or
// linear form it was made to be viewed in. Undefined (0) is the texture's own. Built from the header's own
// WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT, so no "undefined" sentinel has to be mirrored in kama.
WGPUTextureView gpuseam_texture_view_in(WGPUTexture texture, int32_t format);
// Configure `surface`, which was made on `window`, a handle of `kind`, as `config` says: -1 when it is configured, else the length of the words (UTF-8, at most
// `capacity` - 1 bytes, terminated in `words`) the browser refused it with by throwing. emdawnwebgpu lets an exception
// out of a canvas's `configure` (Firefox 160's TypeError for an RGBA16Float canvas, its bug 1834395), which would end
// the program. Natively wgpu-native reports a bad configure as a validation error, so the answer is always -1.
int32_t gpuseam_surface_configure(WGPUSurface surface, int32_t kind, void *window, const WGPUSurfaceConfiguration *config,
                                  uint8_t *words, int32_t capacity);
// ---- a shader module and its compilation messages ----

typedef struct gpuseam_compilation gpuseam_compilation;

// A shader module from WGSL (`code`, `code_length` bytes of UTF-8) with `label` (`label_length` bytes, 0 for none).
// Natively the first error wgpu-native reports inside the call (tests/facts: errors are reported in the call that caused
// them) is kept for the module's compilation info: `*observed` is a copy, freed with gpuseam_free_bytes, NULL when there
// was none. The error goes on to the device's channel or a scope as every error does. On the web `*observed` is NULL:
// the browser answers later, through gpuseam_compilation_request.
WGPUShaderModule gpuseam_create_shader_module(WGPUDevice device, const uint8_t *code, int32_t code_length,
                                              const uint8_t *label, int32_t label_length, uint8_t **observed,
                                              int32_t *observed_length);
void gpuseam_free_bytes(uint8_t *bytes);

// Ask the browser for `module`'s compilation messages (getCompilationInfo), into a slot polled as the requests are. On
// the web only: natively wgpu-native ends the process on that call (tests/facts), so the kama side answers from what
// creation kept, and this is NULL. NULL too when the slot cannot be allocated.
gpuseam_compilation *gpuseam_compilation_request(WGPUShaderModule module);
// GPUSEAM_PENDING, _READY or _FAILED.
int32_t gpuseam_compilation_poll(gpuseam_compilation *c);
// A READY slot's messages, in the browser's order.
int32_t gpuseam_compilation_count(gpuseam_compilation *c);
// Message `at`: its WGPUCompilationMessageType, and its line, position in its line, offset and length as the
// implementation gave them (emdawnwebgpu: UTF-16 code units, unconverted; the kama side converts them to UTF-8 bytes).
void gpuseam_compilation_place(gpuseam_compilation *c, int32_t at, int32_t *type, uint64_t *line, uint64_t *line_pos,
                               uint64_t *offset, uint64_t *length);
// Message `at`'s words (UTF-8, not terminated), and their length.
int32_t gpuseam_compilation_text_length(gpuseam_compilation *c, int32_t at);
const uint8_t *gpuseam_compilation_text(gpuseam_compilation *c, int32_t at);
// A FAILED slot's words, copied into `dst` (at most `capacity` bytes): their length.
int32_t gpuseam_compilation_message(gpuseam_compilation *c, uint8_t *dst, int32_t capacity);
// Done with the slot: freed now, or abandoned to its callback if one is still owed.
void gpuseam_compilation_drop(gpuseam_compilation *c);

// 1 when a canvas takes `format` (a WGPUTextureFormat), else 0. WebGPU has no question for it, and a browser may refuse
// one of the three formats WebGPU says every canvas takes (Firefox 160 refuses RGBA16Float), so on the web the seam
// tries the three on a canvas of its own, once, when the page's first device is granted. Until then, and natively, 1.
int32_t gpuseam_surface_format_taken(int32_t format);

// ---- render pipelines made asynchronously (GPU-4 part 3, step 4) -----------------------------------------------------

typedef struct gpuseam_pipeline gpuseam_pipeline;
typedef struct gpuseam_pipeline_job gpuseam_pipeline_job;

// A render pipeline asked for asynchronously: one slot on both legs, polled to GPUSEAM_READY or _FAILED. A refusal (its
// words, `refusal_length` > 0) fails it at once. On the web the browser makes it; natively `*job` is set, a deep copy of
// `d` holding a reference on each handle it names, for the package's compile pool. NULL only when the slot cannot be
// allocated.
gpuseam_pipeline *gpuseam_pipeline_start(WGPUDevice device, gpuseam_state *state, const WGPURenderPipelineDescriptor *d,
                                         const uint8_t *refusal, int32_t refusal_length, void **job);
int32_t gpuseam_pipeline_poll(gpuseam_pipeline *p);
// READY: a new reference on the pipeline, for each call.
WGPURenderPipeline gpuseam_pipeline_handle(gpuseam_pipeline *p);
// A compute pipeline asked for asynchronously (GPU-5): the same slot, polled, its error read and dropped as a render
// pipeline's; natively a job for the compile pool.
gpuseam_pipeline *gpuseam_compute_pipeline_start(WGPUDevice device, gpuseam_state *state,
                                                 const WGPUComputePipelineDescriptor *d, const uint8_t *refusal,
                                                 int32_t refusal_length, void **job);
// READY: a new reference on the compute pipeline, for each call.
WGPUComputePipeline gpuseam_compute_pipeline_handle(gpuseam_pipeline *p);
int32_t gpuseam_pipeline_error_kind(gpuseam_pipeline *p);
int32_t gpuseam_pipeline_error_length(gpuseam_pipeline *p);
const uint8_t *gpuseam_pipeline_error_message(gpuseam_pipeline *p);
void gpuseam_pipeline_drop(gpuseam_pipeline *p);
// Natively, on a worker: make the job's pipeline and publish its slot, or fail it unrun; both free the job.
void gpuseam_pipeline_job_run(gpuseam_pipeline_job *job);
void gpuseam_pipeline_job_cancel(gpuseam_pipeline_job *job);
// The pool's channel or the device's overflow (1 into the channel); a worker's receipt; the overflow's oldest, or NULL.
int32_t gpuseam_compile_enqueue(gpuseam_state *s, gpuseam_pipeline_job *job, int32_t capacity);
void gpuseam_compile_received(gpuseam_state *s);
gpuseam_pipeline_job *gpuseam_compile_overflow_take(gpuseam_state *s);
// The workers alive, and the slots and jobs alive, for the tests; a pause that holds every worker before it compiles.
int64_t gpuseam_compile_workers_alive(void);
int64_t gpuseam_pipelines_alive(void);
void gpuseam_compile_worker_started(void);
void gpuseam_compile_worker_ended(void);
void gpuseam_compile_pause(int32_t paused);
int32_t gpuseam_compile_paused(void);

// The package's instance: natively wgpu-native's primary backends, so its OpenGL backend never starts; on the web the
// browser's (gpuseam.c).
WGPUInstance gpuseam_create_instance(void);

#endif
