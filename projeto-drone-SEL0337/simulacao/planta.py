"""
planta.py
Modelo longitudinal (plano x-z) do quadrirrotor em configuracao X e modelos dos sensores.

Estados: x, vx, z, vz, theta, q e o empuxo T_i de cada motor (atraso de primeira ordem).
theta > 0 indica nariz para baixo, o que inclina o empuxo para frente.

    m * ddx    = F sin(theta) - cx * vx |vx| - cr * vx   (arrasto do corpo e dos rotores)
    m * ddz    = F cos(theta) - m g - cz * vz |vz|
    Iyy * ddth = d (T3 + T4 - T1 - T2) - cq * q
    dT_i/dt    = (T_max u_i^2 - T_i) / tau_m,   u_i = (pulso_i - 1000) / 1000
"""
import numpy as np


class Quadrirrotor:
    def __init__(self, massa=1.36, Iyy=0.015, d=0.159, T_max=7.8, tau_m=0.035,
                 cx=0.05, cr=0.35, cz=0.15, cq=0.002, g=9.81):
        # massa e T_max diferem levemente dos valores usados no firmware (1,30 kg e 8,0 N)
        # para que o controle seja avaliado com erro de modelo
        self.m, self.I, self.d, self.Tm, self.tau = massa, Iyy, d, T_max, tau_m
        self.cx, self.cr, self.cz, self.cq, self.g = cx, cr, cz, cq, g
        self.s = np.zeros(10)          # x vx z vz th q T1 T2 T3 T4
        self.acc = np.zeros(2)         # ddx, ddz (para o acelerometro)

    def _deriv(self, s, u):
        x, vx, z, vz, th, q = s[:6]
        T = s[6:10]
        F = T.sum()
        ddx = (F * np.sin(th) - self.cx * vx * abs(vx) - self.cr * vx) / self.m
        ddz = (F * np.cos(th) - self.m * self.g - self.cz * vz * abs(vz)) / self.m
        ddth = (self.d * (T[2] + T[3] - T[0] - T[1]) - self.cq * q) / self.I
        dT = (self.Tm * u ** 2 - T) / self.tau
        return np.concatenate(([vx, ddx, vz, ddz, q, ddth], dT))

    def passo(self, pulsos, dt):
        u = np.clip((np.asarray(pulsos, float) - 1000.0) / 1000.0, 0.0, 1.0)
        s = self.s
        k1 = self._deriv(s, u)
        k2 = self._deriv(s + 0.5 * dt * k1, u)
        k3 = self._deriv(s + 0.5 * dt * k2, u)
        k4 = self._deriv(s + dt * k3, u)
        novo = s + dt / 6.0 * (k1 + 2 * k2 + 2 * k3 + k4)
        # contato com o solo: apoio sem rebote, atrito horizontal e corpo nivelado
        if novo[2] <= 0.0:
            novo[2] = 0.0
            novo[3] = max(novo[3], 0.0)
            novo[1] *= 0.9
            novo[4] *= 0.9
            novo[5] = 0.0
        self.acc = np.array([(novo[1] - s[1]) / dt, (novo[3] - s[3]) / dt])
        self.s = novo

    @property
    def x(self): return self.s[0]
    @property
    def vx(self): return self.s[1]
    @property
    def z(self): return self.s[2]
    @property
    def vz(self): return self.s[3]
    @property
    def theta(self): return self.s[4]
    @property
    def q(self): return self.s[5]
    @property
    def empuxos(self): return self.s[6:10]


class Sensores:
    """Ruidos e taxas inspirados nas folhas de dados do MPU-6050, BME280 e HC-SR04."""

    def __init__(self, rng):
        self.rng = rng
        self.bias_gyro = np.deg2rad(0.2)       # residual apos a calibracao de boot
        self.baro_offset = 812.4               # altitude barometrica do local (m)
        self.sonar = 0.0
        self.offset_joy = (25.0, -18.0)        # centro mecanico fora de 2048

    def gyro(self, q):
        return q + self.bias_gyro + self.rng.normal(0, np.deg2rad(0.3))

    def theta_acc(self, theta):
        return theta + self.rng.normal(0, np.deg2rad(0.8))

    def az(self, ddz):
        return ddz + self.rng.normal(0, 0.25)

    def baro(self, z):
        return self.baro_offset + z + self.rng.normal(0, 0.20)

    def atualizar_sonar(self, z, theta):
        """Chamado a 20 Hz. Devolve a altura acima do trem de pouso ou -1 se invalida."""
        if z > 3.0 or self.rng.random() < 0.02:     # fora do alcance ou eco perdido
            self.sonar = -1.0
        else:
            self.sonar = max(z / np.cos(theta) + self.rng.normal(0, 0.005), 0.0)
        return self.sonar

    def joystick(self, jx, jy, desconectado=False):
        if desconectado:
            return 4095, 4095
        ax = 2048 + self.offset_joy[0] + 1700 * jx + self.rng.normal(0, 5)
        ay = 2048 + self.offset_joy[1] + 1700 * jy + self.rng.normal(0, 5)
        return int(np.clip(ax, 0, 4095)), int(np.clip(ay, 0, 4095))

    def vbat(self, t, empuxo_total, queda_extra=0.0):
        return 12.45 - 0.004 * t - 0.035 * empuxo_total - queda_extra + self.rng.normal(0, 0.02)
