#ifndef SPICE_H
#define SPICE_H

#include <stdbool.h>
#include <stddef.h>
#include "component.h"

/* ---------------------------------------------------------------------------------------
   Part makers' SPICE models as blocks.

   A maker publishes a part as a subcircuit: a capacitor is a ladder of R, L and C, an op-amp
   some fifty parts with formulas among them. Each .subckt of a file becomes a block in My
   Circuits, placed and solved like any made with Ctrl+G. What the reader understands is the
   same as for a whole circuit file, see spice_deck.h and docs/NETLISTS.md. What it does not
   understand it names.
   --------------------------------------------------------------------------------------- */

/* Make blocks of the subcircuits in a file. In a file of more than a few, those that only serve
   the others are left out: each block holds its own copy of them. Returns how many blocks came of
   it, or -1 if the file could not be read. `err` receives what to tell the user in either case. */
int spice_import_file(const char *path, char *err, size_t err_size);

// Same, from a netlist already in memory.
int spice_import_text(const char *text, char *err, size_t err_size);

/* The block that `def` is, made with these parameters in place of its file's own: "GAIN=5 MODE=1". A name that the
   file uses and never defines can be given too. Returns the id of that block, an earlier one where the parameters
   are the same, and the block as the file gives it for no parameters. 0 with the reason in `err` if a parameter
   cannot be as given, or if the file has not been opened since the program started. */
int spice_block_with(const SubCircuitDef *def, const char *settings, char *err, size_t err_size);
/* Make a block that is on a sheet the one with these parameters. False with the reason, and it stays as it is. */
bool spice_block_set(Component *part, const char *settings, char *err, size_t err_size);
/* A block's parameters as its file gives them, "GAIN=2 MODE=0", with =? for a name the file uses and never
   defines. "" if there are none, or the file has not been opened since the program started. */
const char *spice_block_params(const SubCircuitDef *def);
/* Forget the files that blocks came from. The blocks stay. */
void spice_forget(void);

// Parse one SPICE value with its suffix ("4.7u", "1MEG", "10n", "1e-9"). Returns false if the
// text is not a number. Exposed for the tests and for the properties panel.
bool spice_parse_value(const char *text, double *out);

#endif // SPICE_H
