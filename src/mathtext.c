/*
 * Circuit Playground - small LaTeX-subset math typesetter
 *
 * Recursive-descent parser and TeX-style box layout engine.
 * Metrics come from Cambria Math (upright) and Cambria Italic, measured in em
 * units, so headless geometry/layout audits and on-screen/SVG rendering agree
 * on every bounding box.
 */

#include "mathtext.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define MATH_AXIS 0.29f
#define MATH_MAX_DEPTH 16

typedef struct {
    uint32_t cp;
    MathGlyphStyle style;
    float adv;  /* horizontal advance in em */
    float ox;   /* ink left offset from baseline origin in em */
    float bbx;  /* ink width in em */
    float oy;   /* ink top above baseline in em */
    float bby;  /* ink height in em */
} GlyphSpec;

/* Shared glyph inventory and Cambria metrics (in units of em).
   Order:
     0..94   : upright ASCII 0x20..0x7E
     95..120 : italic A..Z
     121..146: italic a..z
     147..157: upright uppercase Greek
     158..180: italic lowercase Greek
     181..203: upright math symbols & operators */
static const GlyphSpec g_glyphs[] = {
    /* Upright ASCII 0x20..0x7E */
    { 0x20, MATH_STYLE_UPRIGHT, 0.24f,  0.00f, 0.00f, 0.00f, 0.00f }, /* ' ' */
    { 0x21, MATH_STYLE_UPRIGHT, 0.33f,  0.08f, 0.17f, 0.68f, 0.69f }, /* '!' */
    { 0x22, MATH_STYLE_UPRIGHT, 0.40f,  0.05f, 0.30f, 0.68f, 0.25f }, /* '"' */
    { 0x23, MATH_STYLE_UPRIGHT, 0.56f,  0.04f, 0.48f, 0.68f, 0.68f }, /* '#' */
    { 0x24, MATH_STYLE_UPRIGHT, 0.55f,  0.05f, 0.45f, 0.74f, 0.84f }, /* '$' */
    { 0x25, MATH_STYLE_UPRIGHT, 0.89f,  0.05f, 0.78f, 0.68f, 0.74f }, /* '%' */
    { 0x26, MATH_STYLE_UPRIGHT, 0.72f,  0.05f, 0.62f, 0.68f, 0.69f }, /* '&' */
    { 0x27, MATH_STYLE_UPRIGHT, 0.24f,  0.05f, 0.14f, 0.69f, 0.26f }, /* '\'' */
    { 0x28, MATH_STYLE_UPRIGHT, 0.42f,  0.09f, 0.30f, 0.71f, 0.93f }, /* '(' */
    { 0x29, MATH_STYLE_UPRIGHT, 0.42f,  0.02f, 0.30f, 0.71f, 0.93f }, /* ')' */
    { 0x2A, MATH_STYLE_UPRIGHT, 0.48f,  0.05f, 0.38f, 0.68f, 0.38f }, /* '*' */
    { 0x2B, MATH_STYLE_UPRIGHT, 0.75f,  0.07f, 0.60f, 0.60f, 0.63f }, /* '+' */
    { 0x2C, MATH_STYLE_UPRIGHT, 0.21f,  0.01f, 0.15f, 0.11f, 0.25f }, /* ',' */
    { 0x2D, MATH_STYLE_UPRIGHT, 0.33f,  0.05f, 0.23f, 0.30f, 0.08f }, /* '-' */
    { 0x2E, MATH_STYLE_UPRIGHT, 0.21f,  0.05f, 0.10f, 0.11f, 0.11f }, /* '.' */
    { 0x2F, MATH_STYLE_UPRIGHT, 0.49f,  0.03f, 0.43f, 0.70f, 0.91f }, /* '/' */
    { 0x30, MATH_STYLE_UPRIGHT, 0.55f,  0.06f, 0.42f, 0.68f, 0.69f }, /* '0' */
    { 0x31, MATH_STYLE_UPRIGHT, 0.55f,  0.08f, 0.40f, 0.68f, 0.68f }, /* '1' */
    { 0x32, MATH_STYLE_UPRIGHT, 0.55f,  0.07f, 0.40f, 0.68f, 0.68f }, /* '2' */
    { 0x33, MATH_STYLE_UPRIGHT, 0.55f,  0.07f, 0.40f, 0.68f, 0.69f }, /* '3' */
    { 0x34, MATH_STYLE_UPRIGHT, 0.55f,  0.04f, 0.47f, 0.67f, 0.67f }, /* '4' */
    { 0x35, MATH_STYLE_UPRIGHT, 0.55f,  0.07f, 0.40f, 0.70f, 0.71f }, /* '5' */
    { 0x36, MATH_STYLE_UPRIGHT, 0.55f,  0.06f, 0.44f, 0.68f, 0.69f }, /* '6' */
    { 0x37, MATH_STYLE_UPRIGHT, 0.55f,  0.07f, 0.43f, 0.67f, 0.67f }, /* '7' */
    { 0x38, MATH_STYLE_UPRIGHT, 0.55f,  0.05f, 0.44f, 0.68f, 0.69f }, /* '8' */
    { 0x39, MATH_STYLE_UPRIGHT, 0.55f,  0.05f, 0.43f, 0.68f, 0.69f }, /* '9' */
    { 0x3A, MATH_STYLE_UPRIGHT, 0.26f,  0.08f, 0.10f, 0.44f, 0.44f }, /* ':' */
    { 0x3B, MATH_STYLE_UPRIGHT, 0.26f,  0.04f, 0.16f, 0.44f, 0.58f }, /* ';' */
    { 0x3C, MATH_STYLE_UPRIGHT, 0.75f,  0.07f, 0.61f, 0.59f, 0.60f }, /* '<' */
    { 0x3D, MATH_STYLE_UPRIGHT, 0.75f,  0.07f, 0.60f, 0.43f, 0.28f }, /* '=' */
    { 0x3E, MATH_STYLE_UPRIGHT, 0.75f,  0.07f, 0.61f, 0.59f, 0.60f }, /* '>' */
    { 0x3F, MATH_STYLE_UPRIGHT, 0.44f,  0.04f, 0.36f, 0.68f, 0.69f }, /* '?' */
    { 0x40, MATH_STYLE_UPRIGHT, 0.88f,  0.05f, 0.78f, 0.68f, 0.80f }, /* '@' */
    { 0x41, MATH_STYLE_UPRIGHT, 0.62f,  0.00f, 0.61f, 0.68f, 0.68f }, /* 'A' */
    { 0x42, MATH_STYLE_UPRIGHT, 0.61f,  0.06f, 0.49f, 0.67f, 0.67f }, /* 'B' */
    { 0x43, MATH_STYLE_UPRIGHT, 0.56f,  0.06f, 0.45f, 0.68f, 0.69f }, /* 'C' */
    { 0x44, MATH_STYLE_UPRIGHT, 0.66f,  0.06f, 0.54f, 0.67f, 0.67f }, /* 'D' */
    { 0x45, MATH_STYLE_UPRIGHT, 0.58f,  0.06f, 0.47f, 0.67f, 0.67f }, /* 'E' */
    { 0x46, MATH_STYLE_UPRIGHT, 0.54f,  0.06f, 0.45f, 0.67f, 0.67f }, /* 'F' */
    { 0x47, MATH_STYLE_UPRIGHT, 0.61f,  0.06f, 0.52f, 0.68f, 0.69f }, /* 'G' */
    { 0x48, MATH_STYLE_UPRIGHT, 0.69f,  0.06f, 0.57f, 0.67f, 0.67f }, /* 'H' */
    { 0x49, MATH_STYLE_UPRIGHT, 0.32f,  0.06f, 0.21f, 0.67f, 0.67f }, /* 'I' */
    { 0x4A, MATH_STYLE_UPRIGHT, 0.31f,  0.02f, 0.24f, 0.67f, 0.86f }, /* 'J' */
    { 0x4B, MATH_STYLE_UPRIGHT, 0.63f,  0.06f, 0.57f, 0.67f, 0.67f }, /* 'K' */
    { 0x4C, MATH_STYLE_UPRIGHT, 0.54f,  0.06f, 0.45f, 0.67f, 0.67f }, /* 'L' */
    { 0x4D, MATH_STYLE_UPRIGHT, 0.82f,  0.05f, 0.71f, 0.67f, 0.67f }, /* 'M' */
    { 0x4E, MATH_STYLE_UPRIGHT, 0.68f,  0.05f, 0.57f, 0.67f, 0.67f }, /* 'N' */
    { 0x4F, MATH_STYLE_UPRIGHT, 0.65f,  0.06f, 0.53f, 0.68f, 0.69f }, /* 'O' */
    { 0x50, MATH_STYLE_UPRIGHT, 0.57f,  0.06f, 0.47f, 0.67f, 0.67f }, /* 'P' */
    { 0x51, MATH_STYLE_UPRIGHT, 0.65f,  0.06f, 0.58f, 0.68f, 0.87f }, /* 'Q' */
    { 0x52, MATH_STYLE_UPRIGHT, 0.62f,  0.06f, 0.56f, 0.67f, 0.67f }, /* 'R' */
    { 0x53, MATH_STYLE_UPRIGHT, 0.50f,  0.05f, 0.40f, 0.68f, 0.69f }, /* 'S' */
    { 0x54, MATH_STYLE_UPRIGHT, 0.59f,  0.03f, 0.53f, 0.67f, 0.67f }, /* 'T' */
    { 0x55, MATH_STYLE_UPRIGHT, 0.65f,  0.04f, 0.57f, 0.67f, 0.68f }, /* 'U' */
    { 0x56, MATH_STYLE_UPRIGHT, 0.60f,  0.01f, 0.60f, 0.67f, 0.68f }, /* 'V' */
    { 0x57, MATH_STYLE_UPRIGHT, 0.92f,  0.01f, 0.91f, 0.67f, 0.67f }, /* 'W' */
    { 0x58, MATH_STYLE_UPRIGHT, 0.57f,  0.01f, 0.55f, 0.67f, 0.67f }, /* 'X' */
    { 0x59, MATH_STYLE_UPRIGHT, 0.57f,  0.01f, 0.55f, 0.67f, 0.67f }, /* 'Y' */
    { 0x5A, MATH_STYLE_UPRIGHT, 0.54f,  0.05f, 0.45f, 0.67f, 0.67f }, /* 'Z' */
    { 0x5B, MATH_STYLE_UPRIGHT, 0.34f,  0.08f, 0.22f, 0.71f, 0.92f }, /* '[' */
    { 0x5C, MATH_STYLE_UPRIGHT, 0.49f,  0.03f, 0.43f, 0.70f, 0.91f }, /* '\\' */
    { 0x5D, MATH_STYLE_UPRIGHT, 0.34f,  0.04f, 0.22f, 0.71f, 0.92f }, /* ']' */
    { 0x5E, MATH_STYLE_UPRIGHT, 0.50f,  0.05f, 0.40f, 0.68f, 0.28f }, /* '^' */
    { 0x5F, MATH_STYLE_UPRIGHT, 0.50f,  0.00f, 0.50f, 0.00f, 0.14f }, /* '_' */
    { 0x60, MATH_STYLE_UPRIGHT, 0.30f,  0.05f, 0.20f, 0.68f, 0.20f }, /* '`' */
    { 0x61, MATH_STYLE_UPRIGHT, 0.49f,  0.04f, 0.42f, 0.48f, 0.49f }, /* 'a' */
    { 0x62, MATH_STYLE_UPRIGHT, 0.55f,  0.03f, 0.47f, 0.70f, 0.71f }, /* 'b' */
    { 0x63, MATH_STYLE_UPRIGHT, 0.44f,  0.05f, 0.36f, 0.48f, 0.49f }, /* 'c' */
    { 0x64, MATH_STYLE_UPRIGHT, 0.55f,  0.05f, 0.46f, 0.70f, 0.71f }, /* 'd' */
    { 0x65, MATH_STYLE_UPRIGHT, 0.49f,  0.05f, 0.40f, 0.48f, 0.49f }, /* 'e' */
    { 0x66, MATH_STYLE_UPRIGHT, 0.30f,  0.04f, 0.32f, 0.70f, 0.70f }, /* 'f' */
    { 0x67, MATH_STYLE_UPRIGHT, 0.49f,  0.03f, 0.45f, 0.48f, 0.69f }, /* 'g' */
    { 0x68, MATH_STYLE_UPRIGHT, 0.55f,  0.03f, 0.48f, 0.70f, 0.70f }, /* 'h' */
    { 0x69, MATH_STYLE_UPRIGHT, 0.28f,  0.04f, 0.19f, 0.66f, 0.66f }, /* 'i' */
    { 0x6A, MATH_STYLE_UPRIGHT, 0.27f,  0.00f, 0.19f, 0.66f, 0.87f }, /* 'j' */
    { 0x6B, MATH_STYLE_UPRIGHT, 0.52f,  0.03f, 0.49f, 0.70f, 0.70f }, /* 'k' */
    { 0x6C, MATH_STYLE_UPRIGHT, 0.27f,  0.03f, 0.19f, 0.70f, 0.70f }, /* 'l' */
    { 0x6D, MATH_STYLE_UPRIGHT, 0.83f,  0.04f, 0.75f, 0.48f, 0.48f }, /* 'm' */
    { 0x6E, MATH_STYLE_UPRIGHT, 0.56f,  0.04f, 0.49f, 0.48f, 0.48f }, /* 'n' */
    { 0x6F, MATH_STYLE_UPRIGHT, 0.53f,  0.05f, 0.43f, 0.48f, 0.49f }, /* 'o' */
    { 0x70, MATH_STYLE_UPRIGHT, 0.56f,  0.04f, 0.47f, 0.48f, 0.69f }, /* 'p' */
    { 0x71, MATH_STYLE_UPRIGHT, 0.55f,  0.05f, 0.47f, 0.48f, 0.69f }, /* 'q' */
    { 0x72, MATH_STYLE_UPRIGHT, 0.41f,  0.04f, 0.35f, 0.48f, 0.48f }, /* 'r' */
    { 0x73, MATH_STYLE_UPRIGHT, 0.43f,  0.05f, 0.33f, 0.48f, 0.49f }, /* 's' */
    { 0x74, MATH_STYLE_UPRIGHT, 0.34f,  0.02f, 0.32f, 0.59f, 0.60f }, /* 't' */
    { 0x75, MATH_STYLE_UPRIGHT, 0.55f,  0.04f, 0.47f, 0.47f, 0.48f }, /* 'u' */
    { 0x76, MATH_STYLE_UPRIGHT, 0.50f,  0.01f, 0.49f, 0.47f, 0.48f }, /* 'v' */
    { 0x77, MATH_STYLE_UPRIGHT, 0.77f,  0.01f, 0.76f, 0.47f, 0.47f }, /* 'w' */
    { 0x78, MATH_STYLE_UPRIGHT, 0.48f,  0.01f, 0.46f, 0.47f, 0.47f }, /* 'x' */
    { 0x79, MATH_STYLE_UPRIGHT, 0.50f,  0.01f, 0.50f, 0.47f, 0.68f }, /* 'y' */
    { 0x7A, MATH_STYLE_UPRIGHT, 0.45f,  0.04f, 0.37f, 0.47f, 0.47f }, /* 'z' */
    { 0x7B, MATH_STYLE_UPRIGHT, 0.42f,  0.05f, 0.32f, 0.71f, 0.93f }, /* '{' */
    { 0x7C, MATH_STYLE_UPRIGHT, 0.32f,  0.12f, 0.07f, 0.70f, 0.91f }, /* '|' */
    { 0x7D, MATH_STYLE_UPRIGHT, 0.42f,  0.05f, 0.32f, 0.71f, 0.93f }, /* '}' */
    { 0x7E, MATH_STYLE_UPRIGHT, 0.75f,  0.07f, 0.60f, 0.40f, 0.18f }, /* '~' */

    /* Italic ASCII A..Z */
    { 0x41, MATH_STYLE_ITALIC,  0.59f, -0.05f, 0.59f, 0.68f, 0.68f }, /* A */
    { 0x42, MATH_STYLE_ITALIC,  0.60f,  0.02f, 0.58f, 0.67f, 0.67f }, /* B */
    { 0x43, MATH_STYLE_ITALIC,  0.54f,  0.06f, 0.52f, 0.68f, 0.69f }, /* C */
    { 0x44, MATH_STYLE_ITALIC,  0.65f,  0.02f, 0.60f, 0.67f, 0.67f }, /* D */
    { 0x45, MATH_STYLE_ITALIC,  0.57f,  0.02f, 0.58f, 0.67f, 0.67f }, /* E */
    { 0x46, MATH_STYLE_ITALIC,  0.53f,  0.02f, 0.57f, 0.67f, 0.67f }, /* F */
    { 0x47, MATH_STYLE_ITALIC,  0.58f,  0.06f, 0.53f, 0.68f, 0.69f }, /* G */
    { 0x48, MATH_STYLE_ITALIC,  0.67f,  0.02f, 0.68f, 0.67f, 0.67f }, /* H */
    { 0x49, MATH_STYLE_ITALIC,  0.32f,  0.02f, 0.33f, 0.67f, 0.67f }, /* I */
    { 0x4A, MATH_STYLE_ITALIC,  0.30f, -0.11f, 0.45f, 0.67f, 0.86f }, /* J */
    { 0x4B, MATH_STYLE_ITALIC,  0.60f,  0.02f, 0.67f, 0.67f, 0.67f }, /* K */
    { 0x4C, MATH_STYLE_ITALIC,  0.52f,  0.02f, 0.46f, 0.67f, 0.67f }, /* L */
    { 0x4D, MATH_STYLE_ITALIC,  0.79f,  0.02f, 0.80f, 0.67f, 0.67f }, /* M */
    { 0x4E, MATH_STYLE_ITALIC,  0.67f,  0.02f, 0.68f, 0.67f, 0.67f }, /* N */
    { 0x4F, MATH_STYLE_ITALIC,  0.62f,  0.06f, 0.54f, 0.68f, 0.69f }, /* O */
    { 0x50, MATH_STYLE_ITALIC,  0.56f,  0.02f, 0.55f, 0.67f, 0.67f }, /* P */
    { 0x51, MATH_STYLE_ITALIC,  0.62f,  0.06f, 0.54f, 0.68f, 0.87f }, /* Q */
    { 0x52, MATH_STYLE_ITALIC,  0.59f,  0.02f, 0.56f, 0.67f, 0.67f }, /* R */
    { 0x53, MATH_STYLE_ITALIC,  0.48f,  0.00f, 0.51f, 0.68f, 0.69f }, /* S */
    { 0x54, MATH_STYLE_ITALIC,  0.57f,  0.09f, 0.54f, 0.67f, 0.67f }, /* T */
    { 0x55, MATH_STYLE_ITALIC,  0.63f,  0.09f, 0.58f, 0.67f, 0.68f }, /* U */
    { 0x56, MATH_STYLE_ITALIC,  0.58f,  0.09f, 0.58f, 0.67f, 0.68f }, /* V */
    { 0x57, MATH_STYLE_ITALIC,  0.90f,  0.09f, 0.90f, 0.67f, 0.68f }, /* W */
    { 0x58, MATH_STYLE_ITALIC,  0.54f, -0.03f, 0.65f, 0.67f, 0.67f }, /* X */
    { 0x59, MATH_STYLE_ITALIC,  0.55f,  0.09f, 0.55f, 0.67f, 0.67f }, /* Y */
    { 0x5A, MATH_STYLE_ITALIC,  0.51f,  0.00f, 0.57f, 0.67f, 0.67f }, /* Z */

    /* Italic ASCII a..z */
    { 0x61, MATH_STYLE_ITALIC,  0.53f,  0.04f, 0.45f, 0.48f, 0.49f }, /* a */
    { 0x62, MATH_STYLE_ITALIC,  0.52f,  0.04f, 0.44f, 0.70f, 0.71f }, /* b */
    { 0x63, MATH_STYLE_ITALIC,  0.43f,  0.04f, 0.39f, 0.48f, 0.49f }, /* c */
    { 0x64, MATH_STYLE_ITALIC,  0.52f,  0.04f, 0.49f, 0.70f, 0.71f }, /* d */
    { 0x65, MATH_STYLE_ITALIC,  0.46f,  0.04f, 0.40f, 0.48f, 0.49f }, /* e */
    { 0x66, MATH_STYLE_ITALIC,  0.29f, -0.13f, 0.59f, 0.70f, 0.91f }, /* f */
    { 0x67, MATH_STYLE_ITALIC,  0.52f, -0.06f, 0.55f, 0.48f, 0.69f }, /* g */
    { 0x68, MATH_STYLE_ITALIC,  0.53f,  0.04f, 0.42f, 0.70f, 0.70f }, /* h */
    { 0x69, MATH_STYLE_ITALIC,  0.27f,  0.04f, 0.23f, 0.66f, 0.66f }, /* i */
    { 0x6A, MATH_STYLE_ITALIC,  0.27f, -0.13f, 0.41f, 0.66f, 0.87f }, /* j */
    { 0x6B, MATH_STYLE_ITALIC,  0.50f,  0.04f, 0.48f, 0.70f, 0.70f }, /* k */
    { 0x6C, MATH_STYLE_ITALIC,  0.27f,  0.04f, 0.24f, 0.70f, 0.70f }, /* l */
    { 0x6D, MATH_STYLE_ITALIC,  0.80f,  0.04f, 0.69f, 0.48f, 0.48f }, /* m */
    { 0x6E, MATH_STYLE_ITALIC,  0.54f,  0.04f, 0.43f, 0.48f, 0.48f }, /* n */
    { 0x6F, MATH_STYLE_ITALIC,  0.51f,  0.04f, 0.43f, 0.48f, 0.49f }, /* o */
    { 0x70, MATH_STYLE_ITALIC,  0.53f,  0.00f, 0.49f, 0.48f, 0.69f }, /* p */
    { 0x71, MATH_STYLE_ITALIC,  0.52f,  0.04f, 0.45f, 0.48f, 0.69f }, /* q */
    { 0x72, MATH_STYLE_ITALIC,  0.41f,  0.04f, 0.39f, 0.48f, 0.48f }, /* r */
    { 0x73, MATH_STYLE_ITALIC,  0.38f,  0.00f, 0.38f, 0.48f, 0.49f }, /* s */
    { 0x74, MATH_STYLE_ITALIC,  0.35f,  0.06f, 0.32f, 0.59f, 0.60f }, /* t */
    { 0x75, MATH_STYLE_ITALIC,  0.54f,  0.07f, 0.43f, 0.47f, 0.48f }, /* u */
    { 0x76, MATH_STYLE_ITALIC,  0.46f,  0.03f, 0.44f, 0.47f, 0.48f }, /* v */
    { 0x77, MATH_STYLE_ITALIC,  0.73f,  0.03f, 0.70f, 0.47f, 0.48f }, /* w */
    { 0x78, MATH_STYLE_ITALIC,  0.45f, -0.02f, 0.48f, 0.47f, 0.47f }, /* x */
    { 0x79, MATH_STYLE_ITALIC,  0.46f, -0.12f, 0.59f, 0.47f, 0.68f }, /* y */
    { 0x7A, MATH_STYLE_ITALIC,  0.45f,  0.00f, 0.46f, 0.47f, 0.47f }, /* z */

    /* Upright uppercase Greek */
    { 0x0393, MATH_STYLE_UPRIGHT, 0.54f,  0.06f, 0.45f, 0.67f, 0.67f }, /* Gamma */
    { 0x0394, MATH_STYLE_UPRIGHT, 0.60f,  0.02f, 0.54f, 0.68f, 0.68f }, /* Delta */
    { 0x0398, MATH_STYLE_UPRIGHT, 0.65f,  0.06f, 0.53f, 0.68f, 0.69f }, /* Theta */
    { 0x039B, MATH_STYLE_UPRIGHT, 0.61f,  0.00f, 0.60f, 0.68f, 0.68f }, /* Lambda */
    { 0x039E, MATH_STYLE_UPRIGHT, 0.57f,  0.05f, 0.46f, 0.67f, 0.67f }, /* Xi */
    { 0x03A0, MATH_STYLE_UPRIGHT, 0.67f,  0.06f, 0.56f, 0.67f, 0.67f }, /* Pi */
    { 0x03A3, MATH_STYLE_UPRIGHT, 0.55f,  0.02f, 0.48f, 0.67f, 0.67f }, /* Sigma */
    { 0x03A5, MATH_STYLE_UPRIGHT, 0.59f,  0.02f, 0.55f, 0.68f, 0.68f }, /* Upsilon */
    { 0x03A6, MATH_STYLE_UPRIGHT, 0.79f,  0.06f, 0.67f, 0.67f, 0.67f }, /* Phi */
    { 0x03A8, MATH_STYLE_UPRIGHT, 0.78f,  0.03f, 0.71f, 0.67f, 0.67f }, /* Psi */
    { 0x03A9, MATH_STYLE_UPRIGHT, 0.68f,  0.03f, 0.63f, 0.67f, 0.67f }, /* Omega */

    /* Italic lowercase Greek */
    { 0x03B1, MATH_STYLE_ITALIC,  0.56f,  0.04f, 0.54f, 0.48f, 0.49f }, /* alpha */
    { 0x03B2, MATH_STYLE_ITALIC,  0.53f, -0.01f, 0.56f, 0.70f, 0.91f }, /* beta */
    { 0x03B3, MATH_STYLE_ITALIC,  0.50f,  0.00f, 0.50f, 0.48f, 0.68f }, /* gamma */
    { 0x03B4, MATH_STYLE_ITALIC,  0.50f,  0.04f, 0.49f, 0.70f, 0.71f }, /* delta */
    { 0x03B5, MATH_STYLE_ITALIC,  0.44f,  0.04f, 0.39f, 0.48f, 0.49f }, /* epsilon */
    { 0x03B6, MATH_STYLE_ITALIC,  0.42f,  0.04f, 0.43f, 0.68f, 0.88f }, /* zeta */
    { 0x03B7, MATH_STYLE_ITALIC,  0.53f,  0.05f, 0.42f, 0.48f, 0.69f }, /* eta */
    { 0x03B8, MATH_STYLE_ITALIC,  0.53f,  0.04f, 0.46f, 0.70f, 0.71f }, /* theta */
    { 0x03B9, MATH_STYLE_ITALIC,  0.29f,  0.04f, 0.23f, 0.48f, 0.49f }, /* iota */
    { 0x03BA, MATH_STYLE_ITALIC,  0.51f,  0.04f, 0.48f, 0.48f, 0.49f }, /* kappa */
    { 0x03BB, MATH_STYLE_ITALIC,  0.47f, -0.02f, 0.48f, 0.70f, 0.71f }, /* lambda */
    { 0x03BC, MATH_STYLE_ITALIC,  0.54f,  0.00f, 0.50f, 0.47f, 0.67f }, /* mu */
    { 0x03BD, MATH_STYLE_ITALIC,  0.47f,  0.02f, 0.44f, 0.47f, 0.48f }, /* nu */
    { 0x03BE, MATH_STYLE_ITALIC,  0.42f,  0.02f, 0.41f, 0.70f, 0.91f }, /* xi */
    { 0x03C0, MATH_STYLE_ITALIC,  0.58f,  0.03f, 0.57f, 0.47f, 0.48f }, /* pi */
    { 0x03C1, MATH_STYLE_ITALIC,  0.52f,  0.02f, 0.46f, 0.48f, 0.69f }, /* rho */
    { 0x03C3, MATH_STYLE_ITALIC,  0.55f,  0.04f, 0.51f, 0.47f, 0.48f }, /* sigma */
    { 0x03C4, MATH_STYLE_ITALIC,  0.48f,  0.03f, 0.45f, 0.47f, 0.48f }, /* tau */
    { 0x03C5, MATH_STYLE_ITALIC,  0.50f,  0.04f, 0.46f, 0.47f, 0.48f }, /* upsilon */
    { 0x03C6, MATH_STYLE_ITALIC,  0.68f,  0.04f, 0.60f, 0.48f, 0.69f }, /* phi/varphi */
    { 0x03C7, MATH_STYLE_ITALIC,  0.48f, -0.02f, 0.50f, 0.48f, 0.67f }, /* chi */
    { 0x03C8, MATH_STYLE_ITALIC,  0.70f,  0.04f, 0.64f, 0.68f, 0.89f }, /* psi */
    { 0x03C9, MATH_STYLE_ITALIC,  0.73f,  0.04f, 0.64f, 0.48f, 0.49f }, /* omega */

    /* Upright math symbols & operators */
    { 0x00B0, MATH_STYLE_UPRIGHT, 0.38f,  0.04f, 0.29f, 0.68f, 0.29f }, /* degree */
    { 0x00B1, MATH_STYLE_UPRIGHT, 0.75f,  0.07f, 0.60f, 0.66f, 0.77f }, /* pm */
    { 0x00B7, MATH_STYLE_UPRIGHT, 0.28f,  0.08f, 0.12f, 0.35f, 0.12f }, /* cdot */
    { 0x00D7, MATH_STYLE_UPRIGHT, 0.71f,  0.09f, 0.54f, 0.55f, 0.54f }, /* times */
    { 0x00F7, MATH_STYLE_UPRIGHT, 0.75f,  0.07f, 0.60f, 0.56f, 0.56f }, /* div */
    { 0x2212, MATH_STYLE_UPRIGHT, 0.75f,  0.07f, 0.60f, 0.32f, 0.07f }, /* minus */
    { 0x2213, MATH_STYLE_UPRIGHT, 0.75f,  0.07f, 0.61f, 0.74f, 0.77f }, /* mp */
    { 0x2225, MATH_STYLE_UPRIGHT, 0.46f,  0.11f, 0.25f, 0.67f, 0.76f }, /* parallel */
    { 0x2248, MATH_STYLE_UPRIGHT, 0.74f,  0.07f, 0.59f, 0.46f, 0.36f }, /* approx */
    { 0x2264, MATH_STYLE_UPRIGHT, 0.75f,  0.07f, 0.61f, 0.62f, 0.68f }, /* leq */
    { 0x2265, MATH_STYLE_UPRIGHT, 0.75f,  0.07f, 0.61f, 0.62f, 0.68f }, /* geq */
    { 0x2260, MATH_STYLE_UPRIGHT, 0.75f,  0.07f, 0.60f, 0.59f, 0.61f }, /* neq */
    { 0x221E, MATH_STYLE_UPRIGHT, 0.85f,  0.05f, 0.74f, 0.49f, 0.40f }, /* infty */
    { 0x2192, MATH_STYLE_UPRIGHT, 0.84f,  0.06f, 0.72f, 0.49f, 0.41f }, /* rightarrow */
    { 0x221D, MATH_STYLE_UPRIGHT, 0.75f,  0.06f, 0.63f, 0.48f, 0.38f }, /* propto */
    { 0x2261, MATH_STYLE_UPRIGHT, 0.75f,  0.07f, 0.60f, 0.50f, 0.44f }, /* equiv */
    { 0x2220, MATH_STYLE_UPRIGHT, 0.72f,  0.06f, 0.60f, 0.66f, 0.66f }, /* angle */
    { 0x2202, MATH_STYLE_UPRIGHT, 0.54f,  0.04f, 0.46f, 0.70f, 0.71f }, /* partial */
    { 0x2211, MATH_STYLE_UPRIGHT, 0.68f,  0.04f, 0.60f, 0.74f, 0.90f }, /* sum */
    { 0x222B, MATH_STYLE_UPRIGHT, 0.46f,  0.02f, 0.42f, 0.80f, 1.05f }, /* int */
    { 0x223C, MATH_STYLE_UPRIGHT, 0.75f,  0.07f, 0.60f, 0.40f, 0.18f }, /* sim */
    { 0x2243, MATH_STYLE_UPRIGHT, 0.75f,  0.07f, 0.60f, 0.48f, 0.36f }, /* simeq */
    { 0x2245, MATH_STYLE_UPRIGHT, 0.75f,  0.07f, 0.60f, 0.52f, 0.46f }  /* cong */
};

enum { GLYPH_COUNT = (int)(sizeof g_glyphs / sizeof g_glyphs[0]) };

int mathtext_atlas_count(void) {
    return GLYPH_COUNT;
}

void mathtext_atlas_glyph(int slot, uint32_t *codepoint, MathGlyphStyle *style) {
    if (slot < 0 || slot >= GLYPH_COUNT) slot = '?' - 0x20;
    if (codepoint) *codepoint = g_glyphs[slot].cp;
    if (style) *style = g_glyphs[slot].style;
}

int mathtext_atlas_slot(uint32_t cp, MathGlyphStyle style) {
    if (style == MATH_STYLE_UPRIGHT && cp >= 0x20 && cp <= 0x7E)
        return (int)(cp - 0x20);
    if (style == MATH_STYLE_ITALIC) {
        if (cp >= 'A' && cp <= 'Z') return 95 + (int)(cp - 'A');
        if (cp >= 'a' && cp <= 'z') return 121 + (int)(cp - 'a');
    }
    for (int i = 147; i < GLYPH_COUNT; i++) {
        if (g_glyphs[i].cp == cp && g_glyphs[i].style == style) return i;
    }
    /* Fallback to matching codepoint regardless of style */
    for (int i = 0; i < GLYPH_COUNT; i++) {
        if (g_glyphs[i].cp == cp) return i;
    }
    return '?' - 0x20;
}

static const GlyphSpec *glyph_spec(uint32_t cp, MathGlyphStyle style) {
    return &g_glyphs[mathtext_atlas_slot(cp, style)];
}

/* Return true when s has at least one paired unescaped $...$ span. */
bool mathtext_has_math(const char *s) {
    if (!s) return false;
    bool in = false;
    int inner = 0;
    for (const char *p = s; *p; p++) {
        if (*p == '\\' && p[1] == '$') { p++; continue; }
        if (*p == '$') {
            if (!in) { in = true; inner = 0; }
            else if (inner > 0) return true;
            else in = false;
        } else if (in) {
            inner++;
        }
    }
    return false;
}

typedef enum {
    ATOM_NONE = 0,
    ATOM_ORD,
    ATOM_OP,
    ATOM_BIN,
    ATOM_REL,
    ATOM_OPEN,
    ATOM_CLOSE,
    ATOM_PUNCT,
    ATOM_SPACE
} AtomClass;

typedef enum {
    STOP_DOLLAR = 0,
    STOP_BRACE,
    STOP_RIGHT
} StopMode;

typedef struct {
    float width;
    float ascent;      /* positive above baseline (y = -ascent) */
    float descent;     /* positive below baseline (y = +descent) */
    float italic_corr; /* right overhang of top of italic glyph */
    float sub_tuck;    /* subtle left tuck for subscript on slanted tall letters */
    int first, last;   /* [first, last) range in MathLayout.items */
    AtomClass cls;
} MBox;

typedef struct {
    const char *s;
    size_t pos;
    float base_em;
    MathLayout *out;
} Parser;

static void set_error(Parser *p, const char *msg) {
    if (p->out->ok) {
        p->out->ok = false;
        snprintf(p->out->error, sizeof p->out->error, "%s", msg);
    }
}

static void skip_spaces(Parser *p) {
    while (p->s[p->pos] == ' ' || p->s[p->pos] == '\t') p->pos++;
}

static void shift_items(MathLayout *out, int first, int last, float dx, float dy) {
    if (dx == 0.0f && dy == 0.0f) return;
    for (int i = first; i < last && i < out->count; i++) {
        MathItem *it = &out->items[i];
        it->x += dx;
        it->y += dy;
        if (it->kind == MATH_ITEM_STROKE) {
            it->w += dx;
            it->h += dy;
        }
        it->bx0 += dx;
        it->bx1 += dx;
        it->by0 += dy;
        it->by1 += dy;
    }
}

static void emit_glyph(MathLayout *out, uint32_t cp, MathGlyphStyle style,
                       float x, float y, float em, MBox *box) {
    const GlyphSpec *g = glyph_spec(cp, style);
    int idx = out->count;
    float gx0 = x + g->ox * em;
    float gx1 = gx0 + g->bbx * em;
    float gy0 = y - g->oy * em;
    float gy1 = gy0 + g->bby * em;
    if (cp != 0x20 && out->count < MATH_MAX_ITEMS) {
        MathItem *it = &out->items[out->count++];
        it->kind = MATH_ITEM_GLYPH;
        it->codepoint = g->cp;
        it->style = g->style;
        it->x = x;
        it->y = y;
        it->w = g->bbx * em;
        it->h = g->bby * em;
        it->bx0 = gx0;
        it->by0 = gy0;
        it->bx1 = gx1;
        it->by1 = gy1;
        it->size = em;
    }
    if (box) {
        box->first = idx;
        box->last = out->count;
        box->width = g->adv * em;
        box->ascent = fmaxf(g->oy * em, 0.0f);
        box->descent = fmaxf((g->bby - g->oy) * em, 0.0f);
        box->italic_corr = (style == MATH_STYLE_ITALIC)
            ? fmaxf(0.0f, (g->ox + g->bbx - g->adv) * em) : 0.0f;
        box->sub_tuck = 0.0f;
        if (style == MATH_STYLE_ITALIC &&
            (cp == 'V' || cp == 'W' || cp == 'Y' || cp == 'T' || cp == 'P' || cp == 'F')) {
            box->sub_tuck = 0.07f * em;
        }
        box->cls = ATOM_ORD;
    }
}

static void emit_rule(MathLayout *out, float x, float y, float w, float h) {
    if (out->count >= MATH_MAX_ITEMS || w <= 0.0f || h <= 0.0f) return;
    MathItem *it = &out->items[out->count++];
    it->kind = MATH_ITEM_RULE;
    it->codepoint = 0;
    it->style = MATH_STYLE_UPRIGHT;
    it->x = x;
    it->y = y;
    it->w = w;
    it->h = h;
    it->bx0 = x;
    it->by0 = y;
    it->bx1 = x + w;
    it->by1 = y + h;
    it->size = h;
}

static void emit_stroke(MathLayout *out, float x1, float y1, float x2, float y2, float thick) {
    if (out->count >= MATH_MAX_ITEMS) return;
    MathItem *it = &out->items[out->count++];
    float half = thick * 0.5f;
    it->kind = MATH_ITEM_STROKE;
    it->codepoint = 0;
    it->style = MATH_STYLE_UPRIGHT;
    it->x = x1;
    it->y = y1;
    it->w = x2;
    it->h = y2;
    it->bx0 = fminf(x1, x2) - half;
    it->by0 = fminf(y1, y2) - half;
    it->bx1 = fmaxf(x1, x2) + half;
    it->by1 = fmaxf(y1, y2) + half;
    it->size = thick;
}

static float pair_space(AtomClass prev, AtomClass next, float em, bool compact) {
    float s = compact ? 0.42f : 1.0f;
    if (prev == ATOM_NONE || prev == ATOM_SPACE || next == ATOM_NONE || next == ATOM_SPACE)
        return 0.0f;
    if (prev == ATOM_REL || next == ATOM_REL) return 0.26f * em * s;
    if (prev == ATOM_BIN || next == ATOM_BIN) return 0.20f * em * s;
    if (prev == ATOM_PUNCT) return 0.16f * em * s;
    if (prev == ATOM_OP) {
        if (next == ATOM_ORD || next == ATOM_OP) return 0.16f * em * s;
        if (next == ATOM_OPEN) return 0.05f * em * s;
    }
    if (next == ATOM_OP && (prev == ATOM_ORD || prev == ATOM_CLOSE))
        return 0.16f * em * s;
    return 0.0f;
}

static bool is_unary_context(AtomClass prev) {
    return prev == ATOM_NONE || prev == ATOM_BIN || prev == ATOM_REL ||
           prev == ATOM_OPEN || prev == ATOM_PUNCT || prev == ATOM_OP;
}

static void parse_list(Parser *p, float em, int depth, StopMode stop, MBox *out_box);
static void parse_group_or_atom(Parser *p, float em, int depth, MBox *out_box);

/* Read a LaTeX command name right after '\\'. Writes to cmd (without leading '\\'). */
static void read_command(Parser *p, char *cmd, size_t cap) {
    size_t n = 0;
    if (p->s[p->pos] && isalpha((unsigned char)p->s[p->pos])) {
        while (p->s[p->pos] && isalpha((unsigned char)p->s[p->pos])) {
            if (n + 1 < cap) cmd[n++] = p->s[p->pos];
            p->pos++;
        }
    } else if (p->s[p->pos]) {
        if (n + 1 < cap) cmd[n++] = p->s[p->pos];
        p->pos++;
    }
    cmd[n] = '\0';
}

/* Emit upright word (used for \ln, \sin, \cos, etc.). */
static void emit_upright_word(MathLayout *out, const char *word, float em, MBox *box) {
    int first = out->count;
    float cx = 0.0f, asc = 0.0f, desc = 0.0f;
    for (const char *q = word; *q; q++) {
        MBox g;
        emit_glyph(out, (unsigned char)*q, MATH_STYLE_UPRIGHT, cx, 0.0f, em, &g);
        cx += g.width;
        if (g.ascent > asc) asc = g.ascent;
        if (g.descent > desc) desc = g.descent;
    }
    box->first = first;
    box->last = out->count;
    box->width = cx;
    box->ascent = asc;
    box->descent = desc;
    box->italic_corr = 0.0f;
    box->sub_tuck = 0.0f;
    box->cls = ATOM_OP;
}

/* Parse \text{...} / \mathrm{...}: upright text with preserved spaces and simple escapes. */
static void parse_text_arg(Parser *p, float em, MBox *box) {
    int first = p->out->count;
    skip_spaces(p);
    bool braced = false;
    if (p->s[p->pos] == '{') { braced = true; p->pos++; }
    float cx = 0.0f, asc = 0.0f, desc = 0.0f;
    int brace_nest = 0;
    while (p->s[p->pos]) {
        char c = p->s[p->pos];
        if (braced && c == '}' && brace_nest == 0) { p->pos++; break; }
        if (braced && c == '{') { brace_nest++; p->pos++; continue; }
        if (braced && c == '}' && brace_nest > 0) { brace_nest--; p->pos++; continue; }
        if (!braced && (c == ' ' || c == '$' || c == '}' || c == '^' || c == '_')) break;
        if (c == '\\') {
            p->pos++;
            char cmd[32];
            read_command(p, cmd, sizeof cmd);
            uint32_t cp = 0;
            MathGlyphStyle st = MATH_STYLE_UPRIGHT;
            if (!strcmp(cmd, "%")) cp = '%';
            else if (!strcmp(cmd, "$")) cp = '$';
            else if (!strcmp(cmd, "_")) cp = '_';
            else if (!strcmp(cmd, "{")) cp = '{';
            else if (!strcmp(cmd, "}")) cp = '}';
            else if (!strcmp(cmd, "&")) cp = '&';
            else if (!strcmp(cmd, "#")) cp = '#';
            else if (!strcmp(cmd, ",")) { cx += 0.17f * em; continue; }
            else if (!strcmp(cmd, " ")) { cx += 0.24f * em; continue; }
            else if (!strcmp(cmd, "degree")) cp = 0x00B0;
            else if (!strcmp(cmd, "Omega")) cp = 0x03A9;
            else if (!strcmp(cmd, "mu")) { cp = 0x03BC; st = MATH_STYLE_ITALIC; }
            else if (!strcmp(cmd, "pm")) cp = 0x00B1;
            else if (!strcmp(cmd, "times")) cp = 0x00D7;
            else {
                char err[96];
                snprintf(err, sizeof err, "unknown command \\%s in \\text", cmd);
                set_error(p, err);
                continue;
            }
            MBox g;
            emit_glyph(p->out, cp, st, cx, 0.0f, em, &g);
            cx += g.width;
            if (g.ascent > asc) asc = g.ascent;
            if (g.descent > desc) desc = g.descent;
        } else {
            p->pos++;
            MBox g;
            emit_glyph(p->out, (unsigned char)c, MATH_STYLE_UPRIGHT, cx, 0.0f, em, &g);
            cx += g.width;
            if (g.ascent > asc) asc = g.ascent;
            if (g.descent > desc) desc = g.descent;
        }
        if (!braced) break;
    }
    box->first = first;
    box->last = p->out->count;
    box->width = cx;
    box->ascent = asc;
    box->descent = desc;
    box->italic_corr = 0.0f;
    box->sub_tuck = 0.0f;
    box->cls = ATOM_ORD;
}

/* Parse a delimiter token right after \left or \right. Returns codepoint ('.' = empty, 0 = error). */
static uint32_t parse_delim_token(Parser *p) {
    skip_spaces(p);
    char c = p->s[p->pos];
    if (!c) { set_error(p, "expected delimiter"); return 0; }
    if (c == '(' || c == ')' || c == '[' || c == ']' || c == '|' || c == '.') {
        p->pos++;
        return (uint32_t)(unsigned char)c;
    }
    if (c == '\\') {
        p->pos++;
        char cmd[32];
        read_command(p, cmd, sizeof cmd);
        if (!strcmp(cmd, "{")) return '{';
        if (!strcmp(cmd, "}")) return '}';
        if (!strcmp(cmd, "|") || !strcmp(cmd, "parallel")) return 0x2225;
        char err[96];
        snprintf(err, sizeof err, "unknown delimiter \\%s", cmd);
        set_error(p, err);
        return 0;
    }
    set_error(p, "invalid delimiter");
    return 0;
}

/* Emit a possibly stretchy delimiter covering [y_top, y_bot] (baseline = 0). */
static float emit_delimiter(MathLayout *out, uint32_t delim, float em,
                            float y_top, float y_bot, float x) {
    if (delim == '.' || delim == 0) return 0.0f;
    float H = y_bot - y_top;
    if (H <= 1.25f * em) {
        MBox g;
        emit_glyph(out, delim, MATH_STYLE_UPRIGHT, x, 0.0f, em, &g);
        return g.width;
    }
    float sw = fmaxf(0.062f * em, 0.85f);
    if (delim == '(' || delim == ')') {
        float dw = fminf(0.42f * em, 0.16f * H + 0.12f * em);
        float pad = 0.06f * em;
        float x_out = (delim == '(') ? (x + pad + dw) : (x + pad);
        float x_in  = (delim == '(') ? (x + pad)      : (x + pad + dw);
        float y0 = y_top + sw * 0.5f;
        float y3 = y_bot - sw * 0.5f;
        float y1 = y0 + (y3 - y0) * 0.24f;
        float y2 = y0 + (y3 - y0) * 0.76f;
        float px = x_out, py = y0;
        const int segs = 12;
        for (int i = 1; i <= segs; i++) {
            float t = (float)i / (float)segs;
            float u = 1.0f - t;
            float nx = u*u*u*x_out + 3.0f*u*u*t*x_in + 3.0f*u*t*t*x_in + t*t*t*x_out;
            float ny = u*u*u*y0    + 3.0f*u*u*t*y1   + 3.0f*u*t*t*y2   + t*t*t*y3;
            /* Gently taper stroke slightly thicker in the belly, like a serif paren */
            float belly = 1.0f + 0.35f * sinf(t * 3.14159265f);
            emit_stroke(out, px, py, nx, ny, sw * belly);
            px = nx; py = ny;
        }
        return dw + 2.0f * pad;
    }
    if (delim == '[' || delim == ']') {
        float dw = 0.28f * em;
        float pad = 0.06f * em;
        float x_stem = (delim == '[') ? (x + pad) : (x + pad + dw);
        float x_tip  = (delim == '[') ? (x + pad + dw) : (x + pad);
        float yt = y_top + sw * 0.5f, yb = y_bot - sw * 0.5f;
        emit_stroke(out, x_tip, yt, x_stem, yt, sw);
        emit_stroke(out, x_stem, yt, x_stem, yb, sw);
        emit_stroke(out, x_stem, yb, x_tip, yb, sw);
        return dw + 2.0f * pad;
    }
    if (delim == '|') {
        float pad = 0.11f * em;
        emit_stroke(out, x + pad, y_top + sw * 0.5f, x + pad, y_bot - sw * 0.5f, sw);
        return 2.0f * pad;
    }
    if (delim == 0x2225) {
        float pad = 0.10f * em, sep = 0.14f * em;
        emit_stroke(out, x + pad, y_top + sw * 0.5f, x + pad, y_bot - sw * 0.5f, sw);
        emit_stroke(out, x + pad + sep, y_top + sw * 0.5f, x + pad + sep, y_bot - sw * 0.5f, sw);
        return 2.0f * pad + sep;
    }
    if (delim == '{' || delim == '}') {
        float dw = fminf(0.40f * em, 0.15f * H + 0.12f * em);
        float pad = 0.06f * em;
        float x_tip = (delim == '{') ? (x + pad) : (x + pad + dw);
        float x_mid = x + pad + dw * 0.5f;
        float x_end = (delim == '{') ? (x + pad + dw) : (x + pad);
        float yt = y_top + sw * 0.5f, yb = y_bot - sw * 0.5f, ym = 0.5f * (yt + yb);
        float r = fminf(0.18f * H, 0.28f * em);
        emit_stroke(out, x_end, yt, x_mid, yt + r * 0.5f, sw);
        emit_stroke(out, x_mid, yt + r * 0.5f, x_mid, ym - r * 0.6f, sw);
        emit_stroke(out, x_mid, ym - r * 0.6f, x_tip, ym, sw);
        emit_stroke(out, x_tip, ym, x_mid, ym + r * 0.6f, sw);
        emit_stroke(out, x_mid, ym + r * 0.6f, x_mid, yb - r * 0.5f, sw);
        emit_stroke(out, x_mid, yb - r * 0.5f, x_end, yb, sw);
        return dw + 2.0f * pad;
    }
    MBox g;
    emit_glyph(out, delim, MATH_STYLE_UPRIGHT, x, 0.0f, em, &g);
    return g.width;
}

typedef struct {
    const char *name;
    uint32_t cp;
    MathGlyphStyle style;
    AtomClass cls;
} SymbolCmd;

static const SymbolCmd g_symbols[] = {
    /* Lowercase Greek (italic) */
    { "alpha",      0x03B1, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "beta",       0x03B2, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "gamma",      0x03B3, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "delta",      0x03B4, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "epsilon",    0x03B5, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "varepsilon", 0x03B5, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "zeta",       0x03B6, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "eta",        0x03B7, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "theta",      0x03B8, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "vartheta",   0x03B8, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "iota",       0x03B9, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "kappa",      0x03BA, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "lambda",     0x03BB, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "mu",         0x03BC, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "nu",         0x03BD, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "xi",         0x03BE, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "pi",         0x03C0, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "varpi",      0x03C0, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "rho",        0x03C1, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "varrho",     0x03C1, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "sigma",      0x03C3, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "varsigma",   0x03C3, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "tau",        0x03C4, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "upsilon",    0x03C5, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "phi",        0x03C6, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "varphi",     0x03C6, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "chi",        0x03C7, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "psi",        0x03C8, MATH_STYLE_ITALIC,  ATOM_ORD },
    { "omega",      0x03C9, MATH_STYLE_ITALIC,  ATOM_ORD },
    /* Uppercase Greek (upright) */
    { "Gamma",      0x0393, MATH_STYLE_UPRIGHT, ATOM_ORD },
    { "Delta",      0x0394, MATH_STYLE_UPRIGHT, ATOM_ORD },
    { "Theta",      0x0398, MATH_STYLE_UPRIGHT, ATOM_ORD },
    { "Lambda",     0x039B, MATH_STYLE_UPRIGHT, ATOM_ORD },
    { "Xi",         0x039E, MATH_STYLE_UPRIGHT, ATOM_ORD },
    { "Pi",         0x03A0, MATH_STYLE_UPRIGHT, ATOM_ORD },
    { "Sigma",      0x03A3, MATH_STYLE_UPRIGHT, ATOM_ORD },
    { "Upsilon",    0x03A5, MATH_STYLE_UPRIGHT, ATOM_ORD },
    { "Phi",        0x03A6, MATH_STYLE_UPRIGHT, ATOM_ORD },
    { "Psi",        0x03A8, MATH_STYLE_UPRIGHT, ATOM_ORD },
    { "Omega",      0x03A9, MATH_STYLE_UPRIGHT, ATOM_ORD },
    /* Operators & relations */
    { "pm",         0x00B1, MATH_STYLE_UPRIGHT, ATOM_BIN },
    { "mp",         0x2213, MATH_STYLE_UPRIGHT, ATOM_BIN },
    { "times",      0x00D7, MATH_STYLE_UPRIGHT, ATOM_BIN },
    { "cdot",       0x00B7, MATH_STYLE_UPRIGHT, ATOM_BIN },
    { "div",        0x00F7, MATH_STYLE_UPRIGHT, ATOM_BIN },
    { "parallel",   0x2225, MATH_STYLE_UPRIGHT, ATOM_BIN },
    { "approx",     0x2248, MATH_STYLE_UPRIGHT, ATOM_REL },
    { "le",         0x2264, MATH_STYLE_UPRIGHT, ATOM_REL },
    { "leq",        0x2264, MATH_STYLE_UPRIGHT, ATOM_REL },
    { "ge",         0x2265, MATH_STYLE_UPRIGHT, ATOM_REL },
    { "geq",        0x2265, MATH_STYLE_UPRIGHT, ATOM_REL },
    { "ne",         0x2260, MATH_STYLE_UPRIGHT, ATOM_REL },
    { "neq",        0x2260, MATH_STYLE_UPRIGHT, ATOM_REL },
    { "equiv",      0x2261, MATH_STYLE_UPRIGHT, ATOM_REL },
    { "propto",     0x221D, MATH_STYLE_UPRIGHT, ATOM_REL },
    { "to",         0x2192, MATH_STYLE_UPRIGHT, ATOM_REL },
    { "rightarrow", 0x2192, MATH_STYLE_UPRIGHT, ATOM_REL },
    { "sim",        0x223C, MATH_STYLE_UPRIGHT, ATOM_REL },
    { "simeq",      0x2243, MATH_STYLE_UPRIGHT, ATOM_REL },
    { "cong",       0x2245, MATH_STYLE_UPRIGHT, ATOM_REL },
    /* Symbols */
    { "degree",     0x00B0, MATH_STYLE_UPRIGHT, ATOM_ORD },
    { "circ",       0x00B0, MATH_STYLE_UPRIGHT, ATOM_ORD },
    { "infty",      0x221E, MATH_STYLE_UPRIGHT, ATOM_ORD },
    { "angle",      0x2220, MATH_STYLE_UPRIGHT, ATOM_ORD },
    { "partial",    0x2202, MATH_STYLE_UPRIGHT, ATOM_ORD },
    { "sum",        0x2211, MATH_STYLE_UPRIGHT, ATOM_OP  },
    { "int",        0x222B, MATH_STYLE_UPRIGHT, ATOM_OP  },
    /* Escaped literals */
    { "%",          '%',    MATH_STYLE_UPRIGHT, ATOM_ORD },
    { "$",          '$',    MATH_STYLE_UPRIGHT, ATOM_ORD },
    { "{",          '{',    MATH_STYLE_UPRIGHT, ATOM_OPEN },
    { "}",          '}',    MATH_STYLE_UPRIGHT, ATOM_CLOSE },
    { "_",          '_',    MATH_STYLE_UPRIGHT, ATOM_ORD },
    { "&",          '&',    MATH_STYLE_UPRIGHT, ATOM_ORD },
    { "#",          '#',    MATH_STYLE_UPRIGHT, ATOM_ORD },
    { "|",          0x2225, MATH_STYLE_UPRIGHT, ATOM_ORD }
};

static const char *const g_op_names[] = {
    "ln", "log", "exp", "sin", "cos", "tan", "cot", "sec", "csc",
    "arcsin", "arccos", "arctan", "sinh", "cosh", "tanh",
    "min", "max", "lim", "det", "arg", "Re", "Im"
};

/* Parse one base atom (without trailing _ / ^ scripts). */
static void parse_base(Parser *p, float em, int depth, AtomClass prev_cls, MBox *box) {
    memset(box, 0, sizeof *box);
    box->first = box->last = p->out->count;
    box->cls = ATOM_ORD;

    if (depth > MATH_MAX_DEPTH) {
        set_error(p, "expression nested too deeply");
        if (p->s[p->pos]) p->pos++;
        return;
    }

    skip_spaces(p);
    char c = p->s[p->pos];
    if (!c) return;

    if (c == '{') {
        p->pos++;
        parse_list(p, em, depth + 1, STOP_BRACE, box);
        if (p->s[p->pos] == '}') p->pos++;
        else set_error(p, "unclosed '{'");
        box->cls = ATOM_ORD;
        return;
    }

    if (c == '\\') {
        p->pos++;
        char cmd[32];
        read_command(p, cmd, sizeof cmd);

        /* Spacing commands */
        if (!strcmp(cmd, ","))      { box->width = 0.17f * em; box->cls = ATOM_SPACE; return; }
        if (!strcmp(cmd, ":"))      { box->width = 0.22f * em; box->cls = ATOM_SPACE; return; }
        if (!strcmp(cmd, ";"))      { box->width = 0.28f * em; box->cls = ATOM_SPACE; return; }
        if (!strcmp(cmd, "!"))      { box->width = -0.14f * em; box->cls = ATOM_SPACE; return; }
        if (!strcmp(cmd, " "))      { box->width = 0.26f * em; box->cls = ATOM_SPACE; return; }
        if (!strcmp(cmd, "quad"))   { box->width = 0.90f * em; box->cls = ATOM_SPACE; return; }
        if (!strcmp(cmd, "qquad"))  { box->width = 1.80f * em; box->cls = ATOM_SPACE; return; }

        /* Fraction: \frac{num}{den} */
        if (!strcmp(cmd, "frac")) {
            int first = p->out->count;
            float child_em = fmaxf(em * (depth == 0 ? 0.80f : 0.74f), p->base_em * 0.56f);
            MBox num, den;
            parse_group_or_atom(p, child_em, depth + 1, &num);
            parse_group_or_atom(p, child_em, depth + 1, &den);

            float rule_h = fmaxf(0.056f * em, 0.78f);
            float pad_x = 0.13f * em;
            float outer_x = 0.08f * em;
            float gap = 0.15f * em;
            float inner_w = fmaxf(num.width, den.width);
            float bar_w = inner_w + 2.0f * pad_x;
            float bar_y = -MATH_AXIS * em - rule_h * 0.5f;

            float num_x = outer_x + (bar_w - num.width) * 0.5f;
            float num_y = bar_y - gap - num.descent;
            float den_x = outer_x + (bar_w - den.width) * 0.5f;
            float den_y = (bar_y + rule_h) + gap + den.ascent;

            shift_items(p->out, num.first, num.last, num_x, num_y);
            shift_items(p->out, den.first, den.last, den_x, den_y);
            emit_rule(p->out, outer_x, bar_y, bar_w, rule_h);

            box->first = first;
            box->last = p->out->count;
            box->width = bar_w + 2.0f * outer_x;
            box->ascent = -(num_y - num.ascent);
            box->descent = den_y + den.descent;
            box->cls = ATOM_ORD;
            return;
        }

        /* Square root: \sqrt[opt]{radicand} */
        if (!strcmp(cmd, "sqrt")) {
            int first = p->out->count;
            MBox idx_box;
            bool has_idx = false;
            memset(&idx_box, 0, sizeof idx_box);
            skip_spaces(p);
            if (p->s[p->pos] == '[') {
                p->pos++;
                has_idx = true;
                float idx_em = fmaxf(em * 0.56f, p->base_em * 0.48f);
                /* Read until ']' */
                size_t start_pos = p->pos;
                while (p->s[p->pos] && p->s[p->pos] != ']') p->pos++;
                size_t len = p->pos - start_pos;
                if (p->s[p->pos] == ']') p->pos++;
                char tmp[64];
                if (len >= sizeof tmp) len = sizeof tmp - 1;
                memcpy(tmp, p->s + start_pos, len);
                tmp[len] = '\0';
                Parser subp = { tmp, 0, p->base_em, p->out };
                parse_list(&subp, idx_em, depth + 1, STOP_DOLLAR, &idx_box);
            }

            MBox rad;
            parse_group_or_atom(p, em, depth + 1, &rad);

            float rule_h = fmaxf(0.056f * em, 0.78f);
            float clr = 0.16f * em;
            float rad_asc = fmaxf(rad.ascent, 0.52f * em);
            float rad_bot = fmaxf(rad.descent, 0.06f * em);
            float vin_y = -rad_asc - clr - rule_h;
            float vin_mid = vin_y + rule_h * 0.5f;
            float H = rad_bot - vin_mid;

            float hook_w = fminf(fmaxf(0.56f * em, 0.24f * H), 0.92f * em);
            float left_pad = 0.09f * em;
            if (has_idx && idx_box.width > hook_w * 0.45f)
                left_pad += idx_box.width - hook_w * 0.45f;
            float rad_x = left_pad + hook_w + 0.08f * em;
            float right_pad = 0.09f * em;

            shift_items(p->out, rad.first, rad.last, rad_x, 0.0f);

            float x0 = left_pad;
            float mid_y = rad_bot - fminf(0.46f * H, 0.45f * em);
            float xa = x0,                 ya = mid_y + 0.08f * em;
            float xb = x0 + 0.20f * hook_w, yb = mid_y;
            float xc = x0 + 0.46f * hook_w, yc = rad_bot;
            float xd = x0 + hook_w,         yd = vin_mid;

            if (has_idx) {
                float ix = xb - idx_box.width * 0.75f;
                if (ix < 0.0f) ix = 0.0f;
                float iy = yb - 0.16f * em - idx_box.descent;
                shift_items(p->out, idx_box.first, idx_box.last, ix, iy);
            }

            emit_stroke(p->out, xa, ya, xb, yb, rule_h * 0.95f);
            emit_stroke(p->out, xb, yb, xc, yc, rule_h * 1.45f);
            emit_stroke(p->out, xc, yc, xd, yd, rule_h * 1.00f);
            emit_rule(p->out, xd - rule_h * 0.25f, vin_y,
                      (rad_x + rad.width + right_pad) - (xd - rule_h * 0.25f), rule_h);

            box->first = first;
            box->last = p->out->count;
            box->width = rad_x + rad.width + right_pad + 0.04f * em;
            box->ascent = -vin_y;
            box->descent = rad_bot + rule_h * 0.5f;
            box->cls = ATOM_ORD;
            return;
        }

        /* Overline: \overline{...} or \bar{...} */
        if (!strcmp(cmd, "overline") || !strcmp(cmd, "bar")) {
            int first = p->out->count;
            MBox body;
            parse_group_or_atom(p, em, depth + 1, &body);
            float rule_h = fmaxf(0.056f * em, 0.78f);
            float gap = 0.17f * em;
            float bar_y = -fmaxf(body.ascent, 0.48f * em) - gap - rule_h;
            float bar_w = fmaxf(body.width + body.italic_corr * 0.5f, 0.30f * em);
            emit_rule(p->out, 0.0f, bar_y, bar_w, rule_h);

            box->first = first;
            box->last = p->out->count;
            box->width = body.width;
            box->ascent = -bar_y;
            box->descent = body.descent;
            box->italic_corr = body.italic_corr;
            box->cls = ATOM_ORD;
            return;
        }

        /* Upright text: \text{...}, \mathrm{...}, \rm{...}, \operatorname{...} */
        if (!strcmp(cmd, "text") || !strcmp(cmd, "mathrm") ||
            !strcmp(cmd, "rm") || !strcmp(cmd, "operatorname")) {
            parse_text_arg(p, em, box);
            if (!strcmp(cmd, "operatorname")) box->cls = ATOM_OP;
            return;
        }

        /* Stretchy delimiters: \left<d> ... \right<d> */
        if (!strcmp(cmd, "left")) {
            int first = p->out->count;
            uint32_t ldelim = parse_delim_token(p);
            MBox inner;
            parse_list(p, em, depth + 1, STOP_RIGHT, &inner);
            uint32_t rdelim = '.';
            if (strncmp(p->s + p->pos, "\\right", 6) == 0) {
                p->pos += 6;
                rdelim = parse_delim_token(p);
            } else {
                set_error(p, "missing \\right");
            }
            float above = inner.ascent - MATH_AXIS * em;
            float below = inner.descent + MATH_AXIS * em;
            float half = fmaxf(fmaxf(above, below), 0.42f * em) + 0.05f * em;
            float y_top = -MATH_AXIS * em - half;
            float y_bot = -MATH_AXIS * em + half;

            int l_start = p->out->count;
            float lw = emit_delimiter(p->out, ldelim, em, y_top, y_bot, 0.0f);
            (void)l_start;
            shift_items(p->out, inner.first, inner.last, lw, 0.0f);
            float rw = emit_delimiter(p->out, rdelim, em, y_top, y_bot, lw + inner.width + inner.italic_corr * 0.4f);

            box->first = first;
            box->last = p->out->count;
            box->width = lw + inner.width + inner.italic_corr * 0.4f + rw;
            box->ascent = fmaxf(inner.ascent, -y_top);
            box->descent = fmaxf(inner.descent, y_bot);
            box->cls = ATOM_ORD;
            return;
        }

        /* Operator names: \ln, \sin, \cos, ... */
        for (size_t i = 0; i < sizeof g_op_names / sizeof g_op_names[0]; i++) {
            if (!strcmp(cmd, g_op_names[i])) {
                emit_upright_word(p->out, g_op_names[i], em, box);
                return;
            }
        }

        /* Ellipsis */
        if (!strcmp(cmd, "dots") || !strcmp(cmd, "ldots")) {
            emit_upright_word(p->out, "...", em, box);
            box->cls = ATOM_ORD;
            return;
        }
        if (!strcmp(cmd, "cdots")) {
            int first = p->out->count;
            float cx = 0.0f;
            for (int k = 0; k < 3; k++) {
                MBox g;
                emit_glyph(p->out, 0x00B7, MATH_STYLE_UPRIGHT, cx, 0.0f, em, &g);
                cx += g.width + 0.06f * em;
            }
            box->first = first;
            box->last = p->out->count;
            box->width = cx;
            box->ascent = 0.35f * em;
            box->descent = 0.0f;
            box->cls = ATOM_ORD;
            return;
        }

        /* Named symbols & Greek letters */
        for (size_t i = 0; i < sizeof g_symbols / sizeof g_symbols[0]; i++) {
            if (!strcmp(cmd, g_symbols[i].name)) {
                emit_glyph(p->out, g_symbols[i].cp, g_symbols[i].style, 0.0f, 0.0f, em, box);
                AtomClass cls = g_symbols[i].cls;
                if ((g_symbols[i].cp == 0x00B1 || g_symbols[i].cp == 0x2213) && is_unary_context(prev_cls))
                    cls = ATOM_ORD;
                box->cls = cls;
                return;
            }
        }

        /* Unknown command: record error and render literal fallback so nothing crashes */
        char err[96];
        snprintf(err, sizeof err, "unknown command \\%s", cmd);
        set_error(p, err);
        emit_upright_word(p->out, cmd, em, box);
        box->cls = ATOM_ORD;
        return;
    }

    /* Single character token in math mode */
    p->pos++;
    if (isalpha((unsigned char)c)) {
        emit_glyph(p->out, (unsigned char)c, MATH_STYLE_ITALIC, 0.0f, 0.0f, em, box);
        box->cls = ATOM_ORD;
        return;
    }
    if (isdigit((unsigned char)c)) {
        emit_glyph(p->out, (unsigned char)c, MATH_STYLE_UPRIGHT, 0.0f, 0.0f, em, box);
        box->cls = ATOM_ORD;
        return;
    }
    if (c == '-') {
        emit_glyph(p->out, 0x2212, MATH_STYLE_UPRIGHT, 0.0f, 0.0f, em, box);
        box->cls = is_unary_context(prev_cls) ? ATOM_ORD : ATOM_BIN;
        return;
    }
    if (c == '+') {
        emit_glyph(p->out, '+', MATH_STYLE_UPRIGHT, 0.0f, 0.0f, em, box);
        box->cls = is_unary_context(prev_cls) ? ATOM_ORD : ATOM_BIN;
        return;
    }
    if (c == '=' || c == '<' || c == '>') {
        emit_glyph(p->out, (unsigned char)c, MATH_STYLE_UPRIGHT, 0.0f, 0.0f, em, box);
        box->cls = ATOM_REL;
        return;
    }
    if (c == '(' || c == '[') {
        emit_glyph(p->out, (unsigned char)c, MATH_STYLE_UPRIGHT, 0.0f, 0.0f, em, box);
        box->cls = ATOM_OPEN;
        return;
    }
    if (c == ')' || c == ']') {
        emit_glyph(p->out, (unsigned char)c, MATH_STYLE_UPRIGHT, 0.0f, 0.0f, em, box);
        box->cls = ATOM_CLOSE;
        return;
    }
    if (c == ',' || c == ';') {
        emit_glyph(p->out, (unsigned char)c, MATH_STYLE_UPRIGHT, 0.0f, 0.0f, em, box);
        box->cls = ATOM_PUNCT;
        return;
    }
    emit_glyph(p->out, (unsigned char)c, MATH_STYLE_UPRIGHT, 0.0f, 0.0f, em, box);
    box->cls = ATOM_ORD;
}

static void parse_group_or_atom(Parser *p, float em, int depth, MBox *out_box) {
    skip_spaces(p);
    if (p->s[p->pos] == '{') {
        p->pos++;
        parse_list(p, em, depth, STOP_BRACE, out_box);
        if (p->s[p->pos] == '}') p->pos++;
        else set_error(p, "unclosed '{'");
    } else {
        parse_base(p, em, depth, ATOM_NONE, out_box);
    }
}

/* Parse a base atom plus optional subscript (_) and superscript (^) in either order. */
static void parse_atom(Parser *p, float em, int depth, AtomClass prev_cls, MBox *box) {
    int first = p->out->count;
    parse_base(p, em, depth, prev_cls, box);

    bool has_sub = false, has_sup = false;
    MBox sub_box, sup_box;
    memset(&sub_box, 0, sizeof sub_box);
    memset(&sup_box, 0, sizeof sup_box);
    float script_em = fmaxf(em * 0.68f, p->base_em * 0.50f);

    for (;;) {
        size_t save = p->pos;
        skip_spaces(p);
        char c = p->s[p->pos];
        if (c == '_' && !has_sub) {
            p->pos++;
            has_sub = true;
            parse_group_or_atom(p, script_em, depth + 1, &sub_box);
        } else if (c == '^' && !has_sup) {
            p->pos++;
            has_sup = true;
            parse_group_or_atom(p, script_em, depth + 1, &sup_box);
        } else {
            p->pos = save;
            break;
        }
    }

    if (!has_sub && !has_sup) return;

    float base_w = box->width;
    float base_asc = box->ascent;
    float base_desc = box->descent;
    float sub_x = fmaxf(0.0f, base_w - box->sub_tuck);
    float sup_x = base_w + box->italic_corr;

    float sub_y = 0.0f, sup_y = 0.0f;
    if (has_sub) {
        sub_y = fmaxf(0.24f * em, base_desc + 0.09f * em);
        if (sub_y - sub_box.ascent < -0.32f * em)
            sub_y = sub_box.ascent - 0.32f * em;
    }
    if (has_sup) {
        sup_y = -fmaxf(0.42f * em, base_asc - 0.24f * em + sup_box.descent);
    }
    if (has_sub && has_sup) {
        /* Keep clear separation between superscript bottom and subscript top */
        float sep = (sub_y - sub_box.ascent) - (sup_y + sup_box.descent);
        float min_sep = 0.14f * em;
        if (sep < min_sep) {
            float push = 0.5f * (min_sep - sep);
            sup_y -= push;
            sub_y += push;
        }
    }

    float right = base_w;
    if (has_sub) {
        shift_items(p->out, sub_box.first, sub_box.last, sub_x, sub_y);
        float sr = sub_x + sub_box.width + sub_box.italic_corr;
        if (sr > right) right = sr;
        if (sub_y + sub_box.descent > base_desc) base_desc = sub_y + sub_box.descent;
        if (-(sub_y - sub_box.ascent) > base_asc) base_asc = -(sub_y - sub_box.ascent);
    }
    if (has_sup) {
        shift_items(p->out, sup_box.first, sup_box.last, sup_x, sup_y);
        float ur = sup_x + sup_box.width + sup_box.italic_corr;
        if (ur > right) right = ur;
        if (-(sup_y - sup_box.ascent) > base_asc) base_asc = -(sup_y - sup_box.ascent);
        if (sup_y + sup_box.descent > base_desc) base_desc = sup_y + sup_box.descent;
    }

    box->first = first;
    box->last = p->out->count;
    box->width = right + 0.04f * em;
    box->ascent = base_asc;
    box->descent = base_desc;
    box->italic_corr = 0.0f;
    box->sub_tuck = 0.0f;
}

static void parse_list(Parser *p, float em, int depth, StopMode stop, MBox *out_box) {
    int first = p->out->count;
    float cx = 0.0f, asc = 0.0f, desc = 0.0f;
    AtomClass prev_cls = ATOM_NONE;
    float prev_ic = 0.0f;
    bool compact = (em < p->base_em * 0.72f);

    for (;;) {
        skip_spaces(p);
        char c = p->s[p->pos];
        if (!c) break;
        if (stop == STOP_DOLLAR && c == '$') break;
        if (stop == STOP_BRACE && c == '}') break;
        if (stop == STOP_RIGHT && strncmp(p->s + p->pos, "\\right", 6) == 0 &&
            !isalpha((unsigned char)p->s[p->pos + 6])) break;
        if (c == '}') {
            /* Unexpected closing brace at top level */
            set_error(p, "unexpected '}'");
            p->pos++;
            break;
        }
        if (c == '^' || c == '_') {
            /* Orphan script without a base atom: attach to an empty base */
            MBox empty;
            memset(&empty, 0, sizeof empty);
            empty.first = empty.last = p->out->count;
            empty.cls = ATOM_ORD;
            /* Backtrack to let parse_atom attach script by handling inline */
            float script_em = fmaxf(em * 0.68f, p->base_em * 0.50f);
            bool is_sup = (c == '^');
            p->pos++;
            MBox sb;
            parse_group_or_atom(p, script_em, depth + 1, &sb);
            float sy = is_sup ? -0.42f * em : 0.24f * em;
            shift_items(p->out, sb.first, sb.last, cx, sy);
            cx += sb.width + 0.04f * em;
            if (-(sy - sb.ascent) > asc) asc = -(sy - sb.ascent);
            if (sy + sb.descent > desc) desc = sy + sb.descent;
            prev_cls = ATOM_ORD;
            prev_ic = 0.0f;
            continue;
        }

        size_t before_pos = p->pos;
        MBox atom;
        parse_atom(p, em, depth, prev_cls, &atom);
        if (p->pos == before_pos) {
            /* Safety against stalls on malformed input */
            p->pos++;
            continue;
        }

        float gap = pair_space(prev_cls, atom.cls, em, compact);
        if (atom.cls == ATOM_CLOSE && prev_ic > 0.0f) gap += prev_ic * 0.6f;
        /* Slightly tighter spacing around \cdot so A \cdot B reads cleanly */
        if (atom.first < atom.last && p->out->items[atom.first].kind == MATH_ITEM_GLYPH &&
            p->out->items[atom.first].codepoint == 0x00B7) {
            gap *= 0.72f;
        }
        cx += gap;
        if (cx < 0.0f) cx = 0.0f;

        shift_items(p->out, atom.first, atom.last, cx, 0.0f);
        cx += atom.width;
        if (atom.ascent > asc) asc = atom.ascent;
        if (atom.descent > desc) desc = atom.descent;

        prev_cls = atom.cls;
        prev_ic = atom.italic_corr;
    }

    out_box->first = first;
    out_box->last = p->out->count;
    out_box->width = cx;
    out_box->ascent = asc;
    out_box->descent = desc;
    out_box->italic_corr = prev_ic;
    out_box->sub_tuck = 0.0f;
    out_box->cls = ATOM_ORD;
}

/* Check whether an unescaped '$' starting at s[pos] has a matching closing '$' later. */
static bool has_closing_dollar(const char *s, size_t pos) {
    int inner = 0;
    for (size_t i = pos + 1; s[i]; i++) {
        if (s[i] == '\\' && s[i + 1] == '$') { i++; inner++; continue; }
        if (s[i] == '$') return inner > 0;
        inner++;
    }
    return false;
}

bool mathtext_layout(const char *s, float base_em, MathLayout *out) {
    if (!out) return false;
    memset(out, 0, sizeof *out);
    out->ok = true;
    if (!s || !s[0] || base_em <= 0.0f) return true;

    Parser p = { s, 0, base_em, out };
    float cx = 0.0f;
    float max_asc = 0.72f * base_em;
    float max_desc = 0.22f * base_em;

    while (s[p.pos]) {
        if (s[p.pos] == '\\' && s[p.pos + 1] == '$') {
            p.pos += 2;
            MBox g;
            emit_glyph(out, '$', MATH_STYLE_UPRIGHT, cx, 0.0f, base_em, &g);
            cx += g.width;
            if (g.ascent > max_asc) max_asc = g.ascent;
            if (g.descent > max_desc) max_desc = g.descent;
            continue;
        }
        if (s[p.pos] == '$' && has_closing_dollar(s, p.pos)) {
            p.pos++; /* skip opening $ */
            MBox seg;
            parse_list(&p, base_em, 0, STOP_DOLLAR, &seg);
            if (s[p.pos] == '$') p.pos++;
            else set_error(&p, "unclosed '$'");
            shift_items(out, seg.first, seg.last, cx, 0.0f);
            cx += seg.width;
            if (seg.ascent > max_asc) max_asc = seg.ascent;
            if (seg.descent > max_desc) max_desc = seg.descent;
            continue;
        }
        /* Prose character outside $...$ */
        unsigned char ch = (unsigned char)s[p.pos++];
        MBox g;
        emit_glyph(out, ch, MATH_STYLE_UPRIGHT, cx, 0.0f, base_em, &g);
        cx += g.width;
        if (g.ascent > max_asc) max_asc = g.ascent;
        if (g.descent > max_desc) max_desc = g.descent;
    }

    /* Compute tight bounding box across all emitted primitives so no glyph,
       rule or stroke can ever escape [0, width] x [0, height]. */
    float min_x = 0.0f, max_x = cx;
    float min_y = -max_asc, max_y = max_desc;
    for (int i = 0; i < out->count; i++) {
        const MathItem *it = &out->items[i];
        if (it->bx0 < min_x) min_x = it->bx0;
        if (it->bx1 > max_x) max_x = it->bx1;
        if (it->by0 < min_y) min_y = it->by0;
        if (it->by1 > max_y) max_y = it->by1;
    }

    float pad = 0.04f * base_em;
    float shift_x = (min_x < 0.0f ? -min_x : 0.0f) + pad;
    float shift_y = -min_y + pad;
    shift_items(out, 0, out->count, shift_x, shift_y);

    out->width = (max_x + shift_x) + pad;
    out->height = (max_y + shift_y) + pad;
    out->baseline = shift_y;
    return out->ok;
}

void mathtext_measure(const char *s, int font_size, float *w, float *h) {
    int fs = font_size < 1 ? 1 : (font_size > 3 ? 3 : font_size);
    MathLayout layout;
    mathtext_layout(s, MATH_BASE_EM * (float)fs, &layout);
    if (w) *w = layout.width;
    if (h) *h = layout.height;
}

int mathtext_glyph_count(const MathLayout *layout) {
    if (!layout) return 0;
    int n = 0;
    for (int i = 0; i < layout->count; i++) {
        if (layout->items[i].kind == MATH_ITEM_GLYPH) n++;
    }
    return n;
}
