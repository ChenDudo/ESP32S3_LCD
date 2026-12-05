/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "carplay_video_profile.h"
#include "video_profiles_generated.h"
#include "nvs.h"
#include "esp_log.h"
static unsigned active=2;
static bool initialized,fell_back;
unsigned carplay_video_profile_count(void) { return sizeof(video_profiles)/sizeof(video_profiles[0]); }
static void load(void) {
    if (initialized) return;
    unsigned index=2;
    uint8_t legacy_index=1,probe=0,fallback=0; uint16_t height=288; nvs_handle_t n;
    if (nvs_open("screen_ui",NVS_READWRITE,&n)==ESP_OK) {
        if (nvs_get_u16(n,"profile_h",&height)!=ESP_OK) {
            const unsigned legacy_heights[]={192,288,384,480};
            nvs_get_u8(n,"profile",&legacy_index);
            height=legacy_index<4?legacy_heights[legacy_index]:288;
        }
        nvs_get_u8(n,"probe",&probe); nvs_get_u8(n,"fallback",&fallback);
        bool found=false;
        for (unsigned i=0;i<carplay_video_profile_count();++i) if (video_profiles[i].height==height) { index=i; found=true; }
        if (!found || (video_profiles[index].experimental && probe==2)) { index=2; fallback=1; }
        nvs_set_u16(n,"profile_h",video_profiles[index].height);
        nvs_set_u8(n,"probe",video_profiles[index].experimental?2:0);
        nvs_set_u8(n,"fallback",fallback); nvs_commit(n); nvs_close(n);
    }
    active=index; fell_back=fallback; initialized=true;
    ESP_LOGI("VIDEO_PROFILE","active=%s max_fps=%u fallback=%u",video_profiles[active].label,video_profiles[active].fps,fell_back);
}
unsigned carplay_video_profile_index(void) { load(); return active; }
const carplay_video_profile_t *carplay_video_profile_at(unsigned index) {
    return index<carplay_video_profile_count()?&video_profiles[index]:NULL;
}
const carplay_video_profile_t *carplay_video_profile_current(void) { return carplay_video_profile_at(carplay_video_profile_index()); }
esp_err_t carplay_video_profile_select(unsigned index) {
    if (index>=carplay_video_profile_count()) return ESP_ERR_INVALID_ARG;
    nvs_handle_t n; esp_err_t err=nvs_open("screen_ui",NVS_READWRITE,&n);
    if (err!=ESP_OK) return err;
    err=nvs_set_u16(n,"profile_h",video_profiles[index].height);
    if (err==ESP_OK) err=nvs_set_u8(n,"probe",video_profiles[index].experimental?1:0);
    if (err==ESP_OK) err=nvs_set_u8(n,"fallback",0);
    if (err==ESP_OK) err=nvs_commit(n);
    nvs_close(n); return err;
}
bool carplay_video_profile_did_fallback(void) { load(); return fell_back; }
void carplay_video_profile_fallback(void) {
    carplay_video_profile_select(2);
    nvs_handle_t n;
    if (nvs_open("screen_ui",NVS_READWRITE,&n)==ESP_OK) { nvs_set_u8(n,"fallback",1); nvs_commit(n); nvs_close(n); }
}
void carplay_video_profile_confirm(void) {
    if (!carplay_video_profile_current()->experimental) return;
    nvs_handle_t n;
    if (nvs_open("screen_ui",NVS_READWRITE,&n)==ESP_OK) { nvs_set_u8(n,"probe",0); nvs_commit(n); nvs_close(n); }
}
