/* Direct console calls format local names without allocating a temporary string. */
static Procedure *select_overload(Procedure *base, Type *type) {
    if (!base->raw || base->arity != 1) return base;
    for (int j = 0; j < nproc; j++) {
        Procedure *p = &procedures[j];
        if (p->overload && p->args[0] == type && !strcmp(p->id.text, base->id.text)) {
            p->used = true;
            if (!p->fn) declare_fn(p);
            return p;
        }
    }
    return base;
}

static void emit_part(Procedure *base, Value v) {
    Procedure *p = select_overload(base, v.type);
    if (!v.type->bits && p->args[0] != v.type) fail("missing print overload");
    LLVMValueRef arg = v.type->bits ? LLVMBuildZExtOrBitCast(builder, v.ir, p->args[0]->ir, "") : v.ir;
    LLVMBuildCall2(builder, LLVMGlobalGetValueType(p->fn), p->fn, &arg, 1, "");
}

static bool interpolate(Procedure *p) {
    if (!token.bytes || !p->raw || (strcmp(p->id.text,"println") && strcmp(p->id.text,"print")) ||
        strcmp(src.items[src.pos+1].text, ")")) return false;
    Name literal = token;
    unsigned start = 0;
    Procedure *out = find_proc((Name){.text="print"});
    Type *str = lookup_type((Name){.text="str"});
    if (!str || !str->layout || !str->layout->text || !out) return false;
    for (unsigned i = 0; i + 1 < literal.length; i++) {
        if (literal.bytes[i] != '@' || literal.bytes[i+1] != '{') continue;
        if (start < i) {
            Name chunk = literal;
            chunk.bytes += start;
            chunk.length = i - start;
            emit_part(out, (Value){str, text_constant(str, chunk)});
        }
        unsigned j = i + 2;
        while (j < literal.length && literal.bytes[j] != '}') j++;
        unsigned len = j - i - 2;
        if (j == literal.length || !len || len >= NAME) fail("invalid interpolation");
        Name id = {.row=literal.row, .col=literal.col+(int)i+1};
        memcpy(id.text, literal.bytes+i+2, len);
        for (unsigned k = 0; k < len; ++k)
            if (!isalnum((unsigned char)id.text[k]) && id.text[k] != '_')
                fail("interpolation expects a local name");
        Local *v = lookup(id);
        if (v->view) fail("cannot print a whole array");
        emit_part(out, (Value){v->type, LLVMBuildLoad2(builder, v->type->ir, v->addr, "")});
        i = j;
        start = j + 1;
    }
    if (!start) return false;
    literal.bytes += start;
    literal.length -= start;
    emit_part(p, (Value){str, text_constant(str, literal)});
    next();
    expect(")");
    return true;
}
