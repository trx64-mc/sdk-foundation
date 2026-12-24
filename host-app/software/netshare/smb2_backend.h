// T352: the SMB2/3 back end over libsmb2 (vendor/libsmb2, LGPL-2.1+). NTLMv2, signing and encryption are libsmb2's.
#ifndef NS_SMB2_BACKEND_H
#define NS_SMB2_BACKEND_H
#include "netshare.h"
namespace netshare {
Backend *smb2_new(const Config &cfg);
}
#endif
