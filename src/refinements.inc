/* Pure, bounded predicates. Use exactly the same LLVM comparisons for
   literal folding, membership tests and runtime construction checks. */
enum { MAX_BOUNDS = 8 };
typedef struct {
    LLVMIntPredicate integer;
    LLVMRealPredicate real;
    LLVMValueRef limit;
    char symbol[3], text[3*NAME+4];
} Bound;
struct Refinement { int count; Bound bounds[MAX_BOUNDS]; };
static struct Refinement refinements[LIMIT];

static LLVMValueRef accepts(Type *type, LLVMValueRef value) {
    struct Refinement *r = type->refinement;
    LLVMValueRef result = LLVMConstInt(LLVMInt1TypeInContext(context),1,0);
    for (int i = 0; i < r->count; i++) {
        Bound *b = &r->bounds[i];
        LLVMValueRef valid = type->real_bits ?
            LLVMBuildFCmp(builder,b->real,value,b->limit,"within") :
            LLVMBuildICmp(builder,b->integer,value,b->limit,"within");
        result = LLVMBuildAnd(builder,result,valid,"accepted");
    }
    return result;
}

static void parse_bound(Bound *b, Type *base) {
    bool sign = base->origin->is_signed;
    if (take(">")) {
        bool eq = take("=");
        b->integer = sign ? (eq ? LLVMIntSGE : LLVMIntSGT) : (eq ? LLVMIntUGE : LLVMIntUGT);
        b->real = eq ? LLVMRealOGE : LLVMRealOGT;
        strcpy(b->symbol,eq ? ">=" : ">");
    } else if (take("<")) {
        bool eq = take("=");
        b->integer = sign ? (eq ? LLVMIntSLE : LLVMIntSLT) : (eq ? LLVMIntULE : LLVMIntULT);
        b->real = eq ? LLVMRealOLE : LLVMRealOLT;
        strcpy(b->symbol,eq ? "<=" : "<");
    } else {
        bool ne = take("!");
        if (!ne) expect("=");
        expect("=");
        b->integer = ne ? LLVMIntNE : LLVMIntEQ;
        b->real = ne ? LLVMRealUNE : LLVMRealOEQ;
        strcpy(b->symbol,ne ? "!=" : "==");
    }
    NumericConstant c = {0};
    if (base->real_bits) decimal_text(c.text);
    else {
        c.negative = take("-");
        c.integer = number();
        if (!constant_fits(&c,base->bits,sign)) fail("refinement bound out of range");
        snprintf(c.text,sizeof c.text,"%s%llu",c.negative ? "-" : "",(unsigned long long)c.integer);
    }
    strcpy(b->text,c.text);
    b->limit = constant_value(base,&c);
}

static void refinement_type(Name id) {
    Name variable = name();
    expect(":");
    Type *base = simple_type(qualified_name());
    if ((!base->bits && !base->real_bits) || base->refinement)
        fail_at(id,"refinement needs an unrestricted numeric base");
    if (ntypes == LIMIT || ndefs == LIMIT) fail("too many types");
    struct Refinement *r = &refinements[ntypes];
    expect("|");
    do {
        expect(variable.text);
        if (r->count == MAX_BOUNDS) fail("too many refinement bounds");
        parse_bound(&r->bounds[r->count++],base);
    } while (take("and"));
    expect("}");
    Type *t = &types[ntypes++];
    *t = *base;
    t->id = id;
    t->refinement = r;
    t->origin = &defs[ndefs++];
    *t->origin = *base->origin;
    t->origin->id = id;
    t->origin->parent = base;
    t->origin->bits = base->bits ? base->bits : base->real_bits;
    t->origin->algebra = false;
    t->origin->count = 0;
    for (int i = 0; i < base->origin->count; i++) {
        NumericConstant *c = &base->origin->constants[i];
        LLVMValueRef valid = accepts(t,constant_value(t,c));
        if (LLVMIsAConstantInt(valid) && LLVMConstIntGetZExtValue(valid))
            t->origin->constants[t->origin->count++] = *c;
        else if (!strcmp(c->id.text,"DEFAULT")) t->default_ir = NULL;
    }
}
