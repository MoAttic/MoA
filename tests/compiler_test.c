// Valid files compile, and each mistake gives its code on its line.
#include "compiler.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char TABLE[] =
    "{\"schema\": \"moa.capabilities/1\", \"modules\": ["
    " {\"name\": \"test::run\", \"version\": 2,"
    "  \"structs\": [{\"name\": \"Pair\", \"fields\": [[\"a\", \"u8\"], [\"b\", \"f32\"]], \"doc\": \"d\"}],"
    "  \"functions\": ["
    "   {\"name\": \"ask\", \"kind\": \"Query\", \"cost\": 3, \"accepts_dead\": false,"
    "    \"params\": [[\"n\", \"i32\"]], \"returns\": \"i32\", \"doc\": \"d\"},"
    "   {\"name\": \"pair\", \"kind\": \"Query\", \"cost\": 3, \"accepts_dead\": false,"
    "    \"params\": [], \"returns\": \"Pair\", \"doc\": \"d\"},"
    "   {\"name\": \"note\", \"kind\": \"Command\", \"cost\": 2, \"accepts_dead\": false,"
    "    \"params\": [[\"text\", \"str\"], [\"pair\", \"Pair\"]], \"returns\": null, \"doc\": \"d\"}],"
    "  \"events\": [{\"name\": \"go\", \"params\": [[\"n\", \"i32\"]], \"doc\": \"d\"}]},"
    " {\"name\": \"test::more\", \"version\": 1, \"structs\": [], \"functions\": [],"
    "  \"events\": [{\"name\": \"go\", \"params\": [], \"doc\": \"d\"}]},"
    " {\"name\": \"test::secret\", \"version\": 1, \"structs\": [], \"functions\": [], \"events\": []}]}";

static const char MANIFEST[] = "{\"schema\": \"moa.package/1\", \"name\": \"t\", \"version\": \"1.0.0\","
                               " \"requests\": [\"test::run@2\", \"test::more@1\"], \"release\": {}}";

static int failures = 0;

typedef struct {
    const char *source;
    uint32_t line; // 0 when the source is valid
    int code;
} Case;

// A whole file.
static const Case FILES[] = {
    {"", 0, 0},
    {"use test::run as r\nentity E {\non go(n: i32) {\nlet a = r::ask(n)\n}\n}\n", 0, 0},
    {"const A: i32 = B + 1\nconst B: i32 = 2\nconst C: [i32; A] = [B; A]\n", 0, 0},
    {"const A: i8 = -128\nconst B: u64 = 0xFFFF_FFFF_FFFF_FFFF\nconst C: f32 = -1.5e3\n", 0, 0},
    {"enum E: i8 { A = -2, B, C, D = 7 }\nconst X: i8 = E::C as i8\nconst Y: [u8; 1 + X as u8] = [0; 1]\n", 0, 0},
    {"struct P { x: f32, y: [Q; 2] }\nstruct Q { a: u8 }\nfn f(p: P) -> Q {\nreturn p.y[1]\n}\n", 0, 0},
    {"fn f(n: i32) -> i32 {\nmatch n {\n0 { return 1 }\nelse { return 2 }\n}\n}\n", 0, 0},
    {"fn f(b: bool) -> i32 {\nmatch b {\ntrue { return 1 }\nfalse { return 2 }\n}\n}\n", 0, 0},
    {"entity E {\nstate { a: i32 = 0 }\nmigrate(b: i32) {\nself.a = b\n}\n}\n", 0, 0},
    {"entity E {\nfn a() {\nself.b()\n}\nfn b() {}\n}\n", 0, 0},
    {"const A: i32 = 1 $\n", 1, 1001},
    {"const A: str = \"open\n", 1, 1002},
    {"/* open\n", 1, 1002},
    {"const A: i32 = 012\n", 1, 1003},
    {"const A: i32 = 1_\n", 1, 1003},
    {"const A: i32 = 0x\n", 1, 1003},
    {"const A: str = \"\\q\"\n", 1, 1001},
    {"var a: i32 = 1\n", 1, 2001},
    {"const A: i32 = 1\nuse test::run\n", 2, 2001},
    {"entity E {\nstate {\na: i32\n}\n}\n", 3, 2001},
    {"fn f() {\nif true {\n}\nelse {\n}\n}\n", 4, 2002},
    {"const A: bool = 1 < 2 < 3\n", 1, 2003},
    {"const A: i32 = 1.0\n", 1, 3001},
    {"const A: f32 = 1\n", 1, 3001},
    {"const A: u8 = 256\n", 1, 3002},
    {"const A: u8 = -1\n", 1, 3002},
    {"const A: i32 = 2147483648\n", 1, 3002},
    {"const A: f32 = 1.0e39\n", 1, 3002},
    {"enum E: u8 { A = 255, B }\n", 1, 3002},
    {"fn f() -> i32 {\nwhile true {\nreturn 1\n}\n}\n", 1, 3003},
    {"fn f(b: bool) -> i32 {\nif b {\nreturn 1\n}\n}\n", 1, 3003},
    {"fn f() {\ng()\n}\nfn g() {\nf()\n}\n", 5, 3004},
    {"entity E {\nfn f() {\nself.f()\n}\n}\n", 3, 3004},
    {"fn f() -> i32 {\nreturn 1\n}\nfn g() {\nf()\n}\n", 5, 3005},
    {"enum E: u8 { A, B }\nfn f(e: E) {\nmatch e {\nE::A {}\n}\n}\n", 3, 3006},
    {"fn f(n: i32) {\nmatch n {\n1 {}\n1 {}\nelse {}\n}\n}\n", 4, 3006},
    {"fn f(n: i32) {\nmatch n {\nelse {}\n1 {}\n}\n}\n", 3, 3006},
    {"const A: i32 = B\n", 1, 3007},
    {"const A: T = 1\n", 1, 3007},
    {"fn f() -> Entity {\nreturn self\n}\n", 2, 3007},
    {"fn f() {\nlet min = 1\n}\n", 2, 3008},
    {"fn f(a: i32) {\nif a == 1 {\nlet a = 2\n}\n}\n", 3, 3008},
    {"const A: i32 = 1\nconst A: i32 = 2\n", 2, 3008},
    {"fn f(a: i32) {\na = 2\n}\n", 2, 3009},
    {"fn f() {\nlet a = [1, 2]\na[0] = 2\n}\n", 3, 3009},
    {"fn f() {\nfor i in 0..3 {\ni = 2\n}\n}\n", 3, 3009},
    {"entity E {\nfn f() {}\nstate { a: i32 = 0 }\n}\n", 3, 3010},
    {"entity E {\nstate { a: str = \"x\" }\n}\n", 2, 3010},
    {"fn f(a: [i32; 4]) -> i32 {\nreturn a[4]\n}\n", 2, 3011},
    {"fn f(a: [i32; 4]) -> i32 {\nreturn a[-1]\n}\n", 2, 3011},
    {"const A: i32 = B\nconst B: i32 = A\n", 1, 3012},
    {"const A: i32 = 1 / 0\n", 1, 3012},
    {"const A: f32 = sqrt(4.0)\n", 1, 3012},
    {"entity E {\nstate { a: Entity = self }\n}\n", 2, 3007},
    {"use test::run\nentity E {\nfn f() {\nlet a = run::ask(1)\n}\nmigrate(b: i32) {\nself.f()\n}\n}\n", 6, 3013},
    {"struct S { s: S }\n", 1, 3014},
    {"const A: [i32; 0] = [1]\n", 1, 3014},
    {"enum E: u8 { A = 1, B = 1 }\n", 1, 3014},
    {"fn f() {\nbreak\n}\n", 2, 3015},
    {"use test::none\n", 1, 4001},
    {"use test::run\nfn f() {\nrun::none()\n}\n", 3, 4001},
    {"use test::run\nentity E {\non stop() {}\n}\n", 3, 4001},
    {"use test::secret\n", 1, 4002},
    {"use test::run\nentity E {\non go(n: u32) {}\n}\n", 3, 4004},
    {"use test::run\nentity E {\non go() {}\n}\n", 3, 4004},
    {"use test::run\nuse test::more\n", 2, 4006},
};

// A statement on line 3 of a handler with an i32 `n` and state of several types.
static const Case STATEMENTS[] = {
    {"self.i = max(n, 3) + abs(-n) + len([1, 2]) + min(1, 2)", 0, 0},
    {"self.f = 1.0 + n as f32 * 2.0", 0, 0},
    {"self.i = 1 << n & 7", 0, 0},
    {"run::note(\"x\", run::Pair(b: 1.0, a: 2))", 0, 0},
    {"run::note(TEXT, run::pair())", 0, 0},
    {"self.a = [n; 4]", 0, 0},
    {"self.a[n] += run::ask(run::ask(n))", 0, 0},
    {"let same = self.a == [1, 2, 3, 4]", 0, 0},
    {"let far = self != self", 0, 0},
    {"let part = run::pair().b", 0, 0},
    {"self.i = 1 + 1.0", 3, 3001},
    {"self.i = self.f", 3, 3001},
    {"self.i = true", 3, 3001},
    {"self.f = n % 2.0", 3, 3001},
    {"self.f %= 2.0", 3, 3001},
    {"if n {}", 3, 3001},
    {"let a = TEXT", 3, 3001},
    {"let a = run::note(\"x\", run::pair())", 3, 3001},
    {"run::note(\"x\", run::Pair(a: 1))", 3, 3001},
    {"run::note(\"x\", run::Pair(a: 1, a: 1))", 3, 3001},
    {"run::note(\"x\")", 3, 3001},
    {"let a = run::ask(n: 1)", 3, 3001},
    {"let a = self < self", 3, 3001},
    {"let a = true as i32", 3, 3001},
    {"return n", 3, 3001},
    {"run::ask(n)", 3, 3005},
    {"let a = self.none", 3, 3007},
    {"let a = run::pair().none", 3, 3007},
    {"let i = 1", 0, 0},
    {"self.i", 3, 2001},
    {"n++", 3, 2001},
    {"self.a = [1, 2, 3]", 3, 3001},
};

static void expect_case(const Package *package, const Case *wanted, const char *before, const char *after) {
    Arena arena = {};
    Diagnostics found = {};
    Text wasm = {};
    const Text source = text_format(&arena, "%s%s%s", before, wanted->source, after);
    const bool good = moa_compile(&arena, source, package, &found, &wasm);
    const bool right = wanted->line == 0 ? good && found.count == 0
                                         : !good && found.count == 1 && found.items[0].line == wanted->line &&
                                               found.items[0].code == wanted->code;
    if (!right) {
        failures++;
        (void)fprintf(stderr, "compiler_test: expected %d on line %u and got %zu:\n%s\n", wanted->code, wanted->line,
                      found.count, wanted->source);
        for (size_t i = 0; i < found.count; i++) {
            (void)fprintf(stderr, "  line %u: MOA%d %s\n", found.items[i].line, found.items[i].code,
                          found.items[i].text.at);
        }
    }
    arena_free(&arena);
}

// Every shortened or damaged file must end with a verdict.
static void expect_no_crash(const Package *package, const char *source) {
    const size_t size = strlen(source);
    static const char MARKS[] = "{}()[]\"0.,:;=-+*/\n x\\";
    for (size_t i = 0; i <= size; i++) {
        Arena arena = {};
        Diagnostics found = {};
        Text wasm = {};
        (void)moa_compile(&arena, (Text){source, i}, package, &found, &wasm);
        char *damaged = arena_take(&arena, size + 1, 1);
        memcpy(damaged, source, size + 1);
        if (i < size) {
            damaged[i] = MARKS[i % (sizeof MARKS - 1)];
        }
        (void)moa_compile(&arena, (Text){damaged, size}, package, &found, &wasm);
        arena_free(&arena);
    }
}

static void expect_range(const Package *package) {
    Arena arena = {};
    Diagnostics found = {};
    const Text source = text_of("const A: i32 = 1\nconst B: bool = \"\xC3\xA4\" == A\n");
    const bool good = moa_check(&arena, source, package, &found);
    const bool right = !good && found.count == 1 && found.items[0].line == 2 && found.items[0].column == 24 &&
                       found.items[0].end_line == 2 && found.items[0].end_column == 25;
    if (!right) {
        failures++;
        (void)fprintf(stderr, "compiler_test: a diagnostic has a wrong range\n");
    }
    arena_free(&arena);
}

static void expect_problem(const char *manifest, int code) {
    Arena arena = {};
    HostTable table = {};
    Package package = {};
    Problem why = {};
    const bool good = table_read(&arena, text_of(TABLE), &table, &why) &&
                      package_read(&arena, text_of(manifest), &table, &package, &why);
    if (good || why.code != code) {
        failures++;
        (void)fprintf(stderr, "compiler_test: expected %d and got %d for %s\n", code, why.code, manifest);
    }
    arena_free(&arena);
}

int main(void) {
    static const char HEAD[] = "use test::run\nentity E { state { i: i32 = 0, f: f32 = 0.0, a: [i32; 4] = [0; 4] }\n"
                               "on go(n: i32) { ";
    static const char TAIL[] = "\n}\n}\nconst TEXT: str = \"text\"\n";
    Arena arena = {};
    HostTable table = {};
    Package package = {};
    Problem why = {};
    if (!table_read(&arena, text_of(TABLE), &table, &why) ||
        !package_read(&arena, text_of(MANIFEST), &table, &package, &why)) {
        (void)fprintf(stderr, "compiler_test: %s\n", why.text);
        return EXIT_FAILURE;
    }
    for (size_t i = 0; i < sizeof FILES / sizeof *FILES; i++) {
        expect_case(&package, &FILES[i], "", "");
        expect_no_crash(&package, FILES[i].source);
    }
    for (size_t i = 0; i < sizeof STATEMENTS / sizeof *STATEMENTS; i++) {
        expect_case(&package, &STATEMENTS[i], HEAD, TAIL);
    }
    expect_range(&package);
    expect_problem("{\"schema\": \"moa.package/1\", \"name\": \"t\", \"version\": \"1\","
                   " \"requests\": [\"test::run@1\"], \"release\": {}}",
                   4003);
    expect_problem("{\"schema\": \"moa.package/1\", \"name\": \"t\", \"version\": \"1\","
                   " \"requests\": [\"none@1\"], \"release\": {}}",
                   4001);
    expect_problem("{\"schema\": \"moa.package/1\", \"name\": \"t\", \"version\": \"1\", \"requests\": []}", 4005);
    arena_free(&arena);
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
