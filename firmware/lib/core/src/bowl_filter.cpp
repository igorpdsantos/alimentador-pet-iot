#include "bowl_filter.h"
#include <math.h>

void bowlFilterReset(BowlFilter& f) { f = BowlFilter{}; }

bool bowlFilterUpdate(BowlFilter& f, double grams, double band, int confirm) {
  if (!f.has) {
    f.has = true;
    f.shown = grams;
    f.pendSum = 0;
    f.pendN = 0;
    return true;
  }
  if (fabs(grams - f.shown) < band) {  // dentro da média: ruído, não mexe
    f.pendSum = 0;
    f.pendN = 0;
    return false;
  }
  // Fora da faixa: acumula, mas recomeça se esta leitura não bate com as pendentes (pet mexendo).
  if (f.pendN > 0 && fabs(grams - f.pendSum / f.pendN) >= band) {
    f.pendSum = 0;
    f.pendN = 0;
  }
  f.pendSum += grams;
  f.pendN++;
  if (f.pendN < confirm) return false;
  f.shown = f.pendSum / f.pendN;
  f.pendSum = 0;
  f.pendN = 0;
  return true;
}
