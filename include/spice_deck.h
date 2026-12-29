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
#include <stddef.h>
#include "types.h"
#include "study.h"

/* The simulators a file can be written for, see spice_out.h */
typedef enum { SPICE_HERE, SPICE_NGSPICE, SPICE_LTSPICE, SPICE_PSPICE } SpiceKind;

/* One .step line, or a .temp with more than one value */
typedef struct {
    char name[STUDY_NAME];  // "r", "temp", "V1" or "DM(IS)"
    int count;
    double *value;          // From the least to the greatest
} SpiceStep;

typedef struct {
    double celsius;         // Temperature the file asks for, 27 if it does not say
    bool spice_temp;        // the file sets a temperature or holds something worked out at one
    bool failed;            // True when translation failed fatally (do not fall back to raw SPICE text)
    double span;            // Length of its .tran run in seconds, 0 for none
    char *left_out;         // What was not carried over, one thing to a line, or NULL if nothing
    int lefts;              // How many
    char look_at[600];      // The nets its .print, .plot, .probe and .save lines name, with a blank before each
    char refused[200];      // Why a parameter given to spice_file_open_set cannot be as given, "" if all of them can
    char unread[400];       // Those of them that the file never defines and the block did not read, a blank before each
    char *asks;             // What it measures and in which runs, the lines of a Study. NULL if it does neither
    int steps;              // Its .step lines. The first goes round fastest
    SpiceStep step[STUDY_AXES];
} SpiceDeck;

/* The plain form of `text`, to be freed, or NULL if the text needs no translation. Files it includes are
   looked for in `folder`, which may be NULL. */
char *spice_deck_read(const char *text, const char *folder, SpiceDeck *deck);
/* The same for another run of its .step lines: `pick` has a value for each of them. */
char *spice_deck_read_run(const char *text, const char *folder, const double *pick, SpiceDeck *deck);
/* Every file read from now on runs at this temperature, whatever it asks for itself. */
void spice_deck_run_at(double celsius);
/* Frees the list in it. */
void spice_deck_done(SpiceDeck *deck);
/* Writes what was left out as "a; b; c", or as much of it as fits followed by "and 12 more". */
void spice_deck_left(const SpiceDeck *deck, char *out, size_t size);

/* The subcircuits in a file, one at a time */
typedef struct SpiceFile SpiceFile;

typedef struct {
    char name[64];
    bool used;                                              // Another one in the file is made of it
    bool locked;                                            // Its inside is encrypted
    int pins;                                               // May be more than there is room for below
    char pin[MAX_SUBCIRCUIT_PINS][NET_NAME_MAX];            // What the file calls them
    char net[MAX_SUBCIRCUIT_PINS][NET_NAME_MAX];            // The net each is on in the plain form
    char params[512];                                       // Its parameters as written, "NAME=VALUE NAME=VALUE"
} SpiceBlock;

SpiceFile *spice_file_open(const char *text, const char *folder);
void spice_file_close(SpiceFile *file);
/* The k-th that is not itself inside another, in the order of the file. False past the last one. */
bool spice_file_block(SpiceFile *file, int k, SpiceBlock *block);

/* How many lines beside its subcircuits could be parts. A title is none, and neither are the marks between them. */
int spice_file_beside(SpiceFile *file);
/* The plain form of what is in it, to be freed, or NULL if there is no memory for it. */
char *spice_file_inside(SpiceFile *file, int k, SpiceDeck *deck);

/* The same for spice_out.c, which writes the file for another simulator. Transistors, diodes, sources and switches keep
   their cards and stay lines of SPICE with every value worked out. Such a line starts with '=' and has a tab after its
   nets. `sets` holds NAME=VALUE for parameters of the file, or is NULL. */
SpiceFile *spice_file_open_for(const char *text, const char *folder, SpiceKind to, const char *sets);
/* What stands outside the subcircuits, and how many parts that is. */
char *spice_file_main(SpiceFile *file, SpiceDeck *deck, int *parts);
/* The file with parameters set for one of its blocks, "NAME=VALUE NAME=VALUE": the block's own parameters, a
   .param of the file, or a name that the block uses and nothing defines. spice_file_inside then says in
   SpiceDeck.refused which one has a value that does not work out, and in SpiceDeck.unread which were for a name
   the file never defines and were not read: a name may go unread because of what the others were set to. */
SpiceFile *spice_file_open_set(const char *text, const char *folder, const char *sets);
/* The cards outside the subcircuits that nothing has used yet. */
char *spice_file_cards(SpiceFile *file, SpiceDeck *deck);

#endif // SPICE_DECK_H
