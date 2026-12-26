"""The circuits page has to say what the app says.

docs/CIRCUITS.md names every built-in circuit with its short name, most of them in a list with one line each, and
docs/SCHEMATICS.md links a drawing of each. Both were written by hand from the table in src/circuits.c and then drifted
from it: a positive clamper was called a negative one, and a circuit with a delay line was described as a ladder.

This reads the table and the two pages, and exits 1 for each circuit that a page leaves out or invents, and for each line of
the list that says something else than the app. `--write` puts the app's words into the list. A circuit may have a text of
several lines or a section of its own instead: then only its two names are compared.
"""
import html
import os
import re
import sys

os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))

STRING = r'"((?:[^"\\]|\\.)*)"'
ROW = re.compile(r'\[CIRCUIT_(\w+)\]\s*=\s*\{\s*' + STRING + r',\s*' + STRING + r',\s*' + STRING + r',\s*TG_\w+\s*\}')
BULLET = re.compile(r'^- \*\*(.+?)\*\* \(`(.+?)`\) - (.*)$')


def read(path):
    with open(path, encoding='utf-8', newline='') as f:
        return f.read()


source = read(os.path.join('src', 'circuits.c'))
start = source.index('template_info[] = {')
table = {}
for key, name, short, says in ROW.findall(source[start:source.index('\n};', start)]):
    if key != 'NONE':
        table[name.replace('\\"', '"')] = (short, says.replace('\\"', '"'))

page = read(os.path.join('docs', 'CIRCUITS.md'))
a = page.index('## All circuits')
b = page.index('\n## ', a)
wrong, lines = [], page[a:b].split('\n')
for i, line in enumerate(lines):
    m = BULLET.match(line.rstrip('\r'))
    if not m:
        continue
    name, short, says = m.groups()
    longer = i + 1 < len(lines) and lines[i + 1].startswith('  ')
    if name not in table:
        wrong.append('docs/CIRCUITS.md lists "%s", which the app does not have' % name)
    elif not longer and (short, says) != table[name]:
        wrong.append('docs/CIRCUITS.md, "%s": "%s" and not "%s"' % (name, says, table[name][1]))
        lines[i] = '- **%s** (`%s`) - %s' % ((name,) + table[name]) + ('\r' if line.endswith('\r') else '')
listed = {n: s for n, s in re.findall(r'^- \*\*(.+?)\*\* \(`(.+?)`\)', page, re.M) if n in table}
wrong += ['docs/CIRCUITS.md leaves out "%s" (`%s`)' % (n, table[n][0]) for n in table if listed.get(n) != table[n][0]]

drawn = {html.unescape(n) for n in re.findall(r'^- \[(.+?)\]\(schematics/', read(os.path.join('docs', 'SCHEMATICS.md')), re.M)}
wrong += ['docs/SCHEMATICS.md has no drawing of "%s"' % n for n in table if n not in drawn]
wrong += ['docs/SCHEMATICS.md draws "%s", which the app does not have' % n for n in sorted(drawn) if n not in table]
if len(table) < 200:
    wrong.append('only %d circuits were read from src/circuits.c, so this check no longer reads its table' % len(table))

if '--write' in sys.argv:
    with open(os.path.join('docs', 'CIRCUITS.md'), 'w', encoding='utf-8', newline='') as f:
        f.write(page[:a] + '\n'.join(lines) + page[b:])
for w in wrong:
    print('[FAIL] doc-wiring  ' + w)
print('doc-wiring: %d circuits, %d on the page, %d drawn, %d wrong' % (len(table), len(listed), len(drawn), len(wrong)))
sys.exit(1 if wrong else 0)
