# SEL0337 Prática 6: sensor de estacionamento com FreeRTOS na ESP32

Projeto da disciplina SEL0337 Projetos em Sistemas Embarcados, EESC USP. A aplicação é um assistente de ré. Um sensor ultrassônico HC-SR04 mede a distância até o obstáculo e um conjunto de LEDs indica o quão perto ele está. O firmware roda sobre o FreeRTOS da ESP32 com duas tasks de prioridades diferentes, cada uma fixada em um núcleo do processador.

<p align="center"><img src="docs/img/cp2_sensor.gif" width="420" alt="Sensor de estacionamento em funcionamento"></p>

Vídeos completos: [Checkpoint 1](docs/video/cp1_suspend_resume_delete.mp4) e [Checkpoint 2](docs/video/cp2_sensor_estacionamento.mp4).

## Estrutura do repositório

| Pasta | Conteúdo |
| --- | --- |
| `cp1_teste_freertos` | testes do Checkpoint 1 com tasks parametrizadas, controle pelo handle e fixação em núcleo |
| `cp2_sensor_estacionamento` | firmware do Checkpoint 2, que é a entrega |
| `wokwi` | o mesmo firmware com `diagram.json` e `libraries.txt` para o simulador Wokwi, que não tem BME280 e usa 20 graus Celsius |
| `docs` | fotos, vídeos e gráficos usados neste README |

## A aplicação

O trabalho foi dividido em duas tasks com exigências de tempo muito diferentes.

| Task | Função | Núcleo | Prioridade | Ativação |
| --- | --- | --- | --- | --- |
| `vTaskProximidade` | dispara o HC-SR04, calcula a distância, classifica a zona e aciona os LEDs | 1, `APP_CPU` | 3, alta | a cada 60 ms |
| `vTaskMonitor` | lê o BME280, atualiza OLED e monitor serial e trata o botão de standby | 0, `PRO_CPU` | 1, baixa | a cada 500 ms ou ao apertar o botão |

A distância é classificada em quatro zonas, com limiares definidos no início do código.

| Zona | Distância | Indicação na montagem |
| --- | --- | --- |
| Livre | acima de 100 cm ou sem eco | LED verde |
| Atenção | de 40 a 100 cm | LED branco |
| Perigo | de 15 a 40 cm | LED vermelho |
| Crítica | abaixo de 15 cm | LED vermelho e LED azul da placa piscando |

A velocidade do som usada no cálculo é corrigida pela temperatura medida no BME280, somando 331,3 metros por segundo a 0,606 vezes a temperatura em graus Celsius. Entre 0 e 40 graus Celsius a velocidade varia cerca de 7 por cento, o que a 1 m de distância representa alguns centímetros de erro. Sem o sensor, o firmware assume 20 graus Celsius, o que dá 343,4 metros por segundo.

## Hardware

A montagem usa uma ESP32 DevKit V1 com módulo ESP-WROOM-32 e o HC-SR04 alimentado pelo pino VIN, que fornece os 5 V da USB. O ECHO do sensor sai em 5 V e passa por um divisor de 1 kohm em série e 2 kohms para o GND, que reduz o pulso para cerca de 3,3 V antes de chegar à ESP32. Os três LEDs têm resistores de 220 ohms e o LED azul que já vem na placa, no GPIO 2, completa a indicação. BME280, OLED, buzzer e botão são suportados pelo firmware, mas não fazem parte da montagem registrada nas fotos. O firmware testa a presença do BME280 e do OLED no `setup` e segue funcionando sem eles.

<p align="center">
<img src="docs/img/montagem_vista_superior.jpg" width="480" alt="Montagem na protoboard">
<img src="docs/img/placa_esp32_devkit.jpg" width="200" alt="ESP32 DevKit V1">
</p>

| Função | Pino da ESP32 | Na montagem das fotos |
| --- | --- | --- |
| HC-SR04 VCC e GND | VIN e GND | sim |
| HC-SR04 TRIG | GPIO 5 | sim |
| HC-SR04 ECHO, pelo divisor resistivo | GPIO 18 | sim |
| LED vermelho | GPIO 27 | sim |
| LED verde | GPIO 26 | sim |
| LED branco | GPIO 14 | sim |
| LED azul da placa | GPIO 2 | sim, já soldado na placa |
| Buzzer | GPIO 25 | não |
| Botão de standby, com pull-up interno | GPIO 4 | não |
| BME280 e OLED, barramento I2C SDA e SCL | GPIO 21 e GPIO 22 | não |

Diagrama esquemático das ligações. As linhas tracejadas são os periféricos opcionais.

```mermaid
flowchart LR
    ESP[ESP32 DevKit V1]
    US[HC-SR04]
    DIV[Divisor 1 kohm e 2 kohms]
    LV[LED vermelho]
    LB[LED branco]
    LG[LED verde]
    LA[LED azul da placa]
    ESP -->|"VIN 5 V, GND e TRIG no GPIO 5"| US
    US -->|"ECHO em 5 V"| DIV
    DIV -->|"3,3 V no GPIO 18"| ESP
    ESP -->|"GPIO 27 e 220 ohms"| LV
    ESP -->|"GPIO 14 e 220 ohms"| LB
    ESP -->|"GPIO 26 e 220 ohms"| LG
    ESP -->|"GPIO 2"| LA
    ESP -.->|"I2C, GPIO 21 e 22"| I2C[BME280 e OLED]
    ESP -.->|"GPIO 25"| BZ[Buzzer]
    BT[Botão] -.->|"GPIO 4"| ESP
```

## Arquitetura do firmware

```mermaid
flowchart LR
    US[HC-SR04] --> IE[ISR do ECHO]
    BTN[Botão] --> IB[ISR do botão]
    subgraph C1["Núcleo 1, APP_CPU"]
        P["vTaskProximidade<br>prioridade 3, período de 60 ms"]
    end
    subgraph C0["Núcleo 0, PRO_CPU"]
        M["vTaskMonitor<br>prioridade 1, 500 ms ou botão"]
    end
    IE -->|"notificação de task"| P
    IB -->|"notificação de task"| M
    P -->|"fila de 1 posição"| M
    M -->|"g_ambiente protegido por mutex"| P
    M -->|"vTaskResume pelo handle"| P
    P --> LED[LEDs e buzzer]
    BME[BME280] --> M
    M --> OUT[OLED e monitor serial]
```

Cada task só toca os periféricos que são dela. A Proximidade cuida do HC-SR04 e dos atuadores, e a Monitor cuida de tudo que está no barramento I2C e da serial. Os únicos pontos de contato entre as duas são a fila, o mutex e o pedido de standby, o que deixa a concorrência fácil de analisar. Os blocos principais estão comentados no próprio código.

## Conceitos e escolhas de implementação

### Tasks no FreeRTOS e processos e threads no Linux

Na prática anterior, com a Raspberry Pi, o paralelismo foi feito com processos e threads do Linux. Um processo tem espaço de memória próprio, protegido pela MMU, e suas threads compartilham esse espaço. O escalonador padrão do Linux busca dividir a CPU de forma justa e maximizar a vazão, não cumprir prazos. Uma thread pode esperar por falta de página, por trechos não preemptivos do kernel ou por outros processos, e a latência não tem limite garantido.

No FreeRTOS não existem processos nem proteção de memória. Cada task se parece com uma thread, com pilha e bloco de controle próprios, e todas compartilham o mesmo espaço de endereçamento. Criar uma task custa poucos kilobytes de RAM. O escalonador é preemptivo por prioridade fixa, então a task pronta de maior prioridade sempre executa, e a troca de contexto leva poucos microssegundos. É isso que torna o tempo de resposta previsível. Tasks de mesma prioridade no mesmo núcleo dividem a CPU em round-robin, com fatias de um tick, que no core Arduino da ESP32 vale 1 ms. Na ESP32 o FreeRTOS da Espressif é multiprocessado, com cada núcleo escolhendo a próxima task entre as que podem rodar nele.

### Prioridades

As prioridades seguem os três critérios do roteiro. A Proximidade tem prazo de 60 ms, roda quase 17 vezes por segundo, e perder o prazo significa avisar tarde a aproximação de um obstáculo, o que pode terminar em colisão. Ela é tratada como tarefa de tempo real crítico, hard real-time, e recebe prioridade 3. A Monitor roda a cada 500 ms e um atraso só deixa o display ou a serial com um valor um pouco antigo, o que caracteriza tempo real brando, soft real-time, e ela recebe prioridade 1. A ordem também segue a regra de prioridade por taxa, rate monotonic, em que a task de menor período recebe a maior prioridade.

### Multinúcleo

`xTaskCreatePinnedToCore` fixa a Proximidade no núcleo 1 e a Monitor no núcleo 0. O núcleo 0 é onde a ESP-IDF executa as pilhas de Wi-Fi e Bluetooth e outras tasks do sistema, então a task crítica fica no núcleo menos disputado. Com as tasks em núcleos separados há paralelismo real, e a leitura lenta do I2C e o desenho do OLED nunca competem por CPU com a medição. A task do `loop` do Arduino, que roda no núcleo 1, se apaga com `vTaskDelete(NULL)` e devolve sua pilha ao heap.

As pilhas são dadas em bytes, que é a convenção da ESP-IDF. A Proximidade recebeu 4096 bytes e a Monitor 6144, porque usa `snprintf` com ponto flutuante e a biblioteca gráfica do OLED. A folga real é acompanhada em execução por `uxTaskGetStackHighWaterMark`.

### Período fixo

A Proximidade usa `vTaskDelayUntil`, que espera até um instante absoluto. Com `vTaskDelay` o tempo gasto dentro do ciclo se somaria à espera e o período iria escorregando. O valor de 60 ms segue a recomendação do HC-SR04 de esperar pelo menos 60 ms entre disparos, para que ecos do pulso anterior não sejam lidos como novos. O eco de um objeto a 4 m leva cerca de 23,5 ms, por isso o timeout de 30 ms cabe com folga dentro do período.

### Leitura do eco por interrupção e notificação

A forma mais comum de ler o HC-SR04 é `pulseIn`, que fica em espera ocupada durante todo o pulso de eco e prende o núcleo por dezenas de milissegundos. Aqui o pino ECHO gera interrupção nas duas bordas. A ISR guarda o instante da subida, calcula a largura do pulso na descida com o relógio de 1 microssegundo do `esp_timer` e acorda a task com `vTaskNotifyGiveFromISR`. Enquanto o som viaja, a task fica bloqueada em `ulTaskNotifyTake` com timeout de 30 ms e o núcleo fica livre. É o processamento adiado de interrupção, em que a ISR faz o mínimo e o restante roda no contexto da task. A notificação foi preferida a um semáforo binário porque é mais leve e há um único destinatário. O botão usa o mesmo mecanismo para acordar a Monitor imediatamente, com debounce de 250 ms feito na própria ISR.

### Fila, mutex, deadlock e inversão de prioridade

Os dados circulam nos dois sentidos e cada sentido usa o mecanismo que combina com ele.

A Proximidade publica cada medida em uma fila de uma posição com `xQueueOverwrite`. Essa chamada nunca bloqueia, então a task de alta prioridade jamais espera pela de baixa, e a fila guarda sempre a medida mais recente, que é a única que interessa ao display. A Monitor lê com `xQueuePeek`, que não remove o item.

No outro sentido, a Monitor escreve temperatura, umidade e pressão em `g_ambiente` e a Proximidade lê a temperatura para corrigir a velocidade do som. A estrutura tem vários campos e uma leitura no meio de uma escrita traria valores misturados, por isso ela é protegida por um mutex. A leitura do BME280, que é lenta, acontece fora da seção crítica, e dentro do mutex fica apenas a cópia da estrutura, que leva microssegundos.

Três cuidados evitam deadlock e inversão de prioridade. O mutex do FreeRTOS tem herança de prioridade, então se a Proximidade esperar por ele a Monitor herda a prioridade 3 até liberá-lo. A Proximidade espera no máximo 2 ms e, se não conseguir o mutex, segue com a última temperatura conhecida e registra o evento. Por fim, existe um único mutex e ele nunca é obtido enquanto se espera outro recurso, então não há espera circular. O barramento I2C, compartilhado por BME280 e OLED, é usado só pela Monitor e por isso dispensa proteção.

### Standby pelo handle

O botão alterna entre ativo e standby. A Monitor não suspende a Proximidade de fora, porque ela poderia ser congelada segurando o mutex e nenhuma outra task conseguiria obtê-lo até a retomada. Em vez disso a Monitor sinaliza o pedido e a própria Proximidade se suspende com `vTaskSuspend(NULL)` no início do ciclo, sem mutex na mão e sem medição em andamento. Para voltar, a Monitor confirma com `eTaskGetState` que a task está suspensa, chama `vTaskResume(hTaskProx)` e a Proximidade ressincroniza o período antes de continuar.

### Métricas de tempo real

A Proximidade mede o próprio desempenho com o relógio de microssegundos. Ela registra o tempo de resposta de cada ciclo, do despertar ao fim, o maior tempo de resposta observado, o jitter, que é o maior desvio do intervalo entre ativações em relação a 60 ms, os ciclos que passaram do prazo e as vezes em que o mutex não foi obtido. Esses valores seguem pela fila junto com a medida e a Monitor os imprime no monitor serial, a 115200 baud, a cada 500 ms. A cada 10 s, aproximadamente, ela imprime também núcleo, prioridade e folga de pilha das duas tasks e o heap livre.

## Checkpoint 1

O programa em `cp1_teste_freertos` reúne os testes do Checkpoint 1. A mesma função `vTaskPisca` é criada duas vezes com parâmetros diferentes, cada instância em um núcleo. Uma pisca o LED da placa, no GPIO 2, a cada 200 ms no núcleo 0 e a outra pisca um LED externo, no GPIO 27, a cada 500 ms no núcleo 1. O parâmetro é um ponteiro para uma estrutura `static` com o pino e o meio período, que precisa ser `static` porque a task usa o ponteiro durante toda a execução. Uma terceira task, Contador, de prioridade 2, conta segundos e usa o handle da task do LED da placa para suspendê-la aos 5 s, retomá-la aos 10 s e apagá-la aos 15 s.

<p align="center"><img src="docs/img/cp1_teste.gif" width="200" alt="Teste do Checkpoint 1"></p>

O vídeo confirma esse comportamento. A linha do tempo abaixo foi extraída dele quadro a quadro, a 30 quadros por segundo. O LED da placa troca de estado a cada 200 ms e o LED externo a cada 500 ms. O LED da placa para aos 5 s do vídeo, volta aos 10 s e apaga de vez aos 15 s, com 5 s entre cada evento, que é exatamente o passo do Contador. O LED externo mantém o mesmo ritmo do começo ao fim, o que mostra que as operações pelo handle atingem só a task alvo.

![Linha do tempo do Checkpoint 1](docs/img/cp1_linha_do_tempo.png)

## Resultados do Checkpoint 2

As fotos mostram os quatro estados da indicação.

<table>
<tr>
<td align="center"><img src="docs/img/estado_livre_led_verde.jpg" width="300" alt="Zona livre"><br>Livre, LED verde</td>
<td align="center"><img src="docs/img/estado_distancia_media_led_branco.jpg" width="300" alt="Zona de atenção"><br>Distância média, LED branco</td>
</tr>
<tr>
<td align="center"><img src="docs/img/estado_distancia_pequena_led_vermelho.jpg" width="300" alt="Zona de perigo"><br>Distância pequena, LED vermelho</td>
<td align="center"><img src="docs/img/estado_critico_led_azul.jpg" width="300" alt="Zona crítica"><br>Distância crítica, LED vermelho e LED azul da placa</td>
</tr>
</table>

O vídeo de 31 s mostra uma mão se aproximando e se afastando do sensor, e a linha do tempo abaixo foi extraída dele da mesma forma que a do Checkpoint 1. No início, sem obstáculo à frente, só o LED verde fica aceso. Com a aproximação da mão a indicação passa pelo vermelho e pelo branco conforme a distância. Entre 11,9 s e 17,4 s, com a mão muito perto, o LED azul da placa pisca, aceso por cerca de 100 ms e apagado por 100 ms, enquanto o vermelho continua aceso. Ao afastar a mão a indicação volta ao branco e termina no verde. Nas transições o LED anterior apaga e o novo acende de um quadro para o seguinte, sem estados intermediários visíveis.

![Linha do tempo do Checkpoint 2](docs/img/cp2_linha_do_tempo.png)

Aparecem também trocas isoladas de um ou dois ciclos, perto de 9,7 s e de 18 s, quando uma leitura sai diferente das vizinhas. Esse comportamento é conhecido no HC-SR04 quando o eco volta fraco ou reflete na borda da mão, e um filtro de mediana sobre as três últimas leituras eliminaria essas trocas sem atraso relevante.

Na montagem registrada não há BME280 nem OLED. O firmware detecta isso no `setup`, usa 20 graus Celsius na correção da velocidade do som e envia as informações apenas ao monitor serial. O standby pelo botão está implementado, mas o botão não faz parte dessa montagem.

## Como compilar e gravar

1. Instalar a Arduino IDE com o pacote esp32 by Espressif, core 2.x ou 3.x, e selecionar a placa ESP32 Dev Module.
2. Instalar pelo Gerenciador de Bibliotecas a Adafruit BME280 Library, a Adafruit Unified Sensor, a Adafruit SSD1306 e a Adafruit GFX Library.
3. Abrir `cp2_sensor_estacionamento/cp2_sensor_estacionamento.ino`, gravar na placa e abrir o monitor serial a 115200 baud.

As opções `LED_RGB_ANODO_COMUM` e `BUZZER_PASSIVO`, no topo do sketch, adaptam o firmware a um LED RGB de ânodo comum e a um buzzer ativo.

## Atendimento ao roteiro

| Item do roteiro | Onde está |
| --- | --- |
| Duas tasks com propósitos e prioridades diferentes | A aplicação e Prioridades |
| Prioridades justificadas por prazo, consequência e frequência | Prioridades |
| Uma task em cada núcleo com `xTaskCreatePinnedToCore` | Multinúcleo |
| Comunicação e sincronização com fila, mutex e notificações | Leitura do eco e Fila, mutex, deadlock e inversão de prioridade |
| Prevenção de deadlock e de inversão de prioridade | Fila, mutex, deadlock e inversão de prioridade e Standby pelo handle |
| Interação pelo handle com suspender, retomar e apagar | Checkpoint 1 e Standby pelo handle |
| Diferença entre tasks no RTOS e processos e threads no Linux | Tasks no FreeRTOS e processos e threads no Linux |
| Diagrama esquemático e explicação dos conceitos | Hardware, Arquitetura do firmware e Conceitos |
| Programas comentados | pastas `cp1_teste_freertos` e `cp2_sensor_estacionamento` |
| Fotos e vídeos da montagem em funcionamento | Resultados do Checkpoint 2, Checkpoint 1 e pasta `docs` |
