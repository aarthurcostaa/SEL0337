# Proposta de sistema embarcado para o controle dos motores de um drone quadrirrotor

**SEL0337 - Projetos em Sistemas Embarcados - EESC-USP - 2º semestre de 2026**  
Prof. Pedro de Oliveira C. Junior  
Projeto Final, Partes 1, 2 e 3 (Tema 1 da Parte 3: drone)

| Integrante | Número USP |
|---|---|
| Arthur Alves da Costa | 13751207 |
| Raphael Franco de Oliveira | 13862393 |

| Entrega | Documento |
|---|---|
| Parte 1, caracterização do Sonoff Basic R2 | [`parte1/main.pdf`](parte1/main.pdf) |
| Partes 2 e 3, proposta do drone | [`relatorio/main.pdf`](relatorio/main.pdf) |

Os dois relatórios usam o template da disciplina. Este README resume a Parte 1 na seção 0 e as Partes 2 e 3 nas seções seguintes.

## 0. Parte 1: caracterização do Sonoff Basic R2

O produto escolhido é o interruptor inteligente Wi-Fi **Sonoff Basic R2** (BASICR2), vendido no Brasil por cerca de R$ 55 a R$ 70. É simples, de geração anterior e bem documentado.

| Item | Basic R2 |
|---|---|
| Processamento | SoC ESP8285 (Espressif), CPU Tensilica L106 RISC de 32 bits a 80 ou 160 MHz, placa dedicada |
| Memória | SRAM interna, ROM de boot, flash de 1 MB embutida, sem EEPROM |
| Sistema operacional | Bare metal ou RTOS leve (SDK da Espressif), firmware original proprietário |
| Comunicação | UART0 exposta na placa e Wi-Fi 802.11 b/g/n em 2,4 GHz |
| Entradas e saídas | GPIO0 botão, GPIO12 relé, GPIO13 LED azul |
| Sensores e atuadores | Botão táctil, relé de 10 A e LED bicolor |
| Alimentação | 100 a 240 V CA, fonte AC-DC interna e regulador de 3,3 V |
| Firmware | Bootloader em ROM, gravação por UART, OTA pelo aplicativo eWeLink |
| Segurança | WPA/WPA2 com AES, TLS 1.2 com a nuvem, sem boot seguro |
| Interface com o usuário | Botão, LED bicolor e aplicativo |

Validação científica (IEEE Xplore):

1. A. Maier, A. Sharp and Y. Vagapov, "Comparative analysis and practical implementation of the ESP32 microcontroller module for the internet of things," *2017 Internet Technologies and Applications (ITA)*, pp. 143-148, 2017. doi: 10.1109/ITECHA.2017.8101926 (tecnologia central: SoCs Wi-Fi da Espressif).
2. Z. Ling et al., "Security Vulnerabilities of Internet of Things: A Case Study of the Smart Plug System," *IEEE Internet of Things Journal*, vol. 4, no. 6, pp. 1899-1909, 2017. doi: 10.1109/JIOT.2017.2707465 (estudo de caso de dispositivo similar).

Resumos e análises críticas estão no PDF da Parte 1.

> **Observação.** O laboratório não dispunha dos componentes necessários para montar o drone (motores brushless, ESCs, estrutura, bateria LiPo e unidade inercial). Por isso o trabalho tem caráter de proposta e toda a validação foi feita por simulação do tipo software-in-the-loop (SIL), em que o código do firmware e o da Raspberry Pi são os mesmos que iriam para o hardware.

## 1. Problema e requisitos

O sistema deve transformar a posição de um joystick em velocidades dos quatro motores para que o drone voe para frente e para trás e suba e desça, mostrando o movimento em LEDs e em um LCD e gravando o log em cartão microSD.

| ID | Requisito |
|---|---|
| RF1 | Voar para frente e para trás pelo eixo X do joystick |
| RF2 | Subir e descer pelo eixo Y do joystick |
| RF3 | Armar e desarmar os motores pelo botão do joystick |
| RF4 | Mostrar em LCD e LEDs o movimento em curso junto com o comando dos motores |
| RF5 | Gravar o log dos movimentos em cartão microSD |
| RNF1 | Malha de atitude a 500 Hz com período fixo |
| RNF2 | Pouso automático em caso de falha de enlace, de joystick ou de bateria |
| RNF3 | Motores parados no solo até um armamento explícito |
| RNF4 | Detecção de erros na comunicação entre as placas |

## 2. Regras de operação

Configuração em X, com os pares diagonais girando no mesmo sentido. Variar igualmente os quatro empuxos faz o drone subir ou descer. Para ir à frente, os motores traseiros recebem por um instante mais empuxo que os dianteiros, o nariz desce e a componente horizontal do empuxo acelera o drone. Atingida a inclinação, os quatro motores se igualam com empuxo total maior. Ir para trás é o caso simétrico.

![Regras de operação](docs/regras_operacao.png)

| Joystick | Referência | Ação nos motores | LED e LCD |
|---|---|---|---|
| Y para cima | velocidade vertical positiva (até 1,0 m/s) | Os quatro aumentam igualmente | SOBE, SUBINDO |
| Y para baixo | velocidade vertical negativa (até 0,6 m/s) | Os quatro reduzem igualmente | DESCE, DESCENDO |
| X para frente | inclinação positiva (até 15 graus) | M3 e M4 aumentam e M1 e M2 reduzem, depois se igualam | FRENTE |
| X para trás | inclinação negativa | M1 e M2 aumentam e M3 e M4 reduzem, depois se igualam | TRÁS |
| Centrado | nivelado, altura mantida | Iguais, empuxo igual ao peso | PAIRANDO |

Regras de segurança: armamento com 2 s de botão, joystick centrado e autorização da Raspberry Pi. Inclinação bloqueada abaixo de 0,3 m. Teto de 3 m com desaceleração nos últimos 0,5 m. Pouso reconhecido abaixo de 6 cm por 1 s. Qualquer falha em voo leva ao pouso automático a 0,3 m/s.

![Máquina de estados](docs/maquina_estados.png)

## 3. Arquitetura e divisão de funções

O critério de divisão foi o tempo. O **ESP32** (FreeRTOS) faz tudo que precisa ocorrer em período fixo ou que afeta os motores: leitura de sensores e joystick, regras de operação, estimação, controle de atitude e altura, misturador, PWM dos ESCs e tratamento de falhas. A **Raspberry Pi 3B+** (Linux) fica fora da malha de controle e cuida da supervisão, do LCD, dos LEDs, do log no microSD e da comunicação externa. Se o Linux falhar, o ESP32 percebe a falta do heartbeat e pousa sozinho.

![Arquitetura](docs/arquitetura.png)

| Elemento | Função | Interface |
|---|---|---|
| ESP32 DevKit | Sensores, joystick, regras, estimação, controle, PWM, falhas | ADC, I2C, GPIO, LEDC, UART |
| Raspberry Pi 3B+ | Autoriza armamento, envia limites, LCD, LEDs, log, acesso remoto | UART, I2C, GPIO, Wi-Fi |
| Joystick (2 eixos e botão) | Comando do piloto | ADC1 e GPIO do ESP32 |
| MPU-6050 | Giroscópio e acelerômetro (arfagem) | I2C0 a 400 kHz |
| BME280 | Pressão, altura acima de 3 m | I2C1 |
| HC-SR04 | Distância ao solo até 3 m | GPIO com interrupção |
| Divisor 47k/10k | Tensão da bateria | ADC1 |
| 4 ESCs e motores | Empuxo | PWM 400 Hz |
| LCD 16x2 I2C | Movimento, comando dos pares de motores e altura | I2C da RPi |
| 5 LEDs | FRENTE, TRÁS, SOBE, DESCE e ESTADO | GPIO da RPi |
| Cartão microSD | Sistema e logs CSV | RPi |

### Esquemático

![Esquemático](docs/esquematico.png)

Fonte em [`esquematico/esquematico.tex`](esquematico/esquematico.tex) e PDF em [`esquematico/esquematico.pdf`](esquematico/esquematico.pdf). Na bancada, ESCs e motores podem ser substituídos por quatro microsservos, com ângulo proporcional ao comando e PWM de 50 Hz (`PWM_FREQ_HZ` no firmware).

### Tarefas FreeRTOS do ESP32

| Tarefa | Período | Prioridade | Núcleo | Função |
|---|---|---|---|---|
| controle | 2 ms | 5 | 1 | IMU, filtro complementar, PID de arfagem, misturador e PWM |
| altitude | 20 ms | 4 | 1 | Sonar, barômetro, observador, PID de altura e detecção de pouso |
| joystick | 10 ms | 3 | 0 | ADC, botão, bateria, regras e máquina de estados |
| comunicação | 20 ms | 2 | 0 | Heartbeat, CONFIG e telemetria |
| sonar | 50 ms | 1 | 0 | Disparo do HC-SR04 |

## 4. Comunicação entre ESP32 e Raspberry Pi

UART a 115200 bit/s, 8N1, ponto a ponto e full duplex. Em I2C ou SPI a RPi seria mestre e o ESP32 só responderia quando consultado. Wi-Fi tem latência variável e fica para a comunicação externa.

Quadro: `0xAA 0x55 | TIPO | TAMANHO | DADOS (0 a 48 B) | CRC-16/CCITT`

| Mensagem | Sentido e taxa | Dados | Conteúdo |
|---|---|---|---|
| TELEMETRIA | ESP32 para RPi, 50 Hz | 34 B | Tempo, sequência, estado, movimento, falhas, joystick, referências e medidas, pulsos dos ESCs, bateria |
| HEARTBEAT | RPi para ESP32, 10 Hz | 4 B | Sequência e flags de log pronto e de armamento autorizado |
| CONFIG | RPi para ESP32, sob demanda | 8 B | Inclinação máxima, velocidades de subida e descida e teto |
| ACK | ESP32 para RPi, resposta | 2 B | Aceite ou motivo da recusa |

A telemetria ocupa 17,4 % da UART. Sem heartbeat por 1 s o ESP32 declara falha de enlace.

Na Raspberry Pi 3B+, a UART completa (PL011) atende o Bluetooth por padrão. A proposta usa no `/boot/firmware/config.txt` (ou `/boot/config.txt` em versões antigas):

```
enable_uart=1
dtoverlay=disable-bt
```

e remove `console=serial0,115200` do `cmdline.txt`.

## 5. Resultados da simulação

O núcleo do firmware (`fc_core.c` e `protocolo.c`) é compilado no PC e executado junto com um modelo longitudinal do drone, modelos dos sensores, um canal UART simulado e o `supervisor.py` sem alterações. A planta usa massa e empuxo 5 % diferentes dos valores do firmware para testar a robustez.

![Voo nominal](docs/fig_voo_nominal.png)

| Grandeza | Teórico | Simulado |
|---|---|---|
| Inclinação para j_x = 0,6 | 8,48 graus | 8,46 graus |
| Pulso de pairagem | 1654 us | 1656 us |
| Ocupação da UART (telemetria) | 17,4 % | 17,4 % |
| Altura máxima com teto de 3 m | 3,00 m | 3,02 m |

A diferença entre motores dianteiros e traseiros existe só enquanto o corpo gira:

![Transição para frente](docs/fig_transicao_frente.png)

LCD e LEDs gerados pelo `supervisor.py` durante o voo:

![LCD e LEDs](docs/fig_ihm_lcd_leds.png)

Tratamento de falhas (injetadas em 12 s com o drone pairando):

| Falha | Limite | Detecção | Desarme após a falha | Rearmou? |
|---|---|---|---|---|
| Heartbeat perdido | 1,0 s | 0,93 s | 6,8 s | não |
| Joystick solto | 0,2 s | 0,19 s | 6,2 s | não |
| Bateria abaixo de 10,5 V | 2,0 s | 2,24 s | 8,2 s | não |

![Falhas](docs/fig_falhas.png)

Erros de bit na UART durante o voo nominal:

| BER | Perda medida | Perda teórica | Falha de enlace |
|---|---|---|---|
| 0 | 0 % | 0 % | não |
| 1e-5 | 0,04 % | 0,32 % | não |
| 1e-4 | 2,8 % | 3,1 % | não |
| 1e-3 | 26,7 % | 27,4 % | não |

Os logs gerados (equivalentes aos arquivos do microSD) estão em [`simulacao/resultados/microsd`](simulacao/resultados/microsd).

## 6. Etapas propostas para o hardware

1. SIL, concluída neste trabalho.
2. Bancada com ESP32 e RPi reais, joystick, LCD, LEDs, microSD e quatro servos no lugar dos motores.
3. Sensores reais com o modelo do drone no PC (hardware-in-the-loop).
4. ESCs e motores sem hélices e depois em célula de carga para levantar a curva de empuxo.
5. Drone preso a um eixo de arfagem para sintonia do PID.
6. Voo cativo, amarrado ou em gaiola.
7. Voo livre em área aberta, seguindo as regras da ANAC e do DECEA.
8. Produto com placa dedicada para o controlador de voo e CoM para a parte Linux.

## 7. Placas de desenvolvimento e co-design

Para a fase de desenvolvimento, SBC e DevKit são a opção mais viável pelo baixo custo, baixo risco e curto time-to-market. Para o produto final elas não são adequadas: o microSD pode corromper e se soltar com a vibração, o Linux não garante tempo real, conectores e jumpers se soltam, há massa e consumo de interfaces sem uso e faltam faixa de temperatura, certificação e garantia de fornecimento. O produto usaria uma placa dedicada para o controlador de voo e um CoM (por exemplo Raspberry Pi CM4 com eMMC ou Toradex) sobre placa base própria, como faz a Holybro Pixhawk RPi CM4 Baseboard. A análise completa dos seis fatores está na Seção IX do relatório.

## 8. Estrutura do repositório

```
firmware_esp32/drone_fc/   fc_core.c/.h       regras, estados, estimadores, controle, misturador
                           protocolo.c/.h     quadro serial com CRC-16
                           drone_fc.ino       tarefas FreeRTOS e acesso ao hardware (Arduino-ESP32 3.x)
raspberry_pi/              supervisor.py      aplicação de supervisão, LCD, LEDs e log
                           protocolo.py       quadro serial em Python
                           hal_rpi.py         UART (termios), LCD I2C, LEDs e versões simuladas
                           drone-supervisor.service   serviço systemd
simulacao/                 planta.py          modelo do quadrirrotor e dos sensores
                           sil.py             co-simulação firmware + planta + supervisor
                           sil_api.c          funções auxiliares para o ctypes
                           executar_cenarios.py   ensaios, figuras e resultados.json
                           teste_serial_pty.py    teste do supervisor por pseudo-terminal
                           resultados/        figuras, resultados.json e logs do microSD
esquematico/               esquematico.tex e .pdf
docs/                      figuras usadas neste README
parte1/                    relatório LaTeX da Parte 1 (main.tex e main.pdf)
relatorio/                 relatório LaTeX das Partes 2 e 3 (main.tex e main.pdf)
```

## 9. Como executar

Requisitos no PC: Linux, GCC, Python 3 com NumPy e Matplotlib.

```bash
cd simulacao
python3 executar_cenarios.py      # compila o núcleo, roda os ensaios e gera resultados/
python3 teste_serial_pty.py       # supervisor.py real ligado ao firmware por um pty
```

Na Raspberry Pi (proposta):

Dependências: `gpiozero` e `smbus2`. Depois de copiar a pasta `raspberry_pi` para `/home/pi/drone/`:

```bash
sudo cp raspberry_pi/drone-supervisor.service /etc/systemd/system/
sudo systemctl enable --now drone-supervisor
```

No ESP32: abrir `firmware_esp32/drone_fc/drone_fc.ino` na Arduino IDE com o core Arduino-ESP32 3.x e a biblioteca Adafruit BME280.

## 10. Limitações

O modelo é apenas longitudinal (sem rolagem, guinada e vento), o ângulo medido pelo acelerômetro é idealizado e a camada de hardware do ESP32 (`drone_fc.ino`) ainda não foi compilada nem gravada numa placa. O núcleo `fc_core.c` e o `protocolo.c` foram compilados com `-Wall -Wextra -Wpedantic` sem avisos e testados na simulação.
