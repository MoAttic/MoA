# MoA conformance and roadmap

The suite decides what MoA is when a page and a program differ in practice. This page holds its form, the diagnostic codes and the two phases. [LiveScriptLanguage.md](LiveScriptLanguage.md) is the entry page.

## Form of a case

A case is one `.moa` file and one `.expect.json` file with the same name. Cases stand in `tests/conformance/` and `prototypes/`. A case holds no name or asset of a game.

| Kind | Proves |
| --- | --- |
| `Accept` | The file compiles. The AST equals the stored text |
| `Reject` | The file fails with exactly the listed codes and ranges |
| `Run` | Events give the listed state, commands and fuel after each event |
| `Fault` | A handler stops with the code, unchanged state and no commands |
| `Reload` | Two versions of a file give the listed migration or refusal |

A `Run` case for the elevator of the entry page:

```json
{
  "schema": "moa.case/1",
  "kind": "Run",
  "entity": "Elevator",
  "queries": { "engine::entity::is_player": true },
  "events": [
    {
      "event": "touch",
      "args": [2],
      "state": { "phase": 1, "timer_s": 0.0 },
      "commands": [
        ["engine::sound::play", 1, "lift_move"],
        ["engine::entity::move_z", 1, 4.0, 2.5]
      ],
      "fuel": 17
    }
  ]
}
```

A `Reload` case holds the old version in `name.moa` and the new one in `name.next.moa`. `result` is `Swapped` or `Refused`. Each entry of `entities` is one entity with its state `before` and `after`. `dropped` lists each dropped field and its count. A refusal has a `code` in place of `after` and `dropped`, and every state must stay as it was.

- The suite brings its own capability table and a host that answers queries from the case.
- Float values are compared by their bits. The file writes them in the shortest decimal form that reads back the same.
- `Run`, `Fault` and `Reload` cases run in the dev tier. `Run` and `Fault` cases also run in each release backend. All results MUST be equal.

## Coverage

1. Each rule of the grammar has an `Accept` and a `Reject` case.
2. Each MUST of the specification names its case. A rule without a case fails the suite.
3. Each diagnostic code has a case that gives it.
4. Each fault has a case that proves the state did not change and no command was sent.
5. Each row of the migration table has a `Reload` case.
6. A generator makes random valid programs from the EBNF and compares the tiers. A program that differs becomes a case.
7. Random bytes and random edits of valid files never crash or hang the frontend.

## Diagnostic codes

A code never changes its meaning and is never used again. Code families: 1 tokens, 2 syntax, 3 meaning, 4 capabilities, 5 reload, 6 faults. The family 5 stands in [MoaHotReload.md](MoaHotReload.md).

| Code | Condition |
| --- | --- |
| `MOA1001` | A character that starts no token |
| `MOA1002` | A string or comment without its end |
| `MOA1003` | A malformed number |
| `MOA2001` | A token the grammar does not allow here |
| `MOA2002` | `else` on its own line |
| `MOA2003` | A chained comparison |
| `MOA3001` | A type that does not match |
| `MOA3002` | A constant outside its type |
| `MOA3003` | A path without a `return` |
| `MOA3004` | Recursion |
| `MOA3005` | A dropped result |
| `MOA3006` | A `match` with a missing or repeated value |
| `MOA3007` | An unknown name |
| `MOA3008` | A name that hides another |
| `MOA3009` | A write to a value that cannot change |
| `MOA3010` | A state block that is second, not first or holds a `str` |
| `MOA3011` | A constant index outside the array |
| `MOA3012` | A constant expression that is not constant |
| `MOA3013` | A `migrate` block that calls a host function |
| `MOA3014` | A type that cannot exist or is too large, such as a struct in itself or an array of 0 |
| `MOA3015` | `break` or `continue` outside a loop |
| `MOA4001` | A module, function or event the table does not have |
| `MOA4002` | A module the package does not request |
| `MOA4003` | A version the host does not offer |
| `MOA4004` | A handler with other parameter types than its event |
| `MOA4005` | A manifest, a host table or a host setting that is not valid |
| `MOA4006` | Two used modules that declare one event |
| `MOA6001` | Fuel spent |
| `MOA6002` | An index outside the array |
| `MOA6003` | A division by zero or past the range |
| `MOA6004` | Too many commands |
| `MOA6005` | A dead handle or a failed host function |
| `MOA6006` | A module of another compiler that broke its own bounds |

## Phase one: core language

Each step ends when its proof is green in CI.

| Step | Holds | Proof |
| --- | --- | --- |
| 1 | Repository, these pages as public pages, the case format | The grammar parses each example of the pages |
| 2 | Lexer, parser, AST | `Accept` and `Reject` cases of families 1 and 2 |
| 3 | Type checker, capability table | Cases of families 3 and 4 |
| 4 | Wasm emitter, verifier, fuel | `Run` and `Fault` cases on Wasmtime |
| 5 | Reload and migration | `Reload` cases |
| 6 | Release backends | All `Run` and `Fault` cases with equal bits on x86-64 and arm64 |
| 7 | Extension version one | The list at the end of [MoaEditor.md](MoaEditor.md) |
| 8 | The elevator in a sample host | A recording of an edit that takes effect while the lift moves |

Phase one is done when all steps are green and the bench has published reload time and speed of our own scripts.

## Phase two: compilable rules

Phase two starts after phase one is done. It adds `rule` as a new kind of declaration. A rule states a condition over plain facts and a verdict. MoEcosystem can then compile a written specification and run it, without a second engine.

This sketch shows the direction. It is not part of the grammar:

```text
rule DocsStayShort(file: DocFile) {
    when file.extension == "md"
    require file.lines <= 150
    message "Split the page by topic."
}
```

- A rule is pure. It has no state, no `self` and no commands. It MAY use queries.
- A rule compiles to one Wasm function in the same module form, with the same fuel, faults and tiers.
- A verdict is `Pass`, `Fail` or `NotApplicable`. A fault is never a pass.
- The verdict names the rule, the source line and the facts that decided it.
- `rule`, `when`, `require` and `message` act as keywords inside the new declaration only, so each phase one file stays valid.
- Text fields need string comparison, which phase one does not have. Phase two specifies it first.

Phase two needs its own signed-off design before its grammar enters [MoaGrammar.md](MoaGrammar.md).

## Open points

- The publisher id of the extension.
- Sharing source between `.moa` files. Phase one compiles each file alone.
- Player made scripts in a released game. They need a sandboxed tier on the player's machine, and native artifacts from players stay refused.
- Reload in a networked match. Phase one refuses it.
