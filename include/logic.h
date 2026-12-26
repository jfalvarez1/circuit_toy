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

/* A PLL's memory: its oscillator's output, and which way its comparator drives the filter */
enum { PLL_OUT = 1, PLL_UP = 2, PLL_DOWN = 4 };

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

/* Segments a to g, from the lowest bit, that show a code from 0 to 15. After 9 come the letters A to F, the shapes a
   74LS247 gives, or nothing, as on a CD4511. */
typedef enum { DIGIT_HEX, DIGIT_BCD, DIGIT_DECIMAL } DigitCode;
uint8_t logic_digit(unsigned code, DigitCode after_nine);

/* How long a one-shot stays high. */
double logic_pulse_width(const Component *c);

/* A logic cell (COMP_LOGIC_CELL) has one output that follows up to eight inputs. Its terminals are the
   supply, ground, the inputs and then the output. The flip-flops and latches take preset and clear first,
   each acting while it is low, then the clock or gate, then their data. */
typedef enum {
    CELL_BUF, CELL_AND, CELL_OR, CELL_XOR,
    CELL_DFF,           // preset, clear, clock, D: takes D as the clock rises
    CELL_JKFF,          // preset, clear, clock, J, K: acts as the clock falls
    CELL_LATCH,         // preset, clear, gate, D: follows D while the gate is high
    CELL_SR,            // preset, clear, gate, S, R: set or reset while the gate is high
    CELL_KINDS
} LogicCellKind;

#define LOGIC_CELL_INPUTS 8
/* A net shared only by logic cells carries 0 V or 1 V. An input on it reads a 1 from this many volts up. */
#define LOGIC_CELL_LEVEL .5

const char *logic_cell_word(int kind);
/* The kind a netlist's word stands for, as NAND is an AND turned over and DFFN a flip-flop's complement.
   -1 for a word that is none of them. */
int logic_cell_named(const char *word, bool *invert);
int logic_cell_takes(int kind);                 // how many inputs it has to have, 0 for 1 to 8

/* The same questions as logic_pins and logic_clocked, for any part. */
int logic_inputs(const Component *c);
bool logic_waits(const Component *c);

/* What the cell's output is heading for, before any inversion is undone and before its delay. */
bool logic_cell_out(const Component *c, LogicMemory memory);

/* How long the output takes to get there (s). */
double logic_cell_delay(const Component *c, LogicMemory memory, bool rising);

#endif // LOGIC_H
