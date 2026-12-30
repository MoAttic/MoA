# MoA grammar

This page defines every valid token and construct of phase one. [LiveScriptLanguage.md](LiveScriptLanguage.md) is the entry page. Meaning stands in [MoaSemantics.md](MoaSemantics.md).

## Source text

- A source file is UTF-8 without a byte order mark and ends in `.moa`. A line ends with LF or CR LF.
- Outside comments and strings only ASCII is valid.
- `//` starts a comment to the end of the line. `/*` starts a comment to the next `*/`. Block comments do not nest.
- A block comment that spans lines counts as one line end.

## Notation

`=` defines, `|` separates choices, `[ ]` is optional, `{ }` repeats zero or more times, `( )` groups and quotes hold literal text. A comment stands in `(* *)`.

## Tokens

The lexer takes the longest token that matches.

```text
Ident     = ( Letter | "_" ) { Letter | Digit | "_" }
IntLit    = Digit { [ "_" ] Digit } | "0x" HexDigit { [ "_" ] HexDigit } | "0b" BinDigit { [ "_" ] BinDigit }
FloatLit  = Digit { [ "_" ] Digit } "." Digit { [ "_" ] Digit } [ ( "e" | "E" ) [ "+" | "-" ] Digit { Digit } ]
StringLit = '"' { Character | Escape } '"'
Escape    = "\n" | "\t" | "\\" | '\"' | "\u{" HexDigit { HexDigit } "}"
```

- A decimal integer other than `0` MUST NOT start with `0`.
- A float has digits on both sides of the point. `0..8` is therefore an integer, a range mark and an integer.
- A string stays on one line.
- A number directly followed by a letter or `_` is an error.

Reserved words: `as break const continue else enum false fn for if in let match return self struct true use var while`.

The words `entity`, `state`, `on` and `migrate` start a declaration at the places the grammar shows. They are plain identifiers everywhere else, so `entity::at_goal(self)` is a normal call.

## Line ends

A line end becomes the token `NL` when both hold:

1. The last token is an identifier, a literal, `self`, `true`, `false`, `break`, `continue`, `return`, `)`, `]` or `}`.
2. No `(` or `[` is open.

Every other line end is white space. The end of the file counts as a line end. The rule has two effects:

- A long expression breaks after an operator or a comma, never before an operator.
- `else` stands on the line of the `}` before it.

There is no statement semicolon. The one `;` of the grammar separates an array element from its count.

## Declarations

```ebnf
File        = { UseDecl NL } { Item NL } ;
UseDecl     = "use" Path [ "as" Ident ] ;
Path        = Ident { "::" Ident } ;
Item        = ConstDecl | EnumDecl | StructDecl | FnDecl | EntityDecl ;

ConstDecl   = "const" Ident ":" Type "=" Expr ;
EnumDecl    = "enum" Ident ":" Type "{" { Variant Sep } [ Variant ] "}" ;
Variant     = Ident [ "=" [ "-" ] IntLit ] ;
StructDecl  = "struct" Ident "{" { Field Sep } [ Field ] "}" ;
Field       = Ident ":" Type ;
FnDecl      = "fn" Ident "(" [ Params ] ")" [ "->" Type ] Block ;
Params      = Field { "," Field } [ "," ] ;

EntityDecl  = "entity" Ident "{" { Member NL } [ Member ] "}" ;
Member      = StateDecl | EventDecl | MigrateDecl | FnDecl ;
StateDecl   = "state" "{" { StateField Sep } [ StateField ] "}" ;
StateField  = Ident ":" Type "=" Expr ;
EventDecl   = "on" Ident "(" [ Params ] ")" Block ;
MigrateDecl = "migrate" "(" Params ")" Block ;

Type        = Ident | "[" Type ";" Expr "]" ;
Sep         = NL | "," ;
```

## Statements

```ebnf
Block       = "{" { Statement NL } [ Statement ] "}" ;
Statement   = LetStmt | AssignStmt | Call | IfStmt | MatchStmt | WhileStmt
            | ForStmt | ReturnStmt | "break" | "continue" | Block ;
LetStmt     = ( "let" | "var" ) Ident [ ":" Type ] "=" Expr ;
AssignStmt  = Place AssignOp Expr ;
AssignOp    = "=" | "+=" | "-=" | "*=" | "/=" | "%=" | "&=" | "|=" | "^=" | "<<=" | ">>=" ;
Place       = ( Ident | "self" "." Ident ) { "." Ident | "[" Expr "]" } ;
IfStmt      = "if" Expr Block [ "else" ( IfStmt | Block ) ] ;
MatchStmt   = "match" Expr "{" { Arm NL } [ Arm ] "}" ;
Arm         = ( Pattern { "," Pattern } | "else" ) Block ;
Pattern     = Path | [ "-" ] IntLit | "true" | "false" ;
WhileStmt   = "while" Expr Block ;
ForStmt     = "for" Ident "in" Expr ".." Expr Block ;
ReturnStmt  = "return" [ Expr ] ;
```

## Expressions

Each level binds tighter than the one above it. Binary operators group from the left.

```ebnf
Expr        = AndExpr { "||" AndExpr } ;
AndExpr     = Compare { "&&" Compare } ;
Compare     = BitOr [ ( "==" | "!=" | "<" | "<=" | ">" | ">=" ) BitOr ] ;
BitOr       = BitXor { "|" BitXor } ;
BitXor      = BitAnd { "^" BitAnd } ;
BitAnd      = Shift { "&" Shift } ;
Shift       = Sum { ( "<<" | ">>" ) Sum } ;
Sum         = Product { ( "+" | "-" ) Product } ;
Product     = Cast { ( "*" | "/" | "%" ) Cast } ;
Cast        = Unary { "as" Type } ;
Unary       = ( "-" | "!" | "~" ) Unary | Postfix ;
Postfix     = Primary { "." Ident | "[" Expr "]" } ;
Primary     = IntLit | FloatLit | StringLit | "true" | "false" | "self"
            | Path | Call | ArrayLit | "(" Expr ")" ;
Call        = ( Path | "self" "." Ident ) "(" [ Args ] ")" ;
Args        = Arg { "," Arg } [ "," ] ;
Arg         = [ Ident ":" ] Expr ;
ArrayLit    = "[" Expr ( ";" Expr | { "," Expr } [ "," ] ) "]" ;
```

## Differences from C

- `a & b == c` means `(a & b) == c`. C reads it the other way.
- A comparison does not chain. `a < b < c` is an error.
- Assignment is a statement and has no value. `++`, `--` and `?:` do not exist.
- A struct value is a call with named arguments, `Point(x: 1.0, y: 2.0)`, so a `{` after a condition always opens a block.
- There is no preprocessor, no pointer, no `goto` and no cast in front of a value.
