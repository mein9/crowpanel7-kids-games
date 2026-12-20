# CrowPanel 7" Kids Games

[![License: MITNC-1.0](https://img.shields.io/badge/License-MITNC--1.0-red.svg)](LICENSE)

Simple touchscreen games for toddlers (made for a 3-year-old), running on the
**Elecrow CrowPanel 7.0 (basic)** ESP32-S3 display. No reading needed: big
pictures, big touch targets, and a confetti party for every win.

![Home screen with Maze, Draw, Bubbles and Memory tiles, plus brightness and volume buttons](docs/home.jpg)

| Maze | Reaching the star |
|---|---|
| ![A red car at the start of a small maze, with a pink star as the goal](docs/maze.jpg) | ![Confetti and a big car celebrating a finished maze](docs/win.jpg) |

## Games

A bright sunny home screen with six big glossy tiles. A house button (top left) in each game goes back home.

- **Maze**: drag the character to the pink star. The cat, car and dino take turns,
  gliding from square to square and leaving a rainbow trail. Each win makes the
  next maze a little bigger, within the difficulty picked with **L / M / H** in
  the top bar: L grows from 3×2 to 4×3, M from 4×3 to 6×4, and H from 6×4 to 8×5.
  Movement is forgiving: the character follows the finger if it's up to two
  squares ahead along the path. Each win adds a gold star at the top.
- **Draw**: 5-finger painting with 7 rainbow colors, dark, and an eraser (switch
  colors or tap buttons even while another hand is on the screen). The
  round-arrow button clears the page. The **camera** button saves the picture
  (a green check means it's saved), and the **picture-frame** button opens the
  gallery of saved drawings, newest first. Tap one to keep drawing on it, or the
  arrow to go back. To delete one, tap the **X** in its corner (it turns red),
  then tap it again within 3 seconds. See [Saved drawings](#saved-drawings) for
  where they're kept.
- **Bubbles**: colorful bubbles float up; pop them with up to 5 fingers at once.
  Drawn off-screen first, so there's no flicker.
- **Memory**: flip two cards to find a match (star, cat, car, dino, heart, ball).
  **L / M / H** in the top bar set how many pairs: L switches between 2 and 3,
  M between 3 and 4, and H between 5 and 6. On L, a wrong pair stays face up a
  little longer.
- **Piano**: an 8-key rainbow xylophone (`C5`–`C6`) with 5-finger polyphonic
  chords and independent drag glissando, glowing key flashes, 3 fun voices
  (xylophone, bouncy boing, and silly slide), and a music-note button that plays
  *Twinkle Twinkle Little Star* and *Mary Had a Little Lamb* while lighting up
  each key in time.
- **Fireworks**: a high-contrast starry night sky rendered tear-free off-screen.
  Tap with up to 5 fingers to launch glowing rockets that burst into 4 cycling
  rainbow styles (chrysanthemum, 5-point star, double neon ring, and giant
  glowing heart), drag with multiple fingers for sparkling magic-wand fairy dust,
  or tap the center 3-star button for a 6-rocket Grand Finale salvo.

Both games remember their difficulty after the board is unplugged. Maze starts
on L and Memory on M.

## Saved drawings

Without a card, the board keeps up to **6** drawings in its own flash. With a
**microSD card** in the slot, it keeps up to **1,000** on the card, and the
gallery gets page arrows (6 drawings per page). The arrows wrap around, so
"back" from the first page jumps to the oldest drawings. Up to 12 pages show as
dots; past that, a page number like `3 / 40`. Saving past the limit drops the
oldest.

A drawing is only a few KB, so the card's size isn't what limits it: the cap
keeps the gallery quick to open. Change `SD_MAX_SAVES` in `src/main.cpp` for a
different limit.

- Use a card formatted **FAT32** (most cards up to 32 GB come that way).
- Drawings already saved in flash move onto the card the first time it's used.
- The card can go in or come out any time. The board checks for it when you
  save or open the gallery.
- Drawings are in the `kidsdraw` folder on the card. They're stored in a small
  custom format (`.kd`), not as images.
- Drawings in flash survive unplugging and reflashing.

SD slot: SPI on GPIO 10 (CS), 11 (MOSI), 12 (SCK) and 13 (MISO).

## Brightness and screen sleep

At the top left of the home screen, the sun icon and **L / M / H** set the screen
brightness. It's remembered after the board is unplugged.

With no touches, the screen dims after **2 minutes** and turns off after
**5 minutes** (the games pause while it's dark). A touch brings it back: on a
dimmed screen the touch works as normal, and the tap that wakes a dark screen
is ignored so nothing gets pressed by accident. Change `DIM_AFTER_MS` and
`OFF_AFTER_MS` in `src/main.cpp` for different timings.

## Sound

Plug a small speaker (4–8 Ω, around 1–3 W) into the board's **SPK** connector.
Sounds are generated in code with a 6-voice polyphonic I2S mixer (no audio
files): chords on the xylophone, a startup chime, a little tune as the maze
character steps, a happy jingle for every win, bubble pops (big bubbles pop
lower), card flips, a match chime, firework launches/booms, and taps on buttons.

At the top right of the home screen, **L / M / H** set the volume (Low, Medium,
High) and the **speaker button** turns sound on and off. Both settings are
remembered after the board is unplugged. Without a speaker
everything works the same, just silently.

Speaker connector: NS4168 I2S amplifier on GPIO 17 (data), 18 (LRCLK) and 42 (BCLK).

## Hardware

This is for the **basic CrowPanel 7.0**, not the CrowPanel **ADVANCE** 7.0.
They look alike but use different modules and wiring.

| | Basic 7.0 (this project) | ADVANCE 7.0 |
|---|---|---|
| Module | ESP32-S3-WROOM-1-**N4R8** | ESP32-S3-WROOM-1-N16R8 |
| Flash | **4 MB** | 16 MB |
| PSRAM | 8 MB octal | 8 MB octal |

Not sure which one you have? With [esptool](https://github.com/espressif/esptool) installed, run:

```bash
python -m esptool --chip esp32s3 flash-id
```

If it says `Detected flash size: 4MB`, you have the basic board.

**Tested on:** a board revision with a PCA9557 I/O expander at I2C `0x18` (V3.x)
that holds the GT911 touch controller's reset line. The firmware pulses it at
startup, and also works without the expander (earlier revisions), but only the
V3 board has been tested.

If firmware built for a 16 MB board was flashed onto a 4 MB board, the serial log
shows a boot loop with:

```
Detected size(4096k) smaller than the size in the binary image header(16384k)
```

The screen stays black. Flashing this project fixes it.

## Build and flash

Needs [PlatformIO](https://platformio.org/) (CLI or the VS Code extension).

```bash
pio run -t upload
```

PlatformIO finds the board's serial port (CH340) automatically. If you have
several serial ports, add `--upload-port COM3` (or `/dev/ttyUSB0`). If the board
won't connect, hold **BOOT**, tap **RESET**, and release **BOOT**.

Serial monitor (115200 baud) shows startup info, including which I2C devices were found:

```bash
pio device monitor
```

**Windows:** if the build fails with "The filename or extension is too long",
move the project to a short path such as `C:\dev\crowpanel7-kids-games`.

## Credits

- Graphics: [LovyanGFX](https://github.com/lovyan03/LovyanGFX)
- Display pin and timing settings follow Elecrow's published LovyanGFX setup for
  the CrowPanel 7.0.

## License

[MITNC-1.0](LICENSE) (`LicenseRef-MITNC-1.0`) — permissive MIT-style terms for everyone except Anthropic, PBC. See [LICENSE](LICENSE).
