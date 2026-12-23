/**
 * Circuit Playground - arithmetic written as text.
 *
 * Two things use it: the value of a .param in a netlist, and what a formula source puts out. It
 * reads what the SPICE dialects have in common, V(a,b), I(V1), time, temp, if(), limit(), table()
 * and the usual functions, and where they disagree it takes the reading that cannot mislead: ^ is
 * a power, log is natural, and limit(x, a, b) works whichever bound comes first.
 */
#ifndef FORMULA_H
#define FORMULA_H

#include <stdbool.h>
#include <stddef.h>

#define FORMULA_TEXT 512        /* longest formula a part can hold, with its ending zero */
#define FORMULA_INPUTS 24       /* different voltages and currents one formula can read */
#define FORMULA_NAME 32

typedef struct {
    bool current;               /* I(a), the current through a part. Otherwise V(a) or V(a,b) */
    char a[FORMULA_NAME], b[FORMULA_NAME];      /* b is empty for V(a) */
} FormulaInput;

typedef struct Formula Formula;

/* Gives the value of a name that is not built in. Returns false if there is none. */
typedef bool (*FormulaLookup)(void *context, const char *name, double *value);

/* NULL if the text cannot be read, with the reason in err. */
Formula *formula_parse(const char *text, FormulaLookup find, void *context, char *err, size_t err_size);
void formula_free(Formula *f);

/* The same text always gives the same formula, kept until the program ends or the store fills up. Use
   the pointer at once and look it up again next time. */
const Formula *formula_shared(const char *text);

/* The voltages and currents it reads, in the order formula_value wants them. */
int formula_inputs(const Formula *f, const FormulaInput **list);

/* The value, and in slope[] how fast it moves with each input. slope may be NULL. */
double formula_value(const Formula *f, const double *input, double time, double celsius, double *slope);

/* The first moment after `now` at which the formula turns a corner or jumps because of the time alone,
   as at a point of table(time, ...) or in if(time < 1m, ...). INFINITY if there is none. */
double formula_next_corner(const Formula *f, double now, bool *jump);

/* The fastest sine of time in it, in hertz, or 0. */
double formula_frequency(const Formula *f);

/* A formula of numbers only, as in {2*pi*1k}. */
bool formula_constant(const char *text, FormulaLookup find, void *context, double *value, char *err, size_t err_size);

/* True for a name with a meaning of its own, followed by a bracket (call) or not. */
bool formula_reserved(const char *name, bool call);

/* A number with a SPICE suffix, as in 4k7 or 10uF. *end is where it stopped. */
bool formula_number(const char *text, double *value, const char **end);

#endif // FORMULA_H
