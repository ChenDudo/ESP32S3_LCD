#include "video.h"
#include "display.h"
#include <string.h>
#include "esp_h264_dec_sw.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_rom_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern const uint8_t sample_start[] asm("_binary_test_stream_bin_start");
extern const uint8_t sample_end[] asm("_binary_test_stream_bin_end");
extern const uint8_t small_start[] asm("_binary_bench_320x192_bin_start");
extern const uint8_t small_end[] asm("_binary_bench_320x192_bin_end");
extern const uint8_t large_start[] asm("_binary_bench_800x480_bin_start");
extern const uint8_t large_end[] asm("_binary_bench_800x480_bin_end");

static void run_sample(const char *name, const uint8_t *start, const uint8_t *end, uint32_t expected_crc, unsigned expected_frames) {
    const char *tag="BENCH";
    esp_h264_dec_cfg_sw_t cfg={}; cfg.pic_type=ESP_H264_RAW_FMT_I420;
    esp_h264_dec_handle_t dec=nullptr;
    if (esp_h264_dec_sw_new(&cfg,&dec)!=ESP_H264_ERR_OK) { ESP_LOGE(tag,"create failed"); return; }
    if (esp_h264_dec_open(dec)!=ESP_H264_ERR_OK) { esp_h264_dec_del(dec); return; }
    esp_h264_dec_param_sw_handle_t param=nullptr;
    esp_h264_dec_sw_get_param_hd(dec,&param);
    const size_t size=end-start;
    // Same memory placement expected for incoming video; decoder may modify input.
    auto *input=static_cast<uint8_t *>(heap_caps_malloc(size+64,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    if (!input) { esp_h264_dec_del(dec); ESP_LOGE(tag,"input allocation failed"); return; }
    memcpy(input,start,size); memset(input+size,0,64);
    size_t pos=0; unsigned frames=0, errors=0; int64_t decode_us=0, render_us=0;
    const int64_t started=esp_timer_get_time();
    ESP_LOGI(tag,"START %s synthetic H264 -> 800x480 LCD; NOT CarPlay",name);
    while (pos+4<=size) {
        uint32_t n=(uint32_t(input[pos])<<24)|(uint32_t(input[pos+1])<<16)|(uint32_t(input[pos+2])<<8)|input[pos+3];
        pos+=4;
        if (!n || n>size-pos) { ++errors; break; }
        esp_h264_dec_in_frame_t in={}; in.raw_data.buffer=input+pos; in.raw_data.len=n;
        while (in.raw_data.len) {
            esp_h264_dec_out_frame_t out={};
            auto before=esp_timer_get_time();
            auto rc=esp_h264_dec_process(dec,&in,&out);
            decode_us+=esp_timer_get_time()-before;
            if (rc!=ESP_H264_ERR_OK || !in.consume || in.consume>in.raw_data.len) {
                ESP_LOGE(tag,"decode=%d consumed=%lu remaining=%lu",int(rc),(unsigned long)in.consume,(unsigned long)in.raw_data.len);
                ++errors; break;
            }
            if (out.out_size && out.outbuf) {
                esp_h264_resolution_t res={}; esp_h264_dec_get_resolution(param,&res);
                if (!frames) {
                    uint32_t crc=esp_rom_crc32_le(0,out.outbuf,out.out_size);
                    ESP_LOGI(tag,"FIRST_FRAME %ux%u bytes=%lu crc32=%08lx reference=%08lx %s",res.width,res.height,(unsigned long)out.out_size,(unsigned long)crc,(unsigned long)expected_crc,crc==expected_crc?"MATCH":"MISMATCH");
                    if (crc!=expected_crc) ++errors;
                }
                before=esp_timer_get_time();
                auto er=display_i420(out.outbuf,out.out_size,res.width,res.height);
                render_us+=esp_timer_get_time()-before;
                if (er!=ESP_OK) { ESP_LOGE(tag,"display: %s",esp_err_to_name(er)); ++errors; }
                ++frames;
            }
            in.raw_data.buffer+=in.consume; in.raw_data.len-=in.consume;
        }
        if (errors) break;
        pos+=n;
        vTaskDelay(1); // Permit idle/watchdog and the USB host to run.
    }
    int64_t total=esp_timer_get_time()-started;
    if (frames!=expected_frames || pos!=size) ++errors;
    ESP_LOGI(tag,"RESULT %s frames=%u errors=%u decode_ms=%.1f render_wait_ms=%.1f wall_ms=%.1f decode_fps=%.2f displayed_fps=%.2f",
        name,frames,errors,decode_us/1000.,render_us/1000.,total/1000., decode_us?frames*1e6/decode_us:0.,total?frames*1e6/total:0.);
    free(input); esp_h264_dec_close(dec); esp_h264_dec_del(dec);
}

void video_benchmark() {
    run_sample("reference_320x240",sample_start,sample_end,0x012307b1,40);
    run_sample("bench_320x192",small_start,small_end,0x4e2650c4,60);
    run_sample("bench_800x480",large_start,large_end,0xc5b42fba,30);
}

void video_smoke_test() {
    run_sample("reference_320x240", sample_start, sample_end, 0x012307b1, 40);
}
