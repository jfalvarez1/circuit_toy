# UI Editor Tool
ui_editor = executable(
    'ui_editor',
    'ui_editor.c',
    dependencies: [sdl2_dep, sdl2main_dep],
    include_directories: include_directories('..', '../include'),
    install: false
)

# libm and pthreads are libraries of their own outside Windows. The app gets both through SDL2;
# the smoke test links no SDL, so it has to ask. On MSVC these come back empty and change nothing.
smoke_cc = meson.get_compiler('c')
smoke_deps = [smoke_cc.find_library('m', required : false), dependency('threads')]

# Headless template smoke test: places every prebuilt circuit, runs DC + transient,
# reports non-convergence / NaN and prints semiconductor bias points.
template_smoke = executable(
    'template_smoke',
    ['template_smoke.c',
     '../src/matrix.c', '../src/component.c', '../src/circuit.c', '../src/circuits.c',
     '../src/simulation.c', '../src/crew.c', '../src/small_signal.c', '../src/freq_sweep.c', '../src/logic.c', '../src/formula.c', '../src/transfer.c', '../src/spice_deck.c', '../src/measure.c', '../src/study.c', '../src/spice_out.c', '../src/analysis.c', '../src/threadpool.c',
     '../src/file_io.c', '../src/spice.c', '../src/blocks.c', '../src/bsim3.c', '../src/veriloga.c', '../src/va_part.c', '../src/bsim4.c', '../src/bsim4_va.c', '../src/label.c', '../src/mathtext.c', '../src/netlist.c',
     '../src/sketch.c', '../src/steady.c'],
    include_directories: include_directories('..', '../include'),
    dependencies: smoke_deps,
    # The stack of the app, see ../meson.build, so that a deep file is refused or runs here as it does there.
    link_args : host_machine.system() == 'windows' ? ['/STACK:8388608'] : [],
    install: false
)
