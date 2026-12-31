/* A bounded arena shared by the axiom checker and the optimizer. Each node
   has an exact sparse polynomial as its equivalence-class key. The 8 bytes
   of powers hold exponents, so we bound total degree before adding them. */
enum { ALG_VARS=8, ALG_TERMS=64, ALG_NODES=256, ALG_DEGREE=32, ALG_RULES=128,
       ALG_PATTERN=64, ALG_VAR=OPS, ALG_CONST };
typedef struct { uint64_t powers, coefficient; } Monomial;
typedef struct { Monomial term[ALG_TERMS]; unsigned size, degree; } Polynomial;
typedef struct { int op, left, right; uint64_t value; } AlgebraNode;
typedef struct {
    AlgebraNode nodes[ALG_NODES];
    Polynomial keys[ALG_NODES];
    int group[ALG_NODES], best[ALG_NODES], cost[ALG_NODES], used;
    uint64_t mask;
} Arena;
static Arena arena;

static void reset_arena(unsigned bits) {
    arena.used = 0;
    arena.mask = bits && bits < 64 ? (UINT64_C(1) << bits) - 1 : UINT64_MAX;
}

static bool accumulate(Polynomial *p, uint64_t powers, uint64_t coefficient) {
    coefficient &= arena.mask;
    if (!coefficient) return true;
    unsigned i = 0;
    while (i < p->size && p->term[i].powers < powers) i++;
    if (i < p->size && p->term[i].powers == powers) {
        p->term[i].coefficient = (p->term[i].coefficient + coefficient) & arena.mask;
        if (!p->term[i].coefficient) {
            --p->size;
            memmove(&p->term[i], &p->term[i+1], (p->size-i)*sizeof(Monomial));
        }
    } else {
        if (p->size == ALG_TERMS) return false;
        memmove(&p->term[i+1], &p->term[i], (p->size-i)*sizeof(Monomial));
        p->term[i] = (Monomial){powers, coefficient};
        p->size++;
    }
    return true;
}

static bool combine_polynomials(Polynomial *p, int op, const Polynomial *a, const Polynomial *b) {
    if (op == TIMES) {
        p->degree = a->degree + b->degree;
        if (p->degree > ALG_DEGREE) return false;
        for (unsigned i = 0; i < a->size; i++)
            for (unsigned j = 0; j < b->size; j++)
                if (!accumulate(p, a->term[i].powers + b->term[j].powers,
                                a->term[i].coefficient * b->term[j].coefficient)) return false;
    } else {
        *p = *a;
        if (b->degree > p->degree) p->degree = b->degree;
        for (unsigned j = 0; j < b->size; j++) {
            uint64_t c = b->term[j].coefficient;
            if (!accumulate(p, b->term[j].powers, op == MINUS ? 0-c : c)) return false;
        }
    }
    return true;
}

static bool same_poly(const Polynomial *p, const Polynomial *q) {
    return p->size == q->size && !memcmp(p->term, q->term, p->size*sizeof(Monomial));
}

/* Index zero means the search budget was exhausted. A cheaper representative
   is retained for each class. Identical children share one evaluation. */
static int algebra_node(int op, int left, int right, uint64_t value) {
    if (op <= TIMES && (!left || !right)) return 0;
    if (op == ALG_CONST) value &= arena.mask;
    for (int i = 1; i <= arena.used; i++) {
        AlgebraNode n = arena.nodes[i];
        if (n.op == op && n.left == left && n.right == right && n.value == value) return i;
    }
    int id = arena.used + 1;
    if (id >= ALG_NODES) return 0;
    Polynomial *p = &arena.keys[id];
    p->size = p->degree = 0;
    if (op == ALG_VAR) {
        p->degree = 1;
        accumulate(p, UINT64_C(1) << (8*value), 1);
    } else if (op == ALG_CONST) accumulate(p, 0, value);
    else if (!combine_polynomials(p,op,&arena.keys[left],&arena.keys[right])) return 0;
    arena.nodes[id] = (AlgebraNode){op,left,right,value};
    int price = op <= TIMES ? 1 + arena.cost[left] + (left == right ? 0 : arena.cost[right]) : 0;
    arena.cost[id] = price > ALG_NODES ? ALG_NODES : price;
    int group = id;
    for (int i = 1; i < id; i++)
        if (same_poly(p,&arena.keys[i])) { group = arena.group[i]; break; }
    arena.used = id;
    arena.group[id] = group;
    if (group == id || price < arena.cost[arena.best[group]]) arena.best[group] = id;
    return id;
}

typedef struct {
    AlgebraNode nodes[ALG_PATTERN];
    int left, right, row;
    const char *file;
    char expression[192];
    Definition *definition;
} Law;
static Law laws[ALG_RULES];
static int law_count;
static Name law_vars[ALG_VARS];
static unsigned law_arity;

static int law_expression(int prec, int depth_in_law) {
    if (depth_in_law > 48) fail("axiom nesting limit");
    int left = 0;
    if (take("(")) {
        left = law_expression(0,depth_in_law+1);
        expect(")");
    } else if (isdigit((unsigned char)token.text[0])) {
        left = algebra_node(ALG_CONST,0,0,number());
    } else {
        Name id = name();
        for (unsigned i = 0; i < law_arity; i++)
            if (!strcmp(id.text,law_vars[i].text)) left = algebra_node(ALG_VAR,0,0,i);
        if (!left) fail_at(id,"unbound axiom variable");
    }
    for (;;) {
        int op = symbol();
        int priority = op == TIMES ? 2 : 1;
        if (op < 0 || priority < prec) return left;
        if (op > TIMES) fail("axioms only support +, - and *");
        next();
        int right = law_expression(priority+1,depth_in_law+1);
        left = algebra_node(op,left,right,0);
        if (!left) fail("axiom polynomial exceeds verification budget");
    }
}

static void parse_axioms(Definition *d) {
    expect("(");
    law_arity = 0;
    do {
        if (law_arity == ALG_VARS) fail("too many axiom parameters");
        Name id = name();
        for (unsigned i = 0; i < law_arity; i++)
            if (!strcmp(id.text,law_vars[i].text)) fail_at(id,"duplicate axiom parameter");
        law_vars[law_arity++] = id;
        expect(":"); expect("self");
    } while (take(","));
    expect(")"); expect("{");
    if (is("}")) fail("empty axiom block");
    while (!take("}")) {
        if (law_count == ALG_RULES) fail("too many axioms");
        Name at = token;
        /* For a width parameter, congruence modulo 2^64 implies congruence
           modulo 2^N for every supported N. Never evaluate arbitrary code. */
        reset_arena(d->bits);
        int a = law_expression(0,0);
        expect("="); expect("=");
        int b = law_expression(0,0);
        if (!a || !b || arena.used >= ALG_PATTERN) fail_at(at,"axiom exceeds pattern limit");
        if (arena.group[a] != arena.group[b]) fail_at(at,"false axiom: polynomial coefficients differ");
        Law *law = &laws[law_count++];
        law->definition = d;
        law->file = path;
        const char *line = src.text;
        for (int i = 1; i < at.row && line; i++) {
            line = strchr(line, '\n');
            if (line) line++;
        }
        if (line) {
            line += at.col - 1;
            size_t len = strcspn(line, "\r\n}#");
            if (len >= sizeof law->expression) len = sizeof law->expression - 1;
            memcpy(law->expression, line, len);
            law->expression[len] = 0;
        }
        law->left = a; law->right = b; law->row = at.row;
        memcpy(law->nodes, arena.nodes, (arena.used+1)*sizeof(AlgebraNode));
        d->algebra = true;
    }
}
