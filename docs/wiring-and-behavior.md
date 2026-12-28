# Schalter-Bedieneinheit (Ein/Aus, feste Stufe)

Firmware: `src/main.cpp` (`pio run -t upload`). Kompiliert, NICHT an der Heizung getestet.
Der Nano ersetzt das Original-Bedienteil (nur EIN Master am Draht, Bedienteil abziehen). Eigenstaendig, kein USB/Cerbo noetig.

## Verdrahtung
| Nano | Anschluss |
|---|---|
| D2 (RX) | Knoten K: blauer Draht ueber 470 Ohm (EIN gemeinsamer Widerstand fuer D2 und Kollektor) |
| D3 (TX) | 1 kOhm -> Basis BC547; Emitter GND; Kollektor direkt an Knoten K, also an D2 (kein zweiter Widerstand) (TX ist invertiert: D3 HIGH = Leitung LOW) |
| D5 | Schalter nach GND (geschlossen = EIN) |
| D13 / D6 | Status-LED onboard / optional Schalterlampe (mit Vorwiderstand) |
| GND | schwarz (Heizungsmasse) |
| Versorgung | 12-V-Bordnetz ueber Sicherung (1 A) und kleinen 5-V-Schaltregler an den 5V-Pin (NICHT ungeschuetzt an VIN; das rote Kabel der Heizung nur nutzen, wenn gemessen wurde, dass es genug Strom liefert) |

Ohne USB am Nano entfaellt die Masseschleife, daher kein Isolator. Vorher am Draht messen: Ruhepegel High; bei Push-pull-Ausgang der Heizung ist die 470-Ohm-Reihenschaltung der Schutz. Optional 4,7 kOhm Pull-up von blau nach +5 V.

## Ablauf
- Schalter EIN: Ein-Befehl (`06/06/02`) bis zu 3x, bis die Heizung "an" meldet (Antwort [4]=01), dann Abfrage alle 1,1 s mit fester Stufe.
- Schalter AUS: Aus-Folge wie das Bedienteil (`06 04/00`, dann 5x `06 05/00`), danach schweigt der Nano.
- Beim Einschalten der Versorgung mit Schalter EIN startet nichts (Sicherheit); erst AUS und wieder EIN.
- Meldet die Heizung im Betrieb 3x hintereinander "aus" (eigene Abschaltung, Stoerung) oder antwortet 15 s nicht, geht der Nano in den Fehlerzustand (LED blinkt sehr schnell) und startet NICHT neu; Schalter aus/ein quittiert.
- Der Nano wertet nur Byte [4] aus; Fehlercodes der Heizung sieht man weiterhin nur am BLE/Bedienteil.

## Konfiguration (oben in der Datei)
`STAGE` (Standard 3), `START_IF_ON_AT_BOOT`, `START_TRIES`, `OFF_BURST`, `NOREPLY_MS`.

## Unbestaetigt (aus Mitschnitten abgeleitet)
Ein-Befehl ohne vorherige Abfragen, Stufe in [8] beim Einschalten, Verhalten von [4] waehrend des Nachlaufs. Erster Test: Heizung ohne Verbrennung (keine Pumpe), TX am Oszi pruefen (Bitzeit ca. 208 us), dann Ein/Aus mehrfach. Nach Aus wird nicht geprueft, ob die Heizung wirklich in den Nachlauf geht (Bus ist dann still); im Zweifel Aus-Folge im Test mit dem Original-Bedienteil gegenpruefen.
