# ClawdMiner

A retired ESP32-S3 Bitcoin "lottery miner" reborn as a live Claude Code usage dashboard and a self-playing retro RPG, that still does real Bitcoin solo-lottery mining on the side.

It sits on your desk. The RPG plays itself off your real Claude usage and your real mining. Every number on screen is a real number.

![ClawdMiner running the CLAUDE USAGE dashboard](docs/clawd-hero.jpg)

## Features

- **Claude usage dashboard:** live burn-rate gauge (a coral Clawd crab that eats money faster as your $/hr climbs), this-5h-window / this-week / Fable-5 token counts, window spend, and CPU / GPU / RAM / VRAM bars.
- **Crypto Dungeon RPG:** an idle auto-battler where lifetime tokens = character level and 6 evolution tiers, $/hr burn = attack, live hashrate = mana, a real mining share = a critical hit plus loot, and finding an actual block = a full-screen legendary boss-kill takeover.
- **Real BTC solo-lottery mining:** a stratum-v1 client plus double-SHA256 nonce grind on core 1, about 20 KH/s, grounded in NerdMiner_v2. Read the honest note below before you get excited.

Short-tap the button to flip between the two screens. Long-press fires the RPG ultimate.

## Hardware

- **Board:** the cheap yellow ESP32-S3 "BTC lottery miner" novelty board (ESP32-S3-WROOM-1, 16MB flash, 8MB PSRAM). Search "ESP32-S3 NerdMiner", "ESP32-S3 1.9 lottery miner yellow", or "T-Display-S3 clone" on AliExpress / Shopee / Taobao. Look for a yellow PCB, a 1.9" color screen, a single USB-C, and two buttons.
- **Display:** ST7789, 1.9", 170x320, driven in landscape. This board is a T-Display-S3-style clone, so the display is wired to the internal (non-header) GPIOs.

> **Batch caveat (important):** these are no-name clones, and the same model from a different batch can be wired to different pins. So treat the pinout below as MY board's answer, not a guarantee for yours. If your screen comes up black with the backlight on, use the elimination method described here to find your own pins.

The display pinout that actually works on this board:

| Signal | GPIO |
|--------|------|
| SCLK   | 12   |
| MOSI   | 13   |
| CS     | 10   |
| DC     | 11   |
| RST    | 1    |
| BL (backlight) | 14 |

If your screen stays black with the backlight on, these six pins are almost certainly what you are missing. They were found by elimination: any GPIO broken out to the user header cannot be one wired internally to the display, which leaves exactly the pins above. Full detail in [docs/wiring.md](docs/wiring.md).

## Repo layout

```
firmware/   PlatformIO project (C++ / Arduino, dual-core FreeRTOS, Arduino_GFX)
host/       PC-side pusher that reads Claude usage and POSTs it to the board
docs/       wiring + flashing notes
```

## Flash steps

1. **Wipe the factory MicroPython image** so it does not fight the new firmware:
   ```
   python -m esptool --chip esp32s3 erase-flash
   ```
2. **Set your secrets.** Copy the example and fill it in:
   ```
   cp firmware/src/secrets.h.example firmware/src/secrets.h
   ```
   Set your WiFi SSID and password (2.4GHz), and a **Bitcoin mainnet payout address** (where a block reward would go in the astronomically unlikely event you ever find one).
3. **Build and upload:**
   ```
   cd firmware
   pio run -t upload
   ```

## Host setup

The board cannot compute your Claude usage itself, so a tiny PC-side service does it and pushes the result over WiFi.

1. Install [ccusage](https://github.com/ryoppippi/ccusage) (reads your local Claude Code usage).
2. Run the pusher:
   ```
   python host/claude-usage-push.py
   ```
   It reads usage via ccusage and POSTs a small JSON blob to the board at `:8788` roughly every 15 seconds. Point it at your board's IP (or the mDNS name `clawd.local`) in the script. The board just renders whatever it receives.

> **The push port has no authentication.** Anyone on the same network can send numbers to the display. Run it on a network you trust and do not forward port 8788.

> **On the dollar figures:** the usage amounts shown are API-equivalent value, meaning what the same usage would cost at pay-per-use API pricing. On a flat subscription you do not actually pay those amounts. The gauge is there to give idle compute a face, not to bill you.

## Architecture

Dual-core, and the two cores stay out of each other's way:

- **Core 1: mining.** A stratum-v1 client plus a double-SHA256 nonce grind. Pure compute, no display or network chatter.
- **Core 0: everything the human sees.** WiFi, the usage-push receiver on `:8788`, the ST7789 display via Arduino_GFX over a hand-rolled PSRAM framebuffer, and the RPG state machine.

Data flow: the PC pusher sends usage JSON to core 0 over WiFi. Core 1 reports live hashrate and any accepted shares up to core 0. Core 0 folds both real feeds (usage plus mining) into the dashboard and the RPG, so nothing on screen is faked or simulated.

## About the mining (read this)

This is honest framing, and it is not optional.

An ESP32 mines at roughly 20 KH/s in this build (software SHA256; a hardware-SHA path could reach about 56 to 78 KH/s later). The Bitcoin network runs at roughly 700 EH/s. Your realistic chance of ever finding a block is astronomically small, effectively never across many lifetimes.

So do not read this as income. **ClawdMiner will never make money, and it is not meant to.** The board draws about half a watt, which makes a block a near-free lottery ticket. The value here is the dashboard and the desk pet, a way to give idle compute a face. If it ever did hit, that is a story, not a business plan.

(We also looked at mining on a desktop RTX 3060 Ti and rejected it: after electricity it is net-negative. Included here only so nobody thinks it is the smarter move.)

The mining core is built on and credits **[NerdMiner_v2](https://github.com/BitMaker-hub/NerdMiner_v2)**.

## Credits

- **[Arduino_GFX](https://github.com/moononournation/Arduino_GFX)** for the ST7789 display driver.
- **[NerdMiner_v2](https://github.com/BitMaker-hub/NerdMiner_v2)** as the mining-core reference.
- **[ccusage](https://github.com/ryoppippi/ccusage)** for reading local Claude Code usage.

## License

MIT.
