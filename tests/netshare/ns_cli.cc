// T352: a command line over the Share and a real backend, built for Linux x86 for the container runs (tests/netshare/run_containers.sh).
//   ns_cli <nfs|smb> <server> <path> <user> <password> <command> [args]
//   commands: connect | ls <dir> | cat <remote> (md5 and size) | put <local> <remote> | get <remote> <local> | rm <remote> | mv <a> <b> | mkdir <d> | df | bench <remote> <MB>
#include "netshare.h"
#include "netshare_posix.h"
#include "nfs3.h"
#ifdef NS_HAVE_SMB
#include "smb2_backend.h"
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
using namespace netshare;

static uint32_t crc_tab[256];
static uint32_t crc32_upd(uint32_t c, const uint8_t *p, size_t n)
{
    if (!crc_tab[1]) for (uint32_t i = 0; i < 256; i++) { uint32_t x = i; for (int k = 0; k < 8; k++) x = x & 1 ? 0xEDB88320u ^ (x >> 1) : x >> 1; crc_tab[i] = x; }
    c = ~c;
    while (n--) c = crc_tab[(c ^ *p++) & 0xff] ^ (c >> 8);
    return ~c;
}

int main(int argc, char **argv)
{
    if (argc < 7) { fprintf(stderr, "usage: ns_cli nfs|smb server path user password command [args]\n"); return 2; }
    Config c; memset(&c, 0, sizeof(c));
    snprintf(c.name, sizeof(c.name), "T");
    c.type = !strcmp(argv[1], "nfs") ? TYPE_NFS : TYPE_SMB;
    snprintf(c.server, sizeof(c.server), "%s", argv[2]); snprintf(c.path, sizeof(c.path), "%s", argv[3]);
    snprintf(c.user, sizeof(c.user), "%s", argv[4]); snprintf(c.password, sizeof(c.password), "%s", argv[5]);
    c.op_ms = getenv("NS_OP_MS") ? atoi(getenv("NS_OP_MS")) : 15000; c.net_ms = 5000;
    if (getenv("NS_UID")) c.uid = atoi(getenv("NS_UID"));
    if (getenv("NS_GID")) c.gid = atoi(getenv("NS_GID"));
    Backend *b = 0;
    if (c.type == TYPE_NFS) b = nfs3_new(c);
#ifdef NS_HAVE_SMB
    else b = smb2_new(c);
#endif
    if (!b) { fprintf(stderr, "backend not built\n"); return 2; }
    Share s(b, posix_os(), c);
    const char *cmd = argv[6];
    Status st = s.connect();
    if (!strcmp(cmd, "connect")) { printf("%s\n", status_text(st)); return st == ST_OK ? 0 : 1; }
    if (st != ST_OK) { printf("connect: %s\n", status_text(st)); return 1; }
    if (!strcmp(cmd, "ls")) {
        std::vector<Entry> e(100000); int n = 0;
        st = s.list(argv[7], e.data(), 100000, &n);
        if (st != ST_OK) { printf("ls: %s\n", status_text(st)); return 1; }
        for (int i = 0; i < n; i++) printf("%c %12llu %s\n", e[i].dir ? 'd' : '-', (unsigned long long)e[i].size, e[i].name);
        printf("%d entries\n", n);
    } else if (!strcmp(cmd, "cat")) {
        File *f; st = s.open(argv[7], false, false, false, &f); if (st != ST_OK) { printf("open: %s\n", status_text(st)); return 1; }
        std::vector<uint8_t> buf(1 << 20); uint64_t off = 0; uint32_t crc = 0; uint32_t t0 = posix_os()->now_ms();
        for (;;) { uint32_t g; st = f->read(off, buf.data(), buf.size(), &g); if (st != ST_OK) { printf("read: %s\n", status_text(st)); return 1; } if (!g) break; crc = crc32_upd(crc, buf.data(), g); off += g; }
        uint32_t ms = posix_os()->now_ms() - t0; f->close();
        printf("size %llu crc32 %08x %u ms %.2f MB/s\n", (unsigned long long)off, crc, ms, ms ? off / 1048.576 / ms : 0.0);
    } else if (!strcmp(cmd, "get") || !strcmp(cmd, "put")) {
        bool put = !strcmp(cmd, "put");
        FILE *fp = fopen(put ? argv[7] : argv[8], put ? "rb" : "wb"); if (!fp) { perror("local"); return 1; }
        File *f; st = s.open(put ? argv[8] : argv[7], put, put, put, &f); if (st != ST_OK) { printf("open: %s\n", status_text(st)); return 1; }
        std::vector<uint8_t> buf(1 << 18); uint64_t off = 0; uint32_t crc = 0; uint32_t t0 = posix_os()->now_ms();
        for (;;) {
            uint32_t g;
            if (put) { g = (uint32_t)fread(buf.data(), 1, buf.size(), fp); if (!g) break; st = f->write(off, buf.data(), g); }
            else { st = f->read(off, buf.data(), buf.size(), &g); if (st == ST_OK) { if (!g) break; fwrite(buf.data(), 1, g, fp); } }
            if (st != ST_OK) { printf("%s: %s\n", cmd, status_text(st)); return 1; }
            crc = crc32_upd(crc, buf.data(), g); off += g;
        }
        st = f->close(); fclose(fp); uint32_t ms = posix_os()->now_ms() - t0;
        if (st != ST_OK) { printf("close: %s\n", status_text(st)); return 1; }
        printf("size %llu crc32 %08x %u ms %.2f MB/s\n", (unsigned long long)off, crc, ms, ms ? off / 1048.576 / ms : 0.0);
    } else if (!strcmp(cmd, "rm")) { st = s.remove(argv[7]); printf("rm: %s\n", st == ST_OK ? "ok" : status_text(st)); return st != ST_OK;
    } else if (!strcmp(cmd, "mv")) { st = s.rename(argv[7], argv[8]); printf("mv: %s\n", st == ST_OK ? "ok" : status_text(st)); return st != ST_OK;
    } else if (!strcmp(cmd, "mkdir")) { st = s.mkdir(argv[7]); printf("mkdir: %s\n", st == ST_OK ? "ok" : status_text(st)); return st != ST_OK;
    } else if (!strcmp(cmd, "df")) { uint64_t t, a; st = s.statfs(&t, &a); printf("df: %s total %llu avail %llu\n", st == ST_OK ? "ok" : status_text(st), (unsigned long long)t, (unsigned long long)a); return st != ST_OK;
    } else { fprintf(stderr, "unknown command\n"); return 2; }
    return 0;
}
