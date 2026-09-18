import serial
import time
import serial.tools.list_ports
import os

def listar_puertos():
    puertos = list(serial.tools.list_ports.comports())
    if not puertos:
        print("❌ No se detectaron puertos COM.")
        return None
    print("\n🔌 Puertos encontrados:")
    for i, p in enumerate(puertos):
        print(f"{i + 1}. {p.device} - {p.description}")
    
    if len(puertos) == 1:
        return puertos[0].device
    
    idx = int(input("\nSeleccione el número del puerto: ")) - 1
    return puertos[idx].device

def menu():
    puerto = listar_puertos()
    if not puerto: return

    try:
        # Timeout alto para esperar la lectura de archivos grandes de LittleFS
        esp = serial.Serial(puerto, 115200, timeout=5)
        time.sleep(1.5) # Espera de cortesía para estabilizar conexión
        
        while True:
            print(f"\n--- 🐙 PANEL MEDUSA (Puerto: {puerto}) ---")
            print("1. Descargar Datos")
            print("2. Intervalo")
            print("3. START")
            print("4. STOP")
            print("5. Borrar Memoria")
            print("6. Sincronizar Hora RTC")
            print("7. Salir")
            op = input("Selección: ")

            if op == "1":
                esp.write(b"DOWNLOAD\n")
                nombre_archivo = "datos_recibidos.csv"
                print("⏳ Sincronizando con el Logger...")
                
                # Fase 1: Identificación y espera de inicio
                while True:
                    linea = esp.readline().decode('utf-8', errors='ignore').strip()
                    if linea.startswith("LOGGER_NAME:"):
                        id_logger = linea.split(":")[1]
                        nombre_archivo = f"{id_logger}.csv"
                    if "===START_TRANSFER===" in linea:
                        break
                
                print(f"📥 Descargando datos en {nombre_archivo}...")
                
                # Fase 2: Lectura masiva hasta el marcador de fin
                contenido = esp.read_until(b"===END_TRANSFER===")
                contenido = contenido.replace(b"===END_TRANSFER===", b"").strip()
                
                if contenido:
                    with open(nombre_archivo, "wb") as f:
                        f.write(contenido)
                    print(f"✅ Completado: {os.path.abspath(nombre_archivo)}")
                    print(f"📊 Tamaño: {len(contenido) / 1024:.2f} KB")
                else:
                    print("⚠️ No se recibieron datos o el archivo está vacío.")
            
            elif op == "2":
                sec = input("Segundos: ")
                esp.write(f"SET_INT {sec}\n".encode())
                print("📡:", esp.readline().decode('utf-8', errors='ignore').strip())
            
            elif op == "3":
                esp.write(b"START\n")
                print("📡:", esp.readline().decode('utf-8', errors='ignore').strip())
            
            elif op == "4":
                esp.write(b"STOP\n")
                print("📡:", esp.readline().decode('utf-8', errors='ignore').strip())
            
            elif op == "5":
                if input("¿Borrar todos los datos de la memoria? (s/n): ").lower() == 's':
                    esp.write(b"CLEAR\n")
                    print("📡:", esp.readline().decode('utf-8', errors='ignore').strip())
            
            elif op == "6":
                # Obtiene el Timestamp UNIX actual de la computadora
                ts_actual = int(time.time())
                print(f"⏰ Enviando hora actual ({ts_actual})...")
                
                # Envío limpio forzando salida inmediata
                esp.write(f"SET_TIME {ts_actual}\n".encode('utf-8'))
                esp.flush()
                
                # Espera de cortesía para el bus I2C / RTC de la placa
                time.sleep(0.4)
                
                # Lee la respuesta del dispositivo si está disponible
                if esp.in_waiting > 0:
                    respuesta = esp.readline().decode('utf-8', errors='ignore').strip()
                    print(f"📡 {respuesta}")
                else:
                    print("⚠️ El comando fue enviado, pero la Medusa no devolvió confirmación.")

            
            elif op == "7":
                esp.close()
                print("👋 ¡Hasta luego!")
                break
                
    except Exception as e:
        print(f"❌ Error crítico: {e}")

if __name__ == "__main__":
    menu()