// T319 S4: the host's own actions on a .cor (copy and move in the File Browser, its delete, the conversion of a firmware file, unzip) tell the core table
// (coretable.h) at once. Header only, so a flow and its bench link nothing more: the table puts its handler in when it is made; with no table the call does nothing.
// `path` is the file or folder the action wrote, removed or unpacked into.
#ifndef HOST_CORETOUCH_H
#define HOST_CORETOUCH_H

typedef void (*CoreTouchFn)(const char *path);

inline CoreTouchFn &core_touch_hook(void)
{
    static CoreTouchFn h = 0;
    return h;
}

inline void core_touched(const char *path)
{
    CoreTouchFn h = core_touch_hook();
    if (h && path && path[0]) {
        h(path);
    }
}

#endif
