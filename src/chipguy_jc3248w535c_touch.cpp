/*
 * AXS15231B capacitive touch driver for the JC3248W535C ESP32-S3 touchscreen.
 */

#ifdef ARDUINO_ESP32S3_DEV // build gate — header already has #error for wrong board

#include "chipguy_jc3248w535c_touch.h"
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_system.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_heap_caps.h"

static const char *TAG_AXS = "AXS15231B_TP";

/*******************************************************************************
 * esp_lcd_touch shim
 ******************************************************************************/

esp_err_t esp_lcd_touch_read_data(esp_lcd_touch_handle_t tp) {
    assert(tp != NULL);
    assert(tp->read_data != NULL);
    return tp->read_data(tp);
}

bool esp_lcd_touch_get_coordinates(esp_lcd_touch_handle_t tp, uint16_t *x, uint16_t *y, uint16_t *strength, uint8_t *point_num, uint8_t max_point_num) {
    assert(tp != NULL);
    assert(x != NULL && y != NULL);
    assert(tp->get_xy != NULL);

    bool touched = tp->get_xy(tp, x, y, strength, point_num, max_point_num);
    if (!touched) return false;

    if (tp->config.process_coordinates != NULL) {
        tp->config.process_coordinates(tp, x, y, strength, point_num, max_point_num);
    }
    return touched;
}

esp_err_t esp_lcd_touch_del(esp_lcd_touch_handle_t tp) {
    assert(tp != NULL);
    if (tp->del != NULL) return tp->del(tp);
    return ESP_OK;
}

/*******************************************************************************
 * AXS15231B touch implementation
 ******************************************************************************/

#define AXS15231B_I2C_ADDR  0x3B

static esp_err_t axs_read_data(esp_lcd_touch_handle_t tp);
static bool axs_get_xy(esp_lcd_touch_handle_t tp, uint16_t *x, uint16_t *y, uint16_t *strength, uint8_t *point_num, uint8_t max_point_num);
static esp_err_t axs_del(esp_lcd_touch_handle_t tp);

static esp_err_t axs_new_i2c(i2c_master_dev_handle_t i2c_dev, const esp_lcd_touch_config_t *config, esp_lcd_touch_handle_t *out_touch) {
    if (!i2c_dev || !config || !out_touch) return ESP_ERR_INVALID_ARG;

    esp_lcd_touch_handle_t tp = (esp_lcd_touch_handle_t)heap_caps_calloc(1, sizeof(esp_lcd_touch_t), MALLOC_CAP_DEFAULT);
    if (!tp) return ESP_ERR_NO_MEM;

    tp->io = NULL;
    tp->read_data = axs_read_data;
    tp->get_xy = axs_get_xy;
    tp->del = axs_del;
    tp->data.lock.owner = portMUX_FREE_VAL;
    memcpy(&tp->config, config, sizeof(esp_lcd_touch_config_t));
    tp->config.driver_data = (void *)i2c_dev;

    if (config->rst_gpio_num != GPIO_NUM_NC) {
        gpio_config_t rst_gpio_config = {
            .pin_bit_mask = BIT64(config->rst_gpio_num),
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        if (gpio_config(&rst_gpio_config) != ESP_OK) { heap_caps_free(tp); return ESP_FAIL; }
        gpio_set_level(config->rst_gpio_num, config->levels.reset);
        vTaskDelay(pdMS_TO_TICKS(10));
        gpio_set_level(config->rst_gpio_num, !config->levels.reset);
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    *out_touch = tp;
    return ESP_OK;
}

static esp_err_t axs_read_data(esp_lcd_touch_handle_t tp) {
    assert(tp != NULL);
    i2c_master_dev_handle_t i2c_dev = (i2c_master_dev_handle_t)tp->config.driver_data;

    // AXS15231B "read touch" command.
    const uint8_t read_cmd[11] = {
        0xb5, 0xab, 0xa5, 0x5a,
        0x00, 0x00, 0x00, 0x08,
        0x00, 0x00, 0x00
    };
    uint8_t data[8] = {0};

    esp_err_t err = i2c_master_transmit(i2c_dev, read_cmd, sizeof(read_cmd), 50);
    if (err != ESP_OK) {
        ESP_LOGD(TAG_AXS, "I2C transmit failed: %s", esp_err_to_name(err));
        return err;
    }
    err = i2c_master_receive(i2c_dev, data, sizeof(data), 50);
    if (err != ESP_OK) {
        ESP_LOGD(TAG_AXS, "I2C receive failed: %s", esp_err_to_name(err));
        return err;
    }

    // data[1] = touch count; data[2..3] = x (12-bit), data[4..5] = y (12-bit).
    uint8_t touch_cnt = data[1];
    if (touch_cnt > 0 && touch_cnt < 5) {
        portENTER_CRITICAL(&tp->data.lock);
        tp->data.points = (touch_cnt > TOUCH_MAX_POINTS) ? TOUCH_MAX_POINTS : touch_cnt;
        for (int i = 0; i < tp->data.points; i++) {
            tp->data.coords[i].x = ((data[2] & 0x0F) << 8) | data[3];
            tp->data.coords[i].y = ((data[4] & 0x0F) << 8) | data[5];
            tp->data.coords[i].strength = 0;
        }
        portEXIT_CRITICAL(&tp->data.lock);
    }
    return ESP_OK;
}

static bool axs_get_xy(esp_lcd_touch_handle_t tp, uint16_t *x, uint16_t *y, uint16_t *strength, uint8_t *point_num, uint8_t max_point_num) {
    assert(tp != NULL);
    assert(x != NULL && y != NULL && point_num != NULL && max_point_num > 0);

    portENTER_CRITICAL(&tp->data.lock);
    *point_num = (tp->data.points > max_point_num ? max_point_num : tp->data.points);
    for (size_t i = 0; i < *point_num; i++) {
        x[i] = tp->data.coords[i].x;
        y[i] = tp->data.coords[i].y;
        if (strength) strength[i] = tp->data.coords[i].strength;
    }
    tp->data.points = 0;
    portEXIT_CRITICAL(&tp->data.lock);
    return (*point_num > 0);
}

static esp_err_t axs_del(esp_lcd_touch_handle_t tp) {
    assert(tp != NULL);
    if (tp->config.rst_gpio_num != GPIO_NUM_NC)
        gpio_reset_pin(tp->config.rst_gpio_num);
    free(tp);
    return ESP_OK;
}

/*******************************************************************************
 * C++ wrapper
 ******************************************************************************/

chipguy_jc3248w535c_touch::chipguy_jc3248w535c_touch(gpio_num_t sda, gpio_num_t scl, gpio_num_t rst, uint16_t x_max, uint16_t y_max)
    : _sda(sda), _scl(scl), _rst(rst), _x_max(x_max), _y_max(y_max) {}

bool chipguy_jc3248w535c_touch::begin() {
    i2c_master_bus_config_t i2c_bus_config = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = _sda,
        .scl_io_num = _scl,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
    };
    if (i2c_new_master_bus(&i2c_bus_config, &_i2c_bus) != ESP_OK) {
        ESP_LOGE(TAG_AXS, "I2C bus init failed");
        return false;
    }
    delay(10);

    i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = AXS15231B_I2C_ADDR,
        .scl_speed_hz = 400000,
    };
    i2c_master_dev_handle_t i2c_dev = NULL;
    if (i2c_master_bus_add_device(_i2c_bus, &dev_config, &i2c_dev) != ESP_OK) {
        ESP_LOGE(TAG_AXS, "I2C device add failed");
        return false;
    }

    esp_lcd_touch_config_t tp_cfg = {
        .x_max = _x_max,
        .y_max = _y_max,
        .rst_gpio_num = _rst,
        .int_gpio_num = GPIO_NUM_NC,
        .levels = { .reset = 0, .interrupt = 0 },
        .flags = { .swap_xy = 0, .mirror_x = 0, .mirror_y = 0 },
    };

    for (int attempt = 1; attempt <= 5; attempt++) {
        if (axs_new_i2c(i2c_dev, &tp_cfg, &_tp_handle) == ESP_OK) {
            ESP_LOGI(TAG_AXS, "AXS15231B touch initialized");
            return true;
        }
        _tp_handle = nullptr;
        ESP_LOGW(TAG_AXS, "AXS15231B init attempt %d failed, retrying...", attempt);
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    ESP_LOGE(TAG_AXS, "AXS15231B touch init failed");
    return false;
}

bool chipguy_jc3248w535c_touch::read(uint16_t &x, uint16_t &y) {
    if (!_tp_handle) return false;

    uint16_t tx[TOUCH_MAX_POINTS], ty[TOUCH_MAX_POINTS];
    uint16_t strength[TOUCH_MAX_POINTS];
    uint8_t cnt = 0;

    esp_lcd_touch_read_data(_tp_handle);
    bool pressed = esp_lcd_touch_get_coordinates(_tp_handle, tx, ty, strength, &cnt, TOUCH_MAX_POINTS);
    if (pressed && cnt > 0) {
        x = tx[0];
        y = ty[0];
        return true;
    }
    return false;
}

#endif // ARDUINO_ESP32S3_DEV
