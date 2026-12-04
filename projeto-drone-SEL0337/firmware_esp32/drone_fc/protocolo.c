/*
 * protocolo.c
 * Implementacao do quadro serial e do analisador com ressincronizacao.
 */
#include "protocolo.h"
#include <string.h>

uint16_t proto_crc16(const uint8_t *dados, size_t n, uint16_t crc)
{
    for (size_t i = 0; i < n; i++) {
        crc ^= (uint16_t)dados[i] << 8;
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

size_t proto_montar(uint8_t tipo, const void *payload, uint8_t len,
                    uint8_t *saida, size_t cap)
{
    if (len > PROTO_MAX_PAYLOAD || cap < (size_t)len + PROTO_OVERHEAD) {
        return 0;
    }
    saida[0] = PROTO_SYNC0;
    saida[1] = PROTO_SYNC1;
    saida[2] = tipo;
    saida[3] = len;
    if (len > 0) {
        memcpy(&saida[4], payload, len);
    }
    uint16_t crc = proto_crc16(&saida[2], (size_t)len + 2, 0xFFFF);
    saida[4 + len] = (uint8_t)(crc & 0xFF);
    saida[5 + len] = (uint8_t)(crc >> 8);
    return (size_t)len + PROTO_OVERHEAD;
}

enum { ESP_SYNC0 = 0, ESP_SYNC1, ESP_TIPO, ESP_LEN, ESP_DADOS, ESP_CRC0, ESP_CRC1 };

void proto_parser_init(proto_parser_t *p)
{
    memset(p, 0, sizeof(*p));
    p->estado = ESP_SYNC0;
}

int proto_parser_byte(proto_parser_t *p, uint8_t b)
{
    switch (p->estado) {
    case ESP_SYNC0:
        if (b == PROTO_SYNC0) p->estado = ESP_SYNC1;
        break;
    case ESP_SYNC1:
        if (b == PROTO_SYNC1)      p->estado = ESP_TIPO;
        else if (b != PROTO_SYNC0) p->estado = ESP_SYNC0;
        break;
    case ESP_TIPO:
        p->tipo = b;
        p->estado = ESP_LEN;
        break;
    case ESP_LEN:
        if (b > PROTO_MAX_PAYLOAD) {
            p->erros_len++;
            p->estado = ESP_SYNC0;
        } else {
            p->len = b;
            p->idx = 0;
            p->estado = (b == 0) ? ESP_CRC0 : ESP_DADOS;
        }
        break;
    case ESP_DADOS:
        p->buf[p->idx++] = b;
        if (p->idx >= p->len) p->estado = ESP_CRC0;
        break;
    case ESP_CRC0:
        p->crc_rx = b;
        p->estado = ESP_CRC1;
        break;
    case ESP_CRC1: {
        p->crc_rx |= (uint16_t)b << 8;
        uint8_t cab[2] = { p->tipo, p->len };
        uint16_t crc = proto_crc16(cab, 2, 0xFFFF);
        crc = proto_crc16(p->buf, p->len, crc);
        p->estado = ESP_SYNC0;
        if (crc == p->crc_rx) {
            p->quadros_ok++;
            return 1;
        }
        p->erros_crc++;
        break;
    }
    default:
        p->estado = ESP_SYNC0;
        break;
    }
    return 0;
}
