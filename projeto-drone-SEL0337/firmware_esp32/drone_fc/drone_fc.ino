/*
 * drone_fc.ino
 * Camada de hardware do controlador de voo no ESP32 (Arduino-ESP32 3.x / ESP-IDF 5).
 *
 * Toda a logica de voo esta em fc_core.c (portavel). Este arquivo apenas:
 *   - le os sensores e o joystick
 *   - executa as tarefas FreeRTOS nas taxas definidas
 *   - gera os pulsos PWM para os ESCs (ou servos na bancada)
 *   - troca quadros com a Raspberry Pi pela UART2
 *
 * Dependencia externa: Adafruit BME280 Library.
 * Estado: proposta. O nucleo (fc_core.c e protocolo.c) foi compilado e testado
 * no PC em simulacao SIL. Este arquivo ainda nao foi gravado em hardware.
 */
#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_BME280.h>
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "fc_core.h"
#include "protocolo.h"

/* ------------------------- mapa de pinos ------------------------- */
#define PIN_JOY_X       34   /* ADC1_CH6 (ADC1 funciona com Wi-Fi ligado) */
#define PIN_JOY_Y       35   /* ADC1_CH7 */
#define PIN_JOY_BTN     32   /* botao do joystick, pull-up interno */
#define PIN_VBAT        36   /* ADC1_CH0, divisor 47k/10k */
#define PIN_SDA0        21   /* I2C0: MPU-6050 (exclusivo da malha de atitude) */
#define PIN_SCL0        22
#define PIN_SDA1        33   /* I2C1: BME280 */
#define PIN_SCL1        23
#define PIN_RX2         16   /* UART2 <- TXD da RPi (GPIO14) */
#define PIN_TX2         17   /* UART2 -> RXD da RPi (GPIO15) */
#define PIN_TRIG        18   /* HC-SR04 */
#define PIN_ECHO        19   /* HC-SR04 via divisor 5 V -> 3,3 V */
#define PIN_LED_STATUS  4

static const int PIN_ESC[4] = { 25, 26, 27, 13 };   /* M1, M2, M3, M4 */

/* ------------------------- configuracoes ------------------------- */
#define PWM_FREQ_HZ     400    /* ESC; usar 50 Hz quando os motores forem servos na bancada */
#define PWM_RES_BITS    16
#define UART_BAUD       115200
#define SONAR_OFFSET_M  0.08f  /* altura do sensor em relacao ao trem de pouso */
#define VBAT_GANHO      5.7f   /* (47k + 10k) / 10k */
#define G               9.81f

/* ------------------------- estado compartilhado ------------------------- */
static fc_t fc;
static SemaphoreHandle_t mtxFc;           /* mutex com heranca de prioridade */
static float az_acum = 0.0f;
static int   n_az = 0;
static float bias_gy = 0.0f;

static Adafruit_BME280 bme;
static volatile int64_t t_subida_us = 0;
static volatile float   dist_sonar_m = -1.0f;
static volatile int64_t t_ultimo_eco_us = 0;

/* ------------------------- MPU-6050 ------------------------- */
#define MPU_ADDR 0x68
struct imu_t { float ax, az, gy; };

static void mpuEscrever(uint8_t reg, uint8_t val)
{
    Wire.beginTransmission(MPU_ADDR);
    Wire.write(reg);
    Wire.write(val);
    Wire.endTransmission();
}

static void mpuIniciar()
{
    mpuEscrever(0x6B, 0x00);   /* sai do modo sleep */
    mpuEscrever(0x1A, 0x03);   /* DLPF 44 Hz */
    mpuEscrever(0x1B, 0x08);   /* giroscopio +-500 graus/s (65,5 LSB por grau/s) */
    mpuEscrever(0x1C, 0x10);   /* acelerometro +-8 g (4096 LSB/g) */
}

/* Eixos do sensor: x para frente, y para a esquerda, z para cima.
 * Rotacao positiva em torno de y abaixa o nariz (theta > 0). */
static bool mpuLer(imu_t *m)
{
    Wire.beginTransmission(MPU_ADDR);
    Wire.write(0x3B);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom(MPU_ADDR, 14) != 14) return false;
    uint8_t b[14];
    for (int i = 0; i < 14; i++) b[i] = Wire.read();
    int16_t ax = (int16_t)(b[0] << 8 | b[1]);
    int16_t az = (int16_t)(b[4] << 8 | b[5]);
    int16_t gy = (int16_t)(b[10] << 8 | b[11]);
    m->ax = ax / 4096.0f * G;
    m->az = az / 4096.0f * G;
    m->gy = gy / 65.5f * (PI / 180.0f);
    return true;
}

/* ------------------------- HC-SR04 por interrupcao ------------------------- */
static void IRAM_ATTR isrEco()
{
    int64_t agora = esp_timer_get_time();
    if (digitalRead(PIN_ECHO)) {
        t_subida_us = agora;
    } else {
        float d = (agora - t_subida_us) * 0.000343f / 2.0f;   /* m */
        dist_sonar_m = (d > 0.02f && d < 3.5f) ? d : -1.0f;
        t_ultimo_eco_us = agora;
    }
}

static float sonarAltura()
{
    if (esp_timer_get_time() - t_ultimo_eco_us > 150000) return -1.0f;   /* sem eco recente */
    float d = dist_sonar_m;
    return (d < 0.0f) ? -1.0f : fmaxf(d - SONAR_OFFSET_M, 0.0f);
}

/* ------------------------- PWM dos ESCs ------------------------- */
static uint32_t us2duty(uint16_t us)
{
    const float periodo_us = 1e6f / PWM_FREQ_HZ;
    return (uint32_t)(us / periodo_us * ((1 << PWM_RES_BITS) - 1));
}

/* ------------------------- tarefas ------------------------- */

/* 500 Hz, nucleo 1, prioridade mais alta: atitude, mixer e PWM */
static void tarefaControle(void *)
{
    esp_task_wdt_add(NULL);
    TickType_t ultimo = xTaskGetTickCount();
    int falhas_imu = 0;
    for (;;) {
        vTaskDelayUntil(&ultimo, pdMS_TO_TICKS(2));
        imu_t m;
        bool ok = mpuLer(&m);
        uint16_t pulso[4];
        xSemaphoreTake(mtxFc, portMAX_DELAY);
        if (ok) {
            falhas_imu = 0;
            fc_passo_atitude(&fc, m.gy - bias_gy, atan2f(-m.ax, m.az));
            float th = fc.theta_est;
            az_acum += -sinf(th) * m.ax + cosf(th) * m.az - G;
            n_az++;
        } else if (++falhas_imu > 25) {
            fc.estado = EST_DESARMADO;   /* sem IMU por 50 ms: corta os motores */
            fc_passo_atitude(&fc, 0.0f, 0.0f);
        }
        fc_pulsos(&fc, pulso);
        xSemaphoreGive(mtxFc);
        for (int i = 0; i < 4; i++) ledcWrite(PIN_ESC[i], us2duty(pulso[i]));
        esp_task_wdt_reset();
    }
}

/* 50 Hz, nucleo 1: barometro, sonar e controle de altitude */
static void tarefaAltitude(void *)
{
    TickType_t ultimo = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&ultimo, pdMS_TO_TICKS(20));
        float z_baro  = bme.readAltitude(1013.25f);
        float z_sonar = sonarAltura();
        xSemaphoreTake(mtxFc, portMAX_DELAY);
        float az = (n_az > 0) ? az_acum / n_az : 0.0f;
        az_acum = 0.0f;
        n_az = 0;
        fc_passo_altitude(&fc, z_baro, z_sonar, az);
        xSemaphoreGive(mtxFc);
    }
}

/* 100 Hz, nucleo 0: joystick, bateria, regras de operacao e LED de estado */
static void tarefaJoystick(void *)
{
    TickType_t ultimo = xTaskGetTickCount();
    uint32_t n = 0;
    for (;;) {
        vTaskDelayUntil(&ultimo, pdMS_TO_TICKS(10));
        uint16_t jx = analogRead(PIN_JOY_X);
        uint16_t jy = analogRead(PIN_JOY_Y);
        bool btn = (digitalRead(PIN_JOY_BTN) == LOW);
        float vbat = analogReadMilliVolts(PIN_VBAT) * VBAT_GANHO / 1000.0f;
        xSemaphoreTake(mtxFc, portMAX_DELAY);
        fc_passo_joystick(&fc, jx, jy, btn, vbat, millis());
        fc_estado_t est = fc.estado;
        xSemaphoreGive(mtxFc);
        n++;
        bool led = (est == EST_ARMADO || est == EST_VOO) ||
                   (est == EST_POUSO_AUTO && (n / 25) % 2 == 0);   /* pisca 2 Hz */
        digitalWrite(PIN_LED_STATUS, led);
    }
}

/* 50 Hz, nucleo 0: recepcao de comandos e envio de telemetria */
static void tarefaComunicacao(void *)
{
    proto_parser_t parser;
    proto_parser_init(&parser);
    uint8_t quadro[PROTO_MAX_PAYLOAD + PROTO_OVERHEAD];
    TickType_t ultimo = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&ultimo, pdMS_TO_TICKS(20));
        while (Serial2.available()) {
            if (!proto_parser_byte(&parser, (uint8_t)Serial2.read())) continue;
            xSemaphoreTake(mtxFc, portMAX_DELAY);
            size_t n = fc_tratar_quadro(&fc, parser.tipo, parser.buf, parser.len,
                                        quadro, sizeof(quadro));
            xSemaphoreGive(mtxFc);
            if (n > 0) Serial2.write(quadro, n);   /* ACK de CONFIG */
        }
        xSemaphoreTake(mtxFc, portMAX_DELAY);
        size_t n = fc_quadro_telemetria(&fc, quadro, sizeof(quadro));
        xSemaphoreGive(mtxFc);
        Serial2.write(quadro, n);
    }
}

/* 20 Hz, nucleo 0, prioridade mais baixa: disparo do sonar */
static void tarefaSonar(void *)
{
    TickType_t ultimo = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&ultimo, pdMS_TO_TICKS(50));
        digitalWrite(PIN_TRIG, HIGH);
        delayMicroseconds(10);
        digitalWrite(PIN_TRIG, LOW);
    }
}

/* ------------------------- inicializacao ------------------------- */
void setup()
{
    Serial.begin(115200);
    Serial2.begin(UART_BAUD, SERIAL_8N1, PIN_RX2, PIN_TX2);

    /* ESCs recebem 1000 us desde o boot (exigencia de armamento dos ESCs) */
    for (int i = 0; i < 4; i++) {
        ledcAttach(PIN_ESC[i], PWM_FREQ_HZ, PWM_RES_BITS);
        ledcWrite(PIN_ESC[i], us2duty(1000));
    }

    pinMode(PIN_JOY_BTN, INPUT_PULLUP);
    pinMode(PIN_LED_STATUS, OUTPUT);
    pinMode(PIN_TRIG, OUTPUT);
    pinMode(PIN_ECHO, INPUT);
    attachInterrupt(digitalPinToInterrupt(PIN_ECHO), isrEco, CHANGE);
    analogReadResolution(12);
    analogSetAttenuation(ADC_11db);

    Wire.begin(PIN_SDA0, PIN_SCL0, 400000);
    Wire1.begin(PIN_SDA1, PIN_SCL1, 400000);
    mpuIniciar();
    if (!bme.begin(0x76, &Wire1)) Serial.println("BME280 nao encontrado");
    bme.setSampling(Adafruit_BME280::MODE_NORMAL,
                    Adafruit_BME280::SAMPLING_X1,     /* temperatura */
                    Adafruit_BME280::SAMPLING_X4,     /* pressao */
                    Adafruit_BME280::SAMPLING_NONE,   /* umidade */
                    Adafruit_BME280::FILTER_X16,
                    Adafruit_BME280::STANDBY_MS_0_5);

    /* calibracao do bias do giroscopio com o drone parado (1 s) */
    float soma = 0.0f;
    int n = 0;
    for (int i = 0; i < 500; i++) {
        imu_t m;
        if (mpuLer(&m)) { soma += m.gy; n++; }
        delay(2);
    }
    bias_gy = (n > 0) ? soma / n : 0.0f;

    fc_param_t p;
    fc_param_padrao(&p);
    fc_inicializar(&fc, &p);
    mtxFc = xSemaphoreCreateMutex();

    /* watchdog: a malha de atitude precisa rodar pelo menos a cada 200 ms */
    esp_task_wdt_config_t wdt = { .timeout_ms = 200, .idle_core_mask = 0, .trigger_panic = true };
    esp_task_wdt_reconfigure(&wdt);

    xTaskCreatePinnedToCore(tarefaControle,    "controle",    4096, NULL, 5, NULL, 1);
    xTaskCreatePinnedToCore(tarefaAltitude,    "altitude",    4096, NULL, 4, NULL, 1);
    xTaskCreatePinnedToCore(tarefaJoystick,    "joystick",    3072, NULL, 3, NULL, 0);
    xTaskCreatePinnedToCore(tarefaComunicacao, "comunicacao", 4096, NULL, 2, NULL, 0);
    xTaskCreatePinnedToCore(tarefaSonar,       "sonar",       2048, NULL, 1, NULL, 0);
}

void loop()
{
    vTaskDelete(NULL);   /* todo o trabalho esta nas tarefas */
}
