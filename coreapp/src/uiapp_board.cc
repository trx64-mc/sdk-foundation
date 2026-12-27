// The board's side of the UI adapter (uiapp.cc): FreeRTOS critical sections, the menu task's identity, the network tasks' sleep, token material.
#include "uiapp.h"
#include <string.h>
#include <stdio.h>
#include "FreeRTOS.h"
#include "task.h"
#include "itu.h"
#include "ui.h"
#include "trxview.h"
#include "filemanager.h"
#include "handover.h"
#include "file_info.h"

namespace {

TaskHandle_t g_ui_task;

void b_lock(void) { portENTER_CRITICAL(); }
void b_unlock(void) { portEXIT_CRITICAL(); }
bool b_on_ui(void) { return xTaskGetCurrentTaskHandle() == g_ui_task; }
void b_sleep(int ms) { TickType_t t = pdMS_TO_TICKS(ms); vTaskDelay(t ? t : 1); }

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

void b_body(void *f)
{
    ((void (*)(void))f)();
    vTaskDelete(NULL);
}
bool b_background(const char *name, void (*body)(void))
{
    return xTaskCreate(b_body, name, 4 * configMINIMAL_STACK_SIZE, (void *)body, tskIDLE_PRIORITY + 1, NULL) == pdPASS;
}

// #519: the token file is a secret of the settings block (setloc_secrets.h): FTP, the browser and a library cannot open it, the base does.
int b_token_load(const char *path, char *buf, int cap)
{
    FileManager *fm = FileManager::getFileManager();
    File *f = NULL;
    if (fm->fopen_private(path, FA_READ, &f) != FR_OK || !f) {
        FileInfo info(INFO_SIZE);
        return fm->fstat_private(path, info) == FR_OK ? UIC_FILE_BAD : -1;
    }
    uint32_t got = 0;
    const FRESULT r = f->read(buf, (uint32_t)cap, &got);
    fm->fclose(f);
    return r == FR_OK ? (int)got : UIC_FILE_BAD;
}
bool b_token_save(const char *path, const char *dir, const char *buf, int n)
{
    FileManager *fm = FileManager::getFileManager();
    fm->create_dir(dir);
    File *f = NULL;
    if (fm->fopen_private(path, FA_WRITE | FA_CREATE_NEW, &f) != FR_OK || !f) {      // never over a token that is there; a file that reads well and holds none (empty, damaged) goes
        char have[80];
        const int got = b_token_load(path, have, sizeof(have));
        if (got < 0 || handover_token_text_ok(have, got) || fm->delete_private(path) != FR_OK) {
            return false;
        }
        f = NULL;
        if (fm->fopen_private(path, FA_WRITE | FA_CREATE_NEW, &f) != FR_OK || !f) {
            return false;
        }
    }
    uint32_t wr = 0;
    bool ok = f->write(buf, (uint32_t)n, &wr) == FR_OK && (int)wr == n;
    ok = fm->fclose(f) == FR_OK && ok;
    if (!ok) {
        fm->delete_private(path);
    }
    return ok;
}

void b_shell(MenuCtl *m, UiShell *out)
{
    TrxShellInfo si;
    ui_shell_info_now(&si, m);
    snprintf(out->activity, sizeof(out->activity), "%s", si.activity ? si.activity : "");
    snprintf(out->footer_left, sizeof(out->footer_left), "%s", si.footer_left ? si.footer_left : "");
    out->nchips = si.nchips < 8 ? si.nchips : 8;
    for (int i = 0; i < out->nchips; i++) {
        snprintf(out->chips[i], sizeof(out->chips[i]), "%s", si.chips[i].label ? si.chips[i].label : "");
    }
}

}

const UiAppPlatform *uiapp_board_platform()
{
    g_ui_task = xTaskGetCurrentTaskHandle();          // called by the menu task, from uiapp_init's caller
    static const UiAppPlatform p = { b_lock, b_unlock, b_on_ui, b_sleep, b_entropy, b_shell, b_background, b_token_load, b_token_save };
    return &p;
}
