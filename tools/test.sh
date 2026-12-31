#!/usr/bin/env bash
# tools/test.sh — @kama/gpu's gate: the tests program built debug and release and run natively, a window cleared for
# 60 frames and a triangle drawn for 60 and read back from its window (both skipped when KAMA_WINDOW_NO_DISPLAY is set),
# the xfails refused, the tests and both examples built for the web, debug and release, and run in every headless browser
# present, a release build's JS held to Closure's renaming (tools/closure-names.mjs), the bindings checked against the
# headers, and what wgpu-native does that the seam is built on (tools/check-facts.sh).
#
#   tools/test.sh
#
# Run it from msys2 UCRT64 on Windows (bash -lic, so emcc and node are on PATH for the web leg), or any shell elsewhere.
# It needs what tools/check-bindings.sh needs: kama, and wgpu-native's SDK at $KAMA_WGPU_DIR (default
# third_party/wgpu/<platform>). The web leg is built when `emcc` is on PATH and run, headless, under
# `kama run --target WASM` in every browser tools/browsers.mjs finds (AGENTS.gpu.md item 11): Edge and Chrome as
# installed, the pinned Firefox and the pinned Chrome for Testing (KAMA_BROWSER names one). KAMA_BROWSER_LEGS=0 leaves
# the browser runs out, saying so, and =1 fails one it would skip, as CI's runners differ (kyoten's web-and-native.md
# § Decided, 2026-12-08, question 14). Each part is skipped, and says so, without what it needs. Every failure is a
# FAIL line.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) PLAT="${MSYSTEM:-$(uname -s)}-$(uname -m)"; EXE=.exe ;;
    *) PLAT="$(uname -s)-$(uname -m)"; EXE= ;;
esac
if [ -n "${KAMA:-}" ]; then :
elif command -v kama >/dev/null 2>&1; then KAMA=kama
elif [ -x "$ROOT/../kama/out/$PLAT/kama$EXE" ]; then KAMA="$ROOT/../kama/out/$PLAT/kama$EXE"
else echo "test: no kama (set KAMA)" >&2; exit 1
fi
export KAMA_WGPU_DIR="${KAMA_WGPU_DIR:-$ROOT/third_party/wgpu/$PLAT}"
[ -d "$KAMA_WGPU_DIR/lib" ] || { echo "test: no wgpu-native SDK at $KAMA_WGPU_DIR (see tools/check-bindings.sh)" >&2; exit 1; }
# the native leg links wgpu_native dynamically: the loader finds it on PATH (Windows) or the rpath kama sets
export PATH="$KAMA_WGPU_DIR/lib:$PATH"
# DXC natively on Windows (AGENTS.gpu.md item 16): wgpu-native compiles Direct3D 12's shaders with it when Windows' loader
# finds dxcompiler.dll, and with FXC otherwise. So the native legs put Microsoft's release, fetched by tools/fetch-dxc.sh,
# on the PATH, and one more leg runs the debug build without it (`--no-dxc`).
DXC_DIR=""
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*)
        DXC_DIR="${KAMA_DXC_DIR:-$ROOT/third_party/dxc/$PLAT}"
        [ -f "$DXC_DIR/dxcompiler.dll" ] || { echo "test: no dxcompiler.dll at $DXC_DIR (run tools/fetch-dxc.sh)" >&2; exit 1; }
        NO_DXC_PATH="$PATH"
        export PATH="$DXC_DIR:$PATH"
        ;;
esac

failed=0
step() { echo; echo "== $*"; }
# Every failure the gate meets is a FAIL line, which CI annotates as it is printed (.github/annotate.awk): kama's own
# errors, a build's log and a program's crash print none. `must` runs a command the gate holds to pass and names it
# when it does not; `logged` does that for a program whose output the gate reads after, printing it as it comes and
# keeping it in a log; `quiet` drops a command's output but not must's FAIL line; `buildFailed` shows a failed build's
# last lines, then names it. From kyoten's tools/test.sh.
must() {
    local what="$1"; shift
    "$@" && return 0
    echo "FAIL $what: exit $?"
    failed=1
}
logged() {
    local what="$1" log="$2" status=0; shift 2
    "$@" 2>&1 | tee "$log" || status="${PIPESTATUS[0]}"
    if [ "$status" != 0 ]; then echo "FAIL $what: exit $status"; failed=1; fi
}
quiet() { "$@" > /dev/null; }
buildFailed() {
    local what="$1" log="$2"
    tail -n 20 "$log"
    echo "FAIL $what did not build: its log is $log"
    failed=1
}
gateCase() {
    local name="$1" want="$2" got="$3"
    if [ "$got" = "$want" ]; then echo "ok   gate: $name"
    else echo "FAIL gate: $name: said '$got', where '$want'"; failed=1; fi
}
# `fetchCases <fetch-browsers.sh>`: the pinned Firefox never updates itself (KYR-13; kama-graphics bd42661). The script
# writes Firefox's enterprise policy DisableAppUpdate beside a pinned Firefox, fetched or already there, and refuses a
# Firefox there that is no longer the pinned version, read from its own application.ini, as this Windows machine's had
# updated itself (2026-12-09), naming the folder to remove. Held on crafted folders holding the pinned versions in each
# platform's layout (KAMA_BROWSERS_PLATFORM), so nothing is fetched; each browser's program is an empty file, which
# tools/browsers.mjs then names.
fetchCases() {
    local script="$1" root="$ROOT/tests/out/fetch-browsers" chrome firefox policy n=0
    chrome="$(sed -n 's/^CHROME=//p' "$script")"
    firefox="$(sed -n 's/^FIREFOX=//p' "$script")"
    policy='{ "policies": { "DisableAppUpdate": true } }'
    rm -rf "$root"
    # A crafted folder, its Firefox of the version given (the pin's unless one is named), each application.ini as Firefox
    # writes it, the Windows one with CRLF line endings, so its layout's case holds the version read without its CR.
    craft() {
        local d="$1" version="${2:-$firefox}" c="$1/chrome-$chrome" f="$1/firefox-$firefox"
        mkdir -p "$c/chrome-linux64" "$c/chrome-mac-arm64/Google Chrome for Testing.app/Contents/MacOS" "$c/chrome-win64" \
                 "$f/firefox" "$f/Firefox.app/Contents/Resources" "$f/Firefox.app/Contents/MacOS" "$f/core"
        : > "$c/chrome-linux64/chrome"; : > "$c/chrome-win64/chrome.exe"
        : > "$c/chrome-mac-arm64/Google Chrome for Testing.app/Contents/MacOS/Google Chrome for Testing"
        : > "$f/firefox/firefox"; : > "$f/Firefox.app/Contents/MacOS/firefox"; : > "$f/core/firefox.exe"
        printf '[App]\nVendor=Mozilla\nName=Firefox\nVersion=%s\n' "$version" > "$f/firefox/application.ini"
        printf '[App]\nVendor=Mozilla\nName=Firefox\nVersion=%s\n' "$version" > "$f/Firefox.app/Contents/Resources/application.ini"
        printf '[App]\r\nVendor=Mozilla\r\nName=Firefox\r\nVersion=%s\r\n' "$version" > "$f/core/application.ini"
    }
    # What a run on folder <d> as platform <p> says of itself, its exit status, then the policy beside the Firefox in the
    # layout <app>, or "no policy": the folder written as <dir>.
    fetched() {
        local d="$1" p="$2" app="$3" said status=0
        said="$(unset KAMA_BROWSER KAMA_BROWSER_LEGS; KAMA_BROWSERS_INSTALLED=0 KAMA_BROWSERS="$d" KAMA_BROWSERS_PLATFORM="$p" \
                "$script" 2>&1)" || status=$?
        grep '^fetch-browsers: ' <<< "$said" | tr -d '\r' | sed "s|$d|<dir>|g" || true
        echo "exit $status"
        cat "$d/firefox-$firefox/$app/distribution/policies.json" 2>/dev/null || echo "no policy"
    }
    local p app
    for p in Linux:firefox Darwin:Firefox.app/Contents/Resources MINGW64_NT-10.0:core; do
        app="${p#*:}"
        n=$((n + 1)); craft "$root/$n"
        gateCase "fetch-browsers writes Firefox's policy against updating itself beside a pinned Firefox, ${p%%:*}'s layout" \
            "fetch-browsers: Firefox $firefox never updates itself (<dir>/firefox-$firefox/$app/distribution/policies.json)"$'\n'"exit 0"$'\n'"$policy" \
            "$(fetched "$root/$n" "${p%%:*}" "$app")"
    done
    gateCase "fetch-browsers writes nothing beside a Firefox whose policy is there" "exit 0"$'\n'"$policy" \
        "$(fetched "$root/1" Linux firefox)"
    printf '{ "policies": {} }\n' > "$root/1/firefox-$firefox/firefox/distribution/policies.json"
    gateCase "fetch-browsers writes the policy again over one that says otherwise" \
        "fetch-browsers: Firefox $firefox never updates itself (<dir>/firefox-$firefox/firefox/distribution/policies.json)"$'\n'"exit 0"$'\n'"$policy" \
        "$(fetched "$root/1" Linux firefox)"
    n=$((n + 1)); craft "$root/$n" 161.0.1
    gateCase "fetch-browsers refuses a Firefox that updated itself, naming its version and the folder to remove, writing no policy" \
        "fetch-browsers: the Firefox in <dir>/firefox-$firefox is 161.0.1, not the pinned $firefox: it updated itself: remove <dir>/firefox-$firefox and run this again"$'\n'"exit 1"$'\n'"no policy" \
        "$(fetched "$root/$n" Linux firefox)"
    n=$((n + 1)); craft "$root/$n"; rm "$root/$n/firefox-$firefox/firefox/application.ini"
    gateCase "fetch-browsers refuses a Firefox with no application.ini, naming the folder to remove" \
        "fetch-browsers: Firefox $firefox has no <dir>/firefox-$firefox/firefox/application.ini to say its version: remove <dir>/firefox-$firefox and run this again"$'\n'"exit 1"$'\n'"no policy" \
        "$(fetched "$root/$n" Linux firefox)"
    n=$((n + 1)); craft "$root/$n"; : > "$root/$n/firefox-$firefox/firefox/distribution"
    gateCase "fetch-browsers refuses a Firefox whose policy it cannot write, naming the folder to remove" \
        "fetch-browsers: could not write <dir>/firefox-$firefox/firefox/distribution/policies.json, which keeps Firefox $firefox from updating itself: remove <dir>/firefox-$firefox and run this again"$'\n'"exit 1"$'\n'"no policy" \
        "$(fetched "$root/$n" Linux firefox)"
}
# Whether a log holds a line, as written or ending in a carriage return (Windows' programs print one), read from the file
# itself: through a pipe, `grep -q` stops at its first match and the writer is cut off, which pipefail reads as a failure
# where the log outgrows the pipe (macOS's runner; kyoten's KYR-13).
hasLine() { grep -qxF -e "$2" -e "$2"$'\r' "$1"; }
wasm=0
if command -v emcc >/dev/null 2>&1 && command -v node >/dev/null 2>&1; then wasm=1; fi
# Natively, @kama/window gives only Win32's window a native handle so far (its WIN-12), so elsewhere an example's surface
# is refused, in its own words, until GPU-11: held there, so GPU-11 turns the hold red and the example runs.
onWin32=0
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) onWin32=1 ;; esac
onDarwin=0
[ "$(uname -s)" != Darwin ] || onDarwin=1
surfaceRefused() {
    local log="$1" example="$2"
    if hasLine "$log" "$example: no surface for this window on this system"; then
        echo "ok   off Win32, examples/$example's surface is refused, in its words, until GPU-11"
    else
        echo "FAIL off Win32, examples/$example's surface was not refused as it is until GPU-11: its log is $log"
        failed=1
    fi
}
# What a browser's leg differs in, one flag a line, the tests' arguments after `--`, by what the browser is
# (tools/browsers.mjs kind). Firefox differs from Dawn in six ways its run passes: it has no immediates, so
# maxImmediateSize is held to 0 (--no-immediates); its WGSL compiler is naga, which gives no warnings
# (--no-shader-warnings); a buffer of 2^53 - 256 bytes is an OutOfMemory error there (--huge-buffer-out-of-memory); its
# render pass errors never name the pass (--unnamed-pass-errors); it takes a depth slice of 2^32 - 2 on a 2D view
# (--unchecked-depth-slice); and it drops a render bundle's read-only flags and takes any sample count of one
# (--unchecked-bundles). Its fallback adapter is WARP, Direct3D 12's, on Windows and Mesa's lavapipe, Vulkan's,
# on Linux (kyoten's rendering.md § Decided, 2026-12-13, the Linux box), so on macOS alone it offers none
# (--no-fallback-adapter), as natively there. On macOS it reads a pass's timestamps before they are written too, wgpu's
# #11237 (--raced-times). The pinned Chrome for Testing runs every case; Edge and an installed
# Chrome run on their own GPU and offer no fallback adapter.
legDifferences() {
    case "$1" in
        firefox)
            printf '%s\n' --no-immediates --no-shader-warnings --huge-buffer-out-of-memory --unnamed-pass-errors \
                --unchecked-depth-slice --unchecked-bundles
            if [ "$onDarwin" = 1 ]; then printf '%s\n' --no-fallback-adapter --raced-times; fi ;;
        chrome-for-testing) ;;
        *) echo --no-fallback-adapter ;;
    esac
}
# The line a native Windows program prints once when Direct3D 12 compiles its shaders with FXC (AGENTS.gpu.md item 16):
# never on a leg with DXC, and once on the leg without it.
FXC_LINE='^@kama/gpu: Direct3D 12 compiles this program.s shaders with FXC'
fxcLine() {
    local log="$1" leg="$2" want="$3" got
    got="$(grep -c "$FXC_LINE" "$log" || true)"
    if [ "$got" = "$want" ]; then
        echo "ok   the FXC line printed $want time(s) ($leg)"
    else
        echo "FAIL the FXC line ($leg): printed $got time(s), where $want"
        failed=1
    fi
}
# printErrors (AGENTS.gpu.md item 12, decision 3, item 2): a tests run's output holds the two validation errors the
# printing device's channel takes, each printed once under its own header (Dawn's words name a label twice): one left to
# the channel, and one caught by a scope dropped without its pop. The error a popped scope caught is never printed. Every
# other device the tests open reads its own channel and prints nothing, so the run prints exactly these two.
printed() {
    local log="$1" leg="$2" headers validation left orphaned scoped
    headers="$(grep '^@kama/gpu: ' "$log" | grep -vc "$FXC_LINE" || true)"
    validation="$(grep -c '^@kama/gpu: a validation error: ' "$log" || true)"
    left="$(grep -c 'printed by default' "$log" || true)"
    orphaned="$(grep -c 'printed from an abandoned scope' "$log" || true)"
    scoped="$(grep -c 'never printed' "$log" || true)"
    if [ "$headers" = 2 ] && [ "$validation" = 2 ] && [ "$left" -ge 1 ] && [ "$orphaned" -ge 1 ] && [ "$scoped" = 0 ]; then
        echo "ok   printErrors printed the channel's two errors once each, and the popped scope's never ($leg)"
    else
        echo "FAIL printErrors ($leg): ${headers} printed (${validation} as validation errors), the channel's named ${left} and ${orphaned} times, the popped scope's ${scoped}"
        failed=1
    fi
}
# examples/triangle's own check (AGENTS.gpu.md item 12, decision 15): its last frame read back from its window, the
# centre the triangle's colour and a corner the clear colour. A run that skipped the read back, or never reached it,
# fails here, whatever its exit status.
readBack() {
    local log="$1" leg="$2"
    if grep -q '^triangle: the window reads back as drawn: ' "$log"; then
        echo "ok   the triangle reads back from its window as drawn ($leg)"
    else
        echo "FAIL the triangle never read back from its window as drawn ($leg)"
        failed=1
    fi
}
# GPU-19's cases (tests/src/kept.kama, AGENTS.gpu.md item 18), the gate's long run of a write every frame, run natively
# only: a native run that skipped them, or never reached them, fails here, whatever its exit status.
heldFlat() {
    local log="$1" leg="$2"
    if grep -q '^ok   a buffer written every frame for 10,000 frames' "$log" \
            && grep -q '^ok   and the process grows less than 64 MB over those frames' "$log"; then
        echo "ok   a write every frame for 10,000 frames piled up nothing ($leg)"
    else
        echo "FAIL a write every frame for 10,000 frames was never held to piling up nothing ($leg)"
        failed=1
    fi
}
# A run, bounded, `boundedFor <seconds> <command>...`: `kama run` ends one whose browser never asks for the page (kyoten's
# KY-53, kama 0.9.938), and has no limit on a program that never ends. `timeout` where there is one. macOS has none, so
# there perl, which macOS has, does as it does: the run in a process group of its own, all of it stopped at the bound,
# whatever of it is still there 10 s later killed, since a browser left holding the log's pipe holds the gate as well, and
# status 124. As @kama/graphics' tools/legs.sh.
boundedFor() {
    local secs="$1"; shift
    if command -v timeout >/dev/null 2>&1; then timeout "$secs" "$@"
    else perl -e '
        my $secs = shift; my $late = 0;
        my $pid = fork; defined $pid or die "bounded: no fork: $!\n";
        if (!$pid) { setpgrp(0, 0); exec { $ARGV[0] } @ARGV or do { print STDERR "bounded: $ARGV[0]: $!\n"; exit 127 } }
        setpgrp($pid, $pid);
        $SIG{ALRM} = sub { if ($late++) { kill "KILL", -$pid } else { kill "TERM", -$pid; alarm 10 } };
        $SIG{$_} = sub { kill "TERM", -$pid; exit 130 } for qw(INT TERM HUP);
        alarm $secs;
        1 while waitpid($pid, 0) != $pid;
        my $status = $?;
        if ($late) { for (1 .. 20) { last unless kill 0, -$pid; select undef, undef, undef, 0.5 } kill "KILL", -$pid; exit 124 }
        exit($status & 127 ? 128 + ($status & 127) : $status >> 8);
    ' "$secs" "$@"
    fi
}
# A browser run, given 300 s.
bounded() { boundedFor 300 "$@"; }

# Every leg runs a debug build and a release build, natively and on the web (kyoten's rendering.md § Decided,
# 2026-11-17): a wasm release runs Closure over the page's JS since kama 0.9.966 (KR-289), which renames every name it
# cannot prove the browser's, and a game ships that build.
#
# A tests run's first line is what its program was built as (`build: debug` or `build: release`), so a leg that lost its
# `--release` fails here rather than passing as the leg it names.
builtAs() {
    local log="$1" mode="$2" leg="$3"
    if hasLine "$log" "build: $mode"; then
        echo "ok   $leg ran a $mode build"
    else
        echo "FAIL $leg: its program never said \"build: $mode\", so the leg ran another build"
        failed=1
    fi
}
# A release build's JS that still names emscripten's `UTF8ToString` was never run through Closure: a root manifest's
# `"release": { "closure": false }` would do that, and the leg would test nothing of what a game ships.
closured() {
    local js="$1" leg="$2"
    if grep -q 'UTF8ToString' "$js"; then
        echo "FAIL $leg: $js still names UTF8ToString, so Closure never ran over it"
        failed=1
    else
        echo "ok   $leg: Closure ran over $js"
    fi
}

step "the gate's own verdicts, crafted"
mkdir -p tests/out
gateCase "a command that passes says nothing" "failed=0" "$(failed=0; must "a pass" true; echo "failed=$failed")"
gateCase "a command that fails is named with its exit status, and the gate goes on" \
    "FAIL a refusal: exit 3"$'\n'"failed=1" "$(failed=0; must "a refusal" sh -c 'exit 3'; echo "failed=$failed")"
gateCase "a quiet command's output is dropped, and its failure still named" \
    "FAIL a quiet refusal: exit 4"$'\n'"failed=1" \
    "$(failed=0; must "a quiet refusal" quiet sh -c 'echo said; exit 4'; echo "failed=$failed")"
gateCase "a logged program is printed as it runs and kept in its log" "said"$'\n'"said"$'\n'"failed=0" \
    "$(failed=0; logged "a pass" tests/out/crafted-run.log echo said; cat tests/out/crafted-run.log; echo "failed=$failed")"
gateCase "a logged program that fails is named with its own exit status, after its output" \
    "said"$'\n'"FAIL a crash: exit 134"$'\n'"said"$'\n'"failed=1" \
    "$(failed=0; logged "a crash" tests/out/crafted-run.log sh -c 'echo said; exit 134'
       cat tests/out/crafted-run.log; echo "failed=$failed")"
printf 'line %s\n' 1 2 3 > tests/out/crafted-build.log
gateCase "a failed build shows its log's end, then is named, and the gate goes on" \
    $'line 1\nline 2\nline 3\n'"FAIL the crafted program did not build: its log is tests/out/crafted-build.log"$'\n'"failed=1" \
    "$(failed=0; buildFailed "the crafted program" tests/out/crafted-build.log; echo "failed=$failed")"
printf 'clear: no surface for this window on this system\r\n' > tests/out/crafted-surface.log
gateCase "off Win32, an example whose surface is refused in its words is held" \
    "ok   off Win32, examples/clear's surface is refused, in its words, until GPU-11"$'\n'"failed=0" \
    "$(failed=0; surfaceRefused tests/out/crafted-surface.log clear; echo "failed=$failed")"
printf 'clear: 60 frames presented\n' > tests/out/crafted-surface.log
gateCase "off Win32, an example that made a surface fails the hold, GPU-11's to change" \
    "FAIL off Win32, examples/clear's surface was not refused as it is until GPU-11: its log is tests/out/crafted-surface.log"$'\n'"failed=1" \
    "$(failed=0; surfaceRefused tests/out/crafted-surface.log clear; echo "failed=$failed")"
# A log far past any pipe's size, its build line first, as a run's is: read through a pipe, `grep -q` cut the writer
# off and pipefail failed the line found (macOS's runner).
{ echo "build: debug"; head -c 2000000 /dev/zero | tr '\0' x | fold -w 100; } > tests/out/crafted-long.log
gateCase "a long log's first line is found in it" "ok   crafted ran a debug build"$'\n'"failed=0" \
    "$(failed=0; builtAs tests/out/crafted-long.log debug crafted; echo "failed=$failed")"
printf 'build: release\r\n' > tests/out/crafted-cr.log
gateCase "a line a Windows program ends in a carriage return is found" "ok   crafted ran a release build"$'\n'"failed=0" \
    "$(failed=0; builtAs tests/out/crafted-cr.log release crafted; echo "failed=$failed")"
printf 'build: debugger\n' > tests/out/crafted-more.log
gateCase "a line holding the one wanted and more is not it" \
    "FAIL crafted: its program never said \"build: debug\", so the leg ran another build"$'\n'"failed=1" \
    "$(failed=0; builtAs tests/out/crafted-more.log debug crafted; echo "failed=$failed")"
gateCase "a line the log does not hold is not found" \
    "FAIL crafted: its program never said \"build: debug\", so the leg ran another build"$'\n'"failed=1" \
    "$(failed=0; builtAs tests/out/crafted-cr.log debug crafted; echo "failed=$failed")"
# The bound where there is no `timeout`, as on macOS (boundedFor): `command` is a crafted function here that finds none,
# so a run is stopped by the other way, its children with it, and one that ends by itself keeps its status. On Windows
# msys2 always has `timeout`, and the perl a runner finds there makes no process group, so there the gate holds that
# alone.
case "$(uname -s)" in
MINGW*|MSYS*|CYGWIN*)
    gateCase "on Windows, timeout is on PATH, so no run is bounded the other way" "found" \
        "$(command -v timeout >/dev/null 2>&1 && echo found || echo missing)" ;;
*)
    noTimeout() { (command() { [ "$2" = timeout ] && return 1; builtin command "$@"; }; boundedFor "$@"); }
    gateCase "with no timeout on PATH, a run past its bound is stopped, what it started with it, and says 124" "status 124, in time, nothing left" \
        "$(began="$(date +%s)"; code=0; noTimeout 1 bash -c 'sleep 20 & echo $! > tests/out/bounded-child.pid; wait' || code=$?
           in="in time"; [ $(( $(date +%s) - began )) -lt 15 ] || in="late"
           left="nothing left"; ! kill -0 "$(cat tests/out/bounded-child.pid)" 2>/dev/null || left="its child left running"
           echo "status $code, $in, $left")"
    gateCase "with no timeout on PATH, what a run started that does not stop when asked is killed, so it holds no pipe" "ended in time" \
        "$(began="$(date +%s)"; noTimeout 1 bash -c '(trap "" TERM; sleep 40; sleep 40) & wait' | cat > /dev/null
           [ $(( $(date +%s) - began )) -lt 25 ] && echo "ended in time" || echo "late")"
    gateCase "with no timeout on PATH, a run that ends within its bound keeps its output and its status" "said it, status 7" \
        "$(code=0; said="$(noTimeout 20 bash -c 'echo said it; exit 7')" || code=$?; echo "$said, status $code")"
    # TERM, not ABRT: a bash that aborts is a crash of one of the system's programs, which Ubuntu tells its user of.
    gateCase "with no timeout on PATH, a run a signal ends says so as a shell does" "status 143" \
        "$(code=0; noTimeout 20 bash -c 'kill -TERM $$' 2>/dev/null || code=$?; echo "status $code")"
    ;;
esac
# What each browser's leg differs in (legDifferences, above): Firefox's fallback adapter is WARP, Direct3D 12's, on
# Windows and Mesa's lavapipe on Linux (measured on kyoten's Linux box: with NVIDIA's Vulkan driver alone it offers no
# fallback adapter, and with lavapipe's alone it offers lavapipe), and on macOS it offers none, as Metal offers none
# natively (measured on macOS's runner: requestAdapter answers null).
firefoxSays="--no-immediates --no-shader-warnings --huge-buffer-out-of-memory --unnamed-pass-errors --unchecked-depth-slice --unchecked-bundles"
gateCase "on Windows, Firefox's leg runs the fallback cases, on WARP" "$firefoxSays" \
    "$(onWin32=1; onDarwin=0; legDifferences firefox | tr '\n' ' ' | sed 's/ $//')"
gateCase "on Linux, Firefox's leg runs the fallback cases, on lavapipe" "$firefoxSays" \
    "$(onWin32=0; onDarwin=0; legDifferences firefox | tr '\n' ' ' | sed 's/ $//')"
gateCase "on macOS, Firefox's leg offers no fallback adapter, and races a pass's timestamps" "$firefoxSays --no-fallback-adapter --raced-times" \
    "$(onWin32=0; onDarwin=1; legDifferences firefox | tr '\n' ' ' | sed 's/ $//')"
gateCase "the pinned Chrome for Testing's leg runs every case" "" "$(onWin32=0; onDarwin=0; legDifferences chrome-for-testing)"
gateCase "Edge's leg, on its own GPU, offers no fallback adapter" "--no-fallback-adapter" "$(onWin32=1; onDarwin=0; legDifferences edge)"

step "the roadmap"
must "tools/check-roadmap.sh" tools/check-roadmap.sh

step "the dependencies"
# A fresh clone has neither its output folder nor any manifest's dependencies installed, and the bindings check asks
# kama where the package's functions are called, which needs the package's own.
mkdir -p tests/out
for manifest in kama.json examples/clear/kama.json examples/triangle/kama.json tests/kama.json; do
    must "kama pkg install $manifest" quiet "$KAMA" pkg install "$manifest"
done

step "the bindings"
must "tools/check-bindings.sh" tools/check-bindings.sh

step "wgpu-native's facts (tests/facts)"
must "tools/check-facts.sh" tools/check-facts.sh

step "kama check"
must "kama check kama.json" "$KAMA" check kama.json
must "kama check tests/kama.json" "$KAMA" check tests/kama.json

# A native leg with no fallback adapter (GPU-15): Metal has none, so on macOS the tests hold the request to NoAdapter.
nativeFlags=()
[ "$(uname -s)" = Darwin ] && nativeFlags=(--no-fallback-adapter)

for mode in debug release; do
    step "native, $mode"
    flag=""
    [ "$mode" = release ] && flag="--release"
    out="tests/out/native-$mode/gputests$EXE"
    if "$KAMA" build tests/kama.json $flag -o "$out" > "tests/out/build-$mode.log" 2>&1; then
        logged "native, $mode" "tests/out/run-$mode.log" "$out" ${nativeFlags[@]+"${nativeFlags[@]}"}
        printed "tests/out/run-$mode.log" "native, $mode"
        builtAs "tests/out/run-$mode.log" "$mode" "native, $mode"
        heldFlat "tests/out/run-$mode.log" "native, $mode"
        if [ -n "$DXC_DIR" ]; then fxcLine "tests/out/run-$mode.log" "native, $mode" 0; fi
    else
        buildFailed "the tests program, native, $mode," "tests/out/build-$mode.log"
    fi
done

if [ -n "$DXC_DIR" ]; then
    step "native, debug, without DXC (--no-dxc)"
    out="tests/out/native-debug/gputests$EXE"
    if [ -x "$out" ]; then
        logged "native, without DXC" tests/out/run-fxc.log env PATH="$NO_DXC_PATH" "$out" --no-dxc ${nativeFlags[@]+"${nativeFlags[@]}"}
        printed tests/out/run-fxc.log "native, without DXC"
        builtAs tests/out/run-fxc.log debug "native, without DXC"
        heldFlat tests/out/run-fxc.log "native, without DXC"
        fxcLine tests/out/run-fxc.log "native, without DXC" 1
    else
        echo "FAIL native, without DXC: the debug build is missing"
        failed=1
    fi
fi

step "a window cleared for 60 frames (examples/clear)"
if [ -n "${KAMA_WINDOW_NO_DISPLAY:-}" ]; then
    echo "skip KAMA_WINDOW_NO_DISPLAY is set"
else
    must "kama pkg install examples/clear/kama.json" quiet "$KAMA" pkg install examples/clear/kama.json
    if ! "$KAMA" build examples/clear/kama.json -o "tests/out/clear$EXE" > tests/out/build-clear.log 2>&1; then
        buildFailed "examples/clear" tests/out/build-clear.log
    elif [ "$onWin32" = 1 ]; then
        logged "examples/clear, 60 frames" tests/out/run-clear.log "tests/out/clear$EXE" --frames 60
    else
        "tests/out/clear$EXE" --frames 60 > tests/out/run-clear.log 2>&1 || true
        cat tests/out/run-clear.log
        surfaceRefused tests/out/run-clear.log clear
    fi
fi

step "a triangle drawn for 60 frames and read back from its window (examples/triangle)"
# GPU-4's done: every handle a resource its drop releases, so the example releases nothing by hand, and it reaches
# webgpu.h only through the package.
if ! ls examples/triangle/src/*.kama > /dev/null 2>&1; then
    echo "FAIL examples/triangle has no source"; failed=1
elif grep -nE '\.raw\(|adopt\(|wgpu[A-Z]|extern fn' examples/triangle/src/*.kama; then
    echo "FAIL examples/triangle releases or binds by hand (above)"; failed=1
else
    echo "ok   examples/triangle releases nothing by hand"
fi
must "kama pkg install examples/triangle/kama.json" quiet "$KAMA" pkg install examples/triangle/kama.json
if [ -n "${KAMA_WINDOW_NO_DISPLAY:-}" ]; then
    echo "skip KAMA_WINDOW_NO_DISPLAY is set"
elif ! "$KAMA" build examples/triangle/kama.json -o "tests/out/triangle$EXE" > tests/out/build-triangle.log 2>&1; then
    buildFailed "examples/triangle" tests/out/build-triangle.log
elif [ "$onWin32" = 1 ]; then
    logged "examples/triangle, 60 frames" tests/out/run-triangle.log "tests/out/triangle$EXE" --frames 60
    readBack tests/out/run-triangle.log "native"
else
    "tests/out/triangle$EXE" --frames 60 > tests/out/run-triangle.log 2>&1 || true
    cat tests/out/run-triangle.log
    surfaceRefused tests/out/run-triangle.log triangle
fi

step "xfail: a moved-from encoder"
xf=tests/xfail/encoder_after_finish
must "kama pkg install $xf/kama.json" quiet "$KAMA" pkg install "$xf/kama.json"
if "$KAMA" check "$xf/kama.json" > "tests/out/xfail.log" 2>&1; then
    echo "FAIL the second finish() compiled"; failed=1
elif grep -q "moved" "tests/out/xfail.log"; then
    echo "ok   the second finish() is refused: $(grep -m1 "moved" tests/out/xfail.log | sed 's/^.*error: //')"
else
    cat tests/out/xfail.log; echo "FAIL refused, but not as a use after move"; failed=1
fi

step "xfail: a pass holds its encoder"
# AGENTS.gpu.md item 19, decision 3: each use of an encoder a pass holds is refused as a use after a move, on its own
# line, and a copy of a pass or an encoder as a type with no `copy`
xf=tests/xfail/pass_holds_encoder
must "kama pkg install $xf/kama.json" quiet "$KAMA" pkg install "$xf/kama.json"
if "$KAMA" check "$xf/kama.json" > "tests/out/xfail-pass.log" 2>&1; then
    echo "FAIL a misuse of a pass and its encoder compiled"; failed=1
else
    moved=$(grep "after it was moved" tests/out/xfail-pass.log | grep -o "main.kama:[0-9]*" | sort -u | wc -l | tr -d ' ' || true)
    copies=$( (grep -c "has no \`copy\` method" tests/out/xfail-pass.log || true) | tr -d ' ')
    if [ "$moved" = 6 ] && [ "$copies" = 3 ]; then
        echo "ok   a pass holds its encoder: $moved uses of it while a pass is open refused as moved, and $copies copies refused"
    else
        cat tests/out/xfail-pass.log; echo "FAIL want 6 uses after a move and 3 copies refused, got $moved and $copies"; failed=1
    fi
fi

step "xfail: one flag set where another is wanted, and an empty set"
xf=tests/xfail/usage_mixed
must "kama pkg install $xf/kama.json" quiet "$KAMA" pkg install "$xf/kama.json"
if "$KAMA" check "$xf/kama.json" > "tests/out/xfail-usage.log" 2>&1; then
    echo "FAIL the mixed flag sets compiled"; failed=1
elif [ "$(grep -c "these are unrelated types" tests/out/xfail-usage.log)" = 3 ] \
        && grep -q "fromBits.*not visible\|fromBits.*private" tests/out/xfail-usage.log; then
    echo "ok   each flag set is its own type: 3 mixes refused as unrelated types, and no empty set can be made"
else
    cat tests/out/xfail-usage.log; echo "FAIL refused, but not as 3 unrelated-type mixes and a private fromBits"; failed=1
fi

# The browsers the leg names (tools/browsers.mjs): KAMA_BROWSERS_INSTALLED=0 leaves Edge and Chrome as installed out,
# since they run as a player's, on a real GPU, which a hosted runner has none of (kyoten's web-and-native.md § Decided,
# 2026-12-08); the pinned browsers stay. Held with nothing pinned: it names none.
step "the browsers the leg names (tools/browsers.mjs)"
if command -v node >/dev/null 2>&1; then
    mkdir -p tests/out/browsers-none
    said="$(unset KAMA_BROWSER KAMA_BROWSER_LEGS
            KAMA_BROWSERS_INSTALLED=0 KAMA_BROWSERS=tests/out/browsers-none node tools/browsers.mjs run 2>/dev/null; echo "exit $?")"
    if [ "$said" = "exit 3" ]; then
        echo "ok   browsers: KAMA_BROWSERS_INSTALLED=0 names no browser as installed, so with none pinned it names none"
    else
        echo "FAIL browsers: KAMA_BROWSERS_INSTALLED=0 with none pinned said '$said', where 'exit 3'"
        failed=1
    fi
    if [ "${KAMA_BROWSERS_INSTALLED:-}" = 0 ]; then
        echo "skip Edge and Chrome as installed: KAMA_BROWSERS_INSTALLED=0, a runner with no GPU (kyoten's web-and-native.md § Decided, 2026-12-08)"
    fi
    # tools/fetch-browsers.sh fills the folder tools/browsers.mjs reads, $KAMA_BROWSERS unset: under msys2 its $HOME
    # is msys2's own, not the Windows profile node reads, and a fetch there was never found. $HOME is a crafted folder
    # here, so the case holds whatever home the shell was started with; elsewhere node reads $HOME too.
    samePath() { if command -v cygpath >/dev/null 2>&1; then cygpath -m "$1"; else printf '%s\n' "$1"; fi; }
    pinned="$(unset KAMA_BROWSERS; HOME="$ROOT/tests/out/home" node tools/browsers.mjs dir 2>/dev/null | tr -d '\r' || true)"
    gateCase "tools/browsers.mjs names the folder it reads the pinned browsers from" "a folder" "${pinned:+a folder}"
    gateCase "tools/fetch-browsers.sh fills the folder tools/browsers.mjs reads" "$(samePath "$pinned")" \
        "$(samePath "$(unset KAMA_BROWSERS; HOME="$ROOT/tests/out/home" tools/fetch-browsers.sh --dir 2>&1)")"
    if command -v cygpath >/dev/null 2>&1; then
        gateCase "under msys2, tools/fetch-browsers.sh writes that folder as msys2's tools take it" "/" \
            "$(unset KAMA_BROWSERS; tools/fetch-browsers.sh --dir 2>&1 | cut -c1)"
    fi
    fetchCases tools/fetch-browsers.sh
    # What each browser is started with (tools/browsers.mjs' kamaRunFlags, on each platform node names). On Linux,
    # Firefox ships its WebGPU off, so it is turned on by pref; and Chrome for Testing's compositor runs on Vulkan,
    # without which its canvas gets no WebGPU (kyoten's rendering.md § Decided, 2026-12-13, the Linux box).
    ffPath=tests/out/browsers-fake/firefox-160.0/core/firefox.exe
    cftPath=tests/out/browsers-fake/chrome-157.0.8103.50/chrome-win64/chrome.exe
    flagsOn() {
        node --input-type=module -e "import { kamaRunFlags } from './tools/browsers.mjs';
            console.log(kamaRunFlags(process.argv[1], process.argv[2]).join(' '));" "$2" "$1" | tr -d '\r'
    }
    cftFlags="--scale 1.5 --chromium-arg --enable-unsafe-webgpu --chromium-arg --enable-unsafe-swiftshader --chromium-arg --disable-features=NetworkServiceSandbox"
    gateCase "on Linux, Firefox turns its WebGPU on" "--firefox-pref dom.webgpu.enabled=true" "$(flagsOn linux "$ffPath")"
    gateCase "on Windows, Firefox takes no flag" "" "$(flagsOn win32 "$ffPath")"
    gateCase "on macOS, Firefox takes no flag" "" "$(flagsOn darwin "$ffPath")"
    gateCase "on Linux, the pinned Chrome for Testing composites on Vulkan, so its canvas gets WebGPU" \
        "$cftFlags --chromium-arg --enable-features=Vulkan --chromium-arg --use-angle=vulkan" "$(flagsOn linux "$cftPath")"
    gateCase "on Windows, the pinned Chrome for Testing takes no Vulkan flag" "$cftFlags" "$(flagsOn win32 "$cftPath")"
    gateCase "on macOS, the pinned Chrome for Testing takes no Vulkan flag" "$cftFlags" "$(flagsOn darwin "$cftPath")"
    gateCase "Edge takes no flag, as a player's runs" "" \
        "$(flagsOn win32 "C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe")"
else
    echo "skip no node on PATH"
fi

# The browser legs, and what the gate says when they do not run (browserLegs, below): KAMA_BROWSER_LEGS=0 leaves them
# out, saying so, as CI's Linux and Windows runners run; =1 fails a leg that would be skipped, as CI's macOS runner runs,
# which holds them (kyoten's web-and-native.md § Decided, 2026-12-08, question 14); unset, each machine runs the
# browsers it has. From kyoten's tools/test.sh. Held on a crafted folder with one pinned Firefox in it, and on an empty
# one.
step "the browser legs switch (KAMA_BROWSER_LEGS, browserLegs), crafted"
LEGS_LEFT_OUT="KAMA_BROWSER_LEGS=0, left out on this runner (kyoten's web-and-native.md § Decided, 2026-12-08)"
# $browsers is what tools/browsers.mjs names, else empty, the gate saying why.
browserLegs() {
    local said status=0
    browsers=""
    if ! command -v node >/dev/null 2>&1; then
        if [ "${KAMA_BROWSER_LEGS:-}" = 1 ]; then echo "FAIL the browser legs: KAMA_BROWSER_LEGS=1, and there is no node on PATH"; failed=1
        else echo "skip the browser legs: no node on PATH"; fi
        return 0
    fi
    said="$(node tools/browsers.mjs run 2> tests/out/browsers-run.err)" || status=$?
    case "$status" in
        0)  if [ "$wasm" = 1 ]; then browsers="$(tr -d '\r' <<< "$said")"
            elif [ "${KAMA_BROWSER_LEGS:-}" = 1 ]; then
                echo "FAIL the browser legs: KAMA_BROWSER_LEGS=1, and there is no emcc on PATH to build their pages"; failed=1
            else echo "skip the browser legs: no emcc or node on PATH (run from an interactive UCRT64 shell, bash -lic)"; fi ;;
        3)  echo "skip the browser legs: tools/browsers.mjs finds no browser (pin one under ~/browsers, or set KAMA_BROWSER)" ;;
        4)  echo "skip the tests and both examples in a browser: $LEGS_LEFT_OUT" ;;
        5)  echo "FAIL the browser legs: KAMA_BROWSER_LEGS=1, and tools/browsers.mjs finds no browser"; failed=1 ;;
        *)  echo "FAIL tools/browsers.mjs run: exit $status: $(head -n 1 tests/out/browsers-run.err | tr -d '\r')"; failed=1 ;;
    esac
}
if command -v node >/dev/null 2>&1; then
    ff=tests/out/browsers-fake/firefox-160.0
    mkdir -p "$ff/core" "$ff/firefox" "$ff/Firefox.app/Contents/MacOS" tests/out/browsers-none
    : > "$ff/core/firefox.exe"; : > "$ff/firefox/firefox"; : > "$ff/Firefox.app/Contents/MacOS/firefox"
    # A case: its name, what the gate must say, then KAMA_BROWSER_LEGS (or "unset"), the pinned folder, $wasm, and the
    # browser KAMA_BROWSER names, if any.
    legsCase() {
        local name="$1" want="$2" legs="$3" pinned="$4" haswasm="$5" named="${6:-}"
        gateCase "$name" "$want" "$(failed=0; wasm="$haswasm"
            if [ -n "$named" ]; then export KAMA_BROWSER="$named"; else unset KAMA_BROWSER; fi
            export KAMA_BROWSERS_INSTALLED=0 KAMA_BROWSERS="$pinned"
            if [ "$legs" = unset ]; then unset KAMA_BROWSER_LEGS; else export KAMA_BROWSER_LEGS="$legs"; fi
            browserLegs > tests/out/legs-said.txt
            cat tests/out/legs-said.txt; echo "failed=$failed named=$(grep -c . <<< "$browsers" || true)")"
    }
    fake=tests/out/browsers-fake none=tests/out/browsers-none
    leftOut="skip the tests and both examples in a browser: $LEGS_LEFT_OUT"$'\n'"failed=0 named=0"
    legsCase "unset, a pinned browser is named" "failed=0 named=1" unset "$fake" 1
    legsCase "unset, none pinned: the legs are skipped, saying so" \
        "skip the browser legs: tools/browsers.mjs finds no browser (pin one under ~/browsers, or set KAMA_BROWSER)"$'\n'"failed=0 named=0" \
        unset "$none" 1
    legsCase "0 leaves every browser leg out though one is pinned, saying so" "$leftOut" 0 "$fake" 1
    legsCase "0 leaves them out with no emcc too, saying why" "$leftOut" 0 "$fake" 0
    legsCase "0 leaves out a browser KAMA_BROWSER names" "$leftOut" 0 "$none" 1 "$ff/core/firefox.exe"
    legsCase "unset, KAMA_BROWSER alone is named" "failed=0 named=1" unset "$none" 1 "$ff/core/firefox.exe"
    legsCase "1 with a pinned browser names it" "failed=0 named=1" 1 "$fake" 1
    legsCase "1 with none pinned fails" \
        "FAIL the browser legs: KAMA_BROWSER_LEGS=1, and tools/browsers.mjs finds no browser"$'\n'"failed=1 named=0" 1 "$none" 1
    legsCase "1 with no emcc fails, a skipped leg" \
        "FAIL the browser legs: KAMA_BROWSER_LEGS=1, and there is no emcc on PATH to build their pages"$'\n'"failed=1 named=0" \
        1 "$fake" 0
    legsCase "unset with no emcc skips, saying so" \
        "skip the browser legs: no emcc or node on PATH (run from an interactive UCRT64 shell, bash -lic)"$'\n'"failed=0 named=0" \
        unset "$fake" 0
    legsCase "another value is refused, never read as unset" \
        "FAIL tools/browsers.mjs run: exit 2: browsers: KAMA_BROWSER_LEGS is '2', where 0, 1 or unset"$'\n'"failed=1 named=0" \
        2 "$fake" 1
else
    echo "skip no node on PATH"
fi

step "the web leg: built debug and release, and run in every headless browser present"
browserLegs
# Each program built for the web in both builds, so a build that fails, as a release build Closure refuses does, fails the
# gate even with no browser to run it in.
webBuild() {
    local manifest="$1" out="$2" mode="$3" flag=""
    [ "$mode" = release ] && flag="--release"
    mkdir -p "$(dirname "$out")"
    if ! "$KAMA" build "$manifest" $flag --target WASM -o "$out" > "${out%.html}-build.log" 2>&1; then
        tail -20 "${out%.html}-build.log"
        echo "FAIL $manifest did not build for the web, $mode"
        failed=1
        return 1
    fi
}
if ! command -v emcc >/dev/null 2>&1; then
    echo "skip no emcc on PATH (run from an interactive UCRT64 shell, bash -lic)"
else
    for mode in debug release; do
        webBuild tests/kama.json "tests/out/web-$mode/gputests.html" "$mode" || true
        webBuild examples/clear/kama.json "tests/out/clear-web-$mode/clear.html" "$mode" || true
        webBuild examples/triangle/kama.json "tests/out/triangle-web-$mode/triangle.html" "$mode" || true
    done
    # The release builds' JS: each run through Closure, and every name js/gpuseam.js hands the browser kept in the tests'.
    for js in tests/out/web-release/gputests.js tests/out/clear-web-release/clear.js tests/out/triangle-web-release/triangle.js; do
        [ -f "$js" ] && closured "$js" "the release build"
    done
    if [ -f tests/out/web-release/gputests.js ] && command -v node >/dev/null 2>&1; then
        must "the release build keeps js/gpuseam.js's names" \
            node tools/closure-names.mjs js/gpuseam.js tests/out/web-release/gputests.js
    fi
    if [ -n "$browsers" ]; then
        # Under `kama run` (AGENTS.gpu.md item 11), bounded since it has no time limit of its own: Edge and Chrome as
        # installed, and the pinned Firefox, whose headless page has WebGPU since kama 0.9.940 sets its pref (kyoten's
        # KY-54, fixed), so every leg runs every case, the printErrors check and the clear, each leg with the
        # differences its browser has (legDifferences, above).
        #
        # Chromium offers WebGPU its fallback adapter (GPU-15) only when its command line asks: Edge with
        # --enable-unsafe-webgpu, Chrome with that and --enable-unsafe-swiftshader. The pinned Chrome for Testing is
        # started with both (tools/browsers.mjs flags, decided with the owner on 2026-11-14), so it runs the fallback
        # cases; Edge and an installed Chrome run as a player's do, on their real GPU, and offer none
        # (--no-fallback-adapter).
        #
        # Each browser runs the tests and both examples in a debug build, then in a release build, each run held to the
        # build its program says it is.
        cft=0
        while IFS= read -r browser; do
            name="${browser##*[/\\]}"
            flags=()
            while IFS= read -r f; do [ -n "$f" ] && flags+=("$f"); done < <(node tools/browsers.mjs flags "$browser" | tr -d '\r')
            # A leg's differences follow the browser, never its flags: a Chrome for Testing started without the flags
            # that offer the fallback adapter fails its fallback cases rather than skipping them.
            kind="$(node tools/browsers.mjs kind "$browser" | tr -d '\r')"
            differences=()
            while IFS= read -r f; do [ -n "$f" ] && differences+=("$f"); done < <(legDifferences "$kind")
            [ "$kind" = chrome-for-testing ] && cft=1
            for mode in debug release; do
                flag=""
                [ "$mode" = release ] && flag="--release"
                echo "-- kama run, $browser, $mode${flags[*]:+ ${flags[*]}}${differences[*]:+ -- ${differences[*]}}"
                logged "kama run, $name, $mode" "tests/out/run-web-$mode.log" bounded env KAMA_BROWSER="$browser" "$KAMA" run \
                    tests/kama.json $flag --target WASM --headless ${flags[@]+"${flags[@]}"} -- ${differences[@]+"${differences[@]}"}
                printed "tests/out/run-web-$mode.log" "$name, $mode"
                builtAs "tests/out/run-web-$mode.log" "$mode" "kama run, $name, $mode"
                echo "-- kama run, $browser, $mode: examples/clear on #canvas for 60 frames"
                logged "examples/clear, $name, $mode" "tests/out/run-clear-web-$mode.log" bounded env KAMA_BROWSER="$browser" \
                    "$KAMA" run examples/clear/kama.json $flag --target WASM --headless ${flags[@]+"${flags[@]}"} -- --frames 60
                builtAs "tests/out/run-clear-web-$mode.log" "$mode" "examples/clear, $name, $mode"
                echo "-- kama run, $browser, $mode: examples/triangle on #canvas for 60 frames, read back"
                logged "examples/triangle, $name, $mode" "tests/out/run-triangle-web-$mode.log" bounded env KAMA_BROWSER="$browser" \
                    "$KAMA" run examples/triangle/kama.json $flag --target WASM --headless ${flags[@]+"${flags[@]}"} -- --frames 60
                readBack "tests/out/run-triangle-web-$mode.log" "$name, $mode"
                builtAs "tests/out/run-triangle-web-$mode.log" "$mode" "examples/triangle, $name, $mode"
            done
        done <<< "$browsers"
        if [ "$cft" = 1 ]; then :
        elif [ "${KAMA_BROWSER_LEGS:-}" = 1 ]; then
            echo "FAIL no Chrome for Testing pinned under ~/browsers, so no Chromium leg ran the fallback cases, which KAMA_BROWSER_LEGS=1 holds to run"
            failed=1
        else echo "skip no Chrome for Testing pinned under ~/browsers, so no Chromium leg ran the fallback cases"; fi
    fi
fi

echo
if [ "$failed" = 0 ]; then echo "test: all passed"; else echo "test: FAILED" >&2; fi
exit "$failed"
