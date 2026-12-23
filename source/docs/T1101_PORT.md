# TECNO MegaPad 11 (T1101) port

`morpheus-2.1-t1101.bin` is a Morpheus 2.1 port for the tablet that was shared as a ready image, with two fixes on top. Its base is
the tablet's own lk (build a66f9b30c_202602021633). **It can't be rebuilt from this repo:** only the two fixes are here.

1. `build/fix_t1101_port_gpt.py`: the port could not open the storage ("PARTITION TABLE PROBLEM"). It looked for a partition with the
   name of the storage device; now it opens the device.
2. `build/fix_t1101_offline_lock.py`: the second eFuse burner ("OFFLINE LOCK", 0x63f98, called at every start) was still active. Blocked
   at 0x63fbc, as on the X678B and LH7n. The first one ("TRAN Blowing", 0xd0a8) was already blocked in the port.

Differences from the phones:
- Screen 1200x1920. The storage is eMMC with 512 byte blocks.
- Starting a vendor_boot from RAM (`oem vendor_boot`, `oem recovery`) is not included.
- Android sees the real state of the bootloader (unlocked). The unlock warning screen is skipped.
