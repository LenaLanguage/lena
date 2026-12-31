/* Quoted text is stored separately from identifiers. length includes embedded NULs. */
static bool valid_utf8(const unsigned char *p, unsigned length) {
    for (unsigned i = 0; i < length;) {
        unsigned c = p[i++];
        if (c < 128) continue;
        if (c < 0xc2 || c > 0xf4) return false;
        unsigned tail = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
        if (length - i < tail) return false;
        if ((c == 0xe0 && p[i] < 0xa0) || (c == 0xed && p[i] >= 0xa0) ||
            (c == 0xf0 && p[i] < 0x90) || (c == 0xf4 && p[i] >= 0x90)) return false;
        while (tail--) if ((p[i++] & 0xc0) != 0x80) return false;
    }
    return true;
}

typedef struct { const unsigned char *p, *end; } Reader;
static int read_char(Reader *f) { return f->p == f->end ? EOF : *f->p++; }

static int scan_text(Reader *f, int *col) {
    strcpy(token.text, "\"text\"");
    unsigned capacity = 64;
    token.bytes = malloc(capacity);
    if (!token.bytes) fail("out of memory");
    ++*col;
    for (;;) {
        int c = read_char(f);
        ++*col;
        if (c == '"') break;
        if (c < 32) fail("unterminated string or unescaped control character");
        if (c == '\\') {
            c = read_char(f);
            ++*col;
            switch (c) {
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            case '0': c = 0; break;
            case '"': case '\\': break;
            default: fail("invalid string escape");
            }
        }
        if (token.length == capacity) {
            if (capacity >= 16777216) fail("text literal exceeds 16 MiB");
            token.bytes = realloc(token.bytes, capacity *= 2);
            if (!token.bytes) fail("out of memory");
        }
        token.bytes[token.length++] = (char)c;
    }
    if (!valid_utf8((const unsigned char *)token.bytes, token.length))
        fail("invalid UTF-8 literal");
    return read_char(f);
}
