#include "backend.h"
#include <ctype.h>
#include <wchar.h>
#include <errno.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { LIMIT = 128, NAME = 64 };
typedef struct {
    char text[NAME];
    int row, col;
    char *bytes;
    unsigned length;
    int unit; /* Declaring module or explicit qualifier, zero for an unqualified reference. */
} Name;
typedef struct { const char *file; char *text; Name *items; size_t pos, size; int unit; } Source;
static Source src;
static Name token;
static const char *path;

#define WIN32_LEAN_AND_MEAN
#define NOGDI
#include <windows.h>
#include "diagnostics.inc"

static _Noreturn void fail(const char *message) { fail_at(token, message); }

static void resume(Source s) {
    src = s;
    path = s.file;
    token = s.items[s.pos];
}

static void next(void) {
    if (src.pos + 1 >= src.size) fail("unexpected end of file");
    token = src.items[++src.pos];
}

#define WIDE_INNER(s) L##s
#define WIDE(s) WIDE_INNER(s)
static Source sources[16];
static char filenames[16][NAME+10];
static int nsources;

#include "driver.inc"
#include "text.inc"

static Source lex(Source s, Reader *f, int row, int col) {
    size_t capacity = 0;
    int c = read_char(f);
    if (row == 1 && col == 1 && c == 0xef) {
        if (read_char(f) != 0xbb || read_char(f) != 0xbf)
            fail_at((Name){.row=1, .col=1}, "invalid UTF-8 prefix");
        c = read_char(f);
    }
    for (;;) {
        while (isspace(c) || c == '#') {
            if (c == '#') while (c != EOF && c != '\n') c = read_char(f);
            if (c == EOF) break;
            if (c == '\n') { row++; col = 1; } else col++;
            c = read_char(f);
        }
        token = (Name){.row = row, .col = col};
        if (c == '"') {
            c = scan_text(f, &col);
        } else if (c != EOF) {
            bool word = isalnum(c) || c == '_';
            int quote = c == 39 ? c : 0;
            int n = 0;
            do {
                if (n == NAME - 1) fail("token too long");
                if ((!quote && !isprint(c)) || c < 32) fail("invalid character");
                token.text[n++] = (char)c;
                c = read_char(f);
                col++;
                if (quote && c == quote) {
                    if (n >= NAME - 1) fail("character too long");
                    token.text[n] = (char)quote;
                    c = read_char(f);
                    col++;
                    break;
                }
            } while (quote || (word && (isalnum(c) || c == '_')));
        }
        if (s.size == capacity) {
            capacity = capacity ? capacity * 2 : 128;
            if (capacity > 1048576) fail("source too large");
            s.items = realloc(s.items, capacity * sizeof(Name));
            if (!s.items) fail("out of memory");
        }
        s.items[s.size++] = token;
        if (!token.text[0]) break;
    }
    return s;
}

static void release_tokens(Source s) {
    for (size_t i = 0; i < s.size; i++) free(s.items[i].bytes);
    free(s.items);
}

static void open_source(const char *file) {
    if (nsources == 16) fail("too many imports");
    path = file;
    FILE *f;
    if (file == filenames[nsources]) {
        wchar_t full[4096];
        int n = swprintf(full, 4096, L"%ls/%hs.le", library_directory(), file);
        if (n < 0 || n >= 4096) fail("module path too long");
        f = _wfopen(full, L"rb");
    } else {
        wchar_t full[32768];
        if (!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,file,-1,full,32768))
            fail("invalid source path");
        f = _wfopen(full,L"rb");
    }
    if (!f) { report("%s: cannot open source (errno %d)\n",file,errno); exit(1); }
    Source s = {.file = file, .unit = file == filenames[nsources] ? nsources + 1 : 0};
    if (fseek(f, 0, SEEK_END)) fail("cannot measure source");
    long length = ftell(f);
    if (length < 0 || length > 67108864) fail("source too large");
    rewind(f);
    s.text = malloc((size_t)length + 1);
    if (!s.text || fread(s.text, 1, length, f) != (size_t)length) fail("read failed");
    s.text[length] = 0;
    src = s;
    Reader input = {(const unsigned char *)s.text, (const unsigned char *)s.text + length};
    s = lex(s, &input, 1, 1);
    if (ferror(f)) fail("read failed");
    fclose(f);
    sources[nsources++] = s;
    resume(s);
}

static unsigned character(void) {
    const unsigned char *p = (const unsigned char *)token.text + 1;
    unsigned first = *p++, value;
    int extra;
    if (first < 128) { value = first; extra = 0; }
    else if (first >= 0xc2 && first <= 0xdf) { value = first & 31; extra = 1; }
    else if (first >= 0xe0 && first <= 0xef) { value = first & 15; extra = 2; }
    else if (first >= 0xf0 && first <= 0xf4) { value = first & 7; extra = 3; }
    else fail("invalid UTF-8 character");
    for (int i = 0; i < extra; i++) {
        if ((*p & 192) != 128) fail("invalid UTF-8 character");
        value = (value << 6) | (*p++ & 63);
    }
    if (*p != '\'' || p[1] || (extra == 2 && value < 2048) ||
        (extra == 3 && value < 65536) || value > 0x10ffff ||
        (value >= 0xd800 && value <= 0xdfff)) fail("expected one Unicode scalar");
    next();
    return value;
}

static bool is(const char *s) { return strcmp(token.text, s) == 0; }

static bool take(const char *s) {
    if (!is(s)) return false;
    next();
    return true;
}

static void expect(const char *s) {
    if (!take(s)) {
        char msg[100];
        snprintf(msg, sizeof msg, "expected '%s'", s);
        fail(msg);
    }
}

static Name name(void) {
    if (!isalpha((unsigned char)token.text[0]) && token.text[0] != '_')
        fail("expected name");
    Name result = token;
    next();
    return result;
}

#include "imports.inc"

static uint64_t number(void) {
    char *end;
    errno = 0;
    uint64_t n = strtoull(token.text, &end, 10);
    if (errno || *end || end == token.text) fail("expected unsigned integer");
    next();
    return n;
}

static void decimal_text(char *s) {
    if (take("-")) strcpy(s,"-");
    if (!isdigit((unsigned char)token.text[0])) fail("expected real number");
    strcat(s,token.text);
    next();
    if (is(".")) {
        next();
        strcat(s,".");
        strcat(s,token.text);
        next();
    }
    if (strchr("eE",s[strlen(s)-1]) && (is("+") || is("-"))) {
        strcat(s,token.text);
        next();
        strcat(s,token.text);
        next();
    }
    const char *p = s + (s[0]=='-');
    p += strspn(p,"0123456789");
    if (*p=='.') {
        p++;
        if (!isdigit((unsigned char)*p)) fail("invalid real literal");
        p += strspn(p,"0123456789");
    }
    if (*p=='e' || *p=='E') {
        p++;
        if (*p=='+' || *p=='-') p++;
        if (!isdigit((unsigned char)*p)) fail("invalid real exponent");
        p += strspn(p,"0123456789");
    }
    if (*p) fail("invalid real literal");

}

static unsigned width(void) {
    Name start = token;
    uint64_t n = number();
    if (!n || n > 64) fail_at(start, "supported width is 1..64");
    return (unsigned)n;
}

static void provider(void) {
    expect("@"); expect("LLVM"); expect(":"); expect(":");
}

static Binary operation(void) {
    if (take("fadd")) return LLVMBuildFAdd;
    if (take("fsub")) return LLVMBuildFSub;
    if (take("fmul")) return LLVMBuildFMul;
    if (take("fdiv")) return LLVMBuildFDiv;
    if (take("add")) return LLVMBuildAdd;
    if (take("sub")) return LLVMBuildSub;
    if (take("mul")) return LLVMBuildMul;
    if (take("udiv")) return LLVMBuildUDiv;
    if (take("urem")) return LLVMBuildURem;
    if (take("xor")) return LLVMBuildXor;
    if (take("and")) return LLVMBuildAnd;
    if (take("or")) return LLVMBuildOr;
    fail("unknown LLVM binary operation");
}

enum { PLUS, MINUS, TIMES, DIV, REM, OPS };
static int symbol(void) {
    if (is("+")) return PLUS;
    if (is("-")) return MINUS;
    if (is("*")) return TIMES;
    if (is("/")) return DIV;
    if (is("%")) return REM;
    return -1;
}

enum { MAX_CONSTANTS = 16 };
typedef struct {
    Name id;
    char text[3*NAME+4];
    uint64_t integer;
    bool negative;
    enum { NUMERIC_LITERAL, SPECIAL_INF, SPECIAL_NAN } kind;
} NumericConstant;

typedef struct {
    Name id;
    unsigned bits; /* zero denotes a width parameter */
    bool floating;
    struct Type *parent;
    NumericConstant constants[MAX_CONSTANTS];
    int count;
    Binary ops[OPS];
    bool is_signed, algebra;
} Definition;

typedef struct Type {
    struct Type *element;
    void *family;
    struct Tuple *tuple;
    Name id;
    Definition *origin;
    struct Record *record;
    struct Layout *layout;
    unsigned bits;
    struct Sum *sum;
    struct Refinement *refinement;
    struct Enumeration *enumeration;
    unsigned real_bits;
    LLVMValueRef default_ir;
    LLVMTypeRef ir, signature;
    LLVMValueRef ops[OPS];
} Type;

static Definition defs[LIMIT];
static Type types[LIMIT];
static int ndefs, ntypes, first_type, first_def;

static Definition *lookup_def(Name id) {
    for (int i = first_def; i < ndefs; i++)
        if (visible(defs[i].id, id)) return &defs[i];
    return NULL;
}

static Type *lookup_type(Name id) {
    for (int i = first_type; i < ntypes; i++)
        if (visible(types[i].id, id)) return &types[i];
    return NULL;
}

static bool fits(uint64_t n, unsigned bits) {
    return bits == 64 || n < (UINT64_C(1) << bits);
}

#include "constants.inc"

/* Emit ordinary typed functions so even literal operands exercise the operator. */
static void specialize(Name id, Definition *d, unsigned bits) {
    if (ntypes == LIMIT) fail("too many types");
    for (int i = 0; !d->floating && i < d->count; i++)
        if (!constant_fits(&d->constants[i],bits,d->is_signed))
            fail_at(id,!strcmp(d->constants[i].id.text,"DEFAULT") ? "DEFAULT out of range" : "constant out of range");
    Type *t = &types[ntypes++];
    t->id = id;
    t->origin = d;
    if (d->floating) {
        if (bits != 32 && bits != 64) fail_at(id, "float width must be 32 or 64");
        t->real_bits = bits;
        t->ir = bits == 32 ? LLVMFloatTypeInContext(context) : LLVMDoubleTypeInContext(context);
    } else {
        t->bits = bits;
        t->ir = LLVMIntTypeInContext(context, bits);
    }
    int initial = constant_index(d,(Name){.text="DEFAULT"});
    if (initial >= 0) t->default_ir = constant_value(t,&d->constants[initial]);
    LLVMTypeRef args[] = {t->ir, t->ir};
    t->signature = LLVMFunctionType(t->ir, args, 2, 0);
    for (int i = 0; i < OPS; i++) {
        if (!d->ops[i]) continue;
        char label[NAME + 16];
        snprintf(label, sizeof label, "%s.op%d", id.text, i);
        LLVMValueRef fn = function(label, t->signature);
        LLVMSetLinkage(fn, LLVMInternalLinkage);
        t->ops[i] = fn;
        LLVMBuildRet(builder, d->ops[i](builder, LLVMGetParam(fn, 0),
                                        LLVMGetParam(fn, 1), "result"));
    }
}

static void parse_operator(Definition *d) {
    int op = symbol();
    if (op < 0 || d->ops[op]) fail("invalid or duplicate operator");
    next();
    expect("(");
    Name a = name();
    expect(":"); expect("self"); expect(",");
    Name b = name();
    if (!strcmp(a.text, b.text)) fail("duplicate parameter");
    expect(":"); expect("self"); expect(")");
    expect(":"); expect("self"); expect("{"); expect("return");
    provider();
    Binary fn = operation();
    bool fp = fn == LLVMBuildFAdd || fn == LLVMBuildFSub || fn == LLVMBuildFMul || fn == LLVMBuildFDiv;
    if (fp != d->floating) fail("LLVM operation incompatible with numeric type");
    d->ops[op] = fn;
    expect("("); expect(a.text); expect(","); expect(b.text); expect(")");
    expect("}");
}

static bool supports_polynomials(const Definition *d) {
    return !d->is_signed && d->ops[PLUS] == LLVMBuildAdd && d->ops[TIMES] == LLVMBuildMul &&
           (!d->ops[MINUS] || d->ops[MINUS] == LLVMBuildSub);
}

#include "polynomial.inc"
#include "unions.inc"
#include "refinements.inc"
#include "materialize.inc"
#include "enum.inc"
#include "range.inc"
#include "layout.inc"

static void declaration(Name id, Name param) {
    if (!strcmp(id.text,"nil")) fail_at(id,"nil is a reserved type");
    if (lookup_def(id) || lookup_type(id) || sum_family(id)) {
        if (prelude_unit && !src.unit && !strcmp(id.text, "unsigned"))
            fail_at(id, "duplicate type: unsigned is in the prelude; use unsigned~N or --no-prelude");
        fail_at(id, "duplicate type");
    }
    id.unit = src.unit;
    bool generic = param.text[0] != 0;
    expect("=");
    if (take("{")) {
        if (generic) fail("expected concrete refinement");
        refinement_type(id);
        return;
    }
    if (take("enum")) {
        if (generic) fail("generic enum is unsupported");
        enum_type(id);
        return;
    }
    if (take("struct")) {
        if (generic) save_record(id, param);
        else record_type(id, param, NULL);
        return;
    }
    if (!take("type")) {
        if (generic) { declare_sum_family(id,param); return; }
        Name first = qualified_name();
        SumFamily *sf = sum_family(first);
        if (sf) {
            expect("~");
            Type *arg = simple_type(qualified_name());
            sum_alias(id,join_types(arg,sf->alternatives));
            return;
        }
        if (is("|") || is("?")) { sum_alias(id,simple_type(first)); return; }
        Definition *base = lookup_def(first);
        if (!base || base->bits || lookup_type(base->id)) fail("expected generic type");
        expect("~");
        specialize(id, base, width());
        return;
    }
    if (ndefs == LIMIT) fail("too many definitions");
    Definition *d = &defs[ndefs++];
    d->id = id;
    if (!is("@")) {
        if (generic) fail("expected a concrete parent type");
        Name base = qualified_name();
        Type *parent = lookup_type(base);
        if (!parent || parent->refinement || !parent->origin || (!parent->bits && !parent->real_bits))
            fail_at(base,"expected numeric parent type");
        *d = *parent->origin;
        d->id = id;
        d->parent = parent;
        d->bits = parent->bits ? parent->bits : parent->real_bits;
        d->algebra = false;
    } else {
        provider();
        if (!generic && take("struct")) { layout_type(d); return; }
        d->floating = take("float");
        if (!d->floating) expect("int");
        expect("(");
        if (generic) expect(param.text);
        else d->bits = width();
        if (!generic && !d->floating && take(",")) { expect("signed"); d->is_signed = true; }
        expect(")");
    }
    bool written[MAX_CONSTANTS] = {0};
    expect("{");
    while (!take("}")) {
        if (take("axiom")) {
            if (d->floating) fail("integer axioms cannot apply to float");
            parse_axioms(d);
        }
        else if (take("const")) parse_constant(d,written);
        else {
            expect("operator");
            parse_operator(d);
        }
    }
    if (d->algebra && (d->is_signed || d->ops[PLUS] != LLVMBuildAdd ||
        d->ops[MINUS] != LLVMBuildSub || d->ops[TIMES] != LLVMBuildMul))
        fail_at(id,"polynomial axioms require unsigned LLVM add, sub and mul");
    if (!generic) specialize(id, d, d->bits);
}

typedef struct { Type *type; LLVMValueRef ir; } Value;
typedef enum { SCALAR, FIXED, READ, MUT, OWNER } Mode;
typedef struct {
    Name id;
    Type *type;
    LLVMValueRef addr, view;
    unsigned length, columns, readers;
    Mode mode;
    bool dynamic, ragged, moved, locked;
} Local;
enum { MAX_ARGS = 16 };
typedef struct Procedure {
    Name id, param, names[MAX_ARGS];
    Mode mode[MAX_ARGS];
    bool dynamic[MAX_ARGS];
    Family *family_args[MAX_ARGS];
    Type *args[MAX_ARGS], *result, *actual;
    LLVMValueRef fn;
    int arity;
    bool raw, returns_param, overload, used, word_op, conversion, named_morphism;
    Source body;
    struct Procedure *base, *target;
} Procedure;
static Procedure *active;
static Procedure *find_proc(Name id);
static Value call(Name id);
static Local locals[LIMIT];
static Procedure procedures[LIMIT];
static int count, nproc, depth;
static Type index_type;


static Local *lookup(Name id) {
    for (int i = 0; i < count; i++)
        if (!strcmp(id.text, locals[i].id.text)) return &locals[i];
    fail_at(id, "unknown local");
}

static LLVMValueRef stack_slot(LLVMTypeRef type, const char *label);

static Local *local(Name id, Type *type, unsigned length) {
    if (!strcmp(id.text,"nil")) fail_at(id,"nil is a reserved value");
    for (int i = 0; i < count; i++)
        if (!strcmp(id.text, locals[i].id.text)) fail("duplicate local");
    if (count == LIMIT) fail("too many locals");
    LLVMTypeRef storage = length ? LLVMArrayType2(type->ir, length) : type->ir;
    LLVMValueRef addr = stack_slot(storage, id.text);
    locals[count] = (Local){.id=id, .type=type, .addr=addr, .length=length};
    return &locals[count++];
}

static LLVMBasicBlockRef block(const char *label) {
    LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(builder));
    return LLVMAppendBasicBlockInContext(context, fn, label);
}

static void guard(LLVMValueRef valid) {
    LLVMBasicBlockRef ok = block("valid"), error = block("invalid");
    LLVMBuildCondBr(builder, valid, ok, error);
    LLVMPositionBuilderAtEnd(builder, error);
    exit_process(2);
    LLVMPositionBuilderAtEnd(builder, ok);
}

static void check_refinement(Value v, Name at) {
    if (!v.type->refinement) return;
    LLVMValueRef valid = accepts(v.type,v.ir);
    if (!LLVMIsAConstantInt(valid)) { guard(valid); return; }
    if (!LLVMConstIntGetZExtValue(valid)) {
        char msg[160];
        snprintf(msg,sizeof msg,"value violates refinement %s",v.type->id.text);
        fail_at(at,msg);
    }
}

static Value expression(Type *expected, int min_prec);

static Value parse_expression(Type *expected, int min_prec, Type *literal_default);
#include "buffer.inc"
static Type *field_target(Type *t, LLVMValueRef *addr) {
    while (take(".")) {
        int i = field_index(t, name());
        *addr = LLVMBuildStructGEP2(builder, t->ir, *addr, i, "field");
        t = t->record->types[i];
    }
    return t;
}
#include "arrays.inc"
#include "tuples.inc"

static Value construct(Type *t) {
    if (!t || !t->record) fail("struct initializer needs an expected record type");
    bool seen[FIELDS] = {0};
    LLVMValueRef result = LLVMGetUndef(t->ir);
    for (int j = 0; j < t->record->nf; j++) {
        if (j) expect(",");
        int i = field_index(t, name());
        if (seen[i]) fail("duplicate field initializer");
        seen[i] = true;
        expect("=");
        Value field = expression(t->record->types[i], 0);
        result = LLVMBuildInsertValue(builder, result, field.ir, (unsigned)i, "record");
    }
    expect("}");
    return (Value){t, result};
}

static Value layout_expression(void) {
    provider();
    if (take("zero")) {
        expect("(");
        Name id = name();
        Type *t = lookup_type(id);
        if (!t || !t->layout) fail_at(id, "zero expects a layout type");
        expect(")");
        return (Value){t, LLVMConstNull(t->ir)};
    }
    bool insert = take("insert");
    if (!insert) expect("extract");
    expect("(");
    Value base = expression(NULL, 0);
    expect(",");
    Value replacement = {0};
    Name literal = token;
    bool immediate = insert && isdigit((unsigned char)token.text[0]) &&
                     !strcmp(src.items[src.pos + 1].text, ",");
    uint64_t n = 0;
    if (insert) {
        if (immediate) n = number();
        else replacement = expression(NULL, 0);
        expect(",");
    }
    unsigned i = component(base.type);
    expect(")");
    Type *field = base.type->layout->fields[i];
    if (!insert)
        return (Value){field, LLVMBuildExtractValue(builder, base.ir, i, "extract")};
    if (immediate) {
        if (!field->bits || !fits(n, field->bits)) fail_at(literal, "invalid component literal");
        replacement.ir = LLVMConstInt(field->ir, n, 0);
    } else if (field != replacement.type &&
               !(field->bits && field == &raw_types[field->bits] && field->bits == replacement.type->bits) &&
               !(field->real_bits == replacement.type->real_bits && field->origin == replacement.type->origin && field->bits == replacement.type->bits)) {
        fail_at(literal, "component type mismatch");
    }
    base.ir = LLVMBuildInsertValue(builder, base.ir, replacement.ir, i, "insert");
    return base;
}

#include "algebra.inc"

static bool logical_ahead(size_t start) {
    int nesting = 0;
    for (size_t i = start; i < src.size; i++) {
        const char *s = src.items[i].text;
        if (!strcmp(s,"(") || !strcmp(s,"[")) { nesting++; continue; }
        if (!strcmp(s,")") || !strcmp(s,"]")) {
            if (!nesting--) break;
            continue;
        }
        if (nesting) continue;
        if (!strcmp(s,"=") && i+1 < src.size && !strcmp(src.items[i+1].text,"=")) return true;
        if (!strcmp(s,"<") || !strcmp(s,">") || !strcmp(s,"!") || !strcmp(s,"not") ||
            !strcmp(s,"or") || !strcmp(s,"and") || !strcmp(s,"in") || !strcmp(s,"on")) return true;
        if (!strcmp(s,"{") || !strcmp(s,"}") || !strcmp(s,",") || !strcmp(s,"=") ||
            !strcmp(s,"let") || !strcmp(s,"return") || !strcmp(s,"if") || !strcmp(s,"while")) break;
    }
    return false;
}
#include "real.inc"
#include "variants.inc"
static LLVMValueRef predicate(void);
static Value membership(Value left);
static Value parse_expression(Type *expected, int min_prec, Type *literal_default) {
    Name start = token;
    Type *union_target = expected && expected->sum ? expected : NULL;
    if (union_target) expected = literal_variant(union_target);
    Type *context_type = expected;
    Value left;
    bool real = !range_ahead() && real_ahead(expected);
    bool negative_member = is("-") && ahead(2,":") && ahead(3,":") &&
        !isdigit((unsigned char)src.items[src.pos+1].text[0]);
    if (negative_member) next();
    if (!negative_member && !real && !expected && is("-") && !range_ahead()) expected = lookup_type((Name){.text="i32"});
    if (take("nil")) left = (Value){&nil_type,nil_type.default_ir};
    else if (real) left = real_literal(expected);
    else if (take("true") || take("false")) {
        Type *t = boolean_type();
        left = (Value){t, LLVMConstInt(t->ir, !strcmp(start.text,"true"), 0)};
    } else if (range_ahead()) {
        Type *t = expected ? expected : range_type(builtin("i32"));
        left = (Value){t, interval(t)};
    } else if (token.bytes) {
        Type *t = text_type(expected);
        left = (Value){t, text_constant(t, token)};
        next();
    } else if (is("@") && ahead(1,"Windows")) {
        expect("@"); expect("Windows"); expect(":"); expect(":"); expect("read"); expect("("); expect(")");
        if (!expected || expected->bits != 64) fail("byte read needs a 64-bit target");
        left = (Value){expected, LLVMBuildZExt(builder, read_byte(), expected->ir, "byte")};
    } else if (is("@")) left = layout_expression();
    else if (take("{")) left = construct(expected);
    else if (token.text[0] == 39) {
        Type *t = lookup_type((Name){.text = "char"});
        if (!t || t->bits != 32) fail("character needs 32-bit char in prelude");
        left = (Value){t, LLVMConstInt(t->ir, character(), 0)};
    } else if (take("(")) {
        if (tuple_comma(true)) left = tuple_items(expected);
        else if (!expected && logical_ahead(src.pos)) left = (Value){boolean_type(), predicate()};
        else left = parse_expression(expected, 0, literal_default);
        expect(")");
    } else if (expected && expected->origin && expected->origin->is_signed && take("-")) {
        uint64_t n = number();
        if (n > (UINT64_C(1) << (expected->bits - 1))) fail_at(start, "signed literal out of range");
        uint64_t mask = UINT64_MAX >> (64 - expected->bits);
        left = (Value){expected, LLVMConstInt(expected->ir, (0 - n) & mask, 0)};
    } else if (isdigit((unsigned char)token.text[0])) {
        uint64_t n = number();
        struct Record *rule = NULL;
        Type *target = match_rule(expected, start, &rule);
        if (target) {
            if (!isdigit((unsigned char)token.text[0])) fail("expected second integer literal");
            uint64_t second = number();
            left = (Value){target, materialize(target, rule, start, n, second)};
        } else {
            if (!expected && (is("on") || is("in"))) expected = builtin("i32");
            if (!expected) expected = literal_default ? literal_default : lookup_type((Name){.text="i32"});
            if (!expected) fail_at(start, "literal needs a type");
            if (expected->enumeration) fail_at(start,"expected named enum variant");
            if (!expected->bits) fail_at(start, "literal does not match materializer");
            if (!fits(n, expected->bits - (expected->origin && expected->origin->is_signed))) fail_at(start, "literal out of range");
            left = (Value){expected, LLVMConstInt(expected->ir, n, 0)};
        }
    } else {
        Name id = qualified_name();
        if (is(":") && ahead(1,":") && has_type_members(id)) {
            Type *t = lookup_type(id);
            left = (Value){t,t->enumeration ? variant_value(t) : numeric_member(t)};
            if (negative_member) {
                if (t->real_bits) left.ir = LLVMBuildFNeg(builder,left.ir,"neg");
                else if (t->bits && t->origin->is_signed) left.ir = LLVMBuildNeg(builder,left.ir,"neg");
                else fail_at(start,"expected signed or real constant");
            }
        } else if (negative_member) fail_at(start,"expected real constant");
        else if (!strcmp(id.text,"input") && is("(") && !find_proc(id)) left = input_value(expected, id);
        else if ((is("(") || is("~")) && find_proc(id)) {
            left = call(id);
            if (!left.type) fail_at(id, "nil procedure used as a value");
        } else if (take("(")) {
            Type *to = lookup_type(id);
            if (!to && id.unit) fail_at(id, "unknown module member");
            if (!to) fail("unknown cast");
            Value from = expression(NULL, 0);
            expect(")");
            if (to->sum) left = (Value){to,repack(to,from,-1,id)};
            else left = (Value){to, numeric_cast(id, to, from)};
        } else {
            if (id.unit) fail_at(id, "expected qualified call");
            Local *v = lookup(id);
            if (v->view) left = array_read(v, id);
            else left = (Value){v->type, LLVMBuildLoad2(builder, v->type->ir, v->addr, "")};
        }
    }
    while (is(".") || is("?")) {
        if (is("?")) { Name at = token; next(); left = propagate(left,at); continue; }
        expect(".");
        if (left.type->tuple) {
            uint64_t index = number();
            if (index >= left.type->tuple->count) fail("tuple index out of bounds");
            left.ir = LLVMBuildExtractValue(builder, left.ir, (unsigned)index, "item");
            left.type = left.type->tuple->items[index];
            continue;
        }
        if (left.type->layout && left.type->layout->text) {
            Name method = name();
            expect("(");
            if (!strcmp(method.text, "bytes")) {
                expect(")");
                Type *size = builtin("usize");
                if (size->bits != 64) fail("bytes requires a 64-bit usize");
                left = (Value){size, length_of(text_view(left))};
            } else {
                Procedure *p = find_proc(method);
                if (!p || !p->result || p->param.text[0] || p->arity < 1 ||
                    p->args[0] != left.type || p->mode[0]) fail_at(method, "unknown string method (import text as *)");
                LLVMValueRef args[MAX_ARGS] = {left.ir};
                for (int j = 1; j < p->arity; j++) {
                    if (p->mode[j]) fail("method requires value parameters");
                    if (j > 1) expect(",");
                    args[j] = expression(p->args[j],0).ir;
                }
                expect(")");
                left = (Value){p->result, LLVMBuildCall2(builder, LLVMGlobalGetValueType(p->fn), p->fn, args, p->arity, "")};
            }
            continue;
        }
        int i = field_index(left.type, name());
        left.ir = LLVMBuildExtractValue(builder, left.ir, (unsigned)i, "field");
        left.type = left.type->record->types[i];
    }
    check_refinement(left,start);
    if (expected && (expected->real_bits != left.type->real_bits || expected->origin != left.type->origin || expected->bits != left.type->bits)) {
        char msg[200];
        snprintf(msg, sizeof msg, "type mismatch: expected %s, got %s", expected->id.text, left.type->id.text);
        fail_at(start, msg);
    }
    for (;;) {
        int op = symbol();
        int prec = op >= TIMES ? 2 : 1;
        if (op < 0 || prec < min_prec) break;
        if (!left.type->ops[op]) fail("operator not defined for type");
        next();
        Value right = expression(left.type, prec + 1);
        Binary impl = left.type->origin->ops[op];
        if (impl == LLVMBuildUDiv || impl == LLVMBuildURem)
            guard(LLVMBuildIsNotNull(builder, right.ir, "nonzero"));
        LLVMValueRef args[] = {left.ir, right.ir};
        left.ir = LLVMBuildCall2(builder, left.type->signature,
                                 left.type->ops[op], args, 2, "op");
        check_refinement(left,start);
    }
    if (!min_prec && (is("on") || is("in"))) {
        left = membership(left);
        if (context_type && context_type->bits != 1)
            fail_at(start, "membership result needs bool");
    }
    if (!min_prec) left = optimize_value(left,start);
    if (union_target && !same_value_type(union_target,left.type))
        left = (Value){union_target,repack(union_target,left,-1,start)};
    return left;
}

static LLVMValueRef predicate(void);
static Value expression(Type *expected, int min_prec) {
    if (!min_prec && !expected && logical_ahead(src.pos))
        return (Value){boolean_type(), predicate()};
    if (!min_prec && expected && expected->bits == 1 && !strcmp(expected->id.text, "bool"))
        return (Value){expected, predicate()};
    return parse_expression(expected, min_prec, NULL);
}

static Type *type_name(void) {
    if (take("(")) return sum_tail(tuple_annotation());
    Name id = qualified_name();
    if (!id.unit && active && active->actual && !strcmp(active->param.text, id.text)) return sum_tail(active->actual);
    if (take("~")) {
        SumFamily *sf = sum_family(id);
        Type *arg = type_name();
        if (sf) return join_types(arg,sf->alternatives);
        return record_instance(family(id),arg);
    }
    return sum_tail(simple_type(id));
}

static void binding(void) {
    if (depth) fail("declare locals outside control flow");
    if (take("(")) { unpack_binding(); return; }
    Name id = name();
    Type *t = take(":") ? type_name() : NULL;
    if (t && take("[")) { array_binding(id, t); return; }
    Value v;
    if (take("=")) {
        if (!t && bind_slice(id,NULL)) return;
        if (!t && transfer_ahead()) {
            unsigned cols = 0;
            LLVMValueRef data = transfer(&t, NULL, &cols);
            Local *owner = local(id,t,0);
            owner->columns = cols;
            attach_view(owner, data, OWNER, true);
            return;
        }
        v = assignment_value(t);
    } else v = (Value){t, default_value(t, id)};
    LLVMBuildStore(builder, v.ir, local(id, v.type, 0)->addr);
    if (take(",")) binding();
}

static bool statements(void);

#include "control.inc"

static void write_bytes(void) {
    expect("Windows"); expect(":"); expect(":"); expect("write"); expect("(");
    Local *v = lookup(name());
    if (!v->view && v->type == &raw_types[0]) {
        expect(",");
        Value size = expression(NULL, 0);
        if (!size.type->bits) fail("write requires an integer length");
        expect(")");
        LLVMValueRef ptr = LLVMBuildLoad2(builder, v->type->ir, v->addr, "payload");
        LLVMTypeRef i32 = LLVMInt32TypeInContext(context);
        LLVMTypeRef i64 = LLVMInt64TypeInContext(context);
        guard(LLVMBuildIsNotNull(builder, ptr, "has_buffer"));
        LLVMValueRef prev = LLVMConstInt(i32, UINT32_MAX, 0);
        LLVMValueRef header = LLVMBuildGEP2(builder, i32, ptr, &prev, 1, "header");
        LLVMValueRef capacity = LLVMBuildLoad2(builder, i32, header, "capacity");
        LLVMValueRef length = LLVMBuildZExtOrBitCast(builder, size.ir, i64, "");
        guard(LLVMBuildICmp(builder, LLVMIntULE, length,
                            LLVMBuildZExt(builder, capacity, i64, ""), "bounded"));
        write_stdout(ptr, LLVMConstNull(i32), LLVMBuildTrunc(builder, length, i32, ""));
        return;
    }
    if (!v->view || v->columns || v->ragged || v->type->bits != 8) fail("expected byte array");
    readable(v,v->id);
    v->readers++;
    LLVMValueRef view = load_view(v->view), length = length_of(view);
    expect(",");
    LLVMValueRef start = size_expr();
    expect(")");
    v->readers--;
    guard(LLVMBuildICmp(builder,LLVMIntULE,start,length,"valid_start"));
    guard(LLVMBuildICmp(builder,LLVMIntULE,length,size_value(UINT32_MAX),"valid_length"));
    LLVMTypeRef i32 = LLVMInt32TypeInContext(context);
    write_stdout(data_of(view), LLVMBuildTrunc(builder,start,i32,""), LLVMBuildTrunc(builder,length,i32,""));
}

static Procedure *find_proc(Name id) {
    for (int i = 0; i < nproc; ++i)
        if (!procedures[i].conversion && !procedures[i].overload && visible(procedures[i].id, id)) return &procedures[i];
    return NULL;
}

static void declare_fn(Procedure *p) {
    LLVMTypeRef args[MAX_ARGS];
    for (int i = 0; i < p->arity; i++) {
        if (!p->mode[i]) args[i] = p->args[i]->ir;
        else args[i] = p->mode[i] == MUT && p->dynamic[i] ? ptr_type : descriptor;
    }
    LLVMTypeRef ret = p->result ? p->result->ir : LLVMVoidTypeInContext(context);
    LLVMTypeRef sig = LLVMFunctionType(ret, args, p->arity, 0);
    char label[2 * NAME + 8];
    snprintf(label, sizeof label, "le.%s.%s", p->id.text, p->actual ? p->actual->id.text : "");
    p->fn = LLVMAddFunction(module, label, sig);
    LLVMSetLinkage(p->fn, LLVMInternalLinkage);
}

static Procedure *instantiate(Procedure *base, Type *arg) {
    for (int i = 0; i < nproc; i++)
        if (procedures[i].base == base && procedures[i].actual == arg) return &procedures[i];
    if (nproc == LIMIT) fail("too many specializations");
    Procedure *p = &procedures[nproc++];
    *p = *base;
    p->base = base;
    p->actual = arg;
    for (int i = 0; i < p->arity; i++) if (!p->args[i])
        p->args[i] = p->family_args[i] ? record_instance(p->family_args[i], arg) : arg;
    if (p->returns_param) p->result = arg;
    declare_fn(p);
    return p;
}

static Value membership(Value left) {
    Name op = token;
    bool on = is("on");
    next();
    if (!on && !left.type->sum) {
        Type *test = lookup_type(token);
        if (test && test->refinement) {
            next();
            if (left.type != test && !same_value_type(left.type,test->origin->parent))
                fail_at(op,"refinement membership needs its base type");
            return (Value){boolean_type(),accepts(test,left.ir)};
        }
    }
    if (!on && left.type->sum) return variant_test(left,simple_type(qualified_name()),op);
    Procedure *base = find_proc(op);
    if (!base || !base->word_op) fail_at(op, "import range as * for membership");
    if (!left.type->bits || !left.type->origin) fail_at(op, "membership needs a scalar");
    Procedure *p = instantiate(base, left.type);
    LLVMValueRef args[2] = {left.ir, NULL};
    if (on) {
        args[1] = expression(p->args[1], 3).ir;
    } else if (is(".")) {
        Initializer init = {0};
        read_items(&init, left.type);
        LLVMValueRef data = stack_slot(LLVMArrayType2(left.type->ir, init.count ? init.count : 1), "sequence");
        store_items(left.type, data, &init, 0, init.count);
        args[1] = view_of(data, size_value(init.count));
    } else {
        Local *bound = NULL;
        args[1] = pass_array(p, 1, &bound);
        bound->readers--;
    }
    return (Value){p->result, LLVMBuildCall2(builder, LLVMGlobalGetValueType(p->fn), p->fn, args, 2, "member")};
}

#include "interpolate.inc"
#include "input.inc"

static Value call(Name id) {
    Procedure *p = find_proc(id);
    if (!p) fail_at(id, "unknown procedure");
    if (p->param.text[0]) {
        expect("~");
        p = instantiate(p, type_name());
    }
    expect("(");
    if (interpolate(p)) return (Value){0};
    LLVMValueRef args[MAX_ARGS];
    Local *bound[MAX_ARGS] = {0};
    for (int i = 0; i < p->arity; i++) {
        if (is(")")) fail("too few arguments");
        if (i) expect(",");
        if (p->mode[i]) {
            args[i] = pass_array(p, i, &bound[i]);
            continue;
        }
        Type *expected = p->args[i];
        Value v = p->raw ? (logical_ahead(src.pos) ? expression(NULL,0) : parse_expression(NULL, 0, expected)) : expression(expected, 0);
        p = select_overload(p, v.type);
        expected = p->args[i];
        if (v.type->bits > expected->bits) fail("argument too wide");
        if (!v.type->bits && expected->bits) fail("expected scalar argument");
        args[i] = !v.type->bits ? v.ir : LLVMBuildZExtOrBitCast(builder, v.ir, expected->ir, "");
    }
    if (is(",") || (!p->arity && !is(")"))) fail("too many arguments");
    expect(")");
    for (int i = 0; i < p->arity; i++) if (bound[i]) {
        if (p->mode[i] == MUT) bound[i]->locked = false;
        else bound[i]->readers--;
    }
    return (Value){p->result, LLVMBuildCall2(builder, LLVMGlobalGetValueType(p->fn),
                                             p->fn, args, p->arity, "")};
}

static bool statements(void) {
    bool returned = false;
    expect("{");
    while (!take("}")) {
        if (returned) fail("unreachable statement after return");
        if (take("let")) binding();
        else if (take("if")) returned = conditional();
        else if (take("match")) returned = match_statement();
        else if (take("do")) loop(true);
        else if (take("while")) loop(false);
        else if (take("for")) for_array();
        else if (take("@")) {
            if (is("Windows")) write_bytes();
            else {
                expect("Lena"); expect(":"); expect(":"); expect("require"); expect("(");
                Value a = parse_expression(NULL, 0, NULL);
                if (!a.type->bits) fail("require needs scalar operands");
                LLVMIntPredicate test;
                if (take("!")) { expect("="); test = LLVMIntNE; }
                else { expect("<"); expect("="); test = LLVMIntULE; }
                Value b = expression(a.type, 0);
                expect(")");
                guard(LLVMBuildICmp(builder, test, a.ir, b.ir, "require"));
            }
        }
        else if (take("return")) {
            if (!active || !active->result) fail("expected return in value function");
            Value result = assignment_value(active->result);
            expect("}");
            cleanup_arrays();
            LLVMBuildRet(builder, result.ir);
            if (depth) LLVMPositionBuilderAtEnd(builder,block("after.return"));
            return true;
        } else {
            Name id = qualified_name();
            if (id.unit && !is("(") && !is("~")) fail_at(id, "expected qualified call");
            if (is(",")) unpack_assignment(id);
            else if (is("(") || is("~")) call(id);
            else {
                Local *v = lookup(id);
                if (v->view) { assign_array(v, id); continue; }
                LLVMValueRef addr = v->addr;
                Type *target = field_target(v->type, &addr);
                expect("=");
                Value rhs = assignment_value(target);
                LLVMBuildStore(builder, rhs.ir, addr);
            }
        }
    }
    return returned;
}

static void compile_body(Procedure *p) {
    /* Deferred library formatters depend on console and its str import.
       Bind them here without exporting their dependencies into main. */
    unsigned saved = opened[src.unit];
    if (p->overload && src.unit && console_unit)
        opened[src.unit] |= (1u << console_unit) | opened[console_unit];
    active = p;
    if (p->conversion || p->named_morphism) p->body = src;
    count = 0;
    LLVMPositionBuilderAtEnd(builder, LLVMAppendBasicBlockInContext(context, p->fn, "entry"));
    for (int i = 0; i < p->arity; i++) bind_parameter(p, i);
    bool returned = statements();
    if (!p->result) {
        cleanup_arrays();
        LLVMBuildRetVoid(builder);
    }
    else if (!returned) fail_at(p->id, "missing return");
    else if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(builder))) LLVMBuildUnreachable(builder);
    active = NULL;
    opened[src.unit] = saved;
}

/* A default morphism is visible in its defining module and via open imports.
   It is considered only at an explicit target(value) expression. */
static void default_morphism(Name id, Type *from) {
    expect("-"); expect(">");
    Name target = qualified_name();
    Type *to = lookup_type(target);
    if (!from || !to || !from->origin || !to->origin ||
        (!from->bits && !from->real_bits) || (!to->bits && !to->real_bits) ||
        (!from->origin->parent && !to->origin->parent) ||
        from == to || from->origin->parent == to || to->origin->parent == from)
        fail_at(id,"expected distinct types without a built-in morphism, including a derived type");
    if (nproc == LIMIT) fail("too many procedures");
    for (int i = 0; i < nproc; i++) {
        Procedure *q = &procedures[i];
        if (q->conversion && q->id.unit == src.unit && q->args[0] == from && q->result == to)
            fail_at(id,"duplicate morphism");
    }
    Procedure *p = &procedures[nproc++];
    p->id = id;
    strcpy(p->id.text,"$convert");
    p->id.unit = src.unit;
    p->conversion = true;
    p->arity = 1;
    p->args[0] = from;
    p->result = to;
    expect("("); p->names[0] = name(); expect(")");
    declare_fn(p);
    compile_body(p);
}

static bool console_scope;
static void top_level(void) {
    bool morphism = take("morphism");
    if (morphism && !ahead(1,"(")) {
        Name source = qualified_name();
        default_morphism(source,lookup_type(source));
        return;
    }
    bool overload = !morphism && take("overload");
    int op = -1;
    Name id;
    bool word_op = false;
    if (!morphism && take("operator")) {
        if (is("on") || is("in")) { word_op = true; id = name(); }
        else {
        op = symbol();
        if (op < 0 || overload) fail("expected binary operator");
        id = token;
        next();
        }
    } else id = overload ? qualified_name() : name();
    Name param = {0};
    if (op >= 0 || overload) {
        if (!is("(")) fail("expected parameter list");
    } else if (take("~")) param = name();
    if (!take("(")) { declaration(id, param); return; }
    if ((!overload && op < 0 && find_proc(id)) || nproc == LIMIT) fail_at(id, "duplicate or excess procedure");
    Procedure *p = &procedures[nproc++];
    p->id = id;
    p->id.unit = src.unit;
    p->param = param;
    p->raw = console_scope && !morphism;
    p->overload = overload;
    p->named_morphism = morphism;
    p->word_op = word_op;
    if (!is(")")) do {
        if (p->arity == MAX_ARGS) fail("too many parameters");
        int i = p->arity++;
        if (take("const")) p->mode[i] = READ;
        else if (take("mut")) p->mode[i] = MUT;
        else if (take("yield")) p->mode[i] = OWNER;
        p->names[i] = name();
        for (int j = 0; j < i; j++)
            if (!strcmp(p->names[j].text, p->names[i].text)) fail_at(p->names[i], "duplicate parameter");
        expect(":");
        if (param.text[0] && family(token) && ahead(1,"~") && ahead(2,param.text)) {
            p->family_args[i] = family(token);
            next(); next(); next();
        } else if (!param.text[0] || !take(param.text)) p->args[i] = type_name();
        if (p->mode[i]) {
            if (op >= 0 || overload) fail("array parameter not supported here");
            expect("[");
            p->dynamic[i] = take("*");
            expect("]");
            if (p->mode[i] == OWNER && !p->dynamic[i]) fail("yield requires [*]");
        }
    } while (take(","));
    expect(")");
    if (overload && !p->arity) fail_at(id, "overload expects one argument and nil result, e.g. overload println(x:u18):nil { ... }");
    expect(":");
    if (!is("nil") || ahead(1,"|") || ahead(1,"?")) {
        if (param.text[0] && take(param.text)) p->returns_param = true;
        else p->result = type_name();
    } else next();
    if (morphism && (p->arity != 1 || p->mode[0] || !p->result || lookup_type(id)))
        fail_at(id,"named morphism needs a distinct name, one value and a result");
    if (word_op) {
        bool on = !strcmp(id.text, "on");
        if (!param.text[0] || p->arity != 2 || p->result != boolean_type() ||
            p->args[0] || p->args[1] || p->mode[0] || p->family_args[0] ||
            (on ? (!p->family_args[1] || p->mode[1]) :
                  (p->family_args[1] || p->mode[1] != READ || p->dynamic[1])))
            fail_at(id, "invalid membership operator signature");
    }
    if (overload) {
        if (p->arity != 1 || p->result)
            fail_at(id, "overload expects one argument and nil result");
        p->target = find_proc(id);
        /* Prelude formatters are parsed before console is imported. */
        if (!p->target && (id.unit || !src.unit)) fail_at(id, "unknown overload target");
        if (p->target && (!p->target->raw || p->target->arity != 1 || p->target->result))
            fail_at(id, "expected a unary console procedure");
        for (int i = 0; i < nproc - 1; i++)
            if (procedures[i].overload && !strcmp(procedures[i].id.text, id.text) &&
                procedures[i].args[0] == p->args[0]) fail_at(id, "duplicate overload");
    }
    if (op >= 0) {
        Type *t = p->result;
        if (!t || !t->record || p->arity != 2 || p->args[0] != t || p->args[1] != t)
            fail_at(id, "operator expects two matching records and the same result type");
        if (t->ops[op]) fail_at(id, "duplicate operator");
        declare_fn(p);
        t->signature = LLVMGlobalGetValueType(p->fn);
        t->ops[op] = p->fn;
        compile_body(p);
    } else if (param.text[0] || overload) {
        p->body = src;
        expect("{");
        int braces = 1;
        while (braces) {
            if (take("{")) braces++;
            else if (take("}")) braces--;
            else next();
        }
    } else {
        declare_fn(p);
        compile_body(p);
    }
}

static void imports(void) {
    while (take("import")) {
        Name id = name();
        expect("as");
        Name alias = {0};
        if (!take("*")) alias = name();
        int target = 0;
        for (int i = 0; i < nsources; ++i)
            if (!strcmp(filenames[i], id.text)) target = i + 1;
        if (target) { bind_import(alias, target); continue; }
        if (nsources == 16) fail("too many imports");
        Source source = src;
        strcpy(filenames[nsources], id.text);
        open_source(filenames[nsources]);
        target = src.unit;
        imports();
        console_scope = !strcmp(id.text, "console");
        if (console_scope) console_unit = target;
        int begin = ntypes, def = ndefs;
        while (!is("")) top_level();
        if (console_scope) {
            for (int i = begin; i < ntypes; i++) types[i].id.text[0] = 0;
            for (int i = def; i < ndefs; i++) defs[i].id.text[0] = 0;
        }
        console_scope = false;
        resume(source);
        bind_import(alias, target);
    }
}



#include "morphism_inspect.inc"
#include "inspect.inc"

static void release_sources(void) {
    for (int i = 0; i < nsources; ++i) {
        release_tokens(sources[i]);
        free(sources[i].text);
    }
}

static int finish_inspection(const char *query) {
    int result = inspect_type(query);
    release_sources();
    dispose_backend();
    return result;
}

static int run_compiler(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--version")) {
        puts("Lena " LENA_VERSION " (preview, Windows x64)");
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "--help")) return usage(0);
    const char *inspect = NULL;
    int keep = 1;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i],"--inspect")) {
            if (inspect || i+1 == argc || argv[i+1][0] == '-') return usage(1);
            inspect = argv[++i];
        } else if (!strcmp(argv[i], "--explain")) explain = true;
        else if (!strcmp(argv[i], "--no-algebra")) no_algebra = true;
        else if (!strcmp(argv[i], "--color=always")) color_mode = 1;
        else if (!strcmp(argv[i], "--color=never")) color_mode = -1;
        else if (!strcmp(argv[i], "--color=auto")) color_mode = 0;
        else if (!strncmp(argv[i], "--", 2) && strcmp(argv[i], "--no-prelude")) return usage(1);
        else argv[keep++] = argv[i];
    }
    argc = keep;
    if (inspect) {
        if (argc > 3 || (argc > 1 && !strcmp(argv[1],"--no-prelude"))) return usage(1);
    } else if ((argc != 3 && argc != 4) || !strcmp(argv[1], argv[2]) ||
               (argc == 4 && !strcmp(argv[3], argv[2]))) return usage(1);
    const char *prelude = argc == (inspect ? 3 : 4) ? argv[argc-1] : NULL;
    initialize();
    init_nil();
    index_type.bits = 64;
    index_type.ir = LLVMInt64TypeInContext(context);
    ptr_type = LLVMPointerTypeInContext(context, 0);
    LLVMTypeRef layout[] = {ptr_type, index_type.ir};
    descriptor = LLVMStructTypeInContext(context, layout, 2, 0);
    if (!prelude || strcmp(prelude,"--no-prelude")) {
        if (!prelude) {
            strcpy(filenames[nsources], "core/prelude");
            open_source(filenames[nsources]);
        } else open_source(prelude);
        src.unit = prelude_unit = nsources;
        while (!is("")) top_level();
    }
    if (argc == 1) return finish_inspection(inspect);
    open_source(argv[1]);
    imports();
    for (int i = 0; i < nproc; ++i) {
        Procedure *p = &procedures[i];
        if (p->overload && !p->target && console_unit) {
            Name id = p->id;
            id.unit = console_unit;
            p->target = find_proc(id);
        }
    }
    if (inspect) {
        while (!is("") && !is("main")) top_level();
        return finish_inspection(inspect);
    }
    while (!take("main")) top_level();
    expect("("); expect(")"); expect(":"); expect("nil");
    function("lena_start", LLVMFunctionType(LLVMVoidTypeInContext(context), NULL, 0, 0));
    count = 0;
    statements();
    if (!is("")) fail("unexpected trailing input");
    cleanup_arrays();
    exit_process(0);
    // Calls enqueue concrete instances. Compiling one may enqueue more.
    bool pending;
    do {
        pending = false;
        for (int i = 0; i < nproc; ++i) {
            Procedure *p = &procedures[i];
            if ((!p->base && !p->used) || LLVMCountBasicBlocks(p->fn)) continue;
            resume(p->body);
            compile_body(p);
            pending = true;
        }
    } while (pending);
    release_sources();
    if (explain)
        fprintf(stderr,"\nLena algebra: %d checked identities, %d reductions%s\n",
                law_count,reductions,no_algebra ? " (optimization disabled)" : "");
    return write_output(argv[2]);
}

int wmain(int argc, wchar_t **wide) {
    char **args = calloc((size_t)argc+1,sizeof *args);
    char **owned = calloc((size_t)argc+1,sizeof *owned);
    if (!args || !owned) return 1;
    for (int i = 0; i < argc; i++) args[i] = owned[i] = utf8_path(wide[i]);
    int result = run_compiler(argc,args);
    for (int i = 0; i < argc; i++) free(owned[i]);
    free(owned);
    free(args);
    return result;
}
