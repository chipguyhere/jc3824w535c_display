/*
 * AXS15231B QSPI display driver for the JC3248W535C ESP32-S3 touchscreen.
 * 320x480 QSPI panel.  See the header for the column-0 hardware quirk.
 */

#ifdef ARDUINO_ESP32S3_DEV // build gate — header already has #error for wrong board

#include "chipguy_jc3248w535c_display.h"
#include "axs15231b/esp_lcd_axs15231b.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_io.h"
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_heap_caps.h"

static const char *TAG = "JC3248W535C";

// Pin definitions for the JC3248W535C (Guition 3.5" AXS15231B board).
#define LCD_QSPI_HOST    SPI2_HOST
#define LCD_PIN_CS       GPIO_NUM_45
#define LCD_PIN_PCLK     GPIO_NUM_47
#define LCD_PIN_DATA0    GPIO_NUM_21
#define LCD_PIN_DATA1    GPIO_NUM_48
#define LCD_PIN_DATA2    GPIO_NUM_40
#define LCD_PIN_DATA3    GPIO_NUM_39
#define LCD_PIN_RST      GPIO_NUM_NC   // no dedicated reset pin on this board
#define LCD_PIN_BL       GPIO_NUM_1    // backlight, active HIGH

#define LCD_WIDTH        (chipguy_jc3248w535c_display::LCD_WIDTH)
#define LCD_HEIGHT       (chipguy_jc3248w535c_display::LCD_HEIGHT)

// Backlight PWM (active high: duty 0 = off, max = full brightness).
#define BL_LEDC_TIMER    LEDC_TIMER_1
#define BL_LEDC_CHANNEL  LEDC_CHANNEL_1
#define BL_LEDC_FREQ     20000
#define BL_LEDC_DUTY_RES LEDC_TIMER_10_BIT
#define BL_LEDC_MAX_DUTY 1023

// Vendor-specific AXS15231B initialization for the JC3248W535C 320x480 panel.
// Lifted from the manufacturer's DEMO_LVGL BSP (Espressif, Apache-2.0).  These
// are power/gamma/timing registers from the panel datasheet; the panel will not
// display correctly without them.  Note there is no 0x29 (display on) here — we
// turn the display on explicitly with esp_lcd_panel_disp_on_off() after init.
static const axs15231b_lcd_init_cmd_t lcd_init_cmds[] = {
    {0xBB, (uint8_t[]){0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x5A, 0xA5}, 8, 0},
    {0xA0, (uint8_t[]){0xC0, 0x10, 0x00, 0x02, 0x00, 0x00, 0x04, 0x3F, 0x20, 0x05, 0x3F, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00}, 17, 0},
    {0xA2, (uint8_t[]){0x30, 0x3C, 0x24, 0x14, 0xD0, 0x20, 0xFF, 0xE0, 0x40, 0x19, 0x80, 0x80, 0x80, 0x20, 0xf9, 0x10, 0x02, 0xff, 0xff, 0xF0, 0x90, 0x01, 0x32, 0xA0, 0x91, 0xE0, 0x20, 0x7F, 0xFF, 0x00, 0x5A}, 31, 0},
    {0xD0, (uint8_t[]){0xE0, 0x40, 0x51, 0x24, 0x08, 0x05, 0x10, 0x01, 0x20, 0x15, 0x42, 0xC2, 0x22, 0x22, 0xAA, 0x03, 0x10, 0x12, 0x60, 0x14, 0x1E, 0x51, 0x15, 0x00, 0x8A, 0x20, 0x00, 0x03, 0x3A, 0x12}, 30, 0},
    {0xA3, (uint8_t[]){0xA0, 0x06, 0xAa, 0x00, 0x08, 0x02, 0x0A, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x55, 0x55}, 22, 0},
    {0xC1, (uint8_t[]){0x31, 0x04, 0x02, 0x02, 0x71, 0x05, 0x24, 0x55, 0x02, 0x00, 0x41, 0x00, 0x53, 0xFF, 0xFF, 0xFF, 0x4F, 0x52, 0x00, 0x4F, 0x52, 0x00, 0x45, 0x3B, 0x0B, 0x02, 0x0d, 0x00, 0xFF, 0x40}, 30, 0},
    {0xC3, (uint8_t[]){0x00, 0x00, 0x00, 0x50, 0x03, 0x00, 0x00, 0x00, 0x01, 0x80, 0x01}, 11, 0},
    {0xC4, (uint8_t[]){0x00, 0x24, 0x33, 0x80, 0x00, 0xea, 0x64, 0x32, 0xC8, 0x64, 0xC8, 0x32, 0x90, 0x90, 0x11, 0x06, 0xDC, 0xFA, 0x00, 0x00, 0x80, 0xFE, 0x10, 0x10, 0x00, 0x0A, 0x0A, 0x44, 0x50}, 29, 0},
    {0xC5, (uint8_t[]){0x18, 0x00, 0x00, 0x03, 0xFE, 0x3A, 0x4A, 0x20, 0x30, 0x10, 0x88, 0xDE, 0x0D, 0x08, 0x0F, 0x0F, 0x01, 0x3A, 0x4A, 0x20, 0x10, 0x10, 0x00}, 23, 0},
    {0xC6, (uint8_t[]){0x05, 0x0A, 0x05, 0x0A, 0x00, 0xE0, 0x2E, 0x0B, 0x12, 0x22, 0x12, 0x22, 0x01, 0x03, 0x00, 0x3F, 0x6A, 0x18, 0xC8, 0x22}, 20, 0},
    {0xC7, (uint8_t[]){0x50, 0x32, 0x28, 0x00, 0xa2, 0x80, 0x8f, 0x00, 0x80, 0xff, 0x07, 0x11, 0x9c, 0x67, 0xff, 0x24, 0x0c, 0x0d, 0x0e, 0x0f}, 20, 0},
    {0xC9, (uint8_t[]){0x33, 0x44, 0x44, 0x01}, 4, 0},
    {0xCF, (uint8_t[]){0x2C, 0x1E, 0x88, 0x58, 0x13, 0x18, 0x56, 0x18, 0x1E, 0x68, 0x88, 0x00, 0x65, 0x09, 0x22, 0xC4, 0x0C, 0x77, 0x22, 0x44, 0xAA, 0x55, 0x08, 0x08, 0x12, 0xA0, 0x08}, 27, 0},
    {0xD5, (uint8_t[]){0x40, 0x8E, 0x8D, 0x01, 0x35, 0x04, 0x92, 0x74, 0x04, 0x92, 0x74, 0x04, 0x08, 0x6A, 0x04, 0x46, 0x03, 0x03, 0x03, 0x03, 0x82, 0x01, 0x03, 0x00, 0xE0, 0x51, 0xA1, 0x00, 0x00, 0x00}, 30, 0},
    {0xD6, (uint8_t[]){0x10, 0x32, 0x54, 0x76, 0x98, 0xBA, 0xDC, 0xFE, 0x93, 0x00, 0x01, 0x83, 0x07, 0x07, 0x00, 0x07, 0x07, 0x00, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x00, 0x84, 0x00, 0x20, 0x01, 0x00}, 30, 0},
    {0xD7, (uint8_t[]){0x03, 0x01, 0x0b, 0x09, 0x0f, 0x0d, 0x1E, 0x1F, 0x18, 0x1d, 0x1f, 0x19, 0x40, 0x8E, 0x04, 0x00, 0x20, 0xA0, 0x1F}, 19, 0},
    {0xD8, (uint8_t[]){0x02, 0x00, 0x0a, 0x08, 0x0e, 0x0c, 0x1E, 0x1F, 0x18, 0x1d, 0x1f, 0x19}, 12, 0},
    {0xD9, (uint8_t[]){0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F}, 12, 0},
    {0xDD, (uint8_t[]){0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F}, 12, 0},
    {0xDF, (uint8_t[]){0x44, 0x73, 0x4B, 0x69, 0x00, 0x0A, 0x02, 0x90}, 8, 0},
    {0xE0, (uint8_t[]){0x3B, 0x28, 0x10, 0x16, 0x0c, 0x06, 0x11, 0x28, 0x5c, 0x21, 0x0D, 0x35, 0x13, 0x2C, 0x33, 0x28, 0x0D}, 17, 0},
    {0xE1, (uint8_t[]){0x37, 0x28, 0x10, 0x16, 0x0b, 0x06, 0x11, 0x28, 0x5C, 0x21, 0x0D, 0x35, 0x14, 0x2C, 0x33, 0x28, 0x0F}, 17, 0},
    {0xE2, (uint8_t[]){0x3B, 0x07, 0x12, 0x18, 0x0E, 0x0D, 0x17, 0x35, 0x44, 0x32, 0x0C, 0x14, 0x14, 0x36, 0x3A, 0x2F, 0x0D}, 17, 0},
    {0xE3, (uint8_t[]){0x37, 0x07, 0x12, 0x18, 0x0E, 0x0D, 0x17, 0x35, 0x44, 0x32, 0x0C, 0x14, 0x14, 0x36, 0x32, 0x2F, 0x0F}, 17, 0},
    {0xE4, (uint8_t[]){0x3B, 0x07, 0x12, 0x18, 0x0E, 0x0D, 0x17, 0x39, 0x44, 0x2E, 0x0C, 0x14, 0x14, 0x36, 0x3A, 0x2F, 0x0D}, 17, 0},
    {0xE5, (uint8_t[]){0x37, 0x07, 0x12, 0x18, 0x0E, 0x0D, 0x17, 0x39, 0x44, 0x2E, 0x0C, 0x14, 0x14, 0x36, 0x3A, 0x2F, 0x0F}, 17, 0},
    {0xA4, (uint8_t[]){0x85, 0x85, 0x95, 0x82, 0xAF, 0xAA, 0xAA, 0x80, 0x10, 0x30, 0x40, 0x40, 0x20, 0xFF, 0x60, 0x30}, 16, 0},
    {0xA4, (uint8_t[]){0x85, 0x85, 0x95, 0x85}, 4, 0},
    {0xBB, (uint8_t[]){0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, 8, 0},
    {0x13, (uint8_t[]){0x00}, 0, 0},
    {0x11, (uint8_t[]){0x00}, 0, 120},
    {0x2C, (uint8_t[]){0x00, 0x00, 0x00, 0x00}, 4, 0},
};

// ISR callback: a QSPI color transfer finished.  Releases the flush semaphore.
static bool IRAM_ATTR on_color_trans_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *edata, void *user_ctx)
{
    SemaphoreHandle_t sem = (SemaphoreHandle_t)user_ctx;
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;
    xSemaphoreGiveFromISR(sem, &xHigherPriorityTaskWoken);
    return (xHigherPriorityTaskWoken == pdTRUE);
}

chipguy_jc3248w535c_display::chipguy_jc3248w535c_display()
{
}

bool chipguy_jc3248w535c_display::begin()
{
    // 1. Initialize the QSPI bus.
    const spi_bus_config_t buscfg = AXS15231B_PANEL_BUS_QSPI_CONFIG(
        LCD_PIN_PCLK, LCD_PIN_DATA0, LCD_PIN_DATA1, LCD_PIN_DATA2, LCD_PIN_DATA3,
        LCD_WIDTH * LCD_HEIGHT * 2);
    ESP_ERROR_CHECK(spi_bus_initialize(LCD_QSPI_HOST, &buscfg, SPI_DMA_CH_AUTO));
    ESP_LOGI(TAG, "QSPI bus initialized");

    // 2. Flush-synchronization semaphore.  Give once so the first transfer
    //    doesn't block.
    _flush_sem = xSemaphoreCreateBinary();
    if (!_flush_sem) {
        ESP_LOGE(TAG, "Failed to create flush semaphore");
        return false;
    }
    xSemaphoreGive(_flush_sem);

    // 3. Panel IO with the color-transfer-done ISR.
    const esp_lcd_panel_io_spi_config_t io_config = AXS15231B_PANEL_IO_QSPI_CONFIG(
        LCD_PIN_CS, on_color_trans_done, (void *)_flush_sem);
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_QSPI_HOST, &io_config, &_io_handle));
    ESP_LOGI(TAG, "Panel IO created");

    // 4. Create the AXS15231B panel with the vendor init sequence.
    const axs15231b_vendor_config_t vendor_config = {
        .init_cmds = lcd_init_cmds,
        .init_cmds_size = sizeof(lcd_init_cmds) / sizeof(lcd_init_cmds[0]),
        .flags = {
            .use_qspi_interface = 1,
        },
    };
    const esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = LCD_PIN_RST,   // GPIO_NUM_NC: reset via software (SWRESET)
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
        .vendor_config = (void *)&vendor_config,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_axs15231b(_io_handle, &panel_config, &_panel_handle));

    // 5. Reset + run the init sequence, then turn the display on.
    ESP_ERROR_CHECK(esp_lcd_panel_reset(_panel_handle));
    esp_err_t ret = esp_lcd_panel_init(_panel_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Panel init failed: %s", esp_err_to_name(ret));
        return false;
    }
    // NOTE: this AXS15231B driver's disp_on_off handler has INVERTED semantics
    // vs. the ESP-IDF convention — its bool means "off", not "on".  So passing
    // false here issues DISPON (0x29) and actually turns the display ON.  This
    // matches the manufacturer BSP, which also calls it with false.  Passing
    // true would send DISPOFF and leave the panel dark with the backlight lit.
    esp_lcd_panel_disp_on_off(_panel_handle, false);
    ESP_LOGI(TAG, "Panel initialized (%dx%d)", LCD_WIDTH, LCD_HEIGHT);

    // 6. DMA transfer buffer (one row chunk).
    _dma_buf = (uint16_t *)heap_caps_malloc(DMA_BUF_SIZE, MALLOC_CAP_DMA);
    if (!_dma_buf) {
        ESP_LOGE(TAG, "Failed to allocate DMA buffer (%d bytes)", (int)DMA_BUF_SIZE);
        return false;
    }
    ESP_LOGI(TAG, "DMA buffer allocated (%d bytes)", (int)DMA_BUF_SIZE);

    // 7. Backlight PWM (active high: duty 0 = off, BL_LEDC_MAX_DUTY = full).
    ledc_timer_config_t bl_timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = BL_LEDC_DUTY_RES,
        .timer_num = BL_LEDC_TIMER,
        .freq_hz = BL_LEDC_FREQ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&bl_timer));

    ledc_channel_config_t bl_channel = {
        .gpio_num = LCD_PIN_BL,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = BL_LEDC_CHANNEL,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = BL_LEDC_TIMER,
        .duty = 0, // start off; turned on below unless in manual mode
        .hpoint = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&bl_channel));

    if (!_manualBacklight) {
        setBacklight(100);
    }
    ESP_LOGI(TAG, "Backlight initialized%s", _manualBacklight ? " (manual mode)" : "");

    return true;
}

void chipguy_jc3248w535c_display::setRotation(int degrees) {
    if (!_panel_handle) return;
    _rotation = degrees;
    // Only 0 and 180 act at the panel level (mirror X+Y).  Landscape is handled
    // by software rotation in lv_setup, so anything other than 180 is treated
    // as the un-mirrored native orientation here.
    if (degrees == 180) {
        esp_lcd_panel_mirror(_panel_handle, true, true);
    } else {
        esp_lcd_panel_mirror(_panel_handle, false, false);
    }
}

void chipguy_jc3248w535c_display::setBacklight(int percentage) {
    // Called before begin(): defer — flag manual mode so begin() leaves the
    // backlight off after wiring up the PWM.
    if (!_panel_handle) {
        _manualBacklight = true;
        return;
    }
    if (percentage < 0) percentage = 0;
    if (percentage > 100) percentage = 100;
    uint32_t duty = (uint32_t)BL_LEDC_MAX_DUTY * percentage / 100; // active high
    ledc_set_duty(LEDC_LOW_SPEED_MODE, BL_LEDC_CHANNEL, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, BL_LEDC_CHANNEL);
}

void chipguy_jc3248w535c_display::fillScreen(uint16_t color) {
    if (!_panel_handle || !_flush_sem || !_dma_buf) return;
    // Byte-swap to the big-endian order the panel expects.
    uint16_t be = (uint16_t)((color << 8) | (color >> 8));
    const int dma_pixels = LCD_WIDTH * CHUNK_ROWS;
    for (int i = 0; i < dma_pixels; i++) _dma_buf[i] = be;
    // Full-width row chunks, starting at row 0 (required by the AXS15231B).
    for (int y = 0; y < LCD_HEIGHT; y += CHUNK_ROWS) {
        xSemaphoreTake(_flush_sem, portMAX_DELAY);
        int y_end = y + CHUNK_ROWS;
        if (y_end > LCD_HEIGHT) y_end = LCD_HEIGHT;
        esp_lcd_panel_draw_bitmap(_panel_handle, 0, y, LCD_WIDTH, y_end, _dma_buf);
    }
    xSemaphoreTake(_flush_sem, portMAX_DELAY);
    xSemaphoreGive(_flush_sem);
}

#endif // ARDUINO_ESP32S3_DEV
