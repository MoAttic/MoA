// Runs small scripts in the runtime: results of expressions, faults, limits, commands and refusals.
#include "compiler.h"
#include "numbers.h"

#include <moa.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char TABLE[] =
    "{\"schema\": \"moa.capabilities/1\", \"modules\": ["
    " {\"name\": \"test::run\", \"version\": 1,"
    "  \"structs\": [{\"name\": \"Pair\", \"fields\": [[\"a\", \"u8\"], [\"b\", \"f32\"]], \"doc\": \"d\"}],"
    "  \"functions\": ["
    "   {\"name\": \"twice\", \"kind\": \"Query\", \"cost\": 3, \"accepts_dead\": false,"
    "    \"params\": [[\"n\", \"i32\"]], \"returns\": \"i32\", \"doc\": \"d\"},"
    "   {\"name\": \"pair\", \"kind\": \"Query\", \"cost\": 3, \"accepts_dead\": false,"
    "    \"params\": [], \"returns\": \"Pair\", \"doc\": \"d\"},"
    "   {\"name\": \"lives\", \"kind\": \"Query\", \"cost\": 1, \"accepts_dead\": true,"
    "    \"params\": [[\"who\", \"Entity\"]], \"returns\": \"bool\", \"doc\": \"d\"},"
    "   {\"name\": \"fails\", \"kind\": \"Query\", \"cost\": 1, \"accepts_dead\": false,"
    "    \"params\": [], \"returns\": \"i32\", \"doc\": \"d\"},"
    "   {\"name\": \"note\", \"kind\": \"Command\", \"cost\": 2, \"accepts_dead\": false,"
    "    \"params\": [[\"text\", \"str\"], [\"pair\", \"Pair\"], [\"n\", \"i32\"]], \"returns\": null, \"doc\": \"d\"},"
    "   {\"name\": \"poke\", \"kind\": \"Command\", \"cost\": 2, \"accepts_dead\": false,"
    "    \"params\": [[\"who\", \"Entity\"]], \"returns\": null, \"doc\": \"d\"}],"
    "  \"events\": ["
    "   {\"name\": \"go\", \"params\": [[\"a\", \"i32\"], [\"b\", \"i32\"], [\"x\", \"f32\"]], \"doc\": \"d\"},"
    "   {\"name\": \"meet\", \"params\": [[\"who\", \"Entity\"]], \"doc\": \"d\"},"
    "   {\"name\": \"step\", \"params\": [], \"doc\": \"d\"}]}]}";

static const char MANIFEST[] = "{\"schema\": \"moa.package/1\", \"name\": \"t\", \"version\": \"1.0.0\","
                               " \"requests\": [\"test::run@1\"], \"release\": {}}";

static const char *const GRANTS[] = {"test::run@1"};

enum { DEAD = 99, MAX_LOG = 64 };

typedef struct {
    uint8_t a;
    float b;
} Pair;

typedef struct {
    int notes[MAX_LOG];
    int note_count;
    MoaEntity pokes[MAX_LOG];
    int poke_count;
    MoaFault fault;
    int fault_count;
    float pair_b;
    // What a poke does to the runtime.
    MoaRuntime *runtime;
    MoaInstance *detaches;
    MoaModule *attaches;
    MoaStatus nested;
} World;

static int failures = 0;
static bool quiet = false;

static void expect(bool holds, const char *what) {
    if (!holds && !quiet) {
        failures++;
        (void)fprintf(stderr, "runtime_test: %s\n", what);
    }
}

static bool alive(void *user, MoaEntity entity) {
    (void)user;
    return entity != DEAD;
}

static void report_fault(void *user, const MoaFault *fault) {
    World *world = user;
    world->fault = *fault;
    world->fault_count++;
}

static bool twice(void *user, const MoaValue *args, size_t count, MoaValue *result, void *bytes) {
    (void)user;
    (void)bytes;
    result->as.integer = 2 * args[count - 1].as.integer;
    return true;
}

static bool pair(void *user, const MoaValue *args, size_t count, MoaValue *result, void *bytes) {
    const World *world = user;
    (void)args;
    const Pair answer = {.a = 7, .b = world->pair_b};
    memcpy(bytes, &answer, sizeof answer);
    // The unused bytes of the answer must not reach the script.
    memset((uint8_t *)bytes + 1, 0xAA, 3);
    return count == 0 && result->size == sizeof answer;
}

static bool lives(void *user, const MoaValue *args, size_t count, MoaValue *result, void *bytes) {
    (void)bytes;
    result->as.boolean = count == 1 && alive(user, args[0].as.entity);
    return true;
}

static bool refuse(void *user, const MoaValue *args, size_t count, MoaValue *result, void *bytes) {
    (void)user;
    (void)args;
    (void)count;
    (void)bytes;
    (void)result;
    return false;
}

static void note(void *user, const MoaValue *args, size_t count) {
    World *world = user;
    Pair value = {};
    memcpy(&value, args[1].bytes, sizeof value);
    expect(count == 3 && args[0].size == 5 && memcmp(args[0].bytes, "h\xC3\xA9y\n", 5) == 0, "the text of a note");
    expect(args[1].size == sizeof value && value.a == 7 && value.b == 1.5F, "the struct of a note");
    if (world->note_count < MAX_LOG) {
        world->notes[world->note_count++] = (int)args[2].as.integer;
    }
}

static void poke(void *user, const MoaValue *args, size_t count) {
    World *world = user;
    MoaError error = {};
    if (count == 1 && world->poke_count < MAX_LOG) {
        world->pokes[world->poke_count++] = args[0].as.entity;
    }
    if (world->detaches != nullptr) {
        // Inside a command nothing may run, and an instance may go.
        world->nested = moa_send(world->detaches, moa_event(world->runtime, "test::run@1", "step"), nullptr, 0).status;
        moa_detach(world->detaches);
        world->detaches = nullptr;
    }
    if (world->attaches != nullptr) {
        expect(moa_attach(world->attaches, "T", 50, &error) != nullptr, error.text);
        world->attaches = nullptr;
    }
}

static const MoaLimits LIMITS = {.memory_pages = 2,
                                 .state_bytes = 4096,
                                 .stack_bytes = 8192,
                                 .commands_per_event = 4,
                                 .fuel_per_event = 5000,
                                 .steps_per_event = 100000};

static MoaRuntime *new_runtime(World *world, MoaLimits limits) {
    const MoaHost host = {.user = world, .alive = alive, .report = report_fault, .limits = limits};
    MoaError error = {};
    MoaRuntime *runtime = moa_runtime_new(&host, TABLE, sizeof TABLE - 1, &error);
    const char *module = GRANTS[0];
    const bool bound = runtime != nullptr && moa_bind_query(runtime, module, "twice", twice, world, &error) &&
                       moa_bind_query(runtime, module, "pair", pair, world, &error) &&
                       moa_bind_query(runtime, module, "lives", lives, world, &error) &&
                       moa_bind_query(runtime, module, "fails", refuse, world, &error) &&
                       moa_bind_command(runtime, module, "note", note, world, &error) &&
                       moa_bind_command(runtime, module, "poke", poke, world, &error);
    if (!bound) {
        (void)fprintf(stderr, "runtime_test: %s\n", error.text);
        exit(EXIT_FAILURE);
    }
    world->runtime = runtime;
    return runtime;
}

static Text compile(Arena *arena, Text source) {
    static HostTable table;
    static Package package;
    static Arena kept;
    Problem why = {};
    if (package.table == nullptr && (!table_read(&kept, text_of(TABLE), &table, &why) ||
                                     !package_read(&kept, text_of(MANIFEST), &table, &package, &why))) {
        (void)fprintf(stderr, "runtime_test: %s\n", why.text);
        exit(EXIT_FAILURE);
    }
    Diagnostics found = {};
    Text wasm = {};
    if (!moa_compile(arena, source, &package, &found, &wasm)) {
        for (size_t i = 0; i < found.count; i++) {
            (void)fprintf(stderr, "runtime_test: line %u: MOA%d %s\n%.*s\n", found.items[i].line, found.items[i].code,
                          found.items[i].text.at, (int)source.size, source.at);
        }
        exit(EXIT_FAILURE);
    }
    return wasm;
}

static MoaModule *load(MoaRuntime *runtime, Text wasm) {
    MoaError error = {};
    MoaModule *module = moa_module_load(runtime, wasm.at, wasm.size, GRANTS, 1, &error);
    if (module == nullptr) {
        (void)fprintf(stderr, "runtime_test: %s\n", error.text);
        exit(EXIT_FAILURE);
    }
    return module;
}

typedef struct {
    const char *type;
    const char *expr; // of a = 7, b = -2 and x = 2.5
    double number;
    int fault;
    bool constant; // it is also a constant expression
} Result;

static const Result RESULTS[] = {
    {"i32", "a / b", -3, 0, true},
    {"i32", "a % b", 1, 0, true},
    {"i32", "b % a", -2, 0, true},
    {"i32", "a - b * 3", 13, 0, true},
    {"i32", "a & b", 6, 0, true},
    {"i32", "a | b", -1, 0, true},
    {"i32", "a ^ b", -7, 0, true},
    {"i32", "~a", -8, 0, true},
    {"i32", "-a", -7, 0, true},
    {"i32", "a << 3", 56, 0, true},
    {"i32", "a << 33", 14, 0, true},
    {"i32", "b >> 1", -1, 0, true},
    {"i32", "2147483647 + a", -2147483642.0, 0, true},
    {"i32", "(-2147483647 - 1) % (b + 1)", 0, 0, true},
    {"i32", "[1, 2, 3][a - 5]", 3, 0, true},
    {"i32", "[a, b][1]", -2, 0, true},
    {"i32", "x as i32", 2, 0, true},
    {"i32", "-x as i32", -2, 0, true},
    {"i32", "3.0e9 as i32", 2147483647, 0, true},
    {"i32", "((x - x) / 0.0) as i32", 0, 0, true},
    {"i32", "max(a, b) - min(a, b)", 9, 0, false},
    {"i32", "abs(b)", 2, 0, false},
    {"i32", "len([a, b, 1])", 3, 0, false},
    {"i32", "run::twice(run::twice(a))", 28, 0, false},
    {"i8", "(a as i8) * 100", -68, 0, true},
    {"i8", "300 as i8", 44, 0, true},
    {"i8", "-129 as i8", 127, 0, true},
    {"i8", "-(-128)", -128, 0, true},
    {"i8", "-1000.0 as i8", -128, 0, true},
    {"i8", "1000.0 as i8", 127, 0, true},
    {"i8", "abs(-128)", -128, 0, false},
    {"i16", "(a as i16) << 13", -8192, 0, true},
    {"u8", "b as u8", 254, 0, true},
    {"u8", "(b as u8) + 3", 1, 0, true},
    {"u8", "(b as u8) >> 1", 127, 0, true},
    {"u8", "1 << (b as u8)", 64, 0, true},
    {"u8", "~(a as u8)", 248, 0, true},
    {"u8", "1000.0 as u8", 255, 0, true},
    {"u8", "-5.0 as u8", 0, 0, true},
    {"u16", "b as u16", 65534, 0, true},
    {"u32", "(b as u32) / 3", 1431655764, 0, true},
    {"u32", "(b as u32) % 5", 4, 0, true},
    {"u32", "(b as u32) >> 28", 15, 0, true},
    {"i64", "(a as i64) << 40", 7696581394432.0, 0, true},
    {"i64", "(b as i64) * 4294967296", -8589934592.0, 0, true},
    {"u64", "(b as u32) as u64", 4294967294.0, 0, true},
    {"u64", "(b as u64) >> 60", 15, 0, true},
    {"f32", "x * 2.0 - 1.0", 4, 0, true},
    {"f32", "x / 0.0", (double)INFINITY, 0, true},
    {"f32", "-(x - x) / 0.0", (double)NAN, 0, true},
    {"f32", "b as f32", -2, 0, true},
    {"f32", "16777217 as f32", 16777216, 0, true},
    {"f32", "0.1 + 0.2", (double)(0.1F + 0.2F), 0, true},
    {"f32", "min(x, -1.0)", -1, 0, false},
    {"f32", "max(x, x / 0.0)", (double)INFINITY, 0, false},
    {"f32", "min(-0.0, 0.0)", -0.0, 0, false},
    {"f32", "round_even(x)", 2, 0, false},
    {"f32", "round_even(x + 1.0)", 4, 0, false},
    {"f32", "round_even(-0.5)", -0.0, 0, false},
    {"f32", "floor(-x)", -3, 0, false},
    {"f32", "ceil(-x)", -2, 0, false},
    {"f32", "trunc(-x)", -2, 0, false},
    {"f32", "sqrt(x * 2.5)", 2.5, 0, false},
    {"f32", "abs(-x)", 2.5, 0, false},
    {"f32", "run::pair().b", 1.5, 0, false},
    {"f64", "x as f64 * 0.1", 0.25, 0, true},
    {"f64", "1.0e300 * 10.0", 1.0e300 * 10.0, 0, true},
    {"f32", "(x as f64 * 1.0e300) as f32", (double)INFINITY, 0, true},
    {"bool", "a > b && x >= 2.5", 1, 0, true},
    {"bool", "a < b || x != 2.5", 0, 0, true},
    {"bool", "b as u32 > a as u32", 1, 0, true},
    {"bool", "[a, b] == [7, -2]", 1, 0, true},
    {"bool", "[x, x - x] != [2.5, -0.0]", 0, 0, true},
    {"bool", "(x - x) / 0.0 == (x - x) / 0.0", 0, 0, true},
    {"bool", "a == 0 && a / 0 == 1", 0, 0, false},
    {"i32", "a / (a - 7)", 0, 6003, false},
    {"i32", "a % (a - 7)", 0, 6003, false},
    {"i32", "(-2147483647 - 1) / (b + 1)", 0, 6003, false},
    {"i8", "(-128) / (b as i8 + 1)", 0, 6003, false},
    {"u64", "1 / ((a - 7) as u64)", 0, 6003, false},
    {"i32", "[1, 2, 3][a]", 0, 6002, false},
    {"i32", "[1, 2, 3][b]", 0, 6002, false},
    {"i32", "[1, 2, 3][b as i64]", 0, 6002, false},
    {"i32", "run::fails()", 0, 6005, false},
};

static bool same_number(const MoaValue *value, double wanted) {
    switch (value->kind) {
    case MOA_BOOL:
        return value->as.boolean == (wanted != 0);
    case MOA_F32:
        return f32_bits(value->as.f32) == f32_bits(canonical_f32((float)wanted));
    case MOA_F64:
        return f64_bits(value->as.f64) == f64_bits(canonical_f64(wanted));
    case MOA_U8:
    case MOA_U16:
    case MOA_U32:
    case MOA_U64:
        return value->as.natural == (uint64_t)wanted;
    default:
        return value->as.integer == (int64_t)wanted;
    }
}

static const char *zero_of(const char *type) {
    if (strcmp(type, "bool") == 0) {
        return "false";
    }
    return type[0] == 'f' ? "0.0" : "0";
}

static void check_result(const Result *wanted) {
    Arena arena = {};
    World world = {.pair_b = 1.5F};
    MoaRuntime *runtime = new_runtime(&world, LIMITS);
    const Text source = text_format(&arena,
                                    "use test::run\nentity T {\nstate { r: %s = %s }\n"
                                    "on go(a: i32, b: i32, x: f32) {\nself.r = %s\n}\n}\n",
                                    wanted->type, zero_of(wanted->type), wanted->expr);
    MoaError error = {};
    MoaInstance *instance = moa_attach(load(runtime, compile(&arena, source)), "T", 1, &error);
    const MoaValue args[] = {moa_i32(7), moa_i32(-2), moa_f32(2.5F)};
    const MoaOutcome outcome = moa_send(instance, moa_event(runtime, "test::run@1", "go"), args, 3);
    MoaValue value = {};
    const bool found = moa_state_field(instance, "r", &value);
    expect(found && outcome.fault == wanted->fault && same_number(&value, wanted->number), wanted->expr);
    if (wanted->fault != 0) {
        expect(outcome.status == MOA_FAULTED && world.fault.line == 5 && moa_instance_stopped(instance), wanted->expr);
    }
    if (wanted->constant) {
        // The compiler must fold to the same bits that the module computes.
        const Text folded = text_format(&arena,
                                        "const a: i32 = 7\nconst b: i32 = -2\nconst x: f32 = 2.5\n"
                                        "entity T {\nstate { r: %s = %s }\n}\n",
                                        wanted->type, wanted->expr);
        instance = moa_attach(load(runtime, compile(&arena, folded)), "T", 2, &error);
        expect(moa_state_field(instance, "r", &value) && same_number(&value, wanted->number), "a folded constant");
    }
    moa_runtime_free(runtime);
    arena_free(&arena);
}

// Each handler step ends with self.r at 1 when all its checks held.
static const char *const PROGRAMS[] = {
    // A literal reads the old value of the place it is written to.
    "entity T {\nstate { r: i32 = 0, p: [i32; 2] = [1, 2] }\non step() {\n"
    "self.p = [self.p[1], self.p[0]]\nif self.p == [2, 1] {\nself.r = 1\n}\n}\n}\n",
    // A function that returns an array it reads from the state it is assigned to.
    "entity T {\nstate { r: i32 = 0, p: [i32; 2] = [1, 2] }\n"
    "fn turned() -> [i32; 2] {\nreturn [self.p[1], self.p[0]]\n}\n"
    "on step() {\nself.p = self.turned()\nif self.p[0] == 2 && self.p[1] == 1 {\nself.r = 1\n}\n}\n}\n",
    // Values are copied, and an argument is copied before a later one changes its source.
    "entity T {\nstate { r: i32 = 0, p: [i32; 2] = [1, 2] }\n"
    "fn spoil() -> i32 {\nself.p[0] = 50\nreturn 5\n}\n"
    "fn first(a: [i32; 2], b: i32) -> i32 {\nreturn a[0] * b\n}\n"
    "on step() {\nvar q = self.p\nq[1] = 9\nlet n = self.first(self.p, self.spoil())\n"
    "if q == [1, 9] && n == 5 && self.p == [50, 2] {\nself.r = 1\n}\n}\n}\n",
    // The left side of == keeps its value while the right side changes the state.
    "entity T {\nstate { r: i32 = 0, p: [i32; 2] = [1, 2] }\n"
    "fn spoil() -> [i32; 2] {\nself.p[0] = 50\nreturn [1, 2]\n}\n"
    "on step() {\nif self.p == self.spoil() {\nself.r = 1\n}\n}\n}\n",
    // Loops with break and continue, a range that is empty and one that counts down to nothing.
    "fn sum() -> i32 {\nvar n = 0\nfor i in 0..10 {\nif i == 3 {\ncontinue\n}\nif i == 6 {\nbreak\n}\nn += i\n}\n"
    "for i in 5..5 {\nn += 100\n}\nfor i in 5..-5 {\nn += 100\n}\nvar k = 0\n"
    "while true {\nk += 1\nif k < 4 {\ncontinue\n}\nwhile k < 9 {\nk += 1\nif k == 7 {\nbreak\n}\n}\nbreak\n}\n"
    "return n * 10 + k\n}\n"
    "entity T {\nstate { r: i32 = 0 }\non step() {\nif sum() == 127 {\nself.r = 1\n}\n}\n}\n",
    // Structs with unused bytes, arrays of structs and a large fill.
    "struct Row { flag: bool, at: f64, slot: [u16; 3] }\n"
    "const NONE: Row = Row(slot: [0; 3], at: 0.0, flag: false)\n"
    "entity T {\nstate { r: i32 = 0, rows: [Row; 3] = [NONE; 3], many: [u32; 600] = [0; 600] }\n"
    "on step() {\nlet n: i32 = 1\nself.rows[n].slot[n + 1] = 65535\nself.rows[2] = Row(flag: true, slot: [1, 2, 3], "
    "at: 2.5)\n"
    "self.many = [7; 600]\nlet row = self.rows[2]\n"
    "if self.rows[1] != NONE && self.rows[0] == NONE && row.slot[2] == 3 && row.at == 2.5 && row.flag"
    " && self.many[n * 599] == 7 {\nself.r = 1\n}\n}\n}\n",
    // A match over an enum, a bool and an integer with several patterns.
    "enum Kind: i8 { Low = -5, Mid, High = 100 }\n"
    "fn rank(k: Kind) -> i32 {\nmatch k {\nKind::Low, Kind::Mid { return 1 }\nKind::High { return 2 }\n}\n}\n"
    "fn odd(n: i32) -> bool {\nmatch n {\n1, 3, -5 { return true }\nelse { return false }\n}\n}\n"
    "entity T {\nstate { r: i32 = 0, k: Kind = Kind::Mid }\non step() {\n"
    "match self.k {\nKind::Low {}\nKind::Mid {\nself.k = Kind::High\n}\nKind::High {}\n}\n"
    "if rank(self.k) == 2 && rank(Kind::Mid) == 1 && odd(-5) && !odd(2) && Kind::Mid as i32 == -4 {\nself.r = "
    "1\n}\n}\n}\n",
    // A host struct is compared and kept with its unused bytes at 0.
    "use test::run\nentity T {\nstate { r: i32 = 0 }\non step() {\n"
    "if run::pair() == run::Pair(b: 1.5, a: 7) {\nself.r = 1\n}\n}\n}\n",
    // 64 bit values as arguments, results, bounds and subjects.
    "const LOW: i64 = 4294967296\nfn wide(a: i64, b: u64) -> u64 {\nreturn a as u64 + b\n}\n"
    "entity T {\nstate { r: i32 = 0, big: u64 = 0 }\non step() {\nvar n: i64 = 0\n"
    "for i in LOW..LOW + 3 {\nn += i\n}\nself.big = wide(n, 1)\n"
    "match self.big {\n12884901892 {\nself.r = 1\n}\nelse {}\n}\n}\n}\n",
};

static void check_program(const char *program) {
    Arena arena = {};
    World world = {.pair_b = 1.5F};
    MoaRuntime *runtime = new_runtime(&world, LIMITS);
    // Every program needs the module that declares the event.
    const Text source =
        strncmp(program, "use", 3) == 0 ? text_of(program) : text_format(&arena, "use test::run\n%s", program);
    MoaError error = {};
    MoaInstance *instance = moa_attach(load(runtime, compile(&arena, source)), "T", 1, &error);
    const MoaOutcome outcome = moa_send(instance, moa_event(runtime, "test::run@1", "step"), nullptr, 0);
    MoaValue value = {};
    expect(outcome.status == MOA_DONE && moa_state_field(instance, "r", &value) && value.as.integer == 1, program);
    moa_runtime_free(runtime);
    arena_free(&arena);
}

static const char ACTOR[] = "use test::run\n"
                            "const HEY: str = \"h\\u{E9}y\\n\"\n"
                            "entity T {\n"
                            "    state { n: i32 = 0, seen: bool = false }\n"
                            "    on go(a: i32, b: i32, x: f32) {\n"
                            "        self.n += 1\n"
                            "        for i in 0..a {\n"
                            "            run::note(HEY, run::pair(), i)\n"
                            "        }\n"
                            "        while b == 1 {}\n"
                            "        self.n = self.n / b\n"
                            "    }\n"
                            "    on meet(who: Entity) {\n"
                            "        self.seen = run::lives(who)\n"
                            "        run::poke(who)\n"
                            "    }\n"
                            "}\n"
                            "entity Quiet {}\n";

typedef struct {
    Arena arena;
    World world;
    MoaRuntime *runtime;
    MoaModule *module;
    MoaInstance *actor;
    int go;
    int meet;
} Stage;

static void open_stage(Stage *stage, MoaLimits limits) {
    *stage = (Stage){.world = {.pair_b = 1.5F}};
    MoaError error = {};
    stage->runtime = new_runtime(&stage->world, limits);
    moa_runtime_set_tick(stage->runtime, 77);
    stage->module = load(stage->runtime, compile(&stage->arena, text_of(ACTOR)));
    stage->actor = moa_attach(stage->module, "T", 5, &error);
    stage->go = moa_event(stage->runtime, "test::run@1", "go");
    stage->meet = moa_event(stage->runtime, "test::run@1", "meet");
}

static void close_stage(Stage *stage) {
    moa_runtime_free(stage->runtime);
    arena_free(&stage->arena);
}

static MoaOutcome go(const Stage *stage, int a, int b) {
    const MoaValue args[] = {moa_i32(a), moa_i32(b), moa_f32(0.0F)};
    return moa_send(stage->actor, stage->go, args, 3);
}

static int64_t count_of(const Stage *stage) {
    MoaValue value = {};
    return moa_state_field(stage->actor, "n", &value) ? value.as.integer : -1;
}

static void check_commands_and_faults(void) {
    Stage stage = {};
    open_stage(&stage, LIMITS);
    const MoaOutcome good = go(&stage, 3, -1);
    expect(good.status == MOA_DONE && good.commands == 3 && stage.world.note_count == 3, "three commands");
    expect(stage.world.notes[0] == 0 && stage.world.notes[2] == 2, "the order of commands");
    // 1 handler, 4 statements, 1 round and 6 more for each of 3 rounds with a note and a pair.
    expect(good.fuel == 5 + 3 * (1 + 1 + 3 + 1 + 2), "the fuel of a loop with calls");
    expect(count_of(&stage) == -1, "the state after a handler");

    const MoaOutcome bad = go(&stage, 2, 0);
    expect(bad.status == MOA_FAULTED && bad.fault == 6003 && bad.commands == 0, "a division by 0");
    expect(stage.world.note_count == 3 && count_of(&stage) == -1, "a fault keeps the state and drops commands");
    const MoaFault *fault = &stage.world.fault;
    expect(stage.world.fault_count == 1 && fault->code == 6003 && fault->entity == 5 && fault->tick == 77 &&
               fault->line == 11 && fault->behavior_size == 1 && fault->event_size == 2,
           "the record of a fault");
    expect(go(&stage, 0, 5).status == MOA_STOPPED, "a faulted entity gets no event");

    size_t size = 0;
    const void *state = moa_state(stage.actor, &size);
    expect(moa_state_restore(stage.actor, state, size, false), "a restored state");
    expect(!moa_state_restore(stage.actor, state, size - 1, false), "a state of another size");
    expect(go(&stage, 5, 5).fault == 6004 && stage.world.note_count == 3, "too many commands");
    (void)moa_state_restore(stage.actor, state, size, false);
    const MoaOutcome spent = go(&stage, 0, 1);
    expect(spent.fault == 6001 && spent.fuel == LIMITS.fuel_per_event && stage.world.fault.line == 10,
           "a loop without an end");
    close_stage(&stage);

    MoaLimits limits = LIMITS;
    limits.steps_per_event = 200;
    open_stage(&stage, limits);
    const MoaOutcome slow = go(&stage, 0, 1);
    expect(slow.fault == 6001 && slow.steps == 200 && slow.fuel < limits.fuel_per_event, "the bound of steps");
    close_stage(&stage);

    limits = LIMITS;
    limits.fuel_per_event = good.fuel;
    open_stage(&stage, limits);
    expect(go(&stage, 3, -1).status == MOA_DONE, "fuel that ends at 0");
    close_stage(&stage);
    limits.fuel_per_event--;
    open_stage(&stage, limits);
    expect(go(&stage, 3, -1).fault == 6001 && stage.world.note_count == 0, "fuel that is short by 1");
    close_stage(&stage);
}

static void check_handles_and_instances(void) {
    Stage stage = {};
    open_stage(&stage, LIMITS);
    MoaError error = {};
    MoaValue who = moa_entity(DEAD);
    expect(moa_send(stage.actor, stage.meet, &who, 1).fault == 6005 && stage.world.poke_count == 0, "a dead handle");
    size_t size = 0;
    const void *state = moa_state(stage.actor, &size);
    (void)moa_state_restore(stage.actor, state, size, false);

    MoaInstance *late = moa_attach(stage.module, "T", 9, &error);
    MoaInstance *early = moa_attach(stage.module, "T", 2, &error);
    MoaInstance *idle = moa_attach(stage.module, "Quiet", 3, &error);
    expect(late != nullptr && early != nullptr && idle != nullptr, "more instances");
    expect(moa_send(idle, stage.meet, &who, 1).status == MOA_UNHANDLED, "an event without a handler");
    expect(moa_attach(stage.module, "None", 3, &error) == nullptr && error.code == 4001, "an unknown behavior");
    expect(moa_attach(stage.module, "T", 0, &error) == nullptr, "entity 0");

    // The first poke detaches a later instance and attaches one that must wait for the next event.
    who = moa_entity(8);
    stage.world.detaches = late;
    stage.world.attaches = stage.module;
    expect(moa_send_all(stage.runtime, stage.meet, &who, 1) == 0, "an event for all");
    expect(stage.world.poke_count == 2 && stage.world.nested == MOA_BUSY, "instances change during an event");
    expect(moa_send_all(stage.runtime, stage.meet, &who, 1) == 0 && stage.world.poke_count == 5,
           "an instance that came during an event");
    expect(moa_send(stage.actor, stage.meet, nullptr, 0).status == MOA_BAD_ARGUMENTS, "missing arguments");
    who = moa_i32(8);
    expect(moa_send(stage.actor, stage.meet, &who, 1).status == MOA_BAD_ARGUMENTS, "arguments of another type");
    expect(moa_send_all(stage.runtime, -1, &who, 1) == -1, "an unknown event");
    expect(moa_module_free(stage.module), "a module and its instances");
    who = moa_entity(8);
    expect(moa_send_all(stage.runtime, stage.meet, &who, 1) == 0 && stage.world.poke_count == 5, "no instance is left");
    close_stage(&stage);
}

static void expect_refused(MoaRuntime *runtime, Text wasm, size_t grants, int code, const char *what) {
    MoaError error = {};
    const MoaModule *module = moa_module_load(runtime, wasm.at, wasm.size, GRANTS, grants, &error);
    expect(module == nullptr && error.code == code, what);
}

static void check_refusals(void) {
    Arena arena = {};
    const Text wasm = compile(&arena, text_of(ACTOR));
    World world = {.pair_b = 1.5F};
    MoaRuntime *runtime = new_runtime(&world, LIMITS);
    expect_refused(runtime, wasm, 0, 5004, "a module without its grant");
    expect_refused(runtime, (Text){wasm.at, wasm.size - 1}, 1, 5005, "a module that is cut off");
    expect_refused(runtime, text_of("text"), 1, 5005, "a file that is no module");
    moa_runtime_free(runtime);

    MoaLimits limits = LIMITS;
    limits.stack_bytes = 1;
    runtime = new_runtime(&world, limits);
    expect_refused(runtime, wasm, 1, 5004, "too much stack");
    moa_runtime_free(runtime);
    limits = LIMITS;
    limits.state_bytes = 1;
    runtime = new_runtime(&world, limits);
    expect_refused(runtime, wasm, 1, 5004, "too much state");
    moa_runtime_free(runtime);

    MoaError error = {};
    limits.steps_per_event = 0;
    const MoaHost host = {.alive = alive, .report = report_fault, .limits = limits};
    expect(moa_runtime_new(&host, TABLE, sizeof TABLE - 1, &error) == nullptr && error.code == 4005, "a missing limit");
    const MoaHost whole = {.alive = alive, .report = report_fault, .limits = LIMITS};
    expect(moa_runtime_new(&whole, "{}", 2, &error) == nullptr && error.code == 4005, "an empty host table");
    runtime = moa_runtime_new(&whole, TABLE, sizeof TABLE - 1, &error);
    expect_refused(runtime, wasm, 1, 4001, "a module whose functions are not bound");
    expect(!moa_bind_query(runtime, GRANTS[0], "poke", twice, nullptr, &error), "a command bound as a query");
    moa_runtime_free(runtime);

    // A host whose table gives a function another cost would count other fuel.
    char *changed = arena_take(&arena, sizeof TABLE, 1);
    memcpy(changed, TABLE, sizeof TABLE);
    char *cost = strstr(changed, "\"cost\": 2");
    cost[strlen("\"cost\": ")] = '4';
    runtime = moa_runtime_new(&whole, changed, sizeof TABLE - 1, &error);
    expect_refused(runtime, wasm, 1, 4003, "a function with another cost");
    moa_runtime_free(runtime);
    arena_free(&arena);
}

// A module with a changed byte is refused or runs inside its bounds. The sanitizers watch.
static void check_damaged_modules(void) {
    static const uint8_t CHANGES[] = {0x01, 0x80, 0xFF, 0x7F};
    Arena arena = {};
    const Text wasm = compile(&arena, text_of(ACTOR));
    char *copy = arena_take(&arena, wasm.size, 1);
    MoaLimits limits = LIMITS;
    limits.steps_per_event = 2000;
    World world = {.pair_b = 1.5F};
    MoaRuntime *runtime = new_runtime(&world, limits);
    // A damaged text or struct may reach a command, which is no failure here.
    quiet = true;
    int loaded = 0;
    for (size_t i = 0; i < wasm.size; i++) {
        for (size_t j = 0; j < sizeof CHANGES; j++) {
            memcpy(copy, wasm.at, wasm.size);
            copy[i] = (char)((uint8_t)copy[i] ^ CHANGES[j]);
            MoaError error = {};
            MoaModule *module = moa_module_load(runtime, copy, wasm.size, GRANTS, 1, &error);
            MoaInstance *instance = module == nullptr ? nullptr : moa_attach(module, "T", 1, &error);
            if (instance != nullptr) {
                loaded++;
                const MoaValue args[] = {moa_i32(2), moa_i32(3), moa_f32(1.0F)};
                (void)moa_send(instance, moa_event(runtime, GRANTS[0], "go"), args, 3);
            }
            if (module != nullptr) {
                (void)moa_module_free(module);
            }
        }
    }
    quiet = false;
    (void)printf("runtime_test: %zu damaged modules, %d of them loaded\n", wasm.size * sizeof CHANGES, loaded);
    moa_runtime_free(runtime);
    arena_free(&arena);
}

int main(void) {
    for (size_t i = 0; i < sizeof RESULTS / sizeof *RESULTS; i++) {
        check_result(&RESULTS[i]);
    }
    for (size_t i = 0; i < sizeof PROGRAMS / sizeof *PROGRAMS; i++) {
        check_program(PROGRAMS[i]);
    }
    check_commands_and_faults();
    check_handles_and_instances();
    check_refusals();
    check_damaged_modules();
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
