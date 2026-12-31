# Runtime

This folder is the C library that a host links to run MoA modules. It holds an interpreter, the sandbox, the state of each entity and hot reload. It has no third party code.

- [moa.h](include/moa.h) is the whole interface, for C and C++.
- [MoaSandbox.md](../docs/specification/MoaSandbox.md) defines the host table, the limits and fuel.
- [MoaModule.md](../docs/specification/MoaModule.md) defines the modules it takes.
- [MoaHotReload.md](../docs/specification/MoaHotReload.md) defines what a reload keeps and when it is refused.

## Link it

```cmake
add_subdirectory(MoA)
target_link_libraries(game PRIVATE moa_runtime)
```

It needs a C23 compiler, a little endian machine and IEEE 754 floats. Fast math is refused.

## Host

```c
MoaHost host = {.user = &game, .alive = is_alive, .report = log_fault,
                .limits = {.memory_pages = 1, .state_bytes = 256, .stack_bytes = 4096,
                           .commands_per_event = 32, .fuel_per_event = 2000, .steps_per_event = 100000}};
MoaError error;
MoaRuntime *runtime = moa_runtime_new(&host, table, table_size, &error);
moa_bind_query(runtime, "engine::entity@1", "at_goal", at_goal, &game, &error);
moa_bind_command(runtime, "engine::sound@1", "play", play_sound, &game, &error);

const char *grants[] = {"engine::entity@1", "engine::sound@1"};
MoaModule *lift = moa_module_load(runtime, wasm, wasm_size, grants, 2, &error);
moa_attach(lift, "Lift", entity, &error);

MoaValue dt = moa_f32(1.0f / 60.0f);
moa_send_all(runtime, moa_event(runtime, "engine::entity@1", "tick"), &dt, 1);
```

[level_test.c](../tests/level_test.c) is a whole host with a trigger zone, a lift and a weapon.

## Reload

```c
MoaReload report = moa_module_reload(lift, wasm, wasm_size, grants, 2, MOA_SESSION_LOCAL);
if (report.result == MOA_REFUSED) {
    log_refusal(report.error.code, report.error.text, report.line);
}
```

Call it between two ticks. The module and its instances keep their pointers, and a refusal changes nothing. A host in a networked match or a replay says so in the last argument and gets `MOA5006`.

## Rules for a host

- A query answers at once and changes nothing. A command runs after its handler ended without a fault.
- No handler runs inside another. A command that causes an event keeps it, and the host sends it later. `moa_send` gives `MOA_BUSY` meanwhile.
- A command may attach and detach instances.
- A faulted instance keeps its last good state and gets no event. `moa_state_restore` starts it again.
- `moa_state` gives the bytes for a state hash, a save or a rollback. Unused bytes are 0.

## Same results everywhere

A NaN is always the canonical one, no multiply is fused with an add, and rounding does not follow the mode of the thread. Memory goes back to its first bytes after each handler, so a module keeps nothing outside its state.
