// Controle local pelo navegador (plano B sem internet/broker, specs/04-firmware.md §8.1).
// Página em http://192.168.4.1 (Wi-Fi "Alimentador-xxxxxx") ou no IP/pf-xxxxxx.local da rede em que o
// ESP32 estiver. Fala o mesmo contrato JSON do MQTT por HTTP: POST /api/cmd, GET /api/resp?id=, GET /api/status.
#pragma once
#include <WebServer.h>

namespace localweb {
void begin();                // cria a task do servidor (começa desligado)
void setEnabled(bool on);    // task de rede: liga quando o portal do WiFiManager não está aberto
void stopAndWait();          // libera a porta 80 e o DNS antes de abrir o portal
// Registra /controle e /api/* num servidor. `own` = servidor próprio (também "/", trocar Wi-Fi e
// redirecionamento cativo); false = servidor do portal do WiFiManager.
void addRoutes(WebServer& s, bool own);
}  // namespace localweb
