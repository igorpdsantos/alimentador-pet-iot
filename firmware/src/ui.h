// LED de status e botões do pedestal (specs/04-firmware.md §8).
#pragma once

namespace ui {
void begin();
void task(void*);
// Refeição recusada ou com erro (vasilha ausente, pilhas fracas, sem ração…): LED pisca muito rápido por 3 s,
// para quem apertou o botão saber que o alimentador ouviu mas não pôde servir.
void signalRefused();
}  // namespace ui
