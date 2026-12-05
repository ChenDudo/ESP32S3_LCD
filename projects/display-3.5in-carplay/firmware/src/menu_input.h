// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
namespace menu_input {
inline unsigned slider_percent(int x) {
    if (x<=50) return 10;
    if (x>=750) return 100;
    return 10+unsigned((x-50)*90+350)/700;
}
inline bool slider_hit(int x,int y) { return x>=30 && x<770 && y>=310 && y<370; }
struct EdgeSwipe {
    int x=0,y=0;
    int64_t started=0;
    bool active=false;
    bool begin(int px,int py,unsigned contacts,int64_t now) {
        x=px; y=py; started=now;
        // Leave the dock/Home and screen corners available for normal taps.
        active=contacts==1 && px>=100 && px<=700 && py>=452 && py<480;
        return active;
    }
    bool update(int px,int py,unsigned contacts,int64_t now) {
        if (!active) return false;
        if (contacts!=1 || now-started>800000 || px-x>90 || x-px>90 || py-y>12) { active=false; return false; }
        if (y-py>=72) { active=false; return true; }
        return false;
    }
};
}
