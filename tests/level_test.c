// A small level with a trigger zone, a lift and a weapon, as a game would host them. It links the
// runtime alone and loads the modules that `moa build prototypes` made. The same input runs twice
// and must give the same states.
//
//   level_test <moa.capabilities.json> <folder with the modules>
#include <moa.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PLAYER = 1, ZONE = 2, LIFT = 3, WEAPON = 4, TICKS = 160, MAX_BYTES = 65536 };

static const float TICK_S = 0.0625F;

// The structs of the host table. Their layout is that of C.
typedef struct {
    uint8_t trigger;
    bool flash;
    float damage;
    float interval_s;
    float windup_s;
    float reload_s;
    int32_t pellets;
    int32_t cost;
    int32_t needed;
    int32_t magazine;
    uint32_t mount;
} WeaponMode;

typedef struct {
    float wait_s;
    float damage;
    bool once;
    uint32_t light_group;
    float light_level;
} Zone;

typedef struct {
    float rise_m;
    float run_m;
    float heading_rad;
    float move_s;
    float go_delay_s;
    float return_delay_s;
} LiftPath;

typedef struct {
    int tick;
    int arrives;     // the tick at which the lift ends its way
    float height_m;  // where the lift goes
    bool signalled;  // the zone signalled the lift in this tick
    int reserve;     // rounds in the pool
    int shots;
    int trips;       // times the lift left
    int cues;
    int faults;
    uint64_t digest; // of every state after every tick
    uint64_t fuel;
    uint64_t steps;
} Level;

static int failures = 0;

static void expect(bool holds, const char *what) {
    if (!holds) {
        failures++;
        (void)fprintf(stderr, "level_test: %s\n", what);
    }
}

static bool alive(void *user, MoaEntity entity) {
    (void)user;
    return entity >= PLAYER && entity <= WEAPON;
}

static void report_fault(void *user, const MoaFault *fault) {
    Level *level = user;
    level->faults++;
    (void)fprintf(stderr, "level_test: fault %d on line %u\n", fault->code, fault->line);
}

static bool may_act(void *user, const MoaValue *args, size_t count, MoaValue *result, void *bytes) {
    (void)user;
    (void)bytes;
    result->as.boolean = count == 2 && args[0].as.entity == PLAYER;
    return true;
}

static bool at_goal(void *user, const MoaValue *args, size_t count, MoaValue *result, void *bytes) {
    const Level *level = user;
    (void)args;
    (void)count;
    (void)bytes;
    result->as.boolean = level->tick >= level->arrives;
    return true;
}

static void travel(void *user, const MoaValue *args, size_t count) {
    Level *level = user;
    level->height_m = args[1].as.f32;
    level->arrives = level->tick + (int)(args[count - 1].as.f32 / TICK_S);
    level->trips++;
}

static void take_cue(void *user, const MoaValue *args, size_t count) {
    Level *level = user;
    (void)args;
    (void)count;
    level->cues++;
}

static void do_nothing(void *user, const MoaValue *args, size_t count) {
    (void)user;
    (void)args;
    (void)count;
}

static bool zone(void *user, const MoaValue *args, size_t count, MoaValue *result, void *bytes) {
    static const Zone VALUES = {.wait_s = 1.0F, .once = true};
    (void)user;
    (void)args;
    memcpy(bytes, &VALUES, sizeof VALUES);
    return count == 1 && result->size == sizeof VALUES;
}

static bool lift_path(void *user, const MoaValue *args, size_t count, MoaValue *result, void *bytes) {
    static const LiftPath VALUES = {.rise_m = 4.0F, .move_s = 2.0F, .go_delay_s = 0.5F, .return_delay_s = 1.0F};
    (void)user;
    (void)args;
    memcpy(bytes, &VALUES, sizeof VALUES);
    return count == 1 && result->size == sizeof VALUES;
}

// A command runs after its handler, and no handler may start inside it. The game keeps the signal
// and sends the event itself.
static void signal_links(void *user, const MoaValue *args, size_t count) {
    Level *level = user;
    level->signalled = count == 2 && args[0].as.entity == ZONE;
}

static bool modes(void *user, const MoaValue *args, size_t count, MoaValue *result, void *bytes) {
    (void)user;
    (void)args;
    (void)bytes;
    result->as.natural = 1;
    return count == 1;
}

static bool mode(void *user, const MoaValue *args, size_t count, MoaValue *result, void *bytes) {
    static const WeaponMode VALUES = {.trigger = 1,
                                      .damage = 10.0F,
                                      .interval_s = 0.25F,
                                      .reload_s = 0.5F,
                                      .pellets = 1,
                                      .cost = 1,
                                      .needed = 1,
                                      .magazine = 4};
    (void)user;
    memcpy(bytes, &VALUES, sizeof VALUES);
    return count == 2 && args[1].as.natural == 0 && result->size == sizeof VALUES;
}

static bool reserve(void *user, const MoaValue *args, size_t count, MoaValue *result, void *bytes) {
    const Level *level = user;
    (void)args;
    (void)bytes;
    result->as.integer = level->reserve;
    return count == 2;
}

static void spend(void *user, const MoaValue *args, size_t count) {
    Level *level = user;
    level->reserve -= (int)args[count - 1].as.integer;
}

static void fire(void *user, const MoaValue *args, size_t count) {
    Level *level = user;
    level->shots += count == 5 && args[3].as.f32 == 10.0F;
}

static bool bind_all(MoaRuntime *runtime, Level *level, MoaError *error) {
    static const char ENTITY[] = "engine::entity@1";
    static const char LIGHT[] = "engine::light@1";
    static const char MECHANISM[] = "play::mechanism@1";
    static const char GUN[] = "play::weapon@1";
    return moa_bind_query(runtime, ENTITY, "may_act", may_act, level, error) &&
           moa_bind_query(runtime, ENTITY, "at_goal", at_goal, level, error) &&
           moa_bind_command(runtime, ENTITY, "travel", travel, level, error) &&
           moa_bind_command(runtime, "engine::sound@1", "play", take_cue, level, error) &&
           moa_bind_command(runtime, LIGHT, "flash", do_nothing, level, error) &&
           moa_bind_command(runtime, LIGHT, "set_group", do_nothing, level, error) &&
           moa_bind_command(runtime, "play::damage@1", "hurt", do_nothing, level, error) &&
           moa_bind_query(runtime, MECHANISM, "zone", zone, level, error) &&
           moa_bind_query(runtime, MECHANISM, "path", lift_path, level, error) &&
           moa_bind_command(runtime, MECHANISM, "signal", signal_links, level, error) &&
           moa_bind_query(runtime, GUN, "modes", modes, level, error) &&
           moa_bind_query(runtime, GUN, "mode", mode, level, error) &&
           moa_bind_query(runtime, GUN, "reserve", reserve, level, error) &&
           moa_bind_command(runtime, GUN, "spend", spend, level, error) &&
           moa_bind_command(runtime, GUN, "fire", fire, level, error);
}

static size_t read_bytes(const char *folder, const char *name, char *out) {
    char path[1024];
    (void)snprintf(path, sizeof path, "%s%s%s", folder, name[0] == '\0' ? "" : "/", name);
    FILE *file = fopen(path, "rb");
    const size_t size = file == nullptr ? 0 : fread(out, 1, MAX_BYTES, file);
    if (file != nullptr) {
        (void)fclose(file);
    }
    if (size == 0) {
        (void)fprintf(stderr, "level_test: cannot read %s\n", path);
        exit(EXIT_FAILURE);
    }
    return size;
}

static MoaInstance *place(MoaRuntime *runtime, const char *folder, const char *file, const char *behavior,
                          MoaEntity entity) {
    static const char *const GRANTS[] = {"engine::entity@1", "engine::light@1",   "engine::sound@1",
                                         "play::damage@1",   "play::mechanism@1", "play::weapon@1"};
    static char wasm[MAX_BYTES];
    MoaError error = {};
    const size_t size = read_bytes(folder, file, wasm);
    MoaModule *module = moa_module_load(runtime, wasm, size, GRANTS, sizeof GRANTS / sizeof *GRANTS, &error);
    MoaInstance *instance = module == nullptr ? nullptr : moa_attach(module, behavior, entity, &error);
    if (instance == nullptr) {
        (void)fprintf(stderr, "level_test: %s: %s\n", file, error.text);
        exit(EXIT_FAILURE);
    }
    return instance;
}

static void add_digest(Level *level, const MoaInstance *instance) {
    size_t size = 0;
    const uint8_t *state = moa_state(instance, &size);
    for (size_t i = 0; i < size; i++) {
        level->digest = (level->digest ^ state[i]) * 0x100000001B3U;
    }
}

static void send(Level *level, MoaInstance *instance, int event, const MoaValue *args, size_t count) {
    const MoaOutcome outcome = moa_send(instance, event, args, count);
    expect(outcome.status == MOA_DONE, "a handler did not end well");
    level->fuel += outcome.fuel;
    level->steps += outcome.steps;
}

static Level play(const char *table_path, const char *folder) {
    static char table[MAX_BYTES];
    Level level = {.reserve = 6, .digest = 0xCBF29CE484222325U};
    const MoaHost host = {.user = &level,
                          .alive = alive,
                          .report = report_fault,
                          .limits = {.memory_pages = 1,
                                     .state_bytes = 128,
                                     .stack_bytes = 1024,
                                     .commands_per_event = 8,
                                     .fuel_per_event = 500,
                                     .steps_per_event = 20000}};
    MoaError error = {};
    const size_t size = read_bytes(table_path, "", table);
    MoaRuntime *runtime = moa_runtime_new(&host, table, size, &error);
    if (runtime == nullptr || !bind_all(runtime, &level, &error)) {
        (void)fprintf(stderr, "level_test: %s\n", error.text);
        exit(EXIT_FAILURE);
    }
    MoaInstance *trigger = place(runtime, folder, "trigger.wasm", "Trigger", ZONE);
    MoaInstance *lift = place(runtime, folder, "lift.wasm", "Lift", LIFT);
    MoaInstance *weapon = place(runtime, folder, "weapon.wasm", "Weapon", WEAPON);
    const int start = moa_event(runtime, "engine::entity@1", "start");
    const int tick = moa_event(runtime, "engine::entity@1", "tick");
    const int touch = moa_event(runtime, "engine::entity@1", "touch");
    const int signalled = moa_event(runtime, "play::mechanism@1", "signalled");
    const int pressed = moa_event(runtime, "play::weapon@1", "trigger");
    const MoaValue player = moa_entity(PLAYER);
    const MoaValue dt = moa_f32(TICK_S);
    const MoaValue down[] = {moa_u32(0), moa_bool(true)};
    expect(moa_send_all(runtime, start, nullptr, 0) == 0, "an entity faulted at the start");
    for (level.tick = 0; level.tick < TICKS; level.tick++) {
        moa_runtime_set_tick(runtime, (uint64_t)level.tick);
        if (level.tick == 2) {
            send(&level, weapon, pressed, down, 2);
        }
        if (level.tick >= 4 && level.tick < 8) {
            send(&level, trigger, touch, &player, 1); // the player stands in the zone for four ticks
        }
        if (level.signalled) {
            level.signalled = false;
            send(&level, lift, signalled, &player, 1);
        }
        send(&level, trigger, tick, &dt, 1);
        send(&level, lift, tick, &dt, 1);
        send(&level, weapon, tick, &dt, 1);
        add_digest(&level, trigger);
        add_digest(&level, lift);
        add_digest(&level, weapon);
        if (level.tick == 40) {
            expect(level.height_m == 4.0F && level.trips == 1, "the lift is up after the signal");
        }
    }
    MoaValue phase = {};
    expect(moa_state_field(lift, "phase", &phase) && phase.kind == MOA_ENUM && phase.as.natural == 0,
           "the lift is home at the end");
    moa_runtime_free(runtime);
    return level;
}

int main(int argc, char **argv) {
    if (argc != 3) {
        (void)fputs("usage: level_test <moa.capabilities.json> <folder with the modules>\n", stderr);
        return 2;
    }
    const Level first = play(argv[1], argv[2]);
    const Level second = play(argv[1], argv[2]);
    expect(first.faults == 0, "a handler faulted");
    expect(first.trips == 2 && first.height_m == 0.0F, "the lift goes up and comes back once");
    expect(first.shots == 6 && first.reserve == 0, "the weapon fires each round of its pool once");
    expect(first.digest == second.digest && first.fuel == second.fuel && first.steps == second.steps &&
               first.cues == second.cues,
           "two runs differ");
    (void)printf("level_test: %d ticks, %d shots, %d trips, %llu fuel, %llu steps, digest %016llx\n", TICKS,
                 first.shots, first.trips, (unsigned long long)first.fuel, (unsigned long long)first.steps,
                 (unsigned long long)first.digest);
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
