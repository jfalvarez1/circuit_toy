/**
 * Circuit Playground - parts whose equations are a Verilog-A module (see veriloga.h)
 *
 * A part says which text its module is in, what the module is called, and what its parameters are. The texts stay
 * in a library for as long as the program runs, and go into the file of every circuit that uses them. A text is
 * known by a number made from what is in it, so the same text is only there once, whichever file brings it.
 *
 * What a module comes to with certain parameters at a certain temperature is a card. Parts that are set the same
 * share one. Cards are never changed and never thrown away, so a copy of a part may use its card on any thread.
 */
#ifndef VA_PART_H
#define VA_PART_H

#include <stdbool.h>
#include <stddef.h>

#include "component.h"
#include "veriloga.h"

typedef unsigned long long VaId;            /* 0: a module that comes with the program, or no settings */

/* Read a text and keep it. 0 with a reason in err if it has a mistake in it. `open` gets what it includes. */
VaId va_keep(const char *text, const char *called, VaOpen open, void *context, char *err, size_t err_size);
VaId va_keep_file(const char *path, char *err, size_t err_size);
/* Settings that many parts share, "NAME=VALUE NAME=VALUE" */
VaId va_keep_settings(const char *settings);
const char *va_settings(VaId id);

/* The module of this name in a text. The second looks through all of them, the latest first. */
const VaModule *va_kept(VaId source, const char *module);
const VaModule *va_find(const char *module, VaId *source);
const char *va_source_name(VaId source);
/* The modules in one text, for lists. NULL after the last. */
const VaModule *va_kept_at(VaId source, int k);

bool va_has(const VaModule *module, const char *param);

/* Make a part an instance of a module with this many of its ports connected. */
void va_become(Component *part, VaId source, const VaModule *module, int ports);
/* Get the card ready. False with a reason if the module is not there or does not accept its parameters. */
bool va_ready(Component *part, char *err, size_t err_size);
/* What there is to know about it with these settings, or "". Nothing before it was ready once. */
const char *va_note(const Component *part);
/* The unknowns it needs besides the voltages of its pins */
int va_rows(const Component *part);
/* Which of those is rate i, or -1. The number of them is va_rates(). */
int va_rate_row(const Component *part, int i);
int va_rates(const Component *part);
/* The same for its inner nodes, -1 after the last */
int va_inner_row(const Component *part, int i);
/* Whether it integrates something over time. Such a part has no small-signal form here. */
bool va_integrates(const Component *part);
int va_leaks(const Component *part, int pair[2][2]);
unsigned long long va_charged(const Component *part, int i);
/* n holds the rows of the pins, counted from 1, and 0 for ground. first is the row of its first other unknown. */
void va_stamp(Component *part, Matrix *A, Vector *b, const int *n, int first, const Vector *trial, double dt, double time,
              double theta);
/* Where pin k of so many is drawn, from the middle of the part */
void va_pin_place(int pins, int k, float *dx, float *dy);

/* With a saved circuit: the text or the settings of this number as a line, which the caller frees. NULL if there is
   nothing to save. */
char *va_save(VaId id);
/* Take in such a line. False if it is something else. */
bool va_load(const char *line);
/* Forget everything. No part may be left that uses any of it. */
void va_forget(void);

#endif // VA_PART_H
