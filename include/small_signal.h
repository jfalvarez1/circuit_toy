/**
 * Circuit Playground - what a circuit does with a small signal.
 *
 * Every part is taken to be linear about the operating point, and the circuit is solved in phasors, one frequency at a
 * time. Nothing is stepped through time, so a thousand frequencies take milliseconds.
 */
#ifndef SMALL_SIGNAL_H
#define SMALL_SIGNAL_H

#include "simulation.h"

/* Whether a part has a model for it. A timer, a flip-flop or a relay has none. */
bool small_signal_knows(const Component *p);
/* The first part of a simulation without one, or NULL */
const Component *small_signal_gap(const Simulation *sim);

/* What a response is measured from: the first sine source that does something, or else the first source of another wave.
   NULL if there is none. */
Component *small_signal_input(const Circuit *c);
/* A sine source that moves with the input: one of the same frequency, or one that a netlist gives an AC value too */
bool small_signal_joins(const Component *input, const Component *p);
/* The size that a sine source has for this, in volts or amperes */
double small_signal_size(const Component *p);

/* Forget what is only for the start of a run, such as a capacitor's starting voltage */
void small_signal_drop_starts(Circuit *c);

/* All unknowns of the simulation at `hz`, whose operating point has to be there: the real parts, then the imaginary ones.
   With an input that is the response to 1 V from it, and without one to every source at its own AC value. NULL if it
   cannot be worked out, with the reason in `why`. */
Vector *small_signal_solve(Simulation *sim, double hz, const Component *input, char *why, size_t room);

/* The current into one pin of a part in such an answer. False if it cannot be told from that of another of its pins. */
bool small_signal_current(Simulation *sim, const Vector *v, double hz, const Component *p, int pin, double *re, double *im);

/* Volts per root hertz at a row of the matrix, from the noise of the parts, and the resistance that one sees there if `ohms` is
   not NULL. NAN if it cannot be worked out. */
double small_signal_noise(Simulation *sim, double hz, int row, double *ohms, char *why, size_t room);
/* The parts that make noise in life and none here, by their names. Returns how many there are. */
int small_signal_silent(const Simulation *sim, char *names, size_t room);

#endif
