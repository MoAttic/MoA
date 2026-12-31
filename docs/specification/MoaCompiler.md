# MoA compiler

One frontend turns a `.moa` file into one WebAssembly module. Two tiers run that same module. [LiveScriptLanguage.md](LiveScriptLanguage.md) is the entry page.

## Pipeline

1. Lex and parse into an AST that keeps every token and its range, also for a file with errors.
2. Bind names against the file and the capability table.
3. Check types, returns, recursion, `match` coverage and constant indexes.
4. Assign the state layout and the fuel charges.
5. Emit Wasm, the layout record and the source map.
6. Validate the module again with the verifier below. A failure here is a compiler bug and stops the build.

The editor stops after step 4. A file with an error never reaches step 5. The same source, capability table and compiler version MUST give the same bytes on every machine.

## Module contract

A module uses the WebAssembly 2.0 core without SIMD, reference types, tables, `memory.grow` and a start function. The verifier refuses a module that has one of these, and it refuses threads, relaxed SIMD and every WASI import.

| Part | Rule |
| --- | --- |
| Imports | Functions of the capability table alone, such as `engine::sound@1` `play` |
| Memory | One, exported as `memory`, with its minimum equal to its maximum |
| `moa.fuel` | Exported mutable `i64`. The host sets it before each call |
| `moa.fault` | Exported mutable `i32`. Holds the fault number when the module traps |
| Handlers | Exported as `Elevator.on_touch`. The first parameter is the entity |
| Migrations | Exported as `Elevator.migrate_0`, counted in source order |
| `moa.layout` | Custom section. Entities, state fields, types, offsets, enum variants |
| `moa.imports` | Custom section. Each import with its version, signature and cost |
| `moa.lines` | Custom section. Code offsets to source lines |

- `Entity` is an `i64`. `bool` and integers up to 32 bits are an `i32`. A `str` argument is an address and a byte count. A struct argument is the address of a copy. A struct result goes to an address that the module passes last.
- The compiler emits its own index and division checks. They set `moa.fault` and run `unreachable`, so both tiers report the same code.

[MoaModule.md](MoaModule.md) gives the bytes of the custom sections and the instructions a module may use.

## What a handler becomes

This is the `touch` handler of the elevator with a cost of 4 for each host function. The state record starts at 1024 and `phase` is its byte 20.

```wat
(module
  (import "engine::entity@1" "is_player" (func $is_player (param i64) (result i32)))
  (import "engine::entity@1" "move_z" (func $move_z (param i64 f32 f32)))
  (import "engine::sound@1" "play" (func $play (param i64 i32 i32)))
  (memory (export "memory") 1 1)
  (global $fuel (export "moa.fuel") (mut i64) (i64.const 0))
  (global $fault (export "moa.fault") (mut i32) (i32.const 0))
  (data (i32.const 2048) "lift_move")
  (func $burn (param $cost i64)
    (global.set $fuel (i64.sub (global.get $fuel) (local.get $cost)))
    (if (i64.lt_s (global.get $fuel) (i64.const 0))
      (then (global.set $fault (i32.const 6001)) (unreachable))))
  (func (export "Elevator.on_touch") (param $self i64) (param $actor i64)
    (call $burn (i64.const 2))
    (if (i32.eqz (i32.load8_u offset=20 (i32.const 1024)))
      (then
        (call $burn (i64.const 4))
        (if (call $is_player (local.get $actor))
          (then
            (call $burn (i64.const 11))
            (i32.store8 offset=20 (i32.const 1024) (i32.const 1))
            (call $play (local.get $self) (i32.const 2048) (i32.const 9))
            (call $move_z (local.get $self)
              (f32.load offset=4 (i32.const 1024))
              (f32.load offset=8 (i32.const 1024)))))))))
```

## Interpreter

- `runtime/` runs the same module without a code generator. It has no third party code and needs no executable memory, so it runs on every target.
- It is the engine there is today. Wasmtime and the release backends below are not built.

## Dev tier

- Wasmtime compiles the module with Cranelift inside the running host.
- Compiling runs on a worker thread. The simulation thread does the swap alone, see [MoaHotReload.md](MoaHotReload.md).
- `consume_fuel` and `epoch_interruption` of Wasmtime stay off. The module counts its own fuel, and an epoch is wall time, which is not deterministic.
- The goal is under 10 ms from the received module to a module that is ready to swap, for a script of 1000 lines. The bench of the suite measures it.

## Release tier

A release build takes the verified `.wasm` files, never a fresh parse. The project names one backend for each target. A target with none is an error.

| Backend | Makes | Use |
| --- | --- | --- |
| `object` | A native object by LLVM, linked into the game | Every target, and the only choice where a program may not map executable memory |
| `wamr-aot` | An AOT file by `wamrc`, loaded by WAMR | Targets that allow executable memory |

- `wamrc` writes both forms, by `--format=object` and `--format=aot`.
- An optimizer MUST keep the bits of the language. Fast math and fused multiply and add stay off.
- Memory bounds checks and the stack check stay on.
- A native artifact is not sandboxed by itself. Its safety comes from the compiler that made it. A host MUST NOT load a native artifact from a player, a mod or the network.
- A game build records the digest of each `.wasm` beside the native artifact made from it. A host refuses a pair that does not match.

## Why the compiler counts fuel

Wasmtime can count fuel, and WAMR counts instructions in its interpreters only, not in AOT code. Fuel of a runtime would thus differ between the tiers. Charges in the module itself give one count everywhere.

## Same bits in both tiers

- Wasm fixes integer and float results except the bits of a NaN. The compiler makes a NaN canonical before it goes into state or to a host function. It skips values that are canonical already.
- The language has no operation that shows the sign or the bits of a NaN.
- The suite runs each case in both tiers and compares state, commands, fuel and faults byte by byte.

## Speed

The design page quotes published numbers for 2026: Cranelift code runs at 70 to 85 percent of native C and compiles about ten times faster than LLVM. These are not measurements of MoA. A public page MUST NOT state a speed of MoA before the bench has measured it.

## Command line

`moa check` and `moa build` exist. The other commands are planned.

| Command | Result |
| --- | --- |
| `moa check <file> [--json]` | Diagnostics as text or JSON |
| `moa build <package> --out <folder> [--json]` | One verified `.wasm` for each source file |
| `moa release <package> --target <name>` | Native artifacts of the named target |
| `moa watch <package>` | Compiles on save and sends to the running host |
| `moa lsp` | The language server on standard input and output |
| `moa test <suite>` | Runs conformance cases |

Exit status 0 means no error, 1 a diagnostic and 2 a wrong command line or an unreadable file.

## Sources

- Wasmtime: `Config` in the API docs and the page on deterministic execution.
- WAMR: `doc/build_wasm_app.md` for `wamrc` and `doc/build_wamr.md` for instruction metering.
