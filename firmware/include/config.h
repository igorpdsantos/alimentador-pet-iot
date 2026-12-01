// Pinos, constantes e limites do hardware. Espelha specs/02-hardware.md §2 — mudou aqui, mude lá.
#pragma once

#define FW_VERSION "0.2.6"

// ---- Pinos (ESP32 DOIT DevKit V1) ----
#define PIN_SERVO 18        // servo 360° do rotor (PWM 50 Hz)
#define PIN_HX711_DOUT 16
#define PIN_HX711_SCK 4
#define PIN_BATTERY 34      // divisor 100k/27k, ADC1
#define PIN_MAINS 35        // divisor 100k/22k da fonte 12 V, ADC1
#define PIN_BUTTON 23       // "alimentar agora", INPUT_PULLUP para GND
#define PIN_LED 22          // via 220 Ω
#define PIN_BOOT 0          // 10 s pressionado: apaga Wi-Fi e abre o portal

// ---- Servo 360° ----
#define SERVO_MIN_US 1000
#define SERVO_MAX_US 2000
#define SERVO_FAST_DELTA_US 400   // avança/recua = neutro ± 400 µs (velocidade e força máximas; com 200 o rotor
                                  // carregado de ração levava 2–4 s por bolso)
#define SERVO_SLOW_DELTA_US 250   // lento perto da meta (com 100 o servo quase não girava sob carga)
#define ROTOR_FWD_SIGN 1          // -1 se o servo foi montado invertido
#define ROTOR_POCKET_MS 125       // giro de 1 bolso (60°) a ±400 µs, alinhado com a saída (medido com o grupo,
                                  // 01/12/2026). O servo perde ~50 ms arrancando: 2 bolsos = 2 giros, não 250 ms

// ---- Balança ----
#define SCALE_SAMPLES 10            // 10 leituras a 10 Hz
#define SCALE_STABLE_STDDEV_G 0.5
#define SCALE_STABLE_MIN_COUNTS 200 // piso: ruído próprio do HX711 (medido: desvio ~65 contagens na célula vazia)
#define SCALE_DEFAULT_COUNTS_PER_G 400  // célula de 5 kg antes da calibração
#define SCALE_ATTEMPTS 3
#define SCALE_LIVE_SAMPLES 3        // read_scale (leitura ao vivo do app): ~0,3 s, uma tentativa
#define SCALE_OVERLOAD_G 4500
#define SCALE_TIMEOUT_MS 300        // sem DOUT pronto nesse tempo = HX711 sem resposta
#define BOWL_MIN_G 20               // abaixo disso, "vasilha ausente" se a vasilha não foi tarada

// ---- Energia ----
#define MAINS_PRESENT_MV 1500       // > 1,5 V no GPIO35 = na tomada
#define BATTERY_ADC_SAMPLES 16
#define BATTERY_BLOCK_PCT 15        // nas pilhas: não serve abaixo disso (step-down pode não segurar 5 V)
#define BATTERY_QUIET_MS 2000       // não medir logo depois de mover o servo

// ---- Tempos ----
#define SCHEDULE_CHECK_MS 20000
#define BOWL_READ_MS 1000           // leitura da vasilha para o app (cada leitura leva ~1 s)
#define BOWL_DISPLAY_BAND_G 3       // o valor mostrado só muda se o peso sair ±3 g dele
#define BOWL_DISPLAY_CONFIRM 2      // ... por 2 leituras seguidas (ignora o pet esbarrando)
#define CONSUMPTION_PERIOD_S 900    // amostra de consumo a cada 15 min
#define STATUS_MAX_INTERVAL_MS 60000
#define STATUS_BATTERY_INTERVAL_MS 300000  // nas pilhas, no máximo a cada 5 min
#define PROGRESS_INTERVAL_MS 1000
#define BUTTON_REFILL_HOLD_MS 3000
#define BUTTON_DEBOUNCE_MS 40       // o botão só muda de estado depois de 40 ms estável (mola/mau contato)
#define BUTTON_LOCKOUT_MS 1500      // depois de um clique, ignora outro por 1,5 s (evita porção dupla)
#define LED_REFUSED_MS 3000         // refeição recusada: LED pisca muito rápido por 3 s
#define BOOT_RESET_HOLD_MS 10000
#define EMPTY_HOPPER_MAX_MS 300000
#define EXERCISE_HOUR 3             // "exercício" diário do rotor às 03:30
#define EXERCISE_MINUTE 30

// ---- Rede ----
#define NTP_SERVER_1 "a.st1.ntp.br"
#define NTP_SERVER_2 "pool.ntp.org"
#define MQTT_BUFFER_SIZE 8192
#define MQTT_MAX_PAYLOAD 7000       // margem para o tópico e o cabeçalho
#define MQTT_BACKOFF_MAX_MS 60000
#define PORTAL_TIMEOUT_S 120      // portal sem uso fecha e volta a tentar a rede salva
#define WIFI_BOOT_CONNECT_S 8      // no boot, cada tentativa na rede salva espera até 8 s...
#define WIFI_BOOT_RETRIES 3        // ... e tenta 3 vezes (a 1ª tentativa do ESP32 às vezes falha à toa)
#define WIFI_RETRY_MS 15000        // sem Wi-Fi: tenta a rede salva de novo a cada 15 s
#define WIFI_BOOT_PORTAL_MS 60000  // nunca conectou desde o boot: portal reabre após 1 min tentando
#define WIFI_LOST_PORTAL_MS 600000 // já conectou e caiu: só reabre o portal após 10 min sem rede
#define WIFI_RETRY_AP_BUSY_MS 60000 // com celulares no Wi-Fi do alimentador, tenta a rede salva só a cada 1 min
                                    // (cada tentativa varre os canais e derruba a página local por ~2 s)
#define MQTT_TLS_HANDSHAKE_S 12     // a biblioteca espera até 120 s por um TLS travado (rede do celular ruim)
#define MQTT_SOCKET_TIMEOUT_S 8
// ---- Controle local (plano B sem internet, specs/04-firmware.md §8.1) ----
#define LOCAL_AP_ALWAYS 1           // Wi-Fi próprio "Alimentador-xxxxxx" sempre no ar, com a página em 192.168.4.1
#define LOCAL_AP_MAX_CLIENTS 8      // celulares ao mesmo tempo no Wi-Fi do alimentador (máx. 10 no ESP32)
#define PORTAL_SCAN_CACHE_MS 20000  // lista de redes do portal vale 20 s; depois a página inicial varre de novo em 2º plano
#define TIME_VALID_AFTER 1700000000 // epoch: antes disso, NTP ainda não sincronizou

// ---- Histórico ----
#define HISTORY_FEEDS 200
#define HISTORY_CONSUMPTION 672     // 7 dias × 96 amostras
