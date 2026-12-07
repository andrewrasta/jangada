# Jangada on the M-VAVE SMK-37 (Pro, Elite, MKE)

*Ported to the M-Vave SMK-37 by andrii.tsyhanok (ra5ta).*

Jangada runs on the **M-VAVE SMK-37 Pro**, **SMK-37 Elite**, and **MKE** (all three share the JieLi AC7911B SoC, 1.54" 240×240 ST7789 LCD, ES8388 codec, and 37-key + 16-pad + 8-encoder + 4-fader + pitch/mod wheel control surface). The FM-1 build (`./build.sh`) is unchanged and byte-for-byte identical.

## Models & Packages

Each model uses its own factory bootloader update identity so the official **M-UPGRADE** app, the web installer, and `tools/fm1_install.py` only accept the matching package:

| Model | Build command | Package | Bootloader identity |
| --- | --- | --- | --- |
| **SMK-37 Pro** | `BOARD=smk37 ./build.sh` | `build/jangada-smk37.fwsc` | `SMK-37 PRO` / `JL_AC79_038A` |
| **SMK-37 Elite** | `BOARD=smk37 SMK_MODEL=elite ./build.sh` | `build/jangada-smk37-elite.fwsc` | `SMK-37 Elite` / `JL_AC79_062A` |
| **MKE** | `BOARD=smk37 SMK_MODEL=mke ./build.sh` | `build/jangada-smk37-mke.fwsc` | `MKE` / `JL_AC79_066A` |

## Controls on the SMK-37

### 37 Velocity Keys (`C3..C6`)
- **Middle 27 keys (`F3..G5`)**: mapped directly to Jangada's 27-key layout (playable notes, drum kit keys, and layer keys), with velocity from the dual-contact travel timer and the unit's factory per-key calibration table at `0xC1000` (`trimdat`, read-only).
- **Outer 10 keys (`C3..E3` and `G#5..C6`)**: extend the playable range below `F3` and above `G5` through the firmware's own key path (scale quantisation, transpose, octave, chord mode, arpeggiator, live recording, and USB MIDI out).

### 16 Velocity RGB Pads
- Mirror the 16 white keys (`F3..G5`) with hit velocity from the 10 kHz pad ADC scan.
- **Playing notes / KEY (`SCL`) layer**: keyboard order (low row at the bottom: pads 1–4 = `F3..B3`, pads 13–16 = `D5..G5`).
- **4×4 tile layers (`FX`, `GLO`, `SEQ`, `EDIT`)**: reading order (top-left pad = tile 1, bottom-right pad = tile 16), matching the 4×4 tiles on the screen.
- **Colours**: follow the active screen palette (`C_AMB` theme colour for pads/buttons, `C_HI` accent for active steps, sounding notes, and armed `REC`).

### 8 Endless Encoders (`K1..K8`)
| Encoder | Role |
| --- | --- |
| **K1** | MASTER volume |
| **K2** | SELECT (BPM on HOME or with `GLO` held; visualiser style; micro-timing nudge with steps held) |
| **K3** | ALGORITHM (selects track 1–4; picks lock parameter with steps held) |
| **K4** | PRESETS (browses presets/kits; group jump with `HOME` held; locks parameter with steps held) |
| **K5..K8** | KNOB 1..4 (the four parameters on screen, or the active layer's four dials) |

### 4 Faders (`F1..F4`) & `FADER BANK`
Press **`FADER BANK`** to cycle through four fader banks with **soft takeover** (switching banks or loading a project never jumps a parameter until the fader crosses its current value). The `FADER BANK` button LED shows the active bank colour:

| Bank | Screen banner | LED colour | Faders 1..4 |
| --- | --- | --- | --- |
| **A** | `FADER BANK A  LEVEL` | Teal | Track 1–4 levels (drum track: `DRUMS LEVEL`) |
| **B** | `FADER BANK B  MACROS` | Amber | `MAC1..MAC4` performance macros |
| **C** | `FADER BANK C  REV` | Blue | Track 1–4 reverb sends |
| **D** | `FADER BANK D  DLY` | Magenta | Track 1–4 delay sends |

### Pitch & Mod Wheels
- **Self-calibrating**: the pitch wheel captures its rest centre at power-on and expands its range as moved; the mod wheel captures its rest minimum and waits for ~12% travel before first engaging so an uncalibrated wheel at rest never drifts above 0.
- **Pitch wheel**: bends the selected track (±2 semitones) and sends MIDI Pitch Bend.
- **Mod wheel**: drives the `MODW` modulation matrix source (`trk[sel].mw`), sends MIDI CC 1, and adds vibrato from the track's LFO when no `MODW` matrix slot is assigned on that track.

### 18 Buttons
The 14 Jangada buttons map by printed meaning (`HOME`, `PLAY`, `REC`, `OCT-`, `OCT+`, `ARP`, `SEQ`, `SCL`, `ENV`, `LFO`, `FX`, `EDIT`, `GLO`, `SAVE`). The four extra SMK-37 buttons provide direct shortcuts:
- **`KNOB BANK`**: opens/closes **MENU** (same as holding `HOME`).
- **`FADER BANK`**: cycles fader bank **A → B → C → D**.
- **`<` / `>`**: steps to the previous/next page in the current page family, moves up/down in **MENU**, or steps through pages 1–4 on the **SEQ** layer.

Hold **`OCT-` + `OCT+`** at power-on to run `HARDWARE CALIBRATION` and customise any button or encoder assignment.

## Flash Map & Factory Calibration Safety

The SMK-37's 1 MB flash stores per-unit factory data at `0xC0000` (`user_data`, 4 KB) and `0xC1000` (`trimdat`, 4 KB per-key velocity calibration), plus VM/BT/auth data at `0xF4000–0xFFFFF`. Jangada protects all of these in both compile-time checks and the RAM flash driver (`fm1_flash.h`):

| Offset | Size | Purpose | Protection |
| --- | --- | --- | --- |
| `0x00000–0x03FFF` | 16 KB | Boot0 / partition table (`isd_config.ini`) | Never erased or written |
| `0x04000–0x9CFFF` | 612 KB | App slot (Jangada firmware) | Written only during OTA |
| `0x9D000–0xADFFF` | 68 KB | User data: settings (`0x9D000`, tagged `"SMK37DATAJANGADA"`), user presets (`0x9E000`), projects 1–4 (`0xA0000`), autosave (`0xA8000`), FM6 banks (`0xAC000`) | Erased/written by storage |
| `0xAE000–0xBFFFF` | 72 KB | User samples (`USR1..3`: 3 × 24 KB) | Erased/written by sampler |
| `0xC0000–0xC1FFF` | 8 KB | **Factory `user_data` (`0xC0000`) + `trimdat` (`0xC1000`)** | **Hardware/driver write-blocked** |
| `0xC2000–0xF3FFF` | 200 KB | OTA staging (`0xC2000`, 192 KB) + update loader (`0xF2000`, 8 KB) | Written only during OTA |
| `0xF4000–0xFFFFF` | 48 KB | **Factory VM / BT MAC / auth / profile** | **Hardware/driver write-blocked** |

Because settings sector `0x9D000` carries the 16-byte owner tag `"SMK37DATAJANGADA"`, switching between Jangada and the stock SMK-37 firmware (or other ports with a different family tag) automatically re-initialises the user data region cleanly without reading foreign data as projects or presets.

## Installing & Returning to Official Firmware

- **Install**: use `python3 tools/fm1_install.py build/jangada-smk37.fwsc` (or `-elite.fwsc` / `-mke.fwsc`), the local web installer (`python3 web/make_site.py build/jangada-smk37.fwsc dev /tmp/jangada-site`), or M-UPGRADE.
- **USB Rescue**: hold **`OCT-`** while turning the SMK-37 on to enter **JANGADA USB RESCUE**.
- **Return to stock firmware**: flash the official M-VAVE `.fwsc` package for your model via M-UPGRADE or `python3 tools/fm1_install.py`. Because `0x00000–0x03FFF`, `0xC0000–0xC1FFF`, and `0xF4000–0xFFFFF` are never modified, factory key velocity calibration and Bluetooth/device identity remain intact.
