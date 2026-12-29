# Schalter-Bedieneinheit (Ein/Aus, feste Stufe)

Firmware: `src/main.cpp` (`pio run -t upload`). Leitungstest ohne Oszi: `pio run -e diag -t upload -t monitor` (sendet nur Aus-Befehle).
Stand 2026-12-29: Verbindung in beide Richtungen am Geraet geprueft. Ein und Aus (Stufe 1, 20 s) an der Heizung getestet, Selbsthaltung mit Relais noch NICHT.
Bordnetz 24 V. Immer nur EIN Master am Draht: Das Relais legt Blau entweder ans Display oder an den Nano.

## Verdrahtung
![Schaltplan](schaltplan.svg)

| Nano | Anschluss |
|---|---|
| D2 (RX) | Knoten K: blauer Draht ueber 470 Ohm (EIN gemeinsamer Widerstand fuer D2 und Kollektor) |
| D3 (TX) | 1 kOhm -> Basis BC547; Emitter GND; Kollektor direkt an Knoten K, also an D2 (kein zweiter Widerstand) (TX ist invertiert: D3 HIGH = Leitung LOW) |
| D5 | geschaltete 24 V (nach S1, VOR der Diode) ueber 47 k; dazu 10 k von D5 nach GND. HIGH = EIN |
| D7 | Relais 1 Selbsthaltung: COM an 24 V nach Sicherung, NO an DC/DC-Eingang HINTER der Diode |
| D8 | Relais 2 Blau: COM = Heizung, NC = Display, NO = Knoten K (ueber die 470 Ohm) |
| D13 / D6 | Status-LED onboard / optional Schalterlampe (mit Vorwiderstand) |
| GND | schwarz (Heizungsmasse) |
| Versorgung | 24 V ueber Sicherung (1 A) -> S1 (1-polig) -> Diode 1N4007 -> DC/DC (Eingang fuer 24-V-Bordnetz mit Reserve) -> 5V-Pin. DC/DC trennen, solange USB steckt |

Relaisspulen nie direkt an die Pins: entweder Transistor mit Freilaufdiode (`RELAY_ON = HIGH`) oder fertiges 2-Kanal-Modul
(oft Low-aktiv: `RELAY_ON = LOW`). Ein einzelnes Relais mit 2 Wechslern geht auch, dann nur D7 benutzen.

Die Diode trennt den D5-Abgriff vom DC/DC-Eingang. Ohne sie laege ueber die Selbsthaltung immer HIGH an D5 und der Nano
wuerde das Ausschalten nie bemerken. Teiler: 18 V -> 3,2 V, 24 V -> 4,2 V, 28,8 V -> 5,05 V; Ueberspannung begrenzen die 47 k.

Die Heizung selbst braucht Dauerplus (Nachlauf), der Schalter darf sie nie stromlos machen.
Gemessen 2026-12-29: Ruhepegel Blau 3,85 V, Senden und Empfangen ueber die 470 Ohm fehlerfrei.

## Ablauf
- Schalter EIN: DC/DC und Nano bekommen Strom, beide Relais ziehen an, Ein-Befehl (`06/06/02`) bis zu 6x, bis die Heizung "an" meldet (Antwort [4]=01), dann Abfrage alle 1,1 s mit fester Stufe.
- Schalter AUS: einmal `06 04/00`, dann `06 05/00` alle 1,1 s, bis die Heizung 2x "aus" meldet. Danach Blau zurueck ans Display, dann Selbstabschaltung.
- Aus nach 15 s nicht bestaetigt: LED blinkt, der Nano sendet weiter und bleibt an.
- Kommt die Spannung bei Schalter EIN wieder, startet die Heizung von selbst (`START_IF_ON_AT_BOOT`).
- Das Display zeigt E003, solange Blau nicht verbunden ist. Kommt Blau zurueck, verschwindet der Fehler von selbst (geprueft 2026-12-29).
- Meldet die Heizung im Betrieb 3x hintereinander "aus" (eigene Abschaltung, Stoerung) oder antwortet 15 s nicht, geht der Nano in den Fehlerzustand (LED blinkt sehr schnell) und startet NICHT neu; Schalter aus/ein quittiert.
- Der Nano wertet nur Byte [4] aus; Fehlercodes der Heizung sieht man weiterhin nur am BLE/Bedienteil.

## Konfiguration (oben in der Datei)
`STAGE` (Standard 3), `RELAY_ON` (in `platformio.ini`), `START_IF_ON_AT_BOOT`, `START_TRIES`, `OFF_CONFIRMS`, `OFF_WARN_MS`, `NOREPLY_MS`.

## Unbestaetigt (aus Mitschnitten abgeleitet)
Start auf Stufe 3 (getestet: Stufe 1), Verhalten von [4] waehrend des Nachlaufs.
Reaktion der Heizung, wenn im Betrieb die Abfragen ausbleiben (z. B. Nano oder DC/DC defekt).
Vermutet: Antwort [50..51] = Bordspannung x10 (2026-12-29: 20,0 bis 21,0 V; frueher 22-26 V). [15] ist KEIN Fehlercode, der Wert schwankt im Betrieb (0..7).

## Gemessen 2026-12-29: Ein und nach 20 s Aus (Stufe 1)
- Der erste Ein-Befehl blieb unbeantwortet, nach dem zweiten (1,1 s) meldet die Heizung [4]=01. Danach Antwort auf jede Abfrage.
- [5] wechselt nach ca. 10 s von 01 auf 02, [28..29] steigt ab ca. 8 s (Gluehen).
- Aus: 3,3 s nach dem ersten Aus-Rahmen [4]=00, zweite Bestaetigung nach 5,6 s. Aus-Rahmen werden nur jedes 2. Mal beantwortet.
