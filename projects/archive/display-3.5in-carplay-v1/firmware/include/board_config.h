#pragma once

// 本板：ESP32-S3-WROOM-1-N16R8（YD-ESP32-S3 核心板）+ 正点原子 ATK-MD0350 3.5" 480x320
//   显示：ST7796U，8080 16 位并口（i80），BL=IO40
//   触摸：GT1151Q，I2C SDA=42 / SCL=41 / INT=46 / RST=47
//   USB ：核心板第二个 Type-C「USB&OTG」，D-/D+ = GPIO19/20
// 参考：archive/display-3.5in-v1/firmware/include/{board_pins.h,lcd_panel.h,app_config.h}
namespace board {
constexpr int width = 480, height = 320;

// ---- 8080 16 位并口（esp_lcd_new_i80_bus）----
constexpr int data_pins[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};  // D0..D15
constexpr int wr = 17;
constexpr int cs = 18;
constexpr int dc = 21;   // RS
constexpr int rst = 38;
constexpr int rd = -1;   // 只写；底板已把 RD 10K 上拉
constexpr unsigned pixel_clock_hz = 20000000;  // 20 MHz 起步

// ---- 面板参数 ----
constexpr int native_width = 320, native_height = 480;
constexpr uint8_t madctl_landscape = 0x28;  // MV|BGR：横屏 480x320；实测不对再调
constexpr bool panel_invert = true;          // LCD_INVERT=1，这块 IPS 必须 INVON
constexpr bool panel_bgr = false;            // LCD_RGB_ORDER=0

// ---- 触摸 GT1151Q ----
constexpr int touch_sda = 42;
constexpr int touch_scl = 41;
constexpr int touch_irq = 46;
constexpr int touch_rst = 47;
constexpr int touch_addr = 0x14;
// 触摸原始坐标（竖屏 320x480）到横屏 480x320 的映射；实测不对就改这三个 bool
constexpr bool touch_swap_xy = true;
constexpr bool touch_invert_x = false;
constexpr bool touch_invert_y = true;

// ---- 背光 ----
constexpr int backlight = 40;
constexpr unsigned backlight_frequency_hz = 20000;
constexpr unsigned backlight_resolution_bits = 11;

// ---- USB ----
constexpr int usb_dm = 19, usb_dp = 20;
constexpr int vbus_enable = -1;
}  // namespace board
