// hal_* on a PC. Files are opened, read and written at explicit offsets without a shared position, so any thread may use any file, as on the console.
#ifndef _WIN32
#define _FILE_OFFSET_BITS 64
#define _GNU_SOURCE
#endif
#include "host.h"
#include <stdio.h>
#include <stdlib.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
typedef HANDLE file_t; typedef WCHAR pch; typedef CRITICAL_SECTION lock_t;
#define BAD INVALID_HANDLE_VALUE
#else
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
typedef int file_t; typedef char pch; typedef pthread_mutex_t lock_t;
#define BAD (-1)
#endif
#define NF 32
static struct { file_t h; bool used, wr; } F[NF]; static lock_t lk; static char root[512] = "sd"; static bool ready;
static i16 *mic; static u32 mic_n, mic_got; static u64 mic_t0; static bool mic_on;
u32 (*host_mic_clock)(void); u32 host_files_open, host_reads, host_writes; int host_power = -1;
#ifdef _WIN32
static void lock(void) { EnterCriticalSection(&lk); } static void unlock(void) { LeaveCriticalSection(&lk); }
static bool wide(WCHAR *o, const char *s, int cap) { return MultiByteToWideChar(CP_UTF8, 0, s, -1, o, cap) > 0; }
#else
static void lock(void) { pthread_mutex_lock(&lk); } static void unlock(void) { pthread_mutex_unlock(&lk); }
static bool wide(char *o, const char *s, int cap) { return snprintf(o, (size_t)cap, "%s", s) < cap; }
#endif
static bool map(pch *o, int cap, const char *path, const char *tail) { // only paths on the card: nothing outside the folder can be reached
  char b[1024]; if (!path || memcmp(path, "sdmc:/", strlen(path) < 6 ? strlen(path) + 1 : 6)) return false;
  for (const char *p = path + 6; *p; p++) if (p[0] == '.' && p[1] == '.' && (p[2] == '/' || !p[2]) && p[-1] == '/') return false;
  int n = snprintf(b, sizeof b, "%s/%s%s", root, path + 6, tail); return n > 0 && n < (int)sizeof b && wide(o, b, cap);
}
u64 hal_us(void) {
#ifdef _WIN32
  static LARGE_INTEGER f; LARGE_INTEGER t; if (!f.QuadPart) QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t);
  return (u64)(t.QuadPart / f.QuadPart) * 1000000u + (u64)(t.QuadPart % f.QuadPart) * 1000000u / (u64)f.QuadPart;
#else
  struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (u64)t.tv_sec * 1000000u + (u64)t.tv_nsec / 1000u;
#endif
}
void hal_dmb(void) { __sync_synchronize(); }

int hal_open(const char *path, int write) {
  pch p[1024]; if (!ready || !map(p, 1024, path, "")) return -1;
#ifdef _WIN32
  file_t h = CreateFileW(p, write ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, write == 1 ? CREATE_ALWAYS : write ? OPEN_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
#else
  file_t h = open(p, write == 1 ? O_RDWR | O_CREAT | O_TRUNC : write ? O_RDWR | O_CREAT : O_RDONLY, 0644);
  struct stat st; if (h >= 0 && (fstat(h, &st) || S_ISDIR(st.st_mode))) { close(h); h = -1; }
#endif
  if (h == BAD) return -1;
  lock(); int i = 0; while (i < NF && F[i].used) i++;
  if (i < NF) { F[i].h = h; F[i].wr = write != 0; F[i].used = true; host_files_open++; }
  unlock(); if (i < NF) return i;
#ifdef _WIN32
  CloseHandle(h);
#else
  close(h);
#endif
  return -1;
}
static bool good(int fd) { return fd >= 0 && fd < NF && F[fd].used; }
i32 hal_read(int fd, u32 off, void *buf, u32 n) {
  if (!good(fd)) return -1;
  __sync_fetch_and_add(&host_reads, 1);
#ifdef _WIN32
  OVERLAPPED o = { .Offset = off }; DWORD got = 0; if (!ReadFile(F[fd].h, buf, n, &got, &o)) return GetLastError() == ERROR_HANDLE_EOF ? 0 : -1;
  return (i32)got;
#else
  return (i32)pread(F[fd].h, buf, n, (off_t)off);
#endif
}
i32 hal_write(int fd, u32 off, const void *buf, u32 n) {
  if (!good(fd) || !F[fd].wr) return -1;
  __sync_fetch_and_add(&host_writes, 1);
#ifdef _WIN32
  OVERLAPPED o = { .Offset = off }; DWORD got = 0; if (!WriteFile(F[fd].h, buf, n, &got, &o)) return -1;
  return (i32)got;
#else
  return (i32)pwrite(F[fd].h, buf, n, (off_t)off);
#endif
}
u32 hal_size(int fd) {
  if (!good(fd)) return 0;
#ifdef _WIN32
  LARGE_INTEGER s; return GetFileSizeEx(F[fd].h, &s) ? (u32)s.QuadPart : 0;
#else
  struct stat s; return fstat(F[fd].h, &s) ? 0 : (u32)s.st_size;
#endif
}
void hal_close(int fd) {
  if (!good(fd)) return;
#ifdef _WIN32
  CloseHandle(F[fd].h);
#else
  close(F[fd].h);
#endif
  lock(); F[fd].used = false; host_files_open--; unlock();
}
u32 hal_free_mb(void) { return 0xFFFFFFFFu; }
int hal_mkdir(const char *path) {
  pch p[1024]; if (!ready || !map(p, 1024, path, "")) return -1;
#ifdef _WIN32
  return CreateDirectoryW(p, NULL) ? 0 : -1;
#else
  return mkdir(p, 0755) ? -1 : 0;
#endif
}
int hal_list(const char *dir, void (*cb)(void *, const char *, bool, u32), void *ctx) {
  int n = 0; pch p[1024]; if (!ready) return -1;
#ifdef _WIN32
  WIN32_FIND_DATAW d; if (!map(p, 1024, dir, "/*")) return -1;
  HANDLE h = FindFirstFileW(p, &d); if (h == BAD) return -1;
  do {
    char name[800]; if (!WideCharToMultiByte(CP_UTF8, 0, d.cFileName, -1, name, sizeof name, NULL, NULL)) continue;
    if (name[0] == '.' && (!name[1] || (name[1] == '.' && !name[2]))) continue;
    cb(ctx, name, (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0, d.nFileSizeLow); n++;
  } while (FindNextFileW(h, &d));
  FindClose(h);
#else
  if (!map(p, 1024, dir, "")) return -1;
  DIR *d = opendir(p); if (!d) return -1;
  for (struct dirent *e; (e = readdir(d));) {
    if (e->d_name[0] == '.' && (!e->d_name[1] || (e->d_name[1] == '.' && !e->d_name[2]))) continue;
    struct stat s; if (fstatat(dirfd(d), e->d_name, &s, 0)) continue;
    cb(ctx, e->d_name, S_ISDIR(s.st_mode), (u32)s.st_size); n++;
  }
  closedir(d);
#endif
  return n;
}

// ------------------------------------------------------------------ microphone: a WAV file (16 bit PCM, any rate, first channel), silence after its end
static u32 le(const u8 *p, int n) { u32 v = 0; while (n--) v = v << 8 | p[n]; return v; }
static void mic_load(const char *path) {
  free(mic); mic = NULL; mic_n = 0; FILE *f = path ? fopen(path, "rb") : NULL; if (!f) return;
  fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET); u8 *b = sz > 44 ? malloc((size_t)sz) : NULL;
  if (b && fread(b, 1, (size_t)sz, f) == (size_t)sz && !memcmp(b, "RIFF", 4) && !memcmp(b + 8, "WAVE", 4)) {
    u32 rate = 0, ch = 0, n = (u32)sz;
    for (u32 at = 12; at + 8 <= n;) {
      u32 k = le(b + at + 4, 4); const u8 *q = b + at + 8; if (k > n - at - 8) k = n - at - 8;
      if (!memcmp(b + at, "fmt ", 4) && k >= 16 && le(q, 2) == 1 && le(q + 14, 2) == 16) { ch = le(q + 2, 2); rate = le(q + 4, 4); }
      if (!memcmp(b + at, "data", 4) && ch && rate) { // straight lines between the samples are good enough for a stand-in
        u32 fr = k / 2 / ch; mic_n = (u32)((u64)fr * SR / rate); mic = malloc((size_t)mic_n * 2 + 2);
        for (u32 i = 0; mic && i < mic_n; i++) { u64 x = (u64)i * rate * 256 / SR; u32 a = (u32)(x >> 8), c = a + 1 < fr ? a + 1 : a; int s = (i16)le(q + a * 2 * ch, 2), t = (i16)le(q + c * 2 * ch, 2); mic[i] = (i16)(s + (((t - s) * (int)(x & 255)) >> 8)); }
        break;
      }
      at += 8 + k + (k & 1);
    }
  }
  free(b); fclose(f);
}
static u32 heard(void) { return host_mic_clock ? host_mic_clock() : (u32)((hal_us() - mic_t0) * SR / 1000000u); }
static u32 mic_c0;
int hal_mic_start(void) { if (!mic) return -1; mic_t0 = hal_us(); mic_c0 = host_mic_clock ? host_mic_clock() : 0; mic_got = 0; mic_on = true; return 0; }
void hal_mic_stop(void) { mic_on = false; }
int hal_mic_read(i16 *out, int max) {
  if (!mic_on || max <= 0) return 0;
  u32 n = heard() - mic_c0 - mic_got; if (n > (u32)max) n = (u32)max;
  for (u32 i = 0; i < n; i++, mic_got++) out[i] = mic_got < mic_n ? mic[mic_got] : 0;
  return (int)n;
}

// ------------------------------------------------------------------ things a PC does not have
int hal_apps(hal_app *out, int max) { (void)out; (void)max; return 0; }
bool hal_app_launch(u64 id) { (void)id; return false; }
void hal_power(int what) { host_power = what; }
int hal_battery(void) { return -1; }
bool hal_is_n3ds(void) { return false; }
void host_init(const char *sd, const char *mic_wav) {
  if (!ready) {
#ifdef _WIN32
    InitializeCriticalSection(&lk);
#else
    pthread_mutex_init(&lk, NULL);
#endif
    ready = true;
  }
  if (sd) snprintf(root, sizeof root, "%s", sd);
  pch p[1024]; if (wide(p, root, 1024)) {
#ifdef _WIN32
    CreateDirectoryW(p, NULL);
#else
    mkdir(p, 0755);
#endif
  }
  mic_load(mic_wav);
}
