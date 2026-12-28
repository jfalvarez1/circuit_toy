/**
 * Circuit Playground - blocks: a circuit drawn as one part.
 *
 * The definitions are in g_subcircuit_library. They come from Ctrl+G, from a SPICE file, from the
 * templates and from saved circuits, and all of them arrive through the functions here.
 */
#ifndef BLOCKS_H
#define BLOCKS_H

#include <stdbool.h>
#include "circuit.h"
#include "component.h"

/* Put the parts of `c`, or only the selected ones, into `def`. The caller has named its pins and set each
   one's internal_node_id to a node of `c`, or to -1 for a pin that goes nowhere. False if there is nothing
   to put in. */
bool block_define(SubCircuitDef *def, Circuit *c, bool selected);

/* Give the pins their places around the block by what they are called: supplies on top, grounds below,
   outputs on the right. Sets the size of the block to match. */
void block_lay_out(SubCircuitDef *def);

/* Draw the nets of a definition between its parts, which are on the sheet `c` already. net[i][t] is the net of pin t of
   part i. A definition holds no wires, so they are made here: one where there is a clear way from pin to pin, and the
   name of the net on both ends where there is none. No wire crosses another, a part or a pin it does not belong to. */
void block_draw_wires(Circuit *c, const SubCircuitDef *def, int (*net)[MAX_TERMINALS]);

/* Add a definition to the library, which takes over its memory. One that is there already is not added
   twice. Returns its id, or 0 if the library is full. */
int block_keep(SubCircuitDef *def);

/* The latest definition of that name, whatever its case, or NULL. One that was made with parameters of its
   own (spice_block_with) is not found by its name. */
const SubCircuitDef *block_called(const char *name);

/* Make `part`, a new COMP_SUBCIRCUIT that is not on a sheet yet, a block of this kind. */
void block_become(Component *part, const SubCircuitDef *def);

/* The definitions that the blocks on a sheet need, as lines of text with no quote or backslash in them, to
   be saved along with it. NULL if there are none. To be freed. */
char *blocks_save(const Circuit *c);

/* Add those definitions to the library and point the blocks of a sheet that was just read at them. `text`
   is NULL for a file from before they were saved, whose blocks are then looked up by name. */
void blocks_load(Circuit *c, const char *text);

#endif // BLOCKS_H
