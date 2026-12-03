# esphome-max

eQ-3 MAX! (Heizkörperthermostate, Wandthermostate, Fensterkontakte, Eco-Taster) direkt über einen ESP32 mit CC1101 in ESPHome – ohne Cube, ohne CUL, ohne FHEM.

Das Funkprotokoll läuft komplett auf dem ESP. Quittungen (ACKs) gehen damit innerhalb weniger Millisekunden raus, auch für eigene, virtuelle Adressen. Genau das ist mit einem geflashten Cube oder CUN übers Netzwerk nicht möglich. Damit soll später ein **virtuelles Wandthermostat** funktionieren, das die Raumtemperatur von einem beliebigen HA-Sensor (z. B. Zigbee) an die Heizkörperthermostate schickt.

## Stand

| Stufe | Inhalt | Status |
|---|---|---|
| 1 | Mithören: Telegramme empfangen, dekodieren, loggen, Geräteübersicht | **fertig, ungetestet** |
| 2 | Thermostate steuern: Anlernen, ACKs, Solltemperatur/Modus, Sendezeitbremse (zum Testen abschaltbar), `climate`-Entitäten | geplant |
| 3 | Virtuelles Wandthermostat mit HA-Sensor als Quelle | geplant |
| 4 | Fensterkontakte (echt/virtuell), Batterie, Ventilstellung, Wochenprogramme | geplant |
| 5 | Optional: Begleit-Integration (HACS) mit eigener Seitenleisten-Seite – Geräte nach Bereichen, Anlernen, Sensoren per Auswahl verknüpfen. Bis dahin Bedienung über Dashboard + ESPHome-Aktionen | später |

Stufe 1 sendet **nichts**. Sie kann parallel zu eq3_max, FHEM oder einem Cube laufen.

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

## Quellen

- culfw `rf_moritz.c` (Funkparameter)
- FHEM `10_MAX.pm` / `14_CUL_MAX.pm` (Nachrichtenformat)
- ma-schmitz/eq3_max (Protokoll, ACK-Timing)
