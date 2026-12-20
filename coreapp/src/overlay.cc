// The overlay service of the base (T256). See overlay.h for the state table and svc_overlay.h for the calls.
#include "overlay.h"
#include "libfmt.h"
#include <stdio.h>
#include <string.h>

// ---- the rows of a UI TOML --------------------------------------------------------------------------------------------------------------------------------------------
static const char *const anchor_names[OVA_COUNT] = { "top_left", "top_mid", "top_right", "left_mid", "center", "right_mid", "bottom_left", "bottom_mid", "bottom_right" };

const char *ovl_anchor_name(int a)
{
    return a >= 0 && a < OVA_COUNT ? anchor_names[a] : 0;
}

int ovl_anchor_of(const char *name)
{
    for (int i = 0; name && i < OVA_COUNT; i++) {
        if (!strcmp(name, anchor_names[i])) {
            return i;
        }
    }
    return -1;
}

bool ovl_name_ok(const char *s)
{
    if (!s || !s[0] || strlen(s) > OVL_NAME_MAX) {
        return false;
    }
    for (; *s; s++) {
        if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '_')) {
            return false;
        }
    }
    return true;
}

OvRect ovl_place_on(const UiElementRow &r, int cw, int ch)
{
    const int col = r.anchor % 3, row = (r.anchor / 3) % 3;            // 0 left, 1 mid, 2 right; 0 top, 1 mid, 2 bottom
    OvRect o;
    o.x = (col == 0 ? 0 : col == 1 ? (cw - r.w) / 2 : cw - r.w) + r.dx;
    o.y = (row == 0 ? 0 : row == 1 ? (ch - r.h) / 2 : ch - r.h) + r.dy;
    o.w = r.w;
    o.h = r.h;
    return o;
}

bool ovl_place(const UiElementRow &r, OvRect *out)
{
    if (r.anchor >= OVA_COUNT || r.w < 1 || r.h < 1 || r.w > OVL_CANVAS_W || r.h > OVL_CANVAS_H) {
        return false;
    }
    const OvRect o = ovl_place_on(r, OVL_CANVAS_W, OVL_CANVAS_H);
    if (o.x < 0 || o.y < 0 || o.x + o.w > OVL_CANVAS_W || o.y + o.h > OVL_CANVAS_H) {
        return false;
    }
    if (out) {
        *out = o;
    }
    return true;
}

const char *ovl_row_check(const UiElementRow &r)
{
    if (!ovl_name_ok(r.name)) {
        return "the name is a-z, 0-9 and _, 1 to 15 characters";
    }
    if (r.anchor >= OVA_COUNT) {
        return "the anchor is none of top_left, top_mid, top_right, left_mid, center, right_mid, bottom_left, bottom_mid, bottom_right";
    }
    if (r.w < 1 || r.h < 1) {
        return "the size is 1 pixel or more in each direction";
    }
    if (!ovl_place(r, 0)) {
        return "the place is not inside the canvas of 960 x 540";
    }
    return 0;
}

int ovl_merge(const UiElements *base, const UiElements *core, UiElements *out, char *why, int whylen)
{
    memset(out, 0, sizeof(*out));
    if (whylen > 0) {
        why[0] = 0;
    }
    if (base) {
        *out = *base;
    }
    int refused = 0;
    auto note = [&](const char *name, const char *what) {
        refused++;
        size_t l = whylen > 0 ? strlen(why) : 0;
        if (whylen > 0 && l + 1 < (size_t)whylen) {
            snprintf(why + l, (size_t)whylen - l, "%selement \"%s\": %s", l ? "; " : "", name, what);
        }
    };
    for (int i = 0; core && i < core->n; i++) {
        const UiElementRow &c = core->rows[i];
        const char *bad = ovl_row_check(c);
        if (bad) {
            note(c.name ? c.name : "?", bad);
            continue;
        }
        int at = -1;
        for (int k = 0; k < out->n; k++) {
            if (!strcmp(out->rows[k].name, c.name)) {
                at = k;
            }
        }
        if (c.still) {
            for (int k = 0; k < out->n; k++) {
                if (out->rows[k].still && k != at) {
                    at = -2;
                }
            }
        }
        if (at == -2) {
            note(c.name, "the table has a still already");
        } else if (at >= 0) {
            out->rows[at] = c;
        } else if (out->n < OVL_ELEMENTS_MAX) {
            out->rows[out->n++] = c;
        } else {
            note(c.name, "no room for another element");
        }
    }
    return refused;
}

// ---- the state table --------------------------------------------------------------------------------------------------------------------------------------------------
// S1. The machine STANDS when a C64-type core is stopped for any reason (the menu's hold or Pause), and any other core when Pause is set (T256 D1, D10): only then has the layer
// nothing of the running picture to keep, and only then the base takes a still.
OvPlan ovl_plan(const OvState &s)
{
    OvPlan p;
    p.holder = OVH_CORE;
    p.scene = false;
    p.key = false;
    p.alpha = 255;
    p.draw_still = false;
    p.draw_elems = false;
    p.menu_opa = 255;
    const bool standing = s.own_picture ? s.stopped : s.paused;
    const bool still = s.still && standing;
    if (s.app) {                                        // T335: the caller's picture; nothing of the base's is drawn, the layer's registers are the caller's
        p.holder = OVH_APP;
        return p;
    }
    if (s.menu) {                                       // the open menu covers the elements (D4); the still lies under it
        p.holder = OVH_UI;
        if (still) {
            p.draw_still = true;
            p.menu_opa = s.alpha;                       // the menu is blended over the still in software (D10); the layer itself is opaque
        } else {
            p.alpha = s.alpha;                          // the layer's global alpha blends the menu with the machine's picture behind it
            p.key = s.live_key;
        }
        return p;
    }
    if (still) {                                        // the machine stands, the menu is closed: the still, and the elements over it
        p.holder = OVH_UI;
        p.scene = true;
        p.draw_still = true;
        p.draw_elems = s.elems;
    } else if (s.elems && s.own_picture) {              // over the running picture of a C64-type core (and a stopped one whose capture failed): the key lets it through
        p.holder = OVH_UI;
        p.scene = true;
        p.key = true;
        p.draw_elems = true;
    }
    return p;                                           // else the core's picture: a layer core that runs shows no element, one that stands without a still keeps its picture
}

// ---- the service ------------------------------------------------------------------------------------------------------------------------------------------------------
OverlaySvc::OverlaySvc(OverlayLayer *layer, OverlayHost *host)
    : layer_(layer), host_(host), enabled_(false), own_picture_(false), n_(0), still_slot_(-1), base_still_(0), base_still_ok_(false), retake_(false), pal_(0), pal_owner_(OVL_OWNER_NONE), menu_up_(false), frozen_(false), paused_(false),
      live_key_(false), closing_(false), app_(false), was_standing_(false), alpha_(255), ntext_(0), menu_req_(0), nav_(), serial_(0), frames_(0), applied_(false)
{
    memset(slot_, 0, sizeof(slot_));
    memset(&plan_, 0, sizeof(plan_));
    plan_.alpha = 255;
    plan_.menu_opa = 255;
    memset(&scene_, 0, sizeof(scene_));
    memset(&base_rect_, 0, sizeof(base_rect_));
}

OverlaySvc::~OverlaySvc()
{
    drop_still();
}

OvState OverlaySvc::state() const
{
    OvState s;
    bool elems = false, lib_still = false;
    OvScene tmp;
    build_scene(&tmp, &elems, &lib_still);
    s.menu = menu_up_;
    s.stopped = frozen_ || paused_;
    s.paused = paused_;
    s.own_picture = own_picture_;
    s.still = lib_still || base_still_ok_;
    s.live_key = live_key_;
    s.elems = elems;
    s.app = app_;
    s.alpha = alpha_;
    return s;
}

int OverlaySvc::find(const char *name) const
{
    for (int i = 0; name && i < n_; i++) {
        if (slot_[i].placed && !strcmp(slot_[i].row.name, name)) {
            return i;
        }
    }
    return -1;
}

// What the layer draws: the shown elements in the order of the table. The still is the library's surface when one shows it, else the base's capture.
void OverlaySvc::build_scene(OvScene *sc, bool *elems, bool *lib_still) const
{
    memset(sc, 0, sizeof(*sc));
    *elems = false;
    *lib_still = false;
    for (int i = 0; i < n_; i++) {
        const Slot &s = slot_[i];
        if (s.row.still) {
            if (s.owner != OVL_OWNER_NONE && s.px) {
                sc->has_still = true;
                sc->still = OvDraw{ s.px, s.rect.x, s.rect.y, s.rect.w, s.rect.h, s.serial };
                *lib_still = true;
            } else if (base_still_ok_ && base_still_ && s.placed) {
                sc->has_still = true;
                sc->still = OvDraw{ base_still_, base_rect_.x, base_rect_.y, base_rect_.w, base_rect_.h, s.serial };
            }
        } else if (s.owner != OVL_OWNER_NONE && s.px && s.placed) {
            sc->el[sc->n++] = OvDraw{ s.px, s.rect.x, s.rect.y, s.rect.w, s.rect.h, s.serial };
            *elems = true;
        }
    }
}

void OverlaySvc::place_slots()
{
    int cw = OVL_CANVAS_W, ch = OVL_CANVAS_H;
    host_->canvas(&cw, &ch);
    for (int i = 0; i < n_; i++) {
        if (slot_[i].placed) {
            slot_[i].rect = ovl_place_on(slot_[i].row, cw, ch);
        }
    }
}

void OverlaySvc::set_table(const UiElements *t, bool own_picture)
{
    host_->enter();
    for (int i = 0; i < n_; i++) {
        slot_[i].owner = OVL_OWNER_NONE;
        slot_[i].px = 0;
    }
    n_ = 0;
    still_slot_ = -1;
    retake_ = false;
    pal_ = 0;
    pal_owner_ = OVL_OWNER_NONE;
    memset(&base_rect_, 0, sizeof(base_rect_));
    for (int i = 0; t && i < t->n && i < OVL_ELEMENTS_MAX; i++) {
        Slot &s = slot_[n_];
        memset(&s, 0, sizeof(s));
        s.row = t->rows[i];
        s.placed = !ovl_row_check(s.row) && ovl_place(s.row, &s.rect);
        s.owner = OVL_OWNER_NONE;
        if (s.row.still && s.placed && still_slot_ < 0) {
            still_slot_ = n_;
        }
        n_++;
    }
    own_picture_ = own_picture;
    enabled_ = true;
    ntext_ = 0;
    menu_req_ = 0;
    nav_.kind = OVN_NONE;
    host_->leave();
    was_standing_ = false;
    settle();
}

void OverlaySvc::clear()
{
    host_->enter();
    for (int i = 0; i < n_; i++) {
        slot_[i].owner = OVL_OWNER_NONE;
        slot_[i].px = 0;
    }
    n_ = 0;
    still_slot_ = -1;
    retake_ = false;
    pal_ = 0;
    pal_owner_ = OVL_OWNER_NONE;
    ntext_ = 0;
    menu_req_ = 0;
    nav_.kind = OVN_NONE;
    menu_up_ = frozen_ = paused_ = live_key_ = closing_ = app_ = false;
    host_->leave();
    // the layer takes the state of no core at once: the core's picture, the key off, the alpha 255, nothing drawn
    OvPlan off;
    off.holder = OVH_CORE;
    off.scene = false;
    off.key = false;
    off.alpha = 255;
    off.draw_still = off.draw_elems = false;
    off.menu_opa = 255;
    OvScene none;
    memset(&none, 0, sizeof(none));
    if (enabled_) {
        layer_->apply(off, none);
        if (plan_.holder != OVH_CORE) {
            host_->layer_to_core();
        }
    }
    plan_ = off;
    scene_ = none;
    applied_ = true;
    enabled_ = false;
    was_standing_ = false;
    drop_still();
}

// The kind of standing decides when the base takes a still; it is taken when the machine stops, dropped (after the layer let go of it) when it runs.
void OverlaySvc::take_still()
{
    drop_still();
    if (still_slot_ < 0) {
        return;
    }
    int cw = OVL_CANVAS_W, ch = OVL_CANVAS_H;
    host_->canvas(&cw, &ch);
    // A core's still is its running picture: the same scale and place it was shown in (the part on the canvas; a C64-type core on the gateware's VIC scaler: as its Scale lays it out), not the
    // still element's rectangle. Without a rectangle (a C64-type core on no VIC scaler) the still is the still element's rectangle cut to the canvas of now.
    OvRect full = { 0, 0, 0, 0 };
    int fw = 0, fh = 0, ox = 0, oy = 0;
    if (host_->picture_rect(cw, ch, &full) && full.w > 0 && full.h > 0) {
        const int x0 = full.x > 0 ? full.x : 0, y0 = full.y > 0 ? full.y : 0;
        const int x1 = full.x + full.w < cw ? full.x + full.w : cw, y1 = full.y + full.h < ch ? full.y + full.h : ch;
        if (x1 > x0 && y1 > y0) {
            base_rect_ = OvRect{ x0, y0, x1 - x0, y1 - y0 };
            fw = full.w;
            fh = full.h;
            ox = x0 - full.x;
            oy = y0 - full.y;
        } else {
            full.w = 0;
        }
    }
    if (full.w <= 0 || fw == 0) {
        UiElementRow row = slot_[still_slot_].row;
        row.w = (uint16_t)(row.w < cw ? row.w : cw);
        row.h = (uint16_t)(row.h < ch ? row.h : ch);
        base_rect_ = ovl_place_on(row, cw, ch);
    }
    const OvRect &r = base_rect_;
    base_still_ = (uint16_t *)host_->alloc((uint32_t)r.w * (uint32_t)r.h * 2u);
    if (!base_still_) {
        host_->log("[overlay] no memory for the still");
        return;
    }
    host_->grab_lock();
    const OvPalette pal = palette();                    // read inside the lock: drop_owner takes the lock after it cleared the pointer, so no call of a released source starts later
    base_still_ok_ = host_->grab_still(base_still_, r.w, r.h, fw, fh, ox, oy, 0, pal);
    host_->grab_unlock();
    if (!base_still_ok_) {
        host_->log("[overlay] the stopped machine's picture could not be taken: no still");
        host_->release(base_still_);
        base_still_ = 0;
    }
}

OvPalette OverlaySvc::palette() const
{
    host_->enter();
    const OvPalette f = pal_;
    host_->leave();
    return f;
}

void OverlaySvc::drop_still()
{
    base_still_ok_ = false;
    if (base_still_) {
        host_->release(base_still_);
        base_still_ = 0;
    }
}

void OverlaySvc::settle()
{
    if (!enabled_) {
        return;
    }
    const bool standing = own_picture_ ? (frozen_ || paused_) : paused_;
    bool released = false;
    host_->enter();
    bool retake = false;                                // a library's still went while the machine stands: the base's picture under the menu is the newest frame again
    if (!closing_) {                                    // not while the menu closes: the machine runs again, or menu(false) settles it
        retake = retake_;
        retake_ = false;
    }
    bool lib_shown = false;                             // a library's still is drawn instead of the base's capture (D14): no capture to take, the next removal retakes
    for (int i = 0; i < n_; i++) {
        lib_shown = lib_shown || (slot_[i].row.still && slot_[i].owner != OVL_OWNER_NONE && slot_[i].px);
    }
    if (standing && (!was_standing_ || retake) && lib_shown) {
        retake_ = true;
    }
    host_->leave();
    if (standing && (!was_standing_ || retake) && !lib_shown) {
        take_still();
    } else if (!standing && was_standing_) {
        released = true;                                // the layer lets go of the still first, then the memory goes
    }
    was_standing_ = standing;
    host_->enter();
    place_slots();
    OvScene sc;
    bool elems = false, lib_still = false;
    build_scene(&sc, &elems, &lib_still);
    if (released) {
        sc.has_still = false;
        lib_still = false;
    }
    OvState st;
    st.menu = menu_up_;
    st.stopped = frozen_ || paused_;
    st.paused = paused_;
    st.own_picture = own_picture_;
    st.still = !released && (lib_still || base_still_ok_);
    st.live_key = live_key_;
    st.elems = elems;
    st.app = app_;
    st.alpha = alpha_;
    OvPlan p = ovl_plan(st);
    if (!p.draw_still) {
        sc.has_still = false;
    }
    if (!p.draw_elems) {
        sc.n = 0;
    }
    host_->leave();
    bool same = applied_ && ovl_plan_same(p, plan_) && sc.has_still == scene_.has_still && sc.n == scene_.n;
    for (int i = 0; same && i < sc.n; i++) {
        same = sc.el[i].px == scene_.el[i].px && sc.el[i].serial == scene_.el[i].serial && sc.el[i].x == scene_.el[i].x && sc.el[i].y == scene_.el[i].y && sc.el[i].w == scene_.el[i].w && sc.el[i].h == scene_.el[i].h;
    }
    if (same && sc.has_still) {
        same = sc.still.px == scene_.still.px && sc.still.serial == scene_.still.serial && sc.still.x == scene_.still.x && sc.still.y == scene_.still.y && sc.still.w == scene_.still.w && sc.still.h == scene_.still.h;
    }
    if (!same) {
        if (p.holder != OVH_CORE && plan_.holder == OVH_CORE) {
            host_->layer_to_ui();                       // the core's picture goes off before LVGL (or the screen group's caller) takes the layer
        }
        layer_->apply(p, sc);
        if (p.holder == OVH_CORE && plan_.holder != OVH_CORE) {
            host_->layer_to_core();                     // LVGL has let go: the core's picture comes back
        }
        plan_ = p;
        scene_ = sc;
        applied_ = true;
    }
    if (released || (standing && lib_still)) {
        drop_still();                                   // after the layer took the scene: a library's still is drawn, nothing reads the base's capture (T256 D14); a retake makes a new one
    }
    frames_++;
}

// The text calls that wait for the next frame and write into this surface go (the lock is held): the surface is the library's again when remove() or show() returns, so no later frame may write into it.
void OverlaySvc::drop_text_of(const uint16_t *px)
{
    int k = 0;
    for (int i = 0; i < ntext_; i++) {
        if (text_[i].sf.px != px) {
            text_[k++] = text_[i];
        }
    }
    ntext_ = k;
}

bool OverlaySvc::sync_ui()
{
    if (!enabled_) {
        return false;
    }
    if (host_->ui_task()) {
        settle();
        return true;
    }
    const uint32_t f0 = frames_, t0 = host_->now_ms();
    while (frames_ == f0) {
        if ((uint32_t)(host_->now_ms() - t0) > 200) {
            host_->log("[overlay] the UI task did not take a surface away within 200 ms");
            return false;
        }
        host_->wait_ms(2);
    }
    return true;
}

void OverlaySvc::closing()
{
    closing_ = true;
}

void OverlaySvc::menu(bool up)
{
    menu_up_ = up;
    closing_ = false;
    settle();
}

void OverlaySvc::frozen(bool on)
{
    frozen_ = on;
    settle();
}

bool OverlaySvc::app(bool on)
{
    if (app_ == on) {
        return enabled_;
    }
    app_ = on;
    return sync_ui();
}

void OverlaySvc::paused(bool on)
{
    paused_ = on;
    settle();
}

void OverlaySvc::live_key(bool on)
{
    live_key_ = on;
    settle();
}

void OverlaySvc::look(uint8_t alpha)
{
    alpha_ = alpha;
    settle();
}

void OverlaySvc::frame()
{
    if (!enabled_) {
        return;
    }
    TextCall calls[OVL_TEXT_MAX];
    int n, req;
    host_->enter();
    n = ntext_;
    memcpy(calls, text_, sizeof(TextCall) * (size_t)n);
    ntext_ = 0;
    req = menu_req_;
    menu_req_ = 0;
    host_->leave();
    for (int i = 0; i < n; i++) {
        layer_->text(calls[i].sf, calls[i].x, calls[i].y, calls[i].s, calls[i].colour);
        host_->enter();
        for (int k = 0; k < n_; k++) {
            if (slot_[k].px == calls[i].sf.px) {
                slot_[k].serial = ++serial_;            // the pixels of a shown element changed: it is drawn again
            }
        }
        host_->leave();
    }
    settle();
    if (req == 1) {
        host_->menu_hide();
    } else if (req == 2) {
        host_->menu_show();
    }
}

// ---- the SDK calls ----------------------------------------------------------------------------------------------------------------------------------------------------
const char *OverlaySvc::error(int code)
{
    switch (code) {
    case OVL_E_NONE: return "done";
    case OVL_E_NAME: return "the core's UI TOML has no element of that name";
    case OVL_E_SIZE: return "the surface's width and height are not the element's size in the TOML";
    case OVL_E_BYTES: return "the surface has no buffer, or its size in bytes is not width x height x 2";
    case OVL_E_TAKEN: return "another library shows that element";
    case OVL_E_HANDLE: return "not a handle of an element of this library";
    case OVL_E_NOSERVICE: return "the overlay service is not up";
    case OVL_E_NOFRAME: return "there is no complete frame of the machine's picture to take";
    case OVL_E_ARG: return "a flag or a target the call cannot read";
    default: return "unknown code";
    }
}

int OverlaySvc::show(int owner, const char *name, const SvcSurface *sf)
{
    if (!enabled_) {
        return OVL_E_NOSERVICE;
    }
    host_->enter();
    int rc;
    bool replaced = false;
    const int i = find(name);
    if (i < 0) {
        rc = OVL_E_NAME;
    } else if (!sf || !sf->px || sf->bytes != (uint32_t)sf->w * sf->h * 2u) {
        rc = OVL_E_BYTES;
    } else if (sf->w != slot_[i].row.w || sf->h != slot_[i].row.h) {
        rc = OVL_E_SIZE;
    } else if (slot_[i].owner != OVL_OWNER_NONE && slot_[i].owner != owner) {
        rc = OVL_E_TAKEN;
    } else {
        replaced = slot_[i].px && slot_[i].px != sf->px;
        if (replaced) {
            drop_text_of(slot_[i].px);
        }
        slot_[i].owner = owner;
        slot_[i].px = sf->px;
        slot_[i].serial = ++serial_;
        rc = i + 1;
    }
    host_->leave();
    if (replaced) {
        sync_ui();                                      // the old surface is the library's again when this returns
    }
    return rc;
}

int OverlaySvc::update(int owner, int el)
{
    if (!enabled_) {
        return OVL_E_NOSERVICE;
    }
    host_->enter();
    int rc = OVL_E_HANDLE;
    if (el >= 1 && el <= n_ && slot_[el - 1].owner == owner && slot_[el - 1].px) {
        slot_[el - 1].serial = ++serial_;
        rc = 0;
    }
    host_->leave();
    return rc;
}

int OverlaySvc::remove(int owner, int el)
{
    if (!enabled_) {
        return OVL_E_NOSERVICE;
    }
    host_->enter();
    int rc = OVL_E_HANDLE;
    if (el >= 1 && el <= n_ && slot_[el - 1].owner == owner && slot_[el - 1].px) {
        drop_text_of(slot_[el - 1].px);
        retake_ = retake_ || slot_[el - 1].row.still;
        slot_[el - 1].owner = OVL_OWNER_NONE;
        slot_[el - 1].px = 0;
        rc = 0;
    }
    host_->leave();
    if (rc == 0) {
        sync_ui();                                      // the surface is the library's again when this returns
    }
    return rc;
}

int OverlaySvc::canvas(int *w, int *h) const
{
    if (!enabled_ || !w || !h) {
        return OVL_E_NOSERVICE;
    }
    int cw = OVL_CANVAS_W, ch = OVL_CANVAS_H;
    host_->canvas(&cw, &ch);
    *w = cw;
    *h = ch;
    return 0;
}

int OverlaySvc::set_palette(int owner, OvPalette f)
{
    if (!enabled_) {
        return OVL_E_NOSERVICE;
    }
    host_->enter();
    pal_ = f;
    pal_owner_ = f ? owner : OVL_OWNER_NONE;
    host_->leave();
    return 0;
}

// The checks are show's. The picture's rectangle is the one take_still uses (the whole picture, it may reach beyond the canvas), else take_still's fallback: the STILL element's row cut to the canvas, the
// picture fitted to it (without a scaler the picture's place is the still element; a table with no still element uses the requested element's row). What is painted is the element's rectangle E, the picture P and the canvas in common; the destination rows are E's stride apart.
int OverlaySvc::paint_frame(int owner, const char *name, const SvcSurface *sf)
{
    (void)owner;
    if (!enabled_) {
        return OVL_E_NOSERVICE;
    }
    UiElementRow row, still_row;
    memset(&row, 0, sizeof(row));
    memset(&still_row, 0, sizeof(still_row));
    int rc = 0;
    host_->enter();
    const int i = find(name);
    if (i < 0) {
        rc = OVL_E_NAME;
    } else if (!sf || !sf->px || sf->bytes != (uint32_t)sf->w * sf->h * 2u) {
        rc = OVL_E_BYTES;
    } else if (sf->w != slot_[i].row.w || sf->h != slot_[i].row.h) {
        rc = OVL_E_SIZE;
    } else {
        row = slot_[i].row;
        still_row = still_slot_ >= 0 ? slot_[still_slot_].row : row;       // the table has no still: the requested element's own row
    }
    host_->leave();
    if (rc) {
        return rc;
    }
    int cw = OVL_CANVAS_W, ch = OVL_CANVAS_H;
    host_->canvas(&cw, &ch);
    const OvRect e = ovl_place_on(row, cw, ch);
    OvRect p = { 0, 0, 0, 0 };
    bool pic = host_->picture_rect(cw, ch, &p) && p.w > 0 && p.h > 0 && p.x < cw && p.y < ch && p.x + p.w > 0 && p.y + p.h > 0;
    if (!pic) {
        UiElementRow fit = still_row;
        fit.w = (uint16_t)(fit.w < cw ? fit.w : cw);
        fit.h = (uint16_t)(fit.h < ch ? fit.h : ch);
        p = ovl_place_on(fit, cw, ch);
    }
    const int x0 = e.x > p.x ? e.x : p.x, y0 = e.y > p.y ? e.y : p.y;
    int x1 = e.x + e.w < p.x + p.w ? e.x + e.w : p.x + p.w, y1 = e.y + e.h < p.y + p.h ? e.y + e.h : p.y + p.h;
    const int ix = x0 > 0 ? x0 : 0, iy = y0 > 0 ? y0 : 0;
    x1 = x1 < cw ? x1 : cw;
    y1 = y1 < ch ? y1 : ch;
    if (x1 <= ix || y1 <= iy) {
        return 0;                                       // the picture is not under the element: nothing to paint
    }
    host_->grab_lock();
    const OvPalette pal = palette();
    const bool ok = host_->grab_still(sf->px + (size_t)(iy - e.y) * e.w + (size_t)(ix - e.x), x1 - ix, y1 - iy, p.w, p.h, ix - p.x, iy - p.y, e.w, pal);
    host_->grab_unlock();
    return ok ? 0 : OVL_E_NOFRAME;
}

// T335: the screen group's grab. The picture is fitted to pw x ph with its top left at x, y of the surface; the window inside the surface is what grab_still paints.
int OverlaySvc::paint_picture(int owner, const SvcSurface *sf, int x, int y, int pw, int ph)
{
    (void)owner;
    if (!enabled_) {
        return OVL_E_NOSERVICE;
    }
    if (!sf || !sf->px || !sf->w || !sf->h || sf->bytes != (uint32_t)sf->w * sf->h * 2u) {
        return OVL_E_BYTES;
    }
    if (pw < 1 || ph < 1) {
        return OVL_E_SIZE;
    }
    const int x0 = x > 0 ? x : 0, y0 = y > 0 ? y : 0;
    const int x1 = x + pw < (int)sf->w ? x + pw : (int)sf->w, y1 = y + ph < (int)sf->h ? y + ph : (int)sf->h;
    if (x1 <= x0 || y1 <= y0) {
        return 0;                                       // the picture is not inside the surface: nothing to paint
    }
    host_->grab_lock();
    const OvPalette pal = palette();
    const bool ok = host_->grab_still(sf->px + (size_t)y0 * sf->w + (size_t)x0, x1 - x0, y1 - y0, pw, ph, x0 - x, y0 - y, sf->w, pal);
    host_->grab_unlock();
    return ok ? 0 : OVL_E_NOFRAME;
}

void OverlaySvc::text(int owner, const SvcSurface *sf, int x, int y, const char *s, uint16_t colour)
{
    if (!enabled_ || !sf || !sf->px || !s || sf->bytes != (uint32_t)sf->w * sf->h * 2u) {
        return;
    }
    host_->enter();
    if (ntext_ < OVL_TEXT_MAX) {
        TextCall &t = text_[ntext_++];
        t.owner = owner;
        t.sf = *sf;
        t.x = x;
        t.y = y;
        t.colour = colour;
        strncpy(t.s, s, OVL_TEXT_LEN - 1);
        t.s[OVL_TEXT_LEN - 1] = 0;
    }
    host_->leave();
}

void OverlaySvc::menu_hide()
{
    host_->enter();
    menu_req_ = 1;
    nav_.kind = OVN_NONE;
    host_->leave();
}

void OverlaySvc::menu_show()
{
    host_->enter();
    menu_req_ = 2;
    nav_.kind = OVN_NONE;
    host_->leave();
}

int OverlaySvc::exit_to_machine(uint32_t flags)
{
    if (!enabled_) {
        return OVL_E_NOSERVICE;
    }
    if (flags & ~(uint32_t)(OVL_EXIT_PAUSE | OVL_EXIT_KEEP_APP)) {
        return OVL_E_ARG;
    }
    host_->enter();
    menu_req_ = 0;
    nav_.kind = OVN_EXIT;
    nav_.flags = flags;
    nav_.target[0] = 0;
    host_->leave();
    return 0;
}

int OverlaySvc::goto_screen(const char *target)
{
    if (!enabled_) {
        return OVL_E_NOSERVICE;
    }
    if (!target || !target[0] || strlen(target) >= OVL_TARGET_LEN) {
        return OVL_E_ARG;
    }
    host_->enter();
    menu_req_ = 0;
    nav_.kind = OVN_GOTO;
    nav_.flags = 0;
    memcpy(nav_.target, target, strlen(target) + 1);
    host_->leave();
    return 0;
}

bool OverlaySvc::take_nav(OvNav *out)
{
    host_->enter();
    const bool any = nav_.kind != OVN_NONE;
    if (any) {
        *out = nav_;
        nav_.kind = OVN_NONE;
    }
    host_->leave();
    return any;
}

void OverlaySvc::drop_owner(int owner)
{
    if (!enabled_) {
        return;
    }
    host_->enter();
    for (int i = 0; i < n_; i++) {
        if (slot_[i].owner == owner) {
            retake_ = retake_ || (slot_[i].row.still && slot_[i].px);
            slot_[i].owner = OVL_OWNER_NONE;
            slot_[i].px = 0;
        }
    }
    if (pal_owner_ == owner) {
        pal_ = 0;
        pal_owner_ = OVL_OWNER_NONE;
    }
    int k = 0;
    for (int i = 0; i < ntext_; i++) {
        if (text_[i].owner != owner) {
            text_[k++] = text_[i];
        }
    }
    ntext_ = k;
    host_->leave();
    host_->grab_lock();                                 // a grab in flight (the base's still on the UI task, a frame() of another library) has read its source inside this lock:
    host_->grab_unlock();                               // when it is through, the cleared pointer is the only one left
    sync_ui();                                          // the layer lets go of the surfaces before the library's memory goes
}

int OverlaySvc::shown() const
{
    int n = 0;
    for (int i = 0; i < n_; i++) {
        n += slot_[i].owner != OVL_OWNER_NONE && slot_[i].px;
    }
    return n;
}

int OverlaySvc::owner_of(const char *name) const
{
    const int i = find(name);
    return i < 0 ? -2 : slot_[i].owner;
}

bool OverlaySvc::size_of(const char *name, int *w, int *h) const
{
    const int i = find(name);
    if (i < 0) {
        return false;
    }
    *w = slot_[i].row.w;
    *h = slot_[i].row.h;
    return true;
}

// The main loop's pass over the request of a library (D6, D7): the leave intent and the open intent are the person's, so the hidden menu works like the closed one.
int ovl_menu_request(int req, bool menu_open, bool started, OvMenuPort *port)
{
    if (req == OVR_HIDE && menu_open) {
        if (port->leave_intent()) {
            port->close_menu();
        }
        return OVM_LEFT;
    }
    if (req == OVR_SHOW && !menu_open && started) {
        port->open_intent();
        return OVM_OPENED;
    }
    return OVM_NOTHING;
}

// The main loop's pass over the navigation request (T256 D13). Exit: refused, with the status of the person's close, while the core cannot run; else the session and the application end (a resident one
// stays with OVL_EXIT_KEEP_APP), Pause is set to the flag, and the menu closes - in this order, in the one pass. Goto: the menu opens if it is closed, another application's session ends, and the menu goes to
// the place or opens the application; the application opens at the loop's next pass (the host takes a request while the menu is open).
int ovl_nav_request(const OvNav &nav, bool menu_open, bool started, OvNavPort *port)
{
    if (nav.kind == OVN_EXIT) {
        const bool keep = (nav.flags & OVL_EXIT_KEEP_APP) != 0;
        if (!menu_open) {
            if (port->app_open() && !port->end_app(keep)) {
                return ONV_STUCK;
            }
            return ONV_EXITED;
        }
        if (!port->can_run()) {
            port->refuse();
            return ONV_REFUSED;
        }
        if (port->app_open() && !port->end_app(keep)) {
            return ONV_STUCK;
        }
        port->set_paused((nav.flags & OVL_EXIT_PAUSE) != 0);
        port->close_menu();
        return ONV_EXITED;
    }
    if (nav.kind != OVN_GOTO || (!menu_open && !started)) {
        return ONV_NOTHING;
    }
    const bool app = !strncmp(nav.target, "app:", 4);
    char name[U2A3_NAME_MAX], action[32];
    name[0] = action[0] = 0;
    if (app) {
        const char *n = nav.target + 4;
        const char *colon = strchr(n, ':');
        const size_t nl = colon ? (size_t)(colon - n) : strlen(n);
        if (!nl || nl >= sizeof(name) || (colon && strlen(colon + 1) >= sizeof(action))) {
            return ONV_NO_APP;
        }
        memcpy(name, n, nl);
        name[nl] = 0;
        if (colon) {
            memcpy(action, colon + 1, strlen(colon + 1) + 1);
        }
    }
    if (!menu_open) {
        port->open_menu();
    }
    if (port->app_open() && !(app && port->session_of(name)) && !port->end_app(true)) {
        return ONV_STUCK;
    }
    if (app) {
        return port->open_app(name, action) ? ONV_WENT : ONV_NO_APP;
    }
    return port->go_place(nav.target) ? ONV_WENT : ONV_NO_PLACE;
}
