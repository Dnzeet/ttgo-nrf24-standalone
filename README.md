# TTGO NRF24 Standalone

Standalone 2.4 GHz NRF24L01+ toolkit firmware for **LilyGO T-Display TTGO (ESP32 16MB, ST7789 240x135)**.

## Features
- **2.4 GHz Spectrum Analyzer**: 126-channel sweep (2.400–2.525 GHz) with `170us` PLL settle + RPD sample window, peak hold, and Waterfall mode.
- **NRF24 Jammer**: Test, WiFi, BLEch, BLE Adv Pri, Bluetooth, USB, Video Stream, RC, Zigbee, and Full modes with Sequential/FHSS hopping and selectable PA level (`MIN` / `LOW` / `HIGH` / `MAX`).
- **MouseJack Scanner**: Promiscuous 2.4 GHz scanner for wireless mice/keyboards.
- **Diagnostics & Pin Config**: Live `isChipConnected()`, `isPVariant()`, raw `RPD` / `Carrier` hit counter, and runtime `CS`/`CE` pin configuration saved in NVS.

## Default Wiring (VSPI, TFT isolated on HSPI)
| NRF24 Pin | TTGO GPIO | Notes |
| --- | :---: | --- |
| `VCC` | `3V3` | Add 10–100uF capacitor across VCC–GND for PA+LNA modules |
| `GND` | `GND` | Common ground |
| `SCK` | `25` | VSPI SCK |
| `MISO` | `27` | VSPI MISO |
| `MOSI` | `26` | VSPI MOSI |
| `CSN` | `32` | Chip Select |
| `CE` | `17` | Output-capable GPIO (do NOT use input-only 34–39) |

## Controls (2 Buttons)
- **GPIO 35 (Top/Right button)**: Short press = **Next / Mode**, Long press (>450ms) = **Back / Exit**
- **GPIO 0 (Bottom/BOOT button)**: Short press = **Select / Toggle**, Long press (>450ms) = **Prev / Action**
