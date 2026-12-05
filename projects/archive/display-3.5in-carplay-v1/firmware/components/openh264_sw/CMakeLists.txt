# Portable Cisco OpenH264 v2.6.0 decoder. Fetch with scripts/fetch_openh264.py.
if(CMAKE_BUILD_EARLY_EXPANSION)
    idf_component_register(REQUIRES pthread heap esp_timer)
    return()
endif()
set(root "${CMAKE_CURRENT_LIST_DIR}/../../external/openh264")
if(NOT EXISTS "${root}/codec/decoder/plus/src/welsDecoderExt.cpp")
    message(FATAL_ERROR "Run the shared Python environment with scripts/fetch_openh264.py first")
endif()
file(GLOB common "${root}/codec/common/src/*.cpp")
file(GLOB decoder "${root}/codec/decoder/core/src/*.cpp" "${root}/codec/decoder/plus/src/*.cpp")
# Generate two ESP-specific translations, retaining upstream copyright notices.
set(thread "${root}/codec/common/src/WelsThreadLib.cpp")
set(memory "${root}/codec/common/src/memory_align.cpp")
list(REMOVE_ITEM common "${thread}" "${memory}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${thread}" "${memory}")
file(READ "${thread}" code)
string(REPLACE "#elif !defined(__Fuchsia__)" "#elif !defined(__Fuchsia__) && !defined(ESP_PLATFORM)" code "${code}")
string(REPLACE "#ifdef ANDROID_NDK\n  pInfo" "#ifdef ESP_PLATFORM\n  pInfo->ProcessorCount = 1;\n  return WELS_THREAD_ERROR_OK;\n#elif defined(ANDROID_NDK)\n  pInfo" code "${code}")
string(REPLACE "err = pthread_attr_setscope (&at, PTHREAD_SCOPE_SYSTEM);" "/* ESP-IDF uses its default pthread scheduling scope. */" code "${code}")
string(REPLACE "err = pthread_attr_setschedpolicy (&at, SCHED_FIFO);" "/* ESP-IDF pthread scheduling is configured by esp_pthread. */" code "${code}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/WelsThreadLib_esp.cpp" "${code}")
file(READ "${memory}" code)
string(REPLACE "#include <stdlib.h>" "#include <stdlib.h>\n#include \"esp_heap_caps.h\"" code "${code}")
string(REPLACE "malloc (kiActualRequestedSize)" "heap_caps_malloc (kiActualRequestedSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)" code "${code}")
string(REPLACE "if (NULL == pBuf)\n    return NULL;" "if (NULL == pBuf) { printf(\"OpenH264 allocation failed bytes=%lu tag=%s free_psram=%u\\n\", (unsigned long)kiActualRequestedSize, kpTag, (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM)); return NULL; }" code "${code}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/memory_align_esp.cpp" "${code}")
set(core "${root}/codec/decoder/core/src/decoder_core.cpp")
list(REMOVE_ITEM decoder "${core}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${core}")
file(READ "${core}" code)
# Xtensa's int32_t is long: match the existing header declarations exactly.
string(REPLACE "ExpandBsBuffer (PWelsDecoderContext pCtx, const int kiSrcLen)" "ExpandBsBuffer (PWelsDecoderContext pCtx, const int32_t kiSrcLen)" code "${code}")
string(REPLACE "ExpandBsLenBuffer (PWelsDecoderContext pCtx, const int kiCurrLen)" "ExpandBsLenBuffer (PWelsDecoderContext pCtx, const int32_t kiCurrLen)" code "${code}")
# Start small; upstream CheckBsBuffer/ExpandBsBuffer grows this safely as needed.
string(REPLACE "pCtx->iMaxBsBufferSizeInByte = MIN_ACCESS_UNIT_CAPACITY * MAX_BUFFERED_NUM;" "pCtx->iMaxBsBufferSizeInByte = 256 * 1024;" code "${code}")
# This decoder rejects field pictures. For frame pictures LongTermPicNum equals
# LongTermFrameIdx (H.264 8.2.4.1). MMCO 3/6 has no long_term_pic_num syntax;
# leaving its separate field at zero breaks nonzero LTR indices used by iOS.
string(REPLACE "kpRefMarking->sMmcoRef[iIdx].iLongTermFrameIdx = uiCode;"
    "kpRefMarking->sMmcoRef[iIdx].iLongTermFrameIdx = uiCode;\n          kpRefMarking->sMmcoRef[iIdx].uiLongTermPicNum = uiCode;" code "${code}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/decoder_core_esp.cpp" "${code}")
# FlushFrame passes NULL in single-thread mode. Upstream's no-reorder release
# misses that context and never decrements picture iRefCount, exhausting the DPB.
# Mirror the context lookup already used by ReleaseBufferedReadyPictureReorder.
set(plus "${root}/codec/decoder/plus/src/welsDecoderExt.cpp")
list(REMOVE_ITEM decoder "${plus}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${plus}")
file(READ "${plus}" code)
set(no_reorder "void CWelsDecoder::ReleaseBufferedReadyPictureNoReorder(PWelsDecoderContext pCtx, unsigned char** ppDst, SBufferInfo* pDstInfo)\n{")
string(FIND "${code}" "${no_reorder}" release_offset)
if(release_offset EQUAL -1)
    message(FATAL_ERROR "OpenH264 no-reorder patch no longer matches upstream")
endif()
string(REPLACE "${no_reorder}" "${no_reorder}\n  if (pCtx == NULL && m_iThreadCount <= 1) pCtx = m_pDecThrCtx[0].pCtx;" code "${code}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/welsDecoderExt_esp.cpp" "${code}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/version_gen.h" "#define VERSION_NUMBER \"2.6.0 ESP32-S3 portable\"\n")
idf_component_register(SRCS ${common} ${decoder}
    "${CMAKE_CURRENT_BINARY_DIR}/WelsThreadLib_esp.cpp" "${CMAKE_CURRENT_BINARY_DIR}/memory_align_esp.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/decoder_core_esp.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/welsDecoderExt_esp.cpp"
    INCLUDE_DIRS "${root}/codec/api" "${root}/codec/api/wels"
    PRIV_INCLUDE_DIRS "${root}/codec/common/inc" "${root}/codec/decoder/core/inc" "${root}/codec/decoder/plus/inc" "${CMAKE_CURRENT_BINARY_DIR}"
    REQUIRES pthread heap esp_timer)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -fno-strict-aliasing -Wno-error -Wno-unused-function -Wno-unused-variable -Wno-error=format -Wno-format)
target_compile_definitions(${COMPONENT_LIB} PRIVATE GENERATED_VERSION_HEADER=1)
