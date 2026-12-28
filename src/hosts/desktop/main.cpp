// 使用 --dir 指定独立数据目录；同一个目录不要同时启动多个实例。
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
#include <cstdio>
#include <string>

#include "netease_api.h"
#include "radio_engine.h"
#include "web_server.h"

namespace {
std::atomic<bool> g_stop{false};
BOOL WINAPI onCtrl(DWORD) {
    g_stop.store(true);
    return TRUE;
}
}
int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCtrlHandler(onCtrl, TRUE);

    // Default data directory: beside NetEaseRadioWeb.exe.
    std::string dataDir;
    bool openBrowser = true;
    int selfTestSecs = 0;
    for (int i = 1; i < argc; ++i) {
        std::wstring arg = argv[i];
        if (arg == L"--no-browser") openBrowser = false;
        else if (arg == L"--dir" && i+1 < argc) dataDir = radio::utf8FromWide(argv[++i]);
        else if (arg == L"--selftest" && i+1 < argc) selfTestSecs = _wtoi(argv[++i]);
        else return 3;
    }
    if (dataDir.empty()) {
        wchar_t exePath[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::wstring p(exePath);
        size_t sl = p.find_last_of(L"\\/");
        dataDir = (sl != std::wstring::npos) ? radio::utf8FromWide(p.substr(0, sl + 1)) : ".\\";
    }

    auto& eng = radio::RadioEngine::instance();
    if (!eng.start(dataDir, false, false)) {
        fputs("配置目录不可写或正被使用。请先关闭游戏或另一控制台。\n", stderr);
        return 2;
    }
    int port = radio::WebServer::instance().start(eng.getConfig().webPort);
    if (port <= 0) {
        fputs("无法启动本地网页服务，请检查端口是否被占用。\n", stderr);
        eng.stop();
        return 1;
    }

    std::string url = "http://127.0.0.1:" + std::to_string(port);
    puts("网易云车载电台 · 游戏外配置工具");
    printf("%s\n", url.c_str());
    puts("保存好歌单和设置后，先关闭本窗口，再进入游戏。按 Ctrl+C 退出。");
    fflush(stdout);

    if (openBrowser) {
        ShellExecuteW(nullptr, L"open", radio::wideFromUtf8(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    if (selfTestSecs > 0) {
        for (int i = 0; i < selfTestSecs * 10 && !g_stop.load(); ++i) Sleep(100);
    } else {
        while (!g_stop.load()) Sleep(200);
    }

    radio::WebServer::instance().stop();
    eng.stop();
    return 0;
}
