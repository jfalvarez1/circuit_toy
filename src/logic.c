/**
 * Circuit Playground - Clocked and coded logic
 */

#include "logic.h"
#include <float.h>
#include <math.h>
#include <string.h>

static const LogicPins PINS[COMP_TYPE_COUNT] = {
    [COMP_D_FLIPFLOP]   = {2, {0, 1}, 2, 2},            // D, CLK
    [COMP_JK_FLIPFLOP]  = {3, {0, 2, 1}, 2, 3},         // J, K, CLK
    [COMP_T_FLIPFLOP]   = {1, {0}, 2, 1},
    [COMP_SR_LATCH]     = {2, {0, 1}, 2, 2},            // S, R
    [COMP_COUNTER]      = {2, {0, 1}, 5, 2},            // CLK, RST
    [COMP_SHIFT_REG]    = {2, {0, 1}, 2, 2},            // DIN, CLK
    [COMP_SHIFT8]       = {4, {0, 2, 3, 4}, 1, 1},      // D, CLK, /CS, and the supply
    [COMP_MUX_2TO1]     = {3, {0, 1, 2}, 1, 3},         // A, B, SEL
    [COMP_DEMUX_1TO2]   = {2, {0, 1}, 2, 2},            // IN, SEL
    [COMP_DECODER]      = {1, {0}, 3, 1},
    [COMP_BCD_DECODER]  = {4, {0, 1, 2, 3}, 7, 4},      // A is the lowest bit
    [COMP_HALF_ADDER]   = {2, {0, 1}, 2, 2},
    [COMP_FULL_ADDER]   = {3, {0, 1, 2}, 2, 3},
    [COMP_TRISTATE_BUF] = {2, {0, 2}, 1, 1},            // IN, EN
    [COMP_ADC]          = {3, {0, 0, 0}, 2, 2},         // One comparator for each step of the reference
    [COMP_DAC]          = {2, {0, 1}, 1, 2},
    [COMP_MONOSTABLE]   = {1, {0}, 2, 1},
    [COMP_PLL]          = {2, {0, 1}, 2, 2},            // IN, FB
};

const LogicPins *logic_pins(ComponentType type) {
    return &PINS[type > COMP_NONE && type < COMP_TYPE_COUNT ? type : COMP_NONE];
}

bool logic_clocked(ComponentType type) {
    switch (type) {
        case COMP_D_FLIPFLOP: case COMP_JK_FLIPFLOP: case COMP_T_FLIPFLOP: case COMP_COUNTER:
        case COMP_SHIFT_REG: case COMP_SHIFT8: case COMP_MONOSTABLE: case COMP_PLL: return true;
        default: return false;
    }
}

double logic_level(const Component *c, const double *v, int bit) {
    if (c->type == COMP_LOGIC_CELL) {
        /* A net shared only with other cells carries 0 V or 1 V. On a net of volts an input reads 0 below
           one level and 1 above another, and keeps the reading it had while it is between them. */
        if (!(c->props.logic_cell.volts_in >> bit & 1)) return v[2 + bit] - LOGIC_CELL_LEVEL;
        bool one = c->logic.in >> bit & 1;
        return v[2 + bit] - v[1] - (one ? c->props.logic_cell.v_low : c->props.logic_cell.v_high);
    }
    double in = v[PINS[c->type].in[bit]];
    switch (c->type) {
        case COMP_SHIFT8:                               // Its levels come from its supply pins
            if (bit == 3) return v[4] > v[5] ? v[4] - v[5] : fmin(v[4] - v[5], -DBL_MIN);
            return in - (v[4] + v[5]) / 2;
        case COMP_COUNTER:     return in - c->props.counter.v_threshold;
        case COMP_BCD_DECODER: return in - c->props.bcd_decoder.v_threshold;
        case COMP_MONOSTABLE:  return in - c->props.timer_555.vcc / 2;
        case COMP_PLL:         return in - c->props.pll.vdd / 2;
        case COMP_ADC:         return in - v[1] * (bit + 1) / 4;
        case COMP_DAC:         return in - 2.5;
        default:               return in - c->props.logic_gate.v_threshold;
    }
}

unsigned logic_read(const Component *c, const double *v) {
    unsigned in = 0;
    for (int bit = 0, bits = logic_inputs(c); bit < bits; bit++)
        if (logic_level(c, v, bit) >= 0) in |= 1u << bit;
    return in;
}

LogicMemory logic_next(const Component *c, LogicMemory m, unsigned in) {
    unsigned was = m.in, rose = in & ~was;
    m.in = (uint8_t)in;
    switch (c->type) {
        case COMP_D_FLIPFLOP: if (rose & 2) m.bits = was & 1; break;
        case COMP_JK_FLIPFLOP:
            if (rose & 4) m.bits = (was & 3) == 3 ? !m.bits : (was & 3) ? was & 1 : m.bits;
            break;
        case COMP_T_FLIPFLOP: if (rose) m.bits = !m.bits; break;
        case COMP_SR_LATCH: if (in) m.bits = !(in & 2); break;          // Reset wins
        case COMP_SHIFT_REG: if (rose & 2) m.bits = (m.bits << 1 | (was & 1)) & 3; break;
        case COMP_SHIFT8:
            /* The clock is followed even when the part is not selected. Otherwise selecting it while the
               clock is high would look like an edge. */
            if (!(in & 8)) m.bits = 0;
            else if ((rose & 2) && (was & 8) && !(was & 4)) m.bits = (m.bits << 1 | (was & 1)) & 0xff;
            break;
        case COMP_COUNTER:
            if (in & 2) {
                m.bits = 0;
                m.wrapped = false;
            } else if (rose & 1) {
                int modulus = c->props.counter.modulus > 0 ? c->props.counter.modulus : 10;
                if (++m.bits >= modulus) {
                    m.bits = 0;
                    m.wrapped = true;
                }
            }
            break;
        case COMP_MONOSTABLE: if (rose) m.bits = 1; break;              // component.c ends the pulse
        case COMP_PLL:                  /* component.c turns its oscillator */
            if (rose & 1) m.bits = m.bits & PLL_DOWN ? m.bits & ~PLL_DOWN : m.bits | PLL_UP;
            if (rose & 2) m.bits = m.bits & PLL_UP ? m.bits & ~PLL_UP : m.bits | PLL_DOWN;
            break;
        case COMP_LOGIC_CELL: {
            unsigned fell = was & ~in, data = was >> 3, level = in >> 3;
            switch (c->props.logic_cell.kind) {
                case CELL_DFF: if (rose & 4) m.bits = data & 1; break;
                case CELL_JKFF:
                    if (fell & 4) m.bits = (data & 3) == 3 ? !(m.bits & 1) : (data & 3) ? data & 1 : m.bits;
                    break;
                case CELL_LATCH: if (in & 4) m.bits = level & 1; break;
                case CELL_SR: if ((in & 4) && (level & 3)) m.bits = (level & 3) == 1; break;    // After both, reset
                default: break;
            }
            /* Preset and clear hold the register for as long as they are low. */
            if (c->props.logic_cell.kind >= CELL_DFF && (in & 3) != 3) m.bits = !(in & 1);
            break;
        }
        default: break;
    }
    return m;
}

uint8_t logic_digit(unsigned code, DigitCode after_nine) {
    static const uint8_t digit[10] = { 0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F };
    static const uint8_t after[3][6] = {
        [DIGIT_HEX] = { 0x77, 0x7C, 0x39, 0x5E, 0x79, 0x71 },       // A b C d E F
        [DIGIT_BCD] = { 0x58, 0x4C, 0x62, 0x69, 0x78, 0x00 },
        [DIGIT_DECIMAL] = { 0 },
    };
    code &= 15;
    return code < 10 ? digit[code] : after[after_nine][code - 10];
}

bool logic_out(const Component *c, LogicMemory m, int k) {
    unsigned in = m.in, a = in & 1, b = in >> 1 & 1, carry = in >> 2 & 1;
    switch (c->type) {
        case COMP_SHIFT_REG: return m.bits >> k & 1;
        case COMP_SHIFT8:    return m.bits >> 7 & 1;
        /* CARRY is high for the whole of count 0, so the next digit up sees one rising edge as this one
           rolls over. It waits for the first roll-over: every counter starts at 0, and without that a
           chain would clock itself once at the start. */
        case COMP_COUNTER:      return k < 4 ? m.bits >> k & 1 : !m.bits && m.wrapped;
        case COMP_PLL:          return k ? !(m.bits & (PLL_UP | PLL_DOWN)) : m.bits & PLL_OUT;
        case COMP_MUX_2TO1:     return carry ? b : a;
        case COMP_DEMUX_1TO2:   return a && (unsigned)k == b;
        case COMP_DECODER:      return (unsigned)k == a;
        case COMP_HALF_ADDER:   return k ? a && b : a != b;
        case COMP_FULL_ADDER:   return k ? a + b + carry > 1 : (a + b + carry) & 1;
        case COMP_TRISTATE_BUF: return a;
        case COMP_ADC:          return (a + b + carry) >> k & 1;
        case COMP_BCD_DECODER:
            return (logic_digit(in, c->props.bcd_decoder.bcd ? DIGIT_BCD : DIGIT_HEX) >> k & 1) != c->props.bcd_decoder.active_low;
        default: return (m.bits & 1) != (unsigned)k;        // Q and its complement
    }
}

static const struct { const char *word; int takes; } CELLS[CELL_KINDS] = {
    [CELL_BUF] = {"BUF", 1}, [CELL_AND] = {"AND", 0}, [CELL_OR] = {"OR", 0}, [CELL_XOR] = {"XOR", 2},
    [CELL_DFF] = {"DFF", 4}, [CELL_JKFF] = {"JKFF", 5}, [CELL_LATCH] = {"LATCH", 4}, [CELL_SR] = {"SR", 5},
};

const char *logic_cell_word(int kind) { return kind >= 0 && kind < CELL_KINDS ? CELLS[kind].word : ""; }
int logic_cell_takes(int kind) { return kind >= 0 && kind < CELL_KINDS ? CELLS[kind].takes : 0; }

int logic_cell_named(const char *word, bool *invert) {
    static const struct { const char *word; int kind; } turned[] = {
        {"INV", CELL_BUF}, {"NAND", CELL_AND}, {"NOR", CELL_OR}, {"XNOR", CELL_XOR},
        {"DFFN", CELL_DFF}, {"JKFFN", CELL_JKFF}, {"LATCHN", CELL_LATCH}, {"SRN", CELL_SR},
    };
    for (int kind = 0; kind < CELL_KINDS; kind++)
        if (!_stricmp(word, CELLS[kind].word)) { *invert = false; return kind; }
    for (size_t k = 0; k < sizeof turned / sizeof *turned; k++)
        if (!_stricmp(word, turned[k].word)) { *invert = true; return turned[k].kind; }
    return -1;
}

int logic_inputs(const Component *c) {
    if (c->type != COMP_LOGIC_CELL) return PINS[c->type].inputs;
    int n = c->props.logic_cell.inputs;
    return n < 1 ? 1 : n > LOGIC_CELL_INPUTS ? LOGIC_CELL_INPUTS : n;
}

bool logic_waits(const Component *c) {
    if (c->type != COMP_LOGIC_CELL) return logic_clocked(c->type);
    return c->props.logic_cell.kind == CELL_DFF || c->props.logic_cell.kind == CELL_JKFF;
}

bool logic_cell_out(const Component *c, LogicMemory m) {
    unsigned in = m.in, all = (1u << logic_inputs(c)) - 1, data = in >> 3;
    bool q;
    switch (c->props.logic_cell.kind) {
        case CELL_BUF: q = in & 1; break;
        case CELL_AND: q = (in & all) == all; break;
        case CELL_OR:  q = in & all; break;
        case CELL_XOR: q = (in ^ in >> 1) & 1; break;
        default:
            if (!(in & 3)) return true;             // Preset and clear together: Q and its complement are both high
            q = (in & 3) != 3 ? !(in & 1) : m.bits & 1;
            /* An open latch shows its data before the register has taken it, as at an operating point. */
            if ((in & 7) == 7 && c->props.logic_cell.kind == CELL_LATCH) q = data & 1;
            if ((in & 7) == 7 && c->props.logic_cell.kind == CELL_SR && (data & 3)) {
                if ((data & 3) == 3) return true;   // Set and reset together: Q and its complement are both high
                q = (data & 3) == 1;
            }
            break;
    }
    return q != c->props.logic_cell.invert;
}

double logic_cell_delay(const Component *c, LogicMemory m, bool rising) {
    bool forced = c->props.logic_cell.kind >= CELL_DFF && (m.in & 3) != 3;
    double t = forced ? (rising ? c->props.logic_cell.t_set_rise : c->props.logic_cell.t_set_fall)
                      : (rising ? c->props.logic_cell.t_rise : c->props.logic_cell.t_fall);
    return t > 0 ? t : 0;
}

/* A 555 one-shot runs until its capacitor has charged to two thirds of the supply. */
double logic_pulse_width(const Component *c) {
    return log(3) * c->props.timer_555.r1 * c->props.timer_555.c;
}
