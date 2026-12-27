#include "radio_icon.h"
#include <cassert>
#include <cstdio>
#include <cstring>

namespace {
constexpr uint64_t own = 0x60CEEE3478BCB5AEull;
int state = 0, requests = 0, maps = 0, assignments = 0, restores = 0;
BOOL canMap = TRUE, canAssign = TRUE;

radio::RadioIcon host() {
    radio::RadioIcon icon;
    icon.load = [](const char* name) {
        assert(!strcmp(name, "netease_radio_bd"));
        ++requests; return state;
    };
    icon.map = [](uint64_t key, const char* dictionary, const char* texture) {
        assert(state == 1 && key == own && !strcmp(dictionary, "netease_radio_bd"));
        assert(!strcmp(texture, "netease_radio_bd_wheel"));
        ++maps; return canMap;
    };
    icon.set = [](uint32_t station, uint64_t key) {
        assert(station == 42 && key == own && canMap);
        ++assignments; return canAssign;
    };
    icon.restore = [](uint64_t key) { assert(key == own); ++restores; };
    return icon;
}
}  // namespace

int main() {
    auto icon = host();
    assert(!icon.poll(0, 0) && !requests);
    assert(!icon.poll(42, 100) && !maps);
    state = 1;
    assert(icon.poll(42, 200) && !icon.poll(42, 300));
    assert(requests == 2 && maps == 1 && assignments == 1 && !restores);

    state = -1;
    auto missing = host();
    assert(missing.poll(42, 0) && !missing.poll(42, 100));
    state = 0;
    auto pending = host();
    assert(!pending.poll(42, 0) && pending.poll(42, 15000) && !pending.poll(42, 15100));
    assert(maps == 1 && assignments == 1 && !restores);

    state = 1; canMap = FALSE;
    assert(host().poll(42, 0) && assignments == 1 && !restores);
    canMap = TRUE; canAssign = FALSE;
    assert(host().poll(42, 0) && assignments == 2 && restores == 1);
    puts("PASS: private wheel icon key, pending stream, missing dictionary, rejection rollback");
}
