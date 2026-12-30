#!/usr/bin/env bash
# Lints every tracked file of a checkout: page size, links, the layout, blanks, JSON, C format and
# Bash syntax. A README holds 80 lines and 4 KiB, any other page 150 lines and 8 KiB.
#
#   tools/lint.sh [checkout]
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
cd "${1:-$here/..}"
layout=docs/Layout.md

failed=0
fail() {
    echo "tools/lint.sh: $*" >&2
    failed=1
}

check_page() {
    local page=$1 lines=150 bytes=8192 target
    if [[ ${page##*/} == README.md ]]; then
        lines=80
        bytes=4096
    fi
    (($(wc -l < "$page") <= lines)) || fail "$page is over $lines lines"
    (($(wc -c < "$page") <= bytes)) || fail "$page is over $bytes bytes"
    while IFS= read -r target; do
        [[ $target == *://* || $target == '#'* ]] && continue
        [[ -f $(dirname "$page")/${target%%#*} ]] || fail "$page links to the missing $target"
    done < <(grep -oE '\]\([^) ]+\)' "$page" | sed -E 's/^\]\(//; s/\)$//')
}

# The schema files are held to the part of JSON Schema that tools/schema.jq checks.
check_json() {
    local file=$1 found
    if ! jq empty "$file" 2> /dev/null; then
        fail "$file is not JSON"
        return
    fi
    found=$(jq -c --stream 'select(length == 2) | .[0]' "$file" | sort | uniq -d)
    [[ -z $found ]] || fail "$file repeats the key $found"
    if [[ $file == schemas/* ]]; then
        found=$(jq -r -L "$here" 'include "schema"; unknown_keywords' "$file")
        [[ -z $found ]] || fail "$file uses the unsupported keyword $found"
    fi
}

mapfile -d '' -t files < <(git ls-files -z)
((${#files[@]} > 0)) || fail "no file is tracked"

# The table of the layout page and the folders at the top name each other.
named=$(sed -nE 's/^\| `([^`/]+)\/`.*/\1/p' "$layout" | sort -u)
held=$(printf '%s\n' "${files[@]}" | sed -nE 's/^([^/]+)\/.*/\1/p' | sort -u)
while IFS= read -r folder; do
    [[ -z $folder ]] || fail "$layout does not name $folder/"
done < <(comm -13 <(echo "$named") <(echo "$held"))
while IFS= read -r folder; do
    [[ -z $folder ]] || fail "$layout names $folder/, which holds no file"
done < <(comm -23 <(echo "$named") <(echo "$held"))

for file in "${files[@]}"; do
    # A picture is not text and has no line ends.
    [[ $file != *.png ]] || continue
    if grep -qE '[[:blank:]]$' "$file" || [[ -n $(tail -c 1 "$file") ]]; then
        fail "$file has a blank at the end of a line or no line end at its end"
    fi
    case $file in
    *.md) check_page "$file" ;;
    *.json) check_json "$file" ;;
    *.c | *.h) clang-format-23 --dry-run -Werror "$file" || fail "$file is not in the format of .clang-format" ;;
    *.sh | ci/build | ci/render) bash -n "$file" || fail "$file is not Bash" ;;
    esac
done

((failed == 0)) || exit 1
echo "tools/lint.sh: ${#files[@]} files passed"
