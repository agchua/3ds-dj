# Bare-metal ARM11 facts (after a FIRM loader hands over)

Scope: what `platform/bare` needs on the ARM11 side. Nothing here was run on a console. Every fact carries a
source link; `[?]` marks something uncertain, and section 18 lists all of those with the safest approach.
GPL projects were read for facts only. Do not paste their code.

Numbers: `0x` = hex. Codec registers are written `page:reg` in **decimal**. PA = physical address.
Register widths matter: use the width given.

Source tags (each tag in the text is a link):

| Tag | What |
|---|---|
| [3FIRM] [3BOOT] [3MEM] [3CSND] [3LCD] [3GPU] [3PXI] [3HID] [3CFG] [3SPI] [3MIC] [3I2S] [3PDN] [3IRQ] [3GPIO] [3I2C] | 3dbrew pages |
| [GBATEK] | GBATEK, one page; the section name is given in the text |
| [N-start] [N-sys] [N-power] [N-mmu] [N-codec] [N-csnd] [N-spi] [N-hid] [N-i2c] [N-mcu] [N-gfx] [N-lcd] [N-pdc] [N-irq] [N-pdn] [N-timer] [N-gpio] [N-pxi] [N-map] | libn3ds (GPL-3.0) |
| [Luma-chain] [Luma-start9] [Luma-firm] [Luma-a11] [Luma-start11] [Luma-screen] | Luma3DS (GPL-3.0) |
| [b9s-chain] [b9s-entry] [b9s-firm] [b9s-main9] [b9s-a11] | boot9strap (GPL-3.0) |
| [fb-9] [fb-11] [fb-start] | fastboot3DS (GPL-3.0) |
| [GM9-boot] [GM9-sys] [GM9-codec] [GM9-hid] [GM9-start9] | GodMode9 (GPL) |
| [linux-dts] | linux-3ds device tree (GPL-2.0) |

---

## 0. Never do this

- No access to the eMMC/NAND device, OTP or any ARM9 key hardware from our code. (Project rule.)
- MCU registers never to write: `0x03`, `0x04` (LCD VCOM voltage; wrong values can cause permanent burn-in
  [GBATEK] "MCU Power Control"), `0x05`-`0x07` (MCU firmware unlock/update), `0x0B`-`0x0D` (fuel gauge, read
  only), `0x23`, `0x37`, `0x3F`, `0x58`, `0x59` (volume calibration), `0x60`/`0x61` (battery-backed system
  flags). [3I2C] [GBATEK]
- LCD: do not write the PWM *interval* `0x10202244`/`0x10202A44`. An interval below 0x16 powers the console
  off. [GBATEK] "3DS Video LCD Registers". Only the duty (brightness) register may be changed, and best not even that.
- Do not write N3DS C-stick chip "mode" bytes (unknown effects, possibly reflashing) and never read more than
  0x1A bytes from it (the chip hangs). [GBATEK] "New3DS C-Stick and ZL/ZR-Buttons"
- Do not drive GPIO3 bit 0 on a New 3DS (it is the C-stick interrupt input there). [N-codec] [GBATEK] "GPIO"

---

## 1. FIRM file and entry

### 1.1 Header [3FIRM]

| Offset | Size | Field |
|---|---|---|
| 0x000 | 4 | "FIRM" |
| 0x004 | 4 | boot priority (0) |
| 0x008 | 4 | ARM11 entry |
| 0x00C | 4 | ARM9 entry |
| 0x010 | 0x30 | reserved. **Byte 0x10 bit 0 = SCREEN_INIT request** ([Luma-chain], [b9s-main9], [fb-9]); bit 1 = pre-lockout boot, b9s only: keep 0 ([b9s-main9]) |
| 0x040 | 4 x 0x30 | sections: +0 file offset, +4 load address, +8 size, +0xC copy method (0 NDMA, 1 XDMA, 2 CPU), +0x10 SHA-256 of the section (0x20) |
| 0x100 | 0x100 | signature; the custom loaders below do not check it |

An unused section has size 0.

### 1.2 What the loaders check

| Rule | boot9strap | Luma3DS | fastboot3DS |
|---|---|---|---|
| ARM9 entry non-zero and inside a section | yes | yes | yes |
| ARM11 entry 0, or inside a section | yes | yes | yes |
| offset >= 0x200, offset and size multiples of 0x200, address multiple of 4 | yes | yes | yes |
| SHA-256 of each section | yes | yes | yes |
| ARM9 RAM | 0x08000000-0x08100000 | same | from 0x08000040 |
| VRAM | 0x18000000-0x18600000 | same | only the first 0x200000 (its own buffer follows) |
| DSP RAM + AXIWRAM | 0x1FF00000-**0x1FFFFC00** | same | up to 0x1FFFFDE0 |
| FCRAM | 0x20000000-0x28000000 | same | allowed |
| must not overlap | its buffer at 0x20001000 + file size | its own buffer | its own buffer |
| file size | about 127 MiB | large | **0x400000 (4 MiB)** |

Sources: [b9s-firm] [b9s-main9]; [Luma-firm]; [fb-9].

**Layout that passes all three:** ARM11 image in `0x1FF80000 .. < 0x1FFFFC00`, ARM9 image in ARM9 RAM at
`0x08006000` or another address >= 0x08000040, no FCRAM and no VRAM sections, whole file below 4 MiB. Larger
data belongs on SD, loaded by the ARM9 after start.

### 1.3 ARM9 entry state

| Loader | r0 | r1 | r2 |
|---|---|---|---|
| Luma3DS chain loader | argc | argv | `0x0004BEEF` [Luma-start9] |
| boot9strap | argc | argv | `(minor version << 16) \| 0xBEEF` [b9s-entry] |
| fastboot3DS | argc | argv | `0x0003BEEF` [fb-9] |

- Accept argc/argv only if `(r2 & 0xFFFF) == 0xBEEF`. GodMode9 tests the same way. [GM9-start9]
- `argv[0]` = path such as `sdmc:/boot.firm` or `sdmc:/luma/payloads/x.firm`.
- `argc == 2`: `argv[1]` points to **two** framebuffer sets. `argc == 1`: screens were not requested or not set up.
- Set layout, 3 words each: `top_left, top_right, bottom`. [b9s-chain] [Luma-chain]
- Data cache cleaned, MPU and both caches off, CPU in a privileged mode; the ARM11 entry is written **before**
  the jump to the ARM9 entry, so both CPUs start at almost the same time. [Luma-start9] [b9s-entry]
- argv data sits in ITCM or ARM9 RAM of the loader: copy it before anything else.
- The ARM11 cannot read ARM9 RAM/ITCM: the ARM9 has to pass the six pointers on (section 7).

### 1.4 ARM11 entry state

- **No arguments.** Register contents are undefined.
- Luma/b9s: core 0 runs a small loop copied to 0x1FFFFC00, polls the word at **0x1FFFFFFC**, and branches to
  it when non-zero. [Luma-start11] [Luma-a11] [b9s-a11]
- fastboot3DS: loop at 0x1FFFFE00 with a PXI handshake (0xA8E4, entry, 0x94C6), then the jump. PXI FIFOs may
  therefore hold leftovers: flush them. [fb-11] [fb-start]
- Luma runs its ARM11 stage with SCTLR 0x54078 (MMU and caches off), IRQ/FIQ/abort masked, SVC mode.
  [Luma-start11] Assume nothing and set everything again.
- The entry must be ARM code (not Thumb) at its real physical address.
- Core 1 is parked in the boot ROM; cores 2/3 of a New 3DS are unpowered (section 5).

### 1.5 Screen state when SCREEN_INIT was honoured

| | set 0 | set 1 |
|---|---|---|
| top left | 0x18300000 | 0x18400000 |
| top right | 0x18300000 | 0x18400000 |
| bottom | 0x18346500 | 0x18446500 |

Format BGR8 (24 bit), stride 0x2D0, format words 0x00080341 (top) and 0x00080301 (bottom), backlights on.
[Luma-screen] [b9s-chain] [b9s-a11]

"Are the screens initialised?" test used by Luma: `(*(u8*)0x10141200) != 1`. Cold-boot value of that register
is 0x10001. [Luma-screen] [Luma-chain] [3PDN]

---

## 2. Physical memory map (ARM11 view) [3MEM] [N-map]

| PA | Size | What |
|---|---|---|
| 0x00000000 | 64 KiB | boot ROM (mirror at 0x10000, and high vectors 0xFFFF0000 with MMU off) |
| 0x10000000 | | IO for ARM9 only |
| 0x10100000 | 1 MiB | IO shared by ARM9 and ARM11 |
| 0x10200000 | | IO for ARM11 only: LCD 0x10202000, DMA, GPU 0x10400000 |
| 0x17E00000 | 8 KiB | MPCore private region (SCU, GIC, timers) |
| 0x17E10000 | 4 KiB | L2C-310 controller, New 3DS |
| 0x18000000 | 6 MiB | VRAM |
| 0x1F000000 | 4 MiB | New 3DS extra RAM; needs PDN_LGR_CNT bit 0. Not needed. |
| 0x1FF00000 | 512 KiB | DSP RAM (see below) |
| 0x1FF80000 | 512 KiB | AXIWRAM |
| 0x20000000 | 128 MiB | FCRAM on every model |
| 0x28000000 | 128 MiB | New 3DS only, reachable only after a clock-mode switch (section 14). Do not use. |

- DSP RAM becomes ordinary RAM after writing the bytes `80 84 88 8C 90 94 98 9C` to 0x10140000..7 and again to
  0x10140008..F. [N-start] [3CFG]. Not needed; stay out of it unless short of memory.
- Reserved words at the end of AXIWRAM: 0x1FFFFFA0..0x1FFFFFFF: boot ROM exception hooks (section 3.4),
  **0x1FFFFFDC core 1 entry**, **0x1FFFFFFC core 0 entry**. [N-map] [3BOOT] Keep image, bss and stacks below
  0x1FFFFC00 until both CPUs run our code.
- VRAM is two banks of 3 MiB (0x18000000, 0x18300000). [3MEM]
- The LCD controller, CSND and other DMA masters use physical addresses and **do not see the ARM11 data cache**.

Suggested use: code/stacks/tables in AXIWRAM, heap and the file cache in FCRAM, framebuffers in VRAM.

---

## 3. Core 0 start-up

### 3.1 Order

1. `cpsid aif`, SVC mode.
2. CPU number = `MRC p15,0,r,c0,c0,5` & 3; anything other than 0 loops on `wfi`.
3. SCTLR = `0x00054078` (everything off, reserved bits as at reset; `0x00055078` keeps the I-cache on). ACR = 0. [N-start] [GM9-boot]
4. With r = 0: `c7,c7,0` (invalidate both caches), `c7,c10,4` (DSB), `c7,c5,4` (flush prefetch), then `clrex`.
5. Stacks for SVC/SYS, IRQ, ABT, UND (8-byte aligned).
6. Exception hooks at 0x1FFFFFA0 (3.4).
7. VFP on (3.2).
8. bss clear, page tables, SCU, MMU and caches (3.3).
9. GIC and timer, `cpsie i`.

If the clock mode is to be switched at all it must happen **before the MMU is on**, "or it will hang". [N-sys] [N-pdn]

### 3.2 VFP [N-start]

CPACR (`c1,c0,2`) = 0x00F00000; `c7,c5,4` = 0; FPEXC = 0x40000000; FPSCR = 0x03000000 (nearest, flush-to-zero,
default NaN). Flush-to-zero also avoids the support-code traps for denormals. The VFP11 is VFPv2, 16 double /
32 single registers, no NEON: compile with `-march=armv6k -mtune=mpcore -mfpu=vfpv2 -mfloat-abi=hard`.

### 3.3 MMU, SCU, caches [N-mmu] [GM9-sys]

L1 table: 4096 words, 16 KiB aligned. `TTBR0 = table | 0x12`, `TTBCR = 0`, `DACR = 1` (domain 0 client),
context id 0, FCSE 0.

1 MiB section descriptor (extended format, needs SCTLR.XP bit 23):

```
bits 31-20 base | 18 supersection | 16 S (shared) | 15 APX | 14-12 TEX | 11-10 AP | 8-5 domain | 4 XN | 3 C | 2 B | 1-0 = 2
```

| Type | TEX | C | B | Use |
|---|---|---|---|---|
| strongly ordered | 0 | 0 | 0 | not needed |
| shared device | 0 | 0 | 1 | all IO, always XN |
| normal, not cached | 1 | 0 | 0 | buffers shared with ARM9/DMA |
| normal, write-back, write-allocate | 1 | 1 | 1 | code, heap |

AP = 1 (bits 11-10 = 01) = privileged read/write. Ready values (S = 1 for data so that the SCU keeps cores coherent):

| Region | Descriptor low bits |
|---|---|
| IO | `0x00000416` (AP 1, XN, B) + base |
| normal cached, shared, executable | `0x0001140E` + base |
| normal cached, shared, XN | `0x0001141E` + base |
| normal non-cached, shared, XN | `0x00011412` + base |

Identity map (VA = PA) is enough: 0x101-0x104 (IO), 0x17E (private region and L2C), 0x180-0x185 (VRAM),
0x1FF (DSP RAM + AXIWRAM, executable), 0x200-0x27F (FCRAM). Leave everything else, including page 0, unmapped so
that null pointers fault. Everything else in the boot ROM range is not needed after start.

Turn-on sequence:

1. SCU at 0x17E00000: control = 0x1FFE (off), +0x0C = 0xFFFF (invalidate all tags), control = 0x1FFF (on).
2. `c8,c7,0` = 0 (TLB), DSB.
3. ACR `|= 0x2F` (return stack, both predictors, folding, **bit 5 SMP** = join coherency).
4. SCTLR `|= 0x00C03805` = M 0x1 (MMU), C 0x4 (D-cache), Z 0x800 (branch prediction), I 0x1000 (I-cache), V 0x2000
   (high vectors), U 0x400000 (unaligned access), XP 0x800000 (extended descriptors).
5. Invalidate both caches, DSB, flush prefetch.

Write-through memory behaves as non-cached on this CPU. [N-mmu]

Cache maintenance (32-byte lines, 16 KiB D-cache): clean line `c7,c10,1`; invalidate line `c7,c6,1`;
clean+invalidate line `c7,c14,1`; clean all `c7,c10,0`; clean+invalidate all `c7,c14,0`; each batch ends with
DSB `c7,c10,4`. After another master wrote a buffer, invalidate it **again** just before reading, because the CPU
may have prefetched old lines. For buffers above 16 KiB "clean all" is the cheaper choice.

**L2 on New 3DS: leave off.** Enable bit is 0x17E10100 bit 0, reset 0; it holds garbage at power-up and must be
invalidated by way first; its registers accept 32-bit reads only. [GBATEK] "L2C-310"

### 3.4 Exception vectors

With SCTLR.V = 1 and the MMU on, map a page (second-level table for VA 0xFFF00000, small page at 0xFFFF0000) to a
page that holds eight `ldr pc,[pc,#24]` words followed by eight handler addresses. Order: reset, undefined, SVC,
prefetch abort, data abort, reserved, IRQ, FIQ. [N-start] Alternative without a second-level table: keep V = 0 and map
VA section 0x000 to the megabyte with the vectors; this loses the null-pointer trap, so prefer the first.

Before that, the boot ROM's vectors jump to six 8-byte slots from **0x1FFFFFA0**. Fill each slot's first word with
`0xEAFFFFFE` (branch to self) so an early fault stops cleanly instead of running stale code. [N-start] [N-map]
Which slot belongs to which exception was not confirmed `[?]`; with own high vectors it does not matter.

Useful for the owner's debugging: abort handlers should paint the LCD fill register (section 6.4) in one colour per
exception type; that needs no framebuffer.

---

## 4. Interrupts (GIC of the ARM11 MPCore)

### 4.1 Registers [GBATEK] "ARM11 MPCore Private Memory Region", [N-irq] (32-bit accesses)

| PA | What |
|---|---|
| 0x17E00100 | CPU interface control (bit 0) |
| 0x17E00104 | priority mask (reset 0xF0) |
| 0x17E00108 | binary point (reset 3) |
| 0x17E0010C | acknowledge: bits 0-9 ID, 0x3FF = spurious |
| 0x17E00110 | end of interrupt: write the acknowledged value back |
| 0x17E01000 | distributor control (bit 0) |
| 0x17E01100 + n*4 | enable set, 32 IDs per word (n = 0..3) |
| 0x17E01180 + n*4 | enable clear |
| 0x17E01200 / 0x17E01280 + n*4 | pending set / clear |
| 0x17E01400 + id | priority byte: upper nibble, 0 highest, 0xF never taken |
| 0x17E01800 + id | target CPU bit mask |
| 0x17E01C00 + n*4 | 2 bits per ID: bit 1 = edge (0 level), bit 0 = 1-N model |
| 0x17E01F00 | software interrupt |

128 IDs exist. Set-up: distributor off; clear all enables and pendings; all priorities 0xF0; targets 0; config;
distributor on; mask 0xF0; binary point 3; CPU interface on; IO register 0x10140104 (FIQ mask) = 0xF. [N-irq]
Then per used ID: priority e.g. 0x80, target 1, enable.

Level interrupts must be acknowledged at the device before EOI. libn3ds changes 0x28-0x2D (PSC, PDC, PPF, P3D) to edge "to
prevent IRQ storms": do the same (config bits = 0b11). [N-irq]

### 4.2 IDs we may use [3IRQ] [GBATEK] "3DS ARM11 Interrupts"

| ID | Source |
|---|---|
| 0x1D | private timer |
| 0x1E | private watchdog used as timer |
| 0x28, 0x29 | memory fill 0 and 1 |
| 0x2A / 0x2B | display controller top / bottom (vblank) |
| 0x2C | display transfer / texture copy |
| 0x50 / 0x51 | PXI sync interrupt from ARM9 (its sync bit 29 / bit 30) |
| 0x52 / 0x53 | PXI send FIFO empty / receive FIFO not empty |
| 0x54, 0x55, 0x5C | I2C bus 1, 2, 3 |
| 0x57 | SPI bus of the codec |
| 0x58 | clock mode change |
| 0x5A | microphone |
| 0x5B | buttons |
| 0x60 / 0x62 | shell opened / closed |
| 0x63 | touch pen down |
| 0x64 | headphone jack |
| 0x68 | New 3DS C-stick/ZL/ZR chip |
| 0x71 | MCU |

3dbrew IDs are GIC IDs (first shared one = 0x20). The Linux device tree writes them minus 0x20. [linux-dts]

**Minimum for this project:** timer 0x1D (audio), 0x5A (microphone, only while recording). Everything else can be polled
once per frame, which removes most of the possible interrupt bugs.

### 4.3 Private timer [GBATEK] "ARM11 MPCore - Timer and Watchdog", [N-timer]

| PA | What |
|---|---|
| 0x17E00600 | reload |
| 0x17E00604 | counter, counts down |
| 0x17E00608 | control: bit 0 on, bit 1 auto reload, bit 2 interrupt, bits 8-15 prescaler - 1 |
| 0x17E0060C | event flag, write 1 to clear |
| 0x17E00620 / 24 / 28 / 2C | the same for the second timer; control bit 3 = watchdog mode, keep 0 |
| 0x17E00634 | write 0x12345678 then 0x87654321 to leave watchdog mode |

Input = CPU clock / 2 = 268111856 / 2 = **134055928 Hz**. Period = (prescaler+1) * (reload+1) ticks.

- Audio tick: reload = `0x000FFFFF` gives 2^20 ticks = 7.822 ms = **exactly 256 frames** at our sample rate
  (section 11), because CSND's 67027964 Hz clock is half the timer clock.
- `hal_us`: second timer, reload 0xFFFFFFFF, control 3. Wraps every 32.04 s; extend in software in the audio tick:
  `t64 += (u32)(last - now)`. `us = t64 * 1000000 / 134055928` in 64 bit.
- Behaviour at 804 MHz is not confirmed `[?]`; stay at 268 MHz.

---

## 5. Other cores [3BOOT] [GBATEK] "ARM11 Interrupts", [N-start]

- Core 1 waits in the boot ROM for software interrupt 1, then jumps to the word at 0x1FFFFFDC.
- **Safest: never use it.** Send no software interrupt with ID 1 and leave 0x1FFFFFDC alone.
- To use it later: write the entry PA there, clean the cache line, DSB, write `0x00020001` to 0x17E01F00
  (target list bit 17 = CPU 1, ID 1). It starts with MMU/caches off, does steps 3-7 with its own stacks, uses the
  same tables, sets its own ACR SMP bit, and must not touch the SCU invalidate or the distributor set-up.
- New 3DS cores 2/3 need the LGR2 clock mode plus 0x10141312/0x10141313 and a boot ROM overlay
  (0x10140420/0x10140424). Not used.

---

## 6. Display

### 6.1 Framebuffer geometry

Memory runs along **columns from bottom to top**, columns left to right. [3GPU] [GBATEK] "Top/Bottom Screen and Framebuffer Setup"
Top 400 columns, bottom 320 columns, 240 pixels each. That is exactly `core/dj.h`'s surface: pixel (x, y) is
`px[x*240 + 239 - y]`.

RGB565: 16-bit little endian, red bits 15-11, green 10-5, blue 4-0. Stride = 480 bytes. Sizes: top 192000 bytes, bottom
153600 bytes per buffer. Addresses and stride must be multiples of 16. [GBATEK]

### 6.2 Display controllers: top 0x10400400, bottom 0x10400500 (32-bit accesses only)

| Offset | What |
|---|---|
| +0x5C | picture size (halves: 240 and 400/320). Loaders and libn3ds write the two halves in different order `[?]`; keep the loader's value |
| +0x68 / +0x6C | buffer 0 / 1 address, left eye (or both eyes) |
| +0x94 / +0x98 | buffer 0 / 1 address, right eye |
| +0x70 | format |
| +0x74 | control |
| +0x78 | buffer select and acknowledge |
| +0x90 | stride in bytes |
| +0x80 / +0x84 | colour table index / data (auto increment) |

Format word:

| Bits | Meaning |
|---|---|
| 0-2 | 0 RGBA8, 1 BGR8 (24 bit), **2 RGB565**, 3 RGBA5551, 4 RGBA4444 |
| 4-5 | 0 one buffer, 2 = left/right interleaved (3D); 1 = doubling |
| 6 | pixel doubling, set for the normal 2D top screen |
| 8-9 | DMA burst. The loaders use 3 for buffers in VRAM. 3dbrew warns that 3 gives a black screen with FCRAM buffers |
| 16-31 | DMA interval, 8 |

Sources: [3GPU] [N-gfx] [GBATEK].

| Use | Format word |
|---|---|
| top 2D, RGB565 | **0x00080342** |
| bottom, RGB565 | **0x00080302** |
| top 3D, RGB565 | 0x00080322 plus other timings (6.5) |

These are the loaders' working values with only the colour field changed.

Control: bit 0 enable, bits 8-10 interrupt mode/mask, bit 16 output on. **0x00010501** = one interrupt per frame
(this is what Luma leaves); 0x00010701 = no interrupts. [Luma-screen] [GBATEK]
(3dbrew and libn3ds call bit 8 "H mask", 9 "V mask", 10 "error mask"; GBATEK measured mode 5 = once per frame.
Both descriptions agree on 0x10501.)

Select/ack: bit 0 = buffer shown after the next vblank, bit 4 = current buffer, bits 16-18 = acknowledge interrupt flags.
Write `0x00070000 | next`. [N-gfx] [Luma-screen]

### 6.3 Take-over sequence with SCREEN_INIT (no re-initialisation)

1. 0x10202204 = 0x01000000 and 0x10202A04 = 0x01000000 (both screens forced to black).
2. Clear our own four buffers in VRAM, clean the cache.
3. For each controller: +0x68, +0x6C, +0x94, +0x98 = addresses (for 2D put the left address in the right-eye registers);
   +0x90 = 480; +0x70 = format; +0x74 = 0x00010501; +0x78 = 0x00070000.
4. Wait for two frame interrupts (or 40 ms by timer).
5. 0x10202204 = 0, 0x10202A04 = 0.

Leave all timing registers (+0x00..+0x4C, +0x5C..+0x64, +0x9C) as the loader set them.

Proposed VRAM: top A 0x18000000, top B 0x18030000, bottom A 0x18060000, bottom B 0x18090000 (right-eye buffers later at
0x180C0000 and 0x180F0000). They do not overlap the loader's buffers from 0x18300000, so step 1 can even be skipped
without garbage on screen.

Swap per frame: finish drawing, `clean all` + DSB, write +0x78, then wait for the next vblank before drawing in the old
front buffer. To poll without interrupts: the counter at **+0x54** is the position along the 400/320-pixel axis (the slow, frame axis;
libn3ds `v_count`, GBATEK `H_CURR_POS`). `counter >= 402` = frame blanking in 2D mode on both screens. [N-gfx] [GBATEK]

Naming trap: the panels scan along the short side. GBATEK's "V" registers are the fast 240-pixel axis and its "H" the slow axis;
libn3ds names them the other way round. "Vblank" in this file always means the slow axis, once per frame.

Frame time = 451 * 414 * 24 CPU clocks = 4481136 clocks = 16.7137 ms (**59.831 Hz**), from the totals 450 (+0x00) and
413 (+0x24). [N-gfx] [GBATEK] Audio blocks are 7.8219 ms, so a frame needs 2.137 blocks on average: never tie audio to frames.

### 6.4 LCD block 0x10202000 [3LCD] [N-lcd] [GBATEK] "3DS Video LCD Registers"

| PA | What |
|---|---|
| 0x10202000 | parallax: bits 0-1 PWM output (1 = on), bits 16-17 enable output (1 = on). 0x00010001 on, 0 off |
| 0x10202004 | parallax PWM timing, normally 0x0A390A39 |
| 0x1020200C | clock disable, bit 0 top, bit 16 bottom |
| 0x10202014 | bit 0 = 1 run, 0 = reset of both screens |
| 0x10202204 / 0x10202A04 | forced colour: red bits 0-7, green 8-15, blue 16-23, enable bit 24 |
| 0x10202240 / 0x10202A40 | backlight duty = brightness, 0..0x3FF. **Keep the loader's value** |
| 0x10202244 / 0x10202A44 | backlight interval and flags. Do not write |

Luma's brightness levels are 0x26, 0x39, 0x4C, 0x5F. [Luma-screen] If a brightness control is wanted, use only these four.

### 6.5 Timing registers and stereoscopic 3D (optional, off by default) [N-pdc] [N-gfx] [N-lcd]

`hi:lo` = `hi << 16 | lo`. Only needed for 3D or for a full initialisation without the loader.

| Offset | top 2D | top 3D | bottom |
|---|---|---|---|
| +0x00 | 450 | 450 | 450 |
| +0x04 | 209 | 209 | 209 |
| +0x08, +0x0C | 449 | 449 | 449 |
| +0x10 | 0 | 0 | 205 |
| +0x14 | 207 | 207 | 207 |
| +0x18 | 209 | 209 | 209 |
| +0x1C | 453:449 | 453:449 | 453:449 |
| +0x20 | 1:0 | 1:0 | 1:0 |
| +0x24 | 413 | **827** | 413 |
| +0x28 | 2 | 2 | 82 |
| +0x2C, +0x30 | 402 | **802** | 402 |
| +0x34 | 402 | **802** | 79 |
| +0x38 | 1 | 1 | 80 |
| +0x3C | 2 | 2 | 82 |
| +0x40 | 406:402 | **806:802** | 408:404 |
| +0x44 | 0 | 0 | 0 |
| +0x48 | 0 | 0 | 0x11 |
| +0x5C | 400:240 | 400:240 | 320:240 |
| +0x60 | 449:209 | 449:209 | 449:209 |
| +0x64 | 402:2 | **802:2** | 402:82 |
| +0x9C | 0 | 0 | 0 |

GBATEK prints slightly different resting values for the 2D screens (for example +0x40 = 403:402, +0x9C = 402:0); both work, which is one more reason to keep
the loader's 2D values: read and save the bold registers before switching to 3D and write the saved values back afterwards.

3D on, documented by libn3ds, not tested by us. Do it under forced black, right after a frame interrupt:

1. Write the bold values of the 3D column to 0x10400400.
2. Format 0x00080322; left buffer in +0x68/+0x6C, right buffer in +0x94/+0x98, both 240x400, stride 480.
3. 0x10202000 = 0x00010001; MCU register 0x2C = 1 (3D LED, Old 3DS only).
4. Off: MCU 0x2C = 0, 0x10202000 = 0, saved timings, format 0x00080342, right-eye addresses = left-eye addresses.

Frame blanking in 3D mode starts at counter 802, not 402. The 2DS family has no barrier: skip for models 3 and 5 (section 10.3).
**Safest approach: ship without it** and use the 3D slider as an effect control; it also saves drawing the top screen twice.

### 6.6 If argc is 1 (screens off)

Always set the SCREEN_INIT bit, then argc is 2 with all three loaders. If it is still 1 the plain answer is: blink the
notification LED (10.3) and reboot after a key press. A full initialisation in outline: 0x10141200 = 0x1007F; both
timing presets; colour table 0..255 = i*0x010101; 0x10202014 = 1; 0x1020200C = 0; I2C LCD controllers (bus 2, devices 0x2C and
0x2E): register 0x11 = 0x10, top only 0x50 = 1, 0x60 = 0, 0x01 = 0x10; MCU 0x22 = 0x02, wait 50 ms, 0x22 = 0x28.
[N-gfx] [N-lcd] [GBATEK] "3DS I2C LCD Screen Controllers"

### 6.7 Hardware memory fill (optional) [3GPU] [N-gfx]

0x10400010 (unit 0) / 0x10400020 (unit 1): +0 start >> 3, +4 end >> 3, +8 value, +0xC control. Control 0x201 = 32-bit fill +
start; bit 1 = finished. VRAM only. Clean and invalidate the CPU cache for that range first.

---

## 7. PXI (messages between the CPUs) [3PXI] [N-pxi] [GBATEK] "PXI Registers"

| ARM11 | ARM9 | What |
|---|---|---|
| 0x10163000 | 0x10008000 | sync: byte 0 received, byte 1 to send (write-only), byte 3 control |
| 0x10163004 | 0x10008004 | FIFO control, 16 bit |
| 0x10163008 | 0x10008008 | send, 32 bit |
| 0x1016300C | 0x1000800C | receive, 32 bit |

- FIFO: 16 words each way ([GBATEK]: same as on the DS).
- Control: bit 0 send empty, 1 send full, 2 send-empty IRQ, 3 flush send, 8 receive empty, 9 receive full, 10 receive IRQ,
  14 error (write 1 to clear), 15 enable.
- Sync byte 3: bit 7 IRQ enable, bit 6 trigger the other CPU; the ARM9 has bit 5 (IRQ 0x50) and bit 6 (IRQ 0x51).
- Write sync byte 1 with an 8-bit store, so the unreadable part is not lost.

Start on both sides: sync = 0x80000000, control = 0xC008, then read the receive register until bit 8 is set. Handshake as
in libn3ds: ARM9 sends sync byte 0x99 and waits for 0x11; ARM11 waits for 0x99 and sends 0x11. Only then use the FIFO.
Because each CPU flushes only its **send** FIFO, both must finish the set-up before the first message: the handshake guarantees it.

Bulk data (SD sectors) goes through FCRAM: ARM11 sends command words, ARM9 reads the file into the buffer, cleans its
cache, answers; ARM11 invalidates the range before reading. Buffers 32-byte aligned and a multiple of 32 bytes long.
First message from the ARM9 should carry: argc flag and the six framebuffer addresses.

Shutdown: control = 0x4008, sync = 0.

---

## 8. Buttons

`0x10146000`, 16 bit, **0 = pressed**: bit 0 A, 1 B, 2 Select, 3 Start, 4 Right, 5 Left, 6 Up, 7 Down, 8 R, 9 L, 10 X, 11 Y.
[3HID] [N-hid] [GM9-hid] [GBATEK] These are the project's `K_*` bits: `keys = ~reg & 0xFFF`.

HOME, POWER and the Wi-Fi button come from the MCU (10.3); shell and pen state from GPIO (section 13).

**New 3DS ZL, ZR, C-stick:** I2C bus 3, device 0x54 (write) / 0x55 (read), no register number: address for reading and take 4 bytes.
[3I2C] "Device 17", [GBATEK] "New3DS C-Stick and ZL/ZR-Buttons"

| Byte | Meaning |
|---|---|
| 0 | status, 0x80..0x83 valid (0xFF bad) |
| 1 | bit 2 (0x04) ZL, bit 1 (0x02) ZR; 1 = pressed |
| 2 | C-stick X signed, about +-0x10 (right positive) |
| 3 | C-stick Y signed, about +-0x10 (up positive) |

- 0x10148002 (CNTEX) must be 2 and 0x10148004 = 0x0500 first, otherwise the replies are garbage (the boot ROM does not set this bus). [GBATEK]
- The chip runs from power-up on; nothing has to be written. GPIO3 bit 0 = 0 means new data.
- Accept a reading only if byte 0 is 0x80..0x83 and all acknowledge bits were good. Poll once per frame, New 3DS only.

---

## 9. SPI and codec (touch, circle pad, sound path)

### 9.1 SPI bus of the codec [3SPI] [N-spi]

`0x101401C0` (32 bit) = 7: new register interface for all three buses. Codec: base **0x10142800**, chip select 0, clock
setting 5 (16 MHz).

| Offset | What |
|---|---|
| +0x00 | control: bits 0-2 clock, 6-7 chip select, 13 direction (1 = write), 15 start/busy |
| +0x04 | write 0: release chip select |
| +0x08 | length in bytes |
| +0x0C | FIFO, 32 bit |
| +0x10 | status, bit 0 FIFO full (writing) or empty (reading): wait for 0 at every 32-byte step |
| +0x18 / +0x1C | interrupt mask / flags (write 7 to clear) |

Transfer: length; control = `0xA005` (write) or `0x8005` (read); move `ceil(len/4)` words, waiting for +0x10 bit 0 = 0 before each
group of 8 words; wait until control bit 15 = 0. A register read is a write phase followed by a read phase **without** releasing chip select in
between; at the end +0x04 = 0.

### 9.2 Codec access [N-codec] [N-spi]

- Page select: write bytes `{0x00, page}`. Remember the current page and only change it when needed.
- Write: `{reg << 1, value, value+1 ...}`. Read: write `{reg << 1 | 1}`, then read n bytes. Register numbers auto-increment.
- "mask(page:reg, value, mask)" below = read, replace the masked bits, write.

### 9.3 Touch and circle pad only

This is all that GodMode9 does, so it is a proven minimum. [GM9-codec] [N-codec] [GBATEK] "3DS TSC, Register Summary"

Page 103, in this order: 36 = 0x98; 38 = 0x00; 37 = 0x43; 36 = 0x18; 23 = 0x43; 25 = 0x69; 27 = 0x80; 39 = 0x11; 38 = 0xEC; 36 = 0x18;
37 = 0x53. Then enable: mask(38, 0x80, 0x80); mask(36, 0x00, 0x80); mask(37, 0x10, 0x3C).

Reading, once per frame: if `(103:38 & 2) == 0`, read 52 bytes from 251:1, big-endian 16-bit values:

| Byte offset | Data |
|---|---|
| 0 | touch X, 5 samples |
| 10 | touch Y, 5 samples |
| 20 | circle pad Y, 8 samples |
| 36 | circle pad X, 8 samples |

- Pen is down if bit 12 of the first touch X sample is **0**.
- Screen x = raw * 320 / 4096, y = raw * 240 / 4096 (raw 12 bit). No per-console calibration: a few pixels off is possible. Use the
  median of the samples and leave a margin of 4 pixels around small buttons.
- Circle pad: `v = (raw & 0xFFF) - 2048`; X must be negated; Y up positive. Average the 8 samples. Not calibrated: take the
  centre at start-up as zero if it is within +-300, dead zone about 15 % of full scale, then scale to +-155. Full deflection is not documented exactly `[?]`: track the
  largest value seen, starting from an assumed 1400.

### 9.4 Sound path, full initialisation [N-codec]

Values in decimal registers, hex data. Audio needs this; without it CSND plays into a codec whose DAC is off.

1. `0x10141220` (8 bit, PDN_I2S_CNT) = 2 (I2S clock on). 100:1 = 1, wait 40 ms, select page 0 again.
2. 100:67 = 0x11; mask(101:119, 1, 1); mask(0:57, 0x66, 0x66); 101:122 = 1; mask(100:34, 0x18, 0x18).
3. Jack: GPIO2 (0x10147010) bit 0, 1 = headphones. 100:69 bits 4-5 = `0x20` speaker or `0x30` headphones. mask(100:67, 0, 0x80), then
   mask(100:67, 0x80, 0x80).
4. Clocks: 0:11 = 0x87 (I2S1 at 32.7 kHz); mask(100:124, 0, 1) (I2S2 at 47.6 kHz).
5. Microphone (skip if not wanted): see section 12.
6. mask(100:49, 0x44, 0x44); 0:65 = 0xFD; 0:66 = 0xFD; 100:123 = 0xEC.
7. **Old 3DS only (model byte 0):** GPIO3 bit 0 as output, high, wait 10 ms (pop suppression).
8. I2S: 0x10145000 = 0, 0x10145002 = 0, then 0x10145000 = **0xC800**, 0x10145002 = **0xE000** (16 bit each).
9. mask(101:17, 0x10, 0x1C); 100:122 = 0; 100:120 = 0.
10. Mute: mask(0:63, 0, 0xC0); 0:64 = 0x0C; mask(100:119, 0x0C, 0x0C). Wait until (100:38 & 0x44) == 0x44 (I2S1) and (100:38 & 0x88) == 0x88 (I2S2), polling
    every 1 ms, at most 100 ms.
11. Filters (table below).
12. mask(100:118, 0xC0, 0xC0) (DAC power), wait 10 ms, then until (100:37 & 0x88) == 0x88, at most 100 ms.
13. 101:10 = 0x0A (routing).
14. Unmute: mask(0:63, 0xC0, 0xC0); 0:64 = 0; mask(100:119, 0, 0x0C).
15. Headphones: 101:11 = 0x3C if `(0:2 & 0x0F) <= 1 && ((0:3 & 0x70) >> 4) <= 2`, else 0x1C; 101:12 = 0x04; 101:22 = 0; 101:23 = 0.
16. Speaker: mask(101:17, 0xC0, 0xC0); 101:18 = 0x06; 101:19 = 0x06; 101:27 = 0x07; 101:28 = 0x07. Wait 38 ms.
17. Old 3DS only: GPIO3 bit 0 = 0, wait 18 ms.
18. Section 9.3.

GBATEK's register list shows the same values for these registers, except that it lists 100:123 and the volumes as taken from the calibration file. [GBATEK] "3DS TSC, Register Summary"

Every wait needs a time limit; on time-out go on and note it on the debug line.

Filters. Each value is 16 bit signed, sent **big endian**; a biquad is b0, b1, b2, a1, a2 (10 bytes).
`ID` = 32767, 0, 0, 0, 0.

| Target page:reg | Length | Values |
|---|---|---|
| 9:2, 9:8, 10:2 | 6 | 32767, 0, 0 |
| 8:12, 8:76, 10:12 | 50 | {-12959, -8785, 32767, 8785, 12959} three times, then ID, ID |
| 11:2, 11:66 (headphones, 32 kHz) | 30 | ID, ID, {32736, -16368, 0, 16352, 0} |
| 11:32, 11:96 (headphones, 47 kHz) | 30 | ID, ID, {32745, -16372, 0, 16361, 0} |
| 12:2, 12:66 (speaker, 32 kHz) | 30 | {32767, -27535, 22413, 30870, -29096}, {-14000, 30000, -14000, 0, 0}, {32736, -16368, 0, 16352, 0} |
| 12:32, 12:96 (speaker, 47 kHz) | 30 | {32767, -28995, 25277, 31456, -30200}, {-14402, 30000, -14402, 0, 0}, {32745, -16372, 0, 16361, 0} |

These are libn3ds's defaults, used when no calibration file is on the SD card. Write them all as listed: the last speaker section blocks very low
frequencies, which the small speakers should not get. Do not leave blocks unwritten: coefficient RAM content after the soft reset is unknown.

### 9.5 While running

- Headphone jack: when GPIO2 bit 0 changes and stays stable for 100 ms, repeat step 3's 100:69 write. The analogue outputs are both set up already.
- Volume: the slider is applied without our help: the MCU forwards it to the codec ([GBATEK] "MCU Status"), if 0:116 bit 7 = 1, which is
  the default ([N-codec]). `hal` volume should therefore be done in the mixer.
- The 53 bytes of the touch read take about 27 us at 16 MHz (computed). Do it in the main loop, never from two contexts at once.

### 9.6 Before power off or reboot [N-codec]

Stop CSND channels. Old 3DS: GPIO3 bit 0 = 1, 10 ms. mask(103:37, 0, 3); mask(103:38, 0, 0x80); mask(103:36, 0x80, 0x80);
mask(100:118, 0, 0xC0), 30 ms, wait (100:37 & 0x88) == 0 (limit 100 ms); mask(100:34, 2, 2), 30 ms. 0x10145000 = 0, 0x10145002 = 0; 0x10141220 = 0; Old 3DS: GPIO3 bit 0 = 0,
18 ms. Always run this sequence; put a time limit on each wait so that power off can never hang.

---

## 10. I2C and MCU

### 10.1 Bus registers [3I2C] [N-i2c]

Bus 1 = 0x10161000, **bus 2 = 0x10144000** (MCU, LCD), **bus 3 = 0x10148000** (C-stick). GBATEK numbers them 0, 1, 2.

| Offset | Width | What |
|---|---|---|
| +0 | 8 | data |
| +1 | 8 | control: bit 0 stop, 1 start, 2 error/pause, 4 ack, 5 read, 6 IRQ enable, 7 run/busy |
| +2 | 16 | extended control = 2 (wait while the slave holds the clock) |
| +4 | 16 | clock = 0x0500 |

Write registers: wait busy = 0; data = device, control = 0x82; wait; check bit 4 = 1. data = register, control = 0x80; wait; check. Then each data byte with
control 0x80, the last one 0x81.
Read: device and register as above; data = device | 1, control = 0x82; wait; check. Then for each byte control = 0xB0 (last byte 0xA1), wait, read data.
On a missing ack: control = 0x85, wait, start again, at most 8 tries, then report failure. Limit every busy wait to about 10 ms.

For the C-stick chip start directly with data = 0x55, control 0x82.

### 10.2 MCU: bus 2, device 0x4A. Registers we use [3I2C] [N-mcu] [GBATEK]

| Reg | Access | What |
|---|---|---|
| 0x08 | R | 3D slider, raw 0..255 |
| 0x09 | R | volume slider 0..63 |
| 0x0B | R | battery percent |
| 0x0F | R | bit 1 shell open, bit 3 adapter, bit 4 charging, bits 5/6 backlights, bit 7 panel power |
| 0x10-0x13 | R | event bits, **cleared by reading**: 0 POWER pressed, 1 POWER held (3 s; the MCU itself cuts power after about 12 s more), 2 HOME pressed, 3 HOME released, 4 Wi-Fi button, 5 shell closed, 6 opened, 14/15 charging stopped/started, 22 volume moved, 24-29 LCD power events |
| 0x18-0x1B | RW | event mask, 1 = event disabled. Clear bits 0-3 and 5-6 if they are set |
| 0x20 | W | bit 0 = power off, bit 2 = reboot |
| 0x22 | W | LCD power: bit 1 panels on, 2/3 bottom backlight off/on, 4/5 top backlight off/on, bit 0 all off |
| 0x29 | W | power LED mode, 0 = normal |
| 0x2C | W | 3D LED, 0/1 |
| 0x2D | W | notification LED, 100 bytes (10.3) |
| 0x40 | RW | bit 0 accelerometer on (keep the other bits) |
| 0x45-0x4A | R | X, Y, Z, 16-bit little endian |
| 0x7F | R | block of 19 bytes: byte 9 model, byte 0x12 raw buttons |

### 10.3 Details

- Poll the four event bytes once per frame (or when 0x71 / GPIO3 bit 9 signals). One read of 4 bytes: a second read has lost them.
- Model byte: 0 Old 3DS, 1 Old 3DS XL, 2 New 3DS, 3 2DS, 4 New 3DS XL, 5 New 2DS XL. Raw buttons byte: bit 0 POWER, bit 1 HOME, 0 = pressed.
  If the MCU firmware is very old the model byte is not valid (0xAA); use the SOCINFO register then. [GBATEK] "MCU Misc Status"
- New 3DS test without the MCU: `0x10140FFC` bit 2 = 1. [3CFG] [N-pdn] `hal_is_n3ds` should use this.
- 3D slider: raw value is not calibrated. Map 0x20..0xE0 to 0..1 with clamping `[?]`.
- Accelerometer: resting value on the gravity axis about 0x4100 raw; the lowest 4 bits are noise, use `>> 4`. [GBATEK] [N-mcu]
- Notification LED: bytes `{delay, smoothing, repeat, 0}` then 32 red, 32 green, 32 blue. One steady colour: all 32 entries the same,
  delay 0, smoothing 0, repeat 0xFF. Useful as "alive" signal before the screens work.
- `hal_battery`: reg 0x0B, + 1000 if 0x0F bit 4. Once a second is enough.
- Shell closed: switch the backlights off with 0x22 = 0x14, on again with 0x28; audio can go on.

### 10.4 Power off, reboot, exit

1. Tell the ARM9 to close all files and flush SD; wait for its answer (limit 2 s).
2. Section 9.6, screens to forced black.
3. Interrupts off, clean D-cache.
4. MCU 0x20 = 1 (off) or 4 (reboot). Both CPUs then loop on `wfi`.

There is no documented way back into Luma's menu: **exit = reboot**. [N-power] [N-mcu]

---

## 11. CSND: sound output, 0x10103000 [3CSND] [N-csnd] [GBATEK] "CSND Registers"

| Offset | Width | What |
|---|---|---|
| +0x000 | 16 | master volume 0..0x8000 |
| +0x002 | 16 | bit 0 mute, bit 14 resampling filter (0 sounds "dissonant"), bit 15 enable. **0xC000** |
| +0x400 + n*0x20 | | channel n, 0..31 |

Channel:

| Offset | Width | What |
|---|---|---|
| +0x00 | 16 | bit 6 linear interpolation, 7 hold last sample, 10-11 repeat (0 manual, **1 loop**, 2 one shot), 12-13 format (0 PCM8, **1 PCM16**, 2 IMA-ADPCM, 3 PSG), 14 run, 15 start/busy |
| +0x02 | 16 | `0x10000 - 67027964 / rate`; above 0xFFBE the channel hangs |
| +0x04 | 16 | volume right 0..0x8000 |
| +0x06 | 16 | volume left |
| +0x08, +0x0A | 16 | capture volumes, 0 |
| +0x0C | 32 | start address (PA) |
| +0x10 | 32 | total size in bytes (bits 0-26), at least 16 |
| +0x14 | 32 | loop restart address (PA) |
| +0x18, +0x1C | 32 | ADPCM state, 0 |

Readable start bit and address need bit 15 of +0x002 (0x10103000 bit 31).

### 11.1 Rate

Divider 2048 gives register **0xF800** and 67027964 / 2048 = **32728.498 Hz** = the project's 32728 Hz.

### 11.2 Stereo ring

Two mono channels with separate buffers (L and R are not interleaved in memory):

| | channel 0 | channel 1 |
|---|---|---|
| start and loop address | ring L | ring R |
| size | ring bytes | ring bytes |
| volume right / left | 0 / 0x8000 | 0x8000 / 0 |

1. 0x10103002 = 0xC000, 0x10103000 = 0x8000.
2. All 32 channels: +0x00 = 0.
3. Clear both rings, clean the cache.
4. Program both channels; control = `0x9400` (start, PCM16, loop) without bit 14.
5. With interrupts off: control `|= 0x4000` on channel 0, then at once on channel 1 (they start within a few bus cycles).
6. Note the timer value: this is ring position 0.

Alternative control with interpolation: 0x9440. Not needed at a 1:1 divider.

Ring size: 2048 frames (8 blocks of 256, 4096 bytes per channel, 62.6 ms). Put the rings in non-cached memory (0x00011412 section or page) so that no
clean can be forgotten.

### 11.3 Refill

There is no documented CSND interrupt. Two position sources:

- Private timer: `frames = ticks / 4096`, exact, since both clocks come from the same 268111856 Hz source (4 * 67027964). This is the
  **recommended** one: the timer interrupt every 2^20 ticks is precisely one block. [N-timer] [N-csnd] (relation computed by us)
- Channel +0x0C: libn3ds reads it as the current play position. Use it as a check at start: if after 10 ms the value has changed, use it to correct
  the timer count once a second; if it never changes, ignore it. `[?]`

Keep the writer 2 to 3 blocks ahead of the player: latency 16 to 23 ms.

### 11.4 The way to the ear [3I2S] [N-codec] [GBATEK] "CODEC Registers"

`0x10145000` I2S1: DSP, GBA sound, microphone. `0x10145002` I2S2: **CSND**. Each 16 bit:

| Bit | I2S1 | I2S2 |
|---|---|---|
| 0-5 | DSP volume (max 0x20) | - |
| 6-11 | GBA volume (max 0x20) | - |
| 12 | microphone timing | - |
| 13 | 0 = 32.7 kHz, 1 = 47.6 kHz | same |
| 14 | master clock 16 MHz (1) or 8 MHz (0) | same |
| 15 | enable | enable |

- Values: I2S1 = 0xC800, I2S2 = 0xE000 (47.6 kHz; CSND mixes and resamples on its own). They must match codec registers 0:11 and 100:124 (9.4).
- Bits 12-14 can only be changed while the enable bit is 0: write 0 first.
- GBATEK says the wrong master clock bit makes the sound "dissonant" and names 0 as the 3DS value; libn3ds uses 1 together with the codec
  values above. Use the libn3ds set as a whole. `[?]` If the first test sounds wrong, try 0xA000 for I2S2.
- 1:1 operation (I2S2 = 0xC000 and 100:124 bit 0 = 1) should also work, but nobody was seen using it `[?]`.

---

## 12. Microphone, 0x10162000

[3MIC]; bit list from the DSi chapter of [GBATEK] "DSi Microphone and SoundExt"; its 3DS chapter says the registers "are about same as for DSi" `[?]`.

`0x10162000`, 16 bit:

| Bit | What |
|---|---|
| 0-1 | format: 2 = plain mono, 0 = every sample twice |
| 2-3 | rate: I2S rate / 1, 2, 3, 4 |
| 8 / 9 / 10 | FIFO empty / half full (8 words) / full (16 words) |
| 11 | overrun, FIFO stopped |
| 12 | write 1 = clear FIFO and overrun, only while bit 15 = 0 |
| 13-14 | interrupt: 0 off, 2 when full, 3 when half full |
| 15 | enable |

`0x10162004`, 32 bit: two signed 16-bit samples, the first in the low half. FIFO 16 words = 32 samples = 0.98 ms at 32.7 kHz.

Start:

1. Codec [N-codec]: mask(100:34, 0, 4); 4:8 = {32737, -32737, 32705} (6 bytes, big endian); 5:8 and 5:72 = 56 bytes each = {32767, 0, 0} and five times `ID`;
   mask(1:48, 0x40, 0xC0); mask(1:49, 0x40, 0xC0); 101:51 = 3 (bias); mask(101:65, 0, 0x3F); mask(101:66, 2, 3); 1:47 = 43 (gain). For 101:65 and 101:66 write, read
   back, and repeat until the value sticks, at most 64 times.
2. Unmute [GBATEK] "3DS TSC": 0:81 = 0x80, 0:82 = 0x00. (Mute: 0:81 = 0, 0:82 = 0x80.) libn3ds does not do this step.
3. I2S1 already runs at 32.7 kHz with its enable bit set (9.4 step 8).
4. 0x10162000 = 0; = 0x1000; = **0xE002** (enable, interrupt at half full, plain mono, rate/1). Data rate = 32728.498 Hz, the project's SR.
5. Interrupt 0x5A: read 8 words, or until bit 8 is set; if bit 11 is set: write 0, 0x1000, 0xE002 again. That is about 2050 short interrupts per second.

Safest approach: `hal_mic_start` checks after 100 ms that samples arrived and are not all 0 or -1; if not, it stops the unit and returns failure, and the
UI greys the microphone out. With headphones that have a microphone the internal one stays selected by the values above.

---

## 13. GPIO, 0x10147000 [3GPIO] [N-gpio] [GBATEK] "3DS GPIO Registers"

| PA | Width | What |
|---|---|---|
| 0x10147000 | 16 | in: bit 1 pen (0 = down), bit 2 shell (1 = closed) |
| 0x10147010 | 8 | data: bit 0 headphones (1 = plugged) |
| 0x10147011 | 8 | direction, 1 = output. Leave 0 |
| 0x10147012 / 13 | 8 | interrupt edge / enable |
| 0x10147020 | 16 | data 3: bit 0 New 3DS: C-stick ready (0 = data), Old 3DS: pop suppression; bit 9 MCU event (0 = event) |
| 0x10147022 | 16 | direction |
| 0x10147024 / 26 | 16 | interrupt edge / enable |

(libn3ds calls the blocks 1, 2, 3 and GBATEK 0, 1, 3; the addresses count.)

---

## 14. Clock switch on the New 3DS [3PDN] [N-pdn] [GM9-sys]

- `0x10140FFC` bit 1/2: New 3DS clock modes exist. `0x10141300`, 16 bit: 0 = 268 MHz (Old 3DS mode), 1 = 268 MHz New 3DS mode, 5 = 804 MHz;
  bit 15 = switch finished, write it back to clear.
- Sequence (before the MMU): interrupt 0x58 enabled at the GIC, all running cores idle; write mode; `wfi` until bit 15; write back; clear pending 0x58.
  For 804 MHz first 0x10141304 = 0x101 and a wait of about 400 cycles, afterwards 0x10140400 = 3.
- **Decision for the first version: do not switch.** Old and New 3DS then run the same code with the same timer rate. If the loader left another mode
  (`(reg & 7) != 0`), do not change it either; modes 0 and 1 are both 268 MHz.

---

## 15. Order of work in `main`

1. ARM9: save argv data, start PXI. ARM11: 3.1, PXI handshake, receive framebuffer info.
2. Notification LED blue (I2C works, both CPUs live).
3. Section 6.3; a plain coloured picture appears.
4. Timers, buttons, 9.3 (touch), MCU polling.
5. 9.4 and 11: sound. Its waits add up to roughly 120 ms.
6. SD through the ARM9, application.

On a failure: LED colour and forced LCD colour per step, so the owner can report one colour instead of debugging.

| `hal_*` need | Section |
|---|---|
| screens, swap | 6 |
| audio blocks of 256 | 11.2, 11.3 |
| microphone | 12 |
| keys, ZL/ZR, stick, touch | 8, 9.3 |
| accelerometer, 3D slider, battery | 10.2, 10.3 |
| `hal_us` | 4.3 |
| `hal_power` 0 exit = reboot, 1 reboot, 2 off | 10.4 |
| `hal_is_n3ds` | 10.3 |

---

## 16. Traps seen in other projects

- Display controller, LCD and fill registers accept only 32-bit accesses. [3GPU] [N-gfx]
- Do not stop a display controller in the middle of a transfer from FCRAM: the bus can hang. Buffers in VRAM and forced black avoid it. [N-gfx]
- Speculative reads bring stale lines into the cache: invalidate after, not only before, a transfer. [N-mmu]
- fastboot3DS's own FIRM buffer is VRAM + 0x200000: no sections there. [fb-9]
- The Luma chain loader does not wait for the "backlight on" event, so such an event can still arrive in MCU 0x10-0x13: ignore unknown events. [N-lcd]
- Loaders can leave the clock register's bit 15 set. [N-pdn]
- Interrupts 0x28-0x2D as level type cause interrupt storms. [N-irq]
- A long I2C or SPI wait inside the audio interrupt causes drop-outs: the audio interrupt only counts and mixes.
- Before the first FCRAM use, no set-up is needed: the boot ROM and loader have it running (Luma's own payload buffer is there). [Luma-firm] [b9s-main9]

---

## 17. Values computed here (not quoted)

| Value | Calculation |
|---|---|
| timer 134055928 Hz | 268111856 / 2 |
| 32728.498 Hz | 67027964 / 2048 |
| 4096 timer ticks per audio frame, 2^20 per block | 134055928 / 32728.498 |
| 59.831 Hz | 268111856 / (451 * 414 * 24) |
| section descriptors in 3.3 | from the bit list there |
| format words 0x80342, 0x80302, 0x80322 | loader values with colour field 2 |

---

## 18. Uncertain points, with the safest approach

| Point | Why uncertain | Safest approach |
|---|---|---|
| Anything on real hardware | no console, no emulator here | LED and screen colours per start step (section 15) |
| Order of the six slots at 0x1FFFFFA0 | not found in the pages read | same endless loop in all; own high vectors |
| Halves of display register +0x5C | sources disagree | keep the loader's value |
| 3D timings and barrier | only libn3ds documents the sequence | no stereoscopic mode in the first version |
| Channel +0x0C as play position | libn3ds yes, GBATEK only says readable | timer is the master, register is a check |
| CSND +0x14 | 3dbrew names it a second address, libn3ds and GBATEK loop restart | mono channels, +0x14 = start address |
| CSND rate register sign | GBATEK's formula is marked wrong by itself | `0x10000 - divider` as in libn3ds |
| I2S master clock bit 14 | GBATEK 0, libn3ds 1 | the libn3ds set as a whole; second try 0xA000 |
| 1:1 32.7 kHz I2S2 | nobody seen using it | 47.6 kHz, 0xE000 |
| Microphone control bits | taken from the DSi chapter | run-time check, failure disables the microphone |
| Microphone unmute 0:81, 0:82 | GBATEK only | do it, and restore the muted values when the microphone stops |
| ZL/ZR/C-stick | 3dbrew marks it a stub; GBATEK measured ZL only, ZR bit from 3dbrew | validate the status byte; every function also reachable without ZL/ZR |
| Circle pad range, touch calibration, 3D slider range | per-console calibration is in NAND, which we do not touch | auto-centre, adaptive range, touch margin |
| Timer rate at 804 MHz | not confirmed | stay at 268 MHz |
| Model byte with very old MCU firmware | GBATEK | SOCINFO for New 3DS; pop suppression only if model is exactly 0 |
| Old 3DS XL / 2DS and the pop pin | libn3ds does it for model 0 only | same |
| Return to the Luma menu | no method found | reboot |

Not read: corbenik's documentation. From the Linux port only the start of the device tree was read. The ARM MPCore manual itself was not read; its registers come from GBATEK's
summary and from libn3ds.

[3FIRM]: https://www.3dbrew.org/wiki/FIRM
[3BOOT]: https://www.3dbrew.org/wiki/Bootloader
[3MEM]: https://www.3dbrew.org/wiki/Memory_layout
[3CSND]: https://www.3dbrew.org/wiki/CSND_Registers
[3LCD]: https://www.3dbrew.org/wiki/LCD_Registers
[3GPU]: https://www.3dbrew.org/wiki/GPU/External_Registers
[3PXI]: https://www.3dbrew.org/wiki/PXI_Registers
[3HID]: https://www.3dbrew.org/wiki/HID_Registers
[3CFG]: https://www.3dbrew.org/wiki/CONFIG11_Registers
[3SPI]: https://www.3dbrew.org/wiki/SPI_Registers
[3MIC]: https://www.3dbrew.org/wiki/MIC_Registers
[3I2S]: https://www.3dbrew.org/wiki/I2S_Registers
[3PDN]: https://www.3dbrew.org/wiki/PDN_Registers
[3IRQ]: https://www.3dbrew.org/wiki/ARM11_Interrupts
[3GPIO]: https://www.3dbrew.org/wiki/GPIO_Registers
[3I2C]: https://www.3dbrew.org/wiki/I2C_Registers
[GBATEK]: https://problemkaputt.de/gbatek.htm#3dsreference
[N-start]: https://github.com/profi200/libn3ds/blob/master/source/arm11/start.s
[N-sys]: https://github.com/profi200/libn3ds/blob/master/source/arm11/system.c
[N-power]: https://github.com/profi200/libn3ds/blob/master/source/arm11/power.c
[N-mmu]: https://github.com/profi200/libn3ds/blob/master/source/arm11/drivers/mmu.c
[N-codec]: https://github.com/profi200/libn3ds/blob/master/source/arm11/drivers/codec.c
[N-csnd]: https://github.com/profi200/libn3ds/blob/master/source/arm11/drivers/csnd.c
[N-spi]: https://github.com/profi200/libn3ds/blob/master/source/arm11/drivers/spi.c
[N-hid]: https://github.com/profi200/libn3ds/blob/master/source/arm11/drivers/hid.c
[N-i2c]: https://github.com/profi200/libn3ds/blob/master/source/arm11/drivers/i2c.c
[N-mcu]: https://github.com/profi200/libn3ds/blob/master/source/arm11/drivers/mcu.c
[N-gfx]: https://github.com/profi200/libn3ds/blob/master/source/arm11/drivers/gfx.c
[N-pdc]: https://github.com/profi200/libn3ds/blob/master/include/arm11/drivers/pdc_presets.h
[N-lcd]: https://github.com/profi200/libn3ds/blob/master/source/arm11/drivers/lcd.c
[N-irq]: https://github.com/profi200/libn3ds/blob/master/source/arm11/drivers/interrupt.c
[N-pdn]: https://github.com/profi200/libn3ds/blob/master/source/arm11/drivers/pdn.c
[N-timer]: https://github.com/profi200/libn3ds/blob/master/source/arm11/drivers/timer.c
[N-gpio]: https://github.com/profi200/libn3ds/blob/master/source/arm11/drivers/gpio.c
[N-pxi]: https://github.com/profi200/libn3ds/blob/master/source/drivers/pxi.c
[N-map]: https://github.com/profi200/libn3ds/blob/master/include/mem_map.h
[Luma-chain]: https://github.com/LumaTeam/Luma3DS/blob/master/arm9/source/chainloader.c
[Luma-start9]: https://github.com/LumaTeam/Luma3DS/blob/master/arm9/source/start.s
[Luma-firm]: https://github.com/LumaTeam/Luma3DS/blob/master/arm9/source/firm.c
[Luma-a11]: https://github.com/LumaTeam/Luma3DS/blob/master/arm11/source/main.c
[Luma-start11]: https://github.com/LumaTeam/Luma3DS/blob/master/arm11/source/start.s
[Luma-screen]: https://github.com/LumaTeam/Luma3DS/blob/master/arm9/source/screen.c
[b9s-chain]: https://github.com/SciresM/boot9strap/blob/master/stage2/arm9/source/chainloader.c
[b9s-entry]: https://github.com/SciresM/boot9strap/blob/master/stage2/arm9/source/chainloader_entry.s
[b9s-firm]: https://github.com/SciresM/boot9strap/blob/master/stage2/arm9/source/firm.c
[b9s-main9]: https://github.com/SciresM/boot9strap/blob/master/stage2/arm9/source/main.c
[b9s-a11]: https://github.com/SciresM/boot9strap/blob/master/stage2/arm11/source/main.c
[fb-9]: https://github.com/derrekr/fastboot3DS/blob/master/source/arm9/firm.c
[fb-11]: https://github.com/derrekr/fastboot3DS/blob/master/source/arm11/firm.c
[fb-start]: https://github.com/derrekr/fastboot3DS/blob/master/source/arm11/start.s
[GM9-boot]: https://github.com/d0k3/GodMode9/blob/master/arm11/source/boot.s
[GM9-sys]: https://github.com/d0k3/GodMode9/blob/master/arm11/source/system/sys.c
[GM9-codec]: https://github.com/d0k3/GodMode9/blob/master/arm11/source/hw/codec.c
[GM9-hid]: https://github.com/d0k3/GodMode9/blob/master/arm11/source/hw/hid.c
[GM9-start9]: https://github.com/d0k3/GodMode9/blob/master/arm9/source/start.s
[linux-dts]: https://github.com/linux-3ds/linux/blob/master/arch/arm/boot/dts/nintendo3ds.dtsi
