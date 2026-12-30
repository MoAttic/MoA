# Compiler

This folder is for the MoA core: the one frontend, the Wasm emitter, the verifier, the release backends and the `moa` command. It holds no code yet.

- [MoaGrammar.md](../docs/specification/MoaGrammar.md) and [MoaSemantics.md](../docs/specification/MoaSemantics.md) define its input.
- [MoaCompiler.md](../docs/specification/MoaCompiler.md) defines its steps, its output and its commands.

## Boundary

- It takes source files, `moa.json` and `moa.capabilities.json` and gives diagnostics and Wasm modules.
- It does not use `runtime/`. The two share the Wasm module contract and the files in `schemas/`.
- Editors reach it through `moa lsp` only.

The language it is written in is an open point of [MoaConformance.md](../docs/specification/MoaConformance.md).
