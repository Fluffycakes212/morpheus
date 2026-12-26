# Fake ILI7807S touch chip (ICE writes into its memory, DMA CRC, start, reports) and a fake SPI1 controller for the
# emulator. Chip: used by test_touch_fw.py and emu.py. Spi: emu.py (a memory hook on the controller's page).
import struct

def crc_ili(b):
    c = 0xffffffff
    for x in b:
        c ^= x << 24
        for _ in range(8): c = ((c << 1) ^ 0x04c11db7 if c & 0x80000000 else c << 1) & 0xffffffff
    return c


class Chip:
    def __init__(s, dma_bad=False, reports=(), lag=0, phone=False):
        s.phone = phone         # answers like the real chip (tests 2e..2h): CRC register c0 + 3 right bytes + 00, IRAM = a3
        s.mem = bytearray(0x80000); s.mem[0x4009c:0x400a0] = struct.pack('<I', 0x78071c00); s.ice = False; s.addr = None; s.log = []; s.running = False
        s.dma_bad = dma_bad; s.reports = list(reports); s.pending = None; s.stream = None; s.reads = []; s.lag = lag
        s.fail = None; s.nr = 0; s.dead = None; s.starts = 0; s.noup = 0; s.nopio = False; s.low = False      # fail = (how, after n reports, every start?): silent / mute (still says a3) / junk / lost (one edge lost, pin stays low); low = the pin always reads low

    def xfer(s, tx):
        """one CS-low message (all its bytes); returns rx"""
        rx = [0] * len(tx)
        if s.dead in ('silent', 'mute') and not s.ice and tx[1:5] != [0x25, 0x62, 0x10, 0x18]: s.pending = None; return [0xa3 if s.dead == 'mute' else 0] * len(tx)
        if s.dead == 'junk' and tx[0] == 0x83 and not s.ice: s.pending = b'\x11' * 72; s.fresh = True; return [0xa3, 0xa3, 0] + [0x11] * (len(tx) - 3)
        if tx[0] == 0x82 and tx[1:5] == [0x25, 0x62, 0x10, 0x18]: s.ice = True; s.log.append('ice on')
        elif tx[0] == 0x82 and tx[1:5] == [0x1b, 0x62, 0x10, 0x18]:
            s.ice = False; s.log.append('ice off')
            if s.mem[0x40040] == 0xae: s.running = True
        elif tx[0] == 0x82 and s.ice and tx[1] == 0x25:
            a = tx[2] | tx[3] << 8 | tx[4] << 16
            if len(tx) == 5: s.addr = a
            else:
                d = bytes(tx[5:])
                s.mem[a:a + len(d)] = d
                if a == 0x40050:
                    v = struct.unpack('<I', d)[0]; s.log.append('start %08x' % v)
                    if v == 0xa0019878 and s.mem[0x40040] != 0xae: s.running = True; s.ice = False; s.starts += 1; s.nr = 0; s.pending = None; s.dead = s.fail[0] if s.fail and s.fail[2] and s.starts > 1 else None
                elif a == 0x40040: s.log.append('code reset %02x' % d[0])
                elif a == 0x72100 and d == b'\0\0\0\x01':
                    src, size = struct.unpack_from('<I', s.mem, 0x72104)[0], struct.unpack_from('<I', s.mem, 0x7211c)[0]
                    v = crc_ili(s.mem[src:src + size]) ^ (1 if s.dma_bad else 0)
                    struct.pack_into('<I', s.mem, 0x4101c, v); s.mem[0x48006] |= 2
                    s.log.append('dma %x %x' % (src, size))
                elif a < 0x40000: s.log.append('ram %d' % len(d))
        elif tx[0] == 0x83 and s.ice and s.addr is not None:
            if s.phone and s.addr == 0x4101c and struct.unpack_from('<I', s.mem, 0x7211c)[0] != 0x1fc: rx[1:] = ([0xc0] + list(s.mem[s.addr:s.addr + 3]) + [0] * len(tx))[:len(tx) - 1]
            elif s.phone and s.addr < 0x40000: rx[1:] = [0xa3] * (len(tx) - 1)
            else: rx[1:] = ([0xc0, 0x21, 0xe0][:s.lag] + list(s.mem[s.addr:s.addr + len(tx)]))[:len(tx) - 1]
        elif tx[0] == 0x83 and s.running and s.pending is not None:
            pk = s.pending; s.pending = None; s.nr += 1
            if s.fail and s.starts == 1 and s.nr == s.fail[1] and not s.dead: s.dead = s.fail[0]
            elif s.dead == 'lost': s.dead = 'was lost'
            rx = ([0, 0xa3, 0] + list(pk) + [0] * len(tx))[:len(tx)]
        else:
            rx = [0xa3] * len(tx)
        return rx



def report(x=None, y=None):
    """what the running firmware sent on the phone (2026-12-17): 5b 00 70 10 | x, y in 1/8 pixel, big endian | 04; all ff = no finger"""
    pk = bytearray(b'\xff' * 72)
    if x is not None: pk[:9] = b'\x5b\x00\x70\x10' + struct.pack('>HH', round(x * 8), round(y * 8)) + b'\x04'
    return bytes(pk)


class Spi:
    """SPI1 at `base` (kernel VA): FIFO + TX DMA, pause mode = one long CS-low message"""
    def __init__(s, mu, chip, base, irq):
        s.mu, s.chip, s.base, s.irq = mu, chip, base, irq
        s.txf, s.rxf, s.msg, s.resp, s.st0 = [], [], [], None, 0
    def r32(s, o): return struct.unpack('<I', s.mu.mem_read(s.base + o, 4))[0]
    def xfer(s, tx):
        rx = s.chip.xfer(tx); s.irq(); return rx
    def mem(s, mu, access, addr, size, value, _):
        o = addr - s.base
        if access != 17:                                # read
            if o == 0x1c: mu.mem_write(addr, struct.pack('<I', s.st0)); s.st0 = 0
            elif o == 0x14: mu.mem_write(addr, struct.pack('<I', s.rxf.pop(0) if s.rxf else 0xeeeeeeee))
            return
        v = value & 0xffffffff
        if o == 0x10: s.txf.append(v)
        if o != 0x18: return
        if v & 4 and not v & 0x10 and s.msg:            # pause off: CS up, the message ends
            if s.msg[0] != 0x83: s.xfer(s.msg)
            s.msg = []
        if not v & 3: return
        c1 = s.r32(4); n = ((c1 >> 16) & 0x1fff) + 1
        if v & (1 << 11):
            n = (((c1 >> 16) & 0x3ff) + 1) * (((c1 >> 8) & 0xff) + 1)
            tx = list(mu.mem_read((s.r32(8) | s.r32(0x2c) << 32) + 0xffff000000000000, n))
        else: tx = list(b''.join(struct.pack('<I', w) for w in s.txf)[:n])
        s.txf = []
        if n > 512 and v & (1 << 11) and s.chip.noup: s.chip.noup -= 1; s.st0 = 0; return      # the transfer never ends (phone 2026-12-26: 'spi error (upload)')
        if s.chip.nopio and v & 0x10 and not v & (1 << 11) and tx[0] == 0x82 and len(tx) > 8: s.st0 = 0; return
        if v & 0x10:
            if v & 1: s.msg = tx; s.resp = None
            else: s.msg += tx
            if s.resp is None: s.resp = s.xfer(tx + [0] * 96) if tx[0] == 0x83 else [0] * 4096
            rx = s.resp[len(s.msg) - n:len(s.msg)]
        else: rx = s.xfer(tx)
        rb = bytes(rx).ljust((n + 3) & ~3, b'\0')
        s.rxf = list(struct.unpack('<%dI' % (len(rb) // 4), rb)); s.st0 = 2 if v & 0x10 else 1
