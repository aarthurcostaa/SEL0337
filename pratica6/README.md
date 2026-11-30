# SEL0337 — Prática 6: Sensor de estacionamento com FreeRTOS na ESP32

Arthur Alves da Costa - 13751207

Raphael Franco de Oliveira - 13862393

Sensor de ré com HC-SR04, compensação de temperatura pelo BME280, OLED, LED RGB, buzzer e botão de standby.
Duas tasks do FreeRTOS, uma em cada núcleo da ESP32:

| Task | Núcleo | Prioridade | Período |
| --- | --- | --- | --- |
| `vTaskProximidade` (HC-SR04, LED RGB, buzzer) | 1 (APP_CPU) | 3 (alta) | 60 ms |
| `vTaskMonitor` (BME280, OLED, serial, botão) | 0 (PRO_CPU) | 1 (baixa) | 500 ms ou botão |

Comunicação: fila de 1 posição (Proximidade → Monitor), mutex em `g_ambiente` (Monitor → Proximidade),
notificações de task vindas das ISRs do ECHO e do botão, software timer para o heartbeat (GPIO 2) e
standby por `vTaskSuspend(NULL)` / `vTaskResume(handle)`.

## Pastas

- `cp2_sensor_estacionamento/` — firmware do Checkpoint 2 (entrega).
- `cp1_teste_freertos/` — testes do Checkpoint 1: tasks com parâmetro, suspend/resume/delete pelo handle, `xTaskCreatePinnedToCore`.
- `wokwi/` — o mesmo firmware com `diagram.json` e `libraries.txt` para o simulador Wokwi (sem BME280: usa 20 °C).

## Como compilar

1. Arduino IDE com o pacote **esp32 by Espressif** (core 2.x ou 3.x), placa **ESP32 Dev Module**.
2. Bibliotecas: *Adafruit BME280 Library*, *Adafruit Unified Sensor*, *Adafruit SSD1306*, *Adafruit GFX Library*.
3. Abrir `cp2_sensor_estacionamento/cp2_sensor_estacionamento.ino`, gravar e abrir o monitor serial a **115200 baud**.

Opções no topo do sketch: `LED_RGB_ANODO_COMUM` (LED de ânodo comum) e `BUZZER_PASSIVO` (0 para buzzer ativo).

## Ligações

| Periférico | Pino | ESP32 |
| --- | --- | --- |
| HC-SR04 | VCC / GND | VIN (5 V) / GND |
| HC-SR04 | TRIG | GPIO 5 |
| HC-SR04 | ECHO | GPIO 18, por divisor 1 kΩ (série) + 2 kΩ (para GND) |
| BME280 e OLED | SDA / SCL | GPIO 21 / GPIO 22 (3V3) |
| LED RGB (cátodo comum) | R / G / B | GPIO 27 / 26 / 14 (220 Ω cada) |
| Buzzer passivo | + | GPIO 25 (100 Ω em série) |
| Botão | — | GPIO 4 e GND (pull-up interno) |

## Saída esperada no monitor serial

```
[Monitor c0] d=34.5 cm zona=PERIGO | T=24.3 C U=55 % P=912.4 hPa c=346.0 m/s | resp=2.31 ms (max 24.10) jitter max=0.050 ms perdas=0 mutexTO=0 ciclos=812 | ATIVO
[diag] Proximidade: nucleo 1 prio 3 pilha livre 2900 B | Monitor: nucleo 0 prio 1 pilha livre 3900 B | heap livre 250000 B
```

