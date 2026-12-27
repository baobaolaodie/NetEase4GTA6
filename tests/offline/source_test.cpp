#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <winhttp.h>
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <string>
#include "netease_radio/source.h"

namespace {
std::string request(int port, const wchar_t* path, bool post = false) {
    auto session = WinHttpOpen(L"Offline",WINHTTP_ACCESS_TYPE_NO_PROXY,nullptr,nullptr,0);
    WinHttpSetTimeouts(session,1000,1000,2000,2000);
    auto conn = WinHttpConnect(session,L"127.0.0.1",INTERNET_PORT(port),0);
    auto req = WinHttpOpenRequest(conn,post?L"POST":L"GET",path,nullptr,nullptr,nullptr,0);
    assert(req && WinHttpSendRequest(req,nullptr,0,nullptr,0,0,0) && WinHttpReceiveResponse(req,nullptr));
    std::string body; char buf[4096]; DWORD n = 0;
    while (WinHttpReadData(req,buf,sizeof buf,&n) && n) body.append(buf,n);
    WinHttpCloseHandle(req); WinHttpCloseHandle(conn); WinHttpCloseHandle(session);
    return body;
}

void expectMute() {
    float frames[512]; std::fill_n(frames,512,1.0f);
    assert(!ner_read(frames,256));
    for (auto s : frames) assert(!s);
}

void expectTrack(const char* name) {
    auto deadline = GetTickCount64() + 4000;
    do {
        float samples[512];
        char title[64]{}, artist[64]{};
        if (ner_read(samples,256) && ner_track(title,sizeof title,artist,sizeof artist) && !strcmp(title,name)) {
            assert(!strcmp(artist,"Offline"));
            assert(ner_track(title,5,nullptr,0) && !strcmp(title,"静"));
            return;
        }
        Sleep(5);
    } while (GetTickCount64() < deadline);
    fprintf(stderr,"Did not hear requested station item: %s\n",name);
    abort();
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    assert(argc == 2 && !GetModuleHandleW(L"ViceHook.dll") && !GetModuleHandleW(L"mfplay.dll"));
    char dir[2048]{};
    assert(WideCharToMultiByte(CP_UTF8,0,argv[1],-1,dir,sizeof dir,nullptr,nullptr));
    assert(!ner_start("."));
    const int port = ner_start(dir);
    assert(port && !ner_start(dir));
    expectMute();
    assert(request(port,L"/").find("cfgWheelTrack") != std::string::npos);
    ner_reception(1,0); expectTrack("静音0");
    assert(request(port,L"/api/state").find("静音0") != std::string::npos);
    request(port,L"/api/next",true); expectTrack("静音1");
    request(port,L"/api/pause",true); expectMute();
    request(port,L"/api/play",true); expectTrack("静音1");
    ner_reception(1,1); expectMute();
    ner_reception(1,0); expectTrack("静音1");
    ner_reception(0,0); expectMute();
    ner_vehicle(1,0,0,0); ner_command(2); expectMute();
    ner_vehicle(1,1,0,0); assert(ner_selected()); expectTrack("静音1");
    ner_command(2); expectTrack("静音2");
    ner_vehicle(1,1,1,0); assert(!ner_selected()); expectMute();
    ner_vehicle(1,1,0,0); expectTrack("静音2");
    ner_vehicle(0,0,0,1); assert(!ner_selected()); expectMute();
    ner_command(3); ner_vehicle(1,1,0,0); expectTrack("静音2");
    ner_vehicle(1,0,0,0); expectMute();
    assert(!GetModuleHandleW(L"ViceHook.dll") && !GetModuleHandleW(L"mfplay.dll"));
    WSADATA ws{}; assert(!WSAStartup(MAKEWORD(2,2), &ws));
    SOCKET connections[2];
    for (auto& fd : connections) {
        fd = socket(AF_INET,SOCK_STREAM,0);
        sockaddr_in address{}; address.sin_family=AF_INET; address.sin_port=htons(u_short(port));
        address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        assert(connect(fd,reinterpret_cast<sockaddr*>(&address),sizeof address)==0);
    }
    Sleep(50);
    const auto began = GetTickCount64();
    ner_stop(); ner_stop(); expectMute();
    const auto elapsed = GetTickCount64() - began;
    for (auto fd : connections) closesocket(fd);
    WSACleanup();
    printf("PASS: source DLL, Web transport, UTF-8 metadata, mute, pause, idle clients; shutdown=%llu ms\n",elapsed);
    assert(elapsed < 2500);
}
