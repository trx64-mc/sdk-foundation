// The freeze block (T354 D5, D6): the menu over a running machine. The application's loop (run.cc) names nothing of it: it calls libtab_hold / libtab_frozen / libtab_release, which walk the
// table the build made (tools/libtab.py, coreapp/libs/blocks.toml). An application whose record has no [freeze] table is built without this file: its menu opens over nothing and closes by itself.
// Board code (the model of Freeze is freeze.cc, tested natively against a fake core). No global object with a constructor: the Freeze is made at the first menu.
#include "FreeRTOS.h"
#include "task.h"
#include "freeze.h"
#include "ui.h"
#include "run.h"
#include "ctx.h"
#include <stdio.h>

namespace {

class BoardFreeze : public FreezeOps {
public:
    explicit BoardFreeze(CoreCtx *c) : c_(c) { }
    void stop(bool on) { c_->io->stop(on); }
    uint8_t status() { return freeze_status(c_->io, c_->desc->freeze); }
    // T256: the overlay service holds the layer's state: it takes the core's picture off when LVGL takes the layer (BoardOverlayHost::layer_to_ui) and puts it back when the layer is the
    // core's again (layer_to_core), so a paused machine keeps the still and its tag on the layer after the menu closed.
    void layer_to_menu() { ui_overlay_frozen(true); ui_show(); }
    void layer_to_core() { ui_overlay_frozen(false); ui_hide(); }
    bool wait_keys_idle(uint32_t timeout_ms) { return coreapp_wait_keys_idle(timeout_ms); }
    uint32_t now_ms() { return c_->io->now_ms(); }
    void delay_ms(uint32_t ms) { vTaskDelay(ms >= 5 ? pdMS_TO_TICKS(ms) : 1); }
    void log(const char *t) { printf("%s\n", t); }
private:
    CoreCtx *c_;
};

struct State {
    BoardFreeze ops;
    Freeze freeze;
    State(CoreCtx *c) : ops(c), freeze(c->desc->freeze, &ops) { }
};
State *g_state;                                   // made at the first menu over a started machine

State *state(CoreCtx *c)
{
    if (!g_state) {
        g_state = new State(c);
    }
    return g_state;
}

}  // namespace

void freeze_hold(CoreCtx *c)
{
    state(c)->freeze.enter();                     // C64_STOP, PAUSED, the layer to the menu
}

bool freeze_frozen(void)
{
    return g_state && g_state->freeze.frozen();
}

void freeze_release(CoreCtx *, bool keep_stopped)
{
    if (g_state) {
        g_state->freeze.leave(keep_stopped);      // the picture back, the closing key out of the matrix, then C64_STOP = 0
    }
}
