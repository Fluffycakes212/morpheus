#!/usr/bin/env python3
"""Menu for Morpheus multi-boot: tests this PC, fetches what is missing, then runs the fastboot and installer commands.

  morpheus_menu.py            test the PC, then show the menu
  morpheus_menu.py ROM.zip    ... and go straight to "Add a ROM"
  morpheus_menu.py --check    only test (and set up) the PC

Missing parts go into the folder _tools next to this script (nothing is installed in the system): fastboot from Google
(dl.google.com), pyusb / libusb-package / zstandard from PyPI. Never flashes lk."""
import hashlib, io, json, os, platform, re, shlex, shutil, stat, subprocess, sys, urllib.request, zipfile
HERE = os.path.dirname(os.path.abspath(__file__)); TOOLS = os.path.join(HERE, '_tools'); LIB = os.path.join(TOOLS, 'lib'); PT = os.path.join(TOOLS, 'platform-tools')
sys.path.insert(0, HERE)
import morpheus_install as M
WIN = os.name == 'nt'; GB = 1 << 30
PACKAGES = {'pyusb': '1.3.1', 'libusb-package': '1.0.30.1', 'zstandard': None}      # None = newest

def say(tag, text): print('  [%-4s] %s' % (tag, text), flush=True)

# ---------- test + set up this PC ----------
def download(url):
    with urllib.request.urlopen(urllib.request.Request(url, headers={'User-Agent': 'morpheus-menu'}), timeout=60) as r: return r.read()

def fits(name):
    """can this Python use that wheel?"""
    if not name.endswith('.whl'): return False
    py, abi, plat = name[:-4].split('-')[-3:]; cp = 'cp%d%d' % sys.version_info[:2]; m = platform.machine().lower()
    if not ('py3' in py.split('.') or (py == cp and abi == cp) or (abi == 'abi3' and py[:3] == 'cp3' and int(py[3:]) <= sys.version_info[1])): return False
    if plat == 'any': return True
    if WIN: return plat == {'amd64': 'win_amd64', 'arm64': 'win_arm64', 'x86': 'win32'}.get('amd64' if sys.maxsize > 1 << 32 and 'AMD64' in sys.version else m)
    if sys.platform == 'darwin': return 'macosx' in plat and (m in plat or 'universal2' in plat)
    return 'manylinux' in plat and m in plat

def get_package(name):
    v = PACKAGES[name]; d = json.loads(download('https://pypi.org/pypi/%s/%sjson' % (name, v + '/' if v else '')))
    f = next((u for u in d['urls'] if fits(u['filename'])), None)
    if not f: raise M.Stop('no %s package for this Python / system' % name)
    b = download(f['url'])
    if hashlib.sha256(b).hexdigest() != f['digests']['sha256']: raise M.Stop('%s: the download is damaged' % name)
    os.makedirs(LIB, exist_ok=True); zipfile.ZipFile(io.BytesIO(b)).extractall(LIB)

def get_fastboot():
    b = download('https://dl.google.com/android/repository/platform-tools-latest-%s.zip' % ('windows' if WIN else 'darwin' if sys.platform == 'darwin' else 'linux'))
    os.makedirs(TOOLS, exist_ok=True); zipfile.ZipFile(io.BytesIO(b)).extractall(TOOLS)
    if not WIN: os.chmod(os.path.join(PT, 'fastboot'), 0o755)

def fastboot_version():
    if os.path.isdir(PT):
        paths = os.environ['PATH'].split(os.pathsep)
        paths = [
            p for p in paths
            if os.path.normcase(os.path.abspath(p)) !=
               os.path.normcase(os.path.abspath(PT))
        ]
        os.environ['PATH'] = PT + os.pathsep + os.pathsep.join(paths)

    if not shutil.which('fastboot'):
        return 0

    say('INFO', 'Using Fastboot: ' + shutil.which('fastboot'))

    m = re.search(
        r'fastboot version (\d+)',
        subprocess.run(
            ['fastboot', '--version'],
            capture_output=True,
            text=True
        ).stdout
    )

    return int(m.group(1)) if m else 0

def usb_ok():
    r = subprocess.run(M.Phone().raw() + ['--check'], capture_output=True, text=True); return r.returncode == 0

def zstd_ok():
    if shutil.which('zstd'): return True
    return subprocess.run([sys.executable, '-c', 'import sys; sys.path.insert(0, sys.argv[1]); import zstandard', LIB], capture_output=True).returncode == 0

def check_pc():
    """test every part; fetch a missing one and test it again -> True when all work"""
    print('\nTesting this PC'); good = True
    say('OK' if sys.version_info >= (3, 8) else 'FAIL', 'Python %d.%d' % sys.version_info[:2]); good = sys.version_info >= (3, 8)
    for what, test, get, size in (('fastboot', lambda: fastboot_version() >= 34, get_fastboot, '8 MB'),
                                  ('USB access', usb_ok, lambda: (get_package('pyusb'), get_package('libusb-package')), '1 MB'),
                                  ('.zst ROM files', zstd_ok, lambda: get_package('zstandard'), '1 MB')):
        if test(): say('OK', what); continue
        say('....', '%s: missing or too old, downloading (about %s)' % (what, size))
        try: get(); ok = test(); why = 'still does not work after the download'
        except (OSError, M.Stop, zipfile.BadZipFile, ValueError) as e: ok, why = False, str(e)
        say('OK' if ok else 'FAIL', what + (': set up' if ok else ': ' + why)); good = good and ok
    free = shutil.disk_usage(HERE).free
    say('OK' if free > 21*GB else 'WARN', 'free space on this disk: %d GB%s' % (free//GB, '' if free > 21*GB else ' (up to 21 GB may be needed on the disk with the ROM zip)'))
    print('Everything this PC needs is ready.' if good else 'This PC is not ready yet, see FAIL above. Check the internet connection and try again.')
    return good

# ---------- phone ----------
def phone():
    """-> (slot, [(number, name, state, text)]); Stop with advice when it is not usable"""
    l = [x for x in subprocess.run(['fastboot', 'devices'], capture_output=True, text=True).stdout.splitlines() if x.strip()]
    if not l: raise M.Stop('no phone found.\n  - Choose Fastboot in the Morpheus menu on the phone and connect the USB cable\n  - Try another cable or USB port' +
                           ('\n  - Windows: install the Google USB driver, then Device Manager > the phone > Update driver >\n    "Android Bootloader Interface"' if WIN else ''))
    if any('no permissions' in x for x in l): raise M.Stop('Linux does not allow USB access to the phone. Ubuntu / Debian:\n  sudo apt install android-sdk-platform-tools-common\n  then unplug the phone and connect it again')
    if len(l) > 1: raise M.Stop('more than one phone is connected: leave only one')
    p = M.Phone()
    pr = p.run('getvar', 'product'); k = M.which(pr)
    if not k: raise M.Stop('this phone is not supported: only ' + ', '.join(M.PHONES.values()))
    M.PRODUCT = k
    m = re.search(r'current-slot: _?(\w)', p.run('getvar', 'current-slot')); slot = m.group(1) if m else '?'

    try:
        t = p.run('oem', 'rom', 'list')
    except M.Stop as e:
        raise M.Stop('Fastboot OEM command failed: ' + str(e))

    roms = [(int(a), b, c, d.strip()) for a, b, c, d in re.findall(r'(\d): (Main|ROM \d), (\w+)(?:, ([^\n]*))?', t)]
    if 'tables: ok' not in t: raise M.Stop('the partition table needs a repair: restart the phone once')
    return slot, roms

def show(slot, roms):
    print('\nPhone: %s, slot %s' % (M.PHONES[M.PRODUCT], slot))
    for n, name, state, text in roms: print('  %d  %-6s %-11s %s' % (n, name, state, text))
    if len(roms) == 1: print('  The storage is not split yet. On the phone: Select ROM > ROM storage > Split storage.\n  THE SPLIT ERASES ALL APPS, PHOTOS AND FILES ON MAIN. Back up to a PC first.')
    if slot != 'a': print('  Slot %s is active: multi-boot works from slot a only (see the slot b note in the guide).' % slot)

def ready():
    slot, roms = phone(); show(slot, roms)
    if slot != 'a': raise M.Stop('this only works from slot a. Nothing was changed')
    return roms

def pick(roms, ok, question, none):
    l = [r for r in roms if ok(r)]
    if not l: raise M.Stop(none)
    print()
    for n, name, state, _ in l: print('  %d  %s (%s)' % (n, name, state))
    a = input(question + ' Number, or Enter to go back: ').strip()
    if not a: return None
    r = next((r for r in l if str(r[0]) == a), None)
    if not r: raise M.Stop('"%s" is not in the list' % a)
    return r

def ask_zip(z=None):
    z = z or input('Drag the ROM zip into this window (or type its path) and press Enter: ').strip()
    if not z: return None
    if not os.path.isfile(z):                   # the terminal adds quotes or backslashes
        z = z.strip('"\'') if WIN else (shlex.split(z) or [''])[0]
    if not os.path.isfile(z): raise M.Stop('file not found: ' + z)
    if not zipfile.is_zipfile(z): raise M.Stop('this is not a zip file: ' + os.path.basename(z))
    return z

def sure(text): print('\n' + text); return input('Type "yes" to go on: ').strip() == 'yes'
def installer(z, n, *more): return subprocess.call([sys.executable, os.path.join(HERE, 'morpheus_install.py'), z, '--rom', str(n), *more])

def add(z=None):
    roms = ready()
    r = pick(roms, lambda r: r[0] > 1 and r[2] in ('empty', 'ready'), 'Install into which ROM? What is in it will be ERASED.', 'there is no ROM to install into (the active ROM and Main can\'t be used)')
    z = r and ask_zip(z)
    if z: installer(z, r[0])

def update():
    roms = ready()
    print('\nThe zip must be a newer version of the SAME ROM. Back up your files first. Not tested on a real phone yet.')
    r = pick(roms, lambda r: r[2] == ('active' if r[0] == 1 else 'ready'), 'Update which ROM?', 'no ROM can be updated now (Main must be active, an extra ROM must not be)')
    z = r and ask_zip()
    if z: installer(z, r[0], '--keep-data')

def switch():
    roms = ready()
    r = pick(roms, lambda r: r[2] == 'ready', 'Switch to which ROM?', 'there is no other installed ROM')
    if r and sure('The phone will restart into %s. Nothing is erased.' % r[1]): print(M.Phone().run('oem', 'rom', 'select', str(r[0])))

def wipe():
    roms = ready()
    r = pick(roms, lambda r: r[0] > 1 and r[2] in ('ready', 'empty'), 'Erase the data of which ROM?', 'no ROM can be erased now (not Main, not the active one)')
    if r and sure('ALL apps, photos and files of %s will be ERASED. The ROM itself stays.' % r[1]): print(M.Phone().run('oem', 'rom', 'wipe', str(r[0]), 'yes'))

def restart(): phone(); print(M.Phone().run('reboot'))

MENU = [('Show my ROMs', lambda: show(*phone())), ('Add a ROM', add), ('Update a ROM, keep its data', update), ('Switch to another ROM', switch),
        ("Erase a ROM's data", wipe), ('Restart the phone', restart), ('Test this PC again', check_pc)]

def guarded(f, *a):
    try: f(*a)
    except M.Stop as e: print('\nSTOPPED: %s' % e)

def main(a):
    if a[:1] in (['-h'], ['--help']): print(__doc__); return 0
    print('MORPHEUS multi-boot menu')
    ok = check_pc()
    if a[:1] == ['--check']: return 0 if ok else 1
    if not ok: return 1
    try:
        if a: guarded(add, a[0])
        while True:
            print('\nMENU')
            for i, (t, _) in enumerate(MENU, 1): print('  %d  %s' % (i, t))
            print('  0  Exit'); c = input('Choose: ').strip()
            if c == '0': return 0
            if c.isdigit() and 1 <= int(c) <= len(MENU): guarded(MENU[int(c) - 1][1])
            else: print('Type a number from 0 to %d.' % len(MENU))
    except (EOFError, KeyboardInterrupt): print(); return 0
if __name__ == '__main__': sys.exit(main(sys.argv[1:]))
