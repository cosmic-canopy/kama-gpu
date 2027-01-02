# @kama/gpu roadmap, the detail

Each row's reasoning: what it builds, where it starts, what is open, and what done means. A row's questions are asked
when it comes up, and their answers are recorded here or, for a departure from kama's design, in
[AGENTS.gpu.md](AGENTS.gpu.md). When a row ships, its section goes: what was built is the [SPEC](SPEC.md), and how it
was decided is the git log. `tools/check-roadmap.sh` holds every section to a row.

<a id="lost-surface"></a>
## GPU-18: a lost device's surface never ends the program

**Found** in kyoten's fifty-second session's start batch (2026-11-26), `@kama/graphics`' gate on kyoten's pin
(0.9.1027) beside kyoten's gate and three mutation batches: `examples/cube` natively in debug on the GPU logged "cube:
compiled, after 0 renders that drew nothing", and then wgpu-native panicked in `wgpuSurfaceGetCurrentTexture`
("Validation Error ... Caused by: Parent device is lost") and the process aborted. The same gate alone was green, so
the loss came from outside, but a device can always be lost (a driver reset, a GPU removed), and decision 9 says
nothing ends the program. **A machine with no monitor attached reaches the same panic every time** (kyoten's bump to
kama 0.9.1033, that night): with Windows listing every monitor not present, its one screen the stand-in `WinDisc`.
At kyoten's fifty-third session's start it also failed with a screen on Amyuni's "USB Mobile Monitor Virtual Display"
(RustDesk's), the AMD Radeon 880M driving none, while this package's `clear` and `triangle` examples drew.

**That panic is not a lost device** (kyoten's fifty-fourth session, 2026-11-27 and 28, measured with nobody connected;
`.scratch/s54/cubeloss/FINDINGS.md` in kyoten). It is an acquire that times out, which wgpu reports as a loss:
- **The condition:** Windows has no display at all. Every run of the cube on Vulkan with Fifo in that state failed, 56
  from 17:02 to 19:17, on the AMD Radeon 880M (driver 25.20.42.14) and wgpu-native v29.0.1.1. On RustDesk's
  virtual display the cube drew every time this session, whether anyone was connected or not (19:29, 21:18 and 08:34),
  and so did the gate's four native cube legs. Why the fifty-third session's run on that display failed is not known.
- **The mechanism:** three frames are acquired, submitted and presented, each in about 1 ms, and none comes back. The
  fourth `wgpuSurfaceGetCurrentTexture` blocks about 1.9 s, then aborts with "Parent device is lost":
  - wgpu-hal's Vulkan `acquire` waits on the acquired image's fence and maps a `VK_TIMEOUT` there to
    `DeviceError::Unexpected` (`swapchain/native.rs`);
  - wgpu-core loses the device for an `Unexpected`;
  - wgpu-native's acquire sends the error to `handle_error_fatal`, which aborts.

  No TDR was logged, `poll(wait: true)` after each submit returned within 1 ms, and the package's lost state read alive
  just before the call.
- **Only Vulkan with Fifo fails:** with Immediate the cube drew all 60 frames, and on Direct3D 12 it presented all 61.
  This package's triangle drew on Vulkan with Fifo in the same state, its frames coming back at about 13 Hz.
- **What in the cube keeps its frames from coming back was not found.** Each change still failed:
  - MSAA off and 4x;
  - the DFG upload skipped, and the AgX upload skipped;
  - the AgX table made before the first acquire;
  - pipelines made synchronously;
  - the triangle's surface configuration, and `CopySrc` added;
  - the window halved, and moved;
  - an empty scene, and no tone mapping;
  - no depth prepass, no read-only depth, and no scene pass;
  - all of these at once.

  The triangle with the cube's exact surface configuration, an offscreen RGBA16Float pass, or a first frame held or
  late still drew. With a display present, the cube drew even with its window moved off every screen or minimized. The
  hunt stopped at kyoten's owner's word ("A, move on", 2026-11-28): the state needs a machine with no display, and a
  remote connection ends it.
- **Upstream already has it:**
  - wgpu #9029 (open since 2026-02-09) reports the fence wait's timeout turned into a loss;
  - PR #11000 (open, 2026-11-19, reproduced on an AMD Radeon iGPU on Vulkan with Fifo) returns
    `SurfaceError::Timeout` instead and keeps the acquired image;
  - wgpu's trunk still waits on that fence, for Fifo on Windows only (#10714);
  - wgpu-native #641 (open) reports an acquire's error instead of aborting.

  A comment for #9029 with this case is drafted for kyoten's owner to post (kyoten's
  `.scratch/s54/cubeloss/upstream/wgpu-9029-comment.md`). wgpu-native's `wgpuSurfacePresent` drops the status
  wgpu-core returns, but webgpu.h has it answer an error only when there is no current texture, and a refused present
  shows at the next acquire, so that is not a bug.
- **What it means for the row:** a machine with no display is not a lost device the row can measure, so its case
  destroys the device by hand, as planned. The production answer for the timeout is upstream: #11000 in a wgpu release,
  then in wgpu-native's, then kama's bump. The package then hands a program the surface's `Timeout`. Until then, a
  native Vulkan program on a machine with no display can end at its fourth frame.
- **Measured when the row starts:** with no display, on Direct3D 12 the cube's last frame's window read was still
  pending after 30 s and the run hung. WARP's runs waited the same way in the fifty-second and fifty-third sessions.
  Whether a map waits on a present that never retires is the row's to measure.
- **The lost-device fix of 2026-11-14 stops short of the surface** (AGENTS.gpu.md item 13): before every submit and
  map the seam asks whether the device takes work (`takes_work`), but `gpuseam_surface_acquire` calls
  `wgpuSurfaceGetCurrentTexture` unasked. A surface's configure aborts on wgpu-native for any invalid configure
  (measured 2026-11-10), so a lost device's configure, acquire and present are each to be held.
- **The row, as the owner took it** ("I'll take your rec", 2026-11-26, kyoten's FIRST-SLICE): test-first, as that
  fix was. A case loses the device with a window's surface configured (destroyed through its raw handle, as
  `tests/src/lost.kama` stands in for a loss), then acquires and presents. Red first natively, the process ending; then
  each surface call answers, and the device says it is lost. What an acquire answers on a lost device (the surface's
  `Lost`, or a status of its own), and what each browser does there, are measured and settled at the row.

<a id="compute"></a>
## GPU-5: compute

Compute pipelines and passes, dispatches, and storage buffers and textures. `@kama/graphics` uses compute for visuals
(particles, culling, post-processing), so its first use orders this row. Done: a dispatch whose output is read back
exactly, on both legs.

**Its first use, and why it comes now** (kyoten's owner, 2026-11-27, `@kama/graphics`' GFX-21, question 2, (A); kyoten's
`docs/design/rendering.md` § Decided): an engine's changed instance records reach the GPU through a compute scatter.
The changed records and their slots go up in one write, and a dispatch places each in the instance buffer, as Bevy's
sparse upload and Unity's Entities Graphics `SparseUploader` do. So the scatter's case, records written into a storage
buffer at the slots a second buffer names, read back exactly, is the row's first, beside its own coverage of WebGPU's
compute surface.

**Its four questions are decided** (kyoten's owner, 2026-12-02; [AGENTS.gpu.md](AGENTS.gpu.md) item 19, with what was
measured): `copyBufferToBuffer` comes forward from GPU-8; requests and statuses per pipeline kind, render's renamed,
and one `PipelineError` listing each stage's messages; a pass holds its encoder, for both kinds; and natively unzeroed
workgroup memory is stated and pinned, not fixed. Its parts, each test-first:
1. `copyBufferToBuffer`, compute pipelines made at once, `Layout::Auto` and `getBindGroupLayout`, the compute pass
   holding its encoder, and its dispatches, the scatter first (**built**, item 19);
2. the render pass moved to that shape, `@kama/graphics` ported in a commit of its own (**built**, item 19);
3. the asynchronous compute pipeline, in decision 2's types, render's renamed (**built**, item 19);
4. storage textures written and read by compute, every access, and decision 4's fact.

<a id="dispatch-parity"></a>
## GPU-20: what a dispatch or a draw takes natively that WebGPU refuses

**Found** by GPU-5's probe (kyoten's fifty-fifth session, 2026-12-02; AGENTS.gpu.md item 19), on wgpu-native v29.0.1.1
and in Firefox 160, whose WebGPU is wgpu's, against Dawn in Edge 157 and Chrome for Testing 157:
- **Writable aliasing:** two `read_write` storage bindings of one buffer whose ranges overlap, in one dispatch. WebGPU
  refuses it ("Encoder bind groups alias a writable resource"); wgpu-core has no such check, so natively and in Firefox
  the dispatch runs and its result is a race. A `read_write` and a read-only binding of one buffer are refused
  everywhere, as a usage conflict, overlapping or not. The same hole is in a render pass's draws.
- **Workgroup storage past the limit:** a compute shader declaring more workgroup memory than the device's
  maxComputeWorkgroupStorageSize (32 KiB against the default 16 KiB). Dawn refuses the pipeline and says the adapter
  offers 32 KiB if asked; wgpu-core never reads the limit, so natively and in Firefox the pipeline is made and runs.
  wgpu-core does not hold a workgroup size set by an `override` to the limits either.

Decision 10 says both are refused on both legs, in the package's words. The package knows a bind group's buffers and
ranges and, for a layout it made, which bindings are writable, so it can refuse the first at the dispatch or the draw;
a layout read from the shader (`Layout::Auto`) does not say, so the row decides whether the package reads the binding
kinds from the WGSL or states the gap for auto layouts. The second needs the shader's workgroup storage, which only
its WGSL says. Measured when the row starts: what wgpu-native does with a workgroup size past the limits.

<a id="the-rest"></a>
## GPU-8: the rest of webgpu.h

COVERAGE.md's remaining rows, once GPU-5 has taken its own:
- the copies: buffer to texture and texture to texture, each from WebGPU's description, and `copyTextureToBuffer`
  taking it too in place of its narrow call (`writeTexture` and its two descriptions, AGENTS.gpu.md item 14, and
  `copyBufferToBuffer`, item 19, came forward from this row);
- `clearBuffer`, whose size of 0 wgpu-native panics on (`lib.rs:1294`) where WebGPU takes it;
- mapped writes and `mappedAtCreation`;
- labels on every handle, and debug groups and markers;
- external textures;
- the instance's features and limits, and WGSL language features;
- `onSubmittedWorkDone`.

Done is COVERAGE.md's webgpu.h count at all of it, with GPU-9's destroys and GPU-10's decision.

<a id="destroy"></a>
## GPU-9: a safe destroy

webgpu.h's `Destroy` frees a buffer's, a texture's, a query set's or a device's GPU memory at once, while references
remain. No raw destroy is allowed in the safe API, so these four are uncovered until a safe form is decided. One
candidate is a `destroy()` that consumes the handle: WebGPU defines a later use through another copy as a validation
error, not a crash. On 2026-11-10 wgpu-native was measured reporting every call on a destroyed device as a validation
error ("Parent device is lost"), and never reporting the device's loss. The form, and whether errors on a destroyed
handle are dropped natively as the web drops them (AGENTS.gpu.md item 2, decision 4), are decided when the row comes up.

<a id="extensions"></a>
## GPU-10: wgpu-native's own extensions

`wgpu.h` declares 22 functions webgpu.h does not, besides the 4 the web's webgpu.h has under the same names. Among them:
- SPIR-V shader modules;
- pipeline statistics queries;
- `QueueSubmitForIndex` and `DevicePoll`, the one the package calls today;
- a log callback and a report;
- `ClearTexture`;
- Metal handles;
- graphics debugger capture.

None is on the web. Which belong in the safe API, and how a feature beyond the web is offered without breaking "web
first, native at parity", is `@kama/graphics`' design pass's question of what goes beyond WebGPU (ray queries, mesh
shaders), and this row follows its answer.

**The answer** (kyoten's `docs/design/rendering.md` § Decided, area 4, the owner, 2026-11-11):
- **A native feature is offered as a device feature,** which the library's techniques read to pick a method, so a
  missing one never stops a program. Among them, all reachable in v29:
  - binding arrays;
  - multi-draw indirect, with a count or without. The web's webgpu.h and wgpu-native's `wgpu.h` declare
    `MultiDrawIndirect` differently, and WebGPU itself has none, so the bindings leave it out today;
  - a timestamp written inside a pass (`WriteTimestamp`), which WebGPU does not have;
  - 64-bit atomics;
  - multiview;
  - subgroups.
- **Ray tracing and mesh shaders come through wgpu-native's PR #630,** which declares them in C, and which kyoten helps
  land. Until it merges, a build of its branch is pinned for the native ray-tracing leg only. That pin is a stopgap,
  replaced by wgpu-native's release.
- **Probed on 2026-11-11** (kyoten's `docs/research/graphics.md` § 6; PR head `8322fe1` over Vulkan on the AMD Radeon
  880M):
  - ray queries matched the CPU on every ray of a 64 × 32 grid, against two instances of one BLAS;
  - a task stage launching four mesh workgroups drew a 64 × 64 target pixel for pixel;
  - there were no validation errors.

  **A device must ask for the acceleration-structure and mesh limits,** which default to 0 as in Rust's wgpu. The probe
  asked for the adapter's.
- **The native handles a vendor upscaler needs** (the raw Vulkan or D3D12 device) are not in v29 or in #630, which adds
  Metal's only. They are one more C API addition, by the same path.
- **Workgroup memory zeroed natively** (AGENTS.gpu.md item 19, decision 4): wgpu-native makes every compute pipeline
  with wgpu's `zero_initialize_workgroup_memory` off (`lib.rs:2073`, a `TODO(wgpu.h)`), where WGSL and every browser
  zero it, and `wgpu.h` has no switch. The PR the owner shaped: a `WGPUComputeStateExtras` with
  `zeroInitializeWorkgroupMemory`, its default unchanged, as `WGPUPrimitiveStateExtras` carries native settings; the
  package then sets it on every compute pipeline, so a shader written to WebGPU's rule reads zero natively too.
  Drafted for the owner to post when this row's source build comes, or sooner if a program needs it.

<a id="format-capabilities"></a>
## GPU-17: a texture format's capabilities natively

`@kama/graphics`' 8x MSAA natively, its GFX-19, needs the sample counts an adapter takes for a format (kyoten's
`docs/design/rendering.md` § Decided, GFX-1's part 5, step 4's question 3, the owner, 2026-11-19). WebGPU's core takes
1 and 4 alone, and the web has no way past them, so this is native only.
- **Rust's wgpu answers it** with `Adapter::get_texture_format_features(format)`, whose flags carry `MULTISAMPLE_X2` to
  `MULTISAMPLE_X16`, behind the native feature `TEXTURE_ADAPTER_SPECIFIC_FORMAT_FEATURES`. Without that feature, a
  device takes only what WebGPU's spec allows.
- **wgpu-native v29.0.1.1 declares the feature,** `WGPUNativeFeature_TextureAdapterSpecificFormatFeatures`
  (`wgpu.h:139`), which GPU-10 offers as a device feature, but has no call that asks a format's features (`wgpu.h` and
  `webgpu.h`, read on 2026-11-19). A search found no issue or PR asking for one; the row reads wgpu-native's tracker
  first.
- **The route is decided at the row:**
  - a PR to wgpu-native adding the call, as kyoten helps land PR #630, with a build of its branch pinned for the native
    leg until it merges, then wgpu-native's release;
  - or a probe, a small texture at each count made inside an error scope, the answer its error or none. That is a
    stopgap: it reads a validation message where a call would answer, and it makes a texture to ask.
- **It needs GPU-10's way of asking a device for a native feature,** since a device without the feature refuses any
  count WebGPU's spec does not allow.

<a id="platforms"></a>
## GPU-11: a surface on every platform

`Surface.make` takes a window's `NativeWindow`, and Windows, Linux's X11 and macOS have been run
([AGENTS.gpu.md](AGENTS.gpu.md) items 25 and 26). Each platform needs `@kama/window`'s native handles first:
- Wayland, on Linux, once GLFW's Wayland backend is built (its WIN-12), and X11 on the Steam Deck, which is still to be run;
- Android's `ANativeWindow` for Meta Quest, held from `std::app`'s `SurfaceReady` to `SurfaceLost`, when the surface
  is dropped whatever is counted.

Done: `tests/` and the clear example green on each.

<a id="wgpu-30"></a>
## GPU-21: wgpu-native on wgpu 30 or later

wgpu-native's newest release, v29.0.1.1, is on wgpu 29.0.1, and so is its trunk. Its PR #630 moves it to wgpu 30, in
review on 2026-11-30 behind wgpu-native's v31 release. wgpu 30 carries gfx-rs/wgpu#9346, without which a read-only depth
attachment on a texture made for rendering alone loses a Direct3D 12 device, so the package begins one writable there,
loaded and stored, and refuses a pipeline writing what it holds ([AGENTS.gpu.md](AGENTS.gpu.md) item 13). When a
release on wgpu 30 or later is out:
- the pin moves to it (`WGPU_NATIVE_VERSION`, kama's `tools/fetch-webgpu.sh`), with this package's gate and every
  consumer's on it;
- the facts' `rodepth` holds its second half, a Direct3D 12 device that keeps working, and the package then holds
  nothing by itself, as its version check says; the seam's check, the pass's held aspects, the pipeline's and the
  view's facts read for them and their cases go;
- a new query set is no longer written once natively, `write_each_query` going, since wgpu 30 resolves a query nothing
  wrote to 0 (its #9664; [AGENTS.gpu.md](AGENTS.gpu.md) item 21). wgpu 31 writes a pass's beginning timestamp before its
  work on Vulkan (its #10837);
- render bundles are no longer tried out natively once it is on wgpu 31, whose bundles report what they refuse to the
  device (wgpu-core 31's `device/global.rs`, read on 2026-12-30; [AGENTS.gpu.md](AGENTS.gpu.md) item 23): the facts'
  `abort-bundleencoder` and `abort-bundlefinish` turn red, and the seam's trial goes with `bundlelast`. wgpu-native's PR
  #659, opened that day, moves it to 31.0.1. The stencil reference the package sets before a bundle stays: 31 has the
  same fault;
- the other facts that pin a wgpu-native gap are read again on it.

<a id="metal-timestamps"></a>

## GPU-22: timestamps natively on a Mac

Off since 2026-12-31 ([AGENTS.gpu.md](AGENTS.gpu.md) item 24): `gpuseam_adapter_features` leaves `TimestampQuery` out on
Metal. What to do once wgpu's fix is released (its #11593 on that day, open) and wgpu-native carries it:

- take the filter out, and its case in `tests/src/main.kama` turns red: the timestamp cases then run natively on a Mac;
- **decide the 33rd set.** Metal holds 32 counter sample buffers at once, and wgpu answers the next by losing the device.
  A program that makes a set a frame meets it, so the package counts them and refuses the 33rd in its own words, unless
  wgpu does by then;
- Firefox's leg on a Mac drops `--raced-times` the day its case fails, which is Firefox taking the same fix.

<a id="callback-fields"></a>

## GPU-24: a callback field typed again

Opaque since 2027-01-02, a stopgap ([AGENTS.gpu.md](AGENTS.gpu.md) item 27): `public UnsafePtr callback` in the ten
`WGPU…CallbackInfo` records of `src/native/webgpu.gen.kama`, filled by `cast<UnsafePtr>(aFunction)`. When the released kama
is 0.10.20 or later and every manifest's `"kama"` minimum moves past it:

- `tools/wgpugen`'s `emitStructs` writes `Optional<WGPU…Callback>` in its place, and `tools/check-bindings.sh --write` the
  file. That form was built on 2027-01-02 and is refused by any kama before 0.10.20, whose `Optional` of a function is 16
  bytes, so the minimum moves first, in the same commit.
