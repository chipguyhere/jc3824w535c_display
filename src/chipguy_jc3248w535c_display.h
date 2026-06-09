/*
 * AXS15231B QSPI display driver for the JC3248W535C ESP32-S3 touchscreen.
 *
 * The JC3248W535C ("Guition" 3.5" capacitive board) carries an AXS15231B
 * controller driving a 320x480 panel over a 4-bit QSPI bus, plus an AXS15231B
 * capacitive touch controller on I2C.  This library drives both; the touch half
 * lives in the companion chipguy_jc3248w535c_touch driver in this same library.
 *
 * IMPORTANT hardware quirk: the AXS15231B will only accept pixel writes that
 * begin at column 0 and span the full panel width (viewed in native portrait).
 * Drawing into an arbitrary sub-rectangle corrupts the panel.  Because of that
 * this driver does not expose a partial flushRegion(); instead LVGL renders the
 * whole frame and we push it as a sequence of full-width row chunks starting at
 * row 0.  See lv_setup.hpp in the examples for the LVGL plumbing.
 *
 * Board wiring (fixed on the JC3248W535C):
 *   QSPI: CS 45  PCLK 47  D0 21  D1 48  D2 40  D3 39   (no RST pin, TE 38)
 *   Backlight 1 (active HIGH)   Touch I2C: SDA 4  SCL 8
 */

#pragma once

#ifndef ARDUINO_ESP32S3_DEV
#error "This library requires the ESP32-S3. Select 'ESP32S3 Dev Module' in Arduino IDE (with OPI PSRAM enabled)."
#endif

// The AXS15231B's column-0 restriction forces full-frame rendering, and the
// 320x480x2 = 300 KB frame buffer only fits in PSRAM.  Require it up front.
#ifndef BOARD_HAS_PSRAM
#error "This library requires PSRAM. In Arduino IDE set PSRAM to 'OPI PSRAM' under Tools."
#endif

#include <Arduino.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_io.h"

class chipguy_jc3248w535c_display {
public:
    chipguy_jc3248w535c_display();

    // Bring up the QSPI bus, the AXS15231B panel, and the backlight.
    // Returns false if any stage failed.
    bool begin();

    // Flip the panel 180 degrees via the controller's MADCTL (mirror X+Y).
    // Only 0 and 180 are supported at the panel level; landscape orientations
    // are produced by software rotation in lv_setup.  Call after begin().
    void setRotation(int degrees);
    int getRotation() const { return _rotation; }

    // Native (portrait) panel geometry.  These never change; lv_setup reports
    // the logical resolution for the active orientation.
    int16_t width() const { return LCD_WIDTH; }
    int16_t height() const { return LCD_HEIGHT; }

    // Backlight brightness, 0..100 (active HIGH on this board).  Calling this
    // before begin() puts the backlight in "manual" mode: begin() will wire up
    // the PWM but leave the backlight off, so the caller can turn it on only
    // after the first frame is flushed (avoids showing uninitialized GRAM).
    void setBacklight(int percentage);
    void setBacklight(bool on) { setBacklight(on ? 100 : 0); }

    // Fill the whole screen with one RGB565 color (handy for bring-up tests).
    // Pixels are sent big-endian as the panel expects.
    void fillScreen(uint16_t color);

    // For LVGL integration (see lv_setup.hpp).  The flush callback copies each
    // full-width row chunk into the DMA buffer and hands it to the panel,
    // serializing on the flush semaphore.
    esp_lcd_panel_handle_t getPanelHandle() { return _panel_handle; }
    SemaphoreHandle_t getFlushSemaphore() { return _flush_sem; }
    uint16_t *getTransferBuffer() { return _dma_buf; }

    static constexpr int LCD_WIDTH  = 320;
    static constexpr int LCD_HEIGHT = 480;

    // Rows pushed per DMA transfer.  480 / 60 = 8 chunks per frame.
    static constexpr int CHUNK_ROWS = 60;
    static constexpr size_t DMA_BUF_SIZE   = LCD_WIDTH * CHUNK_ROWS * 2;
    static constexpr size_t FRAME_BUF_SIZE = LCD_WIDTH * LCD_HEIGHT * 2;

private:
    esp_lcd_panel_handle_t _panel_handle = nullptr;
    esp_lcd_panel_io_handle_t _io_handle = nullptr;
    SemaphoreHandle_t _flush_sem = nullptr;
    uint16_t *_dma_buf = nullptr;
    int _rotation = 0;
    bool _manualBacklight = false; // true if setBacklight() was called before begin()
};
