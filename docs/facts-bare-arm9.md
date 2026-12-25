# ARM9 facts for the bare-metal .firm

Facts only, in our own words; no code was copied. Nothing here has been tried on a console by us:
everything comes from reading the sources below. `[X]` after a fact names its source.
**UNSURE** marks a fact that is not confirmed, together with the safest thing to do.

| Tag | Source |
|---|---|
| [3F] | https://www.3dbrew.org/wiki/FIRM |
| [3B] | https://www.3dbrew.org/wiki/Bootloader |
| [3C] | https://www.3dbrew.org/wiki/CONFIG9_Registers |
| [3E] | https://www.3dbrew.org/wiki/EMMC_Registers |
| [3P] | https://www.3dbrew.org/wiki/PXI_Registers |
| [3Q] | https://www.3dbrew.org/wiki/IRQ_Registers |
| [3T] | https://www.3dbrew.org/wiki/TIMER_Registers |
| [3M] | https://www.3dbrew.org/wiki/Memory_layout |
| [3N] | https://www.3dbrew.org/wiki/NDMA_Registers |
| [3I] | https://www.3dbrew.org/wiki/I2C_Registers |
| [GF] | https://problemkaputt.de/gbatek-3ds-files-firm-format.htm |
| [GC] | https://problemkaputt.de/gbatek-3ds-config-config9-registers.htm |
| [GM] | https://problemkaputt.de/gbatek-3ds-misc-registers.htm (SD, PXI, HID) |
| [GI] | https://problemkaputt.de/gbatek-3ds-arm9-interrupts.htm |
| [GN] | https://problemkaputt.de/gbatek-3ds-dma-ndma-registers.htm |
| [GS1] | https://problemkaputt.de/gbatek-dsi-sd-mmc-i-o-ports-command-param-response-data.htm |
| [GS2] | https://problemkaputt.de/gbatek-dsi-sd-mmc-i-o-ports-interrupt-status.htm |
| [GS3] | https://problemkaputt.de/gbatek-dsi-sd-mmc-i-o-ports-control-registers.htm |
| [GP] | https://problemkaputt.de/gbatek-arm-cp15-protection-unit-pu.htm, and `-control-register`, `-cache-control`, `-tightly-coupled-memory-tcm` beside it |
| [LN file] | https://github.com/profi200/libn3ds/blob/master/ + file |
| [LU file] | https://github.com/LumaTeam/Luma3DS/blob/master/ + file |
| [FB file] | https://github.com/derrekr/fastboot3DS/blob/master/ + file |
| [B9 file] | https://github.com/SciresM/boot9strap/blob/master/ + file |
| [G9 file] | https://github.com/d0k3/GodMode9/blob/master/ + file |
| [FT] | https://github.com/TuxSH/firmtool/blob/master/firmtool/__main__.py |
| [FAT] | http://elm-chan.org/docs/fat_e.html |
| [EX] | https://learn.microsoft.com/en-us/windows/win32/fileio/exfat-specification |

---

## 0. Decisions and safety rules (read this first)

1. **Use SD controller 3 at 0x10007000, not controller 1 at 0x10006000.** The internal eMMC is wired only
   to port 1 of controller 1. Controller 3 has no eMMC connection at all [LN include/drivers/tmio_config.h, include/arm9/drivers/cfg9.h] [3C] [GC].
   With the SD slot switched to controller 3 our driver cannot reach the eMMC even if it has a bug.
   Registers, commands and clock are the same on both; only the base address and the IRQ/DMA numbers differ.
2. **The bits to assert:**
   - `*(u16*)0x10000020` (CFG9_SDMMCCTL): **bit 9 = 0** (slot belongs to controller 3) and **bit 8 = 0** (controller 3 is on the ARM9 side), bit 0 = 0 (slot power on).
   - `*(u16*)(0x10007000+0x002)` (PORTSEL): **bits 1..0 = 0**. 0 = SD slot, 1 = the port that carries the eMMC on controller 1 [3E] [GS3].
   - Compare with a mask, `(PORTSEL & 3) == 0`. Bits 8-9 are read-only and may read as 2, so `PORTSEL == 0` can fail on good hardware [GS3].
   - Check all of them immediately before every write to the CMD register. If one fails: do not send, set a permanent "SD dead" flag, return an error.
3. **Fallback, only if controller 3 does not work on the real console:** controller 1 at 0x10006000 with SDMMCCTL = 0x0200 and
   the same `(PORTSEL & 3) == 0` assertion. This is what Luma3DS does [LU arm9/source/fatfs/sdmmc/sdmmc.c]. Here the assertion is the *only* thing between us and the eMMC,
   so this must be a separate, deliberate build option and never an automatic retry at run time.
4. **Command whitelist** in the one function that writes CMD. Compare the complete 16-bit value with section 7.2. Everything else is refused.
   Never implement: CMD1 (MMC init), CMD27, CMD28-30 (write protection), CMD32/33/38 (erase), CMD42 (password lock).
5. **Never send ACMD42.** If the preceding CMD55 were lost, the card would see plain CMD42, which is LOCK_UNLOCK. The command is optional: Luma3DS does not send it [LU sdmmc.c] and libn3ds comments that Linux does not either [LN source/drivers/mmc/sdmmc.c].
6. **Do not include any "sighax"/"perfect" signature in the .firm** and no installer. Those matter only for starting from NAND.
7. SD writes: section 9.5. Forbidden registers: section 10. MCU: section 11.
8. Build check worth having: disassemble the ARM9 ELF and fail if a constant in 0x10006000-0x10006FFF or 0x10012000-0x100120FF occurs.
9. Keep the ARM9 fully **polled with interrupts off**. Nothing below needs an ARM9 interrupt, and it removes vectors, IRQ stack and races as bug sources.

---

## 1. FIRM file format

Little endian. Header is 0x200 bytes [3F] [GF] [FB include/arm9/firm.h].

| Offset | Size | Content |
|---|---|---|
| 0x000 | 4 | "FIRM" |
| 0x004 | 4 | boot priority, 0 = normal. Matters to the boot ROM only |
| 0x008 | 4 | ARM11 entry |
| 0x00C | 4 | ARM9 entry |
| 0x010 | 0x30 | reserved, 0, except the flag byte below |
| 0x040 | 4 x 0x30 | section headers |
| 0x100 | 0x100 | RSA-2048 signature of the header |

Section header, 0x30 bytes:

| +0x00 | +0x04 | +0x08 | +0x0C | +0x10 (0x20 bytes) |
|---|---|---|---|---|
| file offset | load address | size, 0 = unused | copy method: 0 NDMA, 1 XDMA, 2 CPU | SHA-256 of exactly `size` bytes at `offset` |

- **Flag byte at 0x010.** Bit 0 = 1 asks the loader to set up the screens and pass framebuffers. Bit 1 = 1 is "skip boot ROM lockout", honoured by boot9strap; with it FCRAM is not usable. **Keep bit 1 = 0** [B9 README.md, stage2/arm9/source/firm.c] [FT].
- **Signature:** Luma3DS, boot9strap and fastboot3DS do not check it when they load a file from the SD card. Fill 0x100 bytes with 0x00, as firmtool does by default [LU arm9/source/firm.c] [B9 stage2/arm9/source/firm.c] [FB source/arm9/firm.c] [FT].
- **Hashes are checked** by all three. Unused section header: all zero.
- **Padding:** each section padded to a multiple of 0x200 before hashing (firmtool pads with 0xFF), first section at 0x200, the next directly behind [FT].
- `.bss` is not in the file and nobody clears it. Our start code must.
- Copy method: Luma3DS and boot9strap ignore it (CPU copy, order 0..3). fastboot3DS uses NDMA for 0 and 1, CPU for 2 [FB source/arm9/firm.c]. Safest value everywhere: **2** (**UNSURE** only for a direct boot-ROM start, which we do not do).

### 1.1 Allowed load addresses

| Loader | Accepted ranges (end exclusive) | Other rules |
|---|---|---|
| Luma3DS, boot9strap | 0x08000000-0x08100000, 0x18000000-0x18600000, 0x1FF00000-0x1FFFFC00, 0x20000000-0x28000000 | offset >= 0x200; offset and size multiples of 0x200; address multiple of 4; must not touch the file image that lies at 0x20001000 and up |
| fastboot3DS | 0x08000040-0x08180000, 0x18000000-0x18200000, 0x1FF00000-0x1FFFFDE0, 0x20000000-0x30000000, small part of ITCM | whole file <= 0x400000 (image lies at 0x18200000) |

Sources: [LU arm9/source/firm.c] [B9 stage2/arm9/source/firm.c] [FB source/arm9/firm.c, include/mem_map.h].
ARM9 entry must be non-zero and inside a section. ARM11 entry must be inside a section too (Luma and boot9strap also accept 0).

**Use the intersection** (assert it in the build script):

| Use | Range |
|---|---|
| ARM9 code and data | 0x08000040 - 0x08100000 |
| VRAM, if needed | 0x18000000 - 0x18200000 |
| ARM11 code | 0x1FF80000 - 0x1FFFFC00 |
| FCRAM | 0x21000000 - 0x28000000 (stays clear of the image at 0x20001000 with a file <= 4 MiB) |
| whole file | <= 0x400000 bytes |

Leave 0x08000000-0x0800003F to the exception vectors, written at run time.

---

## 2. How the loaders find and start us

### 2.1 Luma3DS chain loader
Folder: `sdmc:/luma/payloads/`. Only `*.firm` files [LU arm9/source/fs.c, fs.h, main.c, buttons.h].

| Held at power on | Result |
|---|---|
| START, without L | menu of all .firm files (name 6-52 characters with extension, not starting with ".", at most 20). Exactly one file: starts at once, no menu |
| B, X or Y, without L and R | first file named `b_*.firm`, `x_*.firm`, `y_*.firm` |
| L + R, A, START or SELECT | `r_*.firm`, `a_*.firm`, `start_*.firm`, `select_*.firm` |
| D-pad, or L + D-pad | `left_`, `right_`, `up_`, `down_`. Whether L is needed depends on the "autoboot emuNAND" setting |

**Recommended: copy `dj3.firm` to `/luma/payloads/` and hold START while switching on.** Optional second copy `y_dj3.firm` for direct start with Y.
Not usable: SELECT alone (Luma settings) and L+R+A+Up (system safe mode).

### 2.2 boot9strap directly
Starts `sdmc:/boot.firm`, otherwise the copy on the NAND [B9 README.md, stage2/arm9/source/main.c]. That file is normally Luma3DS itself. **Never tell anybody to replace it with ours.**

### 2.3 fastboot3DS
HOME at power on opens its menu; "Boot from file..." starts any .firm, and boot slots can be given a path and key combination [FB README.md].

### 2.4 Entry parameters (ARM9)

| Register | Luma3DS | boot9strap | fastboot3DS |
|---|---|---|---|
| r0 = argc | 1, or 2 when screens were set up | same | same |
| r1 = argv | in ITCM | in ITCM | in ITCM |
| r2 = magic | 0x0004BEEF | (minor version << 16) or 0xBEEF | 0x0003BEEF |

Test `(r2 & 0xFFFF) == 0xBEEF`; otherwise ignore r0 and r1. argv[0] = path of the .firm, argv[1] = `struct { u8 *top_left, *top_right, *bottom; } fb[2]` [LU arm9/source/main.c, chainloader.c] [B9 stage2/arm9/source/chainloader.c] [FB source/arm9/firm.c] [G9 arm9/source/start.s].

- **Copy argv[0], argv[1] and the six pointers out of ITCM first**, before touching TCM or clearing any memory.
- Framebuffers are 24 bit BGR, column by column, 240 pixels high. Luma3DS and boot9strap: buffer 0 at 0x18300000 (top) and 0x18346500 (bottom); buffer 1 at 0x18400000 and 0x18446500 [LU arm9/source/screen.c] [B9 stage2]. fastboot3DS uses other addresses: **read the pointers, never assume**.
- argc may be 1. Then the screens are not on and ARM11 must bring them up.

### 2.5 State of the machine at our entry

| Item | Luma3DS / boot9strap | fastboot3DS |
|---|---|---|
| CPU mode | SVC, IRQ and FIQ masked | SYS, IRQ and FIQ masked |
| MPU, I-cache, D-cache | off, cleaned | off, cleaned |
| ITCM, DTCM | on; DTCM at 0xFFF00000 | on |
| Stack | in the loader's area, set our own at once | same |
| Vectors at 0x08000000 | Luma: still point to its own handlers | endless loops |
| Timers 0-3 | may be running, chained | not relied upon |
| NDMA, IE/IF | **UNSURE**: clear everything ourselves | channels off, IE = 0 |
| CFG9_SDMMCCTL | 0x0200 (slot on controller 1) | **UNSURE**: rewrite it |
| FCRAM | accessible | accessible |
| Boot ROM upper half, OTP | locked or unknown; do not care, do not read | same |

Sources: [LU arm9/source/start.s, firm.c, chainloader*.c/.s, fatfs/sdmmc/sdmmc.c] [B9 stage2/arm9/source] [FB source/arm9/firm.c, start.s].
**Rule: assume nothing, initialise all of it** (section 3.1).

ARM11 side, only for timing: with Luma3DS and boot9strap core 0 waits in a small stub at 0x1FFFFC00 for a non-zero word at 0x1FFFFFFC, which the loader's ARM9 code writes just before it jumps to us. With fastboot3DS the hand-over runs over PXI. In both cases **both processors start at nearly the same time in unknown order, and old words may be left in the PXI FIFOs** [LU arm9/source/firm.c, arm11/] [FB source/arm9/firm.c, source/arm11/firm.c].

---

## 3. ARM9 start-up

ARM946E-S, 134,055,928 Hz (twice the 67,027,964 Hz bus/timer clock) [LN source/drivers/tmio.c comment, include/arm9/drivers/timer.h].

### 3.1 Order

1. `msr cpsr_c, #0xDF` (SYS mode, IRQ and FIQ masked). Keep r0-r2 in r4-r6.
2. If r2 is valid, copy the arguments out of ITCM (2.4) **into .data, not .bss**: .bss is cleared in step 9.
3. Clean and invalidate the D-cache, drain the write buffer.
4. CP15 control = 0x00002078: MPU, caches, TCM off, high vectors on [LN source/arm9/start.s]. From here until step 7 use no stack and no DTCM.
5. Invalidate I-cache and D-cache.
6. IE (0x10001000) = 0, IF (0x10001004) = 0xFFFFFFFF, NDMA CNT of channels 0-7 = 0, all four timer CNT = 0.
7. Set DTCM/ITCM registers and MPU table, then control = 0x00002078 with bits 0, 2, 12, 16, 18 = **0x0005307D**.
8. Set stacks: DTCM is 0xFFF00000-0xFFF04000; main stack downwards from 0xFFF03C00 [LN source/arm9/start.s]. **DMA cannot reach DTCM or ITCM**: no DMA buffers on the stack [GP].
9. Write the vectors (3.5), clear .bss, start the timer (4), then PXI (5), then SD (6).

### 3.2 CP15 operations [GP] [LN source/arm9/start.s, source/arm9/drivers/cache.s]

| Operation | Instruction |
|---|---|
| control register read / write | `mrc` / `mcr p15,0,Rd,c1,c0,0` |
| invalidate whole I-cache | `mcr p15,0,Rz,c7,c5,0` |
| invalidate whole D-cache | `mcr p15,0,Rz,c7,c6,0` |
| invalidate D line by address | `mcr p15,0,Ra,c7,c6,1` |
| clean D line by address | `mcr p15,0,Ra,c7,c10,1` |
| clean + invalidate D line by address | `mcr p15,0,Ra,c7,c14,1` |
| clean + invalidate D line by index | `mcr p15,0,Ri,c7,c14,2` |
| drain write buffer | `mcr p15,0,Rz,c7,c10,4` |
| wait for interrupt | `mcr p15,0,Rz,c7,c0,4` |

Rz = 0. Cache line 32 bytes, I-cache 8 KiB, D-cache 4 KiB with 4 segments: loop index 0x000..0x3E0 step 0x20 and segment 0..3 in bits 31-30.
Control bits: 0 MPU, 2 D-cache, 12 I-cache, 13 vectors at 0xFFFF0000, 16 DTCM on, 17 DTCM load mode, 18 ITCM on, 19 ITCM load mode. Bits 3-6 read as 1.

### 3.3 TCM [GP] [LN source/arm9/start.s]

| | Register | Value |
|---|---|---|
| DTCM | c9,c1,0 | 0xFFF0000A (base 0xFFF00000, 16 KiB) |
| ITCM | c9,c1,1 | 0x00000024 (base 0, 128 MiB window: the 32 KiB repeat, also at 0x01FF8000) |

**Do not use ITCM and do not dump it.** Parts of it hold console-unique key and OTP material left by the boot ROM [3M]. We do not need the space.

### 3.4 MPU

Region n: register c6,cn,0 = base | (sizecode << 1) | 1, size = 2^(sizecode+1), base aligned to size. **Higher region number wins; everything outside all regions faults** [GP].
Permissions, 4 bits per region: c5,c0,2 (data), c5,c0,3 (code). 0 none, 1 privileged read/write, 3 all read/write, 5 privileged read-only. D-cacheable c2,c0,0; I-cacheable c2,c0,1; write-back c3,c0,0; 1 bit per region.

Own table. Region values are the ones Luma3DS uses [LU arm9/source/start.s] with the order of libn3ds [LN source/arm9/start.s]; cache choice is ours:

| n | Value | Range | Data | Code | Cached |
|---|---|---|---|---|---|
| 0 | 0x01FF801D | ITCM 32K | RW | no | no |
| 1 | 0x08000027 | ARM9 RAM 1M | RW | yes | I + D, write-back |
| 2 | 0x1000001F | I/O, first 64K | RW | no | **never** |
| 3 | 0x1800002D | VRAM 8M | RW | no | no |
| 4 | 0x1FF00027 | DSP + AXI RAM 1M | RW | no | no |
| 5 | 0x20000035 | FCRAM 128M | RW | no | no |
| 6 | 0xFFF0001B | DTCM 16K | RW | no | no |
| 7 | 0xFFFF001D | boot ROM lower 32K | RO | yes | I |

Registers: data perm 0x51111111; code perm 0x50000050; D-cacheable 0x02; I-cacheable 0x82; write-back 0x02.
With everything shared left uncached, ARM9 needs **no cache maintenance for buffers shared with ARM11**. Only ARM9-RAM buffers used by DMA would. (ARM11 still has to clean/invalidate its own caches.)
The 2 MiB I/O region ends at 0x101FFFFF, so ARM11-only registers fault instead of being hit by accident.

### 3.5 Exceptions
The boot ROM forwards to ARM9 RAM, 8 bytes each: 0x08000000 IRQ, +0x08 FIQ, +0x10 SVC, +0x18 undefined, +0x20 prefetch abort, +0x28 data abort. Store 0xE51FF004 (`ldr pc,[pc,#-4]`) then the handler address [LN source/arm9/start.s] [LU arm9/source/exceptions.c].
Install all six at start, then clean the D-cache for that line and invalidate the I-cache. Our abort handlers: record type and lr in a shared FCRAM word so ARM11 can show it, set "SD dead", stop. No SD access from an abort handler.

### 3.6 Interrupt controller (only for reference)
IE 0x10001000, IF 0x10001004 (write 1 clears). Bits: 0-7 NDMA, 8-11 timers, 12 PXI sync, 13 PXI send empty, 14 PXI receive not empty, 16/17 controller 1, 18/19 controller 3, 28/29 XDMA [3Q] [GI] [LN include/arm9/drivers/interrupt.h]. No master enable register; masking is by CPSR.

---

## 4. Timers

`VAL` 0x10003000 + 4n and `CNT` 0x10003002 + 4n, 16 bit, n = 0..3 [3T] [LN include/arm9/drivers/timer.h].
CNT: bits 0-1 prescaler 1/64/256/1024, bit 2 count when the previous timer overflows, bit 6 IRQ, bit 7 run. Writing VAL sets the reload value. Clock **67,027,964 Hz**.

64-bit clock: all CNT = 0, all VAL = 0, CNT1..3 = 0x84, then CNT0 = 0x80 [LU arm9/source/utils.c] [G9 arm9/source/common/timer.c]. Read high to low and repeat until the upper halves are unchanged.
`us = ticks * 1000000 / 67027964` (the product overflows 64 bits only after about 76 hours).
Give the ARM9 this clock before PXI and SD start: **every wait loop in this document needs a time limit taken from it.**

---

## 5. PXI (messages between ARM9 and ARM11)

| Register | ARM9 | ARM11 |
|---|---|---|
| SYNC | 0x10008000 | 0x10163000 |
| CNT (16 bit) | 0x10008004 | 0x10163004 |
| SEND | 0x10008008 | 0x10163008 |
| RECV | 0x1000800C | 0x1016300C |

[3P] [GM] [LN include/drivers/pxi.h]
- SYNC bits 0-7 received byte, 8-15 byte to send, 31 enable incoming IRQ. ARM9 writes bit 29 to raise ARM11 interrupt 0x50, bit 30 for 0x51. ARM11 writes bit 30 to raise ARM9 IF bit 12 [GM]. (3dbrew words bits 29/30 slightly differently: **UNSURE**, so poll the FIFO and do not depend on SYNC interrupts.)
- The sent byte reads back as zero, so do not read-modify-write SYNC as 32 bit; use byte access [GM].
- CNT: 0 send empty, 1 send full, 2 send-empty IRQ, 3 write 1 = flush send FIFO, 8 receive empty, 9 receive full, 10 receive IRQ, 14 error (write 1 to clear), 15 enable.
- Init: CNT = 0xC008 (enable, clear error, flush send), then read RECV until bit 8 is set.
- FIFO depth is 16 words on the DS and GBATEK calls the 3DS FIFO the same [GM]; **UNSURE** in detail, so always test "full" before each write and use one message at a time.

**Start-up handshake (own design, tolerates leftovers and any start order).** Use SYNC bytes, not the FIFO. Each side does the same:
(1) CNT = 0xC008; (2) SYNC byte = READY; (3) wait until the received byte is READY **or GO**; (4) drain RECV; (5) SYNC byte = GO; (6) wait until the received byte is GO. Nobody writes to the FIFO before (6), so nothing valid is lost in (4). Pick byte values different from 0x00, 0x11, 0x99, which libn3ds-based loaders use [LN source/drivers/pxi.c]. Give up after 2 s; ARM11 then shows an error.

**Protocol advice:** one FCRAM mailbox (uncached on both sides) with command, arguments, result; the FIFO word only says "look". ARM9 reads SD data directly into an FCRAM buffer supplied by ARM11.
ARM9 must check that every buffer pointer from ARM11 lies completely in 0x20000000-0x27FFFFFF, is 4-byte aligned and has a sane length.

---

## 6. SD slot: selection, power, card detect

### 6.1 CFG9_SDMMCCTL, 0x10000020, 16 bit [3C] [GC] [LN include/arm9/drivers/cfg9.h]

| Bit | Meaning | Our value |
|---|---|---|
| 0 | SD slot power, 1 = off | 0 |
| 1 | eMMC port power, 1 = off | 0, never play with it |
| 2 | Wi-Fi port power, 1 = off | 0 |
| 3 | unknown; probably controller 3 port 1 power off. Set at cold boot on Old 3DS, clear on New 3DS | 1 |
| 6 | unknown, Wi-Fi related, set at cold boot | 1 |
| 7 | unknown, New 3DS only, set at cold boot | 0 (as libn3ds) |
| 8 | controller 3 mapping: 0 = ARM9 at 0x10007000, 1 = ARM11 at 0x10100000 | **0** |
| 9 | SD slot is connected to: 0 = controller 3, 1 = controller 1 | **0** |

**Write 0x0048 once, 16-bit access.** libn3ds writes exactly this value on both console types when it is configured for the slot on controller 3 / ARM9 [LN include/drivers/tmio_config.h, `TMIO_MAP_CONTROLLERS`].
Never write 0x10000020 again except in the power-cycle retry below.

**UNSURE:** 3dbrew's EMMC page calls 0x10007000 apparently a mirror; its CONFIG9 page, GBATEK [GM] and libn3ds describe a separate controller. We follow the latter three. If it were a mirror, PORTSEL = 0 would still mean the SD slot, so the assertion covers this case too. (0x10007200 *is* a mirror of 0x10007000 [GM].)

### 6.2 Power and card detection
- Slot power needs about 4.2 ms to reach 3.3 V, plus about 1 ms for the card [GS3]. The loader has just used the card, so it is normally powered.
- STATUS bit 5 = 1 means card present. It appears after the detect delay (OPTION bits 0-3; value 9 = 7.8 ms) [GS3]; 3dbrew speaks of about 250 ms [3E]. **Poll up to 500 ms**, then report "no SD card".
- STATUS bit 7 = 1 means the lock slider is on "writable". If 0, refuse all writes [LN include/drivers/tmio.h] [GS2].
- Bit 3 = removed, bit 4 = inserted since last acknowledged. After a removal: fail everything, no automatic re-mount with open files.
- If initialisation fails, one retry with power cycle: 0x0049, wait 10 ms, 0x0048, wait 20 ms, whole sequence again. (Own idea based on bit 0; waiting times generous.)

---

## 7. SD controller registers

Base B = **0x10007000**. Use exactly the given widths.

| Offset | Width | Name | Notes |
|---|---|---|---|
| 0x000 | 16 | CMD | writing starts the command |
| 0x002 | 16 | PORTSEL | bits 1..0 = 0, see section 0 |
| 0x004 | 32 | ARG | may be written as two halves |
| 0x008 | 16 | STOP | 0x100 = send CMD12 automatically after the last block |
| 0x00A | 16 | BLKCOUNT | 1..0xFFFF |
| 0x00C | 4 x 32 | RESP0..3 | |
| 0x01C | 32 | STATUS | 7.3 |
| 0x020 | 32 | IRQ_MASK | 1 = masked |
| 0x024 | 16 | CLKCTL | 7.4 |
| 0x026 | 16 | BLKLEN | 512 |
| 0x028 | 16 | OPTION | 7.4 |
| 0x02C | 32 | ERROR_DETAIL | read only, good for the log |
| 0x030 | 16 | FIFO16 | not used |
| 0x034 / 0x036 / 0x038 | 16 | SDIO mode / status / mask | 0 / - / 0xFFFF |
| 0x0D8 | 16 | DATA_CTL | bit 1 = 1 for 32-bit FIFO |
| 0x0E0 | 16 | SOFT_RESET | bit 0: 0 = reset, 1 = run |
| 0x0F4 | 16 | EXT_SDIO_IRQ | 0x0700 = all masked |
| 0x0FC / 0x0FE | 16 | extra card-detect masks | 0xFFFF |
| 0x100 | 16 | FIFO32_CNT | bit 1 enable, 8 = full (a block can be read), 9 = 0 when empty (a block can be written), 10 clear, 11/12 IRQ enables |
| 0x104 | 16 | BLKLEN32 | 512 |
| 0x108 | 16 | BLKCOUNT32 | set equal to BLKCOUNT |
| 0x10C | 32 | FIFO32 | data |

Sources: [LN include/drivers/tmio.h] [3E] [GS1] [GS2] [GS3].

### 7.1 Controller reset (after SDMMCCTL) [LN source/drivers/tmio.c]
FIFO32_CNT = 0x0402; BLKLEN32 = 512; BLKCOUNT32 = 1; DATA_CTL = 2; SOFT_RESET = 0; SOFT_RESET = 1; PORTSEL = 0; BLKCOUNT = 1; IRQ_MASK = 0; CLKCTL = 0x0040; BLKLEN = 512; OPTION = 0xC0C9; 0x0FC = 0x0FE = 0xFFFF; 0x034 = 0; 0x038 = 0xFFFF; 0x0F4 = 0x0700.

IRQ_MASK = 0 with polling is what Luma3DS does [LU sdmmc.c]; **UNSURE** whether masked bits would still show up in STATUS, so leave them unmasked. No interrupt reaches the CPU because IE = 0.

### 7.2 CMD values: the complete whitelist

Bits: 0-5 index, 6 application command, 8-10 response (3 none, 4 R1/R6/R7, 5 R1b, 6 R2, 7 R3), 11 with data, 12 read, 13 several blocks [LN include/drivers/tmio.h] [GS1].
Bit 6 does **not** send CMD55 for you [GS1].

| Value | Command | Argument |
|---|---|---|
| 0x0300 | CMD0 reset | 0 |
| 0x0408 | CMD8 interface check | 0x000001AA |
| 0x0437 | CMD55 | RCA << 16 (0 before CMD3) |
| 0x0769 | ACMD41 | 0x10100000, plus 0x40000000 if CMD8 was answered |
| 0x0602 | CMD2 CID | 0 |
| 0x0403 | CMD3 get RCA | 0 |
| 0x0609 | CMD9 CSD | RCA << 16 |
| 0x0507 | CMD7 select | RCA << 16 |
| 0x0446 | ACMD6 bus width | 2 |
| 0x0410 | CMD16 block length | 512 |
| 0x040D | CMD13 status | RCA << 16 |
| 0x050C | CMD12 stop | 0, error recovery only |
| 0x1C11 | CMD17 read one block | sector |
| 0x3C12 | CMD18 read several | sector |
| 0x0C18 | CMD24 write one block | sector |
| 0x2C19 | CMD25 write several | sector |

0x3C12 and 0x2C19 are the values in Luma3DS as well; it uses them even for one block [LU sdmmc.c]. "Sector" is multiplied by 512 on standard-capacity cards.

### 7.3 STATUS bits [LN include/drivers/tmio.h] [GS2]
0 response end, 2 data end, 3 removed, 4 inserted, 5 present, 7 writable, 16 wrong command index, 17 CRC, 18 stop bit, 19 data timeout, 20 receive overflow, 21 send underrun, 22 command timeout, 23 DAT0 level (0 = card busy), 24 receive ready, 25 send request, 30 command busy, 31 illegal access.
**Error mask 0x807F0000.** Writing 0 to a bit acknowledges it, writing 1 leaves it. Write 0 to the whole register before each command.

### 7.4 Clock and bus width
CLKCTL: bits 0-7 divider (0 = /2, 1 = /4, 2 = /8 ... 0x40 = /256, 0x80 = /512; one bit at most), bit 8 clock on, bit 9 stop the clock when idle [GS3]. Input 67,027,964 Hz [GM].

| Value | Clock | Use |
|---|---|---|
| 0x0140 | 261.8 kHz | initialisation |
| 0x0301 | 16.76 MHz | normal operation, 4 bit = about 8 MB/s at most |

Change it in three steps: clear bit 8, write divider, set bit 8 [LU sdmmc.c, `setckl`].
Do not use 33.5 MHz: it requires the CMD6 high-speed switch and brings nothing for audio. GBATEK also warns about it [GM].

OPTION: bits 0-3 detect delay (0x400 << n input clocks), 4-7 data timeout (0x2000 << n card clocks; 12 = 2.0 s at 16.76 MHz), 14 always 1, 15 = 1 for 1-bit bus [GS3]. **0xC0C9 = 1 bit, 0x40C9 = 4 bit** [LN source/drivers/tmio.c].
The response timeout is fixed in hardware, about 0x290 card clocks (2.5 ms at 262 kHz) [GS3].

---

## 8. SD card protocol

### 8.1 Sending one command
1. Wait until STATUS bit 30 = 0 (limit 1 s).
2. PORTSEL = 0, BLKLEN = BLKLEN32 = 512, BLKCOUNT = BLKCOUNT32 = n (1 without data), STOP = 0x100, FIFO32_CNT = 0x0402.
3. ARG, then STATUS = 0.
4. **Safety assertion and whitelist (section 0)**, then write CMD.
5. Wait for STATUS bit 0 or an error bit (limit 1 s). Response end is also set on errors [LN source/drivers/tmio.c].
6. Read RESP0 (R2: all four).
7. With data, per block and always checking the error bits first:
   read: wait until FIFO32_CNT bit 8 = 1, read 128 words; write: wait until bit 9 = 0, write 128 words.
8. After the last block wait for STATUS bit 2 **and** bit 30 = 0 (limit 3 s).

Traps: on single-block reads "data end" can be set before the FIFO has been read, so count blocks and never use bit 2 as the reason to stop reading [LN source/drivers/tmio.c]. The FIFO flags only mean full/empty; "empty" is also true after the last written block [GS1].

R2 layout: the registers hold the 128-bit value without the CRC byte. Shift to normal positions: w0 = R3<<8 | R2>>24, w1 = R2<<8 | R1>>24, w2 = R1<<8 | R0>>24, w3 = R0<<8; w0 holds bits 127-96 [LN source/drivers/tmio.c].

### 8.2 Initialisation
Order from [LN source/drivers/mmc/sdmmc.c, include/drivers/mmc/sd_spec.h] and [LU sdmmc.c], which agree; time limits are ours.

1. SDMMCCTL = 0x0048; controller reset (7.1); wait for card present (6.2).
2. CLKCTL = 0x0140; wait 2 ms (the card needs at least 74 clocks = 0.28 ms).
3. CMD0. Wait 1 ms.
4. CMD8. Answer `(resp & 0xFFF) == 0x1AA`: version 2 card, HCS = 0x40000000. **Command timeout: version 1 card, HCS = 0; not an error.** Anything else: error.
5. Repeat every 5 ms for at most 1 s: CMD55 (arg 0), ACMD41 (0x10100000 | HCS), until response bit 31 = 1.
   No answer at all to CMD55: "not an SD card", stop. Bit 20 must be set (3.2-3.3 V). Bit 30 = 1: SDHC/SDXC, sector addresses. Bit 30 = 0: SDSC, byte addresses.
   Never set bit 24 of the argument (1.8 V request).
6. CMD2. CMD3: RCA = resp >> 16; must not be 0.
7. CMD9 at the low clock, compute the size:
   - CSD bits 127-126 = 0: sectors = (C_SIZE[73:62] + 1) << (C_SIZE_MULT[49:47] + 2 + READ_BL_LEN[83:80] - 9)
   - = 1: sectors = (C_SIZE[69:48] + 1) << 10
   - other values: unsupported. Bit 12 or 13 set: card is write protected, read only.
8. Clock 0x0301. CMD7; response bit 25 = 1: password-locked card, stop.
9. CMD55 (RCA); **check response bit 5 (application command accepted)**; ACMD6 with arg 2; OPTION = 0x40C9. If this fails, stay at 1 bit (OPTION 0xC0C9); it still gives about 2 MB/s.
10. CMD16 = 512. CMD13 must show state 4 (bits 12-9) and bit 8 (ready).
11. Read sector 0 as the test.

### 8.3 Reading and writing
- Check `count > 0`, `sector < sectors` and `count <= sectors - sector` before each transfer. At most 0xFFFF blocks per command; suggest at most 128 (64 KiB), so a retry stays short and other requests get their turn.
- After a write wait until ready: STATUS bit 23 = 1, then CMD13 until state 4 and bit 8 set (limit 1 s), and check its error bits.
- R1 error bits: 31 out of range, 30 address, 29 block length, 28-27 erase, 26 write protection, 24 lock, 23 CRC of previous command, 22 illegal command, 21 ECC, 20 controller, 19 general, 16 CSD, 15, 3. As a mask: **0xFDF98008**. (Bit 25 "locked" is a state.)
- **After an error:** clear STATUS; if CMD13 does not show state 4 send CMD12 (and ignore its own error); poll CMD13 until state 4; FIFO32_CNT = 0x0402; repeat the whole request, at most 3 times. If the card does not come back to state 4: re-initialise once, for reads only. A write that keeps failing makes the card read-only for the rest of the session.
- Some cards report "out of range" when a multi-block read ends with the very last sector [LN sdmmc.c]; use single-block reads there.

### 8.4 NDMA (optional, leave it out at first)
Global control 0x10002000; channel n at 0x10002004 + 0x1C*n: source, destination, total count, words per block, interval, fill value, CNT [3N] [LN include/arm9/drivers/ndma.h].
CNT: 10-11 destination mode, 13-14 source mode (0 up, 2 fixed), 16-19 log2 of burst words, 24-27 start condition (**7 = controller 3**, 6 = controller 1), 28 immediate, 29 repeat, 30 IRQ, 31 enable [GN].
SD read as in libn3ds: source = FIFO32 fixed, destination up, 128 words per block, burst 16, repeat, start condition 7 [LN source/arm9/fatfs/diskio.c]. Destination ranges in cached memory need clean + invalidate first.
Known hardware trap: NDMA with its *source* in VRAM/DSP/AXI/FCRAM can stall or hang the ARM11 cores [LN include/arm9/drivers/ndma.h, comment]. So never use NDMA to copy out of those; use the CPU.
CPU copying is enough: decoded or compressed audio needs well below 1 MB/s.

---

## 9. File system

Always read fields byte by byte: many are unaligned and the ARM9 does not do unaligned loads.

### 9.1 Finding the volume [FAT]
1. Sector 0 must end with 0x55 0xAA at offset 510.
2. If sector 0 is itself a FAT boot sector (first byte 0xEB or 0xE9, bytes per sector 512, sectors per cluster a power of two, FAT count 1 or 2, reserved sectors not 0): volume starts at 0.
3. Otherwise it is an MBR: 4 entries at 446 + 16*i, type at +4, start sector at +8 (32 bit), size at +12. FAT types: 0x01, 0x04, 0x06, 0x0E, 0x0B, 0x0C. Take the first one whose boot sector passes the test in 2.
4. Type 0x07 or "EXFAT   " at offset 3: exFAT, section 9.6. Type 0xEE (GPT) and others: "please format the card as FAT32".

### 9.2 Boot sector [FAT]

| Offset | Size | Field |
|---|---|---|
| 11 | 2 | bytes per sector: accept 512 only |
| 13 | 1 | sectors per cluster, power of two |
| 14 | 2 | reserved sectors |
| 16 | 1 | number of FATs |
| 17 | 2 | root entries (0 on FAT32) |
| 19 | 2 | total sectors, 16 bit; if 0 use offset 32 |
| 22 | 2 | FAT size, 16 bit; if 0 use offset 36 |
| 32 | 4 | total sectors |
| 36 | 4 | FAT size (FAT32) |
| 40 | 2 | flags: bit 7 = 1 means only FAT number (bits 3-0) is active |
| 44 | 4 | first cluster of the root directory (FAT32) |
| 48 | 2 | FSInfo sector (FAT32) |

```
fat0      = volume + reserved
rootdir   = fat0 + nfats * fatsize              (FAT16)
data      = rootdir + (rootentries*32 + 511)/512
clusters  = (volume + total - data) / sectors_per_cluster
sector(c) = data + (c - 2) * sectors_per_cluster      valid c: 2 .. clusters+1
```
Type is decided by the cluster count alone, never by the text "FAT32": up to 4085 FAT12 (refuse), up to 65525 FAT16, more FAT32. Reject a volume larger than its partition or the card.

### 9.3 FAT entries and chains [FAT]
FAT16: 16 bit, end >= 0xFFF8, bad 0xFFF7. FAT32: 32 bit, **mask with 0x0FFFFFFF**, end >= 0x0FFFFFF8, bad 0x0FFFFFF7; when writing keep the upper 4 bits. 0 = free.
Stop with an error if a link is < 2 or > clusters+1, or if a chain is longer than the cluster count (loop). For speed store each opened file's chain as a list of (first cluster, length) runs.

### 9.4 Directories and long names [FAT]
32-byte entries. First byte 0x00 = end of directory, 0xE5 = deleted, 0x05 stands for a real 0xE5.

| Offset | Size | Short entry |
|---|---|---|
| 0 | 11 | name 8 + 3, padded with spaces |
| 11 | 1 | attributes: 0x01 read only, 0x02 hidden, 0x04 system, 0x08 volume label, 0x10 directory, 0x20 archive |
| 12 | 1 | 0x08 name in lower case, 0x10 extension in lower case |
| 20 / 26 | 2 / 2 | first cluster, high / low half. Ignore the high half on FAT16 |
| 22 / 24 | 2 / 2 | time / date |
| 28 | 4 | size in bytes, 0 for directories |

Long-name entry: `(attr & 0x3F) == 0x0F`. Offset 0 = number 1..20, bit 6 set on the last part, which is stored first; 1 (5 characters), 14 (6), 28 (2) = 13 UTF-16 units; 13 = checksum of the short name. End marked by 0x0000, rest 0xFFFF. Entries stand directly before the short entry, numbers descending.
Checksum over the 11 name bytes, 8 bit: `s = ((s & 1) << 7) + (s >> 1) + byte`. If number order or checksum is wrong, use the short name.
Convert UTF-16 to UTF-8 including surrogate pairs. Name comparison ignores case; ASCII folding is enough for our own paths. ".." with cluster 0 means the root directory, also on FAT32. A directory has at most 65536 entries: use this as loop limit.
Skip names that begin with "." or "._" (files left by macOS); this is a user-interface choice.

### 9.5 Writing: the safest design
The project rule is "SD writes only inside files of our own folder". Creating or growing a file unavoidably changes FAT, FSInfo and directory sectors, which lie *outside* our files. So:

- **Design A (recommended, meets the rule literally):** the SD package contains ready-made files of fixed size in `/3ds/dj3/` (settings, saved state). At mount the bare version looks each one up, follows its chain and registers its sector runs in a write table. The SD write function refuses every sector not in this table. No FAT, directory or FSInfo write exists in the program. Contents: header with length, sequence number and checksum, stored twice in alternation, so that power loss costs only the latest save.
- A file that is missing, or not found completely below `/3ds/dj3/`: saving is disabled and shown on the screen. `hal_mkdir` succeeds only for an existing directory.
- **Design B (only if the owner asks for new files):** allocate clusters in the FAT, write data first, then all FAT copies, then the directory entry (size and first cluster), and FSInfo last or set its free count to 0xFFFFFFFF = unknown. FSInfo signatures: 0x41615252 at 0, 0x61417272 at 484, 0xAA550000 at 508; free count at 488, next free at 492 [FAT]. A bug or power loss here can damage the whole card.
- Never write: sector 0, boot sectors, anything of `/luma`, `/Nintendo 3DS`, `boot.firm`, music files.

### 9.6 exFAT
The 3DS system itself wants FAT32, so a card used in this console is normally FAT32. **Recommendation: recognise exFAT, show "card must be FAT32", do not implement it.** Facts for a later read-only version [EX]:

- Boot sector: offset 3 "EXFAT   ", 11-63 zero, 80 FAT offset, 88 cluster heap offset, 92 cluster count, 96 root cluster (all 32 bit), 108 log2 bytes per sector, 109 log2 sectors per cluster. Clusters start at 2; FAT entries are 32 bit; the root directory always uses the FAT chain.
- Directory entries of 32 bytes: 0x85 file (attributes at 4, number of following entries at 1), then 0xC0 stream (flags at 1, name length at 3, valid length 64 bit at 8, first cluster at 20, length 64 bit at 24), then 0xC1 name parts (15 UTF-16 units at 2). 0x00 = end; bit 7 = 0 means unused.
- Stream flags bit 1 = 1: the file is contiguous and **its FAT entries are invalid and must not be read**. Bytes behind the valid length read as zero.

---

## 10. Registers to leave alone

The only CFG9 register we write is 0x10000020 (section 6.1). Never write, and except where noted never read [3C] [GC] [LN include/arm9/drivers/cfg9.h]:

| Address | What |
|---|---|
| 0x10000000, 0x10000001 | SYSPROT9/11: one-way locks for boot ROM and OTP |
| 0x10000002 | RST11 |
| 0x10000004, 0x10000008, 0x10000100 | debug, AES/XDMA control, unknown |
| 0x1000000C - 0x10000014 | game card control, power, delays |
| 0x10000200 | extra ARM9 memory on New 3DS |
| 0x10000FFC | SoC info, **read only**: bit 1 set on New 3DS; usable for `hal_is_n3ds` |
| 0x10010000 | BOOTENV: survives a reboot and is read by the next boot. 0 = cold boot |
| 0x10010010, 0x10010014 | unit info |
| 0x10012000 - 0x100120FF | OTP |
| 0x10006000 - 0x10006FFF | controller 1: port 1 is the eMMC |
| 0x10009000, 0x1000A000, 0x1000B000 | AES, SHA, RSA engines: not needed |
| 0x10004000, 0x10005000, 0x10164000 | game card controllers |
| 0x10122000 | Wi-Fi SDIO |

Also off limits: Wi-Fi flash over SPI (ARM11 side; it holds boot data), and ITCM contents (3.3).

---

## 11. Reboot, power off, battery (MCU)

The MCU is I2C device address 0x4A on the bus with registers at **0x10144000** [3I] [LU arm9/source/i2c.c] [G9 arm9/source/system/i2c.c]. Both processors can reach this bus, so **exactly one may use it. Recommendation: ARM11 owns it** (it needs it for LCD, HOME button and volume slider anyway); ARM9 never touches it, not even in error handlers.

### 11.1 Sequence for `hal_power`
1. ARM11 stops audio and sends "prepare for power" to ARM9.
2. ARM9 finishes the current SD request, waits until the card is ready (8.3), sets SD to "refuse", answers.
3. ARM11 writes the MCU: register **0x22 = 0x01** (LCD off; GodMode9 does this before a reboot to avoid an MCU hang [G9 arm9/source/common/power.c]), waits about 100 ms (own choice), then register **0x20**.
4. Both processors: interrupts off, wait forever.

| Action | Register 0x20 |
|---|---|
| power off | 0x01 (bit 0) |
| reboot; also "back to the system" | 0x04 (bit 2) |

[3I] [G9 arm9/source/common/power.c] [LN source/arm11/power.c, include/arm11/drivers/mcu_regmap.h]. Other bits: 1 = reset of a different kind, 3 = related to FCRAM, 4 = sleep. Do not use them.
A reboot starts boot9strap and Luma3DS again; with no button held this ends in the normal HOME menu. There is no other way back, because the system in FCRAM is gone.
Emergency exit for the user: hold the power button. The MCU has its own forced power-off delay (register 0x24) [LN mcu_regmap.h]; **UNSURE** that it works in every hang.

### 11.2 I2C byte transfer
Registers: +0 data (8 bit), +1 control (8), +2 = 0x02 (16), +4 = 0x0500 (16). Control bits: 0 stop, 1 start, 2 error, 4 acknowledge, 5 read, 6 IRQ, 7 busy/start.
Write a register: data 0x4A, control 0xC2; data = register, control 0xC0; data = value, control 0xC1. After each byte wait for bit 7 = 0 and check bit 4 = 1; if not, control = 0xC5 and start over, at most 8 times.
Read: 0x4A with 0xC2; register with 0xC0; 0x4B with 0xC2; then 0xF0 for each byte except the last, 0xE1 for the last [LU arm9/source/i2c.c] [3I].

### 11.3 Registers that are safe to read [LN include/arm11/drivers/mcu_regmap.h]
0x08 3D slider, 0x09 volume slider (0..0x3F), 0x0B battery percent, 0x0F state bits (bit 1 shell open, bit 3 charger connected, bit 4 charging [3I]), 0x10-0x13 events (**cleared by reading**: bit 0 power button, 1 power held, 2 HOME pressed, 3 HOME released, 5 shell closed, 6 shell opened).

### 11.4 Never write
0x02-0x07 (0x03/0x04 = LCD voltage, **0x05-0x07 = MCU firmware update**), 0x23, 0x24, 0x30-0x3C (clock), 0x40-0x61, or anything about the battery. **Whitelist the write function: 0x20 and 0x22 only** (plus the LED register 0x2D, if a notification light is ever wanted).

---

## 12. Open points

| No. | Point | What we do |
|---|---|---|
| 1 | Controller 3 on every console model | libn3ds supports it and three sources agree; 6.1. If "no card" appears although a card is inserted, build the fallback of section 0, item 3 |
| 2 | SDMMCCTL bits 3, 6, 7 | exactly the value libn3ds writes |
| 3 | Card-detect time | poll up to 500 ms |
| 4 | STATUS bits when masked | unmask all, IE = 0 |
| 5 | PXI FIFO depth, SYNC interrupt bits | test "full"; poll |
| 6 | IE, NDMA, timers, SDMMCCTL left by a loader | initialise everything |
| 7 | Loader versions: addresses and limits are from the current master branches; an older installed Luma3DS could differ | stay inside the intersection of 1.1 |
| 8 | Whole .firm | untested here, no console or emulator. First start: show each step on the screen (arguments, PXI, SD detect, CMD8, ACMD41, size, mount). Keep the first test version **without any write command in the whitelist**; add 0x0C18/0x2C19 when reading works |
