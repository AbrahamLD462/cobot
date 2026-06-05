#include <Wire.h>

// === Pines Stepper + Force Sensor ===
#define FORWARD_SENSOR_FORCE    25
#define BACKWARD_SENSOR_FORCE   33 //26
#define STEPPER_DIR             18
#define STEPPER_STEP            19
#define STEPPER_ENABLE          23

// === Pines DC Motor (DRV8833) ===
#define DC_ENABLE          2
#define DC_DIR             4

const int FORCE_THRESHOLD_MIN = 20;
const int FORCE_THRESHOLD_50  = 55;
const int DIST_THRESHOLD = 90;
const int DIST_SCREWED = 60;
const int STEP_DELAY_FIXED = 2000;
const int STEPS_PER_REV = 200;
const int MAX_STEP_SPEED = 700;
const int MIN_STEP_SPEED = 4500;

// Flags compartidas
volatile bool  stepperEnabled     = false;
volatile bool  motorEnabled       = false;
volatile bool  direccionStepper   = LOW; // LOW: atrás, HIGH: adelante
volatile bool  drillBack          = false;
volatile int   stepperSpeed       = STEP_DELAY_FIXED;
volatile uint8_t estadoPi         = 1;      // 1–4 recibido de la Pi
volatile uint16_t distanciaRecibida = 0;    // en mm
volatile uint8_t  requestRegister   = 0;

// Prototipos de tareas
void sensorTask(void* pvParameters);
void stepperTask(void* pvParameters);
void motorTask(void* pvParameters);

// Callback de I2C esclavo
void recibirDatos(int bytes) {
  if (Wire.available()) {
    uint8_t reg = Wire.read();
    requestRegister = reg;
    if (reg == 0x00 && Wire.available() >= 2) {
      uint8_t msb = Wire.read();
      uint8_t lsb = Wire.read();
      distanciaRecibida = (uint16_t(msb) << 8) | lsb;
    }
    else if (reg == 0x01 && Wire.available()) {
      estadoPi = Wire.read();
    }
  }
}

// Callback de petición: respondemos al maestro
void enviarDatos() {
  if (requestRegister == 0x03) {
    Serial.print(estadoPi);
    Serial.print(distanciaRecibida);
    Serial.println(drillBack);
    Wire.write( drillBack ? 1 : 0 );
    //drillBack = 0;
  }
}

void setup() {
  Serial.begin(115200);
  delay(100);

  // Configuro I2C en modo esclavo, addr=0x08
  Wire.begin(0x08);
  Wire.onReceive(recibirDatos);
  Wire.onRequest(enviarDatos);

  // Pines stepper
  pinMode(STEPPER_DIR, OUTPUT);
  pinMode(STEPPER_STEP, OUTPUT);
  pinMode(STEPPER_ENABLE, OUTPUT);
  digitalWrite(STEPPER_ENABLE, HIGH);

  // Pines motor DC
  pinMode(DC_ENABLE, OUTPUT);
  pinMode(DC_DIR, OUTPUT);
  digitalWrite(DC_ENABLE, LOW);
  digitalWrite(DC_DIR, LOW);

  // Creo las tareas FreeRTOS
  xTaskCreatePinnedToCore(sensorTask,  "SensorTask", 4096, NULL, 1, NULL, 0);
  xTaskCreatePinnedToCore(stepperTask, "StepperTask",4096, NULL, 1, NULL, 1);
  xTaskCreatePinnedToCore(motorTask,   "MotorTask",  2048, NULL, 1, NULL, 0);
}

void loop() {
  // No usamos loop()
  vTaskDelay(pdMS_TO_TICKS(1000));
}

// === sensorTask ===
// Lee fuerza y distancia, decide modo de operación y velocidad del stepper
void sensorTask(void* pvParameters) {
  (void) pvParameters;
  String DIRECCION;

  for (;;) {
    // 1) Lee fuerza
    int raw      = analogRead(FORWARD_SENSOR_FORCE);
    int forcePct = map(raw, 0, 4095, 0, 100);
    bool force_min = (forcePct >= FORCE_THRESHOLD_MIN);
    bool force_50 = (forcePct >= FORCE_THRESHOLD_50);

    // Segundo sensor
    int raw2      = analogRead(BACKWARD_SENSOR_FORCE);
    int forcePct2 = map(raw2, 0, 2900, 0, 100);
    bool force_min_2 = (forcePct2 >= FORCE_THRESHOLD_MIN);
    bool force_50_2 = (forcePct2 >= FORCE_THRESHOLD_50);

    if(forcePct > forcePct2){
      DIRECCION = "ADELANTE";
      direccionStepper = HIGH;
    } else if (forcePct2 > forcePct){
      DIRECCION = "ATRAS";
      direccionStepper = LOW;
    }else{
      DIRECCION = "DETENIDO";
    }

    // 2) Proximidad con la distancia recibida
    bool near = (distanciaRecibida > 0 && distanciaRecibida <= DIST_THRESHOLD);

    // 3) Lógica según estadoPi
    if (estadoPi == 2 || estadoPi == 4) {
      drillBack = false;
      // === bloque original para estados 2 y 3 ===
      if (forcePct == forcePct2 || (!force_min && !force_min_2)) {
        // Fuerzas iguales o muy bajas: detener todo
        stepperEnabled = false;
        motorEnabled   = false;
      }
      else if (!near) {
        // Fuerza mínima pero lejos (>10cm):
        //   • Stepper con velocidad variable
        //   • DC OFF
        drillBack = true;
        stepperEnabled = true;
        motorEnabled   = false;
        stepperSpeed   = map(max(forcePct,forcePct2), 0, 100, MIN_STEP_SPEED, MAX_STEP_SPEED);
        digitalWrite(STEPPER_DIR, direccionStepper);
      }
      else if (force_50 && direccionStepper == HIGH) {
        // Fuerza al 50% y cerca (≤10cm):
        //   • Ambos motores ON a velocidad fija
        stepperEnabled = true;
        motorEnabled   = true;
        stepperSpeed   = STEP_DELAY_FIXED;
        digitalWrite(STEPPER_DIR, direccionStepper);
      }
      else if (force_50_2 && direccionStepper == LOW) {
        // Fuerza al 50% y cerca (≤10cm):
        //   • Ambos motores ON a velocidad fija
        stepperEnabled = true;
        motorEnabled   = true;
        stepperSpeed   = STEP_DELAY_FIXED;
        digitalWrite(STEPPER_DIR, direccionStepper);
      }
      else {
        // Cerca pero sin comando de avance
        stepperEnabled = false;
        motorEnabled   = false;
      }

      Serial.printf("F1=%d%% F2=%d%% Dir=%s Dist=%dmm \n",
                    forcePct, forcePct2, DIRECCION.c_str(), distanciaRecibida);
    }
    else {
      // === estados 1 y 3: código “idle” o lo que quieras aquí ===
      stepperEnabled = false;
      motorEnabled   = false;
      if (!drillBack && distanciaRecibida < DIST_SCREWED && (estadoPi == 1 || estadoPi == 3)){
        stepperEnabled = true;
        digitalWrite(STEPPER_DIR, LOW);
        digitalWrite(STEPPER_ENABLE, LOW); // habilita driver
        for (int i = 0; i < 6*STEPS_PER_REV; i++) {
          digitalWrite(STEPPER_ENABLE, LOW); // habilita driver
          digitalWrite(STEPPER_STEP, LOW);
          ets_delay_us(MAX_STEP_SPEED*1.5);
          digitalWrite(STEPPER_STEP, HIGH);
          ets_delay_us(MAX_STEP_SPEED*1.5);
        }
        stepperEnabled = false;
        drillBack = true;
        // ets_delay_us(1500);
        // drillBack = false;
      }
    }

    vTaskDelay(pdMS_TO_TICKS(50));
  }
}

// === stepperTask ===
// Gira el motor a pasos con la velocidad definida por stepperSpeed
void stepperTask(void* pvParameters) {
  (void) pvParameters;
  for (;;) {
    if ((stepperEnabled && distanciaRecibida > DIST_SCREWED) || (stepperEnabled && direccionStepper == LOW)) {
    //if (stepperEnabled) {
      digitalWrite(STEPPER_ENABLE, LOW); // habilita driver
      digitalWrite(STEPPER_STEP, HIGH);
      ets_delay_us(stepperSpeed);
      digitalWrite(STEPPER_STEP, LOW);
      ets_delay_us(stepperSpeed);
      taskYIELD();
    } else {
      digitalWrite(STEPPER_ENABLE, HIGH);
      vTaskDelay(pdMS_TO_TICKS(10));
    }
  }
}

// === motorTask ===
// Controla el motor DC (DRV8833) ON/OFF según motorEnabledvoid motorTask(void* pvParameters) {
void motorTask(void* pvParameters) {
  (void) pvParameters;

  for (;;) {
    if (motorEnabled && direccionStepper == HIGH && distanciaRecibida > DIST_SCREWED) {
      // gira “hacia adelante”
      analogWrite(DC_ENABLE, 100);
      digitalWrite(DC_DIR, HIGH);
    } 
    else if (motorEnabled && direccionStepper == LOW){
      // gira “hacia atrás"
      analogWrite(DC_ENABLE, 100);
      digitalWrite(DC_DIR, LOW);
    }
    else {
      // stop / coast
      analogWrite(DC_ENABLE, 0);
      digitalWrite(DC_DIR, LOW);
    }
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}
