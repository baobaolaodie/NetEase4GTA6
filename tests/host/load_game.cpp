#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cassert>
#include <cstdio>
#include <fstream>
#include <string>

int wmain(int argc, wchar_t** argv) {
    assert(argc == 3);
    assert(!GetModuleHandleW(L"ViceHook.dll"));
    auto mod = LoadLibraryExW(argv[1], nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!mod) { fprintf(stderr,"load failed: %lu\n",GetLastError()); return 1; }
    const auto deadline = GetTickCount64() + 4000;
    while (GetTickCount64() < deadline) {
        std::ifstream log(argv[2]);
        std::string message;
        while (std::getline(log,message)) {
            if (message.find("conflicting plugin: NetEaseStationProbe.asi") != std::string::npos) {
                assert(!GetModuleHandleW(L"ViceHook.dll") && !GetModuleHandleW(L"mfplay.dll"));
                puts("PASS: production DLL starts without ViceHook, refuses an existing probe");
                return 0;
            }
        }
        Sleep(10);
    }
    return 2;
}
