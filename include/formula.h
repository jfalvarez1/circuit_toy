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

/* Where in that store the text is, or 0. Looking there is quicker than looking for the text, but the store may have
   been emptied since: compare the text that comes back. */
int formula_slot(const char *text);
const Formula *formula_in_slot(int slot, const char **text);
/* How long the text in a slot is, without its ending zero */
size_t formula_slot_length(int slot);

/* The voltages and currents it reads, in the order formula_value wants them. */
int formula_inputs(const Formula *f, const FormulaInput **list);

/* The value, and in slope[] how fast it moves with each input. slope may be NULL. */
double formula_value(const Formula *f, const double *input, double time, double celsius, double *slope);

/* How far each comparison and step() in it is from turning over: above zero on one side, not on the other.
   Returns how many it put in margin[], at most `room`. Where one changes sign the formula may jump. */
int formula_margins(const Formula *f, const double *input, double time, double celsius, double *margin, int room);

/* The first moment after `now` at which the formula turns a corner or jumps because of the time alone,
   as at a point of table(time, ...) or in if(time < 1m, ...). INFINITY if there is none. */
double formula_next_corner(const Formula *f, double now, bool *jump);

/* Whether what it gives depends on the time itself, and not only on the inputs. */
bool formula_reads_time(const Formula *f);

/* Goes up each time the store of formula_shared() is emptied: a pointer from before then is to another formula. */
unsigned formula_store_age(void);

/* The fastest sine of time in it, in hertz, or 0. */
double formula_frequency(const Formula *f);

/* A formula of numbers only, as in {2*pi*1k}. */
bool formula_constant(const char *text, FormulaLookup find, void *context, double *value, char *err, size_t err_size);

/* True for a name with a meaning of its own, followed by a bracket (call) or not. */
bool formula_reserved(const char *name, bool call);

/* What a formula is made of. The first four stand for values, the rest work on one to three others. */
typedef enum {
    F_NUMBER, F_INPUT, F_TIME, F_TEMP,
    F_ADD, F_SUB, F_MUL, F_DIV, F_MOD, F_POW, F_PWR, F_PWRS, F_NEG,
    F_LESS, F_LESS_EQ, F_SAME, F_AND, F_OR, F_NOT, F_IF,
    F_ABS, F_SQRT, F_EXP, F_LN, F_LOG10, F_SIN, F_COS, F_TAN, F_ASIN, F_ACOS, F_ATAN, F_ATAN2,
    F_SINH, F_COSH, F_TANH, F_ASINH, F_ACOSH, F_ATANH, F_HYPOT, F_SGN, F_STEP, F_RAMP, F_FLOOR, F_CEIL, F_ROUND, F_TRUNC,
    F_MIN, F_MAX, F_LIMIT, F_TABLE, F_OPS
} FormulaOp;

/* One of them worked out, F_TABLE excepted, and how fast the result moves with a, b and c */
double formula_math(FormulaOp op, double a, double b, double c, double *da, double *db, double *dc);

/* How many of a, b and c it takes */
int formula_takes(FormulaOp op);

/* Its steps in the order they are worked out, each using only ones before it. The last one is the value of the whole. */
typedef struct {
    FormulaOp op;
    int a, b, c;                /* the steps it takes. F_INPUT: a is the number of the input */
    double value;               /* F_NUMBER */
    const double *point;        /* F_TABLE: x and y in turn */
    int points;
} FormulaNode;
int formula_size(const Formula *f);
FormulaNode formula_node(const Formula *f, int k);

/* A number with a SPICE suffix, as in 4k7 or 10uF. *end is where it stopped. */
bool formula_number(const char *text, double *value, const char **end);

#endif // FORMULA_H
