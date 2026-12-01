#include "ui.h"
#include <Arduino.h>
#include <atomic>
#include "config.h"
#include "control.h"
#include "monitor.h"
#include "net.h"
#include "state.h"

namespace ui {
namespace {
std::atomic<uint32_t> refusedAt{0};
}

void begin() {
  pinMode(PIN_LED, OUTPUT);
  pinMode(PIN_BUTTON, INPUT_PULLUP);
  pinMode(PIN_BOOT, INPUT_PULLUP);
}

void signalRefused() { refusedAt = millis() | 1; }

void task(void*) {
  // Botão com debounce: o estado "estável" só muda depois de BUTTON_DEBOUNCE_MS sem oscilar.
  bool rawLast = false, stable = false;
  uint32_t rawSince = 0, pressedAt = 0, lastClick = 0, bootDown = 0;
  bool refillSent = false;
  for (;;) {
    uint32_t ms = millis();

    // LED: recusou = muito rápido (3 s); servindo = médio; erro = rápido; sem Wi-Fi = lento; aceso = ok
    bool on;
    uint32_t ref = refusedAt;
    if (ref && ms - ref < LED_REFUSED_MS) on = (ms / 60) % 2;
    else if (gFeeding) on = (ms / 250) % 2;
    else if (monitor::hasError()) on = (ms / 125) % 2;
    else if (!net::wifiConnected()) on = (ms / 500) % 2;
    else on = true;
    digitalWrite(PIN_LED, on);

    bool raw = digitalRead(PIN_BUTTON) == LOW;
    if (raw != rawLast) {
      rawLast = raw;
      rawSince = ms;
    }
    bool wasStable = stable;
    if (ms - rawSince >= BUTTON_DEBOUNCE_MS) stable = raw;

    // Botão do pedestal: clique = porção padrão (ou PARA a refeição em andamento); segurar 3 s = reabasteci
    if (stable && !wasStable) {
      pressedAt = ms;
      refillSent = false;
    } else if (stable && !refillSent && ms - pressedAt > BUTTON_REFILL_HOLD_MS) {
      refillSent = true;
      Serial.println("[ui] reabasteci (botão segurado)");
      control::buttonRefill();
    } else if (!stable && wasStable && !refillSent) {
      if (gFeeding) {
        Serial.println("[ui] botão durante a refeição: parar");
        gCancel = true;
      } else if (ms - lastClick > BUTTON_LOCKOUT_MS) {
        lastClick = ms;
        Serial.println("[ui] alimentar agora (botão)");
        control::buttonFeed();
      } else {
        Serial.println("[ui] clique repetido ignorado");
      }
    }

    // BOOT 10 s: apaga o Wi-Fi e abre o portal
    if (digitalRead(PIN_BOOT) == LOW) {
      if (!bootDown) bootDown = ms;
      else if (ms - bootDown > BOOT_RESET_HOLD_MS) net::requestPortal();
    } else {
      bootDown = 0;
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}
}  // namespace ui
