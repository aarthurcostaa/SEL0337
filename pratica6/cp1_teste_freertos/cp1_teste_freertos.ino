/*
 * SEL0337 - Prática 6 - Checkpoint 1: familiarização com o FreeRTOS na ESP32
 *
 * Reúne, num só programa, os testes pedidos no roteiro:
 *   1) estrutura básica de tasks (xTaskCreate, prioridades diferentes, vTaskDelay);
 *   2) passagem de parâmetro para a task (pvParameters) - a MESMA função pisca dois LEDs;
 *   3) interação pelo handle: vTaskSuspend, vTaskResume e vTaskDelete a partir de outra task;
 *   4) multinúcleo: xTaskCreatePinnedToCore, cada task num núcleo, imprimindo xPortGetCoreID().
 *
 * Ligações: LED da placa (GPIO 2) e, opcional, um LED externo com resistor de 220 ohm no GPIO 27.
 * Monitor serial: 115200 baud.
 */
#include <Arduino.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define LED_PLACA   2
#define LED_EXTERNO 27

/* Parâmetro passado por ponteiro para cada instância da task de pisca */
typedef struct {
  uint8_t  pino;
  uint32_t meioPeriodo_ms;
} ParamPisca_t;

/* static: as estruturas precisam continuar existindo enquanto as tasks rodarem */
static const ParamPisca_t paramPlaca   = { LED_PLACA,   200 };
static const ParamPisca_t paramExterno = { LED_EXTERNO, 500 };

TaskHandle_t hPiscaPlaca   = NULL;
TaskHandle_t hPiscaExterno = NULL;
TaskHandle_t hContador     = NULL;

void vTaskPisca(void *pvParameters);
void vTaskContador(void *pvParameters);

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("\nCheckpoint 1 - testes de FreeRTOS");

  /* (1)+(2) mesma função, dois parâmetros diferentes; (4) cada uma num núcleo */
  xTaskCreatePinnedToCore(vTaskPisca, "PiscaPlaca",   2048, (void *)&paramPlaca,   1, &hPiscaPlaca,   0);
  xTaskCreatePinnedToCore(vTaskPisca, "PiscaExterno", 2048, (void *)&paramExterno, 1, &hPiscaExterno, 1);

  /* (3) contador de prioridade maior controla a task PiscaPlaca pelo handle */
  xTaskCreatePinnedToCore(vTaskContador, "Contador", 3072, NULL, 2, &hContador, 1);
}

void loop() {
  vTaskDelay(pdMS_TO_TICKS(3000));   // libera a CPU; quem trabalha são as tasks
}

/* Pisca o LED indicado no parâmetro */
void vTaskPisca(void *pvParameters) {
  const ParamPisca_t *p = (const ParamPisca_t *)pvParameters;
  pinMode(p->pino, OUTPUT);
  Serial.printf("vTaskPisca(pino %u) iniciou no nucleo %d\n", p->pino, xPortGetCoreID());
  bool aceso = false;
  for (;;) {
    aceso = !aceso;
    digitalWrite(p->pino, aceso ? HIGH : LOW);
    vTaskDelay(pdMS_TO_TICKS(p->meioPeriodo_ms));
  }
}

/* Conta a cada 1 s e, conforme a contagem, suspende, retoma e apaga a task PiscaPlaca */
void vTaskContador(void *pvParameters) {
  (void)pvParameters;
  int cont = 0;
  for (;;) {
    Serial.printf("Contador: %d (nucleo %d, prioridade %u)\n",
                  cont, xPortGetCoreID(), (unsigned)uxTaskPriorityGet(NULL));

    if (cont == 5 && hPiscaPlaca != NULL) {
      Serial.println("-> vTaskSuspend(PiscaPlaca): LED da placa para");
      vTaskSuspend(hPiscaPlaca);
    } else if (cont == 10 && hPiscaPlaca != NULL) {
      Serial.println("-> vTaskResume(PiscaPlaca): LED da placa volta a piscar");
      vTaskResume(hPiscaPlaca);
    } else if (cont == 15 && hPiscaPlaca != NULL) {
      Serial.println("-> vTaskDelete(PiscaPlaca): task apagada, memoria devolvida");
      vTaskDelete(hPiscaPlaca);
      hPiscaPlaca = NULL;             // handle não vale mais nada após o delete
      digitalWrite(LED_PLACA, LOW);
    }

    if (cont % 5 == 0) {
      Serial.printf("   pilha livre: Contador %u B, PiscaExterno %u B\n",
                    (unsigned)uxTaskGetStackHighWaterMark(NULL),
                    (unsigned)uxTaskGetStackHighWaterMark(hPiscaExterno));
    }
    cont++;
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}
