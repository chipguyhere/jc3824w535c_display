# chipguy_jc3248w535c_display

A self-contained **display + touch** driver for the **JC3248W535C** — the
Guition 3.5", **320×480**, AXS15231B capacitive touchscreen built around an
ESP32-S3. It drives the display and the touch controller so you don't have to
think about either: the hardware is fixed and fully handled, leaving you to
write an **LVGL 9** app and nothing else.

The two bundled examples are the heart of the library. Each is a complete,
working **starting point** — the display, touch, and LVGL are already wired up
and running before your code gets control. You pick the one that matches how you
want to build your UI, copy it, and start replacing its placeholder UI with your
own.

---

## Installation

This library is distributed by downloading the code as a ZIP from GitHub. To
install:

1. On the GitHub project page, click **Code ▸ Download ZIP**.
2. Unzip it and move the resulting folder into your Arduino **libraries**
   directory:
   - macOS / Linux: `~/Documents/Arduino/libraries/`
   - Windows: `Documents\Arduino\libraries\`
3. Restart Arduino IDE so the examples appear in the File menu.

(Alternatively: **Sketch ▸ Include Library ▸ Add .ZIP Library…**.)

### Dependency: LVGL 9

The examples need **LVGL 9**. Install it via the Arduino **Library Manager**
(search "lvgl"). Each example sketch folder ships its own `lv_conf.h`; LVGL reads
its configuration from that file, so keep it next to the `.ino`. This library
was developed against **LVGL 9.3** (the current version SquareLine targets).

### Arduino IDE board settings

In **Tools**:

| Setting | Value |
|---|---|
| Board | **ESP32S3 Dev Module** (under *esp32*) |
| PSRAM | **OPI PSRAM** — **required** (8 MB on this board) |
| Flash Size | **16MB (128Mb)** |
| USB CDC On Boot | Enabled (so `Serial` works over USB) |

---

## The two examples — pick your starting point

Open them from **File ▸ Examples ▸ chipguy_jc3248w535c_display**. Both come up
running on the hardware immediately, so you can confirm your board works before
you change a line. They differ only in **how you author the UI**.

To turn either one into your own project, **save it under a new name**
(File ▸ Save As) so your work lives outside the library, then start editing. Each
example folder is self-contained — it carries its own `lv_setup.hpp` and
`lv_conf.h` — so a copied sketch is fully standalone.

### LvglClaudeCodeStub — write the UI yourself (by hand or with an AI)

Build the interface **in code**: directly, or by handing the sketch to an AI
coding assistant such as Claude Code.

The UI lives in a tiny `ui.h` / `ui.cpp` pair in the sketch folder. All the
hardware/LVGL setup happens before `ui_init()` is called, so `ui_init()` is a
blank canvas: it receives a live LVGL screen and you create widgets on it.

1. Open `ui.cpp` and look at `ui_init()`. The demo it ships with (a label that
   follows your finger, plus a color-cycling rectangle) is just there to prove
   the display and touch work — **delete it.**
2. In its place, build your own UI on `lv_screen_active()` using normal LVGL
   calls (`lv_label_create`, `lv_button_create`, event callbacks, …).
3. As your app grows, add more screens and helper functions, and declare the
   ones the sketch needs in `ui.h`.

Because everything except the UI is already wired up, this scaffold is ideal to
hand to **Claude Code**: point it at the sketch folder and describe the app you
want.

### Lvgl93SquarelineLauncher — design the UI visually in SquareLine Studio

Design the interface visually in [SquareLine Studio](https://squareline.io/) and
run the result on the board.

The sketch's `src/` folder holds a small **placeholder** UI in the exact file
shape a SquareLine export produces. To start your app:

1. In SquareLine Studio, create a project sized to your orientation
   (**320×480** portrait, or 480×320 landscape), **16-bit** color, with **no
   rotation or offset** — this library handles rotation, so keep the project
   unrotated.
2. Lay out your screens visually.
3. **Export ▸ UI files** (the "Arduino TFT_eSPI profile" works, among others).
4. **Replace the whole `src/` folder** with your export. Build and upload.

Treat `src/` as disposable: you overwrite it wholesale each re-export. Your own
application logic lives in the **sketch** — after calling `ui_init()`, attach
event handlers from the `.ino` to the UI objects SquareLine exposes.

---

## What the examples give you: the `lv_setup` API

Both examples wire the hardware to LVGL through one small header,
**`lv_setup.hpp`** (plus **`lv_conf.h`** for LVGL's build config). Once
`begin()` returns, you are just using plain LVGL.

```cpp
#include "lv_conf.h"
#include "lvgl.h"
#include "lv_setup.hpp"

void setup() {
    Serial.begin(115200);
    lv_setup.begin();           // initialize display + touch + LVGL (default: portrait)
    // ...build your UI on lv_screen_active() here (or call ui_init())...
}

void loop() {
    lv_timer_handler();         // let LVGL run
    delay(5);
}
```

What the header provides:

- **`lv_setup.begin(int rotation = 0)`** — call once in `setup()`. Brings up the
  AXS15231B panel, the capacitive touch, and LVGL; creates the LVGL display and a
  pointer (touch) input device and connects them. Accepts either an index
  (`0/1/2/3`) or degrees (`0/90/180/270`) — see the rotation table below.
- **`lv_setup.width()` / `lv_setup.height()`** — logical resolution for the
  active orientation (320×480 portrait, 480×320 landscape).
- **`display`** — a global display object: `display.setBacklight(0..100)`,
  `display.fillScreen(rgb565)`, `display.width()/height()` (native 320×480).
- **`lv_setup.touch()`** — the touch driver, for advanced use; normally you don't
  touch it (`lv_setup` already feeds touch into LVGL).

You don't render or flush anything yourself — LVGL does, through the callbacks
`lv_setup` installed. Your job is to create LVGL widgets and call
`lv_timer_handler()` in `loop()`.

### Rotation

| index | degrees | orientation | resolution | notes |
|---|---|---|---|---|
| `0` | `0` | portrait (native) | 320×480 | exact |
| `1` | `90` | landscape | 480×320 | software-rotated |
| `2` | `180` | portrait flipped | 320×480 | panel mirror X+Y |
| `3` | `270` | landscape flipped | 480×320 | software-rotated |

Both forms are accepted (e.g. `lv_setup.begin(1)` and `lv_setup.begin(90)` are
the same), matching the convention used by the other chipguy board libraries.
Portrait is exact. The landscape orientations are produced by rotating the frame
in software (an extra 300 KB PSRAM buffer and a per-frame rotate).

### Portable across chipguy board libraries

Because every hardware detail lives in just two files — **`lv_setup.hpp`** and
**`lv_conf.h`** — your application code is hardware-independent; it only talks to
LVGL. To move an app to a different chipguy display board, drop in that board's
`lv_setup.hpp` and `lv_conf.h` and the rest of your sketch is unchanged.
(Different boards have different resolutions, so alignment-based layouts travel
best; fixed pixel coordinates may need adjusting.)

---

## License

MIT — see [LICENSE](LICENSE).

The AXS15231B `esp_lcd` panel driver (`src/axs15231b/`) and the panel
initialization sequence are from Espressif's BSP / the board manufacturer's demo
(Apache-2.0). `lv_conf.h` is based on LVGL's template (LVGL is MIT-licensed).
