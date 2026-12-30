# MoC (Modular C)

MoC is a small, sandboxed language for game behavior. A saved `.moc` file changes a running game at the next tick. The same file compiles to native code for a release.

Status: designed and signed off, not built. No compiler, runtime or extension exists. MUST, MUST NOT and MAY have their RFC 2119 meaning on every MoC page.

## Pages

- [MocGrammar.md](MocGrammar.md): tokens, line ends and the full EBNF grammar.
- [MocSemantics.md](MocSemantics.md): types, conversions, evaluation, entities, faults.
- [MocCompiler.md](MocCompiler.md): the shared frontend, the Wasm module, the dev tier and the release tier.
- [MocSandbox.md](MocSandbox.md): the capability table, limits, fuel and what a host owes a script.
- [MocHotReload.md](MocHotReload.md): the swap at a tick boundary and the state migration rules.
- [MocEditor.md](MocEditor.md): version one of the Visual Studio Code extension.
- [MocConformance.md](MocConformance.md): the test suite, the diagnostic codes, phase one and phase two.

## Signed-off decisions

1. Mo stands for Modular, in MoTech (Modular Tech) and MoC (Modular C).
2. The package is MoC, with the series token `moc` and the file extension `.moc`. It is the fourth standalone public framework package.
3. Every compile goes through a WebAssembly core. Wasmtime with Cranelift runs it in live development. LLVM or WAMR AOT builds it for release.
4. Version one of the Visual Studio Code extension uses one shared compiler LSP with semantic colors, live diagnostics, an interactive AST inspector and live reload status.
5. Phase one ships the core language, the EBNF grammar and the conformance suite. Phase two adds compilable `rule` blocks.
6. MoC stays apart from every game during design and bring-up.

The pages also hold choices the design left to the specification, such as line ends, migration blocks and fuel costs. [MocConformance.md](MocConformance.md) lists the open points.

## Parts

| Part | Holds | Used by |
| --- | --- | --- |
| LanguageSpec | These pages and the conformance suite | Every other part |
| LanguageFrontend | Lexer, parser, AST, type checker, safety verifier, Wasm emitter | Editor, runtime, backend |
| LanguageRuntime | Wasmtime host, tick boundary swap, state migration | A host in development |
| LanguageBackend | LLVM or WAMR AOT build of the same Wasm | A host in release |
| LanguageSandbox | Capability table, limits, fault records | Runtime and backend |
| LanguageEditor | Visual Studio Code extension and LSP client | People who write `.moc` |

There is one frontend. No part has a second parser, a second type checker or a second list of keywords.

## A complete script

This elevator goes up when a player touches it, waits, and goes down.

```moc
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

[MocCompiler.md](MocCompiler.md) shows the Wasm that the `touch` handler becomes.

## Principles

- The host owns every lasting value. A script holds no pointer and no global variable.
- A handler finishes and takes effect, or it faults and changes nothing.
- The same script, state and events give the same bits in both tiers and on every CPU.
- A script reaches the outside through named host functions only.
- Nothing is filled in silently. A missing initializer, limit, grant or version is an error with a code.

## Boundary

- MoC holds no name, number or feature of a game. A host brings its functions and events as data in a capability table.
- MoC does not depend on MoTech. MoTech reaches MoC through a plugin in its own folder under `plugins/`, as it reaches Jolt, so the engine core keeps zero third party dependencies.
- MoEcosystem is a later host. It runs phase two rules and needs no game engine.

## Related

- Design: MoAttic/LiveScriptLanguage on architect.
- `Tenets.md` and `Rules/Engine.md` in the MoAttic/MoTech documentation hold the MoTech side of the boundary.
