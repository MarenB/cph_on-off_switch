# cph_on-off_switch

Ein-/Aus-Schalter fuer eine Sunster-Standheizung (Arduino Nano, 5 V). Ersetzt das OEM-Bedienteil am blauen Draht
(4800 Baud, Protokoll siehe Projekt `heater_bridge`). Nur EIN Master am Draht: Bedienteil abziehen.

- Schalter EIN: Heizung startet auf fester Stufe (`STAGE`, Standard 3), Abfrage alle 1,1 s.
- Schalter AUS: Aus-Befehl, danach schweigt der Nano.
- LED (D13, optional D6 fuer Schalterlampe): Dauerlicht = startet/laeuft/Nachlauf, Blinken = Fehler, aus = aus.
  Fehler quittiert man mit Schalter aus/ein. Nach Spannungswiederkehr mit Schalter EIN startet nichts.

Verdrahtung und Details: [docs/wiring-and-behavior.md](docs/wiring-and-behavior.md).
Bauen/Flashen: `pio run -t upload`.

**Stand:** kompiliert, NICHT an der Heizung getestet. Sendefolgen sind aus Mitschnitten abgeleitet.
Nachlaufdauer der LED (`COOLDOWN_LED_MS`) ist geschaetzt.
