/* A distinct nominal type. Only declared variants construct a value. */
struct Enumeration {
    Type *base;
    Name names[LIMIT];
    uint64_t codes[LIMIT];
    int count;
};
static struct Enumeration enums[LIMIT];

static bool has_type_members(Name id) {
    Type *t = lookup_type(id);
    return t && (t->enumeration || t->real_bits || t->bits);
}

static void enum_type(Name id) {
    if (ntypes == LIMIT || ndefs == LIMIT) fail("too many types");
    struct Enumeration *e = &enums[ntypes];
    if (take("(")) {
        e->base = lookup_type(qualified_name());
        expect(")");
    } else e->base = lookup_type((Name){.text="u32"});
    if (!e->base || e->base->refinement || !e->base->bits || !e->base->origin || e->base->origin->is_signed)
        fail_at(id,"enum requires an unsigned integer representation");
    expect("{");
    while (!take("}")) {
        int i = e->count;
        if (i == LIMIT) fail("too many enum variants");
        Name variant = name();
        uint64_t code = 0;
        if (take("=")) code = number();
        else if (i) {
            if (e->codes[i-1] == UINT64_MAX) fail_at(variant,"enum value out of range");
            code = e->codes[i-1] + 1;
        }
        if (!fits(code,e->base->bits)) fail_at(variant,"enum value out of range");
        for (int j = 0; j < i; j++) {
            if (!strcmp(e->names[j].text,variant.text)) fail_at(variant,"duplicate enum variant");
            if (e->codes[j] == code) fail_at(variant,"duplicate enum value");
        }
        e->names[i] = variant;
        e->codes[i] = code;
        e->count++;
        if (!is("}")) expect(",");
    }
    if (!e->count) fail_at(id,"empty enum");
    Type *t = &types[ntypes++];
    t->id = id;
    t->origin = &defs[ndefs++];
    t->origin->id = id;
    t->enumeration = e;
    t->ir = e->base->ir;
    t->default_ir = LLVMConstInt(t->ir,e->codes[0],0);
}

static LLVMValueRef variant_value(Type *t) {
    expect(":"); expect(":");
    Name variant = name();
    struct Enumeration *e = t->enumeration;
    for (int i = 0; i < e->count; i++)
        if (!strcmp(variant.text,e->names[i].text))
            return LLVMConstInt(t->ir,e->codes[i],0);
    fail_at(variant,"unknown enum variant");
}
