/* Run only in a dedicated hidden console via console-output.ps1. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wchar.h>

static int check(const wchar_t *exe, wchar_t *args, int diagnostic) {
    SECURITY_ATTRIBUTES inherit = {sizeof inherit, NULL, TRUE};
    HANDLE out = CreateConsoleScreenBuffer(GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, CONSOLE_TEXTMODE_BUFFER, NULL);
    if (out == INVALID_HANDLE_VALUE) return 10;
    UINT saved = GetConsoleOutputCP();
    if (!saved || !SetConsoleOutputCP(866)) return 11;
    STARTUPINFOW si = {0};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = out;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi;
    DWORD status = 12;
    if (CreateProcessW(exe, args, NULL, NULL, TRUE, 0,
                       NULL, NULL, &si, &pi)) {
        if (WaitForSingleObject(pi.hProcess, 5000) == WAIT_OBJECT_0)
            GetExitCodeProcess(pi.hProcess, &status);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    if (GetConsoleOutputCP() != 866) status = 13;
    SetConsoleOutputCP(saved);
    if (status != (DWORD)diagnostic) return 20 + (int)status;
    wchar_t text[600] = {0};
    DWORD n;
    if (!ReadConsoleOutputCharacterW(out, text, 514, (COORD){0,0}, &n) || n != 514) return 14;
    CloseHandle(out);
    if (diagnostic) return wcsstr(text,L"error лена.le:") == text ? 0 : 17;
    for (int i = 0; i < 511; ++i) if (text[i] != L'x') return 15;
    return wcsncmp(text + 511, L"Лен", 3) == 0 ? 0 : 16;
}

int wmain(int argc, wchar_t **argv) {
    if (argc != 2) return 2;
    int result = check(L".\\check-text.exe",NULL,0);
    if (result) return result;
    wchar_t cmd[] = L"lena.exe лена.le out.o --color=never";
    return check(argv[1],cmd,1);
}
