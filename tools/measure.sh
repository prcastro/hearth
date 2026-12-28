#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)

if ! command -v blood >/dev/null 2>&1; then
    if [ -x "${HOME:-}/.blood/toolchains/v0.0.25/blood" ]; then
        PATH="${HOME}/.blood/toolchains/v0.0.25:$PATH"
        export PATH
    else
        printf '%s\n' "blood not found; export PATH=\"\$HOME/.blood/toolchains/v0.0.25:\$PATH\"" >&2
        exit 127
    fi
fi

if [ -z "${BLOOD_CC:-}" ] && [ -f "$ROOT/tools/cc" ]; then
    BLOOD_CC="$ROOT/tools/cc"
    export BLOOD_CC
fi

"$ROOT/tools/audio-libs.sh" linux

time_ns=0
probe=$(date +%s%N 2>/dev/null || true)
case "$probe" in
    ''|*[!0-9]*) time_ns=0 ;;
    *) if [ "${#probe}" -ge 16 ]; then time_ns=1; fi ;;
esac

now_mark() {
    if [ "$time_ns" -eq 1 ]; then
        date +%s%N
    else
        seconds=$(date +%s)
        printf '%s000000000\n' "$seconds"
    fi
}

elapsed_s() {
    awk -v from="$1" -v to="$2" 'BEGIN {
        delta = to - from
        if (delta < 0) delta = 0
        printf "%.3f", delta / 1000000000
    }'
}

work=$(mktemp -d "${TMPDIR:-/tmp}/hearth-measure.XXXXXX")
temp_dirs="$work"
restore_from=""
restore_to=""

cleanup() {
    if [ -n "$restore_from" ] && [ -n "$restore_to" ] && [ -f "$restore_from" ]; then
        cp -p "$restore_from" "$restore_to" 2>/dev/null || true
    fi
    for dir in $temp_dirs; do
        rm -rf "$dir"
    done
}
trap cleanup EXIT HUP INT TERM

restore_source() {
    if [ -n "$restore_from" ] && [ -n "$restore_to" ]; then
        cp -p "$restore_from" "$restore_to"
    fi
    restore_from=""
    restore_to=""
}

prepare_cache() {
    cache=$1
    if [ -f "$ROOT/package.lock" ]; then
        BLOOD_CACHE_DIR="$cache" blood pkg fetch >/dev/null
    fi
}

timed_build() {
    entry=$1
    out=$2
    cache=$3
    start=$(now_mark)
    BLOOD_CACHE_DIR="$cache" blood build "$entry" --release -o "$out" >/dev/null
    end=$(now_mark)
    elapsed_s "$start" "$end"
}

rows="$work/rows"
: > "$rows"
found=0

if [ -d "$ROOT/apps" ]; then
    for dir in "$ROOT"/apps/*; do
        [ -d "$dir" ] || continue
        [ -f "$dir/package.blood" ] || continue
        found=1
        name=${dir##*/}
        entry=$(sed -n 's/.*entry:[[:space:]]*"\([^"]*\)".*/\1/p' "$dir/package.blood" | sed -n '1p')
        if [ -z "$entry" ]; then
            namespace=$(printf '%s' "$name" | tr '-' '_')
            entry="$namespace.main"
        fi

        cache=$(mktemp -d "${TMPDIR:-/tmp}/hearth-cache.XXXXXX")
        temp_dirs="$temp_dirs $cache"
        out="$work/$name"
        stripped="$work/$name.stripped"

        printf '%s\n' "measuring $name ($entry)" >&2
        prepare_cache "$cache"
        cold=$(timed_build "$entry" "$out" "$cache")

        source=$(find "$dir" -type f -name '*.blood' ! -name 'package.blood' | sort | sed -n '1p')
        if [ -z "$source" ]; then
            source=$(find "$dir" -type f -name '*.blood' | sort | sed -n '1p')
        fi
        if [ -z "$source" ]; then
            printf '%s\n' "$name has no .blood source to edit" >&2
            exit 1
        fi
        cp -p "$source" "$work/source.backup"
        restore_from="$work/source.backup"
        restore_to="$source"
        printf '\n' >> "$source"
        rebuild=$(timed_build "$entry" "$out" "$cache")
        restore_source

        cp "$out" "$stripped"
        if command -v strip >/dev/null 2>&1; then
            strip -s "$stripped" 2>/dev/null || true
        fi
        size=$(wc -c < "$stripped" | awk '{print $1}')
        printf '| %s | %s | %s | %s |\n' "$name" "$size" "$cold" "$rebuild" >> "$rows"
    done
fi

date_text=$(date -u +%Y-%m-%d)
commit=$(git -C "$ROOT" rev-parse HEAD 2>/dev/null || printf '%s' "unknown")
file="$ROOT/docs/MEASUREMENTS.md"
mkdir -p "$ROOT/docs"

if [ ! -f "$file" ]; then
    {
        printf '%s\n\n' "# Measurements"
        printf '%s\n\n' 'Recorded by `tools/measure.sh`. Sizes are stripped release binaries. Times are wall-clock seconds: the cold build uses a fresh `BLOOD_CACHE_DIR`, and the rebuild uses the same cache after appending one line to an app source file and restoring it.'
    } > "$file"
fi

{
    printf '## %s - commit `%s`\n\n' "$date_text" "$commit"
    if [ "$found" -eq 1 ]; then
        printf '| App | Stripped bytes | Cold build (s) | Rebuild (s) |\n'
        printf '|---|---:|---:|---:|\n'
        cat "$rows"
    else
        printf 'No apps under `apps/`; nothing measured.\n'
    fi
    printf '\n'
} >> "$file"

printf '%s\n' "wrote $file"
