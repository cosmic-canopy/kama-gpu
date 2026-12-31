// wgpufacts.c: what wgpu-native does that @kama/gpu's seam is built on, held so that a wgpu-native that changes any of it
// fails the gate by name, rather than turning into a use-after-free or a crash inside the package (GPU-1;
// AGENTS.gpu.md item 2, question 5). Natively only: the web's facts are measured when its leg runs (GPU-3).
//
//   wgpufacts <case>      one case a process, since five of them end the process; tools/check-facts.sh runs each
//
// A case that holds prints "ok   <fact>" and exits 0, one that does not prints "FAIL <fact>: <why>" and exits 1, and
// with no adapter a case prints "skip" and exits 77. An abort case that gets past its call prints "FAIL …: did not
// abort" and exits 1; check-facts.sh holds the rest of it: an exit other than 0, 1 and 77, and the panic's own words.
//
// Made from kyoten's probe of 2026-11-10 (.scratch/item2-errors), wgpu-native v29.0.1.1 over Vulkan.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webgpu/webgpu.h>
#include <webgpu/wgpu.h>

// ---- what the callbacks saw ----------------------------------------------------------------------------------------

static _Thread_local char t_marker;   // its address names the thread a callback runs on
static const char *g_main_thread;
static int g_in_call;                 // 1 while a case is inside the wgpu call it is watching

typedef struct {
    int count;            // uncaptured errors seen
    int in_call;          // how many arrived inside the watched call
    int on_caller;        // how many arrived on the calling thread
    WGPUErrorType type;   // the last one's type
    int lost;             // lost callbacks seen
    int lost_in_call;     // how many arrived inside the watched call
} seen;

static seen g_a, g_b;
static char g_words[4096];   // the last error's words, cut at the buffer, NUL-terminated

static void on_error(WGPUDevice const *device, WGPUErrorType type, WGPUStringView message, void *u1, void *u2) {
    (void)device; (void)u2;
    seen *s = (seen *)u1;
    size_t n = message.data == NULL ? 0 : (message.length == WGPU_STRLEN ? strlen(message.data) : message.length);
    if (n >= sizeof g_words) n = sizeof g_words - 1;
    if (n > 0) memcpy(g_words, message.data, n);
    g_words[n] = '\0';
    s->count += 1;
    s->in_call += g_in_call;
    s->on_caller += (&t_marker == g_main_thread);
    s->type = type;
}

static void on_lost(WGPUDevice const *device, WGPUDeviceLostReason reason, WGPUStringView message, void *u1, void *u2) {
    (void)device; (void)reason; (void)message; (void)u2;
    ((seen *)u1)->lost += 1;
    ((seen *)u1)->lost_in_call += g_in_call;
}

static void on_pop(WGPUPopErrorScopeStatus s, WGPUErrorType t, WGPUStringView m, void *u1, void *u2) {
    (void)s; (void)t; (void)m; (void)u1; (void)u2;
}

// ---- a device ------------------------------------------------------------------------------------------------------

static WGPUInstance g_instance;
static WGPUAdapter g_adapter;

static void on_adapter(WGPURequestAdapterStatus s, WGPUAdapter a, WGPUStringView m, void *u1, void *u2) {
    (void)m; (void)u1; (void)u2;
    if (s == WGPURequestAdapterStatus_Success) g_adapter = a;
}

static void on_device(WGPURequestDeviceStatus s, WGPUDevice d, WGPUStringView m, void *u1, void *u2) {
    (void)m; (void)u2;
    if (s == WGPURequestDeviceStatus_Success) *(WGPUDevice *)u1 = d;
}

static void events(void) { wgpuInstanceProcessEvents(g_instance); }

// A device whose callbacks write into `s`; with `handler` 0 it has no uncaptured callback at all.
static WGPUDevice device_for(seen *s, int handler) {
    WGPUDeviceDescriptor dd;
    memset(&dd, 0, sizeof dd);
    dd.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowSpontaneous;
    dd.deviceLostCallbackInfo.callback = on_lost;
    dd.deviceLostCallbackInfo.userdata1 = s;
    if (handler) {
        dd.uncapturedErrorCallbackInfo.callback = on_error;
        dd.uncapturedErrorCallbackInfo.userdata1 = s;
    }
    WGPUDevice d = NULL;
    WGPURequestDeviceCallbackInfo ci;
    memset(&ci, 0, sizeof ci);
    ci.mode = WGPUCallbackMode_AllowSpontaneous;
    ci.callback = on_device;
    ci.userdata1 = &d;
    wgpuAdapterRequestDevice(g_adapter, &dd, ci);
    for (int i = 0; i < 100 && d == NULL; i++) events();
    if (d == NULL) { printf("FAIL the adapter gave no device\n"); exit(1); }
    return d;
}

static WGPUBuffer buffer(WGPUDevice d, uint64_t size, WGPUBufferUsage usage) {
    WGPUBufferDescriptor bd;
    memset(&bd, 0, sizeof bd);
    bd.size = size;
    bd.usage = usage;
    return wgpuDeviceCreateBuffer(d, &bd);
}

// MapRead may be combined only with CopyDst, so this is a validation error, made inside a watched call.
static WGPUBuffer bad_buffer(WGPUDevice d) {
    g_in_call = 1;
    WGPUBuffer b = buffer(d, 16, WGPUBufferUsage_MapRead | WGPUBufferUsage_Storage);
    g_in_call = 0;
    return b;
}

// An encoder holding a copy of 1024 bytes into a 4-byte buffer: an error its finish reports.
static WGPUCommandEncoder bad_encoder(WGPUDevice d) {
    WGPUBuffer src = buffer(d, 1024, WGPUBufferUsage_CopySrc);
    WGPUBuffer dst = buffer(d, 4, WGPUBufferUsage_CopyDst);
    WGPUCommandEncoder e = wgpuDeviceCreateCommandEncoder(d, NULL);
    g_in_call = 1;
    wgpuCommandEncoderCopyBufferToBuffer(e, src, 0, dst, 0, 1024);
    g_in_call = 0;
    wgpuBufferRelease(dst);
    wgpuBufferRelease(src);
    return e;
}

static int g_failed;

static void fact(int holds, const char *what, const char *why) {
    if (holds) printf("ok   %s\n", what);
    else { printf("FAIL %s: %s\n", what, why); g_failed = 1; }
}

static void did_not_abort(const char *what) {
    printf("FAIL %s: did not abort\n", what);
    exit(1);
}

// ---- the cases -----------------------------------------------------------------------------------------------------

// An uncaptured error reaches its device's callback inside the call that caused it, on the calling thread, with that
// device's userdata, and nothing more arrives later: so an error is in the package's ring when the call returns, and
// the seam can keep each thread's scope stack itself.
static void in_the_call(void) {
    WGPUDevice d = device_for(&g_a, 1);
    WGPUBuffer b = bad_buffer(d);
    fact(g_a.count == 1, "an uncaptured error reaches its device's callback", "not reported");
    fact(g_a.in_call == 1, "inside the call that caused it", "reported outside the call");
    fact(g_a.on_caller == 1, "on the calling thread", "reported on another thread");
    fact(g_a.type == WGPUErrorType_Validation, "as a validation error", "another type");
    events();
    wgpuDevicePoll(d, 1, NULL);
    events();
    fact(g_a.count == 1, "and nothing more arrives later", "reported again by a poll");
    wgpuBufferRelease(b);
    wgpuDeviceRelease(d);
}

// Two devices' errors reach only their own callbacks.
static void two_devices(void) {
    WGPUDevice a = device_for(&g_a, 1);
    WGPUDevice b = device_for(&g_b, 1);
    WGPUBuffer x = bad_buffer(b);
    fact(g_a.count == 0 && g_b.count == 1, "an error on one device reaches only its own callback", "crossed over");
    WGPUBuffer y = bad_buffer(a);
    fact(g_a.count == 1 && g_b.count == 1, "and the other's only its", "crossed over");
    wgpuBufferRelease(y);
    wgpuBufferRelease(x);
    wgpuDeviceRelease(b);
    wgpuDeviceRelease(a);
}

// An encoder's error is reported inside its finish, not at the bad command: the seam marks a command buffer whose
// finish saw an error, and never submits it (question 3).
static void at_finish(void) {
    WGPUDevice d = device_for(&g_a, 1);
    WGPUCommandEncoder e = bad_encoder(d);
    fact(g_a.count == 0, "an encoder's bad command is not reported when recorded", "reported at the command");
    g_in_call = 1;
    WGPUCommandBuffer cb = wgpuCommandEncoderFinish(e, NULL);
    g_in_call = 0;
    fact(g_a.count == 1 && g_a.in_call == 1, "it is reported inside the encoder's finish", "not reported there");
    wgpuCommandBufferRelease(cb);
    wgpuCommandEncoderRelease(e);
    wgpuDeviceRelease(d);
}

// A child reports to its device's callback after the device's last release, with the device's userdata: so the state
// block the userdata names lives as long as the handles made from the device (question 6).
static void after_release(void) {
    WGPUDevice d = device_for(&g_a, 1);
    WGPUCommandEncoder e = bad_encoder(d);
    WGPUQueue q = wgpuDeviceGetQueue(d);
    WGPUBuffer dst = buffer(d, 4, WGPUBufferUsage_CopyDst);
    WGPUTextureDescriptor td;
    memset(&td, 0, sizeof td);
    td.usage = WGPUTextureUsage_TextureBinding;
    td.dimension = WGPUTextureDimension_2D;
    td.size.width = 4;
    td.size.height = 4;
    td.size.depthOrArrayLayers = 1;
    td.format = WGPUTextureFormat_RGBA8Unorm;
    td.mipLevelCount = 1;
    td.sampleCount = 1;
    WGPUTexture t = wgpuDeviceCreateTexture(d, &td);
    wgpuDeviceRelease(d);
    events();

    g_in_call = 1;
    WGPUCommandBuffer cb = wgpuCommandEncoderFinish(e, NULL);
    g_in_call = 0;
    fact(g_a.count == 1 && g_a.in_call == 1, "after the device's last release, an encoder still reports to its callback",
         "no report");
    static uint8_t bytes[64];
    g_in_call = 1;
    wgpuQueueWriteBuffer(q, dst, 0, bytes, sizeof bytes);
    g_in_call = 0;
    fact(g_a.count == 2 && g_a.in_call == 2, "and a queue", "no report");
    WGPUTextureViewDescriptor vd = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
    vd.format = WGPUTextureFormat_Depth32Float;
    g_in_call = 1;
    WGPUTextureView v = wgpuTextureCreateView(t, &vd);
    g_in_call = 0;
    fact(g_a.count == 3 && g_a.in_call == 3, "and a texture", "no report");

    wgpuTextureViewRelease(v);
    wgpuTextureRelease(t);
    wgpuBufferRelease(dst);
    wgpuQueueRelease(q);
    wgpuCommandBufferRelease(cb);
    wgpuCommandEncoderRelease(e);
    events();
}

// No lost callback, ever: not at a destroy, a poll, the device's last release or its last child's. So natively the
// seam frees the state block when its last holder drops it, and a wgpu-native that starts calling back must fail
// here first (question 4).
static void no_loss(void) {
    WGPUDevice d = device_for(&g_a, 1);
    wgpuDeviceAddRef(d);
    wgpuDeviceRelease(d);
    events();
    fact(g_a.lost == 0, "no lost callback when one of two references is released", "called back");
    WGPUBuffer kept = buffer(d, 16, WGPUBufferUsage_CopyDst);
    wgpuDeviceRelease(d);
    events();
    fact(g_a.lost == 0, "nor at the device's last release", "called back");
    wgpuBufferRelease(kept);
    events();
    fact(g_a.lost == 0, "nor at its last child's", "called back");

    WGPUDevice e = device_for(&g_b, 1);
    wgpuDeviceDestroy(e);
    events();
    wgpuDevicePoll(e, 1, NULL);
    events();
    fact(g_b.lost == 0, "nor at a destroy, a poll or the events after it", "called back");
    wgpuDeviceRelease(e);
    events();
    fact(g_b.lost == 0, "nor at a destroyed device's release", "called back");
}

// A shader module from WGSL (`label` its label), made inside a watched call.
static WGPUShaderModule wgsl_module(WGPUDevice d, const char *code, const char *label) {
    WGPUShaderSourceWGSL w;
    memset(&w, 0, sizeof w);
    w.chain.sType = WGPUSType_ShaderSourceWGSL;
    w.code.data = code;
    w.code.length = strlen(code);
    WGPUShaderModuleDescriptor md;
    memset(&md, 0, sizeof md);
    md.nextInChain = &w.chain;
    md.label.data = label;
    md.label.length = strlen(label);
    g_in_call = 1;
    WGPUShaderModule m = wgpuDeviceCreateShaderModule(d, &md);
    g_in_call = 0;
    return m;
}

// A WGSL error is reported inside wgpuDeviceCreateShaderModule, and its words place it as naga does: `wgsl:<line>:
// <column>`, the column in characters, and a caret a character under the echoed line. The package keeps those words as
// the module is made, and places them in UTF-8 bytes (GPU-4; AGENTS.gpu.md item 12, decision 3).
static void wgsl_error(void) {
    WGPUDevice d = device_for(&g_a, 1);
    // `nosuch` begins at the 27th character of line 2, the 28th byte: é is two bytes.
    WGPUShaderModule m = wgsl_module(d, "@fragment fn fs() -> @location(0) vec4f {\n"
                                        "  let caf\xC3\xA9 = 1.0; let b = nosuch + caf\xC3\xA9;\n"
                                        "  return vec4f(b); }\n", "facts");
    fact(g_a.count == 1 && g_a.in_call == 1, "a WGSL error is reported inside wgpuDeviceCreateShaderModule", "not in the call");
    fact(g_a.type == WGPUErrorType_Validation, "as a validation error", "another type");
    fact(strstr(g_words, "wgsl:2:27") != NULL, "its words place it as wgsl:<line>:<column>, the column in characters",
         g_words);
    fact(strstr(g_words, "^^^^^^ ") != NULL, "and mark its span with a caret a character", g_words);
    fact(strstr(g_words, "Shader 'facts'") != NULL, "and name the module's label in a `Shader` line", g_words);
    wgpuShaderModuleRelease(m);
    wgpuDeviceRelease(d);
}

// Taken in v29.0.1.1, where WebGPU refuses it (Dawn: "Color target has no corresponding fragment stage output but
// writeMask … is not zero"): a colour target the fragment stage never writes, with a write mask that is not zero. The
// package cannot tell it without the stage's outputs, so the SPEC documents it and what a program means instead, a
// write mask of None (AGENTS.gpu.md item 12, decision 10). Firefox 160's WebGPU, on a later wgpu, refuses it, so the
// day this fails, wgpu-native refuses it too, and the SPEC's note on wgpu-native goes.
static void unwritten_target(void) {
    WGPUDevice d = device_for(&g_a, 1);
    WGPUShaderModule m = wgsl_module(d,
        "@vertex fn vs() -> @builtin(position) vec4f { return vec4f(0.0, 0.0, 0.0, 1.0); }\n"
        "@fragment fn fs() -> @location(0) vec4f { return vec4f(1.0); }\n", "facts");
    WGPUColorTargetState targets[2];
    memset(targets, 0, sizeof targets);
    targets[0].format = WGPUTextureFormat_Undefined;   // an empty slot at location 0, which the stage writes
    targets[1].format = WGPUTextureFormat_RGBA8Unorm;  // location 1, which it does not
    targets[1].writeMask = WGPUColorWriteMask_All;
    WGPUFragmentState fs;
    memset(&fs, 0, sizeof fs);
    fs.module = m;
    fs.entryPoint.data = "fs";
    fs.entryPoint.length = 2;
    fs.targetCount = 2;
    fs.targets = targets;
    WGPURenderPipelineDescriptor pd;
    memset(&pd, 0, sizeof pd);
    pd.vertex.module = m;
    pd.vertex.entryPoint.data = "vs";
    pd.vertex.entryPoint.length = 2;
    pd.primitive.topology = WGPUPrimitiveTopology_TriangleList;
    pd.multisample.count = 1;
    pd.multisample.mask = 0xFFFFFFFF;
    pd.fragment = &fs;
    WGPURenderPipeline p = wgpuDeviceCreateRenderPipeline(d, &pd);
    events();
    fact(g_a.count == 0, "a colour target the fragment stage never writes, with a write mask, is taken (WebGPU refuses it)",
         g_words);
    wgpuRenderPipelineRelease(p);
    wgpuShaderModuleRelease(m);
    wgpuDeviceRelease(d);
}

// ---- the aborts: the seam's guards are why none is reachable from the safe API -------------------------------------

static void abort_no_handler(void) {
    WGPUDevice d = device_for(&g_a, 0);
    bad_buffer(d);
    did_not_abort("a device with no uncaptured callback aborts on its first error");
}

static void abort_internal_filter(void) {
    WGPUDevice d = device_for(&g_a, 1);
    wgpuDevicePushErrorScope(d, WGPUErrorFilter_Internal);
    did_not_abort("pushing an Internal error scope aborts");
}

static WGPUFuture pop(WGPUDevice d, WGPUCallbackMode mode) {
    WGPUPopErrorScopeCallbackInfo ci;
    memset(&ci, 0, sizeof ci);
    ci.mode = mode;
    ci.callback = on_pop;
    return wgpuDevicePopErrorScope(d, ci);
}

static void abort_empty_pop(void) {
    WGPUDevice d = device_for(&g_a, 1);
    pop(d, WGPUCallbackMode_AllowSpontaneous);
    did_not_abort("popping an error scope with none pushed aborts");
}

static void abort_wait_any(void) {
    WGPUDevice d = device_for(&g_a, 1);
    wgpuDevicePushErrorScope(d, WGPUErrorFilter_Validation);
    WGPUFutureWaitInfo wi;
    memset(&wi, 0, sizeof wi);
    wi.future = pop(d, WGPUCallbackMode_WaitAnyOnly);
    wgpuInstanceWaitAny(g_instance, 1, &wi, 0);
    did_not_abort("waiting through wgpuInstanceWaitAny aborts");
}

static void abort_submit_failed(void) {
    WGPUDevice d = device_for(&g_a, 1);
    WGPUCommandEncoder e = bad_encoder(d);
    WGPUCommandBuffer cb = wgpuCommandEncoderFinish(e, NULL);
    WGPUQueue q = wgpuDeviceGetQueue(d);
    wgpuQueueSubmit(q, 1, &cb);
    did_not_abort("submitting a command buffer whose finish failed aborts");
}

// What the seam asks before every submit (AGENTS.gpu.md item 13, takes_work): an empty encoder's finish reports nothing on
// a working device, and on a lost one reports the loss inside the call, in "Parent device is lost". A destroy stands in
// for a loss, as a read-only depth pass on D3D12 loses a device the same way (kyoten's .scratch/warp-lost/).
static void lost_finish(void) {
    WGPUDevice d = device_for(&g_a, 1);
    g_in_call = 1;
    WGPUCommandEncoder e = wgpuDeviceCreateCommandEncoder(d, NULL);
    WGPUCommandBuffer cb = wgpuCommandEncoderFinish(e, NULL);
    g_in_call = 0;
    fact(g_a.count == 0, "an empty encoder's finish reports nothing on a working device", "it reported an error");
    wgpuCommandBufferRelease(cb);
    wgpuCommandEncoderRelease(e);
    wgpuDeviceDestroy(d);
    g_in_call = 1;
    e = wgpuDeviceCreateCommandEncoder(d, NULL);
    cb = wgpuCommandEncoderFinish(e, NULL);
    g_in_call = 0;
    fact(g_a.count >= 1 && g_a.in_call == g_a.count, "on a destroyed device it reports the loss inside the call",
         "not reported there");
    fact(strstr(g_words, "Parent device is lost") != NULL, "in wgpu-native's words, \"Parent device is lost\"", g_words);
    wgpuCommandBufferRelease(cb);
    wgpuCommandEncoderRelease(e);
    wgpuDeviceRelease(d);
}

// How the seam asks (GPU-19): an encoder's creation alone answers, and keeps nothing. On a working device it reports
// nothing; on a destroyed one it reports the loss inside the call, to the lost callback and not the uncaptured one, and
// releasing it unfinished reports nothing more.
static void lost_create(void) {
    WGPUDevice d = device_for(&g_a, 1);
    g_in_call = 1;
    WGPUCommandEncoder e = wgpuDeviceCreateCommandEncoder(d, NULL);
    g_in_call = 0;
    fact(g_a.count == 0 && g_a.lost == 0, "an encoder's creation reports nothing on a working device", "it reported");
    wgpuCommandEncoderRelease(e);
    wgpuDeviceDestroy(d);
    g_in_call = 1;
    e = wgpuDeviceCreateCommandEncoder(d, NULL);
    g_in_call = 0;
    fact(g_a.lost >= 1 && g_a.lost_in_call == g_a.lost,
         "on a destroyed device it reports the loss inside the call, to the lost callback", "not reported there");
    fact(g_a.count == 0, "and not to the uncaptured callback", g_words);
    int lost = g_a.lost, count = g_a.count;
    wgpuCommandEncoderRelease(e);
    fact(g_a.lost == lost && g_a.count == count, "releasing it unfinished reports nothing more", "it reported");
    wgpuDeviceRelease(d);
}

static size_t command_buffers_kept(void) {
    WGPUGlobalReport r;
    memset(&r, 0, sizeof r);
    wgpuGenerateReport(g_instance, &r);
    return r.hub.commandBuffers.numKeptFromUser;
}

// Why the seam never finishes the encoder it asks with (GPU-19): wgpu-native keeps every command buffer finished and
// released unsubmitted, for good (its WGPUCommandBufferImpl drops one in wgpu-core only once a submit has marked it;
// wgpu-native #638), and an encoder released unfinished it drops. With a write pending each kept one held about 2.6 MB on
// Vulkan and 1.2 MB on Direct3D 12 (kyoten's .scratch/s54/gpu19/). The day this holds no more, #638 is fixed.
static void unsubmitted_kept(void) {
    WGPUDevice d = device_for(&g_a, 1);
    size_t before = command_buffers_kept();
    for (int i = 0; i < 10; i++) {
        WGPUCommandEncoder e = wgpuDeviceCreateCommandEncoder(d, NULL);
        wgpuCommandEncoderRelease(e);
    }
    wgpuDevicePoll(d, 1, NULL);
    size_t created = command_buffers_kept();
    fact(created == before, "ten encoders released unfinished leave nothing in the registry", "some were kept");
    for (int i = 0; i < 10; i++) {
        WGPUCommandEncoder e = wgpuDeviceCreateCommandEncoder(d, NULL);
        WGPUCommandBuffer c = wgpuCommandEncoderFinish(e, NULL);
        wgpuCommandBufferRelease(c);
        wgpuCommandEncoderRelease(e);
    }
    wgpuDevicePoll(d, 1, NULL);
    size_t finished = command_buffers_kept();
    char why[96];
    snprintf(why, sizeof why, "%zu more kept (wgpu-native #638 fixed?)", finished - created);
    fact(finished == created + 10, "ten command buffers finished and released unsubmitted are all kept (wgpu-native #638)", why);
    wgpuDeviceRelease(d);
}

// Why the seam asks: a submit to a device that can no longer take work ends the process, an empty one (a map's flush)
// included, where a browser drops it.
static void abort_lost_submit(void) {
    WGPUDevice d = device_for(&g_a, 1);
    WGPUQueue q = wgpuDeviceGetQueue(d);
    wgpuDeviceDestroy(d);
    wgpuQueueSubmit(q, 0, NULL);
    did_not_abort("an empty submit to a destroyed device aborts");
}

static void on_compilation_info(WGPUCompilationInfoRequestStatus s, WGPUCompilationInfo const *info, void *u1, void *u2) {
    (void)s; (void)info; (void)u1; (void)u2;
}

// Not implemented in v29.0.1.1, for a good module or a bad one: the package answers natively from what creation kept
// (GPU-4). The day this holds no more, the package can ask wgpu-native as it asks the browser.
static void abort_compilation_info(void) {
    WGPUDevice d = device_for(&g_a, 1);
    WGPUShaderModule m = wgsl_module(d, "@fragment fn fs() -> @location(0) vec4f { return vec4f(1.0); }\n", "facts");
    WGPUCompilationInfoCallbackInfo ci;
    memset(&ci, 0, sizeof ci);
    ci.mode = WGPUCallbackMode_AllowSpontaneous;
    ci.callback = on_compilation_info;
    wgpuShaderModuleGetCompilationInfo(m, ci);
    did_not_abort("asking a shader module for its compilation info aborts");
}

static void on_pipeline_async(WGPUCreatePipelineAsyncStatus s, WGPURenderPipeline p, WGPUStringView m, void *u1, void *u2) {
    (void)s; (void)p; (void)m; (void)u1; (void)u2;
}

// Not implemented in v29.0.1.1: the package compiles on isolates of its own (GPU-4 part 3). The day this holds no more,
// the package can hand wgpu-native the request, as it hands the browser it.
static void abort_render_pipeline_async(void) {
    WGPUDevice d = device_for(&g_a, 1);
    WGPUShaderModule m = wgsl_module(d,
        "@vertex fn vs() -> @builtin(position) vec4f { return vec4f(0.0, 0.0, 0.0, 1.0); }\n"
        "@fragment fn fs() -> @location(0) vec4f { return vec4f(1.0); }\n", "facts");
    WGPUColorTargetState target;
    memset(&target, 0, sizeof target);
    target.format = WGPUTextureFormat_RGBA8Unorm;
    target.writeMask = WGPUColorWriteMask_All;
    WGPUFragmentState fs;
    memset(&fs, 0, sizeof fs);
    fs.module = m;
    fs.entryPoint.data = "fs";
    fs.entryPoint.length = 2;
    fs.targetCount = 1;
    fs.targets = &target;
    WGPURenderPipelineDescriptor pd;
    memset(&pd, 0, sizeof pd);
    pd.vertex.module = m;
    pd.vertex.entryPoint.data = "vs";
    pd.vertex.entryPoint.length = 2;
    pd.primitive.topology = WGPUPrimitiveTopology_TriangleList;
    pd.multisample.count = 1;
    pd.multisample.mask = 0xFFFFFFFF;
    pd.fragment = &fs;
    WGPUCreateRenderPipelineAsyncCallbackInfo ci;
    memset(&ci, 0, sizeof ci);
    ci.mode = WGPUCallbackMode_AllowSpontaneous;
    ci.callback = on_pipeline_async;
    wgpuDeviceCreateRenderPipelineAsync(d, &pd, ci);
    did_not_abort("creating a render pipeline asynchronously aborts");
}

static void on_compute_async(WGPUCreatePipelineAsyncStatus s, WGPUComputePipeline p, WGPUStringView m, void *u1, void *u2) {
    (void)s; (void)p; (void)m; (void)u1; (void)u2;
}

// Not implemented in v29.0.1.1 either (GPU-5): the package compiles compute pipelines on its own isolates too.
static void abort_compute_pipeline_async(void) {
    WGPUDevice d = device_for(&g_a, 1);
    WGPUShaderModule m = wgsl_module(d, "@compute @workgroup_size(1) fn main() { }\n", "facts");
    WGPUComputePipelineDescriptor pd;
    memset(&pd, 0, sizeof pd);
    pd.compute.module = m;
    pd.compute.entryPoint.data = "main";
    pd.compute.entryPoint.length = 4;
    WGPUCreateComputePipelineAsyncCallbackInfo ci;
    memset(&ci, 0, sizeof ci);
    ci.mode = WGPUCallbackMode_AllowSpontaneous;
    ci.callback = on_compute_async;
    wgpuDeviceCreateComputePipelineAsync(d, &pd, ci);
    did_not_abort("creating a compute pipeline asynchronously aborts");
}

// The read-only depth that loses a Direct3D 12 device (AGENTS.gpu.md item 13's stopgap; wgpu #9346, first in wgpu 30.0.0):
// pass 1 clears a Depth32Float texture to 0.5 and stores it, pass 2 draws a triangle at 0.25 through a less test and a
// read-only depth attachment. wgpu 29 puts the texture in a shader-resource state Direct3D 12 refuses for one made
// without TextureBinding, so on a texture made for rendering alone the device is lost at the encoder's finish; begun
// writable instead, its depth loaded and stored, the same pass keeps the device. The package does that natively on
// Direct3D 12 while wgpu-native is below 30 (gpuseam_read_only_held), so this holds both halves on the wgpu-native it
// runs: from 30 the read-only pass must keep the device, and a fact red here says the version the package checks is
// wrong. Skipped where there is no Direct3D 12.
static void read_only_pass(WGPUDevice d, int held) {
    WGPUShaderModule m = wgsl_module(d,
        "@vertex fn vs(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {\n"
        "  var p = array<vec2f, 3>(vec2f(-1.0, -1.0), vec2f(3.0, -1.0), vec2f(-1.0, 3.0));\n"
        "  return vec4f(p[i], 0.25, 1.0); }\n"
        "@fragment fn fs() -> @location(0) vec4f { return vec4f(1.0, 0.5, 0.25, 1.0); }\n", "read-only depth");
    WGPUColorTargetState ct = WGPU_COLOR_TARGET_STATE_INIT;
    ct.format = WGPUTextureFormat_RGBA8Unorm;
    WGPUFragmentState fs = WGPU_FRAGMENT_STATE_INIT;
    fs.module = m; fs.entryPoint.data = "fs"; fs.entryPoint.length = 2; fs.targetCount = 1; fs.targets = &ct;
    WGPUDepthStencilState ds = WGPU_DEPTH_STENCIL_STATE_INIT;
    ds.format = WGPUTextureFormat_Depth32Float;
    ds.depthWriteEnabled = WGPUOptionalBool_False;
    ds.depthCompare = WGPUCompareFunction_Less;
    WGPURenderPipelineDescriptor pd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    pd.vertex.module = m; pd.vertex.entryPoint.data = "vs"; pd.vertex.entryPoint.length = 2;
    pd.fragment = &fs; pd.depthStencil = &ds;
    WGPURenderPipeline pipe = wgpuDeviceCreateRenderPipeline(d, &pd);
    WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.size.width = 4; td.size.height = 4; td.size.depthOrArrayLayers = 1;
    td.format = WGPUTextureFormat_RGBA8Unorm; td.usage = WGPUTextureUsage_RenderAttachment;
    WGPUTexture color = wgpuDeviceCreateTexture(d, &td);
    td.format = WGPUTextureFormat_Depth32Float; td.usage = WGPUTextureUsage_RenderAttachment;
    WGPUTexture depth = wgpuDeviceCreateTexture(d, &td);
    WGPUTextureView cv = wgpuTextureCreateView(color, NULL);
    WGPUTextureView dv = wgpuTextureCreateView(depth, NULL);
    WGPUCommandEncoder e = wgpuDeviceCreateCommandEncoder(d, NULL);
    WGPURenderPassDepthStencilAttachment da = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    da.view = dv; da.depthLoadOp = WGPULoadOp_Clear; da.depthStoreOp = WGPUStoreOp_Store; da.depthClearValue = 0.5f;
    WGPURenderPassDescriptor rp = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    rp.depthStencilAttachment = &da;
    WGPURenderPassEncoder p = wgpuCommandEncoderBeginRenderPass(e, &rp);
    wgpuRenderPassEncoderEnd(p);
    wgpuRenderPassEncoderRelease(p);
    WGPURenderPassColorAttachment ca = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    ca.view = cv; ca.loadOp = WGPULoadOp_Clear; ca.storeOp = WGPUStoreOp_Store;
    WGPURenderPassDepthStencilAttachment ro = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    ro.view = dv;
    if (held) { ro.depthLoadOp = WGPULoadOp_Load; ro.depthStoreOp = WGPUStoreOp_Store; }
    else ro.depthReadOnly = 1;
    rp.colorAttachmentCount = 1; rp.colorAttachments = &ca; rp.depthStencilAttachment = &ro;
    p = wgpuCommandEncoderBeginRenderPass(e, &rp);
    wgpuRenderPassEncoderSetPipeline(p, pipe);
    wgpuRenderPassEncoderDraw(p, 3, 1, 0, 0);
    wgpuRenderPassEncoderEnd(p);
    wgpuRenderPassEncoderRelease(p);
    WGPUCommandBuffer cb = wgpuCommandEncoderFinish(e, NULL);
    // what the seam asks before a submit (takes_work): an encoder made on a lost device reports the loss
    WGPUCommandEncoder after = wgpuDeviceCreateCommandEncoder(d, NULL);
    events();
    wgpuCommandEncoderRelease(after);
    wgpuCommandBufferRelease(cb);
    wgpuCommandEncoderRelease(e);
    wgpuTextureViewRelease(dv);
    wgpuTextureViewRelease(cv);
    wgpuTextureRelease(depth);
    wgpuTextureRelease(color);
    wgpuRenderPipelineRelease(pipe);
    wgpuShaderModuleRelease(m);
}

static void read_only_depth(void) {
    WGPUInstanceExtras ex;
    memset(&ex, 0, sizeof ex);
    ex.chain.sType = (WGPUSType)WGPUSType_InstanceExtras;
    ex.backends = WGPUInstanceBackend_DX12;
    WGPUInstanceDescriptor id;
    memset(&id, 0, sizeof id);
    id.nextInChain = &ex.chain;
    g_instance = wgpuCreateInstance(&id);
    g_adapter = NULL;
    if (g_instance != NULL) {
        WGPURequestAdapterOptions ao;
        memset(&ao, 0, sizeof ao);
        WGPURequestAdapterCallbackInfo aci;
        memset(&aci, 0, sizeof aci);
        aci.mode = WGPUCallbackMode_AllowSpontaneous;
        aci.callback = on_adapter;
        wgpuInstanceRequestAdapter(g_instance, &ao, aci);
        for (int i = 0; i < 100 && g_adapter == NULL; i++) events();
    }
    if (g_adapter == NULL) { printf("skip no Direct3D 12 adapter\n"); exit(77); }
    uint32_t version = wgpuGetVersion();
    int below30 = (version >> 24) < 30;
    WGPUDevice bare = device_for(&g_a, 1);
    read_only_pass(bare, 0);
    int lost = g_a.lost > 0;
    if (below30) {
        fact(lost, "on Direct3D 12 below wgpu-native 30, a read-only depth on a texture made for rendering alone loses the device",
             "the device kept working: wgpu #9346 is in this wgpu-native, so the package's held attachment can go");
    } else {
        fact(!lost, "from wgpu-native 30, a read-only depth on a texture made for rendering alone keeps the device on Direct3D 12",
             "the device was lost: wgpu #9346 is not in this wgpu-native, so the package must hold the attachment here too");
    }
    WGPUDevice held = device_for(&g_b, 1);
    read_only_pass(held, 1);
    fact(g_b.lost == 0 && g_b.count == 0, "on Direct3D 12, the same pass begun writable, its depth loaded and stored, keeps the device",
         g_b.count > 0 ? g_words : "the device was lost");
}

// ---- render bundles (GPU-7) -----------------------------------------------------------------------------------------

static WGPURenderPipeline bundle_pipeline(WGPUDevice d) {
    WGPUShaderModule m = wgsl_module(d,
        "@vertex fn vs(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f { return vec4f(f32(i), 0.0, 0.0, 1.0); }\n"
        "@fragment fn fs() -> @location(0) vec4f { return vec4f(1.0); }\n", "bundled");
    WGPUColorTargetState ct = WGPU_COLOR_TARGET_STATE_INIT;
    ct.format = WGPUTextureFormat_RGBA8Unorm;
    WGPUFragmentState fs = WGPU_FRAGMENT_STATE_INIT;
    fs.module = m; fs.entryPoint.data = "fs"; fs.entryPoint.length = 2; fs.targetCount = 1; fs.targets = &ct;
    WGPURenderPipelineDescriptor pd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    pd.vertex.module = m; pd.vertex.entryPoint.data = "vs"; pd.vertex.entryPoint.length = 2;
    pd.fragment = &fs;
    WGPURenderPipeline p = wgpuDeviceCreateRenderPipeline(d, &pd);
    wgpuShaderModuleRelease(m);
    return p;
}

static WGPURenderBundleEncoder bundle_encoder(WGPUDevice d, size_t colors) {
    WGPUTextureFormat formats[9];
    for (int i = 0; i < 9; i++) formats[i] = WGPUTextureFormat_RGBA8Unorm;
    WGPURenderBundleEncoderDescriptor bd;
    memset(&bd, 0, sizeof bd);
    bd.colorFormatCount = colors;
    bd.colorFormats = formats;
    bd.sampleCount = 1;
    return wgpuDeviceCreateRenderBundleEncoder(d, &bd);
}

// Why the seam tries a bundle out in a render pass first: wgpu-native ends the process on one it refuses, where every
// other object's refusal reaches the device's callback. The day either holds no more (its wgpu 31), the trial can go.
static void abort_bundle_encoder(void) {
    bundle_encoder(device_for(&g_a, 1), 9);
    did_not_abort("a render bundle encoder of nine colours aborts");
}
static void abort_bundle_finish(void) {
    WGPURenderBundleEncoder e = bundle_encoder(device_for(&g_a, 1), 1);
    wgpuRenderBundleEncoderDraw(e, 3, 1, 0, 0);
    wgpuRenderBundleEncoderFinish(e, NULL);
    did_not_abort("finishing a render bundle that draws with no pipeline aborts");
}

// Why the seam holds what a bundle's encoder is given until it is finished.
static void abort_bundle_released(void) {
    WGPUDevice d = device_for(&g_a, 1);
    WGPURenderPipeline p = bundle_pipeline(d);
    WGPURenderBundleEncoder e = bundle_encoder(d, 1);
    wgpuRenderBundleEncoderSetPipeline(e, p);
    wgpuRenderPipelineRelease(p);
    wgpuRenderBundleEncoderDraw(e, 3, 1, 0, 0);
    wgpuRenderBundleEncoderFinish(e, NULL);
    did_not_abort("finishing a render bundle whose pipeline was released aborts");
}

// The one mistake each trial ends in, an occlusion query ended that was never begun. Its words end the error it makes
// (the seam's TRIAL_LAST), and any mistake before it is the one reported instead.
static void bundle_last(void) {
    static const char last[] = "Query was stopped while there was no active query";
    WGPUDevice d = device_for(&g_a, 1);
    WGPURenderPipeline pipe = bundle_pipeline(d);
    WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.size.width = 1; td.size.height = 1; td.size.depthOrArrayLayers = 1;
    td.format = WGPUTextureFormat_RGBA8Unorm; td.usage = WGPUTextureUsage_RenderAttachment;
    WGPUTexture t = wgpuDeviceCreateTexture(d, &td);
    WGPUTextureView v = wgpuTextureCreateView(t, NULL);
    for (int good = 1; good >= 0; good--) {
        WGPUCommandEncoder e = wgpuDeviceCreateCommandEncoder(d, NULL);
        WGPURenderPassColorAttachment ca = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        ca.view = v; ca.loadOp = WGPULoadOp_Clear; ca.storeOp = WGPUStoreOp_Discard;
        WGPURenderPassDescriptor rp = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        rp.colorAttachmentCount = 1; rp.colorAttachments = &ca;
        WGPURenderPassEncoder p = wgpuCommandEncoderBeginRenderPass(e, &rp);
        if (good) wgpuRenderPassEncoderSetPipeline(p, pipe);
        wgpuRenderPassEncoderDraw(p, 3, 1, 0, 0);
        wgpuRenderPassEncoderEndOcclusionQuery(p);
        wgpuRenderPassEncoderEnd(p);
        wgpuRenderPassEncoderRelease(p);
        int before = g_a.count;
        wgpuCommandBufferRelease(wgpuCommandEncoderFinish(e, NULL));
        wgpuCommandEncoderRelease(e);
        size_t n = strlen(g_words);
        while (n > 0 && (g_words[n - 1] == '\n' || g_words[n - 1] == ' ')) n--;
        int ends = n >= sizeof last - 1 && memcmp(g_words + n - (sizeof last - 1), last, sizeof last - 1) == 0;
        if (good) fact(g_a.count == before + 1 && ends, "a pass right but for an occlusion query ended unbegun is one error ending in the words the seam looks for", g_words);
        else fact(g_a.count == before + 1 && strstr(g_words, last) == NULL && strstr(g_words, "pipeline must be set") != NULL,
                  "and one with a mistake before it is one error, of that mistake alone", g_words);
    }
}

// ---- the program ---------------------------------------------------------------------------------------------------

typedef struct { const char *name; void (*run)(void); } entry;

static const entry CASES[] = {
    { "inthecall", in_the_call },
    { "twodevices", two_devices },
    { "atfinish", at_finish },
    { "afterrelease", after_release },
    { "noloss", no_loss },
    { "wgsl", wgsl_error },
    { "unwritten", unwritten_target },
    { "abort-nohandler", abort_no_handler },
    { "abort-internal", abort_internal_filter },
    { "abort-emptypop", abort_empty_pop },
    { "abort-waitany", abort_wait_any },
    { "abort-submit", abort_submit_failed },
    { "lostfinish", lost_finish },
    { "lostcreate", lost_create },
    { "unsubmittedkept", unsubmitted_kept },
    { "abort-lostsubmit", abort_lost_submit },
    { "abort-compilationinfo", abort_compilation_info },
    { "abort-pipelineasync", abort_render_pipeline_async },
    { "abort-computepipelineasync", abort_compute_pipeline_async },
    { "rodepth", read_only_depth },
    { "abort-bundleencoder", abort_bundle_encoder },
    { "abort-bundlefinish", abort_bundle_finish },
    { "abort-bundlereleased", abort_bundle_released },
    { "bundlelast", bundle_last },
};

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    g_main_thread = &t_marker;
    if (argc != 2) {
        printf("usage: wgpufacts <case>; the cases:");
        for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++) printf(" %s", CASES[i].name);
        printf("\n");
        return 2;
    }
    const entry *chosen = NULL;
    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++) {
        if (strcmp(argv[1], CASES[i].name) == 0) chosen = &CASES[i];
    }
    if (chosen == NULL) { printf("FAIL no case %s\n", argv[1]); return 2; }

    g_instance = wgpuCreateInstance(NULL);
    if (g_instance == NULL) { printf("skip no WebGPU instance\n"); return 77; }
    WGPURequestAdapterOptions ao;
    memset(&ao, 0, sizeof ao);
    WGPURequestAdapterCallbackInfo aci;
    memset(&aci, 0, sizeof aci);
    aci.mode = WGPUCallbackMode_AllowSpontaneous;
    aci.callback = on_adapter;
    wgpuInstanceRequestAdapter(g_instance, &ao, aci);
    for (int i = 0; i < 100 && g_adapter == NULL; i++) events();
    if (g_adapter == NULL) { printf("skip no adapter\n"); return 77; }

    chosen->run();
    return g_failed;
}
