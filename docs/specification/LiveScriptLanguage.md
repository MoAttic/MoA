# MoA

MoA is a small, sandboxed language for game behavior. A saved `.moa` file changes a running game at the next tick. The same file compiles to native code for a release.

Status: the compiler makes Wasm modules and the C runtime runs them. Hot reload, the release backends and the language server are not built. The extension colors files and checks package files. MUST, MUST NOT and MAY have their RFC 2119 meaning on every MoA page.

## Pages

- [MoaGrammar.md](MoaGrammar.md): tokens, line ends and the full EBNF grammar.
- [MoaSemantics.md](MoaSemantics.md): types, conversions, evaluation, entities, faults.
- [MoaCompiler.md](MoaCompiler.md): the shared frontend, the Wasm module, the dev tier and the release tier.
- [MoaModule.md](MoaModule.md): the sections and instructions of a module.
- [MoaSandbox.md](MoaSandbox.md): the capability table, limits, fuel and what a host owes a script.
- [MoaHotReload.md](MoaHotReload.md): the swap at a tick boundary and the state migration rules.
- [MoaEditor.md](MoaEditor.md): version one of the Visual Studio Code extension.
- [MoaConformance.md](MoaConformance.md): the test suite, the diagnostic codes, phase one and phase two.

## Signed-off decisions

1. Mo stands for Modular, as in MoTech (Modular Tech).
2. The package is MoA, with the series token `moa` and the file extension `.moa`. It is the fourth standalone public framework package.
3. Every compile goes through a WebAssembly core. Wasmtime with Cranelift runs it in live development. LLVM or WAMR AOT builds it for release.
4. Version one of the Visual Studio Code extension uses one shared compiler LSP with semantic colors, live diagnostics, an interactive AST inspector and live reload status.
5. Phase one ships the core language, the EBNF grammar and the conformance suite. Phase two adds compilable `rule` blocks.
6. MoA stays apart from every game during design and bring-up.

The pages also hold choices the design left to the specification, such as line ends, migration blocks and fuel costs. [MoaConformance.md](MoaConformance.md) lists the open points.

## Parts

| Part | Folder | Holds | Used by |
| --- | --- | --- | --- |
| LanguageSpec | `docs/specification/`, `schemas/`, `tests/` | These pages and the conformance suite | Every other part |
| LanguageContract | `contract/` | Host table, types, module reader and verifier | Frontend and runtime |
| LanguageFrontend | `compiler/` | Lexer, parser, AST, type checker, Wasm emitter | Editor, runtime, backend |
| LanguageRuntime | `runtime/` | Interpreter, state of entities. Later the swap and the state migration | A host |
| LanguageBackend | `compiler/` | LLVM or WAMR AOT build of the same Wasm | A host in release |
| LanguageSandbox | `runtime/` | Capability table, limits, fault records | Runtime and backend |
| LanguageEditor | `editors/vscode/` | Visual Studio Code extension and LSP client | People who write `.moa` |

[Layout.md](../Layout.md) says which folder may use which. There is one frontend. No part has a second parser, a second type checker or a second list of keywords.

## A complete script

This elevator goes up when a player touches it, waits, and goes down.

```moa
use engine::entity
use engine::sound

entity Elevator {
    state {
        z_low: f32 = 0.0
        z_high: f32 = 4.0
        speed: f32 = 2.5
        cooldown_s: f32 = 2.0
        timer_s: f32 = 0.0
        phase: u8 = 0
    }

    on touch(actor: Entity) {
        if self.phase == 0 && entity::is_player(actor) {
            self.phase = 1
            sound::play(self, "lift_move")
            entity::move_z(self, self.z_high, self.speed)
        }
    }

    on tick(dt: f32) {
        if self.phase == 1 && entity::at_goal(self) {
            self.phase = 2
            self.timer_s = self.cooldown_s
        } else if self.phase == 2 {
            self.timer_s -= dt
            if self.timer_s <= 0.0 {
                self.phase = 3
                sound::play(self, "lift_move")
                entity::move_z(self, self.z_low, self.speed)
            }
        } else if self.phase == 3 && entity::at_goal(self) {
            self.phase = 0
        }
    }
}
```

[MoaCompiler.md](MoaCompiler.md) shows the Wasm that the `touch` handler becomes.

## Principles

- The host owns every lasting value. A script holds no pointer and no global variable.
- A handler finishes and takes effect, or it faults and changes nothing.
- The same script, state and events give the same bits in both tiers and on every CPU.
- A script reaches the outside through named host functions only.
- Nothing is filled in silently. A missing initializer, limit, grant or version is an error with a code.

## Boundary

- MoA holds no name, number or feature of a game. A host brings its functions and events as data in a capability table.
- The language has no word of a genre. Ammunition, health, a boss or a lap is a function, a struct or an event of a module that a host offers.
- MoA does not depend on MoTech. MoTech reaches MoA through a plugin in its own folder under `plugins/`, as it reaches Jolt, so the engine core keeps zero third party dependencies.
- MoEcosystem is a later host. It runs phase two rules and needs no game engine.

## Related

- Design: MoAttic/LiveScriptLanguage on architect.
- `Tenets.md` and `Rules/Engine.md` in the MoAttic/MoTech documentation hold the MoTech side of the boundary.
