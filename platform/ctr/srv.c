// Service manager and the one function through which every service call goes.
#include "rt.h"
u32 srv_session;
i32 ipc_call(u32 h, u32 header, const u32 *w, u32 n, u32 *rep) {
  u32 *cb = (u32 *)(tls() + 0x80); cb[0] = header; for (u32 i = 0; i < n; i++) cb[1 + i] = w[i];
  i32 r = svc_send(h); if (r < 0) return r;
  if (rep) for (int i = 0; i < 16; i++) rep[i] = cb[i];
  return (i32)cb[1]; }
i32 srv_init(void) { i32 r = svc_connect_port(&srv_session, "srv:"); if (r < 0) return r; return CALL(srv_session, 0x00010002, NULL, 0x20, 0); }
i32 srv_get(u32 *out, const char *name) {
  u32 q[2] = { 0, 0 }, rep[16]; u32 n = 0; while (name[n] && n < 8) { ((char *)q)[n] = name[n]; n++; }
  i32 r = CALL(srv_session, 0x00050100, rep, q[0], q[1], n, 0); *out = r < 0 ? 0 : rep[3]; return r; }
