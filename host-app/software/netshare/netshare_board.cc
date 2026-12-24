#include "netshare_board.h"
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include <stdio.h>

namespace netshare {
namespace {

// A condition is a list of the tasks that wait on it (guarded by the mutex of the Share, which every wait and every broadcast holds); a broadcast gives each of them a
// task notification. A waiter that timed out while a broadcast was on its way takes the notification it left behind, so none is left for the next wait.
struct Waiter {
    TaskHandle_t t;
    Waiter *next;
    bool listed;
};
struct Cv {
    Waiter *head;
};

struct Start {
    void (*fn)(void *);
    void *arg;
    uint32_t stack_bytes;
};

// The workers' stacks are measured (T352 5.7): a worker's peak use is printed when it grows by 256 bytes or more, and when the worker ends, so a log of a run says
// what the sizes of Backend::stack_bytes() have to be. At most 8 workers (the list of drives).
struct Stk {
    TaskHandle_t t;
    uint32_t total, peak;
};
Stk g_stk[8];

Stk *stk_of(TaskHandle_t t)
{
    for (Stk &s : g_stk) {
        if (s.t == t) {
            return &s;
        }
    }
    return 0;
}

void stk_note(bool ending)
{
#if INCLUDE_uxTaskGetStackHighWaterMark
    Stk *s = stk_of(xTaskGetCurrentTaskHandle());
    if (!s) {
        return;
    }
    uint32_t used = s->total - (uint32_t)uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t);
    if (ending || used >= s->peak + 256) {
        s->peak = used > s->peak ? used : s->peak;
        printf("[NET] worker stack: %u of %u bytes used%s\n", (unsigned)used, (unsigned)s->total, ending ? " (worker ends)" : "");
    }
#else
    (void)ending;                                       // the kernel's FreeRTOSConfig.h has INCLUDE_uxTaskGetStackHighWaterMark 0: a measuring build turns it on
#endif
}

void trampoline(void *p)
{
    Start s = *(Start *)p;
    vPortFree(p);
    taskENTER_CRITICAL();
    for (Stk &k : g_stk) {
        if (!k.t) {
            k.t = xTaskGetCurrentTaskHandle();
            k.total = s.stack_bytes;
            k.peak = 0;
            break;
        }
    }
    taskEXIT_CRITICAL();
    s.fn(s.arg);
    stk_note(true);
    taskENTER_CRITICAL();
    if (Stk *k = stk_of(xTaskGetCurrentTaskHandle())) {
        k->t = 0;
    }
    taskEXIT_CRITICAL();
    vTaskDelete(NULL);
}

class BoardOs : public Os {
    volatile int active = 0;
public:
    // a counter under the critical section (the kernel of the core application has no counting semaphores); a place that does not come free in 15 s is not waited for: no deadlock
    bool gate_enter()
    {
        for (int i = 0; i < 750; i++) {
            taskENTER_CRITICAL();
            bool ok = active < NS_GATE_MAX;
            if (ok) {
                active++;
            }
            taskEXIT_CRITICAL();
            if (ok) {
                return true;
            }
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        return false;
    }
    void gate_leave() { taskENTER_CRITICAL(); active--; taskEXIT_CRITICAL(); }
    uint32_t now_ms() { return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS; }
    void *mutex_new() { return xSemaphoreCreateMutex(); }
    void mutex_free(void *m) { vSemaphoreDelete((SemaphoreHandle_t)m); }
    void lock(void *m) { xSemaphoreTake((SemaphoreHandle_t)m, portMAX_DELAY); }
    void unlock(void *m) { xSemaphoreGive((SemaphoreHandle_t)m); }
    void *cond_new()
    {
        Cv *c = (Cv *)pvPortMalloc(sizeof(Cv));
        if (c) {
            c->head = 0;
        }
        return c;
    }
    void cond_free(void *p) { vPortFree(p); }
    bool cond_wait(void *p, void *m, uint32_t ms)
    {
        Cv *c = (Cv *)p;
        Waiter w;
        w.t = xTaskGetCurrentTaskHandle();
        w.next = c->head;
        w.listed = true;
        c->head = &w;
        unlock(m);
        stk_note(false);
        bool got = ulTaskNotifyTake(pdTRUE, ms / portTICK_PERIOD_MS + 1) != 0;
        lock(m);
        if (w.listed) {                                 // nobody gave it: leave the list
            for (Waiter **pp = &c->head; *pp; pp = &(*pp)->next) {
                if (*pp == &w) {
                    *pp = w.next;
                    break;
                }
            }
        } else if (!got) {
            ulTaskNotifyTake(pdTRUE, 0);                // the broadcast came as the time ran out
            got = true;
        }
        return got;
    }
    void cond_broadcast(void *p)
    {
        Cv *c = (Cv *)p;
        for (Waiter *w = c->head; w;) {
            Waiter *n = w->next;
            w->listed = false;
            xTaskNotifyGive(w->t);
            w = n;
        }
        c->head = 0;
    }
    bool thread_start(void (*fn)(void *), void *arg, uint32_t stack_bytes)
    {
        Start *s = (Start *)pvPortMalloc(sizeof(Start));
        if (!s) {
            return false;
        }
        s->fn = fn;
        s->arg = arg;
        s->stack_bytes = stack_bytes;
        if (xTaskCreate(trampoline, "Net drive", (configSTACK_DEPTH_TYPE)(stack_bytes / sizeof(StackType_t)), s, PRIO_NETSERVICE, NULL) != pdPASS) {
            vPortFree(s);
            return false;
        }
        return true;
    }
};

}   // namespace

Os *board_os()
{
    static BoardOs os;
    return &os;
}

}   // namespace netshare
