# @kama/gpu roadmap

**The order of work, and nothing else.** One row per item: what it is, and a link to its reasoning, in
[ROADMAP_DETAIL.md](ROADMAP_DETAIL.md), or, for a departure from kama's design, in [AGENTS.gpu.md](AGENTS.gpu.md). What
the package is lives in [SPEC.md](SPEC.md), which of webgpu.h it calls in [COVERAGE.md](COVERAGE.md), and its history
in the git log.

> **Keep this file short.** `tools/check-roadmap.sh` holds the split, as kama's and friendly-fire-department's guards
> do: a line ceiling, a ceiling per row, every detail section scheduled by a row, and every id valid.
>
> **`GPU-<n>` is a permanent id, not a position.** It is assigned once, from the counter below, which the same edit
> bumps; it is never reused or renumbered, and a shipped row's id retires with it.

**Next id: GPU-24**

**Several machines work this list,** as kama's and kyoten's (the owner, 2026-12-08: "claiming tasks before
pushing. We have been doing that on kama"). A row one of them is building starts with *Claimed: <machine>,
<date>*, pushed before the work starts; the others leave it alone, and the claim goes when the row ships or is
released.

**The goal before 1.0 is every call in webgpu.h** ([AGENTS.gpu.md](AGENTS.gpu.md#what-this-is)), grown by the spec's
sections in the order `@kama/graphics` pulls them.

## NOW: what `@kama/graphics`' first slice pulls

The render pipeline set and the fallback adapter are built ([SPEC.md](SPEC.md); the git log has how), and
`@kama/graphics`' GFX-1, the lit cube, is under way: `writeTexture` came forward from GPU-8 for its first texture
([AGENTS.gpu.md](AGENTS.gpu.md) item 14), DXC natively on Windows was filed and built for its tone-mapping goldens
(item 16), and the lost-device check that kept memory at every submit natively was fixed (item 18). Compute came
next, at kyoten's owner's word (2026-11-27), for `@kama/graphics`' engine surface, its GFX-21, which uploads an engine's
changed records through a compute scatter; its last part is still to build. Queries, timestamps, indirect draws and
render bundles are built, for its GFX-2, which culls a scene in compute ([AGENTS.gpu.md](AGENTS.gpu.md) items 21 to 23).
The next row below that it pulls moves up here when it does.

| id | item | why |
|---|---|---|
| GPU-23 | *Claimed: Windows box, 2027-01-01, every `@kama` package at once.* **kama's `const` rules**: the pin past kama's KR-532, its retired names respelled, kyoten's KYR-107 | [kyoten's row](https://github.com/cosmic-canopy/kyoten/blob/main/docs/ROADMAP.md) |
| GPU-5 | **Compute**: compute pipelines and passes, storage buffers and storage textures | [detail](ROADMAP_DETAIL.md#compute) |

## LATER: the rest of webgpu.h before 1.0

| id | item | why |
|---|---|---|
| GPU-18 | **A lost device's surface never ends the program**: natively a frame acquired on a lost device reaches wgpu-native's panic, a gap the lost-device fix of 2026-11-14 left; each surface call after a loss answers instead | [detail](ROADMAP_DETAIL.md#lost-surface) |
| GPU-20 | **What a dispatch or a draw takes natively that WebGPU refuses**: two writable bindings of one buffer overlapping, and workgroup memory past maxComputeWorkgroupStorageSize, both taken by wgpu-native and Firefox's wgpu, refused by Dawn (decision 10) | [detail](ROADMAP_DETAIL.md#dispatch-parity) |
| GPU-8 | **The rest of webgpu.h**, from COVERAGE.md's uncalled rows: the buffer and texture copies, mapped writes, labels and debug groups, external textures, WGSL language features | [detail](ROADMAP_DETAIL.md#the-rest) |
| GPU-9 | **A safe destroy** for buffers, textures, query sets and devices, its form decided when the row comes up | [detail](ROADMAP_DETAIL.md#destroy) |
| GPU-10 | **wgpu-native's own extensions** (`wgpu.h`), as `@kama/graphics`' design pass decided: native features offered as device features, and ray tracing and mesh shaders through wgpu-native PR #630, pinned until it merges | [detail](ROADMAP_DETAIL.md#extensions) |
| GPU-17 | **A texture format's capabilities natively**: the sample counts an adapter takes for a format beyond WebGPU's 1 and 4, which wgpu-native v29's C API cannot ask, for `@kama/graphics`' 8x MSAA (its GFX-19) | [detail](ROADMAP_DETAIL.md#format-capabilities) |
| GPU-11 | *Claimed: Linux box, 2027-01-01, its Linux half, on the branch `gpu-11-linux`, with `@kama/graphics`' holds there; Mac, 2027-01-01, its macOS half, on `gpu-11-mac`, off that branch.* **A surface on every platform**: X11, Wayland and Cocoa through `@kama/window`'s native handles, and Android's window | [detail](ROADMAP_DETAIL.md#platforms) |
| GPU-21 | **wgpu-native on wgpu 30 or later**, once released (its PR #630): the pin moved, and the read-only depth-stencil attachment the package begins writable on Direct3D 12 retired with it ([AGENTS.gpu.md](AGENTS.gpu.md) item 13) | [detail](ROADMAP_DETAIL.md#wgpu-30) |
| GPU-22 | **Timestamps natively on a Mac**, offered again once wgpu resolves them after the GPU has written them (its #11237) and the pin carries it ([AGENTS.gpu.md](AGENTS.gpu.md) item 24) | [detail](ROADMAP_DETAIL.md#metal-timestamps) |
