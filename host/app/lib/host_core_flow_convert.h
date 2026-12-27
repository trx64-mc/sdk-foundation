// The conversion of a .cfw/.ue2 into a large .cor, as the core runs it (T137 D9; T192.2 P2): the pages are data, the order of the pages and keys is the old
// hostui.cc function's. It reads the firmware file and writes one new file "<medium>/cores/<name>.cor"; it writes no flash.
#ifndef HOST_HOSTCORE_FLOW_CONVERT_H
#define HOST_HOSTCORE_FLOW_CONVERT_H

#include "host_core_flow.h"
#include "host_core_job.h"
#include "fileops.h"

// What the conversion needs beyond HcFlowEnv: the icon of the firmware (2048 bytes, the screen's side knows where it comes from) and the block buffer.
struct HcConvertEnv {
    const HcFlowEnv *base;
    const uint8_t *(*icon)(void *ctx, const char *path, const char *name);
    uint8_t *(*buf)(void *ctx, uint32_t *len);
    void *ctx;
};

// A job that writes one file: the convert job (.cor) and the patch job (.txp, host_core_flow_patch.cc) both answer hc_convert_dst().
class HcDstJob : public HcJob {
public:
    explicit HcDstJob(const HcFlowEnv &e) : HcJob(e) { dst[0] = 0; }
    const char *dst_path() const { return dst; }
protected:
    char dst[FO_PATH_MAX];
};

// P on a .ue2/.cfw: a firmware with a bitstream is packaged as a .cor, a file with an application only becomes a .txp (T292 P2); hc_convert_job picks the job.
// The jobs are stepped by the caller (host_core_job.h), which deletes them. hc_convert_run is the same blocking, on the calling task:
// true: the .cor (or .txp) was written and checked; its path is in dst_out (n >= FO_PATH_MAX). Every refusal is a page of its own and returns false.
bool hc_convert_run(const HcConvertEnv &env, const char *path, char *dst_out, int n);
class HcJob;
HcJob *hc_convert_job(const HcConvertEnv &env, const char *path);     // the .cor job, or the .txp job for a file with no bitstream
HcJob *hc_patch_job(const HcFlowEnv &env, const char *path);          // the .txp job (host_core_flow_patch.cc)
bool hc_patch_file(const HcFlowEnv &env, const char *path);           // true: the file holds an application and no bitstream (the patch job's)
const char *hc_convert_dst(const HcJob *finished_job);                // the .cor (or .txp) a finished convert job wrote (its path)
// T374: the same conversion without a page and without a question, for F5 (RcEnv::fw_make): `fw` becomes the .cor `cor`, a file of that name is replaced once the new one is written
// and read back. cb: the bytes done of all three passes; non-zero cancels. An RcResult (regclient.h), why says more. The icon and the buffer are those of hc_convert_bind's environment.
int hc_convert_quiet(const char *fw, const char *cor, int (*cb)(void *ctx, uint32_t done, uint32_t total), void *ctx, char *why, int whylen);
void hc_convert_bind(const HcConvertEnv *env);
int hc_convert_runs(void);                  // conversions started (the bench's counter)
const char *hc_convert_why(void);           // the first line of the last refusal or failure (the bench reads it)

namespace hcf {
// A page that says no, before anything is packaged (also the inspection's refusal): amber, the reason, then "Nothing was packaged."
void cv_refuse_draw(const HcFlowEnv &e, const char *title, const char *l0, const char *l1);     // the same page without the wait
}

#endif
