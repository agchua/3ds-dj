# 3DS to MIDI dongle and mixer with an ESP32-C3 SuperMini
A small box in the headphone line. The console's 3.5 mm cable and the audio of the M-VAVE FM-1 go in; both together on one headphone socket, MIDI for the FM-1 and Bluetooth MIDI come out. The player must be in the output mode "MIDI" (page OUTPUT): music on the left channel, MIDI as a data signal on the right one (how that works: [../README.md](../README.md)).

**State: not tried on hardware, and the sketch has not been compiled for the ESP32.** No ESP32 compiler is installed on the PC it was written on. What was checked, and what was not, is at the end.

```
            left  --+--[47]--> AUDIO tip  <--[47]-- tip  \
                    +--[47]--> AUDIO ring <--[47]-- ring  > FM-1 IN (from the FM-1's audio output)
                               all sleeves -------- ground
3DS IN ---- right --[1k]--||100nF--+-- GPIO3 
            ground --+             +--[10k]-- 3.3       3.3 ---[33]--- ring  \
                     |             +--[10k]-- G       GPIO4 ---[10]--- tip    > MIDI out (TRS Type A) --> FM-1 MIDI IN
                     +---- G ---------------------------------- G ---- sleeve/
USB-C: power only
```

## Parts (search words for Shopee; prices and stock not checked)
| Qty | Part | Search words | Note |
|---|---|---|---|
| 1 | ESP32-C3 SuperMini, 22.5 x 18 mm, USB-C | `ESP32-C3 Super Mini` | without soldered pins if possible |
| 4 | 3.5 mm stereo panel jack PJ-392, with nut | `PJ-392 3.5mm stereo jack panel mount` | 8 x 8 x 16 mm, 3 solder lugs, needs no circuit board ([listing with sizes](https://www.tinytronics.nl/en/cables-and-connectors/connectors/audio/audio-jack-3.5mm-female-mount-pj-392)). Not PJ-320A: that one has pins for a circuit board. |
| 4 | resistor 47 ohm, 1/4 W | `resistor 47 ohm 1/4W` | yellow violet black; the mixer |
| 1 | resistor 1 k, 1/4 W | `resistor 1k 1/4W` | brown black red |
| 2 | resistor 10 k, 1/4 W | `resistor 10k 1/4W` | brown black orange |
| 1 | resistor 10 ohm, 1/4 W | `resistor 10 ohm 1/4W` | brown black black |
| 1 | resistor 33 ohm, 1/2 W | `resistor 33 ohm 1/2W` | orange orange black; or two 68 ohm 1/4 W in parallel |
| 1 | ceramic capacitor 100 nF | `104 ceramic capacitor 50V` | marked 104, either way round |
| 3 | 3.5 mm stereo cable, plug to plug | `3.5mm aux cable male to male stereo` | console to dongle, FM-1 audio to dongle, dongle to FM-1 MIDI IN; must have 3 contacts |
| 1 | countersunk screw M2 x 10 | `M2x10 countersunk screw` | closes the printed case from below |
| 1 | USB-C cable and power bank or phone charger | | see "Power" |

A resistor assortment covers all six values. The printed case is in `case/`. It has a light window for the blue LED only; the red power LED has no window and shows at most faintly through a light-coloured lid. Clones differ, so measure your board and jacks before printing.

## Wiring
All four board pins that are used lie next to each other: **G, 3.3, 4, 3**. Go by the printed names, not by position. On a 3.5 mm plug: tip = left, ring = right, sleeve = ground. Find the lugs of a jack with a multimeter and a plugged-in cable before soldering.

| From | Through | To |
|---|---|---|
| 3DS IN **tip** (left, music) | 47 ohm | AUDIO **tip** |
| 3DS IN **tip** | another 47 ohm | AUDIO **ring** |
| FM-1 IN **tip** | 47 ohm | AUDIO **tip** |
| FM-1 IN **ring** | 47 ohm | AUDIO **ring** |
| 3DS IN **ring** (right, data) | 1 k, then 100 nF in series | board pin **3** (GPIO3) |
| board **3.3** | 10 k | board pin **3** |
| board **G** | 10 k | board pin **3** |
| board **3.3** | 33 ohm | MIDI **ring** (DIN pin 4) |
| board pin **4** (GPIO4) | 10 ohm | MIDI **tip** (DIN pin 5) |
| 3DS IN **sleeve**, FM-1 IN **sleeve**, AUDIO **sleeve**, MIDI **sleeve** | wire | board **G** |

- Nothing goes to **5V**. The blue LED (GPIO8) and the BOOT button (GPIO9) are already on the board.
- The capacitor blocks DC, the two 10 k hold the input at half of 3.3 V, the 1 k limits the current.
- The MIDI output works as a current loop: about 7 mA flow from 3.3 through the ring, the synth and the tip into GPIO4, where 5 mA are required. 33 and 10 ohm are the values for 3.3 V in the [MIDI electrical specification CA-033](https://midi.org/wp-content/uploads/wpforo/default_attachments/1709416667-ca33-MIDI-10-Electrical-Specification-Update.pdf).
- GPIO2, 8 and 9 decide how the C3 starts. GPIO3 and GPIO4 have no such role. Leave GPIO2 free, and do not hold BOOT while plugging in the power unless you want to load a sketch.

Before the first use, without power: no short between 3.3 and G (the meter must not show 0 ohm), no connection between AUDIO tip and board pin 3, about 47 ohm from 3DS IN tip to AUDIO tip and to AUDIO ring, about 94 ohm between AUDIO tip and AUDIO ring (with nothing plugged in).

## Load the sketch (Arduino IDE 2)
1. File > Preferences > Additional boards manager URLs: `https://espressif.github.io/arduino-esp32/package_esp32_index.json`
2. Boards Manager: "esp32 by Espressif Systems", choose version **3.3.13**. Version 4.x has a reworked Bluetooth library; the sketch stops there with a message. No other library is needed.
3. Open `bridge/esp32c3/dongle/dongle.ino`. The other four files in that folder belong to it and appear as tabs.
4. Tools > Board > esp32 > **Nologo ESP32C3 Super Mini** (or "ESP32C3 Dev Module"). Tools > **USB CDC On Boot: Enabled**. Choose the port.
5. Upload. If the port does not appear or the upload fails: hold BOOT, press and release RST, let go of BOOT, upload again, then press RST.
6. Serial Monitor: every 2 s a line such as `level 300  signal ok  messages 12  errors 0  ADC 83333/s  Bluetooth off`.

## Use
1. 3DS to 3DS IN, the FM-1's audio output to FM-1 IN, speakers or headphones to AUDIO, MIDI to the FM-1's MIDI IN, USB-C to power. Volume of the console at least half.
2. Player: page OUTPUT, choose "MIDI". Page FM-1, LINK: channels, firmware, FM PART PLAYS IT. Page MIDI: channels of the other parts; "OUTSIDE ONLY" silences the player's own voice.
3. FM-1: GLO button. Page 1: knob 1 = Note Channel (same as the part), knob 2 = Effect Channel (a different one). Page 2: knob 2 = Globe Save.

4. Clock: switch SYNC on at the FM-1, ARP page 2 (knob 4) and SEQ page 3 (knob 2). What else it understands: [FM1-FACTS.md](../FM1-FACTS.md).

### The mixer
Four resistors, no chip and no power, so it works with the USB cable unplugged and adds no delay. Balance: the player with its MASTER fader (leave the console's slider up, the data needs it), the FM-1 with its own volume knob. The FM-1 stays stereo; the player is mono in this mode because the data uses the other side.

| On AUDIO | Loss with both devices connected (calculated, `test/mixer.py`) |
|---|---|
| 16 ohm earphones | 14 dB |
| 32 ohm headphones | 11 dB |
| 64 ohm headphones | 9 dB |
| speakers or mixer with line input | 6 dB |

- That is clearly quieter than a direct connection. If it is too quiet on headphones, put any small headphone amplifier on AUDIO; use headphones of 32 ohm or more.
- Run the FM-1 on its battery. If it and the dongle hang on the same charger, a ground loop can hum.
- The FM-1's speaker goes silent while its audio output is plugged in.

**Never plug headphones straight into the console in this mode:** the right side carries the data as a loud buzz. 

**Use a stereo plug (3 contacts) on AUDIO.** A mono plug (2 contacts) silences one side of the FM-1; the resistors protect both devices. Use a stereo cable for MIDI, and plug it in at both ends before the dongle gets power: while a plug slides in, its tip can touch ground.

### LED (blue)
| LED | Meaning |
|---|---|
| dark | no signal: wrong output mode, cable, or volume at zero (the red LED shows power) |
| fast flicker | a signal, but not readable: turn the volume up, check the plug and the output mode |
| steady, short dip with each note | good |
| every 2 s one short blink against the rest | Bluetooth on and connected |
| every 2 s two short blinks | Bluetooth on, searching |
| after holding BOOT: 5 short / 1 long | Bluetooth now on / off |

### Bluetooth
Hold BOOT for 1 s to switch it on or off. It starts switched off and remembers the setting.

- **Role.** The FM-1 is most likely a BLE MIDI *peripheral*: it waits for a phone or computer and does not look for devices itself. M-VAVE does not state the role. The evidence: the [manual](https://m.media-amazon.com/images/I/A1WOydif9HL.pdf) describes the connection to iOS, Android, Mac and Windows, which normally connect to peripherals, and [an issue in the Skiff firmware project](https://github.com/illuminus5/skiff/issues/128) says that the FM-1 currently acts as a peripheral (without saying which firmware is meant). Therefore the dongle is the *central*: it searches for the synth and connects.
- The dongle also shows itself as the peripheral "3DS-DJ MIDI", for a phone, a computer, or an FM-1 with one of the unofficial firmwares that have a host mode.
- FM-1: hold HOME until its Bluetooth LED blinks; solid = connected. Disconnect your phone from it first.
- It prefers a device with "FM-1", "FM1" or "M-VAVE" in its name, otherwise the strongest one that offers BLE MIDI. The FM-1's original Bluetooth name is not published. If the dongle picks the wrong device, look at the names in the Serial Monitor and put yours into `SYNTH_NAME` at the top of the sketch.
- **Use cable or Bluetooth for the same synth, not both.** The FM-1 listens to both at once and would play every note twice.
- If the link breaks or the radio gets stuck, notes may keep sounding on the synth for that time. As soon as data gets through again, the dongle sends a note off for every note that should be silent.
- The cable is faster. Bluetooth sends in steps of 7.5 to 15 ms if the FM-1 agrees, else 20 to 40 ms, so clock over the air is less even.

### When the console's cable is pulled out
After 20 ms without a readable signal the dongle sends a note off for every sounding note, "all notes off" (CC 123) and Stop, on the cable and over Bluetooth. If the dongle itself loses power, or the MIDI cable is pulled out, it cannot send anything: switch the FM-1 off and on if a note hangs.

### Power
The dongle needs its own supply. The 3DS has no USB or other power output, and neither its headphone jack nor the FM-1 can feed the board. Many power banks switch off when a device draws as little as this one. If the LED goes out after half a minute, use a phone charger or a power bank with a low-current mode.

## Why the ADC and not RMT or edge interrupts
- **Level.** A headphone signal is a few tenths of a volt. A digital input of the C3 is only guaranteed with a swing from 0.8 V to 2.5 V.
- **Bluetooth.** The C3 has one core. An interrupt per edge would run 16000 times a second and be late whenever the radio is busy; more than about 30 us late means a wrong bit. The ADC takes 83333 samples a second by itself and stores them through DMA, so the CPU may be 4 ms late without moving an edge.
- **Delay.** RMT would also time edges in hardware, but its driver hands over 24 pairs of edges at a time and one block late: up to about 12 ms. ADC blocks are 1 ms.
- 83333 samples are 5 per half bit. `front.c` finds the moment of each edge between two samples. It also measures the real sample rate against the crystal and corrects for it.

## Checked and not checked
Run it again with `python bridge/esp32c3/test/run.py`. `python bridge/esp32c3/test/mixer.py` calculates the mixer. The first one compiles the sketch with a stand-in for the Arduino core on the PC and feeds it the real encoder (`core/midi.c`) through a simulated headphone output, capacitor and ADC. It also reports when `dongle/decode.c` or `decode.h` differs from the original in `bridge/`; then copy the file again.

| Checked in the simulation | Result |
|---|---|
| 36 channels: full scale 0.1 to 1.1 V peak at the jack, output filter 12 to 16 kHz, clock error up to 1 %, both polarities, noise 8 ADC steps | 798 notes, no error |
| Lowest full-scale level without errors at noise of 4 / 8 / 16 / 32 ADC steps (1 step is about 0.7 mV) | 26 / 54 / 92 / 162 mV peak |
| ADC really running at 76000 instead of 83333 per second | measured, signal decoded |
| Console cable pulled out with a note sounding: silent, or 0.02 / 0.3 / 1.5 V of mains hum on the open cable; ADC stops | notes end, no false notes |
| Bluetooth in normal use | cable and air identical, no malformed packet |
| FM-1 controls: voice, effects, bend, pedal, voice parameters | the same on cable and air; pedal and bend go back to rest when the cable or the link is lost |
| Mixer, every load and plug, 1.5 V from both devices | hottest resistor 48 mW, 3DS sees at least 23 ohm and FM-1 47 ohm even if AUDIO is shorted |
| 2 s radio stall, radio buffers full for 1.5 s, note released while the link was lost, 60 note offs at once, switching off | no hanging note |

- The calls were compared with the headers of Arduino core 3.3.13 (Bluetooth, serial port) and ESP-IDF 5.5 (ADC), read online as summaries. A type or include error can still show up in the first real compile.
- **Not checked:** compiling and linking for the C3, program size, task and memory limits, the real Bluetooth stack, the C3's ADC noise with the radio on, the console's output voltage (not published), the loudness and noise of the mixer, the printed case, the FM-1.
- First things to look at on the real board: `level` in the Serial Monitor (above 50 is comfortable), `errors` staying at 0 with Bluetooth on, `ADC` close to 83333.
