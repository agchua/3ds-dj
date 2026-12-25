// Just enough of the Arduino ESP32 core 3.3.13 to run dongle.ino on a PC. Signatures copied from the headers of that version (see ../README.md).
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#define CONFIG_IDF_TARGET_ESP32C3 1
#define CONFIG_NIMBLE_ENABLED 1
#define ARDUINO_USB_CDC_ON_BOOT 1
#define ESP_ARDUINO_VERSION_VAL(a, b, c) ((a) << 16 | (b) << 8 | (c))
#define ESP_ARDUINO_VERSION ESP_ARDUINO_VERSION_VAL(3, 3, 13)
enum { LOW, HIGH, INPUT, OUTPUT = 3, INPUT_PULLUP = 5 };
#define SERIAL_8N1 0x800001c
struct String { char s[64]; String(const char *c = "") { snprintf(s, sizeof s, "%s", c); } bool operator==(const char *c) const { return !strcmp(s, c); } unsigned length() const { return (unsigned)strlen(s); } const char *c_str() const { return s; }
  void toLowerCase() { for (char *p = s; *p; p++) *p = (char)tolower(*p); } int indexOf(const String &o) const { const char *p = strstr(s, o.s); return p ? (int)(p - s) : -1; } };
unsigned long millis(); unsigned long micros(); void delay(uint32_t);
void pinMode(uint8_t, uint8_t); void digitalWrite(uint8_t, uint8_t); int digitalRead(uint8_t);
struct HWCDC { void begin(unsigned long = 0) {} void setTxTimeoutMs(uint32_t) {} size_t println(const char *); size_t printf(const char *, ...) __attribute__((format(printf, 2, 3))); };
struct HardwareSerial { void begin(unsigned long baud, uint32_t config, int8_t rx, int8_t tx); size_t write(uint8_t); };
extern HWCDC Serial; extern HardwareSerial Serial1;
// FreeRTOS
typedef struct mock_queue *QueueHandle_t; typedef void *SemaphoreHandle_t, *TaskHandle_t; typedef uint32_t TickType_t; typedef int BaseType_t; typedef unsigned UBaseType_t; typedef void (*TaskFunction_t)(void *);
#define pdTRUE 1
#define pdMS_TO_TICKS(x) ((TickType_t)(x))
#define portMAX_DELAY 0xFFFFFFFFu
QueueHandle_t xQueueCreate(UBaseType_t, UBaseType_t); BaseType_t xQueueSend(QueueHandle_t, const void *, TickType_t); BaseType_t xQueueReceive(QueueHandle_t, void *, TickType_t); UBaseType_t uxQueueSpacesAvailable(QueueHandle_t), uxQueueMessagesWaiting(QueueHandle_t);
SemaphoreHandle_t xSemaphoreCreateMutex(); BaseType_t xSemaphoreTake(SemaphoreHandle_t, TickType_t); BaseType_t xSemaphoreGive(SemaphoreHandle_t);
void vTaskDelay(TickType_t); BaseType_t xTaskCreate(TaskFunction_t, const char *, uint32_t, void *, UBaseType_t, TaskHandle_t *);
