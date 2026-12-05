#include "display.h"
#include "board_config.h"
#include "driver/ledc.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_io_i80.h"
#include "esp_heap_caps.h"
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "menu_font.h"
#include <stdio.h>
#include <atomic>
#include "carplay_video_profile.h"

static const char *TAG = "DISPLAY";
static esp_lcd_i80_bus_handle_t i80_bus;
static esp_lcd_panel_io_handle_t io;
static uint16_t *buffers[2];
static uint16_t *bounce;
static SemaphoreHandle_t released;
static unsigned front;
static SemaphoreHandle_t draw_lock;
static std::atomic<bool> menu_visible{true};
static unsigned brightness = 80;
static unsigned saved_brightness = 80;

// 一次 DMA 刷多少行；bounce 必须是内部 DMA RAM，PSRAM 帧缓冲分条拷贝过去
static constexpr int STRIP_LINES = 20;

struct DrawGuard {
    DrawGuard() { xSemaphoreTake(draw_lock, portMAX_DELAY); }
    ~DrawGuard() { xSemaphoreGive(draw_lock); }
};

static bool IRAM_ATTR on_color_done(esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t *, void *) {
    BaseType_t wake = pdFALSE;
    xSemaphoreGiveFromISR(released, &wake);
    return wake == pdTRUE;
}

static void set_window(int x0, int y0, int x1, int y1) {
    uint8_t c[4] = {(uint8_t)(x0 >> 8), (uint8_t)x0, (uint8_t)(x1 >> 8), (uint8_t)x1};
    uint8_t r[4] = {(uint8_t)(y0 >> 8), (uint8_t)y0, (uint8_t)(y1 >> 8), (uint8_t)y1};
    esp_lcd_panel_io_tx_param(io, 0x2A, c, 4);
    esp_lcd_panel_io_tx_param(io, 0x2B, r, 4);
}

// 阻塞式提交：分条拷进内部 bounce，等每条的 DMA 完成回调
static void submit(uint16_t *dst) {
    for (int y = 0; y < board::height; y += STRIP_LINES) {
        int h = board::height - y;
        if (h > STRIP_LINES) h = STRIP_LINES;
        set_window(0, y, board::width - 1, y + h - 1);
        memcpy(bounce, dst + (size_t)y * board::width, (size_t)board::width * h * 2);
        if (esp_lcd_panel_io_tx_color(io, 0x2C, bounce, (size_t)board::width * h * 2) != ESP_OK) {
            ESP_LOGE(TAG, "tx_color failed at y=%d", y);
            break;
        }
        if (xSemaphoreTake(released, pdMS_TO_TICKS(1000)) != pdTRUE) {
            ESP_LOGE(TAG, "color done timeout at y=%d", y);
            break;
        }
    }
    front ^= 1;
}

static void box(uint16_t *fb, int x, int y, int w, int h, uint16_t color) {
    for (int row = y; row < y + h; ++row)
        for (int col = x; col < x + w; ++col) fb[row * board::width + col] = color;
}

static void text(uint16_t *fb, int x, int y, const char *s, uint16_t color = 0xffff) {
    while (*s) {
        uint32_t c = uint8_t(*s++);
        if (c >= 0xe0) {
            c = (c & 15) << 12;
            c |= (uint8_t(*s++) & 63) << 6;
            c |= uint8_t(*s++) & 63;
        }
        int advance = c < 128 ? 12 : 22;
        for (auto &glyph : menu_glyphs)
            if (glyph.code == c) {
                for (int yy = 0; yy < 32; ++yy)
                    for (int xx = 0; xx < 32; ++xx)
                        if (((glyph.rows[yy] >> xx) & 1) && x + xx >= 0 && x + xx < board::width && y + yy >= 0 && y + yy < board::height)
                            fb[(y + yy) * board::width + x + xx] = color;
                advance = glyph.advance;
                break;
            }
        x += advance;
    }
}

static void centered_text(uint16_t *fb, int x, int y, int width, const char *label, uint16_t color = 0xffff) {
    int measured = 0;
    const char *s = label;
    while (*s) {
        uint32_t c = uint8_t(*s++);
        if (c >= 0xe0) {
            c = (c & 15) << 12;
            c |= (uint8_t(*s++) & 63) << 6;
            c |= uint8_t(*s++) & 63;
        }
        for (auto &glyph : menu_glyphs)
            if (glyph.code == c) {
                measured += glyph.advance;
                break;
            }
    }
    text(fb, x + (width - measured) / 2, y, label, color);
}

bool display_menu_visible() { return menu_visible.load(); }
unsigned display_get_brightness() { return brightness; }

void display_brightness(unsigned percent) {
    brightness = percent < 10 ? 10 : (percent > 100 ? 100 : percent);
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 2047 * brightness / 100);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

esp_err_t display_save_brightness() {
    if (brightness == saved_brightness) return ESP_OK;
    nvs_handle_t n;
    esp_err_t result = nvs_open("screen_ui", NVS_READWRITE, &n);
    if (result == ESP_OK) {
        result = nvs_set_u8(n, "brightness", brightness);
        if (result == ESP_OK) result = nvs_commit(n);
        nvs_close(n);
    }
    if (result == ESP_OK) saved_brightness = brightness;
    ESP_LOGI(TAG, "brightness saved=%u%% result=%s", brightness, esp_err_to_name(result));
    return result;
}

// 480x320 版菜单（上游是 800x480 的硬编码坐标，这里整体重排）
void display_menu(bool visible) {
    DrawGuard guard;
    menu_visible = visible;
    ESP_LOGI(TAG, "menu visible=%d", visible ? 1 : 0);
    auto *fb = buffers[front ^ 1];
    for (int i = 0; i < board::width * board::height; ++i) fb[i] = 0x0843;
    if (!visible) {
        centered_text(fb, 0, 120, board::width, "等待连接");
        centered_text(fb, 0, 250, board::width, "底部中间上滑打开菜单", 0x9cf3);
        submit(fb);
        return;
    }
    text(fb, 18, 8, "CarPlay S3 设置");
    box(fb, 18, 42, 210, 48, 0x11cb);
    centered_text(fb, 18, 54, 210, "主界面");
    box(fb, 252, 42, 210, 48, 0x11cb);
    centered_text(fb, 252, 54, 210, "副屏地图");
    text(fb, 18, 100, "分辨率预设 / 切换会重启", 0x9cf3);
    const char *descriptions[] = {"流畅", "流畅", "均衡", "清晰"};
    unsigned count = carplay_video_profile_count();
    if (count == 0) count = 1;
    int slot = (board::width - 36 - (int)(count - 1) * 8) / (int)count;
    for (unsigned i = 0; i < count; ++i) {
        int x = 18 + i * (slot + 8);
        box(fb, x, 126, slot, 56, i == carplay_video_profile_index() ? 0x05b5 : 0x2948);
        centered_text(fb, x, 132, slot, carplay_video_profile_at(i)->label);
        if (i < sizeof(descriptions) / sizeof(descriptions[0]))
            centered_text(fb, x, 160, slot, descriptions[i]);
    }
    char label[32];
    snprintf(label, sizeof(label), "亮度 %u%%", brightness);
    text(fb, 18, 196, label);
    text(fb, 380, 196, "松手保存", 0x9cf3);
    unsigned thumb = 18 + (brightness - 10) * (board::width - 36) / 90;
    box(fb, 18, 228, board::width - 36, 10, 0x2948);
    box(fb, 18, 228, thumb - 18, 10, 0x05d7);
    box(fb, thumb - 9, 218, 18, 30, 0xffff);
    box(fb, 18, 258, board::width - 36, 44, 0x032d);
    centered_text(fb, 18, 264, board::width - 36, "返回 CarPlay");
    submit(fb);
}

uint32_t display_frame_crc() {
    return io ? esp_rom_crc32_le(0, reinterpret_cast<const uint8_t *>(buffers[front]), board::width * board::height * 2) : 0;
}

static esp_err_t backlight_init() {
    ledc_timer_config_t timer = {};
    timer.speed_mode = LEDC_LOW_SPEED_MODE;
    timer.timer_num = LEDC_TIMER_0;
    timer.duty_resolution = LEDC_TIMER_11_BIT;
    timer.freq_hz = board::backlight_frequency_hz;
    timer.clk_cfg = LEDC_AUTO_CLK;
    esp_err_t err = ledc_timer_config(&timer);
    if (err != ESP_OK) return err;
    ledc_channel_config_t channel = {};
    channel.gpio_num = board::backlight;
    channel.speed_mode = LEDC_LOW_SPEED_MODE;
    channel.channel = LEDC_CHANNEL_0;
    channel.timer_sel = LEDC_TIMER_0;
    channel.intr_type = LEDC_INTR_DISABLE;
    channel.duty = (1U << board::backlight_resolution_bits) - 1;
    err = ledc_channel_config(&channel);
    if (err == ESP_OK)
        ESP_LOGI(TAG, "BACKLIGHT_READY GPIO=%d PWM=%uHz bits=%u active=high brightness=100%%",
                 board::backlight, board::backlight_frequency_hz, board::backlight_resolution_bits);
    return err;
}

static esp_err_t panel_init_sequence() {
    gpio_config_t g = {};
    g.pin_bit_mask = 1ULL << board::rst;
    g.mode = GPIO_MODE_OUTPUT;
    gpio_config(&g);
    gpio_set_level((gpio_num_t)board::rst, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level((gpio_num_t)board::rst, 1);
    vTaskDelay(pdMS_TO_TICKS(120));

    auto cmd = [](uint8_t c, const uint8_t *d, size_t n) {
        esp_lcd_panel_io_tx_param(io, c, d, n);
    };
    cmd(0x01, nullptr, 0);  // SWRESET
    vTaskDelay(pdMS_TO_TICKS(120));
    cmd(0x11, nullptr, 0);  // SLPOUT
    vTaskDelay(pdMS_TO_TICKS(120));
    { uint8_t d[] = {0xC3}; cmd(0xF0, d, 1); }
    { uint8_t d[] = {0x96}; cmd(0xF0, d, 1); }
    { uint8_t d[] = {board::madctl_landscape}; cmd(0x36, d, 1); }
    { uint8_t d[] = {0x55}; cmd(0x3A, d, 1); }  // RGB565
    { uint8_t d[] = {0x01}; cmd(0xB4, d, 1); }
    { uint8_t d[] = {0x80, 0x02, 0x3B}; cmd(0xB6, d, 3); }
    { uint8_t d[] = {0x40, 0x8A, 0x00, 0x00, 0x29, 0x19, 0xA5, 0x33}; cmd(0xE8, d, 8); }
    { uint8_t d[] = {0x06}; cmd(0xC1, d, 1); }
    { uint8_t d[] = {0xA7}; cmd(0xC2, d, 1); }
    { uint8_t d[] = {0x18}; cmd(0xC5, d, 1); }
    { uint8_t d[] = {0xF0, 0x09, 0x0B, 0x06, 0x04, 0x15, 0x2F, 0x54, 0x42, 0x3C, 0x17, 0x14, 0x18, 0x1B}; cmd(0xE0, d, 14); }
    { uint8_t d[] = {0xE0, 0x09, 0x0B, 0x06, 0x04, 0x03, 0x2B, 0x43, 0x42, 0x3B, 0x16, 0x14, 0x17, 0x1B}; cmd(0xE1, d, 14); }
    { uint8_t d[] = {0x3C}; cmd(0xF0, d, 1); }
    { uint8_t d[] = {0x69}; cmd(0xF0, d, 1); }
    if (board::panel_invert) cmd(0x21, nullptr, 0);  // INVON
    cmd(0x13, nullptr, 0);  // NORON
    vTaskDelay(pdMS_TO_TICKS(10));
    cmd(0x29, nullptr, 0);  // DISPON
    vTaskDelay(pdMS_TO_TICKS(10));
    return ESP_OK;
}

esp_err_t display_init() {
    draw_lock = xSemaphoreCreateMutex();
    if (!draw_lock) return ESP_ERR_NO_MEM;
    released = xSemaphoreCreateBinary();
    if (!released) return ESP_ERR_NO_MEM;

    esp_lcd_i80_bus_config_t buscfg = {};
    buscfg.dc_gpio_num = board::dc;
    buscfg.wr_gpio_num = board::wr;
    buscfg.clk_src = LCD_CLK_SRC_DEFAULT;
    buscfg.bus_width = 16;
    memcpy(buscfg.data_gpio_nums, board::data_pins, sizeof(board::data_pins));
    buscfg.max_transfer_bytes = (size_t)board::width * STRIP_LINES * 2;
    buscfg.dma_burst_size = 64;
    esp_err_t err = esp_lcd_new_i80_bus(&buscfg, &i80_bus);
    if (err != ESP_OK) { ESP_LOGE(TAG, "i80 bus: %s", esp_err_to_name(err)); return err; }

    esp_lcd_panel_io_i80_config_t iocfg = {};
    iocfg.cs_gpio_num = board::cs;
    iocfg.pclk_hz = board::pixel_clock_hz;
    iocfg.trans_queue_depth = 4;
    iocfg.on_color_trans_done = on_color_done;
    iocfg.lcd_cmd_bits = 8;
    iocfg.lcd_param_bits = 8;
    iocfg.dc_levels.dc_idle_level = 0;
    iocfg.dc_levels.dc_cmd_level = 0;
    iocfg.dc_levels.dc_dummy_level = 0;
    iocfg.dc_levels.dc_data_level = 1;
    iocfg.flags.swap_color_bytes = 0;
    err = esp_lcd_new_panel_io_i80(i80_bus, &iocfg, &io);
    if (err != ESP_OK) { ESP_LOGE(TAG, "i80 io: %s", esp_err_to_name(err)); return err; }

    size_t frame_bytes = (size_t)board::width * board::height * 2;
    for (auto &b : buffers) {
        b = static_cast<uint16_t *>(heap_caps_malloc(frame_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!b) { ESP_LOGE(TAG, "frame buffer alloc failed"); return ESP_ERR_NO_MEM; }
    }
    bounce = static_cast<uint16_t *>(esp_lcd_i80_alloc_draw_buffer(io, (size_t)board::width * STRIP_LINES * 2,
                                                                  MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
    if (!bounce) { ESP_LOGE(TAG, "bounce alloc failed"); return ESP_ERR_NO_MEM; }

    err = panel_init_sequence();
    if (err != ESP_OK) return err;
    err = backlight_init();
    if (err != ESP_OK) return err;

    nvs_handle_t n;
    uint8_t saved = 80;
    if (nvs_open("screen_ui", NVS_READONLY, &n) == ESP_OK) { nvs_get_u8(n, "brightness", &saved); nvs_close(n); }
    display_brightness(saved);
    saved_brightness = brightness;
    ESP_LOGI(TAG, "i80 ST7796 %dx%d @%uHz, brightness=%u%%", board::width, board::height, board::pixel_clock_hz, brightness);
    display_menu(true);
    return ESP_OK;
}

static inline int clip(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }

esp_err_t display_i420(const uint8_t *data, size_t size, int w, int h) {
    if (!io || !data || w <= 0 || h <= 0 || w > 800 || h > 480 || (w & 1) || (h & 1) || size < size_t(w * h * 3 / 2))
        return ESP_ERR_INVALID_ARG;
    const uint8_t *planes[] = {data, data + w * h, data + w * h + w * h / 4};
    const int strides[] = {w, w / 2, w / 2};
    return display_i420_planes(planes, strides, w, h);
}

esp_err_t display_i420_planes(const uint8_t *const planes[3], const int strides[3], int w, int h) {
    if (!io || !planes || !strides || w <= 0 || h <= 0 || w > 800 || h > 480 || (w & 1) || (h & 1) ||
        !planes[0] || !planes[1] || !planes[2] || strides[0] < w || strides[1] < w / 2 || strides[2] < w / 2)
        return ESP_ERR_INVALID_ARG;
    DrawGuard guard;
    if (menu_visible) return ESP_OK;
    auto *dst = buffers[front ^ 1];
    int dw = board::width, dh = h * dw / w;
    if (dh > board::height) { dh = board::height; dw = w * dh / h; }
    const int ox = (board::width - dw) / 2, oy = (board::height - dh) / 2;
    uint16_t xmap[board::width];
    uint16_t source_row[800];
    for (int x = 0; x < dw; ++x) xmap[x] = x * w / dw;
    if (dw != board::width || dh != board::height) memset(dst, 0, (size_t)board::width * board::height * 2);
    const auto *data = planes[0], *u = planes[1], *v = planes[2];
    int previous_sy = -1;
    for (int y = 0; y < dh; ++y) {
        const int sy = y * h / dh;
        auto *row = dst + (y + oy) * board::width + ox;
        if (sy == previous_sy) { memcpy(row, row - board::width, dw * 2); continue; }
        previous_sy = sy;
        for (int sx = 0; sx < w; sx += 2) {
            int uu = int(u[(sy / 2) * strides[1] + sx / 2]) - 128, vv = int(v[(sy / 2) * strides[2] + sx / 2]) - 128;
            int red = 409 * vv + 128, green = -100 * uu - 208 * vv + 128, blue = 516 * uu + 128;
            for (int pair = 0; pair < 2; ++pair) {
                int yy = 298 * (int(data[sy * strides[0] + sx + pair]) - 16);
                int r = clip((yy + red) >> 8), g = clip((yy + green) >> 8), b = clip((yy + blue) >> 8);
                source_row[sx + pair] = uint16_t(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
            }
        }
        if (dw == w) memcpy(row, source_row, w * 2);
        else for (int x = 0; x < dw; ++x) row[x] = source_row[xmap[x]];
    }
    submit(dst);
    return ESP_OK;
}
