<p align="center"><a href="https://github.com/MoAttic/CakeUnbake">unbake</a> | <a href="https://github.com/MoAttic/MoTech">motech</a> | <a href="https://github.com/MoAttic/Shimmy">shimmy</a> | <a href="https://github.com/MoAttic/MoA"><b>moa</b></a></p>

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/moa-banner-dark.png">
    <source media="(prefers-color-scheme: light)" srcset="docs/assets/moa-banner-light.png">
    <img alt="MoA" src="docs/assets/moa-banner-light.png" width="380">
  </picture>
</p>

MoA is a small, sandboxed language for game behavior. It is designed so that a saved `.moa` file changes a running game at the next tick, and the same file compiles to native code for a release.

Status: designed and signed off, core not built. This repository holds the specification, example scripts and a first Visual Studio Code extension that colors `.moa` files. No compiler or runtime exists.

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/moa-bird-dark.png">
    <source media="(prefers-color-scheme: light)" srcset="docs/assets/moa-bird-light.png">
    <img alt="Line drawing of a moa" src="docs/assets/moa-bird-light.png" width="240">
  </picture>
</p>

## Layout

- `compiler/`: the MoA core. [Boundary only](compiler/README.md).
- `runtime/`: sandbox and hot reload for a host. [Boundary only](runtime/README.md).
- `editors/vscode/`: the [Visual Studio Code extension](editors/vscode/README.md).
- `schemas/`: JSON schemas of the shared formats.
- `prototypes/`: weapon, pickup, boss, trigger, lift, teleporter, squad order and breakable wall. [MoaPrototypes.md](docs/MoaPrototypes.md) says how they were checked and where the specification needs work.
- `docs/`, `tests/`, `tools/` and `ci/`: pages, tests and the build.

[Layout.md](docs/Layout.md) gives the purpose of each folder and which part may use which.

## Specification

Start at [LiveScriptLanguage.md](docs/specification/LiveScriptLanguage.md). It links the grammar, semantics, compiler, sandbox, hot reload, editor and conformance pages.

## Check

`ci/build` lints every file, builds the grammar program and the extension, and runs all tests. The extension lands in `build/vscode`.
