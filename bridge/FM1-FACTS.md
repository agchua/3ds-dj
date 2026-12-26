# M-VAVE FM-1: what it understands
Read 2026-12-26. Nothing here was measured on an FM-1.

| Source | What it is |
|---|---|
| [manual](https://m.media-amazon.com/images/I/A1WOydif9HL.pdf) | printed manual, English pages |
| [MIDI list](https://yms-file-store.oss-cn-hongkong.aliyuncs.com/software/releaseNote/firmware/FM-1%20MIDI%20EN.docx) | the maker's own table, 31 July 2026, for firmware 15 |
| [release notes](https://yms-file-store.oss-cn-hongkong.aliyuncs.com/software/releaseNote/firmware/FM-1.txt) | the maker's, up to firmware 16 (21 October 2026) |
| [guide on boog.ie](https://www.boog.ie/guides/fm-1/effects) | a user's guide; confirms the order of the effect controllers in firmware 16 |

## Sockets
- MIDI IN: 3.5 mm, 31250 baud, TRS Type A according to a [reviewer](https://synthanatomy.com/2026/07/m-vave-fm-1-review-low-budget-pocket-fm-ynthesizer-with-iconic-sounds.html); a [community firmware project](https://github.com/aroum/fm1-custom-fw) says it is isolated by an optocoupler. No MIDI output and no audio input.
- Audio output: 3.5 mm stereo. The speaker goes silent when a plug is in. Sound is the same on both sides up to firmware 15; firmware 16 has a pan setting per part.
- USB, Bluetooth and the 3.5 mm socket receive at the same time. Battery 2000 mAh.

## Messages
| Message | Firmware 15 | Firmware 16 |
|---|---|---|
| Notes | note channel, 12 voices | 8 parts with a channel each, 20 voices |
| Program Change 0 to 127 | voice A01 to D32 | same |
| Pitch bend, channel pressure | yes; bend range in GLO page 1, knobs 3 and 4 | same, range per part |
| CC 1 mod wheel, CC 64 pedal | yes; CC 1 on the effect channel changes the filter type instead | yes |
| CC 7 volume, CC 11 expression | - | yes |
| Effects, on the effect channel | CC 0 to 23 | **CC 70 to 93**, same order; 0 to 23 no longer work |
| F8 clock, FA and FB start, FC stop | yes; FB starts from step 0 as well | same |
| `F0 43 10 pp qq vv F7` | one voice parameter, number pp x 128 + qq, 0 to 155 (134 algorithm, 135 feedback, 137 LFO speed) | same |

Effects, four controllers each, starting at 0 (firmware 15) or 70 (firmware 16). Switch: 0 = off. All others 0 to 100 unless noted.

| Effect | 1st | 2nd | 3rd | 4th |
|---|---|---|---|---|
| Filter | switch | type 0 to 2: low, band, high pass | cutoff 0 to 107 | Q 0 to 10 |
| Reverb | switch | type 0 to 2: room, hall, plate | decay | mix |
| Delay | switch | decay | rate | mix |
| Distortion | switch | gain | tone | level |
| Chorus | switch | speed | depth | mix |
| Phaser | switch | speed | depth | mix |

## Settings on the FM-1
- GLO page 1: knob 1 note channel (factory: all), knob 2 effect channel (factory: 2). Page 2, knob 2: Globe Save.
- To follow the clock, switch SYNC on: ARP page 2, knob 4; SEQ page 3, knob 2.
- Bluetooth: hold HOME. Its name and its role are not published.

## What DJ3 does with it
Page SETTINGS > FM-1 sends all of the above except channel pressure. The effect channel must differ from the note channel. The FM-1 cannot answer over this cable, so the page shows what was sent last.
