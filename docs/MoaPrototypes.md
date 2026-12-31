# MoA prototypes

Eight behaviors test the specification, the compiler and the runtime. They stand in `prototypes/` as one package, and [weapon.moa](../prototypes/weapon.moa) is the largest. The entry page of the specification is [LiveScriptLanguage.md](specification/LiveScriptLanguage.md).

## Files

- `moa.json` and `moa.capabilities.json`: the package manifest and the host table the scripts are written against.
- `weapon.moa`: two fire modes, four triggers, magazine, reload and a shared or separate pool.
- `pickup.moa`: collect up to what the actor can hold, end a timed power, then come back or stay away.
- `boss.moa`: phases by health or by a wave of escorts, weak parts, and attacks by chance, reach or order.
- `trigger.moa`, `lift.moa` and `teleporter.moa`: a zone with signal, damage and light, a moving platform, and a powered pad.
- `order.moa`: a squad member that holds, follows or moves on an order.
- `wall.moa`: a wall that breaks under damage and uses no boss module.
- `<name>.expect.json`: one `Run` case for each script, in the form of [MoaConformance.md](specification/MoaConformance.md).

## Standing of the results

- `ci/build` compiles each script and runs its case in `runtime/`. State, commands and fuel agree. The cases came from a throwaway interpreter that was written from the pages before the compiler, so two programs give these numbers.
- `ci/build` runs the EBNF of the grammar page over each script and checks each case against the host table. An event of a case must belong to a module its script uses.
- The fuel in the cases follows the table of [MoaSandbox.md](specification/MoaSandbox.md). It gives the 17 of the elevator case. The readings of point 11 now stand on that page.

## Values

- A script holds no tuning value. The host answers a query with one struct for each weapon mode, item, phase, attack or mechanism.
- Lengths are metres, times are seconds and angles are radians. The host converts source units before a script sees them: metres are source units times the world scale of the source.
- A pack states its values in the same units, so one script serves each game.

## Who acts and what takes damage

- `entity::may_act` asks the host whether an actor may use or command a thing. A person, a bot and a vehicle pass the same check.
- `play::damage` holds the event `hit`, the command `hurt` and the query `strength`. A boss and a wall both use it.
- A mode names its mount and `weapon::fire` takes it, so a hull gun stands beside a turret gun. `MODES_MAX` sizes the magazines.
- A timed item calls `item::lend` and later `item::end_loan`. It counts the time itself and waits to come back only after the loan ends.
- The game names its orders. `squad::kind` says whether an order means hold, follow or move.

## Light

- `light::flash` names a cue. The host has an authentic form and a dynamic form of each cue.
- `light::set_group` sets the level of a group of live lights. Group 0 is static light and is refused.
- `light_group` tells a script that a group changed. The level is a value of the world and is kept under each way to show light, also when the source has no live light.
- No query tells a script how light is shown. That is a choice of one player, and state that read it would differ between two machines.

## What the pages carried

| Page | Used by the prototypes |
| --- | --- |
| LiveScriptLanguage | Host owned state, silent defaults refused |
| MoaGrammar | Line ends, `match`, `for`, named module paths, operator order |
| MoaSemantics | Enums, arrays, entity functions, early `return`, rounding of `f32` |
| MoaCompiler | Module contract, struct results of host functions |
| MoaSandbox | Table, manifest, queries, commands, fuel |
| MoaHotReload | Read only. No script has a second version yet |
| MoaEditor | Read only. The `doc` texts are written for its hover |
| MoaConformance | The `Run` form and the codes |

## Friction

Each point names the page, what happened and a proposal. No page is changed here.

### Blocks a common behavior

1. **Entity state (MoaSemantics).** Each state field needs a constant initializer, and no constant makes an `Entity`. A script therefore cannot remember a target, a rider or the last actor. The boss and the teleporter ask the host each time. Proposal: a constant `Entity::none`.
2. **Instance values (MoaSandbox).** The pages do not say how an instance gets its own values. An initializer is equal for all. The prototypes use a query with a struct. Proposal: state this as the way.
3. **Start of an entity (MoaSandbox).** No page names an event for a new entity or says if it comes again after a reload or a load. The prototypes declare `start` in the host table. Proposal: specify it, and never send it after a swap.
4. **Module structs (MoaGrammar).** `Type` takes one `Ident`, so `weapon::Mode` cannot be written. A script can hold such a value in a `let` without a type, but cannot pass it to its own function. The weapon asks for its mode again in each function. Proposal: `Type = Path`.
5. **Randomness (MoaSandbox).** A query must give one result for one world, so two rolls in one handler are equal. The boss passes a salt. Proposal: show this form on the page.
6. **Stale queries (MoaSandbox).** A query does not see a command of the same handler. A weapon that loads two modes from one pool in one handler spends the rounds twice. The weapon loads one mode at `start`. The rule stands, and a warning with an example would help.

### Leaves a reading open

7. **Struct entries (MoaSandbox).** The table shows `"structs": []` only. The keys of a struct are a guess here and in the JSON schema: `name`, `fields` and `doc`.
8. **Enums in the table (MoaSandbox).** A module cannot share an enum. The trigger kind is a bare `u8` with constants in the script.
9. **Constants in `match` (MoaSemantics).** A pattern can be a path, and no page says if the path can be a `const`. The weapon uses `if`.
10. **Literals beside an operator (MoaSemantics).** A literal takes the type its place asks for. The page does not say that the other side of `<` or the other bound of `for` asks. The interpreter reads it so.
11. **Fuel (MoaSandbox).** Three readings are open: if `else if` is a statement of its own, if binding a struct result is a copy, and what a `match` arm costs. The interpreter charges 1, 1 and 0.
12. **Fixed waits (MoaSemantics).** `timer = wait` in a handler rounds each wait up to a whole tick. A zone with a wait of 0.25 s hurt 45 times in 12 s in place of 48. Adding the wait to what is left holds the rate. Proposal: the examples show `+=`.

### Conformance form

13. **Queries of a case.** A query has one answer for each case. An answer by argument or by event cannot be written, so no case can show a second phase with other values or a pool that runs dry.
14. **One entity for each case.** A case has the name of its file, so a file has one case and one tested entity. The mechanisms are three files for this reason.
15. **State and values.** The elevator case lists two of its six fields. No text says if a missing field is unchecked. The form of an enum, a struct and an array in JSON is not given. The cases here list every field, write an enum as its number and a struct as an object.
16. **Public or private.** Step 1 of phase one asks for "these pages as public pages", and decision 2 of the entry page says "standalone public framework package". This repository is private. Step 1 cannot end as written. Proposal: "Repository, these pages, the case format", with publishing as a step of its own.

### Fit for other genres

The language needs no change for a game without a shooter in it. These points are in the host table and the scripts.

17. **No module yet** for what a radar sees or for driving.
18. **Lasting references (MoaSemantics).** A squad member cannot keep its leader, so the host keeps who it follows. This is point 1 again.

## Not covered

- `migrate` blocks and reload, both release backends and two sizes of limits.
- Damage pools that break off a part, windows in which a boss takes no damage, and a lift that is blocked.
- Aim, flight, splash and hits. The host owns them.
