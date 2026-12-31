static LLVMValueRef variant_tag(Value v) {
    return LLVMBuildExtractValue(builder,v.ir,0,"tag");
}

static LLVMValueRef tag_is(Value v, int i) {
    LLVMValueRef tag = variant_tag(v);
    return LLVMBuildICmp(builder,LLVMIntEQ,tag,LLVMConstInt(LLVMTypeOf(tag),i,0),"is_variant");
}

static Value payload(Value v, int i) {
    return (Value){v.type->sum->items[i],LLVMBuildExtractValue(builder,v.ir,i+1,"payload")};
}

static LLVMValueRef pack_variant(Type *target, Value v, Name at) {
    int i = variant_index(target,v.type);
    if (i < 0) fail_at(at,"type is not a variant of the target union");
    LLVMValueRef tag = LLVMConstInt(LLVMInt8TypeInContext(context),i,0);
    LLVMValueRef result = LLVMBuildInsertValue(builder,LLVMConstNull(target->ir),tag,0,"variant");
    return LLVMBuildInsertValue(builder,result,v.ir,i+1,"packed");
}

/* Widening a sum never converts its payload. Propagation skips the success case. */
static LLVMValueRef repack(Type *target, Value v, int skip, Name at) {
    if (!v.type->sum) return pack_variant(target,v,at);
    LLVMValueRef result = LLVMConstNull(target->ir);
    for (int i = 0; i < v.type->sum->count; i++) {
        if (i == skip) continue;
        LLVMValueRef item = pack_variant(target,payload(v,i),at);
        result = LLVMBuildSelect(builder,tag_is(v,i),item,result,"remap");
    }
    return result;
}

static Value propagate(Value v, Name at) {
    struct Sum *s = v.type->sum;
    if (!s || !active || !active->result || !active->result->sum)
        fail_at(at,"? needs a union value and a union return type");
    int ok = -1;
    bool optional = s->count == 2 && variant_index(v.type,&nil_type) >= 0;
    for (int i = 0; i < s->count; i++) {
        Type *member = s->items[i];
        if (same_value_type(member,&nil_type) || (!optional && member->enumeration)) continue;
        if (ok != -1) fail_at(at,"ambiguous success variant for ?");
        ok = i;
    }
    if (ok < 0) fail_at(at,"missing success variant for ?");
    LLVMBasicBlockRef yes = block("success"), no = block("propagate");
    LLVMBuildCondBr(builder,tag_is(v,ok),yes,no);
    LLVMPositionBuilderAtEnd(builder,no);
    for (int i = 0; i < s->count; i++) {
        if (i == ok || variant_index(active->result,s->items[i]) >= 0) continue;
        char message[200];
        snprintf(message,sizeof message,"%s is not a variant of %s; cannot propagate with ?",
                 s->items[i]->id.text,active->result->id.text);
        fail_at(at,message);
    }
    LLVMValueRef error = repack(active->result,v,ok,at);
    cleanup_arrays();
    LLVMBuildRet(builder,error);
    LLVMPositionBuilderAtEnd(builder,yes);
    return payload(v,ok);
}

static Type *literal_variant(Type *t) {
    size_t i = src.pos + is("-");
    if (i >= src.size || !isdigit((unsigned char)src.items[i].text[0])) return NULL;
    bool real = real_ahead(NULL);
    Type *found = NULL;
    for (int j = 0; j < t->sum->count; j++) {
        Type *m = t->sum->items[j];
        if (!(real ? m->real_bits : m->bits)) continue;
        if (found) fail("ambiguous numeric literal in union; specify a type");
        found = m;
    }
    return found;
}

static Value variant_test(Value v, Type *member, Name at) {
    if (member->sum) {
        LLVMValueRef any = LLVMConstNull(LLVMInt1TypeInContext(context));
        for (int j = 0; j < member->sum->count; j++) {
            int k = variant_index(v.type,member->sum->items[j]);
            if (k < 0) fail_at(at,"not a subset of this union");
            any = LLVMBuildOr(builder,any,tag_is(v,k),"in_subset");
        }
        return (Value){boolean_type(),any};
    }
    int i = variant_index(v.type,member);
    if (i < 0) fail_at(at,"not a variant of this union");
    return (Value){boolean_type(),tag_is(v,i)};
}
