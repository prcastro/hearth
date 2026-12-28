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

check_comments() {
    list=$(mktemp "${TMPDIR:-/tmp}/hearth-comments.XXXXXX")
    find "$ROOT" \( -name .git -o -name .blood -o -name bin \) -prune -o -type f -name '*.blood' -print | sort > "$list"
    status=0
    while IFS= read -r file; do
        if ! awk -v path="$ROOT/" '
            FNR == 1 {
                intriple = 0
                instr = 0
                inchar = 0
                inraw = 0
                raw_end = ""
            }
            {
                line = $0
                n = length(line)
                i = 1
                while (i <= n) {
                    c = substr(line, i, 1)
                    if (intriple) {
                        if (substr(line, i, 3) == "\"\"\"") {
                            intriple = 0
                            i += 3
                        } else {
                            i++
                        }
                        continue
                    }
                    if (inraw) {
                        rest = substr(line, i)
                        pos = index(rest, raw_end)
                        if (pos > 0) {
                            i = i + pos - 1 + length(raw_end)
                            inraw = 0
                        } else {
                            i = n + 1
                        }
                        continue
                    }
                    if (instr) {
                        if (c == "\\") {
                            i += 2
                        } else {
                            if (c == "\"") instr = 0
                            i++
                        }
                        continue
                    }
                    if (inchar) {
                        if (c == "\\") {
                            i += 2
                        } else {
                            if (c == "'\''") inchar = 0
                            i++
                        }
                        continue
                    }
                    if (c == "\"") {
                        if (substr(line, i, 3) == "\"\"\"") {
                            intriple = 1
                            i += 3
                        } else {
                            instr = 1
                            i++
                        }
                        continue
                    }
                    if (c == "'\''") {
                        inchar = 1
                        i++
                        continue
                    }
                    if (c == "r") {
                        j = i + 1
                        while (substr(line, j, 1) == "#") j++
                        if (substr(line, j, 1) == "\"") {
                            hashes = j - (i + 1)
                            raw_end = "\""
                            for (k = 0; k < hashes; k++) raw_end = raw_end "#"
                            inraw = 1
                            i = j + 1
                            continue
                        }
                    }
                    if (c == "/" && substr(line, i + 1, 1) == "/") {
                        prefix = substr(line, 1, i - 1)
                        is_doc = (substr(line, i, 3) == "///" && prefix ~ /^[ \t]*$/)
                        if (!is_doc) {
                            name = FILENAME
                            if (substr(name, 1, length(path)) == path) name = substr(name, length(path) + 1)
                            printf "%s:%d: comment: %s\n", name, FNR, line > "/dev/stderr"
                            bad = 1
                        }
                        break
                    }
                    if (c == "/" && substr(line, i + 1, 1) == "*") {
                        name = FILENAME
                        if (substr(name, 1, length(path)) == path) name = substr(name, length(path) + 1)
                        printf "%s:%d: block comment: %s\n", name, FNR, line > "/dev/stderr"
                        bad = 1
                        break
                    }
                    i++
                }
                if (instr) instr = 0
                if (inchar) inchar = 0
            }
            END { exit bad ? 1 : 0 }
        ' "$file"; then
            status=1
        fi
    done < "$list"
    rm -f "$list"
    if [ "$status" -eq 0 ]; then
        printf '%s\n' "ok: no comments"
    fi
    return "$status"
}

cd "$ROOT"
blood check
blood lint
blood test
check_comments
