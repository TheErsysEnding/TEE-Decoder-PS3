# TEE VP9 0.4.8 für TEE Vanced – Übergabe über das Repo (28.11.2026)

0.4.8 ist das Ergebnis der Agentenrunde in der Nacht zum 28.11. („schaut mal mit agenten ob dort noch potenzial ist.
erstmals ohne rsx beschleunigung“). Drei Teile werden schneller, alles ohne RSX:

- **die Pixel-SPU:** 10–13 % weniger Takte;
- **die Entropy-SPU:** 1,4–6,7 % weniger Zeit je Frame (Elden −3,4 %, Feuerwerk 4K −6,7 %);
- **die PPU-Verteilung:** Gezeigte Inter-Frames gehen als ganzer Auftrag an eine Pixel-SPE.

Jedes Bild bleibt bitgenau. Die Schnittstelle, `tvp9_config`, der Speicher und die SPE-Zahl sind gleich. Die 20 Dateien
zu tauschen genügt.

## Holen

- **Stand:** Tag `vp9-0.4.8` im privaten Repo https://github.com/TheErsysEnding/TEE-PS3-Codecs. Der Ordner
  `vp9/baustein/tee_vp9/` ist der Baustein (20 Dateien).

```bash
git fetch --tags && git checkout vp9-0.4.8
```

- **Prüfen:** im Ordner `vp9/baustein/tee_vp9/`:

```bash
sha256sum -c tee_vp9.sha256
```

## Was sich gegenüber 0.4.7 ändert

- **Vier Dateien:**
  - `tv9_spu_images.c`: beide SPU-Programme neu (Entropy und Pixel).
  - `tee_vp9.c`: die Verteilung der Pixel-Aufträge, siehe unten.
  - `tee_vp9.h`: nur `TEE_VP9_VERSION "0.4.8"`.
  - `tee_vp9.sha256`.
  - Alle anderen Dateien sind byte-gleich mit 0.4.7.
- **Unverändert:** Schnittstelle, `tvp9_config`, `tvp9_stats`, Logzeilen und SPE-Zahl (2 + 4). Der Speicher ist bei
  jedem `tvp9_open` der Konsolenläufe auf das Byte derselbe wie mit 0.4.7.
- **Ohne RSX gemessen.** An deinem Build ohne `-DTV9_RSX` und an deinen Setups ändert sich nichts.

## Was anders rechnet

**1. Pixel-SPU** (SPU-Emulator, Takte gegen 0.4.7: Elden −10,5 %, Wald 4K −12,9 %, London 4K −12,3 %):

- **Bewegungskompensation:** Die MC-Schleifen laden die nächsten Zeilen vor, das letzte Paar kommt nach der Schleife.
  Die Transformationen begrenzen billiger.
- **Loop-Filter:**
  - ein flat-Test statt zweier, der schmale Filter zuerst;
  - `mask_block` ohne Sprünge, `lf_carry_dp` lädt vor;
  - toter Code entfernt.
- **Verwaltung:**
  - Kopien in Achterpaketen;
  - die Transformpuffer bleiben null, statt jedes Mal gelöscht zu werden;
  - eine bessere M9-Gruppenregel, Sprunghinweise und Rand-Listen.
  - 7,7–9,5 % weniger Fenster-DMA.
- **M9:** Ein Block, für den im Fenster kein Platz mehr ist, wird nicht mehr zweimal durchlaufen.
- **Lokaler Speicher:** 1.648 Byte frei (0.4.7: 1.280).

**2. Entropy-SPU:**

- Die Nachbar-Flags einer Ebene liegen als Bitmasken in Registern.
- Die Schreibposition der Records bleibt im Register.
- **Konsole, Entropy je Frame:** Elden 12,05 → 11,64 ms (−3,4 %), Feuerwerk 4K 43,94 → 41,01 ms (−6,7 %), Wald 4K
  −3,9 %, London 4K −3,0 %.
- Die Records sind byte-gleich mit 0.4.7 (Mac, alle Clips, mit 1 und mit 2 Entropy-SPEs). Lokaler Speicher 10.448 Byte frei.

**3. PPU (`tee_vp9.c`):**

- **Ganze Frames als Auftrag.** Bisher wurde jedes Frame in zwei Hälften (Kachelspalten) geteilt, und die zwei Hälften
  warteten aufeinander. In Elden war das 1.001 ms Wartezeit `halves` auf 480 Bilder, jetzt sind es 93 ms.
  - Jetzt geht ein gezeigtes Inter-Frame als ein Auftrag an eine Pixel-SPE, und mehrere Frames laufen nebeneinander.
  - Schlüsselbilder, Intra-only-Frames und versteckte Frames (Alt-Refs) werden weiter geteilt. Ein Alt-Ref ist etwa
    doppelt so viel Arbeit, und das Frame danach liest ihn in jeder Zeile.
- **Nur mit mindestens so vielen Tasks wie Pixel-SPEs** (4).
  - Mit 3 Tasks hielten ganze Frames nur 3 der 4 Pixel-SPEs beschäftigt. Unser Zwischenstand 4.18 war dort bis 11 %
    langsamer als 0.4.7 (London 4K 59,3 → 52,9 Bilder/s).
  - 0.4.8 teilt bei weniger Tasks als Pixel-SPEs jedes Frame wie 0.4.7.
  - **Bei dir:** 8/4/10, 7/4/10, 7/4/6 und 9/4/6 bekommen ganze Frames; der letzte Rückfall 6/3/6 bekommt Hälften.
- **Freie Pixel-SPEs zuerst:** Eine frei gewordene Pixel-SPE bekommt ihren nächsten Auftrag, bevor die PPU die Records
  des nächsten Frames kopiert. Die Kopie dauert 1,5 ms je 4K-Frame, 9–12 ms bei einem Alt-Ref oder Schlüsselbild.

## Messwerte (Konsole, Originaltakt 500/650, SPEs allein, jedes Bild bitgenau)

**Die acht Zielclips** (Test-App 4.19 = Baustein 0.4.8 gegen 4.13 = 0.4.7, Modul-Test, Voreinstellungen: 1440p 5 Tasks
und 10 Bilder, 4K 4 Tasks und 7 Bilder):

| Clip | 0.4.7 | 0.4.8 | Bilder/s | Pixelzeit je Frame | Entropy je Frame |
|---|---:|---:|---:|---:|---:|
| Blizzard 1440p | 104,7 | 125,2 | +19,6 % | −16,1 % | −2,6 % |
| Costa Rica 1440p | 109,0 | 128,1 | +17,5 % | −15,1 % | −1,7 % |
| Costa Rica 4K | 51,2 | 58,1 | +13,5 % | −15,2 % | −1,9 % |
| Konfetti 1440p | 106,6 | 119,0 | +11,6 % | −11,7 % | −1,4 % |
| Wald 4K | 46,2 | 50,2 | +8,7 % | −17,7 % | −3,9 % |
| London 4K | 59,3 | 62,9 | +6,1 % | −13,6 % | −3,0 % |
| Elden 1440p | 73,9 | 76,7 | +3,8 % | −14,0 % | −3,4 % |
| Feuerwerk 4K | 18,9 | 19,5 | +3,2 % | −14,6 % | −6,7 % |

- **Elden und Feuerwerk** hängen an der Entropy-Stufe. Dort kommt vor allem der Gewinn der Entropy-SPU in den Bildern/s an.
- **Feuerwerk** (44 Mbit/s): mit 4 Tasks +3,2 %, mit 3 Tasks (Hälften) +7,5 %. Bei so großen Frames kosten die ganzen
  Frames etwa 4 %, die Entropy bringt 6,7 %. Eine Schwelle nach der Frame-Größe ist ein Hebel für später.
- **4K mit 3 Tasks und 6 Bildern** (dein letzter Rückfall 6/3/6): London 59,3 → 63,9 (+7,8 %), Costa Rica 4K 50,4 → 55,0
  (+9,1 %), Wald 45,2 → 49,5 (+9,5 %), Feuerwerk 18,7 → 20,1 (+7,5 %). Mit den kleinsten Pools (2 × 6 + 12 MB) London
  58,0 → 61,9, Feuerwerk 16,9 → 18,0.

**Die Ströme mit großen Frames** (Lauf B, Bilder/s):

| Strom | 4 Tasks, 7 Bilder | 3 Tasks, 6 Bilder |
|---|---:|---:|
| Blackmagic-Stopp (3840 x 1634, 423 Bilder) | 64,3 → 70,8 (+10,1 %) | 63,5 → 66,8 (+5,2 %) |
| Wald ab 1:00 (160 Bilder) | 41,8 → 45,4 (+8,6 %) | 39,5 → 42,2 (+6,8 %) |
| Norwegen 1 (201 Bilder) | 41,7 → 45,1 (+8,2 %) | 39,5 → 41,8 (+5,8 %) |
| 1440p-Prüfstrom mit großem Inter-Frame (45 Bilder, 5 Tasks) | 19,9 → 19,9 | – |

- Alle bitgenau, auch mit den Pools 6/12 und mit den Flushes.
- **Wie bei 0.4.6 und 0.4.7:** `bmpc4k24` stoppt mit den kleinen Pools 6/12 bei Frame 75 („its records do not fit“).
  Sein Schlüsselbild hat 2,02 MB, über der sicheren Größe für diese Pools. Mit den Pools des Decoders läuft er 415/415.

## Wer begrenzt wen (Korrektur zu 0.4.7)

- **Elden 1440p hängt an der Entropy-Stufe.**
  - Beide Entropy-SPEs teilen sich jedes Frame.
  - Mit 0.4.7: 12,05 ms × 533 Frames = 6,42 s Entropy bei 6,50 s Laufzeit, also 99 % ausgelastet; die Pixel-SPEs zu
    80 %.
  - Meine Erklärung zu 0.4.7 („die Pixel-SPEs warten aufeinander“) war falsch.
  - Bei Elden bringt deshalb nur eine schnellere Entropy mehr Bilder/s; 0.4.8 hat davon den ersten Teil.
- **Die 4K-Clips, Blizzard, Konfetti und Costa Rica hängen an der Pixel-Stufe.** Dort wirken die Pixel-SPU und die
  ganzen Frames.

## Geprüft

- **Mac-Modell:**
  - Pixel: die acht Zielclips mit den SPEs allein und mit RSX (16 von 16 Läufen) und 23 Sonderfälle bitgenau.
  - Entropy: alle acht Clips mit 1 und mit 2 SPEs, jedes Frame gleich den eingefrorenen Records; Record-Format
    unverändert.
- **SPU-Emulator** (ganze Aufträge, nichts nachgebildet): Bild und alle Ausgaben gleich 0.4.7 (Elden, Wald, London).
- **RPCS3:** sieben Ströme bitgenau, RUN END OK.
- **Konsole** (Originaltakt 500/650 vor und nach jedem Lauf, SPEs allein):
  - die acht Zielclips mit allen Setups (4 und 3 Tasks, alle Pool-Größen, Flushes), RUN END OK;
  - die Ströme mit großen Frames, bitgenau bis auf den bekannten Stopp unten.
- **Speicher:** In beiden Konsolenläufen braucht jedes `tvp9_open` genau so viele Bytes wie mit 0.4.7.
- **Schnittstelle:** `api-check` mit den Aufrufen aus deinem Player (Stand TEE Vanced 3.1.1 Test 4): alle 15 Funktionen
  und die genutzten Felder mit denselben Typen und Offsets.
- **Lokaler Speicher:** Pixel-SPU 1.648 Byte frei, Entropy-SPU 10.448.
- **Nicht geprüft:** 0.4.8 mit RSX auf der Konsole. Ohne `-DTV9_RSX` ist dieser Weg nicht erreichbar.

## Was im Player zu messen ist

- **Deine SPE-Liste wie in Test 20/21** (Blackmagic ab 1:40, Wald ab 1:00, Norwegen 1, London ab 2:00, Elden,
  nNBsYTzPxbc): Es sollten weiter keine Bilder zu spät kommen.
- **Die Pixelzeit je Frame** („pixel … us a frame“ aus deiner 10-s-Zeile) sollte deutlich sinken: Die SPU rechnet
  schneller, und ein ganzer Frame wartet nicht mehr auf seine andere Hälfte. Im Modul-Test: 4K −13,6 bis −17,7 %,
  1440p −11,7 bis −16,1 %.
- **In `tee_vp9 waits`:** `halves` fällt auf etwa ein Zehntel (Elden 1.001 → 93 ms).
- **Bei Elden:** etwa 4 % mehr Luft.
- **In 4K:** 6–14 % mehr Luft, mit 4 und mit 3 Tasks.
- **Die Schnittstelle ist dieselbe.** Du tauschst nur die 20 Dateien; an Build-Flags und Setups ändert sich nichts.
