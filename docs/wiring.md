# ClawdMiner: wiring and flashing

Hardware and bring-up notes for the "yellow BTC lottery miner" board (a cheap ESP32-S3 novelty miner with a 1.9" ST7789 screen) reborn as ClawdMiner.

## Board

- MCU: ESP32-S3-WROOM-1, N16R8 (16 MB QIO flash, 8 MB OCTAL PSRAM)
- Display: ST7789, 1.9 inch, 170x320 native portrait, driven in landscape
- USB serial: onboard CH340C (external UART0, NOT native USB-CDC). Shows up as a COM port (COM4 on this build).
- Two tactile buttons on the header edge: one is GPIO0 (usable), the other is hardware RESET/EN (not a GPIO, you cannot read it in software).

## ST7789 pinout

The display is wired to the S3 on a fixed set of internal GPIOs. These are the values baked into `firmware/src/config.h`.

| Signal | GPIO | Notes |
|--------|------|-------|
| SCLK   | 12   | SPI clock |
| MOSI   | 13   | SPI data (SDA) |
| CS     | 10   | chip select |
| DC     | 11   | data/command |
| RST    | 1    | reset |
| BL     | 14   | backlight, active-high, drive HIGH to light |
| MISO   | none | display is write-only, no read line (-1 / not defined) |

Buttons:

| Button | Maps to | Notes |
|--------|---------|-------|
| Button A | GPIO0 | the ONE usable button. Active-low with internal pull-up. Short tap flips pages, long-press (>= 600 ms) on the RPG page fires the ULTIMATE. |
| Button B | hardware RESET (EN) | pulls the reset line, not readable in firmware. Also used to enter ROM download mode (see flashing). |

SPI runs at 40 MHz (matches the original MicroPython build).

## Display geometry (the fiddly bits)

The panel is a 170x320 portrait glass with the visible window offset inside a taller GRAM. Get these wrong and you get a shifted image, wrong colors, or a mirror.

- Orientation: landscape, so the usable area is 320 wide by 170 tall.
- Row offset: the visible rows start at row 35 inside a 240-row GRAM (RASET window 35..204). In `config.h` this is `YOFF = 35` / `COL_OFFSET = 35`.
- Color inversion: ON. The ST7789 needs INVON (command 0x21), set via `ips = true` in Arduino_GFX. Without it, colors invert.
- MADCTL: 0x36 = 0x60 for this rotation.
- Rotation: `PANEL_ROTATION = 1`. If the image comes up mirrored or upside down on your board revision, try rotation 3 (the only thing that changes between the two common clone revisions).
- Byte order: the panel wants big-endian RGB565 on the wire. The PSRAM framebuffer is raw little-endian `uint16_t`, so every color constant in `config.h` is pre-byte-swapped via `swrgb()` and blitted as-is. Do NOT swap again at draw time.

Driver: ST7789 via Arduino_GFX, full-frame PSRAM canvas blit.

## How the pins were actually found

Worth recording, because it is the whole reason this project exists.

The screen shipped dead black. A prior agent spent an entire night brute-forcing SPI pin combinations, wrote about 50 test scripts, and got stuck at "backlight on, screen black." Reading back its own logs later showed it had briefly drawn real text to the panel once, then misattributed that success to the wrong pin set and spent the rest of the night faithfully reproducing the failure.

The fix did not come from more guessing. It came from one photo of the BACK of the board. The header exposes a set of GPIOs on labeled silkscreen. Logic: any GPIO broken out to the user header cannot be the one wired internally to the display. By elimination, the display had to be on the 10 GPIOs that are NOT on the header. Cross-referencing those against a T-Display-S3 clone pinout gave the exact assignment above. First flash after that: the screen lit.

Lesson: in hardware debugging, one photo of physical evidence beat a night of guessing, and an agent that misattributes its own success will iterate away from the answer.

## Flashing

Run these from the `firmware/` directory (PowerShell or Git Bash). Replace `COM4` with your port.

### 0. Erase the stock firmware first (REQUIRED)

The board ships with MicroPython, whose partition table differs from ours. Erase it before the first flash. esptool is available as a Python module here:

```
python -m esptool --chip esp32s3 --port COM4 --baud 921600 erase-flash
```

Notes:
- esptool 5.x uses hyphens (`erase-flash`). The old underscore alias (`erase_flash`) still works.
- If the CH340C errors out at 921600, drop `--baud` to 460800.
- If auto-reset fails to enter download mode: HOLD the GPIO0 button, tap the RESET/EN button, then release GPIO0. That forces ROM download mode. Rerun the erase.

### 1. Build

```
pio run
```

### 2. Flash (bootloader + partitions + app)

```
pio run -t upload --upload-port COM4
```

### 3. Serial monitor (115200 over the CH340C)

```
pio device monitor -p COM4 -b 115200
```

One-shot build, flash, monitor:

```
pio run -t upload -t monitor --upload-port COM4
```

### Display-only smoke test

To bring up the screen without starting the mining task, build with mining disabled:

```
pio run -t upload --upload-port COM4 -DENABLE_MINING=0
```

## Secrets: WiFi and BTC address

Real WiFi credentials and your Bitcoin address live in `firmware/src/secrets.h`, which is gitignored and never committed. The repo ships `firmware/src/secrets.h.example` with placeholders. If `secrets.h` is absent the build still compiles against the placeholders (it just will not connect until you fill it in).

1. Copy the example:

```
cp firmware/src/secrets.h.example firmware/src/secrets.h
```

2. Edit `firmware/src/secrets.h`:

```c
#define CLAWD_WIFI_SSID   "your_2.4GHz_ssid"     // ESP32 has no 5GHz radio
#define CLAWD_WIFI_PASS   "your_wifi_password"
#define CLAWD_BTC_ADDRESS "bc1qyour_real_mainnet_address"
```

Notes:
- The WiFi must be a 2.4 GHz network. The ESP32-S3 has no 5 GHz radio.
- Use a Bitcoin MAINNET payout address you control (bc1q..., or a legacy 1.../3... address). Not a wrapped-BTC or exchange-internal address. On the astronomically unlikely event of a solo block, the reward pays here.
- After flashing, the board joins your WiFi and advertises `clawd.local` via mDNS.

## Mining and the PC push (context)

- Mining: solo lottery over stratum v1. Default pool `public-pool.io:3333`, alternate `solo.ckpool.org:3333`. Username is `<BTC_ADDRESS>.clawd`, password `x`. Core 1 runs the double-SHA256 grind only, at roughly 20 KH/s (software SHA256; higher with hardware SHA later). This is a near-free lottery ticket against a ~700 EH/s network, not an income source.
- Usage dashboard: the board cannot compute Claude usage itself. A small PC-side script (`host/claude-usage-push.py`) reads local Claude Code usage via `ccusage` plus host CPU/GPU/RAM, and POSTs JSON to the board on port 8788 (`http://<board-ip>:8788/`) about every 15 to 60s. Targets try the last known IP first, then `clawd.local`. Outbound only, so no inbound firewall rule is needed on the PC.

## Credits and license

Mining core is grounded in NerdMiner_v2 (stratum client and SHA256d grind reference). MIT licensed.
