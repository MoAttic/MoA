/* The MoA runtime for a host written in C or C++.
 *
 * A host gives its capability table, binds a function to each entry a module uses, loads modules
 * that `moa build` made and sends events. runtime/README.md shows a whole host.
 *
 * One runtime belongs to one thread at a time. Two runtimes share nothing.
 */
#ifndef MOA_H
#define MOA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MoaRuntime MoaRuntime;
typedef struct MoaModule MoaModule;
typedef struct MoaInstance MoaInstance;

/* A handle of the host. 0 is never an entity. */
typedef uint64_t MoaEntity;

typedef enum MoaKind {
    MOA_NONE,
    MOA_BOOL,
    MOA_I8,
    MOA_I16,
    MOA_I32,
    MOA_I64,
    MOA_U8,
    MOA_U16,
    MOA_U32,
    MOA_U64,
    MOA_F32,
    MOA_F64,
    MOA_ENTITY,
    MOA_STR,
    MOA_ENUM,
    MOA_STRUCT,
    MOA_ARRAY
} MoaKind;

/* One value. The kind says which member holds it:
 *   MOA_BOOL                              boolean
 *   MOA_I8 to MOA_I64                     integer
 *   MOA_U8 to MOA_U64                     natural
 *   MOA_ENUM                              integer
 *   MOA_F32, MOA_F64                      f32, f64
 *   MOA_ENTITY                            entity
 *   MOA_STR, MOA_STRUCT and MOA_ARRAY     bytes and size
 * A struct has the layout of the C struct with the same fields. Bytes are valid during a call. */
typedef struct MoaValue {
    MoaKind kind;
    union {
        bool boolean;
        int64_t integer;
        uint64_t natural;
        float f32;
        double f64;
        MoaEntity entity;
    } as;
    const void *bytes;
    size_t size;
} MoaValue;

typedef struct MoaError {
    int code; /* a code of docs/specification/MoaConformance.md */
    char text[240];
} MoaError;

/* Every limit must be above 0. A missing limit is an error. */
typedef struct MoaLimits {
    uint32_t memory_pages;       /* pages of 64 KiB of one module */
    uint32_t state_bytes;        /* the state of one entity */
    uint32_t stack_bytes;        /* the deepest stack of a handler */
    uint32_t commands_per_event; /* fault 6004 */
    uint64_t fuel_per_event;     /* fault 6001, counted by the module */
    uint64_t steps_per_event;    /* fault 6001, counted by the runtime for each instruction */
} MoaLimits;

typedef struct MoaFault {
    int code; /* 6001 to 6006 */
    MoaInstance *instance;
    MoaEntity entity;
    const char *behavior; /* the entity name in the source, without a zero at its end */
    size_t behavior_size;
    const char *event;
    size_t event_size;
    uint64_t tick;
    uint32_t line; /* of the source, or 0 when the module does not say */
} MoaFault;

typedef struct MoaHost {
    void *user;                                        /* goes to the two functions below */
    bool (*alive)(void *user, MoaEntity entity);       /* required */
    void (*report)(void *user, const MoaFault *fault); /* required */
    MoaLimits limits;
} MoaHost;

/* Answers a query. It must not change the world. The result has its kind set, and for a struct
 * bytes to write to. False is fault 6005. */
typedef bool (*MoaQuery)(void *user, const MoaValue *args, size_t count, MoaValue *result, void *result_bytes);

/* Carries out a command after its handler ended without a fault. */
typedef void (*MoaCommand)(void *user, const MoaValue *args, size_t count);

typedef enum MoaStatus {
    MOA_DONE,         /* the handler ran */
    MOA_UNHANDLED,    /* the behavior has no handler for the event */
    MOA_FAULTED,      /* the handler faulted, its state is unchanged */
    MOA_STOPPED,      /* an earlier fault stopped the entity */
    MOA_BUSY,         /* a handler or a command of this runtime runs */
    MOA_BAD_ARGUMENTS /* the arguments do not fit the event */
} MoaStatus;

typedef struct MoaOutcome {
    MoaStatus status;
    int fault;     /* 0 or 6001 to 6006 */
    uint64_t fuel; /* what the handler used */
    uint64_t steps;
    uint32_t commands;
} MoaOutcome;

/* What the host runs. State that others hold too, or that a record holds, cannot change its rules. */
typedef enum MoaSession {
    MOA_SESSION_LOCAL,
    MOA_SESSION_NETWORKED, /* a networked match, refused with 5006 */
    MOA_SESSION_REPLAY     /* a replay, refused with 5006 */
} MoaSession;

typedef enum MoaReloadResult {
    MOA_REFUSED, /* the old module goes on with its state unchanged */
    MOA_SWAPPED
} MoaReloadResult;

/* A state field that the new module does not have and no migrate block took. */
typedef struct MoaDropped {
    const char *behavior;
    const char *field;
    size_t count; /* of the instances that lost it */
} MoaDropped;

/* The record of docs/specification/MoaHotReload.md without the name of the file. */
typedef struct MoaReload {
    MoaReloadResult result;
    MoaError error; /* code 0 and no text after a swap */
    uint32_t line;  /* where a migrate block of the new file faulted, or 0 */
    uint64_t tick;
    char digest[65];           /* SHA-256 of the new module, in hexadecimal */
    size_t entities;           /* instances of the module */
    const MoaDropped *dropped; /* valid until the next reload in this runtime */
    size_t dropped_count;
    uint64_t verify_us; /* the measured time of each step, in microseconds */
    uint64_t migrate_us;
    uint64_t swap_us;
} MoaReload;

/* Reads moa.capabilities.json. Gives null and an error when the table or a limit is not valid. */
MoaRuntime *moa_runtime_new(const MoaHost *host, const char *table, size_t size, MoaError *error);
void moa_runtime_free(MoaRuntime *runtime);

/* The tick that fault records name. */
void moa_runtime_set_tick(MoaRuntime *runtime, uint64_t tick);

/* Binds a function of the table, such as "engine::sound@1" and "play". False with an error when the
 * table has no such query or command. The user pointer goes to the function. */
bool moa_bind_query(MoaRuntime *runtime, const char *module, const char *name, MoaQuery query, void *user,
                    MoaError *error);
bool moa_bind_command(MoaRuntime *runtime, const char *module, const char *name, MoaCommand command, void *user,
                      MoaError *error);

/* An event of the table for moa_send, or -1. */
int moa_event(const MoaRuntime *runtime, const char *module, const char *name);

/* Verifies a module and copies it. The grants name the host modules it may use, such as
 * "engine::sound@1". A function it imports must be bound before. */
MoaModule *moa_module_load(MoaRuntime *runtime, const void *wasm, size_t size, const char *const *grants,
                           size_t grant_count, MoaError *error);

/* Puts a new version of a file in the place of a module, between two ticks. The module and its
 * instances keep their pointers. Each instance keeps its state by the rules of
 * docs/specification/MoaHotReload.md, and one that had faulted gets events again. A refusal changes
 * nothing. The grants are those of moa_module_load. After a swap, bytes that moa_state gave and the
 * names in a MoaFault are gone. While a handler or a command runs, a reload is refused with 4005. */
MoaReload moa_module_reload(MoaModule *module, const void *wasm, size_t size, const char *const *grants,
                            size_t grant_count, MoaSession session);

/* Frees a module and detaches all its instances. False while a handler runs. */
bool moa_module_free(MoaModule *module);

/* Attaches an entity declaration of a module to an entity of the host, with a new state. It sends
 * no event. */
MoaInstance *moa_attach(MoaModule *module, const char *behavior, MoaEntity entity, MoaError *error);

/* Ends an instance. A command may detach any instance, also the one that sent it. */
void moa_detach(MoaInstance *instance);

/* Runs the handler of one instance. */
MoaOutcome moa_send(MoaInstance *instance, int event, const MoaValue *args, size_t count);

/* Runs the handlers of all instances, by entity and then in the order they were attached. Gives the
 * number that faulted, or -1 when nothing ran because the runtime is busy or an argument is wrong.
 * An instance that is attached during the call gets the next event. */
int moa_send_all(MoaRuntime *runtime, int event, const MoaValue *args, size_t count);

MoaEntity moa_instance_entity(const MoaInstance *instance);
bool moa_instance_stopped(const MoaInstance *instance);

/* The state for a hash, a save or a rollback. It has the layout of the C struct with its fields. */
const void *moa_state(const MoaInstance *instance, size_t *size);

/* Puts a state of the same behavior back. False when the size differs or a handler runs. */
bool moa_state_restore(MoaInstance *instance, const void *bytes, size_t size, bool stopped);

/* Reads one state field. False when there is none. */
bool moa_state_field(const MoaInstance *instance, const char *name, MoaValue *out);

/* Values for arguments. */
static inline MoaValue moa_bool(bool value) {
    MoaValue out = {MOA_BOOL, {false}, NULL, 0};
    out.as.boolean = value;
    return out;
}

static inline MoaValue moa_i32(int32_t value) {
    MoaValue out = {MOA_I32, {false}, NULL, 0};
    out.as.integer = value;
    return out;
}

static inline MoaValue moa_u32(uint32_t value) {
    MoaValue out = {MOA_U32, {false}, NULL, 0};
    out.as.natural = value;
    return out;
}

static inline MoaValue moa_f32(float value) {
    MoaValue out = {MOA_F32, {false}, NULL, 0};
    out.as.f32 = value;
    return out;
}

static inline MoaValue moa_entity(MoaEntity value) {
    MoaValue out = {MOA_ENTITY, {false}, NULL, 0};
    out.as.entity = value;
    return out;
}

#ifdef __cplusplus
}
#endif

#endif
