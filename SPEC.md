# @kama/gpu — the specification

What this package **is**, written after each piece lands. Never speculative: what is described here exists and is
tested. What comes next is [ROADMAP.md](ROADMAP.md), why the package departs from kama's design is
[AGENTS.gpu.md](AGENTS.gpu.md), which of webgpu.h's functions it calls is [COVERAGE.md](COVERAGE.md), and its history
is the git log and [CHANGELOG.md](CHANGELOG.md).

**Where it stands** (0.1.4, kama 0.9.1523): the render pipeline set, compute pipelines and passes, queries and
timestamps, indirect draws and dispatches, and render bundles, offscreen and on a surface on an `@kama/window` window. Natively on wgpu-native v29.0.1.1: on Windows, over Vulkan or Direct3D 12,
on Linux, over Vulkan on X11, and on macOS, over Metal, each with a surface. On the web through
emscripten's emdawnwebgpu, in headless Edge, Chrome for Testing and Firefox on a canvas. It calls 133 of webgpu.h's
207 functions.

## Using it

A program sets `"webgpu": true` in its own `kama.json` (kama reads that key from the root manifest only), names
`@kama/gpu` by its version, and `@kama/window` beside it when it opens a window itself. Natively kama finds
wgpu-native's SDK at `$KAMA_WGPU_DIR` (the README's § Using it says which). Everything is `import { gpu::… }`.

`examples/triangle` is the whole path in one program, natively and in a browser: a window, its surface, an adapter
and a device answered a tick at a time as a `std::app` `App`, a pipeline made from a WGSL module through a layout
written out, a triangle drawn through a vertex buffer, an index buffer and a bind group whose uniform is written each
frame, and nothing released by hand. `examples/clear` is the smallest program that presents.

## Invariants

- **One `type resource` per WebGPU handle,** released in its destructor. Nothing is released by hand, and the safe API
  has no raw destroy.
- **A copy is webgpu.h's `AddRef`.** Every handle type but an encoder and a pass is `Copyable(bare: give)`; the copies
  share the handle, and the last one dropped releases it.
- **The once-in-order steps are moves:** `encoder.finish()`, `pass.end()`, `queue.submit(commands:)` and
  `frame.present()` consume what they are called on, so an encoder used after `finish()` does not compile.
- **A pass holds its encoder** (AGENTS.gpu.md item 19, decision 3): `beginComputePass` and `beginRenderPass` take the
  encoder and the pass's `end()` hands it back, so recording on the encoder while a pass is open, opening a second
  pass, or finishing it with a pass open, does not compile. Neither is copyable, so no copy can be recorded on beside
  it. A function that opens a pass on an encoder it is handed takes the encoder and hands it back: kama does not let a
  `ref` parameter be consumed.
- **What is asynchronous is polled,** never a callback into kama. An adapter request, a device request and a buffer
  map are slots in the C seam (`csrc/gpuseam.c`), filled by webgpu.h's callbacks (`AllowSpontaneous`) and published
  with a release-store. Each `poll()` is a `const fn` that reads with an acquire-load, so a borrowed handle can be
  polled. A request dropped while pending is safe: the seam frees it when its callback fires.
- **Nothing waits through `wgpuInstanceWaitAny`,** which aborts the process on both legs (wgpu-native: "not
  implemented"; emdawnwebgpu without ASYNCIFY).
- **Nothing a program passes ends it** (AGENTS.gpu.md item 12, decision 9). What wgpu-native would abort the process
  on, or a browser would throw on, is refused first, in one of two ways:
  - a surface's configuration, in a `Result` that names it (below);
  - a creation or a write, as a validation error in the package's words. It is reported where WebGPU reports one: the
    innermost validation scope on the calling thread, else the device's channel. The handle comes back invalid, as a
    refused one would.

  The report rides a call the backend refuses, a 4-byte buffer with no usage labelled `kama-gpu-refusal:<n>`, so it
  lands in the same scope and order on both legs; the seam swaps the package's words for the backend's. A size or
  offset past 2^53 - 1 is clamped to 2^53 - 256, which no device reaches, so the device refuses it as it refuses any
  size past its limits.
- **Every handle has `unsafe` `adopt(raw:)` and `raw()`,** so code can bind more of webgpu.h with its own externs. A
  pass has `raw()` alone: it is made only from its encoder, which it holds.
- **The numbers are generated, never written by hand.** `tools/wgpugen` writes `src/native/webgpu.gen.kama` and
  `src/formats.gen.kama` from both legs' headers, and `tools/check-bindings.sh` regenerates and compares both and holds
  every enum and flag constant to each leg's header with a `_Static_assert`. A declaration only one leg has is gated
  to that leg.

## Instances, adapters and devices

- **`Instance.make() -> Result<Instance, GpuError>`,** `NoInstance` when WebGPU gives none. Natively it asks wgpu-native
  for its primary backends, Vulkan, Direct3D 12 and Metal, as Firefox's WebGPU does outside Windows, and nothing else of
  wgpu-native's defaults changes (AGENTS.gpu.md item 20): its OpenGL backend, wgpu's second tier, never starts, so no
  adapter is offered on it and no vendor OpenGL driver is loaded. On the web the browser's instance.
- **`instance.requestAdapter(options:) -> AdapterRequest`,** from `AdapterOptions.make(power:)` or
  `AdapterOptions.withSurface(surface:, power:)`, which holds a reference on the surface while it lives
  (`PowerPreference`: `Default`, `LowPower`, `HighPerformance`).
- **`options.forceFallbackAdapter(on:)`** is WebGPU's `forceFallbackAdapter`, false by default: when on, only a fallback
  adapter may answer, one the implementation runs in software or with reduced performance, whose `info().kind()` is
  `AdapterKind::CPU`. It is WARP natively on Windows and in Firefox, and SwiftShader in a Chromium browser started with
  `--enable-unsafe-webgpu` (Chrome also wants `--enable-unsafe-swiftshader`). Where there is none, as on Metal or in a
  Chromium browser started without those flags, the request fails with `NoAdapter`. A fallback device draws the same
  bytes on every run, which a golden image compared byte for byte needs.
- **`request.poll() -> AdapterStatus`:** `Pending`, `Ready(adapter)` or `Failed(error)`. A poll after `Ready` answers
  `Failed(Taken)`. **No adapter here for the request is `GpuError::NoAdapter(words)`,** webgpu.h's `Unavailable`: a
  browser or system without WebGPU (headless Firefox 160 here), or none matching the options. Any other failure is
  `Refused(words)`, in the implementation's words. The adapter keeps a reference on the instance it came from, so its device requests process that
  instance's events.
- **What an adapter answers:**
  - `info()`, an `AdapterInfo`: `vendor()`, `architecture()`, `device()` and `description()`, which a browser may leave
    blank; `backend()` (`Backend`); `kind()` (`AdapterKind`); `vendorId()` and `deviceId()`;
  - `limits()`, a `Limits`: WebGPU's limits as public fields, with `Limits.defaults()` WebGPU's defaults table;
  - `features()`, a `FeatureSet` of `Feature` (webgpu.h's 22): `FeatureSet.empty()`, `with(feature:)` and
    `has(feature:)`.
- **Natively on Direct3D 12, shaders compile with DXC where it is found** (AGENTS.gpu.md item 16). wgpu-native compiles
  a program's WGSL with Microsoft's DXC when Windows' loader finds `dxcompiler.dll` beside the program or on the PATH,
  and with FXC, which Windows carries, otherwise. FXC stops at Shader Model 5.1, so under it a Direct3D 12 adapter
  offers no `ShaderF16`, and 64-bit integers, wave operations, mesh shaders and ray tracing are DXC's alone. The package
  never stops a program over it: the first adapter on Direct3D 12 to answer without DXC prints one line to stderr, once
  a process (`@kama/gpu: Direct3D 12 compiles this program's shaders with FXC (Shader Model 5.1): …`).
  `tools/fetch-dxc.sh` fetches Microsoft's release, pinned, into `third_party/dxc/<platform>/` with its three licences.
  A Windows program ships `dxcompiler.dll` beside it under Microsoft's terms (`LICENSE-MS.txt` there: whoever
  distributes it has its end users agree to terms that protect it, and indemnifies Microsoft); kama does not copy it
  there yet, as it does not copy `wgpu_native.dll` (kama's KR-350). `dxil.dll` is not needed. A browser compiles with
  its own compiler, and Vulkan and Metal need neither.
- **An adapter gives one device, on every leg,** as a browser gives: once a request of any copy of it is granted, the
  adapter is consumed, and a later request fails with `GpuError::Consumed` at once, without asking WebGPU. A request
  that settles after another consumed the adapter fails the same way, and only a granted request consumes. A program
  that wants two devices requests two adapters. wgpu-native would grant a second device; the package keeps WebGPU's
  rule so a program written natively does not break in a browser.
- **A device asked for a feature its adapter does not list is refused, on every leg,** as WebGPU's `requestDevice`
  refuses it, and the adapter is left as it was. Natively the package refuses it before asking wgpu-native, in its words
  (`the adapter does not offer the feature …`), since wgpu-native v29.0.1.1 gives a device asked for one it does not
  list (`TextureComponentSwizzle` on an Apple GPU, measured 2026-12-12); in a browser the browser refuses it, in its
  words. `CoreFeaturesAndLimits`, which WebGPU gives every adapter and wgpu-native does not list, is passed to it.
- **`adapter.requestDevice(options:) -> DeviceRequest`,** polled to `DeviceStatus`: `Pending`,
  `Ready(device, queue)` or `Failed(error)`. `DeviceOptions.defaults()` asks for WebGPU's default limits and no
  feature, never the adapter's, so a program does not depend on its machine by accident. A program raises a limit or
  adds a feature in `options.limits` and `options.features`. A request names only the limits it raised, so the
  implementation's own defaults stand for the rest, and it fails, in the implementation's words, when the adapter lacks
  what it asks for.
- **A `Device`** holds its adapter, which a surface's `configure` asks again before each configure:
  - `adapterInfo()`, WebGPU's `GPUDevice.adapterInfo`: the `AdapterInfo` of the adapter it came from, an adopted device's
    the adapter it was adopted with, as that adapter's `info()` answers it, on every leg (AGENTS.gpu.md item 17);
  - `limits()` and `features()`;
  - `createBuffer(descriptor:)`, `createTexture(descriptor:)` and `createCommandEncoder()`;
  - `poll(wait:)`: natively it finishes what it can and fires the device's callbacks, `wait` blocking until its queue
    is empty; on the web it does nothing, since the browser's event loop does it between frames.
- **`Device.adopt(raw:, adapter:)`** takes a device made elsewhere, with the adapter it came from. It keeps the callbacks
  its maker gave it, since webgpu.h sets them only when a device is made, so its errors and its loss never reach this
  package (below).

## A device's errors and its loss

Each device's uncaptured errors reach that device's holders, and no other device's. The seam keeps a state block per
device, made with its request and handed to both of its callbacks.

- **`device.takeErrors() -> DeviceErrors`** drains the device's channel:
  - `reports()`, the errors since the last drain, the oldest first, each a `GpuErrorReport` with `kind()` (a
    `GpuErrorKind`: `Validation`, `OutOfMemory`, `Internal` or `Unknown`) and `message()`, the implementation's words
    whole;
  - `dropped()`: the channel holds 64 reports, keeps the oldest when full (the first error is usually the cause, the
    later ones its cascade), and counts the rest;
  - `watched()`, false for an adopted device, whose errors reach its maker's callback;
  - `isEmpty()`.
- **An error nobody reads is never silent: `DeviceOptions.printErrors`, on by default,** prints each report to stderr
  as the channel takes it, as `@kama/gpu: a validation error: <words>` (`an out-of-memory error`, `an internal error`,
  `an error` for the other kinds), the words whole. The report stays in the channel for `takeErrors()`. What a popped
  scope caught is not printed; what a scope dropped unpopped caught goes to the channel, and is. On the web stderr is
  the browser's console. A program that reads its channel itself turns it off.

  Every copy of a device shares one channel. Natively an error is in it when the call that caused it returns. On the
  web it arrives once the device's queue is next used, by the next tick: a submit, a `writeBuffer`, a map or a frame
  drawn lets it through, and while nothing is queued it waits (measured in Chrome 157). A program drawing every frame
  sees its errors a frame later. **Firefox 160 reports a device's uncaptured error once for each message:** a repeat of
  words the device already reported is dropped by the browser and never reaches the channel (measured 2026-11-12), so
  an error made every frame is seen once there. A scope still catches each.
- **`device.lost() -> Optional<DeviceLoss>`,** with its `reason()` (a `LossReason`: `Unknown` or `Destroyed`) and its
  `message()`. A device whose instance went first is not lost. Natively wgpu-native reports no loss of a destroy or a
  release, and a real loss only at a later call; so the package also asks, before every submit and every map, whether
  the device can still take work, and records the loss the first time it cannot, in wgpu-native's words. It asks by
  creating an encoder it releases unfinished, which keeps nothing, so a program writing a buffer and submitting every
  frame runs with flat memory.
- **Natively, a command buffer a program finishes is kept until it is submitted.** wgpu-native v29.0.1.1 keeps every
  command buffer finished and released unsubmitted until the process ends (wgpu-native #638), about 2.6 MB each on
  Vulkan with a write pending, so a program submits every command buffer it finishes. A browser drops one.
- **A device that can no longer take work never ends the program.** Natively a submit to it, or a map of one of its
  buffers, would end the process inside wgpu-native, so the package skips the submit, as a browser drops one, and fails
  the map at once; `lost()` then answers. On the web the browser does the same.
- **Every handle made from a device holds its state block:** a queue, a buffer, a texture, a view, an encoder, a pass,
  a command buffer and a surface's frame. wgpu-native reports a handle's error to its device's callback after the
  device's last release, so the block lives until the last of them is dropped, and its errors land in a block nobody
  reads. A handle `adopt`ed from elsewhere holds none.
- **Error scopes: `device.pushErrorScope(filter:) -> ErrorScope`,** with `ErrorFilter` `Validation`, `OutOfMemory` or
  `Internal`. A scope catches the errors of the calls made on its thread while it is open, the device's and every
  handle's made from it, by WebGPU's rules:
  - it keeps the first error its filter matches, and swallows the rest;
  - an error it does not match goes to the scope beneath it, and past the last to the channel;
  - `scope.pop() -> Result<ScopePop, GpuError>` consumes the scope, and `ScopePop.poll()` answers a `PopStatus`:
    `Pending`, `Ready(caught)` with the `Optional<GpuErrorReport>` it caught, or `Failed(error)`. Natively it is ready
    at once; on the web, a tick later;
  - scopes pop in the reverse of the order they were pushed. A pop out of order is refused with
    `GpuError::OutOfOrder`; the scope is spent all the same, and is popped once the scopes above it are, so the stack
    never jams;
  - a scope dropped unpopped pops itself. What a scope its holder never popped had caught goes to the channel, never
    nowhere;
  - an `ErrorScope` is not `Sendable`: it belongs to the thread that pushed it.

  Natively the seam keeps the scopes itself, a stack per thread in the device's block, over the uncaptured callback,
  which every error measured reaches inside the call that caused it. So neither of wgpu-native's aborting scope paths,
  an `Internal` filter and a pop with none pushed, is reachable. On the web the scopes are the browser's, and the seam
  keeps their order. An adopted device's errors reach its maker's callback, so natively its scopes catch nothing.

What the seam is built on is held by `tools/check-facts.sh` (`tests/facts/wgpufacts.c`), natively, case by case, so a
wgpu-native that changes it fails the gate by name:
- an uncaptured error reaches its device's callback inside the call that caused it, on the calling thread, with that
  device's userdata, and nothing more arrives later;
- an encoder's error is reported inside its `finish`, not at the bad command;
- a child reports to its device's callback after the device's last release;
- no loss is reported: not at a destroy, a poll, the device's last release or its last child's;
- a WGSL error is reported inside `wgpuDeviceCreateShaderModule`, as a validation error whose words place it as
  `wgsl:<line>:<column>`, the column in characters, mark its span with a caret a character, and name the module's label
  in a `Shader` line;
- an empty command encoder's finish reports nothing on a working device, and on a destroyed one reports the loss inside
  the call, in "Parent device is lost";
- an encoder's creation reports nothing on a working device, and on a destroyed one reports the loss inside the call,
  to the lost callback and not the uncaptured one; released unfinished, it reports nothing more and leaves nothing in
  wgpu-native's registry, where ten command buffers finished and released unsubmitted are all kept (wgpu-native #638);
- seven calls end the process, each matched by its panic's words: an error on a device with no uncaptured callback,
  an `Internal` error scope pushed, an error scope popped with none pushed, `wgpuInstanceWaitAny`, a command buffer
  whose `finish` failed submitted, an empty submit to a destroyed device, and `wgpuShaderModuleGetCompilationInfo`.

Measured, each held by the tests per leg:
- wgpu-native answers a device request at once; a browser a tick or two later;
- wgpu-native reports `maxBindGroupsPlusVertexBuffers` as 0 and its device's `maxImmediateSize` as 0 (immediates are
  its own feature), where Chromium reports 24 and 64, WebGPU's defaults. Firefox 160 has no `maxImmediateSize`, so the
  package answers 0 there too, and Firefox's run holds it to that 0 (`--no-immediates`);
- wgpu-native lists 14 of webgpu.h's 22 features, and not `CoreFeaturesAndLimits`, which a browser lists;
- the words differ: wgpu-native's begin "Validation Error" and name the call, Dawn's name the object and the rule;
- a command buffer whose `finish` failed runs nothing on either leg: natively the package never submits it, and a
  browser refuses its submit, reporting "[Invalid CommandBuffer] is invalid due to a previous error";
- a failed device request's state block is released at once on both legs.

## Flag sets

**Each of WebGPU's flag sets is a type of its own**, as kama's are (`std::fs::Permissions`). Each member is a set of
one, and sets are joined with `|` (`BufferUsage::MapRead | BufferUsage::CopyDst`). One set cannot stand where another is
wanted, though webgpu.h gives them the same numbers.
- `has(flags:)` asks whether a set holds every flag of another.
- `==` compares two sets by their flags.
- `bits()` is webgpu.h's number, for a program that binds more of webgpu.h itself.
- **No empty usage can be written,** since WebGPU refuses a buffer or a texture with no usage. `ColorWriteMask` has
  `None`, since WebGPU takes a target written in no channel.

The sets:
- **`BufferUsage`:** `MapRead`, `MapWrite`, `CopySrc`, `CopyDst`, `Index`, `Vertex`, `Uniform`, `Storage`, `Indirect`
  and `QueryResolve`.
- **`TextureUsage`:** `CopySrc`, `CopyDst`, `TextureBinding`, `StorageBinding` and `RenderAttachment`.
- **`ShaderStage`:** `Vertex`, `Fragment` and `Compute`.
- **`ColorWriteMask`:** `None`, `Red`, `Green`, `Blue`, `Alpha` and `All`.

## Buffers

- **`device.createBuffer(descriptor:)`,** from WebGPU's description: `BufferDescriptor.make(size:, usage:)`, `usage` a
  `BufferUsage`, and `label(text:)`, which the implementation's words name the buffer by. A size past 2^53 - 1 is
  clamped to 2^53 - 256, which no device reaches, so the device refuses it as it refuses any size past its limits,
  where a browser would throw and end the program.
- **`buffer.size()`.**
- **`buffer.mapRead(offset:, size:) -> BufferRead`,** polled to `ReadStatus` (`Pending`, `Ready` or `Failed(error)`),
  then `bytes()` copies the mapped range out, the same bytes however often it is asked. Dropping the read unmaps the
  buffer.

## Textures and views

- **`device.createTexture(descriptor:)`,** from a `TextureDescriptor`, WebGPU's `GPUTextureDescriptor`.
  - `TextureDescriptor.make(width:, height:, format:, usage:)` is a 2D texture of one layer, one mip level and one
    sample, `usage` a `TextureUsage`. Its parts:
    - `depthOrArrayLayers(count:)`: a 3D texture's depth, or the array layers of a 1D or 2D one;
    - `dimension(kind:)`, a `TextureDimension` (`D1`, `D2` or `D3`);
    - `mipLevelCount(count:)` and `sampleCount(count:)`;
    - `viewFormat(format:)`, which adds a format a view of the texture may take besides its own (its sRGB or linear
      twin);
    - `label(text:)`.
  - It is handed back at once. What WebGPU refuses is a validation error naming the label, to the device's channel or
    a scope: a size of 0 or past the device's limits, more mip levels than the size has, a multisampled texture with
    mips, layers, 3D or storage, a 3D depth texture, a view format that is not a twin, and a 3D BC or ASTC texture
    without its Sliced3D feature.
  - **A format whose feature the device was not given is refused in the package's words** (its `requiredFeature()`,
    below), as the texture's format or as a view format, where a browser throws, which ends a web program, and
    wgpu-native reports a validation error. The texture handed back is made empty, 2D, in RGBA8Unorm with no view
    formats, under a quiet section, so it is invalid.
- **`texture.width()`, `height()`, `depthOrArrayLayers()`, `mipLevelCount()`, `sampleCount()`, `dimension()`,
  `format()` and `usage()`:** WebGPU's `GPUTexture` attributes, as the backend holds them, whether or not it took the
  texture. `format()` is `None` only for a format webgpu.h names none for, on a texture made elsewhere. A texture the
  package refused answers its substitute's: 0 wide, 2D, in RGBA8Unorm.
- **`texture.createView(descriptor:)`,** from a `TextureViewDescriptor`, WebGPU's `GPUTextureViewDescriptor`.
  - `TextureViewDescriptor.make()` is a view of the whole texture, in its own format and usage, with WebGPU's default
    dimension for it. Its parts:
    - `format(format:)`: the texture's own, or one of its view formats;
    - `dimension(kind:)`, a `TextureViewDimension`;
    - `mips(first:, count:)` and `layers(first:, count:)` (WebGPU's `baseMipLevel` and `baseArrayLayer`; kama reserves
      `base`);
    - `aspect(kind:)`, a `TextureAspect` (`All`, `StencilOnly`, `DepthOnly`);
    - `usage(flags:)`: some of the texture's usages;
    - `label(text:)`.
  - What WebGPU refuses is a validation error, to the device's channel or a scope: a range of mips or layers past the
    texture's, a cube of other than 6 layers, a format not among the view formats, and an aspect the format lacks.
    Dawn's words name the view's label; wgpu-native's never do.
  - A count of 2^32 - 1 is clamped to 2^32 - 2, since webgpu.h reads 2^32 - 1 as "the rest", so WebGPU refuses it as
    past the texture.
  - **Refused in the package's words, the view handed back invalid** (the texture's from one past its last mip level,
    under a quiet section):
    - a count of 0, which ends a native program;
    - a format whose feature the device was not given, where a browser throws;
    - a usage the texture was not made with, which wgpu-native takes and WebGPU refuses.

    A texture holds a reference on its device to report them through. An adopted texture has none, so they are
    refused unreported there.
- **`TextureFormat` names every format webgpu.h has (101),** the same numbers on both legs:
  - `value()`, webgpu.h's number, and `TextureFormat::fromValue(value:)`, `None` for a number webgpu.h names no
    format for (an implementation's own extensions among them);
  - `name()`;
  - `isSrgb()`, and `srgb()` and `linear()`: a format's sRGB and linear forms;
  - `requiredFeature()`: the feature a device must be given before the format is used at all (WebGPU's "texture format
    required features"), or `None`. `TextureCompressionBC` for the 14 BC formats, `TextureCompressionETC2` for the 10
    ETC2 and EAC ones, `TextureCompressionASTC` for the 28 ASTC ones, `Depth32FloatStencil8` for itself, and
    `TextureFormatsTier1` for the six 16-bit norms (`R16Unorm` to `RGBA16Snorm`); the other 42 need none. Generated
    with the enum, by the formats' names, since no header carries the table.

## Samplers

- **`device.createSampler(descriptor:)`,** from WebGPU's `GPUSamplerDescriptor`. `SamplerDescriptor.make()` holds
  WebGPU's defaults (clamp to the edge, nearest, LOD clamps 0 to 32, no comparison, anisotropy 1). Its parts are set in
  the groups WebGPU's validation relates:
  - `addressModes(u:, v:, w:)`, each an `AddressMode` (`ClampToEdge`, `Repeat`, `MirrorRepeat`);
  - `filters(mag:, min:, mipmap:)`, `FilterMode`s and a `MipmapFilterMode` (`Nearest`, `Linear`). An anisotropy above
    1 needs all three `Linear`;
  - `lodClamp(min:, max:)`;
  - `compare(function:)`, a `CompareFunction` (`Never`, `Less`, `Equal`, `LessEqual`, `Greater`, `NotEqual`,
    `GreaterEqual`, `Always`), which makes it a comparison sampler;
  - `maxAnisotropy(count:)`;
  - `label(text:)`.
- What WebGPU refuses is a validation error naming the label: anisotropy with a nearest filter, a min clamp above the
  max, a negative clamp.
- **A LOD clamp that is NaN or infinite is refused in the package's words,** where a browser would throw, and where
  wgpu-native takes a NaN silently. A +inf max clamps nothing, and is taken as 10^30.

## Bind group layouts, pipeline layouts and bind groups

- **`device.createBindGroupLayout(descriptor:)`:** a `BindGroupLayoutDescriptor.make()` with
  `entry(binding:, visibility:, layout:)` per binding, and `label(text:)`.
  - `visibility` is a `ShaderStage` set.
  - `layout` is a `BindingLayout`, WebGPU's "exactly one of", so a binding with no kind or two cannot be written:
    - `Buffer(layout: BufferBindingLayout)`: `kind` (`BufferBindingType`: `Uniform` by default, `Storage`,
      `ReadOnlyStorage`), `hasDynamicOffset` and `minBindingSize`;
    - `Sampler(layout: SamplerBindingLayout)`: `kind` (`SamplerBindingType`: `Filtering` by default, `NonFiltering`,
      `Comparison`);
    - `Texture(layout: TextureBindingLayout)`: `sampleType` (`TextureSampleType`: `Float` by default,
      `UnfilterableFloat`, `Depth`, `Sint`, `Uint`), `viewDimension` (`TextureViewDimension`: `D1`, `D2` by default,
      `D2Array`, `Cube`, `CubeArray`, `D3`) and `multisampled`;
    - `StorageTexture(layout: StorageTextureBindingLayout.make(format:))`: its format, which WebGPU requires, `access`
      (`StorageTextureAccess`: `WriteOnly` by default, `ReadOnly`, `ReadWrite`) and `viewDimension`.

    Each is a `type value` whose fields start at WebGPU's defaults.
  - A `minBindingSize` past 2^53 - 1 is clamped, which keeps its meaning, since no buffer reaches either.
  - **A storage texture in a format whose feature the device was not given is refused in the package's words,** as a
    texture is. The layout handed back has that entry's format made RGBA8UnormSrgb, never a storage format, under a
    quiet section, so it is invalid.
- **`device.createPipelineLayout(descriptor:)`:** a `PipelineLayoutDescriptor.make()`, `group(layout:)` per bind group
  layout, group 0 first, and `label(text:)`.
- **`device.createBindGroup(descriptor:)`:** a `BindGroupDescriptor.make(layout:)`, `entry(binding:, resource:)` per
  binding, and `label(text:)`.
  - `resource` is a `BindingResource`, exactly one of:
    - `Buffer(binding: BufferBinding)`: `whole(buffer:)`, `range(buffer:, offset:, size:)` or `rest(buffer:, offset:)`;
    - `Sampler(sampler:)`;
    - `Texture(view:)`.
  - A binding's offset and size past 2^53 - 1 are clamped.
  - **A range of 0 bytes is refused in the package's words,** where wgpu-native ends the process. The group handed back
    is made with that range past the end of any buffer, under a quiet section, so it is invalid.
- Each handle (`BindGroupLayout`, `PipelineLayout`, `BindGroup`) is a copy-is-`AddRef` resource with `adopt` and `raw`.
- What WebGPU refuses is a validation error naming the label: a binding number twice, a writable storage buffer seen by
  the vertex stage, a group missing a binding or holding the wrong kind, a plain sampler where a comparison one is
  wanted, a range past its buffer, a group under its layout's `minBindingSize`, one holding a refused sampler, and more
  groups than `maxBindGroups`.

## Shader modules

- **`ShaderModuleDescriptor.make(wgsl:)`,** WebGPU's `GPUShaderModuleDescriptor`: the WGSL, which WebGPU requires, and
  `label(text:)`, which the implementation's words name the module by. `wgsl()` and `labelText()` read it back.
- **`device.createShaderModule(descriptor:) -> ShaderModule`,** handed back at once, as WebGPU's is. An error in the
  WGSL is reported as every error is, to the device's channel or a scope, naming the module's label, and whatever is
  made from the module is invalid too. A copy of a module is another reference; `ShaderModule.adopt(raw:, wgsl:)` takes
  one made elsewhere, with its WGSL.
- **`module.compilationInfo() -> CompilationRequest`,** WebGPU's `getCompilationInfo`, polled to a `CompilationStatus`:
  `Pending`, `Ready(info)` or `Failed(error)`. A poll after `Ready` answers `Ready` again, and every request of a module
  and its copies reads the same answer.
- **`CompilationInfo`:** `messages()`, in the implementation's order, and `hasErrors()`. Each `CompilationMessage` has
  `kind()` (a `CompilationMessageKind`: `Error`, `Warning` or `Info`), `message()`, and its place **in UTF-8 bytes of
  the WGSL**, kama's unit for a string: `line()` and `column()` from 1, `offset()` from 0, and `length()`, the span it
  points at. A message with no place has all four 0.

What each leg answers, measured on 2026-11-12:

| | native (wgpu-native v29.0.1.1) | web (Dawn, Chrome 157 and Edge 157) |
|---|---|---|
| the messages | the error wgpu-native reported inside `createShaderModule`, kept as the module was made, as one message: naga's `Shader …` line | the browser's, asked once as the module is made |
| how many | the first error only | the first error only, and warnings with their notes |
| warnings | none: naga has no warning to give through C | a warning (a `derivative_uniformity` diagnostic) arrives as `Warning` |
| the place as given | `wgsl:<line>:<column>`, the column in characters, and a caret a character | offset and length in UTF-16 code units, which emdawnwebgpu passes on as webgpu.h's UTF-8 fields unconverted (its own TODO) |

So natively the package never calls `wgpuShaderModuleGetCompilationInfo`, which wgpu-native ends the process on, and on
the web it asks once: **emdawnwebgpu frees a module's cached messages when it is asked a second time** after the first
was answered, and hands the freed memory to the second answer.

**A message's words are one line on every leg.** naga's report, natively and in Firefox 160 (whose WebGPU is wgpu's),
runs over several lines: its `Shader '<label>' …` line, then the source line echoed and its carets, which the message's
place already gives. The package keeps that line, or a message's first line that is not blank where it has none, as
Dawn's is. Firefox reports places in UTF-16 units as Dawn does, the first error only, and no warning, as naga gives none.

## Render pipelines

- **`device.createRenderPipeline(descriptor:) -> RenderPipeline`,** handed back at once, its error reported as every
  error is, to the device's channel or a scope. Its description is WebGPU's `GPURenderPipelineDescriptor`, its
  dictionaries as kama types (AGENTS.gpu.md item 12, decision 1):
  - `RenderPipelineDescriptor.make(layout:, vertex:)` takes the two parts WebGPU requires. `layout` is a `Layout`:
    `Auto`, read from the shaders, or `Explicit(layout:)`, a `PipelineLayout`. Then `fragment(state:)`,
    `depthStencil(state:)` and `label(text:)`; `primitiveMut()` and `multisampleMut()` change those parts in place
    (`d.primitiveMut().cullMode = CullMode::Back;`).
  - `VertexState.make(module:, entryPoint:)`, with `constant(name:, value:)` for a WGSL `override` and
    `buffer(layout:)` per vertex buffer slot. A `VertexBufferLayout.make(arrayStride:)` has `stepMode(mode:)`
    (`VertexStepMode`: `Vertex` by default, `Instance`) and `attribute(format:, offset:, shaderLocation:)`. `format` is
    a `VertexFormat`, every one webgpu.h names (41), generated with `TextureFormat`, with `value()` and `name()`.
  - `FragmentState.make(module:, entryPoint:)`, with `constant(name:, value:)`, `target(state:)` per colour attachment,
    and `emptyTarget()` for one left empty (WebGPU's `null` target).
  - The value parts are `type value`s whose fields start at WebGPU's defaults and whose `make` takes what WebGPU
    requires:
    - `PrimitiveState.make()`: `topology` (`PrimitiveTopology`: `PointList`, `LineList`, `LineStrip`, `TriangleList`
      by default, `TriangleStrip`), `stripIndexFormat` (an `Optional<IndexFormat>`: `Uint16` or `Uint32`), `frontFace`
      (`FrontFace`: `CCW` by default, `CW`), `cullMode` (`CullMode`: `None` by default, `Front`, `Back`) and
      `unclippedDepth`;
    - `MultisampleState.make()`: `count` (1), `mask` (every sample) and `alphaToCoverageEnabled`;
    - `DepthStencilState.make(format:, depthWriteEnabled:, depthCompare:)`, with `stencilFront` and `stencilBack`
      (`StencilFaceState.make()`: `compare`, `Always` by default, and `failOp`, `depthFailOp` and `passOp`, each a
      `StencilOperation`, `Keep` by default), `stencilReadMask` and `stencilWriteMask` (every bit), and `depthBias`,
      `depthBiasSlopeScale` and `depthBiasClamp` (0);
    - `ColorTargetState.make(format:)`: `blend` (none by default) and `writeMask` (a `ColorWriteMask`, `All` by
      default);
    - `BlendState.make(color:, alpha:)`, each a `BlendComponent.make()`: `operation` (`BlendOperation`: `Add` by
      default, `Subtract`, `ReverseSubtract`, `Min`, `Max`), `srcFactor` (`One`) and `dstFactor` (`Zero`), each a
      `BlendFactor`.
  - So a target or a constant cannot be written for a stage that is not there, and a part with no kind cannot be
    written either. webgpu.h's bindings start zero-filled, where a sample mask of 0 draws nothing, silently, on both
    legs. The package hands over every default itself.
- **`device.createRenderPipelineAsync(descriptor:) -> RenderPipelineRequest`,** polled to a `RenderPipelineStatus`:
  `Pending`, `Ready(pipeline)` (as often as asked, each a new reference) or `Failed(error)`.
  - **Its failure lands in the request alone,** never in the device's channel or a scope, as the browser's does, and
    is never printed. A `PipelineError` (an `Error`), a render pipeline's or a compute pipeline's, as WebGPU's one
    `GPUPipelineError` (AGENTS.gpu.md item 19, decision 2), has `reason()` (`PipelineErrorReason`: `Validation` or
    `Internal`), `message()`, and `stages()`: each stage's `StageMessages`, its `stage()` (a `ShaderStage` of one) and
    its module's `messages()`, placed in UTF-8 bytes of its WGSL. A render pipeline lists its vertex stage, then its
    fragment stage if it has one. On the web a failure answers once those are in.
  - **Natively the package compiles on isolates of its own,** since wgpu-native's asynchronous call ends the process
    (a fact, below): `DeviceOptions.compileWorkers` of them (half the cores, at least 1), started by the device's first
    asynchronous request. A job is a deep copy of the description, holding a reference on each handle it names, so the
    description may be dropped at once. A worker makes the pipeline under a scope of its own thread, which catches any
    error for the request.
    - Asking never waits: a pool's channel holds 256 jobs, and the rest wait beside it in the device's overflow, which
      a worker takes from first.
    - Every copy of the device holds the pool, and so does every pending request, so a request is answered after its
      device's last copy is gone, as WebGPU's promise keeps its device. The last holder's drop joins the isolates once
      they have run what is queued; a request dropped while pending is freed without being compiled.
    - On the web the browser compiles, and the web build stays single-threaded.
  - What the package refuses fails the request at once, in its words (decision 9).
  - An adopted device's errors reach its maker's callback, so natively a failed asynchronous pipeline of it answers
    `Ready` with an invalid pipeline, as its scopes already catch nothing.
- **`pipeline.getBindGroupLayout(index:) -> BindGroupLayout`:** group `index`'s layout, read from the shaders of a
  pipeline made with `Layout::Auto`.
- `RenderPipeline` is a copy-is-`AddRef` resource with `adopt` and `raw`.
- **What a browser throws on, or wgpu-native ends the process on, is refused in the package's words** (decision 9):
  - a pipeline constant or a depth bias that is not a finite number;
  - a depth write to a format with no depth (Stencil8, or a colour format);
  - a target or depth format whose feature the device was not given (`TextureFormat.requiredFeature()`);
  - a `Src1` blend factor without `DualSourceBlending`.

  The pipeline handed back is made with no fragment stage, no depth, no vertex buffer and no constant, which WebGPU
  refuses on both legs, under a quiet section, so it is invalid. A stride or an attribute offset past 2^53 - 1 is
  clamped.
- **What wgpu-native takes and WebGPU refuses is refused on both legs, in the package's words** (decision 10), so a
  pipeline made natively is one a browser makes too:
  - more vertex buffer slots than the device's `maxVertexBuffers`, counting slots with no attribute, which wgpu-native
    leaves uncounted. The limit is the device's: WebGPU's 8, or what `DeviceOptions.limits` asked for, up to the
    adapter's;
  - alpha to coverage at a sample count of 1. A fragment stage's `discard` keeps or drops a fragment exactly, and alpha
    to coverage with multisampling is taken.

  Firefox 160 takes alpha to coverage at one sample too, as wgpu-native does, so the refusal holds it there as well;
  it counts the slots, as Dawn does.
- **A colour target the fragment stage never writes must write no channel** (`ColorWriteMask::None`), or be an empty
  slot (`emptyTarget()`). With a write mask that is not zero, Edge, Chrome for Testing and Firefox 160 refuse it as a
  validation error naming the label, while wgpu-native takes it and leaves the target's pixels undefined (a fact,
  below). The package cannot tell it, since
  that needs the stage's outputs.
- What WebGPU refuses is a validation error naming the label:
  - a missing entry point, or a layout that does not match the shaders;
  - a stride not a multiple of 4 or past the limit;
  - a sample count of 3, or more than 8 targets;
  - a strip index format with a list, or a depth bias with lines;
  - a target that cannot be rendered to;
  - a constant the shader does not declare;
  - min or max blending with a factor other than One;
  - `unclippedDepth` without `DepthClipControl`;
  - a depth test on Stencil8.

  `getBindGroupLayout` past `maxBindGroups` is one too, naming the pipeline on the web.

## Compute pipelines

- **`device.createComputePipeline(descriptor:) -> ComputePipeline`,** handed back at once, its error reported as every
  error is, to the device's channel or a scope (WebGPU's `createComputePipeline`; AGENTS.gpu.md item 19). Its
  description is WebGPU's `GPUComputePipelineDescriptor`, as kama types (item 12, decision 1):
  - `ComputePipelineDescriptor.make(layout:, compute:)` takes the two parts WebGPU requires: `layout`, a `Layout`
    (`Auto`, read from the shader, or `Explicit(layout:)`), and `compute`; then `label(text:)`;
  - `ComputeState.make(module:, entryPoint:)`, with `constant(name:, value:)` for a WGSL `override`.
- **`pipeline.getBindGroupLayout(index:) -> BindGroupLayout`:** group `index`'s layout, read from the shader of a
  pipeline made with `Layout::Auto`. Past the pipeline's groups but within maxBindGroups it is an empty layout, with no
  error, on every leg; past maxBindGroups it is a validation error. An index at 2^31 or above is clamped, where
  emdawnwebgpu would hand a browser a negative number.
- `ComputePipeline` is a copy-is-`AddRef` resource with `adopt` and `raw`.
- **`device.createComputePipelineAsync(descriptor:) -> ComputePipelineRequest`,** polled to a `ComputePipelineStatus`
  (`Pending`, `Ready(pipeline)`, `Failed(error)`), as a render pipeline's request is (item 19, decision 2): its failure
  in the request alone, a `PipelineError` listing the compute stage's messages; natively compiled on the same isolates,
  since wgpu-native's asynchronous call ends the process here too (a fact, below); a constant that is not a finite
  number failing it at once, in the package's words.
- **A pipeline constant that is not a finite number is refused in the package's words,** where a browser throws
  (decision 9). The pipeline handed back is made with no constant, naming an entry point no WGSL can declare, under a
  quiet section, so it is invalid, and a dispatch with it is an error of its own.
- What WebGPU refuses is a validation error: a module that did not compile, an entry point the module lacks, a layout
  that does not match the shader, a constant the shader does not declare.
- **Workgroup memory natively** (item 19, decision 4): WGSL gives a `var<workgroup>` a zero first value, and every
  browser zeroes it. wgpu-native v29.0.1.1 makes every compute pipeline with wgpu's zeroing off, so natively a
  workgroup variable starts with what the GPU's shared memory last held: on Vulkan, measured, the previous dispatch's
  words; Direct3D 12 with FXC refuses a shader that reads one before writing it. A shader that runs alike on both legs
  writes its workgroup memory before it reads it, as every native GPU API requires.

## Command encoding, passes and the queue

- **`encoder.beginRenderPass(descriptor:) -> RenderPass`,** from WebGPU's `GPURenderPassDescriptor` (decisions 5 and
  13), takes the encoder, which the pass holds until `pass.end()` hands it back (item 19, decision 3):
  ```
  RenderPass draw = give encoder.beginRenderPass(descriptor: give frame);
  draw.setPipeline(pipeline: lit);
  draw.draw(vertexCount: 36, instanceCount: 1, firstVertex: 0, firstInstance: 0);
  encoder = give draw.end();
  ```
  A pass dropped unended takes its encoder with it, and nothing is recorded.
  - **`RenderPassDescriptor.make()`,** then `color(attachment:)` for each colour attachment in order, `emptyColor()`
    for one left empty (WebGPU's `null`, as a pipeline's `emptyTarget()`), `depthStencil(attachment:)` and
    `label(text:)`; and for queries, below, `occlusionQuerySet(querySet:)` and `timestampWrites(writes:)`.
  - **`ColorAttachment.make(view:, load:, store:)`:** `LoadOp { Clear(color), Load }` and `StoreOp { Store, Discard }`;
    then `resolveTarget(view:)` and `depthSlice(slice:)`. `ColorAttachment.clearing(view:, color:)` is the common case,
    cleared and stored. A `Color` is made memberwise: `Color.of(r:, g:, b:, a:)`.
  - **`DepthStencilAttachment.make(view:)`, typed per aspect,** then `depth(access:)` and `stencil(access:)`:
    `DepthAccess { ReadOnly, ReadWrite(load, store) }` with `DepthLoad { Clear(value), Load }`, and their stencil twins
    `StencilAccess` and `StencilLoad`. Read-only with ops, writable without them, and a clear with no value cannot be
    written. `DepthStencilAttachment.clearingDepth(view:, value:)` is the common case, the depth cleared and stored.
    An aspect the view's format has but is given no access is WebGPU's error.
  - **What WebGPU refuses of a pass is reported at `encoder.finish()`,** where WebGPU reports every encoding error, on
    both legs (measured).
  - **These are refused in the package's words, and reported at `finish()` too** (decision 14). The refused values
    never reach the backend, and the encoder is spoiled:
    - a clear colour or depth clear value that is not a finite number, which a browser throws on (decision 9);
    - depth or stencil ops on a view whose format lacks that aspect, which wgpu-native takes (decision 10). Read-only
      there is taken on both legs, so it is passed on;
    - a depth or stencil view as a colour attachment after another, on which wgpu-native v29 ends the program
      (decision 9);
    - natively on Direct3D 12 below wgpu-native 30, a pipeline that writes an aspect the pass holds, at `setPipeline`.
      There a depth-stencil attachment read-only in every aspect its format has, on a texture made without
      TextureBinding, is begun writable, loaded and stored, its contents as they were, since wgpu 29 loses the device
      at it; the pass then refuses what WebGPU refuses where the attachment is read-only: a pipeline writing depth
      (`depthWriteEnabled`), or stencil (a write mask not 0, and a face it does not cull changing stencil). A view
      made elsewhere, whose texture's usage the package never saw, is never held ([AGENTS.gpu.md](AGENTS.gpu.md)
      item 13).

    A refusal is reported in place of the backend's error unless the encoder's own error came first, which is then
    the one reported, in WebGPU's order. A scope around `finish()` catches it as it catches any encoding error.
  - A depth clear value of 0 is passed wherever none is given: emdawnwebgpu hands webgpu.h's "no clear value", NaN,
    to a browser, which throws. A depth slice of 2^32 - 1, webgpu.h's "no slice", is clamped to 2^32 - 2.
  - **An encoder holds a reference on its device,** as a texture does, so a refusal inside its passes reaches the
    device's channel. An adopted encoder has no device, and refuses unreported.
- **The pass's commands** (decision 11), each WebGPU's, its errors reported at `encoder.finish()`:
  - `setPipeline(pipeline:)`;
  - `setVertexBuffer(slot:, binding:)` and `setIndexBuffer(binding:, format:)`, over a `BufferBinding` (`whole`,
    `range`, `rest`). There is no unbind: a draw needs every slot its pipeline reads, and ignores the rest;
  - `setBindGroup(index:, group:)`, and `setBindGroupWithOffsets(index:, group:, offsets:)` for its dynamic buffers'
    offsets, a `View<const uint32>` in binding order;
  - `setBlendConstant(color:)`, `setViewport(x:, y:, width:, height:, minDepth:, maxDepth:)`,
    `setScissorRect(x:, y:, width:, height:)` and `setStencilReference(reference:)`;
  - `draw(vertexCount:, instanceCount:, firstVertex:, firstInstance:)` and `drawIndexed(indexCount:, instanceCount:,
    firstIndex:, baseVertex:, firstInstance:)`;
  - `drawIndirect(indirectBuffer:, indirectOffset:)` and `drawIndexedIndirect(indirectBuffer:, indirectOffset:)`: the
    same draws, their numbers read from a buffer made with `Indirect` as the GPU draws, `draw`'s four or `drawIndexed`'s
    five in their order, 4 bytes each (AGENTS.gpu.md item 22). A compute pass earlier in the encoder may write them, so
    the GPU decides how much is drawn. An offset not a multiple of 4, numbers past the buffer's end and a buffer without
    `Indirect` are validation errors. **A first instance other than 0 needs `Feature::IndirectFirstInstance`**: without
    it that draw draws nothing on every leg, and no error says so. An offset past 2^53 - 1 is clamped.
  - `beginOcclusionQuery(queryIndex:)` and `endOcclusionQuery()`, below.

  Where a browser would throw (decision 9):
  - **Clamped,** so WebGPU refuses them as it refuses the number given: a slot, a group index or a scissor value at
    2^31 or above, to 2^31 - 1, since emdawnwebgpu hands such a number to JavaScript negative; and an offset or a size
    past 2^53 - 1, as a bind group's are.
  - **Refused in the package's words, at `finish()`,** as a pass's description is (decision 14): a blend constant or a
    viewport value that is not a finite number; and, on the web alone, a draw count (vertices, indices or instances)
    of 2^31 or more, which emdawnwebgpu converts as a 31-bit number, though WebGPU and wgpu-native take it. A pass
    holds its encoder's device and its label for this, and an adopted pass refuses unreported.
- **`encoder.copyTextureToBuffer(texture:, buffer:, width:, height:, bytesPerRow:)`:** a region of the texture's first
  level, `bytesPerRow` a multiple of 256.
- **`encoder.copyBufferToBuffer(source:, sourceOffset:, destination:, destinationOffset:, size:)`,** WebGPU's
  `copyBufferToBuffer` (item 19, decision 1): `size` bytes of `source` from `sourceOffset` into `destination` at
  `destinationOffset`. It is how a storage buffer is read back, since WebGPU lets `MapRead` join `CopyDst` alone. A copy
  of 0 bytes is taken. What WebGPU refuses is a validation error at `finish()`: an offset or a size not a multiple of 4,
  a range past either buffer, a buffer copied into itself, a source without `CopySrc` or a destination without
  `CopyDst`. An offset or a size past 2^53 - 1 is clamped, where a browser would throw.
- **`encoder.beginComputePass(descriptor:) -> ComputePass`,** WebGPU's `beginComputePass` (item 19, decision 3), takes
  the encoder; the pass holds it until `pass.end()` hands it back:
  ```
  ComputePass scatter = give encoder.beginComputePass(descriptor: ComputePassDescriptor.make());
  scatter.setPipeline(pipeline: place);
  scatter.setBindGroup(index: 0, group: records);
  scatter.dispatchWorkgroups(workgroupCountX: groups, workgroupCountY: 1, workgroupCountZ: 1);
  CommandEncoder next = give scatter.end();
  ```
  - `ComputePassDescriptor.make()`, with `label(text:)` and `timestampWrites(writes:)`, below.
  - A pass dropped unended takes its encoder with it; nothing is recorded, and nothing reported.
- **The compute pass's commands,** each WebGPU's, its errors reported at `encoder.finish()`:
  - `setPipeline(pipeline:)`;
  - `setBindGroup(index:, group:)`, and `setBindGroupWithOffsets(index:, group:, offsets:)` for its dynamic buffers'
    offsets, a `View<const uint32>` in binding order;
  - `dispatchWorkgroups(workgroupCountX:, workgroupCountY:, workgroupCountZ:)`. A dispatch of 0 workgroups runs none and
    is taken; a count past the device's maxComputeWorkgroupsPerDimension is a validation error;
  - `dispatchWorkgroupsIndirect(indirectBuffer:, indirectOffset:)`: the three counts read from a buffer, refused as an
    indirect draw is. A count past maxComputeWorkgroupsPerDimension runs none, and no error says so.

  A count or an index at 2^31 or above is clamped to 2^31 - 1, where emdawnwebgpu would hand a browser a negative
  number, so WebGPU refuses it as it refuses the number given.
- **`encoder.finish() -> CommandBuffer`,** which consumes the encoder. An error the recording made is reported here,
  to the device's channel or the innermost scope that catches it (natively inside the call, measured).
- **`queue.submit(commands:)`,** which consumes the command buffer. Natively a command buffer whose `finish` reported
  an error is not submitted, since wgpu-native ends the process on that submit: its error is in the channel or a scope
  already, and a browser refuses the same submit after reporting it. Nor is one submitted to a device that can no
  longer take work, which a browser drops.
- **`queue.writeBuffer(buffer:, offset:, data:)`,** `data` a `View<const uint8>`, which kama's byte views give only over a
  type proved free of padding and pointers (`value.bytes()`, `list.view()`).
  - The write lands before any later submit's work, and any later map sees it, on both legs. Natively the device's
    queue is flushed by an empty submit as a map starts, since wgpu-native keeps writes until the next submit.
  - What WebGPU refuses is a validation error: an offset not a multiple of 4, a range past the buffer, a buffer
    without `CopyDst`, a mapped one.
  - **A byte count not a multiple of 4 is refused in the package's words,** where a browser would throw, and nothing is
    written. An offset past 2^53 - 1 is clamped.
  - On an adopted queue, which has no device to report through, such a refusal is dropped.
- **`queue.writeTexture(destination:, data:, layout:, size:)`,** WebGPU's `writeTexture` (AGENTS.gpu.md item 14): the
  texels of a region `size` wide written from `data`, a `View<const uint8>`, before any later submit's work.
  - **`TexelCopyTextureInfo.make(texture:)`,** WebGPU's `GPUTexelCopyTextureInfo`: the texture's first mip level, from
    its first texel, every aspect. Its parts: `mipLevel(level:)`, `origin(x:, y:, z:)` (`z` a 3D texture's depth or an
    array layer) and `aspect(kind:)`.
  - **`TexelCopyBufferLayout.make()`,** WebGPU's `GPUTexelCopyBufferLayout`: the texels from the data's start, each
    stride unsaid. Its parts: `offset(bytes:)`, `bytesPerRow(bytes:)` and `rowsPerImage(count:)`. WebGPU needs
    `bytesPerRow` only for more than one row and `rowsPerImage` only for more than one image, and, unlike a buffer's
    copy into a texture, neither needs any alignment. A stride of 2^32 - 1, which webgpu.h reads as unsaid, is taken as
    2^32 - 2.
  - **`Extent3D.of(width:, height:, depthOrArrayLayers:)`,** WebGPU's `GPUExtent3D`, the region's size in texels.
  - What WebGPU refuses is a validation error on both legs: rows or images closer than the texels need, data too
    short, a region past the texture, a texture without `CopyDst`, multisampled or of a depth format, a mip level or an
    aspect it lacks, an invalid texture. An offset past 2^53 - 1 is clamped, where a browser would throw.

## Render bundles

Draws recorded once and executed in any number of passes (WebGPU's `GPURenderBundle`; AGENTS.gpu.md item 23).

```
RenderBundleEncoderDescriptor d = RenderBundleEncoderDescriptor.make();
d.color(format: TextureFormat::RGBA8Unorm);
RenderBundleEncoder still = device.createRenderBundleEncoder(descriptor: give d);
still.setPipeline(pipeline: lit);
still.draw(vertexCount: 36, instanceCount: 1, firstVertex: 0, firstInstance: 0);
bundles.add(item: give still.finish());
pass.executeBundles(bundles: bundles);
```

- **`device.createRenderBundleEncoder(descriptor:) -> RenderBundleEncoder`,** from `RenderBundleEncoderDescriptor.make()`,
  which says what passes the bundle is for: `color(format:)` for each colour attachment in order, `emptyColor()` for one
  left empty, `depthStencil(format:)`, and `sampleCount(count:)`, 1 by default. `depthReadOnly(on:)` and
  `stencilReadOnly(on:)` say no pipeline in it writes that aspect, which a pass holding it read-only needs. `label(text:)`
  names the encoder and its bundle. Formats WebGPU refuses are a validation error as the encoder is made, and one whose
  feature the device was not given is refused in the package's words, where a browser throws.
- **The encoder has a pass's setting and drawing calls,** by the same names and with the same clamps: `setPipeline`,
  `setBindGroup`, `setBindGroupWithOffsets`, `setVertexBuffer`, `setIndexBuffer`, `draw`, `drawIndexed`, `drawIndirect` and
  `drawIndexedIndirect`. The viewport, the scissor, the blend constant, the stencil reference and occlusion queries are the
  pass's, and a bundle's draws take them from it.
- **`encoder.finish() -> RenderBundle`** consumes the encoder. What WebGPU refuses of the recording is one validation error
  here, and the bundle is invalid. A `RenderBundle` is a copy-is-`AddRef` resource holding all it draws with. Natively
  `raw()` is null for an invalid one, and `adopt(raw:, depthReadOnly:, stencilReadOnly:)` takes what the handle does not
  tell. The encoder has neither.
- **`pass.executeBundles(bundles:)`** takes a `DynamicArray<RenderBundle>` and draws each in order, one as often as it is
  named. The pass has no pipeline, group or buffer set after it, as WebGPU has it. A bundle made for other formats or
  another sample count than the pass's, one not made to hold what the pass holds read-only, and an invalid one are each a
  validation error at the pass's encoder's `finish()`.
- **Making a bundle costs more natively than in a browser.** wgpu-native v29 ends the program on a bundle it refuses, so
  the package records the same commands in a render pass that is never submitted, and makes the bundle only when wgpu
  takes that. Beside an RTX 4090 a bundle of ten draws takes 0.02 ms where it would take 0.001, and one of 20,000 draws 1.4
  where it would take 0.74. Each bundle made keeps about 1 KB until the program ends (wgpu-native's #638). Executing one costs
  nothing more. So a program makes a bundle when what it draws changes, never each frame.
- **In Firefox 160 a bundle cannot be executed in a pass holding depth or stencil read-only:** it drops both flags (its bug
  2093100), so the pass's encoder is refused at its `finish()`. A program records those draws on the pass itself there.

## Queries

A set of queries is written by a pass, resolved into a buffer by its encoder, and read as any buffer is (WebGPU's
`GPUQuerySet`; AGENTS.gpu.md item 21).

- **`device.createQuerySet(descriptor:) -> QuerySet`,** from `QuerySetDescriptor.make(kind:, count:)` with
  `label(text:)`. `kind` is WebGPU's `type`, a word kama keeps: `QueryType { Occlusion, Timestamp }`. A `QuerySet` is a
  copy-is-`AddRef` resource with `adopt` and `raw`, and answers `kind()` and `count()`.
  - A count past 4,096 is WebGPU's validation error. A count of 0 is wgpu's too, natively and in Firefox, where Chrome
    takes it.
  - Timestamps need `Feature::TimestampQuery`. Without it a set of them is refused in the package's words, where a
    browser throws (decision 9), and the set handed back is invalid.
  - **Natively a Mac's adapter does not offer it,** since wgpu resolves a timestamp on Metal before the GPU has written it
    (its #11237; AGENTS.gpu.md item 24, GPU-22). In Firefox on a Mac, whose WebGPU is wgpu's too, it is offered and a
    time can read 0 or an older one's. Chrome's are right there.
  - A Mac's GPU holds 32 sets of timestamps at once, and wgpu loses the device at the next: make a few and keep them.
- **Occlusion queries** count the samples drawn that pass every depth and stencil test. The pass's description names
  their set (`occlusionQuerySet(querySet:)`), and the pass opens and closes each: `beginOcclusionQuery(queryIndex:)`,
  the draws, `endOcclusionQuery()`. One is open at a time, and each is written once a pass. WebGPU promises 0 where no
  sample passed and not 0 where one did, and no more.
- **Timestamps** are the times a pass begins and ends, a render pass or a compute pass:
  `timestampWrites(writes: PassTimestampWrites.both(querySet:, beginningOfPassWriteIndex:, endOfPassWriteIndex:))`, or
  `PassTimestampWrites.beginning(querySet:, beginningOfPassWriteIndex:)` or `.end(querySet:, endOfPassWriteIndex:)` for
  one alone. Neither, which WebGPU refuses, cannot be written.
- **`encoder.resolveQuerySet(querySet:, firstQuery:, queryCount:, destination:, destinationOffset:)`** writes the
  results into a buffer made with `QueryResolve`, a little-endian uint64 each, at an offset that is a multiple of 256.
- **A timestamp counts nanoseconds on every leg:** natively the instance asks wgpu to convert the GPU's own ticks as
  they are resolved. Only a difference of two means anything, and WebGPU lets one be odd: a program drops a pass whose
  end reads before its beginning, or either reads 0, as an Apple GPU gives a pass that runs no shader. Passes that need
  nothing of one another may overlap. Chrome rounds each to 100 microseconds unless its WebGPU developer features are on.
- **What nothing has written** reads 0, an occlusion query on every leg and a timestamp in a browser. Natively a
  timestamp not yet written reads as the time its set was made.
- Every other misuse is a validation error at `finish()` on both legs: a query past its set or of the other kind, one
  opened twice, left open, or with no set; one query at both a pass's ends; a resolve past its set or its buffer, at an
  offset off 256, or into a buffer without `QueryResolve`. A number a browser would throw on, or one webgpu.h reads as
  "none", is clamped to one WebGPU refuses.

## Surfaces

A surface is what WebGPU presents into, made on an `@kama/window` window.

- **`Surface.make(instance:, window:) -> Result<Surface, GpuError>`.** A copy shares the surface, its window and how
  it was last configured. On the web a canvas the browser gives no WebGPU context (a browser without WebGPU, or a
  canvas holding another kind of context) is refused, `Refused("the browser gives this canvas no WebGPU context")`,
  where emdawnwebgpu's own check would end the program. Natively a window with no native handle (`NativeKind::None`)
  is refused, `Refused("no surface for this window on this system")`: a headless one, or a closed one. **A surface holds its window** (a
  `NativeWindow`, `@kama/window`'s counted handle), so the two drop in either order, and so do adapter options made with it
  and a frame from it.
- **On macOS a surface draws into a Metal layer,** a `CAMetalLayer` the package puts on the window's view at the window's
  first surface. It is one a window, so a second surface there shares it. Each `configure` gives it the window's scale and
  the frames' colour space: sRGB, as a browser's canvas has, or extended linear sRGB for frames of RGBA16Float. wgpu-native
  sets neither, and macOS promises no colour matching to a layer with no colour space, so a screen wider than sRGB could
  show a game's colours stronger than a browser does.
- **Once the window's `Window` is dropped, the window is closed, and the surface never reaches it again:**
  - `configure` refuses with `ConfigureError::Closed`;
  - `acquire` refuses with `SurfaceError::Closed`, where wgpu-native would hand out frames that go nowhere;
  - `capabilities` is refused;
  - a frame acquired before the close is dropped by `present()`, never presented.

  The program drops the surface, and makes a new one on a live window if it wants one.
- **`surface.capabilities(adapter:) -> Result<SurfaceCapabilities, GpuError>`:**
  - `formats()`, in the surface's order, which is its preference; a format the package does not name is left out,
    never guessed. **On the web, a format the browser refuses for a canvas is left out too:** WebGPU says every canvas
    takes BGRA8Unorm, RGBA8Unorm and RGBA16Float, and has no question for it, but Firefox 160 refuses RGBA16Float (its
    bug 1834395). So the seam tries the three on a canvas of its own, once a page, when the page's first device is
    granted, and until then lists all three;
  - `presentModes()`, `alphaModes()` and `usages()`.

  `SurfaceCapabilities.make(formats:, presentModes:, alphaModes:, usages:)` is public, so a test can hand in another
  leg's answer, and it refuses what webgpu.h promises every surface has: a format, Fifo, an alpha mode and
  `RenderAttachment`.
- **`caps.preferred() -> SurfaceConfig`,** the one way to make a configuration, its fields public for a program to
  change:
  - `format`, the surface's first;
  - `viewFormat`, that format's sRGB form when it has one and is not one already, so the same code draws the same
    colours on every leg;
  - `present`, Fifo;
  - `alpha`, the surface's first;
  - `usage`, `RenderAttachment`.

  `PresentMode` is `Fifo`, `FifoRelaxed`, `Immediate` or `Mailbox`, and `AlphaMode` is `Opaque`, `Premultiplied`,
  `Unpremultiplied` or `Inherit`, both named as webgpu.h names them. webgpu.h's `Auto` is left out, so every leg says
  what it chose.
- **`surface.configure(device:, config:) -> Result<Unit, ConfigureError>`,** at the window's size in pixels as of its
  last `pump()`, which `@kama/window`'s `NativeWindow.framebufferSize()` answers. The window is the one writer of its
  size, as a WebGPU canvas's `configure()` takes none: on the web the canvas's pixels are the window's, and the seam
  hands emdawnwebgpu a size of 0, which leaves them alone. Drawing below the window's resolution is a render to a
  texture scaled into the frame. It checks everything against the surface's own answer for the device's adapter before
  WebGPU sees it, since wgpu-native aborts the process on every invalid configure and a browser throws:
  - `NoArea`: the window has no area, as a minimised one has on Win32; the routine answer is to skip frames until it has
    one. On X11 and on macOS a minimised window keeps its size, so it is configured as any other (`@kama/window`'s WIN-30);
  - `TooLarge(most)`: past the device's `maxTextureDimension2D`, which `DeviceOptions` can raise up to the adapter's;
  - `NotOffered(words)`: a choice the surface does not offer, named, or one the browser refused by throwing, in its
    words: emdawnwebgpu lets the exception out, and the seam catches it, so it never ends the program. The surface keeps
    the configure it had;
  - `Closed`: the window is closed;
  - `NoWindow`: an adopted surface, which has no window to size it, and which its maker configures.
- **`surface.acquire() -> Result<SurfaceTexture, SurfaceError>`.** `SurfaceError` is:
  - `Occluded`: the system shows none of the window; natively the acquire sleeps 32 ms first, so a loop that skips the
    frame does not spin. wgpu answers it on Metal alone. On macOS that is a window hidden, minimised or wholly under
    others, one just opened until the system has shown it, a frame or two, and every window while the session is locked; it
    is told at a `pump()`. On X11 a window that is minimised, covered or hidden gives its frames as if it were shown;
  - `Outdated` and `Lost`: configure again. A window resized since its last `pump()` answers `Outdated` on X11, and a
    configure before the next pump, at the size it had, is taken. **On macOS a resize answers neither:** the frames keep the
    size they were configured at, stretched over the window, so a program configures again when `framebufferSize()` is no
    longer the size it configured at, which serves on every system;
  - `Timeout`: try the next frame;
  - `Failed`: anything else;
  - `Closed`: the window is closed, so drop the surface;
  - `NotConfigured`: no configure has succeeded on the surface, a programming error, so configure it first. wgpu-native
    ends the process on that acquire, and a browser throws. An adopted surface is taken as configured, by its maker.

  `Closed` and `NotConfigured` are the package's own, answered without asking WebGPU; webgpu.h has no such status.
- **A frame (`SurfaceTexture`):**
  - `view()` is in the configured view format;
  - `texture()` can be copied from;
  - `suboptimal()`;
  - `present()` consumes the frame. On the web the seam skips the explicit present, which emdawnwebgpu aborts on, and
    on every leg a frame whose window has closed is dropped instead.

What each leg's surface answers, measured (Windows 2026-11-10, Linux 2027-01-01 under Xvfb, macOS that day, the web 2026-11-11):

| | native (Windows, Vulkan, an AMD Radeon 880M) | native (Linux, Vulkan on X11: an RTX 4090; lavapipe) | native (macOS, Metal, an Apple M4) | web (Chrome 157 and Edge 157 headless, on the Radeon, a canvas) |
|---|---|---|---|---|
| formats, in order | RGBA8UnormSrgb, BGRA8UnormSrgb, RGBA8Unorm, BGRA8Unorm, RGB10A2Unorm | BGRA8UnormSrgb, BGRA8Unorm | BGRA8UnormSrgb, BGRA8Unorm, RGBA16Float, RGB10A2Unorm | BGRA8Unorm (the preferred canvas format), RGBA8Unorm, RGBA16Float |
| present modes | Immediate, Fifo, FifoRelaxed | Fifo, Immediate; lavapipe Immediate, Mailbox, Fifo, FifoRelaxed | Fifo, Immediate | Fifo |
| alpha modes | Opaque | Opaque; lavapipe Opaque, Inherit | Opaque, Unpremultiplied | Opaque, Premultiplied |
| usages | RenderAttachment, TextureBinding, CopySrc | RenderAttachment, TextureBinding, CopySrc | RenderAttachment, CopySrc | none answered; the package fills in what a WebGPU canvas accepts (RenderAttachment, TextureBinding, CopySrc, CopyDst) until Dawn answers |
| 0.5 grey through the sRGB view, the linear one | 188, 128 | 188, 128 | 188, 128 | 188, 128 (BGRA8Unorm through BGRA8UnormSrgb) |

## Tests

`tools/test.sh` is the gate. It runs:
- `tools/check-bindings.sh`: the bindings, `TextureFormat` and `COVERAGE.md` against what the headers and the safe API
  make, the coverage rules on their fixture, and the constants;
- `tools/check-facts.sh`: what wgpu-native does that the seam is built on, 46 facts, natively, its asynchronous
  render and compute pipeline calls' aborts, its aborts on a render bundle it refuses, and its taking a colour target the
  fragment stage never writes among them;
- `kama check` on the package and its tests;
- `tests/`, one program run as a `std::app` `App`, a step a tick: 561 cases natively with a display, debug and release
  (Linux, on an RTX 4090; 560 on lavapipe; 530 on macOS, whose adapter offers no timestamps and no fallback).
  Among them the compute cases (`tests/src/compute.kama`): `@kama/graphics`' scatter first, records written at the
  slots a second buffer names, one thread a word, read back through `copyBufferToBuffer` with every other slot's words
  kept, its layout given and read from the shader.
  Natively a tick takes no time, so a case that waits for the GPU's own threads waits by the clock. Natively one tick
  writes a buffer every frame for 10,000 frames, each frame's work submitted and waited on, held to wgpu-native's
  registry keeping no command buffer more and the process growing less than 64 MB (`tests/src/kept.kama`); the gate
  fails a native run whose output lacks either case. On Windows the
  native legs run with `dxcompiler.dll` on the PATH (`tools/fetch-dxc.sh`, which the gate needs there), and the fallback
  adapter is held to DXC by its `ShaderF16`; one more run of the debug build has no DXC (`--no-dxc`) and is held to FXC,
  `ShaderF16` offered failing it, and to the FXC line printed once, where the legs with DXC are held to never printing
  it.
  Its windows open with `@kama/window`'s `focused: false`, so a run never takes the keyboard (`tests/src/quiet.kama`),
  and a window it minimises is minimised without activation;
- `printErrors`, held from outside the program: each run's output holds the printing device's two errors, printed
  once each, and nothing of the error a popped scope caught, since every other device the tests open turns printing off;
- `examples/clear`, a real window cleared for 60 frames with no skipped acquire and no WebGPU error, unless
  `KAMA_WINDOW_NO_DISPLAY` is set. Under `--frames` it leaves the focus where it is;
- each example's run of `--frames` ends, failing, once it has had no frame for 10 s, and says why: a check has nobody to
  uncover its window. On macOS the gate needs a session that is not locked: the tests put their window over every other
  program's, without the focus, and a case fails, naming a locked session and a sleeping screen, when the system shows none
  of it;
- `examples/triangle`, a real window, 600 × 400 so that a copy's rows need padding, drawn for 60 frames with no WebGPU
  error, unless `KAMA_WINDOW_NO_DISPLAY` is set (AGENTS.gpu.md item 12, decision 15). Its last frame is copied out of
  the window before it is presented and read back, and three texels are held within 3 of 255: the centre, a third of
  each corner's colour; a point towards the red corner at the frame's angle and the window's aspect ratio, which only a
  spin written to the uniform each frame puts there; and a corner of the window, the clear colour. "60 frames with no
  error" is also what a frame with nothing drawn gives, so the pixels are what is held. The program fails a run that
  never read its frame back, and the gate fails a run whose output lacks the read back's line. Its source holds no
  `raw()`, `adopt`, `extern fn` or webgpu.h name, so nothing in it is released by hand;
- the xfails: an encoder used after `finish()`, which must be refused for the move; each use of an encoder a pass
  holds (a copy beside an open compute pass and beside an open render pass, `finish` with either open, two compute
  passes open, a render pass begun beside a compute pass) refused as a use after a move, and a pass of either kind or
  an encoder copied refused as a type with no `copy`; and one flag set where another is wanted, held to its
  four refusals;
- the web leg, headless, on the page's canvases: `tests/` (521 cases in Chrome for Testing, 516 in Firefox), `examples/clear` (60 frames on `#canvas`) and
  `examples/triangle` (60 frames on `#canvas`, the last read back) under `kama run --target WASM --headless` in Edge,
  Chrome as installed and the pinned Firefox 160, each with the printErrors check and the read back's line. Firefox's run holds each of its differences, so the day one goes, its run fails:
  `maxImmediateSize` to 0 (`--no-immediates`); a WGSL warning to no message (`--no-shader-warnings`); a buffer of
  2^53 - 256 bytes to an out-of-memory error, which is how Firefox reports it (`--huge-buffer-out-of-memory`); a render
  pass error to not naming the pass, as wgpu's never do (`--unnamed-pass-errors`); a depth slice of 2^32 - 2 on a 2D
  view to being taken (`--unchecked-depth-slice`); and a render bundle's read-only flags to being dropped, and a sample
  count of 16 for one to being taken (`--unchecked-bundles`). All three also run under `kama run` in the pinned Chrome for Testing,
  started as `tools/browsers.mjs` says, with the flags that offer WebGPU SwiftShader, so it runs the fallback adapter's
  cases; Edge and an installed Chrome run on their real GPU as a player's do, and hold that none is offered
  (`--no-fallback-adapter`). `--adapter-optional`, which turns a missing adapter into a named skip, is passed by no leg;
  it is kept for a host with no GPU.

What runs on one leg only: wgpu-native's own timing (an error in the channel when its call returns, a scope's pop ready
at once, the seam's scopes) and its aborts natively; a window wider than `maxTextureDimension2D` on the web, and
natively on macOS and on X11, whose server makes a window that wide where no window manager keeps it narrower. A minimised
window is Win32's `NoArea`, and a canvas the page does not display the web's. A window resized, hidden or widened from
outside its program is X11's, whose server takes it from any program (`tests/csrc/gputests_x11.c`). `Occluded`, a resize
that answers nothing, and the window's layer are macOS's (`tests/csrc/gputests_cocoa.m`).
