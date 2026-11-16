#pragma once
static const char PORTAL_HTML[] PROGMEM = R"HTML(<!doctype html><html><head><meta name=viewport content="width=device-width,initial-scale=1"><title>RelayHub setup</title>
<style>body{font-family:system-ui,sans-serif;background:#111318;color:#e7e9ee;margin:0;padding:20px}main{max-width:420px;margin:auto}
h1{font-size:20px}label{display:block;margin:14px 0 6px;font-size:13px;color:#9aa3b2}input,select{width:100%;box-sizing:border-box;padding:12px;border-radius:10px;border:1px solid #2b303b;background:#1a1d24;color:#fff;font-size:16px}
button{margin-top:18px;width:100%;padding:13px;border:0;border-radius:10px;background:#10b981;color:#04120c;font-weight:600;font-size:16px}.muted{color:#9aa3b2;font-size:13px}.row{display:flex;gap:8px}.row button{width:auto;margin-top:0;padding:0 14px;background:#2b303b;color:#fff}</style></head>
<body><main><h1>RelayHub device setup</h1><p class=muted id=info>Loading…</p>
<form method=post action=/save>
<label>Wi-Fi network (2.4 GHz only)</label><div class=row><select id=sel onchange="ssid.value=this.value"><option value="">Scanning…</option></select><button type=button onclick=scan()>↻</button></div>
<label>SSID</label><input name=ssid id=ssid required maxlength=32>
<label>Wi-Fi password</label><input name=pass type=password maxlength=63 autocomplete=off>
<label>Device ID (from RelayHub website)</label><input name=dev id=dev maxlength=32>
<label>Device MQTT password (leave empty to keep current)</label><input name=mpass type=password autocomplete=off>
<button>Save &amp; restart</button></form>
<p class=muted>Phone hotspot: enable "Maximise compatibility" / 2.4 GHz band. This page closes automatically.</p></main>
<script>async function scan(){sel.innerHTML='<option>Scanning…</option>';const r=await fetch('/scan');const l=await r.json();sel.innerHTML='<option value="">Select network</option>'+l.map(n=>`<option>${n.ssid.replace(/</g,'&lt;')}</option>`).join('')}
fetch('/info').then(r=>r.json()).then(i=>{info.textContent=`Device: ${i.deviceId||'not set'} · fw ${i.fw} · current Wi-Fi: ${i.ssid||'none'}`;dev.value=i.deviceId||''});scan()</script></body></html>)HTML";
