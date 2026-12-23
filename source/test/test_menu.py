#!/usr/bin/env python3
# Test of tools/morpheus_menu.py with a pretend phone: which command every menu item runs, and that nothing runs without a "yes".
import sys, os, io, builtins, contextlib, tempfile, zipfile, subprocess
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, os.path.join(HERE, '..', 'tools')); import morpheus_menu as U
fails = 0; T = tempfile.mkdtemp(prefix='morpheus-menu-'); Z = os.path.join(T, 'my rom.zip')
with zipfile.ZipFile(Z, 'w') as z: z.writestr('a', 'b')
A = ['1: Main, active, system 10.2 GB, data 150 GB', '2: ROM 2, ready, system 10.2 GB, data 36.8 GB', '3: ROM 3, empty, system 10.2 GB, data 36.8 GB']
B = ['1: Main, ready, x', '2: ROM 2, active, x', '3: ROM 3, incomplete, x']
def go(answers, roms=A, args=(), slot='a', devices='1 fastboot\n', product='x6833b_h894', tables='ok', pc=True):
    ran = []; ans = iter(answers); out = io.StringIO()
    class R: returncode = 0; stderr = ''
    def run(c, **k):
        r = R(); a = c[1:]; r.stdout = ''
        if a == ['devices']: r.stdout = devices
        elif a == ['getvar', 'product']: r.stdout = 'product: ' + product
        elif a == ['getvar', 'current-slot']: r.stdout = 'current-slot: ' + slot
        elif a == ['oem', 'rom', 'list']: r.stdout = ''.join('(bootloader) %s\n' % l for l in roms) + '(bootloader) empty space: 0 GB; tables: ' + tables
        else: ran.append(' '.join(a))
        return r
    def call(c, **k): ran.append(' '.join(['INSTALL'] + c[2:])); return 0
    def ask(q=''):
        out.write(q)
        try: return next(ans)
        except StopIteration: raise EOFError
    old = subprocess.run, subprocess.call, builtins.input, U.check_pc; subprocess.run, subprocess.call, builtins.input, U.check_pc = run, call, ask, lambda: pc
    try:
        with contextlib.redirect_stdout(out): rc = U.main(list(args))
    finally: subprocess.run, subprocess.call, builtins.input, U.check_pc = old
    return ran, out.getvalue(), rc
def check(n, c, d=''):
    global fails; fails += not c; print('%s  %-66s %s' % ('PASS' if c else 'FAIL', n, d if not c else ''))
def t(name, want, text, *a, **k): r = go(*a, **k); check(name, r[0] == want and text in r[1], r)
t('show: lists the ROMs, writes nothing', [], 'ROM 3  empty', ['1', '0'])
t('add: ROM 3', ['INSTALL %s --rom 3' % Z], 'will be ERASED', ['2', '3', Z])
t('add: zip dragged onto the file', ['INSTALL %s --rom 3' % Z], '', ['3'], args=[Z])
for q in ("'%s'" % Z, Z.replace(' ', '\\ '), '"%s"' % Z): t('add: path as a terminal writes it: ' + q[-14:], ['INSTALL %s --rom 3' % Z], '', ['2', '3', q + ' '])
t('add: Main refused', [], 'not in the list', ['2', '1'])
t('add: active extra ROM and incomplete ROM refused', [], 'no ROM to install into', ['2'], roms=B)
t('add: Enter goes back', [], '', ['2', ''])
t('add: missing file', [], 'file not found', ['2', '3', '/no/such.zip'])
t('add: not a zip', [], 'not a zip', ['2', '3', __file__])
t('update: active Main keeps its data', ['INSTALL %s --rom 1 --keep-data' % Z], 'SAME ROM', ['3', '1', Z])
t('update: extra ROM keeps its data', ['INSTALL %s --rom 2 --keep-data' % Z], '', ['3', '2', Z])
t('update: empty ROM refused', [], 'not in the list', ['3', '3'])
t('update: Main refused while it is not active', [], 'no ROM can be updated', ['3'], roms=B)
t('switch: yes', ['oem rom select 2'], 'Nothing is erased', ['4', '2', 'yes'])
t('switch: no', [], '', ['4', '2', 'no'])
t('switch: empty ROM refused', [], 'not in the list', ['4', '3'])
t('erase data: yes', ['oem rom wipe 2 yes'], 'will be ERASED', ['5', '2', 'yes'])
t('erase data: anything else than yes', [], '', ['5', '2', 'y'])
t('erase data: Main refused', [], 'not in the list', ['5', '1', 'yes'])
t('restart', ['reboot'], '', ['6'])
t('wrong menu number', [], 'Type a number', ['9', 'x', '0'])
t('X678B: named in the list, add works', ['INSTALL %s --rom 3' % Z], 'Note 30 Pro (X678B)', ['2', '3', Z], product='x678b_h894')
t('LH7n: named in the list, add works', ['INSTALL %s --rom 3' % Z], 'POVA 5 (LH7n)', ['2', '3', Z], product='lh7n_h894')
t('not split yet: warning about the data', [], 'THE SPLIT ERASES ALL', ['1'], roms=A[:1])
for what, k, w in (('no phone', dict(devices=''), 'no phone found'), ('no permission', dict(devices='1  no permissions; see x\n'), 'does not allow'), ('two phones', dict(devices='1 fastboot\n2 fastboot\n'), 'more than one'),
                   ('other phone', dict(product='x6812b_h6117'), 'not supported'), ('table damaged', dict(tables='NOT ok'), 'repair')): t(what + ': stops with advice', [], w, ['5', '2', 'yes'], **k)
for n, i in (('add', '2'), ('update', '3'), ('switch', '4'), ('erase', '5')): t('slot b: %s refused' % n, [], 'only works from slot a', [i, '2', Z if i < '4' else 'yes', 'yes'], slot='b')
r = go([], pc=False); check('PC not ready: no menu', r[2] == 1 and 'MENU' not in r[1], r)
import shutil; shutil.rmtree(T); print('menu: %s' % ('all passed' if not fails else '%d FAILED' % fails)); sys.exit(1 if fails else 0)
