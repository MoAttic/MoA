# MoA semantics

This page gives the constructs of [MoaGrammar.md](MoaGrammar.md) their meaning. Codes such as `MOA3001` stand in [MoaConformance.md](MoaConformance.md).

## Types

| Type | Values | Bytes |
| --- | --- | --- |
| `bool` | `true`, `false` | 1 |
| `i8 i16 i32 i64` | signed, two's complement | 1, 2, 4, 8 |
| `u8 u16 u32 u64` | unsigned | 1, 2, 4, 8 |
| `f32 f64` | IEEE 754 binary | 4, 8 |
| `Entity` | an opaque handle of the host | 8 |
| `str` | constant UTF-8 text | none |
| `enum` | the named variants | its integer type |
| `struct` | named fields in source order | sum, with C alignment |
| `[T; N]` | N values, N a constant from 1 | N times T |

- Every value is copied on assignment. No type refers to another value.
- `str` is the type of a string literal. It is valid as a `const` and as an argument of a host function only.
- `Entity` allows `==`, `!=` and use as an argument. A script cannot make a handle or read its number.
- The type after `:` in an `enum` MUST be an integer type. Without `=` a variant is the one before it plus 1, and the first is 0. Two variants MUST NOT share a value.
- A struct MUST NOT contain itself.
- `==` and `!=` work on every type but `str`. Structs and arrays are equal when all their parts are. The other comparisons take numbers.

## Constants and conversions

- A number literal has no type of its own. It takes the type its place asks for and MUST fit it, else `MOA3002`.
- Beside an operator and in a range the other side asks for its own type. With no type asked for, an integer literal is `i32` and a float literal is `f32`.
- An integer literal never becomes a float. Write `1.0`.
- A float literal rounds to the nearest value, ties to even.
- `const` values, state initializers, array counts and variant values are constant expressions. They use literals, constants, variants, operators and struct or array values, and no call to a function.
- No value converts by itself. `as` converts between numbers and from an enum to an integer.
- Integer to a smaller integer keeps the low bits. Float to integer rounds toward zero, clamps to the range and turns NaN into 0. Integer to float rounds to nearest, ties to even.
- An integer becomes an enum through `match` only.

## Names

- `use engine::entity` binds the last name of the path. `as` binds another name.
- A function, type, constant or entity is visible in its whole file. A local is visible from the line after it to the end of its block.
- A name MUST NOT hide another name of the file, a parameter or a local. The built-in names count too.
- `let` binds a value once. `var` binds one that can change. A parameter cannot change.

Built-in functions: `sqrt`, `abs`, `floor`, `ceil`, `trunc`, `round_even`, `min`, `max` and `len`. `sqrt` and the four rounding functions take floats. `len` gives the count of an array as `i32`. Sine and other functions with no exact IEEE result come from the host.

## Evaluation

- Operands and arguments are evaluated from left to right. `&&` and `||` skip the right side when the left side decides.
- Integer `+`, `-`, `*` and unary `-` wrap at the width of the type. A shift count has the type of the shifted value and uses its low bits, as many as the width needs. `>>` keeps the sign of a signed value.
- Integer division rounds toward zero. A division by zero and the smallest value divided by `-1` fault with `MOA6003`. The smallest value `% -1` is 0.
- Float operations follow IEEE 754 with ties to even. A multiply and an add are never fused. A NaN is the canonical NaN in a state field and in an argument of a host function.
- `%` and the bit operators take integers. An index is an integer. One outside the array faults with `MOA6002`. A constant index outside the array is a compile error.
- `if` and `while` take a `bool`.
- `for i in a..b` evaluates both bounds once, runs from `a` to `b - 1` and does not run when `b <= a`. Both bounds have one integer type and `i` cannot change.
- `match` takes an integer, a `bool` or an enum. A path in a pattern names a variant. It MUST cover every value or have one `else` arm as its last arm. A value MUST NOT appear twice.

## Functions

- A function with a result MUST return on every path. The analysis treats `while` as able to end.
- A call used as a statement MUST NOT drop a result. Write `let unused = f()` to ignore one.
- Arguments of a function have no names. A struct value names every field once, in any order.
- Recursion is an error, direct or through other functions. The compiler therefore knows the deepest stack before a script runs.
- There are no closures, function values, overloads or variable argument lists.

## Entities

```moa
use engine::entity
use engine::sound

const OPEN_S: f32 = 3.0

enum Phase: u8 { Closed, Open }

entity Door {
    state {
        phase: Phase = Phase::Closed
        left_s: f32 = 0.0
        uses: [u32; 2] = [0; 2]
    }

    fn count(slot: i32) -> u32 {
        self.uses[slot] += 1
        return self.uses[slot]
    }

    on touch(actor: Entity) {
        match self.phase {
            Phase::Closed {
                if self.count(0) <= 100 {
                    self.phase = Phase::Open
                    self.left_s = OPEN_S
                    sound::play(self, "door_open")
                }
            }
            Phase::Open {}
        }
    }

    on tick(dt: f32) {
        self.left_s = max(self.left_s - dt, 0.0)
        if self.phase == Phase::Open && self.left_s == 0.0 {
            self.phase = Phase::Closed
        }
    }
}
```

- An `entity` is a behavior the host attaches to its own objects. It has at most one `state` block, which stands first.
- Every state field MUST have a type and an initializer. A `str` MUST NOT be a state field.
- `self` alone is the `Entity` handle. `self.name` is a state field and `self.name()` a function of the same entity. State of another entity cannot be read or written.
- `on` handles an event of the host. The name and the parameter types MUST match the capability table. Names of parameters are free. An entity has at most one handler for each event.
- A handler returns nothing. `return` alone ends it early.
- `migrate` is described in [MoaHotReload.md](MoaHotReload.md).
- Nothing outlives a handler except the state fields. A file has no global variable.

## Faults

A fault stops the handler at once. Then all of this holds:

1. Each state field has the value it had before the handler started.
2. No command of that handler reaches the world.
3. The host records the code, the entity, the event, the tick and the source line.
4. The entity gets no further events until a reload swaps in new code or the host attaches the behavior again.

Other entities continue. A script cannot catch a fault.
