"""Control process -> profile -> game consumer. Only synthetic logins and loopback."""
from contextlib import contextmanager
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json, os, socket, subprocess, tempfile, threading, time
from pathlib import Path
from urllib.request import Request, build_opener, ProxyHandler

BIN = Path("build/x64").resolve()
song = {"id": 73, "name": "测试曲", "dt": 120000, "al": {"name": None}}
calls = []
mode = "success"

class FakeService(BaseHTTPRequestHandler):
    def log_message(self, *args): pass
    def do_GET(self):
        assert self.path == "/bytes"
        data = bytes(range(256)) * 256 + b"!"
        self.send_response(200)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)
    def do_POST(self):
        self.rfile.read(int(self.headers.get("Content-Length", 0)))
        calls.append(self.path)
        valid = "MUSIC_U=local-fixture" in self.headers.get("Cookie", "")
        if self.path.endswith("unikey"):
            data = {"code": 200, "unikey": "test-only"}
        elif self.path.endswith("client/login"):
            data = {"code":803,"nickname":None,"avatarUrl":None}
        elif self.path.endswith("account/get"):
            data = {"code":503} if mode=="offline" else {"code":200,"profile": {"userId":52,"nickname":"隔离账号","avatarUrl":None} if valid else None}
        elif not valid:
            data = {"code":301}
        elif self.path.endswith("user/playlist"):
            data = {"playlist":[{"id":42,"name":"隔离清单","trackCount":2}]}
        elif self.path.endswith("recommend/songs"):
            data = {"code":200,"data":{"dailySongs":[song]}}
        elif self.path.endswith("playlist/detail"):
            data = {"code":200,"playlist":{"name":"测试","tracks":[dict(song,id=72), song],"trackIds":[{"id":72},{"id":73}]}}
        elif self.path.endswith("cloudsearch/pc"):
            data = {"result":{"songs":[dict(song,id=81)]}}
        elif self.path.endswith("song/detail"):
            data = {"code":200,"songs":[dict(song,id=81)]}
        else:
            data = {"code":404}
        body = json.dumps(data).encode()
        self.send_response(200)
        if self.path.endswith("client/login") and mode!="empty":
            self.send_header("Set-Cookie", "test=abc; Path=/; HttpOnly")
            self.send_header("Set-Cookie", "MUSIC_U=local-fixture; Path=/; HttpOnly")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1",0))
        return s.getsockname()[1]

http = build_opener(ProxyHandler({}))
def api(route, data=None, raw=False):
    req = Request(base+route, data=json.dumps(data).encode() if data is not None else None,
                  headers={"Content-Type":"application/json","Origin":base.rstrip("/")})
    with http.open(req, timeout=4) as response:
        body = response.read()
        assert b"local-fixture" not in body
        return body if raw else json.loads(body)

def until(predicate):
    deadline = time.monotonic()+5
    while time.monotonic()<deadline:
        try:
            state=api("api/state")
            if predicate(state): return state
        except OSError: pass
        time.sleep(0.03)
    raise AssertionError("Expected profile state was not reached")

@contextmanager
def console(exe="config_fixture.exe"):
    p=subprocess.Popen([str(BIN/exe),"--no-browser","--dir",str(folder),"--selftest","3"], stdout=subprocess.DEVNULL)
    try:
        until(lambda s: s["authState"] != "checking")
        assert p.poll() is None
        yield
    finally:
        try: assert p.wait(timeout=8)==0
        except subprocess.TimeoutExpired:
            p.kill(); p.wait(); raise

def consume(expected):
    subprocess.run([str(BIN/"profile_consumer.exe"),str(folder),str(expected)],check=True,timeout=12)

with tempfile.TemporaryDirectory(dir="build") as temp, ThreadingHTTPServer(("127.0.0.1",0),FakeService) as provider:
    folder=Path(temp).resolve()/"配置 检查";folder.mkdir()
    cfg=folder/"config.ini"; cookie=folder/"cookie.txt"
    port=free_port(); base=f"http://127.0.0.1:{port}/"
    cfg.write_text(f"web_port={port}\nvolume=3\ncard_mode=1\npause_on_exit=1\n",encoding="ascii")
    os.environ["NER_OFFLINE_TEST_PORT"]=str(provider.server_port)
    threading.Thread(target=provider.serve_forever, daemon=True).start()
    consume("transfer")
    assert (folder/"transfer.bin").read_bytes() == bytes(range(256)) * 256 + b"!"
    print("PASS: multi-buffer download, final byte and oversized file removal")
    calls.clear()
    with console("../../out/x64/NetEaseRadioWeb.exe"):
        assert api("api/state")["authState"]=="missing" and not cookie.exists()
        page=api("",raw=True)
        assert b"stationLanguage" in page and b"cfgVolume" not in page and not calls
        assert b"pauseOnExit" not in page and "pauseOnExit" not in api("api/state")["config"]
        consume("locked")
    print("PASS: real EXE, no cookie, Unicode folder, exclusive profile lock")
    with console():
        assert api("api/qr/create")["ok"]
        assert b"<svg" in api("api/qr/svg?text=fixture",raw=True)
        mode="empty"; assert api("api/qr/check?key=test-only")["code"] != 803 and not cookie.exists()
        mode="success"
        blocker=folder/"cookie.txt.tmp";blocker.mkdir()
        assert api("api/qr/check?key=test-only")["code"] != 803 and not cookie.exists()
        blocker.rmdir()
        assert api("api/qr/check?key=test-only")["code"]==803
        assert api("api/qr/check?key=test-only")["code"]==800
        until(lambda s: s["authState"]=="ready" and s["currentPlaylistId"]=="daily")
        assert any(p["id"]=="42" for p in api("api/playlists"))
        assert api("api/playlist/load",{"id":"42"})["ok"]
        until(lambda s:s["currentPlaylistId"]=="42" and not s["loading"])
        assert api("api/track/select",{"index":1})["ok"]
        assert api("api/state")["config"]["firstTrack"]==73
        assert api("api/track/random",{})["ok"]
        assert api("api/state")["config"]["firstTrack"]==0
        assert api("api/track/select",{"index":1})["ok"]
        assert api("api/config",{"stationLanguage":"zh-TW","quality":2,"liveRadio":False})["ok"]
    assert cookie.is_file() and "volume=" not in cfg.read_text() and "pause_on_exit" not in cfg.read_text()
    print("PASS: QR, absent credentials, write failure, verification, playlist and settings")
    before = len(calls)
    consume(73)
    assert calls[before:]==["/api/w/nuser/account/get", "/api/v6/playlist/detail"]
    assert not (folder/"playback.state").exists()
    with console():
        until(lambda s:s["authState"]=="ready" and s["currentIndex"]==1)
        track=api("api/search?q=test")["tracks"][0]
        assert api("api/track/select-single",track)["ok"]
    consume(81)
    mode="offline"
    with console():
        assert api("api/state")["authState"]=="offline" and cookie.exists()
        mode="success"; api("api/account/refresh",{})
        until(lambda s:s["authState"]=="ready" and s["queueSize"]==1)
        assert api("api/logout",{})["ok"] and not cookie.exists()
        assert api("api/state")["queueSize"]==0
    cookie.write_text("MUSIC_U=expired-fixture",encoding="ascii")
    with console():
        assert api("api/state")["authState"]=="invalid" and cookie.is_file()
        assert not api("api/state")["queueSize"]
    provider.shutdown()
    assert not any("player/url" in path for path in calls)
    print("PASS: login reuse, single search choice, network recovery, logout, zero audio requests")
