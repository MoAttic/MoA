# MoA hot reload

A saved file replaces its running module between two ticks. Entities keep their state. [LiveScriptLanguage.md](LiveScriptLanguage.md) is the entry page.

## Why it is safe

State lives in tables of the host and not in the module, see [MoaSandbox.md](MoaSandbox.md). A module holds no pointer into the world and the world holds none into a module. Replacing code therefore leaves nothing dangling.

## Steps of a reload

1. The file is saved. The compiler checks it and emits a module. An error stops here and shows in the editor.
2. The compiler sends the module to the host over the reload endpoint of [MoaEditor.md](MoaEditor.md).
3. A worker thread verifies the module, checks its requests and limits, and compiles it with Cranelift.
4. At the next tick boundary the host plans the migration of every entity of that module into a second table.
5. The host runs the matching `migrate` blocks on the second table.
6. The host swaps the module and the table in one step. The next tick runs the new code.
7. The host frees the old module and table and reports the result.

A failure in steps 3 to 5 discards the new module and the second table. The old module continues with its state unchanged. Entities never run mixed versions of one file.

A tick boundary is the point after all events of one tick are delivered and before the first event of the next. No handler is active and no event waits there.

When a second save arrives before the swap, the host drops the older module and takes the newer one.

## Automatic rules

The host compares the layout of the running module with the new one. Fields match by name.

| Old field | New field | Result |
| --- | --- | --- |
| Same type | Same type | Value kept |
| Integer or `f32` | A type that holds every old value | Value converted |
| Enum | Enum that has a variant of the same name | Variant kept by name |
| Struct or array | The same shape, field by field | Value kept, and an enum in it by name |
| None | Any | The initializer of the source |
| Any | None | Left over |
| Any | Any other type | Left over, and the new field is unset |

- Order in the source does not matter. A moved field keeps its value.
- A changed initializer does not change a live entity. It applies to entities attached later.
- An enum value whose variant is gone is left over for that entity. In a struct or an array it leaves the whole field over.
- The same shape means the same field names, types and counts in the same order. Names of enums and structs do not count.

## Migrate blocks

A `migrate` block takes left over fields. Its parameters give their old names and types. This part of a new elevator renames `timer_s` and turns the number `phase` into an enum. The other fields and the handlers are left out here:

```moa
enum Phase: u8 { Down, Rising, Waiting, Falling }

entity Elevator {
    state {
        phase: Phase = Phase::Down
        wait_s: f32 = 0.0
    }

    migrate(timer_s: f32) {
        self.wait_s = timer_s
    }

    migrate(phase: u8) {
        match phase {
            1 { self.phase = Phase::Rising }
            2 { self.phase = Phase::Waiting }
            3 { self.phase = Phase::Falling }
            else { self.phase = Phase::Down }
        }
    }
}
```

- A parameter matches a left over field of the same name and type. An enum also matches its integer type.
- A block runs when all its parameters match. It takes these fields, so no later block gets them.
- Blocks are tried once each, in source order.
- A parameter MAY have the name of a state field. The field is always written with `self`, so the two do not clash.
- A block reads and writes `self` fields. It MUST NOT call a host function, so it cannot touch the world.
- A block that reads an unset field finds its initializer.
- An assignment counts when it writes the whole field with `=` in the block itself. One in a function that the block calls does not count.
- A block has the fuel of one event. A fault refuses the reload.
- A block stays harmless once no layout with the old fields is left. Delete it after the last save file that needs it.

## Refusals

The host refuses a reload in these cases and keeps the old module:

| Code | Cause |
| --- | --- |
| `MOA5001` | A new field is unset, since the type changed and no block assigns it on every path |
| `MOA5002` | A `migrate` block faulted |
| `MOA5003` | Live entities use an `entity` that the new file does not have |
| `MOA5004` | The module asks for a grant or passes a limit of the host |
| `MOA5005` | The verifier refused the module |
| `MOA5006` | The host is in a networked match or plays a replay |

A module that does not fit the host table is refused with the code of a load, such as `MOA4003`. A reload while a handler runs is refused with `MOA4005`.

A field that is left over at the end and has no new field of its name is dropped. The report names each dropped field and the number of entities, so a renamed field without a block shows at once.

## Faulted entities

A swap gives every entity of the module a new start for events. An entity that had faulted keeps its last good state and runs the new code from the next tick.

## Saves and replays

- A save holds each state record together with its layout. A load applies the same rules and the same blocks as a reload.
- Release builds hold no reload endpoint. They keep the migration for saves.
- A swap changes the simulation, so a host that records inputs MUST record the tick and the digest of the new module. MoTech refuses a reload in a networked match and in a replay in phase one.
- A rollback MUST NOT cross a swap.

## Report

Each reload ends in one record for the editor and the log:

```json
{
  "schema": "moa.reload/1",
  "file": "elevator.moa",
  "module": "sha256:<digest>",
  "result": "Swapped",
  "tick": 18204,
  "entities": 12,
  "dropped": [{ "entity": "Elevator", "field": "cooldown_s", "count": 12 }],
  "timings_us": { "verify": 0, "compile": 0, "migrate": 0, "swap": 0 },
  "diagnostics": []
}
```

`result` is `Swapped`, `Refused` or `Replaced`. `Replaced` means a newer save took its place. The timings hold measured microseconds.

`moa_module_reload` in [moa.h](../../runtime/include/moa.h) does steps 3 to 7 in one call at a tick boundary and gives this record as a C struct. The host adds the name of the file. The interpreter compiles nothing, so `compile` is 0. A host that drops a save which still waits writes the `Replaced` record itself.
