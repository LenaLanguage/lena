#include "backend.h"
#include <ctype.h>
#include <wchar.h>
#include <errno.h>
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
} Name;
typedef struct { const char *file; Name *items; size_t pos, size; } Source;
static Source src;
static Name token;
static const char *path;

static _Noreturn void fail_at(Name at, const char *message) {
    fprintf(stderr, "%s:%d:%d: %s (near '%s')\n", path, at.row, at.col,
            message, at.text[0] ? at.text : "<eof>");
    exit(1);
}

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

#include "text.inc"

static void open_source(const char *file) {
    if (nsources == 16) fail("too many imports");
    path = file;
    FILE *f;
    if (file == filenames[nsources]) {
        wchar_t full[4096];
        int n = swprintf(full, 4096, L"%ls/%hs.le", WIDE(STD_PATH), file);
        if (n < 0 || n >= 4096) fail("module path too long");
        f = _wfopen(full, L"rb");
    } else f = fopen(file, "rb");
    if (!f) { perror(file); exit(1); }
    Source s = {.file = file};
    size_t capacity = 0;
    int row = 1, col = 1, c = fgetc(f);
    if (c == 0xef) {
        if (fgetc(f) != 0xbb || fgetc(f) != 0xbf)
            fail_at((Name){.row=1, .col=1}, "invalid UTF-8 prefix");
        c = fgetc(f);
    }
    for (;;) {
        while (isspace(c) || c == '#') {
            if (c == '#') while (c != EOF && c != '\n') c = fgetc(f);
            if (c == EOF) break;
            if (c == '\n') { row++; col = 1; } else col++;
            c = fgetc(f);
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
                c = fgetc(f);
                col++;
                if (quote && c == quote) {
                    if (n >= NAME - 1) fail("character too long");
                    token.text[n] = (char)quote;
                    c = fgetc(f);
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

static uint64_t number(void) {
    char *end;
    errno = 0;
    uint64_t n = strtoull(token.text, &end, 10);
    if (errno || *end || end == token.text) fail("expected unsigned integer");
    next();
    return n;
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

typedef struct {
    Name id;
    unsigned bits; /* zero denotes a width parameter */
    Binary ops[OPS];
    bool has_default, is_signed;
    uint64_t initial;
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
    LLVMTypeRef ir, signature;
    LLVMValueRef ops[OPS];
} Type;

static Definition defs[LIMIT];
static Type types[LIMIT];
static int ndefs, ntypes, first_type, first_def;

static Definition *lookup_def(Name id) {
    for (int i = first_def; i < ndefs; i++)
        if (!strcmp(defs[i].id.text, id.text)) return &defs[i];
    return NULL;
}

static Type *lookup_type(Name id) {
    for (int i = first_type; i < ntypes; i++)
        if (!strcmp(types[i].id.text, id.text)) return &types[i];
    return NULL;
}

static bool fits(uint64_t n, unsigned bits) {
    return bits == 64 || n < (UINT64_C(1) << bits);
}

/* Emit ordinary typed functions so even literal operands exercise the operator. */
static void specialize(Name id, Definition *d, unsigned bits) {
    if (ntypes == LIMIT) fail("too many types");
    if (!fits(d->initial, bits)) fail("DEFAULT out of range");
    Type *t = &types[ntypes++];
    t->id = id;
    t->origin = d;
    t->bits = bits;
    t->ir = LLVMIntTypeInContext(context, bits);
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
    d->ops[op] = operation();
    expect("("); expect(a.text); expect(","); expect(b.text); expect(")");
    expect("}");
}

#include "materialize.inc"
#include "layout.inc"
#include "range.inc"

static void declaration(Name id, Name param) {
    if (lookup_def(id) || lookup_type(id)) fail("duplicate type");
    bool generic = param.text[0] != 0;
    expect("=");
    if (take("struct")) {
        if (generic) save_record(id, param);
        else record_type(id, param, NULL);
        return;
    }
    if (!take("type")) {
        if (generic) fail("expected type definition");
        Definition *base = lookup_def(name());
        if (!base || base->bits || lookup_type(base->id)) fail("expected generic type");
        expect("~");
        specialize(id, base, width());
        return;
    }
    if (ndefs == LIMIT) fail("too many definitions");
    Definition *d = &defs[ndefs++];
    d->id = id;
    provider();
    if (!generic && take("struct")) { layout_type(d); return; }
    expect("int"); expect("(");
    if (generic) expect(param.text);
    else d->bits = width();
    if (!generic && take(",")) { expect("signed"); d->is_signed = true; }
    expect(")"); expect("{");
    while (!take("}")) {
        if (take("const")) {
            expect("DEFAULT"); expect(":"); expect("self"); expect("=");
            if (d->has_default) fail("duplicate DEFAULT");
            Name literal = token;
            d->initial = number();
            if (d->bits && !fits(d->initial, d->bits)) fail_at(literal, "DEFAULT out of range");
            d->has_default = true;
        } else {
            expect("operator");
            parse_operator(d);
        }
    }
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
    bool raw, returns_param, overload, used, word_op;
    Source body;
    struct Procedure *base;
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

static Value expression(Type *expected, int min_prec);

static Value parse_expression(Type *expected, int min_prec, Type *literal_default);
#include "buffer.inc"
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
               !(field->origin == replacement.type->origin && field->bits == replacement.type->bits)) {
        fail_at(literal, "component type mismatch");
    }
    base.ir = LLVMBuildInsertValue(builder, base.ir, replacement.ir, i, "insert");
    return base;
}

static Value membership(Value left);
static Value parse_expression(Type *expected, int min_prec, Type *literal_default) {
    Name start = token;
    Type *context_type = expected;
    Value left;
    if (range_ahead()) {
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
            if (!expected) expected = literal_default;
            if (!expected) fail_at(start, "literal needs a type");
            if (!expected->bits) fail_at(start, "literal does not match materializer");
            if (!fits(n, expected->bits - (expected->origin && expected->origin->is_signed))) fail_at(start, "literal out of range");
            left = (Value){expected, LLVMConstInt(expected->ir, n, 0)};
        }
    } else {
        Name id = name();
        if (!strcmp(id.text,"input") && is("(") && !find_proc(id)) left = input_value(expected);
        else if ((is("(") || is("~")) && find_proc(id)) {
            left = call(id);
            if (!left.type) fail_at(id, "nil procedure used as a value");
        } else if (take("(")) {
            Type *to = lookup_type(id);
            if (!to) fail("unknown cast");
            Value from = expression(NULL, 0);
            expect(")");
            if (!to->bits || !from.type->bits) fail_at(id, "cannot cast struct");
            left = (Value){to, LLVMBuildIntCast2(builder, from.ir, to->ir, 0, "cast")};
        } else {
            Local *v = lookup(id);
            if (v->view) left = array_read(v, id);
            else left = (Value){v->type, LLVMBuildLoad2(builder, v->type->ir, v->addr, "")};
        }
    }
    while (take(".")) {
        if (left.type->tuple) {
            uint64_t index = number();
            if (index >= left.type->tuple->count) fail("tuple index out of bounds");
            left.ir = LLVMBuildExtractValue(builder, left.ir, (unsigned)index, "item");
            left.type = left.type->tuple->items[index];
            continue;
        }
        int i = field_index(left.type, name());
        left.ir = LLVMBuildExtractValue(builder, left.ir, (unsigned)i, "field");
        left.type = left.type->record->types[i];
    }
    if (expected && (expected->origin != left.type->origin || expected->bits != left.type->bits)) {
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
    }
    if (!min_prec && (is("on") || is("in"))) {
        left = membership(left);
        if (context_type && context_type->bits != 1)
            fail_at(start, "membership result needs bool");
    }
    return left;
}

static LLVMValueRef predicate(void);
static Value expression(Type *expected, int min_prec) {
    if (!min_prec && expected && expected->bits == 1 && !strcmp(expected->id.text, "bool"))
        return (Value){expected, predicate()};
    return parse_expression(expected, min_prec, NULL);
}

static Type *type_name(void) {
    if (take("(")) return tuple_annotation();
    Name id = name();
    if (active && active->actual && !strcmp(active->param.text, id.text)) return active->actual;
    if (take("~")) return record_instance(family(id), type_name());
    Type *t = lookup_type(id);
    if (!t) fail_at(id, "unknown type");
    return t;
}

static void binding(void) {
    if (depth) fail("declare locals outside control flow");
    if (take("(")) { unpack_binding(); return; }
    Name id = name();
    Type *t = take(":") ? type_name() : NULL;
    if (t && take("[")) { array_binding(id, t); return; }
    Value v;
    if (take("=")) {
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

static void statements(void);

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
    if (!v->length || v->columns || v->ragged || v->type->bits != 8 || depth) fail("expected byte array outside loop");
    expect(",");
    LLVMValueRef start = index_for(v);
    expect(")");
    write_stdout(v->addr, LLVMBuildTrunc(builder, start, LLVMInt32TypeInContext(context), ""),
                 LLVMConstInt(LLVMInt32TypeInContext(context), v->length, 0));
}

static Procedure *find_proc(Name id) {
    for (int i = 0; i < nproc; ++i)
        if (!procedures[i].overload && !strcmp(procedures[i].id.text, id.text)) return &procedures[i];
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
        Value v = p->raw ? parse_expression(NULL, 0, expected) : expression(expected, 0);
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

static void statements(void) {
    expect("{");
    while (!take("}")) {
        if (take("let")) binding();
        else if (take("if")) conditional();
        else if (take("do")) loop(true);
        else if (take("while")) loop(false);
        else if (take("for")) for_array();
        else if (take("@")) {
            if (is("Windows")) write_bytes();
            else {
                expect("Lena"); expect(":"); expect(":"); expect("require"); expect("(");
                Value a = expression(NULL, 0);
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
            if (depth || !active || !active->result) fail("expected final return in value function");
            Value result = assignment_value(active->result);
            expect("}");
            cleanup_arrays();
            LLVMBuildRet(builder, result.ir);
            return;
        } else {
            Name id = name();
            if (is(",")) unpack_assignment(id);
            else if (is("(") || is("~")) call(id);
            else {
                Local *v = lookup(id);
                if (v->view) { assign_array(v, id); continue; }
                LLVMValueRef addr = v->addr;
                expect("=");
                Value rhs = assignment_value(v->type);
                LLVMBuildStore(builder, rhs.ir, addr);
            }
        }
    }
}

static void compile_body(Procedure *p) {
    active = p;
    count = 0;
    LLVMPositionBuilderAtEnd(builder, LLVMAppendBasicBlockInContext(context, p->fn, "entry"));
    for (int i = 0; i < p->arity; i++) bind_parameter(p, i);
    statements();
    if (!p->result) {
        cleanup_arrays();
        LLVMBuildRetVoid(builder);
    }
    else if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(builder))) fail_at(p->id, "missing return");
    active = NULL;
}

static bool console_scope;
static void top_level(void) {
    bool overload = take("overload");
    int op = -1;
    Name id;
    bool word_op = false;
    if (take("operator")) {
        if (is("on") || is("in")) { word_op = true; id = name(); }
        else {
        op = symbol();
        if (op < 0 || overload) fail("expected binary operator");
        id = token;
        next();
        }
    } else id = name();
    Name param = {0};
    if (op >= 0 || overload) {
        if (!is("(")) fail("expected parameter list");
    } else if (take("~")) param = name();
    if (!take("(")) { declaration(id, param); return; }
    if ((!overload && op < 0 && find_proc(id)) || nproc == LIMIT) fail_at(id, "duplicate or excess procedure");
    Procedure *p = &procedures[nproc++];
    p->id = id;
    p->param = param;
    p->raw = console_scope;
    p->overload = overload;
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
    expect(")"); expect(":");
    if (!take("nil")) {
        if (param.text[0] && take(param.text)) p->returns_param = true;
        else p->result = type_name();
    }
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
        expect("as"); expect("*");
        bool loaded = false;
        for (int i = 0; i < nsources; ++i)
            if (!strcmp(filenames[i], id.text)) loaded = true;
        if (loaded) continue;
        if (nsources == 16) fail("too many imports");
        Source source = src;
        strcpy(filenames[nsources], id.text);
        open_source(filenames[nsources]);
        imports();
        console_scope = !strcmp(id.text, "console");
        int begin = ntypes, def = ndefs;
        while (!is("")) top_level();
        if (console_scope) {
            for (int i = begin; i < ntypes; i++) types[i].id.text[0] = 0;
            for (int i = def; i < ndefs; i++) defs[i].id.text[0] = 0;
        }
        console_scope = false;
        resume(source);
    }
}

int main(int argc, char **argv) {
    if ((argc != 3 && argc != 4) || !strcmp(argv[1], argv[2]) ||
        (argc == 4 && !strcmp(argv[3], argv[2]))) {
        fprintf(stderr, "usage: lena source.le output.o [prelude.le]\n");
        return 1;
    }
    initialize();
    index_type.bits = 64;
    index_type.ir = LLVMInt64TypeInContext(context);
    ptr_type = LLVMPointerTypeInContext(context, 0);
    LLVMTypeRef layout[] = {ptr_type, index_type.ir};
    descriptor = LLVMStructTypeInContext(context, layout, 2, 0);
    if (argc == 4) {
        open_source(argv[3]);
        while (!is("")) top_level();
    }
    open_source(argv[1]);
    imports();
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
    for (int i = 0; i < nsources; ++i) {
        for (size_t j = 0; j < sources[i].size; j++) free(sources[i].items[j].bytes);
        free(sources[i].items);
    }
    emit_object(argv[2]);
    return 0;
}
