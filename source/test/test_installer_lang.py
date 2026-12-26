#!/usr/bin/env python3
# Installer texts (tools/morpheus_lang.txt): every text the code shows has all 4 translations, the same %s / %d in the same order, nothing left over.
# --list prints the texts without a translation.
import ast, os, re, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__)); D = os.path.join(HERE, '..', 'tools'); sys.path.insert(0, D)
import morpheus_lang as G
SPEC = re.compile(r'%[-#0-9.]*[a-zA-Z%]'); used = []
def strings(n):
    if isinstance(n, ast.Constant) and isinstance(n.value, str): return [n.value]
    if isinstance(n, ast.IfExp): return strings(n.body) + strings(n.orelse)
    return []
for f in ('morpheus_menu.py', 'morpheus_install.py'):
    t = ast.parse(open(os.path.join(D, f), encoding='utf-8').read())
    for n in ast.walk(t):
        if isinstance(n, ast.Call) and isinstance(n.func, ast.Name):
            if n.func.id in ('L', 'P', 'T') and n.args: used += strings(n.args[0])
            if n.func.id == 'pick': used += strings(n.args[2]) + strings(n.args[3])
        if isinstance(n, ast.Assign) and getattr(n.targets[0], 'id', '') == 'MENU': used += [e.elts[0].value for e in n.value.elts if not e.elts[0].value.startswith('Language')]
used = list(dict.fromkeys(used + ['active', 'ready', 'empty', 'incomplete']))
if '--list' in sys.argv: [print('= ' + u.replace('\n', '\\n')) for u in used if u not in G.TABLE]; sys.exit()
bad = [('not translated', u) for u in used if u not in G.TABLE] + [('not used', k) for k in G.TABLE if k not in used]
for k, t in G.TABLE.items():
    for c in G.CODES[1:]:
        v = t.get(c)
        if not v: bad.append((c + ' missing', k)); continue
        if SPEC.findall(v) != SPEC.findall(k): bad.append((c + ' other %s', k))
        if v.count('\n') != k.count('\n') or (v[0] == '\n') != (k[0] == '\n') or v[-1:].isspace() != k[-1:].isspace(): bad.append((c + ' other line breaks', k))
        if 'yes' in k and '"yes"' in k and '"yes"' not in v: bad.append((c + ' must say "yes"', k))
        if any(ord(x) >= 0x400 and ord(x) < 0x530 for x in v) != (c == 'ru') and re.search('[a-z]{3}', SPEC.sub('', k)): bad.append((c + ' wrong alphabet', k))
for b in bad: print('FAIL ', *b)
for c, want in (('fil_PH.UTF-8', 'fil'), ('id_ID.UTF-8', 'id'), ('ru_RU.UTF-8', 'ru'), ('tr_TR.UTF-8', 'tr'), ('en_US.UTF-8', 'en'), ('de_DE.UTF-8', 'en'), ('C', 'en')):
    e = {k: v for k, v in os.environ.items() if k not in ('MORPHEUS_LANG', 'LC_ALL', 'LC_MESSAGES')}
    r = subprocess.run([sys.executable, '-c', 'import sys; sys.path.insert(0, sys.argv[1]); import morpheus_lang as G; G.SAVED = ""; G.use(G.start_language()); print(G.LANG)', D], env=dict(e, LANG=c, MORPHEUS_LANG=''), capture_output=True, text=True).stdout.strip()
    if not os.path.exists(G.SAVED) and r != want: bad.append(1); print('FAIL  PC language', c, r)
print('installer texts: %d, 4 languages, %s' % (len(used), 'all passed' if not bad else '%d problems' % len(bad))); sys.exit(bool(bad))
