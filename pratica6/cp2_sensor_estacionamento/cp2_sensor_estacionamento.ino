/*
 * SEL0337 - Projetos em Sistemas Embarcados
 * Prática 6 - Checkpoint 2: Processamento multitarefa e multinúcleo com FreeRTOS na ESP32
 *
 * Aplicação: sensor de estacionamento (assistente de ré) com compensação de temperatura.
 *
 *  - Task "Proximidade" (prioridade ALTA = 3, núcleo 1 / APP_CPU, período 60 ms):
 *      dispara o HC-SR04, mede o eco por INTERRUPÇÃO + NOTIFICAÇÃO de task, corrige a
 *      velocidade do som pela temperatura, classifica a zona e aciona LED RGB e buzzer.
 *      Publica cada medida numa FILA de 1 posição (mailbox, xQueueOverwrite).
 *  - Task "Monitor" (prioridade BAIXA = 1, núcleo 0 / PRO_CPU, a cada 500 ms ou ao apertar o botão):
 *      lê o BME280, escreve temperatura/umidade/pressão numa estrutura protegida por MUTEX,
 *      lê a última medida da fila, atualiza o OLED e o monitor serial, trata o botão
 *      (notificação vinda da ISR) e coloca a task de proximidade em standby
 *      (vTaskSuspend / vTaskResume pelo handle).
 *  - SOFTWARE TIMER "heartbeat": pisca o LED da placa (GPIO 2) sem precisar de uma task.
 *
 * Placa: ESP32 DevKit V1 (Xtensa LX6 dual-core). Framework Arduino (core 2.x ou 3.x).
 * Bibliotecas (Gerenciador de Bibliotecas da Arduino IDE):
 *   Adafruit BME280 Library, Adafruit Unified Sensor, Adafruit SSD1306, Adafruit GFX Library.
 */

/* ------------------------------------------------------------------ */
/* Bibliotecas                                                          */
/* ------------------------------------------------------------------ */
#include <Arduino.h>              // framework Arduino para ESP32
#include <Wire.h>                 // barramento I2C (OLED + BME280)
#include <Adafruit_GFX.h>         // primitivas gráficas do display
#include <Adafruit_SSD1306.h>     // driver do OLED SSD1306
#include <Adafruit_BME280.h>      // driver do BME280
#include "esp_timer.h"            // esp_timer_get_time(): relógio de 1 us para medir tempos

#include "freertos/FreeRTOS.h"    // kernel do FreeRTOS
#include "freertos/task.h"        // criação e controle de tasks, notificações
#include "freertos/queue.h"       // filas
#include "freertos/semphr.h"      // semáforos e mutex
#include "freertos/timers.h"      // software timers

/* ------------------------------------------------------------------ */
/* Mapeamento de pinos (ESP32 DevKit V1)                               */
/* ------------------------------------------------------------------ */
#define PINO_TRIG        5    // HC-SR04 TRIG (saída)
#define PINO_ECHO        18   // HC-SR04 ECHO (entrada, via divisor 1k/2k: 5 V -> 3,3 V)
#define PINO_BUZZER      25   // buzzer
#define PINO_LED_R       27   // LED RGB - vermelho
#define PINO_LED_G       26   // LED RGB - verde
#define PINO_LED_B       14   // LED RGB - azul
#define PINO_BOTAO       4    // botão para o GND (pull-up interno)
#define PINO_LED_VIDA    2    // LED azul da placa (heartbeat)
#define PINO_SDA         21   // I2C SDA
#define PINO_SCL         22   // I2C SCL

/* ------------------------------------------------------------------ */
/* Opções de hardware                                                   */
/* ------------------------------------------------------------------ */
#define LED_RGB_ANODO_COMUM  0   // 1 se o LED RGB for de ânodo comum (comum no 3V3)
#define BUZZER_PASSIVO       1   // 1 = buzzer passivo (tom gerado por PWM); 0 = buzzer ativo (liga/desliga)
#define FREQ_BIPE_HZ         2000
#define CANAL_LEDC_BUZZER    0   // usado só no core Arduino 2.x
#define ENDERECO_OLED        0x3C

/* ------------------------------------------------------------------ */
/* Parâmetros de tempo real                                             */
/* ------------------------------------------------------------------ */
#define PERIODO_PROX_MS      60    // período (= deadline) da task de proximidade
#define TIMEOUT_ECO_MS       30    // eco de 4 m leva ~23,5 ms; acima disso: "sem obstáculo"
#define PERIODO_MONITOR_MS   500   // período da task de monitoramento
#define DEBOUNCE_MS          250   // debounce do botão (feito na ISR)
#define HEARTBEAT_ATIVO_MS   500   // pisca do LED da placa com o sistema ativo
#define HEARTBEAT_STANDBY_MS 1500  // pisca lento em standby

#define PRIORIDADE_PROX      3     // alta: deadline curto e consequência grave (colisão)
#define PRIORIDADE_MONITOR   1     // baixa: atraso no display não causa dano
#define NUCLEO_PROX          1     // APP_CPU: livre da pilha Wi-Fi/BT
#define NUCLEO_MONITOR       0     // PRO_CPU
#define PILHA_PROX           4096  // bytes (na ESP-IDF a pilha é dada em BYTES, não em palavras)
#define PILHA_MONITOR        6144  // bytes (snprintf com float + biblioteca gráfica)

/* Limiares das zonas (cm) */
#define LIMIAR_LIVRE_CM      100.0f
#define LIMIAR_PERIGO_CM     40.0f
#define LIMIAR_CRITICO_CM    15.0f

/* ------------------------------------------------------------------ */
/* Tipos de dados compartilhados                                        */
/* ------------------------------------------------------------------ */
typedef enum { ZONA_LIVRE = 0, ZONA_ATENCAO, ZONA_PERIGO, ZONA_CRITICO } Zona_t;
static const char *NOME_ZONA[] = { "LIVRE", "ATENCAO", "PERIGO", "CRITICO" };

/* Dados do ambiente: escritos pela Monitor, lidos pela Proximidade -> protegidos por MUTEX */
typedef struct {
  float temperatura_C;
  float umidade_pct;
  float pressao_hPa;
  bool  sensorOk;
} Ambiente_t;

/* Uma medida da task de proximidade: enviada à Monitor pela FILA (mailbox) */
typedef struct {
  float      distancia_cm;     // NAN = sem eco (nada até ~4 m)
  Zona_t     zona;
  float      temperaturaUsada_C;
  float      velSom_ms;
  uint32_t   resposta_us;      // tempo de resposta do último ciclo (despertar -> fim)
  uint32_t   respostaMax_us;
  uint32_t   jitterMax_us;     // maior desvio do período de 60 ms entre ativações
  uint32_t   perdasDeadline;   // ciclos com resposta > 60 ms
  uint32_t   timeoutsMutex;    // vezes que o mutex não foi obtido em 2 ms
  uint32_t   ciclos;
  BaseType_t nucleo;           // núcleo em que a task executou (deve ser 1)
} Medida_t;

/* ------------------------------------------------------------------ */
/* Objetos globais do FreeRTOS                                          */
/* ------------------------------------------------------------------ */
static TaskHandle_t      hTaskProx       = NULL;  // handle: notificar, suspender e retomar
static TaskHandle_t      hTaskMonitor    = NULL;  // handle: notificar a partir da ISR do botão
static SemaphoreHandle_t xMutexAmbiente  = NULL;  // exclusão mútua sobre g_ambiente
static QueueHandle_t     xFilaMedidas    = NULL;  // fila de 1 posição (mailbox)
static TimerHandle_t     xTimerHeartbeat = NULL;  // software timer

static Ambiente_t g_ambiente = { 20.0f, NAN, NAN, false };  // valor inicial: 20 °C

/* Comando de standby: escrito pela Monitor, lido pela Proximidade num ponto seguro */
static volatile bool g_pedidoStandby = false;
static bool          g_standby       = false;  // estado, só usado pela Monitor

/* Variáveis da ISR do eco */
static volatile uint32_t g_ecoSubida_us  = 0;
static volatile uint32_t g_ecoLargura_us = 0;

/* Periféricos I2C: usados SOMENTE pela task Monitor (dono único -> sem mutex) */
static Adafruit_SSD1306 display(128, 64, &Wire, -1);
static Adafruit_BME280  bme;
static bool oledOk = false;
static bool bmeOk  = false;

/* ------------------------------------------------------------------ */
/* Protótipos                                                           */
/* ------------------------------------------------------------------ */
void vTaskProximidade(void *pvParameters);
void vTaskMonitor(void *pvParameters);
void cbHeartbeat(TimerHandle_t xTimer);

/* ================================================================== */
/* Funções auxiliares de hardware (usadas só pela task Proximidade)   */
/* ================================================================== */
static void ledRGB(bool r, bool g, bool b) {
#if LED_RGB_ANODO_COMUM
  r = !r; g = !g; b = !b;
#endif
  digitalWrite(PINO_LED_R, r ? HIGH : LOW);
  digitalWrite(PINO_LED_G, g ? HIGH : LOW);
  digitalWrite(PINO_LED_B, b ? HIGH : LOW);
}

static void buzzerInit() {
#if BUZZER_PASSIVO
  #if ESP_ARDUINO_VERSION_MAJOR >= 3
    ledcAttach(PINO_BUZZER, FREQ_BIPE_HZ, 8);          // API LEDC do core 3.x
  #else
    ledcSetup(CANAL_LEDC_BUZZER, FREQ_BIPE_HZ, 8);     // API LEDC do core 2.x
    ledcAttachPin(PINO_BUZZER, CANAL_LEDC_BUZZER);
  #endif
#else
  pinMode(PINO_BUZZER, OUTPUT);
  digitalWrite(PINO_BUZZER, LOW);
#endif
}

static void buzzer(bool ligado) {
#if BUZZER_PASSIVO
  #if ESP_ARDUINO_VERSION_MAJOR >= 3
    ledcWriteTone(PINO_BUZZER, ligado ? FREQ_BIPE_HZ : 0);
  #else
    ledcWriteTone(CANAL_LEDC_BUZZER, ligado ? FREQ_BIPE_HZ : 0);
  #endif
#else
  digitalWrite(PINO_BUZZER, ligado ? HIGH : LOW);
#endif
}

static Zona_t classificaZona(float d_cm) {
  if (isnan(d_cm) || d_cm > LIMIAR_LIVRE_CM) return ZONA_LIVRE;
  if (d_cm > LIMIAR_PERIGO_CM)               return ZONA_ATENCAO;
  if (d_cm > LIMIAR_CRITICO_CM)              return ZONA_PERIGO;
  return ZONA_CRITICO;
}

/*
 * Mede a distância com o HC-SR04 sem espera ocupada:
 * gera o pulso de TRIG e BLOQUEIA a task numa notificação (com timeout) até a ISR do
 * ECHO medir a largura do pulso. Enquanto espera, o núcleo fica livre para outras tasks.
 */
static float medeDistancia_cm(float velSom_ms) {
  ulTaskNotifyTake(pdTRUE, 0);          // descarta notificação velha (eco que chegou após timeout)
  g_ecoSubida_us = 0;

  digitalWrite(PINO_TRIG, LOW);  delayMicroseconds(2);
  digitalWrite(PINO_TRIG, HIGH); delayMicroseconds(10);   // pulso de disparo de 10 us
  digitalWrite(PINO_TRIG, LOW);

  if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(TIMEOUT_ECO_MS)) == 0) {
    return NAN;                          // sem eco dentro do prazo
  }
  /* distância = tempo de ida e volta x velocidade do som / 2 */
  float d_cm = (float)g_ecoLargura_us * 1e-6f * velSom_ms * 100.0f / 2.0f;
  if (d_cm < 2.0f || d_cm > 400.0f) return NAN;            // fora da faixa do sensor
  return d_cm;
}

/* ================================================================== */
/* Rotinas de interrupção (ISR)                                        */
/* ================================================================== */

/* ECHO mudou de nível: na subida guarda o instante; na descida calcula a largura e
 * acorda a task de proximidade com uma notificação ("deferred interrupt processing"). */
void IRAM_ATTR isrEco() {
  uint32_t agora = (uint32_t)esp_timer_get_time();
  if (digitalRead(PINO_ECHO)) {          // borda de subida
    g_ecoSubida_us = agora;
    return;
  }
  if (g_ecoSubida_us == 0 || hTaskProx == NULL) return;   // descida sem subida válida
  g_ecoLargura_us = agora - g_ecoSubida_us;
  g_ecoSubida_us = 0;

  BaseType_t acordouMaisPrioritaria = pdFALSE;
  vTaskNotifyGiveFromISR(hTaskProx, &acordouMaisPrioritaria);
  if (acordouMaisPrioritaria) portYIELD_FROM_ISR();      // troca de contexto ao sair da ISR
}

/* Botão: debounce por tempo e notificação para a task Monitor (que decide o que fazer). */
void IRAM_ATTR isrBotao() {
  static TickType_t ultimoToque = 0;
  TickType_t agora = xTaskGetTickCountFromISR();
  if ((TickType_t)(agora - ultimoToque) < pdMS_TO_TICKS(DEBOUNCE_MS)) return;
  ultimoToque = agora;
  if (hTaskMonitor == NULL) return;

  BaseType_t acordouMaisPrioritaria = pdFALSE;
  vTaskNotifyGiveFromISR(hTaskMonitor, &acordouMaisPrioritaria);
  if (acordouMaisPrioritaria) portYIELD_FROM_ISR();
}

/* ================================================================== */
/* Software timer: heartbeat                                           */
/* ================================================================== */
/* Executa no contexto da task de serviço de timers do FreeRTOS: deve ser curto e não bloquear. */
void cbHeartbeat(TimerHandle_t xTimer) {
  (void)xTimer;
  static bool aceso = false;
  aceso = !aceso;
  digitalWrite(PINO_LED_VIDA, aceso ? HIGH : LOW);
}

/* ================================================================== */
/* TASK 1 - Proximidade (prioridade alta, núcleo 1, periódica 60 ms)  */
/* ================================================================== */
void vTaskProximidade(void *pvParameters) {
  (void)pvParameters;
  const TickType_t xPeriodo     = pdMS_TO_TICKS(PERIODO_PROX_MS);
  const int64_t    PERIODO_US   = (int64_t)PERIODO_PROX_MS * 1000;
  TickType_t       xUltimoDespertar = xTaskGetTickCount();

  Medida_t m;
  memset(&m, 0, sizeof(m));
  float    temperatura_C   = 20.0f;   // último valor obtido do mutex
  int64_t  tAtivAnterior   = 0;
  bool     primeiroCiclo   = true;    // não mede jitter no 1º ciclo nem após standby
  uint32_t contadorBipe    = 0;
  int      zonaAnterior    = -1;      // -1 = força a 1ª escrita nos LEDs
  bool     somAnterior     = true;

  for (;;) {
    /* 1) Espera o próximo instante de liberação. vTaskDelayUntil usa tempo ABSOLUTO:
     *    o período não acumula erro, ao contrário de vTaskDelay (tempo relativo). */
    vTaskDelayUntil(&xUltimoDespertar, xPeriodo);

    /* 2) Standby cooperativo: a própria task se suspende num ponto seguro
     *    (sem mutex na mão e sem medição em andamento). A Monitor a retoma pelo handle. */
    if (g_pedidoStandby) {
      buzzer(false);
      ledRGB(false, false, true);          // azul = standby
      zonaAnterior = -1;
      somAnterior  = false;
      vTaskSuspend(NULL);                  // NULL = a própria task
      /* ... continua daqui após vTaskResume(hTaskProx) ... */
      xUltimoDespertar = xTaskGetTickCount();   // ressincroniza o período
      primeiroCiclo = true;
      continue;
    }

    int64_t tAtiv = esp_timer_get_time();
    if (!primeiroCiclo) {
      int64_t desvio = (tAtiv - tAtivAnterior) - PERIODO_US;
      uint32_t jitter = (uint32_t)(desvio < 0 ? -desvio : desvio);
      if (jitter > m.jitterMax_us) m.jitterMax_us = jitter;
    }
    tAtivAnterior = tAtiv;
    primeiroCiclo = false;

    /* 3) Lê a temperatura compartilhada. Timeout curto: a task de alta prioridade nunca
     *    fica presa esperando a de baixa (evita deadlock e limita a inversão de prioridade). */
    if (xSemaphoreTake(xMutexAmbiente, pdMS_TO_TICKS(2)) == pdTRUE) {
      temperatura_C = g_ambiente.temperatura_C;   // seção crítica: só uma cópia
      xSemaphoreGive(xMutexAmbiente);
    } else {
      m.timeoutsMutex++;                          // segue com o último valor conhecido
    }
    const float velSom_ms = 331.3f + 0.606f * temperatura_C;

    /* 4) Mede a distância (bloqueia na notificação da ISR, com timeout de 30 ms) */
    const float d_cm = medeDistancia_cm(velSom_ms);
    const Zona_t zona = classificaZona(d_cm);

    /* 5) Atuadores. O bipe é cadenciado pelo próprio período da task:
     *    liga por 1 ciclo (60 ms) e desliga por N ciclos, N proporcional à distância. */
    bool som;
    if (zona == ZONA_CRITICO)      som = true;     // contínuo
    else if (zona == ZONA_LIVRE)   som = false;    // mudo
    else {
      int n = (int)((d_cm - LIMIAR_CRITICO_CM) / 12.0f);
      n = constrain(n, 1, 8);                       // 1..8 ciclos em silêncio
      som = (contadorBipe % (uint32_t)(n + 1)) == 0;
    }
    contadorBipe++;

    if ((int)zona != zonaAnterior) {                // só escreve nos pinos quando muda
      switch (zona) {
        case ZONA_LIVRE:   ledRGB(false, true,  false); break;   // verde
        case ZONA_ATENCAO: ledRGB(true,  true,  false); break;   // amarelo
        default:           ledRGB(true,  false, false); break;   // vermelho
      }
      zonaAnterior = (int)zona;
    }
    if (som != somAnterior) {
      buzzer(som);
      somAnterior = som;
    }

    /* 6) Métricas de tempo real e publicação na fila (mailbox: sobrescreve, nunca bloqueia) */
    uint32_t resposta = (uint32_t)(esp_timer_get_time() - tAtiv);
    if (resposta > m.respostaMax_us) m.respostaMax_us = resposta;
    if (resposta > (uint32_t)PERIODO_US) m.perdasDeadline++;

    m.distancia_cm       = d_cm;
    m.zona               = zona;
    m.temperaturaUsada_C = temperatura_C;
    m.velSom_ms          = velSom_ms;
    m.resposta_us        = resposta;
    m.ciclos++;
    m.nucleo             = xPortGetCoreID();
    xQueueOverwrite(xFilaMedidas, &m);
  }
}

/* ================================================================== */
/* Funções auxiliares da task Monitor                                  */
/* ================================================================== */
static Ambiente_t leAmbiente(const Ambiente_t &anterior) {
  Ambiente_t a = anterior;
  if (!bmeOk) {                       // sem BME280 (ex.: Wokwi): mantém 20 °C
    a.sensorOk = false;
    return a;
  }
  float t = bme.readTemperature();
  float u = bme.readHumidity();
  float p = bme.readPressure() / 100.0f;
  if (!isnan(t) && t > -40.0f && t < 85.0f) {
    a.temperatura_C = t;
    a.umidade_pct   = u;
    a.pressao_hPa   = p;
    a.sensorOk      = true;
  } else {
    a.sensorOk = false;               // leitura inválida: mantém a última temperatura
  }
  return a;
}

/* Liga/desliga o standby. Usa o HANDLE da task de proximidade. */
static void alternaStandby() {
  if (!g_standby) {
    g_pedidoStandby = true;           // a Proximidade se suspende no início do próximo ciclo
    g_standby = true;
    xTimerChangePeriod(xTimerHeartbeat, pdMS_TO_TICKS(HEARTBEAT_STANDBY_MS), 0);
    Serial.println("[Monitor] Botao: STANDBY -> task Proximidade sera suspensa");
  } else {
    g_pedidoStandby = false;
    /* espera (no máx. ~2 períodos) a Proximidade estar de fato suspensa e a retoma */
    for (int i = 0; i < 8 && eTaskGetState(hTaskProx) != eSuspended; i++) {
      vTaskDelay(pdMS_TO_TICKS(PERIODO_PROX_MS / 4));
    }
    vTaskResume(hTaskProx);
    g_standby = false;
    xTimerChangePeriod(xTimerHeartbeat, pdMS_TO_TICKS(HEARTBEAT_ATIVO_MS), 0);
    Serial.println("[Monitor] Botao: ATIVO -> task Proximidade retomada (vTaskResume)");
  }
}

static void atualizaOLED(const Medida_t &m, const Ambiente_t &a) {
  if (!oledOk) return;
  char linha[24];
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);

  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print(g_standby ? "Sensor de re STANDBY" : "Sensor de re  ATIVO");

  display.setTextSize(2);
  display.setCursor(0, 11);
  if (g_standby)                  display.print("  ---");
  else if (isnan(m.distancia_cm)) display.print(">400 cm");
  else { snprintf(linha, sizeof(linha), "%5.1f cm", m.distancia_cm); display.print(linha); }

  display.setTextSize(1);
  display.setCursor(0, 29);
  display.print(g_standby ? "-" : NOME_ZONA[m.zona]);

  display.setCursor(0, 39);
  if (a.sensorOk) snprintf(linha, sizeof(linha), "T%4.1fC U%3.0f%% P%4.0f", a.temperatura_C, a.umidade_pct, a.pressao_hPa);
  else            snprintf(linha, sizeof(linha), "T%4.1fC (sem BME280)", a.temperatura_C);
  display.print(linha);

  display.setCursor(0, 48);
  snprintf(linha, sizeof(linha), "c=%5.1f m/s", m.velSom_ms);
  display.print(linha);

  display.setCursor(0, 57);
  snprintf(linha, sizeof(linha), "resp%5.1fms perdas%lu", m.resposta_us / 1000.0f, (unsigned long)m.perdasDeadline);
  display.print(linha);

  display.display();
}

static void imprimeSerial(const Medida_t &m, const Ambiente_t &a) {
  char dist[12];
  if (isnan(m.distancia_cm)) snprintf(dist, sizeof(dist), "sem eco");
  else                       snprintf(dist, sizeof(dist), "%.1f cm", m.distancia_cm);

  Serial.printf("[Monitor c%d] d=%s zona=%s | T=%.1f C U=%.0f %% P=%.1f hPa c=%.1f m/s | "
                "resp=%.2f ms (max %.2f) jitter max=%.3f ms perdas=%lu mutexTO=%lu ciclos=%lu | %s\n",
                xPortGetCoreID(), dist, NOME_ZONA[m.zona],
                a.temperatura_C, a.umidade_pct, a.pressao_hPa, m.velSom_ms,
                m.resposta_us / 1000.0f, m.respostaMax_us / 1000.0f, m.jitterMax_us / 1000.0f,
                (unsigned long)m.perdasDeadline, (unsigned long)m.timeoutsMutex,
                (unsigned long)m.ciclos, g_standby ? "STANDBY" : "ATIVO");
}

static void imprimeDiagnostico(const Medida_t &m) {
  /* uxTaskGetStackHighWaterMark: menor folga de pilha já observada (em bytes na ESP-IDF) */
  Serial.printf("[diag] Proximidade: nucleo %d prio %u pilha livre %u B | "
                "Monitor: nucleo %d prio %u pilha livre %u B | heap livre %u B\n",
                (int)m.nucleo, (unsigned)uxTaskPriorityGet(hTaskProx),
                (unsigned)uxTaskGetStackHighWaterMark(hTaskProx),
                (int)xPortGetCoreID(), (unsigned)uxTaskPriorityGet(NULL),
                (unsigned)uxTaskGetStackHighWaterMark(NULL),
                (unsigned)ESP.getFreeHeap());
}

/* ================================================================== */
/* TASK 2 - Monitor (prioridade baixa, núcleo 0)                       */
/* ================================================================== */
void vTaskMonitor(void *pvParameters) {
  (void)pvParameters;
  Medida_t m;
  memset(&m, 0, sizeof(m));
  m.distancia_cm = NAN;
  Ambiente_t amb = g_ambiente;
  uint32_t ciclo = 0;

  for (;;) {
    /* 1) Espera até 500 ms por uma notificação do botão. Se o botão for apertado, acorda
     *    na hora (orientado a evento); se não, o timeout faz a atualização periódica. */
    if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(PERIODO_MONITOR_MS)) > 0) {
      alternaStandby();
    }

    /* 2) Lê o BME280 FORA da seção crítica (I2C é lento) ... */
    amb = leAmbiente(amb);

    /* 3) ... e só a cópia da estrutura fica dentro do mutex (seção crítica de microssegundos) */
    if (xSemaphoreTake(xMutexAmbiente, pdMS_TO_TICKS(10)) == pdTRUE) {
      g_ambiente = amb;
      xSemaphoreGive(xMutexAmbiente);
    }

    /* 4) Última medida publicada pela Proximidade (xQueuePeek não remove o item) */
    xQueuePeek(xFilaMedidas, &m, 0);

    /* 5) Saídas lentas: display I2C e serial */
    atualizaOLED(m, amb);
    imprimeSerial(m, amb);
    if (++ciclo % 20 == 0) imprimeDiagnostico(m);   // a cada ~10 s
  }
}

/* ================================================================== */
/* setup / loop                                                        */
/* ================================================================== */
void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println();
  Serial.println("SEL0337 - Pratica 6 - Sensor de estacionamento com FreeRTOS (ESP32 dual-core)");

  /* GPIOs */
  pinMode(PINO_TRIG, OUTPUT);
  digitalWrite(PINO_TRIG, LOW);
  pinMode(PINO_ECHO, INPUT);
  pinMode(PINO_LED_R, OUTPUT);
  pinMode(PINO_LED_G, OUTPUT);
  pinMode(PINO_LED_B, OUTPUT);
  pinMode(PINO_LED_VIDA, OUTPUT);
  pinMode(PINO_BOTAO, INPUT_PULLUP);
  ledRGB(false, false, false);
  buzzerInit();
  buzzer(false);

  /* I2C: OLED e BME280 no mesmo barramento */
  Wire.begin(PINO_SDA, PINO_SCL);
  bmeOk = bme.begin(0x76, &Wire) || bme.begin(0x77, &Wire);
  oledOk = display.begin(SSD1306_SWITCHCAPVCC, ENDERECO_OLED);
  Serial.printf("BME280: %s | OLED: %s\n", bmeOk ? "ok" : "NAO encontrado (usa 20 C)",
                oledOk ? "ok" : "NAO encontrado");
  if (oledOk) { display.clearDisplay(); display.display(); }

  /* Objetos de comunicação/sincronização: criados ANTES das tasks que os usam */
  xMutexAmbiente = xSemaphoreCreateMutex();              // mutex com herança de prioridade
  xFilaMedidas   = xQueueCreate(1, sizeof(Medida_t));    // 1 posição = mailbox
  xTimerHeartbeat = xTimerCreate("Heartbeat", pdMS_TO_TICKS(HEARTBEAT_ATIVO_MS),
                                 pdTRUE /* auto-reload */, NULL, cbHeartbeat);
  if (xMutexAmbiente == NULL || xFilaMedidas == NULL || xTimerHeartbeat == NULL) {
    Serial.println("ERRO: memoria insuficiente para criar objetos do FreeRTOS");
    while (true) delay(1000);
  }

  /* Interrupções (as ISRs só notificam depois que os handles existirem) */
  attachInterrupt(digitalPinToInterrupt(PINO_ECHO),  isrEco,   CHANGE);
  attachInterrupt(digitalPinToInterrupt(PINO_BOTAO), isrBotao, FALLING);

  /* Tasks: cada uma fixada em um núcleo (paralelismo real) */
  xTaskCreatePinnedToCore(
    vTaskProximidade,      // função da task
    "Proximidade",         // nome (depuração)
    PILHA_PROX,            // pilha em bytes
    NULL,                  // parâmetro
    PRIORIDADE_PROX,       // prioridade alta
    &hTaskProx,            // handle
    NUCLEO_PROX);          // núcleo 1 (APP_CPU)

  xTaskCreatePinnedToCore(
    vTaskMonitor,
    "Monitor",
    PILHA_MONITOR,
    NULL,
    PRIORIDADE_MONITOR,    // prioridade baixa
    &hTaskMonitor,
    NUCLEO_MONITOR);       // núcleo 0 (PRO_CPU)

  if (hTaskProx == NULL || hTaskMonitor == NULL) {
    Serial.println("ERRO: falha ao criar as tasks");
    while (true) delay(1000);
  }

  xTimerStart(xTimerHeartbeat, 0);
  Serial.printf("Tasks criadas: Proximidade (prio %d, nucleo %d, %d ms) e Monitor (prio %d, nucleo %d, %d ms)\n",
                PRIORIDADE_PROX, NUCLEO_PROX, PERIODO_PROX_MS,
                PRIORIDADE_MONITOR, NUCLEO_MONITOR, PERIODO_MONITOR_MS);
}

void loop() {
  /* No Arduino-ESP32 o loop() roda numa task própria (loopTask, núcleo 1, prioridade 1).
   * Todo o trabalho está nas tasks acima, então ela se apaga e devolve sua pilha ao heap. */
  vTaskDelete(NULL);
}
