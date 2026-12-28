/**
 * Circuit Playground - a few threads that share one loop after another
 *
 * A step of a large circuit goes through dozens of loops over its parts, each a few microseconds long. The threads of
 * a ThreadPool would take longer to wake up than that. These wait awake for the next loop, for a moment, and only then
 * go to sleep.
 */
#ifndef CREW_H
#define CREW_H

#include "types.h"

#define CREW_MOST 8
#define CREW_SHARES 32

typedef struct Crew Crew;

/* `hands` threads, the one that calls among them, for loops cut into `shares`. NULL for less than two, or if they cannot
   be had. */
Crew *crew_start(int hands, int shares);
void crew_stop(Crew *crew);
int crew_hands(const Crew *crew);       /* 1 without a crew */
int crew_shares(const Crew *crew);      /* and so is this */

/* work(of, share, who) once for every share, counted from 0, and back when all are done. `who` is the thread, 0 for
   the one that calls. Each begins with the same shares every time, so that what belongs to them stays in the cache of its
   core. A thread that is not there in time is not waited for: whoever is done first takes its shares as well. */
void crew_do(Crew *crew, void (*work)(void *of, int share, int who), void *of);

/* Cores, each counted once where the system tells even if it runs two threads */
int crew_cores(void);
/* How many hands suit a loop of microseconds here: a fourth one hardly gains any time */
int crew_usual(void);
double crew_clock(void);                /* seconds since some moment */

/* What only one thread at a time may touch (a store that parts have in common, a count over all of them) calls this
   first. Called while a share is worked on it is a mistake, whichever thread has the share. It is counted, and does not
   depend on two threads meeting there. */
void crew_only_one(const char *what);
void crew_mistake(const char *what);    /* one of another kind */
int crew_mistakes(const char **what);   /* how many so far, and what the last one was */

#endif
