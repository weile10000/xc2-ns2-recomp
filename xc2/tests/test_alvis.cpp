// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/alvis/editor.h"
#include <cassert>
#include <initializer_list>

using namespace alvis;

int main() {
    for (auto title : {Title::XC1, Title::XC2, Title::XC3}) {
        // Synthetic adapters with distinct caps; no assumptions about XC1/3 layouts.
        Sample s{{title, Field::Currency, title == Title::XC2 ? 999999999u : 500u}, 1, 30, true};
        Editor e;
        int writes = 0;
        auto commit = [&](uint32_t old, uint32_t next) {
            assert(s.value == old);
            s.value = next;
            ++writes;
            return true;
        };
        assert(!e.preview(s, s.value));
        assert(!e.preview(s, s.spec.maximum + 1));
        auto invalid = s;
        invalid.writable = false;
        assert(!e.preview(invalid, 1));
        invalid = s;
        invalid.epoch = 0;
        assert(!e.preview(invalid, 1));
        assert(!e.preview(s, 5, true));
        assert(e.preview(s, 0));
        e.tick(s, commit);
        assert(!writes && e.status() == Result::Confirm);
        e.cancel();
        e.confirm();
        e.tick(s, commit);
        assert(!writes);
        for (int i=0; i<5; ++i) {
            auto changed = s;
            if (i == 0) ++changed.epoch;
            if (i == 1) ++changed.value;
            if (i == 2) changed.writable = false;
            if (i == 3) changed.spec.title = title == Title::XC2 ? Title::XC3 : Title::XC2;
            if (i == 4) --changed.spec.maximum;
            assert(e.preview(s, 0));
            e.confirm();
            e.tick(changed, commit);
            assert(!writes && e.status() == Result::Expired);
        }
        assert(e.preview(s, s.spec.maximum));
        e.confirm();
        e.tick(s, commit);
        e.tick(s, commit);
        assert(writes == 1 && s.value == s.spec.maximum && e.inverse()->target == 30);
        assert(!e.preview(s, 29, true));
        assert(e.preview(s, 30, true));
        e.confirm();
        e.tick(s, commit);
        assert(s.value == 30 && writes == 2 && !e.inverse() && e.status() == Result::Restored);
        assert(e.preview(s, 0));
        e.confirm();
        e.tick(s, commit);
        s.value = 5;
        e.tick(s, commit);
        assert(!e.inverse() && !e.preview(s, 30, true));
        assert(e.preview(s, 1));
        e.confirm();
        e.tick(s, [](uint32_t, uint32_t) { return false; });
        assert(e.status() == Result::Failed && !e.inverse() && !e.plan());
    }
}
