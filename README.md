<div align="center">

# Smol Fren

**An expressive, battery-powered ESP32-C3 desk companion with procedural spring-damper animation, capacitive touch gestures, and an evolving behavioral brain.**

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![MCU](https://img.shields.io/badge/MCU-ESP32--C3%20SuperMini-E7352C?logo=espressif&logoColor=white)](https://www.espressif.com/)
[![Framework](https://img.shields.io/badge/Framework-PlatformIO%20%7C%20Arduino-FF7F00?logo=platformio&logoColor=white)](https://platformio.org/)
[![ECAD](https://img.shields.io/badge/ECAD-KiCad-314CB0?logo=kicad&logoColor=white)](https://www.kicad.org/)
[![Display](https://img.shields.io/badge/Display-128x64%20I2C%20OLED-00B4D8)](#hardware-architecture)

<br />

<p align="center">
  <img src="images/front.jpeg" width="46%" alt="Smol Fren Front" />
  <img src="images/back.jpeg" width="46%" alt="Smol Fren Back" />
</p>

</div>

---

## Overview

**Smol Fren** is a pocket-sized, fully custom hardware and firmware desk companion built around an **ESP32-C3 SuperMini**, a **128×64 I²C OLED**, dual **TTP223 capacitive touch pads**, and a **1S LiPo** power stage.

Rather than playing back static bitmap sprites, its face is driven by a **19-channel 2nd-order spring-damper physics engine** paired with an **186-behavior utility-scored AI brain** that tracks mood, energy, bond level, and personality traits across deep-sleep cycles.

---

## Key Features

- **Procedural Spring-Damper Animation Engine:** 19 animated channels integrated with 4 sub-steps per frame, 8 spring presets (`SNAP`, `SOFT`, `BOUNCY`, `HEAVY`, `SLAM`, `JITTER`, `LAZY`, `HOLD`), 12 eye styles, 10 mouth styles, and a Q8.8 fixed-point particle system.
- **Dirty-Tile Shadow Framebuffer:** Tracks modified 8×8 pixel tiles (`16 × 8` grid) and coalesces horizontal spans before pushing over 400 kHz I²C, keeping bus overhead and power draw low.
- **Rich Capacitive Gesture FSM:** Lock-free IRAM-safe ISR ring buffer supporting single/double taps, adaptive dual-pad chords, holds, slow/fast swipes, alternating pet combos, rhythmic echo replay, and **10 secret button codes**.
- **Evolving Behavioral Brain:** 5 continuous mood axes (*Affection, Annoyance, Arousal, Energy, Boredom*), 8 discrete moods with 3-second hysteresis, multi-stage emotional arcs (*Annoyance/Sulk, Bliss/Afterglow, Neglect/Reunion*), 5 Bond levels, and 3 daily-evolving personality traits (*Cuddly, Playful, Sassy*).
- **Low-Power Deep Sleep & Bag Protection:** Radios permanently disabled at boot (`WiFi.mode(WIFI_OFF)`, `btStop()`), 80 MHz CPU clock, adaptive 30/20/14 FPS scheduler, CRC16-protected NVS persistence, RTC-retained hot state, and adaptive strict-wake bag protection.

---

## Hardware Architecture

### Core Bill of Materials

| Component | Part / Spec | Role |
| :--- | :--- | :--- |
| **MCU** | ESP32-C3 SuperMini | Main controller (80 MHz, native USB-CDC, RTC GPIO wake) |
| **Display** | 128×64 I²C OLED (`0x3C`) | SH1106 (1.3") or SSD1306 (0.96"), configurable in `config.h` |
| **Touch Input** | 2× TTP223 Capacitive Modules | Left & Right active-HIGH push-pull touch pads |
| **Charger** | TP4056 LiPo Charger | 1S 4.2 V CC/CV USB-C charging |
| **Regulator** | HT7333-1 (3.3 V LDO) | Low-quiescent 3.3 V regulation |
| **Battery** | 3.7 V 500 mAh 1S LiPo | Main power source |
| **Battery Sense** | 1 MΩ / 1 MΩ + 100 nF | High-impedance voltage divider into `ADC1_CH0` |

### Pinout (Rev 1.0)

| ESP32-C3 Pin | Firmware Constant | Function | Notes |
| :---: | :--- | :--- | :--- |
| **GPIO 0** | `PIN_VBAT_ADC` | Battery Voltage ADC | 1 MΩ / 1 MΩ divider + 100 nF filter cap (`ADC_11db`) |
| **GPIO 3** | `PIN_TOUCH_L` | Left Touch Pad | TTP223 output, RTC GPIO deep-sleep wake (`WAKE1`) |
| **GPIO 4** | `PIN_TOUCH_R` | Right Touch Pad | TTP223 output, RTC GPIO deep-sleep wake (`WAKE2`) |
| **GPIO 8** | `PIN_I2C_SDA` | OLED I²C Data | 400 kHz hardware I²C (strapping pin, pulled HIGH) |
| **GPIO 9** | `PIN_I2C_SCL` | OLED I²C Clock | 400 kHz hardware I²C (strapping pin, pulled HIGH) |

### Power & Battery Telemetry (HT7333-1 Tuned)

Because the **HT7333-1** has a higher dropout voltage (~300 mV) than the HT7333-A, all battery thresholds and the 14-point conservative 0.1C LiPo lookup table (`SOC_TABLE[]` in `hw.cpp`) are scaled to protect the 3.3 V rail:

| Threshold | Constant | Voltage | Behavior |
| :--- | :--- | :---: | :--- |
| **Full (100%)** | `SOC_TABLE[0]` | `4140 mV` | Top of LiPo discharge curve |
| **Hungry Exit** | `VBAT_HUNGRY_EXIT_MV` | `3700 mV` | Clears hungry state hysteresis |
| **Hungry Enter (~10%)** | `VBAT_HUNGRY_ENTER_MV` | `3640 mV` | Sustained 10 s → `MOOD_HUNGRY` + 1 Hz HUD blink |
| **Wake Empty (~4%)** | `VBAT_WAKE_EMPTY_MV` | `3580 mV` | Plays empty-wake clip and returns to deep sleep |
| **Critical Cutoff (0%)** | `VBAT_CRITICAL_MV` | `3520 mV` | Triggers `BHV_CRITICAL_DROOP` and immediate deep sleep |

- **ADC Filtering:** 16-sample burst per 2-second poll, dropping min/max outliers and applying EMA smoothing (`α = 0.12`).
- **Charge Termination:** Automatically enters deep sleep 12 seconds after charger plug-in so the TP4056 can reach clean charge termination without load interference.

---

## Firmware Architecture

The firmware (`Smol_Fren_Firmware/`) is split into decoupled modules, with `brain` and `gestures` kept hardware-independent:

```text
Smol_Fren_Firmware/
├── include/
│   └── config.h         # Pinout, OLED driver, battery thresholds, timing & brain constants
└── src/
    ├── main.cpp         # Setup/loop, NVS & RTC persistence, deep sleep, 5s task WDT
    ├── hw.cpp / hw.h    # U8g2 dirty-tile flusher, touch ISR ring buffer, ADC & charge detection
    ├── face.cpp / .h    # 19-ch spring-damper solver, procedural eyes/mouths, particles, anti-burn-in
    ├── gestures.cpp/.h  # Debounce, adaptive chord window, swipes, echo recorder, secret codes
    ├── content.cpp/.h   # 186 hand-authored keyframe clips & utility-scoring behavior catalog
    └── brain.cpp / .h   # 5-axis mood engine, emotional arcs, rarity pity clocks, Bond XP & traits
```

### Secret Codes

Enter token sequences within `900 ms` per step (`L` = Left tap, `R` = Right tap, `B` = Both tap, `l`/`r` = 350–550 ms medium press):

| Code | Sequence | Effect |
| :--- | :---: | :--- |
| **Christmas Dance** | `L R L R B` | Festive sparkle & snowflake dance |
| **Hello Wave** | `L R B` | Friendly alternating wink & wave |
| **Heart Rain** | `B B L L` | Heart-eyes & falling heart storm |
| **Instant Nap** | `l r B` | Immediately plays sleep sequence & enters deep sleep |
| **Starlight** | `R L R L R` | Starry-eyed night sky burst |
| **Party Mode** | `L L R R B B` | Confetti celebration bounce |
| **Fake KO** | `B B R R` | Dramatic fake-out KO into grin |
| **Gremlin Mode** | `L L B` | Cheeky `:P` mischief animation |
| **Kiss Storm** | `R R B` | Cozy kiss & heart storm |
| **Zoomies** | `B B B` | High-energy `:D` zoomies burst |

---

## Repository Structure

```text
smol-fren/
├── Smol_Fren.kicad_pro / .kicad_sch / .kicad_pcb   # KiCad PCB & schematic files
├── Smol_Fren.step                                  # Full PCB 3D assembly STEP
├── Base_Enclosure.stl / Cover_Enclosure.stl        # 3D-printable enclosure STLs
├── Custom_Footprints.pretty/                       # Custom KiCad footprints
├── Custom_Lib.kicad_sym                            # Custom KiCad schematic symbols
├── Custom_3D_Models/                               # Component STEP models
├── Gerbers/                                        # Fabrication Gerbers & zip
├── Smol_Fren_Firmware/                             # PlatformIO ESP32-C3 firmware
└── images/                                         # Build photos
```

---

## Build & Flash Instructions

### 1. Configure Display Driver
Open `Smol_Fren_Firmware/include/config.h` and set your OLED controller:
```cpp
#define OLED_DRIVER_SH1106   1   // 1 = SH1106 (1.3"), 0 = SSD1306 (0.96")
#define OLED_I2C_ADDR        0x3C
```

### 2. Build & Upload via PlatformIO
```bash
cd Smol_Fren_Firmware
pio run --target upload
```

> **Tip (Waking from Deep Sleep to Flash):** Because the ESP32-C3 SuperMini uses native USB-CDC and enters deep sleep, if PlatformIO stalls on `Connecting...` or throws a `Write timeout`:
> 1. Hold **`BOOT`** on the SuperMini.
> 2. Tap **`RST`** (or plug in USB-C while holding `BOOT`).
> 3. Release **`BOOT`** after 1–2 seconds and run `pio run --target upload`.
> 4. Tap **`RST`** once after flashing completes.

---

## License

This project is open-source under the **MIT License** — see the [LICENSE](LICENSE) file for details.