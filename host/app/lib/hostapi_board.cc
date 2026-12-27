// The board's side of the host's UI service (hostdomain.h): FreeRTOS critical sections, the UI task's identity, the network tasks' sleep, material for the token,
// and the token file (setloc.h SETF_API_TOKEN, T192.1 Q2).
#include "hostdomain.h"
#include "hostfs.h"
#include "setloc.h"
#include "handover.h"
#include <stdio.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "itu.h"

namespace {


TaskHandle_t g_ui_task;

void b_lock(void) { portENTER_CRITICAL(); }
void b_unlock(void) { portEXIT_CRITICAL(); }
bool b_on_ui(void) { return xTaskGetCurrentTaskHandle() == g_ui_task; }
void b_sleep(int ms) { TickType_t t = pdMS_TO_TICKS(ms); vTaskDelay(t ? t : 1); }
uint32_t b_now(void) { return xTaskGetTickCount() * portTICK_PERIOD_MS; }

// T192.1 Q3: the timer against the tick: the ticks do not line up with the 16 bit ms timer, so the low bits carry jitter. No true randomness (T192.1 §5).
int b_entropy(uint8_t *out, int n)
{
    int o = 0;
    for (int i = 0; i < 16 && o + 4 <= n; i++) {
        uint32_t v = ((uint32_t)getMsTimer() << 16) ^ (uint32_t)xTaskGetTickCount() ^ ((uint32_t)i * 40503u) ^ (uint32_t)(uintptr_t)out;
        memcpy(out + o, &v, 4);
        o += 4;
        vTaskDelay(1);
    }
    return o;
}

int b_load(char *buf, int cap)
{
    const char *p = setloc_cpath(SETF_API_TOKEN);
    const int n = hostfs_load(p, buf, cap);
    FoStat st;
    return n < 0 && hostfs_fo()->stat(p, &st) ? UIC_FILE_BAD : n;       // there but not readable now: no new token is made over it
}
bool b_save(const char *buf, int n) { const SetPath p(SETF_API_TOKEN); return hostfs_save(p.dir, p.name, buf, n); }
bool b_remove(void) { return hostfs_fo()->remove(setloc_cpath(SETF_API_TOKEN)); }

}

const HostApiPlatform *hostapi_board_platform()
{
    g_ui_task = xTaskGetCurrentTaskHandle();          // called by the UI task
    static const HostApiPlatform p = { b_lock, b_unlock, b_on_ui, b_sleep, b_entropy, b_now, b_load, b_save, b_remove };
    return &p;
}

void hostapi_token_from_core(void)
{
    char t[HANDOVER_TOKEN_LEN + 2], have[80];
    if (!handover_token_take((void *)HANDOVER_ADDR, t)) {
        return;
    }
    const int got = setloc_medium() == SETM_FLASH || setloc_state() == SETS_THERE ? b_load(have, sizeof(have)) : 0;
    const bool none = got == -1 || (got >= 0 && (setloc_medium() == SETM_FLASH || setloc_state() == SETS_THERE) && !handover_token_text_ok(have, got) && b_remove());   // a file without a token in it is none
    t[HANDOVER_TOKEN_LEN] = '\n';
    printf("[host] a core made the board's access token: %s\n", !none ? "not needed, there is one" : b_save(t, HANDOVER_TOKEN_LEN + 1) ? "stored" : "could not be stored");
}
