"""
hal_rpi.py
Camada de hardware da Raspberry Pi 3B+ e versoes simuladas dos mesmos perifericos.

Hardware real:
  - UART  : /dev/serial0 (GPIO14 TXD, GPIO15 RXD), configurada com termios
  - LCD   : 16x2 HD44780 com adaptador I2C PCF8574 (endereco 0x27, barramento 1)
  - LEDs  : GPIO17 frente, GPIO27 tras, GPIO22 sobe, GPIO23 desce, GPIO24 estado

As classes simuladas tem a mesma interface e sao usadas na simulacao SIL.
"""
import os
import select
import termios
import time

PINOS_LED = {"frente": 17, "tras": 27, "sobe": 22, "desce": 23, "estado": 24}

_BAUDS = {9600: termios.B9600, 57600: termios.B57600, 115200: termios.B115200,
          230400: termios.B230400}


class PortaSerial:
    """UART em modo bruto usando apenas a biblioteca padrao (termios)."""

    def __init__(self, caminho="/dev/serial0", baud=115200):
        self.fd = os.open(caminho, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        attr = termios.tcgetattr(self.fd)
        attr[0] = 0                                   # iflag: sem tratamento de entrada
        attr[1] = 0                                   # oflag: sem pos-processamento
        attr[2] = termios.CS8 | termios.CREAD | termios.CLOCAL   # 8N1
        attr[3] = 0                                   # lflag: modo bruto, sem eco
        attr[4] = attr[5] = _BAUDS[baud]
        attr[6][termios.VMIN] = 0
        attr[6][termios.VTIME] = 0
        termios.tcsetattr(self.fd, termios.TCSANOW, attr)
        termios.tcflush(self.fd, termios.TCIOFLUSH)

    def ler(self, timeout=0.05) -> bytes:
        pronto, _, _ = select.select([self.fd], [], [], timeout)
        if not pronto:
            return b""
        try:
            return os.read(self.fd, 4096)
        except BlockingIOError:
            return b""

    def escrever(self, dados: bytes):
        if dados:
            os.write(self.fd, dados)

    def fechar(self):
        os.close(self.fd)


class LCDI2C:
    """HD44780 em modo 4 bits atraves de um PCF8574 (P0=RS, P2=E, P3=luz, P4-P7=D4-D7)."""

    def __init__(self, endereco=0x27, barramento=1):
        from smbus2 import SMBus          # importado aqui para o modulo rodar sem hardware
        self.bus = SMBus(barramento)
        self.end = endereco
        self.luz = 0x08
        for cmd in (0x33, 0x32, 0x28, 0x0C, 0x06, 0x01):
            self._enviar(cmd, 0)
        time.sleep(0.002)
        self.linhas = ["", ""]

    def _pulso(self, dado):
        self.bus.write_byte(self.end, dado | 0x04 | self.luz)
        time.sleep(0.0005)
        self.bus.write_byte(self.end, (dado & ~0x04) | self.luz)
        time.sleep(0.0001)

    def _enviar(self, valor, rs):
        for meio in (valor & 0xF0, (valor << 4) & 0xF0):
            self._pulso(meio | rs)

    def escrever(self, linha1: str, linha2: str):
        novas = [linha1[:16].ljust(16), linha2[:16].ljust(16)]
        for i, texto in enumerate(novas):
            if texto != self.linhas[i]:            # so reescreve o que mudou (I2C e lento)
                self._enviar(0x80 if i == 0 else 0xC0, 0)
                for ch in texto:
                    self._enviar(ord(ch), 1)
        self.linhas = novas


class LEDsGPIO:
    def __init__(self, pinos=PINOS_LED):
        from gpiozero import LED
        self.leds = {nome: LED(p) for nome, p in pinos.items()}

    def definir(self, estados: dict):
        for nome, ligado in estados.items():
            (self.leds[nome].on if ligado else self.leds[nome].off)()


class LCDSimulado:
    def __init__(self):
        self.linhas = [" " * 16, " " * 16]

    def escrever(self, linha1: str, linha2: str):
        self.linhas = [linha1[:16].ljust(16), linha2[:16].ljust(16)]


class LEDsSimulados:
    def __init__(self):
        self.estados = {nome: False for nome in PINOS_LED}

    def definir(self, estados: dict):
        self.estados.update(estados)
