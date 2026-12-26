/**
 * Circuit Playground - the BSIM4 MOSFET. The equations are those the BSIM Research Group of the University of
 * California, Berkeley, published in its manual, so that a model card written for BSIM4 means here what it says. The
 * code is our own (bsim4.c).
 *
 * A transistor here is what flows into each of its nodes and what charge each holds, at the voltages given, with
 * the slopes of both. The first four nodes are its pins: drain, gate, source and body. The rest are inside it, and
 * which there are depends on the card: the ends of the channel behind their leads, the gate behind its resistance,
 * the body under the channel and under each well.
 */
#ifndef BSIM4_PART_H
#define BSIM4_PART_H

#include <stdbool.h>
#include <stddef.h>

typedef struct Bsim4 Bsim4;

enum {
    BSIM4_PINS = 4,
    BSIM4_MOST = 13,        /* nodes at most, pins included */
    BSIM4_LAST = 2          /* volts across the body's two junctions in the last run, for the next one */
};

/* Make a transistor. `given` is "NAME=VALUE NAME=VALUE", with the names of a .model card and of the line of the
   transistor itself, and TYPE=-1 for a P channel. Lengths are in metres. NULL with the reason in err if a name is
   not one of the model's, or if the values make no transistor. */
Bsim4 *bsim4_make(const char *given, double kelvin, char *err, size_t err_size);
void bsim4_free(Bsim4 *b);

/* Whether a card or a transistor's line can say this */
bool bsim4_knows(const char *name);

int bsim4_nodes(const Bsim4 *b);
/* What node k is: "d", "g", "s", "b", and inside "di", "si", "gi", "gm", "bi", "dbi" or "sbi" */
const char *bsim4_node(const Bsim4 *b, int k);
/* A bit for every node whose voltage can move the current into node `row`, and the same for its charge. A node
   whose second number is 0 holds no charge. */
unsigned bsim4_flows(const Bsim4 *b, int row);
unsigned bsim4_holds(const Bsim4 *b, int row);
/* What the model had to remark on these values, or "" */
const char *bsim4_note(const Bsim4 *b);

/* What the model has worked out about the channel */
typedef struct { double vth, vdsat, gm, gds, gmbs, id; } Bsim4Seen;

/* With v volts on the nodes: i[r] flows from node r into the transistor and q[r] is the charge it holds there, so
   that i[r] + dq[r]/dt leaves the node. g[r * nodes + k] and c[r * nodes + k] are their slopes with v[k]. The sums
   of i and of q over the nodes are zero.

   Newton's method can ask for voltages far from where a transistor ends up. With `last` (BSIM4_LAST numbers, all 0
   before the first run, the caller's to keep) a junction that conducts is held back, and `limited` is set when it
   was. Then i is not yet the current at v but on the tangent from where the junction stopped. Without `last`, v is
   taken as it is. `seen` may be NULL. False if anything came out that is not a number.

   Nothing in a transistor changes when it is asked, so several threads may ask at once. */
bool bsim4_point(const Bsim4 *b, const double *v, double *last, bool *limited, double *i, double *g, double *q, double *c,
                 Bsim4Seen *seen);

/* The charges alone, with v taken as it is: the same as from bsim4_point, for less work */
bool bsim4_charge(const Bsim4 *b, const double *v, double *q);

#endif // BSIM4_PART_H
