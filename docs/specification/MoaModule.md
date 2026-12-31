# MoA module

This page gives the bytes that a module adds to the WebAssembly format and the instructions it may use. [MoaCompiler.md](MoaCompiler.md) holds the contract of its imports, exports and memory. `contract/` reads and verifies all of it.

## Encoding

Numbers are LEB128, unsigned unless a table says signed. A text is its byte count and its UTF-8 bytes. A list is its count and its entries.

A type is one byte. `enum` and `struct` add the index of an entry in `moa.layout`. An array adds its count and the type of its element.

| Byte | Type | Byte | Type | Byte | Type |
| --- | --- | --- | --- | --- | --- |
| 0 | no result | 6 | `u8` | 12 | `Entity` |
| 1 | `bool` | 7 | `u16` | 13 | `str` |
| 2 | `i8` | 8 | `u32` | 14 | `enum` |
| 3 | `i16` | 9 | `u64` | 15 | `struct` |
| 4 | `i32` | 10 | `f32` | 16 | array |
| 5 | `i64` | 11 | `f64` | | |

## moa.layout

1. The byte 2, the version of this section.
2. The address of the state record, the address of the stack and the bytes of the deepest stack.
3. A list of types. A type uses only those before it.
   - An enum is the byte 14, its name, the byte of its integer type and a list of variants. A variant is a name and a signed value.
   - A struct is the byte 15, its name and a list of fields.
4. A list of entities. Each has its name, the list of its state fields, the bytes of a new state as a text, its handlers and its `migrate` blocks.
   - A handler is the module of the host with its version, such as `engine::entity@1`, and the event.
   - A `migrate` block is the list of its parameters, laid out as fields, and the list of the state fields it assigns on every path. Each of these is an index into the state fields, in rising order.

A field is a name, a type and an offset. The offsets follow the C alignment rule in source order. A reader refuses any other offset.

The host writes an array or a struct for a `migrate` block behind the stack and passes its address.

## moa.imports

One entry for each import, in the order of the import section: the module with its version, the function, 0 for a query or 1 for a command, the cost, the list of parameter types and the result type. A host refuses a module when an entry differs from its table.

## moa.lines

A list of pairs. The first number is the distance in bytes from the instruction of the pair before, counted from the start of the file. The second is the signed distance in lines. A line holds from its instruction to the next pair. Functions that the compiler adds stand before the first pair and have no line. A fault in one takes the line of its caller.

## Memory

| Address | Holds |
| --- | --- |
| 0 | Nothing, 1024 bytes |
| 1024 | The state record of the running entity |
| After it | Constants |
| After them | The stack |

The compiler knows every call, since recursion is an error. Each function has a fixed frame, and frames that can be active at once never overlap.

## Instructions

A module uses these alone. Every other instruction is refused.

- `unreachable`, `nop`, `block`, `loop`, `if`, `else`, `end`, `br`, `br_if`, `return`, `call`, `drop` and `select` without a type. A block has no parameter and at most one result.
- Reads and writes of locals and globals, all loads and stores, and the four constants.
- All numeric instructions but `copysign` and the reinterpretations, which show the bits of a NaN.
- `memory.copy` and `memory.fill`.

## What the verifier refuses

1. A type error by the validation rules of WebAssembly.
2. A table, a start function, a passive data segment or a memory that can grow.
3. A global other than `moa.fuel` and `moa.fault`, in this order.
4. An import that the table of the host does not have, or has with another signature, kind or cost.
5. An export that `moa.layout` does not name.
6. Recursion, more than 1024 nested calls, more than 4096 locals in a function or more than 16384 functions.
7. A file above 4 MiB.

## Steps

The runtime counts one step for each instruction that runs, and one more for each 64 bytes that `memory.copy` or `memory.fill` moves. `block`, `loop` and `end` are free, since they only mark places. The count depends on the compiler version. Fuel does not.
