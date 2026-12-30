# MoC in Visual Studio Code

Version one of the extension has four parts: semantic colors, live diagnostics, an interactive AST inspector and live reload status. All language knowledge comes from the compiler. [LiveScriptLanguage.md](LiveScriptLanguage.md) is the entry page.

## Shape

- The extension starts `moc lsp`, the compiler of [MocCompiler.md](MocCompiler.md), and speaks LSP over standard input and output.
- The extension has no parser, type checker or keyword list of its own.
- The server keeps the AST of each open file and parses again on each change. Editor and build share the code and the diagnostics.
- One server serves one workspace. It reads `moc.json` and the capability table of each package and reads them again when they change.
- The extension ships the server for each supported platform. It refuses a server of another version and names both versions.

## Contributions

| Contribution | Content |
| --- | --- |
| Language | Id `moc`, extension `.moc` |
| Language configuration | Comments, brackets, indentation |
| TextMate grammar | Comments, strings, numbers, reserved words. Generated from the compiler |
| Semantic token scopes | A fallback for themes without semantic colors |
| JSON validation | Schemas of `moc.json` and the capability table |
| View | MoC AST in the Explorer |
| Status bar item | State of the last reload |
| Commands | Restart Server, Show AST, Reload Now, Show Last Reload |

Qt also writes generated files that end in `.moc`. A person with both adds a `files.associations` entry for the Qt folder. The extension changes no association by itself.

## Language server

| Request | Answer |
| --- | --- |
| Diagnostics | All errors of the file with code, range and fix |
| Semantic tokens | Full, range and delta |
| Hover | Type, constant value, state offset, `doc` and `cost` of a host function |
| Completion | Names in scope, host functions, events with their parameters |
| Definition and references | In the file. A host function opens its entry in the capability table |
| Document symbols | Entities, state fields, handlers, functions, types |
| Rename | Names of the file. A state field also gets a `migrate` block |
| Code action | The fix of a diagnostic that has one |

A missing `migrate` block is the usual way to lose a value, so rename of a state field writes it.

## Semantic colors

The server sends standard token types, so every theme works.

| Source | Type | Modifiers |
| --- | --- | --- |
| `entity`, `struct` and `enum` names | `class`, `struct`, `enum` | `declaration` at the declaration |
| Enum variant | `enumMember` | `readonly` |
| State field | `property` | `modification` where it is written |
| `const` and `let` names | `variable` | `readonly` |
| `var` name | `variable` | none |
| Parameter | `parameter` | `readonly` |
| Event name after `on` | `event` | `declaration` |
| Function of the file | `function`, or `method` in an entity | `declaration` at the declaration |
| Host function | `function` | `defaultLibrary` |
| Host module | `namespace` | `defaultLibrary` |

`entity`, `state`, `on` and `migrate` are `keyword` only where they start a declaration.

## Diagnostics

- The server sends diagnostics after each change. The goal is under 50 ms for a file of 1000 lines.
- The parser recovers at the next line end or closing brace, so one mistake does not hide the next.
- A message states the condition, the found value and the fix. It names no internal type.
- Codes come from [MocConformance.md](MocConformance.md) and link to their entry.
- Reload refusals and faults of the running game appear at their source line. They leave when the next swap succeeds or the file changes.

## AST inspector

The inspector is a tree view that shows the AST the compiler uses. The request is `moc/syntaxTree`. It returns nodes with an id, kind, range, children and facts.

- Selecting a node selects its source. Moving the cursor reveals the smallest node around it.
- A node shows its kind and name. Its details show the type, the constant value, the fuel charge and the state offset where they exist.
- A node with an error is marked and links to the diagnostic.
- Children load when a person opens a node. The view keeps open nodes by id through an edit.
- Copy as text gives the subtree in the form of the conformance suite, so a bug report can become a test.
- The inspector never edits the source.

## Live reload

The host opens a reload endpoint in development. It is a Unix domain socket, or a named pipe on Windows, open to the current user only. `moc.json` holds no address. The workspace setting `moc.reload.endpoint` names it.

- On save the server compiles and sends the module. `moc watch` sends the same message without an editor.
- The host answers with the record of [MocHotReload.md](MocHotReload.md). It also sends each fault.
- The first message of each side holds the protocol version, the compiler version and the digest of the capability table. A mismatch closes the connection and shows the reason.

| Status | Meaning |
| --- | --- |
| Offline | No host answers at the endpoint |
| Compiling | The saved file is in the compiler |
| Waiting | The host has the module and no tick boundary has come |
| Live | The module runs. Shows the tick, the entity count and the time |
| Refused | The old module still runs. Shows the code |
| Faulted | The module runs and at least one entity stopped. Shows the count |

A paused game stays at Waiting until it steps, since a swap needs a tick boundary.

## Trust

- In an untrusted workspace the extension colors and checks files. It does not connect to a host, and it ignores the endpoint of the workspace.
- The extension runs no program that a workspace names.
- The extension has no telemetry.

## Not in version one

Breakpoints, stepping, a formatter, an editor for state values, a web version and other editors wait for a later version. LSP keeps other editors possible without a second frontend.

## Done for version one

1. Each token type of the table has a test on a file of the suite.
2. The editor and `moc check` give equal diagnostics for each file of the suite.
3. A test selects each node kind in the tree and gets the right range.
4. A test host shows each status of the table.
5. The extension installs and works without a network.
