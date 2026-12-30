# Repository layout

Each folder at the top has one purpose. `ci/build` fails when a folder is missing from this table.

| Folder | Holds | State |
| --- | --- | --- |
| `compiler/` | The MoA core: frontend, Wasm emitter, verifier, release backends and the `moa` command | Boundary only, no code |
| `runtime/` | What a host links: sandbox, state tables, hot reload | Boundary only, no code |
| `editors/` | One folder for each editor. `vscode/` is the Visual Studio Code extension | Colors, editing rules, JSON checks |
| `schemas/` | JSON Schema files of the formats the parts share | Package, host table, `Run` case |
| `prototypes/` | The examples: one MoA package of eight scripts, each with its expected case | Complete |
| `tests/` | Unit tests of the grammar program and of the check rules | Running in `ci/build` |
| `tools/` | Programs of the build: lint, grammar, extension build, checks of the examples and the extension | Running in `ci/build` |
| `docs/` | This page, the notes on the examples, `specification/` and the README pictures in `assets/` | Complete for phase one |
| `ci/` | The one entry of the build, and the blocks that `sh ci/render` makes the GitHub workflow from | Running |
| `.github/` | The workflow that runs `ci/build` on every push to GitHub | Running |

## Who may use whom

- `compiler/` and `runtime/` do not use each other. They meet in the Wasm module contract and in `schemas/`.
- `editors/` starts `moa lsp` and uses nothing else of the compiler. It holds no parser and no list of words.
- `tools/` and `tests/` never ship. No product folder uses them.
- `prototypes/` holds no name or value of a game.

## Checks

`ci/build` runs three steps. Its first lines name the programs it needs. It uses no network and writes to `build/` alone.

| Step | Core | Extension |
| --- | --- | --- |
| Lint | Page size, links, this layout, JSON, C format, clang-tidy, Bash syntax | The same rules |
| Build | `moa_grammar`, which runs the grammar page. The compiler joins when it exists | `build/vscode`, with colors made from [MoaGrammar.md](specification/MoaGrammar.md) and the JSON schemas |
| Test | The EBNF of the grammar page runs over every example script and refuses known mistakes. Manifests, host tables and cases agree | Colors agree with the tokens of the grammar page. Every contributed file is there |

`moa_grammar` says only if a text is in the grammar. It is not a second frontend and goes when `moa check` can do its work. It is written in C23, which decides nothing about the language of the compiler.

## Where new work goes

- The conformance suite of [MoaConformance.md](specification/MoaConformance.md) goes to `tests/conformance/`, with one folder for each page of the specification.
- Unit tests of the compiler and the runtime stand beside their code.
- Another editor gets its own folder in `editors/`.
