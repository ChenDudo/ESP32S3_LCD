// SPDX-License-Identifier: GPL-3.0-or-later
#include "video.h"
#include "display.h"
#include <atomic>
#include <string.h>
#include "wels/codec_api.h"
#include "h264_decode.h"
#include "video_capture.h"
extern "C" {
#include "airplay_control_port.h"
#include "carplay_video_profile.h"
}
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
bool video_decoder_self_test();
namespace {
constexpr char tag[]="LIVE_VIDEO";
constexpr size_t budget=512*1024,maximum=512*1024;
struct Frame { uint8_t *data; size_t size; uint32_t epoch; int64_t queued_us; uint32_t transport_lag_us; };
QueueHandle_t frames;
SemaphoreHandle_t mutex;
uint8_t config[4096]; size_t config_size=0,queued_bytes=0;
std::atomic<uint32_t> epoch{1};
bool wait_idr=true;
bool clock_valid=false;
int64_t minimum_clock_delta=0;
std::atomic<bool> recovery_requested{false};
unsigned received=0,dropped=0,decoded=0,errors=0;
bool is_idr(const uint8_t *p,size_t n) {
    for (size_t i=0;i+3<n;++i) if (!p[i] && !p[i+1]) {
        size_t offset=p[i+2]==1?3:(i+4<n && !p[i+2] && p[i+3]==1?4:0);
        if (offset && (p[i+offset]&31)==5) return true;
    }
    return false;
}
void clear_locked() {
    Frame f; while (xQueueReceive(frames,&f,0)==pdTRUE) { free(f.data); ++dropped; }
    queued_bytes=0; ++epoch; wait_idr=true;
    recovery_requested=true;
}
void worker(void *) {
    if (!video_decoder_self_test()) {
        ESP_LOGE(tag,"High Profile pixel self-test failed; live decoding disabled");
        vTaskDelete(nullptr); return;
    }
    ISVCDecoder *decoder=nullptr;
    uint32_t decoder_epoch=0;
    int64_t last_status=esp_timer_get_time(),next_status=last_status+3000000;
    uint64_t decode_time=0,display_time=0;
    unsigned period_frames=0,period_shown=0,period_skipped=0;
    unsigned native_frames=0;
    uint64_t queue_time=0,local_age=0;
    uint32_t max_transport_lag=0,max_local_age=0;
    int64_t last_clock_report=0;
#if CARPLAY_DIAGNOSTIC_CAPTURE
    bool capture_requested=false,capture_done=false;
    unsigned capture_remaining=0;
#endif
    for (;;) {
        Frame f={};
        if (xQueueReceive(frames,&f,pdMS_TO_TICKS(500))==pdTRUE) {
            xSemaphoreTake(mutex,portMAX_DELAY);
            if (f.epoch==epoch.load()) queued_bytes=queued_bytes>=f.size?queued_bytes-f.size:0;
            xSemaphoreGive(mutex);
            bool failed=false;
            int64_t queue_us=esp_timer_get_time()-f.queued_us;
            if (f.epoch==epoch.load()) {
                if (!decoder || decoder_epoch!=f.epoch) {
                    if (decoder) { decoder->Uninitialize(); WelsDestroyDecoder(decoder); decoder=nullptr; }
                    failed=WelsCreateDecoder(&decoder)!=0 || !decoder;
                    if (!failed) {
                        int threads=0,trace=WELS_LOG_ERROR;
                        decoder->SetOption(DECODER_OPTION_NUM_OF_THREADS,&threads);
                        decoder->SetOption(DECODER_OPTION_TRACE_LEVEL,&trace);
                        SDecodingParam cfg={}; cfg.sVideoProperty.eVideoBsType=VIDEO_BITSTREAM_AVC;
                        cfg.uiTargetDqLayer=255; cfg.sVideoProperty.size=sizeof(cfg.sVideoProperty);
                        cfg.eEcActiveIdc=ERROR_CON_DISABLE;
                        failed=decoder->Initialize(&cfg)!=0;
                    }
                    decoder_epoch=f.epoch;
                }
                if (!failed && f.epoch==epoch.load()) {
                    uint8_t *planes[3]={}; SBufferInfo out={};
                    int64_t began=esp_timer_get_time();
                    auto rc=h264_decode_au(decoder,f.data,int(f.size),planes,&out);
                    int64_t elapsed=esp_timer_get_time()-began;
                    if (rc!=dsErrorFree) {
                        ESP_LOGW(tag,"OpenH264 decode_rc=0x%x bytes=%u internal=%u psram=%u",unsigned(rc),unsigned(f.size),
                            unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
                        failed=true;
                    }
                    if (!failed && out.iBufferStatus==1 && f.epoch==epoch.load()) {
                        auto &s=out.UsrData.sSystemBuffer;
                        int w=s.iWidth,h=s.iHeight;
                        size_t needed=size_t(w)*h*3/2;
                        if (w<=0 || h<=0 || w>800 || h>480 || (w&1) || (h&1) ||
                            !planes[0] || !planes[1] || !planes[2] || s.iStride[0]<w || s.iStride[1]<w/2) failed=true;
                        if (!failed) {
                            const uint8_t *view[]={planes[0],planes[1],planes[2]};
                            const int strides[]={s.iStride[0],s.iStride[1],s.iStride[1]};
                            int64_t display_started=esp_timer_get_time();
                            // Decode every dependency, but do not spend a refresh showing
                            // an older picture while a newer AU is already waiting.
                            bool catch_up=uxQueueMessagesWaiting(frames)>0;
                            bool visible=!display_menu_visible();
                            if (!catch_up && display_i420_planes(view,strides,w,h)!=ESP_OK) failed=true;
                            else {
                                if (!decoded) ESP_LOGI(tag,"FIRST_CARPLAY_FRAME %dx%d I420_bytes=%u decode_ms=%lld",w,h,unsigned(needed),elapsed/1000);
                                ++decoded; ++period_frames;
                                if (carplay_video_profile_current()->experimental && ++native_frames==20) carplay_video_profile_confirm();
                                decode_time+=elapsed; display_time+=esp_timer_get_time()-display_started;
                                uint32_t age=uint32_t(esp_timer_get_time()-f.queued_us);
                                queue_time+=queue_us;
                                if (!catch_up && visible) {
                                    ++period_shown; local_age+=age;
                                    if (age>max_local_age) max_local_age=age;
                                }
                                if (catch_up) ++period_skipped;
                                if (f.transport_lag_us>max_transport_lag) max_transport_lag=f.transport_lag_us;
#if CARPLAY_DIAGNOSTIC_CAPTURE
                                if (capture_requested && !capture_done && f.size<=128*1024) {
                                    if (!capture_remaining && is_idr(f.data,f.size)) capture_remaining=4;
                                    if (capture_remaining) {
                                        --capture_remaining; capture_keyframe(f.data,f.size,planes,s);
                                        capture_done=capture_remaining==0;
                                    }
                                }
#endif
                            }
                        }
                    }
                    vTaskDelay(1);
                }
            }
            free(f.data);
            if (failed) {
                if (carplay_video_profile_current()->experimental) {
                    ESP_LOGE(tag,"NATIVE_480_FAILED; restoring 480x288 to prevent a decode/reset loop");
                    carplay_video_profile_fallback();
                    vTaskDelay(pdMS_TO_TICKS(100)); esp_restart();
                }
                xSemaphoreTake(mutex,portMAX_DELAY); ++errors;
                if (f.epoch==epoch.load()) clear_locked();
                xSemaphoreGive(mutex);
                ESP_LOGW(tag,"Decoder/display failed; waiting for next IDR");
            }
        }
        // Release reference pictures after disconnect, even if no new AU arrives.
        // Otherwise the next Lockdown/TLS session competes with the old decoder.
        if (decoder && decoder_epoch!=epoch.load()) {
            decoder->Uninitialize(); WelsDestroyDecoder(decoder); decoder=nullptr;
        }
        xSemaphoreTake(mutex,portMAX_DELAY);
        bool can_recover=wait_idr && config_size;
        xSemaphoreGive(mutex);
        if (can_recover && recovery_requested.exchange(false)) {
            if (!airplay_control_port_request_main_screen_keyframe()) recovery_requested=true;
        }
#if CARPLAY_DIAGNOSTIC_CAPTURE
        if (!capture_requested && decoded>=20 && airplay_control_port_request_main_screen_keyframe()) {
            capture_requested=true;
            ESP_LOGI(tag,"Local diagnostic capture requested one IDR");
        }
#endif
        if (esp_timer_get_time()>next_status) {
            xSemaphoreTake(mutex,portMAX_DELAY);
            bool request_keyframe=wait_idr && config_size;
            ESP_LOGI(tag,"STATUS received=%u decoded=%u dropped=%u errors=%u queued_bytes=%u waiting_IDR=%u",received,decoded,dropped,errors,unsigned(queued_bytes),wait_idr);
            if (clock_valid && esp_timer_get_time()-last_clock_report>10000000) {
                ESP_LOGI(tag,"FRAME_CLOCK minimum_raw_delta_ms=%lld",minimum_clock_delta/1000);
                last_clock_report=esp_timer_get_time();
            }
            xSemaphoreGive(mutex);
            int64_t now=esp_timer_get_time();
            unsigned fps_milli=unsigned(uint64_t(period_frames)*1000000000/(now-last_status));
            ESP_LOGI(tag,"PERF fps=%u.%03u decode_avg_ms=%llu display_avg_ms=%llu psram_free=%u internal_free=%u stack_free=%u",fps_milli/1000,fps_milli%1000,
                period_frames?decode_time/period_frames/1000:0,period_frames?display_time/period_frames/1000:0,
                unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),unsigned(uxTaskGetStackHighWaterMark(nullptr)));
            ESP_LOGI(tag,"LATENCY queue_avg_ms=%llu receive_to_submit_avg_ms=%llu local_max_ms=%lu transport_extra_max_ms=%lu presented=%u catchup_skipped=%u",
                period_frames?queue_time/period_frames/1000:0,period_shown?local_age/period_shown/1000:0,
                (unsigned long)(max_local_age/1000),(unsigned long)(max_transport_lag/1000),period_shown,period_skipped);
            queue_time=local_age=0; max_local_age=max_transport_lag=0;
            period_shown=period_skipped=0;
            last_status=now; next_status=now+3000000; period_frames=0; decode_time=display_time=0;
            if (request_keyframe && airplay_control_port_request_main_screen_keyframe())
                ESP_LOGI(tag,"Requested recovery IDR via encrypted event channel");
        }
    }
}
}
esp_err_t video_live_start() {
    mutex=xSemaphoreCreateMutex(); frames=xQueueCreate(2,sizeof(Frame));
    if (!mutex || !frames) return ESP_ERR_NO_MEM;
    return xTaskCreatePinnedToCore(worker,"h264_live",12288,nullptr,5,nullptr,1)==pdPASS?ESP_OK:ESP_ERR_NO_MEM;
}
void video_live_reset() {
    if (!mutex) return;
    xSemaphoreTake(mutex,portMAX_DELAY); clear_locked(); config_size=0; clock_valid=false; xSemaphoreGive(mutex);
}
extern "C" void video_live_reset_stream() { video_live_reset(); }
extern "C" esp_err_t video_live_config(const uint8_t *p,size_t n) {
    if (!p || !n || n>sizeof(config) || !mutex) return ESP_ERR_INVALID_SIZE;
    xSemaphoreTake(mutex,portMAX_DELAY);
    if (n!=config_size || memcmp(config,p,n)) {
        clear_locked(); memcpy(config,p,n); config_size=n;
        ESP_LOGI(tag,"H264_CONFIG bytes=%u",unsigned(n));
        if (n>=8 && !p[0] && !p[1] && !p[2] && p[3]==1 && (p[4]&31)==7)
            ESP_LOGI(tag,"H264_SPS profile=%u constraints=%02x level=%u",p[5],p[6],p[7]);
    }
    xSemaphoreGive(mutex); return ESP_OK;
}
extern "C" esp_err_t video_live_frame_timed(const uint8_t *p,size_t n,uint64_t sender_ns,uint64_t arrival_us) {
    if (!p || !n || n>maximum || !mutex) return ESP_ERR_INVALID_SIZE;
    bool idr=is_idr(p,n);
    xSemaphoreTake(mutex,portMAX_DELAY); ++received;
    uint32_t lag=0;
    if (sender_ns && arrival_us) {
        int64_t delta=int64_t(arrival_us)-int64_t(sender_ns/1000);
        if (!clock_valid || delta<minimum_clock_delta) { minimum_clock_delta=delta; clock_valid=true; }
        int64_t extra=delta-minimum_clock_delta;
        lag=extra>UINT32_MAX?UINT32_MAX:uint32_t(extra);
    }
#if !CARPLAY_DIAGNOSTIC_CAPTURE
    // Continue authenticating/draining TCP while late; recover references at a fresh IDR.
    // Relative sender/receiver clock offset removes the need to assume synchronized clocks.
    Frame oldest={};
    bool old_queue=xQueuePeek(frames,&oldest,0)==pdTRUE && esp_timer_get_time()-oldest.queued_us>350000;
    if (lag>400000 || old_queue || uxQueueMessagesWaiting(frames)==2) {
        if (!wait_idr) clear_locked();
        if (!idr || lag>400000) { ++dropped; xSemaphoreGive(mutex); return ESP_OK; }
    }
#endif
    size_t prefix=idr?config_size:0;
    if (wait_idr && (!idr || !config_size)) { ++dropped; xSemaphoreGive(mutex); return ESP_OK; }
    if (n+prefix>budget) { ++dropped; clear_locked(); xSemaphoreGive(mutex); return ESP_OK; }
    const uint32_t arrival_epoch=epoch.load();
    int64_t deadline=esp_timer_get_time()+(CARPLAY_DIAGNOSTIC_CAPTURE?15000000:20000);
    // Production allows only a brief budget wait. Long TCP backpressure hides
    // obsolete video in the phone's send queue; diagnostics may deliberately pause.
    while (queued_bytes+n+prefix>budget || uxQueueMessagesWaiting(frames)==2) {
        xSemaphoreGive(mutex); vTaskDelay(pdMS_TO_TICKS(10)); xSemaphoreTake(mutex,portMAX_DELAY);
        if (arrival_epoch!=epoch.load()) { ++dropped; xSemaphoreGive(mutex); return ESP_OK; }
        if (esp_timer_get_time()>deadline) { clear_locked(); break; }
    }
    if (wait_idr && (!idr || !config_size)) { ++dropped; xSemaphoreGive(mutex); return ESP_OK; }
    auto *data=static_cast<uint8_t *>(heap_caps_malloc(prefix+n+64,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    if (!data) { ++dropped; clear_locked(); xSemaphoreGive(mutex); return ESP_OK; }
    if (prefix) memcpy(data, config, prefix);
    memcpy(data + prefix, p, n);
    memset(data + prefix + n, 0, 64);
    Frame f{data,prefix+n,epoch.load(),esp_timer_get_time(),lag};
    if (xQueueSend(frames,&f,0)==pdTRUE) { queued_bytes+=f.size; wait_idr=false; if (idr) recovery_requested=false; }
    else { free(data); ++dropped; clear_locked(); }
    xSemaphoreGive(mutex); return ESP_OK;
}
extern "C" esp_err_t video_live_frame(const uint8_t *p,size_t n) {
    return video_live_frame_timed(p,n,0,0);
}
