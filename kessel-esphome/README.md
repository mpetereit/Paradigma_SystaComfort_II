# Pelletkessel – passiver Modbus-Mitleser (ESPHome)

ESP32-S3 mit W5500 (Waveshare ESP32-S3-ETH) am **Spiegel-Port** des Switches.
Der Heizungsregler (SystaComfort II) ist Modbus-TCP-Master zum Pelletkessel
(Paradigma Peleo = ÖkoFEN Pellematic). Der Kessel antwortet keinem zweiten
Client – deshalb wird nur **passiv mitgelesen**:

- W5500 im MACRAW-Modus mit abgeschaltetem MAC-Filter, **kein IP-Stack am LAN-Port, es wird nie gesendet**.
- ESPHome, HA-API, OTA und Web-Oberfläche laufen über WLAN.
- Komponente: `components/kessel_sniffer` (paart FC3-Anfrage/Antwort über die Transaktions-ID, merkt sich FC16-Schreibwerte des Reglers).

## Registerkarte (Unit 1, beobachtet)

Zyklus ca. 3,5 s, alle 0,5 s ein Befehl. Der Regler liest Reg 10–14 und 20–36 (FC3)
und schreibt Reg 15, 22, 25, 27, 29 (FC16). „R“ = vom Kessel gelesen, „W“ = vom Regler geschrieben.

| Reg | R/W | Bedeutung | Skala | Beobachtung |
|---|---|---|---|---|
| 10–14 | R | ? | | immer 0 |
| 15 | W | Freigabe? | | immer 1 |
| 20 | R | ? | | immer 1 |
| 21 | R | **Kesseltemperatur** | /10 °C | = Display „KE Kesseltemperatur“ Ist; = Kessel-Vorlauf FA TV der Systa (±0,4 K) |
| 22 | W | **Kessel-Soll vom Regler** | /10 °C | = Display „KE Kesseltemperatur“ Soll; 73–78 bei Brenner-Anforderung; **8,0 = keine Anforderung** |
| 23 | R | **Leistung / Modulation** | % | = Display „KE Kesselstatus %“; 86–100 im Betrieb, 0 bei Saugen/Nachlauf, Hochlauf 82→100 in ~4 min |
| 24 | R | **Kesselstatus** | Code | siehe unten |
| 25 | W | Warmwasser-Soll? | /10 °C | immer 65,0 (auch in der WW-Sperrzeit). Gleich dem „Warmwasser Soll“ im Reglerdisplay bzw. dem Solar-WW-Soll; unbestätigt. |
| 26 | R | ? | /10 | immer 76,0 |
| 27 | W | **Pumpenfreigabe-Temperatur** | /10 °C | = Display „KE Pumpenfreigabe Temp“ (sekundengenau bestätigt: 64,3→64,1); 60,0–67,6, schwankt langsam. Liegt ±0,5 K um den Puffer-Sollwert des Reglers, vermutlich der laufend berechnete Wert. |
| 28 | R | Nachlauf PK? | min? | immer 15 = Regler-Einstellung „Nachlauf PK / LP“ 15,0 (unbestätigt) |
| 29 | W | PK-Drehzahl oder Leistungsgrenze? | % | immer 100 (Kesselpumpe PK im Regler ebenfalls immer 100 %) |
| 30 | R | Min. Drehzahl PK? | % | immer 25 = Regler-Einstellung „Min. Drehzahl PK“ 25 (unbestätigt) |
| 31 | R | **Betriebsstunden** | h | = Systa = Display „KE Brennerlaufzeit“ |
| 32 | R | **Brennerstarts** | | = Systa; Neustart nach dem Saugen zählt nicht |
| 33 | R | ? | | immer 20918 |
| 34 | R | ? | | immer 10 |
| 35–36 | R | ? | | immer 0 |

### Kesselstatus (Reg 24)

| Code | Text | Status |
|---|---|---|
| 1 | Start | bestätigt |
| 3 | Softstart | bestätigt |
| 4 | Leistungsbrand | bestätigt |
| 5 | Nachlauf | bestätigt (Regler-Soll 8,0 °C, Leistung 0) |
| 7 | Saugen (Pellets nachfüllen) | bestätigt, täglich ~09:00, ~1,5 min |
| 0, 2, 6, 8, 9, 11, 99 | Aus, Zündung, Aus, Asche, Pellets, Störung, Aus | nach ÖkoFEN-Doku, noch nicht beobachtet |

Beobachteter Ablauf beim Nachfüllen: 4 Leistungsbrand → 7 Saugen → 1 Start → 3 Softstart → 4 Leistungsbrand.
Der Regler (und damit das Herstellerportal) bekommt davon nichts mit.

### Abgleich mit dem Kesseldisplay

Fotos der Seite „Messwerte“ wurden über die Uhrzeit mit dem Mitschnitt verglichen. Die bestätigten Zuordnungen stehen in der Tabelle oben.

**Nicht im Modbus-Verkehr:** Der Regler fragt diese Displaywerte nicht ab:

- Temperaturen: Flammraumtemperatur Ist/Soll (~650–720 / 690–740 °C), Flammraumendtemperatur-Soll (768–773 °C), Zündtemperatur.
- Lüfter, Zug und Einschub: Saugzug-Drehzahl, Unterdruck Ist/Soll (EH), Einschub- und Pausenzeit (zs), Drehzahl UW.
- Zeiten: mittlere Laufzeit, Stillstandszeit, Saugintervall (zählt minütlich herunter).
- Schaltzustände: alle Motoren, Relais und Kontakte.

Die Werte von Reg 25, 26, 28, 30, 33 und 34 bleiben konstant und tauchen in den Messwerten nicht auf. Vermutlich sind es Parameter.

## Sensoren

Kessel live (aus Modbus): Status (Text), Statuscode, Leistung, Temperatur, Soll vom Regler,
Pumpenfreigabe-Temperatur, Werte 26/33, Rohdaten aller Register (`*` = vom Regler geschrieben), Modbus-Antworten pro Minute.
Antwortet der Kessel 60 s lang nicht (z. B. ausgeschaltet), zeigt der Status „Keine Verbindung“ und die Messwerte werden unbekannt.
Die Systa meldet in diesem Fall den Störcode 0 („Kessel nicht erreichbar (Code 0)“).

## SystaComfort II direkt (Komponente `systa_client`)

Der ESP liest die SystaComfort II selbst über die lokale Service-Schnittstelle (UDP 7260), so wie die
Python-Bridge im Hauptordner. Gesendet werden **nur Lesebefehle** (Monitoring `16`, `17`, `1c 0c 18`, `14`
alle 30 s; Speicher lesen `1c 0c 03 …` stündlich; Solar-Parameter `1c 24 02` alle 5 min, 500 ms Abstand).

- Alle Messwerte, Sollwerte, Pumpen, Brenner-Anforderung, Kesselpumpe, Störcode, Status HK1/Solar,
  Solarleistung, Volumenstrom, Erträge, Laufzeiten und die Einstellungen (Heizkurven, Raum-/WW-Sollwerte).
- Tagesgewinn und Kollektor-Maximum werden im Flash gemerkt (Datum über die HA-Zeit). Nach dem ersten
  Start beginnen beide bei der aktuellen Uhrzeit.
- Bridge und ESP können gleichzeitig lesen; die Systa beliefert beide.
- `secrets.yaml` braucht zusätzlich `systa_host` (IP der SystaComfort).
- Die Systa-Entities sind vorerst in HA deaktiviert (`disabled_by_default`), bis die Bridge abgelöst ist.

## Bauen / Flashen

```
set ESPHOME_ESP_IDF_PREFIX=C:\eidf     (Windows: sonst Pfade > 260 Zeichen)
esphome compile kessel-modbus.yaml
esphome upload kessel-modbus.yaml --device COM3            (erstes Mal per USB)
esphome upload kessel-modbus.yaml --device kessel-modbus.local   (danach per WLAN)
```

`secrets.yaml` (nicht im Repo): `wifi_ssid`, `wifi_password`, `kessel_modbus_api_key`, `systa_host`.
OTA ist mit dem API-Schlüssel verschlüsselt (`ota: encryption: {}`), ein eigenes OTA-Passwort gibt es nicht.
Die Komponente wird beim Bauen direkt aus diesem GitHub-Repo geladen (`external_components`, `refresh: 1h`).
Pins Waveshare ESP32-S3-ETH: CLK 13, MOSI 11, MISO 12, CS 14, INT 10, RST 9.

## Im ESPHome Device Builder (Home Assistant)

`ha-wrapper.yaml` als `esphome/kessel-modbus.yaml` in HA ablegen. Sie lädt
`kessel-modbus.yaml` per `packages:` aus diesem Repo, die Secrets kommen aus
der `secrets.yaml` des Builders. Update = Änderung pushen, im Builder **Install → Wirelessly**.

Der Spiegel-Port muss am Switch **gespeichert** sein, sonst ist er nach einem Neustart weg.
