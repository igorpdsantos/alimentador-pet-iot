#include "dispenser.h"
#include <math.h>

double feedTolerance(double target) { return fmax(3.0, 0.05 * target); }

uint16_t pulseMs(double missing, double flow) {
  if (flow < FLOW_MIN) flow = FLOW_MIN;
  if (flow > FLOW_MAX) flow = FLOW_MAX;
  double t = missing * 0.6 / flow;
  if (t < PULSE_MIN_MS) t = PULSE_MIN_MS;
  if (t > PULSE_MAX_MS) t = PULSE_MAX_MS;
  return (uint16_t)t;
}

double effectiveTarget(const FeedRequest& req) {
  double t = req.grams;
  if (req.mode == FeedMode::FillTo) t = req.grams - req.currentFoodG;
  if (req.maxBowlG > 0 && req.currentFoodG + t > req.maxBowlG) t = req.maxBowlG - req.currentFoodG;
  return t > 0 ? t : 0;
}

namespace {

// Aplica uma nova leitura: soma só ganhos positivos e marca pet comendo / leitura instável.
void account(FeedResult& r, const ScaleReading& now, double& last, double& delta) {
  delta = now.grams - last;
  if (delta < -INTERFERENCE_DROP_G) r.interference = true;
  if (delta > 0) r.servedG += delta;
  if (!now.stable) r.unstable = true;
  last = now.grams;
}

}  // namespace

FeedResult runFeed(const FeedRequest& req, DispenserIO& io) {
  FeedResult r{};
  r.flowGPerMs = req.flowGPerMs < FLOW_MIN ? 0.01 : fmin(req.flowGPerMs, FLOW_MAX);
  uint32_t start = io.nowMs();
  uint32_t maxMs = req.maxDurationMs ? req.maxDurationMs : FEED_MAX_MS;
  const uint16_t pocketMs = req.pocketMs ? req.pocketMs : POCKET_MS_DEFAULT;
  r.targetG = effectiveTarget(req);

  // PRECHECK
  if (!req.scaleOk) { r.status = FeedStatus::ScaleError; return r; }
  if (!req.powerOk) { r.status = FeedStatus::LowBattery; return r; }
  if (req.requireBowl && !req.bowlPresent) { r.status = FeedStatus::BowlMissing; return r; }
  if (r.targetG < MIN_SERVE_G) { r.status = FeedStatus::SkippedFull; return r; }

  // DESTRAVA: solta grãos assentados
  io.rotor(RotorDir::Reverse, false, LOOSEN_MS);
  io.rotor(RotorDir::Forward, false, LOOSEN_MS);

  // BASELINE
  ScaleReading base = io.readStable();
  if (!base.ok) { r.status = FeedStatus::ScaleError; r.durationMs = io.nowMs() - start; return r; }
  if (!base.stable) r.unstable = true;
  double last = base.grams;

  double tol = feedTolerance(r.targetG);
  int dry = 0;         // bolsos seguidos que chegaram à saída sem soltar ração
  uint8_t misses = 0;  // pesagens seguidas sem ganho (o próximo giro leva um bolso a mais)
  r.status = FeedStatus::Ok;

  for (;;) {
    if (io.cancelRequested()) { r.status = FeedStatus::Canceled; break; }
    if (io.nowMs() - start > maxMs) { r.status = FeedStatus::Timeout; break; }
    double missing = r.targetG - r.servedG;
    if (missing <= tol * STOP_FRACTION) break;

    // SACODE → GIRA 1 BOLSO (n vezes) → ASSENTA → PESA. Medido (01/12/2026): só girando para frente a ração não entra
    // nos bolsos e eles passam vazios pela saída; o vai e volta antes de cada bolso faz ela descer. Bolsos inteiros
    // de 125 ms (toque menor solta 1 grão ou nada); n giros separados porque o servo perde ~50 ms arrancando.
    double gPerPocket = fmax(POCKET_G_FLOOR, r.flowGPerMs * pocketMs);
    int n = (int)(missing / (2 * gPerPocket));
    if (n < 1) n = 1;
    n += misses;
    if (n > MAX_POCKETS_PER_PULSE) n = MAX_POCKETS_PER_PULSE;
    for (int k = 0; k < n; k++) {
      io.rotor(RotorDir::Reverse, false, AGITATE_MS);
      io.rotor(RotorDir::Forward, false, AGITATE_MS);
      io.rotor(RotorDir::Forward, false, pocketMs);
    }
    r.pulses++;
    // Pesagem rápida primeiro: se nada caiu, nem espera a pesagem completa (gira o próximo bolso na hora).
    io.waitMs(QUICK_SETTLE_MS);
    ScaleReading quick = io.readQuick();
    if (!quick.ok) { r.status = FeedStatus::ScaleError; break; }
    ScaleReading now = quick;
    double qd = quick.grams - last;
    if (qd >= NO_GAIN_G || qd <= -INTERFERENCE_DROP_G) {  // caiu ração (ou pet comendo): pesagem completa, que é a que conta
      io.waitMs(SETTLE_MS - QUICK_SETTLE_MS);
      now = io.readStable();
      if (!now.ok) { r.status = FeedStatus::ScaleError; break; }
    } else {
      now.grams = last;  // leitura rápida é ruidosa: sem ganho, não mexe na conta (nem marca "pet comendo")
    }
    double delta;
    account(r, now, last, delta);
    io.progress(r.servedG);

    if (delta >= NO_GAIN_G) {
      dry = 0;
      misses = 0;
      double f = (1 - FLOW_ALPHA) * r.flowGPerMs + FLOW_ALPHA * (delta / (n * pocketMs));
      r.flowGPerMs = fmin(FLOW_MAX, fmax(FLOW_MIN, f));
      continue;
    }
    // Sem ganho: só desiste depois de 2 voltas inteiras secas (pedido do grupo: bolsos vazios antes da ração
    // descer não são "vazio"). A cada volta seca, um destravar mais forte que volta ao mesmo ponto.
    int before = dry;
    dry += n;
    misses++;
    if (dry >= DRY_POCKETS_NO_FLOW) { r.status = FeedStatus::NoFlow; break; }
    if (dry / DRY_POCKETS_UNJAM > before / DRY_POCKETS_UNJAM) {
      r.unjamTries++;
      io.rotor(RotorDir::Reverse, false, UNJAM_REVERSE_MS);
      io.rotor(RotorDir::Forward, false, UNJAM_REVERSE_MS);
    }
  }

  // DONE / ERROR: pesa o final (sem recuo de alívio: ele desalinhava o bolso da próxima refeição)
  if (r.status != FeedStatus::ScaleError) {
    io.waitMs(SETTLE_MS);
    ScaleReading fin = io.readStable();
    if (fin.ok) {
      double delta;
      account(r, fin, last, delta);
    }
  }
  if (r.status == FeedStatus::Ok && r.servedG < r.targetG - tol) r.status = FeedStatus::Partial;
  r.durationMs = io.nowMs() - start;
  return r;
}
