#pragma once
// Recovery / setup portal served at http://192.168.4.1 (opens by itself as a captive portal).
// English only, to keep the firmware small. tools/flasher/gen_portal_i18n.py gzips PORTAL_PAGE
// into portal_i18n.h (PORTAL_GZ) - run it after editing this file (build_exe.ps1 does it).
// Login: default admin / admin (set your own in the Flasher or on this page).
static const char PORTAL_PAGE[] PROGMEM = R"HTML(<!doctype html><html lang=en><head><meta charset=utf-8><meta name=viewport content="width=device-width,initial-scale=1"><title>RelayHub setup</title>
<style>*{box-sizing:border-box}body{font-family:system-ui,sans-serif;background:#0f1115;color:#e7e9ee;margin:0;padding:16px}main{max-width:460px;margin:auto}
h1{font-size:19px;margin:0 0 14px}h2{font-size:15px;margin:0 0 10px}
.card{background:#171a21;border:1px solid #262b35;border-radius:14px;padding:14px;margin-bottom:12px}label{display:block;margin:10px 0 5px;font-size:13px;color:#9aa3b2}
input,select{width:100%;padding:11px;border-radius:10px;border:1px solid #2b303b;background:#0f1115;color:#fff;font-size:16px}button{padding:11px 14px;border:0;border-radius:10px;font-weight:600;font-size:15px;cursor:pointer}
.pri{background:#10b981;color:#04120c}.sec{background:#2b303b;color:#fff}.dan{background:transparent;color:#f87171;border:1px solid #7f1d1d}button:disabled{opacity:.5}.btns{display:flex;gap:8px;flex-wrap:wrap;margin-top:12px}.btns .pri{flex:1}
.row{display:flex;gap:8px}.row select{flex:1}.muted{color:#9aa3b2;font-size:12px}dl{display:grid;grid-template-columns:auto 1fr;gap:6px 12px;margin:0;font-size:14px}dt{color:#9aa3b2}dd{margin:0;text-align:end;word-break:break-all}
.ok{color:#34d399}.bad{color:#f87171}.msg{position:sticky;top:8px;z-index:9;padding:12px;border-radius:10px;margin-bottom:12px;display:none}.msg.g{display:block;background:#064e3b}.msg.r{display:block;background:#7f1d1d}
.warn{background:#422006;border-color:#a16207}.danger{border-color:#7f1d1d}.hide{display:none}.top{display:flex;justify-content:space-between;align-items:center}</style></head>
<body><main><div class=top><h1>RelayHub setup</h1><button type=button class="sec hide" id=lo onclick=logout()>Log out</button></div><div id=msg class=msg role=status></div>
<form class=card id=fl><h2>Log in</h2><label>Username</label><input name=user autocapitalize=off autocomplete=username required maxlength=32>
<label>Password</label><input name=pass type=password autocomplete=current-password required maxlength=63>
<p class=muted>Default login: admin / admin (unless you set your own in the Flasher).</p><div class=btns><button class=pri>Log in</button></div></form>
<div id=app class=hide>
<section class="card warn hide" id=dw><h2>Default login in use</h2><p class=muted style="color:#fde68a">Anyone near this device can log in with admin / admin. Set your own login below.</p></section>
<section class=card><div style="display:flex;justify-content:space-between"><h2>Status</h2><span class=muted id=fwv></span></div>
<dl><dt>Wi-Fi</dt><dd id=s_wifi>…</dd><dt>IP address</dt><dd id=s_ip>—</dd><dt>Signal</dt><dd id=s_rssi>—</dd><dt>RelayHub cloud</dt><dd id=s_cloud>…</dd><dt>Device ID</dt><dd id=s_dev>—</dd><dt>MAC</dt><dd id=s_mac>—</dd></dl></section>
<form class=card id=fw><h2>Wi-Fi network</h2><label>Nearby networks</label><div class=row><select id=sel></select><button type=button class=sec onclick=scan() aria-label=Scan>&#8635;</button></div>
<label>Network name (SSID)</label><input name=ssid id=ssid required maxlength=32><label>Wi-Fi password</label><input name=pass type=password maxlength=63 autocomplete=off>
<div class=btns><button class=pri>Save &amp; restart</button><button type=button class=dan onclick="act('/wifi/forget',null,'Forget the saved Wi-Fi? The device stays offline until you set a new one.')">Forget Wi-Fi</button></div></form>
<form class=card id=fc><h2>RelayHub cloud</h2><label>Device ID</label><input name=dev id=dev maxlength=32 required autocapitalize=off>
<label>Device MQTT password</label><input name=mpass id=mpass type=password autocomplete=off><label>Broker URL</label><input name=broker id=broker placeholder="mqtts://host:8883" autocapitalize=off>
<div class=btns><button class=pri>Save &amp; restart</button><button type=button class=dan onclick="act('/cloud/clear',null,'Delete the cloud credentials? The website cannot reach this device until you add them again.')">Clear credentials</button></div></form>
<form class=card id=fh><h2>This hotspot</h2><label>Hotspot name</label><input name=apssid id=apssid maxlength=32><label>New hotspot password</label><input name=appw type=password minlength=8 maxlength=63 autocomplete=off>
<p class=muted>Leave the password empty to keep the current one. 8-63 characters.</p><div class=btns><button class=pri>Save &amp; restart</button></div></form>
<form class=card id=fa><h2>Setup page login</h2><label>New username</label><input name=nuser id=nuser maxlength=32 required autocapitalize=off autocomplete=off>
<label>New password</label><input name=npass type=password minlength=5 maxlength=63 required autocomplete=new-password><label>Repeat new password</label><input name=npass2 type=password maxlength=63 required autocomplete=new-password>
<p class=muted>5-63 characters. You will be logged out.</p><div class=btns><button class=pri>Change login</button></div></form>
<section class="card danger"><h2>Danger zone</h2><p class=muted>Factory reset erases Wi-Fi, cloud credentials, hotspot and login settings (login goes back to admin / admin). The firmware stays.</p><div class=btns><button type=button class=dan onclick=factory()>Factory reset</button></div></section>
</div>
<p class=muted>Hotspot opens by itself after 3 quick power cycles, or after 3 minutes without Wi-Fi.</p></main>
<script>
const $=id=>document.getElementById(id);let S={},tok='';try{tok=sessionStorage.getItem('rh_tok')||''}catch(e){}
function st(ok,txt){return `<span class="${ok?'ok':'bad'}">${ok?'●':'○'} ${txt}</span>`}
function esc(s){return String(s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/"/g,'&quot;')}
function say(ok,txt){const m=$('msg');m.className='msg '+(ok?'g':'r');m.textContent=txt;m.scrollIntoView({block:'nearest'})}
function setTok(t){tok=t;try{t?sessionStorage.setItem('rh_tok',t):sessionStorage.removeItem('rh_tok')}catch(e){}}
function req(url,body){return fetch(url,{method:body?'POST':'GET',body:body,cache:'no-store',headers:{'X-Auth':tok}})}
function loggedOut(){setTok('');$('app').classList.add('hide');$('lo').classList.add('hide');$('fl').classList.remove('hide')}
function show(){if(!S.fw)return;$('fwv').textContent='fw '+S.fw;
$('s_wifi').innerHTML=S.ssid?st(S.wifi,esc(S.ssid)+' · '+(S.wifi?'connected':'not connected')):'not set';
$('s_ip').textContent=S.wifi?S.ip:'—';$('s_rssi').textContent=S.wifi?S.rssi+' dBm':'—';
$('s_cloud').innerHTML=S.deviceId&&S.hasMqtt?st(S.mqtt,S.mqtt?'connected':'not connected'):'not set';
$('s_dev').textContent=S.deviceId||'—';$('s_mac').textContent=S.mac;$('dw').classList.toggle('hide',!S.defLogin);
$('mpass').placeholder=S.hasMqtt?'saved - leave empty to keep':''}
let filled=false;
async function status(){if(!tok)return;try{const r=await req('/status');if(r.status==401)return loggedOut();S=await r.json();
if(!filled){filled=true;$('dev').value=S.deviceId||'';$('broker').value=S.broker||'';$('apssid').value=S.apSsid||'';$('nuser').value=S.user||'';if(S.ssid)$('ssid').value=S.ssid;scan()}
$('fl').classList.add('hide');$('app').classList.remove('hide');$('lo').classList.remove('hide');show()}catch(e){}}
async function scan(){const sel=$('sel');sel.innerHTML='<option>Scanning…</option>';try{const l=await (await req('/scan')).json();sel.innerHTML='<option value="">Select a network</option>'+l.map(n=>`<option value="${esc(n.ssid)}">${esc(n.ssid)} (${n.rssi} dBm)</option>`).join('')}catch(e){sel.innerHTML='<option value="">-</option>'}}
$('sel').onchange=e=>{if(e.target.value)$('ssid').value=e.target.value};
const ERR={wifi:'Check the Wi-Fi name and password (8-63 characters, or empty for an open network).',dev:'Device ID: 3-32 characters, a-z, 0-9 and -.',broker:'Broker URL must start with mqtts:// or mqtt://',
mpass:'Enter the Device MQTT password.',hotspot:'Hotspot password must be 8-63 characters.',confirm:'Type RESET to confirm.',login:'Wrong username or password.',locked:'Too many wrong attempts. Wait one minute.',
auth:'Login: username 1-32 characters, password 5-63 characters, both passwords the same.'};
const REST='Saved. The device restarts - reconnect to the hotspot (or your Wi-Fi) in about 15 seconds.';
async function act(url,body,ask){if(ask&&!confirm(ask))return;document.querySelectorAll('button').forEach(b=>b.disabled=true);
try{const r=await req(url,body||new URLSearchParams());const j=await r.json().catch(()=>({}));
if(r.status==401){loggedOut();say(false,'Please log in again.')}else if(r.ok){if(j.msg=='relogin'){loggedOut();say(true,'Login changed. Log in with the new details.')}else{say(true,REST);setTimeout(()=>location.reload(),15000);return}}else say(false,ERR[j.msg]||'Something went wrong.')}
catch(e){say(true,REST);setTimeout(()=>location.reload(),15000);return}
document.querySelectorAll('button').forEach(b=>b.disabled=false)}
const len=s=>new TextEncoder().encode(s).length;
$('fl').onsubmit=async e=>{e.preventDefault();try{const r=await fetch('/login',{method:'POST',body:new URLSearchParams(new FormData(e.target))});const j=await r.json().catch(()=>({}));
if(r.ok&&j.token){setTok(j.token);e.target.pass.value='';$('msg').className='msg';filled=false;status()}else say(false,ERR[j.msg]||'Login failed.')}catch(x){say(false,'Device not reachable.')}};
function logout(){req('/logout',new URLSearchParams()).catch(()=>{});loggedOut();$('msg').className='msg'}
$('fw').onsubmit=e=>{e.preventDefault();const p=e.target.pass.value;if(p&&(len(p)<8||len(p)>63))return say(false,ERR.wifi);act('/wifi',new URLSearchParams(new FormData(e.target)))};
$('fc').onsubmit=e=>{e.preventDefault();const d=e.target.dev.value.trim().toLowerCase();if(!/^[a-z0-9][a-z0-9-]{2,31}$/.test(d))return say(false,ERR.dev);
const b=e.target.broker.value.trim();if(b&&!/^mqtts?:\/\//.test(b))return say(false,ERR.broker);if(!e.target.mpass.value&&!S.hasMqtt)return say(false,ERR.mpass);act('/cloud',new URLSearchParams(new FormData(e.target)))};
$('fh').onsubmit=e=>{e.preventDefault();const p=e.target.appw.value;if(p&&(len(p)<8||len(p)>63))return say(false,ERR.hotspot);act('/hotspot',new URLSearchParams(new FormData(e.target)))};
$('fa').onsubmit=e=>{e.preventDefault();const f=e.target,u=f.nuser.value.trim(),p=f.npass.value;if(!u||len(u)>32||len(p)<5||len(p)>63||p!==f.npass2.value)return say(false,ERR.auth);
act('/auth',new URLSearchParams({nuser:u,npass:p}),'Change the setup page login?')};
function factory(){const w=prompt('Factory reset erases all settings. Type RESET to confirm.');if(w===null)return;if(w.trim().toUpperCase()!=='RESET')return say(false,ERR.confirm);act('/factory',new URLSearchParams({confirm:'RESET'}))}
if(tok)status();setInterval(status,5000);
</script></body></html>)HTML";
