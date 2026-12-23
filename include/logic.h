/**
 * Circuit Playground - Clocked and coded logic
 *
 * Flip-flops, latches, counters, shift registers, selectors, decoders, adders and the small converters.
 * Each is a set of input bits, a register, and outputs that follow from the two. Nothing here knows
 * about nodes or time: component.c reads the pins, and calls logic_next at the moment one crosses its
 * level.
 */

#ifndef LOGIC_H
#define LOGIC_H

#include "component.h"

/* The terminals of a part, in the order of its input bits and of its outputs. */
typedef struct {
    int inputs, in[4];
    int outputs, out;       // The outputs are a run of terminals starting here
} LogicPins;

/* No inputs means the part is not one of these. */
const LogicPins *logic_pins(ComponentType type);

/* Does it wait for a clock edge? The rest follow their inputs directly, as gates do. */
bool logic_clocked(ComponentType type);

/* How far input `bit` is past the level that makes it a 1, given the voltage on every terminal. */
double logic_level(const Component *c, const double *v, int bit);
unsigned logic_read(const Component *c, const double *v);

/* The part's memory once its inputs read `in`. An edge takes the data that was there before it, so parts
   that share a clock pass their bits along one at a time. */
LogicMemory logic_next(const Component *c, LogicMemory memory, unsigned in);

/* Is output k a 1? */
bool logic_out(const Component *c, LogicMemory memory, int k);

/* How long a one-shot stays high. */
double logic_pulse_width(const Component *c);

#endif // LOGIC_H
