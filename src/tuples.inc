/* Anonymous tuple types are interned by the ordered nominal component types. */
struct Tuple { unsigned count; Type *items[MAX_ARGS]; };
static struct Tuple tuples[LIMIT];
static Type *type_name(void);
static Value input_value(Type *expected);

static Type *tuple_type(Type **items, unsigned count_items) {
    if (count_items < 2) fail("a tuple requires at least two elements");
    for (int i = 0; i < ntypes; ++i) {
        struct Tuple *q = types[i].tuple;
        if (!q || q->count != count_items) continue;
        unsigned j = 0;
        while (j < count_items && array_type_equal(q->items[j], items[j])) ++j;
        if (j == count_items) return &types[i];
    }
    if (ntypes == LIMIT || ndefs == LIMIT) fail("too many tuple types");
    Type *type = &types[ntypes];
    struct Tuple *tuple = type->tuple = &tuples[ntypes++];
    type->origin = &defs[ndefs++];
    tuple->count = count_items;
    LLVMTypeRef layout[MAX_ARGS];
    strcpy(type->id.text, "(");
    for (unsigned j = 0; j < count_items; j++) {
        tuple->items[j] = items[j];
        layout[j] = items[j]->ir;
        size_t used = strlen(type->id.text);
        snprintf(type->id.text + used, NAME - used, "%s%s", j ? "," : "", items[j]->id.text);
    }
    if (strlen(type->id.text) < NAME-1) strcat(type->id.text, ")");
    type->ir = LLVMStructTypeInContext(context, layout, count_items, 0);
    return type;
}

static Type *tuple_annotation(void) {
    Type *items[MAX_ARGS];
    unsigned n = 0;
    do {
        if (n == MAX_ARGS) fail("too many tuple elements");
        items[n++] = type_name();
    } while (take(","));
    expect(")");
    return tuple_type(items, n);
}

static LLVMValueRef default_value(Type *t, Name id) {
    if (!t) fail_at(id, "missing initializer or DEFAULT");
    if (t->tuple) {
        LLVMValueRef vals[MAX_ARGS];
        for (unsigned i = 0; i < t->tuple->count; i++)
            vals[i] = default_value(t->tuple->items[i], id);
        return LLVMConstNamedStruct(t->ir, vals, t->tuple->count);
    }
    if (!t->origin || !t->origin->has_default) fail_at(id, "missing initializer or DEFAULT");
    return LLVMConstInt(t->ir, t->origin->initial, 0);
}

static Value tuple_items(Type *expected) {
    struct Tuple *q = expected ? expected->tuple : NULL;
    if (expected && !q) fail("expected scalar, got tuple");
    Type *types_in[MAX_ARGS];
    LLVMValueRef items[MAX_ARGS];
    unsigned n = 0;
    do {
        if (n == MAX_ARGS || (q && n == q->count)) fail("too many tuple elements");
        Value part = q ? expression(q->items[n], 0) : parse_expression(NULL, 0, lookup_type((Name){.text="i32"}));
        types_in[n] = part.type;
        items[n++] = part.ir;
    } while (take(","));
    if (q && n != q->count) fail("too few tuple elements");
    Type *type = q ? expected : tuple_type(types_in, n);
    LLVMValueRef aggregate = LLVMGetUndef(type->ir);
    for (unsigned i = 0; i < n; ++i)
        aggregate = LLVMBuildInsertValue(builder, aggregate, items[i], i, "tuple");
    return (Value){type, aggregate};
}

/* Distinguish grouping from construction without consuming the caller's comma. */
static bool tuple_comma(bool parenthesized) {
    unsigned level = 0;
    for (size_t i = src.pos; i < src.size; i++) {
        const char *s = src.items[i].text;
        if (!level) {
            if (!strcmp(s, ",")) return true;
            if (!parenthesized && i > src.pos &&
                (src.items[i].row != token.row || !strcmp(s,"=") || !strcmp(s,"let"))) return false;
        }
        if (!strcmp(s,"(") || !strcmp(s,"[") || !strcmp(s,"{")) level++;
        if (!strcmp(s,")") || !strcmp(s,"]") || !strcmp(s,"}")) {
            if (!level) return false;
            level--;
        }
    }
    return false;
}

static Value assignment_value(Type *t) {
    if (t && t->tuple && tuple_comma(false)) return tuple_items(t);
    return expression(t, 0);
}

static void unpack(Name *names, Type **annotations, unsigned n, bool declare) {
    Local *dest[MAX_ARGS];
    bool typed = annotations[0] != NULL;
    for (unsigned i = 0; i < n; i++) {
        for (unsigned j = 0; j < i; j++)
            if (!strcmp(names[i].text, names[j].text)) fail_at(names[i], "duplicate tuple target");
        if (!declare) {
            dest[i] = lookup(names[i]);
            if (dest[i]->view) fail_at(names[i], "cannot assign tuple to array");
            annotations[i] = dest[i]->type;
        } else if (typed != (annotations[i] != NULL)) fail("annotate all tuple targets or none");
    }
    Type *shape = (!declare || typed) ? tuple_type(annotations, n) : NULL;
    expect("=");
    Value rhs = assignment_value(shape);
    if (!rhs.type->tuple || rhs.type->tuple->count != n) fail("tuple arity mismatch");
    for (unsigned i = 0; i < n; i++) {
        if (declare) dest[i] = local(names[i], rhs.type->tuple->items[i], 0);
        LLVMValueRef part = LLVMBuildExtractValue(builder, rhs.ir, i, "unpack");
        LLVMBuildStore(builder, part, dest[i]->addr);
    }
}

static void unpack_binding(void) {
    Name ids[MAX_ARGS];
    Type *types_out[MAX_ARGS] = {0};
    unsigned n = 0;
    do {
        if (n == MAX_ARGS) fail("too many tuple targets");
        ids[n] = name();
        if (take(":")) types_out[n] = type_name();
        n++;
    } while (take(","));
    expect(")");
    unpack(ids, types_out, n, true);
}

static void unpack_assignment(Name first) {
    Name ids[MAX_ARGS] = {first};
    Type *types_out[MAX_ARGS] = {0};
    unsigned n = 1;
    while (take(",")) {
        if (n == MAX_ARGS) fail("too many tuple targets");
        ids[n++] = name();
    }
    unpack(ids, types_out, n, false);
}
