/**
 * Circuit Playground - what a circuit is asked beside being run: the .meas and .step lines of its netlist.
 *
 * A study belongs to a circuit. It holds what is to be measured, and for each run of a .step which values of which parts are
 * other ones. A run is made on a copy of the circuit with those values put in. So a part that is moved, wired or changed on
 * the sheet is moved, wired or changed in every run, and the netlist is not needed again.
 */
#ifndef STUDY_H
#define STUDY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include "measure.h"

struct Circuit;
struct Component;

#define STUDY_AXES 4                /* .step lines, one inside the other */
#define STUDY_RUNS 1000
#define STUDY_NAME 56
#define STUDY_COLUMNS 480           /* of a curve that is kept to be drawn */

/* Eight bytes of a part's values that are other ones than in the first run */
typedef struct {
    int part;                       /* its id */
    int at;                         /* counted in eights */
    unsigned long long was, is;
} StudyWord;

typedef struct {
    double value[STUDY_AXES];
    bool warm;                      /* it runs at a temperature of its own */
    double celsius;
    double longest;                 /* no step of the solver is longer, 0 for no limit */
    char *asks;                     /* NULL for those of the study */
    StudyWord *word;
    int words;
} StudyRun;

/* What is asked, a line of text to each thing:
       tran SPAN START                          the run through time, and from when on it counts
       ac dec|oct|lin POINTS FROM TO            in phasors
       noise NET NET|0 SOURCE dec|oct|lin POINTS FROM TO
       op
       meas ...                                 see measure.h */
typedef struct Study {
    char *asks;
    int axes;
    char axis[STUDY_AXES][STUDY_NAME];          /* what is stepped. The first goes round fastest */
    int runs;                                   /* 0 for a circuit that is run once */
    StudyRun *run;
} Study;

Study *study_new(const char *asks);
void study_free(Study *study);
Study *study_copy(const Study *study);
/* Adds a run whose circuit is `other`, the first one being `first`. Both come from the same netlist. False with the reason in
   `why` if they differ in more than values. */
bool study_add_run(Study *study, const struct Circuit *first, const struct Circuit *other, const StudyRun *run, char *why, size_t room);
/* The part as it is in a run. False if the run leaves it as it is. */
bool study_part_in_run(const struct Circuit *circuit, int run, const struct Component *part, struct Component *as);
/* Lines for a file, each beginning with "study ", to be freed. NULL if there is nothing to write. */
char *study_save(const struct Circuit *circuit);
/* Takes one of those lines to a circuit whose parts are all there. Returns false for any other line. */
bool study_load(struct Circuit *circuit, const char *line);

/* ---- running it ----------------------------------------------------------------------------- */

typedef struct {
    bool done, ok;
    char why[160];                              /* it is not ok */
    int results;
    MeasureResult *result;
    float *low, *high;                          /* of each probe in each column, in volts, or in dB over frequency. NAN for nothing */
    unsigned long steps;
} StudyAnswer;

typedef struct StudyJob StudyJob;

typedef struct {
    double span, start;                         /* for a study that has no tran line, 0 for none */
    int points;                                 /* the run through time has at least so many steps. 0 for the usual number */
    bool curves;                                /* keep what the probes show */
} StudyWish;

/* Copies the circuit, which may change afterwards. NULL if there is no memory for it. */
StudyJob *study_begin(const struct Circuit *circuit, const StudyWish *wish);
/* Works for about so many seconds. False when everything is done. It has to be on the thread that runs the solver. */
bool study_work(StudyJob *job, double seconds);
void study_stop(StudyJob *job);                                 /* what is not done stays undone */
void study_end(StudyJob *job);

int study_runs(const StudyJob *job);                            /* one at least */
int study_run_now(const StudyJob *job, double *part);           /* the run being worked on, and how much of it is done */
const StudyAnswer *study_answer(const StudyJob *job, int run);
int study_curves(const StudyJob *job);                          /* probes with a curve */
/* What the columns of a curve span. True for frequencies, on a scale by tens, and false for time. */
bool study_window(const StudyJob *job, int run, double *from, double *to);
const Study *study_asked(const StudyJob *job);                  /* what it works on. NULL for a circuit without one */
/* All results as a table with commas, a run in each line. False if it could not be written. */
bool study_write(const StudyJob *job, FILE *file);
/* "r = 1k, temp = 50" */
void study_run_name(const StudyJob *job, int run, char *name, size_t room);

#endif
