// Reads the JSON files that MoA shares: the package manifest, the host table and the cases.
#ifndef MOA_CONTRACT_JSON_H
#define MOA_CONTRACT_JSON_H

#include "text.h"

typedef enum {
    JSON_NULL,
    JSON_BOOL,
    JSON_INTEGER,
    JSON_FLOAT,
    JSON_STRING,
    JSON_ARRAY,
    JSON_OBJECT,
} JsonKind;

typedef struct Json Json;

struct Json {
    JsonKind kind;
    bool truth;
    int64_t integer; // JSON_INTEGER
    double number;   // JSON_INTEGER and JSON_FLOAT
    Text text;       // JSON_STRING, and the digits of a number
    Text key;        // the name of a member of an object
    size_t count;    // JSON_ARRAY and JSON_OBJECT
    const Json *first;
    const Json *next;
};

// Returns null with a reason when the text is not one JSON value or an object repeats a key.
[[nodiscard]] const Json *json_read(Arena *arena, Text text, Problem *why);

// The member of an object, or null.
[[nodiscard]] const Json *json_get(const Json *object, const char *key);

// True when the value is an object with exactly these keys, given with a null at the end.
[[nodiscard]] bool json_has_keys(const Json *value, const char *what, const char *const *keys, Problem *why);

#endif
