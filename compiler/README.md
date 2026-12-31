# Compiler

This folder is the MoA core: the one frontend, the Wasm emitter and the `moa` command. The language server and the release backends are not built.

- [MoaGrammar.md](../docs/specification/MoaGrammar.md) and [MoaSemantics.md](../docs/specification/MoaSemantics.md) define its input.
- [MoaCompiler.md](../docs/specification/MoaCompiler.md) and [MoaModule.md](../docs/specification/MoaModule.md) define its output.

## Commands

```sh
moa check prototypes/weapon.moa
moa build prototypes --out build/modules
```

Both read `moa.json` and `moa.capabilities.json` beside the sources. `--json` at the end prints one diagnostic for each line. The exit status is 0 without an error, 1 with a diagnostic and 2 for a wrong command line or a file that cannot be read.

A diagnostic names the place and a code of [MoaConformance.md](../docs/specification/MoaConformance.md):

```text
door.moa:7:9: MOA3001: expected f32, found i32
```

The first error of the tokens or the syntax ends the work. Errors of meaning come all at once.

## Files

- `compiler.h` is the library: `package_read`, `moa_check` and `moa_compile`.
- `lexer.c` and `parser.c` make the tokens and the syntax tree of `syntax.h`.
- `check.c`, `check_expr.c` and `check_body.c` check declarations, expressions and statements.
- `constant.c` evaluates constant expressions, with the results of the module.
- `emit.c` and `helpers.c` make instructions and count fuel.
- `write.c` lays out the memory and writes the sections of the module.
- `compile.c` and `main.c` hold the steps in order and the command.

## Boundary

- It takes source files, `moa.json` and `moa.capabilities.json` and gives diagnostics and Wasm modules.
- It uses `contract/` and not `runtime/`.
- The same source, host table and compiler version give the same bytes on every machine.
