#!/usr/bin/env python3
"""Read any lk storage device (e.g. the SD card "sdmmc1") over fastboot with Morpheus' `fetch:` command (v11).

The stock fastboot client first asks `getvar partition-size:<name>` and refuses devices lk doesn't list, so this
talks to lk directly over USB (pyusb, in .venv):

    .venv/bin/python -I tools/fbfetch.py sdmmc1 0 0x200 mbr.bin       # first sector of the SD card
    .venv/bin/python -I tools/fbfetch.py --cmd "oem sdinit"            # any other command, prints the replies

lk's fetch takes "<name>:<offset>:<size>" (hex 0x.. or decimal), at most max-fetch-size (64 MB) per call;
larger reads are split here.
"""
import os, sys
sys.path.insert(1, os.path.join(os.path.dirname(os.path.abspath(__file__)), '_tools', 'lib'))     # packages fetched by morpheus_menu.py
import usb.core, usb.util

CHUNK = 0x4000000          # lk's max-fetch-size


def backend():
    """Windows and macOS have no libusb of their own: take the one from `pip install libusb-package`"""
    try:
        import libusb_package
        return libusb_package.get_libusb1_backend()
    except ImportError:
        return None             # pyusb looks for the system's libusb


def open_fastboot():
    for d in usb.core.find(find_all=True, backend=backend()):
        try:
            cfgs = list(d)
        except (NotImplementedError, usb.core.USBError):
            continue            # another device we may not look at
        for cfg in cfgs:
            for intf in cfg:
                if (intf.bInterfaceClass, intf.bInterfaceSubClass, intf.bInterfaceProtocol) == (0xff, 0x42, 0x03):
                    try:
                        if d.is_kernel_driver_active(intf.bInterfaceNumber):
                            d.detach_kernel_driver(intf.bInterfaceNumber)
                    except (NotImplementedError, usb.core.USBError):
                        pass
                    usb.util.claim_interface(d, intf.bInterfaceNumber)
                    out = usb.util.find_descriptor(intf, custom_match=lambda e: not (e.bEndpointAddress & 0x80))
                    inp = usb.util.find_descriptor(intf, custom_match=lambda e: e.bEndpointAddress & 0x80)
                    return d, out, inp
    sys.exit('no fastboot device found')


def command(dev, cmd, sink=None, timeout=60000):
    """send one command; print INFO lines; returns (status, text). sink(bytes) receives a DATA phase."""
    d, out, inp = dev
    out.write(cmd.encode(), timeout)
    while True:
        r = bytes(inp.read(64, timeout))
        if not r:
            continue            # lk ends a transfer of n x 512 bytes with an empty packet
        tag, text = r[:4].decode(), r[4:].decode(errors='replace')
        if tag == 'INFO':
            print('(bootloader)', text)
        elif tag == 'DATA':
            left = int(text, 16)
            while left:
                b = bytes(inp.read(min(left, 0x100000), timeout))
                sink(b)
                left -= len(b)
        else:
            return tag, text


def main():
    a = sys.argv[1:]
    if a == ['--check']:        # does USB access work on this PC? (no phone needed)
        print('OK: %d USB devices' % len(list(usb.core.find(find_all=True, backend=backend()))))
        return
    dev = open_fastboot()
    if a[:1] == ['--cmd']:
        tag, text = command(dev, a[1])
        print(tag, text)
        sys.exit(tag != 'OKAY')
    if len(a) != 4:
        sys.exit(__doc__)
    name, off, size, path = a[0], int(a[1], 0), int(a[2], 0), a[3]
    with open(path, 'wb') as f:
        done = 0
        while done < size:
            n = min(CHUNK, size - done)
            tag, text = command(dev, 'fetch:%s:%#x:%#x' % (name, off + done, n), f.write)
            if tag != 'OKAY':
                sys.exit('%s %s (at offset %#x)' % (tag, text, off + done))
            done += n
    print('OKAY: %d bytes of %s from %#x -> %s' % (size, name, off, path))


if __name__ == '__main__':
    main()
