# Makes the TextMate grammar of the extension from the output of `moa_grammar facts`.
# It knows how a comment looks. Every word and every number form comes from the grammar page.

def rule($scope; $match): {name: "\($scope).moa", match: $match};

# A declaration word counts only at the start of a line and before what its rule asks for.
def declaration:
  .word + (if .next == "Ident" then "(?=\\s+[A-Za-z_])" else "(?=\\s*\\\(.next))" end);

{
  name: "MoA",
  scopeName: "source.moa",
  patterns: [
    rule("comment.line.double-slash"; "//.*$"),
    {name: "comment.block.moa", begin: "/\\*", end: "\\*/"},
    {
      name: "string.quoted.double.moa",
      begin: "\"",
      end: "\"|$",
      patterns: [rule("constant.character.escape"; .patterns.Escape)]
    },
    rule("constant.numeric.float"; "\\b\(.patterns.FloatLit)\\b"),
    rule("constant.numeric.integer"; "\\b\(.patterns.IntLit)\\b"),
    rule("keyword.declaration"; "^\\s*(?:\(.declarations | map(declaration) | join("|")))"),
    rule("keyword"; "\\b(?:\(.reserved | join("|")))\\b")
  ]
}
