/*
 * protocolo.h
 * Quadro serial (UART) entre o ESP32 (controlador de voo) e a Raspberry Pi
 * (supervisor). Codigo portavel: compila no ESP32 e no PC (simulacao SIL).
 *
 * Formato do quadro (little-endian):
 *   0xAA 0x55 | TIPO (1) | LEN (1) | PAYLOAD (LEN bytes) | CRC16 (2)
 * CRC-16/CCITT-FALSE (poli 0x1021, inicial 0xFFFF) calculado sobre TIPO, LEN e PAYLOAD.
 */
#ifndef PROTOCOLO_H
#define PROTOCOLO_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PROTO_SYNC0        0xAA
#define PROTO_SYNC1        0x55
#define PROTO_MAX_PAYLOAD  48
#define PROTO_OVERHEAD     6      /* 2 sync + tipo + len + 2 crc */

/* Tipos de quadro */
#define TIPO_TELEMETRIA    0x01   /* ESP32 -> RPi, 50 Hz */
#define TIPO_HEARTBEAT     0x10   /* RPi -> ESP32, 10 Hz */
#define TIPO_CONFIG        0x11   /* RPi -> ESP32, sob demanda */
#define TIPO_ACK           0x20   /* ESP32 -> RPi, resposta a CONFIG */

/* Flags do heartbeat */
#define HB_LOG_OK          0x01   /* arquivo de log aberto no microSD */
#define HB_PERMITE_ARMAR   0x02   /* supervisor autoriza o armamento */

#pragma pack(push, 1)
typedef struct {
    uint32_t t_ms;        /* tempo desde o boot do ESP32 */
    uint16_t seq;         /* contador de quadros */
    uint8_t  estado;      /* fc_estado_t */
    uint8_t  movimento;   /* flags MOV_* (regra de operacao ativa) */
    uint8_t  falhas;      /* flags FALHA_* */
    uint8_t  reservado;
    int16_t  joy_x;       /* -1000..1000 (permil) */
    int16_t  joy_y;       /* -1000..1000 (permil) */
    int16_t  theta_ref;   /* centesimos de grau */
    int16_t  theta;       /* centesimos de grau */
    int16_t  z_ref;       /* mm */
    int16_t  z;           /* mm */
    int16_t  vz;          /* mm/s */
    uint16_t pulso[4];    /* us enviados aos ESCs (1000..2000) */
    uint16_t vbat_mv;     /* tensao da bateria */
} telemetria_t;           /* 34 bytes */

typedef struct {
    uint16_t seq;
    uint8_t  flags;       /* HB_* */
    uint8_t  reservado;
} heartbeat_t;            /* 4 bytes */

typedef struct {
    int16_t  theta_max_cdeg;   /* inclinacao maxima (centesimos de grau) */
    int16_t  vz_sobe_mms;      /* velocidade maxima de subida (mm/s) */
    int16_t  vz_desce_mms;     /* velocidade maxima de descida (mm/s) */
    int16_t  z_teto_mm;        /* teto de altitude (mm) */
} config_t;               /* 8 bytes */

typedef struct {
    uint8_t tipo_confirmado;
    uint8_t codigo;            /* 0 = aceito, >0 = rejeitado */
} ack_t;
#pragma pack(pop)

/* Monta um quadro completo em 'saida'. Retorna o numero de bytes ou 0 se erro. */
size_t proto_montar(uint8_t tipo, const void *payload, uint8_t len,
                    uint8_t *saida, size_t cap);

uint16_t proto_crc16(const uint8_t *dados, size_t n, uint16_t crc);

/* Analisador byte a byte, com ressincronizacao em caso de erro. */
typedef struct {
    uint8_t  estado;
    uint8_t  tipo;
    uint8_t  len;
    uint8_t  idx;
    uint8_t  buf[PROTO_MAX_PAYLOAD];
    uint16_t crc_rx;
    /* estatisticas */
    uint32_t quadros_ok;
    uint32_t erros_crc;
    uint32_t erros_len;
} proto_parser_t;

void proto_parser_init(proto_parser_t *p);

/* Processa um byte. Retorna 1 quando um quadro valido foi concluido
 * (tipo, len e buf ficam disponiveis ate o proximo byte). */
int proto_parser_byte(proto_parser_t *p, uint8_t b);

#ifdef __cplusplus
}
#endif

#endif /* PROTOCOLO_H */
