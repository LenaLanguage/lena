/* Generic record definitions are replayed once per concrete element type. */
typedef struct { Name id, parameter; Source body; } Family;
static Family families[LIMIT];
static int nfamilies;

static Family *family(Name id) {
    for (int i = 0; i < nfamilies; i++)
        if (visible(families[i].id, id)) return &families[i];
    return NULL;
}

static void save_record(Name id, Name parameter) {
    if (nfamilies == LIMIT || family(id)) fail_at(id, "duplicate or excess record family");
    families[nfamilies++] = (Family){id, parameter, src};
    expect("{");
    int braces = 1;
    while (braces) {
        if (take("{")) braces++;
        else if (take("}")) braces--;
        else next();
    }
}

static Type *record_instance(Family *f, Type *element) {
    if (!f || !element || !element->ir || !element->origin)
        fail("expected scalar record parameter");
    for (int i = 0; i < ntypes; i++)
        if (types[i].family == f && types[i].element == element) return &types[i];
    Source caller = src;
    resume(f->body);
    Name id = f->id;
    if (snprintf(id.text, NAME, "%s~%s", f->id.text, element->id.text) >= NAME)
        fail_at(id, "specialized type name too long");
    record_type(id, f->parameter, element);
    Type *t = &types[ntypes-1];
    t->family = f;
    t->element = element;
    resume(caller);
    return t;
}

static Type *builtin(const char *id) {
    Name key = {0};
    strcpy(key.text, id);
    Type *t = lookup_type(key);
    if (!t) fail("missing type: include std/core/prelude.le");
    return t;
}

static Type *boolean_type(void) {
    Type *t = builtin("bool");
    if (t->bits != 1) fail("bool must have width 1");
    return t;
}

static bool ahead(size_t n, const char *s) {
    return src.pos + n < src.size && !strcmp(src.items[src.pos+n].text, s);
}

static bool range_ahead(void) {
    size_t i = is("-") ? 1 : 0;
    return ahead(i+1, ".") && ahead(i+2, ".");
}

static Type *range_type(Type *element) {
    Family *f = family((Name){.text="range"});
    if (!f) fail("import range as * to use an interval");
    return record_instance(f, element);
}

static uint64_t endpoint(Type *element) {
    Name at = token;
    bool neg = take("-");
    uint64_t n = number();
    bool sign = element->origin->is_signed;
    if (neg) {
        if (!sign || n > (UINT64_C(1) << (element->bits-1))) fail_at(at, "range endpoint out of bounds");
        return (0-n) & (UINT64_MAX >> (64-element->bits));
    }
    if (!fits(n, element->bits-sign)) fail_at(at, "range endpoint out of bounds");
    return n;
}

static LLVMValueRef interval(Type *t) {
    Name at = token;
    if (!t->element || !t->element->bits) fail("expected parameterized interval type");
    uint64_t a = endpoint(t->element);
    struct Record *rule = NULL;
    if (!match_rule(t, at, &rule)) fail("unrecognized interval marker");
    uint64_t b = endpoint(t->element);
    return materialize(t, rule, at, a, b);
}
