# EMG-Meras puntas de la flecha 💪

Aplicación para **procesar y visualizar señales de electromiografía de superficie (sEMG)** del sistema wearable
desarrollado en el Reto Kapter-TEC (BI2005B *Aplicación de bioinstrumentación y tecnologías biomédicas*,
Tecnológico de Monterrey). Registra la abducción de cadera midiendo el **tensor de la fascia lata (TFL)** y el
**aductor largo**, y relaciona la fatiga muscular con la **temperatura cutánea** medida por termografía en Kapter.

**Equipo:** Fernanda Rivadeneyra Maya · Carlo Leonardo Medrano Sánchez · Emmanuel Díaz Juárez

## ¿Qué hace?

| Página | Función |
|---|---|
| 📂 **Procesamiento** | Lee los 7 CSV de una sesión (osciloscopio o ESP32) y calcula RMS, frecuencia mediana (MDF), tiempo de activación, latencia y estadística. Muestra gráficas interactivas y exporta todo a Excel. |
| 📡 **En vivo (ESP32)** | Recibe la señal de la ESP32 (DevKit o C3) por USB, la grafica en tiempo real, envía el pitido de inicio y graba cada toma ya con el nombre que usa la app. Incluye un **simulador** para probar sin hardware. |
| 🌡️ **Termografía** | Captura las temperaturas por región (T0–T2) y las compara con el RMS y la MDF del TFL. |

## Instalación

Requiere Python 3.10 o más reciente.

```bash
git clone <url-del-repositorio>
cd emg-kapter-tec
pip install -r requirements.txt
streamlit run app.py
```

Se abre en el navegador (`http://localhost:8501`).

**En Windows, la forma más fácil:** con Python instalado, da doble clic a `Iniciar_app.bat`.
Instala lo necesario la primera vez y abre la app; para cerrarla, cierra la ventana negra.
 Para probar sin datos reales: **Procesamiento → Cargar datos de ejemplo**.

> La página **En vivo** necesita que la app corra en la computadora conectada a la ESP32 (no funciona en la nube).

## Protocolo de medición

| Momento | Tomas (nombre del archivo) |
|---|---|
| 1 · Llegada (inicio) | Termograma T0 · `1_reposo` (30 s) · `1_contracciones` (3 × 3 s, 6 s de descanso) |
| Ejercicio | `ejercicio` (1 min de abducción con polaina) |
| 2 · Post-ejercicio (pico) | Termograma T1 · `2_reposo` · `2_contracciones` |
| Enfriamiento | 2 min caminando + 1 min quieto |
| 3 · Post-enfriamiento (recuperación) | Termograma T2 · `3_reposo` · `3_contracciones` |

## Formatos de archivo

**Osciloscopio (Keysight):** CSV tal como sale de la USB, sin abrirlo ni guardarlo en Excel
(Excel redondea a 3 cifras y se pierde precisión).

```
x-axis,1
second,Volt
-5.0500000E+00,+1.8894472E+00
```

El canal 1 se interpreta como TFL y el canal 2 (si existe) como aductor largo.

**ESP32** (lo genera el firmware y la página En vivo):

```
t_us,tfl_mV,aductor_mV,marca
0,1648,1652,0
```

`marca = 1` en la muestra en que sonó el pitido de inicio; con ella se calcula la latencia.

## Procesamiento

Mismo algoritmo validado en MATLAB (los resultados coinciden con `procesamiento_EMG_TFL.m`):

1. Se descartan los primeros 0.5 s, se quita el offset y se divide entre la ganancia medida → µV en los electrodos.
2. Pasa-banda digital 20–450 Hz y eliminación de 60 Hz y sus armónicos.
3. Rectificación, **RMS en ventanas de 500 ms** (50 % de traslape) y **normalización** al RMS máximo de la sesión.
4. **Envolvente**: pasa-bajas Butterworth de 4.º orden a 4 Hz, fase cero.
5. **Contracciones**: tramos con envolvente > reposo + 3 DE; inicio y fin con criterio de Hodges y Bui (1996).
6. **Frecuencia mediana** por ventana (método de Welch), **tiempo de activación** y **latencia**
   (del pitido al inicio de la activación, con filtrado causal para no adelantar el inicio).
7. **Estadística**: Kruskal-Wallis entre momentos y U de Mann-Whitney contra la llegada (Bonferroni).
8. **Ejercicio**: primeros vs. últimos 30 s y pendiente de la MDF (negativa = fatiga), excluyendo pausas y artefactos.

## Hardware

Firmware en [`firmware/esp32_emg/esp32_emg.ino`](firmware/esp32_emg/esp32_emg.ino). Sirve para la **ESP32 DevKit
(WROOM-32)** y para la **ESP32-C3**: los pines se eligen solos según la placa seleccionada en el Arduino IDE
(core *esp32 by Espressif Systems* 3.x).

| Señal | ESP32 DevKit | ESP32-C3 SuperMini |
|---|---|---|
| Salida canal TFL | GPIO 34 (ADC1) | GPIO 1 |
| Salida canal aductor | GPIO 35 (ADC1) | GPIO 0 |
| Buzzer activo 3.3 V | GPIO 25 | GPIO 10 |
| GND | GND2 (lado de salida del ISO124) | igual |
| Rango útil del ADC | ~0.15–3.1 V | ~0–2.5 V |
| Placa en el IDE | *ESP32 Dev Module* | *ESP32C3 Dev Module* + *USB CDC On Boot: Enabled* |
| Conexión a la computadora | micro-USB | USB-C a USB-C (cable de datos) |

**ESP32-C3 SuperMini:** no usar los pines 2, 8 y 9 (arranque). Si no sube el programa o no aparece el puerto: mantener
**BOOT**, presionar y soltar **RESET**, soltar **BOOT** y volver a subir; al terminar, presionar **RESET**. La C3 no
tiene Bluetooth clásico: usa **Bluetooth Low Energy**. No se empareja en Windows ni crea puerto COM; en la app elige
**ESP32-C3 por Bluetooth (BLE)** y presiona Conectar (la primera vez: `pip install bleak`). El USB sigue funcionando igual. Revisen que la salida del circuito no pase de 2.5 V en una contracción fuerte.

Muestrea 2 canales a 2 kHz y envía por USB a 921 600 baudios y, en la DevKit, también por **Bluetooth** (`EMG_KapterTEC`; emparejar en Windows y usar en la app el puerto COM *saliente*). Si al compilar sale *Sketch too big*: **Tools → Partition Scheme → Huge APP**. Comandos: `S` iniciar, `P` pausar, `B` pitido + marca.
Para probar sin la app: Monitor serie a 921600, enviar `S`; deben aparecer líneas como `123456,1650,1648,0`.

⚠️ **Seguridad:** el circuito del lado del paciente funciona solo con baterías. Nunca conecten la ESP32, una
computadora enchufada a la pared, el osciloscopio o el generador al lado del paciente (GND1) mientras alguien
tenga electrodos colocados.

## Estructura

```
app.py                  # punto de entrada de Streamlit
paginas/                # Inicio, Procesamiento, En vivo, Termografía
emg/                    # lectura, procesamiento, sesión, gráficas, recepción en vivo
firmware/esp32_emg/     # sketch de Arduino para la ESP32
datos_ejemplo/          # sesión SIMULADA para probar la app
scripts/                # generador de los datos de ejemplo
tests/                  # pruebas (pytest)
```

## Privacidad

Los registros de participantes **no se suben al repositorio** (`registros/`, `Datos/` y los `.xlsx` están en
`.gitignore`). Los datos de `datos_ejemplo/` son simulados.

## Referencias

- De Luca, C. J. (1997). The use of surface electromyography in biomechanics. *J. Appl. Biomech., 13*(2), 135–163.
- Hermens, H. J. et al. (2000). Development of recommendations for SEMG sensors and sensor placement procedures. *J. Electromyogr. Kinesiol., 10*(5), 361–374.
- Hodges, P. W., & Bui, B. H. (1996). A comparison of computer-based methods for the determination of onset of muscle contraction using electromyography. *Electroencephalogr. Clin. Neurophysiol., 101*(6), 511–519.
- Cifrek, M. et al. (2009). Surface EMG based muscle fatigue evaluation in biomechanics. *Clin. Biomech., 24*(4), 327–340.
- Moreira, D. G. et al. (2017). Thermographic imaging in sports and exercise medicine: A Delphi study and consensus statement on the measurement of human skin temperature. *J. Therm. Biol., 69*, 155–162.
