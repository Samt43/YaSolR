[![YaS☀️lR (Yet another Solar Router)](https://yasolr.carbou.me/assets/img/logo.png)](https://yasolr.carbou.me/)

[![Download](https://img.shields.io/badge/Download-bin-green.svg)](https://yasolr.carbou.me/download)
[![Doc](https://img.shields.io/badge/Doc-html-green.svg)](https://yasolr.carbou.me/manual)
[![Release](https://img.shields.io/github/release/mathieucarbou/YaSolR.svg)](https://GitHub.com/mathieucarbou/YaSolR/releases/)

[![Facebook Group](https://img.shields.io/badge/Facebook-group-blue.svg?logo=Facebook&logoColor=white)](https://www.facebook.com/groups/yasolr)
[![Discord](https://img.shields.io/discord/1293281195798560900.svg)](https://discord.gg/jBTgweft7P)

[![GPLv3 license](https://img.shields.io/badge/License-GPLv3-blue.svg)](https://www.gnu.org/licenses/gpl-3.0.txt)
[![Contributor Covenant](https://img.shields.io/badge/Contributor%20Covenant-2.1-4baaaa.svg)](code_of_conduct.md)

[![Build](https://github.com/mathieucarbou/YaSolR/actions/workflows/build.yml/badge.svg?branch=main)](https://github.com/mathieucarbou/YaSolR/actions/workflows/build.yml)
[![GitHub latest commit](https://badgen.net/github/last-commit/mathieucarbou/YaSolR)](https://GitHub.com/mathieucarbou/YaSolR/commit/)

# Documentation

## ESP32 F1ATB wiring build

The `oss-f1atb-esp32` PlatformIO environment defaults to GPIO 22 for output 1's
dimmer, GPIO 23 for zero-cross detection, and GPIO 25/26 for relays 1/2.
Unused pin defaults are disabled, including I2C. Persisted YaSolR GPIO
configuration can override these defaults.
This build uses the standard MycilaPulseAnalyzer for zero-cross detection, with
the configured `YASOLR_ZC_EVENT_SHIFT_US` event shift. The detector circuit must
provide a defined digital input level; internal pulls are disabled. The analyzer
reports its status and detected grid frequency through `/api/debug`.
For F1ATB phase-control outputs, firing is inhibited until a zero-cross event is
detected and is stopped if synchronization goes offline. This is not a mains
isolation device: hardware faults or software failures can still leave the load
energized.

Select `F1ATB ESP-NOW` as the grid source to receive version 2 packets from
sensor MAC `7C:D5:44:35:23:E0`. Channel 1 supplies grid measurements; channel 2
is available under `f1atb.solar` in `/api/debug`. This build attempts to
initialize Wi-Fi on channel 3 and uses channel 3 in access-point
mode and in the fallback setup portal after a Wi-Fi
connection timeout; in station mode it follows the connected network. Wi-Fi
connection attempts and portal scans can temporarily interrupt ESP-NOW
reception, and a failed connection is retried after the portal timeout. The
sensor must use the same channel. MAC filtering is not authentication; the broadcast packets
are unencrypted. After 30 seconds without a valid reading, automatic diversion
is stopped and relays 1 and 2 are switched off.

The active-high onboard LED on GPIO 2 pulses for approximately 10 ms when a
valid packet from the configured sensor is received. GPIO 2 is reserved for
this indicator; if an existing configuration assigns it to another function,
the indicator is disabled and a conflict is logged.

Dimmer, relay and automatic routing remain subject to YaSolR configuration;
persisted settings can override defaults. YaSolR's relay automation differs
from the full-dimmer handover used by the previous firmware. Manual dimmer,
bypass and calibration functions are not covered by the sensor timeout.
The GPIO mappings, sensor reception, timeout, and zero-cross behavior require
isolated hardware testing before connecting loads.

OSS builds use the ESP-DASH master branch, which sends single-component refreshes
as `update:components` rather than layout fragments. Reload any dashboard pages
left open on older firmware after updating.

Please look at the website to know which firmware to download and flash.

👉 Website: [https://yasolr.carbou.me/](https://yasolr.carbou.me/download)

# Downloads

Please look at the release section to find the firmwares.

👉 Releases: [https://github.com/mathieucarbou/YaSolR/releases](https://github.com/mathieucarbou/YaSolR/releases)

**Make sure to download the firmware matching your board.**

Firmware files are named as follow:

- `YaSolR-<VERSION>-<MODEL>-<BOARD>-<LANG>.OTA.bin`: This firmware is used to update through the Web OTA interface
- `YaSolR-<VERSION>-<MODEL>-<BOARD>-<LANG>.FACTORY.bin`: This firmware is used for a first ESP installation, or wen doing a factory reset through USB flashing

Where:

- `VERSION`: YaSolR version, or `main` for the latest development build
- `MODEL`: `oss`, `pro`
- `BOARD`: the board type
- `LANG`: `en`, `fr`, ...

Notes:

- `*.elf` files are used to parse stack traces with [https://esphome.github.io/esp-stacktrace-decoder/](https://esphome.github.io/esp-stacktrace-decoder/). You do not have to use them.
