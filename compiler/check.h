// Names, types and constants of a file. docs/specification/MoaSemantics.md defines the rules.
#ifndef MOA_COMPILER_CHECK_H
#define MOA_COMPILER_CHECK_H

#include "syntax.h"

// A constant. An integer is extended to 64 bits by the sign of its type and a float is its bits.
struct Value {
    const Type *type;
    uint64_t bits;
    Text text;          // TYPE_STR
    const Value *parts; // fields or elements
    bool repeated;      // every element is the first part
};

typedef struct {
    Arena *arena;
    Report report;
    const Package *package;
    File file;
    const Type **types; // the enums and structs in use, each after those it uses
    uint32_t type_count;
    uint32_t type_room;
} Program;

// Fills in what the emitter needs. False when it reported something.
[[nodiscard]] bool check(Program *program);

// The value of a checked expression. False when it is no constant expression.
[[nodiscard]] bool constant_value(Arena *arena, const Expr *expr, Value *out);

// Writes a constant in its layout. The place is zero before.
void value_write(const Value *value, uint8_t *to);

// The state fields that a checked migrate block assigns on every path, by their index and rising.
[[nodiscard]] const uint32_t *assigned_fields(Arena *arena, const Function *block, uint32_t *count);

// Keeps the low bits of an integer type and extends them by its sign.
[[nodiscard]] uint64_t wrap_integer(const Type *type, uint64_t bits);

// Reads the digits of a FloatLit. False when the value is past the range of the type.
[[nodiscard]] bool read_float(Arena *arena, Text digits, const Type *type, uint64_t *bits);

// What the parts of the checker share.

typedef enum {
    SYMBOL_MODULE,
    SYMBOL_CONST,
    SYMBOL_ENUM,
    SYMBOL_STRUCT,
    SYMBOL_FUNCTION,
    SYMBOL_ENTITY,
} SymbolKind;

typedef struct {
    SymbolKind kind;
    Text name;
    union {
        UseDecl *use;
        ConstDecl *constant;
        EnumDecl *enumeration;
        StructDecl *structure;
        Function *function;
        EntityDecl *entity;
    } as;
} Symbol;

typedef struct {
    Program *program;
    Arena *arena;
    Symbol *symbols;
    size_t symbol_count;
    const Local **locals; // those in scope
    size_t local_count;
    size_t local_room;
    const Type **arrays;
    size_t array_count;
    size_t array_room;
    Function *function; // the one that is checked, or null
    EntityDecl *entity; // whose self is in scope, or null
    unsigned loops;
} Checker;

[[gnu::format(printf, 4, 5)]] void complain(const Checker *in, int code, Range range, const char *format, ...);

[[nodiscard]] const Symbol *find_symbol(const Checker *in, Text name);
[[nodiscard]] Builtin find_builtin(Text name);

// Refuses a name that stands for something else already.
bool check_new_name(const Checker *in, Text name, Range range);

void add_type(Program *program, const Type *type);

// Each gives null after a report.
[[nodiscard]] const Type *resolve_type(Checker *in, const TypeNode *node);
[[nodiscard]] const Type *resolve_array(Checker *in, const Type *element, Expr *count, Range range);
[[nodiscard]] const Type *resolve_struct(Checker *in, StructDecl *decl);
[[nodiscard]] const Type *resolve_enum(Checker *in, EnumDecl *decl);
[[nodiscard]] const Type *resolve_const(Checker *in, ConstDecl *decl);
[[nodiscard]] const Type *array_type(Checker *in, const Type *element, uint32_t count, Range range);

// Checks an expression and gives its type, TYPE_NONE for a call without a result. The wanted type
// gives a literal its type. It may be null, and another type may come back.
[[nodiscard]] const Type *check_expr(Checker *in, Expr *expr, const Type *want);

// The same, and reports another type than the wanted one.
bool expect(Checker *in, Expr *expr, const Type *want);

// Checks two operands that need one type. Gives null after a report.
[[nodiscard]] const Type *check_pair(Checker *in, Expr *left, Expr *right, const Type *want);

// Checks a constant expression of a type.
bool check_constant(Checker *in, Expr *expr, const Type *want, Value *out);

void check_body(Checker *in, Function *function);

#endif
