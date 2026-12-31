# Repository layout

Each folder at the top has one purpose. `ci/build` fails when a folder is missing from this table.

| Folder | Holds | State |
| --- | --- | --- |
| `contract/` | What the compiler and the runtime share: host table, types, the Wasm module and its verifier | Complete for phase one |
| `compiler/` | The MoA core: frontend, Wasm emitter and the `moa` command. The release backends come later | `moa check` and `moa build` |
| `runtime/` | What a host links: interpreter, sandbox, state of entities, hot reload | Runs and swaps modules |
| `editors/` | One folder for each editor. `vscode/` is the Visual Studio Code extension | Colors, editing rules, JSON checks |
| `schemas/` | JSON Schema files of the formats the parts share | Package, host table, `Run` and `Reload` case |
| `prototypes/` | The examples: one MoA package of eight scripts, each with its expected case | Complete |
| `tests/` | Unit tests of the compiler, the runtime, the grammar program and the check rules, and `conformance/` with cases | Running in `ci/build` |
| `tools/` | Programs of the build: lint, grammar, extension build, checks of the examples and the extension | Running in `ci/build` |
| `docs/` | This page, the notes on the examples, `specification/` and the README pictures in `assets/` | Complete for phase one |
| `ci/` | The one entry of the build, and the blocks that `sh ci/render` makes the GitHub workflow from | Running |
| `.github/` | The workflow that runs `ci/build` on every push to GitHub | Running |

## Who may use whom

- `compiler/` and `runtime/` do not use each other. Both use `contract/`, which uses neither, so a released game links no compiler.
- `editors/` starts `moa lsp` and uses nothing else of the compiler. It holds no parser and no list of words.
- `tools/` and `tests/` never ship. They may use every folder and no product folder uses them.
- `prototypes/` holds no name or value of a game.

## Checks

`ci/build` runs three steps. Its first lines name the programs it needs. It uses no network and writes to `build/` alone.

| Step | Core | Extension |
| --- | --- | --- |
| Lint | Page size, links, this layout, JSON, C format, clang-tidy, Bash syntax | The same rules |
| Build | `moa`, the runtime library, the modules of `prototypes/` and `moa_grammar`, which runs the grammar page | `build/vscode`, with colors made from [MoaGrammar.md](specification/MoaGrammar.md) and the JSON schemas |
| Test | Every case compiles and runs with its state, commands and fuel. Mistakes give their codes. The EBNF of the grammar page runs over every script. Manifests, host tables and cases agree | Colors agree with the tokens of the grammar page. Every contributed file is there |

`moa_grammar` says only if a text is in the grammar. It is not a second frontend. It proves that the page and the compiler agree, and it makes the colors of the extension. All C code is C23.

## Where new work goes

- The conformance suite of [MoaConformance.md](specification/MoaConformance.md) goes to `tests/conformance/`, which is one MoA package with a case for each script. The second version of a `Reload` case stands beside it as `name.next.moa`.
- Unit tests of the compiler and the runtime go to `tests/`.
- Another editor gets its own folder in `editors/`.
