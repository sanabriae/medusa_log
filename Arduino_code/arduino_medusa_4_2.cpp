/*
   PROYECTO: Medusa DataLogger V 4.2 (Sincronización RTC Exacta en Deep Sleep)
   DESCRIPCIÓN: DataLogger de bajo consumo optimizado para campo y laboratorio.
  
    CONFIGURACIÓN ARDUINO IDE:
   - Board: "ESP32C3 Dev Module"
   - USB CDC On Boot: "Enabled"
*/

#include <FS.h>
#include <LittleFS.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <Preferences.h>
#include <esp_sleep.h>
#include <RTClib.h>
#include <Wire.h>

// === CONFIGURACIÓN DEL HARDWARE Y DISPOSITIVO ===
const String LOGGER_ID = "20260907M_003_v4.3"; 
#define ONE_WIRE_BUS 2
#define BUTTON_PIN 0
#define SERIAL_BAUD 115200

// === INSTANCIAS ===
OneWire oneWire(ONE_WIRE_BUS);
DallasTemperature sensors(&oneWire);
RTC_DS3231 rtc;
Preferences prefs;

// === VARIABLES GLOBALES ===
unsigned long sampleInterval;
bool isLogging;
int numSensors;
bool modoMantenimiento = false;
unsigned long lastMillis = 0; 

// === DECLARACIÓN DE FUNCIONES ===
void logData();
void crearCabeceraSiNecesario();
void handleSerial();

void setup() {
  // 1. Leer la llave física inmediatamente al arrancar
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  delay(15); 
  
  if (digitalRead(BUTTON_PIN) == LOW) {
    modoMantenimiento = true;
  }

  // 2. CONTROL DEL PUERTO USB
  if (modoMantenimiento) {
    Serial.begin(SERIAL_BAUD);
    while(!Serial && millis() < 2000); 
  } else {
    Serial.flush();
    Serial.end(); 
  }

  // 3. Inicializar Componentes de Medición y Memoria
  if (!LittleFS.begin(true)) return;
  Wire.begin();
  rtc.begin();

  // Escaneo del bus OneWire con conversión asíncrona
  sensors.begin();
  sensors.setWaitForConversion(false); // Desactiva el bloqueo automático
  numSensors = sensors.getDeviceCount();
  
  int retries = 0;
  while (numSensors < 4 && retries < 3) {
    delay(100);
    sensors.begin();
    numSensors = sensors.getDeviceCount();
    retries++;
  }

  // 4. Recuperar la configuración guardada
  prefs.begin("config", false);
  int intGuardado = prefs.getInt("intervalo", 10); 
  sampleInterval = (unsigned long)intGuardado * 1000; 
  isLogging = prefs.getBool("registrando", false);

  // 5. Ejecución según el modo
  if (modoMantenimiento) {
    Serial.println("\n🛠 MODO MANTENIMIENTO: " + LOGGER_ID);
    Serial.println("Esperando comandos de Python...");
  } 
  else if (isLogging) {
    crearCabeceraSiNecesario();
    
    // LÓGICA DUAL: Si el intervalo es menor a 10s (Modo Laboratorio continuo)
    if (sampleInterval < 10000) {
      Serial.begin(SERIAL_BAUD);
      logData(); 
      lastMillis = millis();
    } 
    else {
      // MODO CAMPO REAL: Guarda el dato en LittleFS
      
      // Marca de tiempo del RTC al INICIAR la ejecución de la rutina
      DateTime inicioCiclo = rtc.now();
      uint32_t t_inicio = inicioCiclo.unixtime();

      logData();
      
      // Marca de tiempo del RTC al FINALIZAR la ejecución de la rutina
      DateTime finCiclo = rtc.now();
      uint32_t t_fin = finCiclo.unixtime();
      
      // Tiempo real consumido por la CPU durante la lectura/escritura (en segundos)
      uint32_t tiempo_ejecucion_seg = t_fin - t_inicio;
      
      int intervalo_seg = intGuardado;
      uint64_t tiempo_sueño_seg = 0;

      if (intervalo_seg > (int)tiempo_ejecucion_seg) {
        tiempo_sueño_seg = intervalo_seg - tiempo_ejecucion_seg;
      } else {
        // Mínimo 1 segundo por seguridad si el proceso demoró más que el intervalo
        tiempo_sueño_seg = 1; 
      }
      
      // Configurar temporizador del Deep Sleep en microsegundos
      esp_sleep_enable_timer_wakeup(tiempo_sueño_seg * 1000000ULL);
      
      delay(20); 
      esp_deep_sleep_start();
    }
  }
}

void loop() {
  if (Serial.available()) handleSerial();

  if (!modoMantenimiento && isLogging && sampleInterval < 10000) {
    if (millis() - lastMillis >= sampleInterval) {
      lastMillis = millis();
      logData();
    }
  }
  delay(10);
}

void crearCabeceraSiNecesario() {
  if (!LittleFS.exists("/datos.csv") || LittleFS.open("/datos.csv", FILE_READ).size() == 0) {
    File f = LittleFS.open("/datos.csv", FILE_WRITE);
    if (f) {
      f.println("# LOGGER ID: " + LOGGER_ID);
      f.println("# SENSORES DETECTADOS: " + String(numSensors));
      f.println("# -------------------------------------------");
      String h = "Timestamp";
      for (int i = 0; i < numSensors; i++) h += ",Temp_" + String(i + 1) + "(C)";
      f.println(h);
      f.flush();
      f.close();
    }
  }
}

void logData() {
  // Petición asíncrona de temperatura
  sensors.requestTemperatures();
  // Tiempo de conversión garantizado para 12 bits
  delay(750); 

  DateTime now = rtc.now();
  File f = LittleFS.open("/datos.csv", FILE_APPEND);
  if (!f) return;
  
  uint32_t timestamp = now.unixtime(); 
  String r = String(timestamp);
  
  for (int i = 0; i < numSensors; i++) {
    float t = sensors.getTempCByIndex(i);
    
    // FILTRO ANTI-RUIDO Y REINTENTO CRC
    // Si la lectura falla (-127) o da un negativo anómalo (< -10°C) por ruido en la línea
    int reintentos = 0;
    while ((t == DEVICE_DISCONNECTED_C || t < -10.0) && reintentos < 2) {
      delay(20); 
      sensors.requestTemperatures();
      delay(750); 
      t = sensors.getTempCByIndex(i);
      reintentos++;
    }

    if (t == DEVICE_DISCONNECTED_C || t < -10.0) {
      r += ",0";
    } else {
      r += "," + String(t, 2);
    }
  }
  
  f.println(r);
  f.flush(); // Sincroniza y fuerza la escritura física en la memoria Flash
  f.close();
}

void handleSerial() {
  String cmd = Serial.readStringUntil('\n');
  cmd.trim();
  String cmdU = cmd; cmdU.toUpperCase();

  if (cmdU == "DOWNLOAD") {
    File f = LittleFS.open("/datos.csv", FILE_READ);
    if (f) {
      Serial.println("LOGGER_NAME:" + LOGGER_ID);
      Serial.println("===START_TRANSFER===");
      
      uint8_t buffer[128]; 
      while (f.available()) {
        int n = f.read(buffer, sizeof(buffer));
        Serial.write(buffer, n);
        Serial.flush(); 
        delay(2); 
      }
      
      Serial.println("\n===END_TRANSFER===");
      f.close();
    }
  }
  else if (cmdU.startsWith("SET_INT ")) {
    int v = cmdU.substring(8).toInt();
    if (v > 0) { 
      sampleInterval = (unsigned long)v * 1000;
      prefs.putInt("intervalo", v); 
      Serial.println("CONF_OK: " + String(v) + " segundos."); 
    }
  } 
  else if (cmdU == "START") { 
    prefs.putBool("registrando", true); 
    isLogging = true;
    lastMillis = millis();
    Serial.println("START_OK"); 
  }
  else if (cmdU == "STOP") { 
    prefs.putBool("registrando", false); 
    isLogging = false;
    Serial.println("STOP_OK"); 
  }
  else if (cmdU == "CLEAR") { 
    LittleFS.remove("/datos.csv"); 
    Serial.println("CLEAR_OK"); 
  }
  else if (cmdU.startsWith("SET_TIME ")) {
    String valorStr = cmd.substring(9);
    valorStr.trim();
    
    unsigned long rtc_timestamp = strtoul(valorStr.c_str(), NULL, 10);
    
    if (rtc_timestamp > 0) {
      rtc.adjust(DateTime(rtc_timestamp));
      Serial.println("RTC_OK: " + String(rtc_timestamp));
    } else {
      Serial.println("RTC_ERROR: Timestamp invalido");
    }
  }
}