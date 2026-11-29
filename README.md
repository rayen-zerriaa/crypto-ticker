# ESP32 Crypto Ticker

A small desk gadget that shows live cryptocurrency prices on a 0.96" OLED screen, with a web dashboard to choose coins, the change period and the display speed, all from your phone or computer.

<!-- Replace with your own photos / GIF -->
![Crypto ticker on the desk](docs/photo.jpg)

| OLED screen | Web dashboard |
|---|---|
| ![OLED screen](docs/screen.jpg) | ![Dashboard](docs/dashboard.png) |

## Features

- **Live prices** from Binance's public API, refreshed every 5 seconds (no API key needed)
- **Up/down arrow** and percentage change for each coin
- **Selectable change period:** 15m, 1h, 4h, 12h, 24h or 7d
- **Web dashboard** at `http://crypto.local`:
  - Add coins from a searchable list with logos, or type any Binance symbol
  - Remove coins with one tap
  - Set how long each coin stays on screen (2–30 s)
  - Live prices that update without reloading
  - Responsive layout for phone, tablet and desktop
- **Settings saved on the device**, so they survive power-off
- **Wi-Fi setup without code** using Espressif's EspTouch app, or hard-code your Wi-Fi for personal use
- **Wi-Fi reset** from the dashboard or by holding the BOOT button for 5 seconds
- Up to **12 coins**, including tiny-priced ones like PEPE and SHIB

## Hardware

| Part | Notes | Approx. cost |
|---|---|---|
| ESP32 DevKit (30-pin) | Any ESP32 dev board should work | $4–8 |
| 0.96" OLED, SSD1306, I2C, 128×64 | 4 pins: GND, VDD, SCK, SDA | $3–5 |
| Breadboard + 4 jumper wires | Or solder for a permanent build | $2–5 |
| Micro-USB cable | Power and programming | — |

> **Tip:** Many OLED modules ship with loose header pins. They must be **soldered**, or the screen will not connect.

## Wiring

| OLED pin | ESP32 pin |
|---|---|
| GND | GND |
| VDD | 3V3 |
| SCK (SCL) | GPIO 22 (D22) |
| SDA | GPIO 21 (D21) |

<!-- Optional: add a wiring diagram -->
![Wiring diagram](docs/wiring.png)

**Breadboard notes:**
- The ESP32 is wide. Place it so the row of pins you use (3V3, GND, D21, D22) has **one free row** next to it.
- Keep wires out of the power rails (the rows along the red and blue lines) unless you mean to use them.
- A wire and its pin must be in the same 5-hole line, on the same side of the center gap.

## Software setup

### 1. Arduino IDE and ESP32 support

1. Install the [Arduino IDE](https://www.arduino.cc/en/software).
2. Add the ESP32 boards package (by Espressif Systems) through **Boards Manager**. Tested with version **3.3.x**.
3. Select **Tools → Board → ESP32 Dev Module**.

### 2. Libraries

Install these from **Sketch → Include Library → Manage Libraries**:

| Library | Author |
|---|---|
| Adafruit SSD1306 | Adafruit |
| Adafruit GFX Library | Adafruit |
| ArduinoJson (v7) | Benoit Blanchon |

Everything else (Wi-Fi, web server, mDNS, preferences, SmartConfig) is included in the ESP32 package.

### 3. Wi-Fi

You have two options:

**Option A: Hard-code your Wi-Fi (simplest for your own unit)**

At the top of `crypto_ticker_web.ino`:

```cpp
const char* WIFI_SSID = "YourNetwork";
const char* WIFI_PASS = "YourPassword";
```

**Option B: Set up Wi-Fi from a phone (no code changes)**

Leave both values empty:

```cpp
const char* WIFI_SSID = "";
const char* WIFI_PASS = "";
```

On first power-up, the screen shows *"Open EspTouch app"*:

1. Install Espressif's free **EspTouch** app (search "EspTouch" by Espressif in the Play Store or App Store).
2. Connect your phone to your home Wi-Fi (**2.4 GHz** only).
3. Open the app, use regular **EspTouch** mode (not V2), enter the Wi-Fi password and tap **Confirm**.

The device saves the network and connects automatically from then on.

> ⚠️ **Never commit your real Wi-Fi password to a public repository.**

### 4. Upload

Connect the ESP32 by USB, select the port under **Tools → Port**, and click **Upload**.
If the upload fails with "Failed to connect", hold the **BOOT** button while it says "Connecting...".

## Usage

1. Power the ticker. The screen shows the dashboard address, for example:
   ```
   Dashboard:
   http://192.168.1.42
   Port: 80
   or crypto.local
   ```
2. On a device connected to the same Wi-Fi, open **http://crypto.local** (or the IP address shown).
3. Opening the dashboard switches the screen to the price display.

From the dashboard you can:

- **Add a coin:** pick it from the list, or open *"Coin not in the list?"* and type any symbol traded against USDT on Binance
- **Remove a coin:** tap **×**
- **Change period:** tap 15m, 1h, 4h, 12h, 24h or 7d
- **Time per coin:** drag the slider
- **Show address on screen:** put the dashboard address back on the OLED
- **Change Wi-Fi:** forget the saved network and restart into setup

To reset Wi-Fi without the dashboard, **hold BOOT for 5 seconds** while the ticker is running.

> `crypto.local` works on most computers. Some phones (especially Android) don't support `.local` addresses, so use the IP address instead.

## How it works

- Prices come from Binance's rolling-window ticker endpoint (`/api/v3/ticker`), which returns the last price and the percentage change over the selected period.
- The ESP32 runs a small web server. The dashboard page loads once, then talks to a JSON API on the device (`/api/state`, `/api/add`, `/api/remove`, `/api/window`, `/api/timer`, `/api/info`).
- Settings are stored in the ESP32's flash with the `Preferences` library.
- Coin logos are loaded by your browser, not the ESP32, from [spothq/cryptocurrency-icons](https://github.com/spothq/cryptocurrency-icons). Coins without an icon show their initials.

## Troubleshooting

| Problem | Fix |
|---|---|
| Screen stays blank | Check the 4 OLED wires and that the OLED pins are soldered. Run an I2C scanner: the OLED should appear at **0x3C**. |
| Screen shows garbage | Your module may use the **SH1106** chip instead of SSD1306. Use an SH1106 library. |
| `Could not open port` / `port is busy` | Close the Serial Monitor (or any serial terminal) before uploading. |
| Garbled serial output | Set the Serial Monitor to **115200 baud**. |
| "No data, retrying" | Open the serial monitor to see the error. **HTTP 451** means Binance is not available in your region. |
| Can't open `crypto.local` | Use the IP address shown on the screen, typed with `http://`. |
| EspTouch doesn't connect | Make sure the phone is on a **2.4 GHz** network and you're using regular EspTouch mode (not V2). |
| `'xxx.h': No such file or directory` | A library is missing. Install it from Library Manager and restart the IDE. |

## Ideas for future improvements

- 3D-printed case
- Price charts on the OLED
- Price alerts
- Support for other currencies (EUR, TND...)
- Over-the-air (OTA) updates

## Disclaimer

This project displays public market data for information only. It is not financial advice. Prices may be delayed or inaccurate.

## License

This project is released under the [MIT License](LICENSE).

## Credits

- [Adafruit SSD1306](https://github.com/adafruit/Adafruit_SSD1306) and [Adafruit GFX](https://github.com/adafruit/Adafruit-GFX-Library)
- [ArduinoJson](https://arduinojson.org/) by Benoit Blanchon
- Price data from the [Binance public API](https://developers.binance.com/)
- Coin icons from [spothq/cryptocurrency-icons](https://github.com/spothq/cryptocurrency-icons)
