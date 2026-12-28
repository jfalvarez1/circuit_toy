/* What the numbers on each circuit's sheet have to be. How to read a row: equation_test.h. */

#define NO_NUMBER "its equation is in symbols only"
#define NO_VALUE "it is about logic levels or shapes, with no value given"

static const EqSheet eq_sheets[CIRCUIT_TYPE_COUNT] = {
 [CIRCUIT_RC_LOWPASS] = { .row = { {"# kHz", "1/(2*pi*R3*C4)"} } },
 [CIRCUIT_RC_HIGHPASS] = { .row = { {"# kHz", "1/(2*pi*C3*R4)"} } },
 [CIRCUIT_RL_LOWPASS] = { .row = { {"# kHz", "R4/(2*pi*L3)"} } },
 [CIRCUIT_RL_HIGHPASS] = { .row = { {"# kHz", "R3/(2*pi*L4)"} } },
 [CIRCUIT_VOLTAGE_DIVIDER] = { .001, 0, 1e-5, .row = { {"= # V", "OUT.avg"} } },
 [CIRCUIT_INVERTING_AMP] = { .004, .002, 1e-6, .row = {
    {"gain=#|= # V_in", "-OUT.pp/IN.pp"}, {"input at # V", "U4.a.max"}, {"becomes #", "R5/R3", "R5=100k"}, GIVEN("to #k", TRY) } },
 [CIRCUIT_NONINVERTING_AMP] = { .004, .002, 1e-6, .row = { {"gain=#|= # V_in", "OUT.pp/IN.pp"} } },
 [CIRCUIT_VOLTAGE_FOLLOWER] = { .none = NO_NUMBER },
 [CIRCUIT_HALFWAVE_RECT] = { .05, .0166667, 5e-6, .row = { {"# V", "IN.max-OUT.max"} } },
 [CIRCUIT_LED_WITH_RESISTOR] = { .01, .005, 1e-5, .row = { {"= # mA", "R3.i.avg"}, {"about # V", "OUT.avg"} } },
 [CIRCUIT_COMMON_EMITTER] = { .02, .018, 5e-6, .row = { {"~ #", "-OUT.pp/IN.pp"} } },
 [CIRCUIT_COMMON_SOURCE] = { .none = NO_NUMBER },
 [CIRCUIT_COMMON_DRAIN] = { .none = NO_NUMBER },
 [CIRCUIT_MULTISTAGE_AMP] = { .02, .018, 2e-6, .row = {
    {"~ #", "OUT.pp/IN.pp"}, {"a # mV input", "V3"}, {"about # mV", "OUT.pp/2", 0, .05, ABOUT} } },
 [CIRCUIT_DIFFERENTIAL_PAIR] = { .004, .002, 1e-6, .row = {
    {"(2) = #", "R2.i.avg/0.02585*R2/2"}, {"gain to #", "OUT.pp/(IN.pp*2)"}, GIVEN("to # mV", TRY) } },
 [CIRCUIT_CURRENT_MIRROR] = { .01, .005, 1e-5, .row = { {"(# V -", "V1"}, {"= # mA", "R6.i.avg"} } },
 [CIRCUIT_PUSH_PULL] = { .004, .002, 1e-6, .row = {
    {"# V", "IN.max-OUT.max"} } },
 [CIRCUIT_CMOS_INVERTER] = { .none = NO_VALUE },
 [CIRCUIT_INTEGRATOR] = { .none = NO_NUMBER },
 [CIRCUIT_DIFFERENTIATOR] = { .none = NO_NUMBER },
 [CIRCUIT_SUMMING_AMP] = { .01, .005, 1e-5, .row = { {"= # V", "OUT.avg"}, {"input at # V", "U8.a.avg"} } },
 [CIRCUIT_COMPARATOR] = { .02, 0, 1e-5, .row = { {"+- # V", "(OUT.max-OUT.min)/2"}, {"threshold at # V", "V1*R5/(R4+R5)"} } },
 [CIRCUIT_FULLWAVE_BRIDGE] = { .3, .2, 1e-5, .row = { {"= # V", "R7.i.avg/(2*V1.f*Ce6)"} } },
 [CIRCUIT_CENTERTAP_RECT] = { 1, .95, 2e-5, .row = {
    {"- # V", "D4.a.max-D4.b.max", 0, .1, "0.7 V is the usual figure for a silicon diode"}, {"= # V", "OUT.avg"} } },
 [CIRCUIT_AC_DC_SUPPLY] = { 1, .9, 2e-5, .row = {
    {"= # V at light", "V1*T3-2*0.7"}, GIVEN("x # V", "the usual figure for a silicon diode, also used in the row above"),
    {"almost # V", "V1*T3-2*0.7-OUT.avg", 0, .2, "said as \"almost\""}, {"climbs to # V", "OUT.avg", "R9=10k"}, GIVEN("load to #k", TRY) } },
 [CIRCUIT_AC_DC_AMERICAN] = { 1, .9, 2e-5, .row = {
    {"US # V|American # V/|# V AC to", "V1/sqrt(2)"}, {"V-# V|a # V transformer|down to # V AC", "V1*T3/sqrt(2)"}, {"/# Hz", "V1.f"},
    {"to # V DC", "OUT.avg"}, {"= # V at most", "R9.i.avg/(2*V1.f*Ce8)"} } },
 [CIRCUIT_DIFFERENCE_AMP] = { .row = { GIVEN("by #%", TRY) } },
 [CIRCUIT_TRANSIMPEDANCE] = { .01, .005, 1e-5, .row = { {"= # V", "OUT.avg"}, {"input at # V", "U7.a.avg"} } },
 [CIRCUIT_INSTR_AMP] = { .004, .002, 1e-6, .row = { {"(R_g) = #", "OUT.pp/IN.pp"} } },
 [CIRCUIT_SALLEN_KEY_LP] = { .row = { {"= # kHz", "1/(2*pi*sqrt(R7*R8*C9*C10))"} } },
 [CIRCUIT_BANDPASS_ACTIVE] = { .row = { {"= # kHz", "1/(2*pi*sqrt(R7*R9*C8*C10))"} } },
 [CIRCUIT_NOTCH_FILTER] = { 3, 2, 1e-3, .row = {
    {"# Hz", "1/(2*pi*R3*C7)"}, {"only #%", "OUT.pp/IN.pp", "R11=10k;V1.sweep=0;V1.f=2"}, {"two #k", "R3"}, {"the # Mohm", "R11"},
    GIVEN("to #k", TRY) } },
 [CIRCUIT_WIEN_OSCILLATOR] = { .05, .04, 1e-6, .row = { {"= # kHz", "1/(2*pi*R5*C6)"}, {"= # kHz", "OUT.f"} } },
 [CIRCUIT_CURRENT_SOURCE] = { .01, .005, 1e-5, .row = { {"~ # mA", "R11.i.avg"} } },
 [CIRCUIT_WINDOW_COMP] = { .row = { {"while # V", "V3*R9/(R7+R8+R9)"}, {"< # V", "V3*(R8+R9)/(R7+R8+R9)"} } },
 [CIRCUIT_HYSTERESIS_COMP] = { .row = {
    {"= # V(1", "V1*R11/(R10+R11)"}, {"= # V +-", "V1*R11/(R10+R11)*(1+R7/R9)"},
    {"+- # V (R)", "U8.vmax"}, {"V +- # V Feedback", "U8.vmax*R7/R9"} } },
 [CIRCUIT_ZENER_REF] = { .01, .005, 1e-5, .row = { {"about # V", "OUT.avg"}, GIVEN("between # V|and # V", TRY) } },
 [CIRCUIT_PRECISION_RECT] = { .row = { GIVEN("# V", "the usual figure for a silicon diode") } },
 [CIRCUIT_7805_REG] = { .01, .005, 1e-5, .row = {
    {"fixed # V|= # V", "OUT.avg"}, {"above about # V", "if(OUT.avg > 4.9, V1, 0)", "V1=7"}, {"about # V of", "if(OUT.avg > 4.9, V1-5, 0)", "V1=7"},
    GIVEN("to # V.", TRY) } },
 [CIRCUIT_LM317_REG] = { .01, .005, 1e-5, .row = {
    {"= # V(|keeps # V", "R5.v.avg", 0, .01, "its output resistance takes a little"}, {") = # V", "OUT.avg"}, GIVEN("to #k", TRY), {"for # V", "OUT.avg", "R6=1.2k"} } },
 [CIRCUIT_TL431_REF] = { .01, .005, 1e-5, .row = { {"# V", "OUT.avg"} } },
 [CIRCUIT_SERIES_RLC] = { .row = { {"# Hz", "1/(2*pi*sqrt(L4*C5))"} } },
 [CIRCUIT_PARALLEL_RLC] = { .row = { {"# Hz", "1/(2*pi*sqrt(L4*C5))"} } },
 [CIRCUIT_WHEATSTONE] = { .01, .005, 1e-5, .row = { {"= # V", "OUT.avg-R3.b.avg"}, {"the #k", "R6"}, {"to #k", "R5"} } },
 [CIRCUIT_PEAK_DETECTOR] = { .row = { {"# ms", "R7*C5"}, {"# kHz", "V1.f"} } },
 [CIRCUIT_CLAMPER] = { .5, .49, 2e-6, .row = { {"- # V)", "-OUT.min"}, {"about # V", "OUT.min"} } },
 [CIRCUIT_PHASE_SHIFT_OSC] = { .04, .03, 1e-6, .row = {
    {"oscillator, about # kHz|to # kHz", "OUT.f"}, {"RC) = # kHz", "1/(2*pi*sqrt(3)*R5*C4)"}, {"is # times", "R2/R5"}, {"Below #k", "12*R5"} } },
 [CIRCUIT_RC_BANDPASS] = { .row = {
    {"= # kHz", "1/(2*pi*sqrt(R4*C3*R6*C7))"}, {"f1, # Hz", "1/(2*pi*R4*C3)", 0, .01, "rounded"}, {"f2, # kHz", "1/(2*pi*R6*C7)"} } },
 [CIRCUIT_LC_LOWPASS] = { .row = { {"# kHz", "1/(2*pi*sqrt(L3*C4))"} } },
 [CIRCUIT_ZENER_CLIPPER] = { .01, .005, 1e-6, .row = { {"+ # V", "OUT.max-DZ4", "V1.sweep=0"}, {"= # V", "OUT.max", "V1.sweep=0"} } },
 [CIRCUIT_VOLTAGE_DOUBLER] = { .3, .29, 2e-6, .row = { {"- # V", "2*V1-OUT.avg", "V1.sweep=0"} } },
 [CIRCUIT_RELAXATION_OSC] = { .05, .02, 1e-6, .row = { {"# Hz", "OUT.f", 0, .02, ABOUT} } },
 [CIRCUIT_HALFWAVE_FILTERED] = { .none = NO_NUMBER },
 [CIRCUIT_HV_345_LINE] = { .3, .2, 2e-5, .row = {
    {"# kV", "V1*sqrt(1.5)"}, {"#-mile|# miles", "TL3"}, {"# MW", "1.5*V1^2/R4"}, {"is #%", "1-OUT.rms/IN.rms"} } },
 [CIRCUIT_HV_138_LINE_VAR] = { .4, .3, 2e-5, .row = {
    {"# kV Line|# kV line", "V1*sqrt(1.5)"}, {"#-mile", "TL3"}, {"from # kV", "OUT.rms"}, {"to # kV", "OUT.rms", "SW7=1"} } },
 [CIRCUIT_MV_FEEDER] = { .1, .05, 1e-5, .row = {
    {"# kV", "V1*sqrt(1.5)"}, {"#-mile|# miles", "TL3"}, {"# MW", "V1^2/2/R4"}, {"= #%", "1-OUT.rms/IN.rms"}, GIVEN("within #%", "a rule of the trade") } },
 [CIRCUIT_POLE_XFMR] = { .4, .3, 2e-5, .row = {
    {"# kV", "V1/sqrt(2)"}, {"to # V|at # V", "OUT.rms"}, {"(I_1) = #", "1/T3"},
    {"about # A", "R5.i.rms"}, {"only # A", "V1.i.rms"} } },
 [CIRCUIT_GEN_GSU] = { .4, .3, 2e-5, .row = {
    {"@ # kV generator|about # kV", "V1*sqrt(1.5)"}, {"to # kV", "V1*sqrt(1.5)*T4"}, {"# MW", "1.5*(V1*T4)^2/R7"}, {"by # and|by # squared|of #", "OUT.rms/IN.rms"} } },
 [CIRCUIT_GRID_CHAIN] = { .4, .3, 2e-5, .row = {
    {"# kV to", "V1*sqrt(1.5)"}, {"to # V", "V1/sqrt(2)*T3*T7*T11*T15"} } },
 [CIRCUIT_FERRANTI_LINE] = { .6, .5, 2e-5, .row = {
    {"#-mile", "TL3"}, {"# kV", "V1*sqrt(1.5)"}, {"LC/2) = #", "1/(1-TL3.X*2*pi*V1.f*TL3.C)"}, {") = #", "OUT.rms/IN.rms"} } },
 [CIRCUIT_TESLA_COIL] = { .row = {
    {"# kHz", "1/(2*pi*sqrt((L11+L12)*C9))", 0, .01, ABOUT}, {"~ # kHz", "1/(2*pi*sqrt((L17+T14^2*L12)*(C19+TL21.C)))"}, {"# us", "tdiv"}, {"coil, #", "TL21.d"} } },
 [CIRCUIT_TESLA_COIL_BIG] = { .row = {
    {"# kHz", "1/(2*pi*sqrt((L11+L12)*C9))"}, {"= # kHz", "1/(2*pi*sqrt((L17+T14^2*L12)*(C19+TL21.C)))"}, {"an #", "TL21.d"} } },
 [CIRCUIT_TESLA_COIL_DETUNED] = { .row = {
    {"primary # kHz", "1/(2*pi*sqrt((L11+L12)*C9))"}, {"secondary # kHz", "1/(2*pi*sqrt((L17+T14^2*L12)*(C19+TL21.C)))"},
    {"to # nF", "(L17+T14^2*L12)*(C19+TL21.C)/(L11+L12)"} } },
 [CIRCUIT_LINE_MODEL_LADDER] = { .row = { {"#-mile", "TL3"}, {"same #-mile", "TL7"}, {"The same #-mile", "TL11"} } },
 [CIRCUIT_DC_LINE_DROP] = { .01, .005, 1e-5, .row = { {"= # A", "R4.i.avg"}, {"gets # V", "OUT.avg"}, {"the # V", "V1"} } },
 [CIRCUIT_PC_OVERCURRENT] = { .039, .0223333, 5e-6, .row = {
    {"> # A", "(V20+D14.a.max-D14.b.max)*T3/(R5*sqrt(2))", 0, .01, "the diode's drop moves with the current"}, {"# ms", "PLS11.delay"}, {"CT #:5", "5*T3"} } },
 [CIRCUIT_PC_DIFFERENTIAL] = { .row = { {"at # ms trips", "PLS10.delay"}, {"at # ms does", "PLS15.delay"} } },
 [CIRCUIT_PC_DISTANCE] = { .row = {
    {"= # %|to #%", "R6/T4/T13/hypot(TL16.R+TL17.R,TL16.X+TL17.X)"}, {"at #% of", "TL16/(TL16+TL17)"}, GIVEN("at #% does", "the far end of the line") } },
 [CIRCUIT_PC_BREAKER_FAIL] = { .row = { {"a # ms|after # ms", "R6*C7*ln(5/(5-V10))"}, GIVEN("to # ms", TRY) } },
 [CIRCUIT_SIL_LOADING] = { .4, .3, 2e-5, .row = {
    {"# mi", "TL3"}, {"# kV", "V1*sqrt(1.5)"}, {"# MW", "1.5*V1^2*sqrt(2*pi*60*2*TL3.C/TL3.X)", 0, .005, "rounded"},
    {"about #%", "1-OUT.rms/was.OUT.rms", "SW6=1"} } },
 [CIRCUIT_SERIES_COMP] = { .row = { {"# % series", "1/(2*pi*60*C4)/(TL3.X+TL6.X)"} } },
 [CIRCUIT_HV_765_LINE] = { .row = {
    {"# kV Line|# kV line,|One # kV", "V1*sqrt(1.5)"}, {"# mi|# miles", "TL3"}, {"~# MW", "1.5*V1^2/R4", 0, .02, "said as \"~\""},
    {"= # MW", "1.5*V1^2*sqrt(2*pi*60*2*TL3.C/TL3.X)", 0, .003, "rounded"}, GIVEN("at # kV", "the lower voltage it is compared with"), {"to # ohm", "R4/2"} } },
 [CIRCUIT_3PH_Y_BALANCED] = { .1, .05, 1e-5, .row = { {"(# ohm", "R13"}, {"at # V", "NEUT.max"} } },
 [CIRCUIT_3PH_UNBALANCED] = { .row = { {"(# ohm", "R13"}, GIVEN("to # Mohm", TRY) } },
 [CIRCUIT_3PH_345_LINE] = { .4, .3, 2e-5, .row = {
    {"# kV", "V1*sqrt(1.5)"}, {"= # MW", "3*OUT.rms*R8.i.rms"}, {"take # MW", "1.5*V1^2/R4"} } },
 [CIRCUIT_3PH_RECTIFIER] = { .05, .0333333, 2e-6, .row = {
    {"# Hz", "6*V2.f"}, {"ripple, # x|= # V_(LL)", "3*sqrt(2)/pi"}, {"= # V", "R13.v.avg"}, {"only #%", "sqrt(R13.v.rms^2-R13.v.avg^2)/R13.v.avg"} } },
 [CIRCUIT_SCHMITT_BISTABLE] = { .row = { {"/-# V|R_2) = +- # V", "U3.vmax*R5/(R4+R5)"}, {"+- # V (R_1)", "U3.vmax"} } },
 [CIRCUIT_TRI_SQUARE_GEN] = { .005, .003, 2e-7, .row = { {"# kHz", "R5/(4*R6*C8*R4)"}, {"= # kHz", "OUT.f"} } },
 [CIRCUIT_FUNCTION_GEN] = { .005, .003, 5e-7, .row = {
    {"1, then #", "R11/(R10+R11)"}, {"0.69, then #", "1/(1+R10/R11+R10/R15)"}, {"than # dB", "min(30,-OUT.h3)"} } },
 [CIRCUIT_COLPITTS] = { .row = {
    {"divider, # kHz|= # kHz", "1/(2*pi*sqrt(L8*C6*C10/(C6+C10)))"}, GIVEN("to # nF", TRY), {"for # kHz", "1/(2*pi*sqrt(L8*C6*C10/(C6+C10)))", "C6=2n"} } },
 [CIRCUIT_RING_OSC] = { 2e-4, 1e-4, 5e-9, .row = { {"~# kHz", "OUT.f", 0, .01, "said as \"~\""} } },
 [CIRCUIT_HARTLEY] = { 2e-4, 1.5e-4, 5e-9, .row = {
    {"# kHz", "1/(2*pi*sqrt((L5+L8)*C6))"}, {"about #%", "OUT.f*2*pi*sqrt((L5+L8)*C6)-1"} } },
 [CIRCUIT_CLAPP] = { 2e-4, 1.5e-4, 2e-9, .row = {
    {"setting f: # MHz", "OUT.f"}, {"= # MHz", "1/(2*pi*sqrt(L8/(1/C6+1/C9+1/C10)))"}, GIVEN("to # pF", TRY
    ), {"for # MHz", "1/(2*pi*sqrt(L8/(1/C6+1/C9+1/C10)))", "C9=47p"} } },
 [CIRCUIT_THEVENIN] = { .01, .005, 1e-5, .row = { {"Vth # V|Vth, # V", "V1*R4/(R3+R4)"}, {"# k", "R3*R4/(R3+R4)+R6"}, {"= # V", "OUT.avg"} } },
 [CIRCUIT_SUPERPOSITION] = { .01, .005, 1e-5, .row = {
    {"V = # V + 2", "V1*R4*R7/(R4+R7)/(R3+R4*R7/(R4+R7))"}, {"V + # V + ", "V5*R3*R7/(R3+R7)/(R4+R3*R7/(R3+R7))"}, {"V + # V =", "I9/(1/R3+1/R4+1/R7)"},
    {"33 V = # V", "OUT.avg"}, {"to # V", "OUT.avg", "I9=0"} } },
 [CIRCUIT_RC_STEP] = { .row = {
    {"= # V(1", "2*SQ1"}, {"= # ms", "R3*C4"}, {"# % at|# % of|to # %", "1-exp(-1)"}, GIVEN("-# %", "the end of a rise time as it is defined"), {"= # tau", "ln(9)"} } },
 [CIRCUIT_RL_STEP] = { .row = { {"# us", "L3/R4"}, {"# V", "2*SQ1"} } },
 [CIRCUIT_RLC_RING] = { .0024, 0, 1e-7, .row = {
    {"# % overshoot", "OUT.max/5-1", 0, .02, "the inductor's own 0.1 ohm takes a little"}, {"# us", "2*pi*sqrt(L4*C5)"}, {"# kHz", "1/(2*pi*sqrt(L4*C5))"},
    {"to # ohm", "2*sqrt(L4/C5)"} } },
 [CIRCUIT_RLC_DAMPING] = { .row = { {"R = #|# ohm: rings", "R3"}, {"/ # /|= # ohm|# ohm: critical", "2*sqrt(L11/C12)"}, {"# ohm: critical|/ # /", "R10"},
    {"/ #:|#k: slow", "R17"} } },
 [CIRCUIT_OPAMP_SAT] = { .004, .002, 1e-6, .row = {
    {"Gain #|= # V_in", "-R6/R3"}, {"+- # V", "OUT.max"}, {"A # V peak", "V1"}, {"need # V", "V1*R6/R3"}, {"input at # V", "R6.a.max", "V1=1"},
    GIVEN("input to # V", TRY) } },
 [CIRCUIT_SINGLE_TUNED_AMP] = { .row = { {"# kHz", "1/(2*pi*sqrt(L14*C15))"} } },
 [CIRCUIT_COMMON_BASE] = { .05, .0499, 5e-7, .row = {
    {"= #,", "OUT.pp/IN.pp"}, {"= # ohm", "0.02585/R14.i.avg"}, GIVEN("add # ohm", TRY) } },
 [CIRCUIT_DARLINGTON] = { .row = { {"= # Mohm", "Q6.bf*Q7.bf*R8"}, {"a #k source", "R5"}, {"drives # ohm", "R8"} } },
 [CIRCUIT_SR_LATCH] = { .none = NO_VALUE },
 [CIRCUIT_POWER_PLANT] = { .4, .3, 2e-5, .row = {
    {"bank, breakers, # kV|to # kV", "G1*sqrt(1.5)*T3"}, {"makes # kV", "G1*sqrt(1.5)"}, {"= # MW", "3*OUT.rms*R8.i.rms", 0, .002, "it is 487.5 and a little"} } },
 [CIRCUIT_SUBSTATION] = { .4, .3, 2e-5, .row = {
    {"# kV lines|from # kV|at # kV", "G1*sqrt(1.5)"}, {"to # kV|the # kV", "G1*sqrt(1.5)*T5"}, {"about #%", "OUT.rms/was.OUT.rms-1", "SW12=1;SW24=1;SW36=1"} } },
 [CIRCUIT_IO_PUSH_PULL] = { .row = { {"# MHz", "1/PLS3.T"}, {"# pF", "C11"} } },
 [CIRCUIT_IO_OPEN_DRAIN] = { .row = { {"#k", "R8"}, {"# ns", "R8*C9"} } },
 [CIRCUIT_IO_OPEN_COLLECTOR] = { 4e-5, 2e-5, 2e-8, .row = {
    {"# V logic|# V in|The # V signal", "PLS3"}, {"a # V line|and # V out", "V1"}, GIVEN("up to # V", TRY),
    {"about # V", "OUT.max", "V1=12"} } },
 [CIRCUIT_IO_I2C_BUS] = { .row = { {"#k", "R13"}, {"# pF", "C14"} } },
 [CIRCUIT_IO_I2C_LEVEL] = { 4e-5, 2e-5, 2e-8, .row = {
    {"gate at # V,|sides: # V|sits at # V", "V1"}, {"> # V", "V13"}, {"one at # V and", "_3V3.max"}, {"and one at # V", "OUT.max"} } },
 [CIRCUIT_IO_INPUT_DEBOUNCE] = { .row = { {"# ms", "R8*C9"}, GIVEN("# nF", TRY) } },
 [CIRCUIT_IO_LOW_SIDE] = { .006, .002, 1e-6, .row = { {"to # V", "OUT.max"}, {"above # V", "V1"} } },
 [CIRCUIT_IO_HIGH_SIDE] = { .006, .002, 1e-6, .row = {
    {"# V logic|A # V pin", "PLS3"}, {"the # V rail|below # V|the # V needed", "V1"}, {"almost # V", "OUT.max"}, {"gives # V", "OUT.min"} } },
 [CIRCUIT_IO_SPI] = { .row = {
    {"SCLK # MHz", "1/PLS1.T"}, {"MOSI # MHz", "1/PLS6.T"}, {"# ohm", "R3"}, {"# pF", "C4"}, {"# ns", "R3*C4"}, GIVEN("# nF", TRY), {"reaches # V", "PLS1"} } },
 [CIRCUIT_IO_UART] = { 6e-4, 2e-4, 5e-7, .row = {
    {"UART # V|@ # V to 3.3 V|to # V: direct|between # V|A # V output|= # V (2|a # V TTL", "PLS1"},
    {"5 V <-> # V|# V to 5 V|and # V|a # V input", "PLS8"}, {"5 V to # V|k) = # V", "OUT.max"},
    {"(# k)/", "R4"}, {"/(# k +", "R3"}, {"+ # k)", "R4"}, {"V_IH = # V|above # V", "NOT10.th"} } },
 [CIRCUIT_IO_RS485] = { .row = { {"# ohm", "R7"}, {"by # V", "V8"} } },
 [CIRCUIT_IO_SPMI] = { .row = {
    {"(# V)|: # V|at # V|= # V -", "PLS1"}, {"- # V", "0.65*PLS1"}, {"2 V = # V", "PLS1-0.65*PLS1"}, {"# MHz", "1/PLS1.T"}, {"# ohm", "R3"}, {"# pF", "C4"} } },
 [CIRCUIT_TX_69KV] = { .4, .3, 2e-5, .row = {
    {"# kV", "V1*sqrt(1.5)"}, {"# mi|# miles", "TL3"}, {"# MVA", "1.5*V1^2/hypot(R4,2*pi*V1.f*L5)"}, {"# pf", "R4/hypot(R4,2*pi*V1.f*L5)"},
    {"= #%", "1-OUT.rms/IN.rms"}, GIVEN("above #%", "a grid rule") } },
 [CIRCUIT_TX_LADDER] = { .4, .3, 2e-5, .row = {
    {"# kV bus (0.99 pu) 138|at # kV and", "V1*sqrt(1.5)"}, {"pu) # kV bus (0.97", "V1*sqrt(1.5)*T7"}, {"pu) # kV bus (0.96", "V1*sqrt(1.5)*T7*T14"},
    {"345 kV bus (# pu", "R4.v.rms*sqrt(2)/V1"}, {"138 kV bus (# pu", "_138KV.rms*sqrt(2)/(V1*T7)"}, {"69 kV bus (# pu", "_69KV.rms*sqrt(2)/(V1*T7*T14)"},
    {"12.47 kV bus (# pu", "_12KV.rms*sqrt(3)/12470"}, {"+# %", "T21/(12.47/69)-1"}, {"(# V per", "OUT.rms/2"}, {") # V service|the # V at", "12470/sqrt(3)*T28"},
    GIVEN("/ # kV and|pu) # kV bus (0.99 pu, LTC|and # kV to|at # kV has", "the rated voltage of the bus"), {"the # V service", "12470/sqrt(3)*T28"} } },
 [CIRCUIT_TX_WIND] = { .row = { {"# kV strings", "V15*sqrt(1.5)/T11"}, {"> # kV|to # kV", "V15*sqrt(1.5)"}, {"runs # degrees", "V1.ph"} } },
 [CIRCUIT_TX_PLANT] = { .row = {
    {"@ # kV Industrial|service at # kV", "V1*sqrt(1.5)"}, {"@ # /", "V1*sqrt(1.5)/1000"}, {"/# kV", "V1*sqrt(1.5)*T4"}, {"at # kV,", "V1*sqrt(1.5)*T4"},
    {"# V", "V1*sqrt(1.5)*T4*T10"} } },
 [CIRCUIT_RES_SERVICE] = { .4, .3, 2e-5, .row = {
    {"= # A", "R9.i.rms"}, {"/# V", "V1/sqrt(2)*T3"}, {"are # V", "V1/sqrt(2)*T3"}, {"and # V", "V1/sqrt(2)*(T3+T4)"}, GIVEN("to # ohm", TRY) } },
 [CIRCUIT_RES_BRANCH] = { .1, .05, 1e-5, .row = {
    {"@ # V", "V1/sqrt(2)"}, {"# A", "V1/sqrt(2)/R4"}, {"loses #%", "1-OUT.rms/IN.rms"}, {"thick one #%", "1-BR10.rms/IN.rms"},
    GIVEN("NEC # %|than #%", "the NEC's figure"), GIVEN("# ft", "the length of wire that R3 and R6 stand for") } },
 [CIRCUIT_RES_ACSTART] = { .166, .1327, 1e-5, .row = {
    {"# A", "V1/sqrt(2)/hypot(R10,2*pi*V1.f*L11)"}, {"# %", "1-was.OUT.rms/OUT.rms", "PLS8=0"}, GIVEN("# ohm", TRY) } },
 [CIRCUIT_RES_SOLAR] = { .2, .1, 1e-5, .row = { {"# kW", "V1*I6/2"}, {"= # V", "R3.v.rms"}, GIVEN("to # V", "the limit of the standard") } },
 [CIRCUIT_COM_480Y] = { .2, .1, 1e-5, .row = {
    {"/# V|# V lighting|x # V|at # V", "G1/sqrt(2)"}, {"= # V Motors", "G1*sqrt(1.5)"},
    {"# hp", "R4.i.rms*50/65", 0, .05, "the NEC takes 65 A for a 50 hp motor at 460 V"},
    GIVEN("than # V", "the usual lighting voltage it is compared with") } },
 [CIRCUIT_COM_208Y] = { .1, .05, 1e-5, .row = {
    {"/# V", "G1/sqrt(2)"}, {"/# A", "R10.i.rms"}, {"A # A", "R4.i.rms"}, {"B # A", "R7.i.rms"}, {"C # A", "R10.i.rms"}, {"= # A|here # A", "R12.i.rms"},
    {"the # A", "R4.i.rms+R7.i.rms+R10.i.rms"}, GIVEN("to # ohm", TRY) } },
 [CIRCUIT_COM_PFC] = { .4, .3, 1e-5, .row = {
    {"@ # ->", "R4/hypot(R4,2*pi*V1.f*L5)"}, {"# pf", "abs(V1.p.avg)/(V1.v.rms*V1.i.rms)", "SW7=1"}, {"# uF", "C8"},
    {"# mV here", "R2"}, GIVEN("= # A", "the scale of the meter resistor, checked by its millivolts"), {"from # A", "V1.i.rms"}, {"to # A", "V1.i.rms", "SW7=1"} } },
 [CIRCUIT_COM_ATS] = { .row = {
    {"opens at # ms", "PLS4.pw"}, {"closes at # ms", "PLS9.delay"}, {"for # ms", "PLS9.delay-PLS4.pw"}, GIVEN("# s", "the limit of the code") } },
 [CIRCUIT_GS_N1] = { .4, .3, 2e-5, .row = { {"# kV", "V1*sqrt(1.5)"}, {"from #%", "OUT.rms/IN.rms"}, {"to #%", "OUT.rms/IN.rms", "SW4=0"} } },
 [CIRCUIT_GS_IBR] = { .24, .2067, 1e-5, .row = {
    {"# ms", "PLS7.pw"}, {"about #%", "was.OUT.rms/OUT.rms", "PLS7=0"}, GIVEN("# s", "the limit of the rule") } },
 [CIRCUIT_GS_BOLD] = { .row = {
    {"normal line: Zc # ohm", "sqrt(TL3.X/(2*pi*60*2*TL3.C))"}, {"compact line: Zc # ohm", "sqrt(TL6.X/(2*pi*60*2*TL6.C))"},
    {"SIL # MW compact", "1.5*V1^2*sqrt(2*pi*60*2*TL3.C/TL3.X)"}, {"SIL # MW Compact", "1.5*V1^2*sqrt(2*pi*60*2*TL6.C/TL6.X)"},
    {"by # %|carries #%", "sqrt(TL6.C/TL6.X*TL3.X/TL3.C)-1"} } },
 [CIRCUIT_GS_DERATE] = { .1, .05, 1e-5, .row = {
    {"about #%|1 + #", "(R3.v.rms/R3.i.rms/R3-1)/50", "TEMP=75"} } },
 [CIRCUIT_GS_FACRATE] = { .1, .05, 1e-5, .row = {
    {"conductor # kW", "R3.pmax/2"}, {"breaker # kW", "R5.pmax/2"}, {"CT # kW", "R7.pmax/2"}, {"buswork # kW", "R9.pmax/2"},
    {"# A", "R7.i.rms", "SW13=1", .02, "rounded"} } },
 [CIRCUIT_GS_KRON] = { .row = { {"= # ohm", "R3+R4+R3*R4/R7"}, {"# ohm", "R13"} } },
 [CIRCUIT_GS_RX] = { .6, .55, 1e-5, .row = {
    {"line: R/X is #", "R3/(2*pi*V1.f*L4)"}, {"feeder: R/X is #", "R11/(2*pi*V1.f*L12)"}, {"than #%", "max(0.01, 1-OUT.rms/IN.rms)"},
    {"more than #%", "min(0.01, 1-FEEDER.rms/IN.rms)"} } },
 [CIRCUIT_GS_GOVERNOR] = { 8.1, 7.9, 1e-3, .row = {
    {"= # Hz", "OUT.avg"}, GIVEN("Here # V|for # Hz", "the scale of the model"), {"#k", "R14"} } },
 [CIRCUIT_GS_PIDS] = { 6.5, 6, 1e-3, .row = {
    {"= # V", "V1"}, {"normal # V", "OUT.avg", "PLS9.pw=6.9"}, {"alarm # V", "OUT.avg"}, {"cable # V", "OUT.avg", "SW6=0"}, {"short # V", "OUT.avg", "R4=1m"} } },
 [CIRCUIT_MOS_IDVGS] = { .row = {
    {"2N7000: Vth # V", "M5.vth"}, {"2.1 V, kn # mA/V2", "M5.k"}, {"2N7002: Vth # V", "M10.vth"}, {"1.6 V, kn # mA/V2", "M10.k"}, {"# um", "M15.L"},
    {"NMOS: Vth # V", "M15.vth"},
    {"0.7 V, kn # mA/V2", "M15.k"}, {"is # ohm", "R7"}, GIVEN("so # V|means # A", "what 1 ohm makes of it") } },
 [CIRCUIT_MOS_IDVDS] = { .row = { {"@ gate at # V", "V3"}, {"2.5 V gate at # V", "V10"}, {"3.0 V gate at # V", "V17"} } },
 [CIRCUIT_MOS_TUNED] = { .row = { {"# kHz", "1/(2*pi*sqrt(L10*C11))"} } },
 [CIRCUIT_MOS_CG] = { .row = { GIVEN("# ohm", TRY) } },
 [CIRCUIT_MOS_CASCODE] = { .05, .0499, 5e-7, .row = { {"swings # times", "OUT.pp/IN.pp", 0, .02, "the gain is 35.5"} } },
 [CIRCUIT_MOS_DIFF] = { .none = NO_NUMBER },
 [CIRCUIT_MOS_MIRROR] = { .none = NO_NUMBER },
 [CIRCUIT_CMOS_INV] = { .none = NO_NUMBER },
 [CIRCUIT_CMOS_NAND] = { .none = NO_VALUE },
 [CIRCUIT_CMOS_TGATE] = { .none = NO_NUMBER },
 [CIRCUIT_XY_LISSAJOUS] = { .row = { {"= #", "V5.f/V1.f"} } },
 [CIRCUIT_XY_PLOTTER] = { .none = "it plays back a file of points" },
 [CIRCUIT_HW_BUCK] = { .004, .0039, 2e-8, .row = {
    {"# V input|: # V down", "V1"}, {"# kHz", "1/PLS4.T"}, {"# V ideal|to # V", "V1*PLS4.pw/PLS4.T"}, {"about # V", "OUT.avg"} } },
 [CIRCUIT_HW_BOOST] = { .008, .0079, 2e-8, .row = {
    {"# V input|: # V up", "V1"}, {"# kHz", "1/PLS5.T"}, {"# V ideal|up to # V", "V1/(1-PLS5.pw/PLS5.T)"}, {"about # V simulated", "OUT.avg"},
    {"about # V lower", "V1/(1-PLS5.pw/PLS5.T)-OUT.avg"}, {"doubles to # V", "V1/(1-PLS5.pw/PLS5.T)", "PLS5.pw=7.5u"}, {"D from #", "PLS5.pw/PLS5.T"} } },
 [CIRCUIT_HW_BUCKBOOST] = { .008, .0079, 2e-8, .row = {
    {"get # V", "OUT.avg", "PLS4.pw=3.3u"}, {"not # V", "-V1*PLS4.pw/(PLS4.T-PLS4.pw)", "PLS4.pw=3.3u"} } },
 [CIRCUIT_HW_CUK] = { .02, .0199, 2e-8, .row = { {"the # uF", "C8"}, GIVEN("to # uF", TRY), {"by # V", "C8.v.pp", "C8=1u"} } },
 [CIRCUIT_HW_INTERLEAVED] = { .003, .0029, 2e-8, .row = { {"at #%", "PLS4.pw/PLS4.T"}, {"# mV", "OUT.pp", "PLS10.delay=0"} } },
 [CIRCUIT_HW_PDN] = { 6e-5, 1e-5, 2e-9, .row = {
    {"the # uF", "C9"}, {"by # mV and", "OUT.pp", "C9=1p"}, {"not by # mV", "OUT.pp"} } },
 [CIRCUIT_HW_CAPS] = { .none = NO_NUMBER },
 [CIRCUIT_HW_MATCH] = { .row = {
    {"# ohm: too low|the # ohm and", "R4"}, {"# ohm: matched|the # ohm one", "R10"}, {"/ # ohm|# ohm: too high|and # ohm", "R16"}, {"a # ohm", "R3"} } },
 [CIRCUIT_HW_REFLECT] = { .row = { {"# ohm", "TD4.z0"}, {"# ns", "TD4.delay"} } },
 [CIRCUIT_HW_LOOP] = { 2e-3, 1e-3, 5e-8, .row = {
    {"# pF", "C22"}, {"puts # nF", "C5"}, {"goes #% too", "(OUT.pp/(IN.pp*R7/R4)-1)/2"},
    {"near # kHz", "sqrt(U3.gbw/(1+R7/R4)/(2*pi*C5*R4*R7/(R4+R7)))", 0, .06, "the peak lies a little below the natural frequency"} } },
 [CIRCUIT_HW_CCM_DCM] = { .004, .0039, 2e-8, .row = {
    {"# ohm load: 5", "R11"}, {"6 ohm load: # V", "CCM.avg"}, {"# ohm load: 8|the # ohm", "R24"}, {"30 ohm load: # V", "DCM.avg"},
    {"about # ohm", "R24*CCM.avg/DCM.avg", "R24=8"} } },
 [CIRCUIT_ID_SOURCE] = { .002, .001, 1e-5, .row = {
    {"source, #k load: 5", "R3"}, {"source, #k load: 4", "R8"}, {"source, # ohm load", "R13"}, {"# ohm source", "V6.rs"},
    {"ideal source, 1k load: # V", "OUT.avg"}, {"ohm source, 1k load: # V", "MODEL2.avg"}, {"100 ohm load: # V", "MODEL3.avg"}, {"full # V", "V1"} } },
 [CIRCUIT_ID_DIODE] = { .004, .002, 1e-6, .row = {
    {"ideal diode: # V", "OUT.max"}, {"real diode: # V", "MODEL2.max"}, {"@ # V brick|needs # V", "IN.max-OUT.max"},
    GIVEN("at # V,", "where its curve gives a quarter of a milliampere"), GIVEN("to # V", TRY) } },
 [CIRCUIT_ID_CAP] = { .row = { {"# ohm: small", "C10.esr"}, {"# ohm: large", "C16.esr"} } },
 [CIRCUIT_ID_IND] = { .003, 0, 1e-7, .row = { {"inductor: # V", "OUT.max"}, {"# ohm", "L11.dcr"}, {"ohm: # V", "MODEL2.max"} } },
 [CIRCUIT_ID_OPAMP] = { 1e-4, 5e-5, 1e-8, .row = {
    {"ideal: # mV", "OUT.max"}, {"signal: # mV", "MODEL2.max"}, {"= # kHz", "U12.gbw/(1+R15/R13)"}, {"at # kHz", "V10.f"}, {"is #%", "1-MODEL2.max/OUT.max"},
    GIVEN("to # kHz", TRY) } },
 [CIRCUIT_ID_BJT] = { .001, .0005, 1e-6, .row = { {"at # V", "OUT.avg"} } },
 [CIRCUIT_ID_MOSFET] = { .01, .005, 1e-5, .row = { {"ideal: drain at # V", "OUT.avg"}, {"real: drain at # V", "MODEL2.avg"} } },
 [CIRCUIT_ID_OPAMP_ERR] = { .1, .05, 1e-5, .row = {
    {"ideal: # V", "OUT2.avg"}, {"#k", "R14"}, {"real: # V", "OUT.avg"}, {"= # (|by #.", "1+R12/R10"}, {"be # V", "OUT2.avg"} } },
 [CIRCUIT_PARTS_MOSFET] = { .01, .005, 1e-5, .row = { {"2N7000: # mV", "OUT.avg"}, {"2N7002: # mV", "DRAIN2.avg"}, {"IRF540N: # mV", "DRAIN3.avg"} } },
 [CIRCUIT_CAP_DCBIAS] = { .01, .0099, 5e-8, .row = {
    {"no DC: # mV", "OUT.pp"}, {"of ripple # V|at # V and", "V12"}, {"2 V DC: # mV", "CAP2.pp", 0, .002, "it is 124.5 and a little"},
    {"mV # V|at # V.|and # V of", "V19"}, {"5 V DC: # mV", "CAP3.pp"},
    {"# uF", "C4"} } },
 [CIRCUIT_NE555_ASTABLE] = { .004, .001, 2e-7, .row = { {"# kHz", "1.44/((R3+2*R4)*C5)"}, {"= # kHz", "OUT.f"} } },
 [CIRCUIT_PIERCE] = { .02, .018, 5e-8, .row = { {"= # kHz", "1/(2*pi*sqrt(Y12.ls*Y12.cs))"}, {"at # kHz", "OUT.f"} } },
 [CIRCUIT_IV_PROBE_COMP] = { .row = { {"# kHz", "SQ1.f"} } },
 [CIRCUIT_IV_PROBE_LOADING] = { .row = {
    {"no probe: # ns", "R3*C4"}, {"1x probe: # ns", "R9*(C10+C13)"}, {"10x probe: # ns", "R18*(C19+C22)"}, {"about # pF, far", "C13"}, {"about # pF.", "C22"} } },
 [CIRCUIT_IV_GROUND_LEAD] = { .row = { {"# MHz", "1/(2*pi*sqrt(L5*C4))"} } },
 [CIRCUIT_IV_SCOPE_INPUT_Z] = { 1e-7, 0, 1e-10, .row = {
    {"# Mohm", "R5"}, {"vs # ohm|or # ohm|# ohm input", "R12"}, {"1 Mohm input: reads # V|so you read # V", "OUT.max"},
    {"50 ohm input: reads # V|you read # V. Into", "_50OHM.max"},
    {"= # V (|a # V source", "PLS1"}, {"set to # V", "PLS1/2"}, {"(# ohm|behind # ohm", "R3"} } },
 [CIRCUIT_IV_AC_COUPLING] = { 2e-5, 0, 2e-8, .row = {
    {": # mV", "2*V3"}, {"on # V|coupled: # V|shows # V|the # V", "V1"}, GIVEN("at # V/", "a setting of the scope"), {"# Hz", "1/(2*pi*R9*C8)"}, {"of # V", "OUT.pp"} } },
 [CIRCUIT_IV_SHUNT_SENSE] = { .001, 0, 1e-5, .row = { {"= # mV", "R4.v.avg"}, {"the # mV", "R9.v.avg"}, {"on # V", "V1"} } },
 [CIRCUIT_IV_KELVIN] = { .001, 0, 1e-5, .row = {
    {"2 wires: # mV", "IN.avg"}, {"4 wires: # mV", "OUT.avg"}, {"@ # mohm|true # mohm", "OUT.avg/I1"}, {"as # mohm|two wires read # mohm", "IN.avg/I1"} } },
 [CIRCUIT_IV_BUCK_NODES] = { .004, .0038, 5e-8, .row = {
    {"to # V", "V1"}, {"between # V", "SWNODE.max"}, {"and # V.", "SWNODE.min"} } },
 [CIRCUIT_IV_LDO_VS_BUCK] = { .02, .0198, 5e-8, .row = {
    {"@ # V to", "V1"}, {"to # V", "LDO.avg"}, {"at # A", "R10.i.avg"}, {": # W", "V1*X3.i.avg-R10.p.avg"}, {"or # W", "V12*X14.i.avg-R25.p.avg"},
    {"# mA in switcher", "X3.i.avg"}, {"# mA in Linear", "X14.i.avg", 0, .02, ABOUT}, {"= #%", "LDO.avg/V1"} } },
 [CIRCUIT_IV_BOOTSTRAP] = { 2e-4, 1e-4, 5e-8, .row = { GIVEN("at # %", "the duty cycle it cannot run at"), {"# V", "OUT.max-IN.max"} } },
 [CIRCUIT_IV_TERMINATION] = { 2e-7, 1e-7, 5e-11, .row = {
    {"to # V", "OUT.max"}, {"# ohm at the source", "R10-R3"}, {"clean # V", "SERIES.max"}, {"# ohm at the load", "R19"}, {"only # V", "PLS15*R19/(R17+R19)"},
    {"= # ohm", "TD4.z0"} } },
 [CIRCUIT_IV_PULLUP_SIZING] = { .row = {
    {"#k / 4|#k: 8|and #k on", "R3"}, {"/ #k /|#k: 4|, #k and", "R13"}, {"/ #k against|#k: 0|Watch: #k", "R23"}, {"10k: # us", "2.2*R3*C4"},
    {"4.7k: # us", "2.2*R13*C14"}, {"mA 1k: # us", "2.2*R23*C24"},
    {"8.8 us, # mA", "V1/R3"}, {"4.1 us, # mA", "V11/R13"}, {"0.88 us, # mA", "V21/R23"}, {"# pF", "C4"} } },
 [CIRCUIT_IV_GROUND_BOUNCE] = { 1e-7, 5e-8, 2e-11, .row = { {"# V", "QUIET.max"}, {"# nH", "L5"} } },
 [CIRCUIT_IV_CROSSTALK] = { 1e-7, 0, 2e-11, .row = {
    {"#k", "R9"}, {"jumps # V", "OUT.max"}, {"# ohm", "R20"}, {"under # V", "max(0.1,DRIVEN.max)"}, {"= # V (", "PLS1"}, {") = # V", "PLS1*C6/(C6+C7)"} } },
 [CIRCUIT_IV_ESD_CLAMP] = { .01, .005, 1e-5, .row = {
    {"@ # V|(# V", "V3"}, {"a # V", "V1"}, {"# k and|#k: 2", "R5"}, {"and through # k|#k: 6", "R16"}, {"1k: # mA", "D6.i.avg"}, {"220k: # uA", "D17.i.avg"},
    {"# Mohm", "R9"} } },
 [CIRCUIT_IV_CAP_ENERGY] = { .04, .02, 2e-7, .row = {
    {"# ohm: done in 30|Watch: # ohm", "1/(M3.k*(PLS4-OUT.max/2-M3.vth))"}, {"0.1 ohm: done in # us", "OUT.done", 0, .05, "the end of an exponential, rounded"},
    {"# ohm: done in 3 ms|and # ohm", "1/(M11.k*(PLS12-_10RB.max/2-M11.vth))"}, {"10 ohm: done in # ms", "_10RB.done"},
    {"# mJ before", "C1*C1.v0^2/2"}, {"# mJ after", "(C1+C6)*OUT.max^2/2"}, {"same # V", "OUT.max"} } },
 [CIRCUIT_IV_MILLER] = { .02, .01, 1e-6, .row = {
    {"@ # pF of|# pF drain|so # pF", "C26"}, {"becomes # pF|= # pF|like # pF", "C26*(1+OUT.pp/M10.a.pp)", "V3.f=1k;V16.f=1k", .01, "rounded"},
    {"moves # times", "OUT.pp/M10.a.pp", "V3.f=1k;V16.f=1k"}, {"# MHz", "V3.f"} } },
 [CIRCUIT_IV_SWITCH_CHOICE] = { .01, .005, 1e-5, .row = {
    {"2N3904: drops # V", "OUT.avg"}, {"# mA", "R6.i.avg"}, {"2N7000: drops # V", "FET.avg"}, {"at # V this", "V15"}, GIVEN("to # V", TRY) } },
 [CIRCUIT_IV_INRUSH] = { .06, .019, 1e-6, .row = {
    {"in: # A", "C6.i.max", 0, .02, "the capacitor has begun to charge before the switch is all the way on"}, {") = # A", "V1/(V1.rs+ASW3.ron)"}, {"# ohm", "ASW13.ron"},
    {"ohm: # A|at # A", "C16.i.max"}, {"# ms", "LIMITED.done", 0, .15, "the last of it comes slowly"} } },
 [CIRCUIT_TLINE_REAL] = { .row = { {"# ns", "TD4.delay"}, {"# ohm", "R5"}, GIVEN("# V", "nothing at all") } },
 [CIRCUIT_SEVENSEG_TEST] = { .01, .005, 1e-5, .row = { {"# V", "V27"}, {"# ohm", "R3"}, {"# mA", "R3.i.avg"} } },
 [CIRCUIT_WIRELESS_LINK] = { .row = { {"# ohm both|have # ohm", "TX2.rs"}, {"a # ohm", "R4"}, {"/(# + ", "TX2.rs"}, {"(#)/|+ #)", "R4"} } },
 [CIRCUIT_BCD_COUNTER] = { .none = "it counts, and logic tests cover that" },
 [CIRCUIT_DIGITAL_CLOCK] = { .row = { {"# Hz", "CLK35.f"} } },
 [CIRCUIT_BMI_ELOAD_CC] = { .02, .01, 1e-5, .row = { {"# A", "R10.i.avg"} } },
 [CIRCUIT_BMI_ELOAD_CR] = { .02, .01, 1e-5, .row = { {"/(#)", "R4/(R3+R4)"}, {"# ohm", "IN.avg/R11.i.avg"} } },
 [CIRCUIT_BMI_ELOAD_CV] = { .02, .01, 1e-5, .row = { {"# A", "R11.i.avg"} } },
 [CIRCUIT_BMI_THERMAL_CUTOUT] = { .row = {
    {"# kohm", "R3*V7/(V1-V7)"}, {"about # degC", "1/(1/298.15+ln(R3*V7/(V1-V7)/TH4)/TH4.beta)-273.15"}, {"Below # V", "V7"},
    GIVEN("past # C", "just past the point worked out above") } },
 [CIRCUIT_BMI_SUPERCAP] = { .row = { {"= # V (", "2*SQ1"}, {") = # V", "2*SQ1*R6/(R3+R6)"}, {"to # V", "SQ1.off-SQ1"}, {"V (#)/|+ #) =", "R6"}, {"/(# +", "R3"} } },
 [CIRCUIT_BMI_CHARGER_CC] = { .02, .01, 1e-5, .row = { {"# A", "R5.i.avg"} } },
 [CIRCUIT_BMI_CHARGER_CV] = { .02, .01, 1e-5, .row = {
    {"@ # V|, # V under|at # V", "OUT.avg"}, {"# mA", "R15.i.avg"}, {"= # V(", "R10.v.avg", "R15=1g"}, {") = # V", "OUT.avg", "R15=1g"}, {"# ohm", "R11"} } },
 [CIRCUIT_BMI_INSTRUMENT] = { .02, .01, 1e-5, .row = {
    {"upper limit # V|< # V", "V1*(R4+R5)/(R3+R4+R5)"}, {"lower limit # V|while # V", "V1*R5/(R3+R4+R5)"}, {"cell, # V", "BAT7.v.avg", "R16=1g"},
    {"to # V", "if(OUT.max < 0.1, BAT7, 0)", "BAT7=2.5"}, {"or # V", "if(OUT.max < 0.1, BAT7, 0)", "BAT7=3.5"} } },
 [CIRCUIT_BMI_CC_OUTPUT] = { .02, .01, 1e-5, .row = { {"(# V|keeps # V", "R12.v.avg"}, {"# uA", "R12.i.avg"}, {"from #k", "R13"}, GIVEN("to #k", TRY) } },
 [CIRCUIT_BMI_OCP] = { .row = {
    GIVEN("(# V)", "where a silicon transistor starts to conduct"), {"x # ohm|across # ohm", "R7"}, {"= # A", "0.65/(R7*R10/(R9+R10))"}, {"/(# x", "R10/(R9+R10)"},
    GIVEN("to # ohm", TRY) } },
 [CIRCUIT_BMI_RAIL] = { .01, .009, 5e-8, .row = { {"= # V(", "V15"}, {") = # V", "OUT.avg"} } },
 [CIRCUIT_MCU_BLINK] = { .05, .02, 1e-5, .row = { {"# Hz", "OUT.f"} } },
 [CIRCUIT_BATT_PACKS] = { .row = { {"1S # V", "BAT1"}, {"2S # V", "BAT5"}, {"3S # V", "BAT9"}, {"4S # V", "BAT13"} } },
 [CIRCUIT_BATT_CRATE] = { .row = { {": #C vs|#C: 55", "BAT1.c"}, {"vs #C|#C: 220", "BAT5.c"}, {"25C: # A", "BAT1.c*BAT1.mah/1000"},
    {"100C: # A", "BAT5.c*BAT5.mah/1000"} } },
 [CIRCUIT_BATT_CHARGING] = { .row = { {"Li-ion: # V", "V1"}, {"LiFePO4: # V", "V7"}, {"lead-acid: # V", "V13/6"} } },
 [CIRCUIT_BATT_LEAD_STAGES] = { .row = { {"ABSORPTION: # V|# V to fill", "V7"}, {"FLOAT: # V|# V to hold", "V13"}, {"stages # V", "V1"} } },
 [CIRCUIT_BATT_CHEMISTRIES] = { .row = { {"Alkaline # V", "BAT1"}, {"NiMH # V", "BAT5"}, {"LiFePO4 # V", "BAT9"}, {"Li-ion # V", "BAT13"} } },
 [CIRCUIT_EE_STRAIN_BRIDGE] = { .02, .01, 1e-4, .row = {
    {"@ # ohm bridge|to # ohm", "R1"}, {"# mV", "vplus.avg-vminus.avg"}, {") = # mV", "V5*(R2-R1)/(4*R1+2*(R2-R1))"}, {"of # V|# V excitation|= # V", "V5"},
    {"# ohm: strained|the # ohm", "R2"}, {"only #%", "R2/R1-1"}, {"makes # times", "E7"} } },
 [CIRCUIT_EE_DAC_R2R] = { .02, .01, 1e-4, .row = {
    {"into #k", "R1"}, {"/#k", "R5"}, {"is # V|) = # V", "vout.avg"}, {"b0 # V", "V10"}, {"b1 # V", "V11"}, {"b2 # V", "V12"}, {"b3 # V", "V13"},
    {"= # V (|b0 to # V|of # V", "V13"},
    {"= # of 16", "(V10+2*V11+4*V12+8*V13)/V13"} } },
 [CIRCUIT_EE_DAC_STRING] = { .02, .01, 1e-4, .row = {
    {"resistor #k|R3 #k", "R3"}, {"is #% too", "R3/R1-1"}, {"of #k|not #k|to #k", "R1"}, {"# LSB", "R3.v.avg/(V5/4)"}, {"# mV", "buf.avg-V5/2"},
    {"# V reference|(# V", "V5"}, {"= # V", "V5/4"} } },
 [CIRCUIT_EE_TC_CJC] = { .02, .01, 1e-4, .row = {
    {"# uV", "V9/25"}, {"at # C here|is # C too low|adds the #", "V9/40u"}, {"# degC of it|without correction: # C|Watch: # C", "raw.avg/E3/40u"},
    {"with correction: # C|and # C with", "comp.avg/E10/40u"} } },
 [CIRCUIT_EE_MOS_CASCODE] = { .02, .01, 1e-4, .row = {
    {"Same # uA|the # uA", "I5"}, {"+# %", "R8.i.avg/I5-1"}, {"against # %", "R16.i.avg/I13-1"}, {"mirror: # uA", "R8.i.avg"}, {"cascode: # uA", "R16.i.avg"},
    {"Vb # V", "V17"} } },
 [CIRCUIT_EE_EMITTER_FOLLOWER] = { .01, .005, 1e-6, .row = { {"Gain #|) = #", "out.pp/IN.pp"}, {"# V", "base.avg-emit.avg"} } },
 [CIRCUIT_HEX_COUNTER] = { .none = "it counts, and logic tests cover that" },
 [CIRCUIT_BMI_BMS] = { .row = { GIVEN("# C", "the limit in its program, which --bms-test runs at three step sizes") } },
 [CIRCUIT_XFMR_INRUSH] = { .1, .03, 1e-5, .row = {
    {"zero: # A|saturates: # A", "max(R7.i.max,-R7.i.min)", 0, .03, "rounded"}, {"crest: # A|takes # A", "max(R19.i.max,-R19.i.min)"}, {"read # V", "10*R7"},
    GIVEN("for # A", "the scale, checked by its volt"),
    GIVEN("to # ms", TRY), {"jumps to # A", "max(R19.i.max,-R19.i.min)", "PLS16.delay=35m", .05, "rounded"} } },
};
