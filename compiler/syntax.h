// Tokens and the syntax tree. docs/specification/MoaGrammar.md defines both.
#ifndef MOA_COMPILER_SYNTAX_H
#define MOA_COMPILER_SYNTAX_H

#include "compiler.h"

typedef enum {
    TOKEN_END,
    TOKEN_NEWLINE,
    TOKEN_IDENT,
    TOKEN_INT,
    TOKEN_FLOAT,
    TOKEN_STRING,
    // Reserved words, in the order of WORDS in lexer.c.
    WORD_AS,
    WORD_BREAK,
    WORD_CONST,
    WORD_CONTINUE,
    WORD_ELSE,
    WORD_ENUM,
    WORD_FALSE,
    WORD_FN,
    WORD_FOR,
    WORD_IF,
    WORD_IN,
    WORD_LET,
    WORD_MATCH,
    WORD_RETURN,
    WORD_SELF,
    WORD_STRUCT,
    WORD_TRUE,
    WORD_USE,
    WORD_VAR,
    WORD_WHILE,
    // Marks, in the order of MARKS in lexer.c.
    MARK_SHL_SET,
    MARK_SHR_SET,
    MARK_PATH,
    MARK_ARROW,
    MARK_RANGE,
    MARK_OR,
    MARK_AND,
    MARK_EQUAL,
    MARK_UNEQUAL,
    MARK_LESS_EQUAL,
    MARK_GREATER_EQUAL,
    MARK_SHL,
    MARK_SHR,
    MARK_ADD_SET,
    MARK_SUB_SET,
    MARK_MUL_SET,
    MARK_DIV_SET,
    MARK_REM_SET,
    MARK_AND_SET,
    MARK_OR_SET,
    MARK_XOR_SET,
    MARK_LESS,
    MARK_GREATER,
    MARK_SET,
    MARK_ADD,
    MARK_SUB,
    MARK_MUL,
    MARK_DIV,
    MARK_REM,
    MARK_BIT_AND,
    MARK_BIT_OR,
    MARK_BIT_XOR,
    MARK_NOT,
    MARK_BIT_NOT,
    MARK_DOT,
    MARK_COMMA,
    MARK_COLON,
    MARK_SEMICOLON,
    MARK_OPEN,
    MARK_CLOSE,
    MARK_OPEN_INDEX,
    MARK_CLOSE_INDEX,
    MARK_OPEN_BLOCK,
    MARK_CLOSE_BLOCK,
} TokenKind;

// Bytes of the source, and the line of the first one.
typedef struct {
    uint32_t at;
    uint32_t end;
    uint32_t line;
} Range;

typedef struct {
    TokenKind kind;
    Range range;
    Text text;
} Token;

typedef struct {
    Arena *arena;
    Text source;
    Diagnostics *out;
} Report;

// Adds a diagnostic and returns false.
[[gnu::format(printf, 4, 5)]] bool report(const Report *to, int code, Range range, const char *format, ...);

[[nodiscard]] bool lex(const Report *to, Token **out, size_t *count);

typedef struct Expr Expr;
typedef struct TypeNode TypeNode;
typedef struct Statement Statement;
typedef struct Block Block;
typedef struct Function Function;
typedef struct ConstDecl ConstDecl;
typedef struct EntityDecl EntityDecl;
typedef struct Local Local;
typedef struct Value Value;

// One or two names with :: between them. Three or more are kept as a count, since no name has them.
typedef struct {
    Text first;
    Text second;
    size_t count;
    Range range;
} Path;

struct TypeNode {
    Range range;
    Text name; // or an array of an element and a count
    TypeNode *element;
    Expr *count;
};

typedef enum {
    EXPR_INT,
    EXPR_FLOAT,
    EXPR_STRING,
    EXPR_BOOL,
    EXPR_SELF,
    EXPR_PATH,
    EXPR_CALL,
    EXPR_LIST,   // [a, b]
    EXPR_REPEAT, // [a; n]
    EXPR_UNARY,
    EXPR_BINARY,
    EXPR_CAST,
    EXPR_FIELD,
    EXPR_INDEX,
} ExprKind;

typedef enum {
    BUILTIN_NONE,
    BUILTIN_SQRT,
    BUILTIN_ABS,
    BUILTIN_FLOOR,
    BUILTIN_CEIL,
    BUILTIN_TRUNC,
    BUILTIN_ROUND_EVEN,
    BUILTIN_MIN,
    BUILTIN_MAX,
    BUILTIN_LEN,
} Builtin;

// What the checker found a name to be.
typedef enum {
    MEANS_NOTHING,
    MEANS_LOCAL,
    MEANS_CONST,
    MEANS_VARIANT,
    MEANS_STATE,    // EXPR_FIELD on self
    MEANS_FUNCTION, // EXPR_CALL from here on
    MEANS_HOST,
    MEANS_BUILTIN,
    MEANS_STRUCT,
} Meaning;

struct Expr {
    ExprKind kind;
    Range range;
    TokenKind op;        // EXPR_UNARY and EXPR_BINARY
    Expr *left;          // the operand, the base of a field or an index, the element of a repeat
    Expr *right;         // the second operand, the index, the count of a repeat
    Path path;           // EXPR_PATH and EXPR_CALL
    bool on_self;        // self.name(...)
    bool negative;       // a minus stands before the EXPR_INT
    bool too_large;      // an EXPR_INT past 64 bits
    uint64_t number;     // EXPR_INT, and 0 or 1 of EXPR_BOOL
    Text text;           // the digits of EXPR_FLOAT, the bytes of EXPR_STRING, the name of EXPR_FIELD
    TypeNode *type_node; // EXPR_CAST
    Expr *args;          // of a call or a list
    size_t arg_count;
    Expr *next;      // the next argument
    Text arg_name;   // empty without one
    Range arg_range; // of the name

    // From the checker.
    const Type *type;
    Meaning meaning;
    const Local *local;
    ConstDecl *constant;
    uint64_t variant;
    const TypeField *field;  // EXPR_FIELD
    const TypeField *target; // the field that an argument of a struct value fills
    Function *function;
    const HostFunction *host;
    Builtin builtin;
};

struct Local {
    Text name;
    Range range;
    const Type *type;
    bool changes; // var
    // From the emitter.
    bool in_frame;  // a compound value of this function
    uint32_t place; // the offset in the frame, or the WebAssembly local of a scalar or an address
};

typedef struct Param Param;

struct Param {
    Text name;
    Range range;
    TypeNode *type_node;
    Local local;
    Param *next;
};

typedef struct Pattern Pattern;

struct Pattern {
    Range range;
    Expr *value; // EXPR_PATH, EXPR_INT or EXPR_BOOL
    uint64_t bits;
    Pattern *next;
};

typedef struct Arm Arm;

struct Arm {
    Range range;
    Pattern *patterns; // null for else
    Block *block;
    Arm *next;
};

typedef enum {
    STATEMENT_LET,
    STATEMENT_ASSIGN,
    STATEMENT_CALL,
    STATEMENT_IF,
    STATEMENT_MATCH,
    STATEMENT_WHILE,
    STATEMENT_FOR,
    STATEMENT_RETURN,
    STATEMENT_BREAK,
    STATEMENT_CONTINUE,
    STATEMENT_BLOCK,
} StatementKind;

struct Statement {
    StatementKind kind;
    Range range;
    Statement *next;
    Local local;          // STATEMENT_LET and STATEMENT_FOR
    TypeNode *type_node;  // STATEMENT_LET, or null
    TokenKind op;         // STATEMENT_ASSIGN
    Expr *place;          // STATEMENT_ASSIGN
    Expr *value;          // the value, call, condition, subject or lower bound
    Expr *bound;          // the upper bound of STATEMENT_FOR
    Block *block;         // the body
    Statement *otherwise; // STATEMENT_IF: a STATEMENT_IF or a STATEMENT_BLOCK
    Arm *arms;
};

struct Block {
    Range range;
    Statement *first;
};

typedef struct UseDecl UseDecl;

struct UseDecl {
    Range range;
    Text path; // with its ::
    Text name;
    Range name_range;
    const HostModule *module;
    UseDecl *next;
};

struct ConstDecl {
    Text name;
    Range range;
    TypeNode *type_node;
    Expr *value;
    ConstDecl *next;
    unsigned state;     // 0 not checked, 1 being checked, 2 checked
    const Type *type;   // null after an error
    const Value *known; // null after an error
};

typedef struct VariantDecl VariantDecl;

struct VariantDecl {
    Text name;
    Range range;
    Expr *value; // or null
    VariantDecl *next;
};

typedef struct EnumDecl EnumDecl;

struct EnumDecl {
    Text name;
    Range range;
    TypeNode *type_node;
    VariantDecl *variants;
    size_t count;
    EnumDecl *next;
    unsigned state;
    Type type;
};

typedef struct StructDecl StructDecl;

struct StructDecl {
    Text name;
    Range range;
    Param *fields;
    StructDecl *next;
    unsigned state;
    Type type;
};

typedef enum {
    FUNCTION_PLAIN,
    FUNCTION_ENTITY,
    FUNCTION_HANDLER,
    FUNCTION_MIGRATE,
} FunctionKind;

typedef struct CallEdge CallEdge;

struct CallEdge {
    Function *target;
    Range range;
    CallEdge *next;
};

struct Function {
    FunctionKind kind;
    Text name;
    Range range;
    Param *params;
    TypeNode *result_node; // or null
    Block *body;
    EntityDecl *entity;
    Function *next; // in the file or the entity
    // From the checker.
    const Type *result;
    const HostEvent *event;
    CallEdge *calls;
    const HostFunction *host_call; // one that it calls itself
    unsigned state;
    bool reaches_host;
    // From the emitter.
    void *emitted;
};

typedef struct StateField StateField;

struct StateField {
    Text name;
    Range range;
    TypeNode *type_node;
    Expr *value;
    StateField *next;
    const Type *type;
};

struct EntityDecl {
    Text name;
    Range range;
    StateField *fields;
    Function *functions; // functions, handlers and migrate blocks in source order
    EntityDecl *next;
    Range state_range; // of the state block, with line 0 without one
    Range late_state;  // of one that is second or not first, with line 0 without one
    // From the checker.
    TypeField *layout;
    uint32_t field_count;
    uint32_t size;
};

typedef struct {
    UseDecl *uses;
    ConstDecl *constants;
    EnumDecl *enums;
    StructDecl *structs;
    Function *functions;
    EntityDecl *entities;
} File;

[[nodiscard]] bool parse(const Report *to, const Token *tokens, size_t count, File *out);

#endif
