/*
   PROYECTO: Medusa DataLogger V 4.1 (Modificado para Sincronización RTC)
   DESCRIPCIÓN: DataLogger de bajo consumo optimizado para campo y laboratorio.
   S/N: 20260620M_002_v4.1
   
   MEJORAS V4.1:
   1. Filtro Anti-Ruido y Reintento CRC: Elimina valores negativos anómalos (ej: -44°C)
      y ceros reintentando la lectura en caliente si detecta corrupción de bits.
   2. Tiempo de conversión DS18B20 garantizado (750 ms a 12 bits).
   3. Lectura de estabilización inicial al arrancar el bus OneWire.
   4. Sincronización f.flush() para evitar pérdida/corte de datos en memoria Flash.
   5. Formato UNIX Timestamp para compatibilidad total con Excel.
   6. Sincronización de Hora RTC: Añadido comando SET_TIME seguro para timestamps de 10 dígitos.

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
const String LOGGER_ID = "20260907M_003_v4.1"; 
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
  
  // Pausa de energización para que los 4 sensores estabilicen su chip interno
  delay(500); 
  
  // Escaneo robusto con reintentos
  sensors.begin();
   sensors.setResolution(10); // Configura todos los sensores a 10 bits (elegir la resolucion del DS18b20: 9=0.5, 10=0.25, 11=0.125, 12=0.0062)
  delay(200);
  numSensors = sensors.getDeviceCount();
  
  // Si detecta menos de 4 sensores, reintenta el escaneo del bus hasta 3 veces
  int retries = 0;
  while (numSensors < 4 && retries < 3) {
    delay(300);
    sensors.begin();
    numSensors = sensors.getDeviceCount();
    retries++;
  }
  
  // LECTURA DE ESTABILIZACIÓN: Descarta la primera conversión al encender
  sensors.requestTemperatures();
  delay(750);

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
      // MODO CAMPO REAL: Guarda el dato en LittleFS y duerme
      logData();
      
      // Cálculo seguro de 64 bits para microsegundos del Deep Sleep
      uint64_t tiempo_sueño_microsegundos = (uint64_t)intGuardado * 1000000ULL;
      esp_sleep_enable_timer_wakeup(tiempo_sueño_microsegundos);
      
      delay(100); 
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
      for (int i=0; i<numSensors; i++) h += ",Temp_" + String(i+1) + "(C)";
      f.println(h);
      f.flush();
      f.close();
    }
  }
}

void logData() {
  // Petición y espera de conversión explícita a 12 bits (750 ms)
  sensors.requestTemperatures();
  delay(250); //cambiar estos valores entre 100, 200, 400, 750 segin sean 9, 10, 11, 12 bit de resolucion

  DateTime now = rtc.now();
  File f = LittleFS.open("/datos.csv", FILE_APPEND);
  if (!f) return;
  
  uint32_t timestamp = now.unixtime(); 
  String r = String(timestamp);
  
  for (int i = 0; i < numSensors; i++) {
    float t = sensors.getTempCByIndex(i);
    
    // FILTRO ANTI-RUIDO Y REINTENTO CRC
    // Si la lectura falla (-127) o da un negativo anómalo (< -10°C) por ruido de bus
    int reintentos = 0;
    while ((t == DEVICE_DISCONNECTED_C || t < -10.0) && reintentos < 3) {
      delay(25); // Breve pausa para limpiar la estática de la línea
      sensors.requestTemperatures();
      delay(200); // Espera de reintento
      t = sensors.getTempCByIndex(i);
      reintentos++;
    }

    // Si después de 3 reintentos sigue fallando, guarda 0; de lo contrario guarda el dato válido
    if (t == DEVICE_DISCONNECTED_C || t < -10.0) {
      r += ",0";
    } else {
      r += "," + String(t, 2);
    }
  }
  
  f.println(r);
  f.flush(); // Forzar sincronización en la Flash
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
  // === NUEVO COMANDO: SINCRONIZACIÓN RTC ===
  else if (cmdU.startsWith("SET_TIME ")) {
    // Extraemos el número usando la cadena cmd original para mantener la integridad
    String valorStr = cmd.substring(9);
    valorStr.trim();
    
    // Conversión segura de 10 dígitos libre de desbordamientos (unsigned long)
    unsigned long rtc_timestamp = strtoul(valorStr.c_str(), NULL, 10);
    
    if (rtc_timestamp > 0) {
      // Ajusta la hora interna del módulo físico DS3231
      rtc.adjust(DateTime(rtc_timestamp));
      
      // Enviamos de vuelta la confirmación exacta a Python
      Serial.println("RTC_OK: " + String(rtc_timestamp));
    } else {
      Serial.println("RTC_ERROR: Timestamp invalido");
    }
  }
}
