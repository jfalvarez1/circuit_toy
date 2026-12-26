/**
 * Circuit Playground - device models written in Verilog-A, the language the published transistor models come in.
 */
#ifndef VERILOGA_H
#define VERILOGA_H

#include <stdbool.h>
#include <stddef.h>

typedef struct VaFile VaFile;           /* a source file and the modules in it */
typedef struct VaModule VaModule;
typedef struct VaCard VaCard;           /* a module with its parameters set, ready to be solved */

/* The text of a file that an `include names, which the reader frees, or NULL if there is none */
typedef char *(*VaOpen)(void *context, const char *name);

/* Read a source file. NULL if it cannot be, with the reason and its line in err. */
VaFile *va_read(const char *text, const char *called, VaOpen open, void *context, char *err, size_t err_size);
void va_free(VaFile *file);

int va_modules(const VaFile *file);
const VaModule *va_module(const VaFile *file, int k);
const char *va_name(const VaModule *m);
int va_ports(const VaModule *m);
const char *va_port(const VaModule *m, int k);

typedef struct {
    const char *name, *about, *units;   /* "" for what the source does not say */
    bool instance, text;                /* meant to differ from part to part, and not a number */
} VaParam;
int va_params(const VaModule *m);
VaParam va_param(const VaModule *m, int k);

/* What each unknown after the ports stands for, and the equation in its row. `out` is an output of va_run. */
typedef enum {
    VA_NODE,        /* the voltage of an inner node. The currents into it add up to zero. */
    VA_SOURCE,      /* the current from a to b, where the voltage from a to b is out */
    VA_SENSE,       /* the current from a to b, which is out */
    VA_RATE,        /* how fast out changes, per second */
    VA_SUM          /* the integral of out over time, from the output `start` on, or from 0 if that is -1 */
} VaKind;
typedef struct { VaKind kind; int a, b, out, start; } VaRow;    /* a and b are unknowns, -1 for ground */
typedef struct { int a, b, out; } VaFlow;                       /* a current from a to b */

enum { VA_UNKNOWNS = 64 };              /* as many as a module can have */

typedef struct {
    int ports, rows, unknowns;          /* unknowns: the voltages of the ports, then one for each row */
    const VaRow *row;
    int flows, outputs;
    int rates, sums;                    /* how many of the rows are VA_RATE, and how many VA_SUM */
    int holds;                          /* the exponentials that a VaHold is kept for */
    const VaFlow *flow;
    const unsigned long long *reads;    /* for each output, a bit for every unknown it can depend on */
    int steps;                          /* what one run costs */
    bool noise;                         /* it has noise sources, which are left out */
    const char *note;                   /* what there is to know about the module with these parameters, or "" */
} VaShape;

/* Set the parameters, given as "W=1u L=0.5u TYPE=-1". The rest keep the values in the source. Ports from
   `connected` on are not wired to anything. NULL if it cannot be done, with the reason in err. */
VaCard *va_card(const VaModule *m, const char *given, int connected, double kelvin, char *err, size_t err_size);
void va_card_free(VaCard *card);
const VaShape *va_shape(const VaCard *card);

/* Newton's method throws a voltage far beyond where a junction ends up, and there exp() is beyond all bounds. So
   an exponential goes up only a little from one run to the next, and from there on as a straight line. What it was
   last is kept here. When the same is asked of it again the circuit does not mind, and it may go twice as far:
   the exponentials in the equations of a transistor's gate get large without much of a current. */
typedef struct { float last, asked; int times; } VaHold;
enum { VA_HOLDS = 16 };

/* When a run is and what it is for. The operating point that a transient starts from is static and transient.
   `hold` is room for VA_HOLDS, all zero at first, or NULL to take every exponential as it is. `held` is set when
   one was not let go as far as it should, which means that the outputs are not yet right for these unknowns. */
enum { VA_STATIC = 1, VA_TRAN = 4, VA_AC = 8 };
typedef struct { double time; int analysis; VaHold *hold; bool *held; } VaMoment;

/* What a part had stored at the last unknowns it was asked for, in the order of the rows that read it. `n` is how many
   unknowns there are, 0 for nothing kept. A module with more of them is asked every time. */
enum { VA_KEEPS = 24 };
typedef struct { int n; double time, at[VA_KEEPS], out[VA_KEEPS]; } VaKept;

/* Work out the outputs for these unknowns. slope[k * unknowns + j] is how fast output k moves with unknown j.
   It may be NULL, which is quicker. `work` is room for va_work(card) numbers, which need not be kept. A card can
   serve many parts at once, each with its own. False if a loop in the module does not end. */
size_t va_work(const VaCard *card);
bool va_run(const VaCard *card, double *work, const double *unknown, VaMoment moment, double *out, double *slope);

/* What the module had stored at the unknowns a step ended on, at that time: the outputs that the row of a rate or
   of a sum reads. The other outputs are finite and not to be used. A model may answer it more cheaply than va_run. */
bool va_stored(const VaCard *card, double *work, const double *unknown, double time, double *out);

/* A model whose equations are compiled into this program. A module that has (* compiled = "name" *) before it
   stands for one: its ports are the model's pins, and nothing else of it is read. The model takes the parameters,
   lays out its own unknowns and outputs, and works them out as va_run would. Its `hold` is the same room, used as
   it likes. One model may be asked for several parts in turn. */
typedef struct {
    const char *name;
    void *(*make)(const char *given, int connected, double kelvin, VaShape *shape, char *err, size_t err_size);
    void (*free)(void *model);
    bool (*run)(void *model, const double *unknown, VaMoment moment, double *out, double *slope);
    /* Optional, for va_stored: the outputs that are stored quantities, and 0 for the rest */
    bool (*stored)(void *model, const double *unknown, double *out);
    /* Optional: whether the model has a parameter of this name. Its module declares none. */
    bool (*takes)(const char *name);
} VaCompiled;

/* Whether a module that stands for a compiled model takes a parameter of this name. False for any other module,
   whose parameters va_param lists. */
bool va_compiled_takes(const VaModule *m, const char *name);

extern const VaCompiled va_bsim4;       /* the BSIM4 MOSFET, see bsim4_va.h */

#endif // VERILOGA_H
