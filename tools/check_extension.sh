#!/usr/bin/env bash
# The built Visual Studio Code extension is complete, colors what the grammar page defines and
# checks the files of each example package.
#
#   tools/check_extension.sh <moa_grammar> <built extension>
set -euo pipefail
grammar=$(realpath "$1")
built=$(realpath "$2")
cd "$(dirname "${BASH_SOURCE[0]}")/.."
page=docs/specification/MoaGrammar.md
colors=$built/syntaxes/moa.tmLanguage.json
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT

fail() {
    echo "tools/check_extension.sh: $*" >&2
    exit 1
}

jq -e --slurpfile colors "$colors" '.contributes
    | (.languages | map([.id, .extensions])) == [["moa", [".moa"]]]
    and (.grammars | map([.language, .scopeName])) == [["moa", $colors[0].scopeName]]' \
    "$built/package.json" > /dev/null || fail "the manifest does not contribute the language and its colors"

"$grammar" check "$page" tests/colors.moa
"$grammar" facts "$page" > "$work/facts.json"
mapfile -t scripts < <(find prototypes tests -name '*.moa' | sort)
for script in "${scripts[@]}"; do
    "$grammar" tokens "$page" "$script" > "$work/tokens.json"
    found=$(jq -nr -L tools 'include "colors";
        {$source, tokens: $tokens[0], facts: $facts[0], colors: $colors[0]} | color_errors' --rawfile source "$script" --slurpfile tokens "$work/tokens.json" \
        --slurpfile facts "$work/facts.json" --slurpfile colors "$colors")
    [[ -z $found ]] || fail "$script: $found"
done

checks=$(jq -r '.contributes.jsonValidation[] | "\(.fileMatch) \(.url)"' "$built/package.json")
while read -r name schema; do
    mapfile -t files < <(find prototypes -name "$name")
    ((${#files[@]} > 0)) || fail "no example has a $name"
    for file in "${files[@]}"; do
        found=$(jq -r -L tools 'include "schema"; schema_errors($schema[0])' --slurpfile schema "$built/$schema" "$file")
        [[ -z $found ]] || fail "$file: $found"
    done
done <<< "$checks"

echo "tools/check_extension.sh: ${#scripts[@]} scripts have the right colors"
