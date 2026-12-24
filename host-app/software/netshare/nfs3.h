// T352: an NFS version 3 client over TCP (RFC 1813, RFC 5531 ONC RPC, RFC 1813 appendix I MOUNT v3), written for this host: AUTH_UNIX, portmapper, a source port below 1024,
// FILE_SYNC writes, READDIRPLUS. About 700 lines instead of libnfs (see docs/specs/T352 section 5.1: libnfs is 170 to 200 KB and needs poll/epoll).
#ifndef NS_NFS3_H
#define NS_NFS3_H
#include "netshare.h"
namespace netshare {
Backend *nfs3_new(const Config &cfg);
void nfs3_delete(Backend *b);
}
#endif
