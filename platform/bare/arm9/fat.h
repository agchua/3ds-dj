// FAT16/FAT32 with long names on 512-byte sectors. Portable: the same file runs on the ARM9 and in tests/test_fat.c.
// The owner of the program supplies blk_read / blk_write. Error numbers are those of pxi_proto.h (checked in main.c).
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64; typedef int32_t i32;

enum { FE_OK = 0, FE_NOENT = -1, FE_DENIED = -2, FE_IO = -3, FE_ARG = -4, FE_NOFD = -5, FE_NOSD = -6, FE_FULL = -7 };
#define FAT_NFD 16
#define FAT_WRITE_ROOT "sdmc:/3ds/dj3/"      // nothing outside this folder is ever created, changed or extended

bool blk_read(u32 sector, u32 n, void *buf);
bool blk_write(u32 sector, u32 n, const void *buf);

int  fat_mount(u32 card_sectors, bool readonly, const char **msg); // msg: one short ASCII line for the log, also on success
bool fat_readonly(void);                     // also true after the first failed write
bool fat_path_writable(const char *path);    // THE place that decides which paths may be written
int  fat_open(const char *path, int mode);   // 0 read; 1 create or replace (the old content stays until fat_close, and for good when a write did not fit); 2 read + write, existing or new
i32  fat_read(int fd, u32 off, void *buf, u32 n);
i32  fat_write(int fd, u32 off, const void *buf, u32 n);
int  fat_size(int fd, u32 *size);
int  fat_close(int fd);
int  fat_close_all(void);
int  fat_mkdir(const char *path);
// calls cb for every entry after the first `skip`; cb returns false to stop (that entry is not counted). Result: entries accepted, *more = stopped by cb
int  fat_list(const char *path, u32 skip, bool (*cb)(void *ctx, const char *name, bool is_dir, u32 size), void *ctx, bool *more);
