/*
  EMG Kapter-TEC — firmware para ESP32 (DevKit "convencional", WROOM-32) y ESP32-C3

  Muestrea 2 canales a 2 kHz con un timer de hardware y envía por USB líneas:
        t_us,tfl_mV,aductor_mV,marca
  Comandos que recibe (desde la app o el Monitor serie):
        S = iniciar envío    P = pausar envío    B = pitido + marca de inicio (para la latencia)

  El mismo archivo sirve para las dos placas: elige la placa correcta en el Arduino IDE
  y los pines se ajustan solos.

  ---------------- ESP32 DevKit (ESP32-WROOM-32) ----------------
        Salida canal TFL      -> GPIO 34  (D34, ADC1)
        Salida canal aductor  -> GPIO 35  (D35, ADC1)
        Buzzer activo 3.3 V   -> GPIO 25  (D25)  y GND
        GND de la ESP32       -> GND2 (lado de SALIDA del ISO124). Nunca al lado del paciente.
     Rango útil del ADC: ~0.15 a ~3.1 V. Centrar la salida en ~1.65 V está bien.
     Usar solo pines ADC1 (32–39): los ADC2 no funcionan bien junto con el Bluetooth/WiFi.
     Arduino IDE: placa "ESP32 Dev Module", Upload Speed 921600.

  ---------------- ESP32-C3 SuperMini (USB-C nativo) ----------------
        Salida canal TFL      -> pin 0  (GPIO 0, ADC1)
        Salida canal aductor  -> pin 1  (GPIO 1, ADC1)
        Buzzer activo 3.3 V   -> pin 10 (+) y GND (-)
        Tierra del circuito   -> GND (tierra común obligatoria)
     No usar los pines 2, 8 y 9 (arranque; el 8 tiene el LED y el 9 es el botón BOOT).
     Rango útil del ADC: ~0 a ~2.5 V. Revisar que la señal no pase de 2.5 V en una contracción fuerte.
     Se conecta y programa por el mismo cable USB-C (debe ser cable de datos).
     Arduino IDE: placa "ESP32C3 Dev Module" (o "Nologo ESP32C3 Super Mini"), USB CDC On Boot: "Enabled".
     Si no sube o no aparece el puerto: mantener BOOT, presionar y soltar RESET, soltar BOOT y volver a subir;
     al terminar, presionar RESET.

  BLUETOOTH, ESP32 DevKit (Bluetooth clásico):
     La placa aparece como "EMG_KapterTEC". Emparejarla en Windows y usar en la app el
     puerto COM "saliente" que crea Windows. Se envía por USB y por Bluetooth a la vez.

  BLUETOOTH, ESP32-C3 (Bluetooth Low Energy; la C3 no tiene Bluetooth clásico):
     La placa se anuncia como "EMG_KapterTEC". NO se empareja en Windows ni crea puerto COM:
     en la app elige "ESP32-C3 por Bluetooth (BLE)" y presiona Conectar (requiere `pip install bleak`).
     Servicio tipo Nordic UART: RX 6E400002 (la app escribe S/P/B), TX 6E400003 (notificaciones).
     Cada notificación = [n (1 byte)][t_us de la 1.a muestra (uint32)] + n × [tfl_mV | marca<<15 (uint16)][aductor_mV (uint16)],
     little-endian, muestras separadas 500 us. El USB sigue funcionando igual.

  Si al compilar sale "Sketch too big": Tools > Partition Scheme > "Huge APP (3MB No OTA)".
  Para quitar el Bluetooth, cambiar USAR_BLUETOOTH a 0.

  Core requerido: "esp32 by Espressif Systems" versión 3.x.
*/

#define USAR_BLUETOOTH 1

#if defined(CONFIG_IDF_TARGET_ESP32C3)
  #if !ARDUINO_USB_CDC_ON_BOOT
    #warning "ESP32-C3: activa Tools > USB CDC On Boot > Enabled o no llegaran datos por el USB-C"
  #endif
  const int PIN_TFL = 0, PIN_ADUCTOR = 1, PIN_BUZZER = 10;
  const char *PLACA = "ESP32-C3";
  #if USAR_BLUETOOTH
    #include <BLEDevice.h>
    #include <BLEServer.h>
    #include <BLE2902.h>
    #define HAY_BLE 1
  #endif
#else
  const int PIN_TFL = 34, PIN_ADUCTOR = 35, PIN_BUZZER = 25;
  const char *PLACA = "ESP32";
  #if USAR_BLUETOOTH
    #include "BluetoothSerial.h"
    BluetoothSerial SerialBT;
    #define HAY_BT 1
  #endif
#endif
#ifndef HAY_BT
  #define HAY_BT 0
#endif
#ifndef HAY_BLE
  #define HAY_BLE 0
#endif

// Escribe lo mismo por USB y, si hay una computadora conectada, por Bluetooth
void enviar(const char *txt, size_t n) {
  Serial.write((const uint8_t *)txt, n);
#if HAY_BT
  if (SerialBT.hasClient()) SerialBT.write((const uint8_t *)txt, n);
#endif
}

const uint32_t BAUDIOS  = 921600;      // debe coincidir con la app (en el C3 con USB nativo se ignora)
const uint32_t FS_HZ    = 2000;        // muestras por segundo por canal
const uint32_t PITIDO_MS = 120;

hw_timer_t *timer = nullptr;
volatile uint32_t muestrasPendientes = 0;   // ticks del timer aún no atendidos
volatile bool enviando = false;             // USB (o Bluetooth clásico)
volatile bool enviandoBLE = false;
volatile bool marcaPendiente = false;
volatile bool pitidoPendiente = false;
uint32_t finPitido = 0;

void IRAM_ATTR alTimer() { muestrasPendientes++; }

// porBLE = la orden llegó por Bluetooth Low Energy (solo C3)
void procesarComando(char c, bool porBLE = false) {
  if (c == 'S') {
    if (porBLE) { enviandoBLE = true; return; }
    enviando = true;
    const char *enc = "t_us,tfl_mV,aductor_mV,marca\n";
    enviar(enc, strlen(enc));
  } else if (c == 'P') {
    if (porBLE) enviandoBLE = false; else enviando = false;
  } else if (c == 'B') {
    marcaPendiente = true;
    pitidoPendiente = true;                 // el buzzer se enciende en loop()
  }
}

#if HAY_BLE
// ---------------- Bluetooth Low Energy (ESP32-C3) ----------------
#define UUID_SERVICIO "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define UUID_RX       "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"   // PC -> placa (S/P/B)
#define UUID_TX       "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"   // placa -> PC (datos)
const int MUESTRAS_POR_PAQUETE = 40;        // 5 + 40*4 = 165 bytes por notificación (50 por segundo)
BLECharacteristic *caracTX = nullptr;
volatile bool bleConectado = false;
uint8_t paquete[5 + 4 * MUESTRAS_POR_PAQUETE];
int nPaquete = 0;

class AlConectar : public BLEServerCallbacks {
  void onConnect(BLEServer *s) { bleConectado = true; }
  void onDisconnect(BLEServer *s) {
    bleConectado = false;
    enviandoBLE = false;
    delay(100);
    BLEDevice::startAdvertising();          // queda visible para reconectar
  }
};

class AlRecibir : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *c) {
    auto v = c->getValue();
    for (size_t i = 0; i < v.length(); i++) procesarComando((char)v[i], true);
  }
};

void iniciarBLE() {
  BLEDevice::init("EMG_KapterTEC");
  BLEDevice::setMTU(247);
  BLEServer *srv = BLEDevice::createServer();
  srv->setCallbacks(new AlConectar());
  BLEService *svc = srv->createService(UUID_SERVICIO);
  caracTX = svc->createCharacteristic(UUID_TX, BLECharacteristic::PROPERTY_NOTIFY);
#if defined(CONFIG_BLUEDROID_ENABLED)
  caracTX->addDescriptor(new BLE2902());    // con NimBLE se agrega solo
#endif
  BLECharacteristic *rx = svc->createCharacteristic(UUID_RX,
      BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
  rx->setCallbacks(new AlRecibir());
  svc->start();
  BLEAdvertising *adv = BLEDevice::getAdvertising();
  adv->addServiceUUID(UUID_SERVICIO);
  adv->setScanResponse(true);
  BLEDevice::startAdvertising();
}

void agregarBLE(uint32_t t, int tfl, int adu, int m) {
  if (!(bleConectado && enviandoBLE)) { nPaquete = 0; return; }
  if (nPaquete == 0) {
    paquete[1] = t & 0xFF; paquete[2] = (t >> 8) & 0xFF; paquete[3] = (t >> 16) & 0xFF; paquete[4] = (t >> 24) & 0xFF;
  }
  uint16_t a = (uint16_t)constrain(tfl, 0, 4095) | (m ? 0x8000 : 0);
  uint16_t b = (uint16_t)constrain(adu, 0, 4095);
  uint8_t *p = paquete + 5 + 4 * nPaquete;
  p[0] = a & 0xFF; p[1] = a >> 8; p[2] = b & 0xFF; p[3] = b >> 8;
  if (++nPaquete == MUESTRAS_POR_PAQUETE) {
    paquete[0] = nPaquete;
    caracTX->setValue(paquete, 5 + 4 * nPaquete);
    caracTX->notify();
    nPaquete = 0;
  }
}
#endif

void setup() {
  Serial.setTxBufferSize(4096);
  Serial.begin(BAUDIOS);
#if defined(CONFIG_IDF_TARGET_ESP32C3) && ARDUINO_USB_CDC_ON_BOOT
  Serial.setTxTimeoutMs(0);   // USB nativo: si la app no está leyendo, no se traba el muestreo
#endif
  pinMode(PIN_BUZZER, OUTPUT);
  digitalWrite(PIN_BUZZER, LOW);
  analogReadResolution(12);
  analogSetPinAttenuation(PIN_TFL, ADC_11db);
  analogSetPinAttenuation(PIN_ADUCTOR, ADC_11db);

  timer = timerBegin(1000000);                     // 1 MHz
  timerAttachInterrupt(timer, &alTimer);
  timerAlarm(timer, 1000000 / FS_HZ, true, 0);     // interrupción cada 500 us

  delay(300);
#if HAY_BT
  SerialBT.begin("EMG_KapterTEC");
#endif
#if HAY_BLE
  iniciarBLE();
#endif
  Serial.printf("# EMG Kapter-TEC listo (%s). Envia S para iniciar.\n", PLACA);
}

void loop() {
  while (Serial.available()) procesarComando((char)Serial.read());
#if HAY_BT
  while (SerialBT.available()) procesarComando((char)SerialBT.read());
#endif

  if (pitidoPendiente) {
    pitidoPendiente = false;
    digitalWrite(PIN_BUZZER, HIGH);
    finPitido = millis() + PITIDO_MS;
  }
  if (finPitido && millis() >= finPitido) {
    digitalWrite(PIN_BUZZER, LOW);
    finPitido = 0;
  }

  while (muestrasPendientes) {          // si el Bluetooth retrasó el loop, se atienden los ticks atrasados
    noInterrupts(); muestrasPendientes--; interrupts();
    uint32_t t = micros();
    int tfl = analogReadMilliVolts(PIN_TFL);       // mV ya calibrados de fábrica
    int adu = analogReadMilliVolts(PIN_ADUCTOR);
    int m = 0;
    if (marcaPendiente) { m = 1; marcaPendiente = false; }
    if (enviando) {
      char linea[40];
      int n = snprintf(linea, sizeof(linea), "%lu,%d,%d,%d\n", (unsigned long)t, tfl, adu, m);
      enviar(linea, n);
    }
#if HAY_BLE
    agregarBLE(t, tfl, adu, m);
#endif
  }
}
