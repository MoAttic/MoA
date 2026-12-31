// Builds the syntax tree. Each function reads one rule of docs/specification/MoaGrammar.md.
// After the first error every token looks like the end of the file, so all loops end.
#include "syntax.h"

enum { MAX_NESTING = 200, SYNTAX = 2001, LONE_ELSE = 2002, CHAINED = 2003 };

typedef struct {
    const Report *report;
    Arena *arena;
    const Token *tokens;
    size_t count;
    size_t at;
    unsigned depth;
    bool failed;
} Parser;

static const Token *here(const Parser *in) {
    return &in->tokens[in->failed ? in->count - 1 : in->at];
}

static TokenKind kind(const Parser *in) {
    return here(in)->kind;
}

static TokenKind kind_after(const Parser *in) {
    const size_t next = in->at + 1 < in->count ? in->at + 1 : in->count - 1;
    return in->failed ? TOKEN_END : in->tokens[next].kind;
}

static void fail(Parser *in, int code, const char *wanted) {
    if (in->failed) {
        return;
    }
    const Token *token = here(in);
    if (token->kind == TOKEN_NEWLINE) {
        (void)report(in->report, code, token->range, "the line ends here, but %s", wanted);
    } else if (token->kind == TOKEN_END) {
        (void)report(in->report, code, token->range, "the file ends here, but %s", wanted);
    } else {
        (void)report(in->report, code, token->range, "'%.*s' cannot stand here, %s", (int)token->text.size,
                     token->text.at, wanted);
    }
    in->failed = true;
}

static const Token *advance(Parser *in) {
    const Token *token = here(in);
    if (!in->failed && in->at + 1 < in->count) {
        in->at++;
    }
    return token;
}

static bool take(Parser *in, TokenKind wanted) {
    if (kind(in) != wanted) {
        return false;
    }
    (void)advance(in);
    return true;
}

static void need(Parser *in, TokenKind wanted, const char *what) {
    if (!take(in, wanted)) {
        fail(in, SYNTAX, what);
    }
}

static const Token *need_name(Parser *in) {
    if (kind(in) != TOKEN_IDENT) {
        fail(in, SYNTAX, "a name is missing");
    }
    return advance(in);
}

static bool enter(Parser *in) {
    if (++in->depth > MAX_NESTING) {
        fail(in, SYNTAX, "the code nests deeper than 200 levels");
    }
    return !in->failed;
}

// Closes a range at the end of the last token that was read.
static Range close_range(const Parser *in, Range start) {
    start.end = in->at > 0 ? in->tokens[in->at - 1].range.end : start.end;
    return start;
}

static Expr *new_expr(const Parser *in, ExprKind expr_kind, Range range) {
    Expr *expr = arena_take(in->arena, 1, sizeof *expr);
    expr->kind = expr_kind;
    expr->range = range;
    return expr;
}

static Expr *parse_expr(Parser *in);
static Block *parse_block(Parser *in);

static Path parse_path(Parser *in) {
    const Token *first = need_name(in);
    Path path = {.first = first->text, .count = 1, .range = first->range};
    while (take(in, MARK_PATH)) {
        const Token *next = need_name(in);
        path.count++;
        path.second = next->text;
        path.range.end = next->range.end;
    }
    return path;
}

static TypeNode *parse_type(Parser *in) {
    TypeNode *type = arena_take(in->arena, 1, sizeof *type);
    type->range = here(in)->range;
    if (!enter(in)) {
        return type;
    }
    if (take(in, MARK_OPEN_INDEX)) {
        type->element = parse_type(in);
        need(in, MARK_SEMICOLON, "a ';' and the count of the array are missing");
        type->count = parse_expr(in);
        need(in, MARK_CLOSE_INDEX, "a ']' is missing");
    } else {
        if (kind(in) != TOKEN_IDENT) {
            fail(in, SYNTAX, "a type is missing");
        }
        type->name = advance(in)->text;
    }
    type->range = close_range(in, type->range);
    in->depth--;
    return type;
}

static void parse_args(Parser *in, Expr *call) {
    Expr **link = &call->args;
    while (kind(in) != MARK_CLOSE && !in->failed) {
        Text name = {};
        const Range range = here(in)->range;
        if (kind(in) == TOKEN_IDENT && kind_after(in) == MARK_COLON) {
            name = advance(in)->text;
            (void)advance(in);
        }
        Expr *arg = parse_expr(in);
        arg->arg_name = name;
        arg->arg_range = range;
        *link = arg;
        link = &arg->next;
        call->arg_count++;
        if (!take(in, MARK_COMMA)) {
            break;
        }
    }
    need(in, MARK_CLOSE, "a ',' or ')' is missing");
}

static Expr *parse_list(Parser *in, Range range) {
    Expr *list = new_expr(in, EXPR_LIST, range);
    Expr *first = parse_expr(in);
    if (take(in, MARK_SEMICOLON)) {
        list->kind = EXPR_REPEAT;
        list->left = first;
        list->right = parse_expr(in);
    } else {
        list->args = first;
        list->arg_count = 1;
        Expr **link = &first->next;
        while (take(in, MARK_COMMA) && kind(in) != MARK_CLOSE_INDEX) {
            *link = parse_expr(in);
            link = &(*link)->next;
            list->arg_count++;
        }
    }
    need(in, MARK_CLOSE_INDEX, "a ',' or ']' is missing");
    return list;
}

static Expr *parse_integer(Parser *in) {
    const Token *token = advance(in);
    Expr *expr = new_expr(in, EXPR_INT, token->range);
    unsigned base = 10;
    size_t i = 0;
    if (token->text.size > 2 && token->text.at[0] == '0' && (token->text.at[1] == 'x' || token->text.at[1] == 'b')) {
        base = token->text.at[1] == 'x' ? 16 : 2;
        i = 2;
    }
    for (; i < token->text.size; i++) {
        const char c = token->text.at[i];
        if (c == '_') {
            continue;
        }
        // The lexer let digits of the base through alone.
        const unsigned digit = c <= '9' ? (unsigned)(c - '0') : ((unsigned)c | 0x20U) - 'a' + 10;
        expr->too_large = expr->too_large || expr->number > (UINT64_MAX - digit) / base;
        expr->number = expr->number * base + digit;
    }
    return expr;
}

static uint32_t escape_code(const char *at, size_t *size) {
    uint32_t code = 0;
    size_t i = 2;
    for (; at[i] != '}'; i++) {
        const unsigned c = (unsigned char)at[i];
        code = code * 16 + (c <= '9' ? c - '0' : (c | 0x20U) - 'a' + 10);
    }
    *size = i + 1;
    return code;
}

static size_t put_utf8(char *out, uint32_t code) {
    if (code < 0x80U) {
        out[0] = (char)code;
        return 1;
    }
    size_t size = 2;
    if (code >= 0x800U) {
        size = code < 0x10000U ? 3 : 4;
    }
    static const unsigned LEADS[] = {0, 0, 0xC0U, 0xE0U, 0xF0U};
    for (size_t i = size; i > 1; i--) {
        out[i - 1] = (char)(0x80U | (code & 0x3FU));
        code >>= 6U;
    }
    out[0] = (char)(LEADS[size] | code);
    return size;
}

static Expr *parse_string(Parser *in) {
    const Token *token = advance(in);
    Expr *expr = new_expr(in, EXPR_STRING, token->range);
    // An escape is never shorter than the bytes it stands for.
    char *text = arena_take(in->arena, token->text.size + 1, 1);
    size_t size = 0;
    for (size_t i = 1; i + 1 < token->text.size; i++) {
        char c = token->text.at[i];
        if (c == '\\') {
            i++;
            c = token->text.at[i];
            if (c == 'u') {
                size_t used = 0;
                const uint32_t code = escape_code(token->text.at + i, &used);
                size += put_utf8(text + size, code);
                i += used - 1;
                continue;
            }
            if (c == 'n') {
                c = '\n';
            } else if (c == 't') {
                c = '\t';
            }
        }
        text[size++] = c;
    }
    expr->text = (Text){text, size};
    return expr;
}

static Expr *parse_named(Parser *in) {
    const Range start = here(in)->range;
    Expr *expr = new_expr(in, EXPR_PATH, start);
    if (take(in, WORD_SELF)) {
        if (kind(in) != MARK_DOT) {
            expr->kind = EXPR_SELF;
            return expr;
        }
        (void)advance(in);
        const Token *name = need_name(in);
        if (take(in, MARK_OPEN)) {
            expr->kind = EXPR_CALL;
            expr->on_self = true;
            expr->path = (Path){.first = name->text, .count = 1, .range = name->range};
            parse_args(in, expr);
        } else {
            expr->kind = EXPR_FIELD;
            expr->left = new_expr(in, EXPR_SELF, start);
            expr->text = name->text;
        }
    } else {
        expr->path = parse_path(in);
        if (take(in, MARK_OPEN)) {
            expr->kind = EXPR_CALL;
            parse_args(in, expr);
        }
    }
    expr->range = close_range(in, start);
    return expr;
}

static Expr *parse_primary(Parser *in) {
    const Token *token = here(in);
    switch (token->kind) {
    case TOKEN_INT:
        return parse_integer(in);
    case TOKEN_STRING:
        return parse_string(in);
    case TOKEN_FLOAT: {
        Expr *expr = new_expr(in, EXPR_FLOAT, token->range);
        expr->text = advance(in)->text;
        return expr;
    }
    case WORD_TRUE:
    case WORD_FALSE: {
        Expr *expr = new_expr(in, EXPR_BOOL, token->range);
        expr->number = advance(in)->kind == WORD_TRUE;
        return expr;
    }
    case WORD_SELF:
    case TOKEN_IDENT:
        return parse_named(in);
    case MARK_OPEN_INDEX: {
        (void)advance(in);
        Expr *expr = parse_list(in, token->range);
        expr->range = close_range(in, token->range);
        return expr;
    }
    case MARK_OPEN: {
        (void)advance(in);
        Expr *expr = parse_expr(in);
        need(in, MARK_CLOSE, "a ')' is missing");
        return expr;
    }
    default:
        fail(in, SYNTAX, "a value is missing");
        return new_expr(in, EXPR_BOOL, token->range);
    }
}

static Expr *parse_postfix(Parser *in) {
    Expr *expr = parse_primary(in);
    const unsigned depth = in->depth;
    // Each link makes the tree deeper.
    while ((kind(in) == MARK_DOT || kind(in) == MARK_OPEN_INDEX) && enter(in)) {
        const Range start = expr->range;
        if (take(in, MARK_DOT)) {
            Expr *field = new_expr(in, EXPR_FIELD, start);
            field->left = expr;
            field->text = need_name(in)->text;
            expr = field;
        } else {
            (void)advance(in);
            Expr *index = new_expr(in, EXPR_INDEX, start);
            index->left = expr;
            index->right = parse_expr(in);
            need(in, MARK_CLOSE_INDEX, "a ']' is missing");
            expr = index;
        }
        expr->range = close_range(in, start);
    }
    in->depth = depth;
    return expr;
}

static Expr *parse_unary(Parser *in) {
    const Token *token = here(in);
    if (token->kind != MARK_SUB && token->kind != MARK_NOT && token->kind != MARK_BIT_NOT) {
        return parse_postfix(in);
    }
    if (!enter(in)) {
        return new_expr(in, EXPR_BOOL, token->range);
    }
    (void)advance(in);
    Expr *operand = parse_unary(in);
    in->depth--;
    // A minus belongs to an integer, so the smallest value of a type can be written.
    if (token->kind == MARK_SUB && operand->kind == EXPR_INT && !operand->negative) {
        operand->negative = true;
        operand->range = close_range(in, token->range);
        return operand;
    }
    Expr *expr = new_expr(in, EXPR_UNARY, close_range(in, token->range));
    expr->op = token->kind;
    expr->left = operand;
    return expr;
}

static Expr *parse_cast(Parser *in) {
    Expr *expr = parse_unary(in);
    if (!take(in, WORD_AS)) {
        return expr;
    }
    Expr *cast = new_expr(in, EXPR_CAST, expr->range);
    cast->left = expr;
    cast->type_node = parse_type(in);
    cast->range = close_range(in, expr->range);
    return cast;
}

// How tight an operator binds, from 1. 0 is no operator.
static unsigned level(TokenKind op) {
    switch (op) {
    case MARK_OR:
        return 1;
    case MARK_AND:
        return 2;
    case MARK_EQUAL:
    case MARK_UNEQUAL:
    case MARK_LESS:
    case MARK_LESS_EQUAL:
    case MARK_GREATER:
    case MARK_GREATER_EQUAL:
        return 3;
    case MARK_BIT_OR:
        return 4;
    case MARK_BIT_XOR:
        return 5;
    case MARK_BIT_AND:
        return 6;
    case MARK_SHL:
    case MARK_SHR:
        return 7;
    case MARK_ADD:
    case MARK_SUB:
        return 8;
    case MARK_MUL:
    case MARK_DIV:
    case MARK_REM:
        return 9;
    default:
        return 0;
    }
}

static Expr *parse_binary(Parser *in, unsigned least) {
    enum { COMPARE = 3, CAST = 10 };
    if (least == CAST) {
        return parse_cast(in);
    }
    Expr *left = parse_binary(in, least + 1);
    while (level(kind(in)) == least) {
        // A long chain makes a deep tree, so its links count as nesting.
        if (!enter(in)) {
            break;
        }
        const TokenKind op = advance(in)->kind;
        Expr *both = new_expr(in, EXPR_BINARY, left->range);
        both->op = op;
        both->left = left;
        both->right = parse_binary(in, least + 1);
        both->range = close_range(in, left->range);
        left = both;
        if (least == COMPARE && level(kind(in)) == COMPARE) {
            fail(in, CHAINED, "a comparison does not chain");
        }
    }
    return left;
}

static Expr *parse_expr(Parser *in) {
    if (!enter(in)) {
        return new_expr(in, EXPR_BOOL, here(in)->range);
    }
    const unsigned depth = in->depth;
    Expr *expr = parse_binary(in, 1);
    in->depth = depth - 1;
    return expr;
}

static bool is_assign(TokenKind op) {
    return op == MARK_SET || (op >= MARK_ADD_SET && op <= MARK_XOR_SET) || op == MARK_SHL_SET || op == MARK_SHR_SET;
}

static bool is_place(const Expr *expr) {
    while ((expr->kind == EXPR_FIELD || expr->kind == EXPR_INDEX) && expr->left->kind != EXPR_SELF) {
        expr = expr->left;
    }
    return expr->kind == EXPR_FIELD || (expr->kind == EXPR_PATH && expr->path.count == 1);
}

static void parse_let(Parser *in, Statement *out) {
    out->kind = STATEMENT_LET;
    out->local.changes = advance(in)->kind == WORD_VAR;
    const Token *name = need_name(in);
    out->local.name = name->text;
    out->local.range = name->range;
    if (take(in, MARK_COLON)) {
        out->type_node = parse_type(in);
    }
    need(in, MARK_SET, "a '=' with a value is missing");
    out->value = parse_expr(in);
}

static void parse_if(Parser *in, Statement *out) {
    out->kind = STATEMENT_IF;
    (void)advance(in);
    out->value = parse_expr(in);
    out->block = parse_block(in);
    if (kind(in) == TOKEN_NEWLINE && kind_after(in) == WORD_ELSE) {
        (void)advance(in);
        fail(in, LONE_ELSE, "it belongs on the line of the '}' before it");
    }
    if (!take(in, WORD_ELSE)) {
        return;
    }
    Statement *other = arena_take(in->arena, 1, sizeof *other);
    const Range range = here(in)->range;
    out->otherwise = other;
    if (kind(in) == WORD_IF) {
        if (enter(in)) {
            parse_if(in, other);
            in->depth--;
        }
    } else {
        other->kind = STATEMENT_BLOCK;
        other->block = parse_block(in);
    }
    other->range = close_range(in, range);
}

static Pattern *parse_pattern(Parser *in) {
    Pattern *pattern = arena_take(in->arena, 1, sizeof *pattern);
    const Token *token = here(in);
    pattern->range = token->range;
    if (token->kind == TOKEN_IDENT) {
        pattern->value = new_expr(in, EXPR_PATH, token->range);
        pattern->value->path = parse_path(in);
    } else if (token->kind == TOKEN_INT || (token->kind == MARK_SUB && kind_after(in) == TOKEN_INT)) {
        (void)take(in, MARK_SUB);
        pattern->value = parse_integer(in);
        pattern->value->negative = token->kind == MARK_SUB;
    } else {
        if (token->kind != WORD_TRUE && token->kind != WORD_FALSE) {
            fail(in, SYNTAX, "a variant, an integer, true, false or else is missing");
        }
        pattern->value = new_expr(in, EXPR_BOOL, token->range);
        pattern->value->number = advance(in)->kind == WORD_TRUE;
    }
    pattern->range = close_range(in, token->range);
    pattern->value->range = pattern->range;
    return pattern;
}

static void parse_match(Parser *in, Statement *out) {
    out->kind = STATEMENT_MATCH;
    (void)advance(in);
    out->value = parse_expr(in);
    need(in, MARK_OPEN_BLOCK, "a '{' is missing");
    Arm **link = &out->arms;
    while (kind(in) != MARK_CLOSE_BLOCK && !in->failed) {
        Arm *arm = arena_take(in->arena, 1, sizeof *arm);
        const Range range = here(in)->range;
        if (!take(in, WORD_ELSE)) {
            Pattern **last = &arm->patterns;
            do {
                *last = parse_pattern(in);
                last = &(*last)->next;
            } while (take(in, MARK_COMMA));
        }
        arm->range = close_range(in, range);
        arm->block = parse_block(in);
        *link = arm;
        link = &arm->next;
        if (!take(in, TOKEN_NEWLINE)) {
            break;
        }
    }
    need(in, MARK_CLOSE_BLOCK, "an arm stands on its own line and a '}' ends the match");
}

static void parse_for(Parser *in, Statement *out) {
    out->kind = STATEMENT_FOR;
    (void)advance(in);
    const Token *name = need_name(in);
    out->local.name = name->text;
    out->local.range = name->range;
    need(in, WORD_IN, "'in' is missing");
    out->value = parse_expr(in);
    need(in, MARK_RANGE, "'..' and the end of the range are missing");
    out->bound = parse_expr(in);
    out->block = parse_block(in);
}

static void parse_simple(Parser *in, Statement *out) {
    if (kind(in) != TOKEN_IDENT && kind(in) != WORD_SELF) {
        fail(in, SYNTAX, "a statement is missing");
        return;
    }
    Expr *expr = parse_postfix(in);
    if (is_assign(kind(in)) && is_place(expr)) {
        out->kind = STATEMENT_ASSIGN;
        out->op = advance(in)->kind;
        out->place = expr;
        out->value = parse_expr(in);
        return;
    }
    out->kind = STATEMENT_CALL;
    out->value = expr;
    if (expr->kind != EXPR_CALL) {
        fail(in, SYNTAX, "a statement is a call, an assignment or starts with a reserved word");
    }
}

static Statement *parse_statement(Parser *in) {
    Statement *out = arena_take(in->arena, 1, sizeof *out);
    const Range range = here(in)->range;
    out->range = range;
    switch (kind(in)) {
    case WORD_LET:
    case WORD_VAR:
        parse_let(in, out);
        break;
    case WORD_IF:
        parse_if(in, out);
        break;
    case WORD_MATCH:
        parse_match(in, out);
        break;
    case WORD_FOR:
        parse_for(in, out);
        break;
    case WORD_WHILE:
        out->kind = STATEMENT_WHILE;
        (void)advance(in);
        out->value = parse_expr(in);
        out->block = parse_block(in);
        break;
    case WORD_RETURN:
        out->kind = STATEMENT_RETURN;
        (void)advance(in);
        if (kind(in) != TOKEN_NEWLINE && kind(in) != MARK_CLOSE_BLOCK) {
            out->value = parse_expr(in);
        }
        break;
    case WORD_BREAK:
    case WORD_CONTINUE:
        out->kind = advance(in)->kind == WORD_BREAK ? STATEMENT_BREAK : STATEMENT_CONTINUE;
        break;
    case MARK_OPEN_BLOCK:
        out->kind = STATEMENT_BLOCK;
        out->block = parse_block(in);
        break;
    case WORD_ELSE:
        fail(in, LONE_ELSE, "it belongs on the line of the '}' before it");
        break;
    default:
        parse_simple(in, out);
        break;
    }
    out->range = close_range(in, range);
    return out;
}

static Block *parse_block(Parser *in) {
    Block *block = arena_take(in->arena, 1, sizeof *block);
    block->range = here(in)->range;
    if (!enter(in)) {
        return block;
    }
    need(in, MARK_OPEN_BLOCK, "a '{' is missing");
    Statement **link = &block->first;
    while (kind(in) != MARK_CLOSE_BLOCK && !in->failed) {
        *link = parse_statement(in);
        link = &(*link)->next;
        if (!take(in, TOKEN_NEWLINE)) {
            break;
        }
    }
    need(in, MARK_CLOSE_BLOCK, "a statement ends with its line and a '}' ends the block");
    block->range = close_range(in, block->range);
    in->depth--;
    return block;
}

static Param *parse_field(Parser *in) {
    Param *field = arena_take(in->arena, 1, sizeof *field);
    const Token *name = need_name(in);
    field->name = name->text;
    field->range = name->range;
    need(in, MARK_COLON, "a ':' and a type are missing");
    field->type_node = parse_type(in);
    return field;
}

static Param *parse_params(Parser *in) {
    Param *first = nullptr;
    Param **link = &first;
    need(in, MARK_OPEN, "a '(' is missing");
    while (kind(in) != MARK_CLOSE && !in->failed) {
        *link = parse_field(in);
        link = &(*link)->next;
        if (!take(in, MARK_COMMA)) {
            break;
        }
    }
    need(in, MARK_CLOSE, "a ',' or ')' is missing");
    return first;
}

// True when another entry of a list follows. A line end or a comma stands between two entries.
static bool next_entry(Parser *in) {
    const bool separated = take(in, TOKEN_NEWLINE) || take(in, MARK_COMMA);
    if (kind(in) == MARK_CLOSE_BLOCK || in->failed) {
        return false;
    }
    if (!separated) {
        fail(in, SYNTAX, "a line end or a ',' stands between two entries");
    }
    return !in->failed;
}

static UseDecl *parse_use(Parser *in) {
    UseDecl *use = arena_take(in->arena, 1, sizeof *use);
    const Range start = advance(in)->range;
    const Token *name = need_name(in);
    Bytes path = {.arena = in->arena};
    bytes_add(&path, name->text.at, name->text.size);
    while (take(in, MARK_PATH)) {
        name = need_name(in);
        bytes_add(&path, "::", 2);
        bytes_add(&path, name->text.at, name->text.size);
    }
    if (take(in, WORD_AS)) {
        name = need_name(in);
    }
    use->path = (Text){(const char *)path.at, path.size};
    use->name = name->text;
    use->name_range = name->range;
    use->range = close_range(in, start);
    return use;
}

static ConstDecl *parse_const(Parser *in) {
    ConstDecl *constant = arena_take(in->arena, 1, sizeof *constant);
    (void)advance(in);
    const Token *name = need_name(in);
    constant->name = name->text;
    constant->range = name->range;
    need(in, MARK_COLON, "a ':' and a type are missing");
    constant->type_node = parse_type(in);
    need(in, MARK_SET, "a '=' with a value is missing");
    constant->value = parse_expr(in);
    return constant;
}

static EnumDecl *parse_enum(Parser *in) {
    EnumDecl *out = arena_take(in->arena, 1, sizeof *out);
    (void)advance(in);
    const Token *name = need_name(in);
    out->name = name->text;
    out->range = name->range;
    need(in, MARK_COLON, "a ':' and an integer type are missing");
    out->type_node = parse_type(in);
    need(in, MARK_OPEN_BLOCK, "a '{' is missing");
    VariantDecl **link = &out->variants;
    bool more = kind(in) != MARK_CLOSE_BLOCK;
    while (more && !in->failed) {
        VariantDecl *variant = arena_take(in->arena, 1, sizeof *variant);
        name = need_name(in);
        variant->name = name->text;
        variant->range = name->range;
        if (take(in, MARK_SET)) {
            const Range start = here(in)->range;
            const bool negative = take(in, MARK_SUB);
            if (kind(in) != TOKEN_INT) {
                fail(in, SYNTAX, "a variant takes an integer");
            } else {
                variant->value = parse_integer(in);
                variant->value->negative = negative;
                variant->value->range = close_range(in, start);
            }
        }
        *link = variant;
        link = &variant->next;
        out->count++;
        more = next_entry(in);
    }
    need(in, MARK_CLOSE_BLOCK, "a '}' is missing");
    return out;
}

static StructDecl *parse_struct(Parser *in) {
    StructDecl *out = arena_take(in->arena, 1, sizeof *out);
    (void)advance(in);
    const Token *name = need_name(in);
    out->name = name->text;
    out->range = name->range;
    need(in, MARK_OPEN_BLOCK, "a '{' is missing");
    Param **link = &out->fields;
    bool more = kind(in) != MARK_CLOSE_BLOCK;
    while (more && !in->failed) {
        *link = parse_field(in);
        link = &(*link)->next;
        more = next_entry(in);
    }
    need(in, MARK_CLOSE_BLOCK, "a '}' is missing");
    return out;
}

// Reads a function, a handler or a migrate block, whose first word tells which.
static Function *parse_function(Parser *in, FunctionKind function_kind, EntityDecl *entity) {
    Function *out = arena_take(in->arena, 1, sizeof *out);
    const Token *word = advance(in);
    out->kind = function_kind;
    out->entity = entity;
    out->name = word->text;
    out->range = word->range;
    if (function_kind != FUNCTION_MIGRATE) {
        const Token *name = need_name(in);
        out->name = name->text;
        out->range = name->range;
    }
    out->params = parse_params(in);
    if (function_kind == FUNCTION_MIGRATE && out->params == nullptr) {
        fail(in, SYNTAX, "a migrate block takes one field or more");
    }
    if ((function_kind == FUNCTION_PLAIN || function_kind == FUNCTION_ENTITY) && take(in, MARK_ARROW)) {
        out->result_node = parse_type(in);
    }
    out->body = parse_block(in);
    return out;
}

static StateField *parse_state(Parser *in) {
    StateField *first = nullptr;
    StateField **link = &first;
    (void)advance(in);
    need(in, MARK_OPEN_BLOCK, "a '{' is missing");
    bool more = kind(in) != MARK_CLOSE_BLOCK;
    while (more && !in->failed) {
        StateField *field = arena_take(in->arena, 1, sizeof *field);
        const Token *name = need_name(in);
        field->name = name->text;
        field->range = name->range;
        need(in, MARK_COLON, "a ':' and a type are missing");
        field->type_node = parse_type(in);
        need(in, MARK_SET, "a state field needs a '=' with its first value");
        field->value = parse_expr(in);
        *link = field;
        link = &field->next;
        more = next_entry(in);
    }
    need(in, MARK_CLOSE_BLOCK, "a '}' is missing");
    return first;
}

static EntityDecl *parse_entity(Parser *in) {
    EntityDecl *out = arena_take(in->arena, 1, sizeof *out);
    (void)advance(in);
    const Token *name = need_name(in);
    out->name = name->text;
    out->range = name->range;
    need(in, MARK_OPEN_BLOCK, "a '{' is missing");
    Function **link = &out->functions;
    bool first = true;
    while (kind(in) != MARK_CLOSE_BLOCK && !in->failed) {
        const Token *word = here(in);
        if (word->kind == WORD_FN) {
            *link = parse_function(in, FUNCTION_ENTITY, out);
            link = &(*link)->next;
        } else if (word->kind == TOKEN_IDENT && text_is(word->text, "on")) {
            *link = parse_function(in, FUNCTION_HANDLER, out);
            link = &(*link)->next;
        } else if (word->kind == TOKEN_IDENT && text_is(word->text, "migrate")) {
            *link = parse_function(in, FUNCTION_MIGRATE, out);
            link = &(*link)->next;
        } else if (word->kind == TOKEN_IDENT && text_is(word->text, "state")) {
            StateField *fields = parse_state(in);
            if (first) {
                out->fields = fields;
                out->state_range = word->range;
            } else {
                out->late_state = word->range;
            }
        } else {
            fail(in, SYNTAX, "an entity holds state, on, migrate and fn");
        }
        first = false;
        if (!take(in, TOKEN_NEWLINE)) {
            break;
        }
    }
    need(in, MARK_CLOSE_BLOCK, "a member ends with its line and a '}' ends the entity");
    return out;
}

bool parse(const Report *to, const Token *tokens, size_t count, File *out) {
    Parser in = {.report = to, .arena = to->arena, .tokens = tokens, .count = count};
    *out = (File){};
    UseDecl **uses = &out->uses;
    ConstDecl **constants = &out->constants;
    EnumDecl **enums = &out->enums;
    StructDecl **structs = &out->structs;
    Function **functions = &out->functions;
    EntityDecl **entities = &out->entities;
    while (kind(&in) == WORD_USE) {
        *uses = parse_use(&in);
        uses = &(*uses)->next;
        need(&in, TOKEN_NEWLINE, "a declaration ends with its line");
    }
    while (kind(&in) != TOKEN_END && !in.failed) {
        const Token *word = here(&in);
        if (word->kind == WORD_CONST) {
            *constants = parse_const(&in);
            constants = &(*constants)->next;
        } else if (word->kind == WORD_ENUM) {
            *enums = parse_enum(&in);
            enums = &(*enums)->next;
        } else if (word->kind == WORD_STRUCT) {
            *structs = parse_struct(&in);
            structs = &(*structs)->next;
        } else if (word->kind == WORD_FN) {
            *functions = parse_function(&in, FUNCTION_PLAIN, nullptr);
            functions = &(*functions)->next;
        } else if (word->kind == TOKEN_IDENT && text_is(word->text, "entity")) {
            *entities = parse_entity(&in);
            entities = &(*entities)->next;
        } else {
            fail(&in, SYNTAX,
                 word->kind == WORD_USE ? "each use stands before the other declarations"
                                        : "a file holds use, const, enum, struct, fn and entity");
        }
        need(&in, TOKEN_NEWLINE, "a declaration ends with its line");
    }
    return !in.failed;
}
