#include <process.h>

#ifdef LENA_BUNDLED
static const wchar_t *bundle_path(wchar_t *buf, const wchar_t *relative) {
    wchar_t module[4096];
    DWORD n = GetModuleFileNameW(NULL, module, 4096);
    if (!n || n >= 4096 || !wcsrchr(module, L'\\')) fail("cannot locate lena.exe");
    *wcsrchr(module, L'\\') = 0;
    int len = swprintf(buf, 4096, L"%ls\\%ls", module, relative);
    if (len < 0 || len >= 4096) fail("installation path too long");
    return buf;
}
#endif

static const wchar_t *library_directory(void) {
#ifdef LENA_BUNDLED
    static wchar_t dir[4096];
    return bundle_path(dir, L"..\\std");
#else
    return WIDE(STD_PATH);
#endif
}

static int usage(int status) {
    fprintf(status ? stderr : stdout,
        "usage: lena source.le output [prelude.le | --no-prelude] [options]\n"
        "       lena [source.le] --inspect TYPE [prelude.le | --no-prelude]\n"
        "  output        name or name.exe to link, name.o or name.obj for object only\n"
        "  prelude       defaults to std/core/prelude.le\n"
        "  --color=auto|always|never   diagnostics on stderr\n"
        "  --explain     report algebraic reductions on stderr\n"
        "  --no-algebra  skip algebraic optimization\n"
        "  --version     show compiler version\n");
    return status;
}

/* GNU ld may decode its arguments in a different code page from the CRT.
   Give it only generated ASCII names relative to its working directory.
   Windows itself handles the final path, including non-ANSI characters. */
static const wchar_t *leaf(const wchar_t *path) {
    const wchar_t *slash = wcsrchr(path,L'\\');
    return slash ? slash+1 : path;
}

static int write_output(char *output) {
    const char *ext = strrchr(output, '.');
    if (ext && (!_stricmp(ext, ".o") || !_stricmp(ext, ".obj"))) {
        emit_object(output);
        return 0;
    }
    wchar_t exe[32768], tmp[MAX_PATH], obj[MAX_PATH] = {0}, dest[MAX_PATH] = {0};
    wchar_t ld[4096], library[4096] = L"-lkernel32", archive[MAX_PATH] = {0};
    if (!*output || strchr(output,'"') ||
        !MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,output,-1,exe,32763)) return usage(1);
    if (!ext || _stricmp(ext,".exe")) wcscat(exe,L".exe");
    int rc = 1;
    DWORD len = GetTempPathW(MAX_PATH,tmp);
    if (!len || len >= MAX_PATH || !GetTempFileNameW(tmp,L"len",0,obj)) {
        report("cannot create temporary object file\n");
        return 1;
    }
    char *object_path = utf8_path(obj);
    emit_object(object_path);
    free(object_path);
    if (!GetTempFileNameW(tmp,L"out",0,dest)) goto failed;
#ifdef LENA_BUNDLED
    bundle_path(ld,L"lena-ld.exe");
    bundle_path(library,L"..\\lib\\libkernel32.a");
    for (const wchar_t *p = library; *p; p++) {
        if (*p < 128) continue;
        if (!GetTempFileNameW(tmp,L"lib",0,archive) || !CopyFileW(library,archive,FALSE)) goto failed;
        wcscpy(library,leaf(archive));
        break;
    }
#else
    wchar_t *search = _wgetenv(L"PATH");
    DWORD found = search ? SearchPathW(search,L"ld.exe",NULL,4096,ld,NULL) : 0;
    if (!found || found >= 4096) {
        report("cannot find ld.exe (check PATH)\n");
        goto cleanup;
    }
#endif
    wchar_t command[8192];
    if (swprintf(command,8192,L"ld.exe -e lena_start --subsystem console \"%ls\" \"%ls\" -o \"%ls\"",
                 leaf(obj),library,leaf(dest)) < 0) goto failed;
    STARTUPINFOW startup = {0};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process;
    if (!CreateProcessW(ld,command,NULL,NULL,TRUE,0,NULL,tmp,&startup,&process)) goto failed;
    CloseHandle(process.hThread);
    DWORD code;
    BOOL finished = WaitForSingleObject(process.hProcess,INFINITE) == WAIT_OBJECT_0 &&
                    GetExitCodeProcess(process.hProcess,&code);
    CloseHandle(process.hProcess);
    if (!finished) goto failed;
    if (code) { report("linker exited with code %lu\n",code); goto cleanup; }
    if (!MoveFileExW(dest,exe,MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) goto failed;
    dest[0] = 0;
    rc = 0;
    goto cleanup;
failed:
    report("cannot link '%s' (Windows error %lu)\n",output,GetLastError());
cleanup:
    DeleteFileW(obj);
    if (*dest) DeleteFileW(dest);
    if (*archive) DeleteFileW(archive);
    return rc;
}
