#pragma once

// Verified against the user's screen_mirror_s3 project. RGB565 wiring order.
namespace board {
constexpr int width = 800, height = 480;
constexpr int rgb_pins[16] = {4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,21};
constexpr int pclk = 1, hsync = 39, vsync = 40, de = 41;
constexpr int usb_dm = 19, usb_dp = 20;
// No VBUS power switch pin is established by the reference project.
constexpr int vbus_enable = -1;
constexpr int touch_sda = 47, touch_scl = 48, touch_irq = 2;
// Same RGB/touch wiring as LVGL-S3; its BL/LED_EN was moved to GPIO42.
constexpr int backlight = 42;
constexpr unsigned backlight_frequency_hz = 20000;
constexpr unsigned backlight_resolution_bits = 11;
constexpr unsigned pixel_clock_hz = 12000000;
}
