// Runs dongle.ino on the PC against a stand-in for the Arduino core. Build and run: python bridge/esp32c3/test/run.py
#include "../dongle/dongle.ino"
#include "sim.h"
void *operator new(size_t n) { return malloc(n); }
void operator delete(void *p) noexcept { free(p); }
void operator delete(void *p, size_t) noexcept { free(p); }
static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// ---- the stand-in
HWCDC Serial; HardwareSerial Serial1; bool mock_pref; mock_ble mb; static int pinLed = 1, pinBoot = 1, uartPins, tasks; static double now_s; static char said[256];
unsigned long micros() { return (uint32_t)(uint64_t)(now_s * 1e6); }
unsigned long millis() { return (uint32_t)(uint64_t)(now_s * 1e3); }
void delay(uint32_t) {}
void pinMode(uint8_t, uint8_t) {}
void digitalWrite(uint8_t p, uint8_t v) { if (p == 8) pinLed = v; }
int digitalRead(uint8_t p) { return p == 9 ? pinBoot : 1; }
size_t HWCDC::println(const char *s) { snprintf(said, sizeof said, "%s", s); return 0; }
size_t HWCDC::printf(const char *f, ...) { va_list a; va_start(a, f); vsnprintf(said, sizeof said, f, a); va_end(a); return 0; }
struct mock_queue { unsigned cap, size, r, w; uint8_t *d; };
QueueHandle_t xQueueCreate(UBaseType_t n, UBaseType_t s) { return new mock_queue{ n, s, 0, 0, (uint8_t *)malloc(n * s) }; }
BaseType_t xQueueSend(QueueHandle_t q, const void *m, TickType_t) { if (q->w - q->r >= q->cap) return 0; memcpy(q->d + q->w++ % q->cap * q->size, m, q->size); return 1; }
BaseType_t xQueueReceive(QueueHandle_t q, void *m, TickType_t) { if (q->w == q->r) return 0; memcpy(m, q->d + q->r++ % q->cap * q->size, q->size); return 1; }
UBaseType_t uxQueueSpacesAvailable(QueueHandle_t q) { return q->cap - (q->w - q->r); } UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q) { return q->w - q->r; }
SemaphoreHandle_t xSemaphoreCreateMutex() { return (void *)1; }
static int locked; BaseType_t xSemaphoreTake(SemaphoreHandle_t, TickType_t) { CHECK(!locked, "lock taken twice"); locked = 1; return 1; } BaseType_t xSemaphoreGive(SemaphoreHandle_t) { locked = 0; return 1; }
static bool inSend, adcDead; void vTaskDelay(TickType_t t) { if (adcDead) now_s += t * 1e-3; else if (inSend) { double end = now_s + t * 1e-3; while (now_s < end) rxBlock(); } } // the receiver runs on while the sender waits
BaseType_t xTaskCreate(TaskFunction_t, const char *, uint32_t, void *, UBaseType_t, TaskHandle_t *) { tasks++; return 1; }
static BLEServer srv; static BLEClient cli; static BLEScan scn; static BLEAdvertising advt;
BLEServer *BLEDevice::createServer() { return &srv; } BLEClient *BLEDevice::createClient() { return &cli; } BLEScan *BLEDevice::getScan() { return &scn; } BLEAdvertising *BLEDevice::getAdvertising() { return &advt; }
static int adcOk;
esp_err_t adc_continuous_new_handle(const adc_continuous_handle_cfg_t *c, adc_continuous_handle_t *h) { *h = (adc_continuous_handle_t)1; adcOk = c->conv_frame_size % 4 == 0 && c->max_store_buf_size >= c->conv_frame_size; return 0; }
esp_err_t adc_continuous_config(adc_continuous_handle_t, const adc_continuous_config_t *c) { return adcOk && c->sample_freq_hz >= 611 && c->sample_freq_hz <= 83333 && c->pattern_num == 1 && c->adc_pattern->channel == 3 && c->adc_pattern->bit_width == 12 && c->format == ADC_DIGI_OUTPUT_FORMAT_TYPE2 ? 0 : 0x102; }
esp_err_t adc_continuous_start(adc_continuous_handle_t) { return 0; }
esp_err_t adc_continuous_read(adc_continuous_handle_t, uint8_t *b, uint32_t n, uint32_t *got, uint32_t) {
  if (adcDead) { *got = 0; now_s += .02; return 0x107; }
  for (uint32_t i = 0; i < n / 4; i++) { adc_digi_output_data_t d; d.val = 0; d.type2.data = sim_adc(); d.type2.channel = 3; memcpy(b + i * 4, &d, 4); now_s += 1 / sim.rate; }
  *got = n; return ESP_OK;
}

// ---- what arrives: cable and Bluetooth
struct sink_t { uint8_t m[8]; int n; uint8_t on[16][128]; int notes, offs, clocks, starts, broken, voices; uint8_t cc[16][128], prog[16], par[256]; int bend[16]; };
static sink_t cable, air, phone; static int packets, badPackets;
static int need(uint8_t s) { return s == 0xF0 ? 7 : (s & 0xE0) == 0xC0 ? 2 : 3; }
static void take(sink_t &k, uint8_t b) {
  if (b >= 0xF8) { if (b == 0xF8) k.clocks++; else k.starts++; return; }
  if (b == 0xF7) { if (k.n == 6 && k.m[0] == 0xF0 && k.m[1] == 0x43 && k.m[2] == 0x10) { k.par[k.m[3] << 7 | k.m[4]] = k.m[5]; k.voices++; } else k.broken++; k.n = 0; return; }
  if (b & 0x80) { if (k.n) k.broken++; k.m[0] = b; k.n = 1; return; }
  if (!k.n || k.n > 6) { k.broken++; k.n = 0; return; }
  k.m[k.n++] = b; if (k.n < need(k.m[0])) return; k.n = 0;
  if ((k.m[0] & 0xF0) == 0x90) { k.on[k.m[0] & 15][k.m[1]] = k.m[2]; if (k.m[2]) k.notes++; else k.offs++; }
  int c = k.m[0] & 15; switch (k.m[0] >> 4) { case 11: k.cc[c][k.m[1]] = k.m[2]; break; case 12: k.prog[c] = k.m[1]; break; case 14: k.bend[c] = (k.m[1] | k.m[2] << 7) - 8192; }
}
static int sounding(const sink_t &k) { int n = 0; for (auto &c : k.on) for (uint8_t v : c) n += v != 0; return n; }
void HardwareSerial::begin(unsigned long b, uint32_t c, int8_t r, int8_t t) { uartPins = b == 31250 && c == SERIAL_8N1 && r == -1 && t == 4; }
size_t HardwareSerial::write(uint8_t b) { take(cable, b); return 1; }
static void packet(const uint8_t *p, int n, bool ph) { // strict reader for BLE MIDI packets
  packets++; sink_t &k = ph ? phone : air; if (n < 3 || n > 20 || (p[0] & 0xC0) != 0x80) { badPackets++; return; }
  int now = (int)(millis() & 0x1FFF), i = 1, hi = p[0] & 63, lastLo = 0;
  while (i < n) {
    if (!(p[i] & 0x80) || i + 1 >= n || !(p[i + 1] & 0x80)) { badPackets++; return; }
    int lo = p[i] & 127; if (i > 1 && lo < lastLo) hi++;
    lastLo = lo; int age = (now - (hi << 7 | lo)) & 0x1FFF; if (age > 200) badPackets++;
    if (p[i + 1] == 0xF0) { if (i + 9 != n || p[i + 7] != p[i]) { badPackets++; return; } for (int j = 1; j < 9; j++) if (j != 7) take(k, p[i + j]); return; }
    int l = p[i + 1] >= 0xF8 ? 1 : need(p[i + 1]); if (i + 1 + l > n) { badPackets++; return; }
    for (int j = 0; j < l; j++) take(k, p[i + 1 + j]);
    i += 1 + l;
  }
}
static bool sending = true; static int ms10;
static void run(double sec) { double end = now_s + sec; while (now_s < end) { rxBlock(); if (sending) { inSend = true; sendStep(0); inSend = false; } if (++ms10 % 10 == 0) loop(); } }
static uint32_t r = 5; static int playing[3] = { -1, -1, -1 }, played, every = 6;
static void play() { static int n; if (++n % every) return; r = r * 1103515245 + 12345; int p = (int)(r >> 16) % 3; if (playing[p] >= 0) { sim_note(p, playing[p], 0); playing[p] = -1; } else { playing[p] = 36 + (int)(r >> 20) % 48; sim_note(p, playing[p], .7f); played++; } }
static int held() { int n = 0; for (int p : playing) n += p >= 0; return n; }
static void console(double peak, double lp, double ppm, int inv, double noise, double rate) {
  sim_reset(); sim.peak = peak; sim.lp = lp; sim.ppm = ppm; sim.invert = inv; sim.noise = noise; sim.rate = rate;
  for (int p = 0; p < 3; p++) { sim_route(p, p + 1); playing[p] = -1; }
  played = 0; cable = {}; air = {}; phone = {}; brx_init(&rx); front_init(&front, adcRate);
}
static void press(double sec) { pinBoot = 0; run(sec); pinBoot = 1; run(.1); }

int main() {
  mb.packet = packet; mb.name = "FM-1"; mb.uuid = true; mb.no_rsp = true;
  setup(); CHECK(tasks == 3, "tasks"); CHECK(uartPins, "MIDI port setup"); CHECK(!btOn, "Bluetooth must start switched off");
  // 1. ADC front end at 83 kHz: level, filter, clock error, polarity
  int k = 0, total = 0, bad_ch = 0;
  static const double PK[] = { .1, .2, .4, 1.1 }, LP[] = { 12000, 14000, 16000 }, PPM[] = { -10000, 200, 10000 }, NZ[] = { 4, 8, 16, 32 };
  for (double pk : PK) for (double lp : LP) for (double ppm : PPM) {
    console(pk, lp, ppm, k++ & 1, 8, 83333); run(.3); uint32_t e0 = rx.errors; sim.run = 1; sim.block = play; run(2); sim.block = nullptr; run(.2);
    total += played; bool ok = rx.errors == e0 && cable.notes == played && sounding(cable) == held() && !cable.broken && cable.clocks > 90;
    if (!ok) { bad_ch++; printf("  peak %.2f V, %.0f Hz, %.0f ppm: errors %u, notes %d of %d, level %d\n", pk, lp, ppm, (unsigned)(rx.errors - e0), cable.notes, played, front_level(&front)); }
  }
  printf("ADC front end: %d channels (full scale at the jack 0.1 to 1.1 V peak, 12-16 kHz, +-1 %%, noise 8 steps rms), %d notes, %d channels with errors\n", k, total, bad_ch); CHECK(!bad_ch, "front end");
  for (double nz : NZ) { double lo = .005, hi = 1.1; for (int i = 0; i < 8; i++) { double m = lo * hi, x = 1; for (int j = 0; j < 30; j++) x = (x + m / x) / 2; console(x, 14000, 300, 0, nz, 83333); run(.3); uint32_t e0 = rx.errors; sim.block = play; run(1); if (rx.errors != e0 || !rx.carrier || cable.notes < played - 1) lo = x; else hi = x; }
    printf("lowest level without error at %2.0f steps noise: %.0f mV peak full scale\n", nz, hi * 1e3); }
  // 2. wrong ADC rate is measured and corrected
  console(.4, 14000, 0, 0, 8, 76000); run(3.5); CHECK(rx.carrier && adcRate > 75600 && adcRate < 76400, "rate %u", (unsigned)adcRate); printf("ADC running at 76000 instead of 83333: measured %u, signal %s\n", (unsigned)adcRate, rx.carrier ? "ok" : "lost");
  console(.4, 14000, 0, 0, 8, 83333); run(3.5); CHECK(adcRate > 83000 && adcRate < 83700, "rate back %u", (unsigned)adcRate);
  // 3. cable out: notes stop
  console(.4, 14000, 0, 0, 8, 83333); run(.3); sim_note(0, 60, 1); sim_note(1, 64, 1); run(.1); CHECK(sounding(cable) == 2, "chord"); sim.cable = 0; run(.2); CHECK(!sounding(cable) && !rx.carrier, "notes after the cable is out"); CHECK(ledState(5000, { false, false, false, false, 9999, 9999 }) == false, "dark");
  static const double HUM[] = { .02, .3, 1.5 }; for (double hum : HUM) { console(.4, 14000, 0, 0, 8, 83333); run(.3); sim_note(0, 60, 1); run(.1); int n = cable.notes; sim.cable = 0; sim.hum = hum; run(.5); CHECK(n == 1 && !sounding(cable) && !rx.carrier && cable.notes == n, "open cable with %.2f V hum", hum); }
  console(.4, 14000, 0, 0, 8, 83333); run(.3); sim_note(0, 60, 1); run(.1); CHECK(sounding(cable) == 1, "note"); adcDead = true; run(2); CHECK(!sounding(cable), "notes after the ADC stopped"); adcDead = false; run(.3);
  // 4. button and Bluetooth, synth as peripheral
  console(.4, 14000, 0, 0, 8, 83333); run(.3); press(.8); CHECK(!btOn, "0.8 s must not switch"); press(3); CHECK(btOn && mock_pref, "1 s must switch, once, and be remembered");
  linkStep(); CHECK(mb.scans == 1 && mb.connects == 0 && mb.adv, "nothing in range"); mb.synth_in_range = true; linkStep(); CHECK(synthUp && mb.connects == 1, "synth not connected"); linkStep(); CHECK(mb.scans == 2, "must not scan while connected");
  cable = {}; air = {}; played = 0; for (int &p : playing) p = -1; sim.run = 1; sim.block = play; run(10); sim.block = nullptr; run(.2);
  printf("Bluetooth: %d notes played, cable %d, air %d, %d clocks, %d packets, %d bad\n", played, cable.notes, air.notes, air.clocks, packets, badPackets);
  CHECK(air.notes == played && cable.notes == played && sounding(air) == held() && !badPackets && !air.broken && air.clocks == cable.clocks, "air and cable differ");
  mb.fail = 3; sim.block = play; run(1); sim.block = nullptr; run(.2); CHECK(air.notes == played, "a full radio buffer must be retried");
  // 5. radio stalls for 2 s: afterwards nothing hangs
  every = 2; sending = false; sim.block = play; run(2); sending = true; run(1); sim.block = nullptr; run(.3); every = 6; printf("2 s radio stall: %d of %d notes arrived, sounding %d, expected %d\n", air.notes, played, sounding(air), held()); CHECK(sounding(air) <= held() && !badPackets, "hanging notes after a stall");
  // 5b. the radio takes nothing for 1.5 s although the link stands: the offs must wait, not vanish
  mb.fail = 300; every = 2; sim.block = play; run(2); sim.block = nullptr; for (int p = 0; p < 3; p++) if (playing[p] >= 0) { sim_note(p, playing[p], 0); playing[p] = -1; } run(.4); every = 6; CHECK(!mb.fail && !sounding(air) && !badPackets, "radio full for 1.5 s: %d notes hang, fail %d", sounding(air), mb.fail);
  // 5c. link lost with a note held, note released meanwhile: silent after the reconnect. A note still held goes on
  sim_note(0, 70, 1); sim_note(1, 71, 1); run(.1); CHECK(air.on[0][70] && air.on[1][71], "two notes"); mb.synth_up = false; run(.05); linkStep(); sim_note(0, 70, 0); run(.3); CHECK(air.on[0][70], "test itself");
  linkStep(); run(.1); CHECK(synthUp && !air.on[0][70] && air.on[1][71], "after a lost link: %d %d", air.on[0][70], air.on[1][71]); sim_note(1, 71, 0); run(.1); CHECK(!sounding(air), "held note must end");
  // 5d. more note offs than the queue holds
  for (int i = 0; i < 60; i++) { sim_note(i % 3, 30 + i, .5f); run(.02); } run(.3); CHECK(sounding(air) == 60, "60 notes: %d", sounding(air)); sending = false; for (int i = 0; i < 60; i++) { sim_note(i % 3, 30 + i, 0); run(.01); } run(1); sending = true; run(.5); CHECK(!sounding(air), "queue overflow: %d notes hang", sounding(air));
  // 5e. controllers, voice number, bend and voice parameters: the same on the cable and on the air, between notes
  cable.voices = air.voices = 0; every = 6; sim.block = play; sim_ext(1, 0xC0, 77, 0); sim_ext(2, 0xB0, 72, 99); sim_ext(1, 0xE0, 12000, 0); sim_ext(1, 0xB0, 64, 127); sim_ext(1, 0xF0, 134, 21); sim_ext(1, 0xF0, 99, 5); run(1); sim.block = nullptr; run(.2);
  static const sink_t *const BOTH[] = { &cable, &air }; for (const sink_t *k : BOTH) CHECK(k->prog[0] == 77 && k->cc[1][72] == 99 && k->bend[0] == 12000 - 8192 && k->cc[0][64] == 127 && k->par[134] == 21 && k->par[99] == 5 && k->voices == 4 && !k->broken, "%s: voice %d, controller %d, bend %d, pedal %d, parameters %d %d, %d messages, %d broken", k == &air ? "air" : "cable", k->prog[0], k->cc[1][72], k->bend[0], k->cc[0][64], k->par[134], k->par[99], k->voices, k->broken);
  CHECK(!badPackets, "%d bad packets", badPackets); mb.synth_up = false; run(.05); linkStep(); sim_ext(1, 0xE0, 8192, 0); sim_ext(1, 0xB0, 64, 0); run(.2); CHECK(air.bend[0] && !cable.bend[0], "test itself"); linkStep(); run(.2); CHECK(!air.bend[0] && !air.cc[0][64], "pedal and bend after a lost link: %d %d", air.bend[0], air.cc[0][64]);
  sim_ext(3, 0xE0, 100, 0); sim_ext(3, 0xB0, 64, 127); run(.2); CHECK(air.cc[2][64] && cable.cc[2][64], "pedal"); sim.cable = 0; run(.3); CHECK(!cable.bend[2] && !cable.cc[2][64] && !air.bend[2] && !air.cc[2][64], "pedal and bend after the cable is out"); console(.4, 14000, 0, 0, 8, 83333); run(.4);
  // 6. phone as second listener, link loss, reconnect, switch off
  srv.cb->onConnect(&srv); mb.phone_sub = true; sim_note(0, 90, 1); run(.1); CHECK(phone.on[0][90] && air.on[0][90], "phone");
  mb.synth_up = false; linkStep(); CHECK(!synthUp, "loss not noticed"); linkStep(); CHECK(synthUp, "no reconnect");
  press(1.2); CHECK(!btOn, "off"); if (!btOn) btSilence(); CHECK(!sounding(air) && !sounding(phone), "switching off left %d notes", sounding(air)); linkStep(); CHECK(!synthUp && !phoneUp && !mb.synth_up && !mb.adv, "still linked");
  press(1.2); linkStep(); CHECK(mb.adv && synthUp, "second start");
  // 7. which device
  CHECK(score(true, "Keyboard", -40) < score(false, "M-VAVE FM-1", -90) && score(false, "Headset", -30) == 0 && score(true, "", -80) > 0 && score(true, OWN_NAME, -30) == 0, "score");
  // 8. LED
  int edges = 0, lit = 0; for (uint32_t t = 0, l = 0; t < 20000; t++) { bool b = ledState(t, { true, true, true, false, 9999, 9999 }); edges += b != l; l = b; lit += b; } CHECK(edges <= 41 && lit > 18000, "LED while searching: %d", edges);
  int code = fails; fails ? printf("%d FAILED\n", fails) : printf("all passed\n"); return code != 0;
}
