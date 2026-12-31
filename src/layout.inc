/* Physical layouts are nominal Lena types, even when LLVM shares the layout. */
struct Layout {
    Type *fields[FIELDS];
    unsigned count;
    bool text;
    enum { ZERO_PART, DATA_PART, SIZE_PART } parts[FIELDS];
};
static struct Layout layouts[LIMIT];
static Type raw_types[65]; /* slot 0 is ptr in address space 0 */
static Definition raw_defs[65];

static bool permits_zero(Type *t) {
    if (t->sum || t->refinement) return false;
    if (t->enumeration) {
        for (int i = 0; i < t->enumeration->count; i++)
            if (!t->enumeration->codes[i]) return true;
        return false;
    }
    if (t->record)
        for (int i = 0; i < t->record->nf; i++)
            if (!permits_zero(t->record->types[i])) return false;
    return true;
}

static Type *layout_field(void) {
    if (!is("@")) {
        Name id = name();
        Type *t = lookup_type(id);
        if (!t) fail_at(id, "unknown layout component");
        if (!permits_zero(t)) fail_at(id,"layout zero would create an invalid enum");
        return t;
    }
    if (ahead(1,"Lena")) {
        meta_provider();
        expect("static_bytes");
        Type *t = &raw_types[0];
        t->origin = &raw_defs[0];
        t->ir = LLVMPointerTypeInContext(context, 0);
        strcpy(t->id.text,"@Lena::static_bytes");
        return t;
    }
    provider();
    if (is("ptr")) fail("pointer types are not supported");
    expect("int"); expect("(");
    unsigned bits = width();
    expect(")");
    Type *t = &raw_types[bits];
    if (!t->ir) {
        t->origin = &raw_defs[bits];
        t->bits = bits;
        t->ir = LLVMIntTypeInContext(context, bits);
        snprintf(t->id.text, NAME, "@LLVM::int(%u)", bits);
    }
    return t;
}

static unsigned component(Type *t) {
    if (!t->layout) fail("expected @LLVM::struct value");
    Name at = token;
    uint64_t index = number();
    if (index >= t->layout->count) fail_at(at, "component index out of range");
    return (unsigned)index;
}

/* Symbolic evaluation: a register holds the sources of its components.
   The recipe can be reused for each literal without a runtime constructor. */
typedef struct { Name id; int parts[FIELDS]; } TextRegister;
typedef struct { Type *type; Name text; TextRegister vars[SLOTS]; int count; } TextRule;

static int text_slot(TextRule *r, Name id) {
    for (int i = 0; i < r->count; i++)
        if (!strcmp(r->vars[i].id.text, id.text)) return i;
    return -1;
}

static TextRegister text_expr(TextRule *r, int depth) {
    if (depth > STEPS) fail("text expression too deep");
    if (!is("@")) {
        Name id = name();
        int i = text_slot(r, id);
        if (i < 0) fail_at(id, "unknown text materializer variable");
        return r->vars[i];
    }
    provider();
    if (take("zero")) {
        expect("("); expect("self"); expect(")");
        return (TextRegister){0};
    }
    expect("insert"); expect("(");
    TextRegister v = text_expr(r, depth + 1);
    expect(","); expect("@");
    bool pointer = take("LLVM");
    if (!pointer) expect("Lena");
    expect(":"); expect(":"); expect(pointer ? "constant" : "size");
    expect("("); expect(r->text.text); expect(")"); expect(",");
    unsigned index = component(r->type);
    Type *field = r->type->layout->fields[index];
    if (pointer && field != &raw_types[0]) fail("constant needs static_bytes");
    if (!pointer && !field->bits) fail("size needs an integer component");
    v.parts[index] = pointer ? DATA_PART : SIZE_PART;
    expect(")");
    return v;
}

static void text_rule(Type *t) {
    TextRule r = {.type = t};
    expect("(");
    r.text = name();
    expect(":"); meta_provider(); expect("text"); expect(")");
    expect(":"); expect("self"); expect("{");
    while (!take("return")) {
        bool create = take("let");
        Name id = name();
        int i = text_slot(&r, id);
        if (create && (i >= 0 || !strcmp(id.text, r.text.text)))
            fail_at(id, "duplicate materializer variable");
        if (!create && i < 0) fail_at(id, "unknown text materializer variable");
        expect("=");
        TextRegister v = text_expr(&r, 0);
        if (create) {
            if (r.count == SLOTS) fail("too many materializer variables");
            i = r.count++;
        }
        v.id = id;
        r.vars[i] = v;
    }
    TextRegister result = text_expr(&r, 0);
    expect("}");
    for (unsigned i = 0; i < t->layout->count; i++)
        t->layout->parts[i] = result.parts[i];
    t->layout->text = true;
}

static void layout_type(Definition *d) {
    if (ntypes == LIMIT) fail("too many types");
    Type *t = &types[ntypes];
    t->id = d->id;
    t->origin = d;
    struct Layout *l = t->layout = &layouts[ntypes];
    LLVMTypeRef fields[FIELDS];
    expect("(");
    do {
        if (l->count == FIELDS) fail("too many layout components");
        Type *field = layout_field();
        l->fields[l->count] = field;
        fields[l->count++] = field->ir;
    } while (take(","));
    expect(")");
    t->ir = LLVMStructTypeInContext(context, fields, l->count, 0);
    expect("{");
    if (take("materialize")) text_rule(t);
    expect("}");
    ntypes++;
}

static Type *text_type(Type *expected) {
    if (expected) {
        if (expected->layout && expected->layout->text) return expected;
        char reason[320];
        bool numeric = expected->bits && expected->origin && token.length && token.length <= 20;
        uint64_t value = 0;
        for (unsigned i = 0; numeric && i < token.length; i++) {
            unsigned digit = (unsigned char)token.bytes[i] - '0';
            if (digit > 9 || value > (UINT64_MAX-digit)/10) numeric = false;
            else value = value*10 + digit;
        }
        if (numeric && fits(value,expected->bits - expected->origin->is_signed))
            snprintf(reason,sizeof reason,"expected %s, got a string literal; remove the quotes: %llu",
                     expected->id.text,(unsigned long long)value);
        else snprintf(reason,sizeof reason,"expected %s, got a string literal (no text materializer)",
                      expected->id.text);
        fail(reason);
    }
    Type *result = NULL;
    for (int i = first_type; i < ntypes; i++) {
        Type *t = &types[i];
        if (!t->id.text[0] || !t->layout || !t->layout->text) continue;
        if (result) fail("ambiguous text literal: specify the target type");
        result = t;
    }
    if (!result) fail("no text materializer in scope");
    return result;
}

static LLVMValueRef text_constant(Type *t, Name literal) {
    struct Layout *l = t->layout;
    /* Private backing capacity precedes the payload. This bounds writes even
       after a user replaces the public length with @LLVM::insert. */
    LLVMTypeRef i32 = LLVMInt32TypeInContext(context);
    LLVMValueRef parts[] = {
        LLVMConstInt(i32, literal.length, 0),
        LLVMConstStringInContext2(context, literal.bytes, literal.length, 0)
    };
    LLVMValueRef storage = LLVMConstStructInContext(context, parts, 2, 0);
    LLVMTypeRef storage_type = LLVMTypeOf(storage);
    LLVMValueRef g = LLVMAddGlobal(module, storage_type, "utf8");
    LLVMSetInitializer(g, storage);
    LLVMSetGlobalConstant(g, 1);
    LLVMSetLinkage(g, LLVMPrivateLinkage);
    LLVMValueRef indices[] = {LLVMConstInt(i32, 0, 0), LLVMConstInt(i32, 1, 0)};
    LLVMValueRef ptr = LLVMConstInBoundsGEP2(storage_type, g, indices, 2);
    LLVMValueRef result = LLVMConstNull(t->ir);
    for (unsigned i = 0; i < l->count; i++) {
        if (l->parts[i] == ZERO_PART) continue;
        LLVMValueRef part = ptr;
        if (l->parts[i] == SIZE_PART) {
            Type *size = l->fields[i];
            if (!fits(literal.length, size->bits)) fail("text length out of range");
            part = LLVMConstInt(size->ir, literal.length, 0);
        }
        result = LLVMBuildInsertValue(builder, result, part, i, "component");
    }
    return result;
}
