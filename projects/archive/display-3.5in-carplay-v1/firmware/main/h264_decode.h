// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#include "wels/codec_api.h"

// Exactly one complete Annex-B AU per call for CarPlay's low-delay stream.
// Preserve already produced output and drain High Profile's picture reorder
// queue after the AU flush. The synthetic High/CABAC fixture checks this path.
inline DECODING_STATE h264_decode_au(ISVCDecoder *decoder,const uint8_t *data,int size,
                                    uint8_t *planes[3],SBufferInfo *output) {
    int result=decoder->DecodeFrame2(data,size,planes,output);
    if (!output->iBufferStatus && result==dsErrorFree)
        result|=decoder->DecodeFrame2(nullptr,0,planes,output);
    if (!output->iBufferStatus && result==dsErrorFree)
        result|=decoder->FlushFrame(planes,output);
    return static_cast<DECODING_STATE>(result);
}
