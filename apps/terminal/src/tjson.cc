#include "tjson.h"
#include <string.h>

int json_count(const char *s)
{
    int n = 2;
    for (; *s; s++) {
        n += *s == ',' || *s == '[' || *s == '{';
    }
    return n;                    // a value is the text itself or follows a [ { or , : empty containers count one too many
}

namespace {

struct P {
    char *s;
    J *nodes;
    int n, max, depth;

    void blank() { while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++; }

    static int hex(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
    int four()
    {
        int u = 0;
        for (int i = 0; i < 4; i++) {
            const int h = hex(s[1 + i]);
            if (h < 0) return -1;
            u = u * 16 + h;
        }
        s += 4;
        return u;
    }
    // from the opening quote; the unescaped text stands where the quoted one stood (it is never longer)
    const char *text()
    {
        char *o = ++s, *from = o;
        for (; *s && *s != '"'; s++) {
            if (*s != '\\') {
                *o++ = *s;
                continue;
            }
            const char e = *++s;
            if (!e) return 0;
            if (e == 'n') *o++ = '\n';
            else if (e == 't') *o++ = '\t';
            else if (e == 'r' || e == 'b' || e == 'f') *o++ = ' ';
            else if (e == 'u') {
                int u = four();
                if (u < 0) return 0;
                if (u >= 0xD800 && u < 0xDC00 && s[1] == '\\' && s[2] == 'u') {
                    s += 2;
                    const int l = four();
                    if (l < 0) return 0;
                    u = 0x10000 + ((u - 0xD800) << 10) + (l - 0xDC00);
                }
                if (u < 0x80) {
                    *o++ = (char)(u ? u : '?');
                } else if (u < 0x800) {
                    *o++ = (char)(0xC0 | (u >> 6));
                    *o++ = (char)(0x80 | (u & 63));
                } else if (u < 0x10000) {
                    *o++ = (char)(0xE0 | (u >> 12));
                    *o++ = (char)(0x80 | ((u >> 6) & 63));
                    *o++ = (char)(0x80 | (u & 63));
                } else {
                    *o++ = (char)(0xF0 | (u >> 18));
                    *o++ = (char)(0x80 | ((u >> 12) & 63));
                    *o++ = (char)(0x80 | ((u >> 6) & 63));
                    *o++ = (char)(0x80 | (u & 63));
                }
            } else {
                *o++ = e;
            }
        }
        if (*s != '"') return 0;
        s++;
        *o = 0;
        return from;
    }
    J *value()
    {
        blank();
        if (n >= max || depth > 12) return 0;
        J *v = &nodes[n++];
        v->type = J_NULL;
        v->key = v->str = "";
        v->num = 0;
        v->child = v->next = 0;
        if (*s == '"') {
            v->type = J_STR;
            v->str = text();
            return v->str ? v : 0;
        }
        if (*s == '{' || *s == '[') {
            const bool obj = *s == '{';
            const char close = obj ? '}' : ']';
            v->type = obj ? J_OBJ : J_ARR;
            s++;
            depth++;
            J **tail = &v->child;
            blank();
            while (*s != close) {
                const char *key = "";
                if (obj) {
                    blank();
                    if (*s != '"' || !(key = text())) return 0;
                    blank();
                    if (*s++ != ':') return 0;
                }
                J *c = value();
                if (!c) return 0;
                c->key = key;
                *tail = c;
                tail = &c->next;
                blank();
                if (*s == ',') s++;
                else if (*s != close) return 0;
                blank();
            }
            s++;
            depth--;
            return v;
        }
        if (!strncmp(s, "true", 4)) { v->type = J_BOOL; v->num = 1; s += 4; return v; }
        if (!strncmp(s, "false", 5)) { v->type = J_BOOL; s += 5; return v; }
        if (!strncmp(s, "null", 4)) { s += 4; return v; }
        const bool neg = *s == '-';
        if (neg) s++;
        if (*s < '0' || *s > '9') return 0;
        v->type = J_NUM;
        while (*s >= '0' && *s <= '9') v->num = v->num * 10 + (*s++ - '0');
        while (*s == '.' || *s == 'e' || *s == 'E' || *s == '+' || *s == '-' || (*s >= '0' && *s <= '9')) s++;
        if (neg) v->num = -v->num;
        return v;
    }
};

}

J *json_parse(char *text, J *nodes, int max)
{
    P p = { text, nodes, 0, max, 0 };
    return p.value();
}

const J *json_get(const J *v, const char *key)
{
    for (const J *c = v && v->type == J_OBJ ? v->child : 0; c; c = c->next) {
        if (!strcmp(c->key, key)) return c;
    }
    return 0;
}
const char *json_str(const J *v, const char *key)
{
    const J *m = json_get(v, key);
    return m && m->type == J_STR ? m->str : "";
}
int64_t json_num(const J *v, const char *key)
{
    const J *m = json_get(v, key);
    return m && m->type == J_NUM ? m->num : 0;
}
bool json_true(const J *v, const char *key)
{
    const J *m = json_get(v, key);
    return m && m->type == J_BOOL && m->num;
}
const J *json_first(const J *v, const char *key)
{
    const J *m = json_get(v, key);
    return m && m->type == J_ARR ? m->child : 0;
}
