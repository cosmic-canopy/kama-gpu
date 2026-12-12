# Gaps found in kama, from building @kama/gpu

What this package hits in kama. Each entry is reduced to the smallest program that shows it and **run** on the version
it names. Never edit `../kama` from here: this file is how kama hears about it, relayed by the owner.

**Current compiler:** kama 0.9.1126+gbe2d5e8c (`.kama-version`, 2026-12-12).

Ids are `KGPU-<n>` and are permanent. **Next id: KGPU-2**

## Open

### KGPU-1: a kama release carries no way to fetch wgpu-native

**Found** 2026-12-12, kama 0.9.1126, at the first publish. Natively `"webgpu": true` links wgpu-native's SDK, which kama
finds in `third_party/wgpu/<platform>/` beside itself, filled by `tools/fetch-webgpu.sh`, or at `$KAMA_WGPU_DIR`
(kama's `docs/targets.md`). The script is in kama's repository alone: the release has no `tools/`.

    tar -tzf kama-macos-universal-v0.9.1126.tar.gz | grep -c fetch-webgpu    # 0

So a program on `@kama/gpu` from the registry, built with a released kama, gets wgpu-native by hand: the README's
§ Using it names the release and its zip for each platform, and `$KAMA_WGPU_DIR`. The version is the package's to name
(v29.0.1.1), since its bindings are generated from that release's headers, and kama's script fetches the newest unless
told. **Asked of kama:** a released kama able to fetch wgpu-native at a version a package names (the script in the
release, or `kama` doing it), so a consumer runs one command, as emcc fetches its emdawnwebgpu port on demand.
