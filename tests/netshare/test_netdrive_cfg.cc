// T352 D3, D4: the two files of the network drives (netdrive_cfg.cc): the settings file has no password in it, the password file is the only place, a drive is read only until
// writing is turned on, a bad block is skipped, every character of a password survives, and the text of the settings never carries the word of a password.
#include "netdrive_cfg.h"
#include <stdio.h>
#include <string.h>

static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

int main()
{
    NetDriveCfg d[3]; memset(d, 0, sizeof(d));
    snprintf(d[0].c.name, 24, "NAS"); d[0].c.type = netshare::TYPE_NFS; snprintf(d[0].c.server, 64, "nas.local"); snprintf(d[0].c.path, 128, "/volume1/roms");
    d[0].c.read_only = true; d[0].connect_at_start = true; d[0].c.uid = 1026; d[0].c.gid = 100;
    snprintf(d[1].c.name, 24, "Win PC"); d[1].c.type = netshare::TYPE_SMB; snprintf(d[1].c.server, 64, "192.168.1.5"); snprintf(d[1].c.path, 128, "share/games");
    snprintf(d[1].c.user, 48, "alex"); snprintf(d[1].c.domain, 32, "HOME"); snprintf(d[1].c.password, 48, "p\xc3\xa4ss=w\tord\"'[x]#\\");   // umlaut, '=', tab, quotes, brackets, hash
    d[1].c.read_only = false; d[1].has_password = true;
    char cfg[2048], pw[512];
    CHECK(ndcfg_format_cfg(d, 2, cfg, sizeof(cfg)) && ndcfg_format_pw(d, 2, pw, sizeof(pw)));
    CHECK(!strstr(cfg, "ss=w") && !strstr(cfg, "\xc3\xa4"));      // no byte of the password in the settings file
    CHECK(strstr(cfg, "password=set") && strstr(cfg, "password=none"));
    CHECK(!strstr(pw, "NAS") && strstr(pw, "Win PC\t"));                                       // a drive without a password has no line
    CHECK(!strstr(pw, "ss=w"));                                                                 // and the file does not hold it in clear either
    NetDriveCfg r[4];
    int n = ndcfg_parse(cfg, pw, r, 4);
    CHECK(n == 2);
    CHECK(!strcmp(r[0].c.name, "NAS") && r[0].c.type == netshare::TYPE_NFS && r[0].c.read_only && r[0].connect_at_start && r[0].c.uid == 1026 && r[0].c.gid == 100 && !r[0].has_password);
    CHECK(!strcmp(r[1].c.name, "Win PC") && r[1].c.type == netshare::TYPE_SMB && !r[1].c.read_only && !strcmp(r[1].c.domain, "HOME") && !strcmp(r[1].c.path, "share/games"));
    CHECK(r[1].has_password && !strcmp(r[1].c.password, d[1].c.password));
    // the settings file alone: the drive is there, its password is not
    n = ndcfg_parse(cfg, 0, r, 4);
    CHECK(n == 2 && r[1].has_password && r[1].c.password[0] == 0);
    // D4: a block that says nothing about its mode is read only; only "mode=rw" turns writing on
    n = ndcfg_parse("[A]\ntype=nfs\nserver=s\npath=/p\n[B]\ntype=nfs\nmode=RW\n[C]\ntype=nfs\nmode=readwrite\n", 0, r, 4);
    CHECK(n == 3 && r[0].c.read_only && !r[1].c.read_only && r[2].c.read_only);
    // a block without a kind, a name twice, a name with a slash: skipped
    n = ndcfg_parse("[A]\nserver=s\n[B]\ntype=smb\n[b]\ntype=nfs\n[x/y]\ntype=nfs\n[]\ntype=nfs\n", 0, r, 4);
    CHECK(n == 1 && !strcmp(r[0].c.name, "B"));
    // a full table stops at max
    n = ndcfg_parse("[A]\ntype=nfs\n[B]\ntype=nfs\n[C]\ntype=nfs\n", 0, r, 2);
    CHECK(n == 2);
    // the password text of a name that is not in the list is ignored; a broken hex is dropped
    n = ndcfg_parse("[A]\ntype=nfs\npassword=set\n", "Z\t70\nA\tzz\n", r, 4);
    CHECK(n == 1 && r[0].c.password[0] == 0);
    // a buffer that is too small is an error, not a cut file
    char tiny[40];
    CHECK(!ndcfg_format_cfg(d, 2, tiny, sizeof(tiny)));
    // T352 F11: the names of a drive that the file system's root already knows or that no path can carry, and what still goes through
    const char *bad[] = { "SD", "sd", "Flash", "FLASH", "Temp", "temp", "USB", "usb", "USB0", "usb1", "USB12", "", ".", "..", ".hidden", "a/b", "a\\b", "a:b", "a*", "a?", "a[1]", "a\tb", "a\x7f" };
    for (const char *b : bad) {
        CHECK(!ndcfg_name_ok(b));
    }
    const char *good[] = { "NAS", "Win PC", "USBx", "USB-2", "SDcard", "Flashy", "Temp1", "a.b", "nfsd", "smbro" };
    for (const char *g : good) {
        CHECK(ndcfg_name_ok(g));
    }
    // the settings file is read by the same rule: a block of a refused name is skipped, the others stay
    n = ndcfg_parse("[SD]\ntype=nfs\n[USB1]\ntype=nfs\n[flash]\ntype=smb\n[..]\ntype=nfs\n[a:b]\ntype=nfs\n[a*]\ntype=nfs\n[.x]\ntype=nfs\n[Fine]\ntype=smb\n", 0, r, 8);
    CHECK(n == 1 && !strcmp(r[0].c.name, "Fine"));
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
