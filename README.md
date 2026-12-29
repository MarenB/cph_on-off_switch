# cph_on-off_switch

Ein-/Aus-Schalter für eine Sunster-Standheizung (Arduino Nano, 5 V, Bordnetz 24 V). Übernimmt per Relais den blauen Draht
vom Display (4800 Baud, Protokoll siehe Projekt `heater_bridge`).

- Schalter EIN: Nano bekommt Strom, hält sich selbst und startet die Heizung auf fester Stufe (`STAGE`, Standard 3).
- Schalter AUS: Aus-Befehl, bis die Heizung bestätigt; dann geht Blau zurück ans Display und der Nano schaltet sich ab.
- LED (D13, optional D6 für Schalterlampe): Dauerlicht = startet/läuft/schaltet aus, Blinken = Fehler.
- Kehrt die Spannung bei Schalter EIN wieder, startet die Heizung von selbst.

Verdrahtung und Details: [docs/wiring-and-behavior.md](docs/wiring-and-behavior.md).
Bauen/Flashen: `pio run -t upload`.

**Stand:** Verbindung zur Heizung geprüft (Leitungstest `diag`), Ein/Aus auf Stufe 1 an der Heizung getestet, Selbsthaltung mit Relais noch NICHT.
