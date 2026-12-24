/**
 * Circuit Playground - SPICE files written for another simulator.
 *
 * The dialects of LTspice, PSpice and ngspice look alike and differ in what a line means: ^ is a power in one and
 * exclusive-or in the next, pwr() keeps the sign here and drops it there, and a card's unknown parameter is skipped
 * without a word. So the file is read in full first, as for the sheet, and then written from its meaning: every value
 * worked out, subcircuits opened up, each formula spelled the way the other program understands it, and each model
 * card with the parameters it knows. What could not be carried over is named in the file and in the result.
 */
#ifndef SPICE_OUT_H
#define SPICE_OUT_H

#include "spice_deck.h"

/* The whole new file, to be freed, or NULL if there is no circuit, subcircuit or model card in `text`. Files it includes
   are looked for in `folder`, and `sets` holds NAME=VALUE for parameters of the file. Both may be NULL. A file with a
   circuit in it gives that circuit, any other one its subcircuits and cards. `left` tells what was left out. */
char *spice_convert(const char *text, const char *folder, SpiceKind to, const char *sets, SpiceDeck *left);

/* The same from the file `in` to the file `out`, or to the screen if that is NULL. 0 if all of it was written, 3 if
   something was left out and 1 if nothing was written; `why` then has the reason. The caller frees `left`. */
int spice_convert_file(const char *in, const char *out, SpiceKind to, const char *sets, SpiceDeck *left, char *why, size_t size);

/* The same from the command line: IN [--to ngspice|ltspice|pspice] [-o OUT] [--allow-loss] [NAME=VALUE ...].
   0 if all of it was written, 1 if none was, 3 if something was left out and --allow-loss was not given. */
int spice_convert_command(int argc, char **argv);

#endif // SPICE_OUT_H
