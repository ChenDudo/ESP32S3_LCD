#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct { unsigned width,height,fps; const char *label; bool experimental; } carplay_video_profile_t;
unsigned carplay_video_profile_count(void);
unsigned carplay_video_profile_index(void);
const carplay_video_profile_t *carplay_video_profile_at(unsigned index);
const carplay_video_profile_t *carplay_video_profile_current(void);
esp_err_t carplay_video_profile_select(unsigned index);
bool carplay_video_profile_did_fallback(void);
void carplay_video_profile_fallback(void);
void carplay_video_profile_confirm(void);
#ifdef __cplusplus
}
#endif
