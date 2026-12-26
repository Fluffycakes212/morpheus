# Made-up and real log text for the emulator's log cases: kernel logs in the saver's slots, preloader + lk logs in RAM and in expdb's ring.
import os, struct, zlib, random
import bootimg as BI
KB_, KS_, KA_ = 16 << 20, 3 << 20, 1 << 20
def slot(e, seq, rom, mode, ended, last_ms, text, t0=1797500000 + 3600):
    h = struct.pack('<8s14I', b'MORPHLG1', 1, seq, rom, t0 + seq*600, KS_, KA_, len(text), 0, 0, ended, 9, last_ms, 0, mode); o = KB_ + seq % 20*KS_; e[o:o + 4096] = h.ljust(4096, b'\0'); e[o + 4096:o + 4096 + len(text)] = text
def kernel(panic=True, crash=True, warn=True, n=1700):
    L = [(6, 0.0, 'Booting Linux on physical CPU 0x0000000000 [0x412fd050]'), (5, 0.0, 'Linux version 5.10.209-Trinity (build@host) (clang) #1 SMP PREEMPT'), (6, .241117, 'cpuidle: using governor menu'), (6, 1.204511, 'ufshcd-mtk 112b0000.ufshci: link up'),
         (6, 2.004133, 'EXT4-fs (dm-5): mounted filesystem with ordered data mode. Opts: errors=panic')]
    L += [(6, 3 + i*.005, 'init: service number %d started, a plain message that is nothing special' % i) for i in range(n)]
    if warn: L += [(4, 1.38802, 'mtk-pmic: battery temp not ready, retry'), (3, 3.018442, 'tpd: touch firmware load failed (-2), the file ilitek_ts_fw.bin was not found, trying again in 500 ms'), (4, 3.481201, 'binder: 812:812 transaction failed 29189'), (3, 5.102855, 'mali 13000000.mali: GPU fault 0x80000c4')]
    if crash: L += [(4, 22.104, '------------[ cut here ]------------'), (4, 22.104001, 'WARNING: CPU: 5 PID: 733 at drivers/sample/cam.c:412 cam_stop+0x88/0xa0'), (4, 22.104019, 'Modules linked in: sample_drv(O) wlan_drv(O)'), (4, 22.10402, 'CPU: 5 PID: 733 Comm: cameraserver Tainted: G        W  O      5.10.209-Trinity #1'),
                    (4, 22.10403, 'Hardware name: Infinix X6833B (DT)'), (4, 22.104036, 'pc : cam_stop+0x88/0xa0'), (4, 22.10404, 'x29: ffffffc012a3bd10 x28: 0000000000000000 '), (4, 22.10405, 'Call trace:'), (4, 22.104051, ' cam_stop+0x88/0xa0'), (4, 22.104052, ' cam_ioctl+0x1c4/0x5d0'), (4, 22.104055, '---[ end trace 5f2c1a7be09d3344 ]---')]
    if warn: L += [(4, 30.502117, 'thermal: cpu zone 72 C, throttling')]
    if panic: L += [(1, 41.0, 'Unable to handle kernel NULL pointer dereference at virtual address 0000000000000018'), (1, 41.000004, 'Mem abort info:'), (1, 41.000005, '  ESR = 0x96000005'), (1, 41.000006, '  CM = 0, WnR = 0'), (0, 41.000012, 'Internal error: Oops: 96000005 [#1] PREEMPT SMP'),
                    (4, 41.00002, 'CPU: 3 PID: 1204 Comm: kworker/3:1 Tainted: G        W  O      5.10.209-Trinity #1'), (4, 41.000031, 'Hardware name: Infinix X6833B (DT)'), (4, 41.00004, 'pc : sample_work+0x4c/0x120 [sample_drv]'), (4, 41.000047, 'lr : process_one_work+0x1d4/0x490'), (6, 41.00005, 'wlan: a line of another processor in between'),
                    (4, 41.00006, 'Call trace:')] + [(4, 41.000066 + i*1e-6, ' ' + f) for i, f in enumerate(('sample_work+0x4c/0x120 [sample_drv]', 'process_one_work+0x1d4/0x490', 'worker_thread+0x278/0x4e0', 'kthread+0x158/0x1b0', 'ret_from_fork+0x10/0x30'))] + [(4, 41.0001, '---[ end trace 5f2c1a7be09d3345 ]---'),
                    (0, 41.00012, 'Kernel panic - not syncing: Oops: Fatal exception'), (2, 41.000131, 'SMP: stopping secondary CPUs')]
    L.sort(key=lambda x: x[1]); return ''.join('<%d>[%5d.%06d][%5s] %s\n' % (l, int(t), round((t % 1)*1e6), 'T%d' % (i % 9), m) for i, (l, t, m) in enumerate(L)).encode()
def real_kernel(here):
    b = open(os.environ['MORPHEUS_TEST_BOOT'], 'rb').read(); return zlib.decompressobj(31).decompress(b[4096:4096 + struct.unpack_from('<I', b, 8)[0]])
def boot(good=False, bad=0, cut=False, n=0):
    """(preloader part, lk part) from a real log (test/fixtures/pl_lk_lines.txt); without arguments: this start, the menu is open. bad 6 = boot header, 7 = the kernel can't be unpacked"""
    L = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'fixtures', 'pl_lk_lines.txt'), 'rb').read().split(b'\n'); L[1] += b' run %d' % n; i = next(k for k, x in enumerate(L) if b'Jump to BL2_EXT' in x); m = next(k for k, x in enumerate(L) if b'menu: boot choice' in x)
    j = lambda k: next(q for q, x in enumerate(L) if k in x); end = len(L)
    if not (good or bad or cut): end = m
    if bad == 6: L[j(b': boot image header loaded')] = b'load_bootinfo_from_hdr:60: invalid boot image header'; end = j(b'invalid boot image header') + 1
    if bad == 7: end = j(b'decompress kernel image...') + 2; L[end - 1] = b'boot_linux_fdt:520: decompress kernel image fail!!!'
    if cut: end = j(b'lk finished')
    return b'\n'.join(L[:i]) + b'\n', b'\r\n'.join(L[i:end]) + b'\r\n'
def store(e, logs, wrap=False, blk=4096):
    """the last 2 MB of expdb: a ring, the last block says where the next log goes"""
    size = 0x200000; ring = size - blk; base = len(e) - size; at = ring - 90000 if wrap else 0; old = b'\0'*3
    for p, l in logs:
        for c in p + old + l + b'\0'*40: e[base + at] = c; at = (at + 1) % ring
    e[len(e) - blk:len(e) - blk + 8] = struct.pack('<II', 0x785690ef, at)
