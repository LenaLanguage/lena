/* Recognize decimals only at operand positions, preserving tuple indices and ranges. */
static bool real_ahead(Type *expected) {
    size_t i = src.pos + is("-");
    if (i >= src.size) return false;
    const char *s = src.items[i].text;
    if (!isdigit((unsigned char)*s)) return false;
    return (expected && expected->real_bits) || strpbrk(s, "eE") ||
        (i+2 < src.size && !strcmp(src.items[i+1].text, ".") &&
         isdigit((unsigned char)src.items[i+2].text[0]));
}

static Value real_literal(Type *t) {
    if (!t) t = builtin("f64");
    if (!t->real_bits) fail("real literal requires a floating type");
    char s[3*NAME+4] = "";
    decimal_text(s);
    return (Value){t,LLVMConstRealOfStringAndSize(t->ir,s,(unsigned)strlen(s))};
}

static LLVMValueRef numeric_member(Type *t) {
    expect(":"); expect(":");
    Name id = name();
    Definition *d = t->origin;
    int i = constant_index(d,id);
    if (i < 0) fail_at(id,t->real_bits ? "unknown real constant" : "unknown integer constant");
    return constant_value(t,&d->constants[i]);
}

static LLVMValueRef numeric_cast(Name id, Type *to, Value from) {
    Type *src_type = from.type;
    Type *parent = src_type->origin ? src_type->origin->parent : NULL;
    Type *target_parent = to->origin ? to->origin->parent : NULL;
    if (parent || target_parent) {
        if (src_type == to || parent == to || target_parent == src_type) return from.ir;
        Procedure *chosen = NULL;
        for (int i = 0; i < nproc; i++) {
            Procedure *p = &procedures[i];
            if (!p->conversion || p->args[0] != src_type || p->result != to ||
                (p->id.unit != src.unit && !(opened[src.unit] & (1u << p->id.unit)))) continue;
            if (chosen) fail_at(id,"ambiguous morphism");
            chosen = p;
        }
        if (!chosen) fail_at(id,"no direct morphism between these types");
        if (chosen == active) fail_at(id,"recursive morphism: convert through the parent explicitly");
        return LLVMBuildCall2(builder,LLVMGlobalGetValueType(chosen->fn),chosen->fn,&from.ir,1,"converted");
    }
    if (src_type->enumeration && to == src_type->enumeration->base) return from.ir;
    if (to->real_bits) {
        if (src_type->real_bits) return LLVMBuildFPCast(builder,from.ir,to->ir,"real");
        if (src_type->bits) return src_type->origin && src_type->origin->is_signed ?
            LLVMBuildSIToFP(builder,from.ir,to->ir,"real") :
            LLVMBuildUIToFP(builder,from.ir,to->ir,"real");
    } else if (to->bits) {
        if (src_type->bits) return LLVMBuildIntCast2(builder,from.ir,to->ir,0,"cast");
        if (src_type->real_bits) {
            bool sign = to->origin && to->origin->is_signed;
            double limit = 1.0;
            for (unsigned i = sign; i < to->bits; i++) limit *= 2;
            /* Truncation toward zero also admits (MIN-1, MIN). If MIN-1
               rounds to MIN in the source precision, compare against MIN. */
            unsigned precision = src_type->real_bits == 32 ? 24 : 53;
            bool open_lower = sign && to->bits <= precision;
            LLVMValueRef low = LLVMConstReal(src_type->ir,sign ? -limit - open_lower : 0);
            LLVMValueRef high = LLVMConstReal(src_type->ir,limit);
            LLVMValueRef ge = LLVMBuildFCmp(builder,open_lower ? LLVMRealOGT : LLVMRealOGE,from.ir,low,"lower");
            LLVMValueRef lt = LLVMBuildFCmp(builder,LLVMRealOLT,from.ir,high,"upper");
            guard(LLVMBuildAnd(builder,ge,lt,"representable"));
            return sign ? LLVMBuildFPToSI(builder,from.ir,to->ir,"int") :
                          LLVMBuildFPToUI(builder,from.ir,to->ir,"uint");
        }
    }
    fail_at(id,"cannot cast struct or nonnumeric type");
}
