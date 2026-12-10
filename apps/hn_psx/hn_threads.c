/*
 * pcsxr-threads.h on the PAPP THRD interface: the core's worker threads (here only the GPU, gpulib's gpu_async.c:
 * a command FIFO the emulation thread fills and the GPU thread drains, with a sync back-channel for GPUREAD, VRAM
 * reads and scan-out) run on core 1; the emulation stays on the main thread (core 0).
 * slock = papp mutex; scond = waiter count + semaphore (every wait in gpu_async.c re-checks its condition in a loop,
 * so a wake-up that finds nothing to do is harmless).
 */
#include <papp/papp.h>
#include <stdlib.h>
#include "pcsxr-threads.h"

int pcsxr_sthread_core_count = 2;

void pcsxr_sthread_init(void) { }

struct sthread { papp_thread_t *t; void (*fn)(void *); };
struct slock { papp_mutex_t *m; };
struct scond { papp_sem_t *s; papp_mutex_t *m; int waiters; };

static int trampoline(void *arg)
{
    struct sthread *h = arg;
    h->fn(NULL);
    return 0;
}

struct sthread *pcsxr_sthread_create(void (*thread_func)(void *), enum pcsxr_thread_type type)
{
    static const char *const names[PCSXRT_COUNT] = { "psx_cdr", "psx_drc", "psx_gpu", "psx_spu" };
    struct sthread *h = calloc(1, sizeof *h);
    if (!h) return NULL;
    h->fn = thread_func;
    papp_thread_cfg_t cfg = { .name = (unsigned)type < PCSXRT_COUNT ? names[type] : "psx_thr",
                              .stack_size = 8192, .prio = PAPP_PRIO_HIGH,
                              .core = type == PCSXRT_GPU || type == PCSXRT_SPU ? 1 : 0 };
    h->t = papp_thread_create(trampoline, h, &cfg);
    if (!h->t) { free(h); return NULL; }
    papp_log("PSX: thread %s on core %d\n", cfg.name, cfg.core);
    return h;
}

void sthread_join(struct sthread *h)
{
    if (!h) return;
    papp_thread_join(h->t, PAPP_WAIT_FOREVER, NULL);
    free(h);
}

struct slock *slock_new(void)
{
    struct slock *l = calloc(1, sizeof *l);
    if (l && !(l->m = papp_mutex_create(false))) { free(l); l = NULL; }
    return l;
}
void slock_free(struct slock *l) { if (l) { papp_mutex_destroy(l->m); free(l); } }
void slock_lock(struct slock *l) { papp_mutex_lock(l->m); }
void slock_unlock(struct slock *l) { papp_mutex_unlock(l->m); }

struct scond *scond_new(void)
{
    struct scond *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->s = papp_sem_create(0, 64);
    c->m = papp_mutex_create(false);
    if (!c->s || !c->m) { scond_free(c); return NULL; }
    return c;
}
void scond_free(struct scond *c)
{
    if (!c) return;
    if (c->s) papp_sem_destroy(c->s);
    if (c->m) papp_mutex_destroy(c->m);
    free(c);
}
void scond_wait(struct scond *c, struct slock *l)
{
    papp_mutex_lock(c->m);
    c->waiters++;
    papp_mutex_unlock(c->m);
    papp_mutex_unlock(l->m);
    papp_sem_take(c->s, PAPP_WAIT_FOREVER);
    papp_mutex_lock(l->m);
}
void scond_signal(struct scond *c)
{
    papp_mutex_lock(c->m);
    if (c->waiters > 0) { c->waiters--; papp_sem_give(c->s); }
    papp_mutex_unlock(c->m);
}
