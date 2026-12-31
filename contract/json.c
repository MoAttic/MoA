#include "json.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

// A package file that breaks its schema.
enum { BAD_FILE = 4005, MAX_DEPTH = 64 };

typedef struct {
    Arena *arena;
    Text text;
    size_t at;
    size_t depth;
    Problem *why;
} JsonReader;

static const Json *read_value(JsonReader *in);

static const Json *fail(const JsonReader *in, const char *what) {
    size_t line = 1;
    for (size_t i = 0; i < in->at && i < in->text.size; i++) {
        line += in->text.at[i] == '\n';
    }
    (void)problem_set(in->why, BAD_FILE, "JSON line %zu: %s", line, what);
    return nullptr;
}

static char peek(const JsonReader *in) {
    return in->at < in->text.size ? in->text.at[in->at] : '\0';
}

static void skip_blanks(JsonReader *in) {
    while (peek(in) == ' ' || peek(in) == '\t' || peek(in) == '\n' || peek(in) == '\r') {
        in->at++;
    }
}

static bool take(JsonReader *in, char wanted) {
    skip_blanks(in);
    if (peek(in) != wanted) {
        return false;
    }
    in->at++;
    return true;
}

static bool take_word(JsonReader *in, const char *word) {
    const size_t size = strlen(word);
    if (in->text.size - in->at < size || memcmp(in->text.at + in->at, word, size) != 0) {
        return false;
    }
    in->at += size;
    return true;
}

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

static size_t put_character(char *out, uint32_t code) {
    if (code < 0x80U) {
        out[0] = (char)code;
        return 1;
    }
    if (code < 0x800U) {
        out[0] = (char)(0xC0U | code >> 6U);
        out[1] = (char)(0x80U | (code & 0x3FU));
        return 2;
    }
    out[0] = (char)(0xE0U | code >> 12U);
    out[1] = (char)(0x80U | (code >> 6U & 0x3FU));
    out[2] = (char)(0x80U | (code & 0x3FU));
    return 3;
}

static bool read_escape(JsonReader *in, char *out, size_t *size) {
    static const char FROM[] = "\"\\/bfnrt";
    static const char TO[] = "\"\\/\b\f\n\r\t";
    const char c = peek(in);
    in->at++;
    if (c != 'u') {
        const char *found = c == '\0' ? nullptr : strchr(FROM, c);
        if (found == nullptr) {
            return false;
        }
        out[(*size)++] = TO[found - FROM];
        return true;
    }
    uint32_t code = 0;
    for (int i = 0; i < 4; i++) {
        const char digit = peek(in);
        in->at++;
        if (is_digit(digit)) {
            code = code * 16 + (uint32_t)(digit - '0');
        } else if (digit >= 'a' && digit <= 'f') {
            code = code * 16 + (uint32_t)(digit - 'a') + 10;
        } else if (digit >= 'A' && digit <= 'F') {
            code = code * 16 + (uint32_t)(digit - 'A') + 10;
        } else {
            return false;
        }
    }
    // The files of MoA hold no text outside the first plane, so a half of a pair is an error.
    if (code == 0 || (code >= 0xD800U && code < 0xE000U)) {
        return false;
    }
    *size += put_character(out + *size, code);
    return true;
}

static bool read_string(JsonReader *in, Text *out) {
    if (!take(in, '"')) {
        return fail(in, "a string is missing") != nullptr;
    }
    size_t end = in->at;
    while (end < in->text.size && in->text.at[end] != '"') {
        end += in->text.at[end] == '\\' ? 2 : 1;
    }
    if (end >= in->text.size) {
        return fail(in, "a string has no end") != nullptr;
    }
    char *text = arena_take(in->arena, end - in->at + 1, 1);
    size_t size = 0;
    while (in->at < end) {
        const char c = peek(in);
        in->at++;
        if ((unsigned char)c < 0x20) {
            return fail(in, "a string holds a control character") != nullptr;
        }
        if (c != '\\') {
            text[size++] = c;
        } else if (!read_escape(in, text, &size)) {
            return fail(in, "a string holds a wrong escape") != nullptr;
        }
    }
    in->at = end + 1;
    *out = (Text){text, size};
    return true;
}

static const Json *read_number(JsonReader *in, Json *out) {
    const size_t start = in->at;
    in->at += peek(in) == '-';
    const size_t first = in->at;
    while (is_digit(peek(in))) {
        in->at++;
    }
    if (in->at == first || (in->text.at[first] == '0' && in->at > first + 1)) {
        return fail(in, "a value is missing or malformed");
    }
    out->kind = JSON_INTEGER;
    if (peek(in) == '.') {
        out->kind = JSON_FLOAT;
        in->at++;
        if (!is_digit(peek(in))) {
            return fail(in, "a number is malformed");
        }
        while (is_digit(peek(in))) {
            in->at++;
        }
    }
    if (peek(in) == 'e' || peek(in) == 'E') {
        out->kind = JSON_FLOAT;
        in->at++;
        in->at += peek(in) == '+' || peek(in) == '-';
        if (!is_digit(peek(in))) {
            return fail(in, "a number is malformed");
        }
        while (is_digit(peek(in))) {
            in->at++;
        }
    }
    out->text = text_copy(in->arena, (Text){in->text.at + start, in->at - start});
    out->number = strtod(out->text.at, nullptr);
    if (out->kind == JSON_INTEGER) {
        errno = 0;
        out->integer = strtoll(out->text.at, nullptr, 10);
        if (errno != 0) {
            return fail(in, "a number is too large");
        }
    }
    return out;
}

static const Json *read_members(JsonReader *in, Json *out, char closing) {
    const Json **link = &out->first;
    if (take(in, closing)) {
        return out;
    }
    do {
        Text key = {};
        if (closing == '}') {
            if (!read_string(in, &key)) {
                return nullptr;
            }
            for (const Json *other = out->first; other != nullptr; other = other->next) {
                if (text_equal(other->key, key)) {
                    return fail(in, "an object repeats a key");
                }
            }
            if (!take(in, ':')) {
                return fail(in, "a ':' is missing");
            }
        }
        const Json *value = read_value(in);
        if (value == nullptr) {
            return nullptr;
        }
        Json *member = arena_take(in->arena, 1, sizeof *member);
        *member = *value;
        member->key = key;
        member->next = nullptr;
        *link = member;
        link = &member->next;
        out->count++;
    } while (take(in, ','));
    return take(in, closing) ? out : fail(in, "a ',' or the end of a list is missing");
}

static const Json *read_value(JsonReader *in) {
    skip_blanks(in);
    Json *out = arena_take(in->arena, 1, sizeof *out);
    const Json *result = out;
    if (++in->depth > MAX_DEPTH) {
        return fail(in, "the values nest too deep");
    }
    if (take(in, '{')) {
        out->kind = JSON_OBJECT;
        result = read_members(in, out, '}');
    } else if (take(in, '[')) {
        out->kind = JSON_ARRAY;
        result = read_members(in, out, ']');
    } else if (peek(in) == '"') {
        out->kind = JSON_STRING;
        result = read_string(in, &out->text) ? out : nullptr;
    } else if (take_word(in, "true")) {
        out->kind = JSON_BOOL;
        out->truth = true;
    } else if (take_word(in, "false")) {
        out->kind = JSON_BOOL;
    } else if (!take_word(in, "null")) {
        result = read_number(in, out);
    }
    in->depth--;
    return result;
}

const Json *json_read(Arena *arena, Text text, Problem *why) {
    JsonReader in = {.arena = arena, .text = text, .why = why};
    const Json *value = read_value(&in);
    if (value == nullptr) {
        return nullptr;
    }
    skip_blanks(&in);
    return in.at == text.size ? value : fail(&in, "text follows the value");
}

const Json *json_get(const Json *object, const char *key) {
    const Json *member = object->kind == JSON_OBJECT ? object->first : nullptr;
    while (member != nullptr && !text_is(member->key, key)) {
        member = member->next;
    }
    return member;
}

bool json_has_keys(const Json *value, const char *what, const char *const *keys, Problem *why) {
    if (value->kind != JSON_OBJECT) {
        return problem_set(why, BAD_FILE, "%s is no object", what);
    }
    size_t count = 0;
    for (; keys[count] != nullptr; count++) {
        if (json_get(value, keys[count]) == nullptr) {
            return problem_set(why, BAD_FILE, "%s has no key %s", what, keys[count]);
        }
    }
    return value->count == count || problem_set(why, BAD_FILE, "%s has an unknown key", what);
}
