// PROVENANCE: follows the model of TRX64-Ultimate's software/ultimate-app/software/io/c64/trx_video.cc (GPL-3.0, commit f2df567fc); see screensvc.h. Changed: no code is copied.
#include "screensvc.h"
#include "trxcanvas.h"
#include <string.h>

ScreenSvc::ScreenSvc(PxPort *px, ScreenHost *host)
    : px_(px), host_(host), enabled_(false), owner_(SCR_OWNER_NONE), lost_(0), lost_user_(0), on_(false), flip_pending_(false), bw_(0), bh_(0), x_(0), y_(0), ow_(0), oh_(0), key_reg_(0), alpha_(255),
      freeze_req_(false), freeze_take_(false), opened_(false), freeze_owner_(SCR_OWNER_NONE), freeze_lost_(0), freeze_user_(0), freeze_at_(0)
{
}

void ScreenSvc::set_enabled(bool on)
{
    if (!on) {
        take_back(false);
        host_->lock();
        freeze_req_ = false;
        host_->unlock();
    }
    enabled_ = on;
}

const char *ScreenSvc::error(int code)
{
    switch (code) {
    case SCR_OK: return "done";
    case SCR_E_NOSERVICE: return "the screen service is not up";
    case SCR_E_NOTFROZEN: return "the machine is not held for the menu: freeze() first";
    case SCR_E_TAKEN: return "another library or application holds the picture";
    case SCR_E_NOTHELD: return "the caller does not hold the picture";
    case SCR_E_ARG: return "a buffer, a size or a flag the service does not take";
    case SCR_E_NOFRAME: return "the machine has no complete frame";
    case SCR_E_FLIP: return "the flip did not come in time";
    case SCR_E_LAYER: return "the base did not hand the layer over in time";
    }
    return "unknown code";
}

int ScreenSvc::check(int owner) const
{
    if (!enabled_) {
        return SCR_E_NOSERVICE;
    }
    return owner_ == owner && owner != SCR_OWNER_NONE ? SCR_OK : SCR_E_NOTHELD;
}

int ScreenSvc::take(int owner, void (*lost)(void *), void *user)
{
    if (!enabled_) {
        return SCR_E_NOSERVICE;
    }
    int rc = SCR_OK;
    bool first = false;
    host_->lock();
    if (owner_ != SCR_OWNER_NONE && owner_ != owner) {
        rc = SCR_E_TAKEN;
    } else if (owner_ == SCR_OWNER_NONE && !host_->frozen()) {
        rc = SCR_E_NOTFROZEN;
    } else {
        first = owner_ == SCR_OWNER_NONE;
        owner_ = owner;
        lost_ = lost;
        lost_user_ = user;
        if (first) {
            on_ = flip_pending_ = false;
            bw_ = bh_ = 0;
            key_reg_ = 0;
            alpha_ = 255;
        }
    }
    host_->unlock();
    if (first && !host_->layer_app(true)) {
        host_->lock();
        owner_ = SCR_OWNER_NONE;                         // LVGL still owns the layer: nothing is held, show() would write over it
        lost_ = 0;
        lost_user_ = 0;
        host_->unlock();
        host_->layer_app(false);                         // the wish to hold is withdrawn, best effort
        host_->log("[screen] the UI task did not hand the layer over: not taken");
        return SCR_E_LAYER;
    }
    return rc;
}

int ScreenSvc::give_back(int owner)
{
    const int rc = check(owner);
    if (rc == SCR_OK) {
        take_back(false);
    }
    return rc;
}

bool ScreenSvc::take_back(bool call_lost)
{
    host_->lock();
    if (owner_ == SCR_OWNER_NONE) {
        host_->unlock();
        return false;
    }
    void (*lost)(void *) = lost_;
    void *user = lost_user_;
    const bool was_on = on_;
    owner_ = SCR_OWNER_NONE;
    lost_ = 0;
    lost_user_ = 0;
    on_ = flip_pending_ = false;
    bw_ = bh_ = 0;
    host_->unlock();
    if (was_on) {
        px_->w32(PX_CTRL, 0x02);                         // the layer off (RGB565); the base's UI writes the whole set again when it comes back
    }
    host_->layer_app(false);
    if (call_lost && lost) {
        lost(user);
    }
    return true;
}

bool ScreenSvc::menu_key()
{
    return take_back(true);
}

void ScreenSvc::drop_owner(int owner)
{
    host_->lock();
    if (freeze_req_ && freeze_owner_ == owner) {
        freeze_req_ = false;
    }
    const bool mine = owner_ == owner && owner != SCR_OWNER_NONE;
    host_->unlock();
    if (mine) {
        take_back(false);
    }
}

int ScreenSvc::info(int owner, SvcScreenInfo *out)
{
    if (!enabled_) {
        return SCR_E_NOSERVICE;
    }
    if (!out || out->size != sizeof(SvcScreenInfo)) {
        return SCR_E_ARG;
    }
    ScreenOut o;
    memset(&o, 0, sizeof(o));
    host_->out_info(&o);
    memset(out, 0, sizeof(*out));
    out->size = sizeof(SvcScreenInfo);
    out->caps = o.caps;
    host_->lock();
    out->state = (host_->frozen() ? SCR_ST_FROZEN : 0) | (owner_ != SCR_OWNER_NONE ? (owner_ == owner ? SCR_ST_HELD : SCR_ST_OTHER) : 0);
    host_->unlock();
    out->out_w = (uint16_t)o.out_w;
    out->out_h = (uint16_t)o.out_h;
    out->canvas_w = (uint16_t)o.canvas_w;
    out->canvas_h = (uint16_t)o.canvas_h;
    if (o.pic) {
        out->pic_x = (int16_t)o.pic_x;
        out->pic_y = (int16_t)o.pic_y;
        out->pic_w = (uint16_t)o.pic_w;
        out->pic_h = (uint16_t)o.pic_h;
    }
    return SCR_OK;
}

uint32_t ScreenSvc::ctrl(bool on) const
{
    return ((uint32_t)trx_canvas_factor(ow_, oh_, bw_, bh_) << 4) | 0x02u | (on ? 1u : 0u);   // b5:4: the whole factor of a layer without PX_OSIZE; the others size by PX_OSIZE
}

// A layer whose geometry changes under a shown frame tears: off, the whole set, on (video.cc write_set does the same).
void ScreenSvc::write_set(const SvcSurface *b, int x, int y, int ow, int oh)
{
    bw_ = b->w;
    bh_ = b->h;
    x_ = x;
    y_ = y;
    ow_ = ow;
    oh_ = oh;
    px_->w32(PX_CTRL, ctrl(false));
    px_->w32(PX_SIZE, ((uint32_t)bh_ << 16) | (uint32_t)bw_);
    px_->w32(PX_STRIDE, (uint32_t)bw_ * 2u);
    px_->w32(PX_POS, ((uint32_t)(y & 0xFFFF) << 16) | (uint32_t)(x & 0xFFFF));
    px_->w32(PX_OSIZE, ((uint32_t)oh << 16) | (uint32_t)ow);
    px_->w32(PX_GALPHA, alpha_);
    px_->w32(PX_KEY, key_reg_);
    px_->w32(PX_FRONT, (uint32_t)(uintptr_t)b->px);
    px_->w32(PX_CTRL, ctrl(true));
    on_ = true;
}

int ScreenSvc::show(int owner, const SvcSurface *b, int x, int y, int out_w, int out_h)
{
    int rc = check(owner);
    if (rc != SCR_OK) {
        return rc;
    }
    if (!b || !b->px || ((uintptr_t)b->px & 15u) || !b->w || !b->h || b->w > SCR_FLIP_MAX_W || b->bytes != (uint32_t)b->w * b->h * 2u || out_w < 1 || out_h < 1 || out_w > SCR_OUT_MAX_W ||
        out_h > SCR_OUT_MAX_H || x < -SCR_OUT_MAX_W || x > SCR_OUT_MAX_W || y < -SCR_OUT_MAX_H || y > SCR_OUT_MAX_H) {
        return SCR_E_ARG;
    }
    host_->flush_text();                                 // the text calls made before are in the buffer
    // the buffer's last pixel is read back: the stores of the drawing are done before the layer is told (the core has no data cache, its stores are posted; trx_lv_port.cc stores_done)
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    (void)*(volatile const uint16_t *)(b->px + (size_t)b->w * b->h - 1);
    host_->lock();
    rc = check(owner);
    if (rc == SCR_OK) {
        if (on_ && (int)b->w == bw_ && (int)b->h == bh_ && x == x_ && y == y_ && out_w == ow_ && out_h == oh_) {
            px_->flip_begin((uint32_t)(uintptr_t)b->px);
            flip_pending_ = true;
        } else {
            write_set(b, x, y, out_w, out_h);
            flip_pending_ = false;
        }
    }
    host_->unlock();
    return rc;
}

int ScreenSvc::wait_flip(int owner, uint32_t timeout_ms)
{
    const int rc = check(owner);
    if (rc != SCR_OK) {
        return rc;
    }
    host_->lock();
    const bool pending = flip_pending_;
    host_->unlock();
    if (!pending) {
        return SCR_OK;
    }
    if (!px_->flip_wait(timeout_ms)) {
        return SCR_E_FLIP;
    }
    host_->lock();
    flip_pending_ = false;
    host_->unlock();
    return SCR_OK;
}

int ScreenSvc::key(int owner, bool on, uint16_t rgb565)
{
    const int rc = check(owner);
    if (rc != SCR_OK) {
        return rc;
    }
    host_->lock();
    key_reg_ = on ? (0x10000u | rgb565) : 0;
    if (on_) {
        px_->w32(PX_KEY, key_reg_);
    }
    host_->unlock();
    return SCR_OK;
}

int ScreenSvc::alpha(int owner, uint8_t a)
{
    const int rc = check(owner);
    if (rc != SCR_OK) {
        return rc;
    }
    host_->lock();
    alpha_ = a;
    if (on_) {
        px_->w32(PX_GALPHA, a);
    }
    host_->unlock();
    return SCR_OK;
}

int ScreenSvc::freeze(int owner, uint32_t flags, void (*lost)(void *), void *user)
{
    if (!enabled_ || !host_->started()) {
        return SCR_E_NOSERVICE;
    }
    if (flags & ~(uint32_t)SCR_FREEZE_TAKE) {
        return SCR_E_ARG;
    }
    host_->lock();
    freeze_req_ = true;
    freeze_take_ = (flags & SCR_FREEZE_TAKE) != 0;
    opened_ = false;
    freeze_owner_ = owner;
    freeze_lost_ = lost;
    freeze_user_ = user;
    freeze_at_ = host_->now_ms();
    host_->unlock();
    return SCR_OK;
}

void ScreenSvc::pass()
{
    if (!enabled_ || !freeze_req_) {
        return;
    }
    if (host_->now_ms() - freeze_at_ > SCR_FREEZE_WAIT_MS) {
        freeze_req_ = false;
        host_->log("[screen] a freeze request did not become a freeze in time: dropped");
        return;
    }
    if (host_->frozen()) {
        freeze_req_ = false;
        if (freeze_take_ && take(freeze_owner_, freeze_lost_, freeze_user_) != SCR_OK) {
            host_->log("[screen] the freeze began but the picture could not be taken");
        }
    } else if (!opened_) {
        opened_ = true;
        host_->open_menu();
    }
}
