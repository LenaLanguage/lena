/* A binding keeps the ownership state separate from the element type.
   view is a pointer to a descriptor. Fixed arrays additionally have stack storage. */
static bool array_type_equal(Type *a, Type *b) {
    return a->real_bits == b->real_bits && a->origin == b->origin && a->bits == b->bits;
}

static void readable(Local *v, Name at) {
    if (v->moved) fail_at(at, "use after yield: reinitialize the array first");
    if (v->locked) fail_at(at, "exclusive borrow already active");
}

static void writable(Local *v, Name at) {
    readable(v, at);
    if (v->mode == READ) fail_at(at, "cannot modify const array");
    if (v->readers) fail_at(at, "conflicting array borrow");
}

static unsigned stride(Local *v) {
    return v->columns ? v->columns : 1;
}

static LLVMValueRef size_expr(void) {
    Value n = parse_expression(NULL, 0, &index_type);
    if (!n.type->bits) fail("size needs an integer");
    if (n.type->origin && n.type->origin->is_signed)
        guard(LLVMBuildICmp(builder, LLVMIntSGE, n.ir, LLVMConstNull(n.type->ir), "nonnegative"));
    return LLVMBuildZExtOrBitCast(builder, n.ir, index_type.ir, "");
}

static LLVMValueRef checked_index(LLVMValueRef length) {
    LLVMValueRef i = size_expr();
    guard(LLVMBuildICmp(builder, LLVMIntULT, i, length, "in_bounds"));
    return i;
}

/* For nested arrays, the rightmost [] selects the outer dimension. */
static LLVMValueRef row_view(Local *v, LLVMValueRef outer, LLVMValueRef *slot) {
    expect("[");
    LLVMValueRef i = checked_index(length_of(outer));
    expect("]");
    if (v->ragged) {
        *slot = element_at(descriptor, data_of(outer), i);
        return load_view(*slot);
    }
    LLVMValueRef offset = LLVMBuildMul(builder, i, size_value(v->columns), "");
    *slot = NULL;
    return view_of(element_at(v->type->ir, data_of(outer), offset), size_value(v->columns));
}

static LLVMValueRef item_address(Local *v, LLVMValueRef view) {
    if (!is("[")) fail("expected array index; use .copy() or yield for ownership");
    expect("[");
    LLVMValueRef i = checked_index(length_of(view));
    expect("]");
    return element_at(v->type->ir, data_of(view), i);
}

static Value array_read(Local *v, Name id) {
    readable(v, id);
    v->readers++;
    LLVMValueRef slot = v->view;
    LLVMValueRef view = load_view(slot);
    if ((v->columns || v->ragged) && is("[")) view = row_view(v, view, &slot);
    Value value;
    if (take(".")) {
        expect("size"); expect("("); expect(")");
        Type *size = lookup_type((Name){.text = "usize"});
        if (!size) size = lookup_type((Name){.text = "u64"});
        if (!size || size->bits != 64) size = &index_type;
        value = (Value){size, length_of(view)};
    } else {
        LLVMValueRef addr = item_address(v, view);
        value = (Value){v->type, LLVMBuildLoad2(builder, v->type->ir, addr, "")};
    }
    v->readers--;
    return value;
}

static void cleanup_arrays(void) {
    for (int i = count - 1; i >= 0; --i) {
        Local *v = &locals[i];
        if (!v->view || v->mode != OWNER || v->moved) continue;
        if (v->ragged) {
            for (unsigned j = 0; j < v->length; j++) {
                LLVMValueRef row = element_at(descriptor, v->addr, size_value(j));
                release_view(load_view(row));
            }
        } else release_view(load_view(v->view));
    }
}

static void attach_view(Local *v, LLVMValueRef view, Mode mode, bool dynamic) {
    v->view = stack_slot(descriptor, "desc");
    v->mode = mode;
    v->dynamic = dynamic;
    LLVMBuildStore(builder, view, v->view);
}

#include "slices.inc"

static void move_out(Local *v, Name id) {
    writable(v, id);
    if (depth) fail_at(id, "yield requires unconditional control flow");
    if (v->mode != OWNER || !v->dynamic) fail_at(id, "yield requires an owned dynamic array");
    v->moved = true;
}

static bool transfer_ahead(void) {
    if (is("yield")) return true;
    return src.pos + 2 < src.size && !strcmp(src.items[src.pos+1].text, ".") &&
           !strcmp(src.items[src.pos+2].text, "copy");
}

static LLVMValueRef transfer(Type **type, Local *dest, unsigned *columns) {
    bool move = take("yield");
    Name id = name();
    Local *v = lookup(id);
    readable(v, id);
    if (!v->view || v->ragged) fail_at(id, "expected contiguous array");
    if (*type && !array_type_equal(*type, v->type)) fail_at(id, "array element type mismatch");
    if (dest == v && move) fail_at(id, "cannot yield to itself");
    if (dest && dest->columns != v->columns) fail_at(id, "array shape mismatch");
    *type = v->type;
    *columns = v->columns;
    LLVMValueRef source = load_view(v->view);
    if (move) {
        move_out(v, id);
        return source;
    }
    expect("."); expect("copy"); expect("("); expect(")");
    return new_buffer(v->type, stride(v), length_of(source), source);
}

enum { MAX_INIT = 256 };
typedef struct {
    LLVMValueRef items[MAX_INIT];
    unsigned count, rows, offsets[MAX_INIT+1];
} Initializer;

static void add_item(Initializer *init, LLVMValueRef item) {
    if (init->count == MAX_INIT) fail("too many array initializer elements");
    init->items[init->count++] = item;
}

static void read_items(Initializer *init, Type *type) {
    bool expand = take(".");
    if (expand || range_ahead()) {
        if (!type->bits || type->refinement) fail("range needs unrestricted integer elements");
        LLVMValueRef bounds = interval(range_type(type));
        if (LLVMCountStructElementTypes(LLVMTypeOf(bounds)) != 3)
            fail("expected interval with three components");
        uint64_t fields[3];
        for (int i = 0; i < 3; i++)
            fields[i] = LLVMConstIntGetZExtValue(LLVMGetAggregateElement(bounds, i));
        uint64_t sign = type->origin->is_signed ? UINT64_C(1) << (type->bits - 1) : 0;
        uint64_t first = fields[0] ^ sign, last = fields[1] ^ sign;
        if (first > last || (first == last && fields[2])) {
            if (expand) return;
            fail("empty range has no endpoint pair");
        }
        if (fields[2]) --last;
        if (!expand) {
            add_item(init, LLVMConstInt(type->ir, first ^ sign, 0));
            add_item(init, LLVMConstInt(type->ir, last ^ sign, 0));
        } else {
            if (last-first >= MAX_INIT) fail("expanded range exceeds 256 elements");
            for (uint64_t i = 0; i <= last-first; ++i)
                add_item(init, LLVMConstInt(type->ir, (first+i) ^ sign, 0));
        }
        return;
    }
    if (token.bytes && !strcmp(type->id.text, "u8") && type->bits == 8) {
        for (unsigned i = 0; i < token.length; i++)
            add_item(init, LLVMConstInt(type->ir, (unsigned char)token.bytes[i], 0));
        next();
        return;
    }
    if (token.bytes && !strcmp(type->id.text, "char") && type->bits == 32) {
        const unsigned char *s = (const unsigned char *)token.bytes;
        for (unsigned i = 0; i < token.length;) {
            unsigned c = s[i++];
            if (c >= 128) {
                unsigned n = c < 224 ? 1 : c < 240 ? 2 : 3;
                c &= 63u >> n;
                while (n--) c = (c << 6) | (s[i++] & 63);
            }
            add_item(init, LLVMConstInt(type->ir, c, 0));
        }
        next();
        return;
    }
    expect("{");
    while (!is("}")) {
        add_item(init, expression(type, 0).ir);
        if (!take(",")) break;
    }
    expect("}");
}

static void store_items(Type *t, LLVMValueRef data, Initializer *init, unsigned start, unsigned end) {
    for (unsigned i = start; i < end; i++)
        LLVMBuildStore(builder, init->items[i], element_at(t->ir, data, size_value(i-start)));
}

static LLVMValueRef initialized_buffer(Type *t, Initializer *init, unsigned start,
                                       unsigned end, unsigned width) {
    LLVMValueRef fresh = new_buffer(t, width, size_value((end-start)/width),
                                    LLVMConstNull(descriptor));
    store_items(t, data_of(fresh), init, start, end);
    return fresh;
}

/* 0 means inferred, -1 dynamic, positive sizes are fixed. */
static int dimension(void) {
    if (take("]")) return 0;
    if (take("*")) { expect("]"); return -1; }
    uint64_t n = number();
    if (!n || n > MAX_INIT) fail("fixed length must be 1..256");
    expect("]");
    return (int)n;
}

static void nested_binding(Name id, Type *t, int inner, int outer) {
    if (outer < 0 && inner < 0) fail("two dynamic axes not supported yet");
    Initializer init = {0};
    if (!is("=") && outer > 0) {
        if (inner > 0 && outer * inner <= MAX_INIT) {
            Local *v = local(id, t, (unsigned)(outer * inner));
            v->columns = (unsigned)inner;
            for (int i = 0; i < outer * inner; ++i)
                LLVMBuildStore(builder, t->default_ir,
                               element_at(t->ir, v->addr, size_value(i)));
            attach_view(v, view_of(v->addr, size_value(outer)), FIXED, false);
            return;
        }
        if (inner < 0 && outer <= 64) {
            Local *v = local(id, t, 0);
            v->length = (unsigned)outer;
            v->ragged = true;
            v->addr = stack_slot(LLVMArrayType2(descriptor, outer), "rows");
            for (int i = 0; i < outer; i++)
                LLVMBuildStore(builder, LLVMConstNull(descriptor), element_at(descriptor, v->addr, size_value(i)));
            attach_view(v, view_of(v->addr, size_value(outer)), OWNER, false);
            return;
        }
        fail_at(id, "invalid dimensions or missing initializer");
    }
    expect("="); expect("{");
    unsigned width = inner > 0 ? (unsigned)inner : 0;
    while (!is("}")) {
        if (init.rows == MAX_INIT) fail("too many rows");
        unsigned begin = init.count;
        read_items(&init, t);
        unsigned n = init.count - begin;
        if (!inner && !init.rows) width = n;
        if (inner >= 0 && (!width || width != n)) fail("inconsistent row width");
        init.offsets[++init.rows] = init.count;
        if (!take(",")) break;
    }
    expect("}");
    if (!init.rows || (outer > 0 && (unsigned)outer != init.rows)) fail("invalid row count");
    Local *v = local(id, t, 0);
    if (inner < 0) {
        if (init.rows > 64) fail("too many dynamic rows");
        v->ragged = true;
        v->length = init.rows;
        v->addr = stack_slot(LLVMArrayType2(descriptor, init.rows), "rows");
        for (unsigned j = 0; j < init.rows; j++) {
            LLVMValueRef row = initialized_buffer(t, &init, init.offsets[j], init.offsets[j+1], 1);
            LLVMBuildStore(builder, row, element_at(descriptor, v->addr, size_value(j)));
        }
        attach_view(v, view_of(v->addr, size_value(init.rows)), OWNER, false);
    } else {
        v->columns = width;
        if (outer < 0) {
            attach_view(v, initialized_buffer(t, &init, 0, init.count, width), OWNER, true);
        } else {
            v->addr = stack_slot(LLVMArrayType2(t->ir, init.count), "table");
            store_items(t, v->addr, &init, 0, init.count);
            attach_view(v, view_of(v->addr, size_value(init.rows)), FIXED, false);
        }
    }
}

static void array_binding(Name id, Type *t) {
    int n = dimension();
    if (!t->default_ir && (n < 0 || !is("="))) fail_at(id, "array needs scalar DEFAULT");
    if (take("[")) { nested_binding(id, t, n, dimension()); return; }
    bool initialized = take("=");
    if (initialized && !n && bind_slice(id,t)) return;
    Initializer init = {0};
    if (initialized && n < 0 && transfer_ahead()) {
        unsigned cols = 0;
        LLVMValueRef view = transfer(&t, NULL, &cols);
        if (cols) fail("expected one-dimensional array");
        attach_view(local(id,t,0), view, OWNER, true);
        return;
    }
    if (initialized) read_items(&init, t);
    if (!n) n = (int)init.count;
    if (!n || (initialized && n > 0 && init.count != (unsigned)n)) fail_at(id, "invalid fixed array length");
    if (n < 0) {
        LLVMValueRef data = initialized_buffer(t, &init, 0, init.count, 1);
        attach_view(local(id,t,0), data, OWNER, true);
    } else {
        Local *v = local(id, t, (unsigned)n);
        for (int i = 0; i < n; i++) {
            LLVMValueRef x = initialized ? init.items[i] : t->default_ir;
            LLVMBuildStore(builder, x, element_at(t->ir, v->addr, size_value(i)));
        }
        attach_view(v, view_of(v->addr, size_value(n)), FIXED, false);
    }
}

static void assign_array(Local *v, Name id) {
    if (take("=")) {
        if (depth || v->mode != OWNER || !v->dynamic || v->readers || v->locked)
            fail_at(id, "replacement needs an unconditional owned array binding");
        LLVMValueRef fresh;
        if (transfer_ahead()) {
            Type *type = v->type;
            fresh = transfer(&type, v, &v->columns);
        } else {
            if (v->columns) fail("use copy() or yield for a table");
            Initializer init = {0};
            v->readers++;
            read_items(&init, v->type);
            v->readers--;
            fresh = initialized_buffer(v->type, &init, 0, init.count, 1);
        }
        if (!v->moved) release_view(load_view(v->view));
        LLVMBuildStore(builder, fresh, v->view);
        v->moved = false;
        return;
    }
    writable(v, id);
    v->readers++;
    LLVMValueRef slot = v->view, view = load_view(slot);
    bool row = (v->columns || v->ragged) && is("[");
    if (row) view = row_view(v, view, &slot);
    if (take(".")) {
        expect("resize"); expect("(");
        if (row ? !v->ragged : !v->dynamic) fail_at(id, "cannot resize fixed array or slice");
        LLVMValueRef n = size_expr();
        expect(")");
        resize_slot(v->type, row ? 1 : stride(v), slot, n);
    } else {
        LLVMValueRef dest = item_address(v, view);
        Type *target = field_target(v->type, &dest);
        expect("=");
        Value rhs = expression(target, 0);
        LLVMBuildStore(builder, rhs.ir, dest);
    }
    v->readers--;
}

static LLVMValueRef pass_array(Procedure *p, int i, Local **bound) {
    Mode mode = p->mode[i];
    if (mode == MUT) expect("mut");
    if (mode == OWNER) expect("yield");
    Name id = name();
    Local *v = lookup(id);
    if (!v->view) fail_at(id, "expected array argument");
    bool row = v->columns || v->ragged;
    if (row && (!is("[") || mode == OWNER)) fail_at(id, "expected one-dimensional array or borrowed row");
    if (!array_type_equal(p->args[i], v->type)) fail_at(id, "array element type mismatch");
    if (p->dynamic[i] && !(row ? v->ragged : v->dynamic)) fail_at(id, "expected dynamic array");
    readable(v, id);
    size_t marker = slice_marker(src.pos);
    if (marker && (mode == OWNER || p->dynamic[i])) fail_at(id, "cannot move or resize a slice");
    if (marker && mode == MUT) writable(v,id);
    LLVMValueRef slice = marker ? slice_view(v,marker) : NULL;
    if (mode == OWNER) move_out(v, id);
    else {
        if (mode == MUT) {
            writable(v, id);
            v->locked = true;
        } else v->readers++;
        *bound = v;
    }
    LLVMValueRef slot = v->view;
    LLVMValueRef view = load_view(slot);
    if (slice) return slice;
    if (row) view = row_view(v, view, &slot);
    return mode == MUT && p->dynamic[i] ? slot : view;
}

static void bind_parameter(Procedure *p, int i) {
    Type *type = p->args[i];
    Local *v = local(p->names[i], type, 0);
    LLVMValueRef arg = LLVMGetParam(p->fn, i);
    if (!p->mode[i]) {
        LLVMBuildStore(builder, arg, v->addr);
        return;
    }
    if (!type->default_ir && p->dynamic[i])
        fail_at(v->id, "array parameter needs scalar DEFAULT");
    if (p->mode[i] == MUT && p->dynamic[i]) {
        v->view = arg;
        v->dynamic = true;
        v->mode = MUT;
    } else attach_view(v, arg, p->mode[i], p->dynamic[i]);
}
