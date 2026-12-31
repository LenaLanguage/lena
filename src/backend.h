#pragma once
#include <llvm-c/Core.h>

typedef LLVMValueRef (*Binary)(LLVMBuilderRef, LLVMValueRef, LLVMValueRef, const char *);

extern LLVMContextRef context;
extern LLVMBuilderRef builder;
extern LLVMModuleRef module;

void initialize(void);
void dispose_backend(void);
LLVMValueRef function(const char *name, LLVMTypeRef signature);
void write_stdout(LLVMValueRef buffer, LLVMValueRef start, LLVMValueRef length);
void exit_process(unsigned status);
void emit_object(char *path);
LLVMValueRef heap_alloc(LLVMValueRef bytes);
LLVMValueRef heap_free(LLVMValueRef data);
LLVMValueRef read_byte(void);
