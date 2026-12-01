// Valor da vasilha mostrado no app: fica parado numa média e só muda quando o peso sai dela
// (specs/04-firmware.md §4.5). Lógica pura, testada em test/test_bowl_filter.
#pragma once

struct BowlFilter {
  bool has = false;    // já há um valor mostrado
  double shown = 0;    // gramas mostradas
  double pendSum = 0;  // leituras fora da faixa ainda não confirmadas
  int pendN = 0;
};

// Esquece o valor mostrado: a próxima leitura é mostrada direto (depois de servir, calibrar, tirar a vasilha).
void bowlFilterReset(BowlFilter& f);
// Recebe uma leitura em gramas. Muda o valor mostrado só se `confirm` leituras seguidas, coerentes entre si,
// ficarem a `band` gramas ou mais dele; o novo valor é a média delas. Devolve true se o valor mostrado mudou.
bool bowlFilterUpdate(BowlFilter& f, double grams, double band, int confirm);
