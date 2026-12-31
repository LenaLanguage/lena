/* Paths and source text are UTF-8 internally. The console API takes UTF-16.
   Redirection gets ordinary UTF-8, independent of both Windows code pages. */
#include <stdarg.h>
static int color_mode;
static bool explain, no_algebra;

static char *utf8_path(const wchar_t *arg) {
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, arg, -1, NULL, 0, NULL, NULL);
    char *s = n ? malloc((size_t)n) : NULL;
    if (!s || !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, arg, -1, s, n, NULL, NULL)) {
        fputs("cannot encode Windows path\n",stderr);
        exit(1);
    }
    return s;
}

static void report(const char *format, ...) {
    va_list args, copy;
    va_start(args,format);
    va_copy(copy,args);
    int n = vsnprintf(NULL,0,format,copy);
    va_end(copy);
    char *s = n > 0 ? malloc((size_t)n+1) : NULL;
    if (!s) { va_end(args); return; }
    vsnprintf(s,(size_t)n+1,format,args);
    va_end(args);
    HANDLE h = GetStdHandle(STD_ERROR_HANDLE);
    DWORD mode;
    if (GetConsoleMode(h,&mode)) {
        wchar_t *w = malloc((size_t)n*sizeof *w);
        int size = w ? MultiByteToWideChar(CP_UTF8,0,s,n,w,n) : 0;
        for (int pos = 0; pos < size;) {
            DWORD written = 0;
            if (!WriteConsoleW(h,w+pos,(DWORD)(size-pos),&written,NULL) || !written) break;
            pos += (int)written;
        }
        free(w);
    } else fwrite(s,1,(size_t)n,stderr);
    free(s);
}

static const char *source_line(int row) {
    const char *line = src.text;
    if (line && !strncmp(line,"\xef\xbb\xbf",3)) line += 3;
    for (int i = 1; line && i < row; ++i) {
        line = strchr(line, '\n');
        if (line) ++line;
    }
    return line;
}

static _Noreturn void fail_at(Name at, const char *message) {
    HANDLE h = GetStdHandle(STD_ERROR_HANDLE);
    DWORD mode = 0;
    bool terminal = GetConsoleMode(h, &mode) != 0;
    bool color = color_mode > 0 || (!color_mode && terminal && !getenv("NO_COLOR"));
    if (color && terminal && !SetConsoleMode(h, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING))
        color = false;
    const char *red = color ? "\033[1;91m" : "", *clear = color ? "\033[0m" : "";
    const char *cyan = color ? "\033[96m" : "";
    report("%serror%s %s%s:%d:%d%s: %s", red, clear, cyan,
           path ? path : "lena", at.row, at.col, clear, message);
    if (!at.bytes) report(" (near '%s')",at.text[0] ? at.text : "<eof>");
    report("\n");
    const char *line = source_line(at.row);
    if (line && at.row > 0 && at.col > 0) {
        size_t len = strcspn(line, "\r\n"), col = (size_t)at.col - 1;
        if (col > len) col = len;
        size_t begin = col > 90 ? col - 80 : 0;
        size_t end = len > col + 110 ? col + 110 : len;
        while (begin < col && (line[begin]&0xc0)==0x80) begin++;
        while (end < len && (line[end]&0xc0)==0x80) end++;
        char excerpt[208], marker[208];
        size_t last = col + strlen(at.text), k = 0;
        if (at.bytes && col < len && line[col]=='"') {
            last = col+1;
            while (last < end) {
                char c = line[last++];
                if (c == '"') break;
                if (c == '\\' && last < end) last++;
            }
        }
        for (size_t i = begin; i < end; i++)
            excerpt[i-begin] = (unsigned char)line[i] < 32 && line[i]!='\t' ? ' ' : line[i];
        excerpt[end-begin] = 0;
        for (size_t i = begin; i < col; i++)
            if ((line[i]&0xc0)!=0x80) marker[k++] = line[i]=='\t' ? '\t' : ' ';
        marker[k++] = '^';
        for (size_t i = col+1; i < last && i < end; i++)
            if ((line[i]&0xc0)!=0x80) marker[k++] = '~';
        marker[k] = 0;
        report("%s%4d |%s %s\n%s     |%s %s%s%s\n",cyan,at.row,clear,excerpt,cyan,clear,red,marker,clear);
    }
    if (color && terminal) SetConsoleMode(h,mode);
    exit(1);
}
