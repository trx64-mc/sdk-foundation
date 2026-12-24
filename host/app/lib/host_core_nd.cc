// T352: F8 tab 5 Network drives (host_core_nd.h). The list is a copy the screen reads; the board's table does the rest.
#include "host_core_nd.h"
#include <stdio.h>
#include <string.h>

namespace {
const HcNdAccess *g_a;
HcNdRow g_rows[HC_ND_MAX];
int g_n;
bool g_testing;
char g_test_name[24];

void copy(char *d, int n, const char *s) { snprintf(d, (size_t)n, "%s", s ? s : ""); }
const char *kind_name(int t) { return t == HCND_SMB ? "SMB" : "NFS"; }
}  // namespace

void hc_nd_install(const HcNdAccess *a)
{
    g_a = a;
    g_n = 0;
}

bool hc_nd_available(void) { return g_a && g_a->list && g_a->save; }
const char *hc_nd_unavailable(void) { return "Network drives are not available here."; }

void hc_nd_refresh(void)
{
    g_n = g_a && g_a->list ? g_a->list(g_rows, HC_ND_MAX) : 0;
    if (g_n < 0) {
        g_n = 0;
    }
}

int hc_nd_count(void) { return g_n; }
const HcNdRow *hc_nd_row(int i) { return i >= 0 && i < g_n ? &g_rows[i] : 0; }

void hc_nd_value(const HcNdRow &r, char *out, int n)
{
    const char *st = r.state == HCND_OK ? "Ready" : r.state == HCND_OFFLINE ? "Offline" : "Idle";
    snprintf(out, (size_t)n, "%s\t%s\t%s\t%s", kind_name(r.type), r.server, r.read_only ? "read only" : "read-write", st);
}

void hc_nd_help(const HcNdRow &r, char *out, int n)
{
    if (r.state == HCND_OFFLINE && r.why[0]) {
        snprintf(out, (size_t)n, "%s", r.why);
    } else {
        snprintf(out, (size_t)n, "%s %s%s%s", kind_name(r.type), r.server, r.path[0] == '/' ? "" : "/", r.path);
    }
}

void hc_nd_form_of(int at, HcNdForm *f)
{
    memset(f, 0, sizeof(*f));
    if (at >= 0 && at < g_n) {
        f->row = g_rows[at];
        f->pw_mode = HCND_PW_KEEP;
    } else {
        f->row.type = HCND_SMB;
        f->row.read_only = true;
        f->pw_mode = HCND_PW_NEW;
    }
}

bool hc_nd_save(const HcNdForm &f, int at, char *note, int n)
{
    if (!hc_nd_available()) {
        copy(note, n, hc_nd_unavailable());
        return false;
    }
    char why[120] = "";
    if (!g_a->save(&f, at, why, sizeof(why))) {
        snprintf(note, (size_t)n, "Not saved: %s", why[0] ? why : "the list cannot be written");
        return false;
    }
    hc_nd_refresh();
    snprintf(note, (size_t)n, "%s %s. T tests it.", f.row.name, at < 0 ? "added" : "saved");
    return true;
}

bool hc_nd_remove_ask(int i, char *q, int n)
{
    const HcNdRow *r = hc_nd_row(i);
    if (!r) {
        q[0] = 0;
        return false;
    }
    snprintf(q, (size_t)n, "Remove network drive %s? RETURN = yes, <- = no", r->name);
    return true;
}

bool hc_nd_remove(int i, char *note, int n)
{
    const HcNdRow *r = hc_nd_row(i);
    if (!r || !g_a || !g_a->remove) {
        copy(note, n, "No drive to remove.");
        return false;
    }
    char name[24], why[120] = "";
    copy(name, sizeof(name), r->name);
    if (!g_a->remove(i, why, sizeof(why))) {
        snprintf(note, (size_t)n, "%s not removed: %s", name, why[0] ? why : "the list cannot be written");
        return false;
    }
    hc_nd_refresh();
    snprintf(note, (size_t)n, "%s removed.", name);
    return true;
}

bool hc_nd_test(int i, char *note, int n)
{
    const HcNdRow *r = hc_nd_row(i);
    if (!r || !g_a || !g_a->test_start || !g_a->test_poll) {
        copy(note, n, "No drive to test.");
        return false;
    }
    if (g_testing) {
        copy(note, n, "A test is running.");
        return false;
    }
    HcNdForm f;
    hc_nd_form_of(i, &f);
    if (!g_a->test_start(&f, i)) {
        copy(note, n, "No memory for the test.");
        return false;
    }
    g_testing = true;
    copy(g_test_name, sizeof(g_test_name), r->name);
    snprintf(note, (size_t)n, "Testing %s ...", g_test_name);
    return true;
}

bool hc_nd_testing(void) { return g_testing; }

bool hc_nd_poll(char *note, int n, bool *ok)
{
    if (!g_testing || !g_a || !g_a->test_poll) {
        return false;
    }
    char text[128] = "";
    const int r = g_a->test_poll(text, sizeof(text));
    if (r == 0) {
        return false;
    }
    g_testing = false;
    *ok = r == 1;
    if (r == 1) {
        snprintf(note, (size_t)n, "%s: connected.", g_test_name);
    } else {
        snprintf(note, (size_t)n, "%s: %s", g_test_name, text);
    }
    hc_nd_refresh();
    return true;
}
