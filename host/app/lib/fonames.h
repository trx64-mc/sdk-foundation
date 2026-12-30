// A set of file names of one folder (T393): the File Browser's marks, the list a copy, move or delete takes along, and what such a job left out. Sorted, so that a
// row asks fast in a long folder. Header only: the navigation state, the job and their benches link nothing more.
#ifndef HOST_FONAMES_H
#define HOST_FONAMES_H

#include <stdlib.h>
#include <string.h>

class FoNames {
public:
    FoNames() : v(0), n(0), cap(0) { }
    ~FoNames() { clear(); free(v); }
    int count(void) const { return n; }
    const char *at(int i) const { return v[i]; }
    bool has(const char *name) const
    {
        const int i = find(name);
        return i < n && !strcmp(v[i], name);
    }
    bool add(const char *name)                  // false: no memory
    {
        const int i = find(name);
        if (i < n && !strcmp(v[i], name)) {
            return true;
        }
        if (n == cap) {
            const int c = cap ? cap * 2 : 16;
            char **w = (char **)realloc(v, (size_t)c * sizeof(*v));
            if (!w) {
                return false;
            }
            v = w;
            cap = c;
        }
        char *s = strdup(name);
        if (!s) {
            return false;
        }
        memmove(v + i + 1, v + i, (size_t)(n - i) * sizeof(*v));
        v[i] = s;
        n++;
        return true;
    }
    void remove(const char *name)
    {
        const int i = find(name);
        if (i < n && !strcmp(v[i], name)) {
            free(v[i]);
            memmove(v + i, v + i + 1, (size_t)(n - i - 1) * sizeof(*v));
            n--;
        }
    }
    void clear(void)
    {
        for (int i = 0; i < n; i++) {
            free(v[i]);
        }
        n = 0;
    }
    void set(const FoNames &o)
    {
        if (&o == this) {
            return;
        }
        clear();
        for (int i = 0; i < o.n; i++) {
            add(o.v[i]);
        }
    }

private:
    int find(const char *name) const            // the first entry that is not before `name`
    {
        int a = 0, b = n;
        while (a < b) {
            const int m = (a + b) / 2;
            if (strcmp(v[m], name) < 0) {
                a = m + 1;
            } else {
                b = m;
            }
        }
        return a;
    }
    FoNames(const FoNames &);
    FoNames &operator=(const FoNames &);
    char **v;
    int n, cap;
};

#endif
