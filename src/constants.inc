/* Each numeric definition owns its constants. Inheritance copies the table
   so overrides never modify the parent or other specializations. */
static bool constant_fits(const NumericConstant *c, unsigned bits, bool sign) {
    if (c->negative) return sign && c->integer <= (UINT64_C(1) << (bits-1));
    return fits(c->integer, bits-sign);
}

static LLVMValueRef constant_value(Type *t, const NumericConstant *c) {
    if (!t->real_bits)
        return LLVMConstInt(t->ir,c->negative ? 0-c->integer : c->integer,0);
    if (c->kind == SPECIAL_INF) return LLVMConstReal(t->ir,INFINITY);
    if (c->kind == SPECIAL_NAN) return LLVMConstReal(t->ir,NAN);
    return LLVMConstRealOfStringAndSize(t->ir,c->text,(unsigned)strlen(c->text));
}

static int constant_index(Definition *d, Name id) {
    for (int i = 0; i < d->count; i++)
        if (!strcmp(id.text,d->constants[i].id.text)) return i;
    return -1;
}

static void parse_constant(Definition *d, bool *written) {
    Name id = name();
    expect(":"); expect("self"); expect("=");
    int i = constant_index(d,id);
    if (i < 0) {
        if (d->count == MAX_CONSTANTS) fail_at(id,"too many constants");
        i = d->count++;
    }
    bool initial = !strcmp(id.text,"DEFAULT");
    if (written[i]) fail_at(id,initial ? "duplicate DEFAULT" :
        d->floating ? "duplicate real constant" : "duplicate integer constant");
    written[i] = true;
    NumericConstant *c = &d->constants[i];
    *c = (NumericConstant){.id=id};
    if (d->floating && is("@")) {
        provider();
        if (take("infinity")) c->kind = SPECIAL_INF;
        else if (take("nan")) c->kind = SPECIAL_NAN;
        else fail("expected infinity or nan");
        expect("("); expect(")");
        strcpy(c->text,c->kind == SPECIAL_INF ? "@LLVM::infinity()" : "@LLVM::nan()");
    } else if (d->floating) decimal_text(c->text);
    else {
        c->negative = take("-");
        c->integer = number();
        if (d->bits && !constant_fits(c,d->bits,d->is_signed))
            fail_at(id,initial ? "DEFAULT out of range" : "constant out of range");
        snprintf(c->text,sizeof c->text,"%s%llu",c->negative ? "-" : "",(unsigned long long)c->integer);
    }
}
