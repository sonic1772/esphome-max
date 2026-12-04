# esphome-max

eQ-3 MAX! (Heizkörperthermostate, Wandthermostate, Fensterkontakte, Eco-Taster) direkt über einen ESP32 mit CC1101 in ESPHome – ohne Cube, ohne CUL, ohne FHEM.

Das Funkprotokoll läuft komplett auf dem ESP. Quittungen (ACKs) gehen damit innerhalb weniger Millisekunden raus, auch für eigene, virtuelle Adressen. Genau das ist mit einem geflashten Cube oder CUN übers Netzwerk nicht möglich. Damit soll später ein **virtuelles Wandthermostat** funktionieren, das die Raumtemperatur von einem beliebigen HA-Sensor (z. B. Zigbee) an die Heizkörperthermostate schickt.

## Stand

| Stufe | Inhalt | Status |
|---|---|---|
| 1 | Mithören: Telegramme empfangen, dekodieren, loggen, Geräteübersicht | **fertig, getestet** |
| 2 | Thermostate steuern: Anlernen, ACKs, Solltemperatur/Modus, Sendezeitbremse (zum Testen abschaltbar) | **fertig, getestet** |
| 3 | Virtuelles Wandthermostat mit HA-Sensor als Quelle | **fertig, getestet** |
| 4 | Virtuelle Fensterkontakte (auch mehrere Fenster pro Heizkörper) | **fertig, getestet** |
| 5 | Begleit-Integration (HACS) mit Seite „MAX! Heizung“: Geräte zur Laufzeit (kein Neukompilieren), Anlernen, Verknüpfungen, Gerätekarten mit Tabs | **fertig, im Einsatz** |
| 6 | Wochenprogramm schreiben (Editor nach dem Vorbild von eq3_max, Übernahme aus eq3_max) | **fertig, getestet** |
| 7 | Einstellungen (Komfort, Eco, Offset, Fenster-auf, Boost …), echte Fensterkontakte (mithören), Wandthermostate (Steuern, Verknüpfen, Anzeige Ist/Soll) | programmiert, noch ungetestet |

**Offene Punkte**

- Verknüpfung lösen (`RemoveLinkPartner`) wird vom Thermostat teils abgelehnt – wird untersucht
- Wochenprogramm: bei fehlender Quittung automatisch nachsenden, Sendezeit sparen (nur das erste Telegramm mit Weckruf)
- Einstellungen für Wandthermostate, Gruppen (mehrere Heizkörper pro Raum)
- Releases mit Versionsnummer für HACS
- Anpassungen an kommende HA-Änderungen (Gerätesuche im Device Registry, `native_*`-Temperaturen)

Die ESPHome-YAML braucht seit der Begleit-Integration nur noch die Funkbrücke (`max_rf:` mit `api_bridge: true`); Thermostate, Verknüpfungen und Wochenprogramm verwaltet die Integration. Die `climate:`-Beispiele weiter unten funktionieren weiterhin, wenn man ohne Integration arbeiten möchte.

Seit Stufe 2 bringt die Komponente einen eigenen CC1101-Treiber mit (Registerwerte wie culfw `rf_moritz`). Der `cc1101:`-Block der offiziellen ESPHome-Komponente wird nicht mehr gebraucht – die Pins stehen direkt unter `max_rf:`. Grund: Für schlafende Thermostate braucht es eine 1 s lange Präambel („Weckruf“), das kann die offizielle Komponente nicht.

Gesendet wird nur, wenn du es auslöst (Anlernen, Bedienung einer `climate`-Entität) oder wenn ein Gerät direkt an die eigene Zentralenadresse sendet (dann geht eine Quittung raus). Mit einer eigenen Adresse läuft der ESP problemlos parallel zu eq3_max, FHEM oder einem Cube.

### Sendezeitbremse

Im 868-MHz-Band darf jeder Sender höchstens 1 % der Zeit senden (36 s pro Stunde). Die Bremse hält das ein; ein Weckruf kostet rund 1 s. Der Schalter „Sendezeitbremse“ lässt sich zum Testen ausschalten – er schaltet sich **nie von selbst** wieder ein, auch nicht nach einem Neustart. Ist sie aus, warnt das Log alle 10 Minuten, und der Sensor „Sendezeit letzte Stunde“ zeigt den Verbrauch weiter an. Ohne Bremse bist du selbst für die Einhaltung verantwortlich.

### Virtuelles Wandthermostat

Statt des Fühlers am Heizkörper regelt das Thermostat nach einem beliebigen Sensor aus HA. Der ESP verhält sich dafür wie ein echtes MAX!-Wandthermostat mit eigener Funkadresse:

1. `virtual_wall_thermostat:` mit eigener Adresse und `temperature_source` (z. B. ein `homeassistant`-Sensor) am `climate`-Eintrag ergänzen.
2. Einmal „Mit Wandthermostat verknüpfen“ drücken – der ESP schickt `AddLinkPartner` an das Thermostat und merkt sich die Verknüpfung.
3. Ab dann geht alle 5 Minuten (und bei Änderungen ab 0,2 K, höchstens einmal pro Minute) `WallThermostatControl` mit Soll- und Ist-Temperatur ans Thermostat. Kosten: rund 13 s Sendezeit pro Stunde.
4. Meldet das Thermostat eine neue Solltemperatur an „sein“ Wandthermostat (jemand dreht am Rad, Wochenprogramm), quittiert der ESP sofort für die virtuelle Adresse.

### Fensterkontakte

**Virtuell** (z. B. Zigbee-Kontakt): am Heizkörper-`climate` unter `virtual_window_contact:` eigene Adresse + `contact_source` (binary_sensor, an = offen). Einmal „Mit Fensterkontakt verknüpfen“ drücken – danach schickt der ESP bei jeder Änderung `ShutterContactState` ans Thermostat, das dann auf die Fenster-auf-Temperatur geht.

**Echt** (MAX!-Fensterkontakt): `binary_sensor: - platform: max_rf, address: …` – hört nur mit und funktioniert auch, wenn der Kontakt an einer anderen Zentrale hängt.

### Wandthermostate

`climate` mit `type: wall_thermostat`. Steuern wie beim Heizkörper, dazu `linked_thermostats:` (Heizkörper im Raum) + `link_button` (verknüpft gegenseitig) und `display_actual_temperature` (Schalter Ist-/Soll-Anzeige). Einstellungen für Wandthermostate sind noch nicht umgesetzt.

### Anlernen

1. Thermostat auf Werkseinstellungen zurücksetzen, falls es an einer anderen Zentrale angelernt war (Anleitung des Thermostats).
2. In HA „Anlernen starten“ drücken – das Fenster ist 60 s offen.
3. Am Thermostat Boost ca. 3 s halten, bis der Countdown läuft.
4. Im Log erscheint `Anlernen: PairPong an XXXXXX gesendet`. Diese Adresse als `climate`-Eintrag in die YAML schreiben.

Ein MAX!-Gerät kennt nur **eine** Zentrale. Was am ESP angelernt ist, gehört nicht mehr zu eq3_max/FHEM/Cube.

## Hardware

- ESP32 (klassisch, z. B. ESP32-WROOM-32 / `esp32dev`)
- CC1101-Modul für **868 MHz** – auf die Frequenz achten. Viele günstige Module sind für 433 MHz abgestimmt und empfangen auf 868 MHz deutlich schlechter.
- Antenne für 868 MHz (Spirale oder besser Stab mit SMA)

Verkabelung (wie bei esphome-elero):

| CC1101 | ESP32 |
|---|---|
| VCC | 3V3 (nicht 5 V!) |
| GND | GND |
| CSN | GPIO5 |
| SCK | GPIO18 |
| MOSI | GPIO23 |
| MISO | GPIO19 |
| GDO0 | GPIO26 |
| GDO2 | frei |

## Einrichtung

Siehe [`examples/max-sniffer.yaml`](examples/max-sniffer.yaml). Kernpunkte:

```yaml
external_components:
  - source: github://sonic1772/esphome-max@main
    components: [max_rf]

cc1101:            # offizielle ESPHome-Komponente, Funkwerte wie culfw (rf_moritz)
  id: max_radio
  cs_pin: GPIO5
  gdo0_pin: GPIO26
  frequency: 868.3MHz
  modulation_type: 2-FSK
  symbol_rate: 9992
  fsk_deviation: 19kHz
  filter_bandwidth: 101kHz
  sync_mode: 30/32
  sync1: 0xC6
  sync0: 0x26
  num_preamble: 2
  packet_mode: true
  packet_length: 0
  crc_enable: true
  whitening: true

max_rf:
  cc1101_id: max_radio
```

Benötigt ESPHome mit der offiziellen `cc1101`-Komponente (getestet beim Kompilieren mit 2026.11.2).

## Was im Log steht

Jedes Telegramm eine Zeile, z. B.:

```
[I][max_rf] 1A2B3C -> 123456  ThermostatState      cnt=4F flags=04 grp=00  RSSI -71 dBm, Abw. 2.1 kHz  | Modus auto, Ventil 12 %, Soll 21.0 °C, Ist 20.4 °C
[I][max_rf] 0F1E2D -> 1A2B3C  WallThermostatControl cnt=11 flags=04 grp=01  RSSI -65 dBm, Abw. 1.8 kHz  | Soll 21.0 °C, Ist 20.6 °C
```

- **Absender → Empfänger:** Funkadressen (hex). `123456` ist meist die Zentrale (FHEM/eq3_max).
- **RSSI:** Empfangsstärke. Ab etwa −90 dBm wird es knapp.
- **Abw.:** Frequenzabweichung. Liegt sie dauerhaft über ±15 kHz, passt der Quarz des CC1101 nicht, dann `frequency` leicht korrigieren.
- Mit `logger: level: DEBUG` kommen die Nutzdaten zusätzlich als Hex.
- Alle 10 Minuten (einstellbar mit `summary_interval`, `0s` = aus) eine Übersicht aller gehörten Geräte mit Anzahl, letztem Telegramm und RSSI.

### In Home Assistant

Optional schreibt die Komponente jedes Telegramm zusätzlich in einen Text-Sensor. Der Verlauf dieser Entität in HA ist dann das Mithör-Protokoll – praktisch zum Auswerten, ohne Log kopieren zu müssen:

```yaml
text_sensor:
  - platform: max_rf
    last_message:
      name: "Letztes Telegramm"
```

Beispiel-Zustand: `#42 1A2B3C>123456 ThermostatState -71dBm | Modus auto, Ventil 12 %, Soll 21.0 °C, Ist 20.4 °C | 18 0C 2A 00 CC`

Hinweis: Die Ist-Temperatur in `ThermostatState` ist vorläufig ausgewertet. Bitte mit den Werten in eq3_max vergleichen.

Heizkörperthermostate melden sich nur alle paar Minuten von selbst. Schneller geht es, wenn man am Thermostat kurz die Temperatur verstellt oder in eq3_max einen Befehl schickt – dann sieht man Befehl und Antwort (`SetTemperature` → `Ack`).

## Automationen

Für eigene Auswertungen gibt es `on_message`:

```yaml
max_rf:
  cc1101_id: max_radio
  on_message:
    - lambda: |-
        if (type == 0x30) {  // ShutterContactState
          ESP_LOGI("test", "Fensterkontakt %06X: %s", src, (payload[0] & 0x02) ? "offen" : "zu");
        }
```

Verfügbare Variablen: `src`, `dst` (uint32), `type` (uint8), `payload` (std::vector<uint8_t>), `rssi` (float).

## Begleit-Integration (Home Assistant, über HACS)

Mit `api_bridge: true` unter `max_rf:` stellt der ESP Aktionen (`max_send`, `max_pair`, …) und Ereignisse (`esphome.max_rf_*`) bereit. Die Integration **eQ-3 MAX! (ESPHome)** in `custom_components/esphome_max` nutzt das: Die Gerätelogik liegt in HA, der ESP kümmert sich um Funk, Timing, Quittungen und Sendezeit.

- Angelernte Geräte erscheinen **ohne Neukompilieren** als eigene Geräte (Thermostat, Temperatur am Gerät, Ventil, Empfang, Batterie, Einstellungen, Tasten).
- Einstellungen und virtuelle Geräte speichert HA.
- Aktionen: `esphome_max.pair`, `esphome_max.forget`, `esphome_max.virtual_wall_thermostat`, `esphome_max.virtual_window_contact`.
- **Mehrere Fenster pro Raum:** Einem Heizkörper lassen sich beliebig viele Kontakte zuordnen. Sie ergeben zusammen *einen* virtuellen Fensterkontakt (eine Adresse, eine Verknüpfung): offen, sobald ein Fenster offen ist; zu, wenn alle zu sind. Gesendet wird nur, wenn sich dieser Gesamtzustand ändert. Fehlt die Quittung, wird bis zu 3-mal im Abstand von 30 s nachgesendet.
- **Wochenprogramm:** Auf der Seite „MAX! Heizung“ im Tab *Wochenprogramm* als Tagesbalken (Darstellung nach dem Vorbild von eq3_max). Tag antippen → Zeiträume und Temperaturen bearbeiten, auf mehrere Tage schreiben, von anderen Tagen/Thermostaten oder aus eq3_max kopieren. Das Gerät meldet sein Programm nicht; gezeigt wird, was es quittiert hat. Aktion `esphome_max.set_week_profile` (address, weekday, profile).
- **Am Gerät in HA:** Sensor „Verknüpft mit“ zeigt im Klartext Raumtemperatur-Sensor und Fensterkontakte (Details in den Attributen); Tasten „Raumtemperatur-Verknüpfung lösen“ und „Fensterkontakt-Verknüpfung lösen“.

Installation: In HACS dieses Repository als benutzerdefiniertes Repository (Typ Integration) hinzufügen, installieren, HA neu starten, Integration „eQ-3 MAX! (ESPHome)“ hinzufügen und die Funkbrücke auswählen.

**Seite „MAX! Heizung“ in der Seitenleiste** (nur für Administratoren): Funkbrücke mit Sendezeit und Anlernen-Taste, alle Geräte nach Bereichen mit Zustand, Name und Bereich direkt änderbar, Raumtemperatur-Sensor (virtuelles Wandthermostat) und Fensterkontakte per Auswahl verknüpfen – die virtuelle Adresse wird automatisch vergeben –, Tasten für Status/Einstellungen, letzte Telegramme.

Stand: ungetestet am echten System (in einer HA-Testumgebung mit simulierter Funkbrücke durchgespielt).

## Quellen

- culfw `rf_moritz.c` (Funkparameter)
- FHEM `10_MAX.pm` / `14_CUL_MAX.pm` (Nachrichtenformat)
- ma-schmitz/eq3_max (Protokoll, ACK-Timing, Wochenprogramm-Kodierung und -Darstellung; MIT-Lizenz)

## Lizenz

GNU General Public License v3.0 oder neuer (GPL-3.0-or-later) – siehe [LICENSE](LICENSE).

Die Funkeinstellungen des CC1101 und das Protokollwissen stammen aus Projekten, die ebenfalls unter der GPL stehen (u. a. culfw `rf_moritz`, FHEM `10_MAX`/`14_CUL_MAX`). ESPHome selbst (C++-Teil) steht unter GPL-3.0.
