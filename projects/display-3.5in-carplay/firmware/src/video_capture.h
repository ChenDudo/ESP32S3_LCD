// Local UART diagnosis only. Runtime phone footage stays in ignored artifacts.
#pragma once
#define CARPLAY_DIAGNOSTIC_CAPTURE 0
#if CARPLAY_DIAGNOSTIC_CAPTURE
#include "mbedtls/base64.h"
#include "esp_rom_crc.h"
#include <stdio.h>
#include "display.h"
inline void capture_keyframe(const uint8_t *data,size_t size,uint8_t *planes[3],const SSysMEMBuffer &s) {
    uint32_t crc=0;
    for (int p=0;p<3;++p) {
        int width=p?s.iWidth/2:s.iWidth,height=p?s.iHeight/2:s.iHeight,stride=s.iStride[p?1:0];
        for (int y=0;y<height;++y) crc=esp_rom_crc32_le(crc,planes[p]+y*stride,width);
    }
    printf("H264_CAPTURE_BEGIN bytes=%u width=%d height=%d i420_crc32=%08lx rgb565_crc32=%08lx\n",unsigned(size),s.iWidth,s.iHeight,(unsigned long)crc,(unsigned long)display_frame_crc());
    for (size_t offset=0;offset<size;offset+=192) {
        unsigned char encoded[257]={}; size_t written=0;
        size_t n=size-offset<192?size-offset:192;
        if (mbedtls_base64_encode(encoded,sizeof(encoded),&written,data+offset,n)) break;
        encoded[written]=0; printf("H264_CAPTURE_DATA %s\n",encoded);
    }
    printf("H264_CAPTURE_END\n"); fflush(stdout);
}
#endif
