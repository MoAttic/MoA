<p align="center"><a href="https://github.com/MoAttic/CakeUnbake">unbake</a> | <a href="https://github.com/MoAttic/MoTech">motech</a> | <a href="https://github.com/MoAttic/Shimmy">shimmy</a> | <a href="https://github.com/MoAttic/MoA"><b>moa</b></a></p>

# MoA

MoA is a small, sandboxed language for game behavior. It is designed so that a saved `.moa` file changes a running game at the next tick, and the same file compiles to native code for a release.

Status: designed and signed off, core not built. This repository holds the specification, example scripts and a first Visual Studio Code extension that colors `.moa` files. No compiler or runtime exists.

## Layout

- `compiler/`: the MoA core. [Boundary only](compiler/README.md).
- `runtime/`: sandbox and hot reload for a host. [Boundary only](runtime/README.md).
- `editors/vscode/`: the [Visual Studio Code extension](editors/vscode/README.md).
- `schemas/`: JSON schemas of the shared formats.
- `prototypes/`: weapon, pickup, boss, trigger, lift and teleporter. [MoaPrototypes.md](docs/MoaPrototypes.md) says how they were checked and where the specification needs work.
- `docs/`, `tests/`, `tools/` and `ci/`: pages, tests and the build.

[Layout.md](docs/Layout.md) gives the purpose of each folder and which part may use which.

## Specification

Start at [LiveScriptLanguage.md](docs/specification/LiveScriptLanguage.md). It links the grammar, semantics, compiler, sandbox, hot reload, editor and conformance pages.

## Check

`ci/build` lints every file, builds the grammar program and the extension, and runs all tests. The extension lands in `build/vscode`.
