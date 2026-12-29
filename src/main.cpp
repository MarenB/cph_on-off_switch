#include <Arduino.h>
#include <SoftwareSerial.h>

// Sunster-Standheizung: Ein-/Aus-Schalter statt Original-Bedienteil (Arduino Nano, 5 V)
//
// Schalter im Armaturenbrett EIN -> DC/DC und Nano bekommen Strom, Relais legt Blau vom Display auf den Nano,
//                                   Nano haelt seine Versorgung selbst und startet die Heizung auf Stufe STAGE.
// Schalter AUS -> Nano laeuft ueber die Selbsthaltung weiter und sendet Aus, bis die Heizung "aus" bestaetigt.
//                 Erst dann geht Blau ans Display zurueck und der Nano schaltet sich selbst ab.
//
// Verdrahtung (siehe docs/wiring-and-behavior.md):
//   D2  = RX   blaue Leitung ueber 470 Ohm (EIN gemeinsamer Widerstand fuer D2 und Kollektor)
//   D3  = TX   ueber 1 k an Basis BC547; Kollektor direkt an D2, Emitter GND.  INVERTIERT: D3 HIGH = Leitung LOW
//   D5  = geschaltete 24 V ueber Spannungsteiler 47 k / 10 k, HIGH = EIN
//   D7  = Relais Selbsthaltung (parallel zum Schalter), D8 = Relais Blau (Ruhe = Display, angezogen = Nano)
//   D13 = Status-LED (onboard); D6 = optionaler Ausgang fuer Schalterlampe (gleiches Muster, ueber Vorwiderstand)
//   D4  = Dummy-TX der SoftwareSerial, NICHT beschalten
//
// Protokoll: docs/protocol-notes.md im Projekt heater_bridge.
// LED: Dauerlicht = Heizung startet, laeuft oder wird ausgeschaltet
//      Blinken = Fehler (keine Antwort, Start misslungen, Heizung selbst abgeschaltet, Aus nicht bestaetigt)
// USB-Seriell (115200): Zustand sowie Spannung und Byte [15] der Heizung bei jeder Aenderung.

// ---- Einstellungen --------------------------------------------------------
static const uint8_t STAGE = 3;                   // feste Leistungsstufe 1..5 (1..3 und 5 in Mitschnitten gesehen)
static const bool    START_IF_ON_AT_BOOT = true;  // noetig, weil der Schalter auch die Versorgung einschaltet.
                                                  // ACHTUNG: startet auch, wenn die Spannung bei Schalter EIN wiederkehrt
// RELAY_ON (HIGH/LOW) steht in platformio.ini, gilt auch fuer den Leitungstest
static const uint8_t START_TRIES = 6;             // Ein-Befehl so oft senden, bis die Heizung "an" meldet (sie antwortet nur auf jeden 2. Rahmen)
static const uint8_t OFF_CONFIRMS = 2;            // so viele Antworten "aus" hintereinander, bevor der Nano sich abschaltet
static const uint32_t OFF_WARN_MS = 15000;        // Aus so lange nicht bestaetigt: LED blinkt, es wird weiter gesendet
static const uint32_t NOREPLY_MS = 15000;         // ohne Antwort so lange: Fehler anzeigen
// ---------------------------------------------------------------------------

static const uint8_t PIN_RX = 2, PIN_TX = 3, PIN_DUMMY_TX = 4, PIN_SW = 5, PIN_LED = 13, PIN_LAMP = 6, PIN_HOLD = 7, PIN_BLUE = 8;
static const uint8_t REQ_LEN = 16, RSP_LEN = 57, MAX_LEN = 64;
static const uint16_t BIT_US = 207;               // 4800 Baud = 208,3 us minus Schleifen-Overhead
static const uint32_t POLL_MS = 1100;
static const uint16_t RELAY_SETTLE_MS = 200;      // nach dem Anziehen warten, bevor gesendet wird
static const uint16_t BYTE_GAP_MS = 20;
static const uint16_t DEBOUNCE_MS = 50;
static const uint8_t OFF_REPORTS_TO_FAULT = 3;    // so viele Antworten "aus" hintereinander im Betrieb = Heizung hat selbst abgeschaltet

enum State : uint8_t { S_IDLE, S_STARTING, S_RUNNING, S_STOPPING, S_FAULT };

static SoftwareSerial sig(PIN_RX, PIN_DUMMY_TX);

static State state = S_IDLE;
static bool swOn = false, swRaw = false;
static uint32_t swChangeMs = 0, lastPollMs = 0, lastByteMs = 0, lastRspMs = 0, stateSinceMs = 0;
static uint8_t tries = 0, offReports = 0;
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

static void relay(uint8_t pin, bool on) { digitalWrite(pin, on ? RELAY_ON : !RELAY_ON); }

static void setState(State s, const __FlashStringHelper *why) {
  if (s != S_IDLE) { relay(PIN_HOLD, true); relay(PIN_BLUE, true); }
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
    static uint8_t last4 = 0xFF, last15 = 0xFF, last51 = 0xFF;
    if (b[4] != last4 || b[15] != last15 || b[51] != last51) {   // [50..51] vermutlich Bordspannung, [15] unbekannt
      last4 = b[4]; last15 = b[15]; last51 = b[51];
      Serial.print(F("heater on=")); Serial.print(b[4]); Serial.print(F(" b15=")); Serial.print(b[15]);
      Serial.print(F(" volt=")); Serial.println(((uint16_t)b[50] << 8 | b[51]) / 10.0, 1);
    }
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
  bool raw = digitalRead(PIN_SW) == HIGH;          // geschlossen = EIN
  if (raw != swRaw) { swRaw = raw; swChangeMs = now; }
  if (now - swChangeMs < DEBOUNCE_MS || raw == swOn) return;
  swOn = raw;
  // Reaktion sofort; aus dem Ruhezustand erst die Relais anziehen lassen
  lastPollMs = now - POLL_MS + (state == S_IDLE ? RELAY_SETTLE_MS : 0);
  haveRsp = false; offReports = 0;
  if (swOn) { tries = 0; setState(S_STARTING, F("switch on")); }
  else if (state != S_IDLE) { offFirst = true; setState(S_STOPPING, F("switch off")); }
}

static void protocolLoop(uint32_t now) {
  if (now - lastPollMs < POLL_MS) return;
  if (now - lastByteMs < 30) return;              // Antwort der Heizung laeuft noch
  bufN = 0; want = 0;                             // abgebrochenen Rahmen verwerfen, sonst wuerde nie wieder gesendet (auch kein Aus)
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
    case S_STOPPING:                              // Aus senden, bis die Heizung es bestaetigt, notfalls endlos
      if (haveRsp) offReports = heaterOn ? 0 : offReports + 1;
      haveRsp = false;
      if (offReports >= OFF_CONFIRMS) {
        setState(S_IDLE, F("off confirmed"));
        Serial.flush();
        relay(PIN_BLUE, false);                   // zuerst Blau zurueck ans Display
        delay(RELAY_SETTLE_MS);
        relay(PIN_HOLD, false);                   // ab hier ohne Strom (ausser an USB)
        break;
      }
      if (offFirst) { sendFrame(0x06, 0x04, 0x00, 0x00); offFirst = false; }   // wie ablauf3: erst 04/00, b13=00
      else          { sendFrame(0x06, 0x05, 0x00, 0x0A); }
      break;
    default:                                      // IDLE und FAULT: nichts senden
      break;
  }
}

static void ledLoop(uint32_t now) {
  bool on = false;
  switch (state) {
    case S_STARTING:
    case S_RUNNING:  on = true; break;
    case S_STOPPING: on = now - stateSinceMs < OFF_WARN_MS || ((now / 125) & 1); break;
    case S_FAULT:    on = (now / 125) & 1; break;
    default: break;
  }
  digitalWrite(PIN_LED, on);
  digitalWrite(PIN_LAMP, on);
}

void setup() {
  relay(PIN_HOLD, false); relay(PIN_BLUE, false);  // Pegel vor OUTPUT setzen, damit kein Relais kurz anzieht
  pinMode(PIN_HOLD, OUTPUT); pinMode(PIN_BLUE, OUTPUT);
  pinMode(PIN_TX, OUTPUT);
  txLine(false);                                  // Leitung zuerst frei lassen
  pinMode(PIN_SW, INPUT);                        // kein Pull-up: die 10 k nach GND ziehen auf AUS
  pinMode(PIN_LED, OUTPUT);
  pinMode(PIN_LAMP, OUTPUT);
  pinMode(PIN_RX, INPUT);
  Serial.begin(115200);
  sig.begin(4800);
  delay(100);
  swRaw = swOn = (digitalRead(PIN_SW) == HIGH);
  swChangeMs = millis();
  Serial.println(F("heater-switch ready"));
  if (swOn && START_IF_ON_AT_BOOT) {
    lastPollMs = millis() - POLL_MS + RELAY_SETTLE_MS;
    setState(S_STARTING, F("switch on at boot"));
  } else if (swOn) {
    setState(S_FAULT, F("waiting for switch off"));
  }
}

void loop() {
  while (sig.available()) onByte((uint8_t)sig.read());
  uint32_t now = millis();
  readSwitch(now);
  protocolLoop(now);
  ledLoop(now);
}
