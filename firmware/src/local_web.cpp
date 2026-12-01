#include "local_web.h"
#include <Arduino.h>
#include <ArduinoJson.h>
#include <DNSServer.h>
#include <WiFi.h>
#include <atomic>
#include "alerts.h"
#include "config.h"
#include "net.h"
#include "state.h"
#include "stats.h"

namespace localweb {
namespace {

WebServer own(80);
DNSServer dns;
std::atomic<bool> want{false}, running{false};

// Página única, sem dependências externas (funciona sem internet). Visual igual ao do portal/app.
const char PAGE[] PROGMEM = R"HTML(<!doctype html><html lang="pt-BR"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>Alimentador</title><style>
:root{--bg:#f6f3ee;--s:#fff;--s2:#f0ece4;--line:#e2dccf;--t:#1f2421;--t2:#5b625d;--p:#0d6b5f;--pi:#fff;--ps:#dcefeb;--ok:#166534;--oks:#dcf2e1;--bad:#b91c1c;--bads:#fbe2e0;color-scheme:light}
@media(prefers-color-scheme:dark){:root{--bg:#121514;--s:#1b201e;--s2:#232927;--line:#2f3633;--t:#eef1ef;--t2:#a7b0ab;--p:#4fc2b0;--pi:#082621;--ps:#183a35;--ok:#6fd28d;--oks:#173322;--bad:#f28b82;--bads:#3d1d1b;color-scheme:dark}}
*{box-sizing:border-box}body{margin:0;padding:14px;background:var(--bg);color:var(--t);font:16px/1.45 system-ui,-apple-system,sans-serif}
main{max-width:520px;margin:0 auto;display:flex;flex-direction:column;gap:12px}
header{display:flex;justify-content:space-between;align-items:center;gap:8px;flex-wrap:wrap}header b{font-size:18px}
.chip{font-size:13px;padding:4px 10px;border-radius:99px;background:var(--s2);color:var(--t2)}.chip.ok{background:var(--oks);color:var(--ok)}.chip.bad{background:var(--bads);color:var(--bad)}
.card{background:var(--s);border-radius:18px;padding:16px;display:flex;flex-direction:column;gap:10px;box-shadow:0 1px 2px rgb(0 0 0/6%)}
h2{font-size:15px;margin:0;color:var(--t2)}.big{font-size:34px;font-weight:700;color:var(--p);line-height:1.1}
.row{display:flex;gap:8px;flex-wrap:wrap;align-items:center}.row>*{flex:1}
button{min-height:48px;padding:0 14px;border-radius:14px;border:0;font:inherit;font-weight:650;background:var(--p);color:var(--pi);cursor:pointer}
button.sec{background:var(--s2);color:var(--t)}button.D{background:var(--bads);color:var(--bad)}button.ghost{background:none;color:var(--p)}button:disabled{opacity:.5}
input{min-height:48px;padding:0 12px;border-radius:12px;border:1.5px solid var(--line);background:var(--s);color:var(--t);font:inherit;width:100%}
.msg{padding:12px 14px;border-radius:14px;background:var(--s2);font-size:15px}.msg.S{background:var(--oks);color:var(--ok)}.msg.D{background:var(--bads);color:var(--bad)}.msg.P{background:var(--ps);color:var(--p)}
ol{margin:0;padding-left:20px;display:flex;flex-direction:column;gap:10px}.hint{font-size:14px;color:var(--t2);margin:0}
dl{margin:0;display:grid;grid-template-columns:auto 1fr;gap:4px 12px;font-size:14px}dt{color:var(--t2)}dd{margin:0;overflow-wrap:anywhere}
ul{margin:0;padding-left:18px;font-size:14px;color:var(--bad)}
#toast{position:fixed;left:50%;bottom:16px;transform:translateX(-50%);max-width:92vw;padding:12px 16px;border-radius:14px;background:var(--t);color:var(--bg);opacity:0;transition:opacity .2s;pointer-events:none}
#toast.show{opacity:1}#toast.bad{background:var(--bad);color:#fff}
</style></head><body><main>
<header><b id="dev">Alimentador</b><span><span class="chip" id="pw">…</span> <span class="chip" id="cl">…</span></span></header>
<section class="card"><h2>Na vasilha</h2><div class="big" id="food">—</div><div class="msg" id="st">Conectando…</div><ul id="al"></ul></section>
<section class="card"><h2>Servir agora (pesando)</h2>
<div class="row"><button data-g="10">10 g</button><button data-g="20">20 g</button><button data-g="40">40 g</button></div>
<div class="row"><input id="g" type="number" min="5" max="200" value="30" inputmode="numeric" aria-label="Gramas"><button id="feed">Servir</button></div>
<button id="stop" class="D" hidden>Parar agora</button></section>
<section class="card"><h2>Balança</h2>
<div class="row"><button class="sec" id="read">Ler agora</button><span id="rv" class="hint"></span></div>
<ol><li>Plataforma <b>vazia</b> (sem vasilha), espere 30 s parada:<div class="row"><button class="sec" data-c="tare_platform">Zerar</button></div></li>
<li>Peso conhecido em cima:<div class="row"><input id="kg" type="number" min="10" max="4500" value="1000" inputmode="numeric" aria-label="Peso conhecido em gramas"><button class="sec" id="cal">Calibrar</button></div></li>
<li>Tire o peso e ponha a vasilha <b>vazia</b>:<div class="row"><button class="sec" data-c="tare_bowl">Tarar vasilha</button></div></li></ol></section>
<section class="card"><h2>Rotor direto (sem balança)</h2><p class="hint">Gira sem pesar. Use se a balança falhar.</p>
<div class="row"><button class="sec" data-r="fwd,500">Avançar 0,5 s</button><button class="sec" data-r="fwd,1000">Avançar 1 s</button></div>
<div class="row"><button class="sec" data-r="rev,500">Recuar 0,5 s</button><button class="sec" data-c="unjam">Destravar</button></div></section>
<section class="card"><h2>Conexão</h2><dl id="net"></dl><button class="ghost" id="wifi">Trocar rede Wi-Fi…</button></section>
</main><div id="toast" role="status" aria-live="polite"></div><script>
const $=s=>document.querySelector(s),fmt=n=>(Math.round(n*10)/10).toLocaleString('pt-BR');
const ST={OK:'servido',PARTIAL:'serviu menos que o pedido',NO_FLOW:'não saiu ração (vazio ou travado)',BOWL_MISSING:'recusado: vasilha ausente (zere/calibre a balança)',LOW_BATTERY:'recusado: pilhas fracas, ligue a fonte',SCALE_ERROR:'recusado: balança não respondeu',CANCELED:'parado',SKIPPED_FULL:'vasilha já cheia',TIMEOUT:'tempo esgotado'};
const SRC={app:'app',button:'botão',schedule:'agenda'};
const wait=ms=>new Promise(f=>setTimeout(f,ms));
function toast(t,bad){const e=$('#toast');e.textContent=t;e.className=bad?'show bad':'show';clearTimeout(e.t);e.t=setTimeout(()=>e.className='',4500)}
async function cmd(c,a){const id='w'+Date.now().toString(36)+Math.random().toString(36).slice(2,6);
 let j=await(await fetch('/api/cmd',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(Object.assign({proto:1,req_id:id,cmd:c},a||{}))})).json();
 const end=Date.now()+30000;while(j.pending&&Date.now()<end){await wait(300);j=await(await fetch('/api/resp?id='+id,{cache:'no-store'})).json()}
 if(j.pending)throw new Error('O alimentador não respondeu');if(!j.ok)throw new Error(j.msg||j.error);return j.data||{}}
async function run(b,c,a,ok){if(b)b.disabled=true;try{const d=await cmd(c,a);if(ok)toast(typeof ok=='function'?ok(d):ok);return d}catch(e){toast(e.message,true)}finally{if(b)b.disabled=false;poll()}}
const feed=(b,g)=>run(b,'feed',{grams:g},d=>'Servindo '+g+' g…');
document.querySelectorAll('[data-g]').forEach(b=>b.onclick=()=>feed(b,+b.dataset.g));
$('#feed').onclick=e=>feed(e.target,+$('#g').value);
$('#stop').onclick=e=>run(e.target,'cancel_feed',{},'Parando…');
$('#read').onclick=e=>run(e.target,'read_scale',{},d=>{$('#rv').textContent=fmt(d.grams)+' g na plataforma'+(d.stable?'':' (oscilando)')+' · bruto '+d.raw;return 'Leitura feita'});
$('#cal').onclick=e=>run(e.target,'calibrate',{known_g:+$('#kg').value},d=>'Calibrada'+(d.unstable?' (leitura oscilou: repita com a balança parada)':''));
const CM={tare_platform:'Balança zerada',tare_bowl:'Vasilha tarada',unjam:'Destravando…'};
document.querySelectorAll('[data-c]').forEach(b=>b.onclick=()=>run(b,b.dataset.c,{},d=>CM[b.dataset.c]+(d.unstable?' (leitura oscilou: repita)':'')));
document.querySelectorAll('[data-r]').forEach(b=>b.onclick=()=>{const[d,ms]=b.dataset.r.split(',');run(b,'rotor_test',{dir:d,ms:+ms},'Girando…')});
$('#wifi').onclick=async()=>{try{await fetch('/api/wifi',{method:'POST'});toast('Configuração de Wi-Fi aberta: fique no Wi-Fi do alimentador e recarregue a página',false)}catch(e){toast('Falhou',true)}};
function chip(e,t,c){e.textContent=t;e.className='chip '+(c||'')}
function render(s){$('#dev').textContent='Alimentador '+s.device;
 chip($('#pw'),s.power.mains?'Tomada':'Pilhas '+s.power.battery_pct+'%',s.power.mains?'ok':(s.power.battery_pct<=15?'bad':''));
 chip($('#cl'),s.mqtt?'App online':'App offline',s.mqtt?'ok':'bad');
 $('#food').textContent=!s.calibrated?'Calibre a balança':s.bowl.present?fmt(s.bowl.food_g)+' g':'Vasilha ausente';
 let t='Pronto para servir',c='msg S';
 if(s.feeding){t='Servindo… '+fmt(s.feeding_served_g)+' g';c='msg P'}
 else if(s.last_feed){const l=s.last_feed;t='Última refeição ('+(SRC[l.source]||l.source)+'): '+(ST[l.status]||l.status)+' — '+fmt(l.served_g)+' de '+fmt(l.target_g)+' g';c=(l.status=='OK'||l.status=='PARTIAL'||l.status=='CANCELED')?'msg S':'msg D'}
 $('#st').textContent=t;$('#st').className=c;$('#stop').hidden=!s.feeding;
 $('#al').innerHTML='';s.alerts.forEach(a=>{const li=document.createElement('li');li.textContent=a.msg;$('#al').appendChild(li)});
 const n=[['Rede',s.wifi.connected?s.wifi.ssid+' ('+s.wifi.rssi+' dBm)':'desconectado'],['Endereço',s.wifi.connected?'http://'+s.wifi.ip+' · http://'+s.device+'.local':'—'],['Wi-Fi próprio',s.ap.ssid+' · '+s.ap.clients+' celular(es) · http://192.168.4.1'],['Plataforma',s.calibrated?fmt(s.bowl.platform_g)+' g':'—'],['Firmware',s.fw+' · '+Math.round(s.uptime_s/60)+' min ligado']];
 $('#net').innerHTML='';n.forEach(([k,v])=>{const dt=document.createElement('dt'),dd=document.createElement('dd');dt.textContent=k;dd.textContent=v;$('#net').append(dt,dd)});
 $('#wifi').hidden=!!s.portal}
let fails=0;async function poll(){try{const r=await fetch('/api/status',{cache:'no-store'});render(await r.json());fails=0}catch(e){if(++fails>1){$('#st').textContent='Sem contato com o alimentador…';$('#st').className='msg D'}}}
setInterval(poll,1500);poll();
</script></body></html>)HTML";

void sendJson(WebServer& s, int code, const std::string& body) {
  s.sendHeader("Cache-Control", "no-store");
  s.send(code, "application/json", body.c_str());
}

void handleStatus(WebServer& s) {
  JsonDocument d;
  {
    Lock l;
    d["device"] = g.deviceId;
    d["fw"] = FW_VERSION;
    d["feeding"] = gFeeding.load();
    d["feeding_served_g"] = round1(g.feedingServedG);
    d["calibrated"] = isCalibrated(g.cal);
    d["scale_ok"] = g.scaleOk;
    d["button_grams"] = g.settings.buttonGrams;
    JsonObject b = d["bowl"].to<JsonObject>();
    b["present"] = g.bowlPresent;
    b["food_g"] = round1(g.foodG);
    b["platform_g"] = round1(g.platformG);
    JsonObject p = d["power"].to<JsonObject>();
    p["mains"] = g.onMains;
    p["battery_pct"] = g.battery.pct;
    p["battery_v"] = round2(g.battery.volts);
    if (g.hasLastFeed) fillFeedRecord(d["last_feed"].to<JsonObject>(), g.lastFeed);
  }
  JsonArray al = d["alerts"].to<JsonArray>();
  uint16_t a = gAlerts;
  for (int i = 0; i < ALERT_COUNT; i++) {
    uint16_t bit = 1 << i;
    if (!(a & bit)) continue;
    JsonObject o = al.add<JsonObject>();
    o["code"] = alertCode(bit);
    o["msg"] = alertMessage(bit);
  }
  net::Info n = net::info();
  JsonObject w = d["wifi"].to<JsonObject>();
  w["connected"] = n.wifi;
  w["ssid"] = n.ssid;
  w["ip"] = n.ip;
  w["rssi"] = n.rssi;
  JsonObject ap = d["ap"].to<JsonObject>();
  ap["ssid"] = n.ap;
  ap["clients"] = n.apClients;
  d["mqtt"] = n.mqtt;
  d["portal"] = n.portal;
  d["uptime_s"] = millis() / 1000;
  d["heap"] = ESP.getFreeHeap();
  std::string out;
  serializeJson(d, out);
  sendJson(s, 200, out);
}
}  // namespace

void addRoutes(WebServer& s, bool own) {
  WebServer* sp = &s;
  auto page = [sp] {
    sp->sendHeader("Cache-Control", "no-store");
    sp->send_P(200, "text/html; charset=utf-8", PAGE);
  };
  if (own) s.on("/", HTTP_GET, page);
  s.on("/controle", HTTP_GET, page);
  s.on("/api/status", HTTP_GET, [sp] { handleStatus(*sp); });
  s.on("/api/cmd", HTTP_POST, [sp] {
    String body = sp->arg("plain");
    if (body.length() == 0 || body.length() > 2048) return sendJson(*sp, 400, "{\"ok\":false,\"error\":\"INVALID_ARGS\"}");
    sendJson(*sp, 200, net::localCommand(body.c_str(), body.length()));
  });
  s.on("/api/trace", HTTP_GET, [sp] {  // diagnóstico da última dosagem: [ms_desde_inicio, dir, lento, ms, gramas]
    std::string out = "[";
    {
      Lock l;
      char b[64];
      for (int i = 0; i < g.traceN; i++) {
        const auto& t = g.trace[i];
        snprintf(b, sizeof(b), "%s[%u,%d,%d,%u,%.1f]", i ? "," : "", (unsigned)t.atMs, t.dir, t.slow ? 1 : 0, t.ms, t.grams);
        out += b;
      }
    }
    out += "]";
    sendJson(*sp, 200, out);
  });
  s.on("/api/resp", HTTP_GET, [sp] {
    std::string out;
    if (net::localResponse(sp->arg("id").c_str(), out)) return sendJson(*sp, 200, out);
    sendJson(*sp, 200, "{\"pending\":true}");
  });
  if (!own) return;
  s.on("/api/wifi", HTTP_POST, [sp] {
    net::requestWifiPortal();
    sendJson(*sp, 200, "{\"ok\":true}");
  });
  // Rede cativa do Wi-Fi próprio: qualquer endereço leva à página (o celular abre ela sozinho ao conectar)
  s.onNotFound([sp] {
    sp->sendHeader("Location", String("http://") + sp->client().localIP().toString() + "/", true);
    sp->send(302, "text/plain", "");
  });
}

namespace {
void task(void*) {
  bool routes = false, dnsOn = false;
  for (;;) {
    if (want && !running) {
      if (!routes) addRoutes(own, true);
      routes = true;
      own.begin();
      running = true;
      Serial.println("[web] página local no ar (porta 80)");
    }
    if (!want && running) {
      if (dnsOn) dns.stop();
      dnsOn = false;
      own.stop();
      running = false;
      Serial.println("[web] página local parada");
    }
    if (running) {
      bool apUp = WiFi.getMode() & WIFI_MODE_AP;
      if (apUp && !dnsOn) {
        dns.setErrorReplyCode(DNSReplyCode::NoError);
        dnsOn = dns.start(53, "*", WiFi.softAPIP());
      } else if (!apUp && dnsOn) {
        dns.stop();
        dnsOn = false;
      }
      if (dnsOn) dns.processNextRequest();
      own.handleClient();
    }
    vTaskDelay(pdMS_TO_TICKS(running ? 2 : 50));
  }
}
}  // namespace

void begin() { xTaskCreatePinnedToCore(task, "web", 8192, nullptr, 1, nullptr, 0); }

void setEnabled(bool on) { want = on; }

void stopAndWait() {
  want = false;
  for (int i = 0; i < 100 && running; i++) vTaskDelay(pdMS_TO_TICKS(10));
}
}  // namespace localweb
