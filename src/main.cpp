#include <Arduino.h>
#include <SoftwareSerial.h>

// Sunster-Standheizung: Ein-/Aus-Schalter statt Original-Bedienteil (Arduino Nano, 5 V)
//
// Der Nano ist der EINZIGE Master am blauen Draht (Original-Bedienteil abziehen!).
// Schalter EIN  -> Heizung startet auf fester Stufe (STAGE).
// Schalter AUS  -> Aus-Befehl, danach schweigt der Nano (wie das Original-Bedienteil).
//
// Verdrahtung (siehe docs/switch-unit.md):
//   D2  = RX   blaue Leitung ueber 470 Ohm (EIN gemeinsamer Widerstand fuer D2 und Kollektor)
//   D3  = TX   ueber 1 k an Basis BC547; Kollektor direkt an D2 (kein zweiter Widerstand), Emitter GND.  INVERTIERT: D3 HIGH = Leitung LOW
//   D5  = Schalter nach GND (INPUT_PULLUP), geschlossen = EIN
//   D13 = Status-LED (onboard); D6 = optionaler Ausgang fuer Schalterlampe (gleiches Muster, ueber Vorwiderstand)
//   D4  = Dummy-TX der SoftwareSerial, NICHT beschalten
//
// Protokoll: docs/protocol-notes.md. Die Sendefolgen sind aus Mitschnitten abgeleitet und NOCH NICHT an der Heizung getestet.
// LED: aus = Heizung aus | Dauerlicht = Heizung startet, laeuft oder laeuft nach (COOLDOWN_LED_MS nach Aus)
//      Blinken = Fehler (keine Antwort, Start misslungen, Heizung hat von selbst abgeschaltet, Schalter war beim Booten EIN);
//      Fehler loest man durch Schalter aus und wieder ein.
// USB-Seriell (115200) gibt nur Textmeldungen zur Diagnose aus, wird im Betrieb nicht gebraucht.

// ---- Einstellungen --------------------------------------------------------
static const uint8_t STAGE = 3;                   // feste Leistungsstufe 1..5 (1..3 und 5 in Mitschnitten gesehen)
static const bool    START_IF_ON_AT_BOOT = false; // false: nach Spannungswiederkehr erst Schalter aus/ein verlangen
static const uint8_t START_TRIES = 3;             // Ein-Befehl so oft senden, bis die Heizung "an" meldet
static const uint8_t OFF_BURST = 5;               // Aus-Befehl so oft wiederholen (wie das Bedienteil)
static const uint32_t NOREPLY_MS = 15000;         // ohne Antwort so lange: Fehler anzeigen
static const uint32_t COOLDOWN_LED_MS = 300000;   // LED nach Aus-Befehl noch so lange Dauerlicht (Nachlauf; Dauer GESCHAETZT, Bus ist dann still)
// ---------------------------------------------------------------------------

static const uint8_t PIN_RX = 2, PIN_TX = 3, PIN_DUMMY_TX = 4, PIN_SW = 5, PIN_LED = 13, PIN_LAMP = 6;
static const uint8_t REQ_LEN = 16, RSP_LEN = 57, MAX_LEN = 64;
static const uint16_t BIT_US = 207;               // 4800 Baud = 208,3 us minus Schleifen-Overhead
static const uint32_t POLL_MS = 1100;
static const uint16_t BYTE_GAP_MS = 20;
static const uint16_t DEBOUNCE_MS = 50;
static const uint8_t OFF_REPORTS_TO_FAULT = 3;    // so viele Antworten "aus" hintereinander im Betrieb = Heizung hat selbst abgeschaltet

enum State : uint8_t { S_IDLE, S_STARTING, S_RUNNING, S_STOPPING, S_FAULT };

static SoftwareSerial sig(PIN_RX, PIN_DUMMY_TX);

static State state = S_IDLE;
static bool swOn = false, swRaw = false;
static uint32_t swChangeMs = 0, lastPollMs = 0, lastByteMs = 0, lastRspMs = 0, stateSinceMs = 0;
static uint8_t tries = 0, offLeft = 0, offReports = 0;
static uint32_t offDoneMs = 0;
static bool offFirst = false, heaterOn = false, haveRsp = false;

static uint8_t buf[MAX_LEN];
static uint8_t bufN = 0, want = 0;
static uint8_t txf[REQ_LEN];

static inline void txLine(bool low) {             // low = blaue Leitung nach unten ziehen (D3 HIGH)
  if (low) PORTD |= _BV(PD3); else PORTD &= ~_BV(PD3);
}

static void txByte(uint8_t c) {                   // 8N1, LSB zuerst; je Byte Interrupts aus fuer sauberes Timing (2 ms)
  noInterrupts();
  txLine(true);  delayMicroseconds(BIT_US);
  for (uint8_t i = 0; i < 8; i++) { txLine((c & 1) == 0); c >>= 1; delayMicroseconds(BIT_US); }
  txLine(false); delayMicroseconds(BIT_US);
  interrupts();
}

// AA 66 <cmd> 0B 00 00 00 00 <stage> <run> <state> 00 00 <b13> 00 <Summe ab Index 2>
// Stufenmodus: [11] = 00. cmd 02 = abfragen, 06 = Befehl. run/state 06/02 = Betrieb, 04/00 und 05/00 = aus.
static void sendFrame(uint8_t cmd, uint8_t run, uint8_t st, uint8_t b13) {
  memset(txf, 0, REQ_LEN);
  txf[0] = 0xAA; txf[1] = 0x66; txf[2] = cmd; txf[3] = 0x0B;
  txf[8] = STAGE; txf[9] = run; txf[10] = st; txf[13] = b13;
  uint8_t s = 0;
  for (uint8_t i = 2; i < REQ_LEN - 1; i++) s += txf[i];
  txf[REQ_LEN - 1] = s;
  sig.stopListening();                            // eigenes Echo nicht als Empfang auswerten
  for (uint8_t i = 0; i < REQ_LEN; i++) txByte(txf[i]);
  txLine(false);
  sig.listen();
  bufN = 0; want = 0;
}

static void setState(State s, const __FlashStringHelper *why) {
  state = s; stateSinceMs = millis();
  Serial.print(F("state ")); Serial.print((uint8_t)s); Serial.print(F(" ")); Serial.println(why);
}

static void onFrame(const uint8_t *b, uint8_t n) {
  uint8_t s = 0;
  for (uint8_t i = 2; i < n - 1; i++) s += b[i];
  if (s != b[n - 1]) return;
  if (b[1] == 0x77 && n == RSP_LEN) {             // Antwort der Heizung; [4] = 01 an / 00 aus (gemessen)
    heaterOn = b[4] != 0;
    haveRsp = true;
    lastRspMs = millis();
  }
}

static void onByte(uint8_t c) {
  uint32_t now = millis();
  if (bufN && now - lastByteMs > BYTE_GAP_MS) { bufN = 0; want = 0; }
  lastByteMs = now;
  if (bufN == 0 && c != 0xAA) return;
  if (bufN == 1 && c != 0x66 && c != 0x77) { bufN = 0; if (c == 0xAA) buf[bufN++] = c; return; }
  buf[bufN++] = c;
  if (bufN == 4) { want = c + 5; if (want > MAX_LEN) { bufN = 0; want = 0; return; } }
  if (want && bufN == want) { onFrame(buf, bufN); bufN = 0; want = 0; }
}

static void readSwitch(uint32_t now) {
  bool raw = digitalRead(PIN_SW) == LOW;          // geschlossen = EIN
  if (raw != swRaw) { swRaw = raw; swChangeMs = now; }
  if (now - swChangeMs < DEBOUNCE_MS || raw == swOn) return;
  swOn = raw;
  lastPollMs = now - POLL_MS;                     // Reaktion sofort, nicht erst im naechsten Zyklus
  if (swOn) {
    tries = 0; haveRsp = false; offReports = 0;
    setState(S_STARTING, F("switch on"));
  } else {
    if (state != S_IDLE) { offLeft = OFF_BURST; offFirst = true; setState(S_STOPPING, F("switch off")); }
  }
}

static void protocolLoop(uint32_t now) {
  if (now - lastPollMs < POLL_MS) return;
  if (bufN || now - lastByteMs < 30) return;      // Antwort der Heizung laeuft noch
  lastPollMs = now;

  switch (state) {
    case S_STARTING:
      if (haveRsp && heaterOn && now - lastRspMs < 2 * POLL_MS) { setState(S_RUNNING, F("heater reports on")); break; }
      if (tries >= START_TRIES) { setState(S_FAULT, F("start failed")); break; }
      tries++;
      haveRsp = false;
      sendFrame(0x06, 0x06, 0x02, 0x0A);          // Ein-Befehl (gemessen)
      break;
    case S_RUNNING:
      if (haveRsp && !heaterOn) { if (++offReports >= OFF_REPORTS_TO_FAULT) setState(S_FAULT, F("heater went off by itself")); }
      else offReports = 0;
      haveRsp = false;
      if (state == S_RUNNING) {
        if (now - lastRspMs > NOREPLY_MS && now - stateSinceMs > NOREPLY_MS) setState(S_FAULT, F("no reply"));
        else sendFrame(0x02, 0x06, 0x02, 0x0A);   // normale Abfrage im Betrieb (gemessen)
      }
      break;
    case S_STOPPING:
      if (offFirst) { sendFrame(0x06, 0x04, 0x00, 0x00); offFirst = false; }   // wie ablauf3: erst 04/00, b13=00
      else          { sendFrame(0x06, 0x05, 0x00, 0x0A); }
      if (offLeft && --offLeft == 0) { offDoneMs = millis(); setState(S_IDLE, F("off sent")); }
      break;
    default:                                      // IDLE und FAULT: nichts senden
      break;
  }
}

static void ledLoop(uint32_t now) {
  bool on = false;
  switch (state) {
    case S_STARTING:
    case S_RUNNING:
    case S_STOPPING: on = true; break;
    case S_FAULT:    on = (now / 125) & 1; break;
    default: on = offDoneMs && now - offDoneMs < COOLDOWN_LED_MS; break;   // Nachlauf
  }
  digitalWrite(PIN_LED, on);
  digitalWrite(PIN_LAMP, on);
}

void setup() {
  pinMode(PIN_TX, OUTPUT);
  txLine(false);                                  // Leitung zuerst frei lassen
  pinMode(PIN_SW, INPUT_PULLUP);
  pinMode(PIN_LED, OUTPUT);
  pinMode(PIN_LAMP, OUTPUT);
  pinMode(PIN_RX, INPUT);
  Serial.begin(115200);
  sig.begin(4800);
  delay(100);
  swRaw = swOn = (digitalRead(PIN_SW) == LOW);
  swChangeMs = millis();
  Serial.println(F("heater-switch ready"));
  if (swOn && !START_IF_ON_AT_BOOT) {
    Serial.println(F("switch is ON at boot: turn off and on again to start"));
    setState(S_FAULT, F("waiting for switch off"));   // Schalter war schon EIN: nicht starten
  }
}

void loop() {
  while (sig.available()) onByte((uint8_t)sig.read());
  uint32_t now = millis();
  readSwitch(now);
  protocolLoop(now);
  ledLoop(now);
}
