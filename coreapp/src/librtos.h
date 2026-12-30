// The FreeRTOS half of a LibHost (libload.h), for every loader on the board (T324 D2): heap, clock, mutexes, the owner of a handler per task, and the task table
// behind LibLoader::Use. What is the machine's own (where the image lies, the cache, the call into it) stays with the host that derives from it. Board code.
#ifndef COREAPP_LIBRTOS_H
#define COREAPP_LIBRTOS_H

#include "libload.h"
#include "exec.h"
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include <string.h>

inline const LibLoader::Tasks *lib_rtos_tasks()
{
    struct F {
        static void *self() { return (void *)xTaskGetCurrentTaskHandle(); }
        static void enter() { portENTER_CRITICAL(); }
        static void leave() { portEXIT_CRITICAL(); }
    };
    static const LibLoader::Tasks t = { F::self, F::enter, F::leave };
    return &t;
}

// The FreeRTOS half of an OsPort (exec.h), for the application host of a core and of the host.
class RtosOs : public OsPort {
public:
    void *mutex_new() { return xSemaphoreCreateMutex(); }
    void lock(void *m) { xSemaphoreTake((SemaphoreHandle_t)m, portMAX_DELAY); }
    void unlock(void *m) { xSemaphoreGive((SemaphoreHandle_t)m); }
    void *sem_new() { return xSemaphoreCreateBinary(); }
    void give(void *s) { xSemaphoreGive((SemaphoreHandle_t)s); }
    bool take(void *s, uint32_t ms)
    {
        return xSemaphoreTake((SemaphoreHandle_t)s, ms == OS_FOREVER ? portMAX_DELAY : pdMS_TO_TICKS(ms)) == pdTRUE;
    }
    bool task_new(const char *name, void (*fn)(void *), void *arg, int above_ui, uint32_t stack_words)
    {
        Entry *e = new Entry();
        e->fn = fn;
        e->arg = arg;
        return xTaskCreate(&RtosOs::entry, name, stack_words, e, tskIDLE_PRIORITY + 1 + above_ui, NULL) == pdPASS;
    }
    void *self() { return (void *)xTaskGetCurrentTaskHandle(); }
    uint32_t now_ms() { return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS; }
    void sleep_ms(uint32_t ms)
    {
        if (!ms) {
            taskYIELD();
        } else {
            vTaskDelay(pdMS_TO_TICKS(ms) + 1);
        }
    }

private:
    struct Entry {
        void (*fn)(void *);
        void *arg;
    };
    static void entry(void *p)
    {
        Entry *e = (Entry *)p;
        e->fn(e->arg);
        delete e;
        vTaskDelete(NULL);
    }
};

template <class Base>
class RtosLibHost : public Base {
public:
    RtosLibHost() { init(); }
    template <class A> explicit RtosLibHost(A a) : Base(a) { init(); }

    // FreeRTOS' heap (heap_5) hands out 16-byte aligned blocks; the loader asks for size + alignment and aligns inside, so a 4096 alignment works too
    void *alloc(uint32_t n) { return pvPortMalloc(n); }
    void release(void *p) { vPortFree(p); }
    uint32_t addr_of(const void *p) { return (uint32_t)(uintptr_t)p; }          // no MMU: the CPU sees the byte where it is
    int call_register(const LibHost::Entry &e, const LibApi *api, LibRecord *rec)
    {
        lib_register_fn fn = (lib_register_fn)(uintptr_t)e.entry_addr;           // image + lib_register's offset, relocated by being placed
        return fn(api, rec);
    }
    int call_main(const LibHost::Entry &e, const LibApi *api, AppCtx *ctx)
    {
        app_main_fn fn = (app_main_fn)(uintptr_t)e.entry_addr;                   // image + app_main's offset (T104.3 D2)
        return fn(api, ctx);
    }
    uint32_t room() { return (uint32_t)xPortGetFreeHeapSize(); }
    uint32_t now_ms() { return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS); }
    void delay_ms(uint32_t ms) { vTaskDelay(ms >= 5 ? pdMS_TO_TICKS(ms) + 1 : 1); }
    void enter() { portENTER_CRITICAL(); }
    void leave() { portEXIT_CRITICAL(); }
    // base 3.3 (svc_sync.h). A mutex is a FreeRTOS one with priority inheritance; the lock waits the ticks of timeout_ms rounded up to the 5 ms tick.
    void *mutex_new() { return (void *)xSemaphoreCreateMutex(); }
    bool mutex_lock(void *m, uint32_t timeout_ms)
    {
        TickType_t t = timeout_ms == 0xFFFFFFFFu ? portMAX_DELAY : (timeout_ms == 0 ? 0 : pdMS_TO_TICKS(timeout_ms) + 1);
        return m && xSemaphoreTake((SemaphoreHandle_t)m, t) == pdTRUE;
    }
    void mutex_unlock(void *m) { if (m) { xSemaphoreGive((SemaphoreHandle_t)m); } }
    void mutex_free(void *m) { if (m) { vSemaphoreDelete((SemaphoreHandle_t)m); } }
    void yield() { taskYIELD(); }
    // The owner of the handler a task runs (libload.h): kept by task, as the build has no thread-local storage. A task that is in no handler has no entry.
    // A table that is full drops the new entry: the task's allocations then go to the application that is open, as before the scope existed.
    int task_scope()
    {
        void *t = (void *)xTaskGetCurrentTaskHandle();
        int v = -1;
        portENTER_CRITICAL();
        for (int i = 0; i < SCOPE_TASKS; i++) {
            if (ts_[i].task == t) {
                v = ts_[i].slot;
                break;
            }
        }
        portEXIT_CRITICAL();
        return v;
    }
    void set_task_scope(int slot)
    {
        void *t = (void *)xTaskGetCurrentTaskHandle();
        portENTER_CRITICAL();
        int at = -1, free_at = -1;
        for (int i = 0; i < SCOPE_TASKS; i++) {
            if (ts_[i].task == t) {
                at = i;
                break;
            }
            if (!ts_[i].task && free_at < 0) {
                free_at = i;
            }
        }
        if (slot < 0) {
            if (at >= 0) {
                ts_[at].task = 0;
            }
        } else if (at >= 0) {
            ts_[at].slot = slot;
        } else if (free_at >= 0) {
            ts_[free_at].task = t;
            ts_[free_at].slot = slot;
        }
        portEXIT_CRITICAL();
    }

private:
    enum { SCOPE_TASKS = 24 };
    struct { void *task; int slot; } ts_[SCOPE_TASKS];
    void init()
    {
        memset(ts_, 0, sizeof(ts_));
        LibLoader::set_tasks(lib_rtos_tasks());
    }
};

#endif
