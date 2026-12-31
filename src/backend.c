#include "backend.h"
#include <llvm-c/Analysis.h>
#include <llvm-c/TargetMachine.h>
#include <stdio.h>
#include <stdlib.h>

LLVMContextRef context;
LLVMBuilderRef builder;
LLVMModuleRef module;
static LLVMTargetMachineRef machine;

static void fatal(const char *message) {
    fprintf(stderr, "LLVM: %s\n", message);
    exit(1);
}

void initialize(void) {
    if (LLVMInitializeNativeTarget() || LLVMInitializeNativeAsmPrinter())
        fatal("cannot initialize native target");

    char *triple = LLVMGetDefaultTargetTriple();
    LLVMTargetRef target;
    char *error = NULL;
    if (LLVMGetTargetFromTriple(triple, &target, &error)) fatal(error);
    machine = LLVMCreateTargetMachine(target, triple, "generic", "",
        LLVMCodeGenLevelDefault, LLVMRelocDefault, LLVMCodeModelDefault);
    if (!machine) fatal("cannot create target machine");

    context = LLVMContextCreate();
    module = LLVMModuleCreateWithNameInContext("lena", context);
    LLVMSetTarget(module, triple);
    LLVMDisposeMessage(triple);
    LLVMTargetDataRef layout = LLVMCreateTargetDataLayout(machine);
    LLVMSetModuleDataLayout(module, layout);
    LLVMDisposeTargetData(layout);
    builder = LLVMCreateBuilderInContext(context);
}

LLVMValueRef function(const char *name, LLVMTypeRef signature) {
    LLVMValueRef fn = LLVMAddFunction(module, name, signature);
    LLVMPositionBuilderAtEnd(builder, LLVMAppendBasicBlockInContext(context, fn, "entry"));
    return fn;
}

void emit_object(char *path) {
    char *error = NULL;
    if (LLVMVerifyModule(module, LLVMReturnStatusAction, &error)) fatal(error);
    LLVMDisposeMessage(error);
    error = NULL;
    if (LLVMTargetMachineEmitToFile(machine, module, path, LLVMObjectFile, &error))
        fatal(error);
    dispose_backend();
}

void dispose_backend(void) {
    LLVMDisposeBuilder(builder);
    LLVMDisposeModule(module);
    LLVMContextDispose(context);
    LLVMDisposeTargetMachine(machine);
}
