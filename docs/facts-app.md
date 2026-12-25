# Facts for the 3DS application (.3dsx / .cia) runtime

Everything here was read in the linked source on 2026-12-25. Nothing was run on a console or an emulator.
Each bracketed name is a link; the full URLs are listed at the end. No code was copied; layouts and numbers only.

Marks used:
- **DISAGREE**: two sources say different things; the choice to use is stated.
- **UNVERIFIED**: my own deduction or arithmetic, or a point no source settled.
- All numbers little-endian unless stated. `cb` = command buffer, `cb[n]` = 32-bit word n.

## 0. Decisions in short

1. Ship the `.3dsx` first. It needs no signatures, no Nintendo certificates and no install. The `.cia` is section 14.
2. Audio: use CSND (`csnd:SND`), not the DSP. The DSP needs a firmware file dumped from the owner's own console.
3. Video: draw in RGB565 into linear memory, `FlushDataCache`, write the GSP framebuffer info, wait vblank. No GPU commands.
4. Never open these archives: `0x1234567D/E/F`, `0x567890AB`, `0x567890AE`, `0x567890AF` (all NAND), `0x567890B1` (cartridge save), `0x08`/`0x1234567C` (system save). Only `0x00000009` (SD) for data, plus read-only `0x2345678A` for title icons. [fs.h]
5. Never call: `NS LaunchFIRM`, `mcu::HWC` writes, `cfg:nor`, any AM install/delete command, FS `DeleteSystemSaveData`, `FormatSaveData`.

## 1. 3DSX file

Header, 0x20 bytes, or 0x2C when an SMDH/RomFS is attached. [3DSX_Format] [3dsxtool.cpp]

| Off | Type | Meaning |
|---|---|---|
| 0x00 | u32 | `0x58534433` ("3DSX") |
| 0x04 | u16 | header size: 0x20 or 0x2C |
| 0x06 | u16 | relocation header size: 8 |
| 0x08 | u32 | version 0 |
| 0x0C | u32 | flags 0 |
| 0x10 | u32 | code size |
| 0x14 | u32 | rodata size |
| 0x18 | u32 | data size **including bss** |
| 0x1C | u32 | bss size |
| 0x20 | u32 | SMDH offset (only if header size > 0x20) |
| 0x24 | u32 | SMDH size |
| 0x28 | u32 | RomFS offset, 0 if none |

File order after the header: three relocation headers (code, rodata, data), each `{u32 absoluteCount, u32 relativeCount}`; code bytes; rodata bytes; data bytes (data size minus bss); relocation tables in the order code-abs, code-rel, rodata-abs, rodata-rel, data-abs, data-rel; SMDH (start aligned to 4); RomFS. [3dsxtool.cpp]

Relocation entry `{u16 skip, u16 patch}`, both counted in 32-bit words: skip `skip` words, then patch `patch` consecutive words. Longer runs: `{0xFFFF,0}` to keep skipping, `{skip,0xFFFF}` then `{0,...}` to keep patching. The position starts at 0 for every table. [3DSX_Format] [3dsxtool.cpp]

Virtual layout used in patched words: code at 0, rodata at `align(code,0x1000)`, data at the next 0x1000 boundary. A word to patch contains, before loading: [3DSX_Format] [3dsx.c]
- absolute table: target offset in that layout, top nibble 0. The loader writes `base + offset` (translated per segment).
- relative table: low 28 bits = target offset; top nibble 0 = signed 32-bit `target - place`; top nibble 1 = the same with bit 31 cleared (PREL31, used by exception tables).

What our converter must do: [3dsxtool.cpp]
- Input ELF: ET_EXEC, linked with `--emit-relocs`, base `0x00100000`, entry point = first word of the code segment, segments page-aligned and contiguous, order code (flags 5), rodata (4), data (6), only data may have bss, total below 256 MiB.
- Absolute relocs: `R_ARM_ABS32`, `R_ARM_TARGET1`. Relative: `R_ARM_REL32`, `R_ARM_TARGET2`, `R_ARM_PREL31`, `R_ARM_TLS_IE32`; a relative reloc is only needed if place and target are in different segments. Unaligned place = error.
- Undefined weak symbols (value 0) must stay 0, so do not relocate them.
- Interworking thunks `__*_from_arm` hold an absolute address at symbol+8 without a reloc entry. That word needs relocating too. **Simplest: build everything as ARM code with no Thumb, so these do not exist.** Also read words from the linked ELF, not from the reloc addend.

Linker facts used by devkitARM: start `0x00100000`; sections page-aligned; options `-d --emit-relocs --use-blx --gc-sections`. [3dsx.ld] [3dsx.specs]

SMDH (icon + name), 0x36C0 bytes: "SMDH" @0; u16 version 0 @4; 16 titles of 0x200 @8 (UTF-16: short 0x80 bytes, long 0x100, publisher 0x80; index 1 = English); ratings @0x2008 (0x10); region lock u32 @0x2018 (`0x7FFFFFFF` = free); matchmaker @0x201C; flags u32 @0x2028 (1 = visible, 4 = 3D, 0x100 = record usage); EULA u16 @0x202C; banner frame f32 @0x2030; StreetPass id @0x2034; 24x24 icon @0x2040 (0x480); 48x48 icon @0x24C0 (0x1200). Icons are RGB565 in 8x8 tiles, tile order left-to-right then down, pixels inside a tile in Morton order (x bit first). [SMDH]

Placement: hbmenu scans `sdmc:/3ds/`; a folder `3ds/dj3/` holding `dj3.3dsx` is shown as one icon. Files are otherwise found anywhere. [hbmenu README]

## 2. Entry state and the homebrew argument block

The loader (Luma3DS, inside its loader module) checks that the **second word of the code segment is ASCII `_prm`** and, if so, fills the block. The first word must be a branch over it. Layout: [3dsx_crt0.s] [hbldr.c]

| Off | Field | Put in the file | Loader writes |
|---|---|---|---|
| 0x00 | branch to start | `b start` | |
| 0x04 | magic | bytes `_prm` | |
| 0x08 | service override list ptr | 0 | pointer to `{u32 count; {char name[8]; Handle h}[count]}`; count 0 under Luma |
| 0x0C | APT app id | 0x300 | |
| 0x10 | heap size | 24 MiB | O3DS 24 MiB, N3DS 48 MiB |
| 0x14 | linear heap size | 32 MiB | O3DS 32 MiB, N3DS 64 MiB |
| 0x18 | argument list ptr | 0 | pointer to `{u32 argc; char strings[]}`, strings back to back, NUL-terminated |
| 0x1C | run flags | 0 | bit 2 set = "chain-load on exit" (bit 0 and 1: old exploits, ignore) |

- `argv[0]` is the path, e.g. `sdmc:/3ds/dj3/dj3.3dsx`. The list lives in one extra page placed right after the data segment; do not overwrite it before copying. [hbldr.c]
- If the last argument is 17 characters with `_3DSLINK_` at index 8, it is the PC address from 3dslink; drop it. [initArgv.c]
- Service pointer non-null = started as homebrew; null = started from a `.cia`. libctru uses exactly this test. [ctru_init.c]
- At entry `lr` is a return address only in the homebrew case; under Luma simply end with `ExitProcess`. [ctru_init.c] [ctru_exit.c]
- r0 of the main thread is 0. Main thread priority 0x30. [Multi-threading] [hbldr.c]
- **The main stack is only 0x1000 bytes for a 3dsx.** Switch `sp` to our own buffer first thing (8-byte aligned; libctru uses 32 KiB, use 64 KiB). [hbldr.c] [stack_adjust.s]
- Clear bss ourselves. libctru does it, so do not rely on the loader. [3dsx_crt0.s]
- The kernel does not set up FPSCR. **In every thread** set it to `0x03000000` (default NaN + flush to zero). [thread.c]
- Thread-local block: `mrc p15,0,r0,c13,c0,3`. First 0x80 bytes free for us; command buffer at +0x80 (64 words); static-buffer receive descriptors at +0x180 (= `cb[0x40]`). [svc.h]

Memory: [allocateHeaps.c] [os.h] [svc.h]
- Ask the free amount: `GetResourceLimit(0xFFFF8001)`, then limit (0x39) minus current (0x3A) of resource type 1 (commit), rounded down to 0x1000.
- Normal heap: `ControlMemory(op=3, addr0=0x08000000, addr1=0, size, perm=3)`; range 0x08000000..0x0E000000.
- Linear heap (physically contiguous, needed for framebuffers and CSND): `op=0x10003`, `addr0=0`; the kernel returns the address. Virtual 0x14000000 (or 0x30000000 for newer kernel versions) maps physical 0x20000000.
- Shared blocks: map into free addresses in 0x10000000..0x14000000, page aligned.
- Free on exit with `op=1`, perm 0. Memory type of a 3dsx is APPLICATION.
- Virtual to physical: linear `0x14000000 -> 0x20000000` (128 MiB), linear `0x30000000 -> 0x20000000` (256 MiB), VRAM `0x1F000000 -> 0x18000000` (6 MiB), DSP RAM `0x1FF00000` same.

## 3. System calls

Result in r0 (negative = error), extra outputs in r1 and up. Out-pointers of the C prototypes are not passed; the freed registers are filled with later arguments. Verified against both [svc.s] and [Kernel_ABI]; numbers against [SVC].

| No | Name | In | Out |
|---|---|---|---|
| 01 | ControlMemory | r0 op, r1 addr0, r2 addr1, r3 size, r4 perm | r1 addr |
| 03 | ExitProcess | | |
| 08 | CreateThread | r0 prio, r1 entry, r2 arg, r3 stack top, r4 core | r1 handle |
| 09 | ExitThread | | |
| 0A | SleepThread | r0:r1 ns | |
| 0B | GetThreadPriority | r1 handle | r1 prio |
| 0C | SetThreadPriority | r0 handle, r1 prio | |
| 11 | GetProcessorID | | r0 |
| 13 | CreateMutex | r1 locked | r1 handle |
| 14 | ReleaseMutex | r0 | |
| 15 | CreateSemaphore | r1 initial, r2 max | r1 handle |
| 16 | ReleaseSemaphore | r1 handle, r2 count | r1 old count |
| 17 | CreateEvent | r1 reset type | r1 handle |
| 18 / 19 | SignalEvent / ClearEvent | r0 | |
| 1A | CreateTimer | r1 reset type | r1 handle |
| 1B | SetTimer | r0 timer, r1 interval low, r2:r3 initial, r4 interval high | |
| 1C / 1D | CancelTimer / ClearTimer | r0 | |
| 1E | CreateMemoryBlock | r0 other perm, r1 addr, r2 size, r3 my perm | r1 handle |
| 1F | MapMemoryBlock | r0 handle, r1 addr, r2 my perm, r3 other perm | |
| 20 | UnmapMemoryBlock | r0 handle, r1 addr | |
| 21 | CreateAddressArbiter | | r1 handle |
| 22 | ArbitrateAddress | r0 arbiter, r1 addr, r2 type, r3 value, r4:r5 ns | |
| 23 | CloseHandle | r0 | |
| 24 | WaitSynchronization | r0 handle, r2:r3 ns | |
| 25 | WaitSynchronizationN | r0 ns low, r1 handles, r2 count, r3 wait-all, r4 ns high | r1 index |
| 27 | DuplicateHandle | r1 | r1 |
| 28 | GetSystemTick | | r0:r1 |
| 2A | GetSystemInfo | r1 type, r2 param | r1:r2 |
| 2D | ConnectToPort | r1 name | r1 handle |
| 32 | SendSyncRequest | r0 session | |
| 35 | GetProcessId | r1 handle | r1 id |
| 38 | GetResourceLimit | r1 process | r1 handle |
| 39 / 3A | GetResourceLimit Limit / Current Values | r0 s64 out*, r1 handle, r2 u32 types*, r3 count | |
| 3C | Break | r0 reason | |
| 3D | OutputDebugString | r0 text, r1 length | |

**DISAGREE** SetTimer: [Kernel_ABI] lists the arguments as "initial_low, interval_low, initial_high, interval_high", which would put initial high in r3 and interval low in r2 if read as r1..r4; [svc.s] places initial in r2:r3, interval low in r1, high in r4. Follow [svc.s] (shipping code). Avoidable: use SleepThread.

Constants: [svc.h] [SVC] [Multi-threading]
- Pseudo handles: current thread `0xFFFF8000`, current process `0xFFFF8001`. Infinite wait = ns -1.
- Reset types: 0 one-shot, 1 sticky, 2 pulse. Perms: R 1, W 2, X 4, "don't care" `0x10000000`.
- Arbiter: 0 signal (value = number to wake, -1 all), 1 wait if less than, 2 decrement and wait if less, 3 and 4 the same with timeout. A timeout returns `0x09401BFE`.
- Tick rate **268111856 Hz** on every model and also in 804 MHz mode. Microseconds = ticks*1000000/268111856 with 64-bit arithmetic. [os.h]
- Limits per application: 32 threads, 32 events, 32 mutexes, 8 semaphores, 8 timers, 16 shared blocks, **2 address arbiters**, best priority 0x18. [reslimit.c]
- Barriers (ARMv6K, no dmb/dsb mnemonics needed): DMB `mcr p15,0,r0,c7,c10,5`, DSB `mcr p15,0,r0,c7,c10,4` with r0 = 0. [synchronization.c]
- Clear the reservation or retry: `ldrex/strex` are used by the system on our shared memory (GSP), so use them too. [gspgpu.c]

## 4. Threads and cores

- Priorities 0x18..0x3F, lower is stronger. **No time slicing**: a busy thread starves equal and weaker ones on its core. [Multi-threading]
- Core argument: -2 = process default (core 0), 0, 1, 2 (New 3DS). Stack top 8-byte aligned. [Multi-threading]
- Core 1 (system core): first `APT SetAppCpuTimeLimit` (`0x004F0080`, `{1, percent}`), then create the thread with core 1. With limit 0 creation fails. Percent 5..89; Luma sets the 3dsx maximum to 89. Cannot go back to 0. [APT:SetApplicationCpuTimeLimit] [hbldr.c] [reslimit.c]
- The affinity mask in the exheader is not a limiter for explicit core numbers. [reslimit.c]
- **DISAGREE**: [thread.h] says only one thread can be created on core 1. [reslimit.c] says that holds for "single" mode only and the 3dsx title gets "multi" mode (descriptor bit 7). Plan for one thread; it is right under both.
- **DISAGREE**: [APT:SetApplicationCpuTimeLimit] says above 30 % brings nothing on Old 3DS; wiki page [Multi-threading] only says a high value may hurt system services. Start with 30 on Old 3DS.
- Core 2 (New 3DS): allowed if kernel flag 0x2000 is set; Luma sets it for a 3dsx (`0xFF002109`). No CPU limit call needed. Core 3: refused. [Multi-threading] [hbldr.c]
- A recent Luma option redirects core-1 application threads to core 2 on New 3DS and then ignores the CPU limit call while reporting success. [reslimit.c]
- Suggested: audio thread prio 0x18 on core 0 always works (short bursts, sleeps between). UI/visuals main thread 0x30. Try core 1/2 for audio only as an optimisation, with fallback to -2 if CreateThread fails.

## 5. IPC and services

Header = `cmd<<16 | normalWords<<6 | translateWords`. Reply: `cb[1]` result, data from `cb[2]`. [ipc.h]
- Copy handles: `(n-1)<<26`, then n handles. One handle = descriptor `0`. Move handles: `| 0x10`. Process id: `0x20`, then a word the kernel fills.
- Static buffer: `size<<14 | id<<10 | 2`, then pointer. Mapped buffer: `size<<4 | 8 | rights`, rights 2 = service reads, 4 = service writes, 6 both; then pointer.
- To receive a static buffer, set `cb[0x40+2*id]` = static descriptor, `cb[0x41+2*id]` = pointer before the call. [apt.c]
- Rebuild the whole command before each call; the reply overwrites it.

srv: `ConnectToPort("srv:")`, then: [srv.c]

| Command | Header | Words | Reply |
|---|---|---|---|
| RegisterClient | 0x00010002 | 0x20, 0 | |
| EnableNotification | 0x00020000 | | handle `cb[3]` |
| GetServiceHandle | 0x00050100 | name (8 bytes, zero padded), length, 0 = wait if busy | handle `cb[3]` |
| Subscribe | 0x00090040 | id | |
| ReceiveNotification | 0x000B0000 | | id `cb[2]` |
| PublishToSubscriber | 0x000C0080 | id, flags | |

Access: Luma removed the service access check completely, for 3dsx and for installed titles, so any existing service opens. Without Luma an installed title may only open what its exheader lists; refusal = `0xD8E06406`. Not registered = `0xD0406401`. [sm services.c]

## 6. APT: start, HOME, sleep, exit

Service: try `APT:S`, `APT:A`, `APT:U`. **Only one session may exist at a time**: under a mutex, get the handle, send one command, close it, every time. The mutex is the one from GetLockHandle. [apt.c] [NS_and_APT_Services]

| Command | Header | Words | Reply |
|---|---|---|---|
| GetLockHandle | 0x00010040 | 0 | handle `cb[5]` |
| Initialize | 0x00020080 | appid 0x300, attr 0 | event0 `cb[3]` (signals), event1 `cb[4]` (parameters) |
| Enable | 0x00030040 | attr 0 | |
| Finalize | 0x00040040 | appid | |
| GetAppletManInfo | 0x00050040 | -1 (0xFFFFFFFF) | menu appid `cb[4]` |
| IsRegistered | 0x00090040 | appid | u8 `cb[2]` |
| InquireNotification | 0x000B0040 | appid | signal `cb[2]` |
| SendParameter | 0x000C0104 | src, dst, command, size, 0, handle, static(size,0), ptr | |
| ReceiveParameter | 0x000D0080 | appid, size; receive static 0 | sender `cb[2]`, command `cb[3]`, size `cb[4]`, handle `cb[6]` |
| GlanceParameter | 0x000E0080 | same | same, without removing it |
| PrepareToCloseApplication | 0x00220040 | 1 | |
| CloseApplication | 0x00270044 | size, 0, handle, static(size,0), ptr | |
| PrepareToJumpToHomeMenu | 0x002B0000 | | |
| JumpToHomeMenu | 0x002C0044 | size, 0, handle, static(size,0), ptr | |
| PrepareToDoApplicationJump | 0x00310100 | flags, tid low, tid high, media | |
| DoApplicationJump | 0x00320084 | argsize, hmacsize, static(argsize,0), ptr, static(hmacsize,2), ptr | |
| ReplySleepQuery | 0x003E0080 | appid, 0 reject / 1 accept / 2 later | |
| ReplySleepNotificationComplete | 0x003F0040 | appid | |
| SendCaptureBufferInfo | 0x00400042 | 0x20, static(0x20,0), ptr | |
| NotifyToWait | 0x00430040 | appid | |
| AppletUtility | 0x004B00C2 | id, insize, outsize, static(insize,1), ptr; receive static 0 = out | |
| SetAppCpuTimeLimit | 0x004F0080 | 1, percent | |
| GetAppCpuTimeLimit | 0x00500040 | 1 | percent `cb[2]` |
| CheckNew3DS | 0x01020000 | | u8 `cb[2]` |

AppletUtility ids: 4 = sleep now if shell is closed; 5 = lock transition `{u32 transition, u8 flag, 3 zero}`; 7 = unlock transition `{u32}`. [apt.c]

**Start, in this order:** [apt.c]
1. GetLockHandle. 2. Initialize(0x300, 0). 3. Start the signal thread (waits event0; prio 0x31, core -2). 4. Enable(0).
5. Wait for wake-up: NotifyToWait(0x300); on every use except this first one, AppletUtility 4; then loop: wait for event1, GlanceParameter; accept commands 1, 10, 11, 12, 13, 14, 15, 17; remove with ReceiveParameter (0x1000-byte buffer); close any handle received. Drop other commands (8 and 9 are DSP sleep/wake).
6. Command 1 (normal): AppletUtility 7 with `{0x10}`, then AppletUtility 4. Nothing else. Then set up GSP.
   The screen stays with the HOME menu/loader logo until step 5 is done.

**Signals** on event0 (then InquireNotification(0x300)): 1 and 2 HOME button; 3 sleep query -> ReplySleepQuery(0x300, 1), or 0 while playing if we want music with the lid closed (always 1 while suspended, always 0 once told to close); 4 sleep cancelled; 5 going to sleep; 6 awake; 7 system shutdown -> leave the loop; 8 power button (treat like HOME); 9 power button cleared; 10 try sleep -> SleepSystem `0x00420080` {0, 0x40}; 11 told to close -> leave the loop. [apt.c]
- ClearEvent the event after each wait, although it is one-shot. HOME while not allowed: AppletUtility 7 `{1}`, then 4.
- Signal 5: the main loop must stop using the GPU/screens and call ReplySleepNotificationComplete(0x300), then block until signal 6, then `GSP SetLcdForceBlack(0)` and present again.
- If 5 arrives while suspended, reply at once from the signal thread.

**HOME button, from the main thread:** [apt.c]
1. ReplySleepQuery handling set to reject. 2. PrepareToJumpToHomeMenu. 3. Stop audio channels (libctru calls suspend hooks here). 4. GSP SaveVramSysArea.
5. Screen transfer: GSP ImportDisplayCaptureInfo; wait until IsRegistered(menu id), polling every 10 ms; SendParameter(src 0x300, dst menu, command 16, size 0x20, handle 0, capture block), repeat every 10 ms until it succeeds; wait event1, ReceiveParameter, expect command 3; close the handle it brings; SendCaptureBufferInfo(capture block).
6. GSP ReleaseRight. 7. JumpToHomeMenu(0,0,0). 8. Wait for wake-up as in start step 5.
9. On return, for any wake command except 1 and 12: GSP AcquireRight(0), GSP RestoreVramSysArea. For every command except 15: AppletUtility 7 `{0x10}` then 4. For 15 (jump home again): AppletUtility 5 `{1, 1}` and repeat the HOME sequence. After a completed jump: AppletUtility 7 `{1}`, then 4.
10. Re-apply New 3DS speed, present both framebuffers again, restart audio. If signal 7 or 11 arrived meanwhile, exit.

Capture block, 8 words: `{size, is3D, topLeftOff, topRightOff, topFormat, bottomLeftOff, bottomRightOff, bottomFormat}`. From the two 0x10-byte entries of ImportDisplayCaptureInfo (`{fbA, fbB, format, stride}` for top then bottom): is3D = `(topfmt & 0x20) != 0`; format = `fmt & 7`; bottom offsets 0; topLeft = bottomBpp*0x14000; topRight = topLeft + (is3D ? topBpp*0x19000 : 0); size = topBpp*0x7000 + topBpp*0x19000 + topRight. bpp = 2 for RGB565. [apt.c]
**UNVERIFIED**: whether HOME menu accepts a wrong size; use the formula exactly.

**Exit:** [apt.c] [ctru_exit.c]
- Told to close (signal 7 or 11), or a `.cia`: PrepareToCloseApplication(1); free everything; last step CloseApplication(0,0,0), which kills the process; then ExitProcess as a safety net.
- Homebrew with run flag bit 2 (always under Luma): PrepareToDoApplicationJump(flags 2, 0, 0, 0), DoApplicationJump(0x300 zero bytes, 0x20 zero bytes), then ExitProcess. This restarts the same title and Luma loads `boot.3dsx` (hbmenu) again.
- If the HOME menu is not registered: Finalize(0x300); srv EnableNotification; Subscribe(0x100); PublishToSubscriber(0x3000, 0); wait for notification 0x100; ExitProcess. **DISAGREE** inside [apt.c]: the comment says 3 seconds, the value `3*1000*1000` ns is 3 ms. Use 3 s (3000000000 ns).
- Before exiting: unmap shared blocks, CSND Release + Shutdown, MIC stop + unmap, `GSP UnregisterInterruptRelayQueue`, ReleaseRight, close handles, free both heaps.
- Reboot / power off: `ptm:sysm` RebootAsync `0x04090080` {timeout ns low, high}; ShutdownAsync `0x040700C0` {0, timeout low, high}. [ptmsysm.c]

## 7. GSP: screens

Service `gsp::Gpu`. [gspgpu.c]

| Command | Header | Words | Reply |
|---|---|---|---|
| WriteHWRegs | 0x00010082 | reg, size (<=0x80), static(size,0), ptr | |
| WriteHWRegsWithMask | 0x00020084 | reg, size, static(size,0), data, static(size,1), mask | |
| FlushDataCache | 0x00080082 | addr, size, 0, 0xFFFF8001 | |
| SetLcdForceBlack | 0x000B0040 | 1 black / 0 show | |
| RegisterInterruptRelayQueue | 0x00130042 | 1, 0, event | queue id `cb[2]`, block handle `cb[4]` |
| UnregisterInterruptRelayQueue | 0x00140000 | | |
| AcquireRight | 0x00160042 | 0, 0, 0xFFFF8001 | |
| ReleaseRight | 0x00170000 | | |
| ImportDisplayCaptureInfo | 0x00180000 | | 0x20 bytes from `cb[2]` |
| SaveVramSysArea / RestoreVramSysArea | 0x00190000 / 0x001A0000 | | |

Start: AcquireRight; CreateEvent(one-shot); Register; map the block at a free page (size 0x1000, my perm 3, other `0x10000000`); zero the word at `0x800 + id*0x200`; start an event thread (prio 0x1A).

If Register returns `0x2A07` (positive, first GSP user since boot) the display must be programmed by us. This happens if HOME menu did not run; from hbmenu/HOME it should not. **UNVERIFIED** that it never happens. Register writes (address = `0x400000 + off`) in order: [gspgpu.c]
```
1000=0 1080=12345678 10C0=FFFFFFF0 10D0=1 1914=1
0400=1C2 0404=D1 0408=1C1 040C=1C1 0410=0 0414=CF 0418=D1 041C=01C501C1 0420=10000 0424=19D 0428=2 042C=192
0430=192 0434=192 0438=1 043C=2 0440=01960192 0444=0 0448=0 045C=019000F0 0460=01C100D1 0464=01920002 0470=80340 049C=0
0500=1C2 0504=D1 0508=1C1 050C=1C1 0510=CD 0514=CF 0518=D1 051C=01C501C1 0520=10000 0524=19D 0528=52 052C=192
0530=192 0534=4F 0538=50 053C=52 0540=01970193 0544=0 0548=11 055C=014000F0 0560=01C100D1 0564=01920052 0570=80300 059C=0
0468=046C=0568=056C=0494=0498=18300000  0478=1 0578=1
0C18: value 0 mask FF00   0004=70100   001C: 0 mask FF   002C: 0 mask FF   0050=22221200   0054: FF2 mask FFFF
0474=10501 0574=10501
```

Interrupts, at `block + id*0x40`: byte 0 = read index, byte 1 = count, byte 2 = error, bytes from 0x0C = ring of 0x34 event numbers. On event: with ldrex/strex on the first word take one entry, index = (index+1) mod 0x34, count-1, error=0; repeat until count is 0. Events: 0 fill0, 1 fill1, **2 top vblank, 3 bottom vblank**, 4 transfer, 5 GPU, 6 DMA. [gspgpu.c] [GSP_Shared_Memory]

Framebuffer info, at `block + 0x200 + id*0x80 + screen*0x40` (screen 0 top, 1 bottom): byte 0 = index of the current entry, byte 1 = "new" flag, then two entries of 0x1C at +4 and +0x20: [gspgpu.c] [GSP_Shared_Memory]

| Off | Field |
|---|---|
| 0x00 | buffer number (0/1) |
| 0x04 | left-eye framebuffer, virtual address |
| 0x08 | right-eye framebuffer (same as left if 2D) |
| 0x0C | stride in bytes: 480 for RGB565 |
| 0x10 | format word |
| 0x14 | buffer number again (display select) |
| 0x18 | 0 |

Present: fill entry `1 - byte0`; DSB; ldrex/strex the header word with byte 0 = that index, byte 1 = 1 (keep the other bytes). It shows from the next vblank.

Format word, RGB565 in FCRAM: **top 2D `0x142`, top 3D `0x122`, bottom `0x102`.** Bits 0-2 colour (0 RGBA8, 1 BGR8, 2 RGB565, 3 RGB5A1, 4 RGBA4), bits 4-5 interlace (2 = left/right alternating = 3D), bit 6 "alternative pixel output" = normal 240-line 2D, bits 8-9 DMA size (1 for FCRAM; **3 on FCRAM gives a black screen**, 3 is for VRAM). [gfx.c] [GPU/External_Registers]

Pixels: column-major, bottom row first: `px[x*240 + (239-y)]`, same as our `core/dj.h` surfaces. Top 400x240 = 192000 bytes per eye, bottom 320x240 = 153600 bytes. Buffers in linear memory, 16-byte aligned (0x80 is safe), two per screen (top: left and right pairs). [gfx.c]

Per frame: draw -> `FlushDataCache(buffer, size)` for each buffer -> present -> wait for event 2. First frame: present both, wait a vblank, `SetLcdForceBlack(0)`. [gfx.c]

**DISAGREE**: [GSP_Shared_Memory] says the GSP module takes the framebuffer info when GX commands 3/4 finish; libctru's software path never issues them and relies on vblank. libctru's console programs run this way, so follow libctru.
3D: write `0x122` with two buffers only when the slider is above 0; otherwise `0x142`. The 800-pixel mode is unused.
Cache flush by svc 0x54 also exists but a `.cia` may lack the right; the GSP command always works.

## 8. HID and New 3DS extra keys

`hid:USER`: GetIPCHandles `0x000A0000` -> memory `cb[3]`, events `cb[4]..cb[8]`. Map 0x2B0 bytes read-only (1, `0x10000000`). EnableAccelerometer `0x00110000`, Disable `0x00120000`; it stays all-zero/old until enabled. Gyro `0x00130000` / `0x00140000`. Volume slider `0x00170000`. [hid.c] [HID_Services] [HID:GetIPCHandles]

| Section | Base | Index at | Entries | Entry |
|---|---|---|---|---|
| Buttons + circle pad | 0x000 | 0x10 | 0x28, 8 x 0x10 | u32 held, u32 pressed, u32 released, s16 x, s16 y |
| Touch | 0x0A8 | 0xB8 | 0xC8, 8 x 8 | u16 x, u16 y, u32 touched |
| Accelerometer | 0x108 | 0x118 | 0x128, 8 x 6 | s16 x, y, z |
| Gyroscope | 0x158 | 0x168 | 0x178, 32 x 6 | s16 x, y, z |

Every section starts with two u64 ticks (now, previous). Read the entry at its index (clamp to 7; gyro 31). Skip it if the index is 0 and both ticks are equal. [hid.c] [HID_Shared_Memory]

Bits: A 0, B 1, SELECT 2, START 3, RIGHT 4, LEFT 5, UP 6, DOWN 7, R 8, L 9, X 10, Y 11, ZL 14, ZR 15; software: touch 20, C-stick right 24, left 25, up 26, down 27, circle right 28, left 29, up 30, down 31. Circle pad about +-0x9C, y up is positive. Touch 0..319, 0..239. [hid.h] [HID_Shared_Memory]

`ir:rst` (open only on New 3DS): GetHandles `0x00010000` -> memory `cb[3]`, event `cb[4]`; Initialize `0x00020080` {period 10, 0}; map 0x98 bytes read-only; index @0x10; entries @0x18, 8 x 0x10 `{held, pressed, released, s16 x, s16 y}`. OR `held` into the HID bits. Shutdown `0x00030000`. [irrst.c] [IRRST_Shared_Memory]

3D slider: float 0..1 at `0x1FF81080` (shared page, always readable). Also copied at HID block +0x18. [Configuration_Memory] [HID_Shared_Memory]

## 9. FS: the SD card

`fs:USER`; first command Initialize `0x08010002` {0x20, 0}. [fs.c] [Filesystem_services]

| Command | Header | Words | Reply |
|---|---|---|---|
| OpenArchive | 0x080C00C2 | id, path type, path size, static(size,0), ptr | u64 `cb[2..3]` |
| CloseArchive | 0x080E0080 | u64 | |
| OpenFile | 0x080201C2 | 0, archive low, high, type, size, flags, attributes, static(size,0), ptr | handle `cb[3]` |
| OpenFileDirectly | 0x08030204 | 0, archive id, atype, asize, ftype, fsize, flags, attributes, static(asize,2), aptr, static(fsize,0), fptr | handle `cb[3]` |
| CreateDirectory | 0x08090182 | 0, archive low, high, type, size, attributes, static(size,0), ptr | |
| OpenDirectory | 0x080B0102 | archive low, high, type, size, static(size,0), ptr | handle `cb[3]` |
| File Read | 0x080200C2 | offset low, high, size, buffer(size, 4) = `size<<4 \| 0xC`, ptr | count `cb[2]` |
| File Write | 0x08030102 | offset low, high, size, flags, `size<<4 \| 0xA`, ptr | count `cb[2]` |
| File GetSize | 0x08040000 | | u64 `cb[2..3]` |
| File SetSize | 0x08050080 | u64 | |
| File Close | 0x08080000 | then CloseHandle | |
| File Flush | 0x08090000 | | |
| Dir Read | 0x08010042 | count, `(count*0x228)<<4 \| 0xC`, ptr | count `cb[2]`, 0 = end |
| Dir Close | 0x08020000 | then CloseHandle | |

File and directory commands go to the **file/directory handle**, not to fs:USER. [fs.c] [FSDir:Read] [FSFile:Write]

- SD: archive id `0x00000009`, path type 1 (empty), size 1, data "". Type 3 = ASCII, 4 = UTF-16, 2 = binary; text sizes include the terminator, UTF-16 size in **bytes**. [fs.h] [fs.c]
- Paths start with `/` (strip `sdmc:`). Use UTF-16 for everything.
- Open flags: read 1, write 2, create 4. To overwrite: open 6, SetSize(0), write. Write flags: 1 = flush, use 1 only on the last write. [fs.h]
- Directory entry, 0x228 bytes: UTF-16 name 0x20C @0; short name 10 @0x20C; extension 4 @0x216; valid @0x21A; attributes u32 @0x21C (bit 0 directory, 8 hidden, 16 archive, 24 read-only); size u64 @0x220. [fs.h]
- "Already exists" on CreateDirectory is an error result; ignore the result and open afterwards.
- Reads into linear or normal heap both work (mapped buffer). Luma's loader notes FS is slow for unaligned or small reads; read whole 32 KiB blocks, 4-byte aligned. [Luma patcher.c]

## 10. CSND sound

`csnd:SND`. [csnd.c] [CSND:Initialize] [CSND_Shared_Memory]

| Command | Header | Words | Reply |
|---|---|---|---|
| Initialize | 0x00010140 | size, off0, off1, off2, off3 | mutex `cb[3]`, block `cb[4]` |
| Shutdown | 0x00020000 | | |
| ExecuteCommands | 0x00030040 | offset of the first command | |
| AcquireSoundChannels | 0x00050000 | | channel mask `cb[2]` |
| ReleaseSoundChannels | 0x00060000 | | |
| FlushDataCache | 0x00090082 | addr, size, 0, 0xFFFF8001 | |

Block used by libctru: commands 0..0x2000, off0 0x2000, off1 0x2008, off2 0x2188, off3 0x2198, total 0x21D4. Map at a free page range (0x3000), perms 3 and `0x10000000`; zero it; then Acquire. **Use only channels whose mask bit is set** (0-7 normally belong to the DSP). [csnd.c]

Command, 0x20 bytes: u16 offset of next (0xFFFF = last), u16 id, u8 done, 3 zero, then 0x18 bytes of parameters. Chain, call ExecuteCommands(first offset), wait until the first command's done byte (+4) becomes non-zero. Reuse the area only after that. [csnd.c] [CSND_Shared_Memory]

Commands needed:
- `0x00E` set channel: `{flags, volume, capture volume, phys0, phys1, bytes}`
- `0x000` / `0x001`: `{channel, 0 stop / 1 play}`; `0x003`: `{channel, phys, bytes}` second block; `0x009`: `{channel, volume, capture volume}`; `0x300`: refresh the info area.

Flags: channel bits 0-4; bit 6 linear interpolation; bits 10-11 mode (1 = loop, 2 = once); bits 12-13 format (0 PCM8, **1 PCM16**, 2 ADPCM, 3 PSG); bit 14 play; bits 16-31 timer. **DISAGREE** on the channel field: [CSND_Shared_Memory] 6 bits, [csnd.h] 5 bits; same for channels 0-31.
- Timer = 67027964 / rate, limits 0x42..0xFFFF. For our 32728 Hz: **2048**, real rate 32728.498 Hz. That equals the microphone clock.
- Volume word = `left | right<<16`, 0x8000 = full.
- Looping PCM16: flags = `ch | 1<<10 | 1<<12 | 1<<14 | 2048<<16`, i.e. `0x08005400 | ch`; phys0 = phys1 = physical address of the buffer, bytes = buffer size. Leave bit 6 off for bit-exact output.
- Stereo: two mono ring buffers, two channels: volumes `0x00008000` (left) and `0x80000000` (right). Put both `0x00E` commands in **one chain** so they start together. CSND samples are mono; no interleaving.
- Buffers in linear memory; after writing samples flush that range (CSND or GSP FlushDataCache).

Play position, **DISAGREE** (needs a check on the console):
- After command `0x300`, info for a channel is at `off1 + n*0x0C`, n = number of acquired channels below it (libctru; the wiki does not mention this packing). Byte 0 = playing. [csnd.c]
- Word +8: [CSND_Shared_Memory] = physical address being played at the moment the CSND module wrote it; [csnd.h] calls it an unused zero field.
- The register at physical `0x10103400 + ch*0x20 + 0x0C` (virtual `0x1EC03400 + ...`) holds the block address; a 3dsx has the I/O range mapped, a `.cia` only if its exheader maps it. [CSND_Registers] [hbldr.c]
- **DISAGREE** on the second address: [CSND_Registers] calls register +0x14 the second channel of a stereo sound; [CSND_Shared_Memory] and [csnd.c] treat it as the second (loop) block. Use it only as the loop block, equal to phys0, and play stereo with two channels.
- **Recommended:** derive the position from `GetSystemTick`: sample = ticks since start * 67027964 / 2048 / 268111856. 268111856 / 67027964 = 4 exactly, so if both come from one oscillator (**UNVERIFIED**, suggested by the numbers) **one sample = 8192 ticks** with no drift. Sync once by reading +8 if it is non-zero and inside the buffer. Keep a safety gap of 2 or more 256-sample blocks. [os.h] [csnd.h] (relation: my arithmetic)
- After sleep or HOME, stop and restart the channels and reset the tick origin.

DSP alternative: `dsp::DSP` needs a firmware component passed to LoadComponent `0x001100C2`. libctru reads it from `sdmc:/3ds/dspfirm.cdc`, else from a service handle `hb:ndsp`; without it init fails. We cannot ship that file (Nintendo code). So CSND first, DSP not used. [ndsp.c] [dsp.c]
HOME menu and DSP titles keep channels 0-7; releasing CSND on suspend avoids stuck notes.

## 11. Microphone

`mic:u`, one session system-wide. [mic.c] [MIC_Services] [MICU:StartSampling] [MIC_Shared_Memory]
1. Page-aligned buffer, size a multiple of 0x1000, from the normal heap; CreateMemoryBlock(addr, size, 3, 3).
2. MapSharedMem `0x00010042` {size, 0, handle}. 3. SetGain `0x00080040` {gain}. 4. SetPower `0x000A0040` {1}.
5. StartSampling `0x00030140` {encoding, rate, offset 0, size, loop 1}. size = total - 4, rounded down to even.
6. u32 at `total - 4` = byte offset of the end of the newest audio. Read samples up to there.
7. StopSampling `0x00050000`, SetPower 0, UnmapSharedMem `0x00020000`, close.
- Encoding 3 = signed PCM16 (0 PCM8, 1 PCM16, 2 signed PCM8). Rate 0 = 16756991/512 = 32728.498 Hz (1: /2, 2: /3, 3: /4).
- With power off the data reads 0xFFFF. SetAllowShellClosed `0x000F0040` {1} keeps it running with the lid closed.

## 12. Battery, model, New 3DS speed

- `ptm:u` GetBatteryLevel `0x00070000` -> u8 `cb[2]`: 5 = 61-100 %, 4 = 31-60, 3 = 11-30, 2 = 6-10, 1 = 1-5, 0 = 0. Only reliable without the charger. GetBatteryChargeState `0x00080000` -> 1 = charging. GetAdapterState `0x00050000`. GetShellState `0x00060000` (1 = open). [PTM:GetBatteryLevel] [ptmu.c]
- The same without IPC: byte `0x1FF81085`: bit 0 adapter, bit 1 charging, bits 2-4 level. [Configuration_Memory]
- Percent: `mcu::HWC` GetBatteryLevel `0x00050000` -> u8. Opens under Luma (no access check) although it is not in the 3dsx list. Read only; send no other command to that service. Fallback map: 5->80, 4->45, 3->20, 2->8, 1->3, 0->0. [mcuhwc.c]
- New 3DS test: APT CheckNew3DS, or `ptm:sysm` `0x040A0000`; or APPMEMTYPE at `0x1FF80030` >= 6. [apt.c] [Configuration_Memory]
- Speed: `ptm:sysm` ConfigureNew3DSCPU `0x08180040` {bit 0 = 804 MHz, bit 1 = L2 cache}; use 3. New 3DS only; send again after every wake-up. There is no speed svc for applications; the PTM service does it (KernelSetState type 10). Ticks and CSND are unaffected. [ptmsysm.h] [PTMSYSM:ConfigureNew3DSCPU]

Config memory: kernel version `0x1FF80000` (byte 2 minor, byte 3 major), core version `0x1FF80010` (2 = normal; HOME only exists then), application memory `0x1FF80040`. Shared page: headset/other `0x1FF810C0`, clock counter `0x1FF81000`, two time records at +0x20 and +0x40 `{u64 ms since 1900-01-01, u64 tick, ...}`; use record `counter & 1`, re-read if the counter changed. **DISAGREE** on the fields after the tick ([Configuration_Memory]: unknown words; [os.c]: clock rate and drift); both agree on the first two. [os.h]

## 13. Installed titles: list and launch

List: `am:net`, else `am:u`, else `am:sys`. GetTitleCount `0x00010040` {media} -> `cb[2]`; GetTitleList `0x00020082` {count, media, `(count*8)<<4 | 0xC`, ptr} -> read count `cb[2]`, u64 ids. Media: 0 NAND, 1 SD, 2 cartridge. Reading only. Show ids with high word `0x00040000` (and `0x00040002` demos, `0x00040010` system apps). [am.c] [AM:GetProgramList] [hbmenu titles.c]
For a cartridge the list has one entry; if the call fails, treat as none.

Name and icon: OpenFileDirectly, archive `0x2345678A`, archive path binary 0x10 `{tid low, tid high, media, 0}`, file path binary 0x14 `{0, 0, 2, 0x6E6F6369 ("icon"), 0}`, flags read. The file is an SMDH. [hbmenu titles.c] Right needed: a 3dsx has all FS rights; a `.cia` with only the SD bit may be refused (**UNVERIFIED**; Luma has a patch that disables the ARM9 access check). If it fails, show the title id instead. [hbldr.c] [Luma patches.c]

Launch: PrepareToDoApplicationJump(flags **0**, tid low, tid high, media), DoApplicationJump(0x300 zero bytes, 0x20 zero bytes), ExitProcess. HOME menu does the launch, so it must be registered. Works from any application, uses only APT. [APT:PrepareToDoApplicationJump] [NS_and_APT_Services] [apt.c]
Second static word of DoApplicationJump = `size<<14 | 0x802`; [APT:DoApplicationJump] and [apt.c] agree.
Do not use `ns:s` LaunchTitle for this: it does not end the running application. RebootToTitle `0x00100180` {1, tid low, high, media, 0, memtype} reboots the console into a title; avoid. [ns.c]

Launch another `.3dsx`: connect to **port** `hb:ldr`; SetTarget `0x00020002` {static(len,0), path without `sdmc:`, NUL included in len}; SetArgv `0x00030002` {static(size,1), `{u32 argc; strings}`}; then the exit sequence with flags 2. [hbldr.c] [hbmenu rosalina.c]

## 14. The .cia file (makerom equivalents)

**Side effect to know before offering it:** installing *any* `.cia` makes the system's own installer write `ticket.db`, `certs.db` on the internal NAND, even for an SD title. Our program contains no NAND code, but the installation is not NAND-free. The `.3dsx` never does this. [Title_Database]

**Missing piece:** the file must carry Nintendo's public certificate chain (CA 0x400 + XS 0x300 + CP 0x300 = 0xA00 bytes; sizes from the structs in [certs.h]). It cannot be generated. It has to be taken from a `.cia` or ticket file the owner already has. **UNVERIFIED** whether an installer accepts zeros there under Luma.

**CIA**, header 0x2020, every section aligned to 0x40: header, certificates (CA, XS, CP), ticket, TMD, content, meta. [CIA] [cia.c]
Header: u32 0x2020; u16 type 0; u16 version 0; u32 cert size 0xA00; u32 ticket size 0x350; u32 TMD size 0xB34 (one content); u32 meta size 0x3AC0; u64 content size; 0x2000 index bits, first byte 0x80 for content 0.
Meta: dependency list 0x180, zero 0x180, u32 core version 2, zero 0xFC, SMDH.

**Ticket**, big-endian, 0x350 bytes: [tik.c] [tik.h] [Ticket]
- 0x000 u32 `0x00010004`; signature 0x100 filled with 0xFF; zero 0x3C.
- 0x140 issuer `Root-CA00000003-XS0000000c` (0x40, zero padded); offsets below count from 0x140: +0x40 0x3C zero; +0x7C version 1; +0x7D, +0x7E 0; +0x7F title key 0x10 (any value, content is not encrypted); +0x90 u64 ticket id `0x0004......`; +0x98 console id 0; +0x9C u64 title id; +0xA6 u16 version; +0xB0 licence 0; +0xB1 key index 0; +0x124 limits 0x40 zero.
- 0x2A4 content index: u32 `00010014, 000000AC, 00000014, 00010014, 0, 00000028, 1, 00000084, 00000084, 00030000`; then u32 0 and 0x80 bytes of bits, first byte 0x01.

**TMD**, big-endian, 0xB34 bytes: [tmd.c] [tmd.h] [Title_metadata]
- same signature block; 0x140 issuer `Root-CA00000003-CP0000000b`; offsets below count from 0x140: +0x40 version 1; +0x4C u64 title id; +0x54 u32 type 0x40; +0x5A save size 0 (this one little-endian); +0x9C u16 version; +0x9E u16 content count 1; +0xA0 boot content 0; +0xA4 SHA-256 of the 64 info records.
- 0x204: 64 info records of 0x24; first `{u16 0, u16 1, SHA-256 of the chunk records}`, the rest zero.
- 0xB04: chunk `{u32 id 0, u16 index 0, u16 flags 0 (not encrypted), u64 size, SHA-256 of the content}`.

**NCCH (CXI)**, little-endian, unit 0x200: [NCCH] [ncch.c]
- 0x000 signature 0x100 of 0xFF; 0x100 `NCCH`; 0x104 total size (units); 0x108 title id; 0x110 maker `00`; 0x112 version 2; 0x118 title id; 0x130 SHA-256 of the logo or zero; 0x150 product code (0x10); 0x160 SHA-256 of the first 0x400 bytes of the exheader; 0x180 0x400; 0x188 flags[8]; 0x190/194 plain region 0; 0x198/19C logo offset/size (units); 0x1A0/1A4/1A8 ExeFS offset/size/hash size(1); 0x1B0.. RomFS 0; 0x1C0 SHA-256 of the 0x200-byte ExeFS header; 0x1E0 zero.
- flags: [4] = 1 (CTR), [5] = 2 (executable without RomFS), [6] = 0, [7] = `0x07` (no crypto 4 + no RomFS 2 + fixed key 1). [NCCH] [ncch.c]
- order: header 0x200, exheader 0x400, access descriptor 0x400, optional logo 0x2000, ExeFS.
- Logo: optional region. The usual homebrew logo is a third-party file; leave the size 0. **UNVERIFIED** how HOME menu shows a title without one.

**ExeFS**: 10 headers `{char name[8], u32 offset, u32 size}` (offset counted after the 0x200 header, files aligned to 0x200), 0x20 zero, then 10 SHA-256 **in reverse order** (file 0 at 0x1E0). Files: `.code`, `banner`, `icon` (= SMDH). Hash covers the exact file size. [ExeFS] [exefs.c]
`.code` = text, rodata, data, each padded to 0x1000, no bss, uncompressed. [code.c]
`banner` = CBMD: `CBMD`, 0, u32 offset of an LZ11-packed CGFX model, 0x34 zero, padding, u32 at 0x84 offset of a BCWAV (2 channels, at most 3 s). It needs a 3D model file; omit it at first. **UNVERIFIED**: the title then has no top-screen banner. [CBMD]

**Exheader** (0x400) then access descriptor (0x400): [NCCH/Extended_Header] [exheader.c] [exheader.h]

| Off | Value |
|---|---|
| 0x000 | name[8]; flags byte at 0x00D = 2 (SD application, not compressed) |
| 0x010 | text `{address 0x100000, pages, bytes}`; 0x01C stack size |
| 0x020 | rodata, same; 0x030 data, same; 0x03C bss size |
| 0x040 | up to 48 u64 module ids the system must start first |
| 0x1C0 | u64 save size 0; 0x1C8 u64 title id |
| 0x200 | u64 title id; 0x208 u32 core version 2 |
| 0x20C | New 3DS: 3 (L2 + 804 MHz); 0x20D: 1 (124 MB); 0x20E: 0x04 (core 0, mask 1, 64 MB); 0x20F: priority 0x30 |
| 0x210 | first byte = CPU limit: 0x9E = bit 7 (multi) + 30 % |
| 0x230 | storage info; access bits at 0x248: `0x80` = SD card; byte 0x24F = 1 (no RomFS) |
| 0x250 | service names, 8 bytes each, at most 34 (32 before system 9.3) |
| 0x36F | 0 = application |
| 0x370 | 28 kernel descriptors, unused = 0xFFFFFFFF; then 0x10 zero |
| 0x3F0 | u32 `0x00000300` (SD application 0x100 + direct SD 0x200); byte 0x3FF = 2 |

**DISAGREE** on 0x210: mGBA uses 0 ("system decides"), which [reslimit.c] turns into 80 % "single" mode; `0x9E` is what [reslimit.c] says retail titles use.
Do **not** set the NAND bits (access info bits 5, 9, 10, 11; ARM9 bits 0-3).

Kernel descriptors for us: [exheader.c] [NCCH/Extended_Header]
```
F0FA1F0E F125BFFF F2003724   svc masks for exactly the calls in section 3 (value = F0000000 | n/24<<24 | bits n%24)
FF81FF00 FF81FF80            DSP memory (only if the DSP is ever used)
FF91F000 FF91F600            VRAM, read-only as mGBA does (only if used)
FC000221                     needs kernel 2.33 (system 4.5) or later
FE000200                     512 handles
FF002100                     application memory, core 2 allowed
```
A missing svc bit kills the console session with a kernel panic, so keep the mask in step with the code. [Multi-threading]

Services to list: `APT:U gsp::Gpu hid:USER ir:rst fs:USER csnd:SND mic:u ptm:u ptm:sysm am:net mcu::HWC`.
Modules (each `0x00040130_0000xx02`): am 15, cfg 17, codec 18, csnd 27, dsp 1A, gpio 1B, gsp 1C, hid 1D, i2c 1E, mcu 1F, mic 20, pdn 21, ptm 22, spi 23, ir 33. A module that does not exist on the console hangs the title at the logo. [mGBA cia.rsf] csnd 27 is from [Title_list]; that file does not list it.

Access descriptor: signature 0x100 of 0xFF; NCCH public key 0x100 (any); then a copy of exheader 0x200..0x3FF with two changes: ideal processor stored as a bit mask (0x20E becomes `0x05`), priority halved (`0x18`). [accessdesc.c]

Signatures: none of ours can be valid. Luma contains patches that disable the signature checks and the ARM9 access check, so 0xFF-filled signatures should pass there (**UNVERIFIED** by a run); makerom fills 0xFF the same way when it has no key. [Luma patches.c] [tik.c] [ncch.c]

## 15. What still needs one look on the console

1. CSND info word +8 (section 10): does it hold the play address?
2. Core 1 thread creation from a 3dsx after the CPU limit call.
3. `mcu::HWC` opening from a 3dsx; have the ptm:u fallback.
4. HOME and back, lid closed and open, exit to hbmenu.
5. `.cia` only: certificates, missing logo, missing banner.

## Sources

[fs.h]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/include/3ds/services/fs.h
[fs.c]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/services/fs.c
[svc.h]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/include/3ds/svc.h
[svc.s]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/svc.s
[ipc.h]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/include/3ds/ipc.h
[os.h]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/include/3ds/os.h
[os.c]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/os.c
[srv.c]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/srv.c
[thread.c]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/thread.c
[thread.h]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/include/3ds/thread.h
[synchronization.c]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/synchronization.c
[gfx.c]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/gfx.c
[allocateHeaps.c]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/system/allocateHeaps.c
[initArgv.c]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/system/initArgv.c
[ctru_init.c]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/system/ctru_init.c
[ctru_exit.c]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/system/ctru_exit.c
[stack_adjust.s]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/system/stack_adjust.s
[apt.c]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/services/apt.c
[gspgpu.c]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/services/gspgpu.c
[hid.c]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/services/hid.c
[hid.h]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/include/3ds/services/hid.h
[irrst.c]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/services/irrst.c
[csnd.c]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/services/csnd.c
[csnd.h]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/include/3ds/services/csnd.h
[mic.c]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/services/mic.c
[ptmu.c]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/services/ptmu.c
[ptmsysm.c]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/services/ptmsysm.c
[ptmsysm.h]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/include/3ds/services/ptmsysm.h
[mcuhwc.c]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/services/mcuhwc.c
[am.c]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/services/am.c
[ns.c]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/services/ns.c
[dsp.c]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/services/dsp.c
[ndsp.c]: https://raw.githubusercontent.com/devkitPro/libctru/master/libctru/source/ndsp/ndsp.c
[3dsx_crt0.s]: https://raw.githubusercontent.com/devkitPro/devkitarm-crtls/master/3dsx_crt0.s
[3dsx.ld]: https://raw.githubusercontent.com/devkitPro/devkitarm-crtls/master/3dsx.ld
[3dsx.specs]: https://raw.githubusercontent.com/devkitPro/devkitarm-crtls/master/3dsx.specs
[3dsxtool.cpp]: https://raw.githubusercontent.com/devkitPro/3dstools/master/src/3dsxtool.cpp
[hbldr.c]: https://raw.githubusercontent.com/LumaTeam/Luma3DS/master/sysmodules/loader/source/hbldr.c
[3dsx.c]: https://raw.githubusercontent.com/LumaTeam/Luma3DS/master/sysmodules/loader/source/3dsx.c
[Luma patcher.c]: https://raw.githubusercontent.com/LumaTeam/Luma3DS/master/sysmodules/loader/source/patcher.c
[Luma patches.c]: https://raw.githubusercontent.com/LumaTeam/Luma3DS/master/arm9/source/patches.c
[reslimit.c]: https://raw.githubusercontent.com/LumaTeam/Luma3DS/master/sysmodules/pm/source/reslimit.c
[sm services.c]: https://raw.githubusercontent.com/LumaTeam/Luma3DS/master/sysmodules/sm/source/services.c
[hbmenu README]: https://raw.githubusercontent.com/devkitPro/3ds-hbmenu/master/README.md
[hbmenu titles.c]: https://raw.githubusercontent.com/devkitPro/3ds-hbmenu/master/source/titles.c
[hbmenu rosalina.c]: https://raw.githubusercontent.com/devkitPro/3ds-hbmenu/master/source/loaders/rosalina.c
[cia.c]: https://raw.githubusercontent.com/3DSGuy/Project_CTR/master/makerom/src/cia.c
[certs.h]: https://raw.githubusercontent.com/3DSGuy/Project_CTR/master/makerom/src/certs.h
[tik.c]: https://raw.githubusercontent.com/3DSGuy/Project_CTR/master/makerom/src/tik.c
[tik.h]: https://raw.githubusercontent.com/3DSGuy/Project_CTR/master/makerom/src/tik.h
[tmd.c]: https://raw.githubusercontent.com/3DSGuy/Project_CTR/master/makerom/src/tmd.c
[tmd.h]: https://raw.githubusercontent.com/3DSGuy/Project_CTR/master/makerom/src/tmd.h
[ncch.c]: https://raw.githubusercontent.com/3DSGuy/Project_CTR/master/makerom/src/ncch.c
[exefs.c]: https://raw.githubusercontent.com/3DSGuy/Project_CTR/master/makerom/src/exefs.c
[code.c]: https://raw.githubusercontent.com/3DSGuy/Project_CTR/master/makerom/src/code.c
[exheader.c]: https://raw.githubusercontent.com/3DSGuy/Project_CTR/master/makerom/src/exheader.c
[exheader.h]: https://raw.githubusercontent.com/3DSGuy/Project_CTR/master/makerom/src/exheader.h
[accessdesc.c]: https://raw.githubusercontent.com/3DSGuy/Project_CTR/master/makerom/src/accessdesc.c
[mGBA cia.rsf]: https://raw.githubusercontent.com/mgba-emu/mgba/master/src/platform/3ds/cia.rsf.in
[3DSX_Format]: https://www.3dbrew.org/wiki/3DSX_Format
[SMDH]: https://www.3dbrew.org/wiki/SMDH
[SVC]: https://www.3dbrew.org/wiki/SVC
[Kernel_ABI]: https://www.3dbrew.org/wiki/Kernel_ABI
[Multi-threading]: https://www.3dbrew.org/wiki/Multi-threading
[Configuration_Memory]: https://www.3dbrew.org/wiki/Configuration_Memory
[NS_and_APT_Services]: https://www.3dbrew.org/wiki/NS_and_APT_Services
[APT:SetApplicationCpuTimeLimit]: https://www.3dbrew.org/wiki/APT:SetApplicationCpuTimeLimit
[APT:PrepareToDoApplicationJump]: https://www.3dbrew.org/wiki/APT:PrepareToDoApplicationJump
[APT:DoApplicationJump]: https://www.3dbrew.org/wiki/APT:DoApplicationJump
[GSP_Shared_Memory]: https://www.3dbrew.org/wiki/GSP_Shared_Memory
[GPU/External_Registers]: https://www.3dbrew.org/wiki/GPU/External_Registers
[HID_Services]: https://www.3dbrew.org/wiki/HID_Services
[HID:GetIPCHandles]: https://www.3dbrew.org/wiki/HID:GetIPCHandles
[HID_Shared_Memory]: https://www.3dbrew.org/wiki/HID_Shared_Memory
[IRRST_Shared_Memory]: https://www.3dbrew.org/wiki/IRRST_Shared_Memory
[Filesystem_services]: https://www.3dbrew.org/wiki/Filesystem_services
[FSDir:Read]: https://www.3dbrew.org/wiki/FSDir:Read
[FSFile:Write]: https://www.3dbrew.org/wiki/FSFile:Write
[CSND:Initialize]: https://www.3dbrew.org/wiki/CSND:Initialize
[CSND_Shared_Memory]: https://www.3dbrew.org/wiki/CSND_Shared_Memory
[CSND_Registers]: https://www.3dbrew.org/wiki/CSND_Registers
[MIC_Services]: https://www.3dbrew.org/wiki/MIC_Services
[MICU:StartSampling]: https://www.3dbrew.org/wiki/MICU:StartSampling
[MIC_Shared_Memory]: https://www.3dbrew.org/wiki/MIC_Shared_Memory
[PTM:GetBatteryLevel]: https://www.3dbrew.org/wiki/PTM:GetBatteryLevel
[PTMSYSM:ConfigureNew3DSCPU]: https://www.3dbrew.org/wiki/PTMSYSM:ConfigureNew3DSCPU
[AM:GetProgramList]: https://www.3dbrew.org/wiki/AM:GetProgramList
[Title_Database]: https://www.3dbrew.org/wiki/Title_Database
[NCCH]: https://www.3dbrew.org/wiki/NCCH
[NCCH/Extended_Header]: https://www.3dbrew.org/wiki/NCCH/Extended_Header
[ExeFS]: https://www.3dbrew.org/wiki/ExeFS
[CIA]: https://www.3dbrew.org/wiki/CIA
[Ticket]: https://www.3dbrew.org/wiki/Ticket
[Title_metadata]: https://www.3dbrew.org/wiki/Title_metadata
[Title_list]: https://www.3dbrew.org/wiki/Title_list
[CBMD]: https://www.3dbrew.org/wiki/CBMD
