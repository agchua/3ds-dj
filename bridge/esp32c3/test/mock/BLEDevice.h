// One imaginary synth (a BLE MIDI peripheral) in range, and optionally a phone that connects to us.
#pragma once
#include "Arduino.h"
struct mock_ble { bool synth_in_range, synth_up, scanning, adv, phone_sub, no_rsp; int fail, scans, connects; const char *name; bool uuid; void (*packet)(const uint8_t *, int, bool phone); };
extern mock_ble mb;
typedef enum { ESP_IO_CAP_NONE = 3 } esp_ble_io_cap_t;
struct BLEUUID { const char *u; BLEUUID(const char *c = "") : u(c) {} };
struct BLEAddress { String toString() { return String("aa:bb:cc:dd:ee:ff"); } };
struct BLERemoteCharacteristic; typedef void (*notify_callback)(BLERemoteCharacteristic *, uint8_t *, size_t, bool);
struct BLERemoteCharacteristic { bool canRead() { return true; } bool canNotify() { return true; } bool canWriteNoResponse() { return mb.no_rsp; } String readValue() { return String(); } void registerForNotify(notify_callback, bool = true, bool = true) {}
  bool writeValue(uint8_t *d, size_t n, bool = false) { if (mb.fail) { mb.fail--; return false; } if (!mb.synth_up) return false; mb.packet(d, (int)n, false); return true; } };
struct BLERemoteService { BLERemoteCharacteristic c; BLERemoteCharacteristic *getCharacteristic(const char *u) { return strcmp(u, "7772e5db-3868-4112-a1a9-f2669d106bf3") ? nullptr : &c; } };
struct BLEAdvertisedDevice { int k = 0; BLEAddress getAddress() { return BLEAddress(); } String getName() { return String(k ? "Headset" : mb.name); } int getRSSI() { return k ? -30 : -60; } bool isAdvertisingService(BLEUUID) { return !k && mb.uuid; } };
struct BLEClient { BLERemoteService s; bool connect(BLEAdvertisedDevice *d) { mb.connects++; return mb.synth_up = mb.synth_in_range && !d->k; } void *getServices() { return nullptr; } BLERemoteService *getService(const char *u) { return strcmp(u, "03b80e5a-ede8-4b33-a751-6ce34ec4c700") ? nullptr : &s; }
  int disconnect(uint8_t = 0x13) { mb.synth_up = false; return 0; } bool isConnected() { return mb.synth_up; } bool updateConnParams(uint16_t, uint16_t, uint16_t, uint16_t) { return true; } };
struct BLEScanResults { int getCount() { return mb.synth_in_range ? 2 : 1; } BLEAdvertisedDevice getDevice(uint32_t i) { BLEAdvertisedDevice d; d.k = i == 0; return d; } };
struct BLEScan { BLEScanResults r; void setActiveScan(bool) {} void setInterval(uint16_t) {} void setWindow(uint16_t) {} BLEScanResults *start(uint32_t, bool = false) { mb.scans++; return &r; } void clearResults() {} };
struct BLECharacteristic { static const uint32_t PROPERTY_READ = 2, PROPERTY_WRITE_NR = 4, PROPERTY_NOTIFY = 16; uint8_t v[32]; int n; void setValue(uint8_t *d, size_t k) { memcpy(v, d, k); n = (int)k; } void notify(bool = true) { if (mb.phone_sub) mb.packet(v, n, true); } };
struct BLEService { BLECharacteristic c; BLECharacteristic *createCharacteristic(const char *, uint32_t) { return &c; } bool start() { return true; } };
struct BLEServer; struct BLEServerCallbacks { virtual void onConnect(BLEServer *) {} virtual void onDisconnect(BLEServer *) {} };
struct BLEServer { BLEServerCallbacks *cb; BLEService s; void setCallbacks(BLEServerCallbacks *c) { cb = c; } BLEService *createService(const char *) { return &s; } uint16_t getConnId() { return 0; } int disconnect(uint16_t, uint8_t = 0x13) { cb->onDisconnect(this); return 0; } };
struct BLEAdvertising { void addServiceUUID(const char *) {} void setScanResponse(bool) {} bool stop() { mb.adv = false; return true; } };
struct BLESecurity { static void setAuthenticationMode(bool, bool, bool) {} static void setCapability(uint8_t) {} static void setForceAuthentication(bool) {} };
struct BLEDevice { static void init(String) {} static BLEServer *createServer(); static BLEClient *createClient(); static BLEScan *getScan(); static BLEAdvertising *getAdvertising(); static void startAdvertising() { mb.adv = true; } };
