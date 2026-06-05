#!/usr/bin/env python3
import sys
import time
import threading

# --- Librerías para servos PCA9685 ---
try:
    from Adafruit_PCA9685 import PCA9685
    use_adafruit = True
except ImportError:
    try:
        import board
        import busio
        from adafruit_pca9685 import PCA9685
        use_adafruit = False
    except ImportError:
        print("Por favor instala:\n  sudo pip3 install adafruit-pca9685\no\n  sudo pip3 install adafruit-circuitpython-pca9685")
        sys.exit(1)

# Inicializa PCA9685
def init_pwm():
    if use_adafruit:
        pwm = PCA9685(busnum=1, address=0x40)
    else:
        import board, busio
        i2c = busio.I2C(board.SCL, board.SDA)
        pwm = PCA9685(i2c, address=0x40)
    pwm.set_pwm_freq(50)  # 50Hz para servos
    return pwm

pwm = init_pwm()

# Parámetros de pulso y configuración de servos
SERVO_MIN = 150  # 1ms
SERVO_MAX = 600  # 2ms
servo_config = {
    0: {'min': 0,   'max': 180, 'home': 90,  'invert': False},
    3: {'min': 0,   'max': 180, 'home': 150, 'invert': False},
    4: {'min': 0,   'max': 180, 'home': 100, 'invert': False},
    7: {'min': 0,   'max': 180, 'home': 135, 'invert': False},
    8: {'min': 0,   'max': 180, 'home': 80,  'invert': False},
}
servo_pos = {ch: cfg['home'] for ch, cfg in servo_config.items()}

# Conversión ángulo→pulso y movimiento lento
def angle_to_pulse(angle):
    return int(SERVO_MIN + (angle / 180.0) * (SERVO_MAX - SERVO_MIN))

def set_servo_hardware_angle(ch, angle):
    pwm.set_pwm(ch, 0, angle_to_pulse(angle))

def set_servo_angle(ch, local_angle):
    cfg = servo_config[ch]
    a = max(cfg['min'], min(cfg['max'], local_angle))
    norm = (a - cfg['min']) / (cfg['max'] - cfg['min'])
    mapped = norm * 180
    hw = 180 - mapped if cfg['invert'] else mapped
    set_servo_hardware_angle(ch, hw)

def move_servo_slow(ch, target, delay=0.02):
    cfg = servo_config[ch]
    tgt = max(cfg['min'], min(cfg['max'], target))
    curr = servo_pos[ch]
    step = 1 if tgt > curr else -1
    for a in range(curr, tgt + step, step):
        set_servo_angle(ch, a)
        time.sleep(delay)
    servo_pos[ch] = tgt

# --- Programa principal (botón + sensor + audio + VL53L0X) ---
from gpiozero import Button
from signal import pause
import pygame
import smbus
import board, busio
import adafruit_vl53l0x

# I2C y sensor VL53L0X
i2c_bus = smbus.SMBus(1)
ESP32_ADDR = 0x08
bus = i2c_bus
sensor_i2c = busio.I2C(board.SCL, board.SDA)
vl53 = adafruit_vl53l0x.VL53L0X(sensor_i2c)

# Audio y botón
gameplay = pygame.mixer.init()
boton = Button(27, bounce_time=0.2)
estados = ['estado1.mp3', 'estado2.mp3', 'estado3.mp3', 'estado4.mp3']
estado_actual = -1
# Detección de clicks
doble_click_tiempo = 0.4
click_count = 0
click_timer = None
inicio = True

# Posiciones de servos por estado
servo_positions_per_state = [
    {0: 180, 3: 140, 4: 90, 7: 70, 8: 70},  # estado 1
    {0: 85,  3: 130, 4: 70,  7: 132, 8: 70},  # estado 2
    {0: 180, 3: 140, 4: 90, 7: 70, 8: 70},  # estado 3
    {0: 90,  3: 150, 4: 140, 7: 80, 8: 70}, # estado 4
]

# Enviar datos VL53L0X: solo distancia
def sensor_loop():
    while True:
        try:
            dist = vl53.range  # mm
            msb = (dist >> 8) & 0xFF
            lsb = dist & 0xFF
            bus.write_i2c_block_data(ESP32_ADDR, 0x00, [msb, lsb])
        except Exception as e:
            print(f"Error sensor VL53L0X: {e}")
        time.sleep(0.05)

# Función para limpiar el bus I2C (quick ping)
def clear_bus():
    try:
        # write_quick envía solo la dirección para resetear líneas I2C
        bus.write_quick(ESP32_ADDR)
    except Exception:
        pass

# Polling de bandera en ESP32 para estados 1 y 3
def wait_for_flag():
    flag = 0
    pygame.mixer.music.load('taladro.mp3')
    pygame.mixer.music.play()
    while flag != 1:
        try:
            # Intentar limpiar posibles punteros o transacciones previas
            clear_bus()
            flag = bus.read_byte_data(ESP32_ADDR, 0x03)
            print(f"Flag read: {flag}")
        except Exception as e:
            print(f"Error leyendo bandera: {e}")
            flag = 0
        time.sleep(0.1)
    flag = 0
    while flag != 1:
        try:
            flag = bus.read_byte_data(ESP32_ADDR, 0x03)
        except Exception:
            flag = 0
        time.sleep(0.1)

def process_clicks():
    global click_count, click_timer, estado_actual, inicio
    if click_count == 1:
        estado_actual = (estado_actual + 1) % len(estados)
        print(f"Single click → estado {estado_actual+1}")
    else:
        estado_actual = (estado_actual - 1) % len(estados)
        print(f"Double click → estado {estado_actual+1}")
   
    bus.write_byte_data(ESP32_ADDR, 0x01, estado_actual + 1)
    if not inicio and estado_actual in (0, 2):
        print("Esperando bandera ESP32...")
        wait_for_flag()
        print("Bandera recibida, moviendo servos...")
    inicio = False
    
    pygame.mixer.music.load(estados[estado_actual])
    pygame.mixer.music.play()
    
    threading.Thread(target=lambda: [move_servo_slow(ch, ang)
                                     for ch, ang in servo_positions_per_state[estado_actual].items()],
                     daemon=True).start()
    click_count = 0
    click_timer = None

# Callback botón
def al_presionar():
    global click_count, click_timer
    click_count += 1
    if click_timer:
        click_timer.cancel()
    click_timer = threading.Timer(doble_click_tiempo, process_clicks)
    click_timer.daemon = True
    click_timer.start()

# Inicio de hilos y binding
threading.Thread(target=sensor_loop, daemon=True).start()
boton.when_pressed = al_presionar

# Inicializar servos en Home
print("Inicializando servos en Home...")
for ch, cfg in servo_config.items():
    move_servo_slow(ch, cfg['home'])
print("Servos en Home.")

print("Listo. Pulsa el botón.")
pygame.mixer.music.load('inicio.mp3')
pygame.mixer.music.play()
pause()
