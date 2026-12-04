/*
 * sil_api.c
 * Funcoes auxiliares para usar o nucleo do firmware a partir do Python (ctypes)
 * na simulacao software-in-the-loop. Nao faz parte do firmware.
 */
#include <stdlib.h>
#include "fc_core.h"
#include "protocolo.h"

fc_t *sil_criar(void)
{
    fc_t *fc = (fc_t *)malloc(sizeof(fc_t));
    fc_param_t p;
    fc_param_padrao(&p);
    fc_inicializar(fc, &p);
    return fc;
}

void sil_destruir(fc_t *fc) { free(fc); }

proto_parser_t *sil_criar_parser(void)
{
    proto_parser_t *pp = (proto_parser_t *)malloc(sizeof(proto_parser_t));
    proto_parser_init(pp);
    return pp;
}

void sil_destruir_parser(proto_parser_t *pp) { free(pp); }

/* Mesmo laco da tarefaComunicacao: bytes recebidos -> quadros -> respostas */
size_t sil_uart_rx(fc_t *fc, proto_parser_t *pp, const uint8_t *dados, size_t n,
                   uint8_t *resp, size_t cap)
{
    size_t total = 0;
    for (size_t i = 0; i < n; i++) {
        if (proto_parser_byte(pp, dados[i])) {
            total += fc_tratar_quadro(fc, pp->tipo, pp->buf, pp->len, resp + total, cap - total);
        }
    }
    return total;
}

void sil_estatisticas_parser(const proto_parser_t *pp, uint32_t out[3])
{
    out[0] = pp->quadros_ok;
    out[1] = pp->erros_crc;
    out[2] = pp->erros_len;
}

/* Variaveis internas para os graficos */
void sil_internos(const fc_t *fc, float out[12])
{
    out[0] = fc->theta_ref;
    out[1] = fc->theta_est;
    out[2] = fc->z_ref;
    out[3] = fc->z_est;
    out[4] = fc->vz_ref;
    out[5] = fc->vz_est;
    out[6] = fc->T_coletivo;
    for (int i = 0; i < 4; i++) out[7 + i] = fc->T_motor[i];
    out[11] = (float)fc->estado;
}

int sil_estado(const fc_t *fc) { return (int)fc->estado; }
int sil_movimento(const fc_t *fc) { return (int)fc->movimento; }
int sil_falhas(const fc_t *fc) { return (int)fc->falhas; }
