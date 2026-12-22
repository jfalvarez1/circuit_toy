#!/usr/bin/env node
// Render the live EE_Review build tables for Circuit Toy without changing the course checkout.
// Uses the course's own row parser, model library and SPICE writer. No npm packages required.
'use strict';

const fs = require('node:fs');
const path = require('node:path');
const [root, dest, mode] = process.argv.slice(2);
if (mode && mode !== '--labs') throw Error('Expected --labs or no mode');
if (!root || !dest) throw Error('Usage: node tools/ee_review.js PATH_TO_EE_REVIEW EMPTY_OUTPUT_DIRECTORY');
const course = path.resolve(root);
const N = require(path.join(course, 'tools/netlist.js'));
const spice = require(path.join(course, 'tools/export-spice.js'));
const lessons = path.join(course, 'lessons');
const index = [];

function emit([ref, what, value, connect]) {
    // The course parser expects drain first. Some tables spell out source first.
    const reversed = /^source\s+([\w+-]+)\s*,\s*gate\s+([\w+-]+)\s*,\s*drain\s+([\w+-]+)$/i.exec(connect);
    const pins = reversed && /MOSFET/i.test(what)
        ? {kind: 'fet', nodes: [reversed[3], reversed[2], reversed[1]]}
        : N.terminals(connect);
    // Some tables give the DC bias before the sine instead of repeating
    // it as "offset". The shared writer only recognizes the latter form.
    // Keep an explicit offset (including zero) and the independent AC drive.
    const bias = /^([+-]?(?:\d+(?:\.\d*)?|\.\d+)\s*[TGMkKmunpf]?)\s*V\s+DC,\s*sine\b/i.exec(value);
    if (bias && /^Voltage source$/i.test(what) && !/\boffset\b/i.test(value))
        value += ', offset ' + bias[1].replace(/^\+/, '') + ' V';
    const row = {ref, what, value, connect, ...pins};
    const model = pins.kind === 'diode' && N.modelFor(value, what);
    if (model && model.m.BV && model.m.RZ && /^ZENER\b/i.test(model.name)) {
        // Get the normalized reference and pin names from the course. The generic
        // exporter comments out non-default clamps to protect older readers.
        const base = spice.emit({...row, value: 'Zener Diode, 5.1 V'}).lines[0];
        if (!/^D\S+ \S+ \S+ ZENER$/.test(base)) throw Error('Unexpected diode format for ' + ref);
        return {lines: [base + ' BV=' + model.m.BV + ' RZ=' + model.m.RZ], unsupported: []};
    }
    const tri = /^triangle\s+([\d.]+\s*[mun]?)\s*V amplitude at\s+([\d.]+\s*[kM]?)\s*Hz$/i.exec(value);
    if (tri && /^Voltage source$/i.test(what)) {
        const amp = N.magnitude(tri[1]), hz = N.magnitude(tri[2]);
        const base = spice.emit({...row, value: '0 V DC'}).lines[0];
        if (!(amp > 0 && hz > 0) || !/^V\S+ \S+ \S+ DC 0$/.test(base)) throw Error('Invalid triangle ' + ref);
        return {lines: [base.replace(/DC 0$/, 'TRI(0 ' + amp + ' ' + hz + ')')], unsupported: []};
    }
    return spice.emit(row);
}

// Timing qualifiers occur in several orders in the build tables. In particular
// "high 450-850 ns" is an interval with a shared unit, not a signed width.
function pulseTiming(line, value) {
    const pulse = /PULSE\(([^)]*)\)/.exec(line);
    if (!pulse) return line;
    const p = pulse[1].split(/\s+/);
    if (p.length !== 7) throw Error('Expected seven pulse parameters: ' + line);
    const time = s => N.magnitude(s.trim().replace(/s$/,''));
    const range = /\bhigh\s+([\d.]+)-([\d.]+)\s*([munp]?s)\b/.exec(value);
    const window = /\bhigh from ([\d.]+ *[munp]?s) to ([\d.]+ *[munp]?s)/.exec(value);
    const low = /([\d.]+ *[munp]?s) low every ([\d.]+ *[munp]?s)/.exec(value);
    const edge = /rise and fall ([\d.]+ *[munp]?s)/.exec(value);
    const delay = /delay ([\d.]+ *[munp]?s)/.exec(value);
    const width = /(?:width|high for) ([\d.]+ *[munp]?s)/.exec(value);
    const period = /per ([\d.]+ *[munp]?s) period/.exec(value);
    const plateau = /([\d.]+ *[munp]?s) (plateau|duration)\b/.exec(value);
    const kick = /for ([\d.]+ *[munp]?s) at t = 0/.exec(value);
    if (range || window) {
        const start = window ? time(window[1]) : time(range[1]+range[3]);
        const stop = window ? time(window[2]) : time(range[2]+range[3]);
        p[2] = start;
        p[5] = stop - start;
    }
    if (low) { p[5] = time(low[1]); p[6] = time(low[2]); }
    if (edge) p[3] = p[4] = time(edge[1]);
    if (delay) p[2] = time(delay[1]);
    if (width) p[5] = time(width[1]);
    if (period) p[6] = time(period[1]);
    if (plateau) p[5] = time(plateau[1]);
    if (kick) { p[5] = time(kick[1]); p[6] = 1; }
    const seconds = p.slice(2).map(t => Number.isFinite(+t) ? +t : N.magnitude(t));
    if (!seconds.every(t => Number.isFinite(t) && t >= 0) || !seconds[4])
        throw Error('Invalid pulse timing: ' + value);
    return line.replace(pulse[0], 'PULSE(' + p.map(t => typeof t === 'number' ? Number(t.toPrecision(12)) : t).join(' ') + ')');
}

// Preserve data the shared writer currently drops. These rules operate on
// connection grammar and device descriptions, never on lesson numbers.
function direct(row, parts) {
    const [ref, what, value, connect] = row;
    const result = emit([ref, what, value.replace(/\u2212/g, '-'), connect]);
    if (!result.lines.length) return result;
    const tokens = result.lines[0].split(/\s+/);
    const set = s => { result.lines[0] = s; };
    const x = pins => [tokens[0], ...pins, tokens.at(-1)].join(' ');
    const initial = /\binitial condition\s+([-+.\d]+)\s*V\b/i.exec(value);
    if (/^Capacitor$/i.test(what) && initial)
        set(result.lines[0] + ' IC=' + initial[1]);
    if (/^Voltage source$/i.test(what)) {
        const bias = /^([-+.\d]+)\s*V DC,\s*AC\b/i.exec(value);
        if (bias && tokens[3] === 'AC')
            set([...tokens.slice(0,3), 'DC', bias[1], ...tokens.slice(3)].join(' '));
        const pulse = /^pulse .*?\brise\s+([\d.]+\s*[munp]?)s,\s*duration\s+([\d.]+\s*[munp]?)s$/i.exec(value);
        if (pulse && tokens[3].startsWith('PULSE(')) {
            const [rise,width] = pulse.slice(1).map(s => N.magnitude(s));
            // A single surge. No repeat before the stated experiment ends.
            set([...tokens.slice(0,6), rise, rise, width, '1)'].join(' '));
        }
    }
    if (/^(Voltage|Current) source$/i.test(what)) {
        const peak = /^([\d.]+) V peak, ([\d.]+) Hz$/i.exec(value);
        if (peak) set(tokens.slice(0,3).join(' ') + ' SIN(0 ' + peak[1] + ' ' + peak[2] + ')');
        set(pulseTiming(result.lines[0], value));
    }
    if (/^SR Latch$/i.test(what)) {
        const [,s,r,q] = /^S input\s+(\w+)\s*,\s*reset\s+(\w+)\s*,\s*output\s+(\w+)$/i.exec(connect);
        set(x([s,r,q]));
    }
    if (/^DPDT Switch$/i.test(what)) {
        const pins = connect.replace(/^pins\s+/i,'').split(/\s*,\s*/).map(p => N.isGround(p) ? '0' : p);
        if (pins.length !== 5 || !pins.every(p => /^\w+$/.test(p))) throw Error('Check DPDT contacts ' + ref);
        set(x(pins));
    }
    if (/^XOR Gate$/i.test(what)) {
        const [,a,b,out] = /^inputs\s+(\w+)\s+and\s+(\w+)\s*,\s*output\s+(\w+)$/i.exec(connect);
        const source = parts.find(p => /^Voltage source$/i.test(p[1]) && N.terminals(p[3]).nodes[0] === a);
        const levels = source && /^pulse\s+0\s*V\s+to\s+([\d.]+)\s*V/i.exec(source[2]);
        set(x([a,b,out]) + (levels ? ' ' + levels[1] : ''));
    }
    if (/^VCO$/i.test(what)) {
        const [,ctl,out] = /^control\s+(\w+)\s*,\s*output\s+(\w+)$/i.exec(connect);
        const [,base,slope] = /^([\d.]+) MHz at 0 V,\s*([\d.]+) MHz\/V$/i.exec(value);
        set(x([ctl,out,'0']) + ' ' + base + 'MEG ' + slope + 'MEG');
    }
    if (tokens[4] === 'OPAMP' && /^Real Op-Amp$/i.test(value))
        set([...tokens.slice(0,4), 'REAL_OPAMP'].join(' '));
    else if (tokens[4] === 'OPAMP' && parts.some(p => /^VCC$/i.test(p[0]) && /^5 V DC$/i.test(p[2])) &&
             parts.some(p => /^VEE$/i.test(p[0]) && /^0 V DC$/i.test(p[2])))
        set([...tokens.slice(0,4), 'OPAMP_5V'].join(' '));
    if (tokens[4] === 'ANALOG_SWITCH' && /\b(charge|pump) phase\b/i.test(value))
        set([...tokens.slice(0,4), 'PUMP_SWITCH'].join(' '));
    // Named switching models supply device parameters when the author
    // specifies the MOSFET class but no geometry.
    if (tokens[4] === 'NMOS' && !/\bW\s*=/i.test(value)) {
        if (/low Rds/i.test(what)) set([...tokens.slice(0,4), 'POWER_NMOS'].join(' '));
        if (/logic level/i.test(value)) set([...tokens.slice(0,4), 'IRLZ44N'].join(' '));
    }
    if (tokens[4] === 'PMOS' && /^PMOS$/i.test(value) && parts.some(p =>
        /protection IC/i.test(p[1]) && p[3].split(/\s*,\s*/).slice(2,4).includes(tokens[2])))
        set([...tokens.slice(0,4), 'POWER_PMOS'].join(' '));
    if (tokens[4] === 'PMOS' && /low Rds/i.test(what) && !/\bW\s*=/i.test(value))
        set([...tokens.slice(0,4), 'POWER_PMOS'].join(' '));
    // A normalized 0..1 PWM command never crosses the 5 V switch threshold.
    if (tokens.at(-1) === 'ANALOG_SWITCH' && parts.some(p =>
        /^Voltage source$/i.test(p[1]) && N.terminals(p[3]).nodes[0] === tokens[3] &&
        /^pulse\s+0\s*V\s+to\s+1(?:\.0+)?\s*V\b/i.test(p[2])))
        set([...tokens.slice(0,4), 'LOGIC_POWER_SWITCH'].join(' '));
    if (tokens.at(-1) === 'PWM_DRIVEN_SWITCH' && tokens[4] === '0')
        set([...tokens.slice(0,-1), 'PWM_POWER_SWITCH'].join(' '));
    // Seed each lossless line at its driver's common mode before the
    // first propagating edge. An explicit line initial voltage wins.
    if (/^T/i.test(tokens[0]) && tokens.length === 5) {
        for (const part of parts.filter(p => /^Block /i.test(p[1]))) {
            const [, ...nets] = emit(part).lines[0].split(/\s+/);
            const model = nets.pop();
            const [first, supply] = {RS_485_DRIVER: [2,5], CAN_TRANSCEIVER: [2,4],
                                     LVDS_DRIVER: [1,3]}[model] || [];
            if (first === undefined || !nets.slice(first, first+2).includes(tokens[1])) continue;
            const rail = parts.find(p => /^Voltage source$/i.test(p[1]) &&
                N.terminals(p[3]).nodes[0] === nets[supply] && /^[.\d]+\s*V DC$/i.test(p[2]));
            if (rail) set(result.lines[0] + ' IC=' + (model === 'LVDS_DRIVER' ? 1.2 : parseFloat(rail[2])/2));
            break;
        }
    }
    return result;
}

// Transient setup, separate from the circuit. No stimulus or feedback changes.
const startup = {
    m05l15: 'external_bjt_caps', m05l24: 'external_bjt_caps',
    m08l07: 'cold_start', 'm13l01-3': 'cold_start', m17l02: 'cold_start',
    m09l01: 'cold_start zero_inductors', 'm09l01-3': 'cold_start zero_inductors',
    m17l17: 'neutral_plates', m22l04: 'electrical_only',
    m01l03: 'cold_start', m08l09: 'cold_start', m08l10: 'cold_start',
    m14l08: 'cold_start electrical_only', m17l18: 'cold_start',
    m18l02: 'electrical_only', m24l03: 'cold_start', m24l11: 'trapezoidal',
};

// Model assumptions given in the accompanying exercises. Only resolve
// unspecified device parameters. Never replace a stated geometry or pin.
function experimentModel(id, line, row) {
    const [ref, , value] = row;
    if ((id === 'm12l13' || id === 'm24l05') && /^Op-Amp$/i.test(value))
        return line.replace(/ OPAMP$/, ' REAL_OPAMP');
    // The crystal calculator specifies 10 MHz, Cm = 20 fF and C0 = 5 pF.
    // Rs is unspecified. Use an illustrative 40 ohms and leave RF intact.
    if (id === 'm09l03' && value === 'Crystal')
        return line.replace(/ CRYSTAL$/, ' CRYSTAL 40 12.665147955m 20f 5p');
    if (id === 'm12l14')
        return line.replace(/ OP_AMP_PSRR_MODELLED$/, ' PSRR_90DB_10K');
    if (id === 'm06l23' && /^PMOS$/i.test(value))
        return line.replace(/ PMOS W=10u L=1u LAMBDA=0\.04 VTO=0\.7 KP=110u$/, ' PMOS_20M');
    if (id === 'm26l01' && /^NMOS$/i.test(value))
        return line.replace(/ POWER_NMOS$/, ' NMOS_10M');
    // These exercises refer to the course's simplified mirror and bias
    // calculations (see EE Review tools/netlist.js and solve-op.js).
    if (['m05l11-4', 'm23l08'].includes(id) && /^Q/i.test(ref))
        return line.replace(/ (2N390[46]|NPN|PNP)$/, ' EM_$1');
    return line;
}

// The run instructions specify the initial clock phase separately from
// the part table. Preserve explicit delays and the specified pulse widths.
function initialPhase(id, line) {
    const delays = {m08l06: {va0: '5u', va1: '10u'}, m08l07: {vreset: '750u'},
                    m20l08: {vclk: '25n'}};
    const delay = delays[id]?.[line.split(/\s/)[0].toLowerCase()];
    return delay ? line.replace(/(PULSE\(\S+ \S+ )0 /, '$1' + delay + ' ') : line;
}

function variants(rows) {
    // A pulse and a sweep drive on the same two terminals are alternative experiments.
    // Split only this unambiguous pair. Never combine or remove other voltage sources.
    const sources = rows.filter(r => /^Voltage source$/i.test(r[1]));
    const pairs = [];
    for (const ac of sources.filter(r => /^AC\b/i.test(r[2]))) {
        const pins = N.terminals(ac[3]).nodes;
        for (const pulse of sources.filter(r => /^pulse\b/i.test(r[2]))) {
            const other = N.terminals(pulse[3]).nodes;
            if (pins.length === 2 && pins[0] === other[0] && pins[1] === other[1]) pairs.push({ac, pulse});
        }
    }
    if (pairs.length !== 1) return [['', rows]];
    return [['-ac', rows.filter(r => r !== pairs[0].pulse)],
            ['-tran', rows.filter(r => r !== pairs[0].ac)]];
}

for (const file of N.walk(lessons, []).sort()) {
    const source = path.relative(course, file).split(path.sep).join('/');
    const match = /module-(\d+)\/lesson-(\d+)\.html$/.exec(source);
    if (!match) continue;
    const html = fs.readFileSync(file, 'utf8');
    const title = N.text((/<h2[^>]*>([\s\S]*?)<\/h2>/i.exec(html) || [,''])[1]);
    N.tablesIn(html).forEach((rows, i) => {
        const tableId = 'm' + match[1] + 'l' + match[2] + (i ? '-' + (i + 1) : '');
        for (const [suffix, parts] of variants(rows)) {
            const id = tableId + suffix;
            const lines = [], gaps = [], refs = new Set();
            for (const row of parts) {
                const result = mode ? emit(row) : direct(row, parts);
                for (const line of result.lines) {
                    if (line.startsWith('*')) continue;
                    const ref = line.split(/\s/)[0].toLowerCase();
                    if (refs.has(ref) || /\b(?:undefined|NaN|Infinity)\b/.test(line))
                        throw Error(id + ' invalid or duplicate element ' + line);
                    refs.add(ref);
                    lines.push(mode ? line : initialPhase(id, experimentModel(id, line, row)));
                }
                // X lines go to the reader, which reports the ones it cannot place.
                for (const reason of result.unsupported)
                    if (!reason.includes(': subcircuit instance (')) gaps.push(reason);
            }
            if (lines.length !== parts.length) gaps.push('Check element count against the lesson');
            const {notes, elements} = mode ? require('./ee_labs')(id, lines, parts, N.magnitude)
                                           : {notes: [], elements: lines};
            if (!mode) {
                // "Between" gives no dot convention. Use the explicit figure caption
                // for this pair only, preserving terminal order and the sign of I(L2).
                if (id === 'm14l06' && /opposite dot positions/i.test(N.text(html)) &&
                    elements.includes('L1 in sw 500u') && elements.includes('L2 sec_a 0 50u')) {
                    const pair = elements.indexOf('K1 L1 L2 0.98');
                    if (pair >= 0) {
                        elements[pair] = 'K1 L1 L2 -0.98';
                        elements.unshift('* Opposite winding dots per lesson figure. Coupling magnitude 0.98.');
                    }
                }
                // Capture the surge's falling edge and recovery as well as the rise.
                const scope = {
                    'm05l11-4': '5m inp out', m05l35: '100m 3 4', m07l02: '5m in out',
                    m09l01: '10u steps=100000 collector', 'm09l01-3': '5u steps=50000 collector',
                    'm09l01-5': '10m out', m09l03: '10u in out', m11l02: '500u steps=40000 out1 out2',
                    m12l12: '3u steps=30000 gate drain source', m14l06: '500u steps=50000 sw out',
                    'm14l07-tran': '100u in out', m17l04: '1m in int comp',
                    m16l04: '2.2u steps=22000 gate_h gate_l sw filt', m17l02: '1m in sample hold out',
                    m20l08: '5u clk cs mosi miso', m22l04: '200u N2 N4',
                }[id] || require('./ee_labs').scopes[id];
                for (const option of startup[id]?.split(' ') || []) elements.push('.option ' + option);
                // Bare AC magnitudes use the simulator's 60 Hz preview tone.
                if (scope)
                    elements.push('.scope ' + (['m12l14','m22l05'].includes(id)
                        ? scope.replace(/^\S+/, '33.333333m') : scope));
            }
            const body = ['* ' + id + ' ' + title, '* ' + source + ' table ' + (i + 1),
                ...notes.map(n => '* LAB: ' + n), ...gaps.map(g => '* UNSUPPORTED: ' + g),
                ...elements, '.end', ''].join('\n');
            index.push({id, tableId, file: id + '.cir', source, title, gaps, notes, body});
        }
    });
}
if (!index.length) throw Error('No course tables found');
fs.mkdirSync(dest, {recursive: true});
if (fs.readdirSync(dest).length) throw Error('Choose an empty output directory to preserve existing decks');
for (const {file, body} of index) fs.writeFileSync(path.join(dest, file), body, {flag: 'wx'});
const manifest = index.map(({body, ...metadata}) => metadata);
fs.writeFileSync(path.join(dest, 'index.json'), JSON.stringify(manifest, null, 2) + '\n', {flag: 'wx'});
console.log(new Set(index.map(r => r.tableId)).size + ' tables, ' + index.length + ' decks in ' + dest);
