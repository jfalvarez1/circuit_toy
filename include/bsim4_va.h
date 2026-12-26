/**
 * Circuit Playground - the BSIM4 MOSFET as a part. Its equations are compiled in (bsim4_part.h), and this module
 * stands for them wherever a part names a Verilog-A module: on a line of a netlist, in a saved circuit, in the
 * library of sources. Its parameters are those of a BSIM4 .model card and of a transistor's own line, and TYPE.
 *
 *   N1 d g s b VA bsim4 TYPE -1 W 2u L 0.18u VTH0 -0.42 TOXE 4n M 2
 */
#ifndef BSIM4_VA_H
#define BSIM4_VA_H

#define BSIM4_MODULE "bsim4"

static const char BSIM4_TEXT[] =
"// The BSIM4 MOSFET, with the equations published by the BSIM Research Group of the University of California,\n"
"// Berkeley. They are built into the program. TYPE = -1 makes a P channel.\n"
"(* compiled = \"bsim4\" *)\n"
"module bsim4(d, g, s, b);\n"
"  inout d, g, s, b;\n"
"  electrical d, g, s, b;\n"
"endmodule\n";

#endif // BSIM4_VA_H
