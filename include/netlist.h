/**
 * Circuit Playground - build a circuit from a written-down one
 *
 * The companion course does not hand a reader a netlist file; it hands them a table of parts,
 * values and connections. This turns that table - or anything shaped like it - into a circuit
 * on the canvas, one line per part:
 *
 *     R1   in vm1     10k
 *     RF   vm1 out    3k
 *     VIN  in 0       DC 1.0
 *     E1   out 0 in vm1   100k
 *
 * Node names are the linking mechanism: anything sharing a name is one wire, and 0, GND and
 * GROUND are the reference. Nothing is routed, because nothing needs to be - the names do the
 * joining, which is exactly what the table means.
 *
 * This is deliberately not a SPICE reader. It accepts the subset the course actually uses and
 * says clearly what it could not place, rather than pretending to a compatibility it has not
 * got. src/spice.c remains the importer for vendor .SUBCKT model libraries.
 */

#ifndef NETLIST_H
#define NETLIST_H

#include "circuit.h"

/* Place every part the text describes into `circuit`, which is NOT cleared first - so a table
   can be pasted into an existing sheet. Returns how many parts were placed, or -1 if nothing
   could be. `err` gets a line naming what was skipped and why. */
int netlist_build(Circuit *circuit, const char *text, char *err, size_t err_size);

/* For the inside of a block: `plain` comes from the SPICE reader and is taken as it is, and `err` says
   nothing about loose ends, which its pins are. */
int netlist_build_inside(Circuit *circuit, const char *plain, char *err, size_t err_size);

/* The same as netlist_build, reading the text from a file. */
int netlist_build_file(Circuit *circuit, const char *path, char *err, size_t err_size);

/* Whether `name` is a transistor of this program's own on a Q line, as NPN or NPN_DARLINGTON, that needs no model
   card, and whether the line of the transistor `name` takes `setting` after it. */
bool netlist_own_transistor(const char *name);
bool netlist_transistor_takes(const char *name, const char *setting);

/* CLI only. A .scope DURATION [steps=N] NET ... line requests a finite
   preview. The optional integration budget is independent of decimation. */
typedef struct {
    double span;
    int steps;
} NetlistPreview;

// Set ac_preview false to reserve bare AC magnitudes for small-signal analysis.
int netlist_build_preview(Circuit *circuit, const char *path, char *err, size_t err_size,
                          NetlistPreview *preview, bool ac_preview);

/* Overrides for an imported drawing. Neither writes to the source file. */
bool netlist_ac_series(Circuit *c, const char *ohms, char *message, size_t size);
bool netlist_external_mos_caps(Circuit *c);
bool netlist_edge_warning(const Circuit *c, double dt, char *message, size_t size);
bool netlist_scope(Circuit *c, const char *spec, NetlistPreview *preview);

/* Monitor complementary stages during a fixed-step import preview. */
typedef struct {
    struct {
        const Component *high, *low;
        int both_on;
        bool high_off, low_off;
    } pairs[MAX_COMPONENTS];
    int count, samples;
} NetlistBridges;

void netlist_find_bridges(Circuit *c, NetlistBridges *bridges);
void netlist_sample_bridges(NetlistBridges *bridges);
int netlist_bridge_overlap(const NetlistBridges *bridges, char *message, size_t size);

#endif // NETLIST_H
