#pragma once
namespace radio {
inline constexpr const char* kWebUiHtml = R"HTML(<!DOCTYPE html>
<html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>网易云车载电台 · 出发前设置</title>
<style>
*{box-sizing:border-box}body{margin:0;background:#141517;color:#eee;font:15px/1.65 system-ui,"Microsoft YaHei",sans-serif}main{max-width:1060px;margin:32px auto;padding:0 20px}h1,h2,p{margin:0 0 12px}h1{font-size:25px}h2{font-size:17px}small,p{color:#bcbcc2}header,.line{display:flex;gap:10px;align-items:center;flex-wrap:wrap}header{justify-content:space-between}strong{color:#ff636d}.grid{display:grid;grid-template-columns:1fr 1.8fr;gap:16px}section{padding:20px;border-radius:14px;background:#212225;margin-bottom:16px}button,select,input{background:#303237;color:inherit;border:1px solid #484950;border-radius:8px;font:inherit;padding:7px 12px;cursor:pointer}button:hover,button[aria-pressed=true]{background:#54252d;border-color:#ff606a}button:disabled{opacity:.55;cursor:wait}.primary{background:#d92538;border-color:#d92538}#qr{background:white;width:156px;border-radius:8px}label{display:grid;gap:5px;margin-bottom:14px}select{width:100%}.list{max-height:350px;overflow:auto}.list button{display:block;width:100%;text-align:left;margin:0 0 5px;overflow-wrap:anywhere}.list small{display:block}#feedback{min-height:1.6em;color:#ffaf9c}#hint{color:#ccc}#query{min-width:0;flex:1}#account{overflow-wrap:anywhere}footer{font-size:13px;color:#aaa} @media(max-width:680px){.grid{grid-template-columns:1fr}main{margin:16px auto}}
</style></head><body><main>
<header><h1><strong>网易云</strong> 车载电台</h1><div class="line"><span id="account">正在检查登录状态…</span><button id="retry">重新验证</button><button id="logout" hidden>退出账号</button></div></header>
<p>在这里登录、选歌单和保存设置。完成后关闭控制台程序，再启动游戏。游戏内用原生轮盘选台。</p>
<section id="login" hidden><div class="line"><img id="qr" alt="网易云音乐登录二维码" hidden><div><h2>网易云音乐扫码登录</h2><p id="qrText">请使用手机网易云音乐扫码</p><button id="renew">刷新二维码</button></div></div></section>
<div id="feedback" role="status"></div><div class="grid"><div>
<section><h2>电台设置</h2><form id="options">
<label>播放顺序<select id="playMode"><option value="0">列表循环</option><option value="1">整轮洗牌</option><option value="2">单曲循环</option></select></label>
<label>音质<select id="quality"><option value="0">标准</option><option value="1">极高</option><option value="2">无损</option></select></label>
<label>切走或关台后<select id="liveRadio"><option value="1">继续计时</option><option value="0">冻结进度</option></select></label>
<label>下车后<select id="pauseOnExit"><option value="1">停止收听</option><option value="0">允许原车继续播放</option></select></label>
<label>轮盘站名语言<select id="stationLanguage"><option value="auto">跟随 Windows 系统语言</option><option value="zh-CN">简体中文</option><option value="zh-TW">繁體中文</option><option value="en">English</option></select></label>
<button class="primary" id="save" disabled>保存设置</button></form></section>
<section><h2>我的歌单</h2><div class="list" id="lists">请先登录</div></section></div>
<section><h2 id="listName">电台内容</h2><p id="hint"></p><form class="line" id="search"><input id="query" placeholder="搜索网易云单曲" aria-label="搜索单曲"><button>搜索</button><button type="button" id="back">返回歌单</button></form>
<p id="help">默认每次进游戏随机切入歌单中的某个时刻；指定曲目后，每次从该曲开头播放。</p>
<button id="randomStart" hidden>恢复随机开局</button><div class="list" id="songs"></div></section></div>
<footer>选择搜索结果会将电台内容设为该单曲。音量只由游戏控制。关闭浏览器标签页不会关闭控制台进程。</footer>
</main><script>
const $=id=>document.getElementById(id);
let revision=0,loaded=false,account="",playlist="",queueKey="",searching=false,qrVersion=0,timer,auth="";
const hint=msg=>$("feedback").textContent=msg;
async function api(path,data){
 const response=await fetch("/api/"+path,data===undefined?{cache:"no-store"}:{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify(data)});
 if(!response.ok)throw Error("请求失败");return response.json();
}
function cancelQr(){++qrVersion;clearTimeout(timer);$("qr").hidden=true;$("qr").removeAttribute("src");}
async function startQr(){
 cancelQr();const token=qrVersion;$("login").hidden=false;const label=$("qrText");label.textContent="正在获取二维码…";
 try{const r=await api("qr/create");if(token!==qrVersion)return;
 if(!r.ok){label.textContent=r.error||"获取失败，请重试";return;}
 $("qr").src="/api/qr/svg?text="+encodeURIComponent(r.url);$("qr").hidden=false;label.textContent="请使用网易云音乐 App 扫码";
 async function poll(){try{const s=await api("qr/check?key="+encodeURIComponent(r.key));if(token!==qrVersion)return;
 if(s.code===803){cancelQr();hint("登录已验证并保存");await refresh();return;}
 if(s.code===802) label.textContent="已扫码，请在手机确认";
 else if(s.code!==801){label.textContent=s.message||"二维码已过期，请刷新";return;}
 timer=setTimeout(poll,1800);
 }catch(e){if(token===qrVersion)label.textContent="请求失败，请刷新二维码";}}
 timer=setTimeout(poll,1800);
 }catch(e){if(token===qrVersion)label.textContent="获取失败，请刷新二维码";}
}
function entries(id,rows,selected,action){
 const list=$(id);list.replaceChildren(); if(!rows.length)list.textContent="暂无内容";
 rows.forEach((row,i)=>{const b=document.createElement("button");b.type="button";b.textContent=row.name||row.title||"未命名";
 b.setAttribute("aria-pressed",String(selected(row,i)));if(row.artist){const a=document.createElement("small");a.textContent=row.artist;b.append(a);}
 b.onclick=async()=>{b.disabled=true;try{await action(row,i);}catch(e){hint("操作失败，请重试");}finally{b.disabled=false;}};list.append(b);});
}
async function persist(url,data){const r=await api(url,data);if(!r.ok){hint(r.error||"保存失败，请检查目录权限");return false;}searching=false;queueKey="";await refresh();return true;}
async function refresh(){
 const token=++revision;try{const s=await api("state");if(token!==revision)return;
 if(!loaded){
   for(const k of ["playMode","quality","stationLanguage"])$(k).value=String(s.config[k]);
   for(const k of ["pauseOnExit","liveRadio"])$(k).value=s.config[k]?"1":"0";
   loaded=true;$("save").disabled=false;
 }
 const ready=s.authState==="ready";const who=ready?s.account.nickname:"";
 $("account").textContent=ready?(who||"已登录"):({checking:"正在验证…",missing:"尚未登录",invalid:"登录已失效",offline:"网络异常，登录文件已保留",storage_error:"无法保存登录信息"}[s.authState]||"未登录");
 $("logout").hidden=!ready;$("retry").disabled=s.authState==="checking";
 if(auth!==s.authState||who!==account){auth=s.authState;account=who;playlist="";queueKey="";searching=false;cancelQr();
 $("lists").textContent="请先登录";$("songs").replaceChildren();$("listName").textContent="电台内容";$("login").hidden=ready||auth==="checking"||auth==="offline";
 if(auth==="missing"||auth==="invalid")startQr();if(auth==="storage_error")$("qrText").textContent=s.statusHint;}
 $("hint").textContent=s.statusHint;
 $("randomStart").hidden=!ready||searching||!s.config.firstTrack||s.currentPlaylistId==="fm";
 if(!ready)return;
 const key=[s.currentPlaylistId,s.currentIndex,s.queueSize,s.config.firstTrack].join(":");
 if(playlist!==s.currentPlaylistId||!$("lists").childElementCount){const rows=await api("playlists");if(token!==revision)return;playlist=s.currentPlaylistId;
 entries("lists",rows,r=>r.id===playlist,async r=>{hint("");await persist("playlist/load",{id:r.id});});}
 if(!searching&&!s.loading&&key!==queueKey){const q=await api("queue");if(token!==revision||searching)return;queueKey=key;
 $("listName").textContent=(s.currentPlaylistName||"电台内容")+" · "+q.tracks.length+" 首";
 const fm=playlist==="fm", pinned=q.tracks.some(t=>t.id===s.config.firstTrack);
 $("help").textContent=fm?"私人 FM 由服务端推荐，不能指定首曲。":pinned?"每次从已选曲目开头播放。可恢复随机开局。":"每次进游戏随机切入歌单中的某个时刻，点击曲目可固定起始曲。";
 entries("songs",q.tracks,t=>!fm&&t.id===s.config.firstTrack,async (_,i)=>{if(!fm&&await persist("track/select",{index:i}))hint("已固定起始曲目");});
 if(fm)$("songs").querySelectorAll("button").forEach(b=>b.disabled=true);
 }
 }catch(e){if(token===revision)hint("控制台未连接，请检查桌面程序是否运行。");}
}
$("renew").onclick=startQr;$("retry").onclick=async()=>{cancelQr();await api("account/refresh",{});auth="";await refresh();};
$("logout").onclick=async()=>{if(!confirm("退出登录并删除本地登录凭据？"))return;cancelQr();if(!(await api("logout",{})).ok)hint("无法删除本地凭据");await refresh();};
$("options").onsubmit=async e=>{e.preventDefault();const saved=await api("config",{playMode:+$("playMode").value,quality:+$("quality").value,stationLanguage:$("stationLanguage").value,pauseOnExit:$("pauseOnExit").value==="1",liveRadio:$("liveRadio").value==="1"});hint(saved.ok?"设置已保存，可以关闭控制台":"保存失败");};
$("randomStart").onclick=async()=>{if(await persist("track/random",{}))hint("已恢复随机开局");};
$("back").onclick=()=>{searching=false;queueKey="";refresh();};
$("search").onsubmit=async e=>{e.preventDefault();const q=$("query").value.trim();if(!q||auth!=="ready")return;searching=true;const owner=account;try{const r=await api("search?q="+encodeURIComponent(q));if(!searching||owner!==account)return;
 $("listName").textContent="搜索结果";$("help").textContent="选择一首会替换当前歌单，改为单曲电台。";
 entries("songs",r.tracks||[],()=>false,async t=>{if(await persist("track/select-single",t))hint("单曲已保存");});if(!r.ok)hint(r.error||"搜索失败");}catch(e){hint("搜索失败");}};
async function loop(){await refresh();setTimeout(loop,2000);}loop();
</script></body></html>)HTML";
} // namespace radio
