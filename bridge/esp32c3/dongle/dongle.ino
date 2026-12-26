// 3DS DJ dongle: right headphone channel (data signal) -> MIDI OUT jack and Bluetooth LE MIDI.
// Board: ESP32-C3 SuperMini ("Nologo ESP32C3 Super Mini" or "ESP32C3 Dev Module"), USB CDC On Boot: Enabled.
// Arduino core "esp32 by Espressif Systems" 3.3.x. No other library needed. Wiring, parts and use: ../README.md
//
// The signal is read with the ADC and DMA, not with edge interrupts or the RMT receiver:
//  - headphone level is a few hundred millivolts; a digital pin needs a swing from 0.8 V to 2.5 V to be sure;
//  - the hardware takes the samples, so Bluetooth may hold up the only CPU core for 4 ms without moving an edge;
//  - RMT would hand over its first half buffer only when the second is full: 3 to 12 ms late instead of 1.
#include <Arduino.h>
#include <Preferences.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEClient.h>
#include <BLEScan.h>
#include <BLESecurity.h>
#include <esp_adc/adc_continuous.h>
extern "C" {
#include "decode.h"
}
#include "front.h"

#if !defined(CONFIG_IDF_TARGET_ESP32C3)
#error "Choose an ESP32-C3 board: Tools > Board > esp32 > Nologo ESP32C3 Super Mini"
#endif
#if ESP_ARDUINO_VERSION < ESP_ARDUINO_VERSION_VAL(3, 3, 0) || ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(4, 0, 0)
#error "Install version 3.3.13 of 'esp32 by Espressif Systems' in the Boards Manager (4.x has a different Bluetooth library)"
#endif

// ---- settings
#define SYNTH_NAME ""                 // part of the synth's Bluetooth name, to connect to that one only; "" = choose by itself
#define OWN_NAME   "3DS-DJ MIDI"
// ---- pins
#define PIN_IN   3                    // ADC1
#define PIN_TX   4
#define PIN_LED  8                    // on the board, lights when low
#define PIN_BOOT 9                    // on the board, low when pressed

#define ADC_RATE 83333                // the C3's maximum
#define FRAME 80                      // samples per block: 0.96 ms
#define MIDI_SERVICE "03b80e5a-ede8-4b33-a751-6ce34ec4c700"
#define MIDI_CHAR    "7772e5db-3868-4112-a1a9-f2669d106bf3"

// types first: the Arduino IDE puts its own prototypes in front of the first function
struct dongle_msg_t { uint16_t t; uint8_t n, b[7]; };   // one MIDI message, time in ms. 7 bytes: a voice parameter, F0 43 10 pp qq vv F7
struct led_in { bool signal, carrier, bt, linked; uint32_t sinceNote, sinceToggle; };

static adc_continuous_handle_t adc;
static front_t front;
static brx_t rx;
static volatile uint32_t adcRate = ADC_RATE;
static Preferences prefs;
static QueueHandle_t outQ;                       // to Bluetooth
static SemaphoreHandle_t linkMx;                 // guards synthChar
static volatile bool btOn, synthUp, phoneUp, advertise;
static BLEClient *client;
static BLERemoteCharacteristic *synthChar;       // the synth's MIDI characteristic: we are the central
static BLECharacteristic *ownChar;               // ours, for a phone or computer that connects to us
static BLEServer *server;
static uint32_t btHeld[16][4], btSent[16][4];    // on the Bluetooth side: notes sounding, notes that were ever switched on
static uint16_t btPedal, btBent;                 // channels with the pedal down or the pitch bent there
static volatile bool btDirty;                    // something got lost on the air: send a note off for everything that should be silent
static volatile uint32_t phoneAt;                // when a phone connected, 0 = nothing to do

// ------------------------------------------------------------------ receive: ADC -> decoder -> cable, copy to Bluetooth
static bool droppable(const dongle_msg_t &m) { return m.b[0] == 0xF8 || ((m.b[0] & 0xF0) == 0x90 && m.b[2]); } // clock and note on
static void btQueue(const dongle_msg_t &m) {
  if (!btOn || !(synthUp || phoneUp)) return;
  if (droppable(m) && uxQueueSpacesAvailable(outQ) < 24) return;          // a bad radio link: keep the room for note offs
  if (xQueueSend(outQ, &m, 0) != pdTRUE) btDirty = true;
}
static void midiByte(uint8_t b) {
  static dongle_msg_t m; static uint8_t need;
  Serial1.write(b);
  uint16_t now = (uint16_t)millis();
  if (b >= 0xF8) { dongle_msg_t r = { now, 1, { b, 0, 0 } }; btQueue(r); return; } // may stand in the middle of another message
  if (b & 0x80 && b != 0xF7) { m.n = 0; need = b == 0xF0 ? 7 : (b & 0xE0) == 0xC0 || b == 0xF1 || b == 0xF3 ? 2 : 3; } // the decoder always sends the status byte
  else if (!m.n) return;
  m.b[m.n++] = b;
  if (m.n == need) { m.t = now; btQueue(m); m.n = 0; }
}
static void rxBlock() {
  static uint8_t raw[FRAME * SOC_ADC_DIGI_RESULT_BYTES]; static uint16_t s[FRAME];
  static uint32_t count, since, last; static bool first = true;
  uint32_t got = 0;
  if (adc_continuous_read(adc, raw, sizeof raw, &got, 20) != ESP_OK) {   // no samples: let the decoder see silence, so that it ends the notes
    for (uint16_t &x : s) x = 2048;
    front_run(&front, &rx, s, FRAME); for (int b; (b = brx_get(&rx)) >= 0;) midiByte((uint8_t)b);
    first = true; vTaskDelay(1); return;
  }
  int n = 0;
  for (uint32_t i = 0; i + SOC_ADC_DIGI_RESULT_BYTES <= got; i += SOC_ADC_DIGI_RESULT_BYTES) {
    const adc_digi_output_data_t *p = (const adc_digi_output_data_t *)&raw[i];
    if (p->type2.channel == PIN_IN) s[n++] = p->type2.data;            // on the C3 GPIO0-4 are channels 0-4
  }
  front_run(&front, &rx, s, n);
  for (int b; (b = brx_get(&rx)) >= 0;) midiByte((uint8_t)b);
  // true sample rate against the crystal clock, in case a core version sets it differently
  uint32_t now = micros();
  if (first) { first = false; since = now; count = 0; return; }
  count += n;
  if (now - since >= 1000000) {
    uint32_t r = (uint32_t)((uint64_t)count * 1000000 / (now - since));
    auto far = [](uint32_t a, uint32_t b) { return (a > b ? a - b : b - a) > b / 200; };
    if (r > 20000 && far(r, adcRate) && !far(r, last)) { adcRate = r; front_rate(&front, r); } // two seconds must agree
    last = r; since = now; count = 0;
  }
}
static void rxTask(void *) { for (;;) rxBlock(); }
static bool adcBegin() {
  adc_continuous_handle_cfg_t h = {}; h.max_store_buf_size = FRAME * SOC_ADC_DIGI_RESULT_BYTES * 40; h.conv_frame_size = FRAME * SOC_ADC_DIGI_RESULT_BYTES;
  if (adc_continuous_new_handle(&h, &adc) != ESP_OK) return false;
  adc_digi_pattern_config_t p = {}; p.atten = ADC_ATTEN_DB_12; p.channel = PIN_IN; p.unit = ADC_UNIT_1; p.bit_width = SOC_ADC_DIGI_MAX_BITWIDTH;
  adc_continuous_config_t c = {}; c.pattern_num = 1; c.adc_pattern = &p; c.sample_freq_hz = ADC_RATE; c.conv_mode = ADC_CONV_SINGLE_UNIT_1; c.format = ADC_DIGI_OUTPUT_FORMAT_TYPE2;
  return adc_continuous_config(adc, &c) == ESP_OK && adc_continuous_start(adc) == ESP_OK;
}

// ------------------------------------------------------------------ Bluetooth: send
static bool synthWrite(uint8_t *p, int n) {      // false = no free buffer. The lock is given back between tries, so that a dead link can be closed
  xSemaphoreTake(linkMx, portMAX_DELAY);
  bool ok = !synthUp || !synthChar || synthChar->writeValue(p, n, !synthChar->canWriteNoResponse());
  xSemaphoreGive(linkMx);
  return ok;
}
static bool btPacket(uint8_t *p, int n) {
  if (phoneUp) { ownChar->setValue(p, n); ownChar->notify(); ownChar->setValue(p, 0); } // the standard wants an empty answer to a read
  for (int tries = 0; !synthWrite(p, n); vTaskDelay(pdMS_TO_TICKS(5)))
    if (++tries == 12) { btDirty = true; return false; }  // too old now. btRepair sends the note offs that were in it
  return true;
}
// Packet: header (time bits 12-7), then for every message: time bits 6-0, status, data. 20 bytes fit every connection.
static void btSend(uint32_t wait) {
  static dongle_msg_t kept; static bool has;      // a voice parameter gets a packet of its own; it waits here while the packet before it goes out
  dongle_msg_t m; uint8_t p[20]; int n = 0; uint16_t last = 0;
  while (n + 4 <= (int)sizeof p) {
    if (has) { m = kept; has = false; } else if (xQueueReceive(outQ, &m, wait) != pdTRUE) break;
    if (m.n > 3 && n) { kept = m; has = true; break; }
    wait = 0; uint16_t now = (uint16_t)millis(), t = m.t;
    if ((uint16_t)(now - t) > 100) { if (droppable(m)) continue; t = now; }  // the radio was blocked: no late notes, but every note off
    if (n && (int16_t)(t - last) < 0) t = last;                              // times in a packet never go backwards
    uint8_t c = m.b[0] & 15, k = m.b[0] >> 4; uint32_t bit = 1u << (m.b[1] & 31);
    if (k == 9 && m.b[2]) { btHeld[c][m.b[1] >> 5] |= bit; btSent[c][m.b[1] >> 5] |= bit; } else if (k == 9 || k == 8) btHeld[c][m.b[1] >> 5] &= ~bit;
    if (k == 11 && m.b[1] == 64) btPedal = m.b[2] ? btPedal | 1u << c : btPedal & ~(1u << c);
    if (k == 14) btBent = m.b[1] || m.b[2] != 64 ? btBent | 1u << c : btBent & ~(1u << c);
    if (!n) p[n++] = 0x80 | (t >> 7 & 0x3F);
    if (m.n > 3) { uint8_t lo = 0x80 | (t & 0x7F); p[n++] = lo; for (int i = 0; i < m.n - 1; i++) p[n++] = m.b[i]; p[n++] = lo; p[n++] = 0xF7; break; } // the end byte has its own time
    p[n++] = 0x80 | (t & 0x7F); for (int i = 0; i < m.n; i++) p[n++] = m.b[i];
    last = t;
  }
  if (n) btPacket(p, n);
}
static bool btOffs(const uint32_t set[16][4]) {  // a note off for every note in the set, four to a packet
  uint8_t p[17], lo = 0; int n = 0;
  for (int c = 0; c < 16; c++) for (int k = 0; k < 128; k++) if (set[c][k >> 5] >> (k & 31) & 1) {
    uint16_t now = (uint16_t)millis();
    if (!n) { p[n++] = 0x80 | (now >> 7 & 0x3F); lo = 0x80 | (now & 0x7F); }
    p[n++] = lo; p[n++] = 0x90 | c; p[n++] = k; p[n++] = 0;
    if (n == sizeof p) { if (!btPacket(p, n)) return false; n = 0; }
  }
  return !n || btPacket(p, n);
}
static void btRest(uint16_t pedal, uint16_t bent) {   // pedal up and pitch to the middle on these channels
  for (int c = 0; c < 16; c++) {
    uint8_t p[9]; int n = 0; uint16_t now = (uint16_t)millis(); uint8_t lo = 0x80 | (now & 0x7F); p[n++] = 0x80 | (now >> 7 & 0x3F);
    if (pedal >> c & 1) { p[n++] = lo; p[n++] = 0xB0 | c; p[n++] = 64; p[n++] = 0; }
    if (bent >> c & 1) { p[n++] = lo; p[n++] = 0xE0 | c; p[n++] = 0; p[n++] = 64; }
    if (n > 1 && btPacket(p, n)) { btPedal &= ~(pedal & 1u << c); btBent &= ~(bent & 1u << c); }
  }
}
static void btSilence() { btRest(btPedal, btBent); for (int i = 0; i < 4 && !btOffs(btHeld); i++) {} memset(btHeld, 0, sizeof btHeld); }  // before Bluetooth goes off: no note may keep sounding
static void btRepair() {                         // after a lost link or a full queue. rx.held = what the console holds right now
  static uint32_t keep[16][4], set[16][4];
  btDirty = false;
  for (int c = 0; c < 16; c++) for (int w = 0; w < 4; w++) { keep[c][w] = rx.held[c][w]; set[c][w] = btSent[c][w] & ~keep[c][w]; }
  btRest(btPedal & ~rx.pedal, btBent & ~rx.bent);
  if (!btOffs(set)) return;                      // did not get through: btDirty is set again
  for (int c = 0; c < 16; c++) for (int w = 0; w < 4; w++) { btHeld[c][w] &= keep[c][w]; btSent[c][w] &= keep[c][w]; }
}
static void sendStep(uint32_t wait) {
  btSend(wait);
  if (phoneAt && millis() - phoneAt > 2000) { phoneAt = 0; btDirty = true; }   // by now the phone has subscribed
  if (btDirty && btOn && (synthUp || phoneUp) && !uxQueueMessagesWaiting(outQ)) btRepair();
}
static void sendTask(void *) {
  bool was = false;
  for (;;) {
    sendStep(pdMS_TO_TICKS(50));
    bool up = btOn && (synthUp || phoneUp);
    if (was && !btOn) btSilence();               // linkStep waits 300 ms before it hangs up
    was = up;
  }
}

// ------------------------------------------------------------------ Bluetooth: find the synth and stay connected
class PhoneEvents : public BLEServerCallbacks {
  void onConnect(BLEServer *) override { phoneAt = millis() | 1; phoneUp = true; }
  void onDisconnect(BLEServer *) override { phoneUp = false; advertise = true; }
};
static void synthNotify(BLERemoteCharacteristic *, uint8_t *, size_t, bool) {} // what the synth sends is not needed

static void btBegin() {
  BLEDevice::init(OWN_NAME);
  BLESecurity sec; sec.setAuthenticationMode(true, false, true); sec.setCapability(ESP_IO_CAP_NONE); // pair without a code ...
  sec.setForceAuthentication(false);                                                                 // ... but only if the other side asks
  server = BLEDevice::createServer(); server->setCallbacks(new PhoneEvents);
  BLEService *s = server->createService(MIDI_SERVICE);
  ownChar = s->createCharacteristic(MIDI_CHAR, BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_WRITE_NR | BLECharacteristic::PROPERTY_NOTIFY);
  s->start();
  BLEAdvertising *a = BLEDevice::getAdvertising(); a->addServiceUUID(MIDI_SERVICE); a->setScanResponse(true);
  client = BLEDevice::createClient();
  advertise = true;
}
// 0 = not a candidate. Name first, then signal strength.
static int score(bool midi, String name, int rssi) {
  if (name == OWN_NAME) return 0;                // a second dongle
  name.toLowerCase(); String want = SYNTH_NAME; want.toLowerCase();
  if (want.length()) return name.indexOf(want) >= 0 ? 1000 + rssi : 0;
  bool fm1 = name.indexOf("fm-1") >= 0 || name.indexOf("fm1") >= 0 || name.indexOf("m-vave") >= 0;
  return fm1 ? 1000 + rssi : midi ? 500 + rssi : 0;
}
static bool synthConnect(BLEAdvertisedDevice &dev) {
  if (!client->connect(&dev)) return false;
  client->getServices();                         // read them anew: after a reconnect the old list may still be there
  BLERemoteService *s = client->getService(MIDI_SERVICE);
  BLERemoteCharacteristic *c = s ? s->getCharacteristic(MIDI_CHAR) : nullptr;
  if (!c) { client->disconnect(); return false; }
  if (c->canRead()) c->readValue();              // the BLE MIDI standard asks the central for this; it starts pairing if the synth wants it
  if (c->canNotify()) c->registerForNotify(synthNotify);
#if ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 3, 13)
  client->updateConnParams(6, 12, 0, 400);       // 7.5 to 15 ms between packets, 4 s until a dead link counts as lost
#endif
  xSemaphoreTake(linkMx, portMAX_DELAY); synthChar = c; btDirty = true; synthUp = true; xSemaphoreGive(linkMx);
  return true;
}
static void synthDrop() { xSemaphoreTake(linkMx, portMAX_DELAY); synthUp = false; synthChar = nullptr; xSemaphoreGive(linkMx); }

static void linkStep() {                         // in its own task: scanning and connecting block for seconds
  static bool ready, live;
  if (!btOn) {
    if (live) {
      live = false; vTaskDelay(pdMS_TO_TICKS(300)); // time for the note offs
      BLEDevice::getAdvertising()->stop();
      if (synthUp) { synthDrop(); client->disconnect(); }
      if (phoneUp) server->disconnect(server->getConnId());
    }
    vTaskDelay(pdMS_TO_TICKS(100)); return;
  }
  if (!ready) { btBegin(); ready = true; }
  if (!live) { live = true; advertise = !phoneUp; }
  if (advertise) { advertise = false; BLEDevice::startAdvertising(); }
  if (synthUp) { if (!client->isConnected()) { Serial.println("synth: Bluetooth link lost"); synthDrop(); } vTaskDelay(pdMS_TO_TICKS(200)); return; }
  BLEScan *scan = BLEDevice::getScan(); scan->setActiveScan(true); scan->setInterval(100); scan->setWindow(50);
  BLEScanResults *r = scan->start(3, false);
  static BLEAdvertisedDevice best; int top = 0;
  for (int i = 0; r && i < r->getCount(); i++) {
    BLEAdvertisedDevice d = r->getDevice(i); bool midi = d.isAdvertisingService(BLEUUID(MIDI_SERVICE)); int v = score(midi, d.getName(), d.getRSSI());
    if (midi || v) Serial.printf("found: %s \"%s\" %d dBm%s\n", d.getAddress().toString().c_str(), d.getName().c_str(), d.getRSSI(), midi ? ", MIDI" : "");
    if (v > top) { top = v; best = d; }
  }
  scan->clearResults();
  if (top && btOn) Serial.println(synthConnect(best) ? "synth: Bluetooth connected" : "synth: connection failed");
  vTaskDelay(pdMS_TO_TICKS(500));
}
static void linkTask(void *) { for (;;) linkStep(); }

// ------------------------------------------------------------------ button and LED
static bool ledState(uint32_t t, const led_in &s) {   // true = lit
  if (s.sinceToggle < 1500) return s.bt ? s.sinceToggle % 300 < 150 : s.sinceToggle < 1000; // just switched: 5 short = on, 1 long = off
  bool lit = s.carrier ? s.sinceNote >= 40 : s.signal && t % 200 < 100;                     // lit, dips with every note; fast flicker = not readable
  uint32_t p = t % 2000; bool mark = s.bt && (p < 60 || (!s.linked && p >= 200 && p < 260)); // every 2 s: one mark = linked, two = searching
  return lit != mark;
}
static bool longPress(uint32_t now, bool down) {      // true once, after 1 s
  static uint32_t from; static bool was, done;
  if (!down) { was = done = false; return false; }
  if (!was) { was = true; from = now; }
  if (done || now - from < 1000) return false;
  return done = true;
}

void setup() {
  pinMode(PIN_BOOT, INPUT_PULLUP); pinMode(PIN_LED, OUTPUT); digitalWrite(PIN_LED, HIGH);
  Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT
  Serial.setTxTimeoutMs(0);                           // never wait for a computer that is not there
#endif
  Serial1.begin(31250, SERIAL_8N1, -1, PIN_TX);
  prefs.begin("dongle"); btOn = prefs.getBool("bt", false);
  outQ = xQueueCreate(96, sizeof(dongle_msg_t)); linkMx = xSemaphoreCreateMutex();
  brx_init(&rx); front_init(&front, ADC_RATE);
  if (!adcBegin()) for (;;) { Serial.println("ADC did not start"); delay(1000); }
  xTaskCreate(rxTask, "rx", 4096, nullptr, 18, nullptr);     // above everything but the Bluetooth stack; under a tenth of the CPU
  xTaskCreate(sendTask, "send", 4096, nullptr, 5, nullptr);
  xTaskCreate(linkTask, "link", 8192, nullptr, 2, nullptr);
}

void loop() {
  static uint32_t notes, noteAt, toggleAt = (uint32_t)-5000, report;
  uint32_t now = millis();
  if (longPress(now, digitalRead(PIN_BOOT) == LOW)) { btOn = !btOn; toggleAt = now; prefs.putBool("bt", btOn); }
  if (rx.messages != notes) { notes = rx.messages; noteAt = now; }
  led_in s = { front_level(&front) > 25, rx.carrier, btOn, synthUp || phoneUp, now - noteAt, now - toggleAt };
  digitalWrite(PIN_LED, ledState(now, s) ? LOW : HIGH);
  if (now - report >= 2000) {
    report = now;
    Serial.printf("level %d  signal %s  messages %u  errors %u  ADC %u/s  Bluetooth %s%s%s\n", front_level(&front), rx.carrier ? "ok" : "none",
                  (unsigned)rx.messages, (unsigned)rx.errors, (unsigned)adcRate, btOn ? "on" : "off", synthUp ? ", synth" : "", phoneUp ? ", phone" : "");
  }
  delay(10);
}
