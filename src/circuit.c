/**
 * Circuit Playground - Circuit Container Implementation
 */

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#ifdef _WIN32
#include <windows.h>       /* GetCurrentProcessId, for the undo snapshot filenames */
#else
#include <unistd.h>        /* getpid, likewise */
#endif
#include "circuit.h"
#include "study.h"
#include "blocks.h"
#include "matrix.h"
#include "logic.h"
#include "component.h"  // For COMP_GROUND type
#include "file_io.h"       // a whole-canvas undo record is a file check

// Forward declarations
static double get_mapped_voltage(Circuit *circuit, int node_id);

static int next_node_id = 1;
static int next_wire_id = 1;

Circuit *circuit_create(void) {
    Circuit *circuit = calloc(1, sizeof(Circuit));
    if (!circuit) return NULL;

    circuit->adaptive_capture = true;
    circuit->next_component_id = 1;
    circuit->next_node_id = 1;
    circuit->next_wire_id = 1;
    circuit->ground_node_id = 0;
    circuit->clipboard_offset_x = 20;
    circuit->clipboard_offset_y = 20;

    return circuit;
}

Circuit *circuit_copy(const Circuit *from) {
    Circuit *to = from ? circuit_create() : NULL;
    if (!to) return NULL;
    for (int i = 0; i < from->num_components; i++) {
        Component *was = from->components[i], *p = was ? component_clone(was) : NULL;
        if (was && !p) {
            circuit_free(to);
            return NULL;
        }
        if (p) {
            p->id = was->id;
            memcpy(p->node_ids, was->node_ids, sizeof p->node_ids);
        }
        to->components[to->num_components++] = p;
    }
    to->adaptive_capture = from->adaptive_capture;
    to->adaptive_asked = from->adaptive_asked;
    to->fixed_steps = from->fixed_steps;
    to->step_tolerance = from->step_tolerance;
    to->longest_step = from->longest_step;
    to->zero_junctions = from->zero_junctions;
    to->resolve_startup = from->resolve_startup;
    to->study = study_copy(from->study);
    to->next_component_id = from->next_component_id;
    memcpy(to->nodes, from->nodes, sizeof to->nodes);
    to->num_nodes = from->num_nodes;
    to->next_node_id = from->next_node_id;
    to->ground_node_id = from->ground_node_id;
    memcpy(to->wires, from->wires, sizeof to->wires);
    to->num_wires = from->num_wires;
    to->next_wire_id = from->next_wire_id;
    memcpy(to->probes, from->probes, sizeof to->probes);
    to->num_probes = from->num_probes;
    to->topology_dirty = true;
    return to;
}

static void undo_action_release(UndoAction *a);   /* defined below; used by circuit_free */

void circuit_free(Circuit *circuit) {
    if (!circuit) return;

    /* the undo and redo stacks own component copies and snapshot files */
    for (int i = 0; i < circuit->undo_count; i++) undo_action_release(&circuit->undo_stack[i]);
    for (int i = 0; i < circuit->redo_count; i++) undo_action_release(&circuit->redo_stack[i]);
    circuit->undo_count = circuit->redo_count = 0;

    // Free all components
    for (int i = 0; i < circuit->num_components; i++) {
        component_free(circuit->components[i]);
    }

    // Free clipboard
    if (circuit->clipboard) {
        component_free(circuit->clipboard);
    }

    study_free(circuit->study);
    free(circuit);
}

/* A snapshot record owns a file. Dropping the record without deleting it leaves the circuit
   behind in the temporary directory for good. */
static void undo_action_release(UndoAction *a) {
    if (!a) return;
    if (a->component_backup) { component_free(a->component_backup); a->component_backup = NULL; }
    if (a->type == UNDO_SNAPSHOT && a->snapshot[0]) { remove(a->snapshot); a->snapshot[0] = 0; }
}

double circuit_tolerance(const Circuit *circuit) {
    return circuit->step_tolerance > 0 ? circuit->step_tolerance * TOLERANCE_USUAL : TOLERANCE_USUAL;
}

void circuit_set_tolerance(Circuit *circuit, double tolerance) {
    tolerance = CLAMP(tolerance, TOLERANCE_LEAST, TOLERANCE_MOST);
    circuit->step_tolerance = fabs(tolerance / TOLERANCE_USUAL - 1) < 1e-9 ? 0 : tolerance / TOLERANCE_USUAL;
}

static const struct { const char *name; double tolerance; } ACCURACY[] = {
    { "Fast", TOLERANCE_FAST }, { "Normal", TOLERANCE_USUAL }, { "Precise", TOLERANCE_PRECISE },
};

static int accuracy_of(double tolerance) {
    for (int i = 0; i < 3; i++)
        if (fabs(tolerance - ACCURACY[i].tolerance) <= 1e-6 * ACCURACY[i].tolerance) return i;
    return -1;
}

const char *circuit_accuracy_name(double tolerance) {
    const int i = accuracy_of(tolerance);
    return i < 0 ? "Own" : ACCURACY[i].name;
}

void circuit_next_accuracy(Circuit *circuit) {
    const int i = accuracy_of(circuit_tolerance(circuit));
    circuit_push_snapshot_undo(circuit);
    circuit_set_tolerance(circuit, i < 0 ? TOLERANCE_USUAL : ACCURACY[(i + 1) % 3].tolerance);
    circuit->modified = true;
}

void circuit_set_longest_step(Circuit *circuit, double seconds) {
    circuit->longest_step = seconds > 0 && isfinite(seconds) ? MAX(seconds, STEP_LEAST) : 0;
}

void circuit_clear(Circuit *circuit) {
    if (!circuit) return;
    circuit->adaptive_capture = true;
    circuit->adaptive_asked = false;
    circuit->fixed_steps = false;
    circuit->step_tolerance = 0;
    circuit->longest_step = 0;
    circuit->zero_junctions = false;
    circuit->resolve_startup = false;
    study_free(circuit->study);
    circuit->study = NULL;

    // Free all components
    for (int i = 0; i < circuit->num_components; i++) {
        component_free(circuit->components[i]);
        circuit->components[i] = NULL;
    }
    circuit->num_components = 0;

    // Clear nodes - zero out array to prevent stale data
    memset(circuit->nodes, 0, sizeof(circuit->nodes));
    circuit->num_nodes = 0;
    circuit->ground_node_id = 0;

    // Clear wires - zero out array
    memset(circuit->wires, 0, sizeof(circuit->wires));
    circuit->num_wires = 0;

    // Clear probes - zero out array
    memset(circuit->probes, 0, sizeof(circuit->probes));
    circuit->num_probes = 0;

    // Clear node map
    memset(circuit->node_map, 0, sizeof(circuit->node_map));
    circuit->num_matrix_nodes = 0;

    /* Clearing the canvas normally means starting again, and a stack of records about a
       circuit that no longer exists is worse than none. The exception is a clear that has just
       been recorded whole - there the stack is the only way back, and keep_undo says so. */
    if (!circuit->undo_preserving) {
        circuit_clear_undo(circuit);
        /* ...and with no records left to confuse, the NODE ids may start again.

           "A session does not run out of them" is true of component ids and false of these:
           node_map is indexed BY node id and holds MAX_NODES entries, as does the union-find
           parent[] in circuit_build_node_map, so an id past 2048 writes off the end of both. It
           is reachable - --place-test clears and refills one Circuit 188 times and segfaulted on
           the sixtieth template.

           Only when the undo stack goes with it. That is what made restarting them unsafe: a
           record naming a part by number could not tell the old canvas's part from the new one's.
           Nothing here survives the clear - components, nodes, wires and probes are all gone
           above - so with the stack cleared too there is nothing left holding an old id.
           Component ids still keep counting, which is what that argument was really about. */
        circuit->next_node_id = 1;
    }

    circuit->modified = true;
    circuit->topology_dirty = true;
}

int circuit_add_component(Circuit *circuit, Component *comp) {
    if (!circuit || !comp) return -1;
    if (circuit->num_components >= MAX_COMPONENTS) return -1;

    comp->id = circuit->next_component_id++;
    circuit->components[circuit->num_components++] = comp;

    // Create nodes for component terminals
    for (int i = 0; i < comp->num_terminals; i++) {
        float tx, ty;
        component_get_terminal_pos(comp, i, &tx, &ty);

        int node_id = circuit_find_or_create_node(circuit, tx, ty, 10);
        comp->node_ids[i] = node_id;
    }

    circuit->modified = true;
    circuit->topology_dirty = true;
    return comp->id;
}

void circuit_remove_component(Circuit *circuit, int comp_id) {
    if (!circuit) return;

    for (int i = 0; i < circuit->num_components; i++) {
        if (circuit->components[i]->id == comp_id) {
            component_free(circuit->components[i]);

            // Shift remaining components
            for (int j = i; j < circuit->num_components - 1; j++) {
                circuit->components[j] = circuit->components[j + 1];
            }
            circuit->num_components--;
            circuit->components[circuit->num_components] = NULL;
            circuit->modified = true;
            circuit->topology_dirty = true;
    circuit->topology_dirty = true;

            // Clean up orphaned nodes - unless an undo may want to reconnect to them
            if (!circuit->undo_preserving) circuit_cleanup_orphaned_nodes(circuit);
            return;
        }
    }
}

Component *circuit_get_component(Circuit *circuit, int comp_id) {
    if (!circuit) return NULL;

    for (int i = 0; i < circuit->num_components; i++) {
        if (circuit->components[i]->id == comp_id) {
            return circuit->components[i];
        }
    }
    return NULL;
}

Component *circuit_find_component_at(Circuit *circuit, float x, float y) {
    if (!circuit) return NULL;

    // Search in reverse order (top-most first)
    for (int i = circuit->num_components - 1; i >= 0; i--) {
        if (component_contains_point(circuit->components[i], x, y)) {
            return circuit->components[i];
        }
    }
    return NULL;
}

int circuit_create_node(Circuit *circuit, float x, float y) {
    if (!circuit || circuit->num_nodes >= MAX_NODES) return -1;
    /* The id is what node_map and the union-find parent[] are indexed by, and both hold
       MAX_NODES. num_nodes being under the limit does not bound the id: ids only ever climb, so
       a long session reaches 2048 while holding forty nodes. Refusing here is not a limit anyone
       will meet without clearing the canvas once, and it is the difference between stopping and
       writing off the end of the Circuit struct. */
    if (circuit->next_node_id >= MAX_NODES) return -1;

    Node *node = &circuit->nodes[circuit->num_nodes++];
    node->id = circuit->next_node_id++;
    node->x = x;
    node->y = y;
    node->voltage = 0;
    node->is_ground = false;
    node->connection_count = 0;

    return node->id;
}

Node *circuit_get_node(Circuit *circuit, int node_id) {
    if (!circuit || node_id < 0) return NULL;

    /* They are numbered from 1 in the order they were made, so one is at its number or a little before it,
       by as many as were deleted. Only a file with its own order has it elsewhere. */
    int most = circuit->num_nodes - 1, from = CLAMP(node_id - 1, 0, most);
    for (int i = from; i >= 0 && i <= most; i--)
        if (circuit->nodes[i].id == node_id) return &circuit->nodes[i];
    for (int i = from + 1; i <= most; i++)
        if (circuit->nodes[i].id == node_id) return &circuit->nodes[i];
    return NULL;
}

Node *circuit_find_node_at(Circuit *circuit, float x, float y, float threshold) {
    if (!circuit) return NULL;

    for (int i = 0; i < circuit->num_nodes; i++) {
        float dx = circuit->nodes[i].x - x;
        float dy = circuit->nodes[i].y - y;
        if (sqrt(dx*dx + dy*dy) <= threshold) {
            return &circuit->nodes[i];
        }
    }
    return NULL;
}

/* The node nearest a remembered position, or -1. Restoring a wire wants the node that is there
   now, not the first one that happens to be within reach: a component restored a moment earlier
   put its node at its terminal, which can sit a few pixels from where the wire's node was, and
   the first-match rule would either miss it - leaving two nodes where there was one - or, with a
   wider reach, grab a neighbour and weld two separate nets together. */
static int node_nearest(Circuit *circuit, float x, float y, float max_dist) {
    int best = -1;
    float best_d2 = max_dist * max_dist;
    for (int i = 0; i < circuit->num_nodes; i++) {
        float dx = circuit->nodes[i].x - x, dy = circuit->nodes[i].y - y;
        float d2 = dx * dx + dy * dy;
        if (d2 <= best_d2) { best_d2 = d2; best = circuit->nodes[i].id; }
    }
    return best;
}

int circuit_find_or_create_node(Circuit *circuit, float x, float y, float threshold) {
    Node *node = circuit_find_node_at(circuit, x, y, threshold);
    if (node) return node->id;
    return circuit_create_node(circuit, x, y);
}

void circuit_set_ground(Circuit *circuit, int node_id) {
    if (!circuit) return;

    // Clear previous ground
    for (int i = 0; i < circuit->num_nodes; i++) {
        circuit->nodes[i].is_ground = false;
    }

    Node *node = circuit_get_node(circuit, node_id);
    if (node) {
        node->is_ground = true;
        circuit->ground_node_id = node_id;
    }
}

int circuit_add_wire(Circuit *circuit, int start_node_id, int end_node_id) {
    if (!circuit || circuit->num_wires >= MAX_WIRES) return -1;
    if (start_node_id == end_node_id) return -1;

    Wire *wire = &circuit->wires[circuit->num_wires++];
    wire->id = circuit->next_wire_id++;
    wire->start_node_id = start_node_id;
    wire->end_node_id = end_node_id;
    wire->num_points = 0;
    wire->selected = false;
    wire->current = 0;
    wire->flow = (FlowState){0};

    circuit->modified = true;
    circuit->topology_dirty = true;
    return wire->id;
}

void circuit_remove_wire(Circuit *circuit, int wire_id) {
    if (!circuit) return;

    for (int i = 0; i < circuit->num_wires; i++) {
        if (circuit->wires[i].id == wire_id) {
            // Shift remaining wires
            for (int j = i; j < circuit->num_wires - 1; j++) {
                circuit->wires[j] = circuit->wires[j + 1];
            }
            circuit->num_wires--;

            // Zero out the last slot
            memset(&circuit->wires[circuit->num_wires], 0, sizeof(Wire));
            circuit->modified = true;
            circuit->topology_dirty = true;
    circuit->topology_dirty = true;

            // Clean up orphaned nodes - unless an undo may want to reconnect to them
            if (!circuit->undo_preserving) circuit_cleanup_orphaned_nodes(circuit);
            return;
        }
    }
}

Wire *circuit_find_wire_at(Circuit *circuit, float x, float y, float threshold) {
    if (!circuit) return NULL;

    for (int i = 0; i < circuit->num_wires; i++) {
        Wire *wire = &circuit->wires[i];
        Node *start = circuit_get_node(circuit, wire->start_node_id);
        Node *end = circuit_get_node(circuit, wire->end_node_id);

        if (!start || !end) continue;

        // Check distance to wire segment
        float dx = end->x - start->x;
        float dy = end->y - start->y;
        float len_sq = dx*dx + dy*dy;

        if (len_sq == 0) continue;

        float t = ((x - start->x) * dx + (y - start->y) * dy) / len_sq;
        t = CLAMP(t, 0, 1);

        float proj_x = start->x + t * dx;
        float proj_y = start->y + t * dy;

        float dist = sqrt((x - proj_x)*(x - proj_x) + (y - proj_y)*(y - proj_y));
        if (dist <= threshold) {
            return wire;
        }
    }
    return NULL;
}

// Split a wire at a given point, creating a new node and two new wires
// Returns the new node ID, or -1 on failure
int circuit_split_wire_at(Circuit *circuit, Wire *wire, float x, float y) {
    if (!circuit || !wire) return -1;

    Node *start = circuit_get_node(circuit, wire->start_node_id);
    Node *end = circuit_get_node(circuit, wire->end_node_id);
    if (!start || !end) return -1;

    // Calculate the closest point on the wire to (x, y)
    float dx = end->x - start->x;
    float dy = end->y - start->y;
    float len_sq = dx*dx + dy*dy;

    if (len_sq == 0) return -1;

    float t = ((x - start->x) * dx + (y - start->y) * dy) / len_sq;
    t = CLAMP(t, 0.05f, 0.95f);  // Don't split too close to endpoints

    float split_x = start->x + t * dx;
    float split_y = start->y + t * dy;

    /* Store the original wire's ENDS AS POSITIONS, not as ids, and make the junction after the
       old wire is gone rather than before.

       circuit_remove_wire sweeps orphaned nodes. The junction node used to be created first, and
       at that moment it had no wire on it and no terminal - the definition of an orphan - so
       removing the old wire swept away the node the two halves were about to be attached to, and
       both were then wired to an id that no longer named anything. Splitting a wire is an
       ordinary edit: it happens when a wire is drawn onto another one, and when one is clicked to
       put a junction in it.

       The two original ends can be swept by the same call for the same reason, if that wire was
       the only thing holding them, so they are found again by position afterwards. */
    float sx = start->x, sy = start->y, ex = end->x, ey = end->y;
    int wire_id = wire->id;

    circuit_remove_wire(circuit, wire_id);

    int orig_start_id = circuit_find_or_create_node(circuit, sx, sy, 5.0f);
    int orig_end_id   = circuit_find_or_create_node(circuit, ex, ey, 5.0f);
    int new_node_id   = circuit_create_node(circuit, split_x, split_y);
    if (new_node_id < 0 || orig_start_id < 0 || orig_end_id < 0) return -1;

    // Create two new wires
    circuit_add_wire(circuit, orig_start_id, new_node_id);
    circuit_add_wire(circuit, new_node_id, orig_end_id);

    circuit->modified = true;
    circuit->topology_dirty = true;

    return new_node_id;
}

// Check if a node is connected to any component or wire
static bool is_node_connected(Circuit *circuit, int node_id) {
    // Check components
    for (int i = 0; i < circuit->num_components; i++) {
        Component *comp = circuit->components[i];
        for (int j = 0; j < comp->num_terminals; j++) {
            if (comp->node_ids[j] == node_id) {
                return true;
            }
        }
    }

    // Check wires
    for (int i = 0; i < circuit->num_wires; i++) {
        if (circuit->wires[i].start_node_id == node_id ||
            circuit->wires[i].end_node_id == node_id) {
            return true;
        }
    }

    // Check probes
    for (int i = 0; i < circuit->num_probes; i++) {
        if (circuit->probes[i].node_id == node_id) {
            return true;
        }
    }

    return false;
}

// Remove a node by index and update all references
static void remove_node_by_index(Circuit *circuit, int index) {
    if (index < 0 || index >= circuit->num_nodes) return;

    int removed_id = circuit->nodes[index].id;

    // Clear ground if this was the ground node
    if (circuit->ground_node_id == removed_id) {
        circuit->ground_node_id = 0;
    }

    // Shift remaining nodes
    for (int i = index; i < circuit->num_nodes - 1; i++) {
        circuit->nodes[i] = circuit->nodes[i + 1];
    }
    circuit->num_nodes--;

    // Zero out the last slot
    memset(&circuit->nodes[circuit->num_nodes], 0, sizeof(Node));
}

// Clean up nodes that are no longer connected to anything
void circuit_cleanup_orphaned_nodes(Circuit *circuit) {
    if (!circuit) return;

    // Iterate in reverse to safely remove nodes
    for (int i = circuit->num_nodes - 1; i >= 0; i--) {
        int node_id = circuit->nodes[i].id;
        if (!is_node_connected(circuit, node_id)) {
            remove_node_by_index(circuit, i);
        }
    }
}

Color circuit_probe_color(int channel) {
    static const Color probe_colors[] = {
        {0xff, 0xff, 0x00, 0xff},  // Yellow (CH1)
        {0x00, 0xff, 0xff, 0xff},  // Cyan (CH2)
        {0xff, 0x00, 0xff, 0xff},  // Magenta (CH3)
        {0x00, 0xff, 0x00, 0xff},  // Green (CH4)
        {0xff, 0x80, 0x00, 0xff},  // Orange (CH5)
        {0x80, 0x80, 0xff, 0xff},  // Light Blue (CH6)
        {0xff, 0x80, 0x80, 0xff},  // Pink (CH7)
        {0x80, 0xff, 0x80, 0xff},  // Light Green (CH8)
    };
    return probe_colors[(unsigned)channel % 8];
}

int circuit_add_probe(Circuit *circuit, int node_id, float x, float y) {
    if (!circuit || circuit->num_probes >= MAX_PROBES) return -1;

    int idx = circuit->num_probes;
    Probe *probe = &circuit->probes[idx];
    probe->id = idx + 1;
    probe->node_id = node_id;
    probe->x = x;
    probe->y = y;
    probe->color = circuit_probe_color(idx);
    probe->selected = false;
    probe->voltage = 0;
    probe->channel_num = idx;
    snprintf(probe->label, sizeof(probe->label), "CH%d", idx + 1);   /* renameable: see probe_label_is_default */

    circuit->num_probes++;
    circuit->modified = true;
    return probe->id;
}

void circuit_remove_probe(Circuit *circuit, int probe_id) {
    if (!circuit) return;

    for (int i = 0; i < circuit->num_probes; i++) {
        if (circuit->probes[i].id == probe_id) {
            for (int j = i; j < circuit->num_probes - 1; j++) {
                circuit->probes[j] = circuit->probes[j + 1];
            }
            circuit->num_probes--;
            circuit->modified = true;
            memset(&circuit->probes[circuit->num_probes], 0, sizeof(Probe));
            /* Renumber. circuit_add_probe assigns id = num_probes + 1, so ids are index + 1 - an
               invariant the rest of the code relies on and this function used to break. Remove the
               middle of three and the array holds ids 1 and 3; add another and it is given id 3
               as well, because num_probes is 2. Then removing "probe 3" removes whichever of the
               two comes first, which is the wrong one half the time.

               Only the id. The label is renameable and belongs to the probe, and channel_num and
               the colour travel with it. */
            for (int j = 0; j < circuit->num_probes; j++) circuit->probes[j].id = j + 1;
            return;
        }
    }
}

// Union-Find helpers for building node map
static int uf_find(int *parent, int x) {
    if (parent[x] != x) {
        parent[x] = uf_find(parent, parent[x]);
    }
    return parent[x];
}

static void uf_union(int *parent, int x, int y) {
    int px = uf_find(parent, x);
    int py = uf_find(parent, y);
    if (px != py) {
        parent[px] = py;
    }
}

void circuit_build_node_map(Circuit *circuit) {
    if (!circuit) return;

    // Initialize union-find
    int parent[MAX_NODES];
    for (int i = 0; i < MAX_NODES; i++) {
        parent[i] = i;
    }

    // ROBUST FIX: First, union nodes at the same physical position
    // This ensures that component terminals placed at the same (x,y) are
    // automatically electrically connected, like in real EDA tools.
    // This prevents issues with parallel resistors and other configurations
    // where terminals overlap but may not have explicit wires between them.
    // NOTE: Tolerance must match circuit_find_or_create_node threshold (10)
    // to handle 90-degree wire turns where user clicks create multiple nodes
    // at nearly the same corner position.
    const float POSITION_TOLERANCE = 10.0f;  // Match node find/create threshold
    for (int i = 0; i < circuit->num_nodes; i++) {
        Node *ni = &circuit->nodes[i];
        for (int j = i + 1; j < circuit->num_nodes; j++) {
            Node *nj = &circuit->nodes[j];
            float dx = ni->x - nj->x;
            float dy = ni->y - nj->y;
            // If nodes are at the same position (within tolerance), merge them
            if (dx * dx + dy * dy <= POSITION_TOLERANCE * POSITION_TOLERANCE) {
                uf_union(parent, ni->id, nj->id);
            }
        }
    }

    // Then union nodes connected by explicit wires
    for (int i = 0; i < circuit->num_wires; i++) {
        Wire *wire = &circuit->wires[i];
        uf_union(parent, wire->start_node_id, wire->end_node_id);
    }

    /* And nodes that carry the same net name, wherever they are. This is the third way of
       joining two terminals, after standing at the same point and having a wire drawn between
       them, and it is the one a written-down circuit uses: a table lists a part as connected to
       "vm1" and never says where vm1 is. Names are compared exactly and case-insensitively, so
       VM1 and vm1 are the same net and vm10 is not. */
    for (int i = 0; i < circuit->num_nodes; i++) {
        if (!circuit->nodes[i].name[0]) continue;
        for (int j = i + 1; j < circuit->num_nodes; j++) {
            if (!circuit->nodes[j].name[0]) continue;
            if (_stricmp(circuit->nodes[i].name, circuit->nodes[j].name) == 0)
                uf_union(parent, circuit->nodes[i].id, circuit->nodes[j].id);
        }
    }

    // CRITICAL FIX: Union ALL ground component terminals together
    // In real circuits, all ground symbols are electrically connected.
    // This ensures that separate GND symbols (GND2, GND3, etc.) all map
    // to the same node, which is essential for short circuit detection
    // when V+ connects to one ground and V- connects to another ground.
    int first_ground_node = -1;
    for (int i = 0; i < circuit->num_components; i++) {
        Component *comp = circuit->components[i];
        if (comp && comp->type == COMP_GROUND && comp->num_terminals > 0) {
            int ground_terminal_node = comp->node_ids[0];
            if (first_ground_node < 0) {
                first_ground_node = ground_terminal_node;
            } else {
                // Union this ground's terminal with the first ground's terminal
                uf_union(parent, first_ground_node, ground_terminal_node);
            }
        }
    }

    /* A block that joins two of its pins inside joins what they are wired to, and one with a ground symbol on
       a pin grounds it. */
    for (int i = 0; i < circuit->num_components; i++) {
        const Component *block = circuit->components[i];
        const SubCircuitDef *def = block && block->type == COMP_SUBCIRCUIT
                                 ? subcircuit_find_def(block->props.subcircuit.def_id) : NULL;
        int pins = !def ? 0 : def->num_pins < block->num_terminals ? def->num_pins : block->num_terminals;
        for (int p = 0; p < pins; p++) {
            int inside = def->pins[p].internal_node_id, outside = block->node_ids[p];
            if (inside <= 0 || outside <= 0 || outside >= MAX_NODES) continue;
            for (int q = 0; q < p; q++)
                if (def->pins[q].internal_node_id == inside && block->node_ids[q] > 0 && block->node_ids[q] < MAX_NODES)
                    uf_union(parent, block->node_ids[q], outside);
            const Component *part = def->component_data;
            for (int j = 0; part && j < def->num_components && first_ground_node >= 0; j++)
                if (part[j].type == COMP_GROUND && part[j].node_ids[0] == inside)
                    uf_union(parent, first_ground_node, outside);
        }
    }

    // Build node index map
    memset(circuit->node_map, 0, sizeof(circuit->node_map));
    int next_idx = 1;  // 0 is reserved for ground

    // Determine ground root - use first_ground_node if we found COMP_GROUND components,
    // otherwise fall back to the node marked with is_ground flag
    int ground_root = -1;
    if (first_ground_node >= 0) {
        ground_root = uf_find(parent, first_ground_node);
    } else {
        // Fallback: check for nodes marked with is_ground
        for (int i = 0; i < circuit->num_nodes; i++) {
            if (circuit->nodes[i].is_ground) {
                ground_root = uf_find(parent, circuit->nodes[i].id);
                break;
            }
        }
    }

    // Mark the ground root as index 0 (ground is always index 0)
    // This is already the default from memset, but we track it explicitly
    // to avoid assigning a non-zero index to the ground set

    // Assign indices to non-ground nodes
    for (int i = 0; i < circuit->num_nodes; i++) {
        Node *node = &circuit->nodes[i];
        int root = uf_find(parent, node->id);

        // Skip if this root is the ground root
        if (ground_root >= 0 && root == ground_root) {
            continue;  // node_map[root] stays 0 (ground)
        }

        // Assign new index if not already assigned
        if (circuit->node_map[root] == 0) {
            circuit->node_map[root] = next_idx++;
        }
    }

    // Map all nodes to their root's index
    for (int i = 0; i < circuit->num_nodes; i++) {
        int node_id = circuit->nodes[i].id;
        if (node_id < 0 || node_id >= MAX_NODES) continue;   /* see circuit_create_node */
        int root = uf_find(parent, node_id);
        if (root < 0 || root >= MAX_NODES) continue;
        circuit->node_map[node_id] = circuit->node_map[root];
    }

    circuit->num_matrix_nodes = next_idx - 1;
}

// Helper: Get voltage for a node_id using node_map for robust multi-instance support
// Note: Forward declaration for use in circuit_update_voltages
static double get_mapped_voltage_internal(Circuit *circuit, int node_id, Vector *solution) {
    if (!circuit || !solution || node_id < 0 || node_id >= MAX_NODES) return 0.0;

    int idx = circuit->node_map[node_id];
    if (idx == 0) return 0.0;  // Ground
    if (idx > 0 && idx <= solution->size) {
        return vector_get(solution, idx - 1);
    }
    return 0.0;
}

void circuit_update_voltages(Circuit *circuit, Vector *solution) {
    if (!circuit || !solution) return;
    circuit_update_nets(circuit, solution, 0, circuit->num_nodes);
    circuit_update_probes(circuit);
    circuit_update_shown(circuit, 0, circuit->num_components);
}

void circuit_update_nets(Circuit *circuit, const Vector *solution, int from, int to) {
    for (int i = from; i < to; i++) {
        Node *node = &circuit->nodes[i];
        int idx = circuit->node_map[node->id];

        if (idx == 0) {
            node->voltage = 0;
        } else if (idx > 0 && idx <= solution->size) {
            node->voltage = vector_get(solution, idx - 1);
        }
    }

}

void circuit_update_probes(Circuit *circuit) {
    for (int i = 0; i < circuit->num_probes; i++) {
        Node *node = circuit_get_node(circuit, circuit->probes[i].node_id);
        circuit->probes[i].voltage = node ? node->voltage : 0;
    }
}

void circuit_update_shown(Circuit *circuit, int from, int to) {
    // Calculate power dissipation for components and LED currents
    for (int i = from; i < to; i++) {
        Component *comp = circuit->components[i];
        if (comp->type == COMP_RESISTOR && comp->num_terminals >= 2) {
            Node *n1 = circuit_get_node(circuit, comp->node_ids[0]);
            Node *n2 = circuit_get_node(circuit, comp->node_ids[1]);
            if (n1 && n2) {
                double v_diff = n1->voltage - n2->voltage;
                double R = component_resistance(comp);
                // P = V^2 / R, and nothing in one that has burnt open
                comp->props.resistor.power_dissipated = comp->thermal.failed ? 0 : (v_diff * v_diff) / R;
            }
        }
        // Recalculate LED current from the final converged solution
        else if (comp->type == COMP_LED && comp->num_terminals >= 2) {
            Node *led_n1 = circuit_get_node(circuit, comp->node_ids[0]);
            Node *led_n2 = circuit_get_node(circuit, comp->node_ids[1]);
            double led_current = 0.0;

            if (led_n1 && led_n2) {
                // Evaluate the same Shockley model the solver stamped, at the converged
                // node voltages. (Reading the current off "the" series resistor is wrong
                // whenever more than one branch feeds the LED, e.g. wired-AND outputs.)
                double Vd = led_n1->voltage - led_n2->voltage;
                double Is, nVt, top;
                component_led_junction(comp->props.led.vf, comp->props.led.n, comp->props.led.color, &Is, &nVt, &top);

                if (Vd < -5 * nVt) Vd = -5 * nVt;
                if (Vd > top) Vd = top;

                double expTerm = exp(Vd / nVt);
                double Id = Is * (expTerm - 1);
                led_current = Id > 0 ? Id : 0;

                comp->props.led.current = led_current;
            }
        }
        // LED_ARRAY: Calculate currents from FINAL voltages (after MNA solve)
        else if (comp->type == COMP_LED_ARRAY && comp->num_terminals >= 9) {
            int com = 8;  // Common cathode terminal
            double Is, nVt, top;
            component_led_junction(comp->props.led_array.vf, comp->props.led_array.n, comp->props.led_array.color, &Is,
                                   &nVt, &top);

            for (int seg = 0; seg < 8; seg++) {
                if (comp->props.led_array.failed[seg]) {
                    comp->props.led_array.currents[seg] = 0;
                    continue;
                }

                // Get FINAL voltages from solution using the circuit's node voltage directly
                // The node voltage is already set in circuit_update_voltages() before we get here
                int anode_id = comp->node_ids[seg];
                int cathode_id = comp->node_ids[com];

                double v_anode = 0.0;
                double v_cathode = 0.0;

                // Direct node voltage lookup - nodes already have correct voltages
                Node *anode_node = circuit_get_node(circuit, anode_id);
                Node *cathode_node = circuit_get_node(circuit, cathode_id);

                if (anode_node) v_anode = anode_node->voltage;
                if (cathode_node) v_cathode = cathode_node->voltage;

                double Vd = v_anode - v_cathode;

                // Clamp voltage to prevent overflow
                if (Vd < -5.0 * nVt) Vd = -5.0 * nVt;
                if (Vd > top) Vd = top;

                // Shockley equation with final voltage
                if (Vd > 0) {
                    double expTerm = exp(Vd / nVt);
                    double Id = Is * (expTerm - 1.0);
                    comp->props.led_array.currents[seg] = (Id > 0) ? Id : 0;
                } else {
                    comp->props.led_array.currents[seg] = 0;
                }
            }
        }
        /* The segments of a display carry what the voltages just solved drive through them. Over 0.1 mA is lit. */
        else if (comp->type == COMP_7SEG_DISPLAY || comp->type == COMP_14SEG_DISPLAY) {
            SegmentLeds s;
            double Is, nVt, top;
            component_segments(comp, &s);
            component_led_junction(LED_DISPLAY_VOLTS, 2, LED_COLOR_RED, &Is, &nVt, &top);
            const Node *shared = circuit_get_node(circuit, comp->node_ids[s.com]);
            unsigned lit = 0;
            for (int k = 0; k < s.leds; k++) {
                const Node *own = circuit_get_node(circuit, comp->node_ids[s.pin[k]]);
                double Vd = (own ? own->voltage : 0) - (shared ? shared->voltage : 0);
                if (s.common_anode) Vd = -Vd;
                s.amps[k] = Vd > 0 ? Is * expm1(fmin(Vd, top) / nVt) : 0;
                if (s.amps[k] > 1e-4) lit |= 1u << k;
            }
            if (comp->type == COMP_7SEG_DISPLAY) comp->props.seven_seg.segments = (uint8_t)lit;
        }
        /* One with its decoder inside reads its pins. */
        else if (comp->type == COMP_HEX_DISPLAY || comp->type == COMP_BCD_DISPLAY) {
            unsigned in = 0;
            for (int k = 0; k < 5; k++) {
                const Node *pin = circuit_get_node(circuit, comp->node_ids[k]);
                if (pin && pin->voltage >= comp->props.digit_display.v_threshold) in |= 1u << k;
            }
            comp->props.digit_display.segments =
                (uint8_t)(logic_digit(in, comp->type == COMP_HEX_DISPLAY ? DIGIT_HEX : DIGIT_DECIMAL) | (in >> 4) << 7);
        }
        /* An LED matrix shows which of its 64 are lit: those over 0.1 mA at the voltages just solved */
        else if (comp->type == COMP_LED_MATRIX && comp->num_terminals >= 16) {
            double Is, nVt, top;
            component_led_junction(LED_DISPLAY_VOLTS, 2, LED_COLOR_RED, &Is, &nVt, &top);
            for (int row = 0; row < 8; row++) {
                Node *anode = circuit_get_node(circuit, comp->node_ids[row]);
                uint8_t lit = 0;
                for (int col = 0; col < 8; col++) {
                    Node *cathode = circuit_get_node(circuit, comp->node_ids[8 + col]);
                    double Vd = (anode ? anode->voltage : 0) - (cathode ? cathode->voltage : 0);
                    if (Vd > top) Vd = top;
                    if (Vd > 0 && Is * expm1(Vd / nVt) > 1e-4) lit |= (uint8_t)(0x80u >> col);
                }
                comp->props.led_matrix.pixel_state[row] = lit;
            }
        }
    }
}

// Helper: Get voltage for a node_id using node_map for robust multi-instance support
static double get_mapped_voltage(Circuit *circuit, int node_id) {
    if (!circuit || node_id < 0 || node_id >= MAX_NODES) return 0.0;

    // First try direct lookup
    Node *node = circuit_get_node(circuit, node_id);
    if (node) return node->voltage;

    // Fallback: find voltage via node_map (for nodes connected via wires)
    int target_idx = circuit->node_map[node_id];
    if (target_idx == 0) return 0.0;  // Ground

    // Find any node with the same mapped index
    for (int i = 0; i < circuit->num_nodes; i++) {
        if (circuit->node_map[circuit->nodes[i].id] == target_idx) {
            return circuit->nodes[i].voltage;
        }
    }
    return 0.0;
}

// Extended precision version for ammeter calculations where tiny voltage drops matter
// long double provides ~18-19 decimal digits vs ~15-16 for double
static long double get_mapped_voltage_extended(Circuit *circuit, int node_id) {
    if (!circuit || node_id < 0 || node_id >= MAX_NODES) return 0.0L;

    // First try direct lookup
    Node *node = circuit_get_node(circuit, node_id);
    if (node) return (long double)node->voltage;

    // Fallback: find voltage via node_map (for nodes connected via wires)
    int target_idx = circuit->node_map[node_id];
    if (target_idx == 0) return 0.0L;  // Ground

    // Find any node with the same mapped index
    for (int i = 0; i < circuit->num_nodes; i++) {
        if (circuit->node_map[circuit->nodes[i].id] == target_idx) {
            return (long double)circuit->nodes[i].voltage;
        }
    }

    return 0.0L;
}

// Keep the instantaneous shunt current available to protection and flow checks.
// The comparison preset asks for the mean input draw of a switching converter.
static void accumulate_meter(Component *c, double dt) {
    double period = c->props.ammeter.average_period;
    if (!(period > 0) || !isfinite(period) || !(dt > 0)) return;
    double current = c->props.ammeter.reading;
    double left = period - c->props.ammeter.elapsed;
    if (dt < left - period * 1e-10) {
        c->props.ammeter.integral += current * dt;
        c->props.ammeter.elapsed += dt;
        return;
    }
    c->props.ammeter.mean = (c->props.ammeter.integral + current * left) / period;
    c->props.ammeter.has_mean = true;
    double extra = fmax(0, dt - left);
    if (extra >= period) c->props.ammeter.mean = current;
    c->props.ammeter.elapsed = fmod(extra, period);
    c->props.ammeter.integral = current * c->props.ammeter.elapsed;
}

double circuit_ammeter_display(const Component *meter) {
    if (meter->props.ammeter.average_period > 0) {
        if (meter->props.ammeter.has_mean) return meter->props.ammeter.mean;
        if (meter->props.ammeter.elapsed > 0) return meter->props.ammeter.integral / meter->props.ammeter.elapsed;
    }
    return meter->props.ammeter.reading;
}

bool circuit_component_reading(Circuit *circuit, const Component *comp, ComponentReading *reading) {
    if (!circuit || !comp || !reading || comp->num_terminals < 2) return false;
    int a = 0, b = 1;
    *reading = (ComponentReading){0, 0, "V", "I"};
    switch (comp->type) {
        case COMP_NPN_BJT: case COMP_PNP_BJT:
        case COMP_NPN_DARLINGTON: case COMP_PNP_DARLINGTON:
            a = 1; b = 2;
            *reading = (ComponentReading){0, 0, "Vce", "Ic"};
            break;
        case COMP_NMOS: case COMP_PMOS: case COMP_NJFET: case COMP_PJFET: case COMP_MOS_BSIM3:
            a = 1; b = 2;
            *reading = (ComponentReading){0, 0, "Vds", "Id"};
            break;
        case COMP_OPAMP: case COMP_OPAMP_FLIPPED: case COMP_OPAMP_REAL:
            a = 2; b = -1;
            *reading = (ComponentReading){0, 0, "Vout", "I(OUT)"};
            break;
        case COMP_LED_ARRAY:
            b = 8;
            if (comp->num_terminals <= b) return false;
            for (int k = 0; k < b; ++k) {
                if (comp->props.led_array.currents[k] > 1e-9) { a = k; break; }
            }
            *reading = (ComponentReading){0, 0, "", "I(sum)"};
            snprintf(reading->voltage_label, sizeof reading->voltage_label, "V%d", a + 1);
            break;
        default:
            if (comp->num_terminals > 2) {
                const ComponentTypeInfo *info = component_get_info(comp->type);
                const char *p = info && info->terminals[0].name[0] ? info->terminals[0].name : "1";
                const char *q = info && info->terminals[1].name[0] ? info->terminals[1].name : "2";
                snprintf(reading->voltage_label, sizeof reading->voltage_label, "V(%s,%s)", p, q);
                snprintf(reading->current_label, sizeof reading->current_label, "I(%s)", p);
            }
            break;
    }
    if (a >= comp->num_terminals || b >= comp->num_terminals) return false;
    Node *pos = circuit_get_node(circuit, comp->node_ids[a]);
    Node *neg = b < 0 ? NULL : circuit_get_node(circuit, comp->node_ids[b]);
    if (!pos || (b >= 0 && !neg)) return false;
    reading->voltage = pos->voltage - (neg ? neg->voltage : 0.0);
    // Use the same solved branch currents as the wire animation, including
    // switching, leakage, and the history terms of capacitors and inductors.
    reading->current = comp->terminal_current[a];
    if (comp->type == COMP_AMMETER) {
        reading->current = circuit_ammeter_display(comp);
        if (comp->props.ammeter.average_period > 0) strcpy(reading->current_label, "Iavg");
    } else if (comp->type == COMP_LED_ARRAY) {
        reading->current = 0;
        for (int k = 0; k < 8; ++k) reading->current += comp->props.led_array.currents[k];
    }
    return isfinite(reading->voltage) && isfinite(reading->current);
}

void circuit_update_meter_readings(Circuit *circuit) {
    if (!circuit) return;

    for (int i = 0; i < circuit->num_components; i++) {
        Component *comp = circuit->components[i];
        if (!comp) continue;

        if (comp->type == COMP_VOLTMETER) {
            // Voltmeter: read voltage difference using node_map for multi-instance support
            double v1 = get_mapped_voltage(circuit, comp->node_ids[0]);
            double v2 = get_mapped_voltage(circuit, comp->node_ids[1]);
            comp->props.voltmeter.reading = v1 - v2;
        }
        else if (comp->type == COMP_LOGIC_OUTPUT) {
            comp->props.logic_output.state = get_mapped_voltage(circuit, comp->node_ids[0]) > comp->props.logic_output.v_threshold;
        }
        else if (comp->type == COMP_AMMETER) {
            // Ammeter: calculate current from voltage drop across shunt resistance
            // Use extended precision (long double) to handle tiny voltage drops
            // across very low ammeter resistance (1µΩ for ideal ammeter)
            long double v1 = get_mapped_voltage_extended(circuit, comp->node_ids[0]);
            long double v2 = get_mapped_voltage_extended(circuit, comp->node_ids[1]);

            // Use the same shunt resistance as in stamp function
            // Ideal ammeter uses 1uOhm (1e-6) to act as effective short circuit
            long double R = comp->props.ammeter.ideal ? 1e-6L : (long double)comp->props.ammeter.r_shunt;
            if (R < 1e-9L) R = 1e-9L;  // Minimum resistance for numerical stability

            // I = V_drop / R_shunt (all in extended precision)
            long double current = (v1 - v2) / R;
            comp->props.ammeter.reading = (double)current;
        }
        else if (comp->type == COMP_WATTMETER) {
            // Wattmeter: P = V * I
            // Voltage across V+ to V- (terminals 0, 1)
            double vp = get_mapped_voltage(circuit, comp->node_ids[0]);
            double vn = get_mapped_voltage(circuit, comp->node_ids[1]);
            double voltage = vp - vn;

            // Current through I+ to I- (terminals 2, 3)
            // Use extended precision for current measurement across low-R shunt
            long double vi1 = get_mapped_voltage_extended(circuit, comp->node_ids[2]);
            long double vi2 = get_mapped_voltage_extended(circuit, comp->node_ids[3]);
            long double R_i = 0.001L;  // 1mOhm shunt
            long double current = (vi1 - vi2) / R_i;

            comp->props.voltmeter.reading = voltage * (double)current;
        }
    }
}

// Helper: Calculate current through a 2-terminal component based on type and voltages
static double calculate_component_current(Component *comp, double v1, double v2) {
    double v_diff = v1 - v2;

    switch (comp->type) {
        case COMP_RESISTOR:
            return v_diff / component_resistance(comp);

        case COMP_DC_VOLTAGE:
            // Current through voltage source: use internal resistance
            if (comp->props.dc_voltage.r_series > 0) {
                return (v_diff - comp->props.dc_voltage.voltage) / comp->props.dc_voltage.r_series;
            }
            // For ideal source, estimate based on typical load
            return v_diff / 1000.0;  // Assume 1k load for visualization

        case COMP_AC_VOLTAGE:
            if (comp->props.ac_voltage.r_series > 0) {
                return v_diff / comp->props.ac_voltage.r_series;
            }
            return v_diff / 1000.0;

        case COMP_DC_CURRENT:
            // Current source: current is specified
            return comp->props.dc_current.current;

        case COMP_DIODE:
        case COMP_LED:
        case COMP_ZENER:
        case COMP_SCHOTTKY: {
            // Diode current: exponential model approximation
            // For visualization, use simplified I = (V - Vf) / Rd where Rd ~ 10-100 ohms
            double vf = (comp->type == COMP_LED) ? comp->props.led.vf : 0.7;
            if (v_diff > vf) {
                return (v_diff - vf) / 50.0;  // ~50 ohm dynamic resistance
            } else if (v_diff < -5.0 && comp->type == COMP_ZENER) {
                return (v_diff + component_zener_volts(comp)) / comp->props.zener.rz;
            }
            return 0;
        }

        case COMP_CAPACITOR:
            // Capacitor: for DC, very small current (leakage)
            // For animation purposes, show small current proportional to voltage
            return v_diff * 1e-6;  // Small leakage current for visualization

        case COMP_INDUCTOR:
            // Inductor: current from stored state or estimate from DCR
            if (comp->props.inductor.dcr > 0) {
                return v_diff / comp->props.inductor.dcr;
            }
            return comp->props.inductor.current;

        case COMP_SPST_SWITCH:
            if (comp->props.switch_spst.closed) {
                return v_diff / comp->props.switch_spst.r_on;
            }
            return 0;

        case COMP_PUSH_BUTTON:
            if (comp->props.push_button.pressed) {
                return v_diff / comp->props.push_button.r_on;
            }
            return 0;

        default:
            // For unknown components, estimate based on voltage difference
            if (fabs(v_diff) > 0.001) {
                return v_diff / 1000.0;  // Assume 1k equivalent resistance
            }
            break;
    }
    return 0;
}

void circuit_accumulate_meters(Circuit *circuit, double dt) {
    for (int i = 0; i < circuit->num_components; i++) {
        Component *c = circuit->components[i];
        if (c->type == COMP_AMMETER) accumulate_meter(c, dt);
    }
}

void circuit_observe_flow(Circuit *circuit, double dt) {
    for (int i = 0; i < circuit->num_wires; i++) {
        Wire *w = &circuit->wires[i];
        flow_observe(&w->flow, w->current, dt);
    }
    for (int i = 0; i < circuit->num_components; i++) {
        Component *c = circuit->components[i];
        if (c->num_terminals == 2) flow_observe(&c->flow, c->terminal_current[0], dt);
    }
}

typedef struct { int a, b; double current; } FlowEdge;

static int flow_root(int *up, int id) {
    while (up[id] != id) id = up[id] = up[up[id]];
    return id;
}

/* The wires, and after them one edge for every flag that joins two pieces of a net which no wire joins.
   A second flag on the same piece adds none, because it would take a share of the current in the wire beside it. */
static int flow_edges(const Circuit *circuit, FlowEdge *edge, int *up) {
    int n = 0;
    for (int i = 0; i < MAX_NODES; i++) up[i] = i;
    for (int w = 0; w < circuit->num_wires; w++) {
        const Wire *wire = &circuit->wires[w];
        bool good = wire->start_node_id >= 0 && wire->start_node_id < MAX_NODES && wire->end_node_id >= 0 && wire->end_node_id < MAX_NODES &&
                    wire->start_node_id != wire->end_node_id;
        edge[n++] = good ? (FlowEdge){ wire->start_node_id, wire->end_node_id, 0 } : (FlowEdge){ -1, -1, 0 };
        if (good) up[flow_root(up, wire->start_node_id)] = flow_root(up, wire->end_node_id);
    }
    for (int i = 0; i < circuit->num_nodes; i++) {
        const Node *node = &circuit->nodes[i];
        if (!node->name[0] || node->id < 0 || node->id >= MAX_NODES) continue;
        for (int j = 0; j < i; j++) {
            const Node *other = &circuit->nodes[j];
            if (!other->name[0] || other->id < 0 || other->id >= MAX_NODES || circuit->node_map[other->id] != circuit->node_map[node->id] ||
                _stricmp(other->name, node->name)) continue;
            int a = flow_root(up, other->id), b = flow_root(up, node->id);
            if (a != b) {
                up[a] = b;
                edge[n++] = (FlowEdge){ other->id, node->id, 0 };
            }
            break;      /* the first flag of the name is the one that all others are joined to */
        }
    }
    return n;
}

void circuit_update_wire_currents(Circuit *circuit) {
    // Physical wire currents. Each electrical net (matrix node) is a small graph of circuit
    // nodes joined by zero-resistance wires. The component terminal currents (see
    // simulation_compute_terminal_currents) are the demands at the nodes; ground symbols
    // absorb whatever the net does not return. Flags with the same name are joined like a wire
    // would join them. Wire flows are the minimum-norm solution of
    // the conservation equations (a unit-conductance Laplacian solve), which is exact for
    // tree-shaped nets (the usual case) and splits evenly across parallel wires.
    if (!circuit) return;
    if (circuit->num_wires == 0) return;
    for (int w = 0; w < circuit->num_wires; w++) circuit->wires[w].current = 0;
    FlowEdge *edge = malloc((size_t)(circuit->num_wires + circuit->num_nodes) * sizeof *edge);
    int *next = malloc((size_t)(2 * (circuit->num_wires + circuit->num_nodes) + MAX_NODES) * sizeof *next);
    if (!edge || !next) { free(edge); free(next); return; }
    int num_edges = flow_edges(circuit, edge, next + 2 * (circuit->num_wires + circuit->num_nodes));
    /* Two adjacency entries per edge. Walk each island once instead of
       scanning the whole sheet for every node. */
    int first[MAX_NODES], parent_edge[MAX_NODES];
    for (int i = 0; i < MAX_NODES; i++) first[i] = -1;
    for (int w = 0; w < num_edges; w++) {
        int a = edge[w].a, b = edge[w].b;
        if (a < 0) continue;
        next[2*w] = first[a]; first[a] = 2*w;
        next[2*w+1] = first[b]; first[b] = 2*w+1;
    }

    // Which nodes hold ground symbols?
    unsigned char has_ground[MAX_NODES];
    memset(has_ground, 0, sizeof(has_ground));
    for (int c = 0; c < circuit->num_components; c++) {
        Component *comp = circuit->components[c];
        if (comp && comp->type == COMP_GROUND && comp->num_terminals >= 1) {
            int id = comp->node_ids[0];
            if (id >= 0 && id < MAX_NODES) has_ground[id] = 1;
        }
    }

    // Demand at every circuit node: current leaving the node into components
    double demand[MAX_NODES];
    memset(demand, 0, sizeof(demand));
    for (int c = 0; c < circuit->num_components; c++) {
        Component *comp = circuit->components[c];
        if (!comp || comp->type == COMP_GROUND) continue;
        for (int t = 0; t < comp->num_terminals; t++) {
            int id = comp->node_ids[t];
            if (id >= 0 && id < MAX_NODES) demand[id] += comp->terminal_current[t];
        }
    }

    // Solve one connected wire island at a time. A net (matrix node) can consist of several
    // islands that are only joined through ground symbols; each island must balance on its own.
    int local[MAX_NODES];
    int island_of[MAX_NODES];
    for (int i = 0; i < MAX_NODES; i++) island_of[i] = -1;

    for (int start_i = 0; start_i < circuit->num_nodes; start_i++) {
        int seed = circuit->nodes[start_i].id;
        if (seed < 0 || seed >= MAX_NODES || island_of[seed] >= 0) continue;

        // BFS over wires
        int ids[MAX_NODES]; int k = 0, head = 0, edges = 0;
        ids[k++] = seed; island_of[seed] = start_i; local[seed] = 0;
        while (head < k) {
            int id = ids[head++];
            for (int link = first[id]; link >= 0; link = next[link]) {
                int other = (link & 1) ? edge[link/2].a : edge[link/2].b;
                if (!(link & 1)) edges++;
                if (island_of[other] >= 0) continue;
                parent_edge[other] = link/2;
                island_of[other] = start_i;
                local[other] = k;
                ids[k++] = other;
            }
        }
        if (k < 2) continue;

        // Island balance: whatever the components do not return goes into the island's ground
        // symbols; an island without ground (floating) spreads numerical residue evenly.
        double total = 0; int n_gnd = 0;
        for (int i = 0; i < k; i++) { total += demand[ids[i]]; if (has_ground[ids[i]]) n_gnd++; }
        for (int i = 0; i < k; i++) {
            if (n_gnd > 0) { if (has_ground[ids[i]]) demand[ids[i]] -= total / n_gnd; }
            else demand[ids[i]] -= total / k;
        }

        /* A tree has a unique KCL solution. Each parent edge carries
           exactly the sum of terminal demands in the subtree below it.
           Only parallel paths and loops need a matrix solve. */
        if (edges == k-1) {
            for (int i = k-1; i > 0; i--) {
                int id = ids[i];
                FlowEdge *up = &edge[parent_edge[id]];
                bool forward = up->b == id;
                int parent = forward ? up->a : up->b;
                up->current = forward ? demand[id] : -demand[id];
                demand[parent] += demand[id];
            }
            continue;
        }
        // Unit-conductance Laplacian with local node 0 as reference
        int n = k - 1;
        Matrix *L = matrix_create(n, n);
        Vector *rhs = vector_create(n);
        if (!L || !rhs) { matrix_free(L); vector_free(rhs); continue; }
        for (int w = 0; w < num_edges; w++) {
            int a = edge[w].a, bn = edge[w].b;
            if (a < 0 || island_of[a] != start_i || island_of[bn] != start_i) continue;
            int la = local[a], lb = local[bn];
            if (la > 0) matrix_add(L, la - 1, la - 1, 1.0);
            if (lb > 0) matrix_add(L, lb - 1, lb - 1, 1.0);
            if (la > 0 && lb > 0) { matrix_add(L, la - 1, lb - 1, -1.0); matrix_add(L, lb - 1, la - 1, -1.0); }
        }
        // Conservation: sum over wires of flow into node = demand  ->  L*phi = -demand
        for (int i = 1; i < k; i++) vector_set(rhs, i - 1, -demand[ids[i]]);
        Vector *phi = linear_solve(L, rhs);
        if (phi) {
            for (int w = 0; w < num_edges; w++) {
                int a = edge[w].a, bn = edge[w].b;
                if (a < 0 || island_of[a] != start_i || island_of[bn] != start_i) continue;
                double pa = (local[a] > 0) ? vector_get(phi, local[a] - 1) : 0.0;
                double pb = (local[bn] > 0) ? vector_get(phi, local[bn] - 1) : 0.0;
                edge[w].current = pa - pb;   // positive = start -> end
            }
            vector_free(phi);
        }
        matrix_free(L);
        vector_free(rhs);
    }
    for (int w = 0; w < circuit->num_wires; w++) circuit->wires[w].current = edge[w].current;
    free(edge);
    free(next);
}

/* Give a component's terminals nodes at the positions they are actually at, the way adding one
   does. Restoring an undone delete needs this: the ids it was carrying were cleaned up with it,
   and ids get reused, so what they name now may belong to another part entirely. */
void circuit_reattach_component(Circuit *circuit, Component *comp) {
    if (!circuit || !comp) return;
    for (int i = 0; i < comp->num_terminals; i++) {
        float tx, ty;
        component_get_terminal_pos(comp, i, &tx, &ty);
        comp->node_ids[i] = circuit_find_or_create_node(circuit, tx, ty, 10);
    }
    circuit->topology_dirty = true;
}

void circuit_update_component_nodes(Circuit *circuit, Component *comp) {
    if (!circuit || !comp) return;

    for (int i = 0; i < comp->num_terminals; i++) {
        float tx, ty;
        component_get_terminal_pos(comp, i, &tx, &ty);

        Node *node = circuit_get_node(circuit, comp->node_ids[i]);
        if (node) {
            node->x = tx;
            node->y = ty;
        }
    }
}

void circuit_copy_component(Circuit *circuit, Component *comp) {
    if (!circuit || !comp) return;

    if (circuit->clipboard) {
        component_free(circuit->clipboard);
    }

    circuit->clipboard = component_clone(comp);
}

void circuit_cut_component(Circuit *circuit, Component *comp) {
    if (!circuit || !comp) return;

    circuit_copy_component(circuit, comp);
    circuit_delete_component(circuit, comp->id);        /* recorded: Ctrl+Z brings it back */
}

Component *circuit_paste_component(Circuit *circuit, float x, float y) {
    if (!circuit || !circuit->clipboard) return NULL;

    Component *pasted = component_clone(circuit->clipboard);
    if (!pasted) return NULL;

    pasted->x = x;
    pasted->y = y;

    circuit_add_component(circuit, pasted);
    return pasted;
}

Component *circuit_duplicate_component(Circuit *circuit, Component *comp) {
    if (!circuit || !comp) return NULL;

    Component *dup = component_clone(comp);
    if (!dup) return NULL;

    dup->x = comp->x + circuit->clipboard_offset_x;
    dup->y = comp->y + circuit->clipboard_offset_y;

    circuit_add_component(circuit, dup);
    return dup;
}

void circuit_select_all(Circuit *circuit) {
    if (!circuit) return;

    for (int i = 0; i < circuit->num_components; i++) {
        circuit->components[i]->selected = true;
    }
    for (int i = 0; i < circuit->num_wires; i++) circuit->wires[i].selected = true;
    for (int i = 0; i < circuit->num_probes; i++) circuit->probes[i].selected = true;
}

void circuit_deselect_all(Circuit *circuit) {
    if (!circuit) return;

    for (int i = 0; i < circuit->num_components; i++) {
        circuit->components[i]->selected = false;
    }
    for (int i = 0; i < circuit->num_wires; i++) circuit->wires[i].selected = false;
    for (int i = 0; i < circuit->num_probes; i++) circuit->probes[i].selected = false;
}

// Helper to push action to redo stack
static void circuit_push_redo_internal(Circuit *circuit, UndoActionType type, int id, Component *backup, float old_x, float old_y, int wire_start, int wire_end) {
    if (!circuit) return;

    // Shift stack if full
    if (circuit->redo_count >= MAX_UNDO) {
        // Free the oldest backup if it exists
        undo_action_release(&circuit->redo_stack[0]);
        // Shift everything down
        for (int i = 0; i < MAX_UNDO - 1; i++) {
            circuit->redo_stack[i] = circuit->redo_stack[i + 1];
        }
        circuit->redo_count = MAX_UNDO - 1;
    }

    UndoAction *action = &circuit->redo_stack[circuit->redo_count++];
    action->type = type;
    action->id = id;
    action->component_backup = backup;
    action->old_x = old_x;
    action->old_y = old_y;
    action->wire_start = wire_start;
    action->wire_end = wire_end;
}

// Clear redo stack
void circuit_clear_redo(Circuit *circuit) {
    if (!circuit) return;

    for (int i = 0; i < circuit->redo_count; i++) undo_action_release(&circuit->redo_stack[i]);
    circuit->redo_count = 0;
}

// Undo/Redo operations
void circuit_push_undo(Circuit *circuit, UndoActionType type, int id, Component *backup, float old_x, float old_y) {
    if (!circuit) return;

    // Clear redo stack when a new action is pushed
    circuit_clear_redo(circuit);

    // Shift stack if full
    if (circuit->undo_count >= MAX_UNDO) {
        // Free the oldest backup if it exists
        undo_action_release(&circuit->undo_stack[0]);
        // Shift everything down
        for (int i = 0; i < MAX_UNDO - 1; i++) {
            circuit->undo_stack[i] = circuit->undo_stack[i + 1];
        }
        circuit->undo_count = MAX_UNDO - 1;
    }

    UndoAction *action = &circuit->undo_stack[circuit->undo_count++];
    action->type = type;
    action->id = id;
    action->component_backup = backup;
    action->old_x = old_x;
    action->old_y = old_y;
    /* For a wire, the two coordinates are the nodes it joins - that is the convention the redo
       path already used, reading them back out of old_x and old_y. They were never copied into
       the fields undo reads, so a slot recycled from an older action carried whatever endpoints
       that one had. Nothing hit it, because nothing ever recorded a wire being deleted. */
    action->wire_start = (type == UNDO_ADD_WIRE || type == UNDO_REMOVE_WIRE) ? (int)old_x : 0;
    action->wire_end   = (type == UNDO_ADD_WIRE || type == UNDO_REMOVE_WIRE) ? (int)old_y : 0;
    action->batch = circuit->undo_batch_current;
}

/* Where a snapshot goes: beside the settings, in a file named for its place on the stack. They
   are small, there are at most a few, and they are cleaned up when the stack is. */
/* This process's own id, so two copies of the program do not write each other's undo files.
   The serial below starts at zero in every process, so a second window wrote circuit_undo_0.cpg
   over the first window's - and the first window's Ctrl+Z then restored the second window's
   circuit. Two windows is an ordinary thing to have open. */
static unsigned long snapshot_owner(void) {
#ifdef _WIN32
    return (unsigned long)GetCurrentProcessId();
#else
    return (unsigned long)getpid();
#endif
}

static void snapshot_path_for(char *out, size_t n, int serial) {
    /* The system's temporary directory, which is what it is for. Not SDL's preferences path:
       this file is compiled into the headless audit tool too, which has no SDL. */
    const char *dir = getenv("TEMP");
    if (!dir) dir = getenv("TMPDIR");
    if (!dir) dir = getenv("TMP");
    unsigned long who = snapshot_owner();
    if (dir && dir[0]) snprintf(out, n, "%s/circuit_undo_%lu_%d.cpg", dir, who, serial);
    else snprintf(out, n, "circuit_undo_%lu_%d.cpg", who, serial);
}

bool circuit_push_snapshot_undo(Circuit *circuit) {
    if (!circuit) return false;
    static int serial = 0;
    char path[264];
    snapshot_path_for(path, sizeof path, serial++);
    if (!file_save_circuit(circuit, path)) return false;
    circuit_push_undo(circuit, UNDO_SNAPSHOT, 0, NULL, 0, 0);
    if (circuit->undo_count > 0)
        snprintf(circuit->undo_stack[circuit->undo_count - 1].snapshot, 264, "%s", path);
    return true;
}

/* Clear the canvas without discarding the undo stack. Clearing normally means starting again,
   and records about a circuit that no longer exists are worse than none - but a clear that has
   just been recorded whole is the one case where the stack is the only way back. */
void circuit_clear_after_snapshot(Circuit *circuit) {
    if (!circuit) return;
    circuit->undo_preserving = true;
    circuit_clear(circuit);
    circuit->undo_preserving = false;

    /* The node ids restart here too, and they have to.

       circuit_clear only restarts them when it is also throwing the undo stack away, because a
       record naming a node by number could otherwise match the wrong canvas's node. This is the
       path where the stack is KEPT - picking a circuit from the palette, so a mis-click is one
       Ctrl+Z away - so it was skipping the reset, and the ids climbed for ever across a session.

       node_map and the union-find parent[] in circuit_build_node_map are indexed BY node id and
       hold MAX_NODES, so circuit_create_node refuses past 2048. Nothing crashed: it returned -1,
       the wires that needed those nodes were never made, and the circuit came up as a heap of
       parts with no connections between them. Clicking through the gallery reached it on the
       97th circuit.

       Safe because of the order the stack unwinds in. The only record reachable now is the
       snapshot just pushed, and restoring it reinstates the node ids from the file
       (file_io.c bumps next_node_id past the highest it reads). Any older record naming a node
       id can only be reached AFTER that restore has put its canvas - and its ids - back. */
    circuit->next_node_id = 1;
}

void circuit_push_probe_undo(Circuit *circuit, int probe_id) {
    if (!circuit) return;
    for (int i = 0; i < circuit->num_probes; i++) {
        if (circuit->probes[i].id != probe_id) continue;
        circuit_push_undo(circuit, UNDO_ADD_PROBE, probe_id, NULL, circuit->probes[i].x,
                          circuit->probes[i].y);
        if (circuit->undo_count > 0)
            circuit->undo_stack[circuit->undo_count - 1].probe_backup = circuit->probes[i];
        return;
    }
}

void circuit_delete_probe(Circuit *circuit, int probe_id) {
    if (!circuit) return;
    for (int i = 0; i < circuit->num_probes; i++) {
        if (circuit->probes[i].id != probe_id) continue;
        circuit_push_undo(circuit, UNDO_REMOVE_PROBE, probe_id, NULL, circuit->probes[i].x,
                          circuit->probes[i].y);
        if (circuit->undo_count > 0)
            circuit->undo_stack[circuit->undo_count - 1].probe_backup = circuit->probes[i];
        circuit_remove_probe(circuit, probe_id);
        return;
    }
}

/* Which probe is the recorded one? A probe's id is its position in the list plus one, so it
   changes under any probe that is added or removed before it - an id noted before an edit names
   a different probe afterwards, or none. What identifies a probe is the node it is on and where
   it sits. */
static int probe_like(Circuit *circuit, const Probe *p) {
    if (!circuit || !p) return -1;
    for (int i = 0; i < circuit->num_probes; i++)
        if (circuit->probes[i].node_id == p->node_id &&
            fabsf(circuit->probes[i].x - p->x) < 0.5f &&
            fabsf(circuit->probes[i].y - p->y) < 0.5f)
            return circuit->probes[i].id;
    return -1;
}

/* Put a recorded probe back on the circuit, name and channel and all. */
static void circuit_restore_probe(Circuit *circuit, Probe *p) {
    if (!circuit || !p || circuit->num_probes >= MAX_PROBES) return;
    // A wire or terminal restored earlier in this batch can have a fresh id.
    // Only accept an actual node at the probe tip, never an unrelated nearby net.
    if (!circuit_get_node(circuit, p->node_id)) {
        int node = node_nearest(circuit, p->x, p->y, 0.5f);
        if (node <= 0) return;
        p->node_id = node;
    }
    // Put a removed middle channel back in its original place. Renumbered
    // neighbours keep their names, colours and position in the scope.
    int index = p->id - 1;
    if (index < 0 || index > circuit->num_probes) index = circuit->num_probes;
    for (int i = circuit->num_probes; i > index; i--) circuit->probes[i] = circuit->probes[i - 1];
    circuit->probes[index] = *p;
    circuit->probes[index].selected = false;
    circuit->num_probes++;
    for (int i = index; i < circuit->num_probes; i++) circuit->probes[i].id = i + 1;
}

void circuit_push_edit_undo(Circuit *circuit, Component *comp) {
    if (!circuit || !comp) return;
    circuit_push_undo(circuit, UNDO_EDIT_COMPONENT, comp->id, component_clone(comp), comp->x, comp->y);
}

void circuit_undo_batch_begin(Circuit *circuit) {
    if (!circuit || circuit->undo_batch_current) return;   /* already inside one */
    circuit->undo_batch_current = ++circuit->undo_batch_next;
}

void circuit_undo_batch_end(Circuit *circuit) {
    if (circuit) circuit->undo_batch_current = 0;
}

/* Delete, and be able to take it back. circuit_remove_component and circuit_remove_wire do what
   they say and nothing else: they free the thing. Every caller that deletes on a user's behalf
   has to record what it destroyed first, and none of them did - so Ctrl+Z could bring back a
   part you moved or added, and nothing you deleted. These two do the recording and then the
   removing, and they are what the delete tool, the Delete key and the audit all call. */
static void push_name_undo(Circuit *circuit, const Node *node, const char *is) {
    circuit_push_undo(circuit, UNDO_NAME_NET, node->id, NULL, node->x, node->y);
    UndoAction *a = &circuit->undo_stack[circuit->undo_count - 1];
    snprintf(a->net_was, sizeof a->net_was, "%s", node->name);
    snprintf(a->net_is, sizeof a->net_is, "%s", is);
}

/* A node that goes with the last thing on it takes the name of its net along, and that name may be all that joins the
   pin to anything. Recorded before the delete, so that undo puts it on after the part or the wire is back.
   Returns whether it began a batch. */
static bool keep_net_name(Circuit *circuit, int node_id) {
    const Node *node = circuit_get_node(circuit, node_id);
    if (!node || !node->name[0]) return false;
    const bool began = !circuit->undo_batch_current;
    circuit_undo_batch_begin(circuit);
    push_name_undo(circuit, node, node->name);
    return began;
}

/* The node at a remembered place: the one that wears the name, or the nearest. */
static Node *node_with_name(Circuit *circuit, float x, float y, const char *name) {
    for (int i = 0; i < circuit->num_nodes; i++) {
        Node *n = &circuit->nodes[i];
        if (hypotf(n->x - x, n->y - y) < 0.5f && !strcmp(n->name, name)) return n;
    }
    return circuit_get_node(circuit, node_nearest(circuit, x, y, 10));
}

void circuit_name_net(Circuit *circuit, int node_id, const char *name) {
    Node *node = circuit_get_node(circuit, node_id);
    if (!node || !name || !strcmp(node->name, name)) return;
    push_name_undo(circuit, node, name);
    snprintf(node->name, sizeof node->name, "%s", name);
    circuit->topology_dirty = circuit->modified = true;
}

int circuit_net_places(const Circuit *circuit, const char *name) {
    int places = 0;
    for (int i = 0; circuit && name && name[0] && i < circuit->num_nodes; i++)
        places += !_stricmp(circuit->nodes[i].name, name);
    return places;
}

void circuit_delete_component(Circuit *circuit, int comp_id) {
    if (!circuit) return;
    Component *victim = NULL;
    for (int i = 0; i < circuit->num_components; i++)
        if (circuit->components[i]->id == comp_id) { victim = circuit->components[i]; break; }
    if (!victim) return;
    bool began = false;
    for (int i = 0; i < victim->num_terminals; i++) began |= keep_net_name(circuit, victim->node_ids[i]);
    circuit_push_undo(circuit, UNDO_REMOVE_COMPONENT, comp_id, component_clone(victim), 0, 0);
    if (began) circuit_undo_batch_end(circuit);
    /* Undo reattaches terminals by position. Any wire or probe still on a
       terminal keeps that node alive until it too is removed. */
    circuit_remove_component(circuit, comp_id);
}

void circuit_delete_wire(Circuit *circuit, int wire_id) {
    if (!circuit) return;
    for (int i = 0; i < circuit->num_wires; i++) {
        if (circuit->wires[i].id == wire_id) {
            int sn = circuit->wires[i].start_node_id, en = circuit->wires[i].end_node_id;
            Node *ns = circuit_get_node(circuit, sn), *ne = circuit_get_node(circuit, en);
            bool began = keep_net_name(circuit, sn);
            began |= keep_net_name(circuit, en);
            circuit_push_undo(circuit, UNDO_REMOVE_WIRE, wire_id, NULL, (float)sn, (float)en);
            if (began) circuit_undo_batch_end(circuit);
            if (circuit->undo_count > 0) {
                UndoAction *rec = &circuit->undo_stack[circuit->undo_count - 1];
                rec->wire_x0 = ns ? ns->x : 0; rec->wire_y0 = ns ? ns->y : 0;
                rec->wire_x1 = ne ? ne->x : 0; rec->wire_y1 = ne ? ne->y : 0;
            }
            circuit_remove_wire(circuit, wire_id);
            return;
        }
    }
}

static bool circuit_undo_one(Circuit *circuit) {
    if (!circuit || circuit->undo_count == 0) return false;

    UndoAction *action = &circuit->undo_stack[--circuit->undo_count];
    const int batch_of_this = action->batch;
    const int redo_before = circuit->redo_count;

    switch (action->type) {
        case UNDO_ADD_COMPONENT: {
            // Remove the component that was added - first backup for redo
            Component *backup = NULL;
            for (int i = 0; i < circuit->num_components; i++) {
                if (circuit->components[i]->id == action->id) {
                    backup = component_clone(circuit->components[i]);
                    break;
                }
            }
            // Push to redo stack (redo will re-add it)
            circuit_push_redo_internal(circuit, UNDO_REMOVE_COMPONENT, action->id, backup, 0, 0, 0, 0);
            // Remove the component
            circuit_remove_component(circuit, action->id);
            // Remove the undo entry that circuit_remove_component just pushed
            if (circuit->undo_count > 0) {
                UndoAction *last = &circuit->undo_stack[circuit->undo_count - 1];
                if (last->type == UNDO_REMOVE_COMPONENT && last->id == action->id) {
                    if (last->component_backup) {
                        component_free(last->component_backup);
                    }
                    circuit->undo_count--;
                }
            }
            break;
        }

        case UNDO_REMOVE_COMPONENT:
            // Re-add the component that was removed
            if (action->component_backup) {
                action->component_backup->id = action->id;
                circuit->components[circuit->num_components++] = action->component_backup;
                /* and put it back on the circuit. Removing it cleaned up any node left with
                   nothing on it, so the ids it is carrying may name nothing - or, since ids are
                   reused, may name a node that now belongs to another part. Its terminals are
                   where they always were, and the nodes come from those. */
                circuit_reattach_component(circuit, action->component_backup);
                // Push to redo stack (redo will remove it again)
                circuit_push_redo_internal(circuit, UNDO_ADD_COMPONENT, action->id, NULL, 0, 0, 0, 0);
                action->component_backup = NULL;  // Don't free it
            }
            break;

        case UNDO_SNAPSHOT: {
            /* Put the recorded circuit back, and record the one being replaced so redo can
               return to it. Loading clears the undo stack, so the record is taken out of the way
               first and the stacks are restored around it. */
            char here[264];
            snprintf(here, sizeof here, "%s", action->snapshot);
            char now[264];
            static int redo_serial = 100000;
            snapshot_path_for(now, sizeof now, redo_serial++);
            bool have_now = file_save_circuit(circuit, now);

            /* Loading a circuit clears the canvas, and clearing it normally throws the undo
               stack away with it - which would take this record and every other one, and the
               files they own, with it. undo_preserving says the stack is the way back. */
            circuit->undo_preserving = true;
            bool loaded = file_load_circuit(circuit, here);
            circuit->undo_preserving = false;
            circuit->undo_restored_circuit = loaded;
            remove(here);
            action->snapshot[0] = 0;
            if (loaded && have_now) {
                circuit_push_redo_internal(circuit, UNDO_SNAPSHOT, 0, NULL, 0, 0, 0, 0);
                if (circuit->redo_count > 0)
                    snprintf(circuit->redo_stack[circuit->redo_count - 1].snapshot, 264, "%s", now);
            } else if (!loaded && have_now) {
                remove(now);
            }
            break;
        }

        case UNDO_NAME_NET: {
            Node *node = node_with_name(circuit, action->old_x, action->old_y, action->net_is);
            if (node) snprintf(node->name, sizeof node->name, "%s", action->net_was);
            circuit_push_redo_internal(circuit, UNDO_NAME_NET, action->id, NULL, action->old_x, action->old_y, 0, 0);
            UndoAction *redo = &circuit->redo_stack[circuit->redo_count - 1];
            memcpy(redo->net_was, action->net_was, sizeof redo->net_was);
            memcpy(redo->net_is, action->net_is, sizeof redo->net_is);
            circuit->topology_dirty = circuit->modified = true;
            break;
        }

        case UNDO_ADD_PROBE:
            circuit_push_redo_internal(circuit, UNDO_REMOVE_PROBE, action->id, NULL,
                                       action->old_x, action->old_y, 0, 0);
            if (circuit->redo_count > 0)
                circuit->redo_stack[circuit->redo_count - 1].probe_backup = action->probe_backup;
            {   int pid = probe_like(circuit, &action->probe_backup);
                if (pid > 0) circuit_remove_probe(circuit, pid); }
            break;

        case UNDO_REMOVE_PROBE:
            circuit_restore_probe(circuit, &action->probe_backup);
            circuit_push_redo_internal(circuit, UNDO_ADD_PROBE,
                                       circuit->num_probes > 0 ? circuit->probes[circuit->num_probes - 1].id : 0,
                                       NULL, action->old_x, action->old_y, 0, 0);
            if (circuit->redo_count > 0)
                circuit->redo_stack[circuit->redo_count - 1].probe_backup = action->probe_backup;
            break;

        case UNDO_EDIT_COMPONENT: {
            /* Swap: the recorded part becomes the live one, and what was live is recorded for
               the redo. Properties are adopted rather than assigned, because two of them own
               memory through the union and a raw copy would hand this part someone else's
               buffers. */
            Component *live = NULL;
            for (int i = 0; i < circuit->num_components; i++)
                if (circuit->components[i]->id == action->id) { live = circuit->components[i]; break; }
            if (live && action->component_backup) {
                Component *was = component_clone(live);
                Component *b = action->component_backup;
                component_adopt_props(live, &b->props);
                live->rotation = b->rotation;
                live->x = b->x;
                live->y = b->y;
                snprintf(live->part, sizeof live->part, "%s", b->part);
                /* The part never left, so it still owns its nodes: move those back to where its
                   terminals are now, the way rotating or dragging does. Finding or making nodes
                   instead would hand it fresh ones and leave whatever it was wired to sitting on
                   the old ones - the connection would be lost by the undo. */
                circuit_update_component_nodes(circuit, live);
                circuit_push_redo_internal(circuit, UNDO_EDIT_COMPONENT, action->id, was,
                                           live->x, live->y, 0, 0);
            }
            break;
        }

        case UNDO_MOVE_COMPONENT:
            // Move component back to old position
            for (int i = 0; i < circuit->num_components; i++) {
                if (circuit->components[i]->id == action->id) {
                    float cur_x = circuit->components[i]->x;
                    float cur_y = circuit->components[i]->y;
                    circuit->components[i]->x = action->old_x;
                    circuit->components[i]->y = action->old_y;
                    circuit_update_component_nodes(circuit, circuit->components[i]);
                    // Push to redo stack (redo will move back to current position)
                    circuit_push_redo_internal(circuit, UNDO_MOVE_COMPONENT, action->id, NULL, cur_x, cur_y, 0, 0);
                    break;
                }
            }
            break;

        case UNDO_ADD_WIRE: {
            /* The wire is still here, so its nodes still are: note where they sit before it
               goes, or the redo has nothing to attach to once they are cleaned up. */
            float wx0 = 0, wy0 = 0, wx1 = 0, wy1 = 0;
            for (int i = 0; i < circuit->num_wires; i++) {
                if (circuit->wires[i].id != action->id) continue;
                Node *n0 = circuit_get_node(circuit, circuit->wires[i].start_node_id);
                Node *n1 = circuit_get_node(circuit, circuit->wires[i].end_node_id);
                if (n0) { wx0 = n0->x; wy0 = n0->y; }
                if (n1) { wx1 = n1->x; wy1 = n1->y; }
                break;
            }
            circuit_push_redo_internal(circuit, UNDO_REMOVE_WIRE, action->id, NULL, 0, 0,
                                       (int)action->old_x, (int)action->old_y);
            if (circuit->redo_count > 0) {
                UndoAction *r = &circuit->redo_stack[circuit->redo_count - 1];
                r->wire_x0 = wx0; r->wire_y0 = wy0; r->wire_x1 = wx1; r->wire_y1 = wy1;
            }
            circuit_remove_wire(circuit, action->id);
            break;
        }

        case UNDO_REMOVE_WIRE: {
            /* The nodes this wire joined may have gone with it: a node nothing else touches is
               cleaned up the moment the wire leaves. Put them back where they were and rejoin
               those - otherwise the wire returns attached to nothing and the circuit settles
               differently than it did before the delete.

               The position recorded is the node's own, so it is matched exactly. The ten pixels
               a component's terminal is allowed to reach for is wrong here in both directions:
               too small and the wire misses a node that is still there, too large and it grabs a
               neighbour and two nets that were separate become one. */
            if (!circuit_get_node(circuit, action->wire_start)) {
                int n0 = node_nearest(circuit, action->wire_x0, action->wire_y0, 10.0f);
                action->wire_start = (n0 > 0) ? n0
                    : circuit_create_node(circuit, action->wire_x0, action->wire_y0);
            }
            if (!circuit_get_node(circuit, action->wire_end)) {
                int n1 = node_nearest(circuit, action->wire_x1, action->wire_y1, 10.0f);
                action->wire_end = (n1 > 0) ? n1
                    : circuit_create_node(circuit, action->wire_x1, action->wire_y1);
            }
            int wire_id = circuit_add_wire(circuit, action->wire_start, action->wire_end);
            // Push to redo stack (redo will remove it)
            circuit_push_redo_internal(circuit, UNDO_ADD_WIRE, wire_id, NULL,
                                       (float)action->wire_start, (float)action->wire_end, 0, 0);
            break;
        }
    }

    // Clean up backup if not used
    if (action->component_backup) {
        component_free(action->component_backup);
        action->component_backup = NULL;
    }

    /* Whatever this left on the redo stack belongs to the same act, so one press of redo takes
       all of it forward again. */
    for (int i = redo_before; i < circuit->redo_count; i++)
        circuit->redo_stack[i].batch = batch_of_this;

    circuit->modified = true;
    circuit->topology_dirty = true;
    return true;
}

/* One press takes back one act. Edits recorded inside a batch are one act however many entries
   they left on the stack, so the whole run of them comes back together. */
bool circuit_undo(Circuit *circuit) {
    if (!circuit || circuit->undo_count == 0) return false;
    int batch = circuit->undo_stack[circuit->undo_count - 1].batch;
    if (!circuit_undo_one(circuit)) return false;
    while (batch != 0 && circuit->undo_count > 0 &&
           circuit->undo_stack[circuit->undo_count - 1].batch == batch) {
        if (!circuit_undo_one(circuit)) break;
    }
    return true;
}

static bool circuit_redo_one(Circuit *circuit) {
    if (!circuit || circuit->redo_count == 0) return false;

    UndoAction *action = &circuit->redo_stack[--circuit->redo_count];
    const int batch_of_this = action->batch;
    const int undo_before = circuit->undo_count;

    switch (action->type) {
        case UNDO_ADD_COMPONENT: {
            // Re-remove the component - first backup for undo
            Component *backup = NULL;
            for (int i = 0; i < circuit->num_components; i++) {
                if (circuit->components[i]->id == action->id) {
                    backup = component_clone(circuit->components[i]);
                    break;
                }
            }
            circuit_remove_component(circuit, action->id);
            // Record the deletion for another undo without clearing the redo stack.
            if (circuit->undo_count < MAX_UNDO) {
                UndoAction *undo = &circuit->undo_stack[circuit->undo_count++];
                *undo = (UndoAction){0};
                undo->type = UNDO_REMOVE_COMPONENT;
                undo->id = action->id;
                undo->component_backup = backup;
                undo->old_x = 0;
                undo->old_y = 0;
            } else if (backup) {
                component_free(backup);
            }
            break;
        }

        case UNDO_REMOVE_COMPONENT:
            // Re-add the component
            if (action->component_backup) {
                action->component_backup->id = action->id;
                circuit->components[circuit->num_components++] = action->component_backup;
                circuit_reattach_component(circuit, action->component_backup);
                // Push to undo stack (undo will remove it)
                if (circuit->undo_count < MAX_UNDO) {
                    UndoAction *undo = &circuit->undo_stack[circuit->undo_count++];
                    *undo = (UndoAction){0};
                    undo->type = UNDO_ADD_COMPONENT;
                    undo->id = action->id;
                    undo->component_backup = NULL;
                    undo->old_x = 0;
                    undo->old_y = 0;
                }
                action->component_backup = NULL;  // Don't free it
            }
            break;

        /* On the redo stack a type names what the undo did, and redo does the opposite - the
           same convention the component cases above use. UNDO_ADD_PROBE here means the undo put
           a probe back, so redoing takes it off again. */
        case UNDO_SNAPSHOT: {
            char here[264];
            snprintf(here, sizeof here, "%s", action->snapshot);
            char now[264];
            static int undo_serial = 200000;
            snapshot_path_for(now, sizeof now, undo_serial++);
            bool have_now = file_save_circuit(circuit, now);

            circuit->undo_preserving = true;
            bool loaded = file_load_circuit(circuit, here);
            circuit->undo_preserving = false;
            circuit->undo_restored_circuit = loaded;
            remove(here);
            action->snapshot[0] = 0;
            if (loaded && have_now && circuit->undo_count < MAX_UNDO) {
                UndoAction *undo = &circuit->undo_stack[circuit->undo_count++];
                memset(undo, 0, sizeof *undo);
                undo->type = UNDO_SNAPSHOT;
                snprintf(undo->snapshot, sizeof undo->snapshot, "%s", now);
            } else if (!loaded && have_now) {
                remove(now);
            }
            break;
        }

        case UNDO_NAME_NET: {
            Node *node = node_with_name(circuit, action->old_x, action->old_y, action->net_was);
            if (node) snprintf(node->name, sizeof node->name, "%s", action->net_is);
            if (circuit->undo_count < MAX_UNDO) {
                UndoAction *undo = &circuit->undo_stack[circuit->undo_count++];
                *undo = (UndoAction){ .type = UNDO_NAME_NET, .id = action->id, .old_x = action->old_x, .old_y = action->old_y };
                memcpy(undo->net_was, action->net_was, sizeof undo->net_was);
                memcpy(undo->net_is, action->net_is, sizeof undo->net_is);
            }
            circuit->topology_dirty = circuit->modified = true;
            break;
        }

        case UNDO_ADD_PROBE:
            if (circuit->undo_count < MAX_UNDO) {
                UndoAction *undo = &circuit->undo_stack[circuit->undo_count++];
                memset(undo, 0, sizeof *undo);
                undo->type = UNDO_REMOVE_PROBE;
                undo->id = action->id;
                undo->probe_backup = action->probe_backup;
            }
            {   int pid = probe_like(circuit, &action->probe_backup);
                if (pid > 0) circuit_remove_probe(circuit, pid); }
            break;

        case UNDO_REMOVE_PROBE:
            circuit_restore_probe(circuit, &action->probe_backup);
            if (circuit->undo_count < MAX_UNDO && circuit->num_probes > 0) {
                UndoAction *undo = &circuit->undo_stack[circuit->undo_count++];
                memset(undo, 0, sizeof *undo);
                undo->type = UNDO_ADD_PROBE;
                undo->id = circuit->probes[circuit->num_probes - 1].id;
                undo->probe_backup = action->probe_backup;
            }
            break;

        case UNDO_EDIT_COMPONENT: {
            Component *live = NULL;
            for (int i = 0; i < circuit->num_components; i++)
                if (circuit->components[i]->id == action->id) { live = circuit->components[i]; break; }
            if (live && action->component_backup) {
                Component *was = component_clone(live);
                Component *b = action->component_backup;
                component_adopt_props(live, &b->props);
                live->rotation = b->rotation;
                live->x = b->x;
                live->y = b->y;
                snprintf(live->part, sizeof live->part, "%s", b->part);
                /* The part never left, so it still owns its nodes: move those back to where its
                   terminals are now, the way rotating or dragging does. Finding or making nodes
                   instead would hand it fresh ones and leave whatever it was wired to sitting on
                   the old ones - the connection would be lost by the undo. */
                circuit_update_component_nodes(circuit, live);
                if (circuit->undo_count < MAX_UNDO) {
                    UndoAction *undo = &circuit->undo_stack[circuit->undo_count++];
                    memset(undo, 0, sizeof *undo);
                    undo->type = UNDO_EDIT_COMPONENT;
                    undo->id = action->id;
                    undo->component_backup = was;
                } else {
                    component_free(was);
                }
            }
            break;
        }

        case UNDO_MOVE_COMPONENT:
            // Move component to the redo position
            for (int i = 0; i < circuit->num_components; i++) {
                if (circuit->components[i]->id == action->id) {
                    float cur_x = circuit->components[i]->x;
                    float cur_y = circuit->components[i]->y;
                    circuit->components[i]->x = action->old_x;
                    circuit->components[i]->y = action->old_y;
                    circuit_update_component_nodes(circuit, circuit->components[i]);
                    // Push to undo stack (undo will move back)
                    if (circuit->undo_count < MAX_UNDO) {
                        UndoAction *undo = &circuit->undo_stack[circuit->undo_count++];
                        undo->type = UNDO_MOVE_COMPONENT;
                        undo->id = action->id;
                        undo->component_backup = NULL;
                        undo->old_x = cur_x;
                        undo->old_y = cur_y;
                    }
                    break;
                }
            }
            break;

        case UNDO_ADD_WIRE: {
            // Save both positions again before removing the last use of either node.
            int sn = (int)action->old_x, en = (int)action->old_y;
            Node *a = circuit_get_node(circuit, sn), *b = circuit_get_node(circuit, en);
            if (circuit->undo_count < MAX_UNDO) {
                UndoAction *undo = &circuit->undo_stack[circuit->undo_count++];
                *undo = (UndoAction){0};
                undo->type = UNDO_REMOVE_WIRE;
                undo->id = action->id;
                undo->wire_start = sn;
                undo->wire_end = en;
                if (a) { undo->wire_x0 = a->x; undo->wire_y0 = a->y; }
                if (b) { undo->wire_x1 = b->x; undo->wire_y1 = b->y; }
            }
            circuit_remove_wire(circuit, action->id);
            break;
        }

        case UNDO_REMOVE_WIRE: {
            if (!circuit_get_node(circuit, action->wire_start)) {
                int n0 = node_nearest(circuit, action->wire_x0, action->wire_y0, 10.0f);
                action->wire_start = (n0 > 0) ? n0
                    : circuit_create_node(circuit, action->wire_x0, action->wire_y0);
            }
            if (!circuit_get_node(circuit, action->wire_end)) {
                int n1 = node_nearest(circuit, action->wire_x1, action->wire_y1, 10.0f);
                action->wire_end = (n1 > 0) ? n1
                    : circuit_create_node(circuit, action->wire_x1, action->wire_y1);
            }
            int wire_id = circuit_add_wire(circuit, action->wire_start, action->wire_end);
            // Push to undo stack (undo will remove it)
            if (circuit->undo_count < MAX_UNDO) {
                UndoAction *undo = &circuit->undo_stack[circuit->undo_count++];
                *undo = (UndoAction){0};
                undo->type = UNDO_ADD_WIRE;
                undo->id = wire_id;
                undo->component_backup = NULL;
                undo->old_x = (float)action->wire_start;
                undo->old_y = (float)action->wire_end;
                undo->wire_start = action->wire_start;
                undo->wire_end = action->wire_end;
            }
            break;
        }
    }

    // Clean up backup if not used
    if (action->component_backup) {
        component_free(action->component_backup);
        action->component_backup = NULL;
    }

    /* the same, back the other way: what this put on the undo stack is one act */
    for (int i = undo_before; i < circuit->undo_count; i++)
        circuit->undo_stack[i].batch = batch_of_this;

    circuit->modified = true;
    circuit->topology_dirty = true;
    return true;
}

/* One press puts one act forward again, batch and all. */
bool circuit_redo(Circuit *circuit) {
    if (!circuit || circuit->redo_count == 0) return false;
    int batch = circuit->redo_stack[circuit->redo_count - 1].batch;
    if (!circuit_redo_one(circuit)) return false;
    while (batch != 0 && circuit->redo_count > 0 &&
           circuit->redo_stack[circuit->redo_count - 1].batch == batch) {
        if (!circuit_redo_one(circuit)) break;
    }
    return true;
}

void circuit_clear_undo(Circuit *circuit) {
    if (!circuit) return;

    for (int i = 0; i < circuit->undo_count; i++) undo_action_release(&circuit->undo_stack[i]);
    circuit->undo_count = 0;
    /* The redo stack goes too. It did not, and its records outlived the circuit they described:
       open a file and press Ctrl+Y and the app replayed an action belonging to the circuit that
       was on the canvas before, naming parts by numbers that now mean something else. Its only
       caller is circuit_clear, which is throwing the whole circuit away - there is no reading of
       that where a redo of the old one still makes sense. */
    for (int i = 0; i < circuit->redo_count; i++) undo_action_release(&circuit->redo_stack[i]);
    circuit->redo_count = 0;
    circuit_cleanup_orphaned_nodes(circuit);
}

bool circuit_has_active_sweep(Circuit *circuit) {
    if (!circuit) return false;

    for (int i = 0; i < circuit->num_components; i++) {
        Component *comp = circuit->components[i];
        if (!comp) continue;

        switch (comp->type) {
            case COMP_DC_VOLTAGE:
                if (comp->props.dc_voltage.voltage_sweep.enabled)
                    return true;
                break;
            case COMP_AC_VOLTAGE:
                if (comp->props.ac_voltage.amplitude_sweep.enabled ||
                    comp->props.ac_voltage.frequency_sweep.enabled)
                    return true;
                break;
            case COMP_DC_CURRENT:
                if (comp->props.dc_current.current_sweep.enabled)
                    return true;
                break;
            case COMP_SQUARE_WAVE:
                if (comp->props.square_wave.amplitude_sweep.enabled ||
                    comp->props.square_wave.frequency_sweep.enabled)
                    return true;
                break;
            case COMP_TRIANGLE_WAVE:
                if (comp->props.triangle_wave.amplitude_sweep.enabled ||
                    comp->props.triangle_wave.frequency_sweep.enabled)
                    return true;
                break;
            case COMP_SAWTOOTH_WAVE:
                if (comp->props.sawtooth_wave.amplitude_sweep.enabled ||
                    comp->props.sawtooth_wave.frequency_sweep.enabled)
                    return true;
                break;
            case COMP_NOISE_SOURCE:
                if (comp->props.noise_source.amplitude_sweep.enabled)
                    return true;
                break;
            default:
                break;
        }
    }
    return false;
}

/* Turn a subcircuit definition back into a circuit you can look at.

   A definition stores parts and the internal node each terminal sits on; it does not store
   wires, because it never needed them - the solver works from node numbers. A drawing does need
   them, so every terminal is placed at its own position and one wire is run between consecutive
   terminals that share an internal node. That is a star per net rather than the routing someone
   would draw by hand, but it is the true topology, which is what the question "what is inside
   this block" is asking. */
/* Rewrite every run of overlapping wires that lie along one line into a single chain.

   The idiom that produces them is everywhere in the template builders and reads perfectly
   sensibly: four parts that return to the same ground node each get a wire to it, and if they
   are all on the same row those four wires lie on top of one another. What is drawn is one
   line with three others hidden under it - a reader cannot see where anything joins, and
   whether two of them meet is not on the drawing at all.

   The fix is the bus that was meant: take every wire on a given row, collect the points where
   something attaches, and lay one segment between each neighbouring pair. Same net, same
   junctions, one line. Only whole runs that actually overlap are touched; two wires that merely
   share an endpoint end-to-end are already a chain and are left alone.

   Applied after a template is placed rather than inside circuit_add_wire, so that drawing a
   wire by hand still does exactly what the hand said. */
void circuit_tidy_collinear_wires(Circuit *circuit) {
    if (!circuit || circuit->num_wires < 2) return;
    /* Every rebuild restarts the scan, so a case this cannot settle would spin forever - and
       one did, until the points below were deduped at the radius nodes actually merge at. The
       cap is what stops a hang being the failure mode of a drawing tidy-up. */
    /* An A/B switch, because the only way to see what this pass changed is to run the same
       template with it off and diff the nets. */
    if (getenv("CT_NO_TIDY")) return;
    int budget = 400;
    /* Nothing here is a user edit: it is the same net, drawn properly. Two consequences, and
       both were bugs. The deletions must not reach the undo stack, or one Ctrl+Z after opening
       a template starts pulling apart wires the user never drew. And orphan cleanup must be
       held off while a run is torn down and relaid, because it sweeps up a node that is briefly
       unused - and if that node is ground, remove_node_by_index clears ground_node_id and the
       whole circuit floats. That is what made the CMOS inverter stop swinging. */
    bool prev_preserving = circuit->undo_preserving;
    circuit->undo_preserving = true;

    for (int pass = 0; pass < 2; pass++) {          /* 0 = horizontal runs, 1 = vertical */
        for (int i = 0; i < circuit->num_wires; i++) {
            Node *a = circuit_get_node(circuit, circuit->wires[i].start_node_id);
            Node *b = circuit_get_node(circuit, circuit->wires[i].end_node_id);
            if (!a || !b) continue;
            bool horiz = fabsf(a->y - b->y) <= 0.5f, vert = fabsf(a->x - b->x) <= 0.5f;
            if (pass == 0 && (!horiz || vert)) continue;      /* skip verticals and points */
            if (pass == 1 && (!vert || horiz)) continue;
            float line = (pass == 0) ? a->y : a->x;

            /* every wire on this same line, and the span they cover together */
            int member[MAX_WIRES], nm = 0;
            float lo = 1e9f, hi = -1e9f;
            for (int j = 0; j < circuit->num_wires; j++) {
                Node *c = circuit_get_node(circuit, circuit->wires[j].start_node_id);
                Node *d = circuit_get_node(circuit, circuit->wires[j].end_node_id);
                if (!c || !d) continue;
                if (pass == 0) {
                    if (fabsf(c->y - d->y) > 0.5f || fabsf(c->x - d->x) <= 0.5f) continue;
                    if (fabsf(c->y - line) > 0.5f) continue;
                } else {
                    if (fabsf(c->x - d->x) > 0.5f || fabsf(c->y - d->y) <= 0.5f) continue;
                    if (fabsf(c->x - line) > 0.5f) continue;
                }
                float p = (pass == 0) ? c->x : c->y, q = (pass == 0) ? d->x : d->y;
                if (nm < MAX_WIRES) member[nm++] = j;
                if (fminf(p, q) < lo) lo = fminf(p, q);
                if (fmaxf(p, q) > hi) hi = fmaxf(p, q);
            }
            if (nm < 2) continue;
            (void)lo; (void)hi;

            /* Work one connected run at a time, never across a gap.

               A row can carry two quite separate buses with clear space between them, and
               chaining every point on the row would lay a wire across that space and join two
               nets that have nothing to do with each other. So: find the group of wires that
               actually touch or overlap each other, and rebuild only that. */
            bool rebuilt = false;
            for (int seed = 0; seed < nm; seed++) {
                int grp[MAX_WIRES], ng = 0;
                float glo, ghi;
                {
                    Node *c = circuit_get_node(circuit, circuit->wires[member[seed]].start_node_id);
                    Node *d = circuit_get_node(circuit, circuit->wires[member[seed]].end_node_id);
                    float p = (pass == 0) ? c->x : c->y, q = (pass == 0) ? d->x : d->y;
                    glo = fminf(p, q); ghi = fmaxf(p, q);
                }
                grp[ng++] = member[seed];
                bool grew = true;
                while (grew) {                        /* absorb anything touching the run */
                    grew = false;
                    for (int k = 0; k < nm; k++) {
                        bool have = false;
                        for (int g = 0; g < ng; g++) if (grp[g] == member[k]) have = true;
                        if (have) continue;
                        Node *c = circuit_get_node(circuit, circuit->wires[member[k]].start_node_id);
                        Node *d = circuit_get_node(circuit, circuit->wires[member[k]].end_node_id);
                        float p = (pass == 0) ? c->x : c->y, q = (pass == 0) ? d->x : d->y;
                        float klo = fminf(p, q), khi = fmaxf(p, q);
                        if (khi < glo - 0.5f || klo > ghi + 0.5f) continue;   /* disjoint */
                        /* ...and only when it is provably the same net already, which means
                           sharing a node with a wire the run already holds. Lying on top of
                           one another is not connection: wires join only through shared nodes,
                           so two different nets can be drawn down the same line - and the CMOS
                           inverter draws exactly that, the rail and the output overlapping on
                           one vertical. Chaining those shorted the output to VDD and the gate
                           stopped swinging. Redrawing a net must never change what is joined to
                           what; an overlap between two nets is a layout fault to be moved apart,
                           not a bus to be tidied. */
                        bool shares = false;
                        int ks = circuit->wires[member[k]].start_node_id;
                        int ke = circuit->wires[member[k]].end_node_id;
                        for (int g = 0; g < ng && !shares; g++) {
                            int gs = circuit->wires[grp[g]].start_node_id;
                            int ge = circuit->wires[grp[g]].end_node_id;
                            if (ks == gs || ks == ge || ke == gs || ke == ge) shares = true;
                        }
                        if (!shares) continue;
                        if (ng < MAX_WIRES) grp[ng++] = member[k];
                        if (klo < glo) glo = klo;
                        if (khi > ghi) ghi = khi;
                        grew = true;
                    }
                }
                if (ng < 2) continue;

                /* Does this run actually double back on itself? Length laid against length
                   covered - equal means the wires meet end to end and are already a chain. */
                float laid = 0;
                for (int g = 0; g < ng; g++) {
                    Node *c = circuit_get_node(circuit, circuit->wires[grp[g]].start_node_id);
                    Node *d = circuit_get_node(circuit, circuit->wires[grp[g]].end_node_id);
                    float p = (pass == 0) ? c->x : c->y, q = (pass == 0) ? d->x : d->y;
                    laid += fabsf(q - p);
                }
                if (laid <= (ghi - glo) + 0.5f) continue;

                float pt[2 * MAX_WIRES]; int np = 0;
                for (int g = 0; g < ng && np + 2 <= (int)(sizeof pt / sizeof pt[0]); g++) {
                    Node *c = circuit_get_node(circuit, circuit->wires[grp[g]].start_node_id);
                    Node *d = circuit_get_node(circuit, circuit->wires[grp[g]].end_node_id);
                    pt[np++] = (pass == 0) ? c->x : c->y;
                    pt[np++] = (pass == 0) ? d->x : d->y;
                }
                for (int p1 = 0; p1 < np; p1++)                  /* sort, then unique */
                    for (int p2 = p1 + 1; p2 < np; p2++)
                        if (pt[p2] < pt[p1]) { float t = pt[p1]; pt[p1] = pt[p2]; pt[p2] = t; }
                /* Deduped at the radius circuit_find_or_create_node merges at, not at half a
                   pixel. Two points 3 px apart are one node to it, so planning a segment
                   between them lays nothing - and the run comes back unchanged on the next
                   scan, which is a loop rather than a fixed point. */
                int nu = 0;
                for (int p1 = 0; p1 < np; p1++)
                    if (nu == 0 || pt[p1] - pt[nu - 1] > 5.0f) pt[nu++] = pt[p1];
                if (nu < 2) continue;

                /* Sort the group so the highest wire index goes first: deleting shuffles the
                   list down, and taking them in any other order removes the wrong ones. */
                for (int a1 = 0; a1 < ng; a1++)
                    for (int a2 = a1 + 1; a2 < ng; a2++)
                        if (grp[a2] > grp[a1]) { int t = grp[a1]; grp[a1] = grp[a2]; grp[a2] = t; }
                for (int g = 0; g < ng; g++)
                    circuit_remove_wire(circuit, circuit->wires[grp[g]].id);

                for (int k = 0; k + 1 < nu; k++) {
                    int n1, n2;
                    if (pass == 0) {
                        n1 = circuit_find_or_create_node(circuit, pt[k],     line, 5.0f);
                        n2 = circuit_find_or_create_node(circuit, pt[k + 1], line, 5.0f);
                    } else {
                        n1 = circuit_find_or_create_node(circuit, line, pt[k],     5.0f);
                        n2 = circuit_find_or_create_node(circuit, line, pt[k + 1], 5.0f);
                    }
                    if (n1 > 0 && n2 > 0 && n1 != n2) circuit_add_wire(circuit, n1, n2);
                }
                rebuilt = true;
                if (--budget <= 0) { circuit->undo_preserving = prev_preserving; return; }
                break;                                /* the list moved; rescan from the top */
            }
            /* Only when something actually moved. Restarting the scan unconditionally is an
               infinite loop and was one: every wire on the sheet sent it back to the beginning
               whether or not anything had been rebuilt. */
            if (rebuilt) i = -1;
        }
    }
    circuit->undo_preserving = prev_preserving;
    circuit->topology_dirty = true;
}

void circuit_seat_pins(Circuit *circuit, int first) {
    bool mapped = false;
    for (int i = first; i < circuit->num_components; i++) {
        Component *p = circuit->components[i];
        for (int t = 0; t < p->num_terminals && t < MAX_TERMINALS; t++) {
            const Node *held = circuit_get_node(circuit, p->node_ids[t]);
            float x, y;
            component_get_terminal_pos(p, t, &x, &y);
            if (!held || (fabsf(held->x - x) < .5f && fabsf(held->y - y) < .5f)) continue;
            if (!mapped) circuit_build_node_map(circuit);
            mapped = true;
            for (int k = 0; k < circuit->num_nodes; k++) {
                const Node *here = &circuit->nodes[k];
                if (fabsf(here->x - x) >= .5f || fabsf(here->y - y) >= .5f || circuit->node_map[here->id] != circuit->node_map[held->id]) continue;
                p->node_ids[t] = here->id;
                break;
            }
        }
    }
    if (mapped) circuit->topology_dirty = true;
}

Circuit *circuit_from_subcircuit_def(int def_id, char *name_out, size_t name_size) {
    SubCircuitDef *def = subcircuit_find_def(def_id);
    if (!def || def->num_components <= 0 || !def->component_data) return NULL;
    Circuit *c = circuit_create();
    if (!c) return NULL;
    if (name_out && name_size) snprintf(name_out, name_size, "%s", def->name);

    const Component *src = (const Component *)def->component_data;
    int (*net)[MAX_TERMINALS] = calloc((size_t)def->num_components, sizeof *net);
    if (!net) { circuit_free(c); return NULL; }
    for (int i = 0; i < def->num_components; i++) {
        Component *p = component_create(src[i].type, src[i].x, src[i].y);
        if (!p) continue;
        component_adopt_props(p, &src[i].props);
        if (p->type == COMP_SUBCIRCUIT) component_disown(p);
        /* rotation before the add: circuit_add_component makes the nodes from the terminal
           positions, and those depend on it */
        p->rotation = src[i].rotation;
        p->num_terminals = src[i].num_terminals;
        snprintf(p->label, sizeof p->label, "%s", src[i].label);
        snprintf(p->part, sizeof p->part, "%s", src[i].part);
        int at = c->num_components;
        if (circuit_add_component(c, p) < 0) { free(p); continue; }
        for (int t = 0; t < p->num_terminals && t < MAX_TERMINALS; t++) {
            float x, y;
            component_get_terminal_pos(p, t, &x, &y);
            p->node_ids[t] = circuit_find_or_create_node(c, x, y, .5f);         /* its own, however close the next pin is */
            net[at][t] = src[i].node_ids[t];
        }
    }
    block_draw_wires(c, def, net);
    free(net);
    return c;
}
