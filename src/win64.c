#include "backend.h"

/* Win64 uses the same calling convention for these APIs and ordinary C calls. */
static LLVMValueRef call_api(const char *name, LLVMTypeRef result,
                             LLVMValueRef *args, unsigned count) {
    LLVMTypeRef types[6] = {0};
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

/* Emit one shared output routine. Console handles accept UTF-16 directly.
   Files and pipes must receive the original bytes, including embedded NULs. */
static void output_body(LLVMValueRef fn) {
    LLVMTypeRef i32 = LLVMInt32TypeInContext(context);
    LLVMTypeRef i16 = LLVMInt16TypeInContext(context);
    LLVMTypeRef ptr = LLVMPointerTypeInContext(context, 0);
    LLVMValueRef data = LLVMGetParam(fn, 0), length = LLVMGetParam(fn, 1);
    LLVMValueRef zero = word(0), null = LLVMConstNull(ptr);
    enum { CHUNK = 512 };
    LLVMValueRef wide = LLVMBuildAlloca(builder, LLVMArrayType(i16, CHUNK), "utf16");
    LLVMValueRef written = LLVMBuildAlloca(builder, i32, "written");
    LLVMValueRef id = word((unsigned)-11);
    LLVMValueRef handle = call_api("GetStdHandle", ptr, &id, 1);
    LLVMValueRef mode_args[] = {handle, written};
    LLVMValueRef console = call_api("GetConsoleMode", i32, mode_args, 2);
    LLVMBasicBlockRef entry = LLVMGetInsertBlock(builder);
    LLVMBasicBlockRef chunk = LLVMAppendBasicBlockInContext(context, fn, "chunk");
    LLVMBasicBlockRef trim = LLVMAppendBasicBlockInContext(context, fn, "trim");
    LLVMBasicBlockRef convert = LLVMAppendBasicBlockInContext(context, fn, "convert");
    LLVMBasicBlockRef error = LLVMAppendBasicBlockInContext(context, fn, "error");
    LLVMBasicBlockRef done = LLVMAppendBasicBlockInContext(context, fn, "done");
    LLVMBuildCondBr(builder, LLVMBuildIsNull(builder, length, ""), done, chunk);

    LLVMPositionBuilderAtEnd(builder, chunk);
    LLVMValueRef pos = LLVMBuildPhi(builder, i32, "position");
    LLVMAddIncoming(pos, &zero, &entry, 1);
    LLVMValueRef rest = LLVMBuildSub(builder, length, pos, "");
    LLVMValueRef bytes = at(data, pos);
    LLVMBasicBlockRef file = LLVMAppendBasicBlockInContext(context, fn, "file");
    LLVMBasicBlockRef check = LLVMAppendBasicBlockInContext(context, fn, "check");
    LLVMBuildCondBr(builder, LLVMBuildIsNull(builder, console, ""), file, check);

    LLVMPositionBuilderAtEnd(builder, check);
    LLVMValueRef limit = word(CHUNK);
    LLVMBuildCondBr(builder, LLVMBuildICmp(builder, LLVMIntUGT, rest, limit, ""), trim, convert);

    /* If the next chunk would start with a UTF-8 continuation byte, back up
       to its lead byte. Only inspect bytes strictly inside the input. */
    LLVMPositionBuilderAtEnd(builder, trim);
    LLVMValueRef cut = LLVMBuildPhi(builder, i32, "cut");
    LLVMValueRef next = LLVMBuildLoad2(builder, LLVMInt8TypeInContext(context), at(bytes, cut), "");
    LLVMValueRef prefix = LLVMBuildAnd(builder, LLVMBuildZExt(builder, next, i32, ""), word(192), "");
    LLVMValueRef retry = LLVMBuildAnd(builder, LLVMBuildICmp(builder, LLVMIntEQ, prefix, word(128), ""),
                                      LLVMBuildIsNotNull(builder, cut, ""), "");
    LLVMValueRef prev = LLVMBuildSub(builder, cut, word(1), "");
    LLVMAddIncoming(cut, &limit, &check, 1);
    LLVMAddIncoming(cut, &prev, &trim, 1);
    LLVMBuildCondBr(builder, retry, trim, convert);

    LLVMPositionBuilderAtEnd(builder, convert);
    LLVMValueRef count = LLVMBuildPhi(builder, i32, "count");
    LLVMAddIncoming(count, &rest, &check, 1);
    LLVMAddIncoming(count, &cut, &trim, 1);
    LLVMValueRef decode[] = {word(65001), zero, bytes, count, wide, limit};
    LLVMValueRef units = call_api("MultiByteToWideChar", i32, decode, 6);
    LLVMBasicBlockRef screen = LLVMAppendBasicBlockInContext(context, fn, "screen");
    LLVMBuildCondBr(builder, LLVMBuildIsNull(builder, units, ""), error, screen);

    /* Both APIs may complete a partial write. Offsets count bytes for files
       and UTF-16 code units for the console. */
    for (int w = 0; w < 2; ++w) {
        LLVMBasicBlockRef loop = w ? screen : file;
        LLVMBasicBlockRef from = w ? convert : chunk;
        LLVMBasicBlockRef advance = LLVMAppendBasicBlockInContext(context, fn, "advance");
        LLVMPositionBuilderAtEnd(builder, loop);
        LLVMValueRef offset = LLVMBuildPhi(builder, i32, "offset");
        LLVMAddIncoming(offset, &zero, &from, 1);
        LLVMValueRef total = w ? units : rest;
        LLVMValueRef buf = w ? LLVMBuildGEP2(builder, i16, wide, &offset, 1, "") : at(bytes, offset);
        LLVMValueRef args[] = {handle, buf, LLVMBuildSub(builder, total, offset, ""), written, null};
        LLVMValueRef ok = call_api(w ? "WriteConsoleW" : "WriteFile", i32, args, 5);
        LLVMValueRef size = LLVMBuildLoad2(builder, i32, written, "");
        LLVMValueRef failed = LLVMBuildOr(builder, LLVMBuildIsNull(builder, ok, ""),
                                           LLVMBuildIsNull(builder, size, ""), "");
        LLVMBuildCondBr(builder, failed, error, advance);
        LLVMPositionBuilderAtEnd(builder, advance);
        LLVMValueRef end = LLVMBuildAdd(builder, offset, size, "");
        LLVMAddIncoming(offset, &end, &advance, 1);
        LLVMBasicBlockRef finish = done;
        if (w) {
            finish = LLVMAppendBasicBlockInContext(context, fn, "next");
            LLVMPositionBuilderAtEnd(builder, finish);
            LLVMValueRef after = LLVMBuildAdd(builder, pos, count, "");
            LLVMAddIncoming(pos, &after, &finish, 1);
            LLVMBuildCondBr(builder, LLVMBuildICmp(builder, LLVMIntEQ, after, length, ""), done, chunk);
            LLVMPositionBuilderAtEnd(builder, advance);
        }
        LLVMBuildCondBr(builder, LLVMBuildICmp(builder, LLVMIntEQ, end, total, ""), finish, loop);
    }
    LLVMPositionBuilderAtEnd(builder, error);
    exit_process(1);
    LLVMPositionBuilderAtEnd(builder, done);
    LLVMBuildRetVoid(builder);
}

void write_stdout(LLVMValueRef buffer, LLVMValueRef start, LLVMValueRef length) {
    LLVMValueRef fn = LLVMGetNamedFunction(module, "lena.stdout");
    if (!fn) {
        LLVMBasicBlockRef saved = LLVMGetInsertBlock(builder);
        LLVMTypeRef params[] = {LLVMPointerTypeInContext(context, 0), LLVMInt32TypeInContext(context)};
        fn = function("lena.stdout", LLVMFunctionType(LLVMVoidTypeInContext(context), params, 2, 0));
        LLVMSetLinkage(fn, LLVMInternalLinkage);
        output_body(fn);
        LLVMPositionBuilderAtEnd(builder, saved);
    }
    LLVMValueRef args[] = {at(buffer, start), LLVMBuildSub(builder, length, start, "")};
    LLVMBuildCall2(builder, LLVMGlobalGetValueType(fn), fn, args, 2, "");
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
