"""
sil.py
Co-simulacao software-in-the-loop (SIL) do sistema completo:

  joystick (roteiro)  ->  ADC simulado  ->  nucleo do firmware em C (compilado no PC)
  firmware  ->  pulsos dos ESCs  ->  modelo do quadrirrotor  ->  sensores simulados
  firmware  <->  canal UART simulado (115200 bit/s, com taxa de erro de bit)  <->  supervisor.py

O codigo do firmware (fc_core.c, protocolo.c) e o da Raspberry Pi (supervisor.py,
protocolo.py) sao os mesmos que iriam para o hardware. Apenas a camada de hardware
(drone_fc.ino e hal_rpi.py) e substituida por modelos.
"""
import ctypes as ct
import os
import subprocess
import sys

import numpy as np

AQUI = os.path.dirname(os.path.abspath(__file__))
RAIZ = os.path.dirname(AQUI)
DIR_FW = os.path.join(RAIZ, "firmware_esp32", "drone_fc")
sys.path.insert(0, os.path.join(RAIZ, "raspberry_pi"))

import protocolo as pr                                  # noqa: E402
from supervisor import Supervisor                       # noqa: E402
from hal_rpi import LCDSimulado, LEDsSimulados          # noqa: E402
from planta import Quadrirrotor, Sensores               # noqa: E402

BAUD = 115200


def compilar():
    """Compila o nucleo do firmware como biblioteca compartilhada."""
    os.makedirs(os.path.join(AQUI, "build"), exist_ok=True)
    saida = os.path.join(AQUI, "build", "libfc_sil.so")
    fontes = [os.path.join(DIR_FW, "fc_core.c"), os.path.join(DIR_FW, "protocolo.c"),
              os.path.join(AQUI, "sil_api.c")]
    subprocess.run(["gcc", "-std=c99", "-O2", "-Wall", "-Wextra", "-fPIC", "-shared",
                    "-I", DIR_FW, "-o", saida, *fontes, "-lm"], check=True)
    return saida


def carregar_biblioteca(caminho):
    lib = ct.CDLL(caminho)
    vp, u16, u32, f32 = ct.c_void_p, ct.c_uint16, ct.c_uint32, ct.c_float
    lib.sil_criar.restype = vp
    lib.sil_criar_parser.restype = vp
    lib.sil_destruir.argtypes = [vp]
    lib.sil_destruir_parser.argtypes = [vp]
    lib.fc_passo_joystick.argtypes = [vp, u16, u16, ct.c_bool, f32, u32]
    lib.fc_passo_altitude.argtypes = [vp, f32, f32, f32]
    lib.fc_passo_atitude.argtypes = [vp, f32, f32]
    lib.fc_pulsos.argtypes = [vp, ct.POINTER(u16 * 4)]
    lib.fc_quadro_telemetria.argtypes = [vp, ct.c_char_p, ct.c_size_t]
    lib.fc_quadro_telemetria.restype = ct.c_size_t
    lib.sil_uart_rx.argtypes = [vp, vp, ct.c_char_p, ct.c_size_t, ct.c_char_p, ct.c_size_t]
    lib.sil_uart_rx.restype = ct.c_size_t
    lib.sil_internos.argtypes = [vp, ct.POINTER(f32 * 12)]
    lib.sil_estatisticas_parser.argtypes = [vp, ct.POINTER(u32 * 3)]
    for nome in ("sil_estado", "sil_movimento", "sil_falhas"):
        getattr(lib, nome).argtypes = [vp]
        getattr(lib, nome).restype = ct.c_int
    return lib


class FirmwareSIL:
    def __init__(self, lib):
        self.lib = lib
        self.fc = lib.sil_criar()
        self.pp = lib.sil_criar_parser()
        self._p = (ct.c_uint16 * 4)()
        self._i = (ct.c_float * 12)()
        self._buf = ct.create_string_buffer(256)

    def atitude(self, q, th_acc):
        self.lib.fc_passo_atitude(self.fc, q, th_acc)

    def joystick(self, ax, ay, botao, vbat, t_ms):
        self.lib.fc_passo_joystick(self.fc, ax, ay, botao, vbat, t_ms)

    def altitude(self, z_baro, z_sonar, az):
        self.lib.fc_passo_altitude(self.fc, z_baro, z_sonar, az)

    def pulsos(self):
        self.lib.fc_pulsos(self.fc, ct.byref(self._p))
        return list(self._p)

    def telemetria(self) -> bytes:
        n = self.lib.fc_quadro_telemetria(self.fc, self._buf, 256)
        return self._buf.raw[:n]

    def uart_rx(self, dados: bytes) -> bytes:
        n = self.lib.sil_uart_rx(self.fc, self.pp, dados, len(dados), self._buf, 256)
        return self._buf.raw[:n]

    def internos(self):
        self.lib.sil_internos(self.fc, ct.byref(self._i))
        return list(self._i)

    def estatisticas_parser(self):
        e = (ct.c_uint32 * 3)()
        self.lib.sil_estatisticas_parser(self.pp, ct.byref(e))
        return {"quadros_ok": e[0], "erros_crc": e[1], "erros_len": e[2]}

    def estado(self):
        return self.lib.sil_estado(self.fc)

    def falhas(self):
        return self.lib.sil_falhas(self.fc)

    def movimento(self):
        return self.lib.sil_movimento(self.fc)

    def __del__(self):
        try:
            self.lib.sil_destruir(self.fc)
            self.lib.sil_destruir_parser(self.pp)
        except Exception:
            pass


class CanalUART:
    """Linha serial ponto a ponto: atraso de transmissao (10 bits por byte) e erros de bit."""

    def __init__(self, baud, ber, rng):
        self.baud, self.ber, self.rng = baud, ber, rng
        self.t_livre = 0.0
        self.fila = []
        self.bytes_total = 0

    def enviar(self, dados: bytes, t: float):
        if not dados:
            return
        inicio = max(t, self.t_livre)
        fim = inicio + len(dados) * 10 / self.baud
        self.t_livre = fim
        self.bytes_total += len(dados)
        if self.ber > 0:
            arr = np.frombuffer(dados, dtype=np.uint8).copy()
            bits = np.unpackbits(arr)
            erros = self.rng.random(bits.size) < self.ber
            bits ^= erros.astype(np.uint8)
            dados = np.packbits(bits).tobytes()
        self.fila.append((fim, dados))

    def receber(self, t: float) -> bytes:
        prontos = [d for (tf, d) in self.fila if tf <= t]
        self.fila = [(tf, d) for (tf, d) in self.fila if tf > t]
        return b"".join(prontos)


def roteiro_por_trechos(trechos):
    """trechos: lista de (t_ini, t_fim, jx, jy, botao). Fora deles: joystick centrado."""
    def f(t):
        for t0, t1, jx, jy, b in trechos:
            if t0 <= t < t1:
                return jx, jy, b
        return 0.0, 0.0, False
    return f


def simular(lib, roteiro, duracao, ber=0.0, falha=None, t_falha=None, semente=7,
            dir_log=None, nome="sessao", ihm_em=()):
    rng = np.random.default_rng(semente)
    planta = Quadrirrotor()
    sens = Sensores(rng)
    fw = FirmwareSIL(lib)
    lcd, leds = LCDSimulado(), LEDsSimulados()
    sup = Supervisor(lcd, leds, dir_log or os.path.join(AQUI, "saida"), nome_sessao=nome)
    tx = CanalUART(BAUD, ber, rng)      # ESP32 -> RPi
    rx = CanalUART(BAUD, ber, rng)      # RPi -> ESP32

    dt = 0.001
    n = int(round(duracao / dt))
    az_acum, n_az = 0.0, 0
    rpi_ativa = True
    reg = []
    ihm = []
    ihm_em = sorted(ihm_em)
    falhas_vistas = 0

    for k in range(n):
        t = k * dt
        if falha == "enlace" and t_falha is not None and t >= t_falha:
            rpi_ativa = False

        # ---------------- ESP32: tarefas periodicas ----------------
        if k % 2 == 0:                                            # 500 Hz
            fw.atitude(sens.gyro(planta.q), sens.theta_acc(planta.theta))
            az_acum += sens.az(planta.acc[1])
            n_az += 1
        if k % 10 == 0:                                           # 100 Hz
            jx, jy, botao = roteiro(t)
            desconectado = falha == "joystick" and t >= t_falha
            ax, ay = sens.joystick(jx, jy, desconectado)
            queda = 2.0 if (falha == "bateria" and t >= t_falha) else 0.0
            vb = sens.vbat(t, planta.empuxos.sum(), queda)
            fw.joystick(ax, ay, botao, vb, int(t * 1000))
        if k % 50 == 0:                                           # 20 Hz
            sens.atualizar_sonar(planta.z, planta.theta)
        if k % 20 == 0:                                           # 50 Hz
            fw.altitude(sens.baro(planta.z), sens.sonar, az_acum / max(n_az, 1))
            az_acum, n_az = 0.0, 0
            recebido = rx.receber(t)
            if recebido:
                tx.enviar(fw.uart_rx(recebido), t)                # ACK, se houver
            tx.enviar(fw.telemetria(), t)

        # ---------------- Raspberry Pi ----------------
        chegou = tx.receber(t)
        if rpi_ativa:
            if chegou:
                sup.processar_bytes(chegou, t)
            if k % 100 == 0:                                      # 10 Hz
                rx.enviar(sup.ciclo(t), t)
                if ihm_em and t >= ihm_em[0] - 1e-9:
                    ihm.append((t, list(lcd.linhas), dict(leds.estados)))
                    ihm_em.pop(0)

        # ---------------- planta ----------------
        pulsos = fw.pulsos()
        planta.passo(pulsos, dt)
        falhas_vistas |= fw.falhas()

        if k % 10 == 0:                                           # registro a 100 Hz
            i = fw.internos()
            jx, jy, botao = roteiro(t)
            reg.append([t, planta.x, planta.vx, planta.z, planta.vz, planta.theta,
                        jx, jy, float(botao), *i, *pulsos, fw.movimento(), fw.falhas()])

    sup.encerrar(duracao)
    colunas = ["t", "x", "vx", "z", "vz", "theta", "jx", "jy", "botao",
               "theta_ref", "theta_est", "z_ref", "z_est", "vz_ref", "vz_est", "T_col",
               "T1", "T2", "T3", "T4", "estado", "p1", "p2", "p3", "p4", "mov", "falhas"]
    dados = {c: np.array([r[j] for r in reg]) for j, c in enumerate(colunas)}
    return {
        "dados": dados,
        "supervisor": sup.resumo(),
        "parser_esp32": fw.estatisticas_parser(),
        "bytes_tx": tx.bytes_total,
        "bytes_rx": rx.bytes_total,
        "ihm": ihm,
        "log": sup.caminho_log,
        "eventos": sup.caminho_eventos,
        "falhas_vistas": falhas_vistas,
        "duracao": duracao,
    }
