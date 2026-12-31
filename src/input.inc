/* input() is contextual: one checked read per scalar leaf of the target tuple. */
static LLVMValueRef read_target(Type *t, Procedure *scanner) {
    if (t->tuple) {
        LLVMValueRef out = LLVMGetUndef(t->ir);
        for (unsigned i = 0; i < t->tuple->count; i++) {
            LLVMValueRef part = read_target(t->tuple->items[i], scanner);
            out = LLVMBuildInsertValue(builder, out, part, i, "input");
        }
        return out;
    }
    if (t->refinement || !t->bits || !t->origin || (strcmp(t->origin->id.text,"unsigned") &&
        !t->origin->is_signed)) fail("input requires integer targets");
    bool sign = t->origin->is_signed;
    uint64_t max = sign ? (UINT64_C(1) << (t->bits - 1)) - 1 : UINT64_MAX >> (64 - t->bits);
    LLVMValueRef limits[] = {size_value(max), size_value(sign ? max + 1 : 0)};
    LLVMValueRef n = LLVMBuildCall2(builder, LLVMGlobalGetValueType(scanner->fn),
                                     scanner->fn, limits, 2, "number");
    return LLVMBuildTruncOrBitCast(builder, n, t->ir, "");
}

static Value input_value(Type *expected, Name input) {
    if (!expected) fail("input needs a target type");
    Procedure *print = find_proc((Name){.text="print",.unit=input.unit});
    Procedure *read = find_proc((Name){.text="read_decimal",.unit=input.unit});
    if (!print || !print->raw || !read || !read->raw || !read->param.text[0]) fail("input needs import console as * or a console alias");
    expect("(");
    if (!is(")")) {
        Value prompt = expression(lookup_type((Name){.text="str",.unit=print->id.unit}), 0);
        emit_part(print, prompt);
    }
    expect(")");
    Procedure *scanner = instantiate(read, print->args[0]);
    return (Value){expected, read_target(expected, scanner)};
}
