// The board's side of the host's UI service (hostdomain.h): FreeRTOS critical sections, the UI task's identity, the network tasks' sleep, material for the access key,
// and its file (setloc.h SETF_API_TOKEN, T360 D17).
#include "hostdomain.h"
#include "hostfs.h"
#include "keyfile.h"
#include "trng.h"
#include "boardinfo.h"
#include "setloc.h"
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

// What a new access key is made of (T360 D17). The host gateware's true random generator (trng.h) gives 32 bytes: that is the key's worth. Where it does not answer (the emulator; a failed health
// test) the board's two chip IDs take its place: nobody on the network sees them, but they are fixed, so such a key rests on them and on the moment it was made. The timer samples are mixed in
// either way and count for nothing.
int b_entropy(uint8_t *out, int n)
{
    int o = 0;
    if (n >= 32) {
        if (trng_read(out, 32) != 32) {
            BoardRaw r;
            memset(&r, 0, sizeof(r));
            boardinfo_read(&r);
            memset(out, 0, 32);
            memcpy(out, r.serial, 8);
            memcpy(out + 8, r.dna, 8);
        }
        o = 32;
    }
    for (int i = 0; i < 16 && o + 4 <= n; i++) {
        uint32_t v = ((uint32_t)getMsTimer() << 16) ^ (uint32_t)xTaskGetTickCount();
        memcpy(out + o, &v, 4);
        o += 4;
        vTaskDelay(1);
    }
    return o;
}

// keyfile.h: a new key never destroys the old one before it is safe; "no file" is said only when the folder answers and does not have it.
int b_load(char *buf, int cap)
{
    const SetPath p(SETF_API_TOKEN), q(SETF_API_TOKEN_NEW);
    return keyfile_load(hostfs_fo(), p.path, q.path, buf, cap, setloc_file_ready(SETF_API_TOKEN));
}
bool b_save(const char *buf, int n)
{
    const SetPath p(SETF_API_TOKEN), q(SETF_API_TOKEN_NEW);
    return setloc_file_ready(SETF_API_TOKEN) && keyfile_save(hostfs_fo(), p.path, q.path, buf, n);
}

}

const HostApiPlatform *hostapi_board_platform()
{
    g_ui_task = xTaskGetCurrentTaskHandle();          // called by the UI task
    static const HostApiPlatform p = { b_lock, b_unlock, b_on_ui, b_sleep, b_entropy, b_now, b_load, b_save };
    return &p;
}
