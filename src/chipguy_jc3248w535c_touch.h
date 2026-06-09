/*
 * AXS15231B capacitive touch driver for the JC3248W535C ESP32-S3 touchscreen.
 *
 * The same AXS15231B that drives the display also exposes a capacitive touch
 * interface, here read over I2C (SDA 4, SCL 8 on this board).  This file embeds
 * a tiny subset of Espressif's esp_lcd_touch interface so the library is fully
 * self-contained — no external touch dependency.
 *
 * read() returns the raw native (portrait) coordinates: x in 0..319,
 * y in 0..479.  lv_setup applies the rotation transform to match the display.
 */

#pragma once

#ifndef ARDUINO_ESP32S3_DEV
#error "This library requires the ESP32-S3. Select 'ESP32S3 Dev Module' in Arduino IDE (with OPI PSRAM enabled)."
#endif

// The companion display driver renders full frames into a 300 KB PSRAM buffer;
// require PSRAM here too so the whole library shares one consistent gate.
#ifndef BOARD_HAS_PSRAM
#error "This library requires PSRAM. In Arduino IDE set PSRAM to 'OPI PSRAM' under Tools."
#endif

#include <Arduino.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_lcd_panel_io.h"

#define TOUCH_MAX_POINTS  1

// Forward declarations for the internal esp_lcd_touch types.
typedef struct esp_lcd_touch_s esp_lcd_touch_t;
typedef esp_lcd_touch_t *esp_lcd_touch_handle_t;

typedef void (*esp_lcd_touch_interrupt_callback_t)(esp_lcd_touch_handle_t tp);

typedef struct {
    uint16_t x_max;
    uint16_t y_max;
    gpio_num_t rst_gpio_num;
    gpio_num_t int_gpio_num;
    struct {
        unsigned int reset: 1;
        unsigned int interrupt: 1;
    } levels;
    struct {
        unsigned int swap_xy: 1;
        unsigned int mirror_x: 1;
        unsigned int mirror_y: 1;
    } flags;
    void (*process_coordinates)(esp_lcd_touch_handle_t tp, uint16_t *x, uint16_t *y, uint16_t *strength, uint8_t *point_num, uint8_t max_point_num);
    esp_lcd_touch_interrupt_callback_t interrupt_callback;
    void *user_data;
    void *driver_data;
} esp_lcd_touch_config_t;

typedef struct {
    uint8_t points;
    struct {
        uint16_t x;
        uint16_t y;
        uint16_t strength;
    } coords[TOUCH_MAX_POINTS];
    portMUX_TYPE lock;
} esp_lcd_touch_data_t;

struct esp_lcd_touch_s {
    esp_err_t (*enter_sleep)(esp_lcd_touch_handle_t tp);
    esp_err_t (*exit_sleep)(esp_lcd_touch_handle_t tp);
    esp_err_t (*read_data)(esp_lcd_touch_handle_t tp);
    bool (*get_xy)(esp_lcd_touch_handle_t tp, uint16_t *x, uint16_t *y, uint16_t *strength, uint8_t *point_num, uint8_t max_point_num);
    esp_err_t (*set_swap_xy)(esp_lcd_touch_handle_t tp, bool swap);
    esp_err_t (*get_swap_xy)(esp_lcd_touch_handle_t tp, bool *swap);
    esp_err_t (*set_mirror_x)(esp_lcd_touch_handle_t tp, bool mirror);
    esp_err_t (*get_mirror_x)(esp_lcd_touch_handle_t tp, bool *mirror);
    esp_err_t (*set_mirror_y)(esp_lcd_touch_handle_t tp, bool mirror);
    esp_err_t (*get_mirror_y)(esp_lcd_touch_handle_t tp, bool *mirror);
    esp_err_t (*del)(esp_lcd_touch_handle_t tp);
    esp_lcd_touch_config_t config;
    esp_lcd_panel_io_handle_t io;
    esp_lcd_touch_data_t data;
};

// Minimal esp_lcd_touch public API used by the LVGL glue.
esp_err_t esp_lcd_touch_read_data(esp_lcd_touch_handle_t tp);
bool esp_lcd_touch_get_coordinates(esp_lcd_touch_handle_t tp, uint16_t *x, uint16_t *y, uint16_t *strength, uint8_t *point_num, uint8_t max_point_num);
esp_err_t esp_lcd_touch_del(esp_lcd_touch_handle_t tp);

// Simple C++ wrapper.
class chipguy_jc3248w535c_touch {
public:
    chipguy_jc3248w535c_touch(
        gpio_num_t sda = GPIO_NUM_4,
        gpio_num_t scl = GPIO_NUM_8,
        gpio_num_t rst = GPIO_NUM_NC,
        uint16_t x_max = 320,
        uint16_t y_max = 480);

    bool begin();

    // Read the current touch point.  Returns true if pressed, with x,y set to
    // the first point in native (portrait) coordinates.
    bool read(uint16_t &x, uint16_t &y);

    // Raw handle, for driving an LVGL pointer indev directly.
    esp_lcd_touch_handle_t getHandle() { return _tp_handle; }

private:
    gpio_num_t _sda;
    gpio_num_t _scl;
    gpio_num_t _rst;
    uint16_t _x_max;
    uint16_t _y_max;
    esp_lcd_touch_handle_t _tp_handle = nullptr;
    i2c_master_bus_handle_t _i2c_bus = nullptr;
};
