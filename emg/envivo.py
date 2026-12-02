"""Recepción en vivo desde la ESP32 (DevKit o C3, por USB; C3 también por Bluetooth BLE) y simulador.

Protocolo (ver firmware/esp32_emg/esp32_emg.ino):
  ESP32 -> PC : líneas "t_us,tfl_mV,aductor_mV,marca"
  PC -> ESP32 : 'S' iniciar envío, 'P' pausar, 'B' pitido + marca de inicio
"""
from __future__ import annotations

import asyncio
import threading
import time
from collections import deque

import numpy as np

ENCABEZADO = "t_us,tfl_mV,aductor_mV,marca"


class Receptor:
    """Lee muestras en un hilo aparte y las guarda en un búfer circular y, si se graba, en una lista."""

    def __init__(self, segundos_buffer=10, fs_esperada=2000):
        self.buf = deque(maxlen=int(segundos_buffer * fs_esperada))
        self.grabacion = []
        self.grabando = False
        self.armado = False          # "Grabar" presionado: espera el primer pitido para empezar
        self.completa = False        # la toma llegó a su duración y se detuvo sola
        self.duracion = None         # segundos a grabar desde el pitido (None = sin límite)
        self.pre = 2.0               # segundos que se conservan antes del pitido
        self.t_inicio = None
        self.toma = None
        self.activo = False
        self.error = None
        self.muestras = 0
        self._lock = threading.Lock()
        self._hilo = None

    # --- interfaz común
    def iniciar(self):
        self.activo = True
        self._hilo = threading.Thread(target=self._bucle, daemon=True)
        self._hilo.start()

    def detener(self):
        self.activo = False

    def marcar(self):
        """Pide un pitido + marca de inicio."""

    def _agregar(self, fila):
        with self._lock:
            self._agregar_sin_lock(fila)

    def _agregar_varios(self, filas):
        with self._lock:
            for f in filas:
                self._agregar_sin_lock(f)

    def _agregar_sin_lock(self, fila):
        if True:
            self.buf.append(fila)
            self.muestras += 1
            if self.armado and fila[3] == 1:
                # primer pitido: arranca la grabación conservando los segundos previos
                n_pre = int(self.pre * 2000) + 1
                self.grabacion = list(self.buf)[-n_pre:]
                self.t_inicio = fila[0]
                self.armado, self.grabando = False, True
            elif self.grabando:
                self.grabacion.append(fila)
                if self.duracion and (fila[0] - self.t_inicio) >= self.duracion * 1e6:
                    self.grabando, self.completa = False, True

    def limpiar(self):
        """Borra lo que se ve en pantalla (no afecta una grabación en curso)."""
        with self._lock:
            self.buf.clear()
            self.muestras = 0

    def ventana(self):
        with self._lock:
            return np.array(self.buf) if self.buf else np.empty((0, 4))

    def armar(self, toma, duracion, pre=2.0):
        """Deja lista la grabación: empieza sola con el siguiente pitido y se detiene a los `duracion` s."""
        with self._lock:
            self.grabacion, self.toma, self.duracion, self.pre = [], toma, duracion, pre
            self.t_inicio, self.completa, self.grabando, self.armado = None, False, False, True

    def iniciar_grabacion(self):
        """Grabación inmediata, sin esperar pitido ni límite de tiempo."""
        with self._lock:
            self.grabacion, self.duracion, self.completa, self.armado = [], None, False, False
            self.t_inicio = self.buf[-1][0] if self.buf else 0
            self.grabando = True

    def transcurrido(self):
        with self._lock:
            if not (self.grabando or self.completa) or not self.grabacion or self.t_inicio is None:
                return 0.0
            return (self.grabacion[-1][0] - self.t_inicio) / 1e6

    def detener_grabacion(self):
        with self._lock:
            self.grabando = self.armado = self.completa = False
            return list(self.grabacion)

    @staticmethod
    def a_csv(filas):
        lineas = [ENCABEZADO] + [f"{int(t)},{a:.1f},{b:.1f},{int(m)}" for t, a, b, m in filas]
        return "\n".join(lineas) + "\n"


class ReceptorSerie(Receptor):
    def __init__(self, puerto, baudios=921600, **kw):
        super().__init__(**kw)
        self.puerto, self.baudios, self.ser = puerto, baudios, None

    def _bucle(self):
        import serial
        try:
            # Abrir sin mover DTR/RTS para no reiniciar la ESP32 DevKit; si aun así se reinicia,
            # se espera a que arranque y se repite la orden de inicio hasta recibir datos.
            self.ser = serial.Serial()
            self.ser.port, self.ser.baudrate, self.ser.timeout = self.puerto, self.baudios, 0.5
            self.ser.dtr = False
            self.ser.rts = False
            self.ser.open()
            time.sleep(1.5)
            self.ser.reset_input_buffer()
            self.ser.write(b"S")
            ultimo_s = time.time()
            resto = b""
            while self.activo:
                if self.muestras == 0 and time.time() - ultimo_s > 2:
                    self.ser.write(b"S")
                    ultimo_s = time.time()
                # Leer en bloques (todo lo que haya llegado) en lugar de línea por línea:
                # evita que se acumule retraso cuando la computadora está ocupada dibujando.
                n = self.ser.in_waiting
                datos = self.ser.read(n if n else 1)
                if not datos:
                    continue
                lineas = (resto + datos).split(b"\n")
                resto = lineas.pop()
                filas = []
                for linea in lineas:
                    partes = linea.strip().split(b",")
                    if len(partes) != 4 or partes[0][:1] in (b"t", b"#"):
                        continue
                    try:
                        filas.append(tuple(float(v) for v in partes))
                    except ValueError:
                        continue
                if filas:
                    self._agregar_varios(filas)
        except Exception as e:  # puerto ocupado, desconectado, etc.
            self.error = str(e)
            self.activo = False
        finally:
            if self.ser and self.ser.is_open:
                try:
                    self.ser.write(b"P")
                except Exception:
                    pass
                self.ser.close()

    def marcar(self):
        if self.ser and self.ser.is_open:
            self.ser.write(b"B")


BLE_NOMBRE = "EMG_KapterTEC"
BLE_RX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"     # PC -> placa (S/P/B)
BLE_TX = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"     # placa -> PC (datos)


def decodificar_paquete_ble(data: bytes, dt_us: float = 500.0):
    """[n][t0 uint32] + n x [tfl|marca<<15 uint16][aductor uint16] -> lista de (t_us, tfl, aductor, marca)."""
    if len(data) < 9:
        return []
    t0 = int.from_bytes(data[1:5], "little")
    n = min(data[0], (len(data) - 5) // 4)          # si la notificación llegó recortada, usa lo que haya
    a = np.frombuffer(bytes(data[5:5 + 4 * n]), dtype="<u2").reshape(-1, 2)
    marca = (a[:, 0] >> 15).astype(int)
    tfl = (a[:, 0] & 0x0FFF).astype(float)
    adu = a[:, 1].astype(float)
    t = t0 + dt_us * np.arange(n)
    return list(zip(t.tolist(), tfl.tolist(), adu.tolist(), marca.tolist()))


class ReceptorBLE(Receptor):
    """ESP32-C3 por Bluetooth Low Energy (no crea puerto COM). Requiere `pip install bleak`."""

    def __init__(self, nombre=BLE_NOMBRE, **kw):
        super().__init__(**kw)
        self.nombre = nombre
        self.estado = "buscando…"
        self._pitido = False
        self._t_ext = 0                                 # para desenrollar micros() (uint32)
        self._t_ult = None

    def marcar(self):
        self._pitido = True

    def _al_notificar(self, _car, data: bytearray):
        filas = decodificar_paquete_ble(data)
        if not filas:
            return
        if self._t_ult is not None and filas[0][0] + self._t_ext < self._t_ult - 2**31:
            self._t_ext += 2**32
        filas = [(t + self._t_ext, a, b, m) for t, a, b, m in filas]
        self._t_ult = filas[-1][0]
        self._agregar_varios(filas)

    async def _principal(self):
        from bleak import BleakClient, BleakScanner
        dev = await BleakScanner.find_device_by_name(self.nombre, timeout=12.0)
        if dev is None:
            raise RuntimeError(f"No se encontró «{self.nombre}». Revisa que la placa esté encendida, "
                               "con el firmware nuevo, y que el Bluetooth de la computadora esté activado.")
        self.estado = "conectando…"
        async with BleakClient(dev, timeout=15.0) as cli:
            await cli.start_notify(BLE_TX, self._al_notificar)
            await cli.write_gatt_char(BLE_RX, b"S", response=False)
            self.estado = "conectado"
            ultimo_s = time.time()
            while self.activo and cli.is_connected:
                if self._pitido:
                    self._pitido = False
                    await cli.write_gatt_char(BLE_RX, b"B", response=False)
                if self.muestras == 0 and time.time() - ultimo_s > 2:
                    await cli.write_gatt_char(BLE_RX, b"S", response=False)
                    ultimo_s = time.time()
                await asyncio.sleep(0.02)
            if cli.is_connected:
                try:
                    await cli.write_gatt_char(BLE_RX, b"P", response=False)
                except Exception:
                    pass
            elif self.activo:
                raise RuntimeError("Se perdió la conexión Bluetooth con la placa.")

    def _bucle(self):
        try:
            import bleak  # noqa: F401
        except ImportError:
            self.error = "Falta la librería de Bluetooth: en la terminal corre  pip install bleak  y reinicia la app."
            self.activo = False
            return
        try:
            asyncio.run(self._principal())
        except Exception as e:
            self.error = str(e) or type(e).__name__
        finally:
            self.activo = False


class Simulador(Receptor):
    """Genera EMG sintética (2 canales, 2 kHz) para probar la app sin hardware."""

    def __init__(self, fs=2000, **kw):
        super().__init__(fs_esperada=fs, **kw)
        self.fs = fs
        self._contraer_hasta = -1.0
        self._marca = False

    def marcar(self):
        self._marca = True

    def _bucle(self):
        rng = np.random.default_rng()
        t0 = time.perf_counter()
        n = 0
        bloque = self.fs // 50                       # 20 ms por iteración
        while self.activo:
            ahora = time.perf_counter() - t0
            objetivo = int(ahora * self.fs)
            while n < objetivo:
                t = n / self.fs
                marca = 0
                if self._marca:
                    marca, self._marca = 1, False
                    self._contraer_hasta = t + 3.2
                activo = 0.18 < (t - (self._contraer_hasta - 3.2)) and t < self._contraer_hasta
                amp_tfl = 0.75 if activo else 0.04            # mV en la entrada
                amp_adu = 0.12 if activo else 0.03
                tfl = 1650 + 207.87 * amp_tfl * rng.standard_normal()
                adu = 1650 + 207.87 * amp_adu * rng.standard_normal()
                self._agregar((t * 1e6, float(np.clip(tfl, 0, 3300)), float(np.clip(adu, 0, 3300)), marca))
                n += 1
            time.sleep(bloque / self.fs)
