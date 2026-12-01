// Wi-Fi (portal cativo), MQTT com TLS e OTA (specs/04-firmware.md §8, specs/05-protocolo-mqtt.md).
#pragma once
#include <string>

enum class Topic { Status, Config, Resp, Event };

namespace net {
void begin();
void task(void*);
bool mqttConnected();
bool wifiConnected();
int rssi();
// Enfileira uma publicação (qualquer task). Descarta se a fila estiver cheia ou sem conexão.
void publish(Topic t, const std::string& payload, bool retained = false);
// Resposta a um comando: também guarda no cache de req_id.
void respond(const char* reqId, const std::string& payload);
void requestPortal();  // BOOT 10 s: apaga a rede salva e reinicia no portal
void requestWifiPortal();  // página local: abre o portal sem apagar a rede salva

// ---- Para a página local (specs/04-firmware.md §8.1) ----
struct Info {
  bool wifi = false;
  std::string ssid, ip;
  int rssi = 0;
  bool mqtt = false;
  bool portal = false;
  std::string ap;
  int apClients = 0;
};
Info info();
// Executa um comando do contrato (JSON igual ao do MQTT). Devolve a resposta, se já saiu,
// ou {"req_id":…,"pending":true} para buscar depois com localResponse().
std::string localCommand(const char* json, size_t len);
bool localResponse(const char* reqId, std::string& out);
}  // namespace net
