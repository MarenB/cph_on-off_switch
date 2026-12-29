#include <Arduino.h>
#include <SoftwareSerial.h>

// Leitungstest ohne Oszi. Gleiche Verdrahtung wie die Schalter-Firmware (src/main.cpp).
// Sendet NUR den Aus-Befehl (06/05/00, wie in den Mitschnitten), startet die Heizung also nicht.
// Bedienung: Monitor mit 115200 Baud oeffnen, Test laeuft einmal; jede weitere Eingabe wiederholt ihn.
// Optional: A0 ueber 10 k an die BLAUE LEITUNG (Heizungsseite der 470 Ohm) fuer die echte Spannung dort.
//           Ohne diese Verbindung sind die A0-Werte bedeutungslos.

static const uint8_t PIN_RX = 2, PIN_TX = 3, PIN_DUMMY_TX = 4, PIN_SW = 5, PIN_HOLD = 7, PIN_BLUE = 8;
static const uint16_t HALF_US = 102;
static const uint8_t OFF_FRAME[16] = {0xAA, 0x66, 0x06, 0x0B, 0, 0, 0, 0, 0x01, 0x05, 0, 0, 0, 0x0A, 0, 0x21};

static SoftwareSerial sig(PIN_RX, PIN_DUMMY_TX);

static inline void txLine(bool low) { if (low) PORTD |= _BV(PD3); else PORTD &= ~_BV(PD3); }
static inline bool rxHigh() { return PIND & _BV(PD2); }

static uint8_t percentHigh() {                    // Anteil High ueber ca. 200 ms
  uint16_t h = 0;
  for (uint16_t i = 0; i < 1000; i++) { h += rxHigh(); delayMicroseconds(200); }
  return h / 10;
}

static void printA0() {
  analogRead(A0);
  Serial.print(F("   A0 (nur wenn verdrahtet): "));
  Serial.print(analogRead(A0) * 5.0 / 1023.0, 2); Serial.println(F(" V"));
}

static uint8_t txBit(bool high) {                 // Bit senden und in der Mitte an D2 zuruecklesen; 1 = falsch
  txLine(!high); delayMicroseconds(HALF_US);
  uint8_t bad = rxHigh() != high;
  delayMicroseconds(HALF_US);
  return bad;
}

static uint16_t sendOff() {
  uint16_t bad = 0;
  for (uint8_t n = 0; n < sizeof OFF_FRAME; n++) {
    uint8_t c = OFF_FRAME[n];
    noInterrupts();
    bad += txBit(false);
    for (uint8_t i = 0; i < 8; i++) { bad += txBit(c & 1); c >>= 1; }
    bad += txBit(true);
    interrupts();
  }
  return bad;
}

static void runTest() {
  sig.stopListening();
  Serial.println(F("\n=== Leitungstest ==="));
  Serial.print(F("Schalter D5: ")); Serial.println(digitalRead(PIN_SW) ? F("HIGH = EIN") : F("LOW = AUS"));

  txLine(false);
  pinMode(PIN_RX, INPUT); delay(20);
  uint8_t idle = percentHigh();
  printA0();
  pinMode(PIN_RX, INPUT_PULLUP); delay(20);
  uint8_t idlePu = percentHigh();
  pinMode(PIN_RX, INPUT); delay(20);
  Serial.print(F("1 Ruhepegel D2: ")); Serial.print(idle); Serial.print(F(" % High, mit internem Pull-up "));
  Serial.print(idlePu); Serial.println(F(" % High"));

  txLine(true); delay(20);
  bool pulled = !rxHigh();
  printA0();
  txLine(false); delay(5);
  Serial.print(F("2 Transistor zieht D2 auf Low: ")); Serial.println(pulled ? F("ja") : F("NEIN"));

  static uint8_t rx[64];
  uint16_t badMax = 0; uint8_t replies = 0; uint16_t total = 0;
  for (uint8_t k = 0; k < 6; k++) {
    uint16_t bad = sendOff();
    if (bad > badMax) badMax = bad;
    sig.listen();
    uint8_t n = 0; uint32_t t0 = millis();
    while (millis() - t0 < 1000) if (sig.available()) { uint8_t c = sig.read(); if (n < sizeof rx) rx[n++] = c; }
    sig.stopListening();
    total += n;
    bool ok = false;
    for (uint8_t i = 0; i + 57 <= n && !ok; i++) {
      if (rx[i] != 0xAA || rx[i + 1] != 0x77) continue;
      uint8_t s = 0;
      for (uint8_t j = 2; j < 56; j++) s += rx[i + j];
      ok = s == rx[i + 56];
    }
    replies += ok;
    Serial.print(F("3 Aus-Rahmen ")); Serial.print(k + 1); Serial.print(F(": Echofehler ")); Serial.print(bad);
    Serial.print(F("/160 Bit, empfangen ")); Serial.print(n); Serial.print(ok ? F(" Byte, gueltige Antwort:") : F(" Byte:"));
    for (uint8_t i = 0; i < n; i++) { Serial.print(rx[i] < 16 ? F(" 0") : F(" ")); Serial.print(rx[i], HEX); }
    Serial.println();
  }

  Serial.print(F("ERGEBNIS: "));
  if (idle < 95 && idlePu >= 95) Serial.println(F("Leitung ohne Pull-up/offen -> blau pruefen, 4,7 k von blau nach +5 V"));
  else if (idle < 95)  Serial.println(F("Leitung liegt auf Low oder ist unruhig -> Transistor-Pinbelegung, Kurzschluss, Masse pruefen"));
  else if (!pulled)    Serial.println(F("Transistor schaltet nicht -> Pinbelegung BC547, 1 k an D3, Emitter an GND pruefen"));
  else if (badMax)     Serial.println(F("Sendesignal gestoert -> Pull-up zu schwach oder Heizung sendet dagegen"));
  else if (replies)    Serial.println(F("Verbindung in beide Richtungen OK -> Fehler liegt in der Schalter-Logik"));
  else if (total)      Serial.println(F("Heizung sendet etwas, aber nicht lesbar -> Ausgabe oben aufheben"));
  else                 Serial.println(F("Sendeseite am Nano OK, Heizung antwortet nicht -> Masse, blaue Ader, Low-Pegel hinter den 470 Ohm pruefen"));
  Serial.println(F("Wiederholen: beliebige Eingabe senden"));
}

void setup() {
  digitalWrite(PIN_HOLD, RELAY_ON); digitalWrite(PIN_BLUE, RELAY_ON);   // Blau auf den Nano legen
  pinMode(PIN_HOLD, OUTPUT); pinMode(PIN_BLUE, OUTPUT);
  pinMode(PIN_TX, OUTPUT); txLine(false);
  pinMode(PIN_SW, INPUT);
  Serial.begin(115200);
  sig.begin(4800);
  delay(500);
  runTest();
}

void loop() {
  if (!Serial.available()) return;
  delay(20);
  while (Serial.available()) Serial.read();
  runTest();
}
