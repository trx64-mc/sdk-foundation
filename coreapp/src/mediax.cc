// The kernel's side of the media block (mediaapi.h): the table "media" and the functions several places ask. A core whose record names no slot, medium or window has nothing to mount, store or write
// back (the build takes the block for a record with [mount], [[media]], [window_media] or [sector_media], an operation of the block, or a source that includes its header).
#include "mediaapi.h"

const MediaApi *media_api(void)
{
    const MediaApi *a = (const MediaApi *)libtab_export(MEDIA_API_NAME, 1);
    return a && a->size >= sizeof(MediaApi) ? a : 0;
}

void mx_clear(CoreCtx *c)
{
    if (const MediaApi *a = media_api()) {
        a->clear(c);
    }
}

void mx_restore(CoreCtx *c, BootUi *ui)
{
    if (const MediaApi *a = media_api()) {
        a->restore(c, ui);
    }
}

void mx_pass(CoreCtx *c)
{
    if (const MediaApi *a = media_api()) {
        a->pass(c);
    }
}

bool mx_poll(CoreCtx *c)
{
    const MediaApi *a = media_api();
    return a ? a->poll(c) : false;
}

bool mx_pending(CoreCtx *c)
{
    const MediaApi *a = media_api();
    return a ? a->pending(c) : false;
}

bool mx_flush_windows(CoreCtx *c, char *msg, int msglen)
{
    const MediaApi *a = media_api();
    return a ? a->flush_windows(c, msg, msglen) : true;
}

bool mx_sync_sectors(CoreCtx *c, char *msg, int msglen)
{
    const MediaApi *a = media_api();
    return a ? a->sync_sectors(c, msg, msglen) : true;
}

void mx_reannounce(CoreCtx *c)
{
    if (const MediaApi *a = media_api()) {
        a->reannounce(c);
    }
}

int32_t mx_config_token(CoreCtx *c)
{
    const MediaApi *a = media_api();
    return a ? a->config_token(c) : 0;
}

void mx_config_abandon(CoreCtx *c)
{
    if (const MediaApi *a = media_api()) {
        a->config_abandon(c);
    }
}

void mx_job_begin(const char *op, const OpBind *bind, int nbind, const char *file, int32_t ask)
{
    if (const MediaApi *a = media_api()) {
        a->job_begin(op, bind, nbind, file, ask);
    }
}

void mx_job_loading(void)
{
    if (const MediaApi *a = media_api()) {
        a->job_loading();
    }
}

bool mx_job_dropped(void)
{
    const MediaApi *a = media_api();
    return a ? a->job_dropped() : false;
}

bool mx_keep(CoreCtx *c, bool on, char *msg, int msglen)
{
    const MediaApi *a = media_api();
    return !a || a->keep(c, on, msg, msglen);
}

void mx_job_end(void)
{
    if (const MediaApi *a = media_api()) {
        a->job_end();
    }
}
