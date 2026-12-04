# TEE VP9 0.4.10 für TEE Vanced – Übergabe über das Repo (28.11.2026)

0.4.10 ist 0.4.9 mit einem **noch schnelleren Entropy-Programm** (dritte Entropy-Runde). Es hilft wieder vor allem den
Clips, die an der Entropy-Stufe hängen: Elden 1440p60 und das Feuerwerk in 4K. Jedes Bild bleibt bitgenau. Die
Schnittstelle, `tvp9_config`, der Speicher und die SPE-Zahl sind gleich. Die 20 Dateien zu tauschen genügt.

## Holen

- **Stand:** Tag `vp9-0.4.10` im privaten Repo https://github.com/TheErsysEnding/TEE-PS3-Codecs. Der Ordner
  `vp9/baustein/tee_vp9/` ist der Baustein (20 Dateien).

```bash
git fetch --tags && git checkout vp9-0.4.10
```

- **Prüfen:** im Ordner `vp9/baustein/tee_vp9/`:

```bash
sha256sum -c tee_vp9.sha256
```

- **Versionsnummer:** `TEE_VP9_VERSION` ist `"0.4.10"`. Wer Versionen als Text vergleicht, sortiert sie vor `"0.4.9"`.
  Vergleich daher bitte Zahl für Zahl.

## Was sich gegenüber 0.4.9 ändert

- **Drei Dateien:**
  - `tv9_spu_images.c`: nur das Entropy-Programm. Das Pixel-Programm darin ist byte-gleich mit 0.4.9.
  - `tee_vp9.h`: nur `TEE_VP9_VERSION "0.4.10"`.
  - `tee_vp9.sha256`.
  - `tee_vp9.c` und alle anderen Dateien sind byte-gleich mit 0.4.9.
- **Unverändert:** Schnittstelle, `tvp9_config`, `tvp9_stats`, Logzeilen, SPE-Zahl (2 + 4) und die Verteilung der
  Aufträge. Der Speicher ist bei jedem `tvp9_open` der Konsolenläufe auf das Byte derselbe wie mit 0.4.9.
- **Ohne RSX gemessen.** An deinem Build ohne `-DTV9_RSX` und an deinen Setups ändert sich nichts.

## Was das Entropy-Programm anders macht

- **Kandidatensuche für Bewegungsvektoren (`find_mv_refs`):** Jeder Schreibzugriff in die Kandidatenliste zwang den
  Compiler, die Kachel-Felder neu zu laden. Jetzt bleiben die Kandidaten in Registern, und die Liste wird einmal am
  Ende geschrieben. Das Runden und Begrenzen der Vektoren geht ohne Sprung. Ein typischer Aufruf kostet 254 statt 411
  Takte (gerechnet).
- **Inter-Modus-Kontext und Kontext der Transformgröße:** ohne Sprünge, inline.
- **Partitions-Wahrscheinlichkeiten:** einmal je Kachel gewählt, nicht an jedem Knoten.
- **Leeren des Token-Caches:** Die ersten 16 Positionen werden ohne Sprung geleert. 78 % (Elden) bis 97 % (Feuerwerk) der
  Blöcke mit Koeffizienten enden dort.
- **Lokaler Speicher:** 11.344 Byte frei (0.4.9: 10.704).
- Die Records sind byte-gleich mit 0.4.9 (Mac, alle acht Clips, mit 1 und mit 2 Entropy-SPEs).

## Messwerte (Konsole, Originaltakt 500/650, SPEs allein, jedes Bild bitgenau)

**Die acht Zielclips** (Test-App 4.23 = Baustein 0.4.10 gegen 4.20 = 0.4.9, Modul-Test, Voreinstellungen: 1440p 5
Tasks und 10 Bilder, 4K 4 Tasks und 7 Bilder):

| Clip | 0.4.9 | 0.4.10 | Bilder/s | Entropy je Frame | gegen 0.4.7 |
|---|---:|---:|---:|---:|---:|
| Elden 1440p | 78,3 | 81,2 | +3,7 % | 11,39 → 10,95 ms (−3,9 %) | +9,9 % |
| Wald 4K | 50,7 | 52,0 | +2,6 % | −4,3 % | +12,6 % |
| Feuerwerk 4K | 20,0 | 20,4 | +2,0 % | 39,68 → 38,57 ms (−2,8 %) | +7,9 % |
| London 4K | 63,7 | 64,6 | +1,4 % | −4,5 % | +8,9 % |
| Costa Rica 4K | 58,1 | 58,3 | +0,3 % | −6,2 % | +13,9 % |
| Costa Rica 1440p | 128,4 | 128,8 | +0,3 % | −7,0 % | +18,2 % |
| Konfetti 1440p | 119,4 | 119,6 | +0,2 % | −7,6 % | +12,2 % |
| Blizzard 1440p | 125,5 | 125,8 | +0,2 % | −6,0 % | +20,2 % |

- **Elden und Feuerwerk** hängen an der Entropy-Stufe, deshalb kommt der Gewinn dort an. Bei Wald und London (4K)
  kommt ein Teil an. Die 1440p-Clips und Costa Rica 4K hängen an der Pixel-Stufe: Ihre Entropy-Zeit sinkt um 6–8 %, ihre
  Bilder/s steigen nur um 0,2–0,3 %.
- **4K mit 3 Tasks und 6 Bildern:** +0,0 bis +2,9 % gegen 0.4.9 (Feuerwerk 20,7 → 21,3, London 64,5 → 64,8).

**Die Ströme mit großen Frames** (Lauf B, Bilder/s gegen 0.4.9):

| Strom | 4 Tasks, 7 Bilder | 3 Tasks, 6 Bilder |
|---|---:|---:|
| Blackmagic-Stopp (3840 x 1634, 423 Bilder) | 71,2 → 71,5 (+0,4 %) | 67,1 → 67,1 (±0 %) |
| Wald ab 1:00 (160 Bilder) | 45,7 → 46,3 (+1,3 %) | 42,6 → 42,8 (+0,5 %) |
| Norwegen 1 (201 Bilder) | 45,3 → 46,2 (+2,0 %) | 42,2 → 42,9 (+1,7 %) |
| 1440p-Prüfstrom mit großem Inter-Frame (45 Bilder, 5 Tasks) | 20,2 → 21,2 (+5,0 %) | – |

- Alle bitgenau, auch mit den Pools 6/12 und mit den Flushes.
- **Wie bei 0.4.6 bis 0.4.9:** `bmpc4k24` stoppt mit den kleinen Pools 6/12 bei Frame 75 („its records do not fit“).
  Mit den Pools des Decoders läuft er 415/415.

## Geprüft

- **Mac-Modell:**
  - Entropy: alle acht Clips mit 1 und mit 2 SPEs, jedes Frame gleich den eingefrorenen Records; Record-Format
    unverändert; der Selbsttest erkennt alle eingebauten Fehler.
  - Pixel mit dem geänderten gemeinsamen Parser: die acht Zielclips mit den SPEs allein und mit RSX und 23 Sonderfälle
    bitgenau.
  - Die neuen Vektor-Hilfen für die Byte-Reihenfolge der SPU: im SPU-Emulator gegen den alten Code geprüft, 0
    Abweichungen.
- **RPCS3:** sieben Ströme bitgenau, RUN END OK.
- **Konsole** (Originaltakt 500/650 vor und nach jedem Lauf, SPEs allein):
  - die acht Zielclips mit allen Setups (4 und 3 Tasks, alle Pool-Größen, Flushes), RUN END OK;
  - die Ströme mit großen Frames, bitgenau bis auf den bekannten Stopp von `bmpc4k24` mit den Pools 6/12.
- **Speicher:** In beiden Konsolenläufen braucht jedes `tvp9_open` genau so viele Bytes wie mit 0.4.9.
- **Schnittstelle:** `api-check` mit den Aufrufen aus deinem Player (Stand TEE Vanced 3.1.1 Test 4): alle 15 Funktionen
  und die genutzten Felder mit denselben Typen und Offsets.
- **Nicht geprüft:** 0.4.10 mit RSX auf der Konsole. Ohne `-DTV9_RSX` ist dieser Weg nicht erreichbar.

## Nebenbei gemessen: die PPU als dritter Entropy-Arbeiter

- **Gemessen:** Der Parser auf der PPU braucht für ein ganzes Elden-Frame 43,3 ms, wenn der zweite PPU-Thread frei ist,
  und 85,3 ms, wenn er beschäftigt ist. Eine SPE braucht etwa 22,7 ms.
- **Gewinn:** Bei 8 Kachelspalten wären es im besten Fall −5 % Entropy-Zeit bei Elden und −10 % beim Feuerwerk. Im
  Player, wo dein zweiter PPU-Thread arbeitet, wäre es nichts.
- **Folge:** Der Baustein bleibt bei 2 + 4 SPEs und einem eigenen PPU-Thread.

## Was im Player zu messen ist

- **Deine SPE-Liste wie in Test 23:** Es sollten weiter keine Bilder zu spät kommen.
- **Die Entropy-Zeit je Frame** sollte um 3–8 % sinken, bei Elden um etwa 4 %. Die Pixelzeit bleibt wie mit 0.4.9.
- **Die Schnittstelle ist dieselbe.** Du tauschst nur die 20 Dateien; an Build-Flags und Setups ändert sich nichts.
