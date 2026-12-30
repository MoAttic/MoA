# Runtime

This folder is for the code that a host links to run MoA modules: the sandbox, the state tables and hot reload. It holds no code yet.

- [MoaSandbox.md](../docs/specification/MoaSandbox.md) defines the host table, the limits and fuel.
- [MoaHotReload.md](../docs/specification/MoaHotReload.md) defines the swap and the state migration.

## Boundary

- It takes verified Wasm modules and never reads `.moa` source.
- It does not use `compiler/`. A release game links it without a compiler.
- It names no game and no engine. A host brings its functions and events in `moa.capabilities.json`.
