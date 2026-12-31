#include "backend.h"

/* Win64 uses the same calling convention for these APIs and ordinary C calls. */
static LLVMValueRef call_api(const char *name, LLVMTypeRef result,
                             LLVMValueRef *args, unsigned count) {
    LLVMTypeRef types[5] = {0};
    for (unsigned i = 0; i < count; ++i) types[i] = LLVMTypeOf(args[i]);
    LLVMTypeRef sig = LLVMFunctionType(result, types, count, 0);
    LLVMValueRef fn = LLVMGetNamedFunction(module, name);
    if (!fn) {
        fn = LLVMAddFunction(module, name, sig);
        LLVMSetDLLStorageClass(fn, LLVMDLLImportStorageClass);
    }
    return LLVMBuildCall2(builder, sig, fn, args, count, "");
}

static LLVMValueRef word(unsigned value) {
    return LLVMConstInt(LLVMInt32TypeInContext(context), value, 0);
}

void exit_process(unsigned status) {
    LLVMValueRef arg = word(status);
    call_api("ExitProcess", LLVMVoidTypeInContext(context), &arg, 1);
    LLVMBuildUnreachable(builder);
}

static LLVMValueRef at(LLVMValueRef buffer, LLVMValueRef index) {
    return LLVMBuildGEP2(builder, LLVMInt8TypeInContext(context), buffer, &index, 1, "");
}

/* Write the checked suffix [start, length) of a byte array. */
void write_stdout(LLVMValueRef buffer, LLVMValueRef start, LLVMValueRef length) {
    LLVMTypeRef i32 = LLVMInt32TypeInContext(context);
    LLVMBasicBlockRef entry = LLVMGetInsertBlock(builder);
    LLVMValueRef fn = LLVMGetBasicBlockParent(entry);
    LLVMBasicBlockRef write = LLVMAppendBasicBlockInContext(context, fn, "write");
    LLVMBasicBlockRef advance = LLVMAppendBasicBlockInContext(context, fn, "advance");
    LLVMBasicBlockRef error = LLVMAppendBasicBlockInContext(context, fn, "error");
    LLVMBasicBlockRef done = LLVMAppendBasicBlockInContext(context, fn, "done");

    LLVMPositionBuilderBefore(builder, LLVMGetFirstInstruction(LLVMGetEntryBasicBlock(fn)));
    LLVMValueRef written = LLVMBuildAlloca(builder, i32, "written");
    LLVMPositionBuilderAtEnd(builder, entry);
    LLVMValueRef stdout_id = word((unsigned)-11);
    LLVMValueRef handle = call_api("GetStdHandle", LLVMPointerTypeInContext(context, 0),
                                   &stdout_id, 1);
    LLVMBuildCondBr(builder, LLVMBuildICmp(builder, LLVMIntEQ, start, length, ""), done, write);
    /* Redirected output may accept only part of the buffer. */
    LLVMPositionBuilderAtEnd(builder, write);
    LLVMValueRef offset = LLVMBuildPhi(builder, i32, "offset");
    LLVMValueRef remaining = LLVMBuildSub(builder, length, offset, "remaining");
    LLVMValueRef args[] = {handle, at(buffer, offset), remaining, written,
                           LLVMConstNull(LLVMPointerTypeInContext(context, 0))};
    LLVMValueRef ok = call_api("WriteFile", i32, args, 5);
    LLVMBuildCondBr(builder, LLVMBuildIsNull(builder, ok, ""), error, advance);

    LLVMPositionBuilderAtEnd(builder, advance);
    LLVMValueRef size = LLVMBuildLoad2(builder, i32, written, "size");
    LLVMValueRef next = LLVMBuildAdd(builder, offset, size, "next");
    LLVMBasicBlockRef progress = LLVMAppendBasicBlockInContext(context, fn, "progress");
    LLVMValueRef offsets[] = {start, next};
    LLVMBasicBlockRef writers[] = {entry, progress};
    LLVMAddIncoming(offset, offsets, writers, 2);
    LLVMBuildCondBr(builder, LLVMBuildIsNull(builder, size, ""), error, progress);
    LLVMPositionBuilderAtEnd(builder, progress);
    LLVMBuildCondBr(builder, LLVMBuildICmp(builder, LLVMIntEQ, next, length, ""), done, write);

    LLVMPositionBuilderAtEnd(builder, error);
    exit_process(1);
    LLVMPositionBuilderAtEnd(builder, done);
}
static LLVMValueRef process_heap(void) {
    return call_api("GetProcessHeap", LLVMPointerTypeInContext(context, 0), NULL, 0);
}

LLVMValueRef heap_alloc(LLVMValueRef bytes) {
    LLVMValueRef args[] = {process_heap(), word(0), bytes};
    return call_api("HeapAlloc", LLVMPointerTypeInContext(context, 0), args, 3);
}

LLVMValueRef heap_free(LLVMValueRef data) {
    LLVMValueRef args[] = {process_heap(), word(0), data};
    return call_api("HeapFree", LLVMInt32TypeInContext(context), args, 3);
}

/* Read one byte for the decimal scanner. 256 signals EOF, 257 an I/O error. */
LLVMValueRef read_byte(void) {
    LLVMTypeRef i32 = LLVMInt32TypeInContext(context);
    LLVMTypeRef i8 = LLVMInt8TypeInContext(context);
    LLVMTypeRef ptr = LLVMPointerTypeInContext(context, 0);
    LLVMBasicBlockRef current = LLVMGetInsertBlock(builder);
    LLVMBasicBlockRef entry = LLVMGetEntryBasicBlock(LLVMGetBasicBlockParent(current));
    LLVMValueRef first = LLVMGetFirstInstruction(entry);
    if (first) LLVMPositionBuilderBefore(builder, first);
    LLVMValueRef count = LLVMBuildAlloca(builder, i32, "read_count");
    LLVMValueRef byte = LLVMBuildAlloca(builder, i8, "read_byte");
    LLVMPositionBuilderAtEnd(builder, current);
    LLVMBuildStore(builder, word(0), count);
    LLVMBuildStore(builder, LLVMConstNull(i8), byte);
    LLVMValueRef id = word((unsigned)-10);
    LLVMValueRef handle = call_api("GetStdHandle", ptr, &id, 1);
    LLVMValueRef args[] = {handle, byte, word(1), count, LLVMConstNull(ptr)};
    LLVMValueRef ok = call_api("ReadFile", i32, args, 5);
    LLVMValueRef err = call_api("GetLastError", i32, NULL, 0);
    LLVMValueRef closed = LLVMBuildICmp(builder, LLVMIntEQ, err, word(109), "");
    LLVMValueRef failure = LLVMBuildSelect(builder, closed, word(256), word(257), "");
    LLVMValueRef size = LLVMBuildLoad2(builder, i32, count, "");
    LLVMValueRef n = LLVMBuildZExt(builder, LLVMBuildLoad2(builder, i8, byte, ""), i32, "");
    LLVMValueRef result = LLVMBuildSelect(builder, LLVMBuildIsNull(builder, size, ""), word(256), n, "");
    return LLVMBuildSelect(builder, LLVMBuildIsNull(builder, ok, ""), failure, result, "");
}
