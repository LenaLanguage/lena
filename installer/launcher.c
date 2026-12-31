#ifndef UNICODE
#define UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wchar.h>
#include <strsafe.h>
#include <stdlib.h>

#ifndef LENA_BUILD
#define LENA_BUILD L"unknown"
#endif
static wchar_t home[MAX_PATH];
static HFONT heading;

static BOOL console(HWND w) {
    wchar_t bin[MAX_PATH], compiler[MAX_PATH], cmd[MAX_PATH], args[128];
    if (FAILED(StringCchPrintfW(bin,MAX_PATH,L"%ls\\bin",home)) ||
        FAILED(StringCchPrintfW(compiler,MAX_PATH,L"%ls\\lena.exe",bin)) ||
        GetFileAttributesW(compiler)==INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(w,L"Cannot find bin\\lena.exe.",L"Lena 2",MB_ICONERROR); return FALSE;
    }
    UINT n=GetSystemDirectoryW(cmd,MAX_PATH);
    if (!n || n>=MAX_PATH || FAILED(StringCchCatW(cmd,MAX_PATH,L"\\cmd.exe"))) return FALSE;
    DWORD old=GetEnvironmentVariableW(L"PATH",NULL,0);
    size_t cap=wcslen(bin)+2+(size_t)old;
    wchar_t *path=calloc(cap,sizeof *path);
    if (!path) return FALSE;
    StringCchPrintfW(path,cap,L"%ls;",bin);
    if (old && GetEnvironmentVariableW(L"PATH",path+wcslen(bin)+1,old)>=old) { free(path); return FALSE; }
    BOOL ok=SetEnvironmentVariableW(L"PATH",path);
    if (!ok) { free(path); return FALSE; }
    StringCchCopyW(args,128,L"cmd.exe /D /K title Lena 2 Console");
    STARTUPINFOW si={0}; si.cb=sizeof si;
    PROCESS_INFORMATION pi={0};
    ok=CreateProcessW(cmd,args,NULL,NULL,FALSE,CREATE_NEW_CONSOLE,NULL,home,&si,&pi);
    SetEnvironmentVariableW(L"PATH",old ? path+wcslen(bin)+1 : NULL);
    free(path);
    if(ok){CloseHandle(pi.hThread);CloseHandle(pi.hProcess);}
    else MessageBoxW(w,L"Could not start the console.",L"Lena 2",MB_ICONERROR);
    return ok;
}
static INT_PTR CALLBACK dialog_proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    (void)lp;
    switch(msg){
    case WM_INITDIALOG:{
        HINSTANCE app=GetModuleHandleW(NULL);
        SendMessageW(w,WM_SETICON,ICON_BIG,(LPARAM)LoadIconW(app,MAKEINTRESOURCEW(1)));
        SendMessageW(w,WM_SETICON,ICON_SMALL,(LPARAM)LoadImageW(app,MAKEINTRESOURCEW(1),IMAGE_ICON,GetSystemMetrics(SM_CXSMICON),GetSystemMetrics(SM_CYSMICON),LR_SHARED));
        HDC dc=GetDC(w); int dpi=GetDeviceCaps(dc,LOGPIXELSY); ReleaseDC(w,dc);
        heading=CreateFontW(-MulDiv(20,dpi,72),0,0,0,600,0,0,0,DEFAULT_CHARSET,0,0,5,0,L"Segoe UI");
        SendDlgItemMessageW(w,101,WM_SETFONT,(WPARAM)heading,TRUE);
        SetDlgItemTextW(w,102,L"Preview " LENA_BUILD);
        SetDlgItemTextW(w,104,home);
        return TRUE;
    }
    case WM_COMMAND:
        if(LOWORD(wp)==110){console(w);return TRUE;}
        if(LOWORD(wp)==IDCANCEL){SendMessageW(w,WM_CLOSE,0,0);return TRUE;}
        break;
    case WM_CLOSE: EndDialog(w,0);return TRUE;
    case WM_DESTROY: if(heading){DeleteObject(heading);heading=NULL;}break;
    }
    return FALSE;
}
int WINAPI wWinMain(HINSTANCE app,HINSTANCE prev,LPWSTR args,int show){
    (void)prev;(void)show;
    DWORD n=GetModuleFileNameW(NULL,home,MAX_PATH);
    if(!n||n>=MAX_PATH||!wcsrchr(home,L'\\'))return 1;
    *wcsrchr(home,L'\\')=0;
    if(!wcscmp(args,L"--check-window")){
        HWND w=CreateDialogParamW(app,MAKEINTRESOURCEW(100),NULL,dialog_proc,0);
        if(!w)return 1;
        BOOL ok=SendMessageW(w,WM_GETICON,ICON_BIG,0)&&GetDlgItem(w,110)&&GetDlgItem(w,104);
        DestroyWindow(w);return ok?0:1;
    }
    if(*args)return 1;
    return (int)DialogBoxParamW(app,MAKEINTRESOURCEW(100),NULL,dialog_proc,0);
}
