# Compares the color rules of the extension with the tokens of the grammar page for one script.
# The input is {source, tokens, facts, colors}. jq has the regex engine that Visual Studio Code
# uses. TextMate takes the first rule at the leftmost place, and so does one joined pattern.

def one_line:
  if has("match") then .match
  else "\(.begin)(?:\([.patterns[]?.match, "."] | join("|")))*?(?:\(.end))" end;

def scopes: {
  IntLit: "constant.numeric.integer.moa", FloatLit: "constant.numeric.float.moa",
  StringLit: "string.quoted.double.moa", Word: "keyword.moa"
};

def color_errors:
  . as {$source, $tokens, $facts, $colors}
| ($colors.patterns | to_entries) as $rules
| ($rules | map("(?<r\(.key)>\(.value | one_line))") | join("|")) as $joined
| [
    $source | split("\n") | to_entries[] | (.key + 1) as $line
    | .value | match($joined; "g")
    | ([.captures[] | select(.string != null) | .name][0][1:] | tonumber) as $rule
    | $rules[$rule].value.name as $scope
    | select($scope | startswith("comment") | not)
    | (.string | sub("^\\s+"; "")) as $text
    | {line: $line, column: (.offset + (.string | length) - ($text | length)), text: $text, scope: $scope}
  ] as $colored
| ($facts.declarations | map({(.word): .next}) | add) as $next
| [
    range($tokens | length) as $i | $tokens[$i] as $token | $tokens[$i + 1] as $after
    | (
        if $token.kind == "Ident" and ($next | has($token.text))
          and ($i == 0 or $tokens[$i - 1].line < $token.line)
          and ($next[$token.text] | . == $after.kind or . == $after.text)
        then "keyword.declaration.moa"
        else scopes[$token.kind] end
      ) as $scope
    | select($scope != null)
    | {line: $token.line, column: $token.column, text: $token.text, scope: $scope}
  ] as $expected
| (($expected - $colored)[] | "no such color: \(tojson)"),
  (($colored - $expected)[] | "no such token: \(tojson)"),
  (select($expected == []) | "the script has no token with a color");
