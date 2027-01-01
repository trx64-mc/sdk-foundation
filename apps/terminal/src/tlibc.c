// What the command code (uicore/term/termcmd.c) and the terminal need beyond app/sdk/libc.c: an application is linked without a C library. snprintf and vsnprintf are C99 (the
// answer is the length the text would have had); the flags '-' and '0', a width, a precision (also '*'), and %s %d %i %u %x %X %c %% - not the board's printf.
#include <stdarg.h>
#include <stddef.h>

static void put(char *o, size_t cap, size_t *n, char c)
{
    if (*n + 1 < cap) {
        o[*n] = c;
    }
    (*n)++;
}

int vsnprintf(char *o, size_t cap, const char *f, va_list ap)
{
    size_t n = 0;
    for (; *f; f++) {
        if (*f != '%') {
            put(o, cap, &n, *f);
            continue;
        }
        int left = 0, zero = 0, width = 0, prec = -1;
        for (f++; *f == '-' || *f == '0'; f++) {
            if (*f == '-') left = 1;
            else zero = 1;
        }
        if (*f == '*') width = va_arg(ap, int), f++;
        while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
        if (*f == '.') {
            f++;
            prec = 0;
            if (*f == '*') prec = va_arg(ap, int), f++;
            while (*f >= '0' && *f <= '9') prec = prec * 10 + (*f++ - '0');
        }
        while (*f == 'l' || *f == 'z' || *f == 'h') f++;          // int, long, size_t: 32 bits on the board; no 64 bit conversion
        char d[16];
        const char *s = d;
        int len = 0;
        if (*f == 's') {
            s = va_arg(ap, const char *);
            if (!s) s = "";
            while (s[len] && (prec < 0 || len < prec)) len++;
            zero = 0;
        } else if (*f == 'c') {
            d[0] = (char)va_arg(ap, int);
            len = 1;
        } else if (*f == 'd' || *f == 'i' || *f == 'u' || *f == 'x' || *f == 'X') {
            unsigned int v = va_arg(ap, unsigned int);
            const unsigned int base = (*f == 'x' || *f == 'X') ? 16 : 10;
            const int neg = (*f == 'd' || *f == 'i') && (int)v < 0;
            const char *digits = *f == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
            char r[12];
            int k = 0;
            if (neg) v = 0u - v;
            do {
                r[k++] = digits[v % base];
                v /= base;
            } while (v);
            if (neg) d[len++] = '-';
            if (zero && !left) {
                while (len + k < width && len + k < (int)sizeof(d) - 1) d[len++] = '0';
            }
            while (k) d[len++] = r[--k];
        } else if (*f == '%') {
            d[0] = '%';
            len = 1;
        } else {
            break;
        }
        for (int i = len; !left && i < width; i++) put(o, cap, &n, ' ');
        for (int i = 0; i < len; i++) put(o, cap, &n, s[i]);
        for (int i = len; left && i < width; i++) put(o, cap, &n, ' ');
    }
    if (cap) {
        o[n < cap ? n : cap - 1] = 0;
    }
    return (int)n;
}

int snprintf(char *o, size_t cap, const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    const int n = vsnprintf(o, cap, f, ap);
    va_end(ap);
    return n;
}

size_t strcspn(const char *s, const char *set)
{
    size_t n = 0;
    for (; s[n]; n++) {
        for (const char *p = set; *p; p++) {
            if (*p == s[n]) return n;
        }
    }
    return n;
}

char *strpbrk(const char *s, const char *set)
{
    s += strcspn(s, set);
    return *s ? (char *)s : 0;
}

// base 10 only, as the command code uses it
long strtol(const char *s, char **end, int base)
{
    const char *p = s;
    long v = 0;
    int neg = 0, any = 0;
    (void)base;
    while (*p == ' ') p++;
    if (*p == '-' || *p == '+') neg = *p++ == '-';
    for (; *p >= '0' && *p <= '9'; p++, any = 1) {
        if (v < 100000000) v = v * 10 + (*p - '0');           // more is out of every range anyway
    }
    if (end) *end = (char *)(any ? p : s);
    return neg ? -v : v;
}
