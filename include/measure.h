/**
 * Circuit Playground - the .meas lines of a netlist.
 *
 * A measurement is worked out when a run is over, from the values at every step the solver took and straight lines between
 * them. That makes its answer as good as the run was, and lets one measurement use the result of another whatever
 * their order.
 *
 *     tran rise trig V(out)=0.5 rise=1 targ V(out)=4.5 rise=1
 *     tran top max V(out) from=1m
 *     tran half when V(out)=top/2
 */
#ifndef MEASURE_H
#define MEASURE_H

#include <stdbool.h>
#include <stddef.h>
#include "formula.h"

#define MEASURE_NAME 48
#define MEASURE_VALUE 160           /* the text of a time or a limit */
#define MEASURE_LINE (6 * FORMULA_TEXT)

typedef enum { MEASURE_ANY, MEASURE_TRAN, MEASURE_AC, MEASURE_NOISE, MEASURE_OP, MEASURE_DC } MeasureOf;

typedef enum {
    MEASURE_FIND, MEASURE_DERIV, MEASURE_WHEN, MEASURE_PARAM, MEASURE_AVG, MEASURE_RMS, MEASURE_INTEG,
    MEASURE_MAX, MEASURE_MIN, MEASURE_PP, MEASURE_MAX_AT, MEASURE_MIN_AT, MEASURE_SPAN      /* from TRIG to TARG */
} MeasureKind;

typedef enum { PASS_ANY, PASS_RISE, PASS_FALL } MeasurePass;

/* A place on the axis: one that is written out, or where left meets right */
typedef struct {
    bool set;
    char at[MEASURE_VALUE];                             /* "" where two things have to meet */
    char left[FORMULA_TEXT], right[FORMULA_TEXT];
    char after[MEASURE_VALUE];                          /* what happens before does not count */
    MeasurePass way;
    char count[MEASURE_VALUE];                          /* "" for the first, "last" for the last */
} MeasureMark;

typedef struct {
    char name[MEASURE_NAME];
    MeasureOf of;
    MeasureKind kind;
    char what[FORMULA_TEXT];
    MeasureMark start, stop;                            /* WHEN, AT and TRIG are the first of them, TARG is the second */
    char from[MEASURE_VALUE], to[MEASURE_VALUE];
} Measure;

/* Reads a line without its first word. False with the reason in `why` if it is not one. */
bool measure_parse(const char *line, Measure *m, char *why, size_t room);
/* The same as text that measure_parse reads back */
void measure_write(const Measure *m, char *line, size_t room);
/* Runs over every formula and value in it, which `change` may write anew. False as soon as `change` says so. */
bool measure_each(Measure *m, bool (*change)(void *context, char *text, size_t room), void *context);

/* What one analysis found: the columns that the measurements read, at every point of its axis */
typedef struct {
    MeasureOf of;
    int points;
    const double *x;                                    /* time, or frequency */
    int inputs;
    const FormulaInput *input;                          /* what each column is */
    double **re, **im;                                  /* a column is NULL for something the circuit does not have. im is NULL
                                                           where nothing has a phase */
    double celsius;
    /* Works out every column at a place between the points. NULL takes a straight line. */
    bool (*between)(void *context, double x, double *re, double *im);
    void *context;
    const char *failed;                                 /* why there is nothing to measure, NULL if there is */
} MeasureData;

typedef struct {
    char name[MEASURE_NAME];
    char what[120];                                     /* the rest of its line */
    MeasureOf of;
    MeasureKind kind;
    bool ok, phasor;                                    /* phasor: value and im are its two parts */
    double value, im;
    double from, to;                                    /* the stretch it is about, NAN for none */
    double at;                                          /* where it was read, NAN for nowhere in particular */
    char why[120];                                      /* it is not ok */
} MeasureResult;

/* How many lines there are, each a measurement */
int measure_count(const char *lines);
/* What the measurements of an analysis read. Returns how many things that is, of which the first `room` are in `list`. */
int measure_inputs(const char *lines, MeasureOf of, FormulaInput *list, int room);
/* Works them all out, in the order of the lines. `out` has room for measure_count(lines). */
void measure_all(const char *lines, const MeasureData *data, int sets, MeasureResult *out);

#endif
