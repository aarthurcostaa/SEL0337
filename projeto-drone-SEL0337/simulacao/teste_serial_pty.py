"""
teste_serial_pty.py
Teste de integracao do supervisor.py "de verdade" (processo separado, porta serial
via termios) contra o nucleo do firmware, ligados por um pseudo-terminal (pty)
que faz o papel do cabo UART entre a Raspberry Pi e o ESP32.

  python3 teste_serial_pty.py

Verifica: envio de CONFIG e recepcao do ACK, heartbeats a 10 Hz com as flags de
log e de permissao, armamento por pressao longa e gravacao dos arquivos de log.
"""
import os
import pty
import struct
import subprocess
import sys
import time
import tty

AQUI = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, AQUI)
sys.path.insert(0, os.path.join(os.path.dirname(AQUI), "raspberry_pi"))

import protocolo as pr   # noqa: E402
import sil               # noqa: E402


def main():
    lib = sil.carregar_biblioteca(sil.compilar())
    fw = sil.FirmwareSIL(lib)
    mestre, escravo = pty.openpty()
    tty.setraw(mestre)
    os.set_blocking(mestre, False)
    dir_log = os.path.join(AQUI, "build", "log_pty")
    proc = subprocess.Popen(
        [sys.executable, "supervisor.py", "--porta", os.ttyname(escravo), "--dir-log", dir_log,
         "--sem-hardware"],
        cwd=os.path.join(os.path.dirname(AQUI), "raspberry_pi"),
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT)

    recebidos = b""
    t0 = time.monotonic()
    while time.monotonic() - t0 < 4.0:            # laco de 50 Hz do lado "ESP32"
        t = time.monotonic() - t0
        for _ in range(2):                         # joystick a 100 Hz, botao apos 1,5 s
            fw.joystick(2073, 2030, t > 1.5, 12.0, int(t * 1000))
        fw.altitude(812.4, 0.0, 0.0)
        os.write(mestre, fw.telemetria())
        try:
            dados = os.read(mestre, 4096)
            recebidos += dados
            resposta = fw.uart_rx(dados)
            if resposta:
                os.write(mestre, resposta)
        except BlockingIOError:
            pass
        time.sleep(0.02)

    proc.terminate()
    saida = proc.communicate(timeout=5)[0].decode()
    quadros = pr.Parser().alimentar(recebidos)
    hbs = [p for tipo, p in quadros if tipo == pr.TIPO_HEARTBEAT]
    cfgs = [p for tipo, p in quadros if tipo == pr.TIPO_CONFIG]
    flags = struct.unpack(pr.FMT_HEARTBEAT, hbs[-1])[1] if hbs else 0

    ok = (len(cfgs) >= 1 and len(hbs) >= 30 and flags == (pr.HB_LOG_OK | pr.HB_PERMITE_ARMAR)
          and fw.estado() == pr.EST_ARMADO)
    print(saida.strip().splitlines()[-1])
    print(f"heartbeats recebidos: {len(hbs)}, CONFIG: {len(cfgs)}, flags: {flags}, "
          f"estado do firmware: {pr.NOME_ESTADO[fw.estado()]}")
    print("arquivos de log:", sorted(os.listdir(dir_log))[-2:])
    print("RESULTADO:", "OK" if ok else "FALHOU")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
