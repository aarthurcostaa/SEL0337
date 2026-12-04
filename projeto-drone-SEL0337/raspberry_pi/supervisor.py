"""
supervisor.py
Aplicacao de alto nivel da Raspberry Pi 3B+.

Funcoes:
  - recebe a telemetria do ESP32 (UART, 50 Hz) e verifica integridade e perdas
  - autoriza o armamento (heartbeat com flags) e envia os limites de voo (CONFIG)
  - mostra o movimento em curso no LCD 16x2 e nos LEDs
  - grava o log de voo e o log de eventos em CSV no cartao microSD

A classe Supervisor nao depende de hardware: recebe bytes e o tempo atual,
e devolve os bytes a transmitir. Isso permite usar o mesmo codigo na
Raspberry Pi e na simulacao SIL.
"""
import argparse
import os
import signal
import threading
import time

import protocolo as pr

CABECALHO_LOG = ("t_rpi_s,t_esp_ms,seq,estado,movimento,falhas,joy_x,joy_y,"
                 "theta_ref_graus,theta_graus,z_ref_m,z_m,vz_ms,"
                 "m1_pct,m2_pct,m3_pct,m4_pct,vbat_v\n")


def texto_movimento(tm: "pr.Telemetria") -> str:
    """Traduz o estado e as flags de movimento em texto para o LCD e o log."""
    if tm.estado == pr.EST_DESARMADO:
        return "DESARMADO"
    if tm.estado == pr.EST_ARMADO:
        return "ARMADO NO SOLO"
    if tm.estado == pr.EST_POUSO_AUTO:
        return "POUSO AUTOMATICO"
    h = "FRENTE" if tm.movimento & pr.MOV_FRENTE else ("TRAS" if tm.movimento & pr.MOV_TRAS else "")
    v = "SUBINDO" if tm.movimento & pr.MOV_SOBE else ("DESCENDO" if tm.movimento & pr.MOV_DESCE else "")
    if h and v:
        t = f"{h} + {v}"
        return t if len(t) <= 16 else f"{h}+{v}"
    return h or v or "PAIRANDO"


class Supervisor:
    def __init__(self, lcd, leds, dir_log, limites=(15.0, 1.0, 0.6, 3.0), nome_sessao=None):
        self.lcd = lcd
        self.leds = leds
        self.limites = limites
        self.parser = pr.Parser()
        self.ultima = None
        self.t_ultima = None
        self.seq_hb = 0
        self.config_ok = False
        self.t_cfg = -1.0
        self.perdidos = 0
        self.sem_telemetria = False
        self.contagem = {}
        self.mov_anterior = None
        self.estado_anterior = None
        self.falhas_anteriores = 0
        self.z_max = 0.0
        self.t_voo = 0.0
        self.n_ciclo = 0

        os.makedirs(dir_log, exist_ok=True)
        nome = nome_sessao or time.strftime("%Y%m%d_%H%M%S")
        self.caminho_log = os.path.join(dir_log, f"voo_{nome}.csv")
        self.caminho_eventos = os.path.join(dir_log, f"eventos_{nome}.csv")
        self.f_log = open(self.caminho_log, "w", buffering=1 << 16)
        self.f_ev = open(self.caminho_eventos, "w", buffering=1 << 12)
        self.f_log.write(CABECALHO_LOG)
        self.f_ev.write("t_rpi_s,evento,detalhe\n")
        self.log_ok = True
        self.t_flush = 0.0
        self.t_fsync = 0.0

    # ---------------- recepcao ----------------
    def processar_bytes(self, dados: bytes, t: float):
        for tipo, payload in self.parser.alimentar(dados):
            if tipo == pr.TIPO_TELEMETRIA and len(payload) == 34:
                self._telemetria(pr.Telemetria.de_bytes(payload), t)
            elif tipo == pr.TIPO_ACK and len(payload) == 2:
                tipo_cmd, codigo = payload
                if tipo_cmd == pr.TIPO_CONFIG:
                    self.config_ok = (codigo == 0)
                    self._evento(t, "CONFIG", "aceita" if codigo == 0 else f"rejeitada codigo {codigo}")

    def _telemetria(self, tm, t):
        if self.ultima is not None:
            gap = (tm.seq - self.ultima.seq - 1) & 0xFFFF
            if gap < 1000:
                self.perdidos += gap
        if self.sem_telemetria:
            self._evento(t, "TELEMETRIA", "restabelecida")
            self.sem_telemetria = False
        if self.ultima is not None and tm.estado == pr.EST_VOO:
            self.t_voo += max(0.0, (tm.t_ms - self.ultima.t_ms) / 1000)
        self.ultima, self.t_ultima = tm, t
        self.z_max = max(self.z_max, tm.z)

        mov = texto_movimento(tm)
        if tm.estado != self.estado_anterior:
            self._evento(t, "ESTADO", pr.NOME_ESTADO.get(tm.estado, "?"))
            self.estado_anterior = tm.estado
        if mov != self.mov_anterior:
            self._evento(t, "MOVIMENTO", mov)
            self.contagem[mov] = self.contagem.get(mov, 0) + 1
            self.mov_anterior = mov
        if tm.falhas != self.falhas_anteriores:
            nomes = [n for b, n in ((pr.FALHA_ENLACE, "ENLACE"), (pr.FALHA_JOYSTICK, "JOYSTICK"),
                                    (pr.FALHA_BATERIA, "BATERIA")) if tm.falhas & b]
            self._evento(t, "FALHA", "+".join(nomes) if nomes else "nenhuma")
            self.falhas_anteriores = tm.falhas

        m = tm.potencia_pct()
        try:
            self.f_log.write(
                f"{t:.3f},{tm.t_ms},{tm.seq},{pr.NOME_ESTADO.get(tm.estado)},{mov},{tm.falhas},"
                f"{tm.joy_x:.3f},{tm.joy_y:.3f},{tm.theta_ref:.2f},{tm.theta:.2f},"
                f"{tm.z_ref:.3f},{tm.z:.3f},{tm.vz:.3f},"
                f"{m[0]:.1f},{m[1]:.1f},{m[2]:.1f},{m[3]:.1f},{tm.vbat:.2f}\n")
        except OSError:
            self.log_ok = False          # cartao cheio ou removido: bloqueia novo armamento

    def _evento(self, t, evento, detalhe):
        try:
            self.f_ev.write(f"{t:.3f},{evento},{detalhe}\n")
        except OSError:
            self.log_ok = False

    # ---------------- ciclo de 10 Hz ----------------
    def ciclo(self, t: float) -> bytes:
        self.n_ciclo += 1
        saida = b""
        fresca = self.t_ultima is not None and (t - self.t_ultima) < 0.5

        if not fresca and self.t_ultima is not None and not self.sem_telemetria:
            self.sem_telemetria = True
            self._evento(t, "TELEMETRIA", "perdida")

        # limites de voo: reenvia ate receber ACK
        if not self.config_ok and fresca and t - self.t_cfg >= 1.0:
            saida += pr.config(*self.limites)
            self.t_cfg = t

        flags = 0
        if self.log_ok:
            flags |= pr.HB_LOG_OK
        if self.log_ok and fresca and self.config_ok:
            flags |= pr.HB_PERMITE_ARMAR
        saida += pr.heartbeat(self.seq_hb, flags)
        self.seq_hb += 1

        self._atualizar_ihm(fresca)

        # politica de escrita no microSD: flush a cada 1 s, fsync a cada 5 s
        if t - self.t_flush >= 1.0:
            self.f_log.flush()
            self.f_ev.flush()
            self.t_flush = t
        if t - self.t_fsync >= 5.0:
            try:
                os.fsync(self.f_log.fileno())
                os.fsync(self.f_ev.fileno())
            except OSError:
                self.log_ok = False
            self.t_fsync = t
        return saida

    def _atualizar_ihm(self, fresca):
        if not fresca:
            self.lcd.escrever("SEM TELEMETRIA", "verificar UART")
            self.leds.definir({k: False for k in ("frente", "tras", "sobe", "desce")})
            self.leds.definir({"estado": self.n_ciclo % 2 == 0})
            return
        tm = self.ultima
        m = tm.potencia_pct()
        frente, tras = (m[0] + m[1]) / 2, (m[2] + m[3]) / 2
        self.lcd.escrever(texto_movimento(tm), f"F{frente:3.0f}% T{tras:3.0f}% {max(tm.z, 0):3.1f}m")
        piscar = self.n_ciclo % 5 < 3
        self.leds.definir({
            "frente": bool(tm.movimento & pr.MOV_FRENTE),
            "tras": bool(tm.movimento & pr.MOV_TRAS),
            "sobe": bool(tm.movimento & pr.MOV_SOBE),
            "desce": bool(tm.movimento & pr.MOV_DESCE),
            "estado": tm.estado in (pr.EST_ARMADO, pr.EST_VOO) or
                      (tm.estado == pr.EST_POUSO_AUTO and piscar),
        })

    def resumo(self) -> dict:
        return {"quadros_ok": self.parser.quadros_ok, "erros_crc": self.parser.erros_crc,
                "perdidos_seq": self.perdidos, "tempo_voo_s": round(self.t_voo, 2),
                "altura_max_m": round(self.z_max, 2), "manobras": dict(self.contagem)}

    def encerrar(self, t):
        self._evento(t, "SESSAO", f"encerrada {self.resumo()}")
        for f in (self.f_log, self.f_ev):
            f.flush()
            os.fsync(f.fileno())
            f.close()


def main():
    ap = argparse.ArgumentParser(description="Supervisor do drone (Raspberry Pi)")
    ap.add_argument("--porta", default="/dev/serial0")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--dir-log", default="/home/pi/logs_drone")
    ap.add_argument("--sem-hardware", action="store_true",
                    help="LCD e LEDs simulados no terminal (porta serial real ou pty)")
    args = ap.parse_args()

    from hal_rpi import PortaSerial, LCDI2C, LEDsGPIO, LCDSimulado, LEDsSimulados
    porta = PortaSerial(args.porta, args.baud)
    lcd, leds = (LCDSimulado(), LEDsSimulados()) if args.sem_hardware else (LCDI2C(), LEDsGPIO())
    sup = Supervisor(lcd, leds, args.dir_log)
    trava = threading.Lock()
    rodando = threading.Event()
    rodando.set()

    def leitura():                       # thread de recepcao: bloqueia em select()
        while rodando.is_set():
            dados = porta.ler(0.05)
            if dados:
                with trava:
                    sup.processar_bytes(dados, time.monotonic())

    signal.signal(signal.SIGTERM, lambda *_: rodando.clear())
    th = threading.Thread(target=leitura, daemon=True)
    th.start()
    proximo = time.monotonic()
    try:
        while rodando.is_set():
            proximo += 0.1
            with trava:
                porta.escrever(sup.ciclo(time.monotonic()))
                if args.sem_hardware:
                    print("\r[" + lcd.linhas[0] + "|" + lcd.linhas[1] + "]", end="", flush=True)
            time.sleep(max(0.0, proximo - time.monotonic()))
    except KeyboardInterrupt:
        pass
    rodando.clear()
    th.join(timeout=1)
    with trava:
        sup.encerrar(time.monotonic())
    porta.fechar()
    print("\nResumo:", sup.resumo())


if __name__ == "__main__":
    main()
