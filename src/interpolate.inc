/* Direct console calls format expressions without allocating a temporary string. */
static Procedure *select_overload(Procedure *base, Type *type) {
    if (!base->raw || base->arity != 1) return base;
    for (int j = 0; j < nproc; j++) {
        Procedure *p = &procedures[j];
        if (p->overload && p->args[0] == type && p->target == base) {
            p->used = true;
            if (!p->fn) declare_fn(p);
            return p;
        }
    }
    /* Reuse only the built-in numeric formatter, never a user overload. */
    Type *root = type;
    while (root->origin && root->origin->parent) root = root->origin->parent;
    if (root != type && (!strcmp(base->id.text,"print") || !strcmp(base->id.text,"println"))) {
        for (int j = 0; j < nproc; j++) {
            Procedure *p = &procedures[j];
            if (p->overload && p->id.unit == prelude_unit && p->args[0] == root && p->target == base) {
                p->used = true;
                if (!p->fn) declare_fn(p);
                return p;
            }
        }
    }
    return base;
}

static void emit_part(Procedure *base, Value v) {
    Procedure *p = select_overload(base, v.type);
    if (!v.type->bits && p->args[0]->ir != v.type->ir) fail("missing print overload");
    LLVMValueRef arg = v.type->bits ? LLVMBuildZExtOrBitCast(builder, v.ir, p->args[0]->ir, "") : v.ir;
    LLVMBuildCall2(builder, LLVMGlobalGetValueType(p->fn), p->fn, &arg, 1, "");
}

static Value embedded_expression(Name literal, unsigned begin, unsigned end) {
    Source outer = src;
    unsigned char *data = (unsigned char *)literal.bytes;
    Reader r = {data + begin, data + end};
    Source part = {.file=path, .text=src.text, .unit=src.unit};
    part = lex(part, &r, literal.row, literal.col + 1 + (int)begin);
    resume(part);
    Value value = expression(NULL, 0);
    if (!is("")) fail("unexpected token in interpolation");
    resume(outer);
    release_tokens(part);
    return value;
}

static bool interpolate(Procedure *p) {
    if (!token.bytes || !p->raw || (strcmp(p->id.text,"println") && strcmp(p->id.text,"print")) ||
        strcmp(src.items[src.pos+1].text, ")")) return false;
    Name literal = token;
    unsigned start = 0;
    Procedure *out = find_proc((Name){.text="print",.unit=p->id.unit});
    Type *str = lookup_type((Name){.text="str",.unit=p->id.unit});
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
        char quote = 0;
        unsigned level = 1;
        for (; j < literal.length; j++) {
            char c = literal.bytes[j];
            if (quote) {
                if (c == '\\' && j+1 < literal.length) j++;
                else if (c == quote) quote = 0;
            } else if (c == 39 || c == '"') quote = c;
            else if (c == '{') level++;
            else if (c == '}' && !--level) break;
        }
        if (j == literal.length || j == i+2) fail("invalid interpolation");
        emit_part(out, embedded_expression(literal, i+2, j));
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
