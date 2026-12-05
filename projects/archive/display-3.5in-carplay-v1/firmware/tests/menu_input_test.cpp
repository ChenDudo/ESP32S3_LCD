// SPDX-License-Identifier: GPL-3.0-or-later
#include "menu_input.h"
#include <assert.h>
int main() {
    using namespace menu_input;
    assert(slider_percent(-1)==10 && slider_percent(50)==10);
    assert(slider_percent(400)==55 && slider_percent(750)==100 && slider_percent(900)==100);
    assert(slider_hit(400,340) && !slider_hit(400,300));
    EdgeSwipe s;
    assert(!s.begin(50,460,1,0)); // Home remains usable.
    assert(!s.begin(400,430,1,0)); // Ordinary map gesture.
    assert(!s.begin(400,460,2,0));
    assert(s.begin(400,465,1,1000));
    assert(!s.update(410,440,1,20000));
    assert(s.update(415,390,1,150000));
    assert(!s.update(415,380,1,160000)); // One action per gesture.
    assert(s.begin(400,465,1,0));
    assert(!s.update(510,390,1,100000)); // Sideways cancels.
    assert(!s.update(400,390,1,150000));
    assert(s.begin(400,465,1,0));
    assert(!s.update(400,390,1,900000)); // Slow drag cancels.
    assert(s.begin(400,465,1,0));
    assert(!s.update(400,390,2,100000));
    return 0;
}
