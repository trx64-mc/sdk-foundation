// The board's side of the UI adapter (uiapp.cc): FreeRTOS critical sections, the menu task's identity, the network tasks' sleep, the access key's file.
#include "uiapp.h"
#include <string.h>
#include <stdio.h>
#include "FreeRTOS.h"
#include "task.h"
#include "itu.h"
#include "ui.h"
#include "trxview.h"
#include "filemanager.h"
#include "file_info.h"

namespace {

TaskHandle_t g_ui_task;

void b_lock(void) { portENTER_CRITICAL(); }
void b_unlock(void) { portEXIT_CRITICAL(); }
bool b_on_ui(void) { return xTaskGetCurrentTaskHandle() == g_ui_task; }
void b_sleep(int ms) { TickType_t t = pdMS_TO_TICKS(ms); vTaskDelay(t ? t : 1); }

void b_body(void *f)
{
    ((void (*)(void))f)();
    vTaskDelete(NULL);
}
bool b_background(const char *name, void (*body)(void))
{
    return xTaskCreate(b_body, name, 4 * configMINIMAL_STACK_SIZE, (void *)body, tskIDLE_PRIORITY + 1, NULL) == pdPASS;
}

// The access key's file belongs to the board (setloc_secrets.h): FTP and the browser read it, only the host writes it (T360 D17).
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
    static const UiAppPlatform p = { b_lock, b_unlock, b_on_ui, b_sleep, b_shell, b_background, b_token_load };
    return &p;
}
