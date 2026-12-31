#!/usr/bin/env bash
# The grammar parses each example of the pages, of prototypes/ and of tests/conformance/, and each
# of these packages agrees with its manifest, its host table and its cases. The second version of a
# script, name.next.moa, counts as a script of its own.
#
#   tools/check_examples.sh <moa_grammar>
set -euo pipefail
grammar=$(realpath "$1")
cd "$(dirname "${BASH_SOURCE[0]}")/.."
page=docs/specification/MoaGrammar.md
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT

mapfile -t scripts < <(find prototypes tests/conformance -name '*.moa' | sort)
mapfile -t pages < <(find docs -name '*.md' | sort)
"$grammar" check "$page" "${pages[@]}"
"$grammar" check "$page" "${scripts[@]}"

jq -n 'reduce inputs as $schema ({}; .[$schema.title] = $schema)' schemas/*.json > "$work/schemas.json"
mapfile -t manifests < <(find prototypes tests/conformance -name moa.json | sort)
((${#manifests[@]} > 0)) || { echo "tools/check_examples.sh: no package was found" >&2; exit 1; }
for manifest in "${manifests[@]}"; do
    package=$(dirname "$manifest")
    for script in "$package"/*.moa; do
        "$grammar" tokens "$page" "$script" | jq -c --arg name "$(basename "$script" .moa)" '{($name): .}'
    done | jq -cs add > "$work/tokens.json"
    for file in "$package"/*.expect.json; do
        jq -c --arg name "$(basename "$file" .expect.json)" '{($name): .}' "$file"
    done | jq -cs add > "$work/cases.json"
    found=$(jq -nr -L tools 'include "package";
        {schemas: $schemas[0], manifest: $manifest[0], table: $table[0], tokens: $tokens[0], cases: $cases[0]}
        | package_errors' \
        --slurpfile schemas "$work/schemas.json" \
        --slurpfile tokens "$work/tokens.json" --slurpfile cases "$work/cases.json" \
        --slurpfile manifest "$manifest" --slurpfile table "$package/moa.capabilities.json")
    if [[ -n $found ]]; then
        printf '%s\n' "$package:" "$found" >&2
        exit 1
    fi
    echo "tools/check_examples.sh: $package passed with $(jq length "$work/cases.json") cases"
done
