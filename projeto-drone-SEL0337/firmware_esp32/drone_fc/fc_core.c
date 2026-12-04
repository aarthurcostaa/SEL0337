/*
 * fc_core.c
 * Regras de operacao, maquina de estados, estimadores, controladores e mixer.
 */
#include "fc_core.h"
#include <math.h>
#include <string.h>

#define PI_F 3.14159265f

static float limitar(float v, float lo, float hi)
{
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

static float zona_morta(float v, float zm)
{
    if (fabsf(v) <= zm) return 0.0f;
    return (v > 0 ? (v - zm) : (v + zm)) / (1.0f - zm);
}

void fc_param_padrao(fc_param_t *p)
{
    memset(p, 0, sizeof(*p));
    p->massa          = 1.30f;
    p->g              = 9.81f;
    p->d_braco        = 0.159f;              /* 0,225 m x cos(45 graus), frame X */
    p->T_max          = 8.0f;
    p->u_marcha_lenta = 0.10f;
    p->u_min_voo      = 0.15f;
    p->theta_max      = 15.0f * PI_F / 180.0f;
    p->vz_sobe_max    = 1.0f;
    p->vz_desce_max   = 0.6f;
    p->z_teto         = 3.0f;
    p->z_min_incl     = 0.30f;
    p->zona_morta     = 0.08f;
    p->vz_pouso_auto  = 0.30f;
    p->adc_meio_curso = 1700.0f;
    p->adc_min_valido = 200;
    p->adc_max_valido = 3900;
    p->t_botao_armar  = 2.0f;
    p->kp_att = 2.2f;  p->ki_att = 0.6f;  p->kd_att = 0.25f;
    p->kp_z   = 3.0f;  p->ki_z   = 0.6f;  p->kd_z   = 2.6f;
    p->alfa_cf = 0.995f;
    p->l1_z    = 6.0f;
    p->l2_z    = 9.0f;
    p->t_heartbeat = 1.0f;
    p->vbat_min    = 10.5f;
}

void fc_inicializar(fc_t *fc, const fc_param_t *p)
{
    memset(fc, 0, sizeof(*fc));
    fc->p = *p;
    fc->estado = EST_DESARMADO;
    for (int i = 0; i < 4; i++) fc->pulso[i] = 1000;
}

static void mudar_estado(fc_t *fc, fc_estado_t novo)
{
    /* VOO -> POUSO_AUTO acontece no ar: os integradores guardam o ajuste de
     * pairagem (massa real, bateria) e nao podem ser zerados nessa transicao */
    bool no_ar = (fc->estado == EST_VOO && novo == EST_POUSO_AUTO);
    fc->estado = novo;
    fc->t_solo = 0.0f;
    if (!no_ar) {
        fc->int_att = 0.0f;
        fc->int_z   = 0.0f;
        fc->z_ref   = (fc->z_est > 0.0f) ? fc->z_est : 0.0f;
    }
}

void fc_passo_joystick(fc_t *fc, uint16_t adc_x, uint16_t adc_y, bool botao,
                       float vbat, uint32_t t_ms)
{
    const fc_param_t *p = &fc->p;
    const float dt = FC_DT_JOYSTICK;
    fc->t_ms = t_ms;

    /* ---------- supervisao de falhas ---------- */
    fc->t_desde_hb += dt;
    fc->vbat = (fc->vbat <= 0.0f) ? vbat : 0.95f * fc->vbat + 0.05f * vbat;

    bool joy_ok = adc_x >= p->adc_min_valido && adc_x <= p->adc_max_valido &&
                  adc_y >= p->adc_min_valido && adc_y <= p->adc_max_valido;
    fc->t_joy_invalido = joy_ok ? 0.0f : fc->t_joy_invalido + dt;
    fc->t_vbat_baixa   = (fc->vbat < p->vbat_min) ? fc->t_vbat_baixa + dt : 0.0f;

    uint8_t falhas = 0;
    if (fc->t_desde_hb > p->t_heartbeat) falhas |= FALHA_ENLACE;
    if (fc->t_joy_invalido > 0.2f)       falhas |= FALHA_JOYSTICK;
    if (fc->t_vbat_baixa > 2.0f)         falhas |= FALHA_BATERIA;
    fc->falhas = falhas;

    /* ---------- calibracao do centro (primeiras 50 amostras) ---------- */
    if (fc->n_calib < 50) {
        if (joy_ok) {
            fc->n_calib++;
            fc->joy_cx += ((float)adc_x - fc->joy_cx) / (float)fc->n_calib;
            fc->joy_cy += ((float)adc_y - fc->joy_cy) / (float)fc->n_calib;
        }
        fc->jx = fc->jy = 0.0f;
    } else if (joy_ok) {
        float rx = limitar(((float)adc_x - fc->joy_cx) / p->adc_meio_curso, -1.0f, 1.0f);
        float ry = limitar(((float)adc_y - fc->joy_cy) / p->adc_meio_curso, -1.0f, 1.0f);
        /* filtro passa-baixas (media movel exponencial) antes da zona morta */
        fc->fx += 0.3f * (rx - fc->fx);
        fc->fy += 0.3f * (ry - fc->fy);
        fc->jx = zona_morta(fc->fx, p->zona_morta);
        fc->jy = zona_morta(fc->fy, p->zona_morta);
    } else {
        fc->jx = fc->jy = 0.0f;   /* sem joystick: comando neutro */
    }

    /* ---------- botao: pressao longa ---------- */
    float t_ant = fc->t_botao;
    fc->t_botao = botao ? fc->t_botao + dt : 0.0f;
    bool pressao_longa = botao && fc->t_botao >= p->t_botao_armar && t_ant < p->t_botao_armar;

    bool centrado = (fc->jx == 0.0f) && (fc->jy == 0.0f);
    bool permite  = (fc->flags_hb & HB_PERMITE_ARMAR) && (falhas == 0) && (fc->n_calib >= 50);

    /* ---------- maquina de estados ---------- */
    switch (fc->estado) {
    case EST_DESARMADO:
        if (pressao_longa && centrado && permite) mudar_estado(fc, EST_ARMADO);
        break;
    case EST_ARMADO:
        if (pressao_longa || falhas) {
            mudar_estado(fc, EST_DESARMADO);
        } else if (fc->jy > 0.0f) {
            mudar_estado(fc, EST_VOO);           /* decolagem */
        } else {
            fc->t_solo += dt;
            if (fc->t_solo > 10.0f) mudar_estado(fc, EST_DESARMADO);
        }
        break;
    case EST_VOO:
        if (falhas) mudar_estado(fc, EST_POUSO_AUTO);
        break;
    case EST_POUSO_AUTO:
    default:
        break;
    }

    /* ---------- regras de operacao ---------- */
    fc->theta_ref = 0.0f;
    fc->vz_ref    = 0.0f;
    if (fc->estado == EST_VOO) {
        /* frente/tras: o eixo X do joystick define a inclinacao desejada */
        if (fc->z_est > p->z_min_incl) fc->theta_ref = fc->jx * p->theta_max;
        /* sobe/desce: o eixo Y define a velocidade vertical desejada */
        fc->vz_ref = (fc->jy >= 0.0f) ? fc->jy * p->vz_sobe_max : fc->jy * p->vz_desce_max;
        /* teto: a subida desacelera nos ultimos 0,5 m e para no limite */
        if (fc->vz_ref > 0.0f) {
            float lim = 1.5f * (p->z_teto - fc->z_ref);
            if (lim < 0.05f) lim = 0.0f;
            if (fc->vz_ref > lim) fc->vz_ref = lim;
        }
    } else if (fc->estado == EST_POUSO_AUTO) {
        fc->vz_ref = -p->vz_pouso_auto;
    }

    uint8_t mov = 0;
    if (fc->theta_ref > 0.0f) mov |= MOV_FRENTE;
    if (fc->theta_ref < 0.0f) mov |= MOV_TRAS;
    if (fc->vz_ref    > 0.0f) mov |= MOV_SOBE;
    if (fc->vz_ref    < 0.0f) mov |= MOV_DESCE;
    fc->movimento = mov;
}

void fc_passo_altitude(fc_t *fc, float z_baro, float z_sonar, float az)
{
    const fc_param_t *p = &fc->p;
    const float dt = FC_DT_ALTITUDE;

    /* ---------- selecao da medida: sonar perto do solo, barometro acima ---------- */
    float z_med = 0.0f;
    bool tem_medida = true;
    if (z_sonar >= 0.0f) {
        z_med = z_sonar * cosf(fc->theta_est);   /* sonar mede a distancia inclinada */
        float off = z_baro - z_med;
        if (!fc->baro_calibrado) { fc->off_baro = off; fc->baro_calibrado = true; }
        else                     { fc->off_baro += 0.02f * (off - fc->off_baro); }
    } else if (fc->baro_calibrado) {
        z_med = z_baro - fc->off_baro;           /* barometro referenciado ao solo */
    } else {
        tem_medida = false;                      /* barometro ainda sem referencia */
    }

    /* ---------- observador (acelerometro + medida de altura) ---------- */
    fc->z_est  += fc->vz_est * dt + 0.5f * az * dt * dt;
    fc->vz_est += az * dt;
    if (tem_medida) {
        float e = z_med - fc->z_est;
        fc->z_est  += p->l1_z * dt * e;
        fc->vz_est += p->l2_z * dt * e;
    }

    if (fc->estado != EST_VOO && fc->estado != EST_POUSO_AUTO) {
        fc->T_coletivo = 0.0f;
        fc->z_ref = (fc->z_est > 0.0f) ? fc->z_est : 0.0f;
        return;
    }

    /* ---------- referencia de altura: integra a velocidade comandada ---------- */
    fc->z_ref += fc->vz_ref * dt;
    fc->z_ref = limitar(fc->z_ref, fc->z_est - 0.5f, fc->z_est + 0.5f);
    fc->z_ref = limitar(fc->z_ref, 0.0f, p->z_teto);

    /* ---------- PID de altitude com feedforward da gravidade ---------- */
    float ez = fc->z_ref - fc->z_est;
    fc->int_z = limitar(fc->int_z + ez * dt, -1.0f, 1.0f);
    float a_cmd = p->kp_z * ez + p->kd_z * (fc->vz_ref - fc->vz_est) + p->ki_z * fc->int_z;
    a_cmd = limitar(a_cmd, -3.0f, 4.0f);
    float c = limitar(cosf(fc->theta_est), 0.85f, 1.0f);
    fc->T_coletivo = p->massa * (p->g + a_cmd) / c;

    /* ---------- deteccao de pouso ---------- */
    bool descendo = (fc->estado == EST_POUSO_AUTO) || (fc->vz_ref < 0.0f);
    if (descendo && fc->z_est < 0.06f && fabsf(fc->vz_est) < 0.2f) {
        fc->t_solo += dt;
        if (fc->t_solo > 1.0f) {
            mudar_estado(fc, (fc->estado == EST_VOO) ? EST_ARMADO : EST_DESARMADO);
        }
    } else {
        fc->t_solo = 0.0f;
    }
}

void fc_passo_atitude(fc_t *fc, float gyro_q, float theta_acc)
{
    const fc_param_t *p = &fc->p;
    const float dt = FC_DT_ATITUDE;

    /* ---------- filtro complementar ---------- */
    fc->q_est = gyro_q;
    fc->theta_est = p->alfa_cf * (fc->theta_est + gyro_q * dt) + (1.0f - p->alfa_cf) * theta_acc;

    float u[4];
    if (fc->estado == EST_VOO || fc->estado == EST_POUSO_AUTO) {
        /* ---------- PID de arfagem (derivada sobre a medida) ---------- */
        float e = fc->theta_ref - fc->theta_est;
        fc->int_att = limitar(fc->int_att + e * dt, -0.3f, 0.3f);
        float tau = p->kp_att * e + p->ki_att * fc->int_att - p->kd_att * fc->q_est;

        /* ---------- mixer: coletivo igual nos 4 motores, diferencial frente/tras ---------- */
        float T_min = p->T_max * p->u_min_voo * p->u_min_voo;
        float delta = tau / (4.0f * p->d_braco);
        float lim = 0.5f * (p->T_max - T_min);
        delta = limitar(delta, -lim, lim);
        float base = limitar(fc->T_coletivo / 4.0f, T_min + fabsf(delta), p->T_max - fabsf(delta));
        fc->T_motor[0] = base - delta;   /* M1 frente-esquerda */
        fc->T_motor[1] = base - delta;   /* M2 frente-direita  */
        fc->T_motor[2] = base + delta;   /* M3 tras-direita    */
        fc->T_motor[3] = base + delta;   /* M4 tras-esquerda   */
        /* empuxo proporcional ao quadrado do comando: linearizacao por raiz */
        for (int i = 0; i < 4; i++) u[i] = sqrtf(fc->T_motor[i] / p->T_max);
    } else if (fc->estado == EST_ARMADO) {
        fc->int_att = 0.0f;
        for (int i = 0; i < 4; i++) {
            u[i] = p->u_marcha_lenta;
            fc->T_motor[i] = p->T_max * u[i] * u[i];
        }
    } else {
        fc->int_att = 0.0f;
        for (int i = 0; i < 4; i++) { u[i] = 0.0f; fc->T_motor[i] = 0.0f; }
    }

    for (int i = 0; i < 4; i++) {
        float us = 1000.0f + 1000.0f * limitar(u[i], 0.0f, 1.0f);
        fc->pulso[i] = (uint16_t)(us + 0.5f);
    }
}

void fc_receber_heartbeat(fc_t *fc, const heartbeat_t *hb)
{
    fc->t_desde_hb = 0.0f;
    fc->flags_hb = hb->flags;
}

uint8_t fc_aplicar_config(fc_t *fc, const config_t *cfg)
{
    if (fc->estado == EST_VOO || fc->estado == EST_POUSO_AUTO) return 2;   /* ocupado */
    if (cfg->theta_max_cdeg < 100 || cfg->theta_max_cdeg > 2500) return 1;
    if (cfg->vz_sobe_mms  < 100 || cfg->vz_sobe_mms  > 2000)     return 1;
    if (cfg->vz_desce_mms < 100 || cfg->vz_desce_mms > 1500)     return 1;
    if (cfg->z_teto_mm    < 500 || cfg->z_teto_mm    > 30000)    return 1;
    fc->p.theta_max    = (float)cfg->theta_max_cdeg / 100.0f * PI_F / 180.0f;
    fc->p.vz_sobe_max  = (float)cfg->vz_sobe_mms / 1000.0f;
    fc->p.vz_desce_max = (float)cfg->vz_desce_mms / 1000.0f;
    fc->p.z_teto       = (float)cfg->z_teto_mm / 1000.0f;
    return 0;
}

static int16_t sat16(float v)
{
    return (int16_t)limitar(v, -32768.0f, 32767.0f);
}

void fc_telemetria(fc_t *fc, telemetria_t *tm)
{
    const float rad2cdeg = 18000.0f / PI_F;
    tm->t_ms      = fc->t_ms;
    tm->seq       = fc->seq_tm++;
    tm->estado    = (uint8_t)fc->estado;
    tm->movimento = fc->movimento;
    tm->falhas    = fc->falhas;
    tm->reservado = 0;
    tm->joy_x     = sat16(fc->jx * 1000.0f);
    tm->joy_y     = sat16(fc->jy * 1000.0f);
    tm->theta_ref = sat16(fc->theta_ref * rad2cdeg);
    tm->theta     = sat16(fc->theta_est * rad2cdeg);
    tm->z_ref     = sat16(fc->z_ref * 1000.0f);
    tm->z         = sat16(fc->z_est * 1000.0f);
    tm->vz        = sat16(fc->vz_est * 1000.0f);
    for (int i = 0; i < 4; i++) tm->pulso[i] = fc->pulso[i];
    tm->vbat_mv   = (uint16_t)limitar(fc->vbat * 1000.0f, 0.0f, 65535.0f);
}

size_t fc_tratar_quadro(fc_t *fc, uint8_t tipo, const uint8_t *buf, uint8_t len,
                        uint8_t *resp, size_t cap)
{
    if (tipo == TIPO_HEARTBEAT && len == sizeof(heartbeat_t)) {
        heartbeat_t hb;
        memcpy(&hb, buf, sizeof(hb));
        fc_receber_heartbeat(fc, &hb);
    } else if (tipo == TIPO_CONFIG && len == sizeof(config_t)) {
        config_t cfg;
        memcpy(&cfg, buf, sizeof(cfg));
        ack_t ack = { TIPO_CONFIG, fc_aplicar_config(fc, &cfg) };
        return proto_montar(TIPO_ACK, &ack, sizeof(ack), resp, cap);
    }
    return 0;
}

size_t fc_quadro_telemetria(fc_t *fc, uint8_t *saida, size_t cap)
{
    telemetria_t tm;
    fc_telemetria(fc, &tm);
    return proto_montar(TIPO_TELEMETRIA, &tm, sizeof(tm), saida, cap);
}

void fc_pulsos(const fc_t *fc, uint16_t pulso[4])
{
    for (int i = 0; i < 4; i++) pulso[i] = fc->pulso[i];
}
