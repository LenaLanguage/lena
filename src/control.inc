/* Predicates produce i1. The library supplies membership operators. */
static LLVMValueRef comparison(void) {
    if (take("not")) return LLVMBuildNot(builder, comparison(), "not");
    Type *hint = NULL;
    if (isdigit((unsigned char)token.text[0]))
        hint = (ahead(1,")") || ahead(1,"}") || ahead(1,",") || ahead(1,"let")) ?
               lookup_type((Name){.text="bool"}) : lookup_type((Name){.text="i32"});
    Value a = parse_expression(NULL, 0, hint);
    if (a.type->sum && (is("=") || is("!"))) {
        bool invert = is("!");
        next(); expect("="); expect("nil");
        LLVMValueRef test = variant_test(a,&nil_type,token).ir;
        return invert ? LLVMBuildNot(builder,test,"present") : test;
    }
    if (!a.type->bits && !a.type->real_bits && !a.type->enumeration) fail("comparison needs a scalar");
    bool sign = a.type->origin && a.type->origin->is_signed;
    LLVMIntPredicate test;
    if (take("=")) { expect("="); test = LLVMIntEQ; }
    else if (take("!")) { expect("="); test = LLVMIntNE; }
    else if (take(">")) {
        if (take("=")) test = sign ? LLVMIntSGE : LLVMIntUGE;
        else test = sign ? LLVMIntSGT : LLVMIntUGT;
    } else if (take("<")) {
        if (take("=")) test = sign ? LLVMIntSLE : LLVMIntULE;
        else test = sign ? LLVMIntSLT : LLVMIntULT;
    } else {
        if (a.type->bits != 1) fail("expected comparison in condition");
        return a.ir;
    }
    if (a.type->enumeration && test != LLVMIntEQ && test != LLVMIntNE)
        fail("enum supports only equality and inequality");
    Type *rhs_type = a.type;
    if (a.type->refinement && (isdigit((unsigned char)token.text[0]) || is("-")))
        rhs_type = a.type->origin->parent;
    Value b = parse_expression(rhs_type, 0, NULL);
    if (a.type->real_bits) {
        LLVMRealPredicate fp = test == LLVMIntEQ ? LLVMRealOEQ : test == LLVMIntNE ? LLVMRealUNE :
            test == LLVMIntUGT ? LLVMRealOGT : test == LLVMIntUGE ? LLVMRealOGE :
            test == LLVMIntULT ? LLVMRealOLT : LLVMRealOLE;
        return LLVMBuildFCmp(builder, fp, a.ir, b.ir, "condition");
    }
    return LLVMBuildICmp(builder, test, a.ir, b.ir, "condition");
}

/* A short-circuited operand cannot move an owner out of the current scope. */
static LLVMValueRef logical_level(bool disjunction) {
    LLVMValueRef result = disjunction ? logical_level(false) : comparison();
    while (take(disjunction ? "or" : "and")) {
        LLVMBasicBlockRef lhs = LLVMGetInsertBlock(builder);
        LLVMBasicBlockRef eval = block("rhs"), end = block("logical");
        LLVMBuildCondBr(builder, result, disjunction ? end : eval, disjunction ? eval : end);
        LLVMPositionBuilderAtEnd(builder, eval);
        depth++;
        LLVMValueRef rhs = disjunction ? logical_level(false) : comparison();
        depth--;
        LLVMBasicBlockRef last = LLVMGetInsertBlock(builder);
        LLVMBuildBr(builder, end);
        LLVMPositionBuilderAtEnd(builder, end);
        LLVMValueRef phi = LLVMBuildPhi(builder, LLVMTypeOf(result), "logic");
        LLVMAddIncoming(phi, &result, &lhs, 1);
        LLVMAddIncoming(phi, &rhs, &last, 1);
        result = phi;
    }
    return result;
}

static LLVMValueRef predicate(void) { return logical_level(true); }

static LLVMValueRef condition(void) {
    expect("(");
    LLVMValueRef result = predicate();
    expect(")");
    return result;
}

/* A simple discriminator test proves which field can be addressed inside
   that branch. No proof is carried past the branch or through and/or. */
typedef struct { Local *local; int yes, no; } Narrowing;

static Narrowing narrowing(void) {
    Narrowing r = {NULL,-1,-1};
    bool member = ahead(2,"in") && ahead(4,")");
    bool empty = (ahead(2,"!") || ahead(2,"=")) && ahead(3,"=") && ahead(4,"nil") && ahead(5,")");
    if (!member && !empty) return r;
    for (int i = 0; i < count; i++) {
        Local *v = &locals[i];
        if (v->view || !v->type->sum || strcmp(v->id.text,src.items[src.pos+1].text)) continue;
        Type *t = member ? simple_type(src.items[src.pos+3]) : &nil_type;
        int n = variant_index(v->type,t);
        if (n < 0) {
            if (!t->sum) return r;
            int other = -1;
            for (int j = 0; j < v->type->sum->count; j++) {
                if (variant_index(t,v->type->sum->items[j]) >= 0) continue;
                if (other >= 0) return r;
                other = j;
            }
            return (Narrowing){v,-1,other};
        }
        int other = v->type->sum->count == 2 ? 1-n : -1;
        bool invert = empty && ahead(2,"!");
        return (Narrowing){v,invert ? other : n,invert ? n : other};
    }
    return r;
}

static bool narrowed_body(Local *v, int index) {
    if (!v || index < 0) return statements();
    Local original = *v;
    v->addr = LLVMBuildStructGEP2(builder,v->type->ir,v->addr,index+1,"active_field");
    v->type = v->type->sum->items[index];
    bool returned = statements();
    *v = original;
    return returned;
}

static bool match_statement(void) {
    bool complete = true;
    expect("(");
    Value value = expression(NULL,0);
    expect(")"); expect("{");
    struct Sum *s = value.type->sum;
    if (!s) fail("match needs a union");
    bool seen[VARIANTS] = {0};
    LLVMBasicBlockRef end = block("match.end"), invalid = block("match.invalid");
    LLVMValueRef tag = variant_tag(value);
    LLVMValueRef dispatch = LLVMBuildSwitch(builder,tag,invalid,s->count);
    LLVMPositionBuilderAtEnd(builder,invalid);
    LLVMBuildUnreachable(builder);
    depth++;
    while (!take("}")) {
        Name id = qualified_name();
        Type *member = simple_type(id);
        int i = variant_index(value.type,member);
        if (i < 0) fail_at(id,"not a variant of this union");
        if (seen[i]) fail_at(id,"duplicate match arm");
        seen[i] = true;
        LLVMBasicBlockRef arm = block("match.arm");
        LLVMAddCase(dispatch,LLVMConstInt(LLVMTypeOf(tag),i,0),arm);
        LLVMPositionBuilderAtEnd(builder,arm);
        int saved = count;
        if (take("(")) {
            Name binding = name();
            expect(")");
            Local *v = local(binding,member,0);
            LLVMBuildStore(builder,payload(value,i).ir,v->addr);
        }
        expect("="); expect(">");
        if (is("{")) complete &= statements();
        else if (take("return")) {
            if (!active || !active->result) fail("expected return in value function");
            Value result = assignment_value(active->result);
            cleanup_arrays();
            LLVMBuildRet(builder,result.ir);
        } else {
            call(qualified_name());
            complete = false;
        }
        if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(builder))) LLVMBuildBr(builder,end);
        count = saved;
        take(",");
    }
    depth--;
    for (int i = 0; i < s->count; i++)
        if (!seen[i]) fail("non-exhaustive match: missing variant");
    LLVMPositionBuilderAtEnd(builder,end);
    return complete;
}

static bool conditional(void) {
    bool complete = true;
    LLVMBasicBlockRef end = block("end");
    depth++;
    for (;;) {
        Narrowing narrow = narrowing();
        LLVMValueRef test = condition();
        LLVMBasicBlockRef yes = block("then"), no = block("else");
        LLVMBuildCondBr(builder, test, yes, no);
        LLVMPositionBuilderAtEnd(builder, yes);
        complete &= narrowed_body(narrow.local,narrow.yes);
        LLVMBuildBr(builder, end);
        LLVMPositionBuilderAtEnd(builder, no);
        if (!take("else")) { complete = false; break; }
        if (!take("if")) {
            complete &= narrowed_body(narrow.local,narrow.no);
            break;
        }
    }
    depth--;
    LLVMBuildBr(builder, end);
    LLVMPositionBuilderAtEnd(builder, end);
    return complete;
}

static void loop(bool post_test) {
    LLVMBasicBlockRef check = block("check"), body = block("loop"), done = block("done");
    LLVMBuildBr(builder, post_test ? body : check);
    depth++;
    if (!post_test) {
        LLVMPositionBuilderAtEnd(builder, check);
        LLVMValueRef test = condition();
        LLVMBuildCondBr(builder, test, body, done);
    }
    LLVMPositionBuilderAtEnd(builder, body);
    statements();
    LLVMBuildBr(builder, check);
    if (post_test) {
        expect("while");
        LLVMPositionBuilderAtEnd(builder, check);
        LLVMValueRef test = condition();
        LLVMBuildCondBr(builder, test, body, done);
    }
    depth--;
    LLVMPositionBuilderAtEnd(builder, done);
}

/* for (item = array by step) visits a copy of each selected element.
   The source stays read-borrowed until the body ends. */
static void for_array(void) {
    expect("(");
    Name item = name();
    expect("=");
    Name id = name();
    Local *array = lookup(id);
    readable(array, id);
    if (!array->view || array->columns || array->ragged)
        fail_at(id, "for requires a one-dimensional array");
    array->readers++;
    depth++;
    LLVMValueRef step = take("by") ? size_expr() : size_value(1);
    expect(")");
    if (LLVMIsNull(step)) fail_at(id, "for step must be positive");
    guard(LLVMBuildIsNotNull(builder, step, "positive_step"));
    Local *value = local(item, array->type, 0);
    LLVMValueRef view = load_view(array->view);
    LLVMValueRef length = length_of(view), data = data_of(view);
    LLVMBasicBlockRef entry = LLVMGetInsertBlock(builder);
    LLVMBasicBlockRef body = block("for.body"), done = block("for.done");
    LLVMBuildCondBr(builder, LLVMBuildIsNull(builder, length, ""), done, body);
    LLVMPositionBuilderAtEnd(builder, body);
    LLVMValueRef i = LLVMBuildPhi(builder, index_type.ir, "index");
    LLVMValueRef addr = element_at(array->type->ir, data, i);
    LLVMBuildStore(builder, LLVMBuildLoad2(builder, array->type->ir, addr, ""), value->addr);
    statements();
    count--;
    depth--;
    array->readers--;
    // Compare before adding so a large step cannot wrap into the array.
    LLVMValueRef remaining = LLVMBuildSub(builder, length, i, "");
    LLVMValueRef more = LLVMBuildICmp(builder, LLVMIntULT, step, remaining, "");
    LLVMValueRef inc = LLVMBuildAdd(builder, i, step, "");
    LLVMValueRef indices[] = {size_value(0), inc};
    LLVMBasicBlockRef incoming[] = {entry, LLVMGetInsertBlock(builder)};
    LLVMAddIncoming(i, indices, incoming, 2);
    LLVMBuildCondBr(builder, more, body, done);
    LLVMPositionBuilderAtEnd(builder, done);
}
