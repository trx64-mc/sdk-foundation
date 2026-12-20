#include "cfgfile.h"
#include <string.h>
#include <strings.h>

static const char *skip_space(const char *s)
{
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    return s;
}

static int len_without_trailing_space(const char *s)
{
    int n = (int)strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) {
        n--;
    }
    return n;
}

bool cfgfile_label_equal(const char *a, const char *b)
{
    a = skip_space(a);
    b = skip_space(b);
    int la = len_without_trailing_space(a), lb = len_without_trailing_space(b);
    return la == lb && strncasecmp(a, b, la) == 0;
}

static int head_len(const char *s)
{
    int n = len_without_trailing_space(s);
    if (n > 0 && s[n - 1] == ')') {
        for (int i = n - 1; i > 0; i--) {
            if (s[i] == '(' && s[i - 1] == ' ') {
                n = i - 1;
                while (n > 0 && s[n - 1] == ' ') {
                    n--;
                }
                break;
            }
        }
    }
    return n;
}

// T235 5 / review 2026-11-28: the full list of T235 stored "576p (50 Hz)" and "480p (60 Hz)"; the one row "576p / 480p" holds both now.
static bool res_alias(const char *s, int n)
{
    return (n == 4 && (!strncasecmp(s, "576p", 4) || !strncasecmp(s, "480p", 4)));
}

static bool res_both(const char *s, int n)
{
    return n == 11 && !strncasecmp(s, "576p / 480p", 11);
}

bool cfgfile_label_head_equal(const char *a, const char *b)
{
    a = skip_space(a);
    b = skip_space(b);
    int la = head_len(a), lb = head_len(b);
    if (la > 0 && la == lb && strncasecmp(a, b, la) == 0) {
        return true;
    }
    return la > 0 && lb > 0 && (res_alias(a, la) || res_alias(b, lb)) && (res_alias(a, la) ? res_both(b, lb) : res_both(a, la));
}

int cfgfile_parse(const char *text, int len, cfg_item_cb item, void *user)
{
    char line[256], store[64];
    int n = 0, p = 0;
    bool in_store = false;
    while (p < len) {
        int l = 0;
        bool too_long = false;
        while (p < len && text[p] != '\n') {
            if (text[p] != '\r') {
                if (l < (int)sizeof(line) - 1) {
                    line[l++] = text[p];
                } else {
                    too_long = true;
                }
            }
            p++;
        }
        if (p < len) {
            p++;                                   // the newline
        }
        line[l] = 0;
        if (too_long || line[0] == '#' || line[0] == ';' || !line[0]) {
            continue;
        }
        if (line[0] == '[') {
            char *e = strchr(line, ']');
            in_store = false;
            if (e) {
                *e = 0;
                if ((int)strlen(line + 1) < (int)sizeof(store)) {
                    strcpy(store, line + 1);
                    in_store = true;
                }
            }
            continue;
        }
        if (!in_store) {
            continue;
        }
        char *eq = strchr(line, '=');
        if (!eq) {
            continue;
        }
        *eq = 0;
        const char *key = skip_space(line);
        line[len_without_trailing_space(line)] = 0;        // "Item = value" finds the same item as "Item=value" (Gideon's reader)
        const char *v = skip_space(eq + 1);
        int vl = len_without_trailing_space(v);
        char val[200];
        if (vl >= (int)sizeof(val)) {
            continue;
        }
        memcpy(val, v, vl);
        val[vl] = 0;
        item(user, store, key, val);
        n++;
    }
    return n;
}

static bool put(char *out, int max, int *pos, const char *s)
{
    int l = (int)strlen(s);
    if (*pos + l >= max) {
        return false;
    }
    memcpy(out + *pos, s, l + 1);
    *pos += l;
    return true;
}

bool cfgfile_begin(char *out, int max, int *pos, const char *store)
{
    return put(out, max, pos, "[") && put(out, max, pos, store) && put(out, max, pos, "]\n");
}

bool cfgfile_item(char *out, int max, int *pos, const char *key, const char *value)
{
    return put(out, max, pos, key) && put(out, max, pos, "=") && put(out, max, pos, value) && put(out, max, pos, "\n");
}

bool cfgfile_end(char *out, int max, int *pos)
{
    return put(out, max, pos, "\n");
}

// T299 D15: the section of a whole file (moved here from hostcfg.cc, unchanged, so the host and the updater find it alike)
bool cfgfile_section(const char *t, int len, const char *name, int *start, int *end)
{
    int p = 0;
    bool in = false;
    while (p < len) {
        int e = p;
        while (e < len && t[e] != '\n') {
            e++;
        }
        int next = (e < len) ? e + 1 : e;
        if (t[p] == '[') {
            if (in) {
                *end = p;
                return true;
            }
            char head[96];
            int l = e - p;
            while (l > 0 && (t[p + l - 1] == '\r' || t[p + l - 1] == ' ')) {
                l--;
            }
            if (l >= 2 && l < (int)sizeof(head) && t[p + l - 1] == ']') {
                memcpy(head, t + p + 1, l - 2);
                head[l - 2] = 0;
                if (!strcasecmp(head, name)) {
                    *start = p;
                    in = true;
                }
            }
        }
        p = next;
    }
    if (in) {
        *end = len;
    }
    return in;
}

// text[a..b) is replaced by the n bytes of s; false when the result and its 0 would not fit max
static bool splice(char *text, int *len, int max, int a, int b, const char *s, int n)
{
    if (*len - (b - a) + n >= max) {
        return false;
    }
    memmove(text + a + n, text + b, *len - b);
    memcpy(text + a, s, n);
    *len += n - (b - a);
    text[*len] = 0;
    return true;
}

bool cfgfile_set(char *text, int *len, int max, const char *store, const char *key, const char *value)
{
    char line[200];
    int n = 0;
    if (!cfgfile_item(line, (int)sizeof(line), &n, key, value)) {
        return false;                                              // "key=value\n"
    }
    int a, b;
    if (!cfgfile_section(text, *len, store, &a, &b)) {
        char sec[260];
        int m = 0;
        if (*len > 0 && text[*len - 1] != '\n' && !put(sec, (int)sizeof(sec), &m, "\n")) {
            return false;
        }
        if (!cfgfile_begin(sec, (int)sizeof(sec), &m, store) || !put(sec, (int)sizeof(sec), &m, line) || !cfgfile_end(sec, (int)sizeof(sec), &m)) {
            return false;
        }
        return splice(text, len, max, *len, *len, sec, m);
    }
    int p = a, after = -1;                                         // after: the byte after the section's last item line (the header's, while it has none)
    while (p < b) {
        int e = p;
        while (e < b && text[e] != '\n') {
            e++;
        }
        int next = (e < b) ? e + 1 : e;
        if (p == a) {
            after = next;                                          // the header line
        } else {
            const char *s = skip_space(text + p);
            const char *eq = (const char *)memchr(s, '=', e - (int)(s - text));
            if (eq && *s != '#' && *s != ';') {
                int kl = (int)(eq - s);
                while (kl > 0 && (s[kl - 1] == ' ' || s[kl - 1] == '\t')) {
                    kl--;
                }
                if (kl == (int)strlen(key) && !strncasecmp(s, key, kl)) {
                    int le = e > p && text[e - 1] == '\r' ? e - 1 : e;
                    return splice(text, len, max, p, le, line, n - 1);   // the line without its newline: the old one's stays
                }
                after = next;
            }
        }
        p = next;
    }
    if (after > 0 && after <= *len && text[after - 1] != '\n') {
        char nl[220] = "\n";
        memcpy(nl + 1, line, n + 1);
        return splice(text, len, max, after, after, nl, n + 1);   // the section's last line had no newline (the end of the file)
    }
    return splice(text, len, max, after, after, line, n);
}
