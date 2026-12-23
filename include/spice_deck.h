/**
 * Circuit Playground - circuit files as LTspice, PSpice, ngspice and part makers write them.
 *
 * The netlist reader takes one line per part with its numbers written out. A SPICE file has more to
 * it: lines that carry on after a '+', model cards, parameters, subcircuits inside subcircuits. This
 * turns such a file into the plain form, part by part, so that everything in it ends up on the sheet
 * where it can be seen and changed. What it cannot turn into parts it names.
 */
#ifndef SPICE_DECK_H
#define SPICE_DECK_H

#include <stdbool.h>

typedef struct {
    double celsius;         // Temperature the file asks for, 27 if it does not say
    double span;            // Length of its .tran run in seconds, 0 for none
    char left_out[600];     // What was not carried over, "" if nothing
} SpiceDeck;

/* The plain form of `text`, to be freed, or NULL if the text needs no translation. Files it includes are
   looked for in `folder`, which may be NULL. */
char *spice_deck_read(const char *text, const char *folder, SpiceDeck *deck);

#endif // SPICE_DECK_H
