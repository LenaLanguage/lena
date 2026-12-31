/* Sum identities are independent of spelling, grouping and variant order.
   The canonical layout is shared even for aliases declared in other modules. */
enum { VARIANTS = 16 };
struct Sum {
    Type type;
    Definition origin;
    int count;
    Type *items[VARIANTS];
};
static struct Sum sums[LIMIT];
static int nsums;
static Type nil_type;
static Definition nil_origin;

static void init_nil(void) {
    strcpy(nil_type.id.text,"nil");
    nil_type.origin = &nil_origin;
    nil_type.ir = LLVMInt8TypeInContext(context);
    nil_type.default_ir = LLVMConstNull(nil_type.ir);
}

static bool same_value_type(Type *a, Type *b) {
    return a == b || (a->origin && a->origin == b->origin &&
        a->bits == b->bits && a->real_bits == b->real_bits);
}

static int variant_index(Type *t, Type *member) {
    if (!t->sum) return -1;
    for (int i = 0; i < t->sum->count; i++)
        if (same_value_type(t->sum->items[i],member)) return i;
    return -1;
}

static Type *join_types(Type *a, Type *b) {
    if (same_value_type(a,b)) return a;
    Type *items[VARIANTS], *parts[] = {a,b};
    int n = 0;
    for (int k = 0; k < 2; k++) {
        struct Sum *s = parts[k]->sum;
        for (int j = 0; j < (s ? s->count : 1); j++) {
            Type *t = s ? s->items[j] : parts[k];
            int i = 0;
            while (i < n && !same_value_type(items[i],t)) i++;
            if (i < n) continue;
            if (n == VARIANTS) fail("too many union variants");
            items[n++] = t;
        }
    }
    for (int i = 0; i < nsums; i++) {
        struct Sum *s = &sums[i];
        if (s->count != n) continue;
        int j = 0;
        while (j < n && variant_index(&s->type,items[j]) >= 0) j++;
        if (j == n) return &s->type;
    }
    if (nsums == LIMIT) fail("too many union types");
    struct Sum *s = &sums[nsums++];
    Type *t = &s->type;
    t->sum = s;
    t->origin = &s->origin;
    s->count = n;
    LLVMTypeRef layout[VARIANTS+1] = {LLVMInt8TypeInContext(context)};
    for (int i = 0; i < n; i++) {
        s->items[i] = items[i];
        layout[i+1] = items[i]->ir;
        size_t used = strlen(t->id.text);
        snprintf(t->id.text+used,NAME-used,"%s%s",i ? "|" : "",items[i]->id.text);
    }
    t->ir = LLVMStructTypeInContext(context,layout,n+1,0);
    int empty = variant_index(t,&nil_type);
    if (empty >= 0) {
        LLVMValueRef fields[VARIANTS+1] = {LLVMConstInt(layout[0],empty,0)};
        for (int i = 1; i <= n; i++) fields[i] = LLVMConstNull(layout[i]);
        t->default_ir = LLVMConstNamedStruct(t->ir,fields,n+1);
    }
    return t;
}

static Type *simple_type(Name id) {
    if (!id.unit && !strcmp(id.text,"nil")) return &nil_type;
    Type *t = lookup_type(id);
    if (!t) fail_at(id,"unknown type");
    return t;
}

static Type *sum_tail(Type *t) {
    while (is("?") || is("|")) {
        if (take("?")) t = join_types(t,&nil_type);
        else {
            expect("|");
            t = join_types(t,simple_type(qualified_name()));
        }
    }
    return t;
}

static void sum_alias(Name id, Type *first) {
    Type *t = sum_tail(first);
    if (ntypes == LIMIT) fail("too many types");
    types[ntypes] = *t;
    types[ntypes++].id = id;
}

/* A single type parameter joined with a fixed set of alternatives. */
typedef struct { Name id; Type *alternatives; } SumFamily;
static SumFamily sum_families[LIMIT];
static int nsum_families;

static SumFamily *sum_family(Name id) {
    for (int i = 0; i < nsum_families; i++)
        if (visible(sum_families[i].id,id)) return &sum_families[i];
    return NULL;
}

static void declare_sum_family(Name id, Name parameter) {
    if (nsum_families == LIMIT) fail("too many union families");
    expect(parameter.text);
    Type *other;
    if (take("?")) other = &nil_type;
    else {
        expect("|");
        other = simple_type(qualified_name());
    }
    sum_families[nsum_families++] = (SumFamily){id,sum_tail(other)};
}
