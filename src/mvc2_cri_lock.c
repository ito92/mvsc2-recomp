/* The CRI middleware's lock, made real (scripts/patch_gen.ps1 calls these from sub_00208140 and sub_00208160).
 *
 * The middleware's own lock and unlock only count, and nothing reads the count. Its stream ring buffers (the
 * functions from sub_00200F60 to sub_00201370) are read by its server and vblank threads and written by the game's,
 * and on the console's one CPU no two of those ever run at once. With the guest threads on several cores they did:
 * a ring was updated from two threads together, a later check found it inconsistent, and the game halted in
 * sub_00200F20 (an endless loop). On macOS and Android, where the guest threads run in parallel, each locked span
 * takes one process-wide recursive mutex.
 *
 * Windows keeps the counter alone: there the title's threads share one core (RECOMP_GUEST_CPUS=one) and the build is
 * tested as it is. RECOMP_GUEST_LOCK=1 (the toolkit's software CPU lock) also leaves it off: a thread waiting here
 * while holding that lock would stop every other guest thread. MVC2_CRI_LOCK=0 turns it off for comparison. */
#ifndef _WIN32
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

static pthread_mutex_t s_lock;
static pthread_once_t s_once = PTHREAD_ONCE_INIT;
static int s_on;

static void cri_lock_init(void)
{
    const char *e = getenv("MVC2_CRI_LOCK"), *g = getenv("RECOMP_GUEST_LOCK");
    pthread_mutexattr_t a;

    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&s_lock, &a);
    pthread_mutexattr_destroy(&a);
    s_on = !(e && *e == '0') && !(g && *g && *g != '0');
    fprintf(stderr, "[CRI] stream lock %s\n", s_on ? "on" : "off");
}

/* Per thread: an unlock without a lock this thread took is ignored, so the count stays balanced whatever the
 * middleware does (a lock taken before the switch was read, an unbalanced pair). */
static __thread int t_depth;

void mvc2_cri_lock(void)
{
    pthread_once(&s_once, cri_lock_init);
    if (!s_on)
        return;
    pthread_mutex_lock(&s_lock);
    t_depth++;
}

void mvc2_cri_unlock(void)
{
    pthread_once(&s_once, cri_lock_init);
    if (!s_on || t_depth <= 0)
        return;
    t_depth--;
    pthread_mutex_unlock(&s_lock);
}
#else
void mvc2_cri_lock(void) { }
void mvc2_cri_unlock(void) { }
#endif
