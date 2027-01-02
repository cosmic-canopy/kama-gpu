// gpuseam.c: the seam's bodies, for both legs (gpuseam.h says why it exists).
//
// Every slot's state is one atomic: PENDING, READY, FAILED, or ABANDONED (its owner dropped it while a callback was
// still owed). A callback writes its results and then publishes the state with a release-store, or, finding the slot
// abandoned, cleans it up itself; a poll reads the state with an acquire-load before touching anything else.
#include "gpuseam.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef __EMSCRIPTEN__
#include <webgpu/wgpu.h>
#endif

#define GPUSEAM_ABANDONED 3
// A scope of the seam's own that catches every kind: a compile worker's, natively.
#define GPUSEAM_FILTER_ANY (-1)
#define GPUSEAM_MESSAGE_BYTES 512

// A message's bytes into a slot's buffer, cut at its size. WGPU_STRLEN means NUL-terminated.
static int32_t keep_message(WGPUStringView v, char *dst) {
    if (v.data == NULL) return 0;
    size_t n = v.length;
    if (n == WGPU_STRLEN) n = strlen(v.data);
    if (n > GPUSEAM_MESSAGE_BYTES) n = GPUSEAM_MESSAGE_BYTES;
    memcpy(dst, v.data, n);
    return (int32_t)n;
}

static int32_t keep_text(const char *text, char *dst) {
    size_t n = strlen(text);
    if (n > GPUSEAM_MESSAGE_BYTES) n = GPUSEAM_MESSAGE_BYTES;
    memcpy(dst, text, n);
    return (int32_t)n;
}

static int32_t copy_out(const char *src, int32_t length, uint8_t *dst, int32_t capacity) {
    int32_t n = length < capacity ? length : capacity;
    if (n > 0) memcpy(dst, src, (size_t)n);
    return n;
}

// ---- a device's state: its errors and its loss -----------------------------------------------------------------------
//
// One block per device, made with its request and handed to both its callbacks as their userdata. wgpu-native reports a
// child's error to its device's callback after the device's last release (tests/facts, `afterrelease`), so the block is
// held by every handle made from the device, not by the device's copies alone, and freed when the last lets it go. On
// the web the lost callback holds it too, until it fires; natively it never fires (tests/facts, `noloss`).

#define GPUSEAM_RING 64
#define GPUSEAM_BUNDLE_COLORS 8   // wgpu's and WebGPU's most colour attachments a device offers here
#define GPUSEAM_FORMATS_KEPT 8

typedef struct {
    int32_t kind;    // GPUSEAM_KIND_*
    char *message;   // its own allocation, the message whole; NULL when it had none or could not be kept
    int32_t length;
} gpuseam_report;

// Natively, what a render bundle encoder is made for, as its trial is kept by (gpuseam_bundle).
typedef struct {
    WGPUTextureFormat colors[GPUSEAM_BUNDLE_COLORS];
    uint32_t color_count;
    WGPUTextureFormat depth_stencil;
    uint32_t samples;
    int32_t depth_kept;
    int32_t stencil_kept;
} gpuseam_formats;

struct gpuseam_state {
    atomic_int holders;
    atomic_flag lock;
    int32_t watched;                    // 0 for an adopted device, whose errors reach its maker's callback
    gpuseam_report ring[GPUSEAM_RING];  // the oldest at `head`
    int32_t head;
    int32_t count;
    int64_t dropped;                    // what did not fit since the last drain
    atomic_int lost;                    // 0, else GPUSEAM_LOSS_*, published once the message is kept
    atomic_int read_only_held;          // natively, 1 where a read-only attachment on a texture made without TextureBinding is begun writable
    char *lost_message;
    int32_t lost_length;
    gpuseam_scope *top;                 // its error scopes, the innermost first, of every thread (each holds the block)
    WGPUQueue queue;                    // natively, a reference on the device's queue, which a map flushes first
    WGPUDevice device;                  // natively, a reference on the device, which every submit asks first
    int32_t print;                      // DeviceOptions.printErrors: each report the channel takes is printed to stderr
    int32_t compile_in_channel;         // natively, the jobs sent into its compile pool's channel and not yet taken
    struct gpuseam_pipeline_job *compile_overflow;        // and those waiting beside it, the oldest first
    struct gpuseam_pipeline_job *compile_overflow_tail;
    gpuseam_formats taken[GPUSEAM_FORMATS_KEPT];   // natively, the formats a bundle encoder was last made for, taken
    uint32_t taken_count;                          // how many were ever kept, the oldest written over
};

struct gpuseam_scope {
    gpuseam_scope *below;    // the next older scope of the same device, on any thread
    gpuseam_state *state;    // a hold on it
    WGPUDevice device;       // a reference, for the web's pop
    const void *thread;      // the thread that pushed it
    int32_t filter;          // GPUSEAM_FILTER_*, the GPUSEAM_KIND_* it catches
    int32_t orphaned;        // its holder is done with it: popped once no scope above it on its thread is left
    int32_t caught;          // it holds an error: natively the first that matched, on the web the browser's answer
    gpuseam_report error;
    atomic_int popped;       // once popped: PENDING while the web's answer is owed, READY, FAILED, or ABANDONED
};

// A drain: the ring's reports, moved out of it.
struct gpuseam_errors {
    int32_t count;
    int64_t dropped;
    gpuseam_report reports[GPUSEAM_RING];
};

static atomic_llong g_states_alive;

static void state_lock(gpuseam_state *s) {
    while (atomic_flag_test_and_set_explicit(&s->lock, memory_order_acquire)) { }
}
static void state_unlock(gpuseam_state *s) { atomic_flag_clear_explicit(&s->lock, memory_order_release); }

static int32_t kind_of(WGPUErrorType type) {
    switch (type) {
        case WGPUErrorType_Validation: return GPUSEAM_KIND_VALIDATION;
        case WGPUErrorType_OutOfMemory: return GPUSEAM_KIND_OUT_OF_MEMORY;
        case WGPUErrorType_Internal: return GPUSEAM_KIND_INTERNAL;
        default: return GPUSEAM_KIND_UNKNOWN;
    }
}

// ---- the package's own refusals (AGENTS.gpu.md item 12, decision 9) ----------------------------------------------------
//
// What a backend would end the program on, the package refuses before the call and reports as a validation error, where
// WebGPU reports one: the innermost validation scope on the calling thread, else the device's channel. A browser keeps
// its scopes and has no way to add an error to them, so on both legs the report rides a call the backend refuses: a
// 4-byte buffer with no usage, labelled `kama-gpu-refusal:<n>`, whose error lands where any would, in call order
// (measured on both legs: the label is in the words). `report_of` puts the refusal's words in place of the backend's.

#define GPUSEAM_CARRIED 64
static const char CARRIER_PREFIX[] = "kama-gpu-refusal:";
static struct { uint32_t id; char *message; int32_t length; } g_carried[GPUSEAM_CARRIED];
static uint32_t g_carried_next = 1;
static atomic_flag g_carried_lock = ATOMIC_FLAG_INIT;

static void carried_lock(void) {
    while (atomic_flag_test_and_set_explicit(&g_carried_lock, memory_order_acquire)) { }
}
static void carried_unlock(void) { atomic_flag_clear_explicit(&g_carried_lock, memory_order_release); }

// The refusal a carrier's words name, taken out of the table (its id, after the prefix), or 0 when they name none.
static int32_t carried_words(const char *data, size_t n, char **message) {
    size_t k = sizeof CARRIER_PREFIX - 1;
    for (size_t i = 0; i + k <= n; i++) {
        if (memcmp(data + i, CARRIER_PREFIX, k) != 0) continue;
        uint32_t id = 0;
        size_t j = i + k;
        int digits = 0;
        while (j < n && data[j] >= '0' && data[j] <= '9' && digits < 10) { id = id * 10 + (uint32_t)(data[j] - '0'); j++; digits++; }
        if (digits == 0) return 0;
        int32_t length = 0;
        carried_lock();
        if (g_carried[id % GPUSEAM_CARRIED].id == id && g_carried[id % GPUSEAM_CARRIED].message != NULL) {
            *message = g_carried[id % GPUSEAM_CARRIED].message;
            length = g_carried[id % GPUSEAM_CARRIED].length;
            g_carried[id % GPUSEAM_CARRIED].message = NULL;
            g_carried[id % GPUSEAM_CARRIED].id = 0;
        }
        carried_unlock();
        return length;
    }
    return 0;
}

// A message kept whole, in an allocation of its own; a refusal's carrier's, the refusal's words.
static gpuseam_report report_of(int32_t kind, WGPUStringView v) {
    gpuseam_report r = { kind, NULL, 0 };
    if (v.data == NULL) return r;
    size_t n = v.length == WGPU_STRLEN ? strlen(v.data) : v.length;
    if (n == 0) return r;
    char *carried = NULL;
    int32_t carried_length = carried_words(v.data, n, &carried);
    if (carried_length > 0) {
        r.message = carried;
        r.length = carried_length;
        return r;
    }
    if (n > INT32_MAX) n = INT32_MAX;
    r.message = (char *)malloc(n);
    if (r.message == NULL) return r;
    memcpy(r.message, v.data, n);
    r.length = (int32_t)n;
    return r;
}

// printErrors (AGENTS.gpu.md item 12, decision 3, item 2): the line a report the channel takes is printed as, made
// while the state's lock is held and printed once it is let go, so no thread waits on a write to stderr. NULL when the
// device does not print, or the line cannot be allocated.
static char *printed_line(const gpuseam_state *s, const gpuseam_report *r) {
    if (s == NULL || !s->print) return NULL;
    const char *kind = r->kind == GPUSEAM_KIND_VALIDATION ? "a validation error"
                     : r->kind == GPUSEAM_KIND_OUT_OF_MEMORY ? "an out-of-memory error"
                     : r->kind == GPUSEAM_KIND_INTERNAL ? "an internal error" : "an error";
    size_t n = strlen("@kama/gpu: : \n") + strlen(kind) + (size_t)r->length + 1;
    char *line = (char *)malloc(n);
    if (line == NULL) return NULL;
    snprintf(line, n, "@kama/gpu: %s: %.*s\n", kind, (int)r->length, r->message != NULL ? r->message : "");
    return line;
}

static void print_line(char *line) {
    if (line == NULL) return;
    fputs(line, stderr);
    fflush(stderr);
    free(line);
}

// Into the ring, under the lock: kept while there is room, the oldest first, and counted once it is full, since the first
// error is usually the cause and the later ones its cascade. The report is moved: its message is the ring's, or freed.
static void ring_put(gpuseam_state *s, gpuseam_report *r) {
    if (s->count < GPUSEAM_RING) {
        s->ring[(s->head + s->count) % GPUSEAM_RING] = *r;
        s->count += 1;
    } else {
        s->dropped += 1;
        free(r->message);
    }
    r->message = NULL;
    r->length = 0;
}

static gpuseam_state *state_new(int32_t watched) {
    gpuseam_state *s = (gpuseam_state *)calloc(1, sizeof *s);
    if (s == NULL) return NULL;
    atomic_init(&s->holders, 1);
    atomic_flag_clear(&s->lock);
    atomic_init(&s->lost, 0);
    atomic_init(&s->read_only_held, 0);
    s->watched = watched;
    atomic_fetch_add_explicit(&g_states_alive, 1, memory_order_relaxed);
    return s;
}

gpuseam_state *gpuseam_state_unwatched(void) { return state_new(0); }

void gpuseam_state_hold(gpuseam_state *s) {
    if (s != NULL) atomic_fetch_add_explicit(&s->holders, 1, memory_order_relaxed);
}

void gpuseam_state_release(gpuseam_state *s) {
    if (s == NULL) return;
    if (atomic_fetch_sub_explicit(&s->holders, 1, memory_order_acq_rel) != 1) return;
    for (int32_t i = 0; i < s->count; i++) free(s->ring[(s->head + i) % GPUSEAM_RING].message);
    free(s->lost_message);
    if (s->queue != NULL) wgpuQueueRelease(s->queue);
    if (s->device != NULL) wgpuDeviceRelease(s->device);
    free(s);
    atomic_fetch_sub_explicit(&g_states_alive, 1, memory_order_relaxed);
}

int64_t gpuseam_states_alive(void) { return (int64_t)atomic_load_explicit(&g_states_alive, memory_order_relaxed); }

// The thread a scope was pushed on, by the address of a thread-local of its own.
static _Thread_local char t_thread;
#define THIS_THREAD ((const void *)&t_thread)

// The device state whose encoder this thread is finishing, and whether that finish reported an error: natively an
// encoder's error is reported inside its finish (tests/facts, `atfinish`), so the seam can mark the command buffer.
static _Thread_local gpuseam_state *t_finishing;
static _Thread_local int32_t t_finish_failed;

// Natively, above 0 while this thread makes a call whose error is not the program's: a refused call's substitute
// (gpuseam_quiet_begin), or the seam's own work on a new query set (write_each_query).
static _Thread_local int32_t t_quiet;

// A shader module this thread is creating: natively its first error is copied here, for its compilation info, before it
// goes where every error goes (gpuseam_create_shader_module).
static _Thread_local gpuseam_report *t_observed;

// Natively, the device state this thread is asking whether it can take work (takes_work), and the first error that
// asking raised: the asking is quiet, so its error reaches neither a scope nor the channel.
static _Thread_local gpuseam_state *t_probing;
static _Thread_local gpuseam_report t_probe_said;

// Natively, the device state this thread is trying a render bundle on, and the trial's first error: it is the trial's to
// read, and reaches neither a scope nor the channel (trial_open).
static _Thread_local gpuseam_state *t_trying;
static _Thread_local gpuseam_report t_trial_said;

// Natively an error goes to the innermost scope on its thread whose filter matches it: every error measured reaches the
// callback inside the call that caused it, on the calling thread (tests/facts, `inthecall`). A scope keeps the first
// and swallows the rest, as WebGPU's does. Past every scope, an error goes to the channel. On the web the browser's
// scopes have taken what they catch before this callback runs.
static void on_uncaptured_error(WGPUDevice const *device, WGPUErrorType type, WGPUStringView message, void *u1, void *u2) {
    (void)device; (void)u2;
    gpuseam_state *s = (gpuseam_state *)u1;
#ifndef __EMSCRIPTEN__
    if (t_trying == s) {
        if (t_trial_said.message == NULL) t_trial_said = report_of(kind_of(type), message);
        return;
    }
    if (t_probing == s && t_probe_said.message == NULL) t_probe_said = report_of(kind_of(type), message);
#endif
    if (t_finishing == s) t_finish_failed = 1;
#ifndef __EMSCRIPTEN__
    if (t_quiet > 0) return;   // a substitute call's own error, under gpuseam_quiet_begin
#endif
    if (t_observed != NULL && t_observed->message == NULL) *t_observed = report_of(kind_of(type), message);
    gpuseam_report r = report_of(kind_of(type), message);
    state_lock(s);
#ifndef __EMSCRIPTEN__
    for (gpuseam_scope *sc = s->top; sc != NULL; sc = sc->below) {
        if (sc->thread != THIS_THREAD || (sc->filter != GPUSEAM_FILTER_ANY && sc->filter != r.kind)) continue;
        if (!sc->caught) {
            sc->error = r;
            sc->caught = 1;
        } else {
            free(r.message);
        }
        state_unlock(s);
        return;
    }
#endif
    char *line = printed_line(s, &r);
    ring_put(s, &r);
    state_unlock(s);
    print_line(line);
}

// A device's loss, recorded once, by whichever sees it first: the lost callback, or natively a submit that found the device
// could take no work (takes_work). The slot is claimed (-1) before its words are written and published with the reason,
// so the two never both write it, and a reader sees the reason only once the words are in place. The report is moved.
static void record_loss(gpuseam_state *s, int32_t why, gpuseam_report r) {
    int expected = 0;
    if (atomic_compare_exchange_strong_explicit(&s->lost, &expected, -1, memory_order_acq_rel, memory_order_acquire)) {
        s->lost_message = r.message;
        s->lost_length = r.length;
        atomic_store_explicit(&s->lost, why, memory_order_release);
    } else {
        free(r.message);
    }
}

static void on_device_lost(WGPUDevice const *device, WGPUDeviceLostReason reason, WGPUStringView message, void *u1, void *u2) {
    (void)device; (void)u2;
    gpuseam_state *s = (gpuseam_state *)u1;
    // its instance gone first is not a loss anyone must handle
    if (reason != WGPUDeviceLostReason_CallbackCancelled) {
        int32_t why = reason == WGPUDeviceLostReason_Destroyed ? GPUSEAM_LOSS_DESTROYED : GPUSEAM_LOSS_UNKNOWN;
        record_loss(s, why, report_of(GPUSEAM_KIND_UNKNOWN, message));
    }
#ifdef __EMSCRIPTEN__
    gpuseam_state_release(s);   // the hold the lost callback kept until it fired
#endif
}

int32_t gpuseam_state_watched(gpuseam_state *s) { return s != NULL && s->watched; }

gpuseam_errors *gpuseam_state_take_errors(gpuseam_state *s) {
    if (s == NULL) return NULL;
    state_lock(s);
    int empty = s->count == 0 && s->dropped == 0;
    state_unlock(s);
    if (empty) return NULL;
    gpuseam_errors *e = (gpuseam_errors *)malloc(sizeof *e);
    if (e == NULL) return NULL;   // the reports stay in the ring for the next drain
    state_lock(s);
    e->count = s->count;
    e->dropped = s->dropped;
    for (int32_t i = 0; i < s->count; i++) e->reports[i] = s->ring[(s->head + i) % GPUSEAM_RING];
    s->head = 0;
    s->count = 0;
    s->dropped = 0;
    state_unlock(s);
    return e;
}

int32_t gpuseam_errors_count(gpuseam_errors *e) { return e == NULL ? 0 : e->count; }
int64_t gpuseam_errors_dropped(gpuseam_errors *e) { return e == NULL ? 0 : e->dropped; }
int32_t gpuseam_errors_kind(gpuseam_errors *e, int32_t at) { return e->reports[at].kind; }
int32_t gpuseam_errors_length(gpuseam_errors *e, int32_t at) { return e->reports[at].length; }
const uint8_t *gpuseam_errors_message(gpuseam_errors *e, int32_t at) { return (const uint8_t *)e->reports[at].message; }

void gpuseam_errors_free(gpuseam_errors *e) {
    if (e == NULL) return;
    for (int32_t i = 0; i < e->count; i++) free(e->reports[i].message);
    free(e);
}

// ---- a device's error scopes ---------------------------------------------------------------------------------------
//
// Natively the seam keeps them, over the uncaptured callback, so neither of wgpu-native's aborting scope paths (an
// Internal filter, a pop with none pushed) is reachable. On the web they are the browser's, and the seam keeps their
// order, so a pop out of order is refused on both legs and the browser's stack is popped only from its top.

static void scope_free(gpuseam_scope *sc) {
    free(sc->error.message);
    wgpuDeviceRelease(sc->device);
    gpuseam_state_release(sc->state);
    free(sc);
}

// The innermost scope `thread` has open on the device, under the lock.
static gpuseam_scope *innermost(gpuseam_state *s, const void *thread) {
    for (gpuseam_scope *sc = s->top; sc != NULL; sc = sc->below) {
        if (sc->thread == thread) return sc;
    }
    return NULL;
}

static void unlink_scope(gpuseam_state *s, gpuseam_scope *sc) {
    gpuseam_scope **at = &s->top;
    while (*at != sc) at = &(*at)->below;
    *at = sc->below;
    sc->below = NULL;
}

// Under the lock: pop the orphans now innermost on `thread`, so the stack never jams. What one had caught goes to the
// channel, natively now and on the web when the browser answers its pop. They are handed back in the order popped,
// linked through `below`, for the caller to finish outside the lock.
static gpuseam_scope *collapse(gpuseam_state *s, const void *thread) {
    gpuseam_scope *done = NULL;
    gpuseam_scope **tail = &done;
    for (;;) {
        gpuseam_scope *sc = innermost(s, thread);
        if (sc == NULL || !sc->orphaned) break;
        unlink_scope(s, sc);
#ifndef __EMSCRIPTEN__
        if (sc->caught) {
            print_line(printed_line(s, &sc->error));   // a scope abandoned out of order that caught an error: rare
            ring_put(s, &sc->error);
            sc->caught = 0;
        }
#endif
        *tail = sc;
        tail = &sc->below;
    }
    return done;
}

#ifdef __EMSCRIPTEN__
static WGPUErrorFilter filter_value(int32_t filter) {
    if (filter == GPUSEAM_FILTER_OUT_OF_MEMORY) return WGPUErrorFilter_OutOfMemory;
    if (filter == GPUSEAM_FILTER_INTERNAL) return WGPUErrorFilter_Internal;
    return WGPUErrorFilter_Validation;
}

static void browser_pop(gpuseam_scope *sc, WGPUPopErrorScopeCallback callback) {
    WGPUPopErrorScopeCallbackInfo ci;
    memset(&ci, 0, sizeof ci);
    ci.mode = WGPUCallbackMode_AllowSpontaneous;
    ci.callback = callback;
    ci.userdata1 = sc;
    wgpuDevicePopErrorScope(sc->device, ci);
}

// An orphan's answer: what it caught goes to the channel.
static void on_orphan_popped(WGPUPopErrorScopeStatus status, WGPUErrorType type, WGPUStringView message, void *u1, void *u2) {
    (void)u2;
    gpuseam_scope *sc = (gpuseam_scope *)u1;
    if (status == WGPUPopErrorScopeStatus_Success && type != WGPUErrorType_NoError) {
        gpuseam_report r = report_of(kind_of(type), message);
        state_lock(sc->state);
        char *line = printed_line(sc->state, &r);
        ring_put(sc->state, &r);
        state_unlock(sc->state);
        print_line(line);
    }
    scope_free(sc);
}

static void on_scope_popped(WGPUPopErrorScopeStatus status, WGPUErrorType type, WGPUStringView message, void *u1, void *u2) {
    (void)u2;
    gpuseam_scope *sc = (gpuseam_scope *)u1;
    int outcome = GPUSEAM_READY;
    if (status != WGPUPopErrorScopeStatus_Success) {
        sc->error = report_of(GPUSEAM_KIND_UNKNOWN, message);
        outcome = GPUSEAM_FAILED;
    } else if (type != WGPUErrorType_NoError) {
        sc->error = report_of(kind_of(type), message);
        sc->caught = 1;
    }
    int expected = GPUSEAM_PENDING;
    if (!atomic_compare_exchange_strong_explicit(&sc->popped, &expected, outcome, memory_order_acq_rel, memory_order_acquire)) {
        scope_free(sc);   // ABANDONED
    }
}
#endif

// The orphans `collapse` handed back: freed natively, popped in the browser on the web.
static void finish_orphans(gpuseam_scope *done) {
    while (done != NULL) {
        gpuseam_scope *next = done->below;
#ifdef __EMSCRIPTEN__
        browser_pop(done, on_orphan_popped);
#else
        scope_free(done);
#endif
        done = next;
    }
}

gpuseam_scope *gpuseam_scope_push(gpuseam_state *s, WGPUDevice device, int32_t filter) {
    if (s == NULL || device == NULL) return NULL;
    gpuseam_scope *sc = (gpuseam_scope *)calloc(1, sizeof *sc);
    if (sc == NULL) return NULL;
    gpuseam_state_hold(s);
    sc->state = s;
    wgpuDeviceAddRef(device);
    sc->device = device;
    sc->thread = THIS_THREAD;
    sc->filter = filter;
    atomic_init(&sc->popped, GPUSEAM_PENDING);
#ifdef __EMSCRIPTEN__
    wgpuDevicePushErrorScope(device, filter_value(filter));
#endif
    state_lock(s);
    sc->below = s->top;
    s->top = sc;
    state_unlock(s);
    return sc;
}

int32_t gpuseam_scope_pop(gpuseam_scope *sc) {
    gpuseam_state *s = sc->state;
    state_lock(s);
    if (innermost(s, sc->thread) != sc) {
        sc->orphaned = 1;   // its holder is done with it: popped once the scopes above it are
        state_unlock(s);
        return GPUSEAM_SCOPE_OUT_OF_ORDER;
    }
    unlink_scope(s, sc);
    gpuseam_scope *done = collapse(s, sc->thread);
    state_unlock(s);
#ifdef __EMSCRIPTEN__
    browser_pop(sc, on_scope_popped);
#else
    atomic_store_explicit(&sc->popped, GPUSEAM_READY, memory_order_release);
#endif
    finish_orphans(done);
    return 0;
}

void gpuseam_scope_abandon(gpuseam_scope *sc) {
    if (sc == NULL) return;
    gpuseam_state *s = sc->state;
    state_lock(s);
    sc->orphaned = 1;
    gpuseam_scope *done = collapse(s, sc->thread);
    state_unlock(s);
    finish_orphans(done);
}

int32_t gpuseam_scope_poll(gpuseam_scope *sc) { return (int32_t)atomic_load_explicit(&sc->popped, memory_order_acquire); }
int32_t gpuseam_scope_caught(gpuseam_scope *sc) { return gpuseam_scope_poll(sc) == GPUSEAM_READY && sc->caught; }
int32_t gpuseam_scope_kind(gpuseam_scope *sc) { return gpuseam_scope_poll(sc) == GPUSEAM_PENDING ? 0 : sc->error.kind; }
int32_t gpuseam_scope_length(gpuseam_scope *sc) {
    return gpuseam_scope_poll(sc) == GPUSEAM_PENDING ? 0 : sc->error.length;
}
const uint8_t *gpuseam_scope_message(gpuseam_scope *sc) {
    return gpuseam_scope_poll(sc) == GPUSEAM_PENDING ? NULL : (const uint8_t *)sc->error.message;
}

void gpuseam_scope_drop_popped(gpuseam_scope *sc) {
    if (sc == NULL) return;
    int expected = GPUSEAM_PENDING;
    if (atomic_compare_exchange_strong_explicit(&sc->popped, &expected, GPUSEAM_ABANDONED, memory_order_acq_rel, memory_order_acquire)) {
        return;   // the web's answer is still owed, and frees the scope when it comes
    }
    scope_free(sc);
}

int32_t gpuseam_state_lost(gpuseam_state *s) {
    int32_t why = s == NULL ? 0 : (int32_t)atomic_load_explicit(&s->lost, memory_order_acquire);
    return why > 0 ? why : 0;   // -1 is record_loss's claim, its words not yet in place
}
int32_t gpuseam_state_lost_length(gpuseam_state *s) { return gpuseam_state_lost(s) != 0 ? s->lost_length : 0; }
const uint8_t *gpuseam_state_lost_message(gpuseam_state *s) {
    return gpuseam_state_lost(s) != 0 ? (const uint8_t *)s->lost_message : NULL;
}

// ---- an adapter on its way ----------------------------------------------------------------------------------------

struct gpuseam_adapter_request {
    atomic_int state;
    WGPUInstance instance;   // a reference held while the slot lives, for its events
    WGPUAdapter adapter;
    char message[GPUSEAM_MESSAGE_BYTES];
    int32_t message_length;
};

static void adapter_request_free(gpuseam_adapter_request *r) {
    if (r->adapter != NULL) wgpuAdapterRelease(r->adapter);
    if (r->instance != NULL) wgpuInstanceRelease(r->instance);
    free(r);
}

#if !defined(__EMSCRIPTEN__) && defined(_WIN32)
static void report_fxc(WGPUAdapter adapter);   // below, after <windows.h>
#endif

static void on_adapter(WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView message, void *u1, void *u2) {
    (void)u2;
    gpuseam_adapter_request *r = (gpuseam_adapter_request *)u1;
    int outcome = GPUSEAM_READY;
    if (status != WGPURequestAdapterStatus_Success || adapter == NULL) {
        r->message_length = keep_message(message, r->message);
        if (r->message_length == 0) r->message_length = keep_text("WebGPU offered no adapter", r->message);
        outcome = status == WGPURequestAdapterStatus_Unavailable ? GPUSEAM_UNAVAILABLE : GPUSEAM_FAILED;
    } else {
        r->adapter = adapter;
#if !defined(__EMSCRIPTEN__) && defined(_WIN32)
        report_fxc(adapter);
#endif
    }
    int expected = GPUSEAM_PENDING;
    if (!atomic_compare_exchange_strong_explicit(&r->state, &expected, outcome, memory_order_acq_rel, memory_order_acquire)) {
        adapter_request_free(r);   // ABANDONED
    }
}

gpuseam_adapter_request *gpuseam_request_adapter(WGPUInstance instance, WGPUSurface compatible, int32_t power,
                                                 int32_t fallback) {
    gpuseam_adapter_request *r = (gpuseam_adapter_request *)calloc(1, sizeof *r);
    if (r == NULL) return NULL;
    atomic_init(&r->state, GPUSEAM_PENDING);
    wgpuInstanceAddRef(instance);
    r->instance = instance;
    WGPURequestAdapterOptions opts;
    memset(&opts, 0, sizeof opts);
    opts.powerPreference = (WGPUPowerPreference)power;
    opts.compatibleSurface = compatible;
    opts.forceFallbackAdapter = fallback != 0;
    WGPURequestAdapterCallbackInfo ci;
    memset(&ci, 0, sizeof ci);
    ci.mode = WGPUCallbackMode_AllowSpontaneous;
    ci.callback = on_adapter;
    ci.userdata1 = r;
    wgpuInstanceRequestAdapter(instance, &opts, ci);
    return r;
}

int32_t gpuseam_adapter_request_poll(gpuseam_adapter_request *r) {
    int state = atomic_load_explicit(&r->state, memory_order_acquire);
    if (state == GPUSEAM_PENDING) {
        wgpuInstanceProcessEvents(r->instance);
        state = atomic_load_explicit(&r->state, memory_order_acquire);
    }
    return (int32_t)state;
}

WGPUAdapter gpuseam_adapter_request_take(gpuseam_adapter_request *r) {
    if (atomic_load_explicit(&r->state, memory_order_acquire) != GPUSEAM_READY) return NULL;
    WGPUAdapter a = r->adapter;
    r->adapter = NULL;
    return a;
}

int32_t gpuseam_adapter_request_message(gpuseam_adapter_request *r, uint8_t *dst, int32_t capacity) {
    int state = atomic_load_explicit(&r->state, memory_order_acquire);
    if (state != GPUSEAM_FAILED && state != GPUSEAM_UNAVAILABLE) return 0;
    return copy_out(r->message, r->message_length, dst, capacity);
}

void gpuseam_adapter_request_drop(gpuseam_adapter_request *r) {
    if (r == NULL) return;
    int expected = GPUSEAM_PENDING;
    if (atomic_compare_exchange_strong_explicit(&r->state, &expected, GPUSEAM_ABANDONED, memory_order_acq_rel, memory_order_acquire)) {
        return;   // a callback is still owed, and frees the slot when it fires
    }
    adapter_request_free(r);
}

// ---- what an adapter answers -----------------------------------------------------------------------------------------

int32_t gpuseam_adapter_info_text(WGPUAdapter adapter, int32_t which, uint8_t *dst, int32_t capacity) {
    WGPUAdapterInfo info;
    memset(&info, 0, sizeof info);
    if (wgpuAdapterGetInfo(adapter, &info) != WGPUStatus_Success) return 0;
    WGPUStringView v = which == 0 ? info.vendor : which == 1 ? info.architecture : which == 2 ? info.device : info.description;
    char kept[GPUSEAM_MESSAGE_BYTES];
    int32_t n = keep_message(v, kept);
    wgpuAdapterInfoFreeMembers(info);
    return copy_out(kept, n, dst, capacity);
}

void gpuseam_adapter_info_numbers(WGPUAdapter adapter, int32_t *backend, int32_t *kind, uint32_t *vendor_id,
                                  uint32_t *device_id) {
    WGPUAdapterInfo info;
    memset(&info, 0, sizeof info);
    *backend = 0;
    *kind = 0;
    *vendor_id = 0;
    *device_id = 0;
    if (wgpuAdapterGetInfo(adapter, &info) != WGPUStatus_Success) return;
    *backend = (int32_t)info.backendType;
    *kind = (int32_t)info.adapterType;
    *vendor_id = info.vendorID;
    *device_id = info.deviceID;
    wgpuAdapterInfoFreeMembers(info);
}

static int32_t copy_features(WGPUSupportedFeatures *f, int32_t *dst, int32_t capacity) {
    int32_t n = (int32_t)f->featureCount;
    for (int32_t i = 0; i < n && i < capacity; i++) dst[i] = (int32_t)f->features[i];
    wgpuSupportedFeaturesFreeMembers(*f);
    return n;
}

int32_t gpuseam_adapter_features(WGPUAdapter adapter, int32_t *dst, int32_t capacity) {
    WGPUSupportedFeatures f;
    memset(&f, 0, sizeof f);
    wgpuAdapterGetFeatures(adapter, &f);
    int32_t n = copy_features(&f, dst, capacity);
#ifndef __EMSCRIPTEN__
    // Timestamp queries on Metal are left out (AGENTS.gpu.md item 24): wgpu resolves them before the GPU has written them
    // (its #11237), and a set of them past the 32 Metal holds at once loses the whole device.
    WGPUAdapterInfo info;
    memset(&info, 0, sizeof info);
    if (wgpuAdapterGetInfo(adapter, &info) == WGPUStatus_Success) {
        int metal = info.backendType == WGPUBackendType_Metal;
        wgpuAdapterInfoFreeMembers(info);
        if (metal) {
            int32_t kept = 0;
            for (int32_t i = 0; i < n && i < capacity; i++) {
                if (dst[i] != (int32_t)WGPUFeatureName_TimestampQuery) dst[kept++] = dst[i];
            }
            n = kept;
        }
    }
#endif
    return n;
}

int32_t gpuseam_device_features(WGPUDevice device, int32_t *dst, int32_t capacity) {
    WGPUSupportedFeatures f;
    memset(&f, 0, sizeof f);
    wgpuDeviceGetFeatures(device, &f);
    return copy_features(&f, dst, capacity);
}

// ---- whether an adapter has given a device ---------------------------------------------------------------------------

struct gpuseam_adapter_mark {
    atomic_int holders;
    atomic_int consumed;
};

gpuseam_adapter_mark *gpuseam_adapter_mark_new(void) {
    gpuseam_adapter_mark *m = (gpuseam_adapter_mark *)calloc(1, sizeof *m);
    if (m == NULL) return NULL;
    atomic_init(&m->holders, 1);
    atomic_init(&m->consumed, 0);
    return m;
}

void gpuseam_adapter_mark_hold(gpuseam_adapter_mark *m) {
    if (m != NULL) atomic_fetch_add_explicit(&m->holders, 1, memory_order_relaxed);
}

void gpuseam_adapter_mark_release(gpuseam_adapter_mark *m) {
    if (m == NULL) return;
    if (atomic_fetch_sub_explicit(&m->holders, 1, memory_order_acq_rel) == 1) free(m);
}

int32_t gpuseam_adapter_mark_consumed(gpuseam_adapter_mark *m) {
    return m != NULL && atomic_load_explicit(&m->consumed, memory_order_acquire) != 0;
}

// ---- a refusal reported, a substitute call quieted ------------------------------------------------------------------

// A carrier for the refusal `message`: a 4-byte buffer made with `usage` and labelled with the refusal's id, its words
// kept for `report_of`. NULL when there is no device, no words, or no memory for them.
static WGPUBuffer carrier_of(WGPUDevice device, const uint8_t *message, int32_t length, WGPUBufferUsage usage) {
    if (device == NULL || message == NULL || length <= 0) return NULL;
    char *copy = (char *)malloc((size_t)length);
    if (copy == NULL) return NULL;
    memcpy(copy, message, (size_t)length);
    carried_lock();
    uint32_t id = g_carried_next++;
    if (g_carried_next == 0) g_carried_next = 1;
    free(g_carried[id % GPUSEAM_CARRIED].message);   // a refusal its device never reported, 64 refusals ago
    g_carried[id % GPUSEAM_CARRIED].id = id;
    g_carried[id % GPUSEAM_CARRIED].message = copy;
    g_carried[id % GPUSEAM_CARRIED].length = length;
    carried_unlock();
    char label[40];
    int n = snprintf(label, sizeof label, "%s%u", CARRIER_PREFIX, id);
    WGPUBufferDescriptor d;
    memset(&d, 0, sizeof d);
    d.label.data = label;
    d.label.length = n > 0 ? (size_t)n : 0;
    d.size = 4;
    d.usage = usage;
    return wgpuDeviceCreateBuffer(device, &d);
}

void gpuseam_refuse(WGPUDevice device, const uint8_t *message, int32_t length) {
    // a buffer with no usage, which the device refuses as it is made
    WGPUBuffer carrier = carrier_of(device, message, length, WGPUBufferUsage_None);
    if (carrier != NULL) wgpuBufferRelease(carrier);
}

// Inside a pass the refused command never reaches the backend, and the carrier takes its place as vertex buffer 0: a
// valid buffer made for copies alone, so its usage error is found in command order on both legs, as every other error
// in the pass is, and lands at `finish` unless an earlier one did (kyoten's .scratch/gpu4-part4/FINDINGS.md: an
// invalid carrier is reported first natively, whatever came before it).
void gpuseam_refuse_in_pass(WGPURenderPassEncoder pass, WGPUDevice device, const uint8_t *message, int32_t length) {
    if (pass == NULL) return;
    WGPUBuffer carrier = carrier_of(device, message, length, WGPUBufferUsage_CopyDst);
    if (carrier == NULL) return;
    wgpuRenderPassEncoderSetVertexBuffer(pass, 0, carrier, 0, WGPU_WHOLE_SIZE);
    wgpuBufferRelease(carrier);
}

#ifdef __EMSCRIPTEN__
static void on_quiet_popped(WGPUPopErrorScopeStatus status, WGPUErrorType type, WGPUStringView message, void *u1, void *u2) {
    (void)status; (void)type; (void)message; (void)u1; (void)u2;
}
#endif

void gpuseam_quiet_begin(WGPUDevice device) {
#ifdef __EMSCRIPTEN__
    wgpuDevicePushErrorScope(device, WGPUErrorFilter_Validation);
#else
    (void)device;
    t_quiet += 1;
#endif
}

void gpuseam_quiet_end(WGPUDevice device) {
#ifdef __EMSCRIPTEN__
    WGPUPopErrorScopeCallbackInfo ci;
    memset(&ci, 0, sizeof ci);
    ci.mode = WGPUCallbackMode_AllowSpontaneous;
    ci.callback = on_quiet_popped;
    wgpuDevicePopErrorScope(device, ci);
#else
    (void)device;
    t_quiet -= 1;
#endif
}

void gpuseam_state_keep(gpuseam_state *s, WGPUDevice device, WGPUQueue queue) {
#ifndef __EMSCRIPTEN__
    if (s == NULL || device == NULL || queue == NULL || s->queue != NULL) return;
    wgpuQueueAddRef(queue);
    s->queue = queue;
    wgpuDeviceAddRef(device);
    s->device = device;
#else
    (void)s; (void)device; (void)queue;
#endif
}

// ---- a read-only depth on Direct3D 12, below wgpu-native 30 ---------------------------------------------------------

#ifndef __EMSCRIPTEN__
// Whether `device` takes a depth or stencil texture made for rendering alone through a read-only attachment: not on
// Direct3D 12 below wgpu-native 30. wgpu 29 moves such an attachment into a shader-resource state, which Direct3D 12
// refuses on a resource made without one (D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE, set where the usage lacks
// TextureBinding), and the device is lost (tests/facts, `rodepth`). wgpu #9346 fixed it, first in wgpu 30; wgpu-native's
// newest, v29.0.1.1, is on wgpu 29.0.1. The version is wgpu-native's own, its parts a byte each, the major first. Asked of
// the adapter a device is requested from, since wgpu-native v29 leaves wgpuDeviceGetAdapterInfo unimplemented (a panic).
static int32_t loses_read_only_depth(WGPUAdapter adapter) {
    if ((wgpuGetVersion() >> 24) >= 30) return 0;
    WGPUAdapterInfo info;
    memset(&info, 0, sizeof info);
    if (wgpuAdapterGetInfo(adapter, &info) != WGPUStatus_Success) return 0;
    int32_t d3d12 = info.backendType == WGPUBackendType_D3D12;
    wgpuAdapterInfoFreeMembers(info);
    return d3d12;
}
#endif

int32_t gpuseam_read_only_held(gpuseam_state *s) {
    if (s == NULL) return 0;
    return atomic_load_explicit(&s->read_only_held, memory_order_relaxed) != 0;
}

// ---- a device that can no longer take work ---------------------------------------------------------------------------

#ifndef __EMSCRIPTEN__
// Natively, whether `s`'s device can still take work, asked before every submit. wgpu-native ends the process in a panic
// at a submit to a lost or destroyed device ("Error in wgpuQueueSubmit … Parent device is lost"), a map's own empty
// submit included, where a browser treats one as a no-op (kyoten's .scratch/warp-lost/: a read-only depth pass loses a
// D3D12 device on wgpu-native v29). An encoder created quietly and released unfinished answers (GPU-19, item 18):
// wgpu-core checks the device before it makes one, and on a lost or destroyed device wgpu-native reports the loss inside
// the call, to the lost callback, which records it (tests/facts, `lostcreate`); on a working device it reports nothing.
// It is never finished: wgpu-native keeps every command buffer released unsubmitted for good (wgpu-native #638, the
// facts' `unsubmittedkept`), which with a write pending held about 2.6 MB a submit on Vulkan and 1.2 MB on Direct3D 12,
// until a submit panicked; an encoder it always drops. An error the call reports another way records the loss in its
// words, so `device.lost()` answers either way. An adopted device has no device kept here, and is taken to work, as its
// maker vouches for it.
static int32_t takes_work(gpuseam_state *s) {
    if (s == NULL || s->device == NULL) return 1;
    if (atomic_load_explicit(&s->lost, memory_order_acquire) != 0) return 0;
    gpuseam_state *outer = t_probing;
    gpuseam_report outer_said = t_probe_said;
    t_probing = s;
    t_probe_said.message = NULL;
    t_probe_said.length = 0;
    t_quiet += 1;
    WGPUCommandEncoder e = wgpuDeviceCreateCommandEncoder(s->device, NULL);
    t_quiet -= 1;
    gpuseam_report said = t_probe_said;
    t_probing = outer;
    t_probe_said = outer_said;
    if (e != NULL) wgpuCommandEncoderRelease(e);
    if (said.message != NULL || said.length != 0) {
        record_loss(s, GPUSEAM_LOSS_UNKNOWN, said);
        return 0;
    }
    return atomic_load_explicit(&s->lost, memory_order_acquire) == 0;
}
#endif

// A command buffer submitted: natively only to a device that can still take work, so a submit to a lost one goes nowhere,
// as in a browser, and never ends the process.
void gpuseam_queue_submit(WGPUQueue queue, gpuseam_state *state, WGPUCommandBuffer commands) {
#ifndef __EMSCRIPTEN__
    if (!takes_work(state)) return;
#else
    (void)state;
#endif
    wgpuQueueSubmit(queue, 1, &commands);
}

// ---- a device on its way ---------------------------------------------------------------------------------------------

struct gpuseam_device_request {
    atomic_int state;
    WGPUInstance instance;          // the adapter's instance, for its events, or NULL; a reference held while the slot lives
    WGPUAdapter adapter;            // a reference held while the slot lives
    gpuseam_adapter_mark *mark;     // the adapter's, held while the slot lives
    WGPUDevice device;
    gpuseam_state *errors;          // the device's state, held until the device is taken
    int32_t consumed;               // failed because the adapter had given a device
    char message[GPUSEAM_MESSAGE_BYTES];
    int32_t message_length;
};

static void request_free(gpuseam_device_request *r) {
    if (r->device != NULL) wgpuDeviceRelease(r->device);
    if (r->adapter != NULL) wgpuAdapterRelease(r->adapter);
    if (r->instance != NULL) wgpuInstanceRelease(r->instance);
    gpuseam_adapter_mark_release(r->mark);
    gpuseam_state_release(r->errors);
    free(r);
}

static const char CONSUMED_WORDS[] = "the adapter has already given a device: WebGPU gives an adapter one, so request another adapter";

#if defined(__EMSCRIPTEN__)
// js/gpuseam.js: try WebGPU's three canvas formats on a canvas of the seam's own with `device`, once a page.
extern void gpuseam_web_learn_canvas_formats(WGPUDevice device);
#endif

static void on_device(WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView message, void *u1, void *u2) {
    (void)u2;
    gpuseam_device_request *r = (gpuseam_device_request *)u1;
    int outcome = GPUSEAM_READY;
    if (status != WGPURequestDeviceStatus_Success || device == NULL) {
        // A request that settles after another of the same adapter was granted fails as consumed, whatever the
        // implementation's words: a browser refuses it as such.
        if (gpuseam_adapter_mark_consumed(r->mark)) {
            r->consumed = 1;
            r->message_length = keep_text(CONSUMED_WORDS, r->message);
        } else {
            r->message_length = keep_message(message, r->message);
            if (r->message_length == 0) r->message_length = keep_text("the adapter gave no device", r->message);
        }
        outcome = GPUSEAM_FAILED;
    } else if (r->mark != NULL && atomic_exchange_explicit(&r->mark->consumed, 1, memory_order_acq_rel) != 0) {
        // Granted where another request of the adapter was granted first: WebGPU would have refused it.
        wgpuDeviceRelease(device);
        r->consumed = 1;
        r->message_length = keep_text(CONSUMED_WORDS, r->message);
        outcome = GPUSEAM_FAILED;
    } else {
        r->device = device;
#if defined(__EMSCRIPTEN__)
        gpuseam_web_learn_canvas_formats(device);   // which canvas formats the browser takes, asked once a device exists
#endif
    }
    int expected = GPUSEAM_PENDING;
    if (!atomic_compare_exchange_strong_explicit(&r->state, &expected, outcome, memory_order_acq_rel, memory_order_acquire)) {
        request_free(r);   // ABANDONED
    }
}

gpuseam_device_request *gpuseam_adapter_request_device(WGPUInstance instance, WGPUAdapter adapter,
                                                       gpuseam_adapter_mark *mark, const WGPULimits *limits,
                                                       const int32_t *features, int32_t feature_count,
                                                       int32_t print_errors) {
    gpuseam_device_request *r = (gpuseam_device_request *)calloc(1, sizeof *r);
    if (r == NULL) return NULL;
    gpuseam_adapter_mark_hold(mark);
    r->mark = mark;
    if (gpuseam_adapter_mark_consumed(mark)) {   // refused without asking WebGPU, as a browser refuses it
        r->consumed = 1;
        r->message_length = keep_text(CONSUMED_WORDS, r->message);
        atomic_init(&r->state, GPUSEAM_FAILED);
        return r;
    }
    r->errors = state_new(1);
    if (r->errors == NULL) { gpuseam_adapter_mark_release(mark); free(r); return NULL; }
    r->errors->print = print_errors != 0;
#ifdef __EMSCRIPTEN__
    gpuseam_state_hold(r->errors);   // the lost callback's, released when it fires
#else
    atomic_store_explicit(&r->errors->read_only_held, loses_read_only_depth(adapter), memory_order_relaxed);
#endif
    atomic_init(&r->state, GPUSEAM_PENDING);
    if (instance != NULL) wgpuInstanceAddRef(instance);
    r->instance = instance;
    wgpuAdapterAddRef(adapter);
    r->adapter = adapter;
    WGPUDeviceDescriptor dd;
    memset(&dd, 0, sizeof dd);
    dd.requiredLimits = limits;
    dd.requiredFeatureCount = feature_count > 0 ? (size_t)feature_count : 0;
    dd.requiredFeatures = (const WGPUFeatureName *)features;
    dd.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowSpontaneous;
    dd.deviceLostCallbackInfo.callback = on_device_lost;
    dd.deviceLostCallbackInfo.userdata1 = r->errors;
    dd.uncapturedErrorCallbackInfo.callback = on_uncaptured_error;
    dd.uncapturedErrorCallbackInfo.userdata1 = r->errors;
    WGPURequestDeviceCallbackInfo ci;
    memset(&ci, 0, sizeof ci);
    ci.mode = WGPUCallbackMode_AllowSpontaneous;
    ci.callback = on_device;
    ci.userdata1 = r;
    wgpuAdapterRequestDevice(adapter, &dd, ci);
    return r;
}

int32_t gpuseam_device_request_poll(gpuseam_device_request *r) {
    int state = atomic_load_explicit(&r->state, memory_order_acquire);
    if (state == GPUSEAM_PENDING && r->instance != NULL) {
        wgpuInstanceProcessEvents(r->instance);
        state = atomic_load_explicit(&r->state, memory_order_acquire);
    }
    return (int32_t)state;
}

WGPUDevice gpuseam_device_request_take_device(gpuseam_device_request *r) {
    if (atomic_load_explicit(&r->state, memory_order_acquire) != GPUSEAM_READY) return NULL;
    WGPUDevice d = r->device;
    r->device = NULL;
    return d;
}

gpuseam_state *gpuseam_device_request_take_state(gpuseam_device_request *r) {
    if (atomic_load_explicit(&r->state, memory_order_acquire) != GPUSEAM_READY) return NULL;
    gpuseam_state *s = r->errors;
    r->errors = NULL;
    return s;
}

int32_t gpuseam_device_request_message(gpuseam_device_request *r, uint8_t *dst, int32_t capacity) {
    if (atomic_load_explicit(&r->state, memory_order_acquire) != GPUSEAM_FAILED) return 0;
    return copy_out(r->message, r->message_length, dst, capacity);
}

int32_t gpuseam_device_request_consumed(gpuseam_device_request *r) {
    if (atomic_load_explicit(&r->state, memory_order_acquire) != GPUSEAM_FAILED) return 0;
    return r->consumed;
}

void gpuseam_device_request_drop(gpuseam_device_request *r) {
    if (r == NULL) return;
    int expected = GPUSEAM_PENDING;
    if (atomic_compare_exchange_strong_explicit(&r->state, &expected, GPUSEAM_ABANDONED, memory_order_acq_rel, memory_order_acquire)) {
        return;   // a callback is still owed, and frees the slot when it fires
    }
    request_free(r);
}

// ---- a buffer map ----------------------------------------------------------------------------------------------------

struct gpuseam_map {
    atomic_int state;
    WGPUBuffer buffer;   // a reference held while the slot lives
    size_t offset;
    size_t size;
    const uint8_t *bytes;   // the mapped range, once asked for: valid until the unmap
    char message[GPUSEAM_MESSAGE_BYTES];
    int32_t message_length;
};

static void map_free(gpuseam_map *m) {
    wgpuBufferRelease(m->buffer);
    free(m);
}

static void on_mapped(WGPUMapAsyncStatus status, WGPUStringView message, void *u1, void *u2) {
    (void)u2;
    gpuseam_map *m = (gpuseam_map *)u1;
    int outcome = GPUSEAM_READY;
    if (status != WGPUMapAsyncStatus_Success) {
        m->message_length = keep_message(message, m->message);
        if (m->message_length == 0) m->message_length = keep_text("the buffer could not be mapped", m->message);
        outcome = GPUSEAM_FAILED;
    }
    int expected = GPUSEAM_PENDING;
    if (!atomic_compare_exchange_strong_explicit(&m->state, &expected, outcome, memory_order_acq_rel, memory_order_acquire)) {
        if (outcome == GPUSEAM_READY) wgpuBufferUnmap(m->buffer);
        map_free(m);   // ABANDONED
    }
}

gpuseam_map *gpuseam_map_async(WGPUBuffer buffer, gpuseam_state *state, uint64_t mode, size_t offset, size_t size) {
    gpuseam_map *m = (gpuseam_map *)calloc(1, sizeof *m);
    if (m == NULL) return NULL;
    atomic_init(&m->state, GPUSEAM_PENDING);
    wgpuBufferAddRef(buffer);
    m->buffer = buffer;
    m->offset = offset;
    m->size = size;
#ifndef __EMSCRIPTEN__
    // wgpu-native keeps a queue's writes until its next submit, where WebGPU has a map see every write made before it
    // (kyoten's .scratch/gpu4-part2: a map with no submit between read the old bytes), so an empty submit sends them,
    // once the device is known to take work: a map of a lost device fails at once, as a browser's does.
    if (state != NULL && state->queue != NULL) {
        if (!takes_work(state)) {
            m->message_length = keep_text("the device is lost, so its buffer cannot be mapped", m->message);
            atomic_store_explicit(&m->state, GPUSEAM_FAILED, memory_order_release);
            return m;
        }
        wgpuQueueSubmit(state->queue, 0, NULL);
    }
#else
    (void)state;
#endif
    WGPUBufferMapCallbackInfo ci;
    memset(&ci, 0, sizeof ci);
    ci.mode = WGPUCallbackMode_AllowSpontaneous;
    ci.callback = on_mapped;
    ci.userdata1 = m;
    wgpuBufferMapAsync(buffer, (WGPUMapMode)mode, offset, size, ci);
    return m;
}

int32_t gpuseam_map_poll(gpuseam_map *m) { return (int32_t)atomic_load_explicit(&m->state, memory_order_acquire); }

int32_t gpuseam_map_message(gpuseam_map *m, uint8_t *dst, int32_t capacity) {
    if (atomic_load_explicit(&m->state, memory_order_acquire) != GPUSEAM_FAILED) return 0;
    return copy_out(m->message, m->message_length, dst, capacity);
}

// The range is asked for once and kept until the unmap: a browser refuses a second mapped range over the first, which
// emdawnwebgpu answers with NULL, where wgpu-native hands the same range again.
const uint8_t *gpuseam_map_bytes(gpuseam_map *m) {
    if (atomic_load_explicit(&m->state, memory_order_acquire) != GPUSEAM_READY) return NULL;
    if (m->bytes == NULL) m->bytes = (const uint8_t *)wgpuBufferGetConstMappedRange(m->buffer, m->offset, m->size);
    return m->bytes;
}

void gpuseam_map_drop(gpuseam_map *m) {
    if (m == NULL) return;
    int expected = GPUSEAM_PENDING;
    if (atomic_compare_exchange_strong_explicit(&m->state, &expected, GPUSEAM_ABANDONED, memory_order_acq_rel, memory_order_acquire)) {
        return;   // the map's callback is still owed, and frees the slot when it fires
    }
    if (expected == GPUSEAM_READY) wgpuBufferUnmap(m->buffer);
    map_free(m);
}

// ---- a shader module and its compilation messages -------------------------------------------------------------------

WGPUShaderModule gpuseam_create_shader_module(WGPUDevice device, const uint8_t *code, int32_t code_length,
                                              const uint8_t *label, int32_t label_length, uint8_t **observed,
                                              int32_t *observed_length) {
    WGPUShaderSourceWGSL wgsl;
    memset(&wgsl, 0, sizeof wgsl);
    wgsl.chain.sType = WGPUSType_ShaderSourceWGSL;
    wgsl.code.data = (const char *)code;
    wgsl.code.length = code_length > 0 ? (size_t)code_length : 0;
    WGPUShaderModuleDescriptor d;
    memset(&d, 0, sizeof d);
    d.nextInChain = &wgsl.chain;
    d.label.data = (const char *)label;
    d.label.length = label_length > 0 ? (size_t)label_length : 0;
    *observed = NULL;
    *observed_length = 0;
    gpuseam_report seen = { 0, NULL, 0 };
    gpuseam_report *outer = t_observed;
    t_observed = &seen;
    WGPUShaderModule m = wgpuDeviceCreateShaderModule(device, &d);
    t_observed = outer;
    *observed = (uint8_t *)seen.message;
    *observed_length = seen.length;
    return m;
}

void gpuseam_free_bytes(uint8_t *bytes) { free(bytes); }

typedef struct {
    int32_t type;
    uint64_t line, line_pos, offset, length;
    char *text;
    int32_t text_length;
} gpuseam_compilation_entry;

struct gpuseam_compilation {
    atomic_int state;
    WGPUShaderModule module;   // a reference held while the slot lives
    gpuseam_compilation_entry *entries;
    int32_t count;
    char message[GPUSEAM_MESSAGE_BYTES];
    int32_t message_length;
};

static void compilation_free(gpuseam_compilation *c) {
    for (int32_t i = 0; i < c->count; i++) free(c->entries[i].text);
    free(c->entries);
    if (c->module != NULL) wgpuShaderModuleRelease(c->module);
    free(c);
}

#ifdef __EMSCRIPTEN__
static void on_compilation_info(WGPUCompilationInfoRequestStatus status, WGPUCompilationInfo const *info, void *u1,
                                void *u2) {
    (void)u2;
    gpuseam_compilation *c = (gpuseam_compilation *)u1;
    int outcome = GPUSEAM_READY;
    if (status != WGPUCompilationInfoRequestStatus_Success || info == NULL) {
        c->message_length = keep_text("the shader module's compilation messages were not answered", c->message);
        outcome = GPUSEAM_FAILED;
    } else if (info->messageCount > 0) {
        c->entries = (gpuseam_compilation_entry *)calloc(info->messageCount, sizeof *c->entries);
        if (c->entries == NULL) {
            c->message_length = keep_text("out of memory for the compilation messages", c->message);
            outcome = GPUSEAM_FAILED;
        } else {
            for (size_t i = 0; i < info->messageCount; i++) {
                const WGPUCompilationMessage *m = &info->messages[i];
                gpuseam_compilation_entry *e = &c->entries[i];
                e->type = (int32_t)m->type;
                e->line = m->lineNum;
                e->line_pos = m->linePos;
                e->offset = m->offset;
                e->length = m->length;
                gpuseam_report r = report_of(0, m->message);
                e->text = r.message;
                e->text_length = r.length;
            }
            c->count = (int32_t)info->messageCount;
        }
    }
    int expected = GPUSEAM_PENDING;
    if (!atomic_compare_exchange_strong_explicit(&c->state, &expected, outcome, memory_order_acq_rel, memory_order_acquire)) {
        compilation_free(c);   // ABANDONED
    }
}
#endif

gpuseam_compilation *gpuseam_compilation_request(WGPUShaderModule module) {
#ifdef __EMSCRIPTEN__
    gpuseam_compilation *c = (gpuseam_compilation *)calloc(1, sizeof *c);
    if (c == NULL) return NULL;
    atomic_init(&c->state, GPUSEAM_PENDING);
    wgpuShaderModuleAddRef(module);
    c->module = module;
    WGPUCompilationInfoCallbackInfo ci;
    memset(&ci, 0, sizeof ci);
    ci.mode = WGPUCallbackMode_AllowSpontaneous;
    ci.callback = on_compilation_info;
    ci.userdata1 = c;
    wgpuShaderModuleGetCompilationInfo(module, ci);
    return c;
#else
    (void)module;
    return NULL;
#endif
}

int32_t gpuseam_compilation_poll(gpuseam_compilation *c) {
    return (int32_t)atomic_load_explicit(&c->state, memory_order_acquire);
}

int32_t gpuseam_compilation_count(gpuseam_compilation *c) {
    return gpuseam_compilation_poll(c) == GPUSEAM_READY ? c->count : 0;
}

void gpuseam_compilation_place(gpuseam_compilation *c, int32_t at, int32_t *type, uint64_t *line, uint64_t *line_pos,
                               uint64_t *offset, uint64_t *length) {
    const gpuseam_compilation_entry *e = &c->entries[at];
    *type = e->type;
    *line = e->line;
    *line_pos = e->line_pos;
    *offset = e->offset;
    *length = e->length;
}

int32_t gpuseam_compilation_text_length(gpuseam_compilation *c, int32_t at) { return c->entries[at].text_length; }
const uint8_t *gpuseam_compilation_text(gpuseam_compilation *c, int32_t at) { return (const uint8_t *)c->entries[at].text; }

int32_t gpuseam_compilation_message(gpuseam_compilation *c, uint8_t *dst, int32_t capacity) {
    if (gpuseam_compilation_poll(c) != GPUSEAM_FAILED) return 0;
    return copy_out(c->message, c->message_length, dst, capacity);
}

void gpuseam_compilation_drop(gpuseam_compilation *c) {
    if (c == NULL) return;
    int expected = GPUSEAM_PENDING;
    if (atomic_compare_exchange_strong_explicit(&c->state, &expected, GPUSEAM_ABANDONED, memory_order_acq_rel, memory_order_acquire)) {
        return;   // the browser's answer is still owed, and frees the slot when it comes
    }
    compilation_free(c);
}

// ---- finishing an encoder -------------------------------------------------------------------------------------------

WGPUCommandBuffer gpuseam_encoder_finish(WGPUCommandEncoder encoder, gpuseam_state *state, int32_t *failed) {
    gpuseam_state *outer = t_finishing;
    int32_t outer_failed = t_finish_failed;
    t_finishing = state;
    t_finish_failed = 0;
    WGPUCommandBuffer commands = wgpuCommandEncoderFinish(encoder, NULL);
    *failed = state != NULL && t_finish_failed;
    t_finishing = outer;
    t_finish_failed = outer_failed;
    return commands;
}

#ifndef __EMSCRIPTEN__
// Every query of `set` written once, by commands submitted here: an occlusion query by one that counts nothing, which
// reads 0 as WebGPU has it, and a timestamp by an empty pass's end, two a pass. Its errors are not the program's, so they
// are quiet, and commands that failed are not submitted, which would end the program.
static void write_each_query(WGPUDevice device, gpuseam_state *state, WGPUQuerySet set, const WGPUQuerySetDescriptor *descriptor) {
    uint32_t count = descriptor->count;
    if (set == NULL || count == 0 || count > 4096) return;   // a set the device refused
    if (descriptor->type == WGPUQueryType_Timestamp && !wgpuDeviceHasFeature(device, WGPUFeatureName_TimestampQuery)) return;
    t_quiet += 1;
    WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(device, NULL);
    WGPUTexture target = NULL;
    WGPUTextureView view = NULL;
    if (descriptor->type == WGPUQueryType_Timestamp) {
        for (uint32_t i = 0; i < count; i += 2) {
            WGPUPassTimestampWrites times;
            memset(&times, 0, sizeof times);
            times.querySet = set;
            times.beginningOfPassWriteIndex = i;
            times.endOfPassWriteIndex = i + 1 < count ? i + 1 : WGPU_QUERY_SET_INDEX_UNDEFINED;
            WGPUComputePassDescriptor desc;
            memset(&desc, 0, sizeof desc);
            desc.timestampWrites = &times;
            WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(encoder, &desc);
            wgpuComputePassEncoderEnd(pass);
            wgpuComputePassEncoderRelease(pass);
        }
    } else {
        // a pass needs an attachment: one texel, dropped with the commands
        WGPUTextureDescriptor texel;
        memset(&texel, 0, sizeof texel);
        texel.usage = WGPUTextureUsage_RenderAttachment;
        texel.dimension = WGPUTextureDimension_2D;
        texel.size.width = 1;
        texel.size.height = 1;
        texel.size.depthOrArrayLayers = 1;
        texel.format = WGPUTextureFormat_R8Unorm;
        texel.mipLevelCount = 1;
        texel.sampleCount = 1;
        target = wgpuDeviceCreateTexture(device, &texel);
        view = wgpuTextureCreateView(target, NULL);
        WGPURenderPassColorAttachment color;
        memset(&color, 0, sizeof color);
        color.view = view;
        color.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
        color.loadOp = WGPULoadOp_Clear;
        color.storeOp = WGPUStoreOp_Discard;
        WGPURenderPassDescriptor desc;
        memset(&desc, 0, sizeof desc);
        desc.colorAttachmentCount = 1;
        desc.colorAttachments = &color;
        desc.occlusionQuerySet = set;
        WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &desc);
        for (uint32_t i = 0; i < count; i++) {
            wgpuRenderPassEncoderBeginOcclusionQuery(pass, i);
            wgpuRenderPassEncoderEndOcclusionQuery(pass);
        }
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
    }
    int32_t failed = 0;
    WGPUCommandBuffer commands = gpuseam_encoder_finish(encoder, state, &failed);
    if (!failed) {
        WGPUQueue queue = wgpuDeviceGetQueue(device);
        wgpuQueueSubmit(queue, 1, &commands);
        wgpuQueueRelease(queue);
    }
    wgpuCommandBufferRelease(commands);
    if (view != NULL) wgpuTextureViewRelease(view);
    if (target != NULL) wgpuTextureRelease(target);
    wgpuCommandEncoderRelease(encoder);
    t_quiet -= 1;
}
#endif

#ifdef __EMSCRIPTEN__
// js/gpuseam.js
extern void *gpuseam_web_begin_timed_pass(void *encoder, const void *descriptor, int32_t compute);

static int one_ended(const WGPUPassTimestampWrites *times) {
    return times != NULL && (times->beginningOfPassWriteIndex == WGPU_QUERY_SET_INDEX_UNDEFINED ||
                             times->endOfPassWriteIndex == WGPU_QUERY_SET_INDEX_UNDEFINED);
}
#endif

WGPUQuerySet gpuseam_create_query_set(WGPUDevice device, gpuseam_state *state, const WGPUQuerySetDescriptor *descriptor) {
    WGPUQuerySet set = wgpuDeviceCreateQuerySet(device, descriptor);
#ifndef __EMSCRIPTEN__
    write_each_query(device, state, set, descriptor);
#else
    (void)state;
    // emdawnwebgpu makes the set without its label, which a browser's words name it by
    wgpuQuerySetSetLabel(set, descriptor->label);
#endif
    return set;
}

WGPUComputePassEncoder gpuseam_begin_compute_pass(WGPUCommandEncoder encoder, const WGPUComputePassDescriptor *descriptor) {
#ifdef __EMSCRIPTEN__
    if (one_ended(descriptor->timestampWrites)) {
        return (WGPUComputePassEncoder)gpuseam_web_begin_timed_pass(encoder, descriptor, 1);
    }
#endif
    return wgpuCommandEncoderBeginComputePass(encoder, descriptor);
}

WGPURenderPassEncoder gpuseam_begin_render_pass(WGPUCommandEncoder encoder, const WGPURenderPassDescriptor *descriptor) {
#ifdef __EMSCRIPTEN__
    if (one_ended(descriptor->timestampWrites)) {
        return (WGPURenderPassEncoder)gpuseam_web_begin_timed_pass(encoder, descriptor, 0);
    }
#endif
    return wgpuCommandEncoderBeginRenderPass(encoder, descriptor);
}

// ---- render bundles --------------------------------------------------------------------------------------------------

// wgpu-native v29 ends the program on a render bundle it refuses, as its encoder is made and as it is finished
// (tests/facts, `abort-bundleencoder` and `abort-bundlefinish`), where WebGPU reports a validation error. So natively a
// bundle is tried out first (the owner, 2026-12-30; AGENTS.gpu.md item 23): each command is recorded in a render pass of
// the bundle's formats as well, on textures of a texel, whose encoder is finished before the bundle is. A pass is held to
// every rule a bundle is, and reports what it refuses. Only a bundle whose trial was taken is made.
//
// - The trial is never submitted, so nothing of it is drawn.
// - It always ends in one mistake, an occlusion query ended that was never begun. wgpu reports a recording's first error
//   alone, so that one says nothing before it was refused (the facts' `bundlelast`). It is there because wgpu-native
//   keeps every command buffer released unsubmitted (its #638), and a refused one is kept without what it recorded:
//   about 1 KB a trial, where a good one is kept whole, 470 KB on an NVIDIA GPU.
// - The formats alone are tried as the encoder is made, where WebGPU reports what is wrong with them, and what was taken
//   is remembered by the device's state.
// - The bundle's encoder holds a native id for each thing it is given, not the thing, and ends the program where one is
//   gone by its finish (`abort-bundlereleased`), so each is held here until then.
//
// All of it goes with wgpu-native on wgpu 31, whose bundles report to the device.
struct gpuseam_bundle {
    WGPUDevice device;                 // held
    gpuseam_state *state;              // the device's, held
    WGPURenderBundleEncoder encoder;   // natively NULL where the encoder was refused
    char *label;
    int32_t label_length;
#ifndef __EMSCRIPTEN__
    WGPUCommandEncoder trial;
    WGPURenderPassEncoder pass;
    WGPUTexture textures[GPUSEAM_BUNDLE_COLORS + 1];   // the last the depth-stencil attachment's
    WGPUTextureView views[GPUSEAM_BUNDLE_COLORS + 1];
    struct { void *handle; int32_t kind; } *held;
    int32_t held_count;
    int32_t held_room;
    int32_t short_of_memory;           // something could not be held
#endif
};

#ifndef __EMSCRIPTEN__
enum { HELD_PIPELINE, HELD_BUFFER, HELD_GROUP };

// The words of the one mistake every trial ends in, which the facts' `bundlelast` pins.
#define TRIAL_LAST "Query was stopped while there was no active query"

static void on_trial_popped(WGPUPopErrorScopeStatus status, WGPUErrorType type, WGPUStringView message, void *u1, void *u2) {
    (void)status; (void)u1; (void)u2;
    if (type != WGPUErrorType_NoError && t_trial_said.message == NULL) t_trial_said = report_of(kind_of(type), message);
}

// Between `trial_open` and `trial_close` what this thread's calls report on the device is the trial's, whose first error
// `trial_close` answers, its `message` NULL for none. An adopted device's errors never reach the package's callback, so
// there wgpu-native's own scopes catch them: they are the device's, not a thread's, so another thread's error in between
// is taken for the trial's, and the bundle refused.
static void trial_open(WGPUDevice device, gpuseam_state *state) {
    memset(&t_trial_said, 0, sizeof t_trial_said);
    if (gpuseam_state_watched(state)) {
        t_trying = state;
        return;
    }
    wgpuDevicePushErrorScope(device, WGPUErrorFilter_OutOfMemory);
    wgpuDevicePushErrorScope(device, WGPUErrorFilter_Validation);
}

static gpuseam_report trial_close(WGPUDevice device, gpuseam_state *state) {
    if (gpuseam_state_watched(state)) {
        t_trying = NULL;
    } else {
        for (int i = 0; i < 2; i++) {
            WGPUPopErrorScopeCallbackInfo ci;
            memset(&ci, 0, sizeof ci);
            ci.mode = WGPUCallbackMode_AllowSpontaneous;
            ci.callback = on_trial_popped;   // natively called inside the pop
            wgpuDevicePopErrorScope(device, ci);
        }
    }
    gpuseam_report said = t_trial_said;
    memset(&t_trial_said, 0, sizeof t_trial_said);
    return said;
}

// Whether the trial was taken: its error is the one mistake it ends in, which wgpu's words end with, so no label within
// them can pass for it.
static int trial_taken(const gpuseam_report *said) {
    int32_t n = (int32_t)sizeof TRIAL_LAST - 1, end = said->length;
    while (end > 0 && (said->message[end - 1] == '\n' || said->message[end - 1] == ' ')) end--;
    return end >= n && memcmp(said->message + end - n, TRIAL_LAST, (size_t)n) == 0;
}

// The trial's pass ended by its one mistake and its encoder finished, both released.
static void trial_finish(WGPUCommandEncoder encoder, WGPURenderPassEncoder pass) {
    wgpuRenderPassEncoderEndOcclusionQuery(pass);
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
    wgpuCommandBufferRelease(wgpuCommandEncoderFinish(encoder, NULL));
    wgpuCommandEncoderRelease(encoder);
}

// What the trial said, reported as the device's own error, `call` named where wgpu-native named the trial's.
static void trial_report(gpuseam_bundle *b, const char *what, const char *call, const gpuseam_report *said) {
    static const char nothing[] = "wgpu-native refused it without a word";
    const char *words = said->message != NULL ? said->message : nothing;
    int32_t length = said->message != NULL ? said->length : (int32_t)sizeof nothing - 1;
    static const char named[] = "In wgpu";
    int32_t from = length, to = length;   // the native call named, to be replaced
    for (int32_t i = 0; i + (int32_t)sizeof named - 1 <= length; i++) {
        if (memcmp(words + i, named, sizeof named - 1) != 0) continue;
        from = i + 3;
        to = from;
        while (to < length && words[to] != '\n' && words[to] != ' ' && words[to] != ',') to++;
        break;
    }
    size_t room = strlen(what) + (size_t)b->label_length + strlen(call) + (size_t)length + 8;
    char *text = (char *)malloc(room);
    if (text == NULL) {
        gpuseam_refuse(b->device, (const uint8_t *)words, length);
        return;
    }
    size_t n = 0;
    memcpy(text + n, what, strlen(what)); n += strlen(what);
    memcpy(text + n, " '", 2); n += 2;
    if (b->label_length > 0) memcpy(text + n, b->label, (size_t)b->label_length);
    n += (size_t)b->label_length;
    memcpy(text + n, "': ", 3); n += 3;
    memcpy(text + n, words, (size_t)from); n += (size_t)from;
    if (from < length) { memcpy(text + n, call, strlen(call)); n += strlen(call); }
    memcpy(text + n, words + to, (size_t)(length - to)); n += (size_t)(length - to);
    gpuseam_refuse(b->device, (const uint8_t *)text, (int32_t)n);
    free(text);
}

// A render pass on the trial's textures.
static WGPURenderPassEncoder trial_pass(gpuseam_bundle *b, WGPUCommandEncoder encoder, const WGPURenderBundleEncoderDescriptor *d,
                                        int32_t has_depth, int32_t has_stencil) {
    WGPURenderPassColorAttachment colors[GPUSEAM_BUNDLE_COLORS + 1];
    memset(colors, 0, sizeof colors);
    size_t count = d->colorFormatCount;
    if (count > GPUSEAM_BUNDLE_COLORS + 1) count = GPUSEAM_BUNDLE_COLORS + 1;   // one too many is refused as any more are
    // wgpu 29 ends the program on a pass whose second colour, or a later one, is a depth or stencil texture: it adds up
    // every colour's bytes before it looks at that one. Such a colour is tried alone, and refused as itself.
    size_t from = 0;
    for (size_t i = 0; i < count && i < GPUSEAM_BUNDLE_COLORS; i++) {
        if (d->colorFormats[i] >= WGPUTextureFormat_Stencil8 && d->colorFormats[i] <= WGPUTextureFormat_Depth32FloatStencil8) {
            from = i;
            count = 1;
        }
    }
    for (size_t i = 0; i < count; i++) {
        colors[i].depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
        colors[i].view = from + i < GPUSEAM_BUNDLE_COLORS ? b->views[from + i] : b->views[0];
        colors[i].loadOp = WGPULoadOp_Clear;
        colors[i].storeOp = WGPUStoreOp_Discard;
    }
    WGPURenderPassDepthStencilAttachment ds;
    memset(&ds, 0, sizeof ds);
    ds.view = b->views[GPUSEAM_BUNDLE_COLORS];
    if (has_depth) {
        ds.depthReadOnly = d->depthReadOnly;
        if (!d->depthReadOnly) {
            ds.depthLoadOp = WGPULoadOp_Clear;
            ds.depthStoreOp = WGPUStoreOp_Discard;
        }
    }
    if (has_stencil) {
        ds.stencilReadOnly = d->stencilReadOnly;
        if (!d->stencilReadOnly) {
            ds.stencilLoadOp = WGPULoadOp_Clear;
            ds.stencilStoreOp = WGPUStoreOp_Discard;
        }
    }
    WGPURenderPassDescriptor desc;
    memset(&desc, 0, sizeof desc);
    desc.label = d->label;
    desc.colorAttachmentCount = count;
    desc.colorAttachments = colors;
    if (d->depthStencilFormat != WGPUTextureFormat_Undefined) desc.depthStencilAttachment = &ds;
    return wgpuCommandEncoderBeginRenderPass(encoder, &desc);
}

static void trial_texture(gpuseam_bundle *b, size_t at, WGPUTextureFormat format, uint32_t samples, WGPUTextureUsage more) {
    if (format == WGPUTextureFormat_Undefined) return;
    // a texel, or for a compressed format, which no attachment has, a size every block divides: it is refused as such
    uint32_t side = format >= WGPUTextureFormat_BC1RGBAUnorm && format <= WGPUTextureFormat_ASTC12x12UnormSrgb ? 120 : 1;
    WGPUTextureDescriptor d;
    memset(&d, 0, sizeof d);
    d.usage = WGPUTextureUsage_RenderAttachment | more;
    d.dimension = WGPUTextureDimension_2D;
    d.size.width = side;
    d.size.height = side;
    d.size.depthOrArrayLayers = 1;
    d.format = format;
    d.mipLevelCount = 1;
    d.sampleCount = samples;
    b->textures[at] = wgpuDeviceCreateTexture(b->device, &d);
    b->views[at] = wgpuTextureCreateView(b->textures[at], NULL);
}

static gpuseam_formats formats_of(const WGPURenderBundleEncoderDescriptor *d) {
    gpuseam_formats f;
    memset(&f, 0, sizeof f);
    f.color_count = (uint32_t)d->colorFormatCount;
    for (size_t i = 0; i < d->colorFormatCount && i < GPUSEAM_BUNDLE_COLORS; i++) f.colors[i] = d->colorFormats[i];
    f.depth_stencil = d->depthStencilFormat;
    f.samples = d->sampleCount;
    f.depth_kept = d->depthReadOnly != 0;
    f.stencil_kept = d->stencilReadOnly != 0;
    return f;
}

static int formats_taken(gpuseam_state *s, const gpuseam_formats *f) {
    if (s == NULL) return 0;
    state_lock(s);
    uint32_t n = s->taken_count < GPUSEAM_FORMATS_KEPT ? s->taken_count : GPUSEAM_FORMATS_KEPT;
    int found = 0;
    for (uint32_t i = 0; i < n && !found; i++) found = memcmp(&s->taken[i], f, sizeof *f) == 0;
    state_unlock(s);
    return found;
}

static void formats_keep(gpuseam_state *s, const gpuseam_formats *f) {
    if (s == NULL) return;
    state_lock(s);
    s->taken[s->taken_count % GPUSEAM_FORMATS_KEPT] = *f;
    s->taken_count += 1;
    if (s->taken_count == 2 * GPUSEAM_FORMATS_KEPT) s->taken_count = GPUSEAM_FORMATS_KEPT;   // the same place, never 0 again
    state_unlock(s);
}

static void bundle_hold(gpuseam_bundle *b, void *handle, int32_t kind) {
    if (b->held_count == b->held_room) {
        int32_t room = b->held_room == 0 ? 16 : b->held_room * 2;
        void *more = realloc(b->held, (size_t)room * sizeof *b->held);
        if (more == NULL) {
            b->short_of_memory = 1;
            return;
        }
        b->held = more;
        b->held_room = room;
    }
    if (kind == HELD_PIPELINE) wgpuRenderPipelineAddRef((WGPURenderPipeline)handle);
    else if (kind == HELD_BUFFER) wgpuBufferAddRef((WGPUBuffer)handle);
    else wgpuBindGroupAddRef((WGPUBindGroup)handle);
    b->held[b->held_count].handle = handle;
    b->held[b->held_count].kind = kind;
    b->held_count += 1;
}

static void bundle_trial_drop(gpuseam_bundle *b) {
    if (b->pass != NULL) wgpuRenderPassEncoderRelease(b->pass);
    if (b->trial != NULL) wgpuCommandEncoderRelease(b->trial);
    b->pass = NULL;
    b->trial = NULL;
    for (int i = 0; i <= GPUSEAM_BUNDLE_COLORS; i++) {
        if (b->views[i] != NULL) wgpuTextureViewRelease(b->views[i]);
        if (b->textures[i] != NULL) wgpuTextureRelease(b->textures[i]);
        b->views[i] = NULL;
        b->textures[i] = NULL;
    }
    for (int32_t i = 0; i < b->held_count; i++) {
        if (b->held[i].kind == HELD_PIPELINE) wgpuRenderPipelineRelease((WGPURenderPipeline)b->held[i].handle);
        else if (b->held[i].kind == HELD_BUFFER) wgpuBufferRelease((WGPUBuffer)b->held[i].handle);
        else wgpuBindGroupRelease((WGPUBindGroup)b->held[i].handle);
    }
    b->held_count = 0;
}

static void bundle_try_formats(gpuseam_bundle *b, gpuseam_state *state, const WGPURenderBundleEncoderDescriptor *d,
                               int32_t has_depth, int32_t has_stencil) {
    gpuseam_formats formats = formats_of(d);
    int known = formats_taken(state, &formats);
    trial_open(b->device, state);
    for (size_t i = 0; i < d->colorFormatCount && i < GPUSEAM_BUNDLE_COLORS; i++) {
        trial_texture(b, i, d->colorFormats[i], d->sampleCount, WGPUTextureUsage_None);
    }
    // made with TextureBinding too: on Direct3D 12 wgpu before 30 loses the device in a pass that holds a depth texture
    // read-only made without it (AGENTS.gpu.md item 13)
    trial_texture(b, GPUSEAM_BUNDLE_COLORS, d->depthStencilFormat, d->sampleCount, WGPUTextureUsage_TextureBinding);
    if (!known) {
        WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(b->device, NULL);
        trial_finish(encoder, trial_pass(b, encoder, d, has_depth, has_stencil));
    }
    b->trial = wgpuDeviceCreateCommandEncoder(b->device, NULL);
    b->pass = trial_pass(b, b->trial, d, has_depth, has_stencil);
    gpuseam_report said = trial_close(b->device, state);
    if (known ? said.message == NULL : trial_taken(&said)) {
        if (!known) formats_keep(state, &formats);
        b->encoder = wgpuDeviceCreateRenderBundleEncoder(b->device, d);
    } else {
        trial_report(b, "the render bundle encoder", "wgpuDeviceCreateRenderBundleEncoder", &said);
        bundle_trial_drop(b);
    }
    free(said.message);
}
#endif

gpuseam_bundle *gpuseam_bundle_begin(WGPUDevice device, gpuseam_state *state, const WGPURenderBundleEncoderDescriptor *d,
                                     int32_t has_depth, int32_t has_stencil, int32_t refused) {
    gpuseam_bundle *b = (gpuseam_bundle *)calloc(1, sizeof *b);
    if (b == NULL) return NULL;
    wgpuDeviceAddRef(device);
    b->device = device;
    gpuseam_state_hold(state);
    b->state = state;
    if (d->label.length > 0 && (b->label = (char *)malloc(d->label.length)) != NULL) {
        memcpy(b->label, d->label.data, d->label.length);
        b->label_length = (int32_t)d->label.length;
    }
#ifdef __EMSCRIPTEN__
    (void)has_depth; (void)has_stencil;
    if (refused) gpuseam_quiet_begin(device);
    b->encoder = wgpuDeviceCreateRenderBundleEncoder(device, d);
    if (refused) gpuseam_quiet_end(device);
#else
    if (!refused) bundle_try_formats(b, state, d, has_depth, has_stencil);
#endif
    return b;
}

// Each command natively goes to the trial's pass and to the bundle's encoder, what it names held until the finish.
#ifdef __EMSCRIPTEN__
#define BUNDLE_CALL(b, in_pass, in_bundle, ...) do { if ((b) != NULL) in_bundle((b)->encoder, __VA_ARGS__); } while (0)
#define BUNDLE_HOLD(b, handle, kind) do { } while (0)
#else
#define BUNDLE_CALL(b, in_pass, in_bundle, ...) do { \
        if ((b) != NULL && (b)->encoder != NULL) { \
            in_pass((b)->pass, __VA_ARGS__); \
            in_bundle((b)->encoder, __VA_ARGS__); \
        } \
    } while (0)
#define BUNDLE_HOLD(b, handle, kind) do { if ((b) != NULL && (b)->encoder != NULL) bundle_hold(b, handle, kind); } while (0)
#endif

void gpuseam_bundle_set_pipeline(gpuseam_bundle *b, WGPURenderPipeline pipeline) {
    BUNDLE_HOLD(b, pipeline, HELD_PIPELINE);
    BUNDLE_CALL(b, wgpuRenderPassEncoderSetPipeline, wgpuRenderBundleEncoderSetPipeline, pipeline);
}
void gpuseam_bundle_set_bind_group(gpuseam_bundle *b, uint32_t index, WGPUBindGroup group, size_t count, const uint32_t *offsets) {
    BUNDLE_HOLD(b, group, HELD_GROUP);
    BUNDLE_CALL(b, wgpuRenderPassEncoderSetBindGroup, wgpuRenderBundleEncoderSetBindGroup, index, group, count, offsets);
}
void gpuseam_bundle_set_vertex_buffer(gpuseam_bundle *b, uint32_t slot, WGPUBuffer buffer, uint64_t offset, uint64_t size) {
    BUNDLE_HOLD(b, buffer, HELD_BUFFER);
    BUNDLE_CALL(b, wgpuRenderPassEncoderSetVertexBuffer, wgpuRenderBundleEncoderSetVertexBuffer, slot, buffer, offset, size);
}
void gpuseam_bundle_set_index_buffer(gpuseam_bundle *b, WGPUBuffer buffer, WGPUIndexFormat format, uint64_t offset, uint64_t size) {
    BUNDLE_HOLD(b, buffer, HELD_BUFFER);
    BUNDLE_CALL(b, wgpuRenderPassEncoderSetIndexBuffer, wgpuRenderBundleEncoderSetIndexBuffer, buffer, format, offset, size);
}
void gpuseam_bundle_draw(gpuseam_bundle *b, uint32_t vertices, uint32_t instances, uint32_t first_vertex, uint32_t first_instance) {
    BUNDLE_CALL(b, wgpuRenderPassEncoderDraw, wgpuRenderBundleEncoderDraw, vertices, instances, first_vertex, first_instance);
}
void gpuseam_bundle_draw_indexed(gpuseam_bundle *b, uint32_t indices, uint32_t instances, uint32_t first_index, int32_t base_vertex,
                                 uint32_t first_instance) {
    BUNDLE_CALL(b, wgpuRenderPassEncoderDrawIndexed, wgpuRenderBundleEncoderDrawIndexed, indices, instances, first_index, base_vertex, first_instance);
}
void gpuseam_bundle_draw_indirect(gpuseam_bundle *b, WGPUBuffer buffer, uint64_t offset) {
    BUNDLE_HOLD(b, buffer, HELD_BUFFER);
    BUNDLE_CALL(b, wgpuRenderPassEncoderDrawIndirect, wgpuRenderBundleEncoderDrawIndirect, buffer, offset);
}
void gpuseam_bundle_draw_indexed_indirect(gpuseam_bundle *b, WGPUBuffer buffer, uint64_t offset) {
    BUNDLE_HOLD(b, buffer, HELD_BUFFER);
    BUNDLE_CALL(b, wgpuRenderPassEncoderDrawIndexedIndirect, wgpuRenderBundleEncoderDrawIndexedIndirect, buffer, offset);
}

void gpuseam_bundle_refuse(gpuseam_bundle *b, const uint8_t *message, int32_t length) {
    if (b == NULL) return;
    // as inside a pass (gpuseam_refuse_in_pass)
    WGPUBuffer carrier = carrier_of(b->device, message, length, WGPUBufferUsage_CopyDst);
    if (carrier == NULL) return;
    gpuseam_bundle_set_vertex_buffer(b, 0, carrier, 0, WGPU_WHOLE_SIZE);
    wgpuBufferRelease(carrier);
}

WGPURenderBundle gpuseam_bundle_finish(gpuseam_bundle *b) {
    if (b == NULL) return NULL;
    WGPURenderBundleDescriptor d;
    memset(&d, 0, sizeof d);
    d.label.data = b->label;
    d.label.length = (size_t)b->label_length;
#ifdef __EMSCRIPTEN__
    return wgpuRenderBundleEncoderFinish(b->encoder, &d);
#else
    if (b->encoder == NULL) {
        static char invalid[] = "it is invalid, so WebGPU refuses its finish";
        gpuseam_report said = { GPUSEAM_KIND_VALIDATION, invalid, (int32_t)sizeof invalid - 1 };
        trial_report(b, "the render bundle encoder", "", &said);
        return NULL;
    }
    trial_open(b->device, b->state);
    trial_finish(b->trial, b->pass);
    b->trial = NULL;
    b->pass = NULL;
    gpuseam_report said = trial_close(b->device, b->state);
    WGPURenderBundle made = NULL;
    if (b->short_of_memory) {
        static char full[] = "there is no memory to hold what it was given";
        gpuseam_report unheld = { GPUSEAM_KIND_VALIDATION, full, (int32_t)sizeof full - 1 };
        trial_report(b, "the render bundle", "", &unheld);
    } else if (trial_taken(&said)) {
        made = wgpuRenderBundleEncoderFinish(b->encoder, &d);
    } else {
        trial_report(b, "the render bundle", "wgpuRenderBundleEncoderFinish", &said);
    }
    free(said.message);
    return made;
#endif
}

void gpuseam_bundle_drop(gpuseam_bundle *b) {
    if (b == NULL) return;
#ifndef __EMSCRIPTEN__
    bundle_trial_drop(b);
    free(b->held);
#endif
    if (b->encoder != NULL) wgpuRenderBundleEncoderRelease(b->encoder);
    wgpuDeviceRelease(b->device);
    gpuseam_state_release(b->state);
    free(b->label);
    free(b);
}

// ---- driving the callbacks -------------------------------------------------------------------------------------------

void gpuseam_device_poll(WGPUDevice device, int32_t wait) {
#ifndef __EMSCRIPTEN__
    wgpuDevicePoll(device, wait ? 1u : 0u, NULL);
#else
    (void)device; (void)wait;
#endif
}

// ---- numbers the kama side writes, held to the header ---------------------------------------------------------------

// A 2D color attachment's depthSlice is WGPU_DEPTH_SLICE_UNDEFINED, a #define the generated bindings never see.
_Static_assert(WGPU_DEPTH_SLICE_UNDEFINED == 0xFFFFFFFFu, "gpu.kama's DEPTH_SLICE_UNDEFINED");
// A limit a request leaves to WebGPU's default is WGPU_LIMIT_U32_UNDEFINED or _U64_UNDEFINED, #defines likewise unseen.
_Static_assert(WGPU_LIMIT_U32_UNDEFINED == 0xFFFFFFFFu, "gpu.kama's LIMIT_U32_UNDEFINED");
_Static_assert(WGPU_LIMIT_U64_UNDEFINED == 0xFFFFFFFFFFFFFFFFull, "gpu.kama's LIMIT_U64_UNDEFINED");
// A view's "the rest" of the mip levels and of the array layers, #defines likewise unseen.
_Static_assert(WGPU_MIP_LEVEL_COUNT_UNDEFINED == 0xFFFFFFFFu, "gpu.kama's MIP_LEVEL_COUNT_UNDEFINED");
_Static_assert(WGPU_ARRAY_LAYER_COUNT_UNDEFINED == 0xFFFFFFFFu, "gpu.kama's ARRAY_LAYER_COUNT_UNDEFINED");
_Static_assert(WGPU_COPY_STRIDE_UNDEFINED == 0xFFFFFFFFu, "gpu.kama's COPY_STRIDE_UNDEFINED");
_Static_assert(WGPU_QUERY_SET_INDEX_UNDEFINED == 0xFFFFFFFFu, "gpu.kama's QUERY_SET_INDEX_UNDEFINED");

// ---- a surface -------------------------------------------------------------------------------------------------------

#if defined(__EMSCRIPTEN__)
// js/gpuseam.js: 1 when the canvas the selector names gives a WebGPU context.
extern int32_t gpuseam_web_canvas_has_webgpu(const char *selector);
// js/gpuseam.js: emdawnwebgpu's configure, its exception caught: -1, or the length of the words it threw.
extern int32_t gpuseam_web_surface_configure(WGPUSurface surface, const WGPUSurfaceConfiguration *config, uint8_t *words,
                                             int32_t capacity);
// js/gpuseam.js: 0 when the browser refused `format` for a canvas of the seam's own, else 1.
extern int32_t gpuseam_web_canvas_takes(int32_t format);
#endif

int32_t gpuseam_surface_configure(WGPUSurface surface, int32_t kind, void *window, const WGPUSurfaceConfiguration *config,
                                  uint8_t *words, int32_t capacity) {
#if defined(__EMSCRIPTEN__)
    (void)kind; (void)window;
    return gpuseam_web_surface_configure(surface, config, words, capacity);
#else
    (void)words; (void)capacity;
#if defined(__APPLE__)
    if (kind == 4 && window != NULL) gpuseam_metal_fit(window, (int32_t)config->format);
#else
    (void)kind; (void)window;
#endif
    wgpuSurfaceConfigure(surface, config);
    return -1;
#endif
}

int32_t gpuseam_surface_format_taken(int32_t format) {
#if defined(__EMSCRIPTEN__)
    return gpuseam_web_canvas_takes(format);
#else
    (void)format;
    return 1;
#endif
}

WGPUSurface gpuseam_create_surface(WGPUInstance instance, int32_t kind, void *display, void *window) {
    WGPUSurfaceDescriptor d;
    memset(&d, 0, sizeof d);
#if defined(__EMSCRIPTEN__)
    (void)display;
    if (kind != 5 || window == NULL) return NULL;
    // A canvas the browser gives no WebGPU context is refused here: emdawnwebgpu asserts one, ending the program.
    if (!gpuseam_web_canvas_has_webgpu((const char *)window)) return NULL;
    WGPUEmscriptenSurfaceSourceCanvasHTMLSelector canvas;
    memset(&canvas, 0, sizeof canvas);
    canvas.chain.sType = WGPUSType_EmscriptenSurfaceSourceCanvasHTMLSelector;
    canvas.selector.data = (const char *)window;
    canvas.selector.length = WGPU_STRLEN;
    d.nextInChain = &canvas.chain;
    return wgpuInstanceCreateSurface(instance, &d);
#elif defined(_WIN32)
    if (kind != 1 || window == NULL) return NULL;
    WGPUSurfaceSourceWindowsHWND hwnd;
    memset(&hwnd, 0, sizeof hwnd);
    hwnd.chain.sType = WGPUSType_SurfaceSourceWindowsHWND;
    hwnd.hinstance = display;
    hwnd.hwnd = window;
    d.nextInChain = &hwnd.chain;
    return wgpuInstanceCreateSurface(instance, &d);
#elif defined(__linux__)
    // Xlib's Display and its Window, which is a number and not an address: the handle's pointer holds its value.
    if (kind != 2) return NULL;
    WGPUSurfaceSourceXlibWindow xlib;
    memset(&xlib, 0, sizeof xlib);
    xlib.chain.sType = WGPUSType_SurfaceSourceXlibWindow;
    xlib.display = display;
    xlib.window = (uint64_t)(uintptr_t)window;
    d.nextInChain = &xlib.chain;
    return wgpuInstanceCreateSurface(instance, &d);
#elif defined(__APPLE__)
    (void)display;
    if (kind != 4 || window == NULL) return NULL;
    WGPUSurfaceSourceMetalLayer metal;
    memset(&metal, 0, sizeof metal);
    metal.chain.sType = WGPUSType_SurfaceSourceMetalLayer;
    metal.layer = gpuseam_metal_layer(window);
    if (metal.layer == NULL) return NULL;
    d.nextInChain = &metal.chain;
    return wgpuInstanceCreateSurface(instance, &d);
#else
    (void)instance; (void)kind; (void)display; (void)window;
    return NULL;
#endif
}

#ifndef __EMSCRIPTEN__
#include <time.h>
#if defined(_WIN32)
#include <windows.h>
#endif
static void sleep_ms(int32_t ms) {
#if defined(_WIN32)
    Sleep((DWORD)ms);
#else
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
#endif
}
#endif

#if !defined(__EMSCRIPTEN__) && defined(_WIN32)
// DXC natively on Windows (AGENTS.gpu.md item 16): wgpu-native loads dxcompiler.dll as its instance is made when Windows'
// loader finds it beside the program or on the PATH, and compiles Direct3D 12's shaders with it; with none it compiles
// them with FXC, which stops at Shader Model 5.1, and says nothing (measured on v29.0.1.1). So the first adapter on
// Direct3D 12 to answer while dxcompiler.dll is not loaded says so, once a process, naming the fix. It never stops the
// program: FXC is the next method down. An adopted adapter is its maker's, and is not asked.
static atomic_int fxc_reported;

static void report_fxc(WGPUAdapter adapter) {
    WGPUAdapterInfo info;
    memset(&info, 0, sizeof info);
    if (wgpuAdapterGetInfo(adapter, &info) != WGPUStatus_Success) return;
    WGPUBackendType backend = info.backendType;
    wgpuAdapterInfoFreeMembers(info);
    if (backend != WGPUBackendType_D3D12 || GetModuleHandleW(L"dxcompiler.dll") != NULL) return;
    if (atomic_exchange_explicit(&fxc_reported, 1, memory_order_relaxed) != 0) return;
    fputs("@kama/gpu: Direct3D 12 compiles this program's shaders with FXC (Shader Model 5.1): no dxcompiler.dll was found "
          "beside the program or on the PATH. Ship DXC's dxcompiler.dll beside it (@kama/gpu's tools/fetch-dxc.sh) for "
          "Shader Model 6.\n", stderr);
    fflush(stderr);
}
#endif

int32_t gpuseam_surface_acquire(WGPUSurface surface, void **texture, int32_t *suboptimal) {
    WGPUSurfaceTexture st;
    memset(&st, 0, sizeof st);
    wgpuSurfaceGetCurrentTexture(surface, &st);
    *texture = NULL;
    *suboptimal = 0;
    switch ((int)st.status) {
        case WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal:
        case WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal:
            *texture = (void *)st.texture;
            *suboptimal = st.status == WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal;
            return GPUSEAM_SURFACE_OK;
        case WGPUSurfaceGetCurrentTextureStatus_Timeout:
            if (st.texture != NULL) wgpuTextureRelease(st.texture);
            return GPUSEAM_SURFACE_TIMEOUT;
        case WGPUSurfaceGetCurrentTextureStatus_Outdated:
            if (st.texture != NULL) wgpuTextureRelease(st.texture);
            return GPUSEAM_SURFACE_OUTDATED;
        case WGPUSurfaceGetCurrentTextureStatus_Lost:
            if (st.texture != NULL) wgpuTextureRelease(st.texture);
            return GPUSEAM_SURFACE_LOST;
#ifndef __EMSCRIPTEN__
        case WGPUSurfaceGetCurrentTextureStatus_Occluded:
            sleep_ms(32);
            return GPUSEAM_SURFACE_OCCLUDED;
#endif
        default:
            if (st.texture != NULL) wgpuTextureRelease(st.texture);
            return GPUSEAM_SURFACE_ERROR;
    }
}

void gpuseam_surface_present(WGPUSurface surface) {
#ifndef __EMSCRIPTEN__
    wgpuSurfacePresent(surface);
#else
    (void)surface;
#endif
}

WGPUTextureView gpuseam_texture_view_in(WGPUTexture texture, int32_t format) {
    WGPUTextureViewDescriptor d = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
    d.format = (WGPUTextureFormat)format;
    return wgpuTextureCreateView(texture, &d);
}

// ---- render pipelines made asynchronously (GPU-4 part 3, step 4; AGENTS.gpu.md item 12, decisions 2 and 3) ----------
//
// One request slot on both legs. On the web, emdawnwebgpu's createRenderPipelineAsync answers it through on_pipeline.
// Natively, wgpu-native's asynchronous call ends the process (tests/facts), so the package compiles on isolates of its
// own: the request hands back a job, a deep copy of the description, which the kama side sends to its compile pool, and
// a worker makes the pipeline under a scope of its own thread that catches any error, then publishes the slot. Either
// way the failure lands in the slot alone, never in the device's channel, as the browser's does.

struct gpuseam_pipeline {
    atomic_int state;               // PENDING, READY, FAILED or ABANDONED
    WGPURenderPipeline pipeline;    // READY: the slot's reference
    WGPUComputePipeline compute;    // READY, a compute pipeline's slot: the slot's reference
    gpuseam_report error;           // FAILED: its kind and words, whole
};

static atomic_llong g_pipelines_alive;   // slots and jobs, for the tests (tests/src/hooks.kama)

static gpuseam_pipeline *pipeline_new(void) {
    gpuseam_pipeline *p = (gpuseam_pipeline *)calloc(1, sizeof *p);
    if (p == NULL) return NULL;
    atomic_init(&p->state, GPUSEAM_PENDING);
    atomic_fetch_add_explicit(&g_pipelines_alive, 1, memory_order_relaxed);
    return p;
}

static void pipeline_free(gpuseam_pipeline *p) {
    if (p->pipeline != NULL) wgpuRenderPipelineRelease(p->pipeline);
    if (p->compute != NULL) wgpuComputePipelineRelease(p->compute);
    free(p->error.message);
    free(p);
    atomic_fetch_sub_explicit(&g_pipelines_alive, 1, memory_order_relaxed);
}

// READY or FAILED, published once what it carries is written; a slot its request abandoned is freed instead.
static void pipeline_publish(gpuseam_pipeline *p, int outcome) {
    int expected = GPUSEAM_PENDING;
    if (!atomic_compare_exchange_strong_explicit(&p->state, &expected, outcome, memory_order_acq_rel, memory_order_acquire)) {
        pipeline_free(p);
    }
}

static void pipeline_fail(gpuseam_pipeline *p, int32_t kind, const char *words, size_t length) {
    p->error.kind = kind;
    p->error.message = length > 0 ? (char *)malloc(length) : NULL;
    if (p->error.message != NULL) {
        memcpy(p->error.message, words, length);
        p->error.length = (int32_t)length;
    }
}

#ifdef __EMSCRIPTEN__
static void on_pipeline(WGPUCreatePipelineAsyncStatus status, WGPURenderPipeline pipeline, WGPUStringView message,
                        void *u1, void *u2) {
    (void)u2;
    gpuseam_pipeline *p = (gpuseam_pipeline *)u1;
    if (status == WGPUCreatePipelineAsyncStatus_Success && pipeline != NULL) {
        p->pipeline = pipeline;
        pipeline_publish(p, GPUSEAM_READY);
        return;
    }
    if (pipeline != NULL) wgpuRenderPipelineRelease(pipeline);
    p->error = report_of(status == WGPUCreatePipelineAsyncStatus_ValidationError ? GPUSEAM_KIND_VALIDATION
                                                                                : GPUSEAM_KIND_INTERNAL, message);
    pipeline_publish(p, GPUSEAM_FAILED);
}

// The same for a compute pipeline (GPU-5): emdawnwebgpu's createComputePipelineAsync answers its slot here.
static void on_compute_pipeline(WGPUCreatePipelineAsyncStatus status, WGPUComputePipeline pipeline, WGPUStringView message,
                                void *u1, void *u2) {
    (void)u2;
    gpuseam_pipeline *p = (gpuseam_pipeline *)u1;
    if (status == WGPUCreatePipelineAsyncStatus_Success && pipeline != NULL) {
        p->compute = pipeline;
        pipeline_publish(p, GPUSEAM_READY);
        return;
    }
    if (pipeline != NULL) wgpuComputePipelineRelease(pipeline);
    p->error = report_of(status == WGPUCreatePipelineAsyncStatus_ValidationError ? GPUSEAM_KIND_VALIDATION
                                                                                : GPUSEAM_KIND_INTERNAL, message);
    pipeline_publish(p, GPUSEAM_FAILED);
}
#else
// A job: the description, deep-copied into one allocation with every array and string it points to, and a reference on
// each handle it names, so the worker's copy outlives the caller's.
struct gpuseam_pipeline_job {
    gpuseam_pipeline *slot;
    gpuseam_state *state;               // a hold: the worker's scope is pushed on it
    WGPUDevice device;                  // a reference
    WGPUShaderModule modules[2];        // references, or NULL
    WGPUPipelineLayout layout;          // a reference, or NULL for "auto"
    WGPURenderPipelineDescriptor d;     // pointing into `bytes`
    WGPUComputePipelineDescriptor cd;   // a compute pipeline's (GPU-5), pointing into `bytes`, when `compute` is set
    int compute;                        // 1: the job makes a compute pipeline from `cd`, not a render pipeline from `d`
    gpuseam_pipeline_job *next;         // in the device's overflow, once its channel was full
    _Alignas(16) unsigned char bytes[];
};

// A deep copy past what webgpu.h holds today would copy a new pointer shallowly, and the worker would read freed memory:
// a header that grows a field of the description fails the build here (wgpu-native v29.0.1.1, 64-bit).
_Static_assert(sizeof(WGPURenderPipelineDescriptor) == 168, "WGPURenderPipelineDescriptor changed: update copy_description");
_Static_assert(sizeof(WGPUFragmentState) == 64, "WGPUFragmentState changed: update copy_description");
_Static_assert(sizeof(WGPUColorTargetState) == 32, "WGPUColorTargetState changed: update copy_description");
_Static_assert(sizeof(WGPUVertexBufferLayout) == 40, "WGPUVertexBufferLayout changed: update copy_description");
_Static_assert(sizeof(WGPUVertexState) == 64, "WGPUVertexState changed: update copy_description");
_Static_assert(sizeof(WGPUDepthStencilState) == 72, "WGPUDepthStencilState changed: update copy_description");
_Static_assert(sizeof(WGPUVertexAttribute) == 32, "WGPUVertexAttribute changed: update copy_description");
_Static_assert(sizeof(WGPUConstantEntry) == 32, "WGPUConstantEntry changed: update copy_description");
_Static_assert(sizeof(WGPUComputePipelineDescriptor) == 80, "WGPUComputePipelineDescriptor changed: update copy_compute_description");
_Static_assert(sizeof(WGPUComputeState) == 48, "WGPUComputeState changed: update copy_compute_description");

// A bump allocator over one block; with no block it only measures.
typedef struct { unsigned char *at; size_t used; } bump;

static void *bump_take(bump *b, size_t n) {
    size_t start = (b->used + 15) & ~(size_t)15;
    b->used = start + n;
    return b->at == NULL ? NULL : b->at + start;
}

static WGPUStringView copy_view(bump *b, WGPUStringView v) {
    if (v.data == NULL) return v;   // a null view keeps its meaning
    size_t n = v.length == WGPU_STRLEN ? strlen(v.data) : v.length;
    char *dst = (char *)bump_take(b, n + 1);
    if (dst != NULL) {
        memcpy(dst, v.data, n);
        dst[n] = 0;
    }
    WGPUStringView out = { dst, n };
    return out;
}

static const WGPUConstantEntry *copy_constants(bump *b, const WGPUConstantEntry *src, size_t n) {
    if (n == 0) return NULL;
    WGPUConstantEntry *dst = (WGPUConstantEntry *)bump_take(b, n * sizeof *dst);
    for (size_t i = 0; i < n; i++) {
        WGPUConstantEntry e = src[i];
        e.key = copy_view(b, src[i].key);
        if (dst != NULL) dst[i] = e;
    }
    return dst;
}

// `src` into `dst`, its arrays and strings taken from `b`: the same description, owning nothing it points to.
static void copy_description(bump *b, const WGPURenderPipelineDescriptor *src, WGPURenderPipelineDescriptor *dst) {
    *dst = *src;
    dst->nextInChain = NULL;
    dst->label = copy_view(b, src->label);
    dst->vertex.entryPoint = copy_view(b, src->vertex.entryPoint);
    dst->vertex.constants = copy_constants(b, src->vertex.constants, src->vertex.constantCount);
    WGPUVertexBufferLayout *buffers = NULL;
    if (src->vertex.bufferCount > 0) {
        buffers = (WGPUVertexBufferLayout *)bump_take(b, src->vertex.bufferCount * sizeof *buffers);
    }
    for (size_t i = 0; i < src->vertex.bufferCount; i++) {
        WGPUVertexBufferLayout l = src->vertex.buffers[i];
        WGPUVertexAttribute *attributes = NULL;
        if (l.attributeCount > 0) {
            attributes = (WGPUVertexAttribute *)bump_take(b, l.attributeCount * sizeof *attributes);
            if (attributes != NULL) memcpy(attributes, l.attributes, l.attributeCount * sizeof *attributes);
        }
        l.attributes = attributes;
        if (buffers != NULL) buffers[i] = l;
    }
    dst->vertex.buffers = buffers;
    if (src->depthStencil != NULL) {
        WGPUDepthStencilState *ds = (WGPUDepthStencilState *)bump_take(b, sizeof *ds);
        if (ds != NULL) *ds = *src->depthStencil;
        dst->depthStencil = ds;
    }
    if (src->fragment != NULL) {
        WGPUFragmentState f = *src->fragment;
        WGPUFragmentState *fs = (WGPUFragmentState *)bump_take(b, sizeof *fs);
        f.entryPoint = copy_view(b, src->fragment->entryPoint);
        f.constants = copy_constants(b, src->fragment->constants, src->fragment->constantCount);
        WGPUColorTargetState *targets = NULL;
        if (f.targetCount > 0) targets = (WGPUColorTargetState *)bump_take(b, f.targetCount * sizeof *targets);
        for (size_t i = 0; i < f.targetCount; i++) {
            WGPUColorTargetState t = src->fragment->targets[i];
            if (t.blend != NULL) {
                WGPUBlendState *blend = (WGPUBlendState *)bump_take(b, sizeof *blend);
                if (blend != NULL) *blend = *t.blend;
                t.blend = blend;
            }
            if (targets != NULL) targets[i] = t;
        }
        f.targets = targets;
        if (fs != NULL) *fs = f;
        dst->fragment = fs;
    }
}

// The same for a compute pipeline's description: its label, its stage's entry point and constants.
static void copy_compute_description(bump *b, const WGPUComputePipelineDescriptor *src, WGPUComputePipelineDescriptor *dst) {
    *dst = *src;
    dst->nextInChain = NULL;
    dst->label = copy_view(b, src->label);
    dst->compute.nextInChain = NULL;
    dst->compute.entryPoint = copy_view(b, src->compute.entryPoint);
    dst->compute.constants = copy_constants(b, src->compute.constants, src->compute.constantCount);
}

static void job_free(gpuseam_pipeline_job *j) {
    for (int i = 0; i < 2; i++) {
        if (j->modules[i] != NULL) wgpuShaderModuleRelease(j->modules[i]);
    }
    if (j->layout != NULL) wgpuPipelineLayoutRelease(j->layout);
    wgpuDeviceRelease(j->device);
    gpuseam_state_release(j->state);
    free(j);
    atomic_fetch_sub_explicit(&g_pipelines_alive, 1, memory_order_relaxed);
}
#endif

gpuseam_pipeline *gpuseam_pipeline_start(WGPUDevice device, gpuseam_state *state, const WGPURenderPipelineDescriptor *d,
                                         const uint8_t *refusal, int32_t refusal_length, void **job) {
    *job = NULL;
    gpuseam_pipeline *p = pipeline_new();
    if (p == NULL) return NULL;
    if (refusal_length > 0) {   // refused before WebGPU is asked: failed at once, in the package's words
        pipeline_fail(p, GPUSEAM_KIND_VALIDATION, (const char *)refusal, (size_t)refusal_length);
        atomic_store_explicit(&p->state, GPUSEAM_FAILED, memory_order_release);
        return p;
    }
#ifdef __EMSCRIPTEN__
    (void)state;
    WGPUCreateRenderPipelineAsyncCallbackInfo ci;
    memset(&ci, 0, sizeof ci);
    ci.mode = WGPUCallbackMode_AllowSpontaneous;
    ci.callback = on_pipeline;
    ci.userdata1 = p;
    wgpuDeviceCreateRenderPipelineAsync(device, d, ci);
#else
    bump measure = { NULL, 0 };
    WGPURenderPipelineDescriptor scratch;
    copy_description(&measure, d, &scratch);
    gpuseam_pipeline_job *j = (gpuseam_pipeline_job *)calloc(1, sizeof *j + measure.used);
    if (j == NULL) {
        static const char words[] = "out of memory for the pipeline's description";
        pipeline_fail(p, GPUSEAM_KIND_OUT_OF_MEMORY, words, sizeof words - 1);
        atomic_store_explicit(&p->state, GPUSEAM_FAILED, memory_order_release);
        return p;
    }
    bump fill = { j->bytes, 0 };
    copy_description(&fill, d, &j->d);
    j->slot = p;
    gpuseam_state_hold(state);
    j->state = state;
    wgpuDeviceAddRef(device);
    j->device = device;
    j->modules[0] = d->vertex.module;
    j->modules[1] = d->fragment != NULL ? d->fragment->module : NULL;
    for (int i = 0; i < 2; i++) {
        if (j->modules[i] != NULL) wgpuShaderModuleAddRef(j->modules[i]);
    }
    j->layout = d->layout;
    if (j->layout != NULL) wgpuPipelineLayoutAddRef(j->layout);
    atomic_fetch_add_explicit(&g_pipelines_alive, 1, memory_order_relaxed);
    *job = j;
#endif
    return p;
}

gpuseam_pipeline *gpuseam_compute_pipeline_start(WGPUDevice device, gpuseam_state *state,
                                                 const WGPUComputePipelineDescriptor *d, const uint8_t *refusal,
                                                 int32_t refusal_length, void **job) {
    *job = NULL;
    gpuseam_pipeline *p = pipeline_new();
    if (p == NULL) return NULL;
    if (refusal_length > 0) {   // refused before WebGPU is asked: failed at once, in the package's words
        pipeline_fail(p, GPUSEAM_KIND_VALIDATION, (const char *)refusal, (size_t)refusal_length);
        atomic_store_explicit(&p->state, GPUSEAM_FAILED, memory_order_release);
        return p;
    }
#ifdef __EMSCRIPTEN__
    (void)state;
    WGPUCreateComputePipelineAsyncCallbackInfo ci;
    memset(&ci, 0, sizeof ci);
    ci.mode = WGPUCallbackMode_AllowSpontaneous;
    ci.callback = on_compute_pipeline;
    ci.userdata1 = p;
    wgpuDeviceCreateComputePipelineAsync(device, d, ci);
#else
    bump measure = { NULL, 0 };
    WGPUComputePipelineDescriptor scratch;
    copy_compute_description(&measure, d, &scratch);
    gpuseam_pipeline_job *j = (gpuseam_pipeline_job *)calloc(1, sizeof *j + measure.used);
    if (j == NULL) {
        static const char words[] = "out of memory for the pipeline's description";
        pipeline_fail(p, GPUSEAM_KIND_OUT_OF_MEMORY, words, sizeof words - 1);
        atomic_store_explicit(&p->state, GPUSEAM_FAILED, memory_order_release);
        return p;
    }
    bump fill = { j->bytes, 0 };
    copy_compute_description(&fill, d, &j->cd);
    j->compute = 1;
    j->slot = p;
    gpuseam_state_hold(state);
    j->state = state;
    wgpuDeviceAddRef(device);
    j->device = device;
    j->modules[0] = d->compute.module;
    j->modules[1] = NULL;
    if (j->modules[0] != NULL) wgpuShaderModuleAddRef(j->modules[0]);
    j->layout = d->layout;
    if (j->layout != NULL) wgpuPipelineLayoutAddRef(j->layout);
    atomic_fetch_add_explicit(&g_pipelines_alive, 1, memory_order_relaxed);
    *job = j;
#endif
    return p;
}

int32_t gpuseam_pipeline_poll(gpuseam_pipeline *p) {
    return p == NULL ? GPUSEAM_FAILED : (int32_t)atomic_load_explicit(&p->state, memory_order_acquire);
}

WGPURenderPipeline gpuseam_pipeline_handle(gpuseam_pipeline *p) {
    if (gpuseam_pipeline_poll(p) != GPUSEAM_READY || p->pipeline == NULL) return NULL;
    wgpuRenderPipelineAddRef(p->pipeline);
    return p->pipeline;
}

WGPUComputePipeline gpuseam_compute_pipeline_handle(gpuseam_pipeline *p) {
    if (gpuseam_pipeline_poll(p) != GPUSEAM_READY || p->compute == NULL) return NULL;
    wgpuComputePipelineAddRef(p->compute);
    return p->compute;
}

int32_t gpuseam_pipeline_error_kind(gpuseam_pipeline *p) {
    return gpuseam_pipeline_poll(p) == GPUSEAM_FAILED && p != NULL ? p->error.kind : GPUSEAM_KIND_UNKNOWN;
}
int32_t gpuseam_pipeline_error_length(gpuseam_pipeline *p) {
    return gpuseam_pipeline_poll(p) == GPUSEAM_FAILED && p != NULL ? p->error.length : 0;
}
const uint8_t *gpuseam_pipeline_error_message(gpuseam_pipeline *p) {
    return gpuseam_pipeline_poll(p) == GPUSEAM_FAILED && p != NULL ? (const uint8_t *)p->error.message : NULL;
}

void gpuseam_pipeline_drop(gpuseam_pipeline *p) {
    if (p == NULL) return;
    int expected = GPUSEAM_PENDING;
    if (atomic_compare_exchange_strong_explicit(&p->state, &expected, GPUSEAM_ABANDONED, memory_order_acq_rel,
                                                memory_order_acquire)) {
        return;   // a worker or the browser still owes its answer, and frees it then
    }
    pipeline_free(p);
}

int64_t gpuseam_pipelines_alive(void) { return (int64_t)atomic_load_explicit(&g_pipelines_alive, memory_order_relaxed); }

// ---- the native compile pool's seam: the jobs it runs, the overflow beside its channel, and the tests' hooks -------

static atomic_llong g_compile_workers;
static atomic_int g_compile_paused;

int64_t gpuseam_compile_workers_alive(void) { return (int64_t)atomic_load_explicit(&g_compile_workers, memory_order_relaxed); }
void gpuseam_compile_worker_started(void) { atomic_fetch_add_explicit(&g_compile_workers, 1, memory_order_relaxed); }
void gpuseam_compile_worker_ended(void) { atomic_fetch_sub_explicit(&g_compile_workers, 1, memory_order_relaxed); }
void gpuseam_compile_pause(int32_t paused) { atomic_store_explicit(&g_compile_paused, paused != 0, memory_order_release); }
int32_t gpuseam_compile_paused(void) { return atomic_load_explicit(&g_compile_paused, memory_order_acquire); }

#ifndef __EMSCRIPTEN__
// On a worker: the pipeline made under a scope of this thread that catches any error, and the slot published. A slot
// its request abandoned is freed without compiling.
void gpuseam_pipeline_job_run(gpuseam_pipeline_job *j) {
    if (j == NULL) return;
    gpuseam_pipeline *p = j->slot;
    if (atomic_load_explicit(&p->state, memory_order_acquire) == GPUSEAM_ABANDONED) {
        pipeline_free(p);
    } else {
        gpuseam_scope *sc = gpuseam_scope_push(j->state, j->device, GPUSEAM_FILTER_ANY);
        WGPURenderPipeline made = NULL;
        WGPUComputePipeline madeCompute = NULL;
        if (j->compute) madeCompute = wgpuDeviceCreateComputePipeline(j->device, &j->cd);
        else made = wgpuDeviceCreateRenderPipeline(j->device, &j->d);
        int caught = 0;
        if (sc != NULL) {
            gpuseam_scope_pop(sc);
            if (sc->caught) {
                p->error = sc->error;
                sc->error.message = NULL;
                sc->error.length = 0;
                caught = 1;
            }
            gpuseam_scope_drop_popped(sc);
        }
        if (caught) {
            if (made != NULL) wgpuRenderPipelineRelease(made);
            if (madeCompute != NULL) wgpuComputePipelineRelease(madeCompute);
            pipeline_publish(p, GPUSEAM_FAILED);
        } else {
            p->pipeline = made;
            p->compute = madeCompute;
            pipeline_publish(p, GPUSEAM_READY);
        }
    }
    job_free(j);
}

// A job never run, its pool gone: failed, in the package's words.
void gpuseam_pipeline_job_cancel(gpuseam_pipeline_job *j) {
    if (j == NULL) return;
    static const char words[] = "the pipeline's compile pool closed before it was compiled";
    pipeline_fail(j->slot, GPUSEAM_KIND_INTERNAL, words, sizeof words - 1);
    pipeline_publish(j->slot, GPUSEAM_FAILED);
    job_free(j);
}

// Whether `job` goes into the pool's channel (1, counted), or waits in the device's overflow, the channel being full (0).
// The device's thread is the only sender, so a count below the channel's capacity means its send never waits.
int32_t gpuseam_compile_enqueue(gpuseam_state *s, gpuseam_pipeline_job *job, int32_t capacity) {
    state_lock(s);
    int32_t into_channel = s->compile_in_channel < capacity && s->compile_overflow == NULL;
    if (into_channel) {
        s->compile_in_channel += 1;
    } else {
        job->next = NULL;
        if (s->compile_overflow == NULL) s->compile_overflow = job; else s->compile_overflow_tail->next = job;
        s->compile_overflow_tail = job;
    }
    state_unlock(s);
    return into_channel;
}

// A worker took a job out of the channel.
void gpuseam_compile_received(gpuseam_state *s) {
    state_lock(s);
    s->compile_in_channel -= 1;
    state_unlock(s);
}

// The oldest job waiting in the overflow, or NULL. A worker takes these before it waits on the channel again.
gpuseam_pipeline_job *gpuseam_compile_overflow_take(gpuseam_state *s) {
    state_lock(s);
    gpuseam_pipeline_job *j = s->compile_overflow;
    if (j != NULL) {
        s->compile_overflow = j->next;
        if (s->compile_overflow == NULL) s->compile_overflow_tail = NULL;
    }
    state_unlock(s);
    return j;
}
#else
void gpuseam_pipeline_job_run(gpuseam_pipeline_job *j) { (void)j; }
void gpuseam_pipeline_job_cancel(gpuseam_pipeline_job *j) { (void)j; }
int32_t gpuseam_compile_enqueue(gpuseam_state *s, gpuseam_pipeline_job *job, int32_t capacity) {
    (void)s; (void)job; (void)capacity;
    return 1;
}
void gpuseam_compile_received(gpuseam_state *s) { (void)s; }
gpuseam_pipeline_job *gpuseam_compile_overflow_take(gpuseam_state *s) { (void)s; return NULL; }
#endif

// The instance (AGENTS.gpu.md item 20): natively wgpu-native's primary backends, Vulkan, Direct3D 12 and Metal, as
// Firefox's WebGPU asks outside Windows, and nothing else of a null descriptor changed (wgpu-types v29.0.1's defaults:
// the compiler and presentation system left to their defaults, its flags a release build's VALIDATION_INDIRECT_CALL).
// Its OpenGL backend, wgpu's second tier, never starts, so no OpenGL driver is loaded: AMD's fail-fasts in its own
// unload at the process's exit when the GPU is busy (kyoten's sixtieth session, caught in gdb in atio6axx.dll under
// LdrShutdownProcess). On the web the browser's instance, as before.
WGPUInstance gpuseam_create_instance(void) {
#if defined(__EMSCRIPTEN__)
    return wgpuCreateInstance(NULL);
#else
    WGPUInstanceExtras extras;
    memset(&extras, 0, sizeof extras);
    extras.chain.sType = (WGPUSType)WGPUSType_InstanceExtras;
    extras.backends = WGPUInstanceBackend_Primary;
    // Timestamps in nanoseconds, as WebGPU has them, whatever the GPU's clock counts in (AGENTS.gpu.md item 21): where that
    // is not nanoseconds already, wgpu converts each as it is resolved, with a compute pipeline it makes with the device.
    extras.flags = WGPUInstanceFlag_ValidationIndirectCall | WGPUInstanceFlag_AutomaticTimestampNormalization;
    WGPUInstanceDescriptor desc;
    memset(&desc, 0, sizeof desc);
    desc.nextInChain = &extras.chain;
    return wgpuCreateInstance(&desc);
#endif
}
