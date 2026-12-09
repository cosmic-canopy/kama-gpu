#!/usr/bin/env bash
# tools/fetch-browsers.sh — the pinned browsers the gate's browser legs run in, fetched for this machine's platform
# into the folder tools/browsers.mjs reads them from ($KAMA_BROWSERS, else ~/browsers, the home node finds, which under
# msys2 is the Windows profile's): Chrome for Testing and Firefox at the versions below, never auto-updated, so a red
# run can be reproduced. From kyoten's tools/fetch-browsers.sh, since each package keeps its own. CI runs it (kyoten's
# web-and-native.md § Decided, 2026-12-08); on a machine it makes the folders ~/browsers/README.md describes. A version
# already there is left as it is, but for Firefox's policy against updating itself, which is written there too,
# and a Firefox there that is no longer the pinned version is refused.
#
#   tools/fetch-browsers.sh
#   tools/fetch-browsers.sh --dir   # the folder it fills, fetching nothing
#
# $KAMA_BROWSERS_PLATFORM names the platform, as `uname -s` does, in its place: the gate's crafted cases hold each
# platform's folders on any machine, fetching nothing.
set -euo pipefail

CHROME=157.0.8103.50
FIREFOX=160.0

fail() { echo "fetch-browsers: $1" >&2; exit 1; }
# The folder tools/browsers.mjs reads ($KAMA_BROWSERS, else `browsers` in the home node finds), asked of it, so the two
# never differ: under msys2, $HOME is msys2's own, where browsers.mjs never looks.
command -v node > /dev/null 2>&1 || fail "no node on PATH: it finds the folder tools/browsers.mjs reads, and runs it"
DIR="$(node "$(dirname "$0")/browsers.mjs" dir | tr -d '\r')"
[ -n "$DIR" ] || fail "tools/browsers.mjs named no folder"
if command -v cygpath > /dev/null 2>&1; then DIR="$(cygpath -u "$DIR")"; fi
if [ "${1:-}" = --dir ]; then echo "$DIR"; exit 0; fi
platform="${KAMA_BROWSERS_PLATFORM:-$(uname -s)}"
case "$platform" in
    Linux) cft=linux64; ff=linux-x86_64/en-US/firefox-$FIREFOX.tar.xz ;;
    Darwin) cft=mac-arm64; ff="mac/en-US/Firefox $FIREFOX.dmg" ;;
    MINGW*|MSYS*|CYGWIN*) cft=win64; ff="win64/en-US/Firefox Setup $FIREFOX.exe" ;;
    *) fail "no pinned browsers for $platform" ;;
esac
sha256() { if command -v sha256sum > /dev/null 2>&1; then sha256sum "$1"; else shasum -a 256 "$1"; fi | cut -d' ' -f1; }
mkdir -p "$DIR"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

# Chrome for Testing's full browser: its headless shell gets no WebGPU adapter (tools/browsers.mjs).
chrome="$DIR/chrome-$CHROME"
if [ ! -d "$chrome/chrome-$cft" ]; then
    curl -fsSL "https://storage.googleapis.com/chrome-for-testing-public/$CHROME/$cft/chrome-$cft.zip" -o "$work/chrome.zip" \
        || fail "could not download Chrome for Testing $CHROME for $cft"
    mkdir -p "$chrome"
    unzip -q "$work/chrome.zip" -d "$chrome"
    case "$cft" in
        # The read access Chrome's installer grants its sandbox, which an unzipped Chrome for Testing lacks
        # (~/browsers/README.md, 2026-11-12): ALL APPLICATION PACKAGES, ALL RESTRICTED APPLICATION PACKAGES, and the
        # capabilities lpacChromeInstallFiles and chromeInstallFiles.
        win64) MSYS2_ARG_CONV_EXCL='*' icacls "$(cygpath -w "$chrome")" /grant '*S-1-15-2-1:(OI)(CI)(RX)' '*S-1-15-2-2:(OI)(CI)(RX)' \
                   '*S-1-15-3-1024-2302894289-466761758-1166120688-1039016420-2430351297-4240214049-4028510897-3317428798:(OI)(CI)(RX)' \
                   '*S-1-15-3-1024-3424233489-972189580-2057154623-747635277-1604371224-3161879970-3786583170-1043257646:(OI)(CI)(RX)' \
                   > /dev/null ;;
    esac
    echo "fetch-browsers: Chrome for Testing $CHROME -> $chrome/chrome-$cft"
fi

# Firefox, held to the release's own SHA256SUMS.
firefox="$DIR/firefox-$FIREFOX"
if [ ! -d "$firefox" ]; then
    base="https://ftp.mozilla.org/pub/firefox/releases/$FIREFOX"
    curl -fsSL "$base/${ff// /%20}" -o "$work/firefox" || fail "could not download Firefox $FIREFOX ($ff)"
    curl -fsSL "$base/SHA256SUMS" -o "$work/sums" || fail "could not download Firefox $FIREFOX's SHA256SUMS"
    want="$(awk -v f="$ff" '{ h = $1; $1 = ""; sub(/^ +/, ""); if ($0 == f) print h }' "$work/sums")"
    [ -n "$want" ] || fail "Firefox $FIREFOX's SHA256SUMS names no $ff"
    [ "$(sha256 "$work/firefox")" = "$want" ] || fail "$ff is not the file Firefox $FIREFOX's SHA256SUMS names"
    mkdir -p "$firefox"
    case "$cft" in
        linux64) tar -xJf "$work/firefox" -C "$firefox" ;;
        mac-arm64)
            hdiutil attach -quiet -nobrowse -readonly -mountpoint "$work/mnt" "$work/firefox"
            cp -R "$work/mnt/Firefox.app" "$firefox/"
            hdiutil detach -quiet "$work/mnt" ;;
        # Extracted with the installer's /ExtractDir, not installed, as ~/browsers/README.md records it.
        win64)
            mv "$work/firefox" "$work/firefox-setup.exe"
            MSYS2_ARG_CONV_EXCL='*' "$work/firefox-setup.exe" "/ExtractDir=$(cygpath -w "$firefox")" ;;
    esac
    echo "fetch-browsers: Firefox $FIREFOX -> $firefox"
fi
# Firefox updates itself unless a policy says not to, and an update ends the run it is applied in: on macOS's runner a
# fresh 160.0 downloaded 162.0 during one leg and applied it at the next launch, so `kama run` saw the browser it started
# end (kama-graphics bd42661, exit 129). The policy goes beside the browser, where Firefox reads its enterprise policies
# (Mozilla's policy-templates README), before Firefox's first launch, and for a Firefox already here too. It stops the
# download, not an update already applied: a Firefox here that is no longer the pinned version updated itself before
# its policy, as this Windows machine's had (2026-12-09: 161.0.1 in firefox-160.0, a 162.0 staged beside it), so it is
# refused, its version read from its own application.ini. And macOS lets no program change an app that has run unless
# it is granted App Management. Either way, remove that Firefox's folder and run this again.
case "$cft" in
    linux64) app="$firefox/firefox" ;;
    mac-arm64) app="$firefox/Firefox.app/Contents/Resources" ;;
    win64) app="$firefox/core" ;;
esac
again="remove $firefox and run this again"
[ -f "$app/application.ini" ] || fail "Firefox $FIREFOX has no $app/application.ini to say its version: $again"
version="$(sed -n 's/^Version=//p' "$app/application.ini" | tr -d '\r')"
[ "$version" = "$FIREFOX" ] || fail "the Firefox in $firefox is ${version:-of no version}, not the pinned $FIREFOX: it updated itself: $again"
dist="$app/distribution"
policy='{ "policies": { "DisableAppUpdate": true } }'
if [ "$(cat "$dist/policies.json" 2>/dev/null)" != "$policy" ]; then
    { mkdir -p "$dist" && printf '%s\n' "$policy" > "$dist/policies.json"; } 2> /dev/null \
        || fail "could not write $dist/policies.json, which keeps Firefox $FIREFOX from updating itself: $again"
    echo "fetch-browsers: Firefox $FIREFOX never updates itself ($dist/policies.json)"
fi
node "$(dirname "$0")/browsers.mjs" run
