// Compile with /Itests/host before the SDK. Never add this path to production.
#include "../../src/hosts/vicehook/plugin.cpp"

std::string wheel;
int writes = 0;
bool rejectLabel = false;

void checkLabel(NativeStation& station) {
    station.setLabel = [](uint32_t key, const char* text) -> BOOL {
        assert(key == 42 && strlen(text) <= 511);
        ++writes;
        if (rejectLabel) return FALSE;
        wheel = text;
        return TRUE;
    };
    radio::Snapshot s;
    s.hasTrack = s.playing = true;
    s.currentTrack.title = "夜色";
    s.currentTrack.artist = "Alice";
    station.updateLabel(s, false, 1000);
    assert(!writes);
    station.updateLabel(s, true, 1100);
    station.updateLabel(s, true, 1200);
    assert(writes == 1 && wheel == "网易云音乐 | 夜色 - Alice");
    s.currentTrack.title = "你好~n~<br>\n" + std::string(200, 'a');
    station.updateLabel(s, true, 1300);
    assert(wheel.find_first_of("~<>\n") == std::string::npos && wheel.find("... - Alice") != std::string::npos);
    s.loading = true;
    station.updateLabel(s, true, 1400);
    assert(wheel == "网易云音乐");
    language = 9;
    s.loading = s.config.wheelTrack = false;
    station.updateLabel(s, true, 1500);
    assert(wheel == "網易雲音樂");
    language = 0;
    rejectLabel = true;
    station.updateLabel(s, false, 1600);
    const auto n = writes;
    rejectLabel = false;
    station.updateLabel(s, false, 1700);
    assert(writes == n);
    station.updateLabel(s, false, 6600);
    assert(wheel == "NetEase Cloud Music");
    puts("PASS: own label only, no duplicate writes, clipping, restore, retry, language branches");
}
int main(){
    NativeStation station;
    station.add=[](const char*,const char* title,const wchar_t* folder)->uint32_t {
        assert(!folder && !strcmp(title,"网易云音乐")); ++calls; return 42; };
    station.current=[](){return chosen;}; station.canReadPower=true;
    g_gameState=[](uint32_t*){return stateBits;};
    radio::Config cfg;
    auto poll=[&](bool expected){pollRadio(station,cfg,1000);assert(g_wanted==expected);};
    poll(false); chosen=42; poll(false);
    assert(!mediaShortcut(station, 1005)); // A key must not confirm a pending tune.
    poll(true); assert(mediaShortcut(station, 1101));
    chosen=11;
    assert(!mediaShortcut(station, 1102) && !g_wanted); // Switched between polls.
    chosen=42; poll(false); poll(true);
    cfg.cardMode = radio::CARD_OFF;
    assert(!cardVisible(cfg, 1103));
    g_previewUntilMs = 1110;
    assert(cardVisible(cfg, 1104) && !cardVisible(cfg, 1110));
    g_previewUntilMs = 0;
    puts("PASS: shortcut tune recheck and explicit-only preview for disabled card");
    powerOn=false;poll(false);powerOn=true;poll(false);poll(true);
    station.canReadPower=false;poll(false);station.canReadPower=true;poll(false);poll(true);
    changing=true;poll(false);chosen=73;changing=false;poll(false);
    chosen=42;poll(false);poll(true);car=2;poll(false);poll(true);
    stateBits=1024|2048;poll(true);
    for(uint32_t bits:{1u,2u,4u,16u,32u,0x80000000u}){stateBits=bits;poll(false);assert(gameFrozen());}
    stateBits=0;poll(false);poll(true);car=0;poll(false);
    car=4; chosen=11;poll(false);poll(false);hasRadio=false;poll(false);
    assert(calls==1);
    puts("PASS: registration once, selection by ID not 140, off, unknown, retune, swap, pause state, exit");
    checkLabel(station);
    station.canReadVolume = true;
    assert(station.vehicleGain(Entity{}) == 1.0f && !volumeReads);
    const Entity testCar{1, 0};
    for (float sample : {0.0f, 0.4f, 1.0f, -0.1f, 2.0f, float(NAN)}) {
        vehicleVolume = sample;
        assert(station.vehicleGain(testCar) == (sample >= 0 && sample <= 1 ? sample : 1.0f));
    }
    const int reads = volumeReads;
    cfg.vehicleVolume = true; chosen = 42; hasRadio = true;
    poll(false); poll(true);
    assert(volumeReads == reads + 1);
    chosen = 73; poll(false);
    assert(volumeReads == reads + 1);
    puts("PASS: volume reads only after stable tune, zero and invalid samples");
}
