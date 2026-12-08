#!/usr/bin/env bash
# tools/siblings.sh — the repositories @kama/gpu builds beside, at the commits .siblings records, from kyoten's (its
# web-and-native.md § Decided, 2026-12-08: what CI builds against is recorded). @kama/gpu depends on @kama/window by
# path until they publish: a checkout beside it is whatever was last checked out, so the record says which commit of
# each CI builds. A stopgap until they publish, when kama.lock pins each by its version.
#
#   tools/siblings.sh check      # warn for each checkout not at the commit recorded, or holding changes; never fails
#   tools/siblings.sh checkout   # clone each at its commit where it belongs, from $SIBLINGS_BASE (CI)
#   tools/siblings.sh record     # write each checkout's commit into the record: each clean, and on a remote branch
#
# .siblings holds a line per repository, `<path> <repository> <commit>`: the path from the package's root, the
# repository under $SIBLINGS_BASE (https://github.com by default, so `cosmic-canopy/kama-window`), and the full commit.
# `#` starts a comment. $SIBLINGS_ROOT names another root, for the gate's own cases.
set -euo pipefail

ROOT="${SIBLINGS_ROOT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}"
RECORD="$ROOT/.siblings"
BASE="${SIBLINGS_BASE:-https://github.com}"
[ -f "$RECORD" ] || { echo "siblings: no record at $RECORD" >&2; exit 1; }

# The record's entries, one `<path> <repository> <commit>` a line, comments and blank lines left out.
entries() { grep -v '^[[:space:]]*\(#\|$\)' "$RECORD"; }

short() { printf '%s' "${1:0:12}"; }

check() {
    local path repo commit at
    while read -r path repo commit; do
        if ! git -C "$ROOT/$path" rev-parse --git-dir > /dev/null 2>&1; then
            echo "note: $path is not checked out here" >&2
            continue
        fi
        at="$(git -C "$ROOT/$path" rev-parse HEAD)"
        if [ "$at" != "$commit" ]; then
            echo "warning: $path is at $(short "$at"), where .siblings records $(short "$commit"): CI builds the commit recorded" >&2
        elif [ -n "$(git -C "$ROOT/$path" status --porcelain)" ]; then
            echo "warning: $path holds changes not committed, which CI builds without" >&2
        fi
    done < <(entries)
}

checkout() {
    local path repo commit dest url
    while read -r path repo commit; do
        dest="$ROOT/$path"
        if [ -e "$dest" ]; then
            echo "siblings: $path is already there: checkout makes each where nothing is" >&2
            exit 1
        fi
        url="$BASE/$repo.git"
        git init -q "$dest"
        git -C "$dest" fetch -q --depth 1 "$url" "$commit"
        git -C "$dest" checkout -q --detach FETCH_HEAD
        echo "siblings: $path at $(short "$commit"), from $url"
    done < <(entries)
}

# Each checkout's commit, written in place of the one recorded: only a clean checkout whose commit a remote branch
# holds, since CI fetches it from there. Nothing is written unless every checkout qualifies.
record() {
    local path repo commit at lines=() line
    while read -r path repo commit; do
        if ! git -C "$ROOT/$path" rev-parse --git-dir > /dev/null 2>&1; then
            echo "siblings: $path is not checked out here: its commit is kept" >&2
            lines+=("$path $repo $commit")
            continue
        fi
        if [ -n "$(git -C "$ROOT/$path" status --porcelain)" ]; then
            echo "siblings: $path holds changes not committed: commit and push them first" >&2
            exit 1
        fi
        at="$(git -C "$ROOT/$path" rev-parse HEAD)"
        if [ -z "$(git -C "$ROOT/$path" branch -r --contains "$at" 2>/dev/null)" ]; then
            echo "siblings: $path is at $(short "$at"), which no remote branch holds: push it first" >&2
            exit 1
        fi
        [ "$at" = "$commit" ] || echo "siblings: $path $repo $(short "$at")"
        lines+=("$path $repo $at")
    done < <(entries)
    local tmp="$RECORD.tmp" i=0
    : > "$tmp"
    while IFS= read -r line || [ -n "$line" ]; do
        case "$line" in
            ''|'#'*|[[:space:]]*) printf '%s\n' "$line" >> "$tmp" ;;
            *) printf '%s\n' "${lines[$i]}" >> "$tmp"; i=$((i + 1)) ;;
        esac
    done < "$RECORD"
    mv "$tmp" "$RECORD"
}

case "${1:-}" in
    check) check ;;
    checkout) checkout ;;
    record) record ;;
    *) echo "usage: tools/siblings.sh check | checkout | record" >&2; exit 2 ;;
esac
