/**
 * Circuit Playground - a few threads that share one loop after another
 */
#include "crew.h"
#include <stdlib.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <intrin.h>
typedef volatile LONG64 Number;
static long long look(Number *n) { long long v = ReadAcquire64(n); _ReadWriteBarrier(); return v; }   /* what was written before it is there */
static void put(Number *n, long long v) { InterlockedExchange64(n, v); }
static bool turn(Number *n, long long from, long long to) { return InterlockedCompareExchange64(n, to, from) == from; }
static void add(Number *n, long long v) { InterlockedExchangeAdd64(n, v); }
static void breathe(void) { YieldProcessor(); }
typedef HANDLE Thread;
typedef SRWLOCK Lock;
typedef CONDITION_VARIABLE Bell;
#define LOCK(l) AcquireSRWLockExclusive(l)
#define UNLOCK(l) ReleaseSRWLockExclusive(l)
#define WAIT(b, l) SleepConditionVariableSRW(b, l, INFINITE, 0)
#define RING(b) WakeAllConditionVariable(b)
static void give_way(void) { SwitchToThread(); }
#else
#include <pthread.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>
typedef volatile long long Number;
static long long look(Number *n) { return __atomic_load_n(n, __ATOMIC_ACQUIRE); }
static void put(Number *n, long long v) { __atomic_store_n(n, v, __ATOMIC_SEQ_CST); __atomic_thread_fence(__ATOMIC_SEQ_CST); }
static bool turn(Number *n, long long from, long long to) { return __atomic_compare_exchange_n(n, &from, to, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); }
static void add(Number *n, long long v) { __atomic_fetch_add(n, v, __ATOMIC_SEQ_CST); }
#if defined(__x86_64__) || defined(__i386__)
static void breathe(void) { __builtin_ia32_pause(); }
#else
static void breathe(void) { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
#endif
typedef pthread_t Thread;
typedef pthread_mutex_t Lock;
typedef pthread_cond_t Bell;
#define LOCK(l) pthread_mutex_lock(l)
#define UNLOCK(l) pthread_mutex_unlock(l)
#define WAIT(b, l) pthread_cond_wait(b, l)
#define RING(b) pthread_cond_broadcast(b)
static void give_way(void) { sched_yield(); }
#endif

static PER_THREAD bool g_sharing;       /* this thread is at a share */
static Number g_mistakes;
static const char *volatile g_mistaken;

void crew_mistake(const char *what) {
    add(&g_mistakes, 1);
    g_mistaken = what;
}

void crew_only_one(const char *what) {
    if (g_sharing) crew_mistake(what);
}

int crew_mistakes(const char **what) {
    if (what) *what = g_mistaken;
    return (int)look(&g_mistakes);
}

#define AWAKE 4000          /* looks for the next loop before a thread goes to sleep */

/* Each number that threads write is on a cache line of its own */
typedef struct { Number n; char apart[128 - sizeof(Number)]; } Alone;

struct Crew {
    Alone round;                    /* loops shared out so far */
    Alone done;                     /* shares of this one that are done */
    Alone taken[CREW_SHARES];       /* the last round in which each share was taken */
    Alone asleep;
    void (*work)(void *of, int share, int who);
    void *of;
    int hands, threads, shares;
    bool quit;
    Lock lock;
    Bell bell;
    Thread thread[CREW_MOST];
};

typedef struct { Crew *crew; int share; } Place;

/* The rounds are counted so that a share of this one can only be taken by who has seen this one: all shares of a round
   are taken before the next begins. */
static void take(Crew *c, long long round, int share, int who) {
    if (look(&c->taken[share].n) != round - 1 || !turn(&c->taken[share].n, round - 1, round)) return;
    g_sharing = true;
    c->work(c->of, share, who);
    g_sharing = false;
    add(&c->done.n, 1);
}

/* First one's own shares, and then what others have not come to, from the end */
static void take_all(Crew *c, long long round, int who) {
    const int shares = c->shares, first = shares * who / c->hands, end = shares * (who + 1) / c->hands;
    for (int s = first; s < end; s++) take(c, round, s, who);
    for (int s = end + shares - 1; s >= end + first; s--) take(c, round, s % shares, who);
}

static void serve(Crew *c, int own) {
    long long seen = 0;
    for (;;) {
        long long round = look(&c->round.n);
        for (int i = 0; round == seen && i < AWAKE; i++) {
            breathe();
            round = look(&c->round.n);
        }
        if (round == seen) {
            LOCK(&c->lock);
            add(&c->asleep.n, 1);
            while ((round = look(&c->round.n)) == seen && !c->quit) WAIT(&c->bell, &c->lock);
            add(&c->asleep.n, -1);
            const bool quit = c->quit;
            UNLOCK(&c->lock);
            if (quit) return;
        }
        seen = round;
        take_all(c, round, own);
    }
}

#ifdef _WIN32
static DWORD WINAPI begin(LPVOID at) {
#else
static void *begin(void *at) {
#endif
    Place p = *(Place *)at;
    free(at);
    serve(p.crew, p.share);
    return 0;
}

static bool start_thread(Crew *c, int share) {
    Place *p = malloc(sizeof *p);
    if (!p) return false;
    *p = (Place){c, share};
#ifdef _WIN32
    c->thread[c->threads] = CreateThread(NULL, 1 << 20, begin, p, 0, NULL);
    const bool there = c->thread[c->threads] != NULL;
#else
    const bool there = !pthread_create(&c->thread[c->threads], NULL, begin, p);
#endif
    if (there) c->threads++;
    else free(p);
    return there;
}

Crew *crew_start(int hands, int shares) {
    if (hands > CREW_MOST) hands = CREW_MOST;
    if (hands < 2 || shares < 1 || shares > CREW_SHARES) return NULL;
    Crew *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->hands = hands;
    c->shares = shares;             /* the same in every round, or take() would miss some */
#ifdef _WIN32
    InitializeSRWLock(&c->lock);
    InitializeConditionVariable(&c->bell);
#else
    pthread_mutex_init(&c->lock, NULL);
    pthread_cond_init(&c->bell, NULL);
#endif
    for (int h = 1; h < hands; h++) if (!start_thread(c, h)) {
        crew_stop(c);
        return NULL;
    }
    return c;
}

void crew_stop(Crew *c) {
    if (!c) return;
    LOCK(&c->lock);
    c->quit = true;
    RING(&c->bell);
    UNLOCK(&c->lock);
    for (int i = 0; i < c->threads; i++) {
#ifdef _WIN32
        WaitForSingleObject(c->thread[i], INFINITE);
        CloseHandle(c->thread[i]);
#else
        pthread_join(c->thread[i], NULL);
#endif
    }
#ifndef _WIN32
    pthread_cond_destroy(&c->bell);
    pthread_mutex_destroy(&c->lock);
#endif
    free(c);
}

int crew_hands(const Crew *c) { return c ? c->hands : 1; }
int crew_shares(const Crew *c) { return c ? c->shares : 1; }

void crew_do(Crew *c, void (*work)(void *of, int share, int who), void *of) {
    c->work = work;
    c->of = of;
    c->done.n = 0;
    const long long round = c->round.n + 1;
    put(&c->round.n, round);
    if (look(&c->asleep.n)) {
        LOCK(&c->lock);
        RING(&c->bell);
        UNLOCK(&c->lock);
    }
    take_all(c, round, 0);
    /* Whoever has the last one may have lost its core to another program, and gets this one. */
    for (int i = 1; look(&c->done.n) < c->shares; i++) {
        if (i % AWAKE) breathe();
        else give_way();
    }
}

int crew_cores(void) {
#ifdef _WIN32
    DWORD size = 0;
    int cores = 0;
    GetLogicalProcessorInformation(NULL, &size);
    SYSTEM_LOGICAL_PROCESSOR_INFORMATION *one = size ? malloc(size) : NULL;
    if (one && GetLogicalProcessorInformation(one, &size))
        for (DWORD i = 0; i < size / sizeof *one; i++) cores += one[i].Relationship == RelationProcessorCore;
    free(one);
    if (cores) return cores;
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    return (int)info.dwNumberOfProcessors;
#else
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? (int)n : 1;
#endif
}

int crew_usual(void) {
    static int usual;
    if (!usual) {
        const int cores = crew_cores();
        usual = cores > 3 ? 3 : cores > 2 ? 2 : 1;
    }
    return usual;
}

double crew_clock(void) {
#ifdef _WIN32
    LARGE_INTEGER now, each;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&each);
    return (double)now.QuadPart / (double)each.QuadPart;
#else
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec + 1e-9 * now.tv_nsec;
#endif
}
