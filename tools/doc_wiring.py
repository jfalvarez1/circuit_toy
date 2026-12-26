"""The circuits page has to say what the app says.

docs/CIRCUITS.md names every built-in circuit with its short name, most of them in a list with one line each, and
docs/SCHEMATICS.md links a drawing of each. Both were written by hand from the table in src/circuits.c and then drifted
from it: a positive clamper was called a negative one, and a circuit with a delay line was described as a ladder.

This reads the table and the two pages, and exits 1 for each circuit that a page leaves out or invents, and for each line of
the list that says something else than the app. `--write` puts the app's words into the list. A circuit may have a text of
several lines or a section of its own instead: then only its two names are compared.

It also reads the tables of pictures on every page. GitHub sizes the columns of a plain table from the pictures in it, so
three sizes of screenshot made one column half as wide again as the other. Every cell has to state its width, and the
pictures of one table have to have one size.
"""
import glob
import html
import os
import re
import struct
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



def size(path):
    with open(path, 'rb') as f:
        head = f.read(24)
    if head[:8] == b'\x89PNG\r\n\x1a\n':
        return struct.unpack('>II', head[16:24])
    return struct.unpack('<HH', head[6:10]) if head[:3] == b'GIF' else None


pictures = 0
for path in ['README.md'] + sorted(p.replace('\\', '/') for p in glob.glob('docs/*.md')):
    text = read(path)
    if re.search(r'^\|.*!\[', text, re.M):
        wrong.append('%s has pictures in a plain table, whose columns follow the pictures: use <td width="50%%">' % path)
    for rows in re.findall(r'<table>.*?</table>', text, re.S):
        cells = [c for c in re.findall(r'<td([^>]*)>(.*?)</td>', rows, re.S) if '<img' in c[1]]
        names = [n for _, c in cells for n in re.findall(r'<img[^>]*src="([^"]+)"', c)]
        found = [os.path.normpath(os.path.join(os.path.dirname(path), n)) for n in names]
        wrong += ['%s shows %s, which is not there' % (path, n) for n, f in zip(names, found) if not os.path.isfile(f)]
        sizes = {f: size(f) for f in found if os.path.isfile(f)}
        if cells and len({re.sub(r'.*width="(\d+%)".*|.*', r'\1', a) for a, _ in cells} | {''}) != 2:
            wrong.append('%s has a table of pictures whose cells do not all state one width: %s' % (path, names[0]))
        if len(set(sizes.values())) > 1:
            wrong.append('%s has pictures of %d sizes in one table: %s' % (path, len(set(sizes.values())), ', '.join(
                '%s %dx%d' % ((os.path.basename(f),) + s) for f, s in sizes.items())))
        pictures += len(names)

if '--write' in sys.argv:
    with open(os.path.join('docs', 'CIRCUITS.md'), 'w', encoding='utf-8', newline='') as f:
        f.write(page[:a] + '\n'.join(lines) + page[b:])
for w in wrong:
    print('[FAIL] doc-wiring  ' + w)
print('doc-wiring: %d circuits, %d on the page, %d drawn, %d pictures in tables, %d wrong'
      % (len(table), len(listed), len(drawn), pictures, len(wrong)))
sys.exit(1 if wrong else 0)
