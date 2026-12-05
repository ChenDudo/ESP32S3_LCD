#include "display.h"
#include "menu.h"
#include "video.h"
#include "usb_probe.h"
#include "ncm_host.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern "C" void app_main() {
    uint32_t flash=0; esp_flash_get_size(nullptr,&flash);
    ESP_LOGI("CARPLAY_S3","Development bring-up: H264 software decoder + USB probe. NOT a complete CarPlay receiver.");
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(nvs_flash_init_partition("pairing"));
    ESP_ERROR_CHECK(ncm_host_init());
    ESP_LOGI("CARPLAY_S3","flash=%lu PSRAM=%u internal_free=%u",(unsigned long)flash,
        unsigned(heap_caps_get_total_size(MALLOC_CAP_SPIRAM)),unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
    ESP_ERROR_CHECK(display_init());
    // bring-up：先用内嵌测试流验证 解码->缩放->i80 屏 的整条链路，再回到菜单
    display_menu(false);
    video_smoke_test();
    display_menu(true);
    ESP_ERROR_CHECK(usb_probe_start());
    ESP_ERROR_CHECK(video_live_start());
    ESP_ERROR_CHECK_WITHOUT_ABORT(menu_start());
}
