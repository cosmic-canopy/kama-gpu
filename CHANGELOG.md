# Changelog

All notable changes to `@kama/gpu`. The format is [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this
package follows [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.1.4] — 2027-01-02

A program that builds on 0.1.3 needs no change.

### Added

- **A surface on Linux** (GPU-11, 2027-01-01): `Surface.make` takes an X11 window, where it refused it as having no
  surface, so a program draws in a window there as on Windows. On a Wayland desktop the window is XWayland's. It needs the
  handle `@kama/window` 0.1.1 answers. On X11 a minimised window keeps its size and goes on giving frames, where on Win32
  it has no area.
- **A surface on macOS** (GPU-11, 2027-01-01): `Surface.make` takes a Cocoa window, over Metal, so a program draws in a
  window on a Mac too. Its frames are shown in sRGB, as a browser shows a canvas's, whatever the screen's own colours are.
  A window the system shows none of (hidden, minimised, wholly covered, or any while the session is locked) answers
  `Occluded`. A resized window answers nothing: configure again when `framebufferSize()` changes, as on every system.

### Fixed

- **It builds on kama 0.10.20 and later** (2027-01-02), which 0.1.3 does not. From there no function is null in kama (its
  KR-817), and ten records of the WebGPU binding hold a callback that a zeroed one leaves null. Every kama since 0.9.1523
  takes this version, the released 0.10.0 among them. Nothing a program calls changes.

## [0.1.3] — 2027-01-02

A program that builds on 0.1.2 needs a newer kama, and no other change.

### Changed

- **It needs kama 0.9.1523 or later,** for kama's `const` rules (its KR-532): `UnsafeConstPtr<T>` is spelled
  `UnsafePtr<const T>` there and `ConstView<T>` `View<const T>`, and no compiler reads both spellings. The types are the
  ones they were, so a program that names none of them changes nothing but its compiler.
- **`module.compilationInfo()` is a `const fn` again:** the request keeps a read-only handle to the module's text, which
  KR-532 gives, so a program that may only read a module asks it without copying it first. That ends 0.1.1's stopgap.
- **`@kama/window` `^0.1.1`,** the first version that kama 0.9.1523 compiles.

## [0.1.2] — 2026-12-31

A program that builds on 0.1.1 needs no change: everything here is new, or the one fault fixed.

- **New: render bundles** (2026-12-30, kama 0.9.1126; AGENTS.gpu.md item 23, GPU-7's second part).
  `device.createRenderBundleEncoder(descriptor:)` records a pass's setting and drawing calls once, its `finish()` gives a
  `RenderBundle`, and `pass.executeBundles(bundles:)` draws them in any pass of the same formats. Natively a bundle is tried
  out in a pass that is never submitted before it is made, since wgpu-native v29 ends the program on one it refuses.
- **New: indirect draws and dispatches** (2026-12-30, kama 0.9.1126; AGENTS.gpu.md item 22, GPU-7's first part).
  `drawIndirect` and `drawIndexedIndirect` on a render pass, and `dispatchWorkgroupsIndirect` on a compute pass, read
  their numbers from a buffer made with `BufferUsage::Indirect`, so a compute pass can decide how much is drawn.
- **New: queries and timestamps** (2026-12-30, kama 0.9.1126; AGENTS.gpu.md item 21, GPU-6).
  `device.createQuerySet(descriptor:)` makes a `QuerySet` of occlusion queries or timestamps. A render pass counts the
  samples that show between `beginOcclusionQuery(queryIndex:)` and `endOcclusionQuery()`; either kind of pass writes the
  time it begins and ends with `timestampWrites(writes: PassTimestampWrites.both(…))`, or one alone; and
  `encoder.resolveQuerySet(…)` writes them into a buffer made with the new `BufferUsage::QueryResolve`. A timestamp counts
  nanoseconds on every leg. Natively every query is written once as its set is made, since wgpu-native v29 hangs an
  NVIDIA GPU on resolving one that never was. **Natively a Mac's adapter does not offer `Feature::TimestampQuery`**
  (2026-12-31, AGENTS.gpu.md item 24): wgpu reads a timestamp there before the GPU has written it (its #11237), so a
  program finds the feature missing rather than its times wrong. Chrome on a Mac offers it, and its times are right.

- **Fixed: natively a render pass given a depth or stencil view as its second colour attachment, or a later one, ended the
  program** (2026-12-30, kama 0.9.1126), where WebGPU reports a validation error. The package refuses such a view in its own
  words now. 0.1.0 and 0.1.1 have the fault.

## [0.1.1] — 2026-12-25

A compatibility release. 0.1.0 does not compile on kama 0.9.1156 and later, so on no kama release since 0.9.1232;
0.1.1 compiles on 0.9.1126, still its floor, and on 0.9.1331. It needs `@kama/window` 0.1.0, as 0.1.0 did.

- **Changed: `module.compilationInfo()` is no longer a `const fn`** (2026-12-14, kama 0.9.1126 and 0.9.1165), so the
  package compiles on kama 0.9.1156 and later. Their KR-531 makes `const` deep through a copied `Shared`: the request
  keeps a handle to the module's text, and a handle read through a `const` place cannot be kept. A program that asks it
  of a `const` module copies the module first, since a copy is an `AddRef`. A stopgap until kama's KR-532 gives a
  read-only handle that can be kept, when it becomes a `const fn` again.

## [0.1.0] — 2026-12-12

The first version, which needs kama 0.9.1126 or later and `@kama/window` 0.1.0. What it is is [SPEC.md](SPEC.md); each
entry below is a piece as it landed, newest first, with its date and the kama it was built on, and names of its day.

- **Fixed: natively a device asked for a feature its adapter does not list was given** (2026-12-12, kama 0.9.1126).
  WebGPU refuses such a request, and a browser does; wgpu-native v29.0.1.1 gives the device, as it does on an Apple GPU
  asked for `TextureComponentSwizzle`. The package now refuses it natively before asking, in its words, the adapter left
  as it was. A program needs no change. Found by `tests/`' own case on an Apple GPU, which offers every feature the case
  tries before that one, so the case reached it there.
- **`@kama/window` from the registry** (2026-12-12, kama 0.9.1126): the package names `@kama/window` `^0.1.0`, its first
  published version, where it named a checkout beside it by path, so a program names `@kama/gpu` by its version alone,
  and `@kama/window` beside it only when it opens a window itself.
- **New: `device.createComputePipelineAsync(descriptor:)`** (2026-12-02, kama 0.9.1033; AGENTS.gpu.md item 19, decision
  2, GPU-5's third part), polled to a `ComputePipelineStatus`, compiled natively on the package's own isolates as a
  render pipeline is. **Changed:** `PipelineRequest` and `PipelineStatus` are `RenderPipelineRequest` and
  `RenderPipelineStatus`, and a `PipelineError`, now of either kind, lists its stages' messages in `stages()`, each a
  `StageMessages` naming its stage, in place of `vertexMessages()` and `fragmentMessages()`.
- **Changed: a render pass holds its encoder** (2026-12-02, kama 0.9.1033; AGENTS.gpu.md item 19, decision 3, GPU-5's
  second part), as a compute pass does: `beginRenderPass` takes the encoder and `pass.end()` hands it back. Write
  `RenderPass draw = give encoder.beginRenderPass(descriptor: …);` and `encoder = give draw.end();`. Recording on the
  encoder while the pass is open, or finishing it with the pass open, no longer compiles, where it was an error at
  `finish()`. `RenderPass` is no longer copyable and has no `adopt`.
- **New: compute** (2026-12-02, kama 0.9.1033; AGENTS.gpu.md item 19, GPU-5's first part). `device.createComputePipeline(
  descriptor:)` from WebGPU's description (`ComputePipelineDescriptor.make(layout:, compute:)`, `ComputeState.make(
  module:, entryPoint:)` with `constant(name:, value:)`), `pipeline.getBindGroupLayout(index:)`, and the compute pass:
  `encoder.beginComputePass(descriptor:)`, `setPipeline`, `setBindGroup`, `setBindGroupWithOffsets` and
  `dispatchWorkgroups`. **A compute pass holds its encoder:** `beginComputePass` takes it and `pass.end()` hands it back,
  so recording on the encoder while the pass is open, or finishing it with the pass open, does not compile. **Changed:
  `CommandEncoder` is no longer copyable**, so no copy can be recorded on beside a pass. A helper that opens a pass on an
  encoder takes the encoder and hands it back, since a `ref` parameter cannot be consumed.
- **New: `encoder.copyBufferToBuffer(source:, sourceOffset:, destination:, destinationOffset:, size:)`** (2026-12-02;
  item 19, decision 1), brought forward from GPU-8: how a storage buffer is read back.
- **Fixed: natively, a buffer written every frame piled up memory until the process ended** (2026-11-27, kama 0.9.1033;
  AGENTS.gpu.md item 18). Before every submit and every map the package asks whether the device can still take work,
  and it asked by finishing an empty encoder and releasing the command buffer unsubmitted, which wgpu-native v29.0.1.1
  keeps until the process ends (wgpu-native #638). With a write pending, each one kept about 2.6 MB on Vulkan and
  1.2 MB on Direct3D 12, and on Vulkan a submit ended the process after about 2,500 frames. It now asks by creating an
  encoder it releases unfinished, which keeps nothing. A program needs no change, and should submit every command
  buffer it finishes: natively one dropped unsubmitted is still kept.
- **New: `device.adapterInfo()`** (2026-11-19, kama 0.9.978; AGENTS.gpu.md item 17), WebGPU's `GPUDevice.adapterInfo`:
  the `AdapterInfo` of the adapter a device came from, an adopted device's the adapter it was adopted with, as that
  adapter's `info()` answers it, on every leg.
- **New: DXC natively on Windows** (2026-11-18, kama 0.9.978; AGENTS.gpu.md item 16, GPU-16). On Direct3D 12,
  wgpu-native compiles a program's shaders with Microsoft's DXC when `dxcompiler.dll` is beside the program or on the
  PATH, and with FXC, Shader Model 5.1, otherwise. `tools/fetch-dxc.sh` fetches Microsoft's v1.9.2609 release, pinned,
  into `third_party/dxc/<platform>/` with its licences, and a Windows program ships `dxcompiler.dll` beside it under
  Microsoft's terms. Without it the first adapter on Direct3D 12 prints one line, once, and the program runs on FXC.
  The gate needs the DLL on Windows, and holds a run without it to FXC.
- **Fixed: a release build for the web failed to link under Closure** (2026-11-17, kama 0.9.966; AGENTS.gpu.md item
  15). kama 0.9.966 runs Closure over a wasm release (KR-289), and the page half named `GPUTextureUsage`, which Closure
  has no declaration of. It passes the usage's value instead, and quotes the canvas configuration's keys. A program
  needs no change. The gate now runs every web leg in a release build too, and `tools/closure-names.mjs` holds the page
  half's names to it.
- **New: `queue.writeTexture(destination:, data:, layout:, size:)`** (2026-11-16, kama 0.9.965; AGENTS.gpu.md item 14),
  WebGPU's `writeTexture`, brought forward from GPU-8 for `@kama/graphics`' first texture: `TexelCopyTextureInfo` (a
  texture, its mip level, origin and aspect), `TexelCopyBufferLayout` (an offset, and the strides, each unsaid unless
  set) and `Extent3D`. Rows need no alignment. What WebGPU refuses is a validation error on both legs; an offset past
  2^53 - 1 is clamped, where a browser would throw.

- The tests program and both examples state their pace, `run(app:, pace: Pace::EveryRefresh)`, as kama 0.9.958's
  `std::app` asks (KR-281 4g), each ticking as it did; their manifests need kama 0.9.958 or later. Green on kama
  0.9.960 at the same counts (2026-11-15).
- The gate runs every browser under `kama run`, the pinned Chrome for Testing among them with the flags that offer
  WebGPU SwiftShader, started as `tools/browsers.mjs` says (AGENTS.gpu.md item 11), so the DevTools driver,
  `tools/webtest.mjs`, is retired. The gate needs kama 0.9.956 (`--chromium-arg`) or later.
- **Fixed: a lost device's next submit or map ended the process natively** (2026-11-14, kama 0.9.947; AGENTS.gpu.md
  item 13). wgpu-native panics at a submit to a lost or destroyed device, and a map makes an empty submit first. Now the
  package asks before each whether the device can still take work: a submit to one that cannot goes nowhere, a map of
  its buffer fails, and `device.lost()` answers, as in a browser. Found on the fallback adapter, where a read-only depth
  pass loses wgpu-native v29's D3D12 device unless the depth texture can also be bound.

- **New: the fallback adapter** (2026-11-14, kama 0.9.947; GPU-15, AGENTS.gpu.md item 13).
  `AdapterOptions.forceFallbackAdapter(on:)`, WebGPU's `forceFallbackAdapter`: only a fallback adapter may answer, a
  software one (WARP natively on Windows and in Firefox, SwiftShader in Chromium started with WebGPU's flags), whose
  kind is `AdapterKind::CPU`. Where there is none, the request fails with `NoAdapter`.

- **New: `examples/triangle`** (2026-11-13, kama 0.9.943; GPU-4's fifth and last part, AGENTS.gpu.md item 12,
  decision 15). A triangle spun in a window, natively and in a browser, drawn through a vertex buffer, an index buffer
  and a bind group whose uniform is written each frame, through a layout written out, with nothing released by hand.
  Under `--frames N` its last frame is copied out of the window and read back, and three texels are checked; the gate
  runs it on every leg. The render pipeline set, GPU-4, is built.

- **New: the render pass's commands** (2026-11-13, kama 0.9.943; GPU-4's fourth part, AGENTS.gpu.md item 12,
  decision 11): `setVertexBuffer(slot:, binding:)` and `setIndexBuffer(binding:, format:)` over a `BufferBinding`,
  `setBindGroup(index:, group:)` and `setBindGroupWithOffsets(index:, group:, offsets:)`, `setBlendConstant(color:)`,
  `drawIndexed(...)`, `setViewport(...)`, `setScissorRect(...)` and `setStencilReference(reference:)`. There is no
  unbind.
  - A slot, group index or scissor value at 2^31 or above, and an offset or size past 2^53 - 1, are clamped where a
    browser would throw, so WebGPU refuses them.
  - A blend constant or viewport value that is not a finite number is refused in the package's words at
    `encoder.finish()`; so is a draw count of 2^31 or more on the web alone, which emdawnwebgpu cannot hand a browser.

- **Fixed: a mapped read asked for its bytes twice answered nothing the second time on the web** (2026-11-13). A
  browser refuses a second mapped range over the first, so the seam now keeps the first until the unmap.

- **Changed, breaking: a render pass is begun from its description** (2026-11-13, kama 0.9.943; GPU-4's fourth part,
  AGENTS.gpu.md item 12, decisions 5, 9, 10, 13 and 14). `encoder.beginRenderPass(descriptor: RenderPassDescriptor)`
  replaces `beginRenderPass(target:, clear:)`.
  - The description holds colour attachments (`ColorAttachment` with `LoadOp`, `StoreOp`, a resolve target and a
    depth slice; `ColorAttachment.clearing(view:, color:)` for the common case), empty ones, a depth-stencil attachment
    typed per aspect (`DepthStencilAttachment` with `DepthAccess`, `DepthLoad`, `StencilAccess` and `StencilLoad`;
    `clearingDepth(view:, value:)`), and a label.
  - A clear colour or depth clear value that is not a finite number, and ops on an aspect the view's format lacks, are
    refused in the package's words, reported at `encoder.finish()` as WebGPU reports every encoding error.
  - A command encoder now holds a reference on its device, so such a refusal reaches the device's channel.

- **Changed, breaking: a texture view is made from its description** (2026-11-13, kama 0.9.943; GPU-4's fourth part,
  AGENTS.gpu.md item 12, decisions 9, 10 and 12). `texture.createView(descriptor: TextureViewDescriptor.make())`
  replaces `createView()`. The description's parts give a format, a `TextureViewDimension`, `mips(first:, count:)`,
  `layers(first:, count:)`, a new `TextureAspect`, a usage and a label.
  - A count of 0, a format whose feature the device lacks, and a usage the texture was not made with are refused in
    the package's words.
  - A texture now holds a reference on its device, and a surface on the device it was configured with, so a refusal
    reaches the device's channel.

- **Changed, breaking: a texture is made from its description** (2026-11-13, kama 0.9.943; GPU-4's fourth part,
  AGENTS.gpu.md item 12, decisions 1, 5 and 9). `device.createTexture(descriptor: TextureDescriptor.make(width:,
  height:, format:, usage:))` replaces `createTexture(width:, height:, format:, usage:)`, and the description's parts
  give layers, a `TextureDimension`, mip levels, a sample count, view formats and a label. A view format whose feature
  the device was not given is refused in the package's words, as the texture's own format already was.
  - **New:** `texture.width()`, `height()`, `depthOrArrayLayers()`, `mipLevelCount()`, `sampleCount()`,
    `dimension()`, `format()` and `usage()`, WebGPU's `GPUTexture` attributes.

- **Changed: two pipelines wgpu-native took are refused on both legs** (2026-11-13, kama 0.9.940; AGENTS.gpu.md item
  12, decision 10), as WebGPU refuses them, so a pipeline made natively is one a browser makes too: more vertex buffer
  slots than the device's `maxVertexBuffers` (wgpu-native left the slots with no attribute uncounted), and alpha to
  coverage at a sample count of 1. A device that needs more vertex buffers asks for them in `DeviceOptions.limits`.

- **New: `device.createRenderPipelineAsync(descriptor:)`** (2026-11-13, kama 0.9.938; GPU-4's third part,
  AGENTS.gpu.md item 12, decisions 2 and 3): a polled `PipelineRequest`, whose failure lands in the request alone as a
  `PipelineError` carrying each stage's compilation messages. Natively the package compiles on isolates of its own
  (`DeviceOptions.compileWorkers`), since wgpu-native's asynchronous call ends the process.

- **New: `DeviceOptions.printErrors`, on by default** (2026-11-13, kama 0.9.938; GPU-4's third part, AGENTS.gpu.md
  item 12, decision 3, item 2): each error the device's channel takes is printed to stderr as it arrives, so an error
  nobody reads is never silent. A program that reads its channel turns it off.

- **New: render pipelines** (2026-11-13, kama 0.9.938; GPU-4's third part, AGENTS.gpu.md item 12, decisions 1, 2, 6
  and 9):
  - `device.createRenderPipeline(descriptor:)` and `RenderPipeline`, with `getBindGroupLayout(index:)`.
  - `RenderPipelineDescriptor.make(layout:, vertex:)`, `VertexState`, `FragmentState`, `VertexBufferLayout`, and the
    value parts `PrimitiveState`, `MultisampleState`, `DepthStencilState`, `StencilFaceState`, `ColorTargetState`,
    `BlendState` and `BlendComponent`, each at WebGPU's defaults. `Layout` is `Auto` or `Explicit(layout:)`.
  - New enums: `PrimitiveTopology`, `IndexFormat`, `FrontFace`, `CullMode`, `StencilOperation`, `BlendOperation`,
    `BlendFactor`, `VertexStepMode`, and `VertexFormat`, generated with `TextureFormat`.
  - New flag set: `ColorWriteMask`, with `None`.
  - `pass.setPipeline(pipeline:)` and `pass.draw(vertexCount:, instanceCount:, firstVertex:, firstInstance:)`.
  - A non-finite depth bias or pipeline constant, a depth write to a format with no depth, a format or a `Src1` blend
    factor whose feature the device lacks: each a validation error in the package's words, where a browser threw or
    wgpu-native ended the process.

- **Fixed: a texture format whose feature the device lacks no longer ends a web program** (2026-11-13, kama 0.9.938;
  GPU-4's third part, found by its probe, AGENTS.gpu.md item 12, decision 9):
  - `device.createTexture` and a storage texture in `createBindGroupLayout` refuse it in the package's words, on both
    legs, where a browser threw a `TypeError` out of the call.
  - The formats are the compressed families (BC, ETC2 and EAC, ASTC), `Depth32FloatStencil8` and the six 16-bit norms.
- **New: `TextureFormat.requiredFeature()`**, the feature a device must be given before a format is used at all.

- **New: `queue.writeBuffer(buffer:, offset:, data:)`** (2026-11-12, kama 0.9.938; GPU-4's second part,
  AGENTS.gpu.md item 12, decisions 4 and 9):
  - `data` is a `ConstView<uint8>`.
  - A byte count not a multiple of 4 is a validation error in the package's words, and writes nothing.
  - **Fixed natively:** a map now sees every write made before it, as WebGPU defines. wgpu-native kept writes until the
    next submit, so a map with no submit between read the old bytes.

- **New: bind group layouts, pipeline layouts and bind groups** (2026-11-12, kama 0.9.938; GPU-4's second part,
  AGENTS.gpu.md item 12, decisions 1 and 9):
  - `BindGroupLayoutDescriptor` with `entry(binding:, visibility:, layout:)`, where `layout` is a `BindingLayout`:
    buffer, sampler, texture or storage texture, each WebGPU's dictionary as a `type value`.
  - `PipelineLayoutDescriptor` with `group(layout:)`.
  - `BindGroupDescriptor.make(layout:)` with `entry(binding:, resource:)`, where `resource` is a `BindingResource`: a
    `BufferBinding` (`whole`, `range`, `rest`), a sampler or a texture view.
  - A buffer range of 0 bytes is a validation error in the package's words, where wgpu-native ended the process. Sizes
    and offsets past 2^53 - 1 are clamped.

- **New: samplers** (2026-11-12, kama 0.9.938; GPU-4's second part, AGENTS.gpu.md item 12, decisions 8 and 9):
  - `SamplerDescriptor.make()` with WebGPU's defaults, and `device.createSampler(descriptor:)`. Its parts are set as
    `addressModes(u:, v:, w:)`, `filters(mag:, min:, mipmap:)`, `lodClamp(min:, max:)`, `compare(function:)`,
    `maxAnisotropy(count:)` and `label(text:)`.
  - New enums: `AddressMode`, `FilterMode`, `MipmapFilterMode` and `CompareFunction`.
  - A NaN or infinite LOD clamp is a validation error in the package's words, not the end of the program.
- **Nothing a program passes ends it** (decision 9). What a backend would abort the process on, or a browser throw on,
  is refused first and reported as a validation error in the package's words, where WebGPU reports one. The report
  rides a call the backend refuses, so scopes and the channel see it in order on both legs.

- **Breaking: buffers are made from a description** (2026-11-12, kama 0.9.938; GPU-4's second part, AGENTS.gpu.md
  item 12, decisions 7 and 9):
  - `device.createBuffer(descriptor: BufferDescriptor.make(size:, usage:))`, with `label(text:)`, replaces
    `createBuffer(size:, usage:)`.
  - A buffer's label names it in the implementation's error words.
  - A size past 2^53 - 1 is now a validation error on the web too, where the browser threw and ended the program.

- **Breaking: each of WebGPU's flag sets is a type of its own** (2026-11-12, kama 0.9.938; GPU-4's second part,
  AGENTS.gpu.md item 12, decision 6).
  - `BufferUsage`, `TextureUsage` and the new `ShaderStage` are `type value`s, no longer `uint64` constants. Each is
    joined with `|`, read with `has(flags:)`, compared with `==`, and its number is `bits()`.
  - A texture's usage where a buffer's is wanted, or a set mixing the two, no longer compiles. Neither does an empty
    set.
  - `SurfaceConfig.usage` and `SurfaceCapabilities.usages()` are `TextureUsage`. A configure with no usage, which
    `configure` refused, cannot be written.
  - Call sites written with the members (`BufferUsage::MapRead | BufferUsage::CopyDst`) read as before. A `uint64`
    holding a set becomes the set's type.

- **New: shader modules and their compilation messages** (2026-11-12, kama 0.9.928; GPU-4's first part,
  AGENTS.gpu.md item 12, decisions 1 and 3): `ShaderModuleDescriptor.make(wgsl:)` with `label(text:)`,
  `device.createShaderModule(descriptor:)`, and `module.compilationInfo()`, polled to a `CompilationInfo` whose
  `CompilationMessage`s are placed in UTF-8 bytes of the WGSL on both legs. Natively the package keeps the error
  wgpu-native reports as the module is made, and never calls `GetCompilationInfo`, which ends the process (held in
  `tests/facts` with naga's place format); on the web it asks once, since emdawnwebgpu frees its cached answer on a
  second ask. A message's words are one line on every leg (naga's report, natively and in Firefox, keeps its `Shader`
  line). The tests take `--no-shader-warnings`, passed by Firefox's leg alone, since naga gives no warning.

- **Firefox's differences, measured with WebGPU there for the first time** (2026-11-12, kama 0.9.928; AGENTS.gpu.md
  item 11): headless Firefox 160 has WebGPU once one pref keeps its GPU process (kyoten's KY-54, for `kama run` to
  set), and `tests/` then passes all 75 cases in it.
  - **On the web a surface lists only the canvas formats its browser takes:** the seam tries WebGPU's three on a canvas
    of its own when the page's first device is granted, and Firefox's refusal of RGBA16Float (its bug 1834395) leaves
    that format out.
  - **A configure the browser refuses by throwing is `ConfigureError::NotOffered(words)`,** in the browser's words,
    where the exception ended the program.
  - The tests take `--no-immediates`, passed by Firefox's leg alone: Firefox has no `maxImmediateSize`, so the package
    answers 0 there, and the run holds it to that 0. The cases on the web's timing make each error distinct, since
    Firefox reports a device's uncaptured error once for each message.

- **The web leg runs under `kama run`** (2026-11-12, kama 0.9.928; AGENTS.gpu.md item 11): `tests/` and
  `examples/clear` in Edge and Chrome as installed, and `tests/` in the pinned Firefox 160, which gives WebGPU no
  adapter here and so reports that and skips the cases that need one (`--adapter-optional`). `tools/webtest.mjs` stays
  for the pinned Chrome for Testing alone; `tools/browsers.mjs` names the browsers.
- **New: `GpuError::NoAdapter(words)`** for an adapter request webgpu.h answers `Unavailable` (no adapter here for it),
  where `Refused` was. **Breaking** for an exhaustive `match` on `GpuError`.
- **A canvas the browser gives no WebGPU context is refused by `Surface.make`**, saying so, where emdawnwebgpu's
  assertion ended a debug build (`js/gpuseam.js`, the package's first JS library).
- The too-wide surface case asks for one CSS pixel past `maxTextureDimension2D`, so it holds at any device scale.

- **A surface is configured at its window's size** (2026-11-11, kama 0.9.911; GPU-3, AGENTS.gpu.md item 10, decision 2),
  as a WebGPU canvas's `configure()` takes none. **Breaking:** `surface.configure(device:, config:)` loses `width:` and
  `height:`; the size is the window's, as `@kama/window`'s `NativeWindow.framebufferSize()` gives it (its WIN-20), so
  the window stays the one writer of a canvas's pixels. On the web the seam hands emdawnwebgpu a size of 0, which leaves
  the canvas alone. `NoArea` is a window with no area (minimised) and `TooLarge` one past `maxTextureDimension2D`. New:
  `ConfigureError::NoWindow`, for an adopted surface, which its maker configures.
- **The surface cases run in a browser** on the page's canvases, a step a tick, as natively: the refusals, `NoArea` on a
  canvas the page does not display and `TooLarge` on one 9000 pixels wide, the closed-window cases, and a 0.5 grey frame
  read back through the sRGB view (188) and a linear one (128). `tests/` is 86 cases natively, 64 in each browser.
- **`examples/clear` runs in a browser:** a `std::app` `App`, a step a tick, on the page's `#canvas`; the page's query
  is its arguments (`clear.html?arg=--frames&arg=60`). The gate runs it for 60 frames in each browser.

- **One device per adapter, on every leg** (2026-11-11, kama 0.9.911; GPU-3, AGENTS.gpu.md item 10, decision 1), as a
  browser gives. **Breaking:** once a device request of any copy of an adapter is granted, the adapter is consumed, and
  a later request fails with the new `GpuError::Consumed`, at once and without asking WebGPU; one that settles after
  another consumed the adapter fails the same way. Only a granted request consumes. A program that wants two devices
  requests two adapters. `tests/` gains 4 cases and asks each device of an adapter of its own.
- `Limits.defaults()` gives `maxImmediateSize` WebGPU's default, 64, not 0 (the spec's limits table). wgpu-native's
  device reports 0, since immediates are its own feature there.
- **`tests/` runs in a browser** (GPU-3): `tools/test.sh` builds it for the web with its own page (`tests/web/shell.html`)
  and runs it in every headless Chromium browser present (a Chrome for Testing pinned under `~/browsers`, Edge, Chrome)
  through `tools/webtest.mjs`, a stopgap until kama runs a wasm program in a browser (kyoten's KY-50). 33 cases there.

- `tests/` opens its windows through `@kama/window`'s `Window.openWith(…, options:)` with `focused: false` (its WIN-16,
  2026-11-10), in place of GLFW hints of its own, and `examples/clear --frames N` leaves the focus where it is.
- **An acquire before a configure is refused** (2026-11-10, kama 0.9.911; GPU-13, AGENTS.gpu.md item 9), where
  wgpu-native ended the process. **Breaking:** `SurfaceError::NotConfigured`, which `acquire()` answers until a
  configure has succeeded on the surface or any copy of it; an adopted surface is taken as configured. `tests/` gains 5
  cases.
- **A surface holds its window** (2026-11-10, kama 0.9.911; GPU-2, AGENTS.gpu.md item 9), on `@kama/window`'s counted
  `NativeWindow`, so a surface, adapter options made with it and a frame each drop safely in either order with the
  window. **Breaking:** `SurfaceError::Closed` and `ConfigureError::Closed`, which a surface answers once its window's
  `Window` is dropped; `capabilities` is refused then, and a frame whose window closed is dropped by `present()`.
  `tests/` gains 9 cases, and opens its windows unfocused.
- Errors per device (2026-11-10, kama 0.9.911; GPU-1, AGENTS.gpu.md item 2). **Breaking:** `uncapturedErrors()`,
  `lastErrorMessage()` and `lostDevices()`, which counted every device's errors together, are gone.
  - `device.takeErrors()` drains a `DeviceErrors`: its `GpuErrorReport`s (`kind()`, a `GpuErrorKind`, and
    `message()`, whole), `dropped()` (the channel keeps the oldest 64) and `watched()`, false for an adopted device.
  - `device.lost()` answers an `Optional<DeviceLoss>` with its `LossReason` and message.
  - Error scopes: `device.pushErrorScope(filter:)` gives an `ErrorScope` (`ErrorFilter`), and `scope.pop()` a `ScopePop`
    polled to a `PopStatus` with what it caught. A scope keeps its first error; a pop out of order is refused with
    `GpuError::OutOfOrder` and never jams the stack; what an unpopped scope caught goes to the channel. Natively the seam
    keeps the scopes, a stack per thread, so wgpu-native's aborting scope paths are unreachable.
  - Every handle made from a device holds the device's state in the seam, since wgpu-native reports a handle's error to
    its device's callback after the device's last release.
  - Natively a command buffer whose `finish` reported an error is not submitted, since wgpu-native ends the process on
    that submit; its error is in the channel or a scope already.
  - `tools/check-facts.sh` holds what wgpu-native does that the seam is built on, from `tests/facts/wgpufacts.c`.
  - `examples/clear` reports its device's errors.
- **Breaking:** the public constructors are named by kama's rule (2026-11-10, kama 0.9.911, its SPEC § Construction,
  KR-367): `Instance.create()` is `Instance.make()`, `Surface.create(instance:, window:)` is `Surface.make(…)`,
  `FeatureSet.none()` is `FeatureSet.empty()`, `SurfaceCapabilities.of(…)` is `SurfaceCapabilities.make(…)` (it checks
  what it is handed, so it is not memberwise), `AdapterOptions.forSurface(surface:, power:)` is `withSurface(…)`, and
  `Color.rgba(r:, g:, b:, a:)` is `Color.of(…)`, written by `@generate(of)`. `TextureFormat::of(value:)`, which finds the
  format a webgpu.h number names, is `TextureFormat::fromValue(value:)`, since `of` means memberwise. Entries below keep
  the names of their day.
- `COVERAGE.md` (2026-11-10): which of webgpu.h's functions the safe API calls, written by `tools/wgpugen` and held by
  `tools/check-bindings.sh`, its counts a ratchet. 53 of 206 so far.
- **Breaking:** `SurfaceError::OutOfMemory` is gone (2026-11-10, AGENTS.gpu.md item 7): neither leg's webgpu.h reports it.
- A surface is configured from what it offers (2026-11-10, kama 0.9.909; AGENTS.gpu.md item 8). **Breaking:**
  `surface.configure(device:, width:, height:, format:)` became `configure(device:, config:, width:, height:)`, which
  returns `Result<Unit, ConfigureError>`, and `Device.adopt(raw:)` takes the device's `adapter:` too.
  - `surface.capabilities(adapter:)` answers a `SurfaceCapabilities`: the formats in the surface's order, the present
    modes, the alpha modes and the usages. On the web the package fills in the usages, which emdawnwebgpu leaves empty.
  - `caps.preferred()` makes a `SurfaceConfig` (format, view format, present mode, alpha mode, usage), which a program
    may change: the first format drawn through its sRGB form, Fifo, the first alpha mode, RenderAttachment.
  - `configure` checks everything against what the surface offers the device's adapter before WebGPU sees it, and
    refuses with `NoArea`, `TooLarge(most)` or `NotOffered(words)`, since wgpu-native aborts the process on each.
  - `PresentMode` and `AlphaMode` (WebGPU's `Auto` left out). A frame's `view()` is in the configured view format, and
    its `texture()` can be copied from; a copy of a surface shares its configuration; a device holds its adapter.
  - `TextureFormat` names every format webgpu.h has (101), generated by `tools/wgpugen` into `src/formats.gen.kama`, with
    `value()`, `TextureFormat::of(value:)`, `name()`, `isSrgb()`, `srgb()` and `linear()`.
  - `examples/clear` configures from `preferred()` and skips frames while the window has no area.
- WebGPU's two steps (2026-11-10, kama 0.9.909; AGENTS.gpu.md item 1). **Breaking:** `instance.requestDevice(power:)`
  and `requestDeviceFor(surface:, power:)` are gone. `instance.requestAdapter(options:)` is polled to an `Adapter`
  (`AdapterOptions.make(power:)` or `forSurface(surface:, power:)`), which answers its `info()`, `limits()` and
  `features()`, and `adapter.requestDevice(options:)` is polled to a device and its queue with the `Limits` and
  `FeatureSet` its `DeviceOptions` require.
- `tests/` runs as a `std::app` `App` (2026-11-08, kama 0.9.876), which replaced `run(tick:, state:)`.

- A window (2026-11-07, kama 0.9.874): `Surface.create(instance:, window:)` on an `@kama/window` window (Win32 so
  far), `configure`, the typed `acquire() -> Result<SurfaceTexture, SurfaceError>` (natively, Occluded sleeps 32 ms
  before answering), `present()` as a move, and `instance.requestDeviceFor(surface:, power:)`. `examples/clear`
  clears a window every frame, quits on Escape and reconfigures on resize; `tools/test.sh` runs it for 60 frames.
  Depends on `@kama/window` by path until it is published.
- The safe API, offscreen (2026-11-07, kama 0.9.874): Instance, Adapter, Device, Queue, Buffer, Texture, TextureView,
  CommandEncoder, RenderPass and CommandBuffer as resources that release in their destructors and copy as `AddRef`;
  `encoder.finish()`, `pass.end()` and `queue.submit(commands:)` consume; the device request and a buffer's map are
  polled (`DeviceRequest`, `BufferRead`) through a C seam (`csrc/gpuseam.c`) that takes the callbacks and publishes
  them with a release-store. Uncaptured errors and lost devices are counted process-wide. `tests/` clears a 64×64
  texture, copies it to a buffer and reads it back (native debug and release pass; wasm builds), and an xfail holds
  an encoder used after `finish()` to a compile error. `tools/test.sh` runs it all.
- The generator leaves out a struct holding a nested union (wgpu.h's `WGPUNativeDisplayHandle`) and any struct
  holding a left-out one, reported; it had misread the union's fields as the struct's, which kama's field asserts
  caught at the first C build.
- The WebGPU C API as kama, generated (2026-11-07, kama 0.9.874). `tools/wgpugen` reads wgpu-native's `webgpu.h` and
  `wgpu.h` (v29.0.1.1) and emdawnwebgpu's `webgpu.h` (Dawn v20260423.175430) and writes `src/native/webgpu.gen.kama`:
  429 names, a declaration only one leg has gated to that leg. It is the package's internal `native` module, so none
  of it is public API. `tools/check-bindings.sh` regenerates it and compares, and compiles one `_Static_assert` per
  enum and flag constant against each leg's real header (all pass, native and web). Ported from cosmic-forge's
  `render/tools/wgpugen`, adding `wgpu.h` and hashing headers with LF line endings.
- Seeded with `kama seed` on kama 0.9.831 (2026-11-03).
