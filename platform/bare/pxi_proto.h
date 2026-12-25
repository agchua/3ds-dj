// Protocol between our ARM11 program (platform/bare/arm11) and our ARM9 file service (platform/bare/arm9). FROZEN: both sides are written from this file.
//
// Principle: one mailbox at a fixed FCRAM address, NOT CACHED on both sides (ARM11 maps this megabyte as normal non-cached memory; ARM9 leaves FCRAM out of
// its cacheable regions). So no cache maintenance is needed anywhere; only a "drain write buffer" (c7,c10,4) before ringing the bell.
// The bell is the PXI SYNC byte, not the FIFO: nobody ever writes to the PXI FIFO. Both sides poll; no PXI interrupt is used.
// Every word has exactly one writer: px_req and the data window during WRITE = ARM11; px_rsp and the data window during READ and LIST = ARM9.
//
// START (same on both sides, any start order, leftovers tolerated):
//   0. ARM9: fill px_rsp (zero everything, then magic, version, the boot fields). ARM11: zero px_req, then magic, version. Drain the write buffer.
//   1. PXI CNT = 0xC008 (16 bit).   2. SYNC send byte = PX_BELL_READY (8-bit store to SYNC+1).   3. Wait until the received byte (SYNC+0) is READY or GO.
//   4. Read RECV until CNT bit 8 (receive empty) is set.   5. SYNC send byte = GO.   6. Wait until the received byte is GO.
//   ARM11 gives up after 5 s and shows an error (the program then runs without SD card). ARM9 waits forever.
//   ARM9 must do this BEFORE it touches the SD card, so that the ARM11 can show the SD start-up on the screen; it then starts the SD card, updating
//   px_rsp.sd_state and the log as it goes, and only after that enters the command loop. Commands sent earlier simply wait.
// COMMAND: one at a time.
//   ARM11: fills px_req.cmd/arg/path (and PX_DATA for WRITE), seq = seq + 1, drains, SYNC send byte = 0x80 | (seq & 0x7F).
//   ARM9: polls the received byte (its own I/O register, so that waiting does not load FCRAM). When bit 7 is set and the byte differs from the last one handled:
//         read px_req, do the work, write px_rsp.result (and .aux), px_rsp.seq = px_req.seq, drain, SYNC send byte = the same byte.
//   ARM11: waits until the received byte equals its own and px_rsp.seq == seq. Limit PX_TIMEOUT_US; after that the service counts as dead for good.
//   The seq starts at 1 for the first command, so the first bell is 0x81.
#pragma once
#include <stdint.h>

#define PX_SHARED    0x27F00000u  // this whole megabyte is the shared, uncached window
#define PX_REQ_ADDR  0x27F00000u  // px_req, written by ARM11
#define PX_RSP_ADDR  0x27F01000u  // px_rsp, written by ARM9
#define PX_DATA_ADDR 0x27F10000u  // data window
#define PX_DATA_SIZE 0x00040000u  // 256 KiB
// 0x27F80000..0x27FFFFFF: ARM11 only (sound rings). 0x27E00000..0x27EFFFFF: free for the ARM9 (cluster tables, sector buffers); the ARM11 never touches it.
// ARM11 owns AXIWRAM (0x1FF80000..), VRAM and FCRAM 0x20000000..0x27DFFFFF. ARM9 owns its own RAM.

#define PX_MAGIC_REQ 0x31314A44u  // "DJ11"
#define PX_MAGIC_RSP 0x39304A44u  // "DJ09"
#define PX_VERSION   1u
#define PX_BELL_READY 0x5Au       // both have bit 7 clear, so they can never be mistaken for a command
#define PX_BELL_GO    0x65u
#define PX_TIMEOUT_US 15000000u
#define PX_NFD 16                 // handles 0..15

enum { // command: arguments -> result (negative = PX_E_*)
  PX_NOP,       // -> 0
  PX_OPEN,      // path, arg0 = 0 read / 1 create or truncate / 2 read+write, existing or create -> handle 0..PX_NFD-1; aux = size in bytes
                //   1 and 2 are allowed ONLY below "sdmc:/3ds/dj3/" (without regard to case, no ".." anywhere), else PX_E_DENIED. A file that cannot be created: PX_E_DENIED or PX_E_NOENT
  PX_READ,      // arg0 handle, arg1 byte offset, arg2 count <= PX_DATA_SIZE, data goes to PX_DATA -> bytes read, 0 at the end of the file
  PX_WRITE,     // arg0 handle, arg1 byte offset, arg2 count <= PX_DATA_SIZE, data from PX_DATA -> bytes written (may be fewer when the file cannot grow)
  PX_SIZE,      // arg0 handle -> 0, aux = size in bytes
  PX_CLOSE,     // arg0 handle -> 0. Everything of this file is on the card when the answer comes
  PX_MKDIR,     // path (only below sdmc:/3ds/) -> 0, also when it already exists
  PX_LIST,      // path of a folder, arg0 = number of entries to skip -> number of px_dirent records written to PX_DATA; aux = 1 when there are more (ask again with arg0 + result)
                //   without "." and ".."; volume label and deleted entries left out
  PX_PREPARE_REBOOT,   // finish and close everything, wait until the card is ready, refuse the card from now on -> 0. The ARM11 then resets through the MCU
  PX_PREPARE_POWEROFF, // the same before power off. After either one the ARM9 answers and stops with interrupts off
  PX_CMD_COUNT
};
enum { PX_OK = 0, PX_E_NOENT = -1, PX_E_DENIED = -2, PX_E_IO = -3, PX_E_ARG = -4, PX_E_NOFD = -5, PX_E_NOSD = -6, PX_E_FULL = -7 };
enum { PX_SD_STARTING = 0, PX_SD_READY = 1, PX_SD_READONLY = 2, PX_SD_FAILED = 3 }; // sd_state; the reason stands in the log

// Paths: UTF-8, zero terminated, '/' as separator, start with "sdmc:/". Names compare without regard to case (ASCII).
typedef struct { // at PX_REQ_ADDR, written by ARM11
  uint32_t magic, version, seq, cmd;
  uint32_t arg[4];
  char path[1024];
} px_req_t;
typedef struct { // at PX_RSP_ADDR, written by ARM9
  uint32_t magic, version, seq;
  int32_t  result;
  uint32_t aux;
  uint32_t boot_valid;        // 1: the loader passed argc/argv (r2 low half == 0xBEEF)
  uint32_t boot_r2;           // the loader's magic, as received
  uint32_t argc;              // 2 = the screens are on and fb[] is valid
  uint32_t fb[6];             // top left, top right, bottom of set 0, then of set 1 (as in argv[1]); 0 when argc < 2
  char     argv0[256];        // path of the .firm, or ""
  volatile uint32_t sd_state; // PX_SD_*
  uint32_t sd_sectors;        // size of the card in 512-byte sectors, 0 = unknown
  volatile uint32_t dead;     // 0 = alive; otherwise 1 + exception number (0 undefined, 1 SVC, 2 prefetch abort, 3 data abort) after an ARM9 crash
  uint32_t dead_lr, dead_info; // lr at the crash, anything useful (e.g. spsr)
  volatile uint32_t log_len;  // bytes valid in log[]; grows only. Lines end with '\n', plain ASCII, at most 50 characters each
  char     log[2048];         // ARM9 start-up steps, e.g. "SD: card present\n". The ARM11 prints them on its boot screen
} px_rsp_t;
typedef struct { // PX_LIST record; the next one starts at +rec bytes
  uint32_t size;              // file size in bytes, 0 for folders
  uint16_t rec;               // length of this record, multiple of 4, including the name and its zero
  uint8_t  is_dir, pad;
  char     name[];            // UTF-8, zero terminated, at most 255 bytes + zero
} px_dirent;
#ifndef __cplusplus
_Static_assert(sizeof(px_req_t) == 1056 && sizeof(px_rsp_t) == 2384, "mailbox layout");
_Static_assert(sizeof(px_dirent) == 8, "directory record");
#endif
#define PX_REQ ((volatile px_req_t *)PX_REQ_ADDR)
#define PX_RSP ((volatile px_rsp_t *)PX_RSP_ADDR)
#define PX_DATA ((uint8_t *)PX_DATA_ADDR)
