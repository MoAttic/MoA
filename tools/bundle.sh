#!/usr/bin/env bash
# Builds the Visual Studio Code extension as an unpacked folder. The folder holds the files of
# editors/vscode, the JSON schemas of schemas/ and a TextMate grammar made from the grammar page.
# The repository keeps no copy of either.
#
#   tools/bundle.sh <moa_grammar> <folder>
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
grammar=$1
target=$2

rm -rf -- "${target:?}"
mkdir -p "$target/schemas" "$target/syntaxes"
cp "$root"/schemas/*.json "$target/schemas/"
"$grammar" facts "$root/docs/specification/MoaGrammar.md" |
    jq -f "$root/tools/textmate.jq" > "$target/syntaxes/moa.tmLanguage.json"
cp "$root"/editors/vscode/* "$target/"

named=$(jq -r '.contributes | (.languages[].configuration, .grammars[].path, .jsonValidation[].url)' "$target/package.json")
while IFS= read -r file; do
    if [[ ! -f $target/$file ]]; then
        echo "tools/bundle.sh: the manifest names the missing $file" >&2
        rm -f -- "$target/package.json"
        exit 1
    fi
done <<< "$named"
