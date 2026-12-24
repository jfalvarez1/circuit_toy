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
#include "types.h"

typedef struct {
    double celsius;         // Temperature the file asks for, 27 if it does not say
    double span;            // Length of its .tran run in seconds, 0 for none
    char left_out[600];     // What was not carried over, "" if nothing
    char look_at[600];      // The nets its .print, .plot, .probe and .save lines name, with a blank before each
} SpiceDeck;

/* The plain form of `text`, to be freed, or NULL if the text needs no translation. Files it includes are
   looked for in `folder`, which may be NULL. */
char *spice_deck_read(const char *text, const char *folder, SpiceDeck *deck);

/* The subcircuits in a file, one at a time */
typedef struct SpiceFile SpiceFile;

typedef struct {
    char name[64];
    bool used;                                              // Another one in the file is made of it
    int pins;                                               // May be more than there is room for below
    char pin[MAX_SUBCIRCUIT_PINS][NET_NAME_MAX];            // What the file calls them
    char net[MAX_SUBCIRCUIT_PINS][NET_NAME_MAX];            // The net each is on in the plain form
} SpiceBlock;

SpiceFile *spice_file_open(const char *text, const char *folder);
void spice_file_close(SpiceFile *file);
/* The k-th that is not itself inside another, in the order of the file. False past the last one. */
bool spice_file_block(SpiceFile *file, int k, SpiceBlock *block);
/* The plain form of what is in it, to be freed, or NULL if there is no memory for it. */
char *spice_file_inside(SpiceFile *file, int k, SpiceDeck *deck);

#endif // SPICE_DECK_H
