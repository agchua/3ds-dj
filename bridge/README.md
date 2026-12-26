# MIDI cable for the console
The Nintendo 3DS has no MIDI output. In the output mode "MIDI cable" the player puts the music (mono) on the left headphone channel and a data signal on the right one. A Raspberry Pi Pico or Pico 2 turns that signal into normal MIDI (31250 baud) for the M-VAVE FM-1 or any other synth with a MIDI input.

State: the decoder is tested on a PC against a simulated headphone output (`tests/test_midi.c`), and the firmware compiles for both boards. **It has not run on a real Pico, console or FM-1 yet.**

## Parts
Pico or Pico 2 with USB power; resistors 1 k, 2 x 10 k, 10 ohm (0.25 W), 33 ohm (0.5 W, or two 68 ohm 0.25 W in parallel); ceramic capacitor 100 nF ("104"); one 3.5 mm stereo jack for the MIDI output; a cable "3.5 mm stereo plug to two RCA (or two mono) plugs" with matching sockets; a stereo 3.5 mm cable (three contacts on both plugs) to the synth.

## Wiring
Plug of the console: tip = left, ring = right, sleeve = ground.

| From | Through | To |
|---|---|---|
| Console left (white RCA) | | speakers or mixer |
| Console right (red RCA), centre | 1 k, then 100 nF in series | Pico GP26 (pin 31) |
| Pico 3V3 OUT (pin 36) | 10 k | GP26 (pin 31) |
| Pico AGND (pin 33) | 10 k | GP26 (pin 31) |
| Console right (red RCA), shield | | Pico AGND (pin 33) |
| Pico 3V3 OUT (pin 36) | 33 ohm | MIDI jack **ring** (= DIN pin 4) |
| Pico GP0 (pin 1) | 10 ohm | MIDI jack **tip** (= DIN pin 5) |
| Pico GND (pin 3) | | MIDI jack **sleeve** (= DIN pin 2) |

```
right --[1k]--||100nF--+-- GP26        3V3 --[33]-- ring  \
                       +--[10k]-- 3V3  GP0 --[10]-- tip    > TRS Type A --> synth MIDI IN
ground -- AGND         +--[10k]-- AGND GND -------- sleeve/
```
- The two 10 k resistors hold the input at half of 3.3 V. The 1 k limits the current if the signal is ever too large.
- An ordinary Y splitter (two stereo sockets) also works, but both branches then carry both channels: connect only the tip and sleeve on the speaker branch, otherwise the right speaker plays the data, a loud 4 to 8 kHz buzz. The same happens on the console's own speakers when nothing is plugged in.
- Resistor values at 3.3 V: 33 ohm to the supply, 10 ohm to the transmitter, from the MIDI 1.0 Electrical Specification Update, figure 1 ([PDF](https://midi.org/wp-content/uploads/wpforo/default_attachments/1709416667-ca33-MIDI-10-Electrical-Specification-Update.pdf)). Tip = pin 5, ring = pin 4, sleeve = pin 2 is TRS Type A ([Hackaday on the MIDI Association's TRS document](https://hackaday.com/2018/08/23/midi-association-releases-spec-for-trs-jacks)).
- Current: about 7 mA through the synth's input, which the Pico's pin sinks easily. With a shorted cable the 33 ohm resistor carries up to 0.11 A and 0.38 W (hence 0.5 W). Do not use a mono plug on the MIDI side: it shorts the ring to ground all the time. The console's output only sees 1 k and a capacitor, so no direct current can flow into it.
- The MIDI specification wants the synth's input isolated from its ground. The FM-1's is, according to a [community firmware project](https://github.com/aroum/fm1-custom-fw); the maker does not say. If the speakers hum when everything is connected, run the Pico from a separate USB charger or power bank.
- A synth with a 5-pin DIN input needs a Type A adapter, or a DIN socket wired to pins 4, 5 and 2 as in the table.

## Load the firmware
Hold BOOTSEL while plugging the Pico in, then copy `out/midi-bridge-pico.uf2` (Pico) or `out/midi-bridge-pico2.uf2` (Pico 2) to the drive that appears.
On a Pico W or Pico 2 W the signal path uses the same pins, but the LED stays dark (it hangs on the radio chip there); this is not tested.
To build: `python tools/cc.py --run python bridge/build.py`.

## Volume
Set the console's volume slider to at least half. The LED on the Pico tells the rest:

| LED | Meaning |
|---|---|
| short blink every 2 s | power, but no signal: wrong output mode, cable, or volume too low |
| dim, steady | signal is good |
| bright flash | a note or another message |
| fast flicker | errors: turn the volume up, check the plug |

In the simulation the bridge works without errors when a full-scale sample gives at least 36 mV peak at the jack with 2 mV of noise, and 136 mV with 8 mV of noise and 20 mV of mains hum. The console's real output voltage is not published. If full volume gives 0.5 V peak (an assumption), these are 7 % and 27 % of full volume. A digital input would need 0.27 to 0.75 V, which is why the bridge uses the ADC.

## Set up the FM-1
1. Player: SETTINGS, OUTPUT, "MIDI". Then page FM-1, LINK: channels, firmware 15 or 16, and FM PART PLAYS IT. Page MIDI has the channels of the other parts.
2. FM-1: press GLO. Page 1: knob 1 = Note Channel, knob 2 = Effect Channel. Page 2: knob 2 = Globe Save. (Manual, "GLO".)
3. Give the player's part the FM-1's note channel. Keep that channel different from the Effect Channel.

All it understands, with the controller numbers and their sources: [FM1-FACTS.md](FM1-FACTS.md). In short:

| Topic | Finding | Source |
|---|---|---|
| Jack | 3.5 mm MIDI IN, 31250 baud, active together with USB and Bluetooth | [manual](https://m.media-amazon.com/images/I/A1WOydif9HL.pdf) |
| Type A | not in the manual; a user tried both and only Type A worked; the reviewer says the same | [Elektronauts p. 7](https://www.elektronauts.com/t/m-vave-fm-1/252170?page=7), [review](https://synthanatomy.com/2026/07/m-vave-fm-1-review-low-budget-pocket-fm-ynthesizer-with-iconic-sounds.html) |
| Channel | note and effect channel 1 to 16 in GLO; factory setting said to be "all" for notes and 2 for effects | manual; [CC table posted by a user](https://www.elektronauts.com/uploads/short-url/o7Nia8uVqLoYuZpjD9Sw9MIc4kE.pdf) |
| Notes | note on/off with velocity (velocity since firmware 15), 12 voices; firmware 16: 20 voices, 8 parts, each with its own channel, so several parts of the player can use it at once | manual; [firmware 15 and 16](https://synthanatomy.com/2026/10/m-vave-fm-1-a-budget-friendly-dx-7-style-desktop-fm-polysynth.html) |
| Clock | not in the manual, but in the maker's MIDI list: F8 (follows the tempo), FA (start from step 0), FB (same as start, no resume), FC (stop). SYNC must be switched on in ARP and SEQ | [MIDI list](FM1-FACTS.md) |
| Controllers | CC 1, CC 64 and the effects: CC 0 to 23 up to firmware 15, CC 70 to 93 from firmware 16, which adds CC 7 and CC 11 | [MIDI list, release notes](FM1-FACTS.md) |

Not documented: whether clock works in firmware before 15, and a reaction to CC 123 "all notes off". The player therefore never relies on CC 123 alone: it also sends every note off.

Because Continue starts the FM-1's sequencer from step 0, the player always starts it on a bar line, so 16-step patterns stay in time.

## How it works
- Biphase-mark code, 8182 bit/s, 11 cells per byte: 744 bytes per second, 1.34 ms per byte. Idle is a constant 8 kHz tone. Only the time between level changes counts, so polarity and volume do not matter.
- Measured in the simulation: a note arrives after 4.5 to 9.1 ms (5 ms on average), chords add 2.7 ms per note. Clocks come 1.8 ms late with 0.07 ms jitter; the first clock after a start is up to 4.5 ms late. The MIDI wire itself adds 0.3 ms per byte.
- Controllers, voice number, pitch bend and single voice parameters wait until no note is due, at most 80 a second, newest value first. In the simulation 30 settings at once arrive in 0.4 s, and with two faders in motion notes come 5.9 ms late on average, 10 ms at worst. All but the voice number are sent twice.
- Only complete messages are passed on. After a line error the rest of the message is dropped, and every note off is sent a second time, about 40 to 90 ms later when the line is free.
- If the signal is gone for 20 ms (cable out, player closed, other output mode), the bridge releases all sounding notes and sends Stop. When the signal returns, the synth starts again at the next bar line.
- Two private bytes on the line, never passed on: 0xFD just before every bar line, 0xF9 once a beat while the sequencer stands still. With them the bridge adds clocks that a crackle swallowed, repeats a lost Start or Stop, and starts a synth that was plugged in late. So the synth is back in step at the next bar line.
- `decode.c` has no hardware in it; the PC test and the firmware compile the same file.
