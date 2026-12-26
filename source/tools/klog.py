#!/usr/bin/env python3
"""Kernel logs saved by Morpheus (Settings > Boot options > Kernel log), read from the PC with the phone in fastboot.

The kernel writes its log into the expdb partition while it runs: 20 slots of 3 MB from expdb + 16 MB, one per start
(4 KB header, 1 MB from the start, 2 MB ring with the latest lines). This lists them and writes one as text:

    .venv/bin/python -I tools/klog.py                 # list the saved starts, newest first
    .venv/bin/python -I tools/klog.py 42 out.txt      # start 42 as text ("last" = the newest)
    .venv/bin/python -I tools/klog.py --file expdb.img [...]   # from a copy of expdb instead of the phone
"""
import os, sys, struct, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

BASE, SLOT, BOOT, N = 0x1000000, 0x300000, 0x100000, 20
F = 'magic ver seq rom t_start slot_size boot_sz a_used b_pos b_wrap ended saves last_ms lost mode crash'.split()


def reader(path):
    if path:
        f = open(path, 'rb')
        return lambda off, n: (f.seek(off), f.read(n))[1]
    import fbfetch
    dev = fbfetch.open_fastboot()
    def rd(off, n):
        b = bytearray()
        st, msg = fbfetch.command(dev, 'fetch:expdb:%#x:%#x' % (off, n), b.extend)
        if st != 'OKAY':
            sys.exit('fetch failed: %s %s' % (st, msg))
        return bytes(b)
    return rd


def head(b):
    h = dict(zip(F, struct.unpack_from('<8s15I', b)))
    ok = h['magic'] == b'MORPHLG1' and h['ver'] == 1 and h['slot_size'] == SLOT and h['boot_sz'] == BOOT and h['seq']
    return h if ok else None


def text(h, s):                     # = kl_text in build/sd/ovl/klog.c
    a = s[4096:4096 + h['a_used']].rstrip(b' ')
    r = s[4096 + BOOT:]
    if h['a_used'] < BOOT or not (h['b_wrap'] or h['b_pos']):
        b = b''
    elif h['b_wrap']:
        b = r[h['b_pos']:] + r[:h['b_pos']]
        b = b'\n[... older lines were dropped ...]\n' + b[b.index(b'\n') + 1:]
    else:
        b = r[:h['b_pos']]
    return a + b


def when(h):
    return time.strftime('%Y-%m-%d %H:%M UTC', time.gmtime(h['t_start'])) if h['t_start'] else 'clock unknown'


def end(h):
    s = h['last_ms'] // 1000
    d = '%u s' % s if s < 120 else '%u min' % (s // 60)
    if not h['ended'] and h['crash'] == 1: return 'CRASHED after ' + d + ', saved at the crash'
    return {1: 'ended normally', 2: 'powered off', 3: 'halted'}.get(h['ended'], 'STOPPED (crash, freeze or power loss)') + ' after ' + d


def main():
    a = sys.argv[1:]
    path = None
    if a[:1] == ['--file']:
        path, a = a[1], a[2:]
    rd = reader(path)
    hs = []
    for i in range(N):
        h = head(rd(BASE + i * SLOT, 4096))
        if h:
            hs.append((i, h))
    hs.sort(key=lambda x: -x[1]['seq'])
    if not a:
        if not hs:
            print('no kernel log saved (Settings > Boot options > Kernel log is off, or the kernel was not known)')
        for i, h in hs:
            print('start %-5u ROM %u  %s  %s, %u saves%s' % (h['seq'], h['rom'], when(h), end(h), h['saves'], ', some failed' if h['lost'] else ''))
        return
    want = hs[0][1]['seq'] if a[0] == 'last' and hs else int(a[0])
    for i, h in hs:
        if h['seq'] == want:
            t = text(h, rd(BASE + i * SLOT, SLOT))
            hdr = 'Morpheus kernel log, start %u, ROM %u, %s, %s\n\n' % (h['seq'], h['rom'], when(h), end(h))
            out = a[1] if len(a) > 1 else 'klog_%u.txt' % h['seq']
            open(out, 'wb').write(hdr.encode() + t)
            print('%s: %u bytes' % (out, len(t)))
            return
    sys.exit('start %s is not saved' % a[0])


if __name__ == '__main__':
    main()
