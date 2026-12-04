# -*- coding: utf-8 -*-
"""
executar_cenarios.py
Roda os cenarios da simulacao SIL e gera as figuras e os numeros usados no relatorio.

  python3 executar_cenarios.py

Saidas em simulacao/resultados/: figuras (PDF e PNG), resultados.json e os logs
CSV gravados pelo supervisor (equivalentes aos arquivos do cartao microSD).
"""
import json
import os
import shutil

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt   # noqa: E402
import numpy as np                # noqa: E402

import sil                        # noqa: E402

AQUI = os.path.dirname(os.path.abspath(__file__))
DIR_RES = os.path.join(AQUI, "resultados")
DIR_LOG = os.path.join(DIR_RES, "microsd")

# paleta categorica validada (slots 1 a 3) e tintas de texto
AZUL, LARANJA, VERDE_AGUA = "#257de0", "#f47230", "#00b894"
TXT, TXT2, GRADE = "#191919", "#666666", "#e3e3e3"

plt.rcParams.update({
    "font.family": "serif", "font.serif": ["STIXGeneral", "DejaVu Serif"],
    "mathtext.fontset": "stix", "font.size": 8, "axes.titlesize": 8, "axes.labelsize": 8,
    "xtick.labelsize": 7, "ytick.labelsize": 7, "legend.fontsize": 7,
    "axes.edgecolor": TXT2, "axes.labelcolor": TXT, "xtick.color": TXT2, "ytick.color": TXT2,
    "axes.grid": True, "grid.color": GRADE, "grid.linewidth": 0.5,
    "axes.spines.top": False, "axes.spines.right": False, "lines.linewidth": 1.2,
    "legend.frameon": False, "savefig.dpi": 300,
})

# ---------------------------------------------------------------- roteiros
NOMINAL = [
    (2.0, 4.3, 0.0, 0.0, True),     # pressao longa: armar
    (5.0, 8.0, 0.0, 0.6, False),    # subir
    (11.0, 14.0, 0.6, 0.0, False),  # frente
    (14.0, 15.5, -0.6, 0.0, False), # frenagem
    (19.0, 22.0, -0.6, 0.0, False), # tras
    (22.0, 23.5, 0.6, 0.0, False),  # frenagem
    (27.0, 31.0, 0.4, 0.6, False),  # frente + subir (atinge o teto de 3 m)
    (31.0, 32.5, -0.4, 0.0, False), # frenagem
    (36.0, 45.5, 0.0, -0.7, False), # descer ate o solo
    (47.0, 49.3, 0.0, 0.0, True),   # pressao longa: desarmar
]
DUR_NOMINAL = 51.0
IHM_INSTANTES = [4.5, 6.5, 9.5, 11.1, 12.5, 20.5, 29.0, 40.0]

BASE_FALHA = [
    (2.0, 4.3, 0.0, 0.0, True),
    (5.0, 7.5, 0.0, 0.6, False),
    (15.0, 17.0, 0.7, 0.0, False),  # comando de frente durante o pouso automatico (deve ser ignorado)
    (22.0, 24.3, 0.0, 0.0, True),   # tentativa de rearmar
]
T_FALHA = 12.0
DUR_FALHA = 26.0


def salvar(fig, nome):
    for ext in ("pdf", "png"):
        fig.savefig(os.path.join(DIR_RES, f"{nome}.{ext}"), bbox_inches="tight")
    plt.close(fig)


def primeiro(t, cond, t_min=0.0):
    idx = np.where(cond & (t >= t_min))[0]
    return float(t[idx[0]]) if idx.size else None


# ---------------------------------------------------------------- figuras
def figura_nominal(r):
    d = r["dados"]
    t = d["t"]
    fig, ax = plt.subplots(3, 2, figsize=(7.16, 5.6), sharex=True)

    a = ax[0, 0]
    a.plot(t, d["jx"], color=AZUL, label="eixo X (frente/trás)")
    a.plot(t, d["jy"], color=LARANJA, linestyle=(0, (4, 1.5)), label="eixo Y (sobe/desce)")
    a.set_ylabel("joystick (normalizado)")
    a.set_ylim(-1, 1)
    a.legend(loc="lower left", ncol=2)
    a.set_title("(a) Comandos do piloto", loc="left")

    a = ax[0, 1]
    nomes = [("estado", "ARMADO/VOO"), ("frente", "FRENTE"), ("tras", "TRÁS"),
             ("sobe", "SOBE"), ("desce", "DESCE")]
    mov = d["mov"].astype(int)
    est = d["estado"].astype(int)
    sinais = {"estado": np.isin(est, (1, 2)) | (est == 3), "frente": (mov & 1) > 0,
              "tras": (mov & 2) > 0, "sobe": (mov & 4) > 0, "desce": (mov & 8) > 0}
    passo = t[1] - t[0]
    for i, (k, rot) in enumerate(nomes):
        y0 = len(nomes) - 1 - i
        s = sinais[k].astype(int)
        bordas = np.flatnonzero(np.diff(np.concatenate(([0], s, [0]))))
        trechos = [(t[0] + b0 * passo, (b1 - b0) * passo) for b0, b1 in zip(bordas[::2], bordas[1::2])]
        a.broken_barh(trechos, (y0, 0.7), facecolor=AZUL, linewidth=0)
        a.text(-0.6, y0 + 0.35, rot, ha="right", va="center", fontsize=6.5, color=TXT)
    a.set_yticks([])
    a.set_ylim(-0.2, len(nomes))
    a.grid(visible=False)
    a.set_title("(b) LEDs acionados pela Raspberry Pi", loc="left")

    a = ax[1, 0]
    a.plot(t, np.rad2deg(d["theta_ref"]), color=TXT2, linestyle=(0, (3, 1.5)), label=r"$\theta_{ref}$")
    a.plot(t, np.rad2deg(d["theta"]), color=AZUL, label=r"$\theta$ (planta)")
    a.set_ylabel("arfagem (graus)")
    a.legend(loc="upper right", ncol=2)
    a.set_title("(c) Inclinação comandada e obtida", loc="left")

    a = ax[1, 1]
    a.plot(t, d["z_ref"], color=TXT2, linestyle=(0, (3, 1.5)), label=r"$z_{ref}$")
    a.plot(t, d["z"], color=AZUL, label=r"$z$ (planta)")
    a.axhline(3.0, color=LARANJA, linewidth=0.8, linestyle=(0, (1, 1.5)))
    a.text(0.5, 3.07, "teto 3 m", fontsize=6.5, color=TXT2)
    a.set_ylabel("altura (m)")
    a.set_ylim(-0.1, 3.4)
    a.legend(loc="upper left", ncol=2, bbox_to_anchor=(0.0, 0.86))
    a.set_title("(d) Altura comandada e obtida", loc="left")

    a = ax[2, 0]
    a.plot(t, d["x"], color=AZUL)
    a.set_ylabel("posição horizontal $x$ (m)")
    a.set_xlabel("tempo (s)")
    a.set_title("(e) Deslocamento para frente e para trás", loc="left")

    a = ax[2, 1]
    frente = (d["p1"] + d["p2"]) / 2 / 10 - 100
    tras = (d["p3"] + d["p4"]) / 2 / 10 - 100
    a.plot(t, frente, color=AZUL, label="M1 e M2 (dianteiros)")
    a.plot(t, tras, color=LARANJA, linestyle=(0, (4, 1.5)), label="M3 e M4 (traseiros)")
    a.set_ylabel("comando do motor (%)")
    a.set_xlabel("tempo (s)")
    a.set_ylim(-3, 100)
    a.legend(loc="lower center", ncol=1)
    a.set_title("(f) Comando enviado aos ESCs", loc="left")

    for a in ax.flat:
        a.set_xlim(0, t[-1])
    fig.tight_layout(h_pad=0.8, w_pad=1.2)
    salvar(fig, "fig_voo_nominal")


def figura_transicao(r):
    d = r["dados"]
    t = d["t"]
    m = (t >= 10.5) & (t <= 16.5)
    fig, ax = plt.subplots(2, 1, figsize=(3.5, 3.0), sharex=True)
    a = ax[0]
    a.plot(t[m], np.rad2deg(d["theta_ref"][m]), color=TXT2, linestyle=(0, (3, 1.5)), label=r"$\theta_{ref}$")
    a.plot(t[m], np.rad2deg(d["theta"][m]), color=AZUL, label=r"$\theta$")
    a.set_ylabel("arfagem (graus)")
    a.legend(loc="lower left", ncol=2)
    a = ax[1]
    a.plot(t[m], (d["T1"][m] + d["T2"][m]), color=AZUL, label="dianteiros (M1+M2)")
    a.plot(t[m], (d["T3"][m] + d["T4"][m]), color=LARANJA, linestyle=(0, (4, 1.5)), label="traseiros (M3+M4)")
    a.set_ylabel("empuxo comandado (N)")
    a.set_xlabel("tempo (s)")
    a.legend(loc="lower left", ncol=1)
    for txt, x in (("início\nda frente", 11.05), ("frenagem", 14.05)):
        a.annotate(txt, xy=(x, 7.6), fontsize=6.5, color=TXT2)
    fig.tight_layout(h_pad=0.5)
    salvar(fig, "fig_transicao_frente")


def figura_ihm(r):
    snaps = r["ihm"]
    fig, axs = plt.subplots(4, 2, figsize=(3.5, 4.1))
    cores_led = [("frente", "F"), ("tras", "T"), ("sobe", "S"), ("desce", "D"), ("estado", "E")]
    for a, (t, linhas, leds) in zip(axs.flat, snaps):
        a.set_xlim(0, 10)
        a.set_ylim(0, 6.2)
        a.axis("off")
        a.add_patch(plt.Rectangle((0.1, 2.0), 9.8, 3.6, color="#2f5d1e"))
        a.add_patch(plt.Rectangle((0.4, 2.25), 9.2, 3.1, color="#9bc53d"))
        for i, ln in enumerate(linhas):
            a.text(0.6, 4.55 - 1.35 * i, ln.replace(" ", " "), family="DejaVu Sans Mono",
                   fontsize=5.6, color="#10240a", va="center")
        for j, (k, rot) in enumerate(cores_led):
            x = 1.2 + j * 1.9
            ligado = leds.get(k, False)
            a.add_patch(plt.Circle((x, 1.05), 0.42, facecolor=AZUL if ligado else "white",
                                   edgecolor=TXT2, linewidth=0.6))
            a.text(x, 0.15, rot, ha="center", va="center", fontsize=5.5, color=TXT2)
        a.set_title(f"t = {t:.1f} s", fontsize=7, pad=1)
    fig.tight_layout(h_pad=0.3, w_pad=0.3)
    salvar(fig, "fig_ihm_lcd_leds")


def figura_falhas(res_falhas):
    fig, ax = plt.subplots(1, 1, figsize=(3.5, 2.1))
    estilos = {"enlace": (AZUL, "-"), "joystick": (LARANJA, (0, (4, 1.5))),
               "bateria": (VERDE_AGUA, (0, (1, 1.2)))}
    rotulos = {"enlace": "heartbeat perdido", "joystick": "joystick solto",
               "bateria": "bateria baixa"}
    for nome, r in res_falhas.items():
        d = r["dados"]
        cor, ls = estilos[nome]
        ax.plot(d["t"], d["z"], color=cor, linestyle=ls, label=rotulos[nome])
    ax.axvline(T_FALHA, color=TXT2, linewidth=0.8, linestyle=(0, (2, 2)))
    ax.text(T_FALHA - 0.3, 1.78, "falha injetada", fontsize=6.5, color=TXT2, ha="right")
    ax.set_xlabel("tempo (s)")
    ax.set_ylabel("altura (m)")
    ax.set_xlim(0, DUR_FALHA)
    ax.set_ylim(-0.05, 1.95)
    ax.legend(loc="upper right")
    fig.tight_layout()
    salvar(fig, "fig_falhas")


# ---------------------------------------------------------------- execucao
def main():
    if os.path.isdir(DIR_RES):
        shutil.rmtree(DIR_RES)
    os.makedirs(DIR_LOG)
    lib = sil.carregar_biblioteca(sil.compilar())
    resultados = {}

    # 1) voo nominal
    r = sil.simular(lib, sil.roteiro_por_trechos(NOMINAL), DUR_NOMINAL, dir_log=DIR_LOG,
                    nome="nominal", ihm_em=IHM_INSTANTES)
    d = r["dados"]
    t = d["t"]
    em_voo = d["estado"] == 2
    err_th = np.rad2deg(d["theta_ref"] - d["theta"])[em_voo & (t > 6)]
    err_z = (d["z_ref"] - d["z"])[em_voo]
    resultados["nominal"] = {
        "supervisor": r["supervisor"], "parser_esp32": r["parser_esp32"],
        "uso_uart_tx_pct": 100 * r["bytes_tx"] * 10 / (sil.BAUD * DUR_NOMINAL),
        "uso_uart_rx_pct": 100 * r["bytes_rx"] * 10 / (sil.BAUD * DUR_NOMINAL),
        "t_armado": primeiro(t, d["estado"] == 1),
        "t_decolagem": primeiro(t, d["estado"] == 2),
        "t_pouso": primeiro(t, d["estado"] == 1, 40.0),
        "t_desarmado": primeiro(t, d["estado"] == 0, 40.0),
        "x_max": float(d["x"].max()), "x_min": float(d["x"].min()),
        "vx_max": float(np.abs(d["vx"]).max()),
        "z_max": float(d["z"].max()),
        "theta_max_graus": float(np.rad2deg(np.abs(d["theta"]).max())),
        "rms_erro_theta_graus": float(np.sqrt(np.mean(err_th ** 2))),
        "rms_erro_z_m": float(np.sqrt(np.mean(err_z ** 2))),
        "pulso_pairando_us": float(np.median(d["p1"][(t > 9) & (t < 11)])),
        "dif_max_empuxo_N": float(np.max(np.abs((d["T3"] + d["T4"]) - (d["T1"] + d["T2"])))),
        "dif_regime_frente_N": float(np.mean(((d["T3"] + d["T4"]) - (d["T1"] + d["T2"]))[(t > 12.5) & (t < 14)])),
        "ihm": [(tt, l, e) for tt, l, e in r["ihm"]],
    }
    figura_nominal(r)
    figura_transicao(r)
    figura_ihm(r)

    # 2) cenarios de falha
    res_f = {}
    resultados["falhas"] = {}
    bits = {"enlace": 1, "joystick": 2, "bateria": 4}
    for nome in ("enlace", "joystick", "bateria"):
        rf = sil.simular(lib, sil.roteiro_por_trechos(BASE_FALHA), DUR_FALHA, falha=nome,
                         t_falha=T_FALHA, dir_log=DIR_LOG, nome=f"falha_{nome}")
        res_f[nome] = rf
        df = rf["dados"]
        tf = df["t"]
        t_det = primeiro(tf, (df["falhas"].astype(int) & bits[nome]) > 0, T_FALHA)
        t_pa = primeiro(tf, df["estado"] == 3, T_FALHA)
        t_solo = primeiro(tf, df["estado"] == 0, T_FALHA)
        pos = (tf > T_FALHA) & (df["estado"] == 3)
        resultados["falhas"][nome] = {
            "deteccao_s": None if t_det is None else round(t_det - T_FALHA, 3),
            "inicio_pouso_s": None if t_pa is None else round(t_pa - T_FALHA, 3),
            "desarme_s": None if t_solo is None else round(t_solo - T_FALHA, 3),
            "theta_max_descida_graus": float(np.rad2deg(np.abs(df["theta"][pos]).max())) if pos.any() else None,
            "deriva_x_m": float(df["x"][-1] - df["x"][tf <= T_FALHA][-1]),
            "rearmou_apos_falha": bool(((df["estado"] == 1) & (tf > 20)).any()),
            "vz_descida_media": float(np.mean(df["vz"][pos & (df["z"] > 0.2)])) if pos.any() else None,
        }
    figura_falhas(res_f)

    # 3) robustez do enlace UART a erros de bit
    resultados["ber"] = []
    for ber in (0.0, 1e-5, 1e-4, 1e-3):
        rb = sil.simular(lib, sil.roteiro_por_trechos(NOMINAL), DUR_NOMINAL, ber=ber,
                         dir_log=os.path.join(AQUI, "build", "log_ber"), nome=f"ber_{ber:g}")
        s = rb["supervisor"]
        total = s["quadros_ok"] + s["perdidos_seq"]
        resultados["ber"].append({
            "ber": ber,
            "tm_ok": s["quadros_ok"], "tm_perdidos": s["perdidos_seq"], "tm_crc": s["erros_crc"],
            "taxa_perda_tm_pct": 100 * s["perdidos_seq"] / max(total, 1),
            "teorico_perda_tm_pct": 100 * (1 - (1 - ber) ** (40 * 8)),
            "hb_ok": rb["parser_esp32"]["quadros_ok"], "hb_crc": rb["parser_esp32"]["erros_crc"],
            "falha_enlace": bool(rb["falhas_vistas"] & 1),
            "concluiu_voo": bool(rb["dados"]["estado"][-1] == 0 and rb["dados"]["z"].max() > 2.9),
        })

    with open(os.path.join(DIR_RES, "resultados.json"), "w") as f:
        json.dump(resultados, f, indent=2, ensure_ascii=False)
    print(json.dumps({k: v for k, v in resultados.items()}, indent=1, ensure_ascii=False, default=str))


if __name__ == "__main__":
    main()
