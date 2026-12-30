# MoA (Modular Assembly)

MoA is a small, sandboxed language for game behavior. It is designed so that a saved `.moa` file changes a running game at the next tick, and the same file compiles to native code for a release.

Status: designed and signed off, not built. This repository holds the specification and prototype scripts. No compiler, runtime or extension exists.

## Check

`ci/build` checks the size of every Markdown page and every link between pages.

## Specification

Start at [LiveScriptLanguage.md](docs/specification/LiveScriptLanguage.md). It links the grammar, semantics, compiler, sandbox, hot reload, editor and conformance pages.

## Prototypes

`prototypes/` holds six behaviors: weapon, pickup, boss, trigger, lift and teleporter. [MoaPrototypes.md](docs/MoaPrototypes.md) says how they were checked and where the specification needs work.
