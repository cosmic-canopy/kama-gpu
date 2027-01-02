# @kama/gpu

The safe WebGPU binding for [kama](https://kama-lang.org). wgpu handles are RAII resources, `AddRef` is a copy, and the
surface acquire is typed and names `Occluded`. It grows toward the whole of `webgpu.h`. It is a binding, not a renderer.

**Status (0.1.4):** a device and its errors, buffers, textures, views and samplers, shader modules, layouts and bind
groups, render and compute pipelines made both ways, passes described in full with their commands, indirect draws and
dispatches, render bundles, queries and timestamps, copies and polled readbacks, and a surface on an `@kama/window` window
with a typed acquire: 133 of `webgpu.h`'s 207 functions
([COVERAGE.md](COVERAGE.md)). Natively it runs on wgpu-native v29.0.1.1 on Windows, Linux and macOS, with a surface on
Windows and on Linux's X11, and on macOS once `@kama/window` answers Cocoa's handle (GPU-11); on the web through
emscripten's emdawnwebgpu, in Chrome, Edge and Firefox. `examples/triangle` draws through all of it. It is tested
natively and in headless Edge, Firefox and Chrome for Testing. [SPEC.md](SPEC.md) is what it is,
[ROADMAP.md](ROADMAP.md) what comes next, and [COVERAGE.md](COVERAGE.md) how much of `webgpu.h` it calls.
The design is kama's (its `docs/ROADMAP_DETAIL.md` § 8, KR-25).

## Using it

It needs kama 0.9.1523 or later. A program names it, and `@kama/window` too when it opens a window itself, and sets
`"webgpu": true` in its own `kama.json` (kama reads that key from the root manifest only):

```json
"dependencies": {
  "@kama/gpu": { "version": "^0.1.4" },
  "@kama/window": { "version": "^0.1.1" }
},
"webgpu": true
```

Everything is `import { gpu::… }`. On the web that is all. Natively kama links wgpu-native, which it finds at
`$KAMA_WGPU_DIR`: the release of wgpu-native
[v29.0.1.1](https://github.com/gfx-rs/wgpu-native/releases/tag/v29.0.1.1) for the platform, unzipped, as
`wgpu-macos-aarch64-release.zip`, `wgpu-linux-x86_64-release.zip`, or on Windows `wgpu-windows-x86_64-gnu-release.zip`
(the `msvc` one for an `x86_64-windows-msvc` build). kama's repository fetches it with its `tools/fetch-webgpu.sh`,
which a kama release does not carry yet. A program ships wgpu-native's library beside it, with its licence.

On Windows a program also ships Microsoft's `dxcompiler.dll` beside it, so Direct3D 12 compiles its shaders with DXC
rather than FXC ([SPEC.md](SPEC.md) § Instances, adapters and devices): the one in `bin/x64/` of DirectXShaderCompiler
[v1.9.2609](https://github.com/microsoft/DirectXShaderCompiler/releases/tag/v1.9.2609)'s `dxc_2026_09_29.zip`, with
its licence. Without it, wgpu-native falls back to FXC.

Licensed under either of [MIT](LICENSE-MIT) or [Apache-2.0](LICENSE-APACHE), at your option.
