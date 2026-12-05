#pragma once
#include "esp_err.h"
void video_benchmark();
// 用内嵌的 reference 测试流跑一遍 解码->缩放->屏幕，验证视频管线（本板 bring-up 用）
void video_smoke_test();
esp_err_t video_live_start();
void video_live_reset();
