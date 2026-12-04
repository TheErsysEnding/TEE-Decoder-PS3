# TEE VP9 0.4.9 für TEE Vanced – Übergabe über das Repo (28.11.2026)

0.4.9 ist 0.4.8 mit einem **schnelleren Entropy-Programm**. Das hilft vor allem den Clips, die an der Entropy-Stufe
hängen: Elden 1440p60 und das Feuerwerk in 4K. Jedes Bild bleibt bitgenau. Die Schnittstelle, `tvp9_config`, der
Speicher und die SPE-Zahl sind gleich. Die 20 Dateien zu tauschen genügt.

## Holen

- **Stand:** Tag `vp9-0.4.9` im privaten Repo https://github.com/TheErsysEnding/TEE-PS3-Codecs. Der Ordner
  `vp9/baustein/tee_vp9/` ist der Baustein (20 Dateien).

```bash
git fetch --tags && git checkout vp9-0.4.9
```

- **Prüfen:** im Ordner `vp9/baustein/tee_vp9/`:

```bash
sha256sum -c tee_vp9.sha256
```

## Was sich gegenüber 0.4.8 ändert

- **Drei Dateien:**
  - `tv9_spu_images.c`: nur das Entropy-Programm. Das Pixel-Programm darin ist byte-gleich mit 0.4.8.
  - `tee_vp9.h`: nur `TEE_VP9_VERSION "0.4.9"`.
  - `tee_vp9.sha256`.
  - `tee_vp9.c` und alle anderen Dateien sind byte-gleich mit 0.4.8.
- **Unverändert:** Schnittstelle, `tvp9_config`, `tvp9_stats`, Logzeilen, SPE-Zahl (2 + 4) und die Verteilung der
  Aufträge. Der Speicher ist bei jedem `tvp9_open` der Konsolenläufe auf das Byte derselbe wie mit 0.4.8.
- **Ohne RSX gemessen.** An deinem Build ohne `-DTV9_RSX` und an deinen Setups ändert sich nichts.

## Was das Entropy-Programm anders macht

Ein Agent hat die Maßnahmen 2 und 3 aus der Potenzial-Runde zum Teil umgesetzt. Die Ursache war fast überall dieselbe:
Der Compiler legte bei vielen Entscheidungen des arithmetischen Decoders den häufigen Ausgang auf den genommenen Sprung,
und ein genommener Sprung ohne Hinweis kostet die SPU 18 Takte.

- **Token-Baum über ONE:** Ein neuer Leser legt den häufigen Ausgang auf den Durchfall. Die Extra-Bits werden ohne
  Sprung gelesen, und die Nachfüll-Prüfung steht hinter der Verzweigung. Ein TWO-Token kostet 244 statt 301 Takte
  (gerechnet).
- **Koeffizientenschleife:** Die Wahrscheinlichkeiten und die nächsten Ladebefehle stehen früher, vor dem seltenen
  Nachfüll-Sprung. Alles in C, ohne Assembler.
- **Intra-Modi:** DC_PRED, der häufigste Modus (Feuerwerk 93 %, Elden 64 %), braucht an den zwei häufigen Stellen keinen
  Funktionsaufruf mehr. Ein Intra-Block mit zweimal DC kostet 226 statt 407 Takte (gerechnet).
- **Bewegungsvektor-Bäume:** Die Erwartungen stimmen jetzt mit allen Clips überein.
- **Lokaler Speicher:** 10.704 Byte frei (0.4.8: 10.448).
- Die Records sind byte-gleich mit 0.4.8 (Mac, alle acht Clips, mit 1 und mit 2 Entropy-SPEs).

## Messwerte (Konsole, Originaltakt 500/650, SPEs allein, jedes Bild bitgenau)

**Die acht Zielclips** (Test-App 4.20 = Baustein 0.4.9 gegen 4.19 = 0.4.8, Modul-Test, Voreinstellungen: 1440p 5 Tasks
und 10 Bilder, 4K 4 Tasks und 7 Bilder):

| Clip | 0.4.8 | 0.4.9 | Bilder/s | Entropy je Frame |
|---|---:|---:|---:|---:|
| Elden 1440p | 76,7 | 78,3 | +2,1 % | 11,64 → 11,39 ms (−2,1 %) |
| Feuerwerk 4K | 19,5 | 20,0 | +2,6 % | 41,01 → 39,68 ms (−3,2 %) |
| London 4K | 62,9 | 63,7 | +1,3 % | −2,4 % |
| Wald 4K | 50,2 | 50,7 | +1,0 % | −1,3 % |
| Konfetti 1440p | 119,0 | 119,4 | +0,3 % | −0,9 % |
| Blizzard 1440p | 125,2 | 125,5 | +0,2 % | −1,3 % |
| Costa Rica 1440p | 128,1 | 128,4 | +0,2 % | −0,9 % |
| Costa Rica 4K | 58,1 | 58,1 | ±0 % | −1,2 % |

- **Gegen 0.4.7** (Baustein von gestern): Elden 73,9 → 78,3 (+6,0 %), Feuerwerk 18,9 → 20,0 (+5,8 %), Blizzard 104,7 →
  125,5 (+19,9 %), Costa Rica 4K 51,2 → 58,1 (+13,5 %).
- **4K mit 3 Tasks und 6 Bildern:** −0,2 bis +3,0 % gegen 0.4.8 (Feuerwerk 20,1 → 20,7, London 63,9 → 64,5).

**Die Ströme mit großen Frames** (Lauf B, Bilder/s gegen 0.4.8):

| Strom | 4 Tasks, 7 Bilder | 3 Tasks, 6 Bilder |
|---|---:|---:|
| Blackmagic-Stopp (3840 x 1634, 423 Bilder) | 70,8 → 71,2 (+0,6 %) | 66,8 → 67,1 (+0,4 %) |
| Wald ab 1:00 (160 Bilder) | 45,4 → 45,7 (+0,7 %) | 42,2 → 42,6 (+0,9 %) |
| Norwegen 1 (201 Bilder) | 45,1 → 45,3 (+0,4 %) | 41,8 → 42,2 (+1,0 %) |
| 1440p-Prüfstrom mit großem Inter-Frame (45 Bilder, 5 Tasks) | 19,9 → 20,2 (+1,5 %) | – |

- Alle bitgenau, auch mit den Pools 6/12 und mit den Flushes.
- **Wie bei 0.4.6 bis 0.4.8:** `bmpc4k24` stoppt mit den kleinen Pools 6/12 bei Frame 75 („its records do not fit“).
  Mit den Pools des Decoders läuft er 415/415.

**Verworfen:** Eine Fassung, die ein Frame wieder in Hälften teilt, sobald zwei Pixel-SPEs frei sind (Test-App 4.21).
Sie brachte dem Feuerwerk +2,5 %, kostete aber Wald 4K 4,9 % und London 2,8 %. Die Verteilung bleibt deshalb wie in
0.4.8.

## Geprüft

- **Mac-Modell:**
  - Entropy: alle acht Clips mit 1 und mit 2 SPEs, jedes Frame gleich den eingefrorenen Records; Record-Format
    unverändert; der Selbsttest erkennt alle eingebauten Fehler.
  - Pixel mit dem geänderten gemeinsamen Parser: die acht Zielclips mit den SPEs allein und mit RSX und 23 Sonderfälle
    bitgenau.
- **RPCS3:** sieben Ströme bitgenau, RUN END OK.
- **Konsole** (Originaltakt 500/650 vor und nach jedem Lauf, SPEs allein):
  - die acht Zielclips mit allen Setups (4 und 3 Tasks, alle Pool-Größen, Flushes), RUN END OK;
  - die Ströme mit großen Frames, bitgenau bis auf den bekannten Stopp von `bmpc4k24` mit den Pools 6/12.
- **Speicher:** In beiden Konsolenläufen braucht jedes `tvp9_open` genau so viele Bytes wie mit 0.4.8.
- **Schnittstelle:** `api-check` mit den Aufrufen aus deinem Player (Stand TEE Vanced 3.1.1 Test 4): alle 15 Funktionen
  und die genutzten Felder mit denselben Typen und Offsets.
- **Nicht geprüft:** 0.4.9 mit RSX auf der Konsole. Ohne `-DTV9_RSX` ist dieser Weg nicht erreichbar.

## Was im Player zu messen ist

- **Deine SPE-Liste wie in Test 22:** Es sollten weiter keine Bilder zu spät kommen.
- **Die Entropy-Zeit je Frame** sollte um 1–3 % sinken, bei Elden etwa 2 %. Die Pixelzeit bleibt wie mit 0.4.8.
- **Die Schnittstelle ist dieselbe.** Du tauschst nur die 20 Dateien; an Build-Flags und Setups ändert sich nichts.
