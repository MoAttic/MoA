# MoA sandbox

A script can compute, keep state and call the host functions it was granted. This page is the contract between a script and its host. [LiveScriptLanguage.md](LiveScriptLanguage.md) is the entry page.

## What a script cannot reach

No file, network, clock, thread, environment value, process, raw address or random source exists in the language. A host MAY offer one of these as a host function. It then answers for the determinism of the result.

## Capability table

The host describes all it offers in one JSON file, `moa.capabilities.json`. The compiler, the editor and the runtime read this one file.

```json
{
  "schema": "moa.capabilities/1",
  "modules": [
    {
      "name": "engine::entity",
      "version": 1,
      "structs": [],
      "functions": [
        { "name": "is_player", "kind": "Query", "cost": 4, "accepts_dead": false,
          "params": [["target", "Entity"]], "returns": "bool",
          "doc": "True when a person controls the target." },
        { "name": "move_z", "kind": "Command", "cost": 4, "accepts_dead": false,
          "params": [["target", "Entity"], ["goal", "f32"], ["speed", "f32"]],
          "returns": null,
          "doc": "Moves the target to a height at a speed." }
      ],
      "events": [
        { "name": "touch", "params": [["actor", "Entity"]], "doc": "Something touched the entity." },
        { "name": "tick", "params": [["dt", "f32"]], "doc": "One fixed simulation step in seconds." }
      ]
    }
  ]
}
```

- Every key shown is required. An unknown key or schema is refused.
- `structs` lists plain structs that a module shares with scripts. Function parameters are numbers, `bool`, `Entity`, `str` and these structs.
- An event reaches a script that uses the module which declares it. Two used modules MUST NOT declare the same event name.
- Inside one version a module MAY only add functions and events. A changed signature, kind, cost or meaning needs a new version. A host MAY offer two versions side by side.

## Module names

- An `engine::` module serves every genre. It SHOULD NOT hold a rule of one, such as health, ammunition or a team.
- A `play::` module holds rules of one kind of game, such as weapons, mechanisms or vehicles. A host offers the ones its game needs and no others.
- An event that more than one `play::` module needs SHOULD stand in a module of its own, since a script cannot use two modules that declare it.

## Queries and commands

| Kind | Result | When it acts |
| --- | --- | --- |
| `Query` | Required | At once. It reads the world and MUST NOT change it |
| `Command` | None | After the handler ends without a fault, in call order |

A query after a command in the same handler sees the world without that command. The commands of a handler that faults are dropped. This keeps a fault free of half done work.

## Package manifest

A package is a folder with `moa.json` and its `.moa` files.

```json
{
  "schema": "moa.package/1",
  "name": "lifts",
  "version": "1.0.0",
  "requests": ["engine::entity@1", "engine::sound@1"],
  "release": { "linux-x86_64": "wamr-aot", "ios-arm64": "object" }
}
```

- `use` of a module that `requests` does not list is `MOA4002`.
- A script gets a module when the package requests it and the host grants it. The host decides per package. A request without a grant refuses the package at load and names the module.
- `use` names host modules. Sharing source between files is an open point.

## Limits

The host sets each limit. A missing limit is an error, since no value fits every host.

| Limit | Bounds | When it is passed |
| --- | --- | --- |
| `memory_pages` | Wasm pages of a module | Refused at load |
| `state_bytes` | State record of one entity | Refused at load |
| `stack_bytes` | Deepest stack, known by the compiler | Refused at load |
| `fuel_per_event` | Work of one handler, counted by the module | Fault `MOA6001` |
| `steps_per_event` | Instructions of one handler, counted by the runtime | Fault `MOA6001` |
| `commands_per_event` | Commands of one handler | Fault `MOA6004` |

One tick costs at most `fuel_per_event` times the events delivered in it. Steps bound a module of another compiler, which may not count its fuel.

## Fuel

Fuel counts work on the source, so an optimizer cannot change it.

| Work | Cost |
| --- | --- |
| Start of a handler, a migration or a MoA function | 1 |
| Each statement that runs, a block without its own cost. The `if` of `else if` is a statement and an arm of `match` is none | 1 |
| Each round of `while` or `for` | 1 |
| A copy, comparison or fill of a struct or array | 1 for each started 64 bytes. A value that goes to a local, a field, an argument or a result is one copy |
| A host function | `cost` of the capability table |

- Charges are taken together at the start of each straight run of code. A run ends at a branch, at the start and end of a loop, at the right side of `&&` and `||` and after a call of a MoA function. When a run has too little fuel, `MOA6001` is the fault and nothing of the run happens.
- Fuel below zero faults. A handler that ends with exactly zero is complete.
- Fuel left over is not saved for a later event.

## State and memory

- The host keeps one record for each entity in a table of its own, in the layout of `moa.layout`. Unused bytes are zero.
- Before a handler the host copies the record into the memory of the module. After a handler without a fault it copies the record back. After a fault it drops the copy.
- The rest of the memory holds constants and the stack. A handler never sees a value that an earlier handler left there.
- A module never receives a host address. A host function checks each address and byte count it receives against the memory.

## Handles

- An `Entity` names one object and its generation. A handle to a removed object never names a new one.
- A dead handle passed to a function with `accepts_dead` false faults with `MOA6005`. A host SHOULD offer one query that accepts a dead handle and says if the object lives.

## What a host owes

1. Deliver events in one fixed order, the same on every machine. Between entities that is the order of their ids.
2. Pass `dt` from the fixed tick rate and never from a clock.
3. Give the same query results for the same world.
4. Run no handler inside another. An event caused by a command comes after the handler.
5. Include the state table in its state hash, saves and rollback snapshots.
6. Report each fault to the editor in development and to its log always.

## MoTech as a host

- The plugin maps `MoTechTickRate` to `dt` and runs handlers inside the tick of the GameMod.
- A game brings its capability table and its values. MoTech ships generic modules for scene, physics, audio and input only.
- A pack MAY hold `.moa` and `.wasm`. MoTech packs MUST NOT hold native code, so a pack never holds a release artifact.
- Console scripts stay `.cfg` and pack data stays `.json`. MoA replaces neither.
