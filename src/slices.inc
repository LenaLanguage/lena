/* Find a range only in the outermost index. Do not consume a materialized
   interval in a call or a nested index. Returns the first dot, or zero. */
static size_t slice_marker(size_t start) {
    if (start >= src.size || strcmp(src.items[start].text, "[")) return 0;
    unsigned nesting = 0;
    for (size_t i = start+1; i+1 < src.size; i++) {
        const char *s = src.items[i].text;
        if (!strcmp(s,"[") || !strcmp(s,"(")) nesting++;
        if (!strcmp(s,"]") || !strcmp(s,")")) {
            if (!nesting) return 0;
            nesting--;
        }
        if (!nesting && !strcmp(s,".") && !strcmp(src.items[i+1].text,".")) return i;
    }
    return 0;
}

static LLVMValueRef slice_view(Local *v, size_t marker) {
    if (!v->view || v->columns || v->ragged) fail("slice needs a one-dimensional array");
    LLVMValueRef view = load_view(v->view), length = length_of(view);
    v->readers++;
    expect("[");
    /* Delimit the first expression so that '1..3' isn't taken as a literal. */
    Name separator = src.items[marker];
    strcpy(src.items[marker].text, "]");
    LLVMValueRef lo = size_expr();
    src.items[marker] = separator;
    if (src.pos != marker) fail("expected slice lower bound");
    next(); expect(".");
    bool exclusive = take(".");
    LLVMValueRef hi = size_expr();
    expect("]");
    v->readers--;
    guard(LLVMBuildICmp(builder, LLVMIntULE, lo, hi, "ordered"));
    guard(LLVMBuildICmp(builder, exclusive ? LLVMIntULE : LLVMIntULT, hi, length, "within"));
    if (!exclusive) hi = LLVMBuildAdd(builder, hi, size_value(1), "");
    LLVMValueRef ptr = element_at(v->type->ir, data_of(view), lo);
    return view_of(ptr, LLVMBuildSub(builder, hi, lo, "span"));
}

static LLVMValueRef text_view(Value text) {
    struct Layout *l = text.type->layout;
    LLVMValueRef ptr = NULL, length = NULL;
    if (!l || !l->text) fail("expected a text representation");
    for (unsigned i = 0; i < l->count; i++) {
        if (l->parts[i] == DATA_PART) ptr = LLVMBuildExtractValue(builder,text.ir,i,"utf8");
        if (l->parts[i] == SIZE_PART) length = LLVMBuildExtractValue(builder,text.ir,i,"bytes");
    }
    if (!ptr || !length) fail("missing text data or length");
    length = LLVMBuildZExtOrBitCast(builder, length, index_type.ir, "");
    LLVMTypeRef i32 = LLVMInt32TypeInContext(context);
    guard(LLVMBuildIsNotNull(builder, ptr, "has_buffer"));
    LLVMValueRef prev = LLVMConstInt(i32, UINT32_MAX, 0);
    LLVMValueRef header = LLVMBuildGEP2(builder, i32, ptr, &prev, 1, "header");
    LLVMValueRef capacity = LLVMBuildLoad2(builder, i32, header, "capacity");
    guard(LLVMBuildICmp(builder, LLVMIntULE, length,
                        LLVMBuildZExt(builder, capacity, index_type.ir, ""), "bounded"));
    return view_of(ptr, length);
}

static bool bind_slice(Name id, Type *declared) {
    size_t marker = slice_marker(src.pos+1);
    bool data = ahead(1,".") && ahead(2,"data") && ahead(3,"(");
    if (!marker && !data) return false;
    Name at = name();
    Local *v = lookup(at);
    readable(v,at);
    Type *type = v->type;
    LLVMValueRef view;
    if (data) {
        expect("."); expect("data"); expect("("); expect(")");
        if (v->view) fail("data() expects a string");
        view = text_view((Value){type, LLVMBuildLoad2(builder,type->ir,v->addr,"text")});
        type = builtin("u8");
        if (type->bits != 8) fail("text bytes require u8");
    } else {
        view = slice_view(v,marker);
        /* Bindings currently live for the whole function. The owner must
           remain readable and unmoved until the end of that scope. */
        v->readers++;
    }
    if (declared && !array_type_equal(type,declared)) fail_at(id,"slice element type mismatch");
    attach_view(local(id,type,0),view,READ,false);
    return true;
}
