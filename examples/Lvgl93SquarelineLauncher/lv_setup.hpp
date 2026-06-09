/*
 * lv_setup.hpp - Connects LVGL to the JC3248W535C display and touch hardware.
 * Include this file after lvgl.h in your sketch.
 *
 * The AXS15231B (in QSPI) anchors every write at the top-left corner (0,0) with
 * no usable partial-window addressing, so the panel push is always a full frame
 * streamed from row 0.  But the *rendering* needn't be: both orientations run
 * LVGL in PARTIAL mode and keep a persistent native-orientation framebuffer.
 * Each dirty tile is copied into that framebuffer incrementally — straight for
 * portrait, rotated for landscape — and byte-swapped to the panel's big-endian
 * order.  On the last tile of a refresh we push the whole framebuffer.  So only
 * the changed regions are re-rendered (and rotated); only the push stays full.
 */

#pragma once

// PSRAM is required; the library headers below enforce it with a #error.
#include <chipguy_jc3248w535c_display.h>
#include <chipguy_jc3248w535c_touch.h>

static chipguy_jc3248w535c_display display;

class lv_setup_class {
public:
    // Optional callback invoked on every touch press (e.g. activity timeout).
    void (*onTouch)() = nullptr;

    // Initialize display, touch, and LVGL.
    // rotation:  0  / 0   = portrait, native (320x480)        [default]
    //            1  / 90  = landscape (480x320), software-rotated
    //            2  / 180 = portrait, flipped (320x480)
    //            3  / 270 = landscape, flipped (480x320)
    // Both the index form (0/1/2/3) and the degrees form (0/90/180/270) are
    // accepted.  If a landscape image/touch comes out mirrored, try the other
    // landscape value (1<->3, i.e. 90<->270).
    void begin(int rotation = 0) {
        rotation = _normalizeRotation(rotation); // 0/1/2/3 -> 0/90/180/270
        _rotation = rotation;
        _landscape = (rotation == 90 || rotation == 270);

        // Keep the backlight off until the first frame is on screen, so the
        // user never sees uninitialized panel RAM.
        display.setBacklight(0);
        if (!display.begin()) {
            Serial.println("Display init failed!");
            while (1) delay(100);
        }
        if (rotation == 180) display.setRotation(180);
        Serial.println("Display initialized");

        _touch.begin();

        lv_init();

        const int NW = chipguy_jc3248w535c_display::LCD_WIDTH;   // 320
        const int NH = chipguy_jc3248w535c_display::LCD_HEIGHT;  // 480
        int lv_hor = _landscape ? NH : NW;
        int lv_ver = _landscape ? NW : NH;

        static lv_display_t *disp = lv_display_create(lv_hor, lv_ver);
        lv_display_set_flush_cb(disp, _disp_flush);
        lv_display_set_user_data(disp, this);
        // Force RGB565 so our 2-bytes/pixel byte-swap is always correct.
        lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);

        // Persistent native-orientation framebuffer (big-endian, panel-ready).
        _native_fb = (uint16_t *)heap_caps_malloc(chipguy_jc3248w535c_display::FRAME_BUF_SIZE, MALLOC_CAP_SPIRAM);
        if (!_native_fb) { Serial.println("Native framebuffer alloc failed!"); while (1) delay(100); }
        memset(_native_fb, 0, chipguy_jc3248w535c_display::FRAME_BUF_SIZE);

        // PARTIAL mode: two small render buffers that LVGL draws dirty tiles into.
        size_t part_bytes = (size_t)lv_hor * PART_ROWS * 2;
        _part_buf1 = (uint16_t *)heap_caps_malloc(part_bytes, MALLOC_CAP_INTERNAL);
        _part_buf2 = (uint16_t *)heap_caps_malloc(part_bytes, MALLOC_CAP_INTERNAL);
        if (!_part_buf1 || !_part_buf2) { Serial.println("Partial buffer alloc failed!"); while (1) delay(100); }
        lv_display_set_buffers(disp, _part_buf1, _part_buf2, part_bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);

        static lv_indev_t *indev = lv_indev_create();
        lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(indev, _touchpad_read);
        lv_indev_set_user_data(indev, this);

        lv_tick_set_cb(_tick_get);
    }

    // Logical dimensions for the active orientation.
    int width()  const { return _landscape ? chipguy_jc3248w535c_display::LCD_HEIGHT
                                            : chipguy_jc3248w535c_display::LCD_WIDTH; }
    int height() const { return _landscape ? chipguy_jc3248w535c_display::LCD_WIDTH
                                            : chipguy_jc3248w535c_display::LCD_HEIGHT; }

    // Access the touch driver (rarely needed; lv_setup already feeds LVGL).
    chipguy_jc3248w535c_touch &touch() { return _touch; }

private:
    // Height (logical rows) of each LVGL partial render buffer.
    static constexpr int PART_ROWS = 40;

    // Touch spike filter: reject a single sample that jumps more than this many
    // pixels from the previous point while still pressed (non-physical).
    static constexpr int TOUCH_SPIKE_PX = 90;

    chipguy_jc3248w535c_touch _touch;
    bool _landscape = false;
    int _rotation = 0;
    uint16_t *_native_fb = nullptr;    // persistent native framebuffer (big-endian)
    uint16_t *_part_buf1 = nullptr;    // PARTIAL render buffers
    uint16_t *_part_buf2 = nullptr;
    bool _backlightStarted = false;

    // Touch spike-filter state.
    int _lastTx = 0, _lastTy = 0;
    bool _wasPressed = false;
    bool _spikeRejected = false;

    // Accept either an index (0..3) or degrees (0/90/180/270) and return
    // degrees.  1/2/3 alias to 90/180/270; degree values pass through.
    static int _normalizeRotation(int r) {
        switch (r) {
            case 1: return 90;
            case 2: return 180;
            case 3: return 270;
            default: return r; // 0, 90, 180, 270
        }
    }

    static uint32_t _tick_get(void) { return millis(); }

    void _revealAfterFirstFrame() {
        if (!_backlightStarted) { display.setBacklight(100); _backlightStarted = true; }
    }

    static inline uint16_t _swap(uint16_t p) { return (uint16_t)((p << 8) | (p >> 8)); }

    static void _disp_flush(lv_display_t *disp, const lv_area_t *area, uint8_t *pixelmap) {
        auto *self = (lv_setup_class *)lv_display_get_user_data(disp);

        const int NW = chipguy_jc3248w535c_display::LCD_WIDTH;   // 320
        const int NH = chipguy_jc3248w535c_display::LCD_HEIGHT;  // 480
        const uint16_t *tile = (const uint16_t *)pixelmap;
        const int aw = area->x2 - area->x1 + 1;                  // tile width (logical)

        // Copy this dirty tile into the persistent native framebuffer, byte-
        // swapped.  Portrait is a straight blit; landscape rotates 90 degrees.
        // The inner loop writes the framebuffer sequentially (one native row at
        // a time) so the strided access falls on the small tile, not PSRAM.
        if (!self->_landscape) {
            // native (nx,ny) = (lx,ly)
            for (int ly = area->y1; ly <= area->y2; ly++) {
                uint16_t *drow = self->_native_fb + (size_t)ly * NW + area->x1;
                const uint16_t *srow = tile + (size_t)(ly - area->y1) * aw;
                for (int i = 0; i < aw; i++) drow[i] = _swap(srow[i]);
            }
        } else if (self->_rotation == 90) {
            // native (nx,ny) = (NW-1-ly, lx)
            for (int lx = area->x1; lx <= area->x2; lx++) {
                uint16_t *drow = self->_native_fb + (size_t)lx * NW;       // ny = lx
                for (int ly = area->y2; ly >= area->y1; ly--) {
                    int nx = (NW - 1) - ly;
                    drow[nx] = _swap(tile[(lx - area->x1) + (size_t)(ly - area->y1) * aw]);
                }
            }
        } else { // 270: native (nx,ny) = (ly, NH-1-lx)
            for (int lx = area->x1; lx <= area->x2; lx++) {
                uint16_t *drow = self->_native_fb + (size_t)((NH - 1) - lx) * NW;  // ny = NH-1-lx
                for (int ly = area->y1; ly <= area->y2; ly++) {
                    int nx = ly;
                    drow[nx] = _swap(tile[(lx - area->x1) + (size_t)(ly - area->y1) * aw]);
                }
            }
        }

        // On the last tile of the refresh, push the whole framebuffer to the
        // panel as full-width row chunks streamed from row 0.
        if (lv_display_flush_is_last(disp)) {
            self->_pushNativeFull();
            self->_revealAfterFirstFrame();
        }
        lv_display_flush_ready(disp);
    }

    void _pushNativeFull() {
        const int NW = chipguy_jc3248w535c_display::LCD_WIDTH;   // 320
        const int NH = chipguy_jc3248w535c_display::LCD_HEIGHT;  // 480
        const int CH = chipguy_jc3248w535c_display::CHUNK_ROWS;
        esp_lcd_panel_handle_t panel = display.getPanelHandle();
        SemaphoreHandle_t sem = display.getFlushSemaphore();
        uint16_t *dma = display.getTransferBuffer();
        for (int y = 0; y < NH; y += CH) {
            xSemaphoreTake(sem, portMAX_DELAY);
            int y_end = y + CH;
            if (y_end > NH) y_end = NH;
            memcpy(dma, _native_fb + (size_t)y * NW, (size_t)(y_end - y) * NW * 2);
            esp_lcd_panel_draw_bitmap(panel, 0, y, NW, y_end, dma);
        }
        xSemaphoreTake(sem, portMAX_DELAY);
        xSemaphoreGive(sem);
    }

    static void _touchpad_read(lv_indev_t *indev, lv_indev_data_t *data) {
        auto *self = (lv_setup_class *)lv_indev_get_user_data(indev);
        const int XMAX = chipguy_jc3248w535c_display::LCD_WIDTH;   // 320
        const int YMAX = chipguy_jc3248w535c_display::LCD_HEIGHT;  // 480

        uint16_t x, y;
        if (self->_touch.read(x, y)) {
            // touch.read() returns native portrait coords: x in 0..319, y in 0..479.
            int tx, ty;
            switch (self->_rotation) {
                case 90:  tx = y;          ty = XMAX - x; break; // landscape
                case 270: tx = YMAX - y;   ty = x;        break; // landscape flipped
                case 180: tx = XMAX - x;   ty = YMAX - y; break; // portrait flipped
                default:  tx = x;          ty = y;        break; // portrait native
            }

            // Spike filter: a lone sample that jumps far from the last point
            // (while still pressed) is a sensor glitch — hold the previous point
            // for one sample.  Never reject twice running, so a real fast drag
            // (two far samples) still resumes immediately.
            if (self->_wasPressed && !self->_spikeRejected) {
                long dx = tx - self->_lastTx, dy = ty - self->_lastTy;
                if (dx * dx + dy * dy > (long)TOUCH_SPIKE_PX * TOUCH_SPIKE_PX) {
                    self->_spikeRejected = true;
                    data->point.x = self->_lastTx;
                    data->point.y = self->_lastTy;
                    data->state = LV_INDEV_STATE_PRESSED;
                    return;
                }
            }
            self->_spikeRejected = false;
            self->_lastTx = tx;
            self->_lastTy = ty;
            self->_wasPressed = true;

            data->point.x = tx;
            data->point.y = ty;
            data->state = LV_INDEV_STATE_PRESSED;
            if (self->onTouch) self->onTouch();
        } else {
            self->_wasPressed = false;
            self->_spikeRejected = false;
            data->state = LV_INDEV_STATE_RELEASED;
        }
    }
};

static lv_setup_class lv_setup;
