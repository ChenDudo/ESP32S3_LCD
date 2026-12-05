/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "airplay_host_ui.h"
#include "host_ui_fixtures.h"
#include <assert.h>
#include <string.h>
static airplay_rtsp_request_t request;
static bool submit(const uint8_t *body,size_t size) {
    request.body=body; request.body_len=size;
    return airplay_host_ui_handle(&request);
}
int main(void) {
    memcpy(request.method,"POST",5); memcpy(request.path,"/command",9);
    assert(!airplay_host_ui_take());
    assert(submit(host_ui,sizeof(host_ui)) && airplay_host_ui_take() && !airplay_host_ui_take());
    assert(submit(host_ui_empty,sizeof(host_ui_empty)) && airplay_host_ui_take());
    assert(submit(host_ui_no_params,sizeof(host_ui_no_params)) && airplay_host_ui_take());
    assert(!submit(video_ui,sizeof(video_ui)) && !airplay_host_ui_take());
    assert(!submit(other_command,sizeof(other_command)));
    assert(!submit(bad_params,sizeof(bad_params)));
    assert(!submit(bad_url,sizeof(bad_url)));
    assert(!submit(long_url,sizeof(long_url)));
    for (size_t n=0;n<sizeof(host_ui);++n) assert(!submit(host_ui,n));
    memcpy(request.method,"GET",4);
    assert(!submit(host_ui,sizeof(host_ui)));
    memcpy(request.method,"POST",5); memcpy(request.path,"/other",7);
    assert(!submit(host_ui,sizeof(host_ui)) && !airplay_host_ui_take());
    return 0;
}
