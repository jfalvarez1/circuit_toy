#ifndef SPICE_H
#define SPICE_H

#include <stdbool.h>
#include <stddef.h>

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

// Parse one SPICE value with its suffix ("4.7u", "1MEG", "10n", "1e-9"). Returns false if the
// text is not a number. Exposed for the tests and for the properties panel.
bool spice_parse_value(const char *text, double *out);

#endif // SPICE_H
