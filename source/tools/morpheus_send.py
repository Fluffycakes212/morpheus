#!/usr/bin/env python3
"""Send a file to the phone's SD card over USB (Morpheus 2.2 or a developer build, phone in fastboot mode).
If Android does not mount the card, a ROM zip or a Morpheus .bin can't be copied there from a PC any other way.
The file lands in MORPHEUS/UPDATES/ on the card, where Morpheus lists it (ROM page > Update from a ROM zip, Tools > Update Morpheus).

    tools/morpheus_send.py FILE [--name NAME] [-s SERIAL]

How: a small header (size, SHA-256, name) is staged and `oem morpheus put begin` makes MORPHEUS/UPDATES/<name>.part with all its space;
then the file goes in 64 MB pieces (`fastboot stage` + `oem morpheus put <offset>`), each written and read back on the phone; at the end
`oem morpheus put end` checks the SHA-256 of the whole file and renames it. A transfer that stops leaves <name>.part (never listed as a
zip): run the command again, it starts over. Ctrl-C deletes the unfinished file. Needs the `fastboot` program."""
import argparse, hashlib, os, struct, subprocess, sys, tempfile, time

PIECE = 64 << 20
BAD = '/\\:*?"<>|'

class Stop(Exception): pass

class Phone:
    def __init__(s, serial=None): s.base = ['fastboot'] + (['-s', serial] if serial else [])
    def run(s, *a):
        r = subprocess.run(s.base + list(a), capture_output=True, text=True)
        out = (r.stdout + r.stderr).strip()
        if r.returncode or 'FAILED' in out:
            why = [l for l in out.splitlines() if 'FAILED' in l or 'remote:' in l]
            raise Stop('fastboot %s: %s' % (' '.join(a), (why or out.splitlines() or ['?'])[-1]))
        return out

def short(name):
    """42 letters at most (the menu shows long names up to 47 with '.part'), extension kept"""
    if len(name) <= 42: return name
    b, e = os.path.splitext(name); return b[:42 - len(e)] + e

def send(path, name, ph, out=print):
    size = os.path.getsize(path)
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(8 << 20), b''): h.update(b)
    if any(c in name for c in BAD) or name.startswith('.') or not name: raise Stop('bad file name: %r' % name)
    v = ph.run('oem', 'morpheus', 'version')
    if 'dev' not in v: raise Stop('this Morpheus has no file transfer (developer build needed): %s' % v.splitlines()[0])
    tmp = tempfile.mkdtemp(prefix='morpheus-send-'); hp, pp = os.path.join(tmp, 'head'), os.path.join(tmp, 'piece')
    try:
        open(hp, 'wb').write(b'MPUT1\0\0\0' + struct.pack('<Q', size) + h.digest() + name.encode() + b'\0')
        ph.run('stage', hp); ph.run('oem', 'morpheus', 'put', 'begin')
        out('%s -> MORPHEUS/UPDATES/%s (%.1f MB)' % (path, name, size / 1e6))
        t0 = time.time(); done = 0
        try:
            with open(path, 'rb') as f:
                while done < size:
                    b = f.read(PIECE); open(pp, 'wb').write(b)
                    ph.run('stage', pp); ph.run('oem', 'morpheus', 'put', '%#x' % done)
                    done += len(b); el = time.time() - t0
                    out('  %5.1f %%  %.0f of %.0f MB  %.1f MB/s' % (done * 100 / size, done / 1e6, size / 1e6, done / 1e6 / max(el, 0.1)))
            r = ph.run('oem', 'morpheus', 'put', 'end')
        except KeyboardInterrupt:
            try: ph.run('oem', 'morpheus', 'put', 'cancel')
            except Stop: pass
            raise Stop('stopped: the unfinished file was deleted')
        out('done: SHA-256 checked on the phone (%s)' % h.hexdigest()[:16])
        return r
    finally:
        for p in (hp, pp):
            if os.path.exists(p): os.remove(p)
        os.rmdir(tmp)

def main():
    a = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    a.add_argument('file'); a.add_argument('--name', help='name on the card (default: the file name)'); a.add_argument('-s', dest='serial')
    o = a.parse_args()
    try:
        name = short(o.name or os.path.basename(o.file))
        if not os.path.isfile(o.file): raise Stop('no such file: %s' % o.file)
        send(o.file, name, Phone(o.serial))
    except Stop as e:
        print('error:', e); sys.exit(1)

if __name__ == '__main__': main()
