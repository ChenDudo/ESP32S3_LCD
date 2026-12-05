// SPDX-License-Identifier: GPL-3.0-or-later
#include "wels/codec_api.h"
#include "h264_decode.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include <string.h>
#include "../assets/high_ltr_crc.h"

extern const uint8_t fixture_start[] asm("_binary_high_fixture_bin_start");
extern const uint8_t fixture_end[] asm("_binary_high_fixture_bin_end");
extern const uint8_t ltr_start[] asm("_binary_high_ltr_bin_start");
extern const uint8_t ltr_end[] asm("_binary_high_ltr_bin_end");

static bool run_fixture(const char *name,const uint8_t *start,const uint8_t *end,
                        const uint32_t *expected,unsigned count,bool packed,unsigned passes=1) {
    ISVCDecoder *decoder=nullptr;
    long created=WelsCreateDecoder(&decoder);
    bool ok=created==0 && decoder;
    unsigned checked=0;
    if (ok) {
        int threads=0,trace=WELS_LOG_ERROR;
        decoder->SetOption(DECODER_OPTION_NUM_OF_THREADS,&threads);
        decoder->SetOption(DECODER_OPTION_TRACE_LEVEL,&trace);
        SDecodingParam cfg={}; cfg.sVideoProperty.eVideoBsType=VIDEO_BITSTREAM_AVC;
        cfg.uiTargetDqLayer=255; cfg.sVideoProperty.size=sizeof(cfg.sVideoProperty);
        cfg.eEcActiveIdc=ERROR_CON_DISABLE;
        long initialized=decoder->Initialize(&cfg);
        ok=initialized==0;
        const uint8_t *begin=start;
        for (unsigned pass=0;ok && pass<passes;++pass) {
        start=begin; checked=0;
        while (ok && start<end && checked<count) {
            size_t n=end-start;
            if (packed) {
                if (n<4) { ok=false; break; }
                n=(uint32_t(start[0])<<24)|(uint32_t(start[1])<<16)|(uint32_t(start[2])<<8)|start[3];
                start+=4;
            }
            if (!n || n>size_t(end-start)) { ok=false; break; }
            auto *input=static_cast<uint8_t *>(heap_caps_calloc(1,n+64,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
            if (!input) { ok=false; break; }
            memcpy(input,start,n); start+=n;
            uint8_t *planes[3]={}; SBufferInfo out={};
            auto rc=h264_decode_au(decoder,input,int(n),planes,&out);
            free(input);
            auto &s=out.UsrData.sSystemBuffer;
            ok=rc==dsErrorFree && out.iBufferStatus==1 && s.iWidth==160 && s.iHeight==96;
            uint32_t crc=0;
            if (ok) {
                for (int p=0;p<3 && ok;++p) {
                    int w=p?80:160,h=p?48:96,stride=s.iStride[p?1:0];
                    if (!planes[p] || stride<w) { ok=false; break; }
                    for (int y=0;y<h;++y) crc=esp_rom_crc32_le(crc,planes[p]+y*stride,w);
                }
                ok=ok && crc==expected[checked];
            }
            ESP_LOGI("H264_SELFTEST","%s pass=%u frame=%u crc32=%08lx reference=%08lx %s",name,pass,checked,(unsigned long)crc,(unsigned long)expected[checked],ok?"MATCH":"FAIL");
            if (ok) ++checked;
        }
        ok=ok && checked==count && start==end;
        }
        decoder->Uninitialize(); WelsDestroyDecoder(decoder);
    }
    return ok && checked==count && start==end;
}

bool video_decoder_self_test() {
    static constexpr uint32_t high_crc[]={0xf0cd6fbaU};
    return run_fixture("SYNTHETIC_HIGH_CABAC_8x8",fixture_start,fixture_end,high_crc,1,false) &&
           run_fixture("SYNTHETIC_NONZERO_LTR",ltr_start,ltr_end,high_ltr_crc,4,true,8);
}
