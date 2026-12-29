/**
 * Circuit Playground - Circuit Container
 */

#ifndef CIRCUIT_H
#define CIRCUIT_H

#include "types.h"
#include "component.h"

// Circuit node
typedef struct {
    int id;
    float x, y;
    double voltage;
    bool is_ground;
    int connection_count;
    /* Net name. Anything sharing one is one wire, wherever it sits on the sheet - which is how
       a build table connects up: the table says a part goes to "vm1" and never says where vm1
       is, so two parts naming it are joined with no wire drawn between them. Empty for the
       ordinary case, where position and wires do the joining. */
    char name[NET_NAME_MAX];
} Node;

// Wire segment
typedef struct {
    int id;
    int start_node_id;
    int end_node_id;
    Point2D points[16];  // Intermediate bend points
    int num_points;
    bool selected;
    double current;
    FlowState flow;      /* where its flow dots are; display only, never saved */
} Wire;

// Voltage probe
typedef struct {
    int id;
    int node_id;
    float x, y;
    Color color;
    double voltage;
    int channel_num;    // Oscilloscope channel number (0-based)
    char label[8];      // Label like "CH1", "CH2", etc.
    bool selected;      // Whether probe is selected for deletion
} Probe;

// Undo action types
typedef enum {
    UNDO_ADD_COMPONENT,
    UNDO_REMOVE_COMPONENT,
    UNDO_ADD_WIRE,
    UNDO_REMOVE_WIRE,
    UNDO_MOVE_COMPONENT,
    /* A part changed in place: a value typed in, a model toggled, a part number cycled, a
       rotation. One record covers all of them, because what it stores is the part as it was.
       Add, delete and move each need their own because they change what is on the canvas or
       where; this one is for a part that stays exactly where it is and is different. */
    UNDO_EDIT_COMPONENT,
    /* Probes are edits too: putting one on a node and taking it off again are things a user
       does constantly, and neither could be taken back. */
    UNDO_ADD_PROBE,
    UNDO_REMOVE_PROBE,
    UNDO_NAME_NET,
    /* The whole canvas as it was. Clearing it, or picking a circuit from the palette - which
       clears the last one - changes everything at once, and putting that back piece by piece
       means reconstructing a netlist exactly: which node was which, which wire joined them.
       A file does that already and is checked template by template, so the record is a file. */
    UNDO_SNAPSHOT
} UndoActionType;

// Undo action
typedef struct {
    UndoActionType type;
    int id;
    Component *component_backup;  // For remove/move actions
    float old_x, old_y;           // For move actions
    int wire_start, wire_end;     // For wire actions: the nodes it joined
    /* ...and where those nodes were. Removing a wire can leave a node with nothing else on it,
       and those are cleaned up straight away - so by the time anyone undoes, the id recorded
       above may name a node that is gone. The position always still means something. */
    float wire_x0, wire_y0, wire_x1, wire_y1;
    /* Edits made as one act share a batch, and undo takes the whole batch back. Deleting a
       selection of thirty parts is one thing the user did, not thirty; without this it took
       thirty presses of Ctrl+Z to put it back. 0 means an edit that stands alone. */
    int batch;
    /* A probe is small and owns nothing, so the record carries the whole of it - node, position,
       colour, channel and the name, which is the one thing a user typed. */
    Probe probe_backup;
    char net_was[NET_NAME_MAX], net_is[NET_NAME_MAX];      /* UNDO_NAME_NET: the name at old_x, old_y before and after */
    char snapshot[264];           /* UNDO_SNAPSHOT: the circuit as it was, on disk */
} UndoAction;

/* Deep enough to hold a whole circuit. Clearing the canvas, or picking a circuit from the
   palette - which clears the last one - is recorded as one act made of one record per part,
   wire and probe, and a large template is a few hundred of those. At a hundred entries the
   oldest were shifted off the bottom and the act could only be half taken back. The stacks live
   on the heap with the circuit, so this costs memory nothing else was using. */
#define MAX_UNDO 4000

/* The error a step may leave, as `reltol` of other SPICE programs: what is usual, the ends of what is taken, and the
   two other settings that Properties offers by name. */
#define TOLERANCE_USUAL   1e-3
#define TOLERANCE_LEAST   1e-7
#define TOLERANCE_MOST    1e-2
#define TOLERANCE_FAST    1e-2
#define TOLERANCE_PRECISE 1e-4

// Circuit structure
typedef struct Circuit {
    // Components
    Component *components[MAX_COMPONENTS];
    int num_components;
    bool adaptive_capture;  // Imported transient settings, reset with the drawing
    bool adaptive_asked;    // By the netlist, so running out of steps is an error and not a compromise
    bool fixed_steps;       // .option fixed_step: one step per sample, even across a jump
    double step_tolerance;  // .option reltol over 0.001: the share of the usual step error allowed. 0 is the usual
    double longest_step;    // No step of the solver is longer, in seconds. 0 leaves it to the scope and the circuit
    bool zero_junctions;    // Start PN junctions without DC bias charge
    bool resolve_startup;   // Resolve redistribution from explicit initial conditions
    struct Study *study;    // What its netlist measures and steps, see study.h. NULL for nothing
    int next_component_id;

    // Nodes
    Node nodes[MAX_NODES];
    int num_nodes;
    int next_node_id;
    int ground_node_id;

    // Wires
    Wire wires[MAX_WIRES];
    int num_wires;
    int next_wire_id;

    // Probes
    Probe probes[MAX_PROBES];
    int num_probes;

    // Node index map for simulation (node_id -> matrix index)
    int node_map[MAX_NODES];
    int num_matrix_nodes;

    // Clipboard for copy/paste
    Component *clipboard;
    float clipboard_offset_x;
    float clipboard_offset_y;

    // Undo stack
    UndoAction undo_stack[MAX_UNDO];
    int undo_count;

    // Redo stack
    UndoAction redo_stack[MAX_UNDO];
    int redo_count;

    /* Undo batching: while a batch is open every edit recorded joins it. */
    int undo_batch_current;
    int undo_batch_next;

    // Modified flag
    /* Set while something is being taken away that an undo record depends on: the nodes a
       deleted wire was joined to, or the undo stack itself across a recorded clear. Whatever
       would normally be swept up here is what the undo needs to find again. */
    bool undo_preserving;
    /* Set by the last undo or redo if what it put back was a whole circuit. The scope was set up
       for the circuit that has just been replaced, and its time base means nothing here. */
    bool undo_restored_circuit;
    bool modified;          // unsaved changes (cleared on save / new / load)
    bool topology_dirty;    // the STRUCTURE changed - a component or wire was added, moved or
                            // deleted - so the node map and the matrix have to be rebuilt.
                            // Editing a value does not set this: the stamps read the new number
                            // on the next step, so a running simulation can keep running.
} Circuit;

// Create/destroy circuit
Circuit *circuit_create(void);
/* The same parts on the same nets, for an analysis that leaves this one alone. It has nothing to undo. */
Circuit *circuit_copy(const Circuit *from);
void circuit_free(Circuit *circuit);
void circuit_clear(Circuit *circuit);
/* Clear the canvas without discarding the undo stack - for a clear that has just been recorded
   whole by circuit_push_snapshot_undo, where the stack is the only way back. */
void circuit_clear_after_snapshot(Circuit *circuit);
/* Record the whole circuit as it is now, so one Ctrl+Z brings all of it back. For the acts that
   replace everything: clearing the canvas, or picking a circuit from the palette. */
bool circuit_push_snapshot_undo(Circuit *circuit);

/* The error a step may leave. Setting one outside TOLERANCE_LEAST to TOLERANCE_MOST takes the nearer end. */
double circuit_tolerance(const Circuit *circuit);
void circuit_set_tolerance(Circuit *circuit, double tolerance);
/* "Fast", "Normal", "Precise", or "Own" for any other tolerance; and the next of the three, which can be undone. */
const char *circuit_accuracy_name(double tolerance);
void circuit_next_accuracy(Circuit *circuit);
/* The longest step in seconds. None for 0 or less, and not under STEP_LEAST. */
#define STEP_LEAST 1e-11
void circuit_set_longest_step(Circuit *circuit, double seconds);

// Component operations
int circuit_add_component(Circuit *circuit, Component *comp);

/* Build a standalone circuit from a subcircuit definition: every part at the position the
   definition gave it, and a wire between every pair of terminals that share an internal node.
   This is how a block is opened up to be looked at. NULL if the definition is empty; caller
   frees the circuit. */
/* Rewrite runs of overlapping collinear wires into one chain - the bus that was meant. */
void circuit_tidy_collinear_wires(Circuit *circuit);

Circuit *circuit_from_subcircuit_def(int def_id, char *name_out, size_t name_size);
void circuit_remove_component(Circuit *circuit, int comp_id);
Component *circuit_get_component(Circuit *circuit, int comp_id);
Component *circuit_find_component_at(Circuit *circuit, float x, float y);

// Node operations
int circuit_create_node(Circuit *circuit, float x, float y);
Node *circuit_get_node(Circuit *circuit, int node_id);
Node *circuit_find_node_at(Circuit *circuit, float x, float y, float threshold);
int circuit_find_or_create_node(Circuit *circuit, float x, float y, float threshold);
void circuit_set_ground(Circuit *circuit, int node_id);

// Wire operations
int circuit_add_wire(Circuit *circuit, int start_node_id, int end_node_id);
void circuit_remove_wire(Circuit *circuit, int wire_id);
/* Delete on a user's behalf: records what it destroyed on the undo stack, then removes it.
   The plain remove_ functions above do not record anything. */
void circuit_delete_component(Circuit *circuit, int comp_id);
void circuit_delete_wire(Circuit *circuit, int wire_id);
void circuit_delete_probe(Circuit *circuit, int probe_id);
/* Give a net a name at one of its nodes, or take it away with "". Nodes with the same name are one net. */
void circuit_name_net(Circuit *circuit, int node_id, const char *name);
int circuit_net_places(const Circuit *circuit, const char *name);
/* Record a probe that has just been added, so undo can take it off again. */
void circuit_push_probe_undo(Circuit *circuit, int probe_id);
Wire *circuit_find_wire_at(Circuit *circuit, float x, float y, float threshold);
int circuit_split_wire_at(Circuit *circuit, Wire *wire, float x, float y);

// Node cleanup
void circuit_cleanup_orphaned_nodes(Circuit *circuit);

// Probe operations
Color circuit_probe_color(int channel);
int circuit_add_probe(Circuit *circuit, int node_id, float x, float y);
void circuit_remove_probe(Circuit *circuit, int probe_id);

// Build node map for simulation (handles wire connections)
void circuit_build_node_map(Circuit *circuit);

/* Attach every pin of the parts from `first` on to the wire end that lies on it. A pin may have been given another
   node of its net, further along the wire: the circuit is the same, but the wrong end would follow when the part is
   moved, and the wire between the two would show no current. */
void circuit_seat_pins(Circuit *circuit, int first);

// Update node voltages from solution
void circuit_update_voltages(Circuit *circuit, Vector *solution);
/* The same in parts: the nets first, all of them, then the probes, then what the components from `from` up to `to` show */
void circuit_update_nets(Circuit *circuit, const Vector *solution, int from, int to);
void circuit_update_probes(Circuit *circuit);
void circuit_update_shown(Circuit *circuit, int from, int to);

// Update wire currents based on connected components
void circuit_update_wire_currents(Circuit *circuit);
void circuit_accumulate_meters(Circuit *circuit, double dt);
/* Sample the most recently recovered wire and terminal currents in display time. */
void circuit_observe_flow(Circuit *circuit, double dt);

// Update voltmeter and ammeter readings from current node voltages
void circuit_update_meter_readings(Circuit *circuit);
double circuit_ammeter_display(const Component *meter);

// Signed current enters the first named terminal, or the positive terminal of a source.
typedef struct {
    double voltage, current;
    char voltage_label[20], current_label[12];
} ComponentReading;
bool circuit_component_reading(Circuit *circuit, const Component *comp, ComponentReading *reading);

// Update component terminals after movement
void circuit_update_component_nodes(Circuit *circuit, Component *comp);
/* Find or make nodes at a component's terminal positions - what adding one does, and what
   putting a deleted one back needs. update_component_nodes above only moves existing ones. */
void circuit_reattach_component(Circuit *circuit, Component *comp);

// Copy/paste operations
void circuit_copy_component(Circuit *circuit, Component *comp);
void circuit_cut_component(Circuit *circuit, Component *comp);
Component *circuit_paste_component(Circuit *circuit, float x, float y);
Component *circuit_duplicate_component(Circuit *circuit, Component *comp);

// Selection operations
void circuit_select_all(Circuit *circuit);
void circuit_deselect_all(Circuit *circuit);

// Undo/Redo operations
void circuit_push_undo(Circuit *circuit, UndoActionType type, int id, Component *backup, float old_x, float old_y);
/* Everything recorded between these two comes back on one Ctrl+Z, and goes again on one Ctrl+Y. */
/* Record a component as it is right now, before changing it in place. */
void circuit_push_edit_undo(Circuit *circuit, Component *comp);
void circuit_undo_batch_begin(Circuit *circuit);
void circuit_undo_batch_end(Circuit *circuit);
bool circuit_undo(Circuit *circuit);
bool circuit_redo(Circuit *circuit);
void circuit_clear_undo(Circuit *circuit);
void circuit_clear_redo(Circuit *circuit);

// Serialization
bool circuit_save(Circuit *circuit, const char *filename);
bool circuit_load(Circuit *circuit, const char *filename);

// Check if any component has an active sweep (voltage, frequency, or amplitude)
bool circuit_has_active_sweep(Circuit *circuit);

#endif // CIRCUIT_H
