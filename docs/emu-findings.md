# Emulator findings (Azahar 2127.1.1)

Run a program: `python tools/cc.py --run python tools/emu.py out/dj3.3dsx --seconds 30 --tones --shot 5,15,25 --do "8:touch 160,120"` (options: head of `tools/emu.py`). Pictures and the full log go to `build/emu/`.

## Facts for platform/ctr, measured with a small test program
- `svcControlMemory(0x10003 = linear, 1 MB)` returns address **0x30000000** here, not 0x14000000. Physical address = virtual - 0x10000000 for 0x30000000 and up, virtual + 0x0C000000 for 0x14000000..0x1BFFFFFF. Handle both: a wrong frame buffer address does not only give a black screen, it crashes the emulator itself (exit code 0xC0000005, last log line `Unknown GetPhysMemRegionInfo`).
- `GSPGPU_WriteHWRegs` on the frame buffer registers plus `GSPGPU_FlushDataCache` is enough to see CPU-drawn RGB565 pictures on both screens.
- `svcOutputDebugString` text appears in the log and in the output of emu.py.
- The software renderer shows one wrong row at the top of the top screen (it shows the colour of the bottom row). It is there with a correct frame buffer too; do not correct for it in the program.
- Lines that are always there and mean nothing: `HeapAllocate: Not enough space` twice, `Failed to find title id for ROM`, `ClCertA file missing`, `RegisterClient (STUBBED)`.

## Defects in platform/ctr
Nothing to test yet.
