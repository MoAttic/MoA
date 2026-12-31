// Swaps modules in the runtime: each refusal with its unchanged state, the report, and which paths of
// a migrate block set a field. The migration table has its cases in tests/conformance/.
#include "compiler.h"

#include "../runtime/digest.h"

#include <moa.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char TABLE[] = "{\"schema\": \"moa.capabilities/1\", \"modules\": ["
                            " {\"name\": \"test::run\", \"version\": 1, \"structs\": [], \"functions\": ["
                            "   {\"name\": \"poke\", \"kind\": \"Command\", \"cost\": 2, \"accepts_dead\": false,"
                            "    \"params\": [], \"returns\": null, \"doc\": \"d\"}],"
                            "  \"events\": [{\"name\": \"step\", \"params\": [], \"doc\": \"d\"},"
                            "   {\"name\": \"push\", \"params\": [], \"doc\": \"d\"}]},"
                            " {\"name\": \"test::more\", \"version\": 1, \"structs\": [], \"functions\": [],"
                            "  \"events\": [{\"name\": \"other\", \"params\": [], \"doc\": \"d\"}]}]}";

static const char MANIFEST[] = "{\"schema\": \"moa.package/1\", \"name\": \"t\", \"version\": \"1.0.0\","
                               " \"requests\": [\"test::run@1\", \"test::more@1\"], \"release\": {}}";

static const char *const GRANTS[] = {"test::run@1"};

// The file that runs before each reload. A step adds 1.
static const char OLD[] = "use test::run\n"
                          "entity T {\n"
                          "    state { n: i32 = 0, d: i32 = 1, gone: u8 = 3 }\n"
                          "    on step() {\n"
                          "        self.n = (self.n + 1) / self.d\n"
                          "    }\n"
                          "    on push() {\n"
                          "        run::poke()\n"
                          "    }\n"
                          "}\n"
                          "entity Other {\n"
                          "    state { gone: u8 = 1 }\n"
                          "}\n";

// The same entities in another order. A step adds 10.
static const char NEW[] = "use test::run\n"
                          "entity Other {}\n"
                          "entity T {\n"
                          "    state { d: i32 = 1, n: i32 = 0 }\n"
                          "    on step() {\n"
                          "        self.n = (self.n + 10) / self.d\n"
                          "    }\n"
                          "}\n";

enum { INSTANCES = 4, STATE_ROOM = 64 };

typedef struct {
    MoaRuntime *runtime;
    MoaModule *module;
    MoaInstance *instances[INSTANCES]; // three of T, of which the last has faulted, and one Other
    int step;
    int push;
    int faults;
    // What the command does and gets.
    Text reloads;
    MoaReload nested;
} Stage;

typedef struct {
    uint8_t bytes[STATE_ROOM];
    size_t size;
    bool stopped;
} Snapshot;

static int failures = 0;

static void expect(bool holds, const char *what) {
    if (!holds) {
        failures++;
        (void)fprintf(stderr, "reload_test: %s\n", what);
    }
}

static bool alive(void *user, MoaEntity entity) {
    (void)user;
    return entity != 0;
}

static void report_fault(void *user, const MoaFault *fault) {
    Stage *stage = user;
    stage->faults += fault->code != 0;
}

static MoaReload reload(const Stage *stage, Text wasm) {
    return moa_module_reload(stage->module, wasm.at, wasm.size, GRANTS, 1, MOA_SESSION_LOCAL);
}

static void poke(void *user, const MoaValue *args, size_t count) {
    Stage *stage = user;
    (void)args;
    (void)count;
    stage->nested = reload(stage, stage->reloads);
}

static const MoaLimits LIMITS = {.memory_pages = 1,
                                 .state_bytes = STATE_ROOM,
                                 .stack_bytes = 1024,
                                 .commands_per_event = 4,
                                 .fuel_per_event = 1000,
                                 .steps_per_event = 20000};

static Text compile(Arena *arena, const char *source) {
    static HostTable table;
    static Package package;
    static Arena kept;
    Problem why = {};
    if (package.table == nullptr && (!table_read(&kept, text_of(TABLE), &table, &why) ||
                                     !package_read(&kept, text_of(MANIFEST), &table, &package, &why))) {
        (void)fprintf(stderr, "reload_test: %s\n", why.text);
        exit(EXIT_FAILURE);
    }
    Diagnostics found = {};
    Text wasm = {};
    if (!moa_compile(arena, text_of(source), &package, &found, &wasm)) {
        (void)fprintf(stderr, "reload_test: line %u: MOA%d %s\n%s\n", found.items[0].line, found.items[0].code,
                      found.items[0].text.at, source);
        exit(EXIT_FAILURE);
    }
    return wasm;
}

static MoaInstance *attach(const Stage *stage, const char *behavior, MoaEntity entity) {
    MoaError error = {};
    MoaInstance *instance = moa_attach(stage->module, behavior, entity, &error);
    if (instance == nullptr) {
        (void)fprintf(stderr, "reload_test: %s\n", error.text);
        exit(EXIT_FAILURE);
    }
    return instance;
}

static int64_t field_of(const MoaInstance *instance, const char *name) {
    MoaValue value = {};
    return moa_state_field(instance, name, &value) ? value.as.integer : INT64_MIN;
}

static MoaStatus step(const Stage *stage, size_t instance) {
    return moa_send(stage->instances[instance], stage->step, nullptr, 0).status;
}

// Loads a file and binds the host.
static void open_module(Stage *stage, Text wasm) {
    *stage = (Stage){};
    const MoaHost host = {.user = stage, .alive = alive, .report = report_fault, .limits = LIMITS};
    MoaError error = {};
    stage->runtime = moa_runtime_new(&host, TABLE, sizeof TABLE - 1, &error);
    if (stage->runtime != nullptr && moa_bind_command(stage->runtime, GRANTS[0], "poke", poke, stage, &error)) {
        stage->module = moa_module_load(stage->runtime, wasm.at, wasm.size, GRANTS, 1, &error);
    }
    if (stage->module == nullptr) {
        (void)fprintf(stderr, "reload_test: %s\n", error.text);
        exit(EXIT_FAILURE);
    }
    moa_runtime_set_tick(stage->runtime, 18204);
    stage->step = moa_event(stage->runtime, GRANTS[0], "step");
    stage->push = moa_event(stage->runtime, GRANTS[0], "push");
}

// The old file with n at 1, 2 and 5.
static void open_stage(Stage *stage, Arena *arena) {
    open_module(stage, compile(arena, OLD));
    for (size_t i = 0; i < 3; i++) {
        stage->instances[i] = attach(stage, "T", i + 1);
    }
    stage->instances[3] = attach(stage, "Other", 9);
    (void)step(stage, 0);
    (void)step(stage, 1);
    (void)step(stage, 1);
    static const struct {
        int32_t n;
        int32_t d;
        uint8_t gone;
    } BROKEN = {5, 0, 3};
    expect(moa_state_restore(stage->instances[2], &BROKEN, sizeof BROKEN, false) && step(stage, 2) == MOA_FAULTED,
           "an entity that faults before the reload");
}

static void take_snapshots(const Stage *stage, Snapshot *out) {
    for (size_t i = 0; i < INSTANCES; i++) {
        const void *bytes = moa_state(stage->instances[i], &out[i].size);
        memcpy(out[i].bytes, bytes, out[i].size);
        out[i].stopped = moa_instance_stopped(stage->instances[i]);
    }
}

// Nothing may show that a reload was tried, and the old code goes on.
static void expect_unchanged(const Stage *stage, const Snapshot *before, const char *what) {
    for (size_t i = 0; i < INSTANCES; i++) {
        size_t size = 0;
        const void *bytes = moa_state(stage->instances[i], &size);
        expect(size == before[i].size && memcmp(bytes, before[i].bytes, size) == 0 &&
                   moa_instance_stopped(stage->instances[i]) == before[i].stopped,
               what);
    }
    expect(step(stage, 0) == MOA_DONE && field_of(stage->instances[0], "n") == 2 && step(stage, 2) == MOA_STOPPED,
           what);
}

// Tries a reload that must be refused, and holds every instance against its state before.
static MoaReload refuse(Text wasm, size_t grants, MoaSession session, int code, const char *what) {
    Arena arena = {};
    Stage stage = {};
    Snapshot before[INSTANCES] = {};
    open_stage(&stage, &arena);
    take_snapshots(&stage, before);
    const MoaReload report = moa_module_reload(stage.module, wasm.at, wasm.size, GRANTS, grants, session);
    expect(report.result == MOA_REFUSED && report.error.code == code && report.error.text[0] != 0, what);
    expect(report.dropped_count == 0 && report.entities == INSTANCES && report.tick == 18204, what);
    expect_unchanged(&stage, before, what);
    moa_runtime_free(stage.runtime);
    arena_free(&arena);
    return report;
}

static void refuse_source(const char *source, int code, uint32_t line, const char *what) {
    Arena arena = {};
    const MoaReload report = refuse(compile(&arena, source), 1, MOA_SESSION_LOCAL, code, what);
    expect(report.line == line, what);
    arena_free(&arena);
}

static void check_unset_field(void) {
    refuse_source("entity Other {}\nentity T {\nstate { n: f32 = 0.0, d: i32 = 0 }\n}\n", 5001, 0,
                  "MOA5001 without a block");
    refuse_source("entity Other {}\nentity T {\nstate { n: f32 = 0.0, d: i32 = 0 }\n"
                  "migrate(n: i32) {\nif n > 1 {\nself.n = 1.0\n}\n}\n}\n",
                  5001, 0, "MOA5001 with a path that does not set the field");
}

static void check_faulted_block(void) {
    // Entity 3 has d at 0, so the blocks of two entities ran before.
    refuse_source("entity Other {}\nentity T {\nstate { n: i32 = 0, q: i32 = 0 }\n"
                  "migrate(d: i32) {\nself.n = 77\nself.q = 6 / d\n}\n}\n",
                  5002, 6, "MOA5002 with a division by 0");
    refuse_source("entity Other {}\nentity T {\nstate { n: i32 = 0 }\nmigrate(d: i32) {\nwhile true {}\n}\n}\n", 5002,
                  5, "MOA5002 with a loop without an end");
}

static void check_missing_entity(void) {
    // The block of T must not run for a file that is refused, and Other is in use.
    refuse_source("entity T {\nstate { n: i32 = 0 }\n}\n", 5003, 0, "MOA5003 for an entity in use");

    Arena arena = {};
    Stage stage = {};
    open_stage(&stage, &arena);
    moa_detach(stage.instances[3]);
    const MoaReload report = reload(&stage, compile(&arena, "entity T {\nstate { n: i32 = 0 }\n}\n"));
    expect(report.result == MOA_SWAPPED && report.entities == 3, "an entity that nothing uses may go");
    moa_runtime_free(stage.runtime);
    arena_free(&arena);
}

static void check_grants_and_limits(void) {
    Arena arena = {};
    (void)refuse(compile(&arena, NEW), 0, MOA_SESSION_LOCAL, 5004, "MOA5004 without the grant");
    refuse_source("use test::more\nentity Other {}\nentity T {\non other() {}\n}\n", 5004, 0,
                  "MOA5004 for a module that is new in the file");
    refuse_source("entity Other {}\nentity T {\nstate { n: i32 = 0, big: [u64; 9] = [0; 9] }\n}\n", 5004, 0,
                  "MOA5004 for too much state");
    arena_free(&arena);
}

static void check_verifier(void) {
    Arena arena = {};
    const Text wasm = compile(&arena, NEW);
    (void)refuse((Text){wasm.at, wasm.size - 1}, 1, MOA_SESSION_LOCAL, 5005, "MOA5005 for a module that is cut off");
    (void)refuse(text_of("text"), 1, MOA_SESSION_LOCAL, 5005, "MOA5005 for a file that is no module");
    arena_free(&arena);
}

static void check_fixed_run(void) {
    Arena arena = {};
    const Text wasm = compile(&arena, NEW);
    (void)refuse(wasm, 1, MOA_SESSION_NETWORKED, 5006, "MOA5006 in a networked match");
    (void)refuse(wasm, 1, MOA_SESSION_REPLAY, 5006, "MOA5006 in a replay");
    arena_free(&arena);
}

static void check_swap(void) {
    Arena arena = {};
    Stage stage = {};
    open_stage(&stage, &arena);
    const Text wasm = compile(&arena, NEW);
    const MoaReload report = reload(&stage, wasm);
    expect(report.result == MOA_SWAPPED && report.error.code == 0 && report.error.text[0] == 0 && report.line == 0,
           "the result of a swap");
    expect(report.tick == 18204 && report.entities == INSTANCES, "the counts of a report");
    (void)printf("reload_test: a swap of %zu entities took %llu us to verify, %llu us to migrate, %llu us to swap\n",
                 report.entities, (unsigned long long)report.verify_us, (unsigned long long)report.migrate_us,
                 (unsigned long long)report.swap_us);
    char digest[DIGEST_TEXT];
    digest_text(wasm.at, wasm.size, digest);
    expect(strcmp(report.digest, digest) == 0, "the digest of a report");
    expect(report.dropped_count == 2 && strcmp(report.dropped[0].behavior, "T") == 0 &&
               strcmp(report.dropped[0].field, "gone") == 0 && report.dropped[0].count == 3 &&
               strcmp(report.dropped[1].behavior, "Other") == 0 && report.dropped[1].count == 1,
           "the dropped fields of a report");
    expect(field_of(stage.instances[1], "n") == 2 && step(&stage, 1) == MOA_DONE &&
               field_of(stage.instances[1], "n") == 12,
           "the new code on the old state");
    // The faulted entity runs the new code from its last good state, and faults again.
    expect(!moa_instance_stopped(stage.instances[2]) && field_of(stage.instances[2], "n") == 5 &&
               step(&stage, 2) == MOA_FAULTED && stage.faults == 2,
           "a new start for a faulted entity");
    expect(field_of(attach(&stage, "T", 20), "d") == 1, "a new entity after a swap");

    const MoaReload back = reload(&stage, compile(&arena, OLD));
    expect(back.result == MOA_SWAPPED && back.entities == INSTANCES + 1 && back.dropped_count == 0, "a second swap");
    expect(field_of(stage.instances[1], "gone") == 3 && step(&stage, 1) == MOA_DONE &&
               field_of(stage.instances[1], "n") == 13,
           "the first code again");

    stage.reloads = wasm;
    expect(moa_send(stage.instances[0], stage.push, nullptr, 0).status == MOA_DONE &&
               stage.nested.result == MOA_REFUSED && stage.nested.error.code == 4005,
           "a reload inside a command");
    expect(moa_module_free(stage.module), "a module that was swapped");
    moa_runtime_free(stage.runtime);
    arena_free(&arena);
}

// A second module of the runtime takes no part in a reload.
static void check_other_module(void) {
    Arena arena = {};
    Stage stage = {};
    MoaError error = {};
    open_stage(&stage, &arena);
    const Text wasm = compile(&arena, OLD);
    MoaModule *other = moa_module_load(stage.runtime, wasm.at, wasm.size, GRANTS, 1, &error);
    const MoaInstance *instance = other == nullptr ? nullptr : moa_attach(other, "T", 2, &error);
    const MoaReload report = reload(&stage, compile(&arena, NEW));
    expect(report.result == MOA_SWAPPED && report.entities == INSTANCES, "a reload beside another module");
    expect(moa_send_all(stage.runtime, stage.step, nullptr, 0) == 1, "an event for both modules");
    expect(instance != nullptr && field_of(instance, "n") == 1 && field_of(stage.instances[0], "n") == 11,
           "each module with its own code");
    moa_runtime_free(stage.runtime);
    arena_free(&arena);
}

typedef struct {
    const char *body; // of a block that takes the i32 a and must set the bool a
    bool sets;
} Path;

static const Path PATHS[] = {
    {"self.a = a == 1", true},
    {"{\nself.a = true\n}", true},
    {"if a == 1 {\nself.a = true\n}", false},
    {"if a == 1 {\nself.a = true\n} else {\nself.a = false\n}", true},
    {"if a == 1 {\nself.a = true\n} else if a == 2 {\nself.a = false\n}", false},
    {"if a == 1 {\nself.a = true\n} else if a == 2 {\nself.a = false\n} else {\nself.a = true\n}", true},
    {"if a == 1 {\nreturn\n}\nself.a = true", false},
    {"if a == 1 {\nself.a = true\nreturn\n}\nself.a = false", true},
    {"match a {\n1 { self.a = true }\nelse { self.a = false }\n}", true},
    {"match a {\n1 { self.a = true }\nelse {}\n}", false},
    {"for i in 0..3 {\nself.a = true\n}", false},
    {"for i in 0..3 {\nif i == a {\nreturn\n}\n}\nself.a = true", false},
    {"for i in 0..3 {\nif i == a {\nbreak\n}\n}\nself.a = true", true},
    {"while a == 7 {\nif self.b == 0 {\ncontinue\n}\n}\nself.a = true", true},
    {"self.b += a\nself.list[0] = a", false},
    {"self.set()", false},
};

static void check_paths(void) {
    static const char BEFORE[] = "entity P {\nstate { a: i32 = 2, b: i32 = 4 }\n}\n";
    for (size_t i = 0; i < sizeof PATHS / sizeof *PATHS; i++) {
        Arena arena = {};
        Stage stage = {};
        open_module(&stage, compile(&arena, BEFORE));
        (void)attach(&stage, "P", 1);
        const Text source = text_format(&arena,
                                        "entity P {\nstate { b: i32 = 0, list: [i32; 2] = [0; 2], a: bool = false }\n"
                                        "fn set() {\nself.a = true\n}\nmigrate(a: i32) {\n%s\n}\n}\n",
                                        PATHS[i].body);
        const MoaReload report = reload(&stage, compile(&arena, source.at));
        expect(PATHS[i].sets ? report.result == MOA_SWAPPED : report.error.code == 5001, PATHS[i].body);
        moa_runtime_free(stage.runtime);
        arena_free(&arena);
    }
}

// Arrays, structs and wide values reach a block, and an unset field reads as its initializer.
static void check_arguments(void) {
    static const char BEFORE[] = "enum E: u8 { X, Y }\nstruct S { e: E, at: f64 }\nentity P {\nstate {\n"
                                 "flag: bool = true\nlist: [i16; 3] = [1, -2, 3]\n"
                                 "row: S = S(e: E::Y, at: 2.5)\nwide: u64 = 5000000000\nkind: E = E::Y\nf: i32 = 1\n"
                                 "}\n}\n";
    static const char AFTER[] =
        "enum E: u8 { Y, X }\nstruct S { e: E, at: f64 }\nentity P {\n"
        "state { good: i32 = 0, f: bool = true, me: bool = false }\n"
        "migrate(flag: bool, list: [i16; 3], row: S, wide: u64, kind: E) {\n"
        "if flag && list == [1, -2, 3] && row.e == E::Y && row.at == 2.5 {\nself.good += 1\n}\n"
        "if wide == 5000000000 && kind == E::Y {\nself.good += 1\n}\n}\n"
        "migrate(f: i32) {\nif self.f {\nself.good += f\n}\nself.f = false\nself.me = self == self\n"
        "}\n}\n";
    Arena arena = {};
    Stage stage = {};
    open_module(&stage, compile(&arena, BEFORE));
    const MoaInstance *instance = attach(&stage, "P", 1);
    const MoaReload report = reload(&stage, compile(&arena, AFTER));
    MoaValue me = {};
    expect(report.result == MOA_SWAPPED && report.dropped_count == 0, report.error.text);
    expect(field_of(instance, "good") == 3 && moa_state_field(instance, "me", &me) && me.as.boolean,
           "the arguments of a block");
    moa_runtime_free(stage.runtime);
    arena_free(&arena);
}

// A damaged module is refused and changes nothing, or it is swapped in. The sanitizers watch.
static void check_damaged_modules(void) {
    static const uint8_t CHANGES[] = {0x01, 0x80, 0xFF, 0x7F};
    static const char SOURCE[] = "entity Other {}\nentity T {\nstate { n: i32 = 0, q: [i32; 2] = [0; 2] }\n"
                                 "migrate(d: i32, gone: u8) {\nself.q = [d, gone as i32]\n}\n}\n";
    Arena arena = {};
    const Text wasm = compile(&arena, SOURCE);
    char *copy = arena_take(&arena, wasm.size, 1);
    int swapped = 0;
    for (size_t i = 0; i < wasm.size * sizeof CHANGES; i++) {
        Arena kept = {};
        Stage stage = {};
        Snapshot before[INSTANCES] = {};
        open_stage(&stage, &kept);
        take_snapshots(&stage, before);
        memcpy(copy, wasm.at, wasm.size);
        copy[i / sizeof CHANGES] = (char)((uint8_t)copy[i / sizeof CHANGES] ^ CHANGES[i % sizeof CHANGES]);
        const MoaReload report = reload(&stage, (Text){copy, wasm.size});
        if (report.result == MOA_SWAPPED) {
            swapped++;
            (void)step(&stage, 0);
        } else {
            expect_unchanged(&stage, before, "a damaged module changes nothing");
        }
        moa_runtime_free(stage.runtime);
        arena_free(&kept);
    }
    (void)printf("reload_test: %zu damaged modules, %d of them swapped in\n", wasm.size * sizeof CHANGES, swapped);
    arena_free(&arena);
}

static void check_digest(void) {
    static const char LONG[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    char digest[DIGEST_TEXT];
    digest_text("", 0, digest);
    expect(strcmp(digest, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0, "no bytes");
    digest_text("abc", 3, digest);
    expect(strcmp(digest, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0, "one block");
    digest_text(LONG, sizeof LONG - 1, digest);
    expect(strcmp(digest, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1") == 0, "two blocks");
}

int main(void) {
    check_digest();
    check_unset_field();
    check_faulted_block();
    check_missing_entity();
    check_grants_and_limits();
    check_verifier();
    check_fixed_run();
    check_swap();
    check_other_module();
    check_paths();
    check_arguments();
    check_damaged_modules();
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
