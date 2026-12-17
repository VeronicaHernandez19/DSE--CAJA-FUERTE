#define IR_USE_AVR_TIMER1
#include <IRremote.hpp>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <EEPROM.h>
#include "DHT.h"

const int IR_RECEIVE_PIN = 3;

// Módulo LCD 16x2 I2C (prueba 0x27 o 0x3F si no muestra texto)
LiquidCrystal_I2C lcd(0x27, 16, 2);

// Módulo I2C del teclado matricial
const byte DIR_TECLADO = 0x20;
const char teclas[4][4] PROGMEM = {
  {'D', 'C', 'B', 'A'},
  {'#', '9', '6', '3'},
  {'0', '8', '5', '2'},
  {'*', '7', '4', '1'}
};

// Antirrebote no bloqueante para el teclado matricial
unsigned long ultimaLecturaTeclado = 0;
const unsigned long INTERVALO_TECLADO = 180;

// Pines del LED RGB (PWM)
const int pinRojo = 5;
const int pinVerde = 6;
const int pinAzul = 9;

// Pines del motor paso a paso (IN1, IN2, IN3, IN4)
const int pin1 = 4;
const int pin2 = 7;
const int pin3 = 8;
const int pin4 = 12;

const int buzzerPin = 10;

// Sensor DHT11 en pin digital 2
#define DHTPIN 2
#define DHTTYPE DHT11
DHT dht(DHTPIN, DHTTYPE);

// Umbrales de alerta (ajusta estos valores según tu prueba)
const float UMBRAL_TEMP = 30.0; // °C
const float UMBRAL_HUM  = 70.0; // %

// Lectura periódica sin bloquear el control IR
unsigned long ultimaLecturaDHT = 0;
const unsigned long INTERVALO_DHT = 2000; // 2 segundos entre lecturas

// Tiempo en ms entre pasos (2 ms es el límite rápido; si vibra y no gira, usa 3)
int velocidad = 2;

// 2048 pasos = 360° en paso completo -> 512 pasos = 90°
const int PASOS_90_GRADOS = 512;

// Secuencia de paso completo
const uint8_t secuencia[4][4] PROGMEM = {
  {1, 1, 0, 0},
  {0, 1, 1, 0},
  {0, 0, 1, 1},
  {1, 0, 0, 1}
};

// EEPROM para persistir contraseña personalizada
const int EEPROM_MAGIC_ADDR = 0;
const byte EEPROM_MAGIC_VALUE = 0x5A;
const int EEPROM_PASS_ADDR = 1;

const char CLAVE_DEFECTO[5] = "1234";
char contrasenaActual[5] = "1234";
const int MAX_INTENTOS = 3;
int intentosFallidos = 0;
bool sistemaBloqueado = false;
bool contrasenaValidada = false; // true = caja abierta / desbloqueada

// Estados del flujo de contraseña
enum ModoClave : uint8_t {
  MODO_NORMAL,
  MODO_VERIFICAR_ACTUAL_CAMBIAR,
  MODO_INGRESAR_NUEVA_CLAVE,
  MODO_VERIFICAR_ACTUAL_RESET
};
ModoClave modoClave = MODO_NORMAL;

char secuenciaNumeros[5] = "";
uint8_t longitudSecuencia = 0;
char ultimaTecla[13] = "---";

void setUltimaTecla(const char* texto) {
  strncpy(ultimaTecla, texto, sizeof(ultimaTecla) - 1);
  ultimaTecla[sizeof(ultimaTecla) - 1] = '\0';
}

void guardarContrasenaEnEEPROM(const char* nuevaClave) {
  strcpy(contrasenaActual, nuevaClave);
  for (int i = 0; i < 4; i++) {
    EEPROM.write(EEPROM_PASS_ADDR + i, contrasenaActual[i]);
  }
  EEPROM.write(EEPROM_MAGIC_ADDR, EEPROM_MAGIC_VALUE);
}

void cargarContrasenaDesdeEEPROM() {
  if (EEPROM.read(EEPROM_MAGIC_ADDR) == EEPROM_MAGIC_VALUE) {
    char temp[5];
    for (int i = 0; i < 4; i++) {
      temp[i] = (char)EEPROM.read(EEPROM_PASS_ADDR + i);
    }
    temp[4] = '\0';

    bool valida = true;
    for (int i = 0; i < 4; i++) {
      if (temp[i] < '0' || temp[i] > '9') {
        valida = false;
        break;
      }
    }

    if (valida) {
      strcpy(contrasenaActual, temp);
      return;
    }
  }

  guardarContrasenaEnEEPROM(CLAVE_DEFECTO);
}

void setColor(int rojo, int verde, int azul) {
  rojo = constrain(rojo, 0, 255);
  verde = constrain(verde, 0, 255);
  azul = constrain(azul, 0, 255);

  analogWrite(pinRojo, rojo);
  analogWrite(pinVerde, verde);
  analogWrite(pinAzul, azul);
}

void apagarBobinas() {
  digitalWrite(pin1, LOW);
  digitalWrite(pin2, LOW);
  digitalWrite(pin3, LOW);
  digitalWrite(pin4, LOW);
}

void pitidoCorrecto() {
  tone(buzzerPin, 520, 45);
  delay(65);
  noTone(buzzerPin);
}

void pitidoErrorGrave() {
  tone(buzzerPin, 240, 140);
  delay(180);
  tone(buzzerPin, 210, 160);
  delay(200);
  noTone(buzzerPin);
}

void alarmaHumedad() {
  tone(buzzerPin, 360, 70);
  delay(100);
  tone(buzzerPin, 420, 70);
  delay(100);
  tone(buzzerPin, 360, 70);
  delay(100);
  noTone(buzzerPin);
}

void sonarBloqueo() {
  for (int i = 0; i < 3; i++) {
    tone(buzzerPin, 260, 120);
    delay(170);
  }
  noTone(buzzerPin);
}

void mostrarPantallaBloqueo() {
  setColor(255, 0, 0);
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print(F("SISTEMA"));
  lcd.setCursor(0, 1);
  lcd.print(F("BLOQUEADO"));
}

void moverMotor(int pasos, bool horario) {
  int indice = 0;

  for (int i = 0; i < pasos; i++) {
    digitalWrite(pin1, pgm_read_byte(&secuencia[indice][0]));
    digitalWrite(pin2, pgm_read_byte(&secuencia[indice][1]));
    digitalWrite(pin3, pgm_read_byte(&secuencia[indice][2]));
    digitalWrite(pin4, pgm_read_byte(&secuencia[indice][3]));

    if (horario) {
      indice++;
      if (indice > 3) indice = 0;
    } else {
      indice--;
      if (indice < 0) indice = 3;
    }

    delay(velocidad);
  }

  apagarBobinas();
}

void limpiarFila(int fila) {
  lcd.setCursor(0, fila);
  lcd.print(F("                "));
  lcd.setCursor(0, fila);
}

void mostrarPantallaPrincipal() {
  if (sistemaBloqueado) {
    mostrarPantallaBloqueo();
    return;
  }

  limpiarFila(0);
  if (modoClave == MODO_VERIFICAR_ACTUAL_CAMBIAR) {
    lcd.print(F("Actual p/cambiar"));
  } else if (modoClave == MODO_INGRESAR_NUEVA_CLAVE) {
    lcd.print(F("Nueva clave 4d"));
  } else if (modoClave == MODO_VERIFICAR_ACTUAL_RESET) {
    lcd.print(F("Actual p/reset"));
  } else {
    lcd.print(F("Tecla: "));
    lcd.print(ultimaTecla);
  }

  limpiarFila(1);

  if (modoClave != MODO_NORMAL) {
    if (longitudSecuencia == 0) {
      lcd.print(F("Ingresa 4 num..."));
    } else {
      lcd.print(F("Dig: "));
      lcd.print(secuenciaNumeros);
    }
  } else if (contrasenaValidada) {
    lcd.print(F("ABIERTA ST/A"));
  } else if (longitudSecuencia == 0) {
    lcd.print(F("Ingresa 4 num..."));
  } else {
    lcd.print(F("Clave: "));
    lcd.print(secuenciaNumeros);
  }
}

void mostrarEnLCD(const char* etiqueta) {
  setUltimaTecla(etiqueta);
  mostrarPantallaPrincipal();
}

void borrarUltimoDigito(const char* origenTecla) {
  setUltimaTecla(origenTecla);

  if (longitudSecuencia > 0) {
    longitudSecuencia--;
    secuenciaNumeros[longitudSecuencia] = '\0';
    Serial.print(F("[BORRAR] Tecla "));
    Serial.print(origenTecla);
    Serial.print(F(" -> Ultimo digito borrado. Actual: "));
    Serial.println(longitudSecuencia > 0 ? secuenciaNumeros : "(vacio)");
  } else {
    Serial.print(F("[BORRAR] Tecla "));
    Serial.print(origenTecla);
    Serial.println(F(" -> No hay digitos para borrar"));
  }

  mostrarPantallaPrincipal();
}

void borrarSecuenciaCompleta(const char* origenTecla) {
  setUltimaTecla(origenTecla);
  longitudSecuencia = 0;
  secuenciaNumeros[0] = '\0';

  Serial.print(F("[LIMPIAR] Tecla "));
  Serial.print(origenTecla);
  Serial.println(F(" -> Secuencia completa borrada"));

  mostrarPantallaPrincipal();
}

void iniciarFlujoClave(ModoClave nuevoModo, const char* origenTecla) {
  setUltimaTecla(origenTecla);
  longitudSecuencia = 0;
  secuenciaNumeros[0] = '\0';

  if (contrasenaValidada) {
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print(F("CIERRA CAJA PRIM"));
    lcd.setCursor(0, 1);
    lcd.print(F("Usa ST/REPT o A"));
    Serial.println(F("No se puede modificar clave con la caja abierta"));
    delay(1200);
    mostrarPantallaPrincipal();
    return;
  }

  modoClave = nuevoModo;
  Serial.print(F("Flujo de clave iniciado por "));
  Serial.println(origenTecla);
  mostrarPantallaPrincipal();
}

void girarReversaUnaVez(const char* origenTecla = "ST/REPT") {
  setUltimaTecla(origenTecla);

  if (contrasenaValidada) {
    setColor(0, 255, 0);
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print(F("CERRANDO CAJA"));
    lcd.setCursor(0, 1);
    lcd.print(F("Cerradura -90..."));
    Serial.print(F("Tecla "));
    Serial.print(origenTecla);
    Serial.println(F(" presionada -> Cerrando caja (-90 grados)"));
//false
    moverMotor(PASOS_90_GRADOS, true);
    contrasenaValidada = false;
    setColor(0, 0, 0);
    delay(400);
    mostrarPantallaPrincipal();
  } else {
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print(F("CIERRE IGNORADO"));
    lcd.setCursor(0, 1);
    lcd.print(F("Valida clave"));
    Serial.print(F("Tecla "));
    Serial.print(origenTecla);
    Serial.println(F(" presionada sin caja abierta -> Ignorado"));
    delay(1000);
    mostrarPantallaPrincipal();
  }
}

void mostrarHumedadTemperaturaEnLCD(const char* origenTecla = "EQ") {
  setUltimaTecla(origenTecla);
  setColor(180, 0, 255); // Morado al consultar temperatura/humedad

  float h = dht.readHumidity();
  float t = dht.readTemperature();

  lcd.clear();
  lcd.setCursor(0, 0);

  if (isnan(h) || isnan(t)) {
    lcd.print(F("Error DHT11"));
    lcd.setCursor(0, 1);
    lcd.print(F("Revisa conexion"));
    Serial.print(F("Error al leer el sensor DHT11 al pulsar "));
    Serial.println(origenTecla);
  } else {
    lcd.print(F("Hum: "));
    lcd.print(h, 1);
    lcd.print(F(" %"));

    lcd.setCursor(0, 1);
    lcd.print(F("Temp: "));
    lcd.print(t, 1);
    lcd.print(F(" C"));

    Serial.print(origenTecla);
    Serial.print(F(" presionado -> Humedad: "));
    Serial.print(h);
    Serial.print(F("%  |  Temperatura: "));
    Serial.print(t);
    Serial.println(F(" °C"));
  }

  delay(2000);
  setColor(0, 0, 0);
  mostrarPantallaPrincipal();
}

void registrarNumero(char digito) {
  if (sistemaBloqueado) {
    mostrarPantallaBloqueo();
    return;
  }

  if (modoClave == MODO_NORMAL && contrasenaValidada) {
    longitudSecuencia = 0;
    secuenciaNumeros[0] = '\0';
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print(F("CAJA YA ABIERTA"));
    lcd.setCursor(0, 1);
    lcd.print(F("Usa ST/REPT o A"));
    Serial.println(F("Caja abierta: presiona ST/REPT o A para cerrar antes de ingresar clave"));
    delay(1000);
    mostrarPantallaPrincipal();
    return;
  }

  if (longitudSecuencia < 4) {
    secuenciaNumeros[longitudSecuencia] = digito;
    longitudSecuencia++;
    secuenciaNumeros[longitudSecuencia] = '\0';
  }
  mostrarPantallaPrincipal();

  if (longitudSecuencia >= 4) {
    delay(400);
    verificarContrasena();
  }
}

void verificarContrasena() {
  if (modoClave == MODO_VERIFICAR_ACTUAL_CAMBIAR) {
    lcd.clear();
    lcd.setCursor(0, 0);
    if (strcmp(secuenciaNumeros, contrasenaActual) == 0) {
      modoClave = MODO_INGRESAR_NUEVA_CLAVE;
      setColor(0, 255, 0);
      lcd.print(F("CLAVE ACTUAL OK"));
      lcd.setCursor(0, 1);
      lcd.print(F("Pon nueva clave"));
      Serial.println(F("Clave actual correcta -> Ingresa nueva clave de 4 digitos"));
      pitidoCorrecto();
      delay(900);
      setColor(0, 0, 0);
    } else {
      modoClave = MODO_NORMAL;
      setColor(255, 0, 0);
      lcd.print(F("CLAVE ACTUAL"));
      lcd.setCursor(0, 1);
      lcd.print(F("INCORRECTA"));
      Serial.println(F("Clave actual incorrecta -> Cambio cancelado"));
      pitidoErrorGrave();
      delay(1000);
      setColor(0, 0, 0);
    }
    longitudSecuencia = 0;
    secuenciaNumeros[0] = '\0';
    mostrarPantallaPrincipal();
    return;
  }

  if (modoClave == MODO_INGRESAR_NUEVA_CLAVE) {
    guardarContrasenaEnEEPROM(secuenciaNumeros);
    modoClave = MODO_NORMAL;
    intentosFallidos = 0;
    setColor(0, 255, 0);
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print(F("CLAVE GUARDADA"));
    lcd.setCursor(0, 1);
    lcd.print(F("Nueva: "));
    lcd.print(contrasenaActual);
    Serial.print(F("Nueva contrasena guardada: "));
    Serial.println(contrasenaActual);
    pitidoCorrecto();
    delay(1300);
    setColor(0, 0, 0);
    longitudSecuencia = 0;
    secuenciaNumeros[0] = '\0';
    mostrarPantallaPrincipal();
    return;
  }

  if (modoClave == MODO_VERIFICAR_ACTUAL_RESET) {
    lcd.clear();
    lcd.setCursor(0, 0);
    if (strcmp(secuenciaNumeros, contrasenaActual) == 0) {
      guardarContrasenaEnEEPROM(CLAVE_DEFECTO);
      modoClave = MODO_NORMAL;
      intentosFallidos = 0;
      setColor(0, 255, 0);
      lcd.print(F("RESET A 1234 OK"));
      lcd.setCursor(0, 1);
      lcd.print(F("Clave: 1234"));
      Serial.println(F("Clave actual correcta -> Restablecida a 1234"));
      pitidoCorrecto();
      delay(1300);
      setColor(0, 0, 0);
    } else {
      modoClave = MODO_NORMAL;
      setColor(255, 0, 0);
      lcd.print(F("CLAVE ACTUAL"));
      lcd.setCursor(0, 1);
      lcd.print(F("INCORRECTA"));
      Serial.println(F("Clave actual incorrecta -> Reset a 1234 cancelado"));
      pitidoErrorGrave();
      delay(1000);
      setColor(0, 0, 0);
    }
    longitudSecuencia = 0;
    secuenciaNumeros[0] = '\0';
    mostrarPantallaPrincipal();
    return;
  }

  if (contrasenaValidada) {
    longitudSecuencia = 0;
    secuenciaNumeros[0] = '\0';
    mostrarPantallaPrincipal();
    return;
  }

  lcd.clear();
  lcd.setCursor(0, 0);

  if (strcmp(secuenciaNumeros, contrasenaActual) == 0) {
    intentosFallidos = 0;
    contrasenaValidada = true;
    setColor(0, 255, 0);
    lcd.print(F("CONTRASENA"));
    lcd.setCursor(0, 1);
    lcd.print(F("CORRECTA"));
    Serial.println(F("Resultado: CONTRASENA CORRECTA -> Abriendo caja (+90 grados)..."));
    pitidoCorrecto();
//true
    moverMotor(PASOS_90_GRADOS, false);
    delay(500);
    setColor(0, 0, 0);
  } else {
    intentosFallidos++;
    contrasenaValidada = false;
    apagarBobinas();
    setColor(255, 0, 0);
    lcd.print(F("CONTRASENA"));
    lcd.setCursor(0, 1);
    lcd.print(F("INCORRECTA"));
    Serial.print(F("Resultado: CONTRASENA INCORRECTA (Intento "));
    Serial.print(intentosFallidos);
    Serial.print(F("/"));
    Serial.print(MAX_INTENTOS);
    Serial.println(F(")"));

    pitidoErrorGrave();
    delay(900);

    if (intentosFallidos >= MAX_INTENTOS) {
      sistemaBloqueado = true;
      longitudSecuencia = 0;
      secuenciaNumeros[0] = '\0';
      Serial.println(F("ALERTA: 3 intentos fallidos -> SISTEMA BLOQUEADO"));

      mostrarPantallaBloqueo();
      sonarBloqueo();
      delay(2000);

      sistemaBloqueado = false;
      intentosFallidos = 0;
      contrasenaValidada = false;
      modoClave = MODO_NORMAL;
      setUltimaTecla("---");
      setColor(0, 0, 0);
      Serial.println(F("Sistema reiniciado tras bloqueo"));
      mostrarPantallaPrincipal();

      return;
    }

    setColor(0, 0, 0);
  }

  longitudSecuencia = 0;
  secuenciaNumeros[0] = '\0';
  mostrarPantallaPrincipal();
}

void comprobarDHT11() {
  if (millis() - ultimaLecturaDHT < INTERVALO_DHT) {
    return;
  }
  ultimaLecturaDHT = millis();

  float h = dht.readHumidity();
  float t = dht.readTemperature();

  if (isnan(h) || isnan(t)) {
    Serial.println(F("Error al leer el sensor DHT11"));
    return;
  }

  Serial.print(F("Humedad: "));
  Serial.print(h);
  Serial.print(F("%  |  Temperatura: "));
  Serial.print(t);
  Serial.println(F(" °C"));

  bool superaTemp = (t > UMBRAL_TEMP);
  bool superaHum  = (h > UMBRAL_HUM);

  if (superaTemp || superaHum) {
    setColor(0, 0, 255); // Azul al superar umbral de temperatura o humedad
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print(F("cuidado"));
    lcd.setCursor(0, 1);
    lcd.print(F("T:"));
    lcd.print(t, 0);
    lcd.print(F("C H:"));
    lcd.print(h, 0);
    lcd.print(F("%"));

    Serial.println(F("ALERTA: cuidado (temperatura y humedad superan el umbral)"));
    delay(1200);
    setColor(0, 0, 0);
    mostrarPantallaPrincipal();
  }
}

void procesarTecla(uint16_t comando) {
  if (sistemaBloqueado) {
    mostrarPantallaBloqueo();
    return;
  }

  switch (comando) {
    case 0x45: mostrarEnLCD("POWER");      break;
    case 0x16: mostrarEnLCD("0");          registrarNumero('0'); break;
    case 0x0C: mostrarEnLCD("1");          registrarNumero('1'); break;
    case 0x18: mostrarEnLCD("2");          registrarNumero('2'); break;
    case 0x5E: mostrarEnLCD("3");          registrarNumero('3'); break;
    case 0x08: mostrarEnLCD("4");          registrarNumero('4'); break;
    case 0x1C: mostrarEnLCD("5");          registrarNumero('5'); break;
    case 0x5A: mostrarEnLCD("6");          registrarNumero('6'); break;
    case 0x42: mostrarEnLCD("7");          registrarNumero('7'); break;
    case 0x52: mostrarEnLCD("8");          registrarNumero('8'); break;
    case 0x4A: mostrarEnLCD("9");          registrarNumero('9'); break;
    case 0x47: mostrarEnLCD("FUNC/STOP");  break;
    case 0x46: mostrarEnLCD("VOL+");       break;
    case 0x15: mostrarEnLCD("VOL-");       break;
    case 0x44: borrarUltimoDigito("PREV"); break;
    case 0x40: mostrarEnLCD("NEXT");       break;
    case 0x43: borrarSecuenciaCompleta("PLAY/PAUSE"); break;
    case 0x07: iniciarFlujoClave(MODO_VERIFICAR_ACTUAL_RESET,   "ABAJO");  break;
    case 0x09: iniciarFlujoClave(MODO_VERIFICAR_ACTUAL_CAMBIAR, "ARRIBA"); break;
    case 0x19: mostrarHumedadTemperaturaEnLCD("EQ"); break;
    case 0x0D: girarReversaUnaVez("ST/REPT"); break;
    default: {
      char buf[12];
      snprintf(buf, sizeof(buf), "0x%X", comando);
      mostrarEnLCD(buf);
      break;
    }
  }
}

char leerTeclado() {
  for (byte f = 0; f < 4; f++) {
    Wire.beginTransmission(DIR_TECLADO);
    Wire.write(0xFF & ~(1 << f));
    Wire.endTransmission();

    Wire.requestFrom(DIR_TECLADO, (byte)1);
    if (Wire.available()) {
      byte estado = Wire.read();
      for (byte c = 0; c < 4; c++) {
        if (!(estado & (1 << (c + 4)))) {
          return (char)pgm_read_byte(&teclas[f][c]);
        }
      }
    }
  }
  return 0;
}

void procesarTecladoMatricial() {
  if (sistemaBloqueado) {
    mostrarPantallaBloqueo();
    return;
  }

  if (millis() - ultimaLecturaTeclado < INTERVALO_TECLADO) {
    return;
  }

  char t = leerTeclado();
  if (!t) {
    return;
  }

  ultimaLecturaTeclado = millis();
  Serial.print(F("[TECLADO] Tecla: "));
  Serial.println(t);

  if (t >= '0' && t <= '9') {
    char etiqueta[2] = { t, '\0' };
    mostrarEnLCD(etiqueta);
    registrarNumero(t);
  } else if (t == '#') {
    borrarUltimoDigito("#");
  } else if (t == '*') {
    borrarSecuenciaCompleta("*");
  } else if (t == 'A') {
    girarReversaUnaVez("A");
  } else if (t == 'B') {
    mostrarHumedadTemperaturaEnLCD("B");
  } else if (t == 'C') {
    iniciarFlujoClave(MODO_VERIFICAR_ACTUAL_CAMBIAR, "C");
  } else if (t == 'D') {
    iniciarFlujoClave(MODO_VERIFICAR_ACTUAL_RESET, "D");
  } else {
    char etiqueta[2] = { t, '\0' };
    mostrarEnLCD(etiqueta);
  }
}

void setup() {
  Serial.begin(9600);
  Wire.begin();
  cargarContrasenaDesdeEEPROM();
  IrReceiver.begin(IR_RECEIVE_PIN, ENABLE_LED_FEEDBACK);
  dht.begin();

  pinMode(buzzerPin, OUTPUT);
  pitidoCorrecto();

  pinMode(pinRojo, OUTPUT);
  pinMode(pinVerde, OUTPUT);
  pinMode(pinAzul, OUTPUT);
  setColor(0, 0, 0);

  pinMode(pin1, OUTPUT);
  pinMode(pin2, OUTPUT);
  pinMode(pin3, OUTPUT);
  pinMode(pin4, OUTPUT);
  apagarBobinas();

  lcd.init();
  lcd.backlight();
  mostrarPantallaPrincipal();
  Serial.print(F("Listo. Clave activa: "));
  Serial.println(contrasenaActual);
}

void loop() {
  if (IrReceiver.decode()) {
    if (!(IrReceiver.decodedIRData.flags & IRDATA_FLAGS_IS_REPEAT)) {
      uint16_t comando = IrReceiver.decodedIRData.command;
      Serial.print(F("[HEX: 0x"));
      Serial.print(comando, HEX);
      Serial.println(F("] Comando recibido"));
      procesarTecla(comando);
    }
    IrReceiver.resume();
  }

  procesarTecladoMatricial();
  comprobarDHT11();
}