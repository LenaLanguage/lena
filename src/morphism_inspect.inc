/* Properties refer to the successful domain of a cast. Treat all NaNs as
   one class and keep the two zeros distinct. Never execute user code here. */
static void properties(const char *total, const char *inj, const char *sur,
                       const char *hom, const char *reason) {
    const char *bij = !strcmp(total,"no") || !strcmp(inj,"no") || !strcmp(sur,"no") ? "no" :
        !strcmp(total,"yes") && !strcmp(inj,"yes") && !strcmp(sur,"yes") ? "yes" : "unknown";
    const char *iso = !strcmp(bij,"no") || !strcmp(hom,"no") ? "no" :
        !strcmp(bij,"yes") && !strcmp(hom,"yes") ? "yes" : "unknown";
    printf("  total: %s, injective: %s, surjective: %s, bijective: %s\n",total,inj,sur,bij);
    printf("  homomorphism (+,*): %s, isomorphism (+,*): %s\n  %s\n",hom,iso,reason);
}

static bool ordinary_ops(Type *t) {
    return t->origin->ops[PLUS] == (t->bits ? LLVMBuildAdd : LLVMBuildFAdd) &&
           t->origin->ops[TIMES] == (t->bits ? LLVMBuildMul : LLVMBuildFMul);
}

static void cast_properties(Type *a, Type *b) {
    unsigned x = a->bits, y = b->bits;
    bool ordinary = ordinary_ops(a) && ordinary_ops(b);
    if (x && y) {
        bool same_ops = a->origin->ops[PLUS] && a->origin->ops[TIMES] &&
            a->origin->ops[PLUS] == b->origin->ops[PLUS] &&
            a->origin->ops[TIMES] == b->origin->ops[TIMES];
        bool bitwise = same_ops && a->origin->ops[PLUS] == LLVMBuildXor &&
                       a->origin->ops[TIMES] == LLVMBuildAnd;
        const char *hom = bitwise ? "yes" :
            ordinary ? (x >= y ? "yes" : "no") : "unknown";
        properties("yes",x <= y ? "yes" : "no",x >= y ? "yes" : "no",hom,
            x == y ? "Same bit pattern." : x > y ? "Low-bit projection; every output has a preimage." :
            ordinary ? "Zero extension misses high bits; max + 1 wraps only in the source." :
                       "Zero extension misses high bits.");
    } else if (x) {
        unsigned p = b->real_bits == 32 ? 24 : 53;
        bool exact = x - a->origin->is_signed <= p;
        properties("yes",exact ? "yes" : "no","no",ordinary ? "no" : "unknown",
            exact ? "All integers fit the significand; 0.5 has no preimage. Integer addition wraps." :
            p == 24 ? "Collision: 16777216 and 16777217. No preimage for 0.5." :
                      "Collision: 9007199254740992 and 9007199254740993. No preimage for 0.5.");
    } else if (y) {
        unsigned p = a->real_bits == 32 ? 24 : 53;
        bool onto = y - b->origin->is_signed <= p;
        properties("no","no",onto ? "yes" : "no","n/a",
            onto ? "NaN and infinities rejected; 0 and 0.5 truncate to 0. Every target integer is exact." :
            p == 24 ? "0 and 0.5 truncate to 0; 16777217 has no preimage." :
                      "0 and 0.5 truncate to 0; 9007199254740993 has no preimage.");
    } else if (a->real_bits == b->real_bits) {
        properties("yes","yes","yes",ordinary ? "yes" : "unknown","Identity on the floating representation.");
    } else if (a->real_bits < b->real_bits) {
        properties("yes","yes","no",ordinary ? "no" : "unknown",
            "Exact widening. 16777217 has no preimage; 16777216 + 1 rounds only in f32.");
    } else {
        properties("yes","no","yes",ordinary ? "no" : "unknown",
            "16777216 and 16777217 collide. Every f32 widens exactly; 16777217 + (-16777216) changes.");
    }
}

/* Recognize a single parameter load and the actual operation producing
   the return value. Reject extra statements, calls and control flow. */
static void inspect_conversion(Procedure *p) {
    Type *a = p->args[0], *b = p->result;
    if (a->refinement || b->refinement) goto unknown;
    if ((!a->bits && !a->real_bits) || (!b->bits && !b->real_bits)) goto unknown;
    LLVMBasicBlockRef entry = LLVMGetEntryBasicBlock(p->fn);
    LLVMValueRef slot = LLVMGetFirstInstruction(entry);
    if (!slot || !LLVMIsAAllocaInst(slot)) goto unknown;
    LLVMValueRef store = LLVMGetNextInstruction(slot);
    if (!store || !LLVMIsAStoreInst(store) || LLVMGetOperand(store,0) != LLVMGetParam(p->fn,0) ||
        LLVMGetOperand(store,1) != slot) goto unknown;
    LLVMValueRef load = LLVMGetNextInstruction(store);
    if (!load || !LLVMIsALoadInst(load) || LLVMGetOperand(load,0) != slot) goto unknown;
    LLVMValueRef ret = NULL;
    for (LLVMBasicBlockRef bb = entry; bb; bb = LLVMGetNextBasicBlock(bb)) {
        LLVMValueRef term = LLVMGetBasicBlockTerminator(bb);
        if (term && LLVMIsAReturnInst(term)) {
            if (ret) goto unknown;
            ret = term;
        }
    }
    if (!ret || LLVMGetNumOperands(ret) != 1) goto unknown;
    LLVMValueRef result = LLVMGetOperand(ret,0);
    if (a->real_bits && b->bits) {
        /* Only the compiler's checked direct cast, never a user-written branch. */
        Name *s = p->body.items + p->body.pos;
        if (p->body.size - p->body.pos < 8 || strcmp(s[1].text,"return") ||
            strcmp(s[2].text,b->id.text) || strcmp(s[3].text,"(") ||
            strcmp(s[4].text,p->names[0].text) || strcmp(s[5].text,")") || strcmp(s[6].text,"}") ||
            !LLVMIsAInstruction(result) || LLVMGetOperand(result,0) != load ||
            LLVMGetInstructionOpcode(result) != (b->origin->is_signed ? LLVMFPToSI : LLVMFPToUI))
            goto unknown;
        cast_properties(a,b);
        return;
    }
    if (LLVMCountBasicBlocks(p->fn) != 1) goto unknown;
    LLVMValueRef next_op = LLVMGetNextInstruction(load);
    if (result == load && next_op == ret) { cast_properties(a,b); return; }
    if (next_op && LLVMIsALoadInst(next_op) && LLVMGetOperand(next_op,0) == slot &&
        LLVMIsAInstruction(result) && LLVMIsACallInst(result) && LLVMGetNumArgOperands(result) == 2 &&
        LLVMGetOperand(result,0) == load && LLVMGetOperand(result,1) == next_op)
        next_op = LLVMGetNextInstruction(next_op);
    if (!LLVMIsAInstruction(result) || result != next_op || LLVMGetNextInstruction(result) != ret)
        goto unknown;
    if (LLVMIsACastInst(result) && LLVMGetOperand(result,0) == load) {
        switch (LLVMGetInstructionOpcode(result)) {
        case LLVMZExt: case LLVMTrunc: case LLVMFPExt: case LLVMFPTrunc:
        case LLVMSIToFP: case LLVMUIToFP:
            cast_properties(a,b);
            return;
        default: break;
        }
    }
    if (a->real_bits && a->real_bits == b->real_bits && LLVMIsACallInst(result) &&
        LLVMGetNumArgOperands(result) == 2) {
        LLVMValueRef c = LLVMGetOperand(result,0) == load ? LLVMGetOperand(result,1) :
                         LLVMGetOperand(result,1) == load ? LLVMGetOperand(result,0) : NULL;
        if (!c) goto unknown;
        for (int i = 0; i < ntypes; i++) {
            Type *t = &types[i];
            if (t->ops[TIMES] != LLVMGetCalledValue(result) || !t->origin ||
                t->origin->ops[TIMES] != LLVMBuildFMul) continue;
            if (c == load || (LLVMIsALoadInst(c) && LLVMGetOperand(c,0) == slot)) {
                properties("yes","no","no",ordinary_ops(a) && ordinary_ops(b) ? "no" : "unknown",
                    "Both -1 and 1 map to 1. No negative output; f(1+1) = 4 but f(1)+f(1) = 2.");
                return;
            }
            if (!LLVMIsAConstantFP(c)) goto unknown;
            LLVMBool loses;
            double scale = LLVMConstRealGetDouble(c,&loses);
            if (!(scale >= 2.0 && scale < INFINITY)) goto unknown;
            properties("yes","no","no",ordinary_ops(a) && ordinary_ops(b) ? "no" : "unknown",
                "The two largest finite positives both map to +inf. Equal finite cardinalities; f(1) != f(1)*f(1).");
            return;
        }
    }
unknown:
    properties("unknown","unknown","unknown","unknown","No proof rule for this body.");
}

static void inspect_builtin_casts(Type *t) {
    if (!t || (!t->bits && !t->real_bits) || !t->origin) return;
    if (t->origin->parent) {
        Type *parent = t->origin->parent;
        printf("Built-in: %s <-> %s (explicit)\n",t->id.text,parent->id.text);
        cast_properties(t,parent);
        return;
    }
    if (!prelude_unit || t->id.unit != prelude_unit ||
        (strcmp(t->id.text,"i32") && strcmp(t->id.text,"f32") && strcmp(t->id.text,"f64"))) return;
    const char *names[] = {"i32","f32","f64"};
    for (int i = 0; i < 3; i++) {
        Name id = {.unit=prelude_unit};
        strcpy(id.text,names[i]);
        Type *other = lookup_type(id);
        if (!other || other == t || (!other->bits && !other->real_bits) || other->origin->parent ||
            t->origin->parent || (!t->real_bits && !other->real_bits)) continue;
        printf("Built-in: %s -> %s\n",t->id.text,other->id.text);
        cast_properties(t,other);
    }
}
