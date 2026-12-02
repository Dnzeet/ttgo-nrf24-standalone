#include <Arduino.h>
#include <Preferences.h>
#include <RF24.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <esp_sleep.h>

// ===================== HARDWARE CONSTANTS =====================
#define BTN_SEL 0   // BOOT button (GPIO 0, active LOW)
#define BTN_NEXT 35 // Top/Right button (GPIO 35, active LOW)
#define ADC_EN 14
#define ANALOG_BAT_PIN 34

static const uint16_t PRI_COLOR = TFT_GREEN;
static const uint16_t BG_COLOR = TFT_BLACK;

// ===================== GLOBALS =====================
TFT_eSPI tft = TFT_eSPI();
SPIClass nrfSPI(VSPI);
RF24 radio;
Preferences prefs;

// Default NRF24 pins for LilyGO T-Display TTGO
int8_t pinSck = 25;
int8_t pinMiso = 27;
int8_t pinMosi = 26;
int8_t pinCs = 32;
int8_t pinCe = 17;

// ===================== BUTTONS =====================
enum BtnEvent { EVT_NONE, EVT_NEXT, EVT_PREV, EVT_SEL, EVT_ESC };

static BtnEvent pollButtons() {
    static bool selDown = false, nextDown = false;
    static bool selLong = false, nextLong = false;
    static uint32_t selAt = 0, nextAt = 0;
    uint32_t now = millis();

    bool s = (digitalRead(BTN_SEL) == LOW);
    if (s && !selDown) {
        selDown = true;
        selLong = false;
        selAt = now;
    } else if (s && selDown && !selLong && (now - selAt > 450)) {
        selLong = true;
        return EVT_PREV;
    } else if (!s && selDown) {
        selDown = false;
        if (!selLong && (now - selAt > 30)) return EVT_SEL;
    }

    bool n = (digitalRead(BTN_NEXT) == LOW);
    if (n && !nextDown) {
        nextDown = true;
        nextLong = false;
        nextAt = now;
    } else if (n && nextDown && !nextLong && (now - nextAt > 450)) {
        nextLong = true;
        return EVT_ESC;
    } else if (!n && nextDown) {
        nextDown = false;
        if (!nextLong && (now - nextAt > 30)) return EVT_NEXT;
    }

    return EVT_NONE;
}

static void waitRelease() {
    while (digitalRead(BTN_SEL) == LOW || digitalRead(BTN_NEXT) == LOW) { delay(10); }
    delay(40);
}

// ===================== UI HELPERS =====================
static void drawFrame(const char *title, const char *footer) {
    tft.fillScreen(BG_COLOR);
    tft.drawRoundRect(2, 2, tft.width() - 4, tft.height() - 4, 4, PRI_COLOR);
    tft.drawLine(2, 20, tft.width() - 3, 20, PRI_COLOR);
    tft.setTextSize(1);
    tft.setTextColor(PRI_COLOR, BG_COLOR);
    tft.drawString(title, 8, 7);
    tft.drawRightString("TTGO-NRF", tft.width() - 8, 7, 1);

    if (footer) {
        tft.drawLine(2, tft.height() - 16, tft.width() - 3, tft.height() - 16, TFT_DARKGREY);
        tft.setTextColor(TFT_SILVER, BG_COLOR);
        tft.drawCentreString(footer, tft.width() / 2, tft.height() - 12, 1);
    }
}

static void showMessage(const char *title, const char *msg, uint16_t color = TFT_RED) {
    drawFrame(title, "Press any button");
    tft.setTextColor(color, BG_COLOR);
    tft.setTextSize(1);
    tft.drawCentreString(msg, tft.width() / 2, tft.height() / 2 - 4, 2);
    waitRelease();
    while (pollButtons() == EVT_NONE) delay(10);
    waitRelease();
}

// ===================== NRF24 INIT =====================
static bool initRadio() {
    pinMode(pinCs, OUTPUT);
    digitalWrite(pinCs, HIGH);
    pinMode(pinCe, OUTPUT);
    digitalWrite(pinCe, LOW);
    delay(5);

    nrfSPI.end();
    nrfSPI.begin(pinSck, pinMiso, pinMosi, pinCs);
    delay(10);

    return radio.begin(&nrfSPI, (rf24_gpio_pin_t)pinCe, (rf24_gpio_pin_t)pinCs);
}

static void loadPins() {
    prefs.begin("nrf_pins", true);
    pinSck = prefs.getChar("sck", 25);
    pinMiso = prefs.getChar("miso", 27);
    pinMosi = prefs.getChar("mosi", 26);
    pinCs = prefs.getChar("cs", 32);
    pinCe = prefs.getChar("ce", 17);
    prefs.end();
}

static void savePins() {
    prefs.begin("nrf_pins", false);
    prefs.putChar("sck", pinSck);
    prefs.putChar("miso", pinMiso);
    prefs.putChar("mosi", pinMosi);
    prefs.putChar("cs", pinCs);
    prefs.putChar("ce", pinCe);
    prefs.end();
}

// ===================== 1. SPECTRUM ANALYZER =====================
static uint16_t spectrumColor(uint8_t lvl) {
    if (lvl > 80) return TFT_RED;
    if (lvl > 55) return TFT_ORANGE;
    if (lvl > 35) return TFT_YELLOW;
    if (lvl > 15) return TFT_GREEN;
    return TFT_DARKGREEN;
}

static void runSpectrum() {
    const int CHANNELS = 126;
    uint8_t level[CHANNELS] = {0};
    uint8_t peak[CHANNELS] = {0};
    uint8_t peakAge[CHANNELS] = {0};

    drawFrame("NRF SPECTRUM", "SEL:Mode | HOLD 35:Exit");
    if (!initRadio()) {
        showMessage("NRF SPECTRUM", "NRF24 not found!");
        return;
    }

    radio.setAutoAck(false);
    radio.disableCRC();
    radio.setAddressWidth(2);
    const uint8_t noiseAddr[][2] = {
        {0x55, 0x55}, {0xAA, 0xAA}, {0xA0, 0xAA},
        {0xAB, 0xAA}, {0xAC, 0xAA}, {0xAD, 0xAA}
    };
    for (uint8_t i = 0; i < 6; i++) radio.openReadingPipe(i, noiseAddr[i]);
    radio.setDataRate(RF24_1MBPS);

    bool waterfall = false;
    int wfY = 22;
    const int plotX = 6;
    const int plotW = tft.width() - 12;
    const int plotTop = 22;
    const int plotBottom = tft.height() - 26;
    const int plotH = plotBottom - plotTop;

    // Draw frequency ruler
    tft.setTextSize(1);
    tft.setTextColor(TFT_SILVER, BG_COLOR);
    tft.drawString("2.40", plotX, tft.height() - 24);
    tft.drawCentreString("2.46", tft.width() / 2, tft.height() - 24, 1);
    tft.drawRightString("2.52G", tft.width() - plotX, tft.height() - 24, 1);

    waitRelease();
    while (true) {
        BtnEvent ev = pollButtons();
        if (ev == EVT_ESC) break;
        if (ev == EVT_SEL) {
            waterfall = !waterfall;
            tft.fillRect(plotX, plotTop, plotW, plotH, BG_COLOR);
            wfY = plotTop;
        }

        digitalWrite(pinCe, LOW);
        for (int ch = 0; ch < CHANNELS; ch++) {
            radio.setChannel(ch);
            radio.startListening();
            delayMicroseconds(170); // 130us PLL settle + 40us RPD sample
            radio.stopListening();

            int rpd = radio.testRPD() ? 1 : 0;
            if (rpd) {
                level[ch] = (uint8_t)min(100, (int)((level[ch] + 100) / 2));
            } else {
                level[ch] = (uint8_t)((level[ch] * 3) / 4);
            }

            if (level[ch] >= peak[ch]) {
                peak[ch] = level[ch];
                peakAge[ch] = 20;
            } else if (peakAge[ch] > 0) {
                peakAge[ch]--;
            } else if (peak[ch] > 2) {
                peak[ch] -= 2;
            } else {
                peak[ch] = 0;
            }
        }
        digitalWrite(pinCe, HIGH);

        int maxCh = 0;
        for (int ch = 1; ch < CHANNELS; ch++) {
            if (level[ch] > level[maxCh]) maxCh = ch;
        }

        if (!waterfall) {
            for (int ch = 0; ch < CHANNELS; ch++) {
                int x = plotX + (ch * plotW) / CHANNELS;
                int nx = plotX + ((ch + 1) * plotW) / CHANNELS;
                int w = max(1, nx - x);
                int barH = (level[ch] * plotH) / 100;
                int pkY = plotBottom - (peak[ch] * plotH) / 100;

                tft.fillRect(x, plotTop, w, plotH - barH, BG_COLOR);
                if (barH > 0) {
                    tft.fillRect(x, plotBottom - barH, w, barH, spectrumColor(level[ch]));
                }
                if (peak[ch] > 0) {
                    tft.drawFastHLine(x, max(plotTop, pkY), w, TFT_WHITE);
                }
            }
        } else {
            for (int ch = 0; ch < CHANNELS; ch++) {
                int x = plotX + (ch * plotW) / CHANNELS;
                int nx = plotX + ((ch + 1) * plotW) / CHANNELS;
                int w = max(1, nx - x);
                uint16_t c = level[ch] > 5 ? spectrumColor(level[ch]) : BG_COLOR;
                tft.fillRect(x, wfY, w, 2, c);
            }
            wfY += 2;
            if (wfY >= plotBottom - 1) wfY = plotTop;
            tft.drawFastHLine(plotX, wfY, plotW, TFT_DARKGREY);
        }

        // Update top-right peak readout
        tft.fillRect(95, 5, 138, 12, BG_COLOR);
        tft.setTextColor(TFT_CYAN, BG_COLOR);
        String pk = "ch" + String(maxCh) + " " + String(2.400f + maxCh * 0.001f, 3) + "G";
        tft.drawRightString(pk, tft.width() - 6, 7, 1);

        vTaskDelay(pdMS_TO_TICKS(1));
    }

    radio.stopListening();
    radio.powerDown();
    waitRelease();
}

// ===================== 2. NRF JAMMER =====================
static void shuffleArr(uint8_t *arr, size_t n) {
    for (size_t i = n - 1; i > 0; i--) {
        size_t j = esp_random() % (i + 1);
        uint8_t t = arr[i];
        arr[i] = arr[j];
        arr[j] = t;
    }
}

static void runJammer() {
    static const byte chTest[] = {50, 52, 54, 56, 58, 60, 62, 64, 66, 68, 70, 72, 74, 76, 78, 80,
                                  2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30, 32};
    static const byte chWifi[] = {2, 7, 12, 17, 22, 27, 32, 37, 42, 47, 52, 57, 62, 67, 72, 77};
    static const byte chBle[] = {2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21,
                                 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41};
    static const byte chBleAdv[] = {1, 2, 3, 25, 26, 27, 79, 80, 81};
    static const byte chBt[] = {2, 5, 8, 11, 14, 17, 20, 23, 26, 29, 32, 35, 38, 41, 44, 47, 50,
                                53, 56, 59, 62, 65, 68, 71, 74, 77, 80};
    static const byte chUsb[] = {32, 34, 36, 38, 40, 42, 44, 46, 48, 50, 52, 54, 56, 58, 60, 62, 64, 66, 68, 70};
    static const byte chRc[] = {1, 3, 5, 7, 9, 11, 13, 15, 17, 19, 21, 23, 25, 27, 29, 31, 33, 35, 37, 39};
    static const byte chZigbee[] = {4, 5, 6, 14, 15, 16, 24, 25, 26, 34, 35, 36, 44, 45, 46, 54, 55, 56, 64, 65, 66, 74, 75, 76};
    static const byte chFull[] = {1, 4, 7, 10, 13, 16, 19, 22, 25, 28, 31, 34, 37, 40, 43, 46, 49, 52, 55, 58, 61, 64, 67, 70, 73, 76, 79, 82, 85, 90, 95, 100, 105, 110, 115, 120};

    struct JamMode {
        const char *name;
        const byte *ch;
        size_t len;
    };
    const JamMode modes[] = {
        {"Test", chTest, sizeof(chTest)},
        {"WiFi", chWifi, sizeof(chWifi)},
        {"BLE Channels", chBle, sizeof(chBle)},
        {"BLE Adv Pri", chBleAdv, sizeof(chBleAdv)},
        {"Bluetooth", chBt, sizeof(chBt)},
        {"USB Wireless", chUsb, sizeof(chUsb)},
        {"RC 2.4GHz", chRc, sizeof(chRc)},
        {"Zigbee", chZigbee, sizeof(chZigbee)},
        {"Full 2.4GHz", chFull, sizeof(chFull)},
    };
    const int modeCount = sizeof(modes) / sizeof(modes[0]);
    const rf24_pa_dbm_e paLevels[] = {RF24_PA_MAX, RF24_PA_HIGH, RF24_PA_LOW, RF24_PA_MIN};
    const char *paNames[] = {"MAX", "HIGH", "LOW", "MIN"};

    drawFrame("NRF JAMMER", "35:Mode | SEL:Hop | HOLD 0:PA");
    if (!initRadio()) {
        showMessage("NRF JAMMER", "NRF24 not found!");
        return;
    }

    int modeIdx = 0;
    int hopMode = 0; // 0 = Seq, 1 = FHSS
    int paIdx = 0;
    size_t hopIdx = 0;
    bool needShuffle = true;
    bool redraw = true;
    uint8_t order[64];

    radio.setPALevel(paLevels[paIdx]);
    radio.startConstCarrier(paLevels[paIdx], modes[modeIdx].ch[0]);
    radio.setAddressWidth(5);
    radio.setPayloadSize(2);
    if (!radio.setDataRate(RF24_2MBPS)) {
        if (!radio.setDataRate(RF24_1MBPS)) radio.setDataRate(RF24_250KBPS);
    }

    waitRelease();
    while (true) {
        if (redraw) {
            drawFrame("NRF JAMMER", "35:Mode | SEL:Hop | HOLD 35:Exit");
            tft.setTextSize(1);
            tft.setTextColor(TFT_RED, BG_COLOR);
            tft.drawString("STATUS : TX ACTIVE", 12, 30, 2);
            tft.setTextColor(TFT_WHITE, BG_COLOR);
            tft.drawString("MODE   : " + String(modes[modeIdx].name), 12, 50, 2);
            tft.drawString("HOP    : " + String(hopMode == 0 ? "Sequential" : "FHSS Random"), 12, 70, 2);
            tft.drawString("PA LVL : " + String(paNames[paIdx]) + " (Hold 0)", 12, 90, 2);
            redraw = false;
        }

        size_t cnt = min(modes[modeIdx].len, sizeof(order));
        if (hopIdx >= cnt) {
            hopIdx = 0;
            needShuffle = true;
        }
        uint8_t ch;
        if (hopMode == 1) {
            if (needShuffle) {
                for (size_t i = 0; i < cnt; i++) order[i] = i;
                shuffleArr(order, cnt);
                needShuffle = false;
            }
            ch = modes[modeIdx].ch[order[hopIdx]];
        } else {
            ch = modes[modeIdx].ch[hopIdx];
        }
        radio.setChannel(ch);
        hopIdx++;

        BtnEvent ev = pollButtons();
        if (ev == EVT_ESC) break;
        if (ev == EVT_NEXT) {
            modeIdx = (modeIdx + 1) % modeCount;
            hopIdx = 0;
            needShuffle = true;
            redraw = true;
        } else if (ev == EVT_SEL) {
            hopMode = 1 - hopMode;
            hopIdx = 0;
            needShuffle = true;
            redraw = true;
        } else if (ev == EVT_PREV) {
            paIdx = (paIdx + 1) % 4;
            radio.stopConstCarrier();
            radio.setPALevel(paLevels[paIdx]);
            radio.startConstCarrier(paLevels[paIdx], modes[modeIdx].ch[0]);
            redraw = true;
        }
    }

    radio.stopConstCarrier();
    digitalWrite(pinCe, LOW);
    radio.powerDown();
    waitRelease();
}

// ===================== 3. MOUSEJACK SCANNER =====================
static void runMouseJackScan() {
    drawFrame("MOUSEJACK SCAN", "HOLD 35:Exit");
    if (!initRadio()) {
        showMessage("MOUSEJACK SCAN", "NRF24 not found!");
        return;
    }

    radio.setAutoAck(false);
    radio.disableCRC();
    radio.setAddressWidth(2);
    const uint8_t promiscAddr[2] = {0xAA, 0x00};
    radio.openReadingPipe(1, promiscAddr);
    radio.setDataRate(RF24_2MBPS);
    radio.setPayloadSize(32);

    struct Target {
        uint8_t addr[5];
        uint8_t ch;
        uint16_t hits;
    };
    Target targets[6];
    int targetCount = 0;
    uint32_t totalPkts = 0;
    uint8_t ch = 2;

    waitRelease();
    uint32_t lastDraw = 0;
    while (true) {
        if (pollButtons() == EVT_ESC) break;

        radio.setChannel(ch);
        radio.startListening();
        uint32_t t0 = micros();
        while (micros() - t0 < 800) {
            if (radio.available()) {
                uint8_t buf[32];
                radio.read(buf, sizeof(buf));
                totalPkts++;
                // Check Microsoft (0x0A 0x78 / 0x0D) or Logitech (5-byte addr pattern)
                if (targetCount < 6) {
                    bool exists = false;
                    for (int i = 0; i < targetCount; i++) {
                        if (memcmp(targets[i].addr, buf, 5) == 0) {
                            targets[i].hits++;
                            targets[i].ch = ch;
                            exists = true;
                            break;
                        }
                    }
                    if (!exists) {
                        memcpy(targets[targetCount].addr, buf, 5);
                        targets[targetCount].ch = ch;
                        targets[targetCount].hits = 1;
                        targetCount++;
                    }
                }
            }
        }
        radio.stopListening();

        ch++;
        if (ch > 84) ch = 2;

        if (millis() - lastDraw > 250) {
            lastDraw = millis();
            tft.fillRect(6, 24, tft.width() - 12, tft.height() - 42, BG_COLOR);
            tft.setTextSize(1);
            tft.setTextColor(TFT_CYAN, BG_COLOR);
            tft.drawString("Ch:" + String(ch) + "  Pkts:" + String(totalPkts) + "  Hits:" + String(targetCount), 8, 25);

            tft.setTextColor(TFT_WHITE, BG_COLOR);
            for (int i = 0; i < targetCount && i < 6; i++) {
                char line[40];
                snprintf(line, sizeof(line), "%02X:%02X:%02X:%02X:%02X ch%02d (%u)",
                         targets[i].addr[0], targets[i].addr[1], targets[i].addr[2],
                         targets[i].addr[3], targets[i].addr[4], targets[i].ch, targets[i].hits);
                tft.drawString(line, 8, 40 + i * 12);
            }
            if (targetCount == 0) {
                tft.setTextColor(TFT_SILVER, BG_COLOR);
                tft.drawCentreString("Scanning 2.4GHz HID...", tft.width() / 2, 68, 1);
            }
        }
    }

    radio.stopListening();
    radio.powerDown();
    waitRelease();
}

// ===================== 4. DIAGNOSTICS =====================
static void runDiagnostics() {
    drawFrame("NRF DIAGNOSTICS", "SEL:Retest | HOLD 35:Exit");
    waitRelease();

    while (true) {
        bool ok = initRadio();
        bool pVar = ok ? radio.isPVariant() : false;
        uint32_t rpdHits = 0;
        uint32_t carrierHits = 0;

        if (ok) {
            radio.setAutoAck(false);
            radio.disableCRC();
            radio.setDataRate(RF24_1MBPS);
            for (int ch = 0; ch < 84; ch++) {
                radio.setChannel(ch);
                radio.startListening();
                delayMicroseconds(170);
                radio.stopListening();
                if (radio.testRPD()) rpdHits++;
                if (radio.testCarrier()) carrierHits++;
            }
            radio.powerDown();
        }

        tft.fillRect(6, 24, tft.width() - 12, tft.height() - 42, BG_COLOR);
        tft.setTextSize(1);
        tft.setTextColor(ok ? TFT_GREEN : TFT_RED, BG_COLOR);
        tft.drawString("SPI Chip : " + String(ok ? "CONNECTED" : "NOT FOUND"), 10, 26);

        tft.setTextColor(TFT_WHITE, BG_COLOR);
        tft.drawString("Variant  : " + String(pVar ? "nRF24L01+" : (ok ? "nRF24L01 (non-+)" : "-")), 10, 40);
        tft.drawString("Pins     : SCK=" + String(pinSck) + " MISO=" + String(pinMiso) + " MOSI=" + String(pinMosi), 10, 54);
        tft.drawString("CS / CE  : CS=" + String(pinCs) + "  CE=" + String(pinCe), 10, 68);
        tft.setTextColor(rpdHits > 0 ? TFT_GREEN : TFT_YELLOW, BG_COLOR);
        tft.drawString("RPD Hits : " + String(rpdHits) + " / 84 ch", 10, 82);
        tft.drawString("Carrier  : " + String(carrierHits) + " / 84 ch", 10, 96);

        while (true) {
            BtnEvent ev = pollButtons();
            if (ev == EVT_ESC) {
                waitRelease();
                return;
            }
            if (ev == EVT_SEL) break;
            delay(10);
        }
        waitRelease();
    }
}

// ===================== 5. PIN CONFIG =====================
static void runPinConfig() {
    const int8_t validPins[] = {17, 32, 33, 2, 15, 12, 13, 21, 22};
    const int validCount = sizeof(validPins) / sizeof(validPins[0]);
    int selRow = 0; // 0=CE, 1=CS, 2=Save

    auto findIdx = [&](int8_t p) {
        for (int i = 0; i < validCount; i++) {
            if (validPins[i] == p) return i;
        }
        return 0;
    };
    int ceIdx = findIdx(pinCe);
    int csIdx = findIdx(pinCs);

    waitRelease();
    bool redraw = true;
    while (true) {
        if (redraw) {
            drawFrame("PIN CONFIG", "35:Next | SEL:Change | HOLD 35:Back");
            tft.setTextSize(1);
            tft.setTextColor(selRow == 0 ? TFT_BLACK : TFT_WHITE, selRow == 0 ? PRI_COLOR : BG_COLOR);
            tft.drawString(" CE Pin  : GPIO " + String(validPins[ceIdx]) + "  ", 16, 36, 2);

            tft.setTextColor(selRow == 1 ? TFT_BLACK : TFT_WHITE, selRow == 1 ? PRI_COLOR : BG_COLOR);
            tft.drawString(" CS Pin  : GPIO " + String(validPins[csIdx]) + "  ", 16, 58, 2);

            tft.setTextColor(selRow == 2 ? TFT_BLACK : PRI_COLOR, selRow == 2 ? PRI_COLOR : BG_COLOR);
            tft.drawString(" [ SAVE & APPLY ] ", 16, 86, 2);
            redraw = false;
        }

        BtnEvent ev = pollButtons();
        if (ev == EVT_ESC) break;
        if (ev == EVT_NEXT) {
            selRow = (selRow + 1) % 3;
            redraw = true;
        } else if (ev == EVT_PREV) {
            selRow = (selRow + 2) % 3;
            redraw = true;
        } else if (ev == EVT_SEL) {
            if (selRow == 0) ceIdx = (ceIdx + 1) % validCount;
            else if (selRow == 1) csIdx = (csIdx + 1) % validCount;
            else {
                pinCe = validPins[ceIdx];
                pinCs = validPins[csIdx];
                savePins();
                showMessage("PIN CONFIG", "Saved!", TFT_GREEN);
                break;
            }
            redraw = true;
        }
        delay(10);
    }
    waitRelease();
}

// ===================== MAIN MENU =====================
static void powerOff() {
    tft.fillScreen(BG_COLOR);
    digitalWrite(TFT_BL, LOW);
    tft.writecommand(0x10);
    digitalWrite(ADC_EN, LOW);
    esp_sleep_enable_ext0_wakeup((gpio_num_t)BTN_NEXT, LOW);
    esp_deep_sleep_start();
}

void setup() {
    Serial.begin(115200);
    pinMode(BTN_SEL, INPUT_PULLUP);
    pinMode(BTN_NEXT, INPUT_PULLUP);
    pinMode(ADC_EN, OUTPUT);
    digitalWrite(ADC_EN, HIGH);

    loadPins();

    tft.init();
    tft.setRotation(1);
    pinMode(TFT_BL, OUTPUT);
    digitalWrite(TFT_BL, HIGH);
}

void loop() {
    const char *items[] = {
        "1. NRF Spectrum",
        "2. NRF Jammer",
        "3. MouseJack Scan",
        "4. NRF Diagnostics",
        "5. Pin Config (CS/CE)",
        "6. Power Off",
    };
    const int itemCount = sizeof(items) / sizeof(items[0]);
    static int cursor = 0;
    bool redraw = true;

    while (true) {
        if (redraw) {
            drawFrame("NRF24 STANDALONE", "35:Next | SEL:Open | HOLD 0:Prev");
            tft.setTextSize(1);
            for (int i = 0; i < itemCount; i++) {
                int y = 26 + i * 15;
                if (i == cursor) {
                    tft.fillRoundRect(8, y - 1, tft.width() - 16, 13, 2, PRI_COLOR);
                    tft.setTextColor(BG_COLOR, PRI_COLOR);
                } else {
                    tft.setTextColor(TFT_WHITE, BG_COLOR);
                }
                tft.drawString(items[i], 14, y + 2);
            }
            redraw = false;
        }

        BtnEvent ev = pollButtons();
        if (ev == EVT_NEXT) {
            cursor = (cursor + 1) % itemCount;
            redraw = true;
        } else if (ev == EVT_PREV) {
            cursor = (cursor + itemCount - 1) % itemCount;
            redraw = true;
        } else if (ev == EVT_SEL) {
            switch (cursor) {
                case 0: runSpectrum(); break;
                case 1: runJammer(); break;
                case 2: runMouseJackScan(); break;
                case 3: runDiagnostics(); break;
                case 4: runPinConfig(); break;
                case 5: powerOff(); break;
            }
            redraw = true;
        }
        delay(10);
    }
}
