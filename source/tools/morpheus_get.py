#!/usr/bin/env python3
"""Save the bootloader log, the last saved kernel log or a screenshot of Morpheus on the PC (phone in fastboot, Morpheus 2.2).

    python3 morpheus_get.py log          [file]     # bootloader.txt: this start's preloader + lk log
    python3 morpheus_get.py kernel       [file]     # kernel.txt: the newest saved kernel log (Boot options > Kernel log must be on)
    python3 morpheus_get.py screenshot   [file]     # shot.png: what the phone shows now

Needs pyusb (pip install pyusb; on Windows also libusb-package). Nothing is written on the phone.
"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fbfetch

NAMES = {'log': 'bootloader.txt', 'kernel': 'kernel.txt', 'screenshot': 'shot.png'}


def main():
    a = sys.argv[1:]
    if not 1 <= len(a) <= 2 or a[0] not in NAMES:
        sys.exit(__doc__)
    path = a[1] if len(a) > 1 else NAMES[a[0]]
    data = bytearray()
    tag, text = fbfetch.command(fbfetch.open_fastboot(), 'oem morpheus get ' + a[0], data.extend)
    if tag != 'OKAY':
        sys.exit('the phone said: ' + (text or tag))
    if not data:
        sys.exit('nothing came: this needs Morpheus 2.2 with "oem morpheus get"')
    with open(path, 'wb') as f:
        f.write(data)
    print('%s: %d bytes' % (path, len(data)))


if __name__ == '__main__':
    main()
