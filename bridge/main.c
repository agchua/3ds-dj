// Data signal from the console's right headphone channel (GP26) to a MIDI output (GP0). For Raspberry Pi Pico and Pico 2.
// The ADC measures the signal instead of a digital input: it needs a tenth of the level, no exact bias, and on the Pico 2 the
// digital input buffer must stay off (erratum RP2350-E9: an undriven pin with its input enabled can hold itself at about 2.2 V).
#include "pico/stdlib.h"
#include "hardware/adc.h"
#include "hardware/dma.h"
#include "hardware/uart.h"
#include "hardware/watchdog.h"
#include "decode.h"

#define PIN_TX 0               // UART0, through 10 ohm to the tip of the MIDI jack
#define PIN_IN 26              // ADC0
#define PIN_LED PICO_DEFAULT_LED_PIN
#define HALFN 1024             // samples per half of the ring: 4 ms
static uint16_t ring[2 * HALFN] __attribute__((aligned(4 * HALFN)));
static brx_t rx;
static int ch[2];

static void capture_start(void) { // two DMA channels take turns, each fills one half and starts the other; no interrupts
  adc_init(); adc_gpio_init(PIN_IN); adc_select_input(PIN_IN - 26);
  adc_fifo_setup(true, true, 1, false, false); adc_set_clkdiv(48000000 / BRX_RATE - 1);
  ch[0] = dma_claim_unused_channel(true); ch[1] = dma_claim_unused_channel(true);
  for (int i = 0; i < 2; i++) {
    dma_channel_config c = dma_channel_get_default_config((uint)ch[i]);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_16); channel_config_set_read_increment(&c, false); channel_config_set_write_increment(&c, true);
    channel_config_set_dreq(&c, DREQ_ADC); channel_config_set_chain_to(&c, (uint)ch[1 - i]);
    channel_config_set_ring(&c, true, 11);   // the write address wraps inside its own 2048 bytes
    dma_channel_configure((uint)ch[i], &c, ring + i * HALFN, &adc_hw->fifo, HALFN, false);
  }
  dma_channel_start((uint)ch[0]); adc_run(true);
}
static uint32_t capture_pos(uint32_t old) { // index of the next sample to be written
  for (int i = 0; i < 2; i++) if (dma_channel_is_busy((uint)ch[i])) // from the count, not the address: that wraps at the end of each half
    return ((uint32_t)(i + 1) * HALFN - (dma_hw->ch[ch[i]].transfer_count & 0xFFFF)) % (2 * HALFN);
  return old;                                // in the middle of the change: ask again
}

int main(void) {
  gpio_init(PIN_LED); gpio_set_dir(PIN_LED, true); gpio_put(PIN_LED, true);
  uart_init(uart0, 31250); uart_set_format(uart0, 8, 1, UART_PARITY_NONE); uart_set_fifo_enabled(uart0, false);
  gpio_set_function(PIN_TX, GPIO_FUNC_UART); gpio_set_drive_strength(PIN_TX, GPIO_DRIVE_STRENGTH_12MA);
  brx_init(&rx); capture_start(); watchdog_enable(500, true);
  uint32_t r = 0, seen = 0, errors = 0, flash = 0, flicker = 0;
  for (;;) {
    watchdog_update();
    uint32_t w = capture_pos(r);
    while (r != w) {
      uint32_t n = (w > r ? w : 2 * HALFN) - r; if (n > 16) n = 16; // small bites, so that the UART is served in between
      brx_adc(&rx, ring + r, (int)n); r = (r + n) % (2 * HALFN);
      // one byte at a time: a clock never waits behind more than the byte that is on the wire
      if (!(uart_get_hw(uart0)->fr & UART_UARTFR_BUSY_BITS)) { int b = brx_get(&rx); if (b >= 0) uart_get_hw(uart0)->dr = (uint32_t)b; }
    }
    // LED: a short blink every 2 s = power, no signal; dim = signal; bright flash = MIDI message; flicker = bad signal
    uint32_t ms = to_ms_since_boot(get_absolute_time());
    if (rx.messages != seen) { seen = rx.messages; flash = ms + 40; }
    if (rx.errors != errors) { errors = rx.errors; flicker = ms + 300; }
    bool on = (int32_t)(flicker - ms) > 0 ? ms / 30 & 1 : (int32_t)(flash - ms) > 0 ? true : rx.carrier ? (time_us_32() & 1023) < 60 : ms % 2000 < 40;
    gpio_put(PIN_LED, on);
  }
}
