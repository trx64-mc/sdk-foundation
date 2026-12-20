// The menu simulator for the host application (T236 D12): the real host menu - hostui.cc, the host core, LVGL - on the Mac, in a window, driven by
// the keyboard. The board is the host render bench's stubbed firmware (tests/hostapp/host_rig.h) over the tree tests/hostapp/render/mktree.py makes
// (Flash, Usb0, SD with real .cor bundles); boot.cfg is the tree's Flash/boot.cfg. The picture is the output frame: the mode's active area, black,
// with the menu canvas at the place the host gives it (trx_lv_set_place), scaled by nearest sampling as the pixel layer does.
//
//   tools/menusim/run.sh --host [--mode M] [--scale N]                     the window
//   tools/menusim/run.sh --host --keys DOWN,RETURN --shot out.png [...]    headless: the keys, one PNG, end
//   --edid FILE      T294: the screen answers with this EDID (the tree _wiz has edid60.bin and edid50.bin); without it nobody answers (the Q9 list)
//   --shot-scan FILE [--scan-nth N] [--scan-text T]  T299 round 2: the picture of the Nth frame that shows a scan's progress line ("(<- stops)", or T), taken while the scan runs
//   --first-start    T294 D6: host.cfg has no mark of the setup wizard: the menu comes up with it, as at the first start
//   --tour-layouts FILE  T299 S10, S11: the coach's last placement of the run appended as "<shot name>|<line>" (tour_log.h; tests/coreapp/tour_layouts.inc)
//   --steps FILE [--shots DIR] [--redraw-each]  T239.6 D17: the A/B run of same_host.sh: one line per step (see "the A/B steps" below), with --shots the PNG
//                    of every step's frame and the UI service's snapshot (JSON) beside it
#include "host_rig.h"                       // the tree's tests/hostapp (run.sh puts it on the include path)
#include "keyboard.h"
#include "simwin.h"
#include "guard.h"
#include "tour_log.h"

extern void hostui_test_init(const char *cfgtext);
extern uint32_t hostui_test_key(int k);
extern void hostui_test_pump(void);
extern void hostui_test_mode(int sys, int hdmi);
extern int hostui_test_dump(char *out, int max);
extern void hostui_test_api_init(void);
extern int hostapi_render(char *out, int cap);
extern bool hostui_test_job_active(void);
extern int hostui_test_job_state(void);
extern bool hostui_test_job_step(void);
extern void hostui_test_job_async(bool on);
extern void hostui_test_ui_task(bool on);
extern int hostui_test_api_pass(void);

// guard_info (the guard word block the boot ROM left, guard_board.cc on the board) comes from host_rig.h: the simulator has none

struct Opts {
    const char *tree = 0, *mode = "1080p", *keys = 0, *shot = 0;      // 1080p: the mode stored as the user's choice, as the core simulator's default
    const char *edid = 0;
    const char *layouts = 0;
    const char *steps = 0;
    bool first_start = false;
    bool first_update = false;                   // T299 S2: --first-start update: host.cfg says Wizard=update
    int scale = 0;
};
static Opts o;

static void usage(void)
{
    fprintf(stderr, "hostsim --tree TREE [--esp 1.14|none] [--mode 1080p|1080p60|720p|720p60|576p|480p] [--edid FILE] [--first-start [update]] [--scale N] [--keys K1,K2,... --shot out.png] [--tour-layouts FILE] [--shot-scan out.png [--scan-nth N]]\n"
                    "        [--steps FILE [--shots DIR] [--redraw-each]]\n"
                    "        (no PC mode: the host offers those only to a screen whose EDID names them, and this screen has none)\n");
    exit(2);
}

struct Mode { const char *name; int hdmi, sys; };
static const Mode modes[] = {
    { "1080p", VID_HDMI_1080P, VID_SYS_PAL50 }, { "1080p60", VID_HDMI_1080P, VID_SYS_NTSC60 },
    { "720p", VID_HDMI_720P, VID_SYS_PAL50 }, { "720p60", VID_HDMI_720P, VID_SYS_NTSC60 },
    { "576p", VID_HDMI_480_576, VID_SYS_PAL50 }, { "480p", VID_HDMI_480_576, VID_SYS_NTSC60 },
};   // the PC modes are offered by the host only to a screen whose EDID names them (Q9); the simulator's screen has no EDID
static int win_w, win_h;                                      // the window's frame, fixed when it opens (the host may change its mode later)

// The frame the host puts out: its mode (what it applied through video_apply / video_start), else 1080p.
static void frame_size(int *w, int *h)
{
    int hdmi = g_vid_hdmi >= 0 ? g_vid_hdmi : VID_HDMI_1080P, sys = g_vid_sys >= 0 ? g_vid_sys : VID_SYS_PAL50;
    video_active_size(hdmi, sys, w, h);
    if (*w <= 0 || *h <= 0) { *w = 1920; *h = 1080; }
}

// Where the canvas is in the frame: the host's place, else the canvas at the factor that fills 1080p.
static void place(int *x, int *y, int *w, int *h)
{
    if (g_pl_w > 0 && g_pl_h > 0) { *x = g_pl_x; *y = g_pl_y; *w = g_pl_w; *h = g_pl_h; return; }
    *x = 0; *y = 0; *w = cvw * (1920 / cvw); *h = cvh * (1080 / cvh);
}

static void compose_to(unsigned char *rgb, int frame_w, int frame_h)
{
    int bx, by, bw, bh;
    place(&bx, &by, &bw, &bh);
    memset(rgb, 0, (size_t)frame_w * frame_h * 3);
    for (int y = by < 0 ? 0 : by; y < by + bh && y < frame_h; y++) {
        for (int x = bx < 0 ? 0 : bx; x < bx + bw && x < frame_w; x++) {
            uint16_t v = fb[((y - by) * cvh / bh) * cvw + (x - bx) * cvw / bw];
            unsigned r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
            unsigned char *q = rgb + ((size_t)frame_w * y + x) * 3;
            q[0] = (r << 3) | (r >> 2); q[1] = (g << 2) | (g >> 4); q[2] = (b << 3) | (b >> 2);
        }
    }
}

static void compose(unsigned char *rgb) { compose_to(rgb, win_w, win_h); }

static void shot_png(const char *path);
static void shot(const char *path)
{
    hostui_test_pump();
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(NULL);
    shot_png(path);
}

// The picture of the frame LVGL has just drawn (no pump, no refresh: it may be taken from the flush callback).
static void shot_png(const char *path)
{
    int frame_w, frame_h;
    frame_size(&frame_w, &frame_h);
    std::vector<unsigned char> rgb((size_t)frame_w * frame_h * 3);
    compose_to(rgb.data(), frame_w, frame_h);
    unsigned char *raw = (unsigned char *)malloc((size_t)(frame_w * 3 + 1) * frame_h);
    for (int y = 0; y < frame_h; y++) {
        raw[(size_t)(frame_w * 3 + 1) * y] = 0;
        memcpy(raw + (size_t)(frame_w * 3 + 1) * y + 1, rgb.data() + (size_t)frame_w * 3 * y, (size_t)frame_w * 3);
    }
    uLongf cl = compressBound((frame_w * 3 + 1) * frame_h);
    unsigned char *z = (unsigned char *)malloc(cl);
    compress(z, &cl, raw, (frame_w * 3 + 1) * frame_h);
    FILE *f = fopen(path, "wb");
    if (!f) { fprintf(stderr, "hostsim: cannot write %s\n", path); free(raw); free(z); return; }
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    unsigned char ih[13];
    put_be(ih, frame_w); put_be(ih + 4, frame_h); ih[8] = 8; ih[9] = 2; ih[10] = ih[11] = ih[12] = 0;
    chunk(f, "IHDR", ih, 13); chunk(f, "IDAT", z, cl); chunk(f, "IEND", 0, 0);
    fclose(f);
    free(raw); free(z);
    printf("%s\n", path);
}

// --shot-scan: the picture of the first frame that shows a scan's progress line ("(<- stops)" in a label), taken while the scan runs; then the run ends.
static char g_prog_text[160];
static const char *g_scan_text = "(<- stops)";                  // --scan-text: another line that marks the frame (T328 D22: the bar of a download, " bytes, ")
static bool has_progress(lv_obj_t *o)
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) { return false; }
    if (lv_obj_check_type(o, &lv_label_class) && strstr(lv_label_get_text(o), g_scan_text)) { snprintf(g_prog_text, sizeof(g_prog_text), "%s", lv_label_get_text(o)); return true; }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        if (has_progress(lv_obj_get_child(o, (int32_t)i))) { return true; }
    }
    return false;
}
static const char *g_scan_shot;
static int g_scan_nth = 1;                                      // --scan-nth N: the Nth frame of the run that shows the progress line
static void scan_on_frame(void)
{
    sim_on_frame();
    const bool on = g_scan_shot && (has_progress(lv_screen_active()) || has_progress(lv_layer_top()));
    if (on && g_scan_shot) { fprintf(stderr, "hostsim: scan frame: %s\n", g_prog_text); }
    if (on && --g_scan_nth == 0) {
        shot_png(g_scan_shot);
        exit(0);
    }
}

// ---- the A/B steps (--steps FILE, T239.6 D17; tools/menusim/same_host.sh compares two trees' files) -------------------------------------------
// A step is a moment the person sees a settled screen. Kinds: "start" (the menu after the start, before the first key), "key" (after a key of the
// --keys list), "q" (a key queued after | was taken by a page that waits inside a key: the frame shown when it was taken), "wait" (a page waits for a key
// that never comes: its frame, then the run ends), "time" (after WAIT:ms, the person's pause), "redraw" (the end: the whole screen drawn again). The frame is the output frame as the display holds
// it (the flushes' buffer, not drawn again, so a pixel left unpainted shows), composed at the host's place for its mode; with --redraw-each the whole
// screen is drawn again before each "key" frame. The state is the UI service's snapshot (hostapi_render, the JSON /v1/ui/state answers), not taken for a
// "q" step (it is taken inside a frame's flush). One line per step:
//   NNN KIND KEY WxH x,y,w,h frame=<crc32 of the RGB frame> state=<crc32 of the JSON, or ->
// and the last line "end keys|wait N". --shots DIR writes NNN-KIND-KEY.png and NNN-KIND-KEY.json for every step.
// Keys reach the host as the board's main loop hands them over: while a job runs (a flow, the rename panel, the WiFi modals) the key goes into the
// keyboard queue the job reads, else to the screen (hostui_test_key); a job is stepped as the loop's passes step it (20 ms of the clock each) until it
// ends or waits for the person (see jobs_settle). A "q" step is taken for a key a page takes from the queue inside a key (the keys after |, the "any
// key" the rig presses after a start that cannot run), not for the key handed to a running job (its "key" step follows).
static FILE *g_steps;
static const char *g_shots;
static bool g_redraw_each;
static int g_step;
static std::vector<uint16_t> g_last_fb;                         // the canvas of the last finished frame, with its size, place and output frame
static int g_last_cw, g_last_ch, g_last_pl[4], g_last_fw, g_last_fh;
static bool g_have_last;
static int g_kbn_seen, g_kbq_seen[64];                          // the keyboard queue as it was at the last finished frame
static bool g_job_key;                                          // the key in the queue was handed to a running job
static char g_snapjs[256 * 1024];

static void step_name(char *out, int n, const char *key)
{
    int o = 0;
    for (const char *c = key; *c && o < n - 4; c++) {
        if (isalnum((unsigned char)*c)) { out[o++] = *c; }
        else { o += snprintf(out + o, n - o, "x%02X", (unsigned char)*c); }
    }
    out[o] = 0;
}

static void png_rgb_file(const char *path, const unsigned char *rgb, int w, int h)
{
    unsigned char *raw = (unsigned char *)malloc((size_t)(w * 3 + 1) * h);
    for (int y = 0; y < h; y++) {
        raw[(size_t)(w * 3 + 1) * y] = 0;
        memcpy(raw + (size_t)(w * 3 + 1) * y + 1, rgb + (size_t)w * 3 * y, (size_t)w * 3);
    }
    uLongf cl = compressBound((w * 3 + 1) * h);
    unsigned char *z = (unsigned char *)malloc(cl);
    compress2(z, &cl, raw, (w * 3 + 1) * h, 1);
    FILE *f = fopen(path, "wb");
    if (f) {
        fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
        unsigned char ih[13];
        put_be(ih, w); put_be(ih + 4, h); ih[8] = 8; ih[9] = 2; ih[10] = ih[11] = ih[12] = 0;
        chunk(f, "IHDR", ih, 13); chunk(f, "IDAT", z, cl); chunk(f, "IEND", 0, 0);
        fclose(f);
    } else {
        fprintf(stderr, "hostsim: cannot write %s\n", path);
    }
    free(raw); free(z);
}

// One step: the frame (the one finished last when `from_last`, else the display's buffer now) and, unless `from_last`, the service's snapshot.
static void ab_step(const char *kind, const char *key, bool from_last)
{
    if (!g_steps) { return; }
    int fw, fh, pl[4], cw = cvw, ch = cvh;
    const uint16_t *src = fb;
    if (from_last) {
        if (!g_have_last) { return; }
        fw = g_last_fw; fh = g_last_fh; cw = g_last_cw; ch = g_last_ch; memcpy(pl, g_last_pl, sizeof(pl)); src = g_last_fb.data();
    } else {
        frame_size(&fw, &fh);
        place(&pl[0], &pl[1], &pl[2], &pl[3]);
    }
    std::vector<unsigned char> rgb((size_t)fw * fh * 3, 0);
    for (int y = pl[1] < 0 ? 0 : pl[1]; y < pl[1] + pl[3] && y < fh; y++) {
        for (int x = pl[0] < 0 ? 0 : pl[0]; x < pl[0] + pl[2] && x < fw; x++) {
            uint16_t v = src[((y - pl[1]) * ch / pl[3]) * cw + (x - pl[0]) * cw / pl[2]];
            unsigned r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
            unsigned char *q = &rgb[((size_t)fw * y + x) * 3];
            q[0] = (r << 3) | (r >> 2); q[1] = (g << 2) | (g >> 4); q[2] = (b << 3) | (b >> 2);
        }
    }
    const uint32_t fcrc = (uint32_t)crc32(0, rgb.data(), (uInt)rgb.size());
    int jn = from_last ? -1 : hostapi_render(g_snapjs, sizeof(g_snapjs));
    char st[16];
    if (jn >= 0) { snprintf(st, sizeof(st), "%08x", (unsigned)crc32(0, (const Bytef *)g_snapjs, (uInt)jn)); } else { snprintf(st, sizeof(st), "-"); }
    char nm[96];
    step_name(nm, sizeof(nm), key);
    fprintf(g_steps, "%03d %s %s %dx%d %d,%d,%d,%d frame=%08x state=%s\n", g_step, kind, nm, fw, fh, pl[0], pl[1], pl[2], pl[3], (unsigned)fcrc, st);
    fflush(g_steps);
    if (g_shots) {
        char p[1200];
        snprintf(p, sizeof(p), "%s/%03d-%s-%s.png", g_shots, g_step, kind, nm);
        png_rgb_file(p, rgb.data(), fw, fh);
        if (jn >= 0) {
            snprintf(p, sizeof(p), "%s/%03d-%s-%s.json", g_shots, g_step, kind, nm);
            FILE *f = fopen(p, "wb");
            if (f) { fwrite(g_snapjs, 1, (size_t)jn, f); fclose(f); }
        }
    }
    g_step++;
}

// Every finished frame: when keys of the queue were taken since the frame before, that frame is what the page showed when they were taken.
static unsigned g_frames;                                       // frames finished (the job's passes go quiet when none comes)
static void ab_on_frame(void)
{
    sim_on_frame();
    g_frames++;
    if (!g_job_key && kbn < g_kbn_seen && g_have_last) {
        char nm[96];
        int o = snprintf(nm, sizeof(nm), "q");
        for (int i = 0; i < g_kbn_seen - kbn && i < 4 && o < (int)sizeof(nm) - 12; i++) {
            o += snprintf(nm + o, sizeof(nm) - o, "%s%s", i ? "+" : "", sim_key_name(g_kbq_seen[i]));
        }
        ab_step("q", nm, true);
    }
    g_last_fb.assign(fb, fb + (size_t)cvw * cvh);
    g_last_cw = cvw; g_last_ch = cvh;
    frame_size(&g_last_fw, &g_last_fh);
    place(&g_last_pl[0], &g_last_pl[1], &g_last_pl[2], &g_last_pl[3]);
    g_have_last = true;
    g_kbn_seen = kbn;
    memcpy(g_kbq_seen, kbq, sizeof(g_kbq_seen));
    if (!kbn) { g_job_key = false; }
}

static void ab_end(const char *why)
{
    if (!g_steps) { return; }
    fprintf(g_steps, "end %s %d\n", why, g_step);
    fclose(g_steps);
    g_steps = 0;
}

// The running job stepped as the main loop's passes step it, until it ends or waits for the person: the keyboard queue is empty and the passes go
// quiet (no frame, the same job state) - 3 passes when it is asking or shows its result page, 100 passes (2 s of the clock) in any other state (a
// wait inside the flow's own steps, such as the rename field's). A job that neither ends nor waits within 200000 passes waits for nothing: the run ends.
enum { JOB_ASKING = 1, JOB_RESULT = 3 };                        // hostui_test_job_state(): the values of HcJobState (host_core_job.h of the golden tree)
static void jobs_settle(void)
{
    int quiet = 0, last_state = -1, last_kbn = -1;
    unsigned last_frames = g_frames;
    for (int i = 0; hostui_test_job_active(); i++) {
        const int st = hostui_test_job_state();
        if (g_frames != last_frames || st != last_state || kbn != last_kbn) {
            quiet = 0;
            last_frames = g_frames; last_state = st; last_kbn = kbn;
        } else {
            quiet++;
        }
        if (kbn == 0 && quiet >= ((st == JOB_ASKING || st == JOB_RESULT) ? 3 : 100)) { break; }
        if (i > 200000) { ab_step("wait", "-", false); ab_end("wait"); exit(0); }
        g_bench_ticks += 20 / portTICK_PERIOD_MS;
        hostui_test_job_step();
    }
}

// WAIT:ms in the key list (the A/B run): the person pauses. The clock runs in 20 ms passes; a running job is stepped, else the service's pass and the
// screen's ticks (the picture question's countdown, the status) run as between two keys on the board.
static void sim_wait(int ms)
{
    for (int t = 0; t < ms; t += 20) {
        g_bench_ticks += 20 / portTICK_PERIOD_MS;
        if (hostui_test_job_active()) {
            hostui_test_job_step();
        } else {
            hostui_test_api_pass();
            hostui_test_ui_task(true);
            hostui_test_pump();
        }
    }
    hostui_test_pump();
}

static void give_key(int k)
{
    if (g_steps && hostui_test_job_active()) {
        kb_push(k);                                                 // the job reads it, as on the board
        g_job_key = true;
        g_kbn_seen = kbn;
        memcpy(g_kbq_seen, kbq, sizeof(g_kbq_seen));
    } else {
        hostui_test_key(k);
    }
    if (g_steps) {
        jobs_settle();
        if (!kbn) { g_job_key = false; g_kbn_seen = 0; }               // the job took it: no "q" step for it
        hostui_test_api_pass();                                     // the service's pass of the main loop: what it queued is taken, its snapshot is current
        hostui_test_ui_task(true);                                  // (the pass leaves the bench's UI-task mark off; the simulator is the UI task)
    }
    hostui_test_pump();
    if (g_steps && g_redraw_each) {
        lv_obj_invalidate(lv_screen_active());
        lv_refr_now(NULL);
    }
    static char d[16384];
    hostui_test_dump(d, sizeof(d));                             // its first line: the view, the selection, the page's texts
    char *nl = strchr(d, '\n');
    if (nl) { *nl = 0; }
    if (g_steps) { printf("key %s -> [job %s %d, queue %d] %.200s\n", sim_key_name(k), hostui_test_job_active() ? "on" : "off", hostui_test_job_state(), kbn, d); }
    else { printf("key %s -> %.200s\n", sim_key_name(k), d); }
    ab_step("key", sim_key_name(k), false);
}

static void win_idle(void) { hostui_test_pump(); lv_timer_handler(); }

static std::string g_layout;
static void tour_layout_keep(const char *line) { g_layout = line; }
static void tour_layout_save(void)
{
    if (!o.layouts || g_layout.empty()) { return; }
    std::string name = o.shot ? o.shot : "run";
    size_t sl = name.find_last_of('/');
    name = name.substr(sl == std::string::npos ? 0 : sl + 1);
    if (name.size() > 4 && name.compare(name.size() - 4, 4, ".png") == 0) { name.resize(name.size() - 4); }
    FILE *f = fopen(o.layouts, "a");
    if (f) { fprintf(f, "%s|%s\n", name.c_str(), g_layout.c_str()); fclose(f); }
}

int main(int argc, char **argv)
{
    setvbuf(stdout, 0, _IOLBF, 0);
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto val = [&]() -> const char * { if (i + 1 >= argc) usage(); return argv[++i]; };
        if (a == "--tree") { o.tree = val(); }
        else if (a == "--mode") { o.mode = val(); }
        else if (a == "--keys") { o.keys = val(); }
        else if (a == "--shot") { o.shot = val(); }
        else if (a == "--scan-nth") { g_scan_nth = atoi(val()); }
        else if (a == "--shot-scan") { g_scan_shot = val(); }
        else if (a == "--scan-text") { g_scan_text = val(); }
        else if (a == "--scale") { o.scale = atoi(val()); }
        else if (a == "--edid") { o.edid = val(); }
        else if (a == "--tour-layouts") { o.layouts = val(); }
        else if (a == "--steps") { o.steps = val(); }
        else if (a == "--shots") { g_shots = val(); }
        else if (a == "--redraw-each") { g_redraw_each = true; }
        else if (a == "--first-start") { o.first_start = true; if (i + 1 < argc && !strcmp(argv[i + 1], "update")) { o.first_update = true; i++; } }
        else if (a == "--esp") {                                          // T271: the version the ESP32 module reports: "1.14", or "none" (it does not answer)
            const char *v = val();
            unsigned ma = 0, mi = 0;
            g_esp_ver_ok = sscanf(v, "%u.%u", &ma, &mi) == 2;
            g_esp_ver_major = (uint16_t)ma;
            g_esp_ver_minor = (uint16_t)mi;
        }
        else { usage(); }
    }
    if (!o.tree) { usage(); }
    if (o.layouts) { tour_place_log = tour_layout_keep; }
    snprintf(g_root, sizeof(g_root), "%s", o.tree);
    if (const char *e = getenv("MENUSIM_REG_GATE")) { g_rig_gate_fail = atoi(e); }   // T328 D20: 1 network, 2 clock, 3 TLS, 4 random generator fails
    if (const char *e = getenv("MENUSIM_FH")) { g_rig_fh = atoi(e); }                 // T327 S7: 1 a fragmented flash drive
    if (!o.keys && !o.shot) { rig_tick = sim_wall_tick; }             // the window runs on the wall clock; headless keeps the bench's steps
    rig_on_frame = g_scan_shot ? scan_on_frame : sim_on_frame;
    if (o.shot) {                                                       // a page that waits for a key (T271: the question before a patch starts): the picture is of that page
        g_bench_wait_hook = [] { shot(o.shot); tour_layout_save(); exit(0); };
    }
    if (o.steps) {                                                      // the A/B run: every step's frame and state; a page that waits for a key that never comes is the last step
        g_steps = fopen(o.steps, "w");
        if (!g_steps) { fprintf(stderr, "hostsim: cannot write %s\n", o.steps); return 2; }
        rig_on_frame = ab_on_frame;
        g_fake_free = 15000000000LL;                                    // every volume has the room media_free_bytes reports: the Mac's free disk space is not part of a frame
        g_bench_wait_hook = [] { ab_step("wait", "-", false); ab_end("wait"); exit(0); };
    }
    const Mode *mode = 0;
    for (auto &m : modes) { if (o.mode && !strcasecmp(m.name, o.mode)) { mode = &m; } }
    if (!mode) { usage(); }

    std::string cfg;
    {
        std::string p = std::string(o.tree) + "/Flash/boot.cfg";
        FILE *f = fopen(p.c_str(), "r");
        if (!f && !o.steps) { fprintf(stderr, "hostsim: no %s\n", p.c_str()); return 2; }
        char b[512];
        while (f && fgets(b, sizeof(b), f)) { cfg += b; }      // the A/B run: a tree of mktree.py without a boot.cfg (_fwr, _cv, _txu, ...) starts with none, as the bench's
        if (f) { fclose(f); }
    }
    // the mode the user chose before (host.cfg) and the picture the direct phase put up in it, as the bench's snap_save_scenario starts
    if (o.edid) {                                                       // T294: the screen's EDID, read by the host's picture start (hostvideo.cc) through the rig's hook
        FILE *f = fopen(o.edid, "rb");
        if (!f) { fprintf(stderr, "hostsim: no %s\n", o.edid); return 2; }
        g_fk_edid_len = (int)fread(g_fk_edid, 1, sizeof(g_fk_edid), f);
        fclose(f);
    }
    g_rig_setup_due = o.first_start;
    g_rig_setup_occ = o.first_update ? 2 : 1;
    g_saved_hdmi = mode->hdmi; g_saved_sys = mode->sys;
    hostui_test_video(mode->sys, mode->hdmi);
    hostui_test_mode(mode->sys, mode->hdmi);
    hostui_test_init(cfg.c_str());
    if (o.steps) {
        hostui_test_api_init();                                         // the UI service is up, as on the board: its snapshot is the step's state
        hostui_test_ui_task(true);                                      // the simulator is the UI task: the service applies the board's own keys in a modal wait
        hostui_test_job_async(true);                                    // a job is stepped by give_key, as by the board's main loop
    }
    hostui_test_pump();
    frame_size(&win_w, &win_h);
    {
        int x, y, w, h;
        place(&x, &y, &w, &h);
        printf("hostsim: tree %s, mode %s, canvas %dx%d at %d,%d shown %dx%d (frame %dx%d)\n", o.tree, video_hdmi_name(g_vid_hdmi), cvw, cvh, x, y, w, h,
               win_w, win_h);
    }
    ab_step("start", "-", false);
    if (o.keys || o.shot || o.steps) {
        // "A,B,C|D,E": the keys after | are queued before C is given, for a page that waits for keys inside the key that opens it (T271: the questions before a start)
        std::string keys = o.keys ? o.keys : "";
        std::string later;
        size_t bar = keys.find('|');
        if (bar != std::string::npos) { later = keys.substr(bar + 1); keys = keys.substr(0, bar); }
        std::vector<std::string> kk = sim_split_keys(keys.c_str());
        for (size_t i = 0; i < kk.size(); i++) {
            if (o.steps && !kk[i].compare(0, 5, "WAIT:")) {
                sim_wait(atoi(kk[i].c_str() + 5));
                char nm[24];
                snprintf(nm, sizeof(nm), "WAIT%d", atoi(kk[i].c_str() + 5));
                ab_step("time", nm, false);
                continue;
            }
            int code = sim_key_of(kk[i].c_str());
            if (code < 0) { fprintf(stderr, "hostsim: unknown key %s\n", kk[i].c_str()); return 2; }
            if (i + 1 == kk.size()) {
                for (const std::string &q : sim_split_keys(later.c_str())) {
                    int qc = sim_key_of(q.c_str());
                    if (qc < 0) { fprintf(stderr, "hostsim: unknown key %s\n", q.c_str()); return 2; }
                    kb_push(qc);
                }
                g_kbn_seen = kbn;                                       // the queue as given: what a page takes from it from now on is a "q" step
                memcpy(g_kbq_seen, kbq, sizeof(g_kbq_seen));
            }
            give_key(code);
        }
        if (o.steps) {                                                  // the end: the whole screen drawn again
            hostui_test_pump();
            lv_obj_invalidate(lv_screen_active());
            lv_refr_now(NULL);
            ab_step("redraw", "-", false);
            ab_end("keys");
        }
        if (o.shot) { shot(o.shot); }
        tour_layout_save();
        return 0;
    }
    char title[160];
    snprintf(title, sizeof(title), "menusim - host app - %s %dx%d", video_hdmi_name(g_vid_hdmi), win_w, win_h);
    SimApp a = { title, win_w, win_h, give_key, win_idle, compose, shot, 0, "menusim-host" };
    return sim_window(a, o.scale);
}
