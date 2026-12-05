#pragma once
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"
esp_err_t display_init();
esp_err_t display_i420(const uint8_t *data, size_t size, int width, int height);
esp_err_t display_i420_planes(const uint8_t *const planes[3], const int strides[3], int width, int height);
uint32_t display_frame_crc();
void display_menu(bool visible);
bool display_menu_visible();
void display_brightness(unsigned percent);
esp_err_t display_save_brightness();
unsigned display_get_brightness();
