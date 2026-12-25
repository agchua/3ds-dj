# Emulator findings (Azahar 2127.1.1)

Run a program: `python tools/cc.py --run python tools/emu.py out/dj3.3dsx --seconds 30 --tones --shot 5,15,25 --do "8:touch 160,120"` (options: head of `tools/emu.py`). Pictures and the full log go to `build/emu/`.

## Facts for platform/ctr, measured with a small test program
- `svcControlMemory(0x10003 = linear, 1 MB)` returns address **0x30000000** here, not 0x14000000. Physical address = virtual - 0x10000000 for 0x30000000 and up, virtual + 0x0C000000 for 0x14000000..0x1BFFFFFF. Handle both: a wrong frame buffer address does not only give a black screen, it crashes the emulator itself (exit code 0xC0000005, last log line `Unknown GetPhysMemRegionInfo`).
- `GSPGPU_WriteHWRegs` on the frame buffer registers plus `GSPGPU_FlushDataCache` is enough to see CPU-drawn RGB565 pictures on both screens.
- `svcOutputDebugString` text appears in the log and in the output of emu.py.
- The software renderer shows one wrong row at the top of the top screen (it shows the colour of the bottom row). It is there with a correct frame buffer too; do not correct for it in the program.
- Lines that are always there and mean nothing: `HeapAllocate: Not enough space` twice, `Failed to find title id for ROM`, `ClCertA file missing`, `RegisterClient (STUBBED)`.

## Result with out/ctr/dj3.3dsx of 15:33 (25 December), Old 3DS mode, software renderer
Seen in pictures: start menu; moving top screen; touch and buttons; folder list of the virtual SD card; `Test A 128.djt` on deck A and `Test A 128.wav` on deck B (loaded and analysed by the program: 128.0, 8A); deck A playing, time left 0:42 at 17.5 s, 0:40 at 20.5 s, 0:32 at 28 s; POWER page. All start-up steps report 00000000. No fatal line, no unmapped access. Its own log: draw 3.0 to 4.1 ms, audio 3 % idle, 7 % with one deck playing, late 0.
**Not tested: leaving the program** through POWER, BACK TO THE SYSTEM, YES (the run did not get a turn). To do: `--do "4:touch 278,156 0.5" --do "5.5:touch 160,49 0.5" --do "7:touch 216,145 0.5" --seconds 13`, then look for "leaving" in the SD log and "Process 11 exiting" in the emulator log.

## Open points for platform/ctr (no file there was changed by the emulator test)
1. Possible low picture rate. A probe build (sources of 15:32) counted only 19 `hid_read` calls between 17.4 s and 19.9 s, about 7 pictures/s, although drawing takes 3 ms and blanks = 1. `vid_end` waits up to 20 x 20 ms when vertical blank events do not arrive, which would look like this. Cause not established, seen in one run: count pictures per second in the 10 s log line to settle it.
2. In the build of 15:29 "player ready" came after 12 s; before it and in the build of 15:33 after about 1.5 s. Cause not established.
3. Touches of 0.25 s did nothing in the build of 15:23; touches of 0.5 s and more worked in the build of 15:33. The low rate of point 1 may be the reason, not proven. Use 0.5 s or more in `--do`.
4. Failed opens of `<track>.cue3` in the log are normal (no cue file yet).

## What the emulator cannot prove
- Sound: output was off (null sink) and the log shows only `CSND Initialize`, no later sound call or warning, so nothing here says that sound is audible, in tune, free of clicks or on the right channels. A playing deck proves only that the audio thread runs.
- Speed: its CPU timing and caches are not those of the ARM11. The draw and audio times above are not measurements for the console.
- Missing cache flushes, wrong memory alignment, exclusive-access and thread priority problems, the 30 % share of core 1.
- Service access: it grants services that a console may refuse a .3dsx. APT parts are stubs, so HOME, lid, sleep and return to the Homebrew Launcher are untested. So are microphone, battery values, 3D slider, New 3DS keys, slow or damaged SD cards, and the .cxi/.cia.
- Leaving: Azahar itself often dies (0xc0000005) right after our `CloseApplication` request, the last thing the app asks for. Four exits of two different builds gave three such crashes and one clean end, so it comes and goes. A clean return to the Homebrew Launcher is therefore not shown by this emulator; look at it on a console (last line of log.txt: `leaving`).
