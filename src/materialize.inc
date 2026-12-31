/* Included by the parser after type lookup. This is a bounded compile-time
   evaluator. It has no access to the LLVM builder, files or host functions. */
enum { FIELDS = 8, SLOTS = 32, STEPS = 64 };
typedef struct { int reg; uint64_t literal; } Operand;
typedef struct {
    enum { ASSIGN, REJECT, REPEAT, FIELD } kind;
    int dst;
    Operand lhs, rhs;
    char op;
    Name message;
} Step;

struct Record {
    struct Record *next;
    Name fields[FIELDS], vars[SLOTS], marker;
    Type *types[FIELDS];
    int nf, nv, size;
    Step code[STEPS];
};
static struct Record records[LIMIT], alternatives[LIMIT];

static int field_index(Type *t, Name id) {
    if (!t->record) fail_at(id, "field access requires a struct");
    for (int i = 0; i < t->record->nf; i++)
        if (!strcmp(id.text, t->record->fields[i].text)) return i;
    fail_at(id, "unknown field");
}

static int slot(struct Record *r, Name id, bool create) {
    for (int i = 0; i < r->nv; ++i) {
        if (strcmp(id.text, r->vars[i].text)) continue;
        if (create) fail_at(id, "duplicate materializer variable");
        return i;
    }
    if (!create) fail_at(id, "unknown materializer variable");
    if (r->nv == SLOTS) fail("too many materializer variables");
    r->vars[r->nv] = id;
    return r->nv++;
}

static Operand operand(struct Record *r) {
    if (isdigit((unsigned char)token.text[0])) return (Operand){-1, number()};
    return (Operand){slot(r, name(), false), 0};
}

static Step *instruction(struct Record *r) {
    if (r->size == STEPS) fail("materializer too large");
    return &r->code[r->size++];
}

static void formula(struct Record *r, Step *s) {
    s->lhs = operand(r);
    if (symbol() >= 0) {
        s->op = token.text[0];
        next();
        s->rhs = operand(r);
    }
}

static Name quoted_text(void) {
    Name s = token;
    if (!s.bytes || s.length >= NAME || memchr(s.bytes, 0, s.length))
        fail("expected short quoted text");
    memcpy(s.text, s.bytes, s.length);
    s.text[s.length] = 0;
    next();
    return s;
}

static void meta_provider(void) {
    expect("@"); expect("Lena"); expect(":"); expect(":");
}

static void parse_rule(Type *t, struct Record *r) {
    expect("(");
    for (int i = 0; i < 2; i++) {
        slot(r, name(), true);
        expect(":"); meta_provider(); expect("integer");
        if (!i) {
            r->marker = quoted_text();
            size_t n = strlen(r->marker.text);
            if (n < 2 || n > 8 || strspn(r->marker.text, "./:%~|^&!?") != n)
                fail_at(r->marker, "expected 2..8 punctuation characters");
        }
    }
    expect(")"); expect(":"); expect("self"); expect("{");
    int loop = -1;
    while (!take("return")) {
        if (take("do")) {
            if (loop >= 0) fail("nested materializer loop");
            expect("{");
            loop = r->size;
            continue;
        }
        Step *s = instruction(r);
        if (loop >= 0 && take("}")) {
            expect("while"); expect("(");
            s->kind = REPEAT;
            s->dst = loop;
            s->lhs = operand(r);
            expect("!"); expect("=");
            s->rhs = operand(r);
            expect(")");
            loop = -1;
        } else if (take("if")) {
            s->kind = REJECT;
            expect("(");
            s->lhs = operand(r);
            expect("="); expect("=");
            s->rhs = operand(r);
            expect(")"); expect("{"); meta_provider(); expect("error"); expect("(");
            s->message = quoted_text();
            expect(")"); expect("}");
        } else {
            bool create = take("let");
            Name id = name();
            expect("=");
            formula(r, s);
            s->kind = ASSIGN;
            s->dst = slot(r, id, create);
        }
    }
    if (loop >= 0) fail("unclosed materializer loop");
    expect("{");
    bool seen[FIELDS] = {0};
    for (int i = 0; i < r->nf; i++) {
        if (i) expect(",");
        Step *s = instruction(r);
        s->kind = FIELD;
        s->dst = field_index(t, name());
        if (seen[s->dst]) fail("duplicate field initializer");
        seen[s->dst] = true;
        expect("=");
        formula(r, s);
    }
    expect("}"); expect("}");
}

static void record_type(Name id, Name parameter, Type *actual) {
    if (ntypes == LIMIT || ndefs == LIMIT) fail("too many types");
    Type *t = &types[ntypes];
    t->id = id;
    t->origin = &defs[ndefs++];
    t->origin->id = id;
    struct Record *r = t->record = &records[ntypes];
    LLVMTypeRef layout[FIELDS];
    expect("{");
    while (!is("}") && !is("materialize")) {
        if (r->nf == FIELDS) fail("too many fields");
        Name field = name();
        for (int i = 0; i < r->nf; i++)
            if (!strcmp(field.text, r->fields[i].text)) fail_at(field, "duplicate field");
        expect(":");
        Name field_type = qualified_name();
        Type *member = actual && !strcmp(parameter.text, field_type.text) ? actual : lookup_type(field_type);
        SumFamily *sf = sum_family(field_type);
        if (sf && take("~")) {
            Name arg = qualified_name();
            Type *concrete = actual && !strcmp(parameter.text,arg.text) ? actual : simple_type(arg);
            member = join_types(concrete,sf->alternatives);
        }
        if (!member || !member->ir) fail("unknown field type (recursive fields need separate storage)");
        member = sum_tail(member);
        r->fields[r->nf] = field;
        r->types[r->nf] = member;
        layout[r->nf++] = member->ir;
        take(",");
    }
    if (!r->nf) fail("empty struct");
    if (take("materialize")) {
        for (int i = 0; i < r->nf; i++)
            if (!r->types[i]->bits || r->types[i]->refinement) fail("materializer needs unrestricted integer fields");
        parse_rule(t, r);
    }
    if (take("materialize")) {
        struct Record *alt = r->next = &alternatives[ntypes];
        alt->nf = r->nf;
        memcpy(alt->types, r->types, sizeof r->types);
        parse_rule(t, alt);
        if (!strcmp(r->marker.text, alt->marker.text)) fail("duplicate literal pattern");
    }
    expect("}");
    t->ir = LLVMStructTypeInContext(context, layout, r->nf, 0);
    LLVMValueRef values[FIELDS];
    bool complete = !r->marker.text[0];
    for (int i = 0; i < r->nf; i++) {
        values[i] = r->types[i]->default_ir;
        if (!values[i]) complete = false;
    }
    if (complete) t->default_ir = LLVMConstNamedStruct(t->ir, values, r->nf);
    ntypes++;
}

static uint64_t read_value(Operand op, const uint64_t *regs) {
    return op.reg < 0 ? op.literal : regs[op.reg];
}

static uint64_t evaluate(char op, uint64_t a, uint64_t b, Name at) {
    switch (op) {
    case 0: return a;
    case '+': if (a <= UINT64_MAX - b) return a + b; break;
    case '-': if (a >= b) return a - b; break;
    case '*': if (!b || a <= UINT64_MAX / b) return a * b; break;
    case '/': if (b) return a / b; break;
    case '%': if (b) return a % b; break;
    }
    fail_at(at, "materializer arithmetic overflow or division by zero");
}

static LLVMValueRef materialize(Type *t, struct Record *r, Name at, uint64_t x, uint64_t y) {
    uint64_t regs[SLOTS] = {x, y};
    LLVMValueRef values[FIELDS];
    int budget = 4096;
    for (int pc = 0; pc < r->size;) {
        if (!budget--) fail_at(at, "materializer step limit exceeded");
        Step *s = &r->code[pc++];
        uint64_t a = read_value(s->lhs, regs), b = read_value(s->rhs, regs);
        if (s->kind == REJECT) {
            if (a == b) fail_at(at, s->message.text);
        } else if (s->kind == REPEAT) {
            if (a != b) pc = s->dst;
        } else {
            uint64_t v = evaluate(s->op, a, b, at);
            if (s->kind == ASSIGN) regs[s->dst] = v;
            else {
                Type *field = r->types[s->dst];
                if (!fits(v, field->bits)) fail_at(at, "materialized field out of range");
                values[s->dst] = LLVMConstInt(field->ir, v, 0);
            }
        }
    }
    return LLVMConstNamedStruct(t->ir, values, r->nf);
}

/* The scanner leaves punctuation separate. Match adjacent tokens only. */
static Type *match_rule(Type *expected, Name at, struct Record **rule) {
    Type *found = NULL;
    size_t longest = 0;
    bool ambiguous = false;
    for (int i = first_type; i < ntypes; i++) {
        Type *t = &types[i];
        if (!t->record || !t->record->marker.text[0] || !t->id.text[0] || (expected && expected != t)) continue;
        for (struct Record *r = t->record; r; r = r->next) {
            const char *m = r->marker.text;
            size_t j = 0;
            while (m[j] && src.pos + j < src.size) {
                Name part = src.items[src.pos + j];
                if (part.text[0] != m[j] || part.row != token.row ||
                    part.col != token.col + (int)j) break;
                j++;
            }
            if (m[j] || j < longest) continue;
            ambiguous = j == longest;
            longest = j;
            found = t;
            *rule = r;
        }
    }
    if (ambiguous) fail_at(at, "ambiguous literal: specify the target type");
    while (longest--) next();
    return found;
}
