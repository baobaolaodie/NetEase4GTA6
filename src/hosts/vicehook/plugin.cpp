// ViceHook compatibility host. Native station selection controls the MFPlay backend.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifndef WINVER
#define WINVER 0x0A00
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <shellapi.h>

#include <atomic>
#include <math.h>
#include <iterator>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

#include "radio_engine.h"
#include "web_server.h"
#ifdef NER_OPTIONAL_UI
#include "main.h"  // SDK types only. No link to ViceHook.dll.
extern "C" void ner_command(int code);
extern "C" int ner_selected();
#else
#include "natives.h"
#include "netease_api.h"
#include "radio_icon.h"
#include "radio_policy.h"
#endif

namespace {

const char* const kTriggerNames[4] = {"关台播放（兼容）", "原生网易云电台", "任意载具内", "仅手动控制"};
const char* const kPlayModeNames[3] = {"列表循环", "随机播放", "单曲循环"};
const char* const kQualityNames[3] = {"标准 128k", "极高 320k", "无损 FLAC"};
const char* const kPadNames[3]     = {"关闭", "右摇杆按下 + 十字键", "A 播放暂停 / X 下一首"};
const char* const kCardNames[3]    = {"关闭", "自动（切歌/上车显示）", "常驻显示"};
const char* const kPosNames[6]     = {"右上角", "左上角", "顶部居中", "右下角", "左下角", "底部居中"};

// 手柄状态
struct Pad { unsigned short buttons; unsigned char lt, rt; short lx, ly, rx, ry; };
typedef BOOL (*GetPadFn)(Pad*);
GetPadFn g_getPad = nullptr;
constexpr unsigned short kUp = 0x0001, kDown = 0x0002, kLeft = 0x0004, kRight = 0x0008;
constexpr unsigned short kRS = 0x0080, kRB = 0x0200, kA = 0x1000, kB = 0x2000, kX = 0x4000;

#ifdef NER_OPTIONAL_UI
// Published only after the host schedules our first script frame.
std::atomic<bool> uiReady{false};
std::atomic<int> uiLanguage{-1};
uint32_t (*readState)(uint32_t*) = nullptr;
decltype(&::scriptWait) scriptWait = nullptr;
decltype(&::blockGameInput) blockGameInput = nullptr;
decltype(&::drawRect) drawRect = nullptr;
decltype(&::drawText) drawText = nullptr;
decltype(&::drawImage) drawImage = nullptr;
decltype(&::createTexture) createTexture = nullptr;
decltype(&::showNotification) showNotification = nullptr;
decltype(&::nativeInit) nativeInit = nullptr;
decltype(&::nativeCall) nativeCall = nullptr;
decltype(&::nativeExists) nativeExists = nullptr;
#else
HMODULE g_hModule = nullptr;
#endif
std::atomic<bool> g_exiting{false};

// 键盘事件队列（由 ViceHook 键盘回调入队，scriptMain 每帧消费）
enum KeyEvt { KE_TOGGLE_MENU, KE_UP, KE_DOWN, KE_LEFT, KE_RIGHT, KE_ENTER, KE_BACK, KE_ALT_PLAY, KE_ALT_NEXT, KE_ALT_PREV };
// A bounded queue, with no heap-owned static objects to destroy during DLL detach.
SRWLOCK g_keyLock = SRWLOCK_INIT;
KeyEvt keys[32]{};
unsigned keyHead = 0, keyCount = 0;

void pushKey(KeyEvt e) {
    AcquireSRWLockExclusive(&g_keyLock);
    if (keyCount < 32) keys[(keyHead + keyCount++) % 32] = e;
    ReleaseSRWLockExclusive(&g_keyLock);
}

bool popKey(KeyEvt& ev) {
    AcquireSRWLockExclusive(&g_keyLock);
    const bool available = keyCount != 0;
    if (available) {
        ev = keys[keyHead];
        keyHead = (keyHead + 1) % 32;
        --keyCount;
    }
    ReleaseSRWLockExclusive(&g_keyLock);
    return available;
}

void onKeyboard(DWORD key, WORD /*repeats*/, BYTE /*scanCode*/, BOOL /*isExtended*/,
                BOOL isWithAlt, BOOL wasDownBefore, BOOL isUpNow) {
    if (isUpNow || (wasDownBefore && (isWithAlt || key == VK_F5))) return;
    if (key == VK_F5) { pushKey(KE_TOGGLE_MENU); return; }
    if (isWithAlt) {
#ifdef NER_OPTIONAL_UI
        return; // The independent station handles media keys without ViceHook.
#else
        if (key == 'P') { pushKey(KE_ALT_PLAY); return; }
        if (key == VK_RIGHT) { pushKey(KE_ALT_NEXT); return; }
        if (key == VK_LEFT)  { pushKey(KE_ALT_PREV); return; }
#endif
    }
    if (key == VK_UP || key == VK_NUMPAD8)    pushKey(KE_UP);
    else if (key == VK_DOWN || key == VK_NUMPAD2)  pushKey(KE_DOWN);
    else if (key == VK_LEFT || key == VK_NUMPAD4)  pushKey(KE_LEFT);
    else if (key == VK_RIGHT || key == VK_NUMPAD6) pushKey(KE_RIGHT);
    else if (key == VK_RETURN || key == VK_NUMPAD5) pushKey(KE_ENTER);
    else if (key == VK_BACK || key == VK_ESCAPE || key == VK_NUMPAD0) pushKey(KE_BACK);
}

// Cache the two textures per cover once for each of the 64 covers retained by the engine.
struct ArtTex { char path[260]; int tex; };
ArtTex g_arts[128];
int g_artCount = 0;

float g_W = 2560, g_H = 1440;
uint64_t g_lastWinMs = 0;
uint64_t g_showUntilMs = 0;
uint64_t g_previewUntilMs = 0;

bool g_menuOpen = false;
int  g_menuSel = 0;
int  g_plSelIdx = 0;  // 菜单“切换歌单”行当前选中的歌单下标
#ifdef NER_OPTIONAL_UI
// Trigger modes, station-name fallback and simulated volume only apply to the legacy ASI.
constexpr int menuRows[] = {0,1,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
#else
constexpr int menuRows[] = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18};
bool g_inCar = false;
bool g_wanted = false;
#endif
constexpr int kMenuRowCount = int(std::size(menuRows));
unsigned short g_prevPad = 0;
int64_t g_lastTrackId = -1;
bool g_lastPlaying = false;

void showCardMs(uint64_t ms = 6000) { g_showUntilMs = GetTickCount64() + ms; }
bool mediaHere() {
#ifdef NER_OPTIONAL_UI
    return ner_selected() != 0;
#else
    return g_inCar && g_wanted;
#endif
}

void openWebBrowser() {
    int port = radio::WebServer::instance().port();
    if (port <= 0) port = 16380;
    std::wstring url = L"http://127.0.0.1:" + std::to_wstring(port);
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    std::string msg = "网易云电台：已在浏览器打开控制台 http://127.0.0.1:" + std::to_string(port);
    showNotification(msg.c_str());
}

// ---- 游戏窗口尺寸 ----------------------------------------------------------------------------------------------------

struct FindWin { DWORD pid; long area; float w, h; };
BOOL CALLBACK enumWin(HWND h, LPARAM l) {
    auto* f = reinterpret_cast<FindWin*>(l);
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != f->pid || !IsWindowVisible(h)) return TRUE;
    RECT r{};
    if (!GetClientRect(h, &r)) return TRUE;
    long a = (r.right - r.left) * (r.bottom - r.top);
    if (a > f->area) { f->area = a; f->w = float(r.right - r.left); f->h = float(r.bottom - r.top); }
    return TRUE;
}
void readWindow() {
    FindWin f{GetCurrentProcessId(), 0, 0, 0};
    EnumWindows(enumWin, reinterpret_cast<LPARAM>(&f));
    if (f.area > 0 && f.w > 100 && f.h > 100) { g_W = f.w; g_H = f.h; }
}

// ---- 像素坐标绘制辅助 ------------------------------------------------------------------------------------------------

float g_alpha = 1.0f;
uint32_t col(uint32_t rgb, float a = 1.0f) {
    float v = a * g_alpha * 255.0f + 0.5f;
    return (rgb << 8) | static_cast<uint32_t>(v < 1.0f ? 1.0f : (v > 255.0f ? 255.0f : v));
}
void rectPx(float x, float y, float w, float h, uint32_t c) {
    float x0 = floorf(x + 0.5f), y0 = floorf(y + 0.5f), x1 = floorf(x + w + 0.5f), y1 = floorf(y + h + 0.5f);
    if (x1 <= x0 || y1 <= y0) return;
    drawRect(x0 / g_W, y0 / g_H, (x1 - x0) / g_W, (y1 - y0) / g_H, c);
}
void imagePx(int tex, float x, float y, float w, float h, float a) {
    float x0 = floorf(x + 0.5f), y0 = floorf(y + 0.5f);
    drawImage(tex, x0 / g_W, y0 / g_H, floorf(w + 0.5f) / g_W, floorf(h + 0.5f) / g_H, a * g_alpha);
}
void roundPx(float x, float y, float w, float h, float r, uint32_t c) {
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    int rows = static_cast<int>(ceilf(r));
    for (int i = 0; i < rows; ++i) {
        float dy = r - (i + 0.5f);
        float in = r - sqrtf(r * r - dy * dy > 0 ? r * r - dy * dy : 0);
        rectPx(x + in, y + i, w - 2 * in, 1, c);
        rectPx(x + in, y + h - i - 1, w - 2 * in, 1, c);
    }
    rectPx(x, y + rows, w, h - 2 * rows, c);
}
void triPx(float x, float y, float w, float h, int dir, uint32_t c) {
    int cols = static_cast<int>(ceilf(w));
    for (int i = 0; i < cols; ++i) {
        float hh = h * (1.0f - (i + 0.5f) / w);
        float cx = dir > 0 ? x + i : x + w - i - 1;
        rectPx(cx, y + (h - hh) / 2, 1, hh, c);
    }
}
void textPx(const char* t, float x, float y, float size, uint32_t c, int align) {
    drawText(t, x / g_W, y / g_H, size / g_H, c, align);
}

int utf8Decode(const char* s, uint32_t& cp) {
    unsigned char c0 = static_cast<unsigned char>(s[0]);
    if (c0 < 0x80) { cp = c0; return 1; }
    if ((c0 & 0xE0) == 0xC0 && s[1]) { cp = ((c0 & 0x1Fu) << 6) | (static_cast<unsigned char>(s[1]) & 0x3Fu); return 2; }
    if ((c0 & 0xF0) == 0xE0 && s[1] && s[2]) {
        cp = ((c0 & 0x0Fu) << 12) | ((static_cast<unsigned char>(s[1]) & 0x3Fu) << 6) | (static_cast<unsigned char>(s[2]) & 0x3Fu);
        return 3;
    }
    if ((c0 & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
        cp = ((c0 & 0x07u) << 18) | ((static_cast<unsigned char>(s[1]) & 0x3Fu) << 12) |
             ((static_cast<unsigned char>(s[2]) & 0x3Fu) << 6) | (static_cast<unsigned char>(s[3]) & 0x3Fu);
        return 4;
    }
    cp = c0;
    return 1;
}

bool isWideGlyph(uint32_t cp) {
    return (cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x2E80 && cp <= 0xA4CF) ||
           (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF) ||
           (cp >= 0xFE10 && cp <= 0xFE6F) || (cp >= 0xFF00 && cp <= 0xFF60) ||
           (cp >= 0xFFE0 && cp <= 0xFFE6) || (cp >= 0x20000 && cp <= 0x3FFFF) ||
           (cp >= 0x3000 && cp <= 0x303F);
}

void clipWidth(char* dst, size_t cap, const char* src, int maxCols) {
    if (!cap) return;
    if (!src || !src[0]) { dst[0] = '\0'; return; }
    size_t i = 0, cutByte = 0;
    int cols = 0;
    int budget = maxCols > 3 ? maxCols - 3 : maxCols;
    bool overflow = false;
    while (src[i]) {
        uint32_t cp = 0;
        int step = utf8Decode(src + i, cp);
        int w = isWideGlyph(cp) ? 2 : 1;
        if (cols + w > maxCols) { overflow = true; break; }
        cols += w;
        i += static_cast<size_t>(step);
        if (cols <= budget) cutByte = i;
    }
    if (!overflow && i < cap) { memcpy(dst, src, i); dst[i] = '\0'; return; }
    size_t keep = overflow ? cutByte : i;
    if (keep + 4 > cap) {
        keep = cap > 4 ? cap - 4 : 0;
        while (keep > 0 && (static_cast<unsigned char>(src[keep]) & 0xC0) == 0x80) --keep;
    }
    memcpy(dst, src, keep);
    if (cap >= 4) memcpy(dst + keep, "...", 4);
    else dst[keep] = '\0';
}

void fmtTime(char* out, size_t cap, int64_t ms) {
    if (ms < 0) ms = 0;
    int64_t s = ms / 1000;
    if (s >= 3600) snprintf(out, cap, "%lld:%02lld:%02lld", (long long)(s / 3600), (long long)((s / 60) % 60), (long long)(s % 60));
    else snprintf(out, cap, "%lld:%02lld", (long long)(s / 60), (long long)(s % 60));
}

int artTexture(const std::string& path) {
    if (path.empty()) return -1;
    for (int i = 0; i < g_artCount; ++i)
        if (strcmp(g_arts[i].path, path.c_str()) == 0) return g_arts[i].tex;
    if (g_artCount >= 128) return -1;
    ArtTex& a = g_arts[g_artCount++];
    snprintf(a.path, sizeof a.path, "%s", path.c_str());
    a.tex = createTexture(path.c_str());
    return a.tex;
}

// ---- 网易云红毛玻璃悬浮歌曲卡片 --------------------------------------------------------------------------------------

bool cardVisible(const radio::Config& cfg, uint64_t now) {
    if (now < g_previewUntilMs) return true;
    return cfg.enabled && mediaHere() && cfg.cardMode != radio::CARD_OFF &&
           (cfg.cardMode != radio::CARD_AUTO || now < g_showUntilMs);
}

void drawCard(const radio::Snapshot& snap, uint64_t now) {
    const bool preview = now < g_previewUntilMs;

    g_alpha = 1.0f;
    if (!preview && snap.config.cardMode == radio::CARD_AUTO && g_showUntilMs > now && (g_showUntilMs - now) < 400) {
        g_alpha = static_cast<float>(g_showUntilMs - now) / 400.0f;
    }

    const float s = (g_H / 1080.0f) * (snap.config.cardSize / 100.0f);
    const float W = 380 * s, H = 112 * s, margin = 28 * s;
    float x = 0, y = 0;
    switch (snap.config.cardPos) {
        case 0: x = g_W - margin - W; y = margin; break;
        case 1: x = margin;           y = margin; break;
        case 2: x = (g_W - W) / 2;    y = margin; break;
        case 3: x = g_W - margin - W; y = g_H - margin - H; break;
        case 4: x = margin;           y = g_H - margin - H; break;
        default: x = (g_W - W) / 2;   y = g_H - margin - H; break;
    }
    x += g_W * snap.config.cardNudgeX / 100.0f;
    y += g_H * snap.config.cardNudgeY / 100.0f;
    auto X = [&](float px) { return x + px * s; };
    auto Y = [&](float px) { return y + px * s; };

    const bool hasTrack = snap.hasTrack;
    const int bg = hasTrack ? artTexture(snap.bgPath) : -1;
    if (bg >= 0) {
        imagePx(bg, x, y, W, H, 1.0f);
    } else {
        roundPx(x, y, W, H, 8 * s, col(0x1C1315, 0.96f));
        rectPx(x + 8 * s, y, W - 16 * s, 2.5f * s, col(0xEC4141, 0.90f));
    }

    const int tex = hasTrack ? artTexture(snap.artPath) : -1;
    if (tex >= 0) {
        imagePx(tex, X(12), Y(12), 88 * s, 88 * s, 1.0f);
    } else {
        roundPx(X(12), Y(12), 88 * s, 88 * s, 6 * s, col(0xEC4141, 0.16f));
        roundPx(X(36), Y(36), 40 * s, 40 * s, 20 * s, col(0xEC4141, 0.80f));
        roundPx(X(49), Y(49), 14 * s, 14 * s, 7 * s, col(0x1C1315, 0.95f));
    }

    const float tx = X(112), tw = 256;
    char title[260], artist[160];
    const char* rawTitle = hasTrack ? snap.currentTrack.title.c_str() : "网易云车载电台";
    std::string fallbackSub = snap.loading ? "正在缓冲音频..." :
                              (snap.account.loggedIn ? ("已登录：" + snap.account.nickname) : "按 F5 打开网页扫码登录");
    const char* rawSub = hasTrack ? (snap.loading ? "正在缓冲..." : snap.currentTrack.artist.c_str()) : fallbackSub.c_str();
    clipWidth(title, sizeof title, rawTitle, static_cast<int>(tw / (16.0f * 0.56f)));
    clipWidth(artist, sizeof artist, rawSub, static_cast<int>(tw / (13.5f * 0.54f)));
    textPx(title, tx, Y(14), 16 * s, col(0xFFFFFF), 0);
    textPx(artist, tx, Y(37), 13.5f * s, col(0xFFFFFF, 0.74f), 0);

    const float cx = X(112 + tw / 2), cy = Y(70);
    static int icons[4] = {-2, -2, -2, -2};
    auto& eng = radio::RadioEngine::instance();
    if (icons[0] == -2 && eng.iconPath(0)[0]) {
        for (int i = 0; i < 4; ++i) icons[i] = createTexture(eng.iconPath(i));
    }
    const int btn = icons[snap.playing ? 1 : 0];
    if (btn >= 0 && icons[2] >= 0 && icons[3] >= 0) {
        imagePx(icons[2], cx - 51 * s, cy - 7 * s, 14 * s, 14 * s, 0.84f);
        imagePx(icons[3], cx + 37 * s, cy - 7 * s, 14 * s, 14 * s, 0.84f);
        imagePx(btn, cx - 16 * s, cy - 16 * s, 32 * s, 32 * s, 1.0f);
    } else {
        uint32_t grey = col(0xFFFFFF, 0.84f);
        rectPx(cx - 50 * s, cy - 6 * s, 2.5f * s, 12 * s, grey);
        triPx(cx - 47 * s, cy - 6 * s, 9 * s, 12 * s, -1, grey);
        triPx(cx + 38 * s, cy - 6 * s, 9 * s, 12 * s, 1, grey);
        rectPx(cx + 47.5f * s, cy - 6 * s, 2.5f * s, 12 * s, grey);
        roundPx(cx - 16 * s, cy - 16 * s, 32 * s, 32 * s, 16 * s, col(0xEC4141));
        if (snap.playing) {
            rectPx(cx - 5 * s, cy - 6 * s, 3.5f * s, 12 * s, col(0xFFFFFF));
            rectPx(cx + 1.5f * s, cy - 6 * s, 3.5f * s, 12 * s, col(0xFFFFFF));
        } else {
            triPx(cx - 3.5f * s, cy - 6.5f * s, 10 * s, 13 * s, 1, col(0xFFFFFF));
        }
    }

    const float by = Y(97), bx0 = X(146), bx1 = X(334);
    float frac = 0;
    if (hasTrack && snap.durMs > 0) {
        int64_t pos = snap.posMs;
        if (snap.playing && now > snap.stampMs && now - snap.stampMs <= 100)
            pos += static_cast<int64_t>(now - snap.stampMs);
        if (pos > snap.durMs) pos = snap.durMs;
        frac = static_cast<float>(pos) / static_cast<float>(snap.durMs);
        char a[16], b[16];
        fmtTime(a, sizeof a, pos);
        fmtTime(b, sizeof b, snap.durMs);
        textPx(a, X(140), Y(91), 11 * s, col(0xFFFFFF, 0.70f), 2);
        textPx(b, X(340), Y(91), 11 * s, col(0xFFFFFF, 0.70f), 0);
    }
    roundPx(bx0, by, bx1 - bx0, 4 * s, 2 * s, col(0xFFFFFF, 0.25f));
    if (frac > 0) roundPx(bx0, by, (bx1 - bx0) * frac, 4 * s, 2 * s, col(0xEC4141));
}

// 游戏内菜单：F5 或 RB + 十字键左。

void drawStandaloneMenu(const radio::Snapshot& snap, const std::vector<radio::Playlist>& pls) {
    if (!g_menuOpen) return;
    g_alpha = 1.0f;

    const float s = g_H / 1080.0f;
    const float W = 430 * s;
    const float x = 36 * s;
    const float y0 = 36 * s;
    const float hdrH = 66 * s;
    const float rowH = 31 * s;
    const float footH = 64 * s;
    const float totalH = hdrH + kMenuRowCount * rowH + footH;

    // 面板背景
    roundPx(x, y0, W, totalH, 10 * s, col(0x141218, 0.94f));
    // 网易云红顶栏
    roundPx(x, y0, W, hdrH, 10 * s, col(0xC21822, 0.96f));
    rectPx(x, y0 + hdrH - 10 * s, W, 10 * s, col(0xC21822, 0.96f));

    textPx("网易云车载电台", x + 16 * s, y0 + 12 * s, 21 * s, col(0xFFFFFF), 0);
    std::string accLine = snap.account.loggedIn
        ? ("已登录：" + snap.account.nickname + (snap.account.vipType > 0 ? " [VIP]" : ""))
        : "未登录 · 回车打开网页扫码登录";
    char accBuf[128];
    clipWidth(accBuf, sizeof accBuf, accLine.c_str(), 38);
    textPx(accBuf, x + 16 * s, y0 + 40 * s, 13 * s, col(0xFFE6E6, 0.92f), 0);
    textPx("F5 关闭", x + W - 14 * s, y0 + 16 * s, 12.5f * s, col(0xFFFFFF, 0.80f), 2);

    std::string selPlName = pls.empty() ? "正在加载..." : pls[static_cast<size_t>(g_plSelIdx)].name;

    const char* labels[] = {
        "打开网页扫码登录 / 选歌控制台",
        "启用车载电台联动",
        "车内自动播放触发方式",
        "切换歌单（←→选择，回车加载）",
        "播放 / 暂停",
        "下一首",
        "上一首",
        "播放模式",
        "电台音量",
        "音频音质",
        "下车停止外放",
        "手柄车内快捷键",
        "歌曲悬浮卡片显示",
        "卡片停靠位置",
        "卡片缩放比例",
        "预览歌曲卡片（8 秒）",
        "原生电台切走后",
        "原生轮盘站名",
        "跟随车辆收音机音量（实验）",
    };

    char vals[std::size(labels)][96];
    snprintf(vals[0], sizeof vals[0], "127.0.0.1:%d >", snap.activeWebPort);
    snprintf(vals[1], sizeof vals[1], "%s", snap.config.enabled ? "开启" : "关闭");
    snprintf(vals[2], sizeof vals[2], "< %s >", kTriggerNames[snap.config.triggerMode]);
    {
        char plClip[72];
        clipWidth(plClip, sizeof plClip, selPlName.c_str(), 18);
        snprintf(vals[3], sizeof vals[3], "< %s >", plClip);
    }
    snprintf(vals[4], sizeof vals[4], "%s", snap.loading ? "缓冲中..." : (snap.playing ? "正在播放" : "已暂停"));
    snprintf(vals[5], sizeof vals[5], "Alt + →");
    snprintf(vals[6], sizeof vals[6], "Alt + ←");
    snprintf(vals[7], sizeof vals[7], "< %s >", kPlayModeNames[snap.config.playMode]);
    snprintf(vals[8], sizeof vals[8], "< %d%% >", snap.config.volume);
    snprintf(vals[9], sizeof vals[9], "< %s >", kQualityNames[snap.config.quality]);
    snprintf(vals[10], sizeof vals[10], "%s", snap.config.pauseOnExit ? "开启" : "关闭");
    snprintf(vals[11], sizeof vals[11], "< %s >", kPadNames[snap.config.padMode]);
    snprintf(vals[12], sizeof vals[12], "< %s >", kCardNames[snap.config.cardMode]);
    snprintf(vals[13], sizeof vals[13], "< %s >", kPosNames[snap.config.cardPos]);
    snprintf(vals[14], sizeof vals[14], "< %d%% >", snap.config.cardSize);
    snprintf(vals[15], sizeof vals[15], "点击预览");
    snprintf(vals[16], sizeof vals[16], "%s", snap.config.liveRadio ? "继续计时" : "暂停计时");
    snprintf(vals[17], sizeof vals[17], "%s", snap.config.wheelTrack ? "附带曲名和歌手" : "只显示台名");
    snprintf(vals[18], sizeof vals[18], "%s", snap.config.vehicleVolume ? "开启" : "关闭");

    for (int i = 0; i < kMenuRowCount; ++i) {
        const float ry = y0 + hdrH + i * rowH;
        const bool sel = (i == g_menuSel);
        if (sel) {
            rectPx(x + 4 * s, ry + 1 * s, W - 8 * s, rowH - 2 * s, col(0xEC4141, 0.30f));
            rectPx(x + 4 * s, ry + 1 * s, 3.5f * s, rowH - 2 * s, col(0xEC4141, 1.0f));
        }
        uint32_t lc = sel ? col(0xFFFFFF, 1.0f) : col(0xDCD8E4, 0.90f);
        uint32_t vc = sel ? col(0xFF9C9C, 1.0f) : col(0x9E98AC, 0.92f);
        const int id = menuRows[i];
        textPx(labels[id], x + 16 * s, ry + 7 * s, 14 * s, lc, 0);
        textPx(vals[id], x + W - 14 * s, ry + 7 * s, 13.5f * s, vc, 2);
    }

    // 底部实时状态栏
    const float fy = y0 + hdrH + kMenuRowCount * rowH;
    rectPx(x + 10 * s, fy, W - 20 * s, 1 * s, col(0xFFFFFF, 0.14f));
    std::string nowLine = snap.hasTrack
        ? ("曲目：" + snap.currentTrack.artist + " - " + snap.currentTrack.title)
        : ("状态：" + snap.statusHint);
    char nowClip[160];
    clipWidth(nowClip, sizeof nowClip, nowLine.c_str(), 44);
    textPx(nowClip, x + 14 * s, fy + 10 * s, 13 * s, col(0xFFFFFF, 0.88f), 0);

    char subLine[160];
    snprintf(subLine, sizeof subLine, "电台：%s   |   ↑↓选择  ←→调整  回车确认", snap.gameRadioText.c_str());
    textPx(subLine, x + 14 * s, fy + 34 * s, 12 * s, col(0xA6A0B5, 0.85f), 0);
}

void handleMenuAction(int sel, int dir, const std::vector<radio::Playlist>& pls) {
    // dir: 0=Enter, -1=Left, +1=Right
    auto& eng = radio::RadioEngine::instance();
    radio::Config cfg = eng.getConfig();
    bool cfgChanged = false;

    switch (menuRows[sel]) {
        case 0:
            if (dir == 0) openWebBrowser();
            break;
        case 1:
            cfg.enabled = !cfg.enabled;
            cfgChanged = true;
            break;
        case 2:
            cfg.triggerMode = (cfg.triggerMode + (dir == 0 ? 1 : dir) + 4) % 4;
            cfgChanged = true;
            break;
        case 3:
            if (!pls.empty()) {
                if (dir != 0) {
                    g_plSelIdx = (g_plSelIdx + dir + static_cast<int>(pls.size())) % static_cast<int>(pls.size());
                } else {
                    const auto& p = pls[static_cast<size_t>(g_plSelIdx)];
                    eng.loadPlaylistAsync(p.id, true);
                    showNotification(("网易云电台：正在加载歌单「" + p.name + "」").c_str());
                    showCardMs(7000);
                }
            }
            break;
        case 4:
            if (dir == 0) { eng.togglePlayPause(); showCardMs(); }
            break;
        case 5:
            if (dir == 0) { eng.next(false); showCardMs(); }
            break;
        case 6:
            if (dir == 0) { eng.prev(); showCardMs(); }
            break;
        case 7:
            cfg.playMode = (cfg.playMode + (dir == 0 ? 1 : dir) + 3) % 3;
            cfgChanged = true;
            break;
        case 8: {
            int step = (dir == 0) ? 5 : (dir * 5);
            cfg.volume = cfg.volume + step;
            if (cfg.volume < 0) cfg.volume = 0;
            if (cfg.volume > 100) cfg.volume = 100;
            cfgChanged = true;
            break;
        }
        case 9:
            cfg.quality = (cfg.quality + (dir == 0 ? 1 : dir) + 3) % 3;
            cfgChanged = true;
            break;
        case 10:
            cfg.pauseOnExit = !cfg.pauseOnExit;
            cfgChanged = true;
            break;
        case 11:
            cfg.padMode = (cfg.padMode + (dir == 0 ? 1 : dir) + 3) % 3;
            cfgChanged = true;
            break;
        case 12:
            cfg.cardMode = (cfg.cardMode + (dir == 0 ? 1 : dir) + 3) % 3;
            cfgChanged = true;
            break;
        case 13:
            cfg.cardPos = (cfg.cardPos + (dir == 0 ? 1 : dir) + 6) % 6;
            cfgChanged = true;
            g_previewUntilMs = GetTickCount64() + 8000;
            break;
        case 14: {
            int step = (dir == 0) ? 10 : (dir * 10);
            cfg.cardSize += step;
            if (cfg.cardSize < 50) cfg.cardSize = 50;
            if (cfg.cardSize > 200) cfg.cardSize = 200;
            cfgChanged = true;
            g_previewUntilMs = GetTickCount64() + 8000;
            break;
        }
        case 15:
            if (dir == 0) g_previewUntilMs = GetTickCount64() + 8000;
            break;
        case 16:
            cfg.liveRadio = !cfg.liveRadio;
            cfgChanged = true;
            break;
        case 17:
            cfg.wheelTrack = !cfg.wheelTrack;
            cfgChanged = true;
            break;
        case 18:
            cfg.vehicleVolume = !cfg.vehicleVolume;
            cfgChanged = true;
            break;
    }
    if (cfgChanged) eng.updateConfig(cfg);
}

#ifndef NER_OPTIONAL_UI
// ViceHook 0.32+ sdk/inc/main.h: gameState is safe off the script fiber, which
// stops running in the pause menu. Only read it here; never call a native.
using GameState = uint32_t (*)(uint32_t* known);
GameState g_gameState = nullptr;

bool gameFrozen() {
    if (!g_gameState) return false;
    constexpr uint32_t loading = 1, fadedOut = 2, fading = 4;
    constexpr uint32_t pauseMenu = 16, paused = 32, notReady = 0x80000000u;
    // A stale frame is NOT_READY. Phone, radio selector and mod menus are not pause signals.
    return (g_gameState(nullptr) & (loading | fadedOut | fading | pauseMenu | paused | notReady)) != 0;
}

std::string resolveDataDir() {
    wchar_t modPath[MAX_PATH]{};
    // ViceHook may shadow-copy the ASI. Anchor settings to the host instead of the temp file.
    HMODULE anchor = GetModuleHandleW(L"ViceHook.dll");
    if (!anchor) anchor = g_hModule;
    if (anchor && GetModuleFileNameW(anchor, modPath, MAX_PATH) > 0) {
        std::wstring p(modPath);
        size_t sl = p.find_last_of(L"\\/");
        if (sl != std::wstring::npos) {
            return radio::utf8FromWide(p.substr(0, sl + 1) + L"NetEaseRadio\\");
        }
    }
    return "NetEaseRadio\\";
}

// ViceHook v0.35 uses the returned station ID as its own text label. The
// wheel has no public setter for the separate song and artist fields.
const char* stationName(int language) {
    return language == 9 ? "網易雲音樂" : language == 12 ? "网易云音乐" : "NetEase Cloud Music";
}

std::string wheelField(const std::string& text, int columns) {
    // Never let remote metadata supply game formatting codes or new lines.
    std::string plain;
    for (unsigned char c : text) {
        if (c <= 32 || c == 127 || c == '~' || c == '<' || c == '>') {
            if (!plain.empty() && plain.back() != ' ') plain += ' ';
        } else plain += static_cast<char>(c);
    }
    if (!plain.empty() && plain.back() == ' ') plain.pop_back();
    char clipped[128];
    clipWidth(clipped, sizeof clipped, plain.c_str(), columns);
    return clipped;
}

// Keep newer ViceHook exports optional so legacy trigger modes still load.
struct NativeStation {
    radio::RadioIcon icon;
    using SetLabel = BOOL (*)(uint32_t, const char*);
    SetLabel setLabel = nullptr;
    std::string shown;
    uint64_t retryLabelAt = 0;
    using Add = uint32_t (*)(const char*, const char*, const wchar_t*);
    using Now = uint32_t (*)();
    Add add = nullptr;
    Now current = nullptr;
    uint32_t id = 0;
    int attempts = 0;
    uint64_t retryAt = 0;
    bool canReadPower = false;
    bool canReadVolume = false;
    Entity pendingVehicle{};
    int previousMode = -1;
    bool carryOnFoot = false;

    void init(HMODULE vh) {
        if (!vh || getGameVersion() != 1794606036u) return;
        icon.bind(vh);
        g_gameState = reinterpret_cast<GameState>(GetProcAddress(vh, "gameState"));
        if (!g_gameState) logLine("[NetEaseRadio] gameState unavailable; pause detection limited to script polls.");
        add = reinterpret_cast<Add>(GetProcAddress(vh, "radioStationAdd"));
        current = reinterpret_cast<Now>(GetProcAddress(vh, "radioStationNow"));
        setLabel = reinterpret_cast<SetLabel>(GetProcAddress(vh, "textLabelSet"));
        canReadPower = nativeExists(0x2D6C7D8A73506B74ull) && nativeExists(0xE5D157829F6B52FEull);
        canReadVolume = nativeExists(0x93D7D93C96518E53ull);
    }

    void ensure(uint64_t now) {
        if (id || attempts >= 3 || now < retryAt) return;
        if (!add || !current) {
            attempts = 3;
            showNotification("当前版本不支持原生电台，请在 F5 选择兼容模式");
            return;
        }
        ++attempts;
        const int language = LOCALIZATION::GET_CURRENT_LANGUAGE();
        const char* name = stationName(language);
        const uint64_t begin = GetTickCount64();
        id = add("netease_radio", name, nullptr);
        if (id) shown = name;
        const auto end = GetTickCount64();
        char msg[180];
        snprintf(msg, sizeof msg, "[NetEaseRadio] registration attempt=%d id=%08X lang=%d elapsed=%llu ms powerQuery=%d",
                 attempts, id, language, static_cast<unsigned long long>(end - begin), canReadPower);
        logLine(msg);
        retryAt = end + 3000;
        if (!id && attempts == 3) showNotification("网易云电台注册失败，请在 F5 选择兼容模式");
    }

    void updateLabel(const radio::Snapshot& snap, bool listening, uint64_t now) {
        if (!id || !setLabel || now < retryLabelAt) return;
        std::string text = stationName(LOCALIZATION::GET_CURRENT_LANGUAGE());
        if (listening && snap.config.wheelTrack && snap.hasTrack && snap.playing && !snap.loading) {
            const auto title = wheelField(snap.currentTrack.title, 28);
            const auto artist = wheelField(snap.currentTrack.artist, 18);
            if (!title.empty()) text += " | " + title;
            if (!artist.empty()) text += (title.empty() ? " | " : " - ") + artist;
        }
        if (text == shown) return;
        if (setLabel(id, text.c_str())) {
            shown = text;
            retryLabelAt = 0;
        } else {
            if (!retryLabelAt) logLine("[NetEaseRadio] Station label update refused by ViceHook.");
            retryLabelAt = now + 5000;
        }
    }

    // Inferred VI_GET_ENTITY_RADIO_VOLUME in ViceHook 0.35, not a master mixer.
    float vehicleGain(Entity vehicle) const {
        if (!canReadVolume || !vehicle.valid()) return 1.0f;
        const float value = _UNNAMED::_0x93D7D93C96518E53(vehicle);
        return value >= 0.0f && value <= 1.0f ? value : 1.0f;
    }

    radio::Receiver power(Entity player, Entity& vehicle) const {
        if (!canReadPower) return radio::Receiver::Unknown;
        vehicle = PED::GET_VEHICLE_PED_IS_USING(player, FALSE);
        if (!vehicle.valid()) return radio::Receiver::Unknown;
        // ViceHook 0.35 SDK names this VI_IS_ENTITY_RADIO_ON. Validate on each game build.
        return _UNNAMED::_0x2D6C7D8A73506B74(vehicle, FALSE) ? radio::Receiver::On : radio::Receiver::Off;
    }
};

void pollRadio(NativeStation& station, const radio::Config& cfg, uint64_t now) {
    radio::Tuning t;
    Entity vehicle{};
    Entity player{};
    if (!gameFrozen() && !DLC::GET_IS_LOADING_SCREEN_ACTIVE() && CAM::IS_SCREEN_FADED_IN()) {
        player = PLAYER::PLAYER_PED_ID();
        t.ready = player.valid();
    }
    std::string status = t.ready ? "步行中" : "等待游戏就绪";
    const bool native = cfg.triggerMode == radio::TRIG_NATIVE;
    if (t.ready) {
        if (cfg.enabled && native) {
            station.ensure(now);
            if (const char* message = station.icon.poll(station.id, now)) logLine(message);
        }
        t.inCar = PED::IS_PED_IN_ANY_VEHICLE(player, FALSE, FALSE, FALSE) != FALSE;
        t.hasRadio = t.inCar && AUDIO::DOES_PLAYER_VEH_HAVE_RADIO();
        if (t.hasRadio) {
            const int index = AUDIO::GET_PLAYER_RADIO_STATION_INDEX();
            t.retuning = AUDIO::IS_RADIO_RETUNING() != FALSE;
            t.selected = station.id && station.current() == station.id;
            if (native) t.power = station.power(player, vehicle);
            else t.power = (index < 0 || index > 254) ? radio::Receiver::Off : radio::Receiver::On;
            status = t.selected ? "网易云音乐" : "游戏电台 #" + std::to_string(index);
            if (t.retuning) status = "切台中";
            else if (t.power == radio::Receiver::Off) status += "（已关闭）";
            else if (t.power == radio::Receiver::Unknown) status += "（开关未知）";
        } else if (t.inCar) status = "载具无电台";
        if (!cfg.enabled) status = "联动已关闭";
        else if (native && !station.id) status = station.attempts == 3 ? "注册失败，可切换兼容模式" : "等待注册";
    }
    const bool manual = cfg.triggerMode == radio::TRIG_MANUAL_ONLY;
    if (!cfg.enabled || cfg.triggerMode != station.previousMode) station.carryOnFoot = false;
    station.previousMode = cfg.triggerMode;
    bool active = radio::wantsStation(cfg, t, station.carryOnFoot);
    // Require two matching polls in the same vehicle before starting. A switch away,
    // unknown power or a retune silences immediately, even if the old hash persists.
    if (active && native && t.inCar) {
        active = vehicle == station.pendingVehicle;
        station.pendingVehicle = vehicle;
    } else {
        station.pendingVehicle = {};
    }
    if (t.ready) station.carryOnFoot = active && !manual;
    if (active && !g_wanted && !manual) showCardMs(8000);
    const bool changed = active != g_wanted;
    g_wanted = active;
    g_inCar = t.inCar;
    static std::string lastStatus;
    if (lastStatus != status || changed) {
        logLine(("[NetEaseRadio] " + status + (active ? " / output enabled" : " / muted")).c_str());
        lastStatus = status;
    }
    auto& eng = radio::RadioEngine::instance();
    eng.setGameState(t.inCar, status);
    const float gain = active && native && t.inCar && cfg.vehicleVolume ? station.vehicleGain(vehicle) : 1.0f;
    eng.setReception(active, !manual, !t.ready, gain);
}

// A shortcut can arrive between polls. Recheck the receiver before changing the queue,
// but never use a shortcut to advance an unconfirmed tune through its second poll.
bool mediaShortcut(NativeStation& station, uint64_t now) {
    if (!mediaHere()) return false;
    const auto cfg = radio::RadioEngine::instance().getConfig();
    if (!cfg.enabled || cfg.triggerMode != station.previousMode) return false;
    pollRadio(station, cfg, now);
    return mediaHere();
}
#endif

void scriptMain() {
    auto& eng = radio::RadioEngine::instance();
#ifdef NER_OPTIONAL_UI
    constexpr uint64_t languageId = 0x397CA033246E825Aull; // LOCALIZATION::GET_CURRENT_LANGUAGE
    uint64_t nextLanguage = 0;
    uiReady.store(true);
#else
    eng.setToastCallback([](const char* utf8) { showNotification(utf8); });
    NativeStation station;
    station.init(GetModuleHandleW(L"ViceHook.dll"));
    eng.setFreezeQuery(gameFrozen);
    eng.start(resolveDataDir(), true, true);
    int port = radio::WebServer::instance().start(eng.getConfig().webPort);

    if (HMODULE vh = GetModuleHandleW(L"ViceHook.dll")) {
        g_getPad = reinterpret_cast<GetPadFn>(GetProcAddress(vh, "getPadState"));
    }

    char initMsg[160];
    snprintf(initMsg, sizeof initMsg, "网易云车载电台已加载（按 F5 打开菜单，网页控制台 http://127.0.0.1:%d）", port);
    logLine(initMsg);
#endif

    radio::Snapshot snap;
    std::vector<radio::Playlist> pls;
    uint64_t nextPoll = 0, nextLists = 0;
    auto refreshLists = [&](uint64_t now) {
        pls = eng.getPlaylists();
        if (g_plSelIdx >= static_cast<int>(pls.size())) g_plSelIdx = 0;
        nextLists = now + 1000;
    };
    auto toggleMenu = [&](uint64_t now) {
        g_menuOpen = !g_menuOpen;
        if (g_menuOpen) refreshLists(now);
    };
    while (!g_exiting.load()) {
        const uint64_t now = GetTickCount64();
        if (now >= nextPoll) {
            nextPoll = now + 100;
            snap = eng.getSnapshot();
#ifdef NER_OPTIONAL_UI
            if (now >= nextLanguage && nativeInit && nativeCall && nativeExists && nativeExists(languageId)) {
                nextLanguage = now + 5000;
                nativeInit(languageId);
                if (auto p = nativeCall()) uiLanguage.store(int(p[0]));
            }
#else
            pollRadio(station, snap.config, now);
            station.updateLabel(snap, mediaHere() && snap.config.triggerMode == radio::TRIG_NATIVE, now);
#endif
        }
        if (g_menuOpen && now >= nextLists) refreshLists(now);

        // 1. 消费键盘队列
        KeyEvt ev{};
        while (popKey(ev)) {
            if (ev == KE_TOGGLE_MENU) {
                toggleMenu(now);
#ifndef NER_OPTIONAL_UI
            } else if ((ev == KE_ALT_PLAY || ev == KE_ALT_NEXT || ev == KE_ALT_PREV) && !mediaShortcut(station, now)) {
                continue;
            } else if (ev == KE_ALT_PLAY) {
                eng.togglePlayPause();
                showCardMs();
            } else if (ev == KE_ALT_NEXT) {
                eng.next(false);
                showCardMs();
            } else if (ev == KE_ALT_PREV) {
                eng.prev();
                showCardMs();
#endif
            } else if (g_menuOpen) {
                if (ev == KE_UP)    g_menuSel = (g_menuSel - 1 + kMenuRowCount) % kMenuRowCount;
                if (ev == KE_DOWN)  g_menuSel = (g_menuSel + 1) % kMenuRowCount;
                if (ev == KE_LEFT)  handleMenuAction(g_menuSel, -1, pls);
                if (ev == KE_RIGHT) handleMenuAction(g_menuSel, +1, pls);
                if (ev == KE_ENTER) handleMenuAction(g_menuSel, 0, pls);
                if (ev == KE_BACK)  g_menuOpen = false;
            }
        }

        // 2. 处理手柄输入（RB+左开菜单；菜单开启时导航；车内 R3+十字键切歌）
        if (g_getPad) {
            Pad p{};
            if (g_getPad(&p)) {
                unsigned short cur = p.buttons, pressed = cur & ~g_prevPad;
                g_prevPad = cur;
                if ((cur & kRB) && (pressed & kLeft)) {
                    toggleMenu(now);
                } else if (g_menuOpen) {
                    if (pressed & kUp)    g_menuSel = (g_menuSel - 1 + kMenuRowCount) % kMenuRowCount;
                    if (pressed & kDown)  g_menuSel = (g_menuSel + 1) % kMenuRowCount;
                    if (pressed & kLeft)  handleMenuAction(g_menuSel, -1, pls);
                    if (pressed & kRight) handleMenuAction(g_menuSel, +1, pls);
                    if (pressed & kA)     handleMenuAction(g_menuSel, 0, pls);
                    if (pressed & kB)     g_menuOpen = false;
                } else if (mediaHere() && snap.config.padMode != radio::PAD_OFF) {
                    if (snap.config.padMode == radio::PAD_RS_DPAD) {
                        if (cur & kRS) {
#ifdef NER_OPTIONAL_UI
                            blockGameInput(VH_BLOCK_PAD_NAV);
                            if (pressed & kUp) ner_command(1);
                            if (pressed & kRight) ner_command(2);
                            if (pressed & kLeft) ner_command(3);
                        }
                    } else if (snap.config.padMode == radio::PAD_AX) {
                        if (pressed & kA) ner_command(1);
                        if (pressed & kX) ner_command(2);
                    }
#else
                            if ((pressed & (kUp | kLeft | kRight)) && !mediaShortcut(station, now)) pressed = 0;
                            if (mediaHere()) blockGameInput(VH_BLOCK_PAD_NAV);
                            if (pressed & kUp) { eng.togglePlayPause(); showCardMs(); }
                            if (pressed & kRight) { eng.next(false); showCardMs(); }
                            if (pressed & kLeft)  { eng.prev(); showCardMs(); }
                        }
                    } else if (snap.config.padMode == radio::PAD_AX && (pressed & (kA | kX)) &&
                               mediaShortcut(station, now)) {
                        if (pressed & kA) { eng.togglePlayPause(); showCardMs(); }
                        if (pressed & kX) { eng.next(false); showCardMs(); }
                    }
#endif
                }
            } else {
                g_prevPad = 0;
            }
        }

        if (g_menuOpen) {
            blockGameInput(VH_BLOCK_KEYBOARD | VH_BLOCK_PAD_NAV);
        }

        // 3. 切歌/播放状态变化时自动弹出卡片
        int64_t curTid = snap.hasTrack ? snap.currentTrack.id : -1;
        if (curTid != g_lastTrackId || snap.playing != g_lastPlaying) {
            g_lastTrackId = curTid;
            g_lastPlaying = snap.playing;
            if (mediaHere()) showCardMs();
        }

        // Keep fade and progress animation at frame rate without polling MFPlay every frame.
        const bool card = cardVisible(snap.config, now);
        if ((card || g_menuOpen) && now - g_lastWinMs > 2000) {
            g_lastWinMs = now;
            readWindow();
        }
        if (card) drawCard(snap, now);
        drawStandaloneMenu(snap, pls);

        scriptWait(0);
    }
}

#ifdef NER_OPTIONAL_UI
// The game DLL works without the overlay. Resolve public functions only if ViceHook is present.
int attachUi() {
    static bool registered = false;
    if (registered) return 1;
    const auto vh = GetModuleHandleW(L"ViceHook.dll");
    if (!vh) return 0;
    const auto addScript = reinterpret_cast<decltype(&::scriptRegister)>(GetProcAddress(vh, "scriptRegister"));
    const auto addKeys = reinterpret_cast<decltype(&::keyboardHandlerRegister)>(GetProcAddress(vh, "keyboardHandlerRegister"));
    readState = reinterpret_cast<decltype(readState)>(GetProcAddress(vh, "gameState"));
    g_getPad = reinterpret_cast<GetPadFn>(GetProcAddress(vh, "getPadState"));
#define NER_UI_RESOLVE(fn) fn = reinterpret_cast<decltype(fn)>(GetProcAddress(vh, #fn))
    NER_UI_RESOLVE(scriptWait); NER_UI_RESOLVE(blockGameInput);
    NER_UI_RESOLVE(drawRect); NER_UI_RESOLVE(drawText); NER_UI_RESOLVE(drawImage);
    NER_UI_RESOLVE(createTexture); NER_UI_RESOLVE(showNotification);
    NER_UI_RESOLVE(nativeInit); NER_UI_RESOLVE(nativeCall); NER_UI_RESOLVE(nativeExists);
#undef NER_UI_RESOLVE
    if (!addScript || !addKeys || !scriptWait || !blockGameInput || !drawRect || !drawText ||
        !drawImage || !createTexture || !showNotification) return 0;
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&scriptMain), &self)) return 0;
    registered = true;
    addKeys(onKeyboard);
    addScript(self, scriptMain);
    return 1;
}
#endif

}  // namespace

#ifdef NER_OPTIONAL_UI
extern "C" int ner_ui_attach() { return attachUi(); }
extern "C" int ner_ui_language() { return uiLanguage.load(); }
extern "C" unsigned ner_ui_state() { return uiReady.load() && readState ? readState(nullptr) : 0; }
#else
BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        g_hModule = hModule;
        g_exiting.store(false);
        scriptRegister(hModule, scriptMain);
        keyboardHandlerRegister(onKeyboard);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_exiting.store(true);
        // During process termination the other threads may already be gone, holding locks.
        if (reserved) return TRUE;
        keyboardHandlerUnregister(onKeyboard);
        scriptUnregister(hModule);
        radio::WebServer::instance().stop();
        radio::RadioEngine::instance().stop();
    }
    return TRUE;
}
#endif
