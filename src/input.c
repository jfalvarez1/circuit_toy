/**
 * Circuit Playground - Input Handling Implementation
 */

#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "input.h"
#include "va_part.h"
#include "spice.h"
#include "app.h"
#include "logic.h"
#include "circuits.h"
#include "label.h"
#include "style.h"  /* Ctrl+B flips the canvas between the two looks. Last, as everywhere. */

void input_init(InputState *input) {
    memset(input, 0, sizeof(InputState));
    input->current_tool = TOOL_SELECT;
    input->placing_component = COMP_NONE;
    input->pending_ui_action = UI_ACTION_NONE;
    input->dragging_probe_idx = -1;
    input->selected_probe_idx = -1;
    input->selected_wire_idx = -1;
    input->multi_selected_count = 0;
}

// The highlighted items and the input pointers are a single selection.
static void clear_selection(InputState *input, Circuit *circuit) {
    circuit_deselect_all(circuit);
    input_forget_circuit(input);
}

/* Place what the search found. A named part comes with its data-sheet values. */
static void place_found(InputState *input, UIState *ui, ComponentType type) {
    input_start_placing(input, type);
    input->placing_part = ui->spotlight_part;
    char msg[64];
    snprintf(msg, sizeof msg, "Click to place %s", ui->spotlight_part < 0 ? component_get_info(type)->name
                                                   : component_part_at(ui->spotlight_part)->part);
    ui_set_status(ui, msg);
}

// Helper to find wire near a point
static int find_wire_at(Circuit *circuit, float wx, float wy, float threshold) {
    if (!circuit) return -1;

    for (int i = 0; i < circuit->num_wires; i++) {
        Wire *wire = &circuit->wires[i];
        Node *n1 = circuit_get_node(circuit, wire->start_node_id);
        Node *n2 = circuit_get_node(circuit, wire->end_node_id);
        if (!n1 || !n2) continue;

        // Calculate distance from point to line segment
        float dx = n2->x - n1->x;
        float dy = n2->y - n1->y;
        float len_sq = dx * dx + dy * dy;

        if (len_sq < 1.0f) continue;  // Skip very short wires

        // Parameter t for closest point on line
        float t = ((wx - n1->x) * dx + (wy - n1->y) * dy) / len_sq;
        t = fmaxf(0.0f, fminf(1.0f, t));

        // Closest point on segment
        float closest_x = n1->x + t * dx;
        float closest_y = n1->y + t * dy;

        float dist = sqrtf((wx - closest_x) * (wx - closest_x) + (wy - closest_y) * (wy - closest_y));
        if (dist <= threshold) {
            return i;
        }
    }
    return -1;
}

/* An undo that put a whole circuit back leaves the scope set up for the circuit that was on the
   screen a moment ago - its time base and its trigger belong to something else now. Put the
   vertical and trigger sections back to neutral and let the scope pick a scale from the data,
   which is what placing a circuit does. */
static void undo_settle_scope(Circuit *circuit, UIState *ui) {
    if (!circuit || !ui || !circuit->undo_restored_circuit) return;
    circuit->undo_restored_circuit = false;
    ui_scope_reset_for_template(ui);
    ui->scope_auto_vdiv_pending = true;
}

/* The node a click on a net means: the flag with its name, a pin, or the end of a wire. 0 if there is none. */
static int net_flag_at(const Circuit *circuit, const RenderContext *render, float wx, float wy) {
    static NetTag tag[MAX_NODES];
    const int tags = !render || render->show_values ? circuit_net_tags(circuit, tag, MAX_NODES) : 0;
    for (int i = 0; i < tags; i++)
        if (!tag[i].ground && wx >= tag[i].x0 && wx <= tag[i].x1 && wy >= tag[i].y0 && wy <= tag[i].y1) return tag[i].node->id;
    return 0;
}

static int net_of_wire(Circuit *circuit, int wire, float wx, float wy) {
    const Node *a = circuit_get_node(circuit, circuit->wires[wire].start_node_id);
    const Node *b = circuit_get_node(circuit, circuit->wires[wire].end_node_id);
    if (!a || !b) return a ? a->id : b ? b->id : 0;
    if (!a->name[0] != !b->name[0]) return a->name[0] ? a->id : b->id;
    return hypotf(a->x - wx, a->y - wy) <= hypotf(b->x - wx, b->y - wy) ? a->id : b->id;
}

static int net_at(Circuit *circuit, const RenderContext *render, float wx, float wy) {
    int id = net_flag_at(circuit, render, wx, wy);
    float near_by = 14;
    for (int i = 0; i < circuit->num_components && !id; i++)
        for (int t = 0; t < circuit->components[i]->num_terminals; t++) {
            float x, y;
            component_get_terminal_pos(circuit->components[i], t, &x, &y);
            if (hypotf(x - wx, y - wy) >= near_by) continue;
            near_by = hypotf(x - wx, y - wy);
            id = circuit->components[i]->node_ids[t];
        }
    const int wire = id ? -1 : find_wire_at(circuit, wx, wy, 8.0f);
    return id ? id : wire >= 0 ? net_of_wire(circuit, wire, wx, wy) : 0;
}

static bool point_in_scope_screen(UIState *ui, int x, int y) {
    if (!ui || ui->scope_popped_out) return false;
    return x >= ui->scope_rect.x && x < ui->scope_rect.x + ui->scope_rect.w &&
           y >= ui->scope_rect.y && y < ui->scope_rect.y + ui->scope_rect.h;
}

bool input_handle_event(InputState *input, SDL_Event *event,
                        Circuit *circuit, RenderContext *render,
                        UIState *ui) {
    if (!input || !event) return false;

    switch (event->type) {
        case SDL_MOUSEBUTTONDOWN: {
            /* While a block is open, the canvas behind it is not live: the next click puts it
               away rather than reaching through and selecting something under the panel. */
            if (ui_subcircuit_view_open(ui)) {
                ui_close_subcircuit_view(ui);
                return true;
            }
            int x = event->button.x;
            int y = event->button.y;

            // Check if click is from popup scope window
            bool is_popup_event = ui && ui->scope_popped_out &&
                                  event->button.windowID == ui->scope_popup_window_id;
            ScopeCoordsBackup backup = {0};
            if (is_popup_event) {
                backup = ui_setup_popup_scope_coords(ui);
                /* KNOBS / SLIDERS: the same controls drawn either way, for whichever reads
                   better under a hand. */
                if (ui->scope_style_btn.w > 0 && x >= ui->scope_style_btn.x &&
                    x < ui->scope_style_btn.x + ui->scope_style_btn.w &&
                    y >= ui->scope_style_btn.y && y < ui->scope_style_btn.y + ui->scope_style_btn.h) {
                    ui->scope_sliders = !ui->scope_sliders;
                    ui_restore_popup_scope_coords(ui, &backup);
                    return true;
                }
                /* A knob takes the press before anything else in the panel column. */
                int row = ui_scope_input_row_at(ui, x, y);
                if (row >= 0) {
                    ui->scope_selected_channel = row;
                    ui->scope_scale_all = false;
                    ui_restore_popup_scope_coords(ui, &backup);
                    return true;
                }
                int knob = ui_scope_knob_at(ui, x, y);
                if (knob >= 0) {
                    ui->scope_knob_active = knob;
                    ui->scope_knob_last_x = x;
                    ui->scope_knob_last_y = y;
                    ui->scope_knobs[knob].detent = 0;
                    ui_restore_popup_scope_coords(ui, &backup);
                    return true;
                }
            }

            /* Everything from here to the button branches below used to run whatever button was
               pressed, because the left-button test comes later. A middle press inside the scope
               therefore set the trigger level and returned, and never reached the pan; a middle
               press on a toolbar button pressed it. Only the left button works the widgets. */
            bool left_press = event->button.button == SDL_BUTTON_LEFT;

            // If spotlight is open, handle spotlight clicks first
            if (ui && ui->show_spotlight) {
                ComponentType selected = left_press ? ui_spotlight_click(ui, x, y) : COMP_NONE;
                if (selected != COMP_NONE) {
                    place_found(input, ui, selected);
                }
                return true;  // Consume click when spotlight is open
            }

            // If subcircuit dialog is open, handle subcircuit dialog clicks
            if (ui && ui->show_subcircuit_dialog) {
                bool clicked = left_press && ui_subcircuit_dialog_click(ui, x, y);
                if (clicked) {
                    // Check if create button was clicked (dialog closes and returns true for create)
                    if (!ui->show_subcircuit_dialog) {
                        // Dialog closed - trigger create action if it wasn't cancelled
                        input->pending_ui_action = UI_ACTION_CREATE_SUBCIRCUIT;
                    }
                }
                return true;  // Consume click when dialog is open
            }

            // Check if click is in UI area first
            int action = left_press ? ui_handle_click(ui, x, y, true) : UI_ACTION_NONE;
            if (action != UI_ACTION_NONE) {
                // Restore popup coordinates if needed
                if (is_popup_event) {
                    ui_restore_popup_scope_coords(ui, &backup);
                }
                // Handle UI action
                int idx = 0;
                switch (ui_action_kind(action, &idx)) {
                    case UIA_TOOL: input_set_tool(input, idx); break;
                    case UIA_COMP: input_start_placing(input, idx); break;
                    /* A circuit places itself; a saved subcircuit is a part and still places on
                       the next canvas click. Both want the select tool in hand afterwards. */
                    case UIA_CIRCUIT:
                    case UIA_SUBCIRCUIT:
                        input_set_tool(input, TOOL_SELECT);
                        input->pending_ui_action = action;
                        break;
                    default:
                        // Store simulation/file/property actions for app to process
                        input->pending_ui_action = action;
                        break;
                }
                return true;
            }

            if (ui && ui_window_covers(ui, x, y)) return true;

            // Restore popup coordinates if needed (even if no action was handled)
            if (is_popup_event) {
                ui_restore_popup_scope_coords(ui, &backup);
                return true;  // Consume popup window clicks, don't try canvas operations
            }

            /* ui_handle_click owns trace selection, A/B cursors and trigger handles.
               Do not also turn those same presses into a trigger-level drag. */
            if (left_press && ui && point_in_scope_screen(ui, x, y)) {
                return true;
            }

            /* Middle-drag over the scope screen pans it - the time window across, every channel
               down. Taken here because the canvas-bounds test immediately below throws away
               anything outside the canvas, and the scope panel is outside the canvas: the middle
               branch further down, which is where this used to be handled, was never reached for
               the docked scope at all. */
            if (event->button.button == SDL_BUTTON_MIDDLE && ui && point_in_scope_screen(ui, x, y)) {
                input->middle.down = true;
                input->middle.start_x = x;
                input->middle.start_y = y;
                input->scope_panning = true;
                return true;
            }

            // Check if in canvas area (use dynamic canvas bounds)
            if (x < render->canvas_rect.x || x >= render->canvas_rect.x + render->canvas_rect.w ||
                y < render->canvas_rect.y || y >= render->canvas_rect.y + render->canvas_rect.h ||
                (ui && x >= ui->scope_rect.x - 6 && x < ui->scope_rect.x + ui->scope_rect.w &&
                 y >= ui->scope_rect.y - 6 && y < ui->scope_rect.y + ui->scope_rect.h + 100)) {
                return false;
            }

            // Convert to world coordinates
            float wx, wy;
            render_screen_to_world(render, x - render->canvas_rect.x, y - render->canvas_rect.y, &wx, &wy);

            if (event->button.button == SDL_BUTTON_LEFT) {
                input->left.down = true;
                input->left.start_x = x;
                input->left.start_y = y;

                // Check if placing a circuit template
                if (ui->placing_circuit && ui->selected_circuit_type > 0) {
                    if (!input->sim_running) {
                        float snapped_x = snap_to_grid(wx);
                        float snapped_y = snap_to_grid(wy);

                        int count = circuit_place_template(circuit, ui->selected_circuit_type, snapped_x, snapped_y);
                        if (count > 0) {
                            const CircuitTemplateInfo *info = circuit_template_get_info(ui->selected_circuit_type);
                            char msg[128];
                            snprintf(msg, sizeof(msg), "Placed %s circuit (%d components)", info->name, count);
                            ui_set_status(ui, msg);
                            circuit->modified = true;
                            circuit->topology_dirty = true;

                            // Scope preset for this template, then auto-start so the probes show it working
                            ui_scope_apply_template_preset(ui, ui->selected_circuit_type);
                            // Templates with a frequency-sweeping source get sweep tracking on
                            ui->scope_track_sweep = false;
                            for (int i = 0; i < circuit->num_components; i++) {
                                Component *cc = circuit->components[i];
                                if (cc->type == COMP_AC_VOLTAGE && cc->props.ac_voltage.frequency_sweep.enabled) ui->scope_track_sweep = true;
                            }
                            input->should_autostart_sim = true;
                            snprintf(msg, sizeof(msg), "Placed %s: probes on input/output, running - read the note under the circuit", info->name);
                            ui_set_status(ui, msg);
                        } else {
                            ui_set_status(ui, "Failed to place circuit");
                        }

                        // Deselect circuit template after placing
                        ui->placing_circuit = false;
                        ui->selected_circuit_type = -1;
                        for (int i = 0; i < ui->num_circuit_items; i++) {
                            ui->circuit_items[i].selected = false;
                        }
                    } else {
                        ui_set_status(ui, "Stop simulation to place circuits");
                    }
                    return true;
                }

                // Check if placing a user subcircuit
                if (ui->placing_subcircuit && ui->selected_subcircuit_def_id >= 0) {
                    if (!input->sim_running) {
                        float snapped_x = snap_to_grid(wx);
                        float snapped_y = snap_to_grid(wy);

                        // Find the subcircuit definition
                        SubCircuitDef *def = NULL;
                        for (int i = 0; i < g_subcircuit_library.count; i++) {
                            if (g_subcircuit_library.defs[i].id == ui->selected_subcircuit_def_id) {
                                def = &g_subcircuit_library.defs[i];
                                break;
                            }
                        }

                        if (def) {
                            // Create a COMP_SUBCIRCUIT component
                            Component *comp = component_create(COMP_SUBCIRCUIT, snapped_x, snapped_y);
                            if (comp) {
                                comp->props.subcircuit.def_id = def->id;
                                strncpy(comp->props.subcircuit.name, def->name, sizeof(comp->props.subcircuit.name) - 1);
                                comp->props.subcircuit.name[sizeof(comp->props.subcircuit.name) - 1] = '\0';

                                // Update terminal count based on definition
                                comp->num_terminals = def->num_pins;
                                if (comp->num_terminals > MAX_TERMINALS) {
                                    comp->num_terminals = MAX_TERMINALS;
                                }

                                circuit_add_component(circuit, comp);
                                char msg[128];
                                snprintf(msg, sizeof(msg), "Placed subcircuit '%s'", def->name);
                                ui_set_status(ui, msg);
                                circuit->modified = true;
                                circuit->topology_dirty = true;
                            circuit->topology_dirty = true;
                            }
                        } else {
                            ui_set_status(ui, "Subcircuit definition not found");
                        }

                        // Deselect subcircuit after placing
                        ui->placing_subcircuit = false;
                        ui->selected_subcircuit_def_id = -1;
                        for (int i = 0; i < ui->num_subcircuit_items; i++) {
                            ui->subcircuit_items[i].selected = false;
                        }
                    } else {
                        ui_set_status(ui, "Stop simulation to place subcircuits");
                    }
                    return true;
                }

                switch (input->current_tool) {
                    case TOOL_PAN:
                        /* left-drag pans, exactly as a middle-drag does. A trackpad has no
                           middle button, and holding one down while dragging is not something
                           every mouse can do comfortably either. */
                        input->is_panning = true;
                        input->middle.start_x = x;
                        input->middle.start_y = y;
                        break;
                    case TOOL_SELECT: {
                        // If already drawing a wire (started from terminal click), complete it
                        if (input->drawing_wire) {
                            if (input->sim_running) {
                                ui_set_status(ui, "Stop simulation to create wires");
                                input->drawing_wire = false;
                                break;
                            }
                            float snapped_x = snap_to_grid(wx);
                            float snapped_y = snap_to_grid(wy);
                            int end_node_id = -1;

                            // First check if clicking on an existing wire - auto-split it
                            Wire *target_wire = circuit_find_wire_at(circuit, wx, wy, 8.0f);
                            if (target_wire) {
                                // Split the wire at click point
                                end_node_id = circuit_split_wire_at(circuit, target_wire, wx, wy);
                                if (end_node_id >= 0) {
                                    // Connect to the new split point
                                    if (end_node_id != input->wire_start_node) {
                                        int wire_id = circuit_add_wire(circuit, input->wire_start_node, end_node_id);
                                        if (wire_id >= 0) {
                                            circuit_push_undo(circuit, UNDO_ADD_WIRE, wire_id, NULL, input->wire_start_node, end_node_id);
                                        }
                                        ui_set_status(ui, "Wire connected to junction (Ctrl+Z to undo)");
                                    }
                                }
                            } else {
                                // No wire at click point - use existing node or create new one
                                end_node_id = circuit_find_or_create_node(circuit, snapped_x, snapped_y, 10);
                                if (end_node_id != input->wire_start_node) {
                                    int wire_id = circuit_add_wire(circuit, input->wire_start_node, end_node_id);
                                    if (wire_id >= 0) {
                                        circuit_push_undo(circuit, UNDO_ADD_WIRE, wire_id, NULL, input->wire_start_node, end_node_id);
                                    }
                                    ui_set_status(ui, "Wire connected (Ctrl+Z to undo)");
                                }
                            }
                            input->drawing_wire = false;
                            break;
                        }

                        // Check for probe click FIRST (probes have highest priority)
                        int on_probe = circuit_probe_at(circuit, wx, wy);
                        if (on_probe >= 0) {
                            clear_selection(input, circuit);
                            input->editing_property = false;
                            input->selected_probe_idx = on_probe;
                            circuit->probes[on_probe].selected = true;
                            input->dragging_probe_idx = on_probe;
                            ui_set_status(ui, "Probe selected - drag to move, Delete to remove");
                            break;  // Don't start wire drawing when clicking on probe
                        }

                        // The flag of a net, before the pin it stands beside
                        const int flag = net_flag_at(circuit, render, wx, wy);
                        if (flag) {
                            clear_selection(input, circuit);
                            input->selected_net_id = flag;
                            ui_set_status(ui, "Net selected - Delete takes its name off");
                            break;
                        }

                        // Check if click is near a node/terminal to start a wire
                        if (!input->sim_running) {
                            Node *node = circuit_find_node_at(circuit, wx, wy, 12);
                            if (node) {
                                // Start drawing wire from this node
                                input->wire_start_node = node->id;
                                input->drawing_wire = true;
                                input->wire_preview_x = node->x;
                                input->wire_preview_y = node->y;
                                ui_set_status(ui, "Click another terminal to connect wire");
                                break;
                            }
                        }

                        // Not on probe or node, check for component/wire selection
                        {
                            // Find component at click position
                            Component *comp = circuit_find_component_at(circuit, wx, wy);
                            if (comp) {
                                /* Double-click a block to see what is in it. SDL counts the
                                   clicks for us, so there is no timer here to get wrong. */
                                if (event->button.clicks >= 2 && comp->type == COMP_SUBCIRCUIT) {
                                    ui_open_subcircuit_view(ui, comp->props.subcircuit.def_id);
                                    break;
                                }
                                clear_selection(input, circuit);

                                // Check if this is a switch component and simulation is running
                                // If so, toggle the switch state instead of starting a drag
                                if (input->sim_running || input->sim_paused) {
                                    bool is_switch = false;
                                    switch (comp->type) {
                                        case COMP_ANALOG_SWITCH:
                                            // Contactors and analog switches follow their control pin. A click
                                            // takes manual control of one; shift-click hands it back.
                                            if (input->shift_down) {
                                                comp->props.analog_switch.manual = false;
                                                ui_set_status(ui, "Analog switch back on its control input");
                                            } else {
                                                comp->props.analog_switch.manual = true;
                                                comp->props.analog_switch.state = !comp->props.analog_switch.state;
                                                ui_set_status(ui, comp->props.analog_switch.state
                                                    ? "Analog switch CLOSED (manual - shift-click for automatic)"
                                                    : "Analog switch OPEN (manual - shift-click for automatic)");
                                            }
                                            is_switch = true;
                                            break;
                                        case COMP_SPST_SWITCH:
                                            comp->props.switch_spst.closed = !comp->props.switch_spst.closed;
                                            ui_set_status(ui, comp->props.switch_spst.closed ?
                                                "Switch CLOSED" : "Switch OPEN");
                                            is_switch = true;
                                            break;
                                        case COMP_SPDT_SWITCH:
                                            comp->props.switch_spdt.position = (comp->props.switch_spdt.position == 0) ? 1 : 0;
                                            ui_set_status(ui, comp->props.switch_spdt.position == 0 ?
                                                "Switch position A" : "Switch position B");
                                            is_switch = true;
                                            break;
                                        case COMP_PUSH_BUTTON:
                                            comp->props.push_button.pressed = !comp->props.push_button.pressed;
                                            ui_set_status(ui, comp->props.push_button.pressed ?
                                                "Button PRESSED" : "Button RELEASED");
                                            is_switch = true;
                                            break;
                                        default:
                                            break;
                                    }
                                    if (is_switch) {
                                        // Select the switch but don't start dragging
                                        comp->selected = true;
                                        input->selected_component = comp;
                                        break;  // Don't start drag, just toggle
                                    }
                                }

                                // Check if this component is in multi_selected array
                                bool in_multi_selection = false;
                                for (int i = 0; i < input->multi_selected_count; i++) {
                                    if (input->multi_selected[i] == comp) {
                                        in_multi_selection = true;
                                        break;
                                    }
                                }

                                comp->selected = true;
                                input->selected_component = comp;
                                // Auto-pause simulation when starting to drag
                                if (input->sim_running) {
                                    input->pending_ui_action = UI_ACTION_PAUSE;
                                    ui_set_status(ui, "Simulation paused - drag component to move");
                                }

                                if (in_multi_selection && input->multi_selected_count > 1) {
                                    // Start multi-drag: drag all selected components together
                                    input->is_multi_dragging = true;
                                    input->is_dragging = false;
                                    input->dragging_component = comp;  // Reference component
                                    input->multi_drag_ref_x = wx;
                                    input->multi_drag_ref_y = wy;
                                    // Store initial positions for all multi-selected components
                                    for (int i = 0; i < input->multi_selected_count; i++) {
                                        if (input->multi_selected[i]) {
                                            input->multi_drag_start_x[i] = input->multi_selected[i]->x;
                                            input->multi_drag_start_y[i] = input->multi_selected[i]->y;
                                        }
                                    }
                                } else {
                                    // Single-drag: clear multi-selection
                                    input->multi_selected_count = 0;
                                    input->is_multi_dragging = false;
                                    input->is_dragging = true;
                                    input->dragging_component = comp;
                                    input->drag_start_x = comp->x;
                                    input->drag_start_y = comp->y;
                                }
                            } else {
                                // Check for wire click
                                int wire_idx = find_wire_at(circuit, wx, wy, 8.0f);
                                if (wire_idx >= 0) {
                                    // Double-click: split wire at click point
                                    if (event->button.clicks >= 2 && !input->sim_running) {
                                        Wire *wire = &circuit->wires[wire_idx];
                                        int new_node = circuit_split_wire_at(circuit, wire, wx, wy);
                                        if (new_node >= 0) {
                                            ui_set_status(ui, "Wire split - new junction created");
                                            input->selected_wire_idx = -1;  // Clear selection
                                        }
                                        break;
                                    }

                                    clear_selection(input, circuit);

                                    input->selected_wire_idx = wire_idx;
                                    circuit->wires[wire_idx].selected = true;
                                    input->selected_net_id = net_of_wire(circuit, wire_idx, wx, wy);
                                    ui_set_status(ui, "Wire selected - Delete to remove, double-click to split");
                                } else {
                                    clear_selection(input, circuit);

                                    // Start box selection
                                    input->box_selecting = true;
                                    input->box_start_x = wx;
                                    input->box_start_y = wy;
                                    input->box_end_x = wx;
                                    input->box_end_y = wy;
                                }
                            }
                        }
                        break;
                    }

                    case TOOL_COMPONENT: {
                        // Allow placing components while simulation is running - will reset sim
                        if (input->placing_component != COMP_NONE) {
                            float snapped_x = snap_to_grid(wx);
                            float snapped_y = snap_to_grid(wy);

                            // Check for existing nodes near terminals before placing
                            Component *temp = component_create(input->placing_component, snapped_x, snapped_y);
                            if (temp) {
                                // Apply placing rotation
                                temp->rotation = input->placing_rotation;
                                if (input->placing_part >= 0) component_apply_part_idx(temp, input->placing_part);

                                // Find existing nodes near each terminal before adding component
                                int existing_nodes[8] = {0};
                                for (int i = 0; i < temp->num_terminals && i < 8; i++) {
                                    float tx, ty;
                                    component_get_terminal_pos(temp, i, &tx, &ty);
                                    Node *existing = circuit_find_node_at(circuit, tx, ty, 10);
                                    existing_nodes[i] = existing ? existing->id : 0;
                                }

                                // Now add the component (this creates new nodes for terminals)
                                circuit_add_component(circuit, temp);

                                // Auto-wire: connect to existing nodes at terminal positions
                                for (int i = 0; i < temp->num_terminals && i < 8; i++) {
                                    if (existing_nodes[i] > 0 && temp->node_ids[i] != existing_nodes[i]) {
                                        // Create wire between new terminal node and existing node
                                        circuit_add_wire(circuit, temp->node_ids[i], existing_nodes[i]);
                                    }
                                }

                                // Push undo action for component placement
                                circuit_push_undo(circuit, UNDO_ADD_COMPONENT, temp->id, NULL, 0, 0);

                                // If simulation was running, reset it
                                if (input->sim_running) {
                                    input->pending_ui_action = UI_ACTION_RESET;
                                    ui_set_status(ui, "Component placed - simulation reset");
                                } else {
                                    ui_set_status(ui, "Component placed (Ctrl+Z to undo)");
                                }
                            }
                        }
                        break;
                    }

                    case TOOL_WIRE: {
                        // Don't allow drawing wires while simulation running
                        if (input->sim_running) break;
                        float snapped_x = snap_to_grid(wx);
                        float snapped_y = snap_to_grid(wy);

                        if (!input->drawing_wire) {
                            // Start wire
                            int node_id = circuit_find_or_create_node(circuit, snapped_x, snapped_y, 10);
                            input->wire_start_node = node_id;
                            input->drawing_wire = true;
                            input->wire_preview_x = snapped_x;
                            input->wire_preview_y = snapped_y;
                        } else {
                            // End wire
                            int end_node_id = circuit_find_or_create_node(circuit, snapped_x, snapped_y, 10);
                            if (end_node_id != input->wire_start_node) {
                                int wire_id = circuit_add_wire(circuit, input->wire_start_node, end_node_id);
                                if (wire_id >= 0) {
                                    circuit_push_undo(circuit, UNDO_ADD_WIRE, wire_id, NULL,
                                                      input->wire_start_node, end_node_id);
                                }
                                ui_set_status(ui, "Wire connected (Ctrl+Z to undo)");
                            }
                            input->drawing_wire = false;
                        }
                        break;
                    }

                    case TOOL_DELETE: {
                        // Don't allow deletion while simulation running
                        if (input->sim_running) {
                            ui_set_status(ui, "Stop simulation to delete components");
                            break;
                        }
                        // Delete component
                        Component *comp = circuit_find_component_at(circuit, wx, wy);
                        if (comp) {
                            clear_selection(input, circuit);
                            circuit_delete_component(circuit, comp->id);
                            ui_set_status(ui, "Component deleted (Ctrl+Z to undo)");
                            break;
                        }

                        // Delete wire
                        Wire *wire = circuit_find_wire_at(circuit, wx, wy, 5);
                        if (wire) {
                            clear_selection(input, circuit);
                            circuit_delete_wire(circuit, wire->id);
                            ui_set_status(ui, "Wire deleted (Ctrl+Z to undo)");
                        }
                        break;
                    }

                    case TOOL_NET: {
                        const int id = net_at(circuit, render, wx, wy);
                        const Node *node = id ? circuit_get_node(circuit, id) : NULL;
                        clear_selection(input, circuit);
                        if (!node) { ui_set_status(ui, "Click a pin or a wire to name its net"); break; }
                        input->selected_net_id = id;
                        input_start_property_edit(input, PROP_NET_NAME, node->name);
                        ui_set_status(ui, "Type a name, then press Enter");
                        break;
                    }

                    case TOOL_PROBE: {
                        // Clicking an existing probe with the probe tool removes it (toggle),
                        // so a mis-placed probe does not need a tool change to clean up.
                        {
                            int hit = circuit_probe_at(circuit, wx, wy);
                            if (hit >= 0) {
                                clear_selection(input, circuit);
                                circuit_delete_probe(circuit, circuit->probes[hit].id);
                                ui_set_status(ui, "Probe removed (probe tool toggles; Select tool + Delete also works)");
                                break;
                            }
                        }
                        // First check component terminals using dynamic positions
                        // This is more accurate than stored node positions for subcircuits
                        int best_node_id = -1;
                        float best_dist = 25.0f;  // threshold
                        float best_tx = 0, best_ty = 0;

                        for (int c = 0; c < circuit->num_components; c++) {
                            Component *comp = circuit->components[c];
                            for (int t = 0; t < comp->num_terminals; t++) {
                                float tx, ty;
                                component_get_terminal_pos(comp, t, &tx, &ty);
                                float dx = tx - wx;
                                float dy = ty - wy;
                                float dist = sqrt(dx*dx + dy*dy);
                                if (dist < best_dist) {
                                    best_dist = dist;
                                    best_node_id = comp->node_ids[t];
                                    best_tx = tx;
                                    best_ty = ty;
                                }
                            }
                        }

                        if (best_node_id >= 0) {
                            {   /* recorded, so Ctrl+Z takes it off again */
                                int pid = circuit_add_probe(circuit, best_node_id, best_tx, best_ty);
                                if (pid > 0) circuit_push_probe_undo(circuit, pid);
                            }
                            ui_set_status(ui, "Probe placed");
                        } else {
                            // Fallback to stored node positions for wire junctions
                            Node *node = circuit_find_node_at(circuit, wx, wy, 25);
                            if (node) {
                                {
                                    int pid = circuit_add_probe(circuit, node->id, node->x, node->y);
                                    if (pid > 0) circuit_push_probe_undo(circuit, pid);
                                }
                                ui_set_status(ui, "Probe placed");
                            } else {
                                ui_set_status(ui, "Click on a node or wire junction to place probe");
                            }
                        }
                        break;
                    }
                }
            } else if (event->button.button == SDL_BUTTON_MIDDLE) {
                input->middle.down = true;   /* the classic way; the Pan tool is the other one */
                input->middle.start_x = x;
                input->middle.start_y = y;
                if (ui && point_in_scope_screen(ui, x, y)) {
                    input->scope_panning = true;     // pan the scope, not the canvas
                } else {
                    input->is_panning = true;
                }
            } else if (event->button.button == SDL_BUTTON_RIGHT) {
                // Check if right-click is on a subcircuit palette item (to edit)
                int action = ui_handle_right_click(ui, x, y);
                if (action != UI_ACTION_NONE) {
                    // Right-click triggered an action (e.g., edit subcircuit)
                    return true;
                }
                // Otherwise, cancel current action
                input_cancel_action(input);
            }

            return true;
        }

        case SDL_MOUSEBUTTONUP: {
            int button = event->button.button;
            if (ui && ui->scope_knob_active >= 0 && button == SDL_BUTTON_LEFT) {
                ui->scope_knob_active = -1;
                return true;
            }
            if (button == SDL_BUTTON_LEFT) {
                if (input->current_tool == TOOL_PAN) input->is_panning = false;
                // Auto-wire when dropping a component near other terminals
                if (input->is_dragging && input->dragging_component) {
                    Component *comp = input->dragging_component;
                    for (int i = 0; i < comp->num_terminals && i < 8; i++) {
                        float tx, ty;
                        component_get_terminal_pos(comp, i, &tx, &ty);

                        // Find existing nodes near this terminal (excluding component's own nodes)
                        for (int j = 0; j < circuit->num_nodes; j++) {
                            Node *existing = &circuit->nodes[j];
                            if (existing->id == comp->node_ids[i]) continue;

                            float dx = existing->x - tx;
                            float dy = existing->y - ty;
                            if (sqrt(dx*dx + dy*dy) <= 10) {
                                // Check if wire already exists
                                bool wire_exists = false;
                                for (int k = 0; k < circuit->num_wires; k++) {
                                    Wire *w = &circuit->wires[k];
                                    if ((w->start_node_id == comp->node_ids[i] && w->end_node_id == existing->id) ||
                                        (w->start_node_id == existing->id && w->end_node_id == comp->node_ids[i])) {
                                        wire_exists = true;
                                        break;
                                    }
                                }
                                if (!wire_exists) {
                                    circuit_add_wire(circuit, comp->node_ids[i], existing->id);
                                }
                            }
                        }
                    }
                }

                // Finalize probe dragging - connect to nearest node
                if (input->dragging_probe_idx >= 0 && input->dragging_probe_idx < circuit->num_probes) {
                    Probe *probe = &circuit->probes[input->dragging_probe_idx];

                    // Find nearest node to probe position
                    Node *nearest = circuit_find_node_at(circuit, probe->x, probe->y, 30);
                    if (nearest) {
                        // Snap probe to node and update connection
                        probe->x = nearest->x;
                        probe->y = nearest->y;
                        probe->node_id = nearest->id;
                        ui_set_status(ui, "Probe connected to node");
                    } else {
                        ui_set_status(ui, "Probe not near any node - voltage reading may be incorrect");
                    }
                    input->dragging_probe_idx = -1;
                }

                // Complete box selection
                if (input->box_selecting) {
                    input->box_selecting = false;

                    // Calculate box bounds (handle any drag direction)
                    float min_x = fminf(input->box_start_x, input->box_end_x);
                    float max_x = fmaxf(input->box_start_x, input->box_end_x);
                    float min_y = fminf(input->box_start_y, input->box_end_y);
                    float max_y = fmaxf(input->box_start_y, input->box_end_y);

                    // Only select if box is at least 5 pixels in size
                    if (max_x - min_x > 5 || max_y - min_y > 5) {
                        input->multi_selected_count = 0;
                        int wire_selected_count = 0;

                        // Find components within box
                        for (int i = 0; i < circuit->num_components; i++) {
                            Component *comp = circuit->components[i];
                            // Check if component center is within box
                            if (comp->x >= min_x && comp->x <= max_x &&
                                comp->y >= min_y && comp->y <= max_y) {
                                comp->selected = true;
                                input->multi_selected[input->multi_selected_count++] = comp;
                            }
                        }

                        // Find wires within or intersecting box
                        for (int i = 0; i < circuit->num_wires; i++) {
                            Wire *wire = &circuit->wires[i];
                            Node *n1 = circuit_get_node(circuit, wire->start_node_id);
                            Node *n2 = circuit_get_node(circuit, wire->end_node_id);
                            if (!n1 || !n2) continue;

                            // Check if either endpoint is within box, or if wire crosses box
                            bool n1_in = (n1->x >= min_x && n1->x <= max_x && n1->y >= min_y && n1->y <= max_y);
                            bool n2_in = (n2->x >= min_x && n2->x <= max_x && n2->y >= min_y && n2->y <= max_y);

                            if (n1_in || n2_in) {
                                wire->selected = true;
                                wire_selected_count++;
                            }
                        }

                        // Select by contact point. The handle can extend beyond the box.
                        int probes = 0;
                        for (int i = 0; i < circuit->num_probes; i++) {
                            Probe *p = &circuit->probes[i];
                            p->selected = p->x >= min_x && p->x <= max_x &&
                                          p->y >= min_y && p->y <= max_y;
                            if (p->selected) probes++;
                        }
                        if (input->multi_selected_count || wire_selected_count || probes) {
                            char msg[128];
                            snprintf(msg, sizeof msg, "Selected %d parts, %d wires, %d probes",
                                     input->multi_selected_count, wire_selected_count, probes);
                            ui_set_status(ui, msg);
                        }
                    }
                }

                // Push undo for component move if the position changed
                if (input->is_dragging && input->dragging_component) {
                    Component *moved = input->dragging_component;
                    if (moved->x != input->drag_start_x || moved->y != input->drag_start_y) {
                        circuit_push_undo(circuit, UNDO_MOVE_COMPONENT, moved->id, NULL,
                                         input->drag_start_x, input->drag_start_y);
                    }
                }

                // Multi-drag completion: push undo for all moved components
                if (input->is_multi_dragging && input->multi_selected_count > 0) {
                    /* dragging a selection is one act, so one press puts it all back */
                    circuit_undo_batch_begin(circuit);
                    for (int i = 0; i < input->multi_selected_count; i++) {
                        Component *comp = input->multi_selected[i];
                        if (comp && (comp->x != input->multi_drag_start_x[i] ||
                                     comp->y != input->multi_drag_start_y[i])) {
                            circuit_push_undo(circuit, UNDO_MOVE_COMPONENT, comp->id, NULL,
                                             input->multi_drag_start_x[i], input->multi_drag_start_y[i]);
                        }
                    }
                    circuit_undo_batch_end(circuit);
                }

                input->left.down = false;
                input->is_dragging = false;
                input->is_multi_dragging = false;
                input->dragging_component = NULL;
            } else if (button == SDL_BUTTON_MIDDLE) {
                input->middle.down = false;
                input->is_panning = false;
                input->scope_panning = false;
            }

            // Check if button up is from popup scope window
            bool is_popup_up = ui && ui->scope_popped_out &&
                               event->button.windowID == ui->scope_popup_window_id;
            ScopeCoordsBackup backup_up = {0};
            if (is_popup_up) {
                backup_up = ui_setup_popup_scope_coords(ui);
            }
            ui_handle_click(ui, event->button.x, event->button.y, false);
            if (is_popup_up) {
                ui_restore_popup_scope_coords(ui, &backup_up);
            }
            return true;
        }

        case SDL_MOUSEMOTION: {
            int x = event->motion.x;
            int y = event->motion.y;
            input->mouse_x = x;
            input->mouse_y = y;

            // Check if motion is from popup scope window
            bool is_popup_motion = ui && ui->scope_popped_out &&
                                   event->motion.windowID == ui->scope_popup_window_id;
            ScopeCoordsBackup backup_motion = {0};
            if (is_popup_motion) {
                backup_motion = ui_setup_popup_scope_coords(ui);
            }
            if (is_popup_motion && ui->scope_knob_active >= 0) {
                int act = ui_scope_knob_drag_xy(ui, ui->scope_knob_active,
                                                x - ui->scope_knob_last_x, y - ui->scope_knob_last_y);
                ui->scope_knob_last_x = x;
                ui->scope_knob_last_y = y;
                if (act) input->pending_ui_action = act;
                ui_restore_popup_scope_coords(ui, &backup_motion);
                return true;
            }
            if (is_popup_motion) ui->scope_knob_hover = ui_scope_knob_at(ui, x, y);
            ui_handle_motion(ui, x, y, is_popup_motion);
            if (is_popup_motion) {
                ui_restore_popup_scope_coords(ui, &backup_motion);
                return true;  // Consume popup window motion events
            }

            // Scope pan (middle-drag over the scope): horizontal moves the trigger position
            // (time window), vertical shifts every enabled channel's offset
            if (input->scope_panning && ui) {
                int dx = x - input->middle.start_x;
                int dy = y - input->middle.start_y;
                if (ui->scope_rect.w > 0) {
                    ui->trigger_position += (double)dx / ui->scope_rect.w;
                    ui->trigger_position = CLAMP(ui->trigger_position, 0.0, 1.0);
                }
                if (ui->scope_rect.h > 0 && ui->scope_volt_div > 0) {
                    double scale = (ui->scope_rect.h / 8.0) / ui->scope_volt_div;   // px per volt
                    for (int ch = 0; ch < ui->scope_num_channels && ch < MAX_PROBES; ch++)
                        if (ui->scope_channels[ch].enabled) ui->scope_channels[ch].offset -= dy / scale;
                }
                ui->scope_capture_valid = false;
                input->middle.start_x = x;
                input->middle.start_y = y;
                return true;
            }

            // Panning
            if (input->is_panning) {
                int dx = x - input->middle.start_x;
                int dy = y - input->middle.start_y;
                render_pan(render, dx, dy);
                input->middle.start_x = x;
                input->middle.start_y = y;
                return true;
            }

            // Check if in canvas area (use dynamic canvas bounds)
            if (x < render->canvas_rect.x || x >= render->canvas_rect.x + render->canvas_rect.w ||
                y < render->canvas_rect.y || y >= render->canvas_rect.y + render->canvas_rect.h ||
                (ui && x >= ui->scope_rect.x - 6 && x < ui->scope_rect.x + ui->scope_rect.w &&
                 y >= ui->scope_rect.y - 6 && y < ui->scope_rect.y + ui->scope_rect.h + 100)) {
                return false;
            }

            float wx, wy;
            render_screen_to_world(render, x - render->canvas_rect.x, y - render->canvas_rect.y, &wx, &wy);

            // Dragging component (single)
            if (input->is_dragging && input->dragging_component) {
                float snapped_x = snap_to_grid(wx);
                float snapped_y = snap_to_grid(wy);
                input->dragging_component->x = snapped_x;
                input->dragging_component->y = snapped_y;
                circuit_update_component_nodes(circuit, input->dragging_component);
                return true;
            }

            // Multi-drag: move all selected components together
            if (input->is_multi_dragging && input->multi_selected_count > 0) {
                // Calculate offset from reference point (snap the offset)
                float offset_x = snap_to_grid(wx) - snap_to_grid(input->multi_drag_ref_x);
                float offset_y = snap_to_grid(wy) - snap_to_grid(input->multi_drag_ref_y);

                // Apply offset to all multi-selected components
                for (int i = 0; i < input->multi_selected_count; i++) {
                    Component *comp = input->multi_selected[i];
                    if (comp) {
                        comp->x = snap_to_grid(input->multi_drag_start_x[i] + offset_x);
                        comp->y = snap_to_grid(input->multi_drag_start_y[i] + offset_y);
                        circuit_update_component_nodes(circuit, comp);
                    }
                }
                return true;
            }

            // Dragging probe - snap to nearby nodes
            if (input->dragging_probe_idx >= 0 && input->dragging_probe_idx < circuit->num_probes) {
                Probe *probe = &circuit->probes[input->dragging_probe_idx];

                // Find nearest component terminal within snap distance
                int best_node_id = -1;
                float best_dist = 30.0f;  // Snap threshold in world units
                float best_tx = wx, best_ty = wy;

                for (int c = 0; c < circuit->num_components; c++) {
                    Component *comp = circuit->components[c];
                    for (int t = 0; t < comp->num_terminals; t++) {
                        float tx, ty;
                        component_get_terminal_pos(comp, t, &tx, &ty);
                        float dx = tx - wx;
                        float dy = ty - wy;
                        float dist = sqrt(dx*dx + dy*dy);
                        if (dist < best_dist) {
                            best_dist = dist;
                            best_node_id = comp->node_ids[t];
                            best_tx = tx;
                            best_ty = ty;
                        }
                    }
                }

                // Fallback: check wire junction nodes if no terminal found
                if (best_node_id < 0) {
                    Node *node = circuit_find_node_at(circuit, wx, wy, 30);
                    if (node) {
                        best_node_id = node->id;
                        best_tx = node->x;
                        best_ty = node->y;
                    }
                }

                // Snap to node if found, otherwise follow mouse
                if (best_node_id >= 0) {
                    probe->x = best_tx;
                    probe->y = best_ty;
                    probe->node_id = best_node_id;
                } else {
                    probe->x = wx;
                    probe->y = wy;
                }
                return true;
            }

            // Wire preview
            if (input->drawing_wire) {
                input->wire_preview_x = snap_to_grid(wx);
                input->wire_preview_y = snap_to_grid(wy);
                return true;
            }

            // Box selection
            if (input->box_selecting) {
                input->box_end_x = wx;
                input->box_end_y = wy;
                return true;
            }

            // Highlight on hover
            if (input->current_tool == TOOL_SELECT) {
                for (int i = 0; i < circuit->num_components; i++) {
                    circuit->components[i]->highlighted =
                        component_contains_point(circuit->components[i], wx, wy);
                }
            }

            return true;
        }

        case SDL_MOUSEWHEEL: {
            int x = input->mouse_x;
            int y = input->mouse_y;

            if (ui && ui_study_scroll(ui, x, y, event->wheel.y, (SDL_GetModState() & KMOD_SHIFT) != 0)) return true;
            if (ui && ui_window_covers(ui, x, y)) return true;

            // Wheel over the scope screen: zoom time/div (Shift+wheel: V/div). Zooming in
            // manually releases sweep tracking so the user's choice sticks.
            if (ui && point_in_scope_screen(ui, x, y)) {
                bool shift = (SDL_GetModState() & KMOD_SHIFT) != 0;
                /* Wheel is volts/div, shift-wheel is time/div. The vertical scale is the one
                   a hand reaches for most, and the wheel is the nearest thing to a knob. */
                if (!shift) {
                    input->pending_ui_action = (event->wheel.y > 0) ? UI_ACTION_SCOPE_VOLT_DOWN : UI_ACTION_SCOPE_VOLT_UP;
                } else {
                    input->pending_ui_action = (event->wheel.y > 0) ? UI_ACTION_SCOPE_TIME_DOWN : UI_ACTION_SCOPE_TIME_UP;
                    ui->scope_track_sweep = false;
                }
                return true;
            }

            // Check if mouse is in palette area (left sidebar) - scroll palette
            if (ui_point_in_palette(ui, x, y)) {
                ui_palette_scroll(ui, event->wheel.y);
                return true;
            }

            // Check if mouse is in properties panel area - scroll properties
            if (ui_point_in_properties(ui, x, y)) {
                ui_properties_scroll(ui, event->wheel.y);
                return true;
            }

            // Check if mouse is in scope controls area - scroll scope controls
            if (ui_point_in_scope_controls(ui, x, y)) {
                ui_scope_controls_scroll(ui, event->wheel.y);
                return true;
            }

            // Check if mouse is in properties panel (right side, below scroll area)
            // and there's a selected component - adjust value with wheel
            if (x >= render->canvas_rect.x + render->canvas_rect.w && input->selected_component) {
                Component *c = input->selected_component;
                double factor = event->wheel.y > 0 ? 1.05 : 0.95;  // 5% per tick
                if (input->shift_down) factor = event->wheel.y > 0 ? 1.2 : 0.8;  // 20% with shift

                // Adjust primary value based on component type
                switch (c->type) {
                    case COMP_DC_VOLTAGE:
                        c->props.dc_voltage.voltage *= factor;
                        break;
                    case COMP_AC_VOLTAGE:
                        c->props.ac_voltage.amplitude *= factor;
                        break;
                    case COMP_DC_CURRENT:
                        c->props.dc_current.current *= factor;
                        break;
                    case COMP_RESISTOR:
                        c->props.resistor.resistance *= factor;
                        if (c->props.resistor.resistance < 0.1) c->props.resistor.resistance = 0.1;
                        break;
                    case COMP_CAPACITOR:
                        c->props.capacitor.capacitance *= factor;
                        if (c->props.capacitor.capacitance < 1e-15) c->props.capacitor.capacitance = 1e-15;
                        break;
                    case COMP_INDUCTOR:
                        c->props.inductor.inductance *= factor;
                        if (c->props.inductor.inductance < 1e-12) c->props.inductor.inductance = 1e-12;
                        break;
                    case COMP_SQUARE_WAVE:
                        c->props.square_wave.amplitude *= factor;
                        break;
                    case COMP_TRIANGLE_WAVE:
                        c->props.triangle_wave.amplitude *= factor;
                        break;
                    case COMP_SAWTOOTH_WAVE:
                        c->props.sawtooth_wave.amplitude *= factor;
                        break;
                    case COMP_NOISE_SOURCE:
                        c->props.noise_source.amplitude *= factor;
                        break;
                    case COMP_LED_MATRIX:
                        // Cycle through LED colors (0-4: red, green, blue, yellow, white)
                        if (event->wheel.y > 0) {
                            c->props.led_matrix.color = (c->props.led_matrix.color + 1) % 5;
                        } else {
                            c->props.led_matrix.color = (c->props.led_matrix.color + 4) % 5;  // +4 = -1 mod 5
                        }
                        break;
                    default:
                        break;
                }
                ui_set_status(ui, "Value adjusted (Shift+wheel for larger steps)");
                return true;
            }

            if (x >= render->canvas_rect.x && x < render->canvas_rect.x + render->canvas_rect.w &&
                y >= render->canvas_rect.y && y < render->canvas_rect.y + render->canvas_rect.h) {
                float factor = event->wheel.y > 0 ? 1.1f : 0.9f;
                render_zoom(render, factor, x, y);
                return true;
            }
            break;
        }

        case SDL_KEYDOWN: {
            // Update modifier state first
            SDL_Keymod mod = SDL_GetModState();
            input->shift_down = (mod & KMOD_SHIFT) != 0;
            input->ctrl_down = (mod & KMOD_CTRL) != 0;
            input->alt_down = (mod & KMOD_ALT) != 0;

            // If spotlight is open, handle spotlight keys first
            if (ui && ui->show_spotlight) {
                SDL_Keycode key = event->key.keysym.sym;
                ComponentType selected = ui_spotlight_key(ui, key);
                if (selected != COMP_NONE) {
                    place_found(input, ui, selected);
                }
                return true;
            }

            // If subcircuit dialog is open, handle subcircuit dialog keys
            if (ui && ui->show_subcircuit_dialog) {
                SDL_Keycode key = event->key.keysym.sym;
                bool handled = ui_subcircuit_dialog_key(ui, key);
                if (handled && key == SDLK_RETURN) {
                    // User confirmed - trigger create subcircuit action
                    input->pending_ui_action = UI_ACTION_CREATE_SUBCIRCUIT;
                }
                return true;
            }

            // Left-panel filter box has focus
            if (ui && ui->palette_filter_active) {
                SDL_Keycode key = event->key.keysym.sym;
                if (key == SDLK_ESCAPE) { ui->palette_filter[0] = 0; ui->palette_filter_active = false; }
                else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) ui->palette_filter_active = false;
                else if (key == SDLK_BACKSPACE) { size_t n = strlen(ui->palette_filter); if (n) ui->palette_filter[n - 1] = 0; }
                return true;
            }

            // If editing a property, handle text editing keys
            if (input->editing_property) {
                SDL_Keycode key = event->key.keysym.sym;
                if (key == SDLK_ESCAPE) {
                    input_cancel_property_edit(input);
                } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
                    // Apply will be handled by app layer which has component access
                    input->pending_ui_action = 1000;  // Special action for property apply
                } else {
                    input_handle_text_key(input, key);
                }
                return true;
            }

            // Scope cursor keys (only while cursors are on and no text field has focus):
            //   Left/Right nudge the active cursor 1 px (Shift: 10 px, Ctrl: 0.1 px),
            //   Tab selects the other cursor, L toggles linked mode, Home brings both on screen.
            if (ui && ui->scope_cursor_mode && ui->scope_cursor_type > 0) {
                SDL_Keycode ck = event->key.keysym.sym;
                SDL_Keymod mods = SDL_GetModState();
                double w = ui->scope_rect.w > 0 ? ui->scope_rect.w : 1.0;
                double px = (mods & KMOD_SHIFT) ? 10.0 : (mods & KMOD_CTRL) ? 0.1 : 1.0;
                double step = px / w;
                if (ck == SDLK_LEFT || ck == SDLK_RIGHT) {
                    double d = (ck == SDLK_LEFT) ? -step : step;
                    double *c = (ui->scope_cursor_active == 2) ? &ui->cursor2_time : &ui->cursor1_time;
                    *c = CLAMP(*c + d, 0.0, 1.0);
                    if (ui->scope_cursor_linked && ui->scope_cursor_active == 1)
                        ui->cursor2_time = CLAMP(ui->cursor2_time + d, 0.0, 1.0);
                    return true;
                }
                if (ck == SDLK_UP || ck == SDLK_DOWN) {
                    if (ui->scope_cursor_type == 2) {
                        double h = ui->scope_rect.h > 0 ? ui->scope_rect.h : 1.0;
                        double d = ((ck == SDLK_UP) ? -px : px) / h;
                        double *c = (ui->scope_cursor_active == 2) ? &ui->cursor2_volt : &ui->cursor1_volt;
                        *c = CLAMP(*c + d, 0.0, 1.0);
                        return true;
                    }
                }
                if (ck == SDLK_TAB) { ui->scope_cursor_active = (ui->scope_cursor_active == 1) ? 2 : 1; return true; }
                if (ck >= SDLK_1 && ck <= SDLK_8) {
                    // Bind the active cursor to channel N (1-8); 0 restores the default (trigger channel)
                    int chn = ck - SDLK_1;
                    if (chn < ui->scope_num_channels) {
                        if (ui->scope_cursor_active == 2) ui->cursor_b_channel = chn; else ui->cursor_a_channel = chn;
                    }
                    return true;
                }
                if (ck == SDLK_0) { ui->cursor_a_channel = -1; ui->cursor_b_channel = -1; return true; }
                if (ck == SDLK_l && !(mods & KMOD_CTRL)) { ui->scope_cursor_linked = !ui->scope_cursor_linked; return true; }
                if (ck == SDLK_HOME) { ui->cursor1_time = 0.25; ui->cursor2_time = 0.75; ui->cursor1_volt = 0.35; ui->cursor2_volt = 0.65; return true; }
            }

            // Handle Ctrl+K to open spotlight search
            if (event->key.keysym.sym == SDLK_SLASH && ui && !input->editing_property && !ui->show_spotlight && !ui->palette_filter_active) {
                ui->palette_filter_active = true;      // '/' : type-to-filter in the left panel
                ui->palette_filter[0] = 0;
                return true;
            }
            if (ui && (event->key.keysym.sym == SDLK_F3 || event->key.keysym.sym == SDLK_F4)) {   // screen brightness
                ui_set_brightness(ui, ui->brightness + (event->key.keysym.sym == SDLK_F4 ? 0.05f : -0.05f));
                return true;
            }
            if (((event->key.keysym.sym == SDLK_k) || (event->key.keysym.sym == SDLK_SPACE)) && (SDL_GetModState() & KMOD_CTRL) && ui) {
                ui_spotlight_open(ui);
                return true;
            }

            /* Ctrl+B: the schematic view, which is a thing you flip back and forth while deciding
               what a figure should look like. On the modifier rather than a bare B because the
               bare letters are the tool keys, and a view is not a tool. */
            if (event->key.keysym.sym == SDLK_b && (SDL_GetModState() & KMOD_CTRL) && ui) {
                g_draw_style = (g_draw_style == STYLE_SCHEMATIC) ? STYLE_SYNTHWAVE : STYLE_SCHEMATIC;
                ui_set_status(ui, g_draw_style == STYLE_SCHEMATIC
                              ? "Schematic view: black on white, for printing and sharing"
                              : "Synthwave view");
                return true;
            }

            // Handle Ctrl+G to open subcircuit creation dialog
            if (event->key.keysym.sym == SDLK_g && (SDL_GetModState() & KMOD_CTRL) && ui && circuit) {
                // Count selected components and detect COMP_PIN markers
                int num_selected = 0;
                int detected_pins = 0;
                char detected_names[16][16] = {{0}};

                for (int i = 0; i < circuit->num_components; i++) {
                    if (circuit->components[i] && circuit->components[i]->selected) {
                        num_selected++;

                        // Check if this is a COMP_PIN marker
                        if (circuit->components[i]->type == COMP_PIN && detected_pins < 16) {
                            int pin_num = circuit->components[i]->props.pin.pin_number;
                            // Use pin_number as index (1-based, so subtract 1)
                            int idx = (pin_num > 0 && pin_num <= 16) ? pin_num - 1 : detected_pins;

                            // Copy pin name if available
                            if (circuit->components[i]->props.pin.pin_name[0] != '\0') {
                                strncpy(detected_names[idx], circuit->components[i]->props.pin.pin_name, 15);
                                detected_names[idx][15] = '\0';
                            } else {
                                snprintf(detected_names[idx], 16, "P%d", pin_num);
                            }
                            detected_pins++;
                        }
                    }
                }
                if (num_selected > 0) {
                    ui_subcircuit_dialog_open(ui, num_selected, detected_pins, detected_names);
                }
                return true;
            }

            // Close panels on ESC
            if (event->key.keysym.sym == SDLK_ESCAPE && ui_subcircuit_view_open(ui)) {
                ui_close_subcircuit_view(ui);
                return true;
            }
            if (event->key.keysym.sym == SDLK_ESCAPE && ui) {
                if (ui->update_countdown_active) {   /* stop an auto-update that is about to run */
                    ui->update_countdown_active = false;
                    input->pending_ui_action = UI_ACTION_DEFER_UPDATE;
                    return true;
                }
                if (ui->show_study) {
                    ui->show_study = false;
                    return true;
                }
                if (ui->show_bode_plot) {
                    ui->show_bode_plot = false;
                    return true;
                }
                if (ui->show_monte_carlo_panel) {
                    ui->show_monte_carlo_panel = false;
                    return true;
                }
            }

            input_handle_key(input, event->key.keysym.sym, circuit, render);
            /* If that was an undo or a redo that put a whole circuit back, the scope is still
               set up for the one it replaced. */
            undo_settle_scope(circuit, ui);

            return true;
        }

        case SDL_TEXTINPUT: {
            if (!ui) break;  // Safety check
            // Handle subcircuit dialog text input
            if (ui->show_subcircuit_dialog) {
                ui_subcircuit_dialog_text_input(ui, event->text.text);
                return true;
            }
            // Handle spotlight text input
            if (ui->show_spotlight) {
                ui_spotlight_text_input(ui, event->text.text);
                return true;
            }
            // Left-panel filter box
            if (ui->palette_filter_active) {
                size_t n = strlen(ui->palette_filter);
                const char *t = event->text.text;
                while (*t && n < sizeof ui->palette_filter - 1) ui->palette_filter[n++] = *t++;
                ui->palette_filter[n] = 0;
                return true;
            }
            if (input->editing_property) {
                input_handle_text_input(input, event->text.text);
                return true;
            }
            break;
        }

        case SDL_KEYUP: {
            SDL_Keymod mod = SDL_GetModState();
            input->shift_down = (mod & KMOD_SHIFT) != 0;
            input->ctrl_down = (mod & KMOD_CTRL) != 0;
            input->alt_down = (mod & KMOD_ALT) != 0;

            return true;
        }
    }

    return false;
}

void input_handle_key(InputState *input, SDL_Keycode key,
                      Circuit *circuit, RenderContext *render) {
    bool ctrl = input->ctrl_down;
    bool shift = input->shift_down;

    switch (key) {
        case SDLK_F2:
            render->show_values = !render->show_values;   // component value labels on the canvas
            break;

        case SDLK_ESCAPE:
            clear_selection(input, circuit);
            input_set_tool(input, TOOL_SELECT);
            break;

        case SDLK_DELETE:
        case SDLK_BACKSPACE:
            input_delete_selected(input, circuit);
            break;

        case SDLK_r:
            if (ctrl) {
                // Ctrl+R: Rotate selected component or component being placed
                if (input->placing_component != COMP_NONE) {
                    // Rotate component being placed (before clicking)
                    input->placing_rotation = (input->placing_rotation + 90) % 360;
                } else if (input->selected_component) {
                    circuit_push_edit_undo(circuit, input->selected_component);
                    component_rotate(input->selected_component);
                    circuit_update_component_nodes(circuit, input->selected_component);
                }
            } else {
                // R: Add resistor
                input_start_placing(input, COMP_RESISTOR);
            }
            break;

        case SDLK_l:
            if (!ctrl) {
                // L: Add inductor
                input_start_placing(input, COMP_INDUCTOR);
            }
            break;

        case SDLK_d:
            if (ctrl) {
                input_duplicate(input, circuit);
            } else {
                // D: Add diode
                input_start_placing(input, COMP_DIODE);
            }
            break;

        case SDLK_g:
            // G: Add ground
            if (!ctrl) {
                input_start_placing(input, COMP_GROUND);
            }
            break;

        case SDLK_i:
            // I: Toggle current flow animation
            if (!ctrl) {
                input->pending_ui_action = UI_ACTION_FLOW_TOGGLE;
            }
            break;

        case SDLK_p:
            // P: Probe tool
            if (!ctrl) {
                input_set_tool(input, TOOL_PROBE);
            }
            break;

        case SDLK_w:
            // Wire tool
            if (!ctrl) {
                input_set_tool(input, TOOL_WIRE);
            }
            break;

        case SDLK_s:
            if (ctrl) {
                // Ctrl+S: Save circuit
                input->pending_ui_action = UI_ACTION_SAVE;
            } else {
                // S: Select tool
                input_set_tool(input, TOOL_SELECT);
            }
            break;

        /* Four shortcuts the program has been promising and not keeping.
         *
         * Ctrl+O and Ctrl+N are in the guide's shortcut table; F12 is on the Scr button's own
         * tooltip; "." is the guide's single-step. None of them had a handler anywhere - the key
         * was pressed, nothing happened, and there was no way for a user to tell a broken feature
         * from a mistyped key. tools/key_wiring.py now fails the battery if a documented shortcut
         * has no handler, which is how these four were found. */
        case SDLK_o:
            if (ctrl) input->pending_ui_action = UI_ACTION_LOAD;      // Ctrl+O: open a circuit
            break;

        case SDLK_n:
            if (ctrl) input->pending_ui_action = UI_ACTION_CLEAR;     // Ctrl+N: new, i.e. clear
            else input_set_tool(input, TOOL_NET);                      // N: Net name tool
            break;

        case SDLK_F12:
            input->pending_ui_action = UI_ACTION_SCREENSHOT;
            break;

        /* ...and three more that the toolbar's own tooltips have been promising: Run is labelled
           (F5), Pause (F6) and Step (F10), and not one of them had a handler. F4 is the fourth of
           that set and is NOT added here: it is already the screen-brightness key, which is
           implemented and in the guide, so it is the Reset button's tooltip that was wrong. */
        case SDLK_F5:
            input->pending_ui_action = UI_ACTION_RUN;
            break;

        case SDLK_F6:
            input->pending_ui_action = UI_ACTION_PAUSE;
            break;

        case SDLK_F10:
            input->pending_ui_action = UI_ACTION_STEP;
            break;

        case SDLK_PERIOD:
            if (!ctrl) input->pending_ui_action = UI_ACTION_STEP;     // '.': one step
            break;

        case SDLK_c:
            if (ctrl) {
                input_copy(input, circuit);
            } else {
                // C: Add capacitor
                input_start_placing(input, COMP_CAPACITOR);
            }
            break;

        case SDLK_v:
            if (ctrl) {
                input_paste(input, circuit, render);
            } else if (input->shift_down) {
                // Shift+V: Add AC voltage source
                input_start_placing(input, COMP_AC_VOLTAGE);
            } else {
                // V: Add DC voltage source
                input_start_placing(input, COMP_DC_VOLTAGE);
            }
            break;

        case SDLK_x:
            if (ctrl) {
                input_cut(input, circuit);
            }
            break;

        case SDLK_a:
            if (ctrl && circuit) {
                clear_selection(input, circuit);
                circuit_select_all(circuit);
                for (int i = 0; i < circuit->num_components; i++)
                    input->multi_selected[input->multi_selected_count++] = circuit->components[i];
            }
            break;

        case SDLK_z:
        case SDLK_y:
            if (ctrl) {
                // Undo can replace every object referenced by the current selection.
                clear_selection(input, circuit);
                if (key == SDLK_y || shift) circuit_redo(circuit);
                else circuit_undo(circuit);
                circuit_deselect_all(circuit);
            }
            break;

        case SDLK_0:
            if (ctrl) {
                render_reset_view(render);
            }
            break;

        case SDLK_SPACE:
            // Operate the selected switch, otherwise run or pause
            switch (input->selected_component ? input->selected_component->type : COMP_NONE) {
                case COMP_SPST_SWITCH:
                    input->selected_component->props.switch_spst.closed =
                        !input->selected_component->props.switch_spst.closed;
                    break;
                case COMP_SPDT_SWITCH:
                    input->selected_component->props.switch_spdt.position =
                        (input->selected_component->props.switch_spdt.position == 0) ? 1 : 0;
                    break;
                case COMP_PUSH_BUTTON:
                    input->selected_component->props.push_button.pressed =
                        !input->selected_component->props.push_button.pressed;
                    break;
                default:
                    input->pending_ui_action = input->sim_running ? UI_ACTION_PAUSE : UI_ACTION_RUN;
                    break;
            }
            break;

        case SDLK_t:
            // T: Add SPST switch (toggle switch)
            if (!ctrl) {
                input_start_placing(input, COMP_SPST_SWITCH);
            }
            break;

        case SDLK_h:
            // H: Toggle thermal heatmap overlay
            if (!ctrl) {
                render->show_heatmap = !render->show_heatmap;
            }
            break;

        case SDLK_PLUS:
        case SDLK_EQUALS:
            if (ctrl) {
                render_zoom(render, 1.2f, render->canvas_rect.x + render->canvas_rect.w/2,
                           render->canvas_rect.y + render->canvas_rect.h/2);
            } else if (input->selected_component) {
                // Increase component value
                Component *c = input->selected_component;
                switch (c->type) {
                    case COMP_DC_VOLTAGE:
                        c->props.dc_voltage.voltage *= 1.1;
                        break;
                    case COMP_AC_VOLTAGE:
                        c->props.ac_voltage.amplitude *= 1.1;
                        break;
                    case COMP_DC_CURRENT:
                        c->props.dc_current.current *= 1.1;
                        break;
                    case COMP_RESISTOR:
                        c->props.resistor.resistance *= 1.1;
                        break;
                    case COMP_CAPACITOR:
                        c->props.capacitor.capacitance *= 1.1;
                        break;
                    case COMP_INDUCTOR:
                        c->props.inductor.inductance *= 1.1;
                        break;
                    case COMP_SQUARE_WAVE:
                        c->props.square_wave.amplitude *= 1.1;
                        break;
                    case COMP_TRIANGLE_WAVE:
                        c->props.triangle_wave.amplitude *= 1.1;
                        break;
                    case COMP_SAWTOOTH_WAVE:
                        c->props.sawtooth_wave.amplitude *= 1.1;
                        break;
                    case COMP_NOISE_SOURCE:
                        c->props.noise_source.amplitude *= 1.1;
                        break;
                    default:
                        break;
                }
            }
            break;

        case SDLK_MINUS:
            if (ctrl) {
                render_zoom(render, 0.8f, render->canvas_rect.x + render->canvas_rect.w/2,
                           render->canvas_rect.y + render->canvas_rect.h/2);
            } else if (input->selected_component) {
                // Decrease component value
                Component *c = input->selected_component;
                switch (c->type) {
                    case COMP_DC_VOLTAGE:
                        c->props.dc_voltage.voltage /= 1.1;
                        break;
                    case COMP_AC_VOLTAGE:
                        c->props.ac_voltage.amplitude /= 1.1;
                        break;
                    case COMP_DC_CURRENT:
                        c->props.dc_current.current /= 1.1;
                        break;
                    case COMP_RESISTOR:
                        c->props.resistor.resistance /= 1.1;
                        if (c->props.resistor.resistance < 0.1)
                            c->props.resistor.resistance = 0.1;
                        break;
                    case COMP_CAPACITOR:
                        c->props.capacitor.capacitance /= 1.1;
                        break;
                    case COMP_INDUCTOR:
                        c->props.inductor.inductance /= 1.1;
                        break;
                    case COMP_SQUARE_WAVE:
                        c->props.square_wave.amplitude /= 1.1;
                        if (c->props.square_wave.amplitude < 0.001)
                            c->props.square_wave.amplitude = 0.001;
                        break;
                    case COMP_TRIANGLE_WAVE:
                        c->props.triangle_wave.amplitude /= 1.1;
                        if (c->props.triangle_wave.amplitude < 0.001)
                            c->props.triangle_wave.amplitude = 0.001;
                        break;
                    case COMP_SAWTOOTH_WAVE:
                        c->props.sawtooth_wave.amplitude /= 1.1;
                        if (c->props.sawtooth_wave.amplitude < 0.001)
                            c->props.sawtooth_wave.amplitude = 0.001;
                        break;
                    case COMP_NOISE_SOURCE:
                        c->props.noise_source.amplitude /= 1.1;
                        if (c->props.noise_source.amplitude < 0.001)
                            c->props.noise_source.amplitude = 0.001;
                        break;
                    default:
                        break;
                }
            }
            break;

        case SDLK_f:
            // Adjust frequency for waveform sources
            if (input->selected_component) {
                Component *c = input->selected_component;
                double *freq = NULL;

                switch (c->type) {
                    case COMP_AC_VOLTAGE:
                        freq = &c->props.ac_voltage.frequency;
                        break;
                    case COMP_SQUARE_WAVE:
                        freq = &c->props.square_wave.frequency;
                        break;
                    case COMP_TRIANGLE_WAVE:
                        freq = &c->props.triangle_wave.frequency;
                        break;
                    case COMP_SAWTOOTH_WAVE:
                        freq = &c->props.sawtooth_wave.frequency;
                        break;
                    default:
                        break;
                }

                if (freq) {
                    if (input->shift_down) {
                        // Shift+F decreases frequency
                        *freq /= 1.2;
                        if (*freq < 0.1) *freq = 0.1;
                    } else {
                        // F increases frequency
                        *freq *= 1.2;
                        if (*freq > 100000000) *freq = 100000000;  // 100MHz max
                    }
                }
            }
            break;

        case SDLK_F1:
            // Toggle shortcuts dialog (handled by app)
            break;

        default:
            break;
    }
}

void input_set_tool(InputState *input, ToolType tool) {
    if (!input) return;

    input_cancel_action(input);
    input->current_tool = tool;
    input->placing_component = COMP_NONE;
}

void input_start_placing(InputState *input, ComponentType type) {
    if (!input) return;

    input_cancel_action(input);
    input->current_tool = TOOL_COMPONENT;
    input->placing_component = type;
    input->placing_part = -1;
    input->placing_rotation = 0;
}

void input_cancel_action(InputState *input) {
    if (!input) return;

    input->drawing_wire = false;
    input->is_dragging = false;
    input->is_multi_dragging = false;
    input->dragging_probe_idx = -1;
    input->dragging_component = NULL;
    input->box_selecting = false;
}

/* Let go of every pointer into the circuit.
   Anything that replaces the circuit wholesale - New, opening a file, loading a template - frees
   every component, and these are raw Component pointers into that array. Opening a file did not
   drop them at all: file_import_json calls circuit_clear, which frees every part, and
   input.selected_component went on pointing at one. ui_render_properties is handed that pointer
   every frame, so the freed part was read on the next one. New and the template load cleared
   selected_component by hand and left multi_selected[] behind, which is the same fault with a
   longer fuse - the next box-select or Ctrl+A would walk it.

   A property being typed goes too. It is applied to whichever part is selected when Enter is
   pressed, so an edit left half-typed across a load would land on a part of the new circuit. */
void input_forget_circuit(InputState *input) {
    if (!input) return;
    input_cancel_action(input);
    input->selected_component = NULL;
    input->selected_wire_idx = -1;
    memset(input->multi_selected, 0, sizeof input->multi_selected);
    input->multi_selected_count = 0;
    input->selected_probe_idx = -1;
    input->selected_net_id = 0;
    input->editing_property = false;
    input->input_buffer[0] = '\0';
}

void input_delete_selected(InputState *input, Circuit *circuit) {
    if (!input || !circuit) return;
    int parts = input->multi_selected_count;
    if (!parts && input->selected_component) input->multi_selected[parts++] = input->selected_component;
    int wires = 0, probes = 0;
    for (int i = 0; i < circuit->num_wires; i++) {
        if (i == input->selected_wire_idx) circuit->wires[i].selected = true;
        if (circuit->wires[i].selected) wires++;
    }
    for (int i = 0; i < circuit->num_probes; i++) {
        if (i == input->selected_probe_idx) circuit->probes[i].selected = true;
        if (circuit->probes[i].selected) probes++;
    }
    if (!parts && !wires && !probes) {
        circuit_name_net(circuit, input->selected_net_id, "");
        return;
    }

    // Deleting an entire template should undo exactly like Clear, including
    // named nets and probe connections that cannot be inferred from geometry.
    if (probes && parts == circuit->num_components && wires == circuit->num_wires &&
        probes == circuit->num_probes && circuit_push_snapshot_undo(circuit)) {
        input_forget_circuit(input);
        circuit_clear_after_snapshot(circuit);
        return;
    }

    // Record probes first so undo restores their terminals before the probes.
    // Removing in reverse order also keeps the unprocessed channel ids stable.
    circuit_undo_batch_begin(circuit);
    for (int i = circuit->num_probes - 1; i >= 0; i--) {
        Probe *p = &circuit->probes[i];
        if (p->selected) {
            p->selected = false;
            circuit_delete_probe(circuit, p->id);
        }
    }
    for (int i = 0; i < parts; i++) {
        Component *c = input->multi_selected[i];
        if (!c) continue;
        c->selected = false;
        circuit_delete_component(circuit, c->id);
    }
    for (int i = circuit->num_wires - 1; i >= 0; i--)
        if (circuit->wires[i].selected) circuit_delete_wire(circuit, circuit->wires[i].id);
    circuit_undo_batch_end(circuit);
    input_forget_circuit(input);
}

void input_copy(InputState *input, Circuit *circuit) {
    if (!input || !circuit || !input->selected_component) return;

    circuit_copy_component(circuit, input->selected_component);
}

void input_cut(InputState *input, Circuit *circuit) {
    if (!input || !circuit || !input->selected_component) return;

    circuit_cut_component(circuit, input->selected_component);
    clear_selection(input, circuit);
}

void input_paste(InputState *input, Circuit *circuit, RenderContext *render) {
    if (!input || !circuit || !circuit->clipboard) return;

    // Paste at current mouse position or center of canvas
    float wx, wy;
    if (input->mouse_x >= render->canvas_rect.x && input->mouse_x < render->canvas_rect.x + render->canvas_rect.w &&
        input->mouse_y >= render->canvas_rect.y && input->mouse_y < render->canvas_rect.y + render->canvas_rect.h) {
        render_screen_to_world(render,
            input->mouse_x - render->canvas_rect.x,
            input->mouse_y - render->canvas_rect.y,
            &wx, &wy);
    } else {
        render_screen_to_world(render, render->canvas_rect.w/2, render->canvas_rect.h/2, &wx, &wy);
    }

    float snapped_x = snap_to_grid(wx);
    float snapped_y = snap_to_grid(wy);

    Component *pasted = circuit_paste_component(circuit, snapped_x, snapped_y);
    if (pasted) {
        circuit_push_undo(circuit, UNDO_ADD_COMPONENT, pasted->id, NULL, 0, 0);
        clear_selection(input, circuit);
        pasted->selected = true;
        input->selected_component = pasted;
    }
}

void input_duplicate(InputState *input, Circuit *circuit) {
    if (!input || !circuit || !input->selected_component) return;

    Component *dup = circuit_duplicate_component(circuit, input->selected_component);
    if (dup) {
        circuit_push_undo(circuit, UNDO_ADD_COMPONENT, dup->id, NULL, 0, 0);
        clear_selection(input, circuit);
        dup->selected = true;
        input->selected_component = dup;
    }
}

void input_update_cursor(InputState *input) {
    // SDL cursor management would go here
    // For now, using default cursor
}

// Parse value with engineering notation (k, M, G, m, u/μ, n, p suffixes)
double parse_engineering_value(const char *str) {
    if (!str || !*str) return 0.0;

    char *endptr;
    double value = strtod(str, &endptr);

    // Skip whitespace
    while (*endptr == ' ') endptr++;

    // Parse suffix
    double multiplier = 1.0;
    switch (*endptr) {
        case 'T': case 't': multiplier = 1e12; break;
        case 'G': case 'g': multiplier = 1e9; break;
        case 'M': multiplier = 1e6; break;  // Keep M uppercase for Mega
        case 'k': case 'K': multiplier = 1e3; break;
        case 'm': multiplier = 1e-3; break;  // milli
        case 'u': case 'U': multiplier = 1e-6; break;  // micro (u for μ)
        case 'n': case 'N': multiplier = 1e-9; break;
        case 'p': case 'P': multiplier = 1e-12; break;
        case 'f': case 'F': multiplier = 1e-15; break;
        default: break;
    }

    return value * multiplier;
}

void input_start_property_edit(InputState *input, PropertyType prop, const char *initial_value) {
    if (!input) return;

    input->editing_property = true;
    input->editing_prop_type = prop;

    if (initial_value) {
        strncpy(input->input_buffer, initial_value, sizeof(input->input_buffer) - 1);
        input->input_buffer[sizeof(input->input_buffer) - 1] = '\0';
        input->input_len = strlen(input->input_buffer);
    } else {
        input->input_buffer[0] = '\0';
        input->input_len = 0;
    }
    input->input_cursor = input->input_len;

    // Start SDL text input
    SDL_StartTextInput();
}

void input_cancel_property_edit(InputState *input) {
    if (!input) return;

    input->editing_property = false;
    input->editing_prop_type = PROP_NONE;
    input->input_buffer[0] = '\0';
    input->input_len = 0;
    input->input_cursor = 0;

    SDL_StopTextInput();
}

/* Some rows in the properties panel are not typed into: clicking them flips a model, cycles a
   part number or turns a sweep on. Those are applied where they are clicked and never reach the
   text-apply switch below, so a test that types into every row would call them all broken. This
   is the list of them. It is a list, which means it can fall behind the panel - and when it does,
   --prop-test says so out loud rather than quietly passing. */
bool property_is_toggle(int prop_type) {
    switch (prop_type) {
        case PROP_BATT_CHEMISTRY:
        case PROP_IDEAL: case PROP_PART:
        case PROP_BJT_IDEAL: case PROP_MOS_IDEAL: case PROP_MOS_TYPE:
        case PROP_MOS_GATE_CAPS:
        case PROP_OPAMP_IDEAL: case PROP_OPAMP_R2R:
        case PROP_LED_COLOR: case PROP_LED_ARRAY_COLOR:
        case PROP_DISPLAY_COMMON: case PROP_DECODER_CODES: case PROP_DECODER_OUTPUTS:
        case PROP_RESET_FUSE: case PROP_SWITCH_AT_ZERO:
        case PROP_SWEEP_VOLTAGE_ENABLE: case PROP_SWEEP_VOLTAGE_MODE: case PROP_SWEEP_VOLTAGE_REPEAT:
        case PROP_SWEEP_AMP_ENABLE: case PROP_SWEEP_AMP_MODE: case PROP_SWEEP_AMP_REPEAT:
        case PROP_SWEEP_FREQ_ENABLE: case PROP_SWEEP_FREQ_MODE: case PROP_SWEEP_FREQ_REPEAT:
        case PROP_TEXT_BOLD: case PROP_TEXT_ITALIC: case PROP_TEXT_UNDERLINE: case PROP_TEXT_SIZE:
        case PROP_CIRCUIT_ACCURACY:
            return true;
        default:
            return false;
    }
}

bool input_apply_net_name(InputState *input, Circuit *circuit) {
    if (!input || !circuit || !input->editing_property) return false;
    const Node *node = circuit_get_node(circuit, input->selected_net_id);
    char typed[sizeof input->input_buffer], *text = typed;
    snprintf(typed, sizeof typed, "%s", input->input_buffer);
    while (*text == ' ') text++;
    for (size_t n = strlen(text); n && text[n - 1] == ' '; n--) text[n - 1] = 0;
    input->refused[0] = 0;
    if (!node) snprintf(input->refused, sizeof input->refused, "that net is gone");
    else if (strcmp(text, node->name)) {
        if (strlen(text) >= NET_NAME_MAX) snprintf(input->refused, sizeof input->refused, "a name has at most %d characters", NET_NAME_MAX - 1);
        else if (!strcmp(text, "0") || !SDL_strcasecmp(text, "GND")) snprintf(input->refused, sizeof input->refused, "the ground has its own symbol, GND");
        for (const char *s = text; *s && !input->refused[0]; s++)
            if (!SDL_isalnum((unsigned char)*s) && !strchr("_+-.#/$", *s))
                snprintf(input->refused, sizeof input->refused, "a name is made of letters, digits and _ + - . # / $");
    }
    if (input->refused[0]) return false;
    circuit_name_net(circuit, node->id, text);
    input_cancel_property_edit(input);
    return true;
}

bool input_apply_circuit_setting(InputState *input, Circuit *circuit) {
    if (!input || !circuit || !input->editing_property) return false;
    char typed[sizeof input->input_buffer], *text = typed;
    snprintf(typed, sizeof typed, "%s", input->input_buffer);
    while (*text == ' ') text++;
    for (size_t n = strlen(text); n && text[n - 1] == ' '; n--) text[n - 1] = 0;

    char *end = text;
    const bool number = isfinite(strtod(text, &end)) && end != text;
    double value = number ? parse_engineering_value(text) : 0;
    input->refused[0] = 0;
    if (input->editing_prop_type == PROP_CIRCUIT_TOLERANCE) {
        /* the ends themselves are in, however they are rounded on the way */
        if (!number || value < TOLERANCE_LEAST * (1 - 1e-9) || value > TOLERANCE_MOST * (1 + 1e-9)) {
            snprintf(input->refused, sizeof input->refused, "a tolerance is a number from %g to %g", TOLERANCE_LEAST, TOLERANCE_MOST);
            return false;
        }
        circuit_push_snapshot_undo(circuit);
        circuit_set_tolerance(circuit, value);
    } else if (input->editing_prop_type == PROP_CIRCUIT_MAX_STEP) {
        const bool automatic = !*text || !SDL_strcasecmp(text, "auto") || (number && value == 0);
        if (!automatic && (!number || value < STEP_LEAST * (1 - 1e-9))) {
            snprintf(input->refused, sizeof input->refused, "the longest step is Auto, or a time of 10 ps or more, like 2u");
            return false;
        }
        circuit_push_snapshot_undo(circuit);
        circuit_set_longest_step(circuit, automatic ? 0 : value);
    } else return false;
    circuit->modified = true;
    input_cancel_property_edit(input);
    return true;
}

bool input_apply_property_edit(InputState *input, Component *comp) {
    if (!input || !comp || !input->editing_property) return false;

    input->refused[0] = 0;
    double value = parse_engineering_value(input->input_buffer);

    // Validate and apply based on property type and component
    bool applied = false;

    switch (input->editing_prop_type) {
        case PROP_LINE_Z0:
            if (comp->type == COMP_DELAY_LINE && value > 0) { comp->props.delay_line.z0 = value; applied = true; }
            break;
        case PROP_LINE_DELAY:
            /* typed in seconds, with the usual suffixes: 5n is 5 ns */
            if (comp->type == COMP_DELAY_LINE && value > 0) { comp->props.delay_line.delay = value; applied = true; }
            break;
        case PROP_VALUE:
        case PROP_AMPLITUDE:
            switch (comp->type) {
                case COMP_LABEL:
                    comp->props.text.start = value;
                    applied = true;
                    break;
                case COMP_DC_VOLTAGE:
                    comp->props.dc_voltage.voltage = value;
                    applied = true;
                    break;
                case COMP_AC_VOLTAGE:
                    if (value > 0) { comp->props.ac_voltage.amplitude = value; applied = true; }
                    break;
                case COMP_DC_CURRENT:
                    comp->props.dc_current.current = value;
                    applied = true;
                    break;
                /* The AC current source carries the same five numbers as the AC voltage source
                   and offered none of them: it was placeable and completely unconfigurable, stuck
                   at whatever component_create had set. Nothing was missing from the model - the
                   panel simply had no case for it, at either end. */
                case COMP_AC_CURRENT:
                    if (value > 0) { comp->props.ac_current.amplitude = value; applied = true; }
                    break;
                case COMP_RESISTOR:
                    if (value > 0) { comp->props.resistor.resistance = value; applied = true; }
                    break;
                /* An upper bound as well as a lower one - see MAX_CAPACITANCE. "value > 0" alone
                   accepted 1e12 F, which is positive and which the solver cannot carry: the
                   companion conductance C/dt swamps the circuit and the scope shows a runaway
                   rather than a refusal. */
                case COMP_CAPACITOR:
                    if (value > 0 && value <= MAX_CAPACITANCE) { comp->props.capacitor.capacitance = value; applied = true; }
                    break;
                case COMP_CAPACITOR_ELEC:
                    if (value > 0 && value <= MAX_CAPACITANCE) { comp->props.capacitor_elec.capacitance = value; applied = true; }
                    break;
                case COMP_INDUCTOR:
                    if (value > 0 && value <= MAX_INDUCTANCE) { comp->props.inductor.inductance = value; applied = true; }
                    break;
                case COMP_SQUARE_WAVE:
                    if (value > 0) { comp->props.square_wave.amplitude = value; applied = true; }
                    break;
                case COMP_TRIANGLE_WAVE:
                    if (value > 0) { comp->props.triangle_wave.amplitude = value; applied = true; }
                    break;
                case COMP_SAWTOOTH_WAVE:
                    if (value > 0) { comp->props.sawtooth_wave.amplitude = value; applied = true; }
                    break;
                case COMP_NOISE_SOURCE:
                    if (value > 0) { comp->props.noise_source.amplitude = value; applied = true; }
                    break;
                case COMP_PWM_SOURCE:
                    if (value > 0) { comp->props.pwm_source.amplitude = value; applied = true; }
                    break;
                case COMP_LED:
                    // Wavelength in nm (380-780 visible, 0 = white, >780 = IR)
                    if (value >= 0 && value <= 1000) {
                        comp->props.led.wavelength = value;
                        // Update forward voltage based on color
                        if (value >= 380 && value < 440) {
                            comp->props.led.vf = 2.8;  // Violet
                            comp->props.led.max_current = 0.020;
                        } else if (value >= 440 && value < 510) {
                            comp->props.led.vf = 3.2;  // Blue/Cyan
                            comp->props.led.max_current = 0.020;
                        } else if (value >= 510 && value < 580) {
                            comp->props.led.vf = 2.2;  // Green
                            comp->props.led.max_current = 0.020;
                        } else if (value >= 580 && value < 600) {
                            comp->props.led.vf = 2.1;  // Yellow
                            comp->props.led.max_current = 0.020;
                        } else if (value >= 600 && value < 640) {
                            comp->props.led.vf = 2.0;  // Orange
                            comp->props.led.max_current = 0.020;
                        } else if (value >= 640 && value <= 780) {
                            comp->props.led.vf = 1.8;  // Red
                            comp->props.led.max_current = 0.020;
                        } else if (value > 780) {
                            comp->props.led.vf = 1.4;  // IR
                            comp->props.led.max_current = 0.050;
                        } else if (value == 0) {
                            comp->props.led.vf = 3.2;  // White
                            comp->props.led.max_current = 0.020;
                        }
                        applied = true;
                    }
                    break;
                case COMP_TRANSFORMER:
                case COMP_TRANSFORMER_CT:
                    if (value > 0 && value <= 1000) {
                        comp->props.transformer.turns_ratio = value;
                        applied = true;
                    }
                    break;
                /* Both of these grew a panel on 2026-08-30 whose main value is PROP_VALUE, and
                   this switch had no case for either - so the row drew, took a value, and threw
                   it away. --prop-test caught it in the same run that added them. */
                case COMP_POTENTIOMETER:
                    if (value > 0 && value <= 1e9) {
                        comp->props.potentiometer.resistance = value;
                        applied = true;
                    }
                    break;
                case COMP_BATTERY:
                    if (value > 0 && value <= 1e5) {
                        comp->props.battery.nominal_voltage = value;
                        applied = true;
                    }
                    break;
                case COMP_FUSE:
                    if (value > 0) {
                        comp->props.fuse.rating = value;
                        // Scale i2t rating with square of current rating (i2t ~ I^2 * t)
                        comp->props.fuse.i2t = value * value * 1.0;  // 1 second trip at rating
                        applied = true;
                    }
                    break;
                default:
                    break;
            }
            break;

        case PROP_FREQUENCY:
            if (value > 0 && value <= 1e9) {  // Max 1GHz
                switch (comp->type) {
                    case COMP_AC_VOLTAGE:
                        comp->props.ac_voltage.frequency = value;
                        applied = true;
                        break;
                    case COMP_AC_CURRENT:
                        comp->props.ac_current.frequency = value;
                        applied = true;
                        break;
                    case COMP_SQUARE_WAVE:
                        comp->props.square_wave.frequency = value;
                        applied = true;
                        break;
                    case COMP_TRIANGLE_WAVE:
                        comp->props.triangle_wave.frequency = value;
                        applied = true;
                        break;
                    case COMP_SAWTOOTH_WAVE:
                        comp->props.sawtooth_wave.frequency = value;
                        applied = true;
                        break;
                    case COMP_CLOCK:
                        comp->props.clock.frequency = value;
                        applied = true;
                        break;
                    case COMP_PWM_SOURCE:
                        comp->props.pwm_source.frequency = value;
                        applied = true;
                        break;
                    default:
                        break;
                }
            }
            break;

        case PROP_PHASE:
            switch (comp->type) {
                case COMP_AC_VOLTAGE:
                    comp->props.ac_voltage.phase = value;
                    applied = true;
                    break;
                case COMP_AC_CURRENT:
                    comp->props.ac_current.phase = value;
                    applied = true;
                    break;
                case COMP_SQUARE_WAVE:
                    comp->props.square_wave.phase = value;
                    applied = true;
                    break;
                case COMP_TRIANGLE_WAVE:
                    comp->props.triangle_wave.phase = value;
                    applied = true;
                    break;
                case COMP_SAWTOOTH_WAVE:
                    comp->props.sawtooth_wave.phase = value;
                    applied = true;
                    break;
                default:
                    break;
            }
            break;

        case PROP_OFFSET:
            switch (comp->type) {
                case COMP_AC_VOLTAGE:
                    comp->props.ac_voltage.offset = value;
                    applied = true;
                    break;
                case COMP_AC_CURRENT:
                    comp->props.ac_current.offset = value;
                    applied = true;
                    break;
                case COMP_SQUARE_WAVE:
                    comp->props.square_wave.offset = value;
                    applied = true;
                    break;
                case COMP_TRIANGLE_WAVE:
                    comp->props.triangle_wave.offset = value;
                    applied = true;
                    break;
                case COMP_SAWTOOTH_WAVE:
                    comp->props.sawtooth_wave.offset = value;
                    applied = true;
                    break;
                case COMP_PWM_SOURCE:
                    comp->props.pwm_source.offset = value;
                    applied = true;
                    break;
                default:
                    break;
            }
            break;

        case PROP_DUTY:
            if (value >= 0 && value <= 100) {
                if (comp->type == COMP_SQUARE_WAVE) {
                    comp->props.square_wave.duty = value / 100.0;  // Convert percentage to fraction
                    applied = true;
                } else if (comp->type == COMP_CLOCK) {
                    comp->props.clock.duty = value / 100.0;  // Convert percentage to fraction
                    applied = true;
                } else if (comp->type == COMP_PWM_SOURCE) {
                    comp->props.pwm_source.duty = value / 100.0;  // Convert percentage to fraction
                    applied = true;
                }
            }
            break;

        case PROP_V_HIGH:
            if (comp->type == COMP_CLOCK) {
                comp->props.clock.v_high = value;
                applied = true;
            } else if (comp->type == COMP_PULSE_SOURCE || comp->type == COMP_PULSE_CURRENT) {
                comp->props.pulse_source.v_high = value;
                applied = true;
            } else if (component_has_logic_levels(comp->type)) {
                comp->props.logic_gate.v_high = value;
                applied = true;
            }
            break;

        case PROP_V_LOW:
            if (comp->type == COMP_CLOCK) {
                comp->props.clock.v_low = value;
                applied = true;
            } else if (comp->type == COMP_PULSE_SOURCE || comp->type == COMP_PULSE_CURRENT) {
                comp->props.pulse_source.v_low = value;
                applied = true;
            } else if (component_has_logic_levels(comp->type)) {
                comp->props.logic_gate.v_low = value;
                applied = true;
            }
            break;

        /* The logic family, in the only three numbers that define it: what a 1 is, what a 0 is,
           and where the input decides between them. Every digital part shares props.logic_gate and
           not one of them offered a single row - a 5 V gate could not be made a 3.3 V gate. */
        case PROP_V_THRESHOLD:
            if (component_has_logic_levels(comp->type)) {
                comp->props.logic_gate.v_threshold = value;
                applied = true;
            } else if ((comp->type == COMP_DPDT_DRIVEN || comp->type == COMP_SPDT_DRIVEN) && value > 0 && value <= 1000) {
                comp->props.dpdt_driven.v_on = value;      /* where the poles throw */
                applied = true;
            } else if (comp->type == COMP_ANALOG_SWITCH && value > 0 && value <= 1000) {
                comp->props.analog_switch.v_on = value;    /* where it closes */
                applied = true;
            }
            break;

        case PROP_V_OFF:
            if (comp->type == COMP_ANALOG_SWITCH && value > 0 && value <= 1000) {
                comp->props.analog_switch.v_off = value;   /* where it opens, at or below the level above */
                applied = true;
            }
            break;

        case PROP_RISE_TIME:
            if ((comp->type == COMP_PULSE_SOURCE || comp->type == COMP_PULSE_CURRENT) && value >= 0) {
                comp->props.pulse_source.rise_time = value;
                applied = true;
            } else if (comp->type == COMP_LOGIC_CELL && value >= 0 && value <= 1.0) {
                comp->props.logic_cell.t_rise = value;      /* from its inputs to a rising output */
                applied = true;
            }
            break;

        case PROP_FALL_TIME:
            if ((comp->type == COMP_PULSE_SOURCE || comp->type == COMP_PULSE_CURRENT) && value >= 0) {
                comp->props.pulse_source.fall_time = value;
                applied = true;
            } else if (comp->type == COMP_LOGIC_CELL && value >= 0 && value <= 1.0) {
                comp->props.logic_cell.t_fall = value;
                applied = true;
            }
            break;

        case PROP_DELAY:
            if ((comp->type == COMP_PULSE_SOURCE || comp->type == COMP_PULSE_CURRENT) && value >= 0) {
                comp->props.pulse_source.delay = value;
                applied = true;
            } else if (component_is_logic_gate(comp->type) && value >= 0 && value <= 1.0) {
                comp->props.logic_gate.prop_delay = value;   /* the gate's own propagation delay */
                applied = true;
            }
            break;

        case PROP_PULSE_WIDTH:
            if ((comp->type == COMP_PULSE_SOURCE || comp->type == COMP_PULSE_CURRENT) && value >= 0) {
                comp->props.pulse_source.pulse_width = value;
                applied = true;
            } else if (comp->type == COMP_MONOSTABLE && value > 0 && value <= 1000) {
                comp->props.timer_555.c *= value / logic_pulse_width(comp);
                applied = true;
            }
            break;

        case PROP_PERIOD:
            if ((comp->type == COMP_PULSE_SOURCE || comp->type == COMP_PULSE_CURRENT) && value > 0) {
                comp->props.pulse_source.period = value;
                applied = true;
            }
            break;

        case PROP_BANDWIDTH:
            if (comp->type == COMP_NOISE_SOURCE && value > 0) {
                comp->props.noise_source.bandwidth = value;
                applied = true;
            }
            break;

        // BJT parameters
        case PROP_BJT_BETA:
            if (component_is_bipolar(comp->type) && value > 0 && value <= (component_is_darlington(comp->type) ? 1e6 : 10000)) {
                comp->props.bjt.bf = value;
                applied = true;
            }
            break;

        case PROP_BJT_IS:
            if (component_is_bipolar(comp->type) && value > 0 && value <= 1e-6) {
                comp->props.bjt.is = value;
                applied = true;
            }
            break;

        case PROP_BJT_VAF:
            if (component_is_bipolar(comp->type) && value > 0 && value <= 1000) {
                comp->props.bjt.vaf = value;
                applied = true;
            }
            break;

        case PROP_BJT_IDEAL:
            // Toggle ideal mode for BJT (doesn't use value, just toggles)
            if (component_is_bipolar(comp->type)) {
                comp->props.bjt.ideal = !comp->props.bjt.ideal;
                applied = true;
            }
            break;

        // MOSFET parameters
        case PROP_MOS_VTH:
            if (comp->type == COMP_NMOS || comp->type == COMP_PMOS) {
                // Allow negative values for PMOS, typical range -5V to 5V
                if (value >= -10 && value <= 10) {
                    comp->props.mosfet.vth = value;
                    applied = true;
                }
            }
            break;

        case PROP_MOS_KP:
            if ((comp->type == COMP_NMOS || comp->type == COMP_PMOS) && value > 0 && value <= 1) {
                comp->props.mosfet.kp = value;
                applied = true;
            }
            break;

        case PROP_MOS_MANY:
            if (comp->type == COMP_MOS_BSIM3 && value > 0 && value <= 1e9) {
                comp->props.bsim3.many = value;
                applied = true;
            }
            break;

        case PROP_MOS_W:
            if (comp->type == COMP_MOS_BSIM3) applied = bsim3_resize(comp, value, comp->props.bsim3.l);
            if ((comp->type == COMP_NMOS || comp->type == COMP_PMOS) && value > 0 && value <= 1) {
                comp->props.mosfet.w = value;
                applied = true;
            }
            break;

        case PROP_MOS_L:
            if (comp->type == COMP_MOS_BSIM3) applied = bsim3_resize(comp, comp->props.bsim3.w, value);
            if ((comp->type == COMP_NMOS || comp->type == COMP_PMOS) && value > 0 && value <= 1) {
                comp->props.mosfet.l = value;
                applied = true;
            }
            break;

        case PROP_MOS_WL:   /* textbooks quote W/L, not W and L separately: keep L and scale W */
            if ((comp->type == COMP_NMOS || comp->type == COMP_PMOS) && value > 0 && value <= 1e6) {
                comp->props.mosfet.w = value * comp->props.mosfet.l;
                applied = true;
            }
            break;

        case PROP_MOS_LAMBDA:
            if ((comp->type == COMP_NMOS || comp->type == COMP_PMOS) && value >= 0 && value < 10) {
                comp->props.mosfet.lambda = value;
                applied = true;
            }
            break;

        case PROP_MOS_KN:   /* a problem that gives k_n = k_n'(W/L) directly: hold Kp and L, scale W */
            if ((comp->type == COMP_NMOS || comp->type == COMP_PMOS) && value > 0 && comp->props.mosfet.kp > 0) {
                comp->props.mosfet.w = (value / comp->props.mosfet.kp) * comp->props.mosfet.l;
                applied = true;
            }
            break;

        case PROP_MOS_TOX:  /* some problems give t_ox and mobility instead of u*Cox: hold u, rescale u*Cox */
            if ((comp->type == COMP_NMOS || comp->type == COMP_PMOS) && value > 1e-10 && value < 1e-5) {
                double cox_old = 3.45e-11 / comp->props.mosfet.tox;      /* eps_ox = 3.45e-11 F/m */
                double mu = cox_old > 0 ? comp->props.mosfet.kp / cox_old : 0;
                comp->props.mosfet.tox = value;
                if (mu > 0) comp->props.mosfet.kp = mu * (3.45e-11 / value);
                applied = true;
            }
            break;


        case PROP_MOS_IDEAL:
            // Toggle ideal mode for MOSFET (doesn't use value, just toggles)
            if (comp->type == COMP_NMOS || comp->type == COMP_PMOS) {
                comp->props.mosfet.ideal = !comp->props.mosfet.ideal;
                applied = true;
            }
            break;

        // LED parameters
        case PROP_LED_COLOR: {
            // Cycle through LED color presets
            if (comp->type == COMP_LED) {
                // Color presets: Red, Orange, Yellow, Green, Cyan, Blue, Violet, White, IR
                double wl = comp->props.led.wavelength;
                // Determine current color and move to next
                if (wl >= 640 && wl <= 780) {
                    // Red -> Orange
                    comp->props.led.wavelength = 620;
                    comp->props.led.vf = 2.0;
                } else if (wl >= 600 && wl < 640) {
                    // Orange -> Yellow
                    comp->props.led.wavelength = 590;
                    comp->props.led.vf = 2.1;
                } else if (wl >= 580 && wl < 600) {
                    // Yellow -> Green
                    comp->props.led.wavelength = 550;
                    comp->props.led.vf = 2.2;
                } else if (wl >= 510 && wl < 580) {
                    // Green -> Cyan
                    comp->props.led.wavelength = 500;
                    comp->props.led.vf = 3.0;
                } else if (wl >= 490 && wl < 510) {
                    // Cyan -> Blue
                    comp->props.led.wavelength = 470;
                    comp->props.led.vf = 3.2;
                } else if (wl >= 440 && wl < 490) {
                    // Blue -> Violet
                    comp->props.led.wavelength = 420;
                    comp->props.led.vf = 2.8;
                } else if (wl >= 380 && wl < 440) {
                    // Violet -> White
                    comp->props.led.wavelength = 0;
                    comp->props.led.vf = 3.2;
                } else if (wl == 0) {
                    // White -> IR
                    comp->props.led.wavelength = 850;
                    comp->props.led.vf = 1.4;
                    comp->props.led.max_current = 0.050;
                } else {
                    // IR or unknown -> Red
                    comp->props.led.wavelength = 660;
                    comp->props.led.vf = 1.8;
                    comp->props.led.max_current = 0.020;
                }
                applied = true;
            }
            break;
        }

        case PROP_LED_VF:
            /* The Schottky's panel reuses this row for its own forward voltage, and the box is
               filled from props.schottky.vf - but only the LED could be written back, so typing
               a Vf on a Schottky showed the right number, took the typing and answered "Invalid
               value". Found by --prop-test: a row the panel offers that the app cannot apply. */
            if (comp->type == COMP_LED && value > 0 && value <= 10) {
                comp->props.led.vf = value;
                applied = true;
            } else if (comp->type == COMP_SCHOTTKY && value > 0 && value <= 10) {
                applied = component_schottky_drop(comp, value);     /* it sets the saturation current */
            } else if (comp->type == COMP_SCR && value > 0 && value <= 10) {
                comp->props.scr.vf = value;
                applied = true;
            } else if (comp->type == COMP_TRIAC && value > 0 && value <= 10) {
                comp->props.triac.vf = value;
                applied = true;
            }
            break;

        case PROP_LED_IMAX:
            // Value entered in mA, stored in A
            if (comp->type == COMP_LED && value > 0 && value <= 1000) {
                comp->props.led.max_current = value / 1000.0;  // Convert mA to A
                applied = true;
            }
            break;

        // Source internal resistance
        case PROP_R_SERIES:
            if (value >= 0 && value <= 1e9) {
                if (comp->type == COMP_DC_VOLTAGE) {
                    comp->props.dc_voltage.r_series = value;
                    applied = true;
                } else if (comp->type == COMP_AC_VOLTAGE) {
                    comp->props.ac_voltage.r_series = value;
                    applied = true;
                } else if (component_has_logic_levels(comp->type) ||
                           (comp->type == COMP_SHIFT8 && value >= 1e-6)) {
                    comp->props.logic_gate.r_out = value;   /* the gate's output impedance */
                    applied = true;
                } else if (comp->type == COMP_LAMP && value > 0) {
                    applied = component_lamp_cold(comp, value);     /* the filament, cold: it says how hot it runs */
                } else if ((comp->type == COMP_ANTENNA_TX || comp->type == COMP_ANTENNA_RX) &&
                           value > 0) {
                    /* Strictly positive, unlike the sources above: the antenna stamps 1/R rather
                       than R, so zero is an infinite conductance and a NaN on the node. */
                    comp->props.antenna.r_series = value;
                    applied = true;
                }
            }
            break;

        case PROP_R_PARALLEL:
            if (comp->type == COMP_DC_CURRENT && value > 0 && value <= 1e12) {
                comp->props.dc_current.r_parallel = value;
                applied = true;
            } else if (comp->type == COMP_AC_CURRENT && value > 0 && value <= 1e12) {
                comp->props.ac_current.r_parallel = value;
                applied = true;
            }
            break;

        // Resistor temperature coefficient
        case PROP_TEMP_COEFF:
            if (comp->type == COMP_RESISTOR && value >= -10000 && value <= 100000) {
                comp->props.resistor.temp_coeff = value;
                applied = true;
            }
            break;

        // Ceramic DC-bias: the voltage at which the capacitance has halved (0 = class I)
        case PROP_CAP_VHALF:
            if (value >= 0 && value <= 1e4 && comp->type == COMP_CAPACITOR) {
                comp->props.capacitor.v_half = value;
                applied = true;
            }
            break;

        // Capacitor ESR
        case PROP_ESR:
            if (value >= 0 && value <= 1e6) {
                if (comp->type == COMP_CAPACITOR) {
                    comp->props.capacitor.esr = value;
                    applied = true;
                } else if (comp->type == COMP_CAPACITOR_ELEC) {
                    comp->props.capacitor_elec.esr = value;
                    applied = true;
                }
            }
            break;

        /* Parts that had no property panel at all until now. Each of these values is read by
           the solver on every step; none of them could be set. */
        case PROP_WIPER_POS:
            if (comp->type == COMP_POTENTIOMETER && value >= 0.0 && value <= 1.0) {
                comp->props.potentiometer.wiper_pos = value; applied = true;
            }
            break;
        case PROP_R_DARK:
            if (comp->type == COMP_PHOTORESISTOR && value > 0 &&
                value > comp->props.photoresistor.r_light) {
                comp->props.photoresistor.r_dark = value; applied = true;
            }
            break;
        case PROP_R_LIGHT:
            if (comp->type == COMP_PHOTORESISTOR && value > 0 &&
                value < comp->props.photoresistor.r_dark) {
                comp->props.photoresistor.r_light = value; applied = true;
            }
            break;
        /* No PROP_LIGHT_LEVEL handler: the photoresistor's stamp reads the global environment
           (the Lux slider), not props.photoresistor.light_level. */
        case PROP_LDR_GAMMA:
            if (comp->type == COMP_PHOTORESISTOR && value > 0 && value <= 10.0) {
                comp->props.photoresistor.gamma = value; applied = true;
            }
            break;
        case PROP_R_25:
            if (comp->type == COMP_THERMISTOR && value > 0) {
                comp->props.thermistor.r_25 = value; applied = true;
            }
            break;
        case PROP_BETA:
            if (comp->type == COMP_THERMISTOR && value > 0 && value <= 1e5) {
                comp->props.thermistor.beta = value; applied = true;
            }
            break;
        case PROP_IDSS:
            if ((comp->type == COMP_NJFET || comp->type == COMP_PJFET) && value > 0 && value <= 1e3) {
                if (comp->props.jfet.gain > 0) comp->props.jfet.gain = value;
                else comp->props.jfet.idss = value;
                applied = true;
            }
            break;
        case PROP_VP:
            /* an N-JFET pinches off at a negative Vp and a P-JFET at a positive one; the sign is
               the device, so only the magnitude is bounded here */
            if ((comp->type == COMP_NJFET || comp->type == COMP_PJFET) && fabs(value) <= 100.0) {
                if (comp->props.jfet.gain > 0) comp->props.jfet.turn_on = value;
                else comp->props.jfet.vp = value;
                applied = true;
            }
            break;
        case PROP_JFET_LAMBDA:
            if ((comp->type == COMP_NJFET || comp->type == COMP_PJFET) && value >= 0 && value <= 1.0) {
                comp->props.jfet.lambda = value; applied = true;
            }
            break;
        /* S, P and the C rating. Each one goes through component_battery_refresh, so changing
           the arrangement moves the voltage, the capacity and the resistance with it - which is
           the arithmetic a pack IS. Setting S from 2 to 3 takes a LiPo from 7.4 V to 11.1. */
        case PROP_BATT_SERIES:
            if (comp->type == COMP_BATTERY && value >= 1 && value <= 64) {
                comp->props.battery.cells_series = (int)(value + 0.5);
                component_battery_refresh(comp);
                comp->props.battery.charge_coulombs =
                    comp->props.battery.capacity_mah * 3.6 * comp->props.battery.charge_state;
                applied = true;
            }
            break;
        case PROP_BATT_PARALLEL:
            if (comp->type == COMP_BATTERY && value >= 1 && value <= 64) {
                comp->props.battery.cells_parallel = (int)(value + 0.5);
                component_battery_refresh(comp);
                comp->props.battery.charge_coulombs =
                    comp->props.battery.capacity_mah * 3.6 * comp->props.battery.charge_state;
                applied = true;
            }
            break;
        case PROP_BATT_CRATE:
            if (comp->type == COMP_BATTERY && value > 0 && value <= 1000) {
                comp->props.battery.c_rating = value;
                component_battery_refresh(comp);   /* the resistance follows the C rating */
                applied = true;
            }
            break;
        case PROP_BATT_CAPACITY:
            if (comp->type == COMP_BATTERY && value > 0 && value <= 1e9) {
                comp->props.battery.capacity_mah = value;
                comp->props.battery.charge_coulombs = value * 3.6 * comp->props.battery.charge_state;
                applied = true;
            }
            break;
        case PROP_BATT_SAG:
            if (comp->type == COMP_BATTERY && value >= 0 && value <= 100) {
                comp->props.battery.sag_share = value / 100;
                if (!(comp->props.battery.sag_time > 0)) comp->props.battery.sag_time = 30;
                applied = true;
            }
            break;
        case PROP_BATT_SAG_TIME:
            if (comp->type == COMP_BATTERY && value >= 1e-3 && value <= 1e6) {
                comp->props.battery.sag_time = value;
                applied = true;
            }
            break;
        case PROP_BATT_R:
            if (comp->type == COMP_BATTERY && value >= 0 && value <= 1e6) {
                comp->props.battery.internal_r = value; applied = true;
            }
            break;
        case PROP_R_ON:
            if ((comp->type == COMP_SPST_SWITCH || comp->type == COMP_SPDT_SWITCH ||
                 comp->type == COMP_DPDT_SWITCH || comp->type == COMP_PUSH_BUTTON) &&
                value > 0 && value <= 1e9) {
                /* Every other value row tests what it was given; this one took anything,
                   including the zero that reaches the switch stamp as a division. */
                if (value > 0) { comp->props.switch_spst.r_on = value; applied = true; }
            } else if ((comp->type == COMP_DPDT_DRIVEN || comp->type == COMP_SPDT_DRIVEN) && value > 0 && value <= 1e9) {
                comp->props.dpdt_driven.r_on = value; applied = true;
            } else if (comp->type == COMP_ANALOG_SWITCH && value > 0 && value <= 1e9) {
                comp->props.analog_switch.r_on = value; applied = true;
            }
            break;
        case PROP_R_OFF:
            if ((comp->type == COMP_SPST_SWITCH || comp->type == COMP_SPDT_SWITCH ||
                 comp->type == COMP_DPDT_SWITCH || comp->type == COMP_PUSH_BUTTON) &&
                value > 0 && value <= 1e12) {
                comp->props.switch_spst.r_off = value; applied = true;
            } else if ((comp->type == COMP_DPDT_DRIVEN || comp->type == COMP_SPDT_DRIVEN) && value > 0 && value <= 1e12) {
                comp->props.dpdt_driven.r_off = value; applied = true;
            } else if (comp->type == COMP_ANALOG_SWITCH && value > 0 && value <= 1e12) {
                comp->props.analog_switch.r_off = value; applied = true;
            }
            break;

        /* Three values the solver has always read and the panel never let anyone set: a
           capacitor's leakage and series inductance, and an inductor's saturation current. Two
           of them were even drawn on screen, in grey, as read-only text. */
        case PROP_LEAKAGE:
            if (comp->type == COMP_CAPACITOR && value > 0) {
                comp->props.capacitor.leakage = value; applied = true;
            } else if (comp->type == COMP_CAPACITOR_ELEC && value > 0) {
                comp->props.capacitor_elec.leakage = value; applied = true;
            }
            break;
        case PROP_ESL:
            if (comp->type == COMP_CAPACITOR && value >= 0 && value <= 1.0) {
                comp->props.capacitor.esl = value; applied = true;
            }
            break;
        case PROP_I_SAT:
            if (comp->type == COMP_INDUCTOR && value >= 0 && value <= 1e6) {
                comp->props.inductor.i_sat = value; applied = true;
            }
            break;
        case PROP_VARACTOR_VJ:
        case PROP_VARACTOR_M:
            if (comp->type == COMP_VARACTOR && isfinite(value)) {
                if (input->editing_prop_type == PROP_VARACTOR_VJ && value > 0) {
                    comp->props.diode.vj = value;
                    applied = true;
                } else if (input->editing_prop_type == PROP_VARACTOR_M && value >= 0 && value < 1) {
                    comp->props.diode.grading = value;
                    applied = true;
                }
                if (applied) comp->varactor_cap = 0;
            }
            break;
        case PROP_CJO:
            /* They do NOT share the layout: the diode's struct carries bv and ibv before cjo and
               the Schottky's carries vf, so props.diode.cjo on a Schottky writes over
               props.schottky.ideal - silently switching the model - while the cjo the stamp reads
               keeps its old value. Each type writes its own member. */
            if (value >= 0 && value <= 1e-3) {
                /* The tunnel diode and the photodiode are stamped from props.diode by the same
                   code the plain diode uses, so they write the same member - unlike the Schottky
                   above, whose struct has a different layout. */
                if (comp->type == COMP_DIODE || comp->type == COMP_TUNNEL_DIODE ||
                    comp->type == COMP_PHOTODIODE)    { comp->props.diode.cjo = value;    applied = true; }
                else if (comp->type == COMP_SCHOTTKY) { comp->props.schottky.cjo = value; applied = true; }
                else if (comp->type == COMP_VARACTOR && value > 0) {
                    comp->props.diode.cjo = value;
                    comp->varactor_cap = 0;
                    applied = true;
                }
            }
            break;

        /* The thyristors. Each type writes its own struct's member: the SCR's and the TRIAC's
           carry the same four numbers but are two different structs, and assuming a shared
           layout is the mistake documented at PROP_CJO above. */
        case PROP_VGT:
            if (value >= 0 && value <= 100) {
                if (comp->type == COMP_SCR)        { comp->props.scr.vgt = value;   applied = true; }
                else if (comp->type == COMP_TRIAC) { comp->props.triac.vgt = value; applied = true; }
            }
            break;

        case PROP_IGT:
            if (value >= 0 && value <= 10) {
                if (comp->type == COMP_SCR)        { comp->props.scr.igt = value;   applied = true; }
                else if (comp->type == COMP_TRIAC) { comp->props.triac.igt = value; applied = true; }
            }
            break;

        case PROP_IH:
            if (value >= 0 && value <= 10) {
                if (comp->type == COMP_SCR)        { comp->props.scr.ih = value;   applied = true; }
                else if (comp->type == COMP_TRIAC) { comp->props.triac.ih = value; applied = true; }
            }
            break;

        case PROP_VBO:
            if (comp->type == COMP_DIAC && value > 0 && value <= 10000) {
                comp->props.diac.vbo = value;
                applied = true;
            }
            break;

        /* The lamp's ratings. Both PROP types existed in the enum and were used by nothing at
           either end - two of the twenty-odd that prop_wiring counts as "not built yet". */
        case PROP_POWER_RATING:
            if (comp->type == COMP_LAMP && value > 0 && value <= 1e6) {
                comp->props.lamp.power_rating = value;
                applied = true;
            } else if (comp->type == COMP_DIODE && value > 0 && value <= 1e6) {
                comp->props.diode.watts = value;
                applied = true;
            }
            break;

        case PROP_VOLTAGE_RATING:
            if (comp->type == COMP_LAMP && value > 0 && value <= 1e6) {
                comp->props.lamp.voltage_rating = value;
                applied = true;
            }
            break;

        // Inductor DCR
        case PROP_DCR:
            if (comp->type == COMP_INDUCTOR && value >= 0 && value <= 1e6) {
                comp->props.inductor.dcr = value;
                applied = true;
            }
            break;

        /* No PROP_TRANS_L_PRIMARY or PROP_TRANS_COUPLING handler. The transformer model is an
           ideal turns ratio plus winding resistance and reads neither field, so a handler would
           only make an unreachable row look reachable. Rows for both shipped briefly on
           2026-08-30 and took values that went nowhere; a pre-release review caught it. The two
           winding resistances below ARE read, and had handlers with no way to reach them until
           the panel was added the same day. */
        /* DC motor. Every one of these is read by the solver every step - the armature branch
           by the stamp, the mechanical side by the per-step advance in simulation.c - and none
           of them could be edited until now. */
        case PROP_MOTOR_R:
            if (comp->type == COMP_DC_MOTOR && value > 0 && value <= 1e6) {
                comp->props.dc_motor.r_armature = value; applied = true;
            }
            break;
        case PROP_MOTOR_L:
            if (comp->type == COMP_DC_MOTOR && value >= 0 && value <= 1e3) {
                comp->props.dc_motor.l_armature = value; applied = true;
            }
            break;
        case PROP_MOTOR_KV:
            if (comp->type == COMP_DC_MOTOR && value > 0 && value <= 1e3) {
                comp->props.dc_motor.kv = value; applied = true;
            }
            break;
        case PROP_MOTOR_KT:
            if (comp->type == COMP_DC_MOTOR && value > 0 && value <= 1e3) {
                comp->props.dc_motor.kt = value; applied = true;
            }
            break;
        case PROP_MOTOR_J:
            /* strictly positive: the rotor's acceleration divides by it */
            if (comp->type == COMP_DC_MOTOR && value > 0 && value <= 1e3) {
                comp->props.dc_motor.j_rotor = value; applied = true;
            }
            break;
        case PROP_MOTOR_B:
            if (comp->type == COMP_DC_MOTOR && value >= 0 && value <= 1e3) {
                comp->props.dc_motor.b_friction = value; applied = true;
            }
            break;
        case PROP_MOTOR_TLOAD:
            if (comp->type == COMP_DC_MOTOR && value >= 0 && value <= 1e6) {
                comp->props.dc_motor.torque_load = value; applied = true;
            }
            break;

        /* Relay coil and contacts. */
        case PROP_RELAY_R_COIL:
            if (comp->type == COMP_RELAY && value > 0 && value <= 1e9) {
                comp->props.relay.r_coil = value; applied = true;
            }
            break;
        case PROP_RELAY_L_COIL:
            if (comp->type == COMP_RELAY && value >= 0 && value <= 1e3) {
                comp->props.relay.l_coil = value; applied = true;
            }
            break;
        case PROP_RELAY_I_PICKUP:
            /* pickup above dropout, or the hysteresis is inverted and the armature chatters */
            if (comp->type == COMP_RELAY && value > 0 && value <= 1e3 &&
                value > comp->props.relay.i_dropout) {
                comp->props.relay.i_pickup = value; applied = true;
            }
            break;
        case PROP_RELAY_I_DROPOUT:
            if (comp->type == COMP_RELAY && value >= 0 && value <= 1e3 &&
                value < comp->props.relay.i_pickup) {
                comp->props.relay.i_dropout = value; applied = true;
            }
            break;
        case PROP_RELAY_R_ON:
            if (comp->type == COMP_RELAY && value > 0 && value <= 1e9) {
                comp->props.relay.r_contact_on = value; applied = true;
            }
            break;
        case PROP_RELAY_R_OFF:
            if (comp->type == COMP_RELAY && value > 0 && value <= 1e12) {
                comp->props.relay.r_contact_off = value; applied = true;
            }
            break;

        /* Controlled sources. PROP_GAIN has been in the enum all along with nothing on either
           end of it - no row, no handler - so the gain of a VCVS, the entire point of the part,
           could not be set. */
        case PROP_GAIN:
            if ((comp->type == COMP_VCVS || comp->type == COMP_VCCS ||
                 comp->type == COMP_CCVS || comp->type == COMP_CCCS) &&
                fabs(value) <= 1e9) {
                comp->props.controlled_source.gain = value; applied = true;
            } else if ((comp->type == COMP_ANTENNA_TX || comp->type == COMP_ANTENNA_RX) &&
                       value >= 0 && value <= 1e6) {
                comp->props.antenna.gain = value; applied = true;
            }
            break;

        /* The channel is what pairs a transmitter with a receiver, and it could not be set, so
           every antenna in a circuit sat on channel 0 and every pair was joined to every other. */
        case PROP_CHANNEL:
            if ((comp->type == COMP_ANTENNA_TX || comp->type == COMP_ANTENNA_RX) &&
                value >= 0 && value <= 15) {
                comp->props.antenna.channel = (int)value;
                applied = true;
            }
            break;
        case PROP_CS_RIN:
            if ((comp->type == COMP_VCVS || comp->type == COMP_VCCS ||
                 comp->type == COMP_CCVS || comp->type == COMP_CCCS) &&
                value > 0 && value <= 1e12) {
                comp->props.controlled_source.r_in = value; applied = true;
            }
            break;

        // Diode breakdown voltage
        case PROP_BV:
            if ((comp->type == COMP_DIODE || comp->type == COMP_PHOTODIODE || comp->type == COMP_NMOS || comp->type == COMP_PMOS) &&
                value >= 0 && value <= 10000) {      // 0 for none
                component_set_breakdown(comp, value);
                applied = true;
            }
            break;
        case PROP_LIGHT_CURRENT:
            if (comp->type == COMP_PHOTODIODE && value >= 0 && value <= 100) {
                comp->props.diode.light = value;
                applied = true;
            }
            break;
        case PROP_SETTING_1:
        case PROP_SETTING_2:
        case PROP_SETTING_3:
        case PROP_SETTING_4:
        case PROP_SETTING_5:
        case PROP_SETTING_6:
        case PROP_SETTING_7:
        {
            const int row = input->editing_prop_type - PROP_SETTING_1;
            const PartSetting *s = NULL;
            applied = component_set_setting(comp, row, value);
            if (applied || row >= component_settings(comp->type, &s)) break;
            if (!(value >= s[row].low && value <= s[row].high))
                snprintf(input->refused, sizeof input->refused, "%.*s goes from %g to %g %s", (int)strcspn(s[row].name, ":"),
                         s[row].name, s[row].low, s[row].high, s[row].unit);
            else
                snprintf(input->refused, sizeof input->refused, comp->type == COMP_PLL
                         ? "the frequency at VDD has to be the higher of the two" : "V+ has to be above V-");
            break;
        }
        case PROP_TUNNEL_IP: case PROP_TUNNEL_VP: case PROP_TUNNEL_IV: case PROP_TUNNEL_VV: case PROP_TUNNEL_VF:
            if (comp->type == COMP_TUNNEL_DIODE) {
                applied = component_tunnel_set(comp, input->editing_prop_type - PROP_TUNNEL_IP, value);
                if (!applied)
                    snprintf(input->refused, sizeof input->refused,
                             "it needs peak V < valley V < forward V and valley I < peak I, the valley well past the peak");
            }
            break;

        // Zener parameters
        case PROP_3PH_V:
            if (comp->type == COMP_SOURCE_3PH && value > 0) { comp->props.source_3ph.v_peak = value; applied = true; }
            break;
        case PROP_3PH_F:
            if (comp->type == COMP_SOURCE_3PH && value > 0) { comp->props.source_3ph.frequency = value; applied = true; }
            break;
        case PROP_3PH_PHASE:
            if (comp->type == COMP_SOURCE_3PH) { comp->props.source_3ph.phase = value; applied = true; }
            break;
        case PROP_3PH_R:
            if (comp->type == COMP_SOURCE_3PH && value >= 0) { comp->props.source_3ph.r_series = value; applied = true; }
            break;
        case PROP_3PH_L:
            if (comp->type == COMP_SOURCE_3PH && value >= 0) { comp->props.source_3ph.l_series = value; applied = true; }
            break;
        case PROP_TLINE_LENGTH:
            if (comp->type == COMP_TLINE && value > 0 && value <= 5000) { comp->props.tline.length_mi = value; applied = true; }
            break;
        case PROP_TLINE_R:
            if (comp->type == COMP_TLINE && value >= 0) { comp->props.tline.r_per_mi = value; applied = true; }
            break;
        case PROP_TLINE_X:
            if (comp->type == COMP_TLINE && value >= 0) { comp->props.tline.x_per_mi = value; applied = true; }
            break;
        case PROP_TLINE_B:
            if (comp->type == COMP_TLINE && value >= 0) { comp->props.tline.b_us_per_mi = value; applied = true; }
            break;
        case PROP_TLINE_MODEL:
            if (comp->type == COMP_TLINE && value >= 0 && value <= 2) { comp->props.tline.model = (int)value; applied = true; }
            break;
        case PROP_SPARK_GAP_MM:
            if (comp->type == COMP_SPARK_GAP && value > 0 && value <= 10000) { comp->props.spark_gap.gap_mm = value; applied = true; }
            break;
        case PROP_SPARK_GAP_RON:
            if (comp->type == COMP_SPARK_GAP && value > 0) { comp->props.spark_gap.r_on = value; applied = true; }
            break;
        case PROP_TOROID_MAJOR:
            if (comp->type == COMP_TOROID && value > 0 && value <= 1000) { comp->props.toroid.major_in = value; applied = true; }
            break;
        case PROP_TOROID_MINOR:
            if (comp->type == COMP_TOROID && value > 0 && value <= 1000) { comp->props.toroid.minor_in = value; applied = true; }
            break;

        case PROP_VZ:
            if (comp->type == COMP_ZENER && value > 0 && value <= 1000) {
                comp->props.zener.vz = value;
                applied = true;
            }
            break;

        case PROP_RZ:
            if (comp->type == COMP_ZENER && value >= 0 && value <= 1e6) {
                comp->props.zener.rz = value;
                applied = true;
            }
            break;

        // Electrolytic capacitor max voltage
        case PROP_MAX_VOLTAGE:
            if (comp->type == COMP_CAPACITOR_ELEC && value > 0 && value <= 10000) {
                comp->props.capacitor_elec.max_voltage = value;
                applied = true;
            }
            break;

        // Op-Amp parameters
        case PROP_OPAMP_GAIN:
            if (component_is_opamp(comp->type) && value > 0 && value <= 1e12) {
                comp->props.opamp.gain = value;
                applied = true;
            }
            break;

        case PROP_OPAMP_GBW:
            if (component_is_opamp(comp->type) && value > 0 && value <= 1e12) {
                comp->props.opamp.gbw = value;
                applied = true;
            }
            break;

        case PROP_OPAMP_SLEW:
            if (component_is_opamp(comp->type) && value > 0 && value <= 1e6) {
                comp->props.opamp.slew_rate = value;
                applied = true;
            }
            break;

        case PROP_OPAMP_VMAX:
            if (component_is_opamp(comp->type) && value >= -1000 && value <= 1000) {
                comp->props.opamp.vmax = value;
                applied = true;
            }
            break;

        case PROP_OPAMP_VMIN:
            if (component_is_opamp(comp->type) && value >= -1000 && value <= 1000) {
                comp->props.opamp.vmin = value;
                applied = true;
            }
            break;

        // Sweep value properties
        case PROP_SWEEP_VOLTAGE_START:
        case PROP_SWEEP_VOLTAGE_END:
        case PROP_SWEEP_VOLTAGE_TIME:
        case PROP_SWEEP_VOLTAGE_STEPS:
        case PROP_SWEEP_AMP_START:
        case PROP_SWEEP_AMP_END:
        case PROP_SWEEP_AMP_TIME:
        case PROP_SWEEP_AMP_STEPS:
        case PROP_SWEEP_FREQ_START:
        case PROP_SWEEP_FREQ_END:
        case PROP_SWEEP_FREQ_TIME:
        case PROP_SWEEP_FREQ_STEPS: {
            SweepConfig *sweep = NULL;
            int base_prop = 0;
            PropertyType prop = input->editing_prop_type;

            // Find the right sweep config based on property type and component
            if (prop >= PROP_SWEEP_VOLTAGE_START && prop <= PROP_SWEEP_VOLTAGE_STEPS) {
                base_prop = PROP_SWEEP_VOLTAGE_START;
                if (comp->type == COMP_DC_VOLTAGE) sweep = &comp->props.dc_voltage.voltage_sweep;
                else if (comp->type == COMP_DC_CURRENT) sweep = &comp->props.dc_current.current_sweep;
            } else if (prop >= PROP_SWEEP_AMP_START && prop <= PROP_SWEEP_AMP_STEPS) {
                base_prop = PROP_SWEEP_AMP_START;
                if (comp->type == COMP_AC_VOLTAGE) sweep = &comp->props.ac_voltage.amplitude_sweep;
                else if (comp->type == COMP_SQUARE_WAVE) sweep = &comp->props.square_wave.amplitude_sweep;
                else if (comp->type == COMP_TRIANGLE_WAVE) sweep = &comp->props.triangle_wave.amplitude_sweep;
                else if (comp->type == COMP_SAWTOOTH_WAVE) sweep = &comp->props.sawtooth_wave.amplitude_sweep;
                else if (comp->type == COMP_NOISE_SOURCE) sweep = &comp->props.noise_source.amplitude_sweep;
            } else if (prop >= PROP_SWEEP_FREQ_START && prop <= PROP_SWEEP_FREQ_STEPS) {
                base_prop = PROP_SWEEP_FREQ_START;
                if (comp->type == COMP_AC_VOLTAGE) sweep = &comp->props.ac_voltage.frequency_sweep;
                else if (comp->type == COMP_SQUARE_WAVE) sweep = &comp->props.square_wave.frequency_sweep;
                else if (comp->type == COMP_TRIANGLE_WAVE) sweep = &comp->props.triangle_wave.frequency_sweep;
                else if (comp->type == COMP_SAWTOOTH_WAVE) sweep = &comp->props.sawtooth_wave.frequency_sweep;
            }

            if (sweep) {
                int offset = prop - base_prop;
                switch (offset) {
                    case 0: // START
                        sweep->start_value = value;
                        applied = true;
                        break;
                    case 1: // END
                        sweep->end_value = value;
                        applied = true;
                        break;
                    case 2: // TIME
                        if (value > 0) {
                            sweep->sweep_time = value;
                            applied = true;
                        }
                        break;
                    case 3: // STEPS
                        if (value >= 2 && value <= 1000) {
                            sweep->num_steps = (int)value;
                            applied = true;
                        }
                        break;
                }
            }
            break;
        }

        // Also handle Schottky Vf using LED_VF property type
        // (already handled in PROP_LED_VF - but we need schottky handling)

        case PROP_TEXT_CONTENT:
            if (comp->type == COMP_TEXT) {
                // Copy text content (no numeric parsing needed)
                strncpy(comp->props.text.text, input->input_buffer, sizeof(comp->props.text.text) - 1);
                comp->props.text.text[sizeof(comp->props.text.text) - 1] = '\0';
                applied = true;
            }
            break;

        case PROP_FORMULA:
            if (comp->type == COMP_EXPR_SOURCE || comp->type == COMP_EXPR_CURRENT) {
                Formula *f = formula_parse(input->input_buffer, NULL, NULL, input->refused, sizeof input->refused);
                applied = f && component_set_formula(comp, input->input_buffer);
                formula_free(f);
            }
            break;

        case PROP_VA_SETTINGS:
            if (comp->type == COMP_VA) {
                char was[sizeof comp->props.va.given];
                memcpy(was, comp->props.va.given, sizeof was);
                if (strlen(input->input_buffer) >= sizeof was) {
                    snprintf(input->refused, sizeof input->refused, "Too long. %d characters fit", (int)sizeof was - 1);
                    break;
                }
                snprintf(comp->props.va.given, sizeof was, "%s", input->input_buffer);
                applied = va_ready(comp, input->refused, sizeof input->refused);
                if (!applied) memcpy(comp->props.va.given, was, sizeof was);
            }
            break;

        case PROP_VA_MANY:
            if (comp->type == COMP_VA && value > 0 && isfinite(value)) { comp->props.va.many = value; applied = true; }
            break;

        case PROP_NOISE_SEED:
            if (comp->type == COMP_NOISE_SOURCE && isfinite(value)) { comp->props.noise_source.seed = value; applied = true; }
            break;

        case PROP_BLOCK_SETTINGS:           /* the block is made again from its file; nothing typed means as the file gives it */
            if (comp->type == COMP_SUBCIRCUIT)
                applied = spice_block_set(comp, input->input_buffer, input->refused, sizeof input->refused);
            break;

        case PROP_TEXT_SIZE:
            // Cycle through font sizes: 1 -> 2 -> 3 -> 1
            if (comp->type == COMP_TEXT) {
                comp->props.text.font_size = (comp->props.text.font_size % 3) + 1;
                applied = true;
            }
            break;

        case PROP_TEXT_BOLD:
            // Toggle bold
            if (comp->type == COMP_TEXT) {
                comp->props.text.bold = !comp->props.text.bold;
                applied = true;
            }
            break;

        case PROP_TEXT_ITALIC:
            // Toggle italic
            if (comp->type == COMP_TEXT) {
                comp->props.text.italic = !comp->props.text.italic;
                applied = true;
            }
            break;

        case PROP_TEXT_UNDERLINE:
            // Toggle underline
            if (comp->type == COMP_TEXT) {
                comp->props.text.underline = !comp->props.text.underline;
                applied = true;
            }
            break;

        default:
            // Handle special cases for reused property types
            if (input->editing_prop_type == PROP_LED_VF && comp->type == COMP_SCHOTTKY) {
                if (value > 0 && value <= 10) applied = component_schottky_drop(comp, value);
            }
            break;
    }

    input_cancel_property_edit(input);
    return applied;
}

void input_handle_text_input(InputState *input, const char *text) {
    if (!input || !input->editing_property || !text) return;

    int text_len = strlen(text);
    if (input->input_len + text_len >= sizeof(input->input_buffer) - 1) return;

    // Insert text at cursor position
    memmove(input->input_buffer + input->input_cursor + text_len,
            input->input_buffer + input->input_cursor,
            input->input_len - input->input_cursor + 1);
    memcpy(input->input_buffer + input->input_cursor, text, text_len);

    input->input_cursor += text_len;
    input->input_len += text_len;
}

void input_handle_text_key(InputState *input, SDL_Keycode key) {
    if (!input || !input->editing_property) return;

    switch (key) {
        case SDLK_BACKSPACE:
            if (input->input_cursor > 0) {
                memmove(input->input_buffer + input->input_cursor - 1,
                        input->input_buffer + input->input_cursor,
                        input->input_len - input->input_cursor + 1);
                input->input_cursor--;
                input->input_len--;
            }
            break;

        case SDLK_DELETE:
            if (input->input_cursor < input->input_len) {
                memmove(input->input_buffer + input->input_cursor,
                        input->input_buffer + input->input_cursor + 1,
                        input->input_len - input->input_cursor);
                input->input_len--;
            }
            break;

        case SDLK_LEFT:
            if (input->input_cursor > 0) input->input_cursor--;
            break;

        case SDLK_RIGHT:
            if (input->input_cursor < input->input_len) input->input_cursor++;
            break;

        case SDLK_HOME:
            input->input_cursor = 0;
            break;

        case SDLK_END:
            input->input_cursor = input->input_len;
            break;

        default:
            // Character input is handled by SDL_TEXTINPUT event
            // Only SDL_TEXTINPUT should add characters to avoid double-input
            break;
    }
}
