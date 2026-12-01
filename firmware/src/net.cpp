#include "net.h"
#include <Arduino.h>
#include <ArduinoOTA.h>
#include <ESPmDNS.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <WiFiManager.h>
#include "ca_cert.h"
#include "history.h"
#include "rotor.h"
#include "storage.h"
#include "config.h"
#include "control.h"
#include "local_web.h"
#include "monitor.h"
#include "req_cache.h"
#include "secrets.h"
#include "state.h"

#ifndef PORTAL_PASS
#error "Defina PORTAL_PASS em include/secrets.h (senha da rede Alimentador-xxxxxx, ver secrets.example.h)"
#endif
static_assert(sizeof(PORTAL_PASS) - 1 >= 8 && sizeof(PORTAL_PASS) - 1 <= 63, "PORTAL_PASS precisa ter de 8 a 63 caracteres (WPA2)");

#ifndef PAIR_SECRET
#error "Defina PAIR_SECRET em include/secrets.h (parte secreta do código de pareamento, ver secrets.example.h)"
#endif
constexpr bool pairSecretOk(const char* s, int n = 0) {
  return *s == 0 ? (n >= 8 && n <= 32)
                 : (((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9')) && pairSecretOk(s + 1, n + 1));
}
static_assert(pairSecretOk(PAIR_SECRET), "PAIR_SECRET precisa ter de 8 a 32 letras minúsculas ou números (o app lê assim)");

namespace net {
namespace {

struct OutMsg {
  Topic topic;
  bool retained;
  std::string* payload;
};

WiFiManager wm;
WiFiClientSecure tls;
PubSubClient mqtt(tls);
QueueHandle_t outQueue;
ReqCache reqCache;
SemaphoreHandle_t cacheMutex;
SemaphoreHandle_t dispatchMutex;  // dispatch() é chamado pela task de rede (MQTT) e pela da página local
std::atomic<bool> portalRequested{false};
std::atomic<bool> wifiPortalRequested{false};  // "Trocar rede Wi-Fi" da página local (não apaga a rede salva)
char apName[32];
bool apReady = false;  // Wi-Fi local configurado (o portal do WiFiManager reconfigura o AP ao abrir/fechar)
bool timeConfigured = false;
bool otaStarted = false;
uint32_t backoffMs = 1000, nextAttempt = 0;
// Wi-Fi fora do ar: desde quando (0 = conectado ou portal aberto) e próxima tentativa de reconectar
uint32_t wifiDownSince = 0, nextWifiRetry = 0;
bool wifiEverUp = false;
uint32_t rebootAt = 0;

std::string topic(const char* suffix) { return std::string("petfeeder/") + g.deviceId + "/" + suffix; }

const char* suffix(Topic t) {
  switch (t) {
    case Topic::Status: return "status";
    case Topic::Config: return "config";
    case Topic::Resp: return "resp";
    default: return "event";
  }
}

// Comandos que não mexem no hardware: respondidos aqui mesmo.
std::string handleLocal(const Command& c) {
  JsonDocument data;
  switch (c.cmd) {
    case Cmd::Ping:
      data["fw"] = FW_VERSION;
      data["proto"] = PROTO_VERSION;
      data["uptime_s"] = millis() / 1000;
      return buildOk(c.reqId, data);

    case Cmd::CancelFeed:
      data["was_feeding"] = gFeeding.load();
      if (gFeeding) gCancel = true;
      return buildOk(c.reqId, data);

    case Cmd::SetSchedule: {
      Lock l;
      replaceMeals(g.schedule, c.meals, c.mealCount);
      storage::saveSchedule(g.schedule);
      monitor::publishConfig();
      gStatusDirty = true;
      return buildOkEmpty(c.reqId);
    }

    case Cmd::SetSettings: {
      Lock l;
      bool tzChanged = strcmp(g.settings.timezone, c.settings.timezone) != 0;
      g.settings = c.settings;
      storage::saveSettings(g.settings);
      if (tzChanged) applyTimezone(g.settings.timezone);
      monitor::publishConfig();
      return buildOkEmpty(c.reqId);
    }

    case Cmd::History:
      history::query(c.sinceSeq, c.limit, c.kindConsumption, data);
      return buildOk(c.reqId, data);

    case Cmd::Refill: {
      Lock l;
      if (c.refillFull) hopperRefillFull(g.hopper);
      else hopperRefillGrams(g.hopper, c.grams, g.noFlow || g.hopperEmpty);  // depois de NO_FLOW, o tubo estava ~vazio
      g.hopperEmpty = false;
      g.noFlow = false;
      storage::saveHopper(g.hopper);
      data["remaining_g"] = lround(g.hopper.remainingG);
      data["capacity_g"] = lround(g.hopper.capacityG);
      gStatusDirty = true;
      return buildOk(c.reqId, data);
    }

    case Cmd::Reboot:
      rebootAt = millis() + 500;
      return buildOkEmpty(c.reqId);

    default:
      return buildError(c.reqId, "INVALID_ARGS", "Comando não tratado");
  }
}

// Comandos que a página local pode mandar. Agenda, ajustes, histórico, reboot e ajustes finos ficam só no app.
bool localAllowed(Cmd c) {
  switch (c) {
    case Cmd::Ping: case Cmd::Feed: case Cmd::CancelFeed: case Cmd::TarePlatform: case Cmd::Calibrate:
    case Cmd::TareBowl: case Cmd::ReadScale: case Cmd::RotorTest: case Cmd::Unjam: case Cmd::Refill:
      return true;
    default:
      return false;
  }
}

// Valida e executa um comando do contrato, venha do MQTT ou da página local. Toda resposta passa por
// respond() (cache de req_id + tópico resp), então a página busca a resposta no cache e o app vê os eventos.
void dispatch(const char* json, size_t len, bool fromMqtt, std::string* reqIdOut) {
  static Command cmd;  // grande demais para a pilha; protegido por dispatchMutex
  xSemaphoreTake(dispatchMutex, portMAX_DELAY);
  Settings current;
  {
    Lock l;
    current = g.settings;
  }
  ParseResult pr = parseCommand(json, len, current, cmd);
  if (!pr.hasReqId) {
    Serial.println("[net] comando sem req_id descartado");
    xSemaphoreGive(dispatchMutex);
    return;
  }
  if (reqIdOut) *reqIdOut = cmd.reqId;
  std::string cached;
  xSemaphoreTake(cacheMutex, portMAX_DELAY);
  ReqCache::Lookup seen = reqCache.check(cmd.reqId, cached);
  xSemaphoreGive(cacheMutex);
  if (seen == ReqCache::Lookup::Done) {  // reenvio: responde igual e não executa de novo
    if (fromMqtt) mqtt.publish(topic("resp").c_str(), cached.c_str());
  } else if (seen == ReqCache::Lookup::Pending) {
    // já em execução: a resposta sai quando terminar
  } else if (!pr.ok) {
    respond(cmd.reqId, buildError(cmd.reqId, pr.error, pr.msg));
  } else if (!fromMqtt && !localAllowed(cmd.cmd)) {
    respond(cmd.reqId, buildError(cmd.reqId, "INVALID_ARGS", "Use o app para este comando"));
  } else {
    Serial.printf("[net] cmd %s (%s)%s\n", cmdName(cmd.cmd), cmd.reqId, fromMqtt ? "" : " [local]");
    if (cmdNeedsHardware(cmd.cmd)) {
      if (gFeeding) {
        respond(cmd.reqId, buildError(cmd.reqId, "BUSY", "Já há uma refeição em andamento"));
      } else if (!control::submit(cmd)) {
        respond(cmd.reqId, buildError(cmd.reqId, "BUSY", "Alimentador ocupado"));
      }
    } else {
      respond(cmd.reqId, handleLocal(cmd));
    }
  }
  xSemaphoreGive(dispatchMutex);
}

void onMessage(char*, uint8_t* payload, unsigned int len) { dispatch((const char*)payload, len, true, nullptr); }

// Wi-Fi próprio do alimentador (plano B sem internet, specs/04-firmware.md §8.1): sempre no ar, mesma senha
// da etiqueta, página de controle em 192.168.4.1. Quando o portal do WiFiManager está aberto, o AP é dele.
void ensureLocalAp() {
#if LOCAL_AP_ALWAYS
  static uint32_t nextTry = 0;
  if (apReady && (WiFi.getMode() & WIFI_MODE_AP)) return;
  if ((int32_t)(millis() - nextTry) < 0) return;
  nextTry = millis() + 5000;  // se o AP não subir, tenta de novo em 5 s (não a cada volta do laço)
  WiFi.mode(WIFI_AP_STA);
  int ch = WiFi.status() == WL_CONNECTED ? WiFi.channel() : 1;  // com a rede conectada, o AP fica no canal dela
  if (WiFi.softAP(apName, PORTAL_PASS, ch, 0, LOCAL_AP_MAX_CLIENTS)) {
    Serial.printf("[net] Wi-Fi local %s no ar: http://192.168.4.1\n", apName);
    apReady = true;
  }
  WiFi.setSleep(false);
#endif
}

// Abre o portal de configuração (o WiFiManager assume a porta 80 e o DNS; a página local para antes).
void openPortal() {
  localweb::stopAndWait();
  apReady = false;
  wifiDownSince = 0;  // ao fechar o portal, a contagem recomeça
  wm.startConfigPortal(apName, PORTAL_PASS);
}

void onConnected() {
  Serial.println("[net] MQTT conectado");
  mqtt.publish(topic("online").c_str(), "true", true);
  mqtt.subscribe(topic("cmd").c_str(), 1);
  monitor::publishConfig();
  gStatusDirty = true;
}

void connectMqtt() {
  if (millis() < nextAttempt) return;
  Serial.printf("[net] conectando MQTT %s:%d\n", MQTT_HOST, MQTT_PORT);
  std::string will = topic("online");
  // Usuário do broker = device_id, senha = PAIR_SECRET; o broker só libera petfeeder/{device_id}/# (D24)
  if (mqtt.connect(g.deviceId, g.deviceId, PAIR_SECRET, will.c_str(), 1, true, "false")) {
    backoffMs = 1000;
    onConnected();
  } else {
    Serial.printf("[net] MQTT falhou (rc=%d), nova tentativa em %u s\n", mqtt.state(), backoffMs / 1000);
    nextAttempt = millis() + backoffMs;
    backoffMs = backoffMs * 2 > MQTT_BACKOFF_MAX_MS ? MQTT_BACKOFF_MAX_MS : backoffMs * 2;
  }
}

void onWifiUp() {
  if (!timeConfigured) {
    Lock l;
    configTzTime(g.settings.timezone, NTP_SERVER_1, NTP_SERVER_2);
    timeConfigured = true;
  }
  if (!otaStarted) {
    ArduinoOTA.setHostname(g.deviceId);
    ArduinoOTA.setPassword(OTA_PASS);
    ArduinoOTA.onStart([] {
      gCancel = true;  // nunca regravar com o rotor girando
      rotor::stop();
    });
    ArduinoOTA.begin();  // também sobe o mDNS: http://pf-xxxxxx.local
    MDNS.addService("http", "tcp", 80);
    otaStarted = true;
  }
}

void drainOutQueue() {
  OutMsg m;
  while (xQueueReceive(outQueue, &m, 0) == pdTRUE) {
    if (mqtt.connected()) {
      if (!mqtt.publish(topic(suffix(m.topic)).c_str(), m.payload->c_str(), m.retained))
        Serial.printf("[net] publish falhou (%u bytes)\n", (unsigned)m.payload->size());
    }
    delete m.payload;
  }
}
}  // namespace

void begin() {
  outQueue = xQueueCreate(24, sizeof(OutMsg));
  cacheMutex = xSemaphoreCreateMutex();
  dispatchMutex = xSemaphoreCreateMutex();
  WiFi.mode(WIFI_STA);
  uint8_t mac[6];
  WiFi.macAddress(mac);
  snprintf(g.deviceId, sizeof(g.deviceId), "pf-%02x%02x%02x", mac[3], mac[4], mac[5]);
  Serial.printf("[net] device_id %s\n", g.deviceId);
  tls.setCACert(CA_CERT);
  tls.setHandshakeTimeout(MQTT_TLS_HANDSHAKE_S);
  mqtt.setSocketTimeout(MQTT_SOCKET_TIMEOUT_S);
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setBufferSize(MQTT_BUFFER_SIZE);
  mqtt.setKeepAlive(30);
  mqtt.setCallback(onMessage);
}

void task(void*) {
  const char* ap = apName;
  snprintf(apName, sizeof(apName), "Alimentador-%s", g.deviceId + 3);
  // Portal com o visual do app (textos e estilo em include/wm_strings_pt.h). O título vira o cartão
  // "Código do alimentador" da página inicial, que o usuário digita no app para parear.
  wm.setCustomHeadElement(PF_PORTAL_HEADER);
  static char pairCode[48];
  snprintf(pairCode, sizeof(pairCode), "%s-%s", g.deviceId, PAIR_SECRET);
  wm.setTitle(pairCode);
  std::vector<const char*> menu = {"wifi"};
  wm.setMenu(menu);
  // Página de controle local também dentro do portal (mesmas rotas /controle e /api/*)
  wm.setWebServerCallback([] { localweb::addRoutes(*wm.server, false); });
  wm.setShowInfoUpdate(false);  // atualização só por OTA com senha
  wm.setShowInfoErase(false);
  // Varredura das redes em segundo plano assim que o portal abre (e de novo ao abrir a página
  // inicial, se estiver velha): o "Configurar Wi-Fi" abre na hora com a lista pronta, em vez de
  // travar ~3-4 s varrendo os 13 canais. Campos públicos do WiFiManager 2.0.17, sem setter.
  wm._preloadwifiscan = true;
  wm._asyncScan = true;
  wm._scancachetime = PORTAL_SCAN_CACHE_MS;
  wm.setConfigPortalBlocking(false);  // agenda e dosagem continuam sem rede
  wm.setConfigPortalTimeout(PORTAL_TIMEOUT_S);
  wm.setAPClientCheck(true);  // com celular conectado no Wi-Fi do alimentador, o portal não fecha sozinho
  wm.setConnectTimeout(WIFI_BOOT_CONNECT_S);
  wm.setConnectRetries(WIFI_BOOT_RETRIES);  // 3 × 8 s: a 1ª associação do ESP32 falha às vezes; a 2ª entra
  wm.autoConnect(ap, PORTAL_PASS);  // rede de configuração com senha (WPA2), impressa na etiqueta
  // Sem economia de energia no rádio: com ela, cada mensagem do broker espera o próximo beacon do roteador
  // (no ponto de acesso do celular isso virava segundos de atraso nos dois sentidos).
  WiFi.setSleep(false);

  for (;;) {
    wm.process();
    bool portalActive = wm.getConfigPortalActive();
    if (portalActive) {
      apReady = false;
    } else {
      ensureLocalAp();
      localweb::setEnabled(true);
    }
    if (wifiPortalRequested.exchange(false) && !portalActive) {
      Serial.println("[net] abrindo o portal (pedido pela página local)");
      openPortal();
    }
    if (portalRequested.exchange(false)) {
      Serial.println("[net] apagando Wi-Fi e abrindo portal");
      wm.resetSettings();
      ESP.restart();
    }
    if (WiFi.status() == WL_CONNECTED) {
      wifiDownSince = 0;
      wifiEverUp = true;
      onWifiUp();
      ArduinoOTA.handle();
      if (!mqtt.connected()) connectMqtt();
      mqtt.loop();
    } else if (!wm.getConfigPortalActive()) {
      // Sem Wi-Fi e sem portal (D26). Com rede salva, insiste nela: abrir o portal desliga a
      // tentativa de reconexão do WiFiManager, e o ponto de acesso do celular que voltou nunca
      // era encontrado. O portal só reabre depois de um bom tempo sem rede (ou BOOT 10 s).
      uint32_t now = millis();
      if (!wifiDownSince) wifiDownSince = now;
      bool saved = wm.getWiFiIsSaved();
      // Celular usando a página local: cada tentativa varre os canais e derruba o AP por ~2 s; tenta menos.
      bool apInUse = WiFi.softAPgetStationNum() > 0;
      if (saved && (int32_t)(now - nextWifiRetry) >= 0) {
        Serial.println("[net] Wi-Fi fora, tentando reconectar na rede salva");
        if (!(WiFi.getMode() & WIFI_MODE_STA)) WiFi.mode(LOCAL_AP_ALWAYS ? WIFI_AP_STA : WIFI_STA);
        WiFi.begin();
        nextWifiRetry = now + (apInUse ? WIFI_RETRY_AP_BUSY_MS : WIFI_RETRY_MS);
      }
      uint32_t waitPortal = !saved ? 0 : wifiEverUp ? WIFI_LOST_PORTAL_MS : WIFI_BOOT_PORTAL_MS;
      if (now - wifiDownSince >= waitPortal && !apInUse) {
        Serial.println("[net] sem Wi-Fi há tempo demais, abrindo o portal");
        openPortal();
      }
    }
    drainOutQueue();
    if (rebootAt && millis() > rebootAt) ESP.restart();
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

bool mqttConnected() { return mqtt.connected(); }

Info info() {
  Info i;
  i.wifi = WiFi.status() == WL_CONNECTED;
  if (i.wifi) {
    i.ssid = WiFi.SSID().c_str();
    i.ip = WiFi.localIP().toString().c_str();
    i.rssi = WiFi.RSSI();
  }
  i.mqtt = mqtt.connected();
  i.portal = wm.getConfigPortalActive();
  i.ap = apName;
  i.apClients = WiFi.softAPgetStationNum();
  return i;
}

std::string localCommand(const char* json, size_t len) {
  std::string reqId, out;
  dispatch(json, len, false, &reqId);
  if (reqId.empty()) return buildError("", "INVALID_ARGS", "Comando inválido");
  if (localResponse(reqId.c_str(), out)) return out;
  JsonDocument d;
  d["req_id"] = reqId;
  d["pending"] = true;
  serializeJson(d, out);
  return out;
}

bool localResponse(const char* reqId, std::string& out) {
  xSemaphoreTake(cacheMutex, portMAX_DELAY);
  bool done = reqCache.peek(reqId, out) == ReqCache::Lookup::Done;
  xSemaphoreGive(cacheMutex);
  return done;
}

void requestWifiPortal() { wifiPortalRequested = true; }
bool wifiConnected() { return WiFi.status() == WL_CONNECTED; }
int rssi() { return wifiConnected() ? WiFi.RSSI() : 0; }

void publish(Topic t, const std::string& payload, bool retained) {
  OutMsg m{t, retained, new std::string(payload)};
  if (xQueueSend(outQueue, &m, 0) != pdTRUE) delete m.payload;
}

void respond(const char* reqId, const std::string& payload) {
  xSemaphoreTake(cacheMutex, portMAX_DELAY);
  reqCache.complete(reqId, payload);
  xSemaphoreGive(cacheMutex);
  publish(Topic::Resp, payload);
}

void requestPortal() { portalRequested = true; }
}  // namespace net
