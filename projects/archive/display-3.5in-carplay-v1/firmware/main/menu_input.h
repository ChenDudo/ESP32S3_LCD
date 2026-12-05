// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
// 本板菜单是 480x320（上游是 800x480），滑条和底部上滑手势的命中区同步缩小。
namespace menu_input {
inline unsigned slider_percent(int x) {
    if (x<=18) return 10;
    if (x>=462) return 100;
    return 10+unsigned((x-18)*90+222)/444;
}
inline bool slider_hit(int x,int y) { return x>=18 && x<462 && y>=210 && y<250; }
struct EdgeSwipe {
    int x=0,y=0;
    int64_t started=0;
    bool active=false;
    bool begin(int px,int py,unsigned contacts,int64_t now) {
        x=px; y=py; started=now;
        // 底部中间 48px 内、单指、避开左右角
        active=contacts==1 && px>=60 && px<=420 && py>=272;
        return active;
    }
    bool update(int px,int py,unsigned contacts,int64_t now) {
        if (!active) return false;
        if (contacts!=1 || now-started>800000 || px-x>50 || x-px>50 || py-y>8) { active=false; return false; }
        if (y-py>=48) { active=false; return true; }
        return false;
    }
};
}
