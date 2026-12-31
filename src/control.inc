/* Predicates produce i1. The library supplies membership operators. */
static LLVMValueRef comparison(void) {
    Type *hint = NULL;
    if (isdigit((unsigned char)token.text[0]))
        hint = (ahead(1,")") || ahead(1,"}") || ahead(1,",") || ahead(1,"let")) ?
               lookup_type((Name){.text="bool"}) : lookup_type((Name){.text="i32"});
    Value a = parse_expression(NULL, 0, hint);
    if (!a.type->bits) fail("comparison needs a scalar");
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
    Value b = parse_expression(a.type, 0, NULL);
    return LLVMBuildICmp(builder, test, a.ir, b.ir, "condition");
}

static LLVMValueRef predicate(void) {
    LLVMValueRef result = comparison();
    while (take("and")) {
        LLVMValueRef rhs = comparison();
        result = LLVMBuildAnd(builder, result, rhs, "both");
    }
    return result;
}

static LLVMValueRef condition(void) {
    expect("(");
    LLVMValueRef result = predicate();
    expect(")");
    return result;
}

static void conditional(void) {
    LLVMBasicBlockRef end = block("end");
    depth++;
    for (;;) {
        LLVMValueRef test = condition();
        LLVMBasicBlockRef yes = block("then"), no = block("else");
        LLVMBuildCondBr(builder, test, yes, no);
        LLVMPositionBuilderAtEnd(builder, yes);
        statements();
        LLVMBuildBr(builder, end);
        LLVMPositionBuilderAtEnd(builder, no);
        if (!take("else")) break;
        if (!take("if")) {
            statements();
            break;
        }
    }
    depth--;
    LLVMBuildBr(builder, end);
    LLVMPositionBuilderAtEnd(builder, end);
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
