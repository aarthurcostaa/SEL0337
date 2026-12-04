"""
protocolo.py
Lado Python (Raspberry Pi) do quadro serial definido em firmware_esp32/drone_fc/protocolo.h.

Quadro: 0xAA 0x55 | TIPO | LEN | PAYLOAD | CRC16 (LSB, MSB)
CRC-16/CCITT-FALSE sobre TIPO, LEN e PAYLOAD.
"""
import struct
from dataclasses import dataclass

SYNC = b"\xAA\x55"
MAX_PAYLOAD = 48

TIPO_TELEMETRIA = 0x01
TIPO_HEARTBEAT = 0x10
TIPO_CONFIG = 0x11
TIPO_ACK = 0x20

HB_LOG_OK = 0x01
HB_PERMITE_ARMAR = 0x02

EST_DESARMADO, EST_ARMADO, EST_VOO, EST_POUSO_AUTO = range(4)
NOME_ESTADO = {0: "DESARMADO", 1: "ARMADO", 2: "VOO", 3: "POUSO_AUTO"}

MOV_FRENTE, MOV_TRAS, MOV_SOBE, MOV_DESCE = 0x01, 0x02, 0x04, 0x08
FALHA_ENLACE, FALHA_JOYSTICK, FALHA_BATERIA = 0x01, 0x02, 0x04

FMT_TELEMETRIA = "<IH4B7h4HH"   # 34 bytes, igual a telemetria_t
FMT_HEARTBEAT = "<HBB"          # 4 bytes
FMT_CONFIG = "<4h"              # 8 bytes
FMT_ACK = "<BB"                 # 2 bytes
assert struct.calcsize(FMT_TELEMETRIA) == 34


def crc16(dados: bytes, crc: int = 0xFFFF) -> int:
    for b in dados:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if crc & 0x8000 else (crc << 1)
            crc &= 0xFFFF
    return crc


def montar(tipo: int, payload: bytes) -> bytes:
    if len(payload) > MAX_PAYLOAD:
        raise ValueError("payload grande demais")
    cab = bytes([tipo, len(payload)])
    crc = crc16(cab + payload)
    return SYNC + cab + payload + struct.pack("<H", crc)


@dataclass
class Telemetria:
    t_ms: int
    seq: int
    estado: int
    movimento: int
    falhas: int
    joy_x: float      # -1..1
    joy_y: float
    theta_ref: float  # graus
    theta: float      # graus
    z_ref: float      # m
    z: float          # m
    vz: float         # m/s
    pulso: tuple      # us
    vbat: float       # V

    @classmethod
    def de_bytes(cls, b: bytes) -> "Telemetria":
        (t_ms, seq, est, mov, fal, _r, jx, jy, thr, th, zr, z, vz,
         p1, p2, p3, p4, vb) = struct.unpack(FMT_TELEMETRIA, b)
        return cls(t_ms, seq, est, mov, fal, jx / 1000, jy / 1000, thr / 100, th / 100,
                   zr / 1000, z / 1000, vz / 1000, (p1, p2, p3, p4), vb / 1000)

    def potencia_pct(self):
        """Comando de cada motor em porcentagem (0 a 100)."""
        return tuple((p - 1000) / 10 for p in self.pulso)


def heartbeat(seq: int, flags: int) -> bytes:
    return montar(TIPO_HEARTBEAT, struct.pack(FMT_HEARTBEAT, seq & 0xFFFF, flags, 0))


def config(theta_max_graus: float, vz_sobe: float, vz_desce: float, z_teto: float) -> bytes:
    payload = struct.pack(FMT_CONFIG, round(theta_max_graus * 100), round(vz_sobe * 1000),
                          round(vz_desce * 1000), round(z_teto * 1000))
    return montar(TIPO_CONFIG, payload)


class Parser:
    """Analisador byte a byte com ressincronizacao (mesma logica do lado C)."""

    def __init__(self):
        self.estado = 0
        self.tipo = 0
        self.len = 0
        self.buf = bytearray()
        self.crc_rx = 0
        self.quadros_ok = 0
        self.erros_crc = 0
        self.erros_len = 0

    def alimentar(self, dados: bytes):
        """Processa bytes e devolve a lista de quadros validos (tipo, payload)."""
        saida = []
        for b in dados:
            q = self._byte(b)
            if q is not None:
                saida.append(q)
        return saida

    def _byte(self, b: int):
        e = self.estado
        if e == 0:
            if b == 0xAA:
                self.estado = 1
        elif e == 1:
            if b == 0x55:
                self.estado = 2
            elif b != 0xAA:
                self.estado = 0
        elif e == 2:
            self.tipo = b
            self.estado = 3
        elif e == 3:
            if b > MAX_PAYLOAD:
                self.erros_len += 1
                self.estado = 0
            else:
                self.len = b
                self.buf = bytearray()
                self.estado = 5 if b == 0 else 4
        elif e == 4:
            self.buf.append(b)
            if len(self.buf) >= self.len:
                self.estado = 5
        elif e == 5:
            self.crc_rx = b
            self.estado = 6
        elif e == 6:
            self.crc_rx |= b << 8
            self.estado = 0
            if crc16(bytes([self.tipo, self.len]) + bytes(self.buf)) == self.crc_rx:
                self.quadros_ok += 1
                return self.tipo, bytes(self.buf)
            self.erros_crc += 1
        return None
