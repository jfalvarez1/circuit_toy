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
                const result = emit(row);
                for (const line of result.lines) {
                    if (line.startsWith('*')) continue;
                    const ref = line.split(/\s/)[0].toLowerCase();
                    if (refs.has(ref) || /\b(?:undefined|NaN|Infinity)\b/.test(line))
                        throw Error(id + ' invalid or duplicate element ' + line);
                    refs.add(ref);
                    lines.push(line);
                }
                // X lines go to the reader, which reports the ones it cannot place.
                for (const reason of result.unsupported)
                    if (!reason.includes(': subcircuit instance (')) gaps.push(reason);
            }
            if (lines.length !== parts.length) gaps.push('Check element count against the lesson');
            const {notes, elements} = mode ? require('./ee_labs')(id, lines, parts, N.magnitude)
                                           : {notes: [], elements: lines};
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
