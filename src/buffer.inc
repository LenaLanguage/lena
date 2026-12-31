#include <llvm-c/Target.h>

/* A descriptor is {data, element_count}. Only owners may release the data.
   All allocations use the Win64 process heap. Empty arrays have a null data pointer. */
static LLVMTypeRef descriptor;
static LLVMTypeRef ptr_type;

static LLVMValueRef size_value(uint64_t n) {
    return LLVMConstInt(index_type.ir, n, 0);
}

static LLVMValueRef stack_slot(LLVMTypeRef type, const char *label) {
    LLVMBasicBlockRef current = LLVMGetInsertBlock(builder);
    LLVMBasicBlockRef entry = LLVMGetEntryBasicBlock(LLVMGetBasicBlockParent(current));
    LLVMValueRef first = LLVMGetFirstInstruction(entry);
    if (first) LLVMPositionBuilderBefore(builder, first);
    LLVMValueRef slot = LLVMBuildAlloca(builder, type, label);
    LLVMPositionBuilderAtEnd(builder, current);
    return slot;
}

static LLVMValueRef data_of(LLVMValueRef view) {
    return LLVMBuildExtractValue(builder, view, 0, "data");
}

static LLVMValueRef length_of(LLVMValueRef view) {
    return LLVMBuildExtractValue(builder, view, 1, "length");
}

static LLVMValueRef view_of(LLVMValueRef data, LLVMValueRef length) {
    LLVMValueRef view = LLVMBuildInsertValue(builder, LLVMConstNull(descriptor), data, 0, "");
    return LLVMBuildInsertValue(builder, view, length, 1, "view");
}

static LLVMValueRef load_view(LLVMValueRef slot) {
    return LLVMBuildLoad2(builder, descriptor, slot, "array");
}

static LLVMValueRef element_at(LLVMTypeRef type, LLVMValueRef base, LLVMValueRef index) {
    return LLVMBuildGEP2(builder, type, base, &index, 1, "element");
}

static void release_view(LLVMValueRef view) {
    LLVMValueRef data = data_of(view);
    LLVMBasicBlockRef free_block = block("release"), done = block("released");
    LLVMBuildCondBr(builder, LLVMBuildIsNull(builder, data, ""), done, free_block);
    LLVMPositionBuilderAtEnd(builder, free_block);
    guard(LLVMBuildIsNotNull(builder, heap_free(data), "freed"));
    LLVMBuildBr(builder, done);
    LLVMPositionBuilderAtEnd(builder, done);
}

/* Allocate a fresh buffer, copying a prefix and initializing any new elements.
   rows > 1 is represented by a fixed stride, measured in scalar elements. */
static LLVMValueRef new_buffer(Type *type, unsigned stride, LLVMValueRef length,
                               LLVMValueRef source) {
    if (!type->default_ir) fail("dynamic buffer needs DEFAULT");
    uint64_t bytes = LLVMABISizeOfType(LLVMGetModuleDataLayout(module), type->ir);
    guard(LLVMBuildICmp(builder, LLVMIntULE, length,
                        size_value(INT64_MAX / bytes / stride), "size_ok"));
    LLVMValueRef total = LLVMBuildMul(builder, length, size_value(stride), "");
    LLVMValueRef allocation = LLVMBuildMul(builder, total, size_value(bytes), "");
    LLVMValueRef prefix = LLVMBuildMul(builder, length_of(source), size_value(stride), "");
    LLVMValueRef old_data = data_of(source);
    LLVMBasicBlockRef entry = LLVMGetInsertBlock(builder);
    LLVMBasicBlockRef allocate = block("allocate"), loop = block("initialize");
    LLVMBasicBlockRef copy = block("copy"), fill = block("default");
    LLVMBasicBlockRef advance = block("advance"), done = block("ready");
    LLVMBuildCondBr(builder, LLVMBuildIsNull(builder, total, ""), done, allocate);
    LLVMPositionBuilderAtEnd(builder, allocate);
    LLVMValueRef data = heap_alloc(allocation);
    guard(LLVMBuildIsNotNull(builder, data, "allocated"));
    LLVMBasicBlockRef begin = LLVMGetInsertBlock(builder);
    LLVMBuildBr(builder, loop);

    LLVMPositionBuilderAtEnd(builder, loop);
    LLVMValueRef i = LLVMBuildPhi(builder, index_type.ir, "i");
    LLVMValueRef dest = element_at(type->ir, data, i);
    LLVMBuildCondBr(builder, LLVMBuildICmp(builder, LLVMIntULT, i, prefix, ""), copy, fill);
    LLVMPositionBuilderAtEnd(builder, copy);
    LLVMValueRef src_ptr = element_at(type->ir, old_data, i);
    LLVMBuildStore(builder, LLVMBuildLoad2(builder, type->ir, src_ptr, ""), dest);
    LLVMBuildBr(builder, advance);
    LLVMPositionBuilderAtEnd(builder, fill);
    LLVMBuildStore(builder, type->default_ir, dest);
    LLVMBuildBr(builder, advance);

    LLVMPositionBuilderAtEnd(builder, advance);
    LLVMValueRef inc = LLVMBuildAdd(builder, i, size_value(1), "");
    LLVMValueRef indexes[] = {size_value(0), inc};
    LLVMBasicBlockRef paths[] = {begin, advance};
    LLVMAddIncoming(i, indexes, paths, 2);
    LLVMBuildCondBr(builder, LLVMBuildICmp(builder, LLVMIntULT, inc, total, ""), loop, done);
    LLVMPositionBuilderAtEnd(builder, done);
    LLVMValueRef result = LLVMBuildPhi(builder, ptr_type, "buffer");
    LLVMValueRef pointers[] = {LLVMConstNull(ptr_type), data};
    LLVMBasicBlockRef origins[] = {entry, advance};
    LLVMAddIncoming(result, pointers, origins, 2);
    return view_of(result, length);
}

static void resize_slot(Type *type, unsigned stride, LLVMValueRef slot, LLVMValueRef length) {
    LLVMValueRef old = load_view(slot);
    LLVMValueRef fresh = new_buffer(type, stride, length, old);
    release_view(old);
    LLVMBuildStore(builder, fresh, slot);
}
