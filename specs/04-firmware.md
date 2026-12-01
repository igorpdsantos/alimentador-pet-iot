# 04 — Firmware (ESP32)

## 1. Stack

| Item | Escolha |
|---|---|
| Build | PlatformIO, `platform = espressif32`, `board = esp32doit-devkit-v1`, `framework = arduino` |
| Servo | `madhephaestus/ESP32Servo` (`writeMicroseconds` para o servo 360°) |
| Balança | `bogde/HX711` |
| JSON | `bblanchon/ArduinoJson` v7 |
| MQTT | `knolleary/PubSubClient` sobre `WiFiClientSecure` (TLS, porta 8883); buffer 8192 B (páginas do histórico). Publica sempre com QoS 0 (limite da biblioteca); assina `cmd` com QoS 1 |
| Wi-Fi | `tzapu/WiFiManager` (portal cativo "Alimentador-XXXXXX", **com senha** `PORTAL_PASS`, D21). Lista de redes varrida em 2º plano ao abrir o portal (`_preloadwifiscan`/`_asyncScan`, cache `PORTAL_SCAN_CACHE_MS` 20 s) para o "Configurar Wi-Fi" abrir na hora; aceita ponto de acesso de celular em 2,4 GHz (D25). **Queda de Wi-Fi com rede salva não abre o portal**: tenta a rede salva a cada 15 s (`WIFI_RETRY_MS`); o portal só reabre após 10 min sem rede se já conectou (`WIFI_LOST_PORTAL_MS`) ou após 1 min se nunca conectou desde o boot (`WIFI_BOOT_PORTAL_MS`), e fecha sozinho após 120 s sem uso (D26) |
| Hora | `configTzTime("<-03>3", "a.st1.ntp.br", "pool.ntp.org")` |
| Persistência | `Preferences` (NVS) para config/calibração; `LittleFS` para histórico |

## 2. Estrutura de pastas

```
firmware/
  platformio.ini          envs esp32 (placa) e native (testes no PC)
  include/
    config.h              ← pinos, constantes, limites (espelha 02-hardware §2)
    ca_cert.h             ← DigiCert Global Root G2 + Global Root CA (EMQX Cloud), até 2038/2031
    wm_strings_pt.h       ← portal WiFiManager em pt-BR com o tema do app (build flag WM_STRINGS_FILE)
    secrets.example.h     ← modelo; secrets.h fica no .gitignore
  lib/core/src/           ← LÓGICA PURA, sem Arduino: compila no ESP32 e no PC
    dispenser.{h,cpp}     ← máquina de estados da dosagem (§4)
    battery_curve.{h,cpp} ← tensão → %, nível, calibração (§5)
    schedule.{h,cpp}      ← agenda e disparo (§6)
    hopper.{h,cpp}        ← nível estimado do reservatório (§4.6)
    history_ring.h        ← buffer circular sobre armazenamento abstrato (§7)
    protocol.{h,cpp}      ← parse/validação de comandos e montagem de mensagens (05-protocolo)
    req_cache.{h,cpp}     ← idempotência por req_id
    alerts, stats, types
  src/                    ← hardware e tasks
    main.cpp              ← rotor parado primeiro; carrega NVS; cria as tasks
    rotor, scale, power   ← servo 360°, HX711, ADC da bateria/fonte
    storage               ← NVS (Preferences)
    history               ← LittleFS (/feeds.bin, /consumption.bin)
    net                   ← Wi-Fi (portal não bloqueante), MQTT/TLS, OTA
    control, monitor, ui  ← tasks (§3)
    state                 ← estado compartilhado + mutex
  test/                   ← testes nativos (Unity) da lib/core, com tools/protocol-fixtures
```

**Lógica pura separada do hardware** (D20): tudo em `lib/core` recebe leituras e tempo por parâmetro ou interface
(`DispenserIO`, `RecordStore`) e é testado no PC com `pio test -e native`.

## 3. Tasks (FreeRTOS)

| Task | Prioridade | Função |
|---|---|---|
| `net` | 1 | Wi-Fi, MQTT, OTA; publica a fila de saída; valida comandos e responde os que não mexem no hardware (ping, agenda, ajustes, histórico, refill, cancel); os demais vão para a fila de `control` (`BUSY` se houver dosagem) |
| `control` | 2 | Única dona do rotor e da balança: comandos de hardware, agenda (a cada 20 s), peso da vasilha (60 s), amostra de consumo (15 min), exercício diário; uma dosagem por vez |
| `monitor` | 1 | A cada 1 s: fonte presente; a cada 60 s: bateria; calcula alertas (evento a cada alerta novo) e publica `status` quando muda |
| `ui` | 1 | LED de status, botão do pedestal (clique / 3 s) e BOOT 10 s |

Regras: nenhuma task bloqueia > 100 ms sem `vTaskDelay`; servo e HX711 só são acessados pela task `control`
(monitor pede leitura via fila/mutex); watchdog de task habilitado.

## 4. Dosagem por peso (malha fechada) — rotor + servo 360°

O rotor tem 6 bolsos (~23 mL ≈ 11 g cada). Girar o rotor leva bolsos até a saída; a balança diz quanto
caiu. O servo 360° só controla **sentido e velocidade** (sem posição) — o "sensor" do mecanismo é a balança.

### 4.1 Máquina de estados

```
IDLE → PRECHECK → DESTRAVA → BASELINE → GIRA → ASSENTA → PESA ─┬─► DONE
                                           ▲                      ├─► GIRA (falta ração)
                                           └──── RECUA ◄──────────┤ (sem ganho 2×)
                                                                  └─► ERROR
```

| Estado | Ação | Saída |
|---|---|---|
| PRECHECK | balança calibrada (senão `resp` `NOT_CALIBRATED`, sem refeição), energia ok (na tomada, ou pilhas > 15 %), HX711 pronto, vasilha presente, sem dosagem em andamento | falha → ERROR (`LOW_BATTERY`, `SCALE_ERROR`, `BOWL_MISSING`, `BUSY`) |
| DESTRAVA | recua 250 ms e avança 250 ms (solta grãos assentados) | — |
| BASELINE | peso estável `W0` (§4.4) | — |
| GIRA | servo avança por `t_giro` ms e para (1500 µs) | — |
| ASSENTA | espera 500 ms | — |
| PESA | `servido` = soma dos ganhos positivos; `falta = meta − servido` | `falta ≤ 0,4 × tolerância` → DONE (parar antes dava dose sempre abaixo da meta) |
| SECO | Bolso que chega vazio à saída. **Só é `NO_FLOW` depois de 12 bolsos seguidos (2 voltas) sem cair nada** (pedido do grupo, 01/12/2026: bolsos vazios antes da ração descer não são "vazio"). Cada pesagem sem ganho soma 1 bolso ao próximo giro (até 3); a cada volta seca, destravar forte (recua 600 ms + avança 600 ms, volta ao ponto) | 12 bolsos |
| DONE / ERROR | para o servo, recua 150 ms (alivia as pás), pesa final, grava histórico, publica evento | → IDLE |

### 4.2 Tempo de giro

- `vazao` (g/ms de giro) aprendida por média móvel (α = 0,3), salva em NVS; inicial 0,01 g/ms (ajustar em T-VAZ).
- **Sem pausa à toa** (pedido do grupo, 01/12/2026): depois de cada bolso, 200 ms e uma pesagem rápida (3 leituras,
  ~0,3 s). Nada caiu → gira o próximo bolso na hora. Só quando cai ração (ou a vasilha perde > 5 g: pet comendo) faz a
  pesagem completa (10 leituras), que é a que conta para a meta.
- **Sacode antes de cada bolso** (01/12/2026): recua 300 ms + avança 300 ms (volta ao mesmo ponto) e só então gira o
  bolso. Medido: girando só para frente os bolsos passavam vazios (4 voltas soltaram 16 g); com o vai e volta, 7 e 13,5 g
  por bolso. Sem recuo de alívio no fim (desalinhava o bolso da refeição seguinte).
- **Giro em bolsos inteiros** (01/12/2026): 1 bolso = **125 ms** a ±400 µs (`ROTOR_POCKET_MS`), medido com o grupo
  alinhando o bolso com a saída. O servo perde ~50 ms arrancando, então n bolsos = **n giros de 125 ms seguidos**, não
  um giro de n × 125 ms. Por pulso: `n = falta / (2 × g_por_bolso)`, entre 1 e 3, com `g_por_bolso = max(6 g, vazão
  aprendida × 125 ms)`; cada giro sem ganho soma 1 bolso no próximo. Sem velocidade lenta: toques menores que um bolso
  soltavam 1 grão ou nada e deixavam o rotor parado entre bolsos. Sem sensor de posição, o alinhamento varia um pouco de
  giro a giro; a balança fecha a conta.
- `tolerancia = max(3 g, 5 % da meta)`. Limites: dosagem ≤ 90 s; giro contínuo ≤ 2 s.
- "Sem ganho": < 0,5 g depois de um giro.

### 4.3 Servo 360° e anti-travamento

- `SERVO_PARADO` (≈ 1500 µs) calibrável (`servo_trim`): servos contínuos "andam" devagar se o neutro
  estiver errado. `SERVO_AVANCA` e `SERVO_RECUA` = neutro ± 400 µs (velocidade e força máximas); lento = neutro ± 250 µs.
- Desligar o PWM (`detach`) parado → zero consumo e zero "zumbido".
- Travamento sem encoder: detectado por **ausência de ganho de peso**. Sequência: recua 600 ms →
  avança; repete até 4×. O **chapéu** (mecânica §3.1) tira boa parte do peso de cima do rotor e o chanfro do escudo levanta o grão, então um grão
  prensado no escudo passa na maioria das vezes sem chegar a travar.
- `NO_FLOW` significa "reservatório vazio **ou** travado" (sem sensor de nível); a mensagem do app sugere
  olhar o reservatório.
- Periodicamente (1×/dia, sem refeição em andamento): "exercício" de 1 volta para frente e trás, para
  a ração não compactar parada.

### 4.4 Leitura estável

- 10 leituras a 10 Hz; estável se desvio-padrão < 0,5 g, com piso de 200 contagens (ruído próprio do HX711,
  medido ~65 contagens na célula vazia — sem o piso, um fator de calibração baixo deixaria tudo "instável").
  Até 3 tentativas; senão, usa a mediana e marca
  `unstable = true` no registro (pet mexendo na vasilha).
- `read_scale` (leitura ao vivo da calibração) usa 3 leituras e 1 tentativa (~0,3 s); tara e calibração
  continuam com as 10 leituras.
- Se durante a dosagem o peso **cair** > 5 g entre medições → pet comendo: marca `interference = true`
  e continua (o servido é calculado pela soma dos ganhos positivos).

### 4.5 Peso da vasilha no status

- A vasilha é lida a cada ~2 s (`BOWL_READ_MS` + ~1 s de leitura); pausa enquanto o app usa `read_scale`.
- O `food_g` do status fica parado num valor e só muda quando **2 leituras seguidas**, coerentes entre si,
  saem **±3 g** dele; o novo valor é a média delas (`lib/core/bowl_filter`). Ruído e o pet esbarrando não mexem
  no número; o status só é publicado quando o valor muda.
- Depois de servir e de calibrar, a próxima leitura é mostrada direto. A dosagem e o modo `fill_to` usam a
  leitura real, não a filtrada.

### 4.6 Modos

- `add` (padrão): serve `grams` a mais.
- `fill_to` (RF11): serve `max(0, grams − ração_atual)`; se já houver ração suficiente, status `SKIPPED_FULL`.
- Nos dois modos a meta é cortada para não passar de `max_bowl_g` na vasilha; meta < 3 g → `SKIPPED_FULL`.

## 4.6 Nível do reservatório (sem sensor extra)

- `restante_g = carga_g − Σ servido_g` desde o último `refill`. Cada `served_g` vem da balança (exato).
- `carga_g`: `refill` com `full=true` usa `capacidade_g`; com `grams` usa o valor informado (somado ao restante).
  Se a última refeição deu `NO_FLOW`/vazio (desde o boot), ou se somar passaria da capacidade (a estimativa estava
  alta demais), `grams` **começa do zero**: o tubo estava ~vazio.
- `NO_FLOW` sem ser "vazio de verdade" (travamento) baixa o restante para no máximo 15 % da capacidade: se não saiu
  ração, a estimativa não pode seguir alta (01/12/2026: tubo vazio seguia em 100 % e "coloquei 100 g" dava 800 g).
- `capacidade_g` é **aprendida**: quando uma refeição termina em `NO_FLOW` depois de um refill cheio,
  `capacidade_g = Σ servido desde o refill` (média móvel com a anterior). Valor inicial 800 g.
- `dias_restantes = restante_g / média diária servida (7 dias)`.
- Alertas: `HOPPER_LOW` (≤ 20 %), `HOPPER_EMPTY` (`NO_FLOW` com restante ≤ 15 % da capacidade).
- Botão do pedestal segurado 3 s = `refill full`. Persistir em NVS a cada refeição.

## 5. Energia e bateria

- Fonte presente: `analogReadMilliVolts(35)` > 1500 mV. Ao mudar de estado → evento `alert` `ON_BATTERY`
  (faltou energia) / `MAINS_RESTORED`; `status.power.source` = `mains` | `battery`.
- Em `battery`: publica status no máximo a cada 5 min, bloqueia dosagem se ≤ 5 %, continua cumprindo a agenda.

- `analogReadMilliVolts(34)`, atenuação 11 dB, 16 amostras, descarta mín/máx, média.
- `V_pack = mV / 1000 / 0,2126 × fator_calibracao`. Pack < 3 V → `battery.installed = false`.
- `%` pela tabela de 02-hardware §3.3, por célula (`V_pack / 6`); filtros de 02-hardware §3.3.
- Não medir nos 2 s após mover o servo.

## 6. Agenda

- Até 8 refeições `{id, time "HH:MM", grams, days[0..6], enabled, mode}` em NVS. Dias: 0 = domingo … 6 = sábado.
- Checa a cada 20 s: refeição dispara se `hora == time`, dia ativo e **não servida hoje** (marca `last_served_date` por id **antes** de servir: um reset no meio não serve de novo, T-RST).
- Sem hora válida (NTP nunca sincronizou desde o boot) → não dispara agenda e publica alerta `NO_TIME`.
- Refeição perdida (dispositivo desligado no horário) **não** é servida depois — evita refeição dupla.

## 7. Histórico

- LittleFS, arquivo em buffer circular de **200 refeições** + **672 amostras de consumo** (7 dias × 96/dia).
- Cada registro tem `seq` crescente (uint32, persistido). O app pede `history` com `since_seq`.
- Registro de refeição: ver 05-protocolo §5 `feed_result`.

## 8. Conectividade

- `device_id = "pf-" + 6 últimos hex do MAC` (ex.: `pf-a1b2c3`).
- Last Will: `status/online` = `false` (retained). Ao conectar: `true` (retained).
- Reconexão com backoff 1 s → 60 s. Dosagem e agenda **não dependem** de rede.
- Wi-Fi **sem** modem sleep (`WiFi.setSleep(false)`, D28): com sleep, cada mensagem do broker esperava o beacon do
  roteador e, no ponto de acesso do celular, isso virava segundos de atraso. No boot: 3 tentativas de 8 s na rede salva
  antes de abrir o portal. TLS do MQTT com handshake de no máximo 12 s (a biblioteca esperava até 120 s, travando a task).
- Botão (GPIO 23), com debounce de 40 ms: clique → serve porção padrão (`button_grams`, 20 g); clique **durante** uma
  refeição → para a refeição; outro clique em menos de 1,5 s é ignorado e só um clique fica na fila (nada de porção
  dupla). Segurar 3 s → reabasteci. BOOT 10 s → apaga Wi-Fi e abre portal.
- LED (GPIO 22): aceso = ok; piscando lento = sem Wi-Fi; médio = servindo; rápido = erro (`NO_FLOW`, bateria);
  **muito rápido por 3 s = refeição recusada** (vasilha ausente, pilhas fracas, balança sem calibrar…). Antes a recusa
  era silenciosa e parecia que o botão não funcionava.

### 8.1 Controle local (plano B sem internet, D27)

- O ESP32 mantém **sempre** o próprio Wi-Fi `Alimentador-xxxxxx` (mesma senha da etiqueta, `PORTAL_PASS`, até 8
  celulares), além de entrar na rede salva (modo AP+STA). Quem conecta nele cai numa rede cativa que abre a página de
  controle (`http://192.168.4.1`). Na rede salva a mesma página fica em `http://<ip>` e `http://pf-xxxxxx.local`.
- A página (`src/local_web.cpp`, sem nada externo) mostra a vasilha, a refeição em andamento/última, alertas e conexão;
  serve por peso, para, lê/zera/calibra a balança, tara a vasilha, gira o rotor direto (sem balança) e abre o portal para
  trocar de rede sem apagar a salva.
- Fala o **mesmo JSON do contrato** (05-protocolo) por HTTP: `POST /api/cmd` (corpo = comando) → resposta ou
  `{"req_id","pending":true}`; `GET /api/resp?id=` busca a resposta no cache de req_id; `GET /api/status` (formato próprio
  da página, não faz parte do contrato). Só os comandos `ping, feed, cancel_feed, read_scale, tare_platform, calibrate,
  tare_bowl, rotor_test, unjam, refill`; o resto responde "Use o app". Eventos e respostas também saem no MQTT, então o
  app vê as refeições feitas pela página.
- Com o portal do WiFiManager aberto, ele assume a porta 80 e o DNS; a página continua em `/controle` e `/api/*` dele.
  Com celular conectado no AP: o portal não abre/fecha sozinho e a rede salva é tentada só a cada 1 min (cada tentativa
  varre os canais e derruba o AP por ~2 s).
- Custo: sem modem sleep e com o AP no ar, o consumo sobe; nas pilhas a autonomia cai. Para desligar o AP fixo,
  `LOCAL_AP_ALWAYS 0` em `config.h`.
- **OTA** (`ArduinoOTA`, senha `OTA_PASS`): depois de montado, não é preciso abrir o tubo para regravar. Ao iniciar o OTA o rotor para e a dosagem é cancelada.

## 9. Configuração de credenciais

`include/secrets.h` (fora do git):

```cpp
#define MQTT_HOST "xxxxxxxx.ala.us-east-1.emqxsl.com"
#define MQTT_PORT 8883
#define PAIR_SECRET "..."   // 8 a 32 letras minúsculas/números; não compila fora disso (D24)
#define OTA_PASS  "..."
#define PORTAL_PASS "..."   // 8 a 63 caracteres; não compila fora disso. Vai na etiqueta do alimentador
```

O ESP32 entra no broker com usuário = `device_id` e senha = `PAIR_SECRET`. O código de pareamento
`pf-xxxxxx-PAIR_SECRET` aparece no portal de configuração e na etiqueta (`tools/etiqueta/gerar_etiqueta.py`).

Certificado raiz do broker (DigiCert Global Root G2 + Global Root CA, para o EMQX Cloud) em `include/ca_cert.h`.
