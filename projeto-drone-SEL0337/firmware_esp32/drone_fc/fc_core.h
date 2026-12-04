/*
 * fc_core.h
 * Nucleo portavel do controlador de voo (sem dependencia de hardware).
 * O mesmo codigo roda no ESP32 (chamado pelas tarefas FreeRTOS) e no PC,
 * compilado como biblioteca para a simulacao software-in-the-loop (SIL).
 *
 * Convencoes:
 *   theta > 0  -> nariz para baixo (inclinacao para frente)
 *   z     > 0  -> altura acima do solo
 *   Motores (vista de cima, frente para cima):
 *       M1 frente-esquerda (horario)    M2 frente-direita (anti-horario)
 *       M4 tras-esquerda (anti-horario) M3 tras-direita (horario)
 */
#ifndef FC_CORE_H
#define FC_CORE_H

#include <stdint.h>
#include <stdbool.h>
#include "protocolo.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Periodos das tarefas */
#define FC_DT_ATITUDE   0.002f   /* 500 Hz */
#define FC_DT_JOYSTICK  0.010f   /* 100 Hz */
#define FC_DT_ALTITUDE  0.020f   /*  50 Hz */

/* Estados da maquina de estados de voo */
typedef enum {
    EST_DESARMADO  = 0,   /* motores parados */
    EST_ARMADO     = 1,   /* no solo, motores em marcha lenta */
    EST_VOO        = 2,   /* voo comandado pelo joystick */
    EST_POUSO_AUTO = 3    /* descida controlada por falha */
} fc_estado_t;

/* Flags de movimento (regra de operacao ativa) */
#define MOV_FRENTE   0x01
#define MOV_TRAS     0x02
#define MOV_SOBE     0x04
#define MOV_DESCE    0x08

/* Flags de falha */
#define FALHA_ENLACE    0x01   /* heartbeat da RPi ausente */
#define FALHA_JOYSTICK  0x02   /* leitura do ADC fora da faixa valida */
#define FALHA_BATERIA   0x04   /* tensao abaixo do limite */

typedef struct {
    /* planta (usados no feedforward e no mixer) */
    float massa;          /* kg */
    float g;              /* m/s^2 */
    float d_braco;        /* m, distancia do motor ao eixo de arfagem */
    float T_max;          /* N, empuxo maximo por motor */
    float u_marcha_lenta; /* comando normalizado em ARMADO */
    float u_min_voo;      /* comando minimo em voo */
    /* regras de operacao */
    float theta_max;      /* rad */
    float vz_sobe_max;    /* m/s */
    float vz_desce_max;   /* m/s */
    float z_teto;         /* m */
    float z_min_incl;     /* m, abaixo disso a inclinacao e bloqueada */
    float zona_morta;     /* fracao do curso do joystick */
    float vz_pouso_auto;  /* m/s */
    /* joystick */
    float adc_meio_curso; /* contagens do centro ao extremo */
    uint16_t adc_min_valido, adc_max_valido;
    float t_botao_armar;  /* s */
    /* ganhos */
    float kp_att, ki_att, kd_att;
    float kp_z, ki_z, kd_z;
    float alfa_cf;        /* filtro complementar de atitude */
    float l1_z, l2_z;     /* observador de altitude */
    /* supervisao */
    float t_heartbeat;    /* s sem heartbeat -> falha de enlace */
    float vbat_min;       /* V */
} fc_param_t;

typedef struct {
    fc_param_t p;
    fc_estado_t estado;
    uint8_t movimento;
    uint8_t falhas;

    /* joystick */
    float joy_cx, joy_cy;     /* centro calibrado (contagens) */
    int   n_calib;
    float fx, fy;             /* normalizados e filtrados, antes da zona morta */
    float jx, jy;             /* apos a zona morta, -1..1 */
    float t_botao;
    bool  botao_anterior;
    float t_joy_invalido;

    /* referencias */
    float theta_ref;
    float vz_ref;
    float z_ref;

    /* estimadores */
    float theta_est;
    float q_est;
    float z_est, vz_est;
    float off_baro;
    bool  baro_calibrado;
    float t_solo;

    /* controle */
    float int_att, int_z;
    float T_coletivo;         /* N, total */
    float T_motor[4];
    uint16_t pulso[4];

    /* supervisao */
    float t_desde_hb;
    uint8_t flags_hb;
    float vbat;
    float t_vbat_baixa;
    uint32_t t_ms;
    uint16_t seq_tm;
} fc_t;

void fc_param_padrao(fc_param_t *p);
void fc_inicializar(fc_t *fc, const fc_param_t *p);

/* 100 Hz: leitura do joystick, regras de operacao e maquina de estados */
void fc_passo_joystick(fc_t *fc, uint16_t adc_x, uint16_t adc_y, bool botao,
                       float vbat, uint32_t t_ms);

/* 50 Hz: observador e controle de altitude.
 * z_sonar < 0 indica leitura invalida. az = aceleracao vertical (m/s^2, sem g). */
void fc_passo_altitude(fc_t *fc, float z_baro, float z_sonar, float az);

/* 500 Hz: estimacao e controle de atitude, mixer e geracao dos pulsos. */
void fc_passo_atitude(fc_t *fc, float gyro_q, float theta_acc);

/* Comunicacao com o supervisor */
void fc_receber_heartbeat(fc_t *fc, const heartbeat_t *hb);
uint8_t fc_aplicar_config(fc_t *fc, const config_t *cfg);
void fc_telemetria(fc_t *fc, telemetria_t *tm);

/* Trata um quadro valido recebido da RPi. Se houver resposta (ACK), monta o
 * quadro em 'resp' e devolve o numero de bytes. Caso contrario devolve 0. */
size_t fc_tratar_quadro(fc_t *fc, uint8_t tipo, const uint8_t *buf, uint8_t len,
                        uint8_t *resp, size_t cap);

/* Monta o quadro de telemetria completo em 'saida'. */
size_t fc_quadro_telemetria(fc_t *fc, uint8_t *saida, size_t cap);

/* Acesso aos pulsos calculados (us) */
void fc_pulsos(const fc_t *fc, uint16_t pulso[4]);

#ifdef __cplusplus
}
#endif

#endif /* FC_CORE_H */
