# TEE VP9 0.4.7 für TEE Vanced – Übergabe über das Repo (27.11.2026)

0.4.7 macht die Pixel-SPU schneller, wenn sie ohne RSX läuft, und so läuft TEE Vanced jetzt. **Die Pixel-SPU holt die
Referenzfenster für Gruppen von bis zu 8 Blöcken zusammen**, je Referenz und Ebene als ein Rechteck, wo das
DMA-Listenelemente spart. Jedes Bild bleibt bitgenau. Die Schnittstelle ist dieselbe: Die 20 Dateien zu tauschen genügt.

## Holen

- **Stand:** Tag `vp9-0.4.7` im privaten Repo https://github.com/TheErsysEnding/TEE-PS3-Codecs. Der Ordner
  `vp9/baustein/tee_vp9/` ist der Baustein (20 Dateien).

```bash
git fetch --tags && git checkout vp9-0.4.7
```

- **Prüfen:** im Ordner `vp9/baustein/tee_vp9/`:

```bash
sha256sum -c tee_vp9.sha256
```

## Was sich gegenüber 0.4.6 ändert

- **Zwei Dateien und die Prüfsummen:**
  - `tv9_spu_images.c`: das neue Pixel-SPU-Programm. Das Entropy-Programm ist byte-gleich mit 0.4.6.
  - `tee_vp9.h`: nur `TEE_VP9_VERSION "0.4.7"`.
  - `tee_vp9.sha256`.
  - `tee_vp9.c` und alle anderen Dateien sind byte-gleich mit 0.4.6.
- **Schnittstelle, `tvp9_config`, `tvp9_stats`, Logzeilen, Speicher und SPE-Zahl:** wie in 0.4.6. Kein neuer
  Hauptspeicher.
- **Nur ohne RSX:** Mit `tvp9_config.rsx = 1` rechnet die Pixel-SPU wie in 0.4.6. Dein Build ohne `-DTV9_RSX` aus Test 19
  passt also genau, und an deinen Build-Flags ändert sich nichts.

## Was die Pixel-SPU jetzt anders macht (M9)

- **Bisher** holte sie für jeden Inter-Block jedes Referenzfenster (Luma; U und V) mit einer eigenen DMA-Liste, eine
  Zeile ein Listenelement. Ein Element kostet auf der Konsole 22–28 ns; das haben wir mit einer Messfassung gemessen, die
  jedes Fenster doppelt holte.
- **Jetzt** schaut sie voraus und bildet Gruppen von bis zu 8 Inter-Blöcken derselben Superblock-Zeile:
  - Je Referenz und Ebene holt sie das umschließende Rechteck aller Fenster der Gruppe, wenn es höchstens 4 KB hat und
    höchstens die doppelten Bytes der Fenster, die es ersetzt.
  - Eine DMA-Liste holt die ganze Gruppe, während die SPU noch an der Gruppe davor rechnet.
  - Weniger Listenelemente: Wald 4K −27 %, London 4K −19 %, Elden −33 %.
- **Die Planung ist für die SPU geschrieben.** Die erste Fassung war bitgenau, aber langsamer (die Planung kostete mehr,
  als die DMA sparte). Fassung 6a:
  - rechnet Luma und Chroma einer Referenz zusammen in einem Vektor;
  - hat bei Blöcken mit zwei Referenzen keinen Sprung;
  - behält ihre Arbeitsfelder in der freien Hälfte des Fenster-Arenas statt auf dem Stack.
- **Ausnahmen, die wie bisher Block für Block laufen:** Blöcke unter 8x8 (0,26 % der Inter-Blöcke), große Blöcke mit zwei
  Referenzen, Fenster jenseits des gefüllten Randes, Referenzen, deren Zeilen noch fehlen.

## Messwerte (Konsole, Originaltakt 500/650, SPEs allein, jedes Bild bitgenau)

**Die acht Zielclips** (Test-App 4.13 = Baustein 0.4.7, Modul-Test, Standard-Einstellungen; 0.4.6 = Test-App 4.08):

| Clip | 0.4.6 | 0.4.7 | Bilder/s | Pixelzeit je Frame |
|---|---:|---:|---:|---:|
| Konfetti 1440p | 100,2 | 106,6 | +6,4 % | −6,0 % |
| Wald 4K | 44,3 | 46,2 | +4,3 % | −4,4 % |
| Costa Rica 4K | 49,7 | 51,2 | +3,0 % | −2,8 % |
| Costa Rica 1440p | 105,9 | 109,0 | +2,9 % | −2,8 % |
| Blizzard 1440p | 102,8 | 104,7 | +1,8 % | −1,9 % |
| London 4K | 58,6 | 59,3 | +1,2 % | −1,0 % |
| Elden 1440p | 73,8 | 73,9 | +0,1 % | −2,5 % |
| Feuerwerk 4K | 18,9 | 18,9 | ±0 % | +3,0 % |

- **Elden:** Die Pixel-SPEs rechnen 2,5 % kürzer, aber dort warten sie aufeinander (Referenzzeilen und Hälften der
  anderen). Deshalb kommt bei den Bildern/s nichts an.
- **Feuerwerk:** hängt an der Entropy-Stufe.

**Die Ströme mit großen Frames** (4K mit 4 Tasks und 7 Bildern):

| Strom | 0.4.6 | 0.4.7 | |
|---|---:|---:|---:|
| Blackmagic-Stopp (3840 x 1634, 423 Bilder) | 62,8 | 64,3 | +2,4 % |
| Wald ab 1:00 (160 Bilder) | 40,6 | 41,8 | +3,0 % |
| Norwegen 1 (201 Bilder) | 41,0 | 41,7 | +1,7 % |
| 1440p-Prüfstrom mit großem Inter-Frame (45 Bilder) | 19,8 | 19,9 | +0,5 % |

- Alle bitgenau, auch mit den Pools 6/12 und mit den Flushes.
- **Wie bei 0.4.6:** `bmpc4k24` stoppt mit den kleinen Pools 6/12 bei Frame 75 („its records do not fit“). Sein
  Schlüsselbild hat 2,02 MB, über der sicheren Größe für diese Pools. Mit den Pools des Decoders läuft er 415/415.

## Geprüft

- **Mac-Modell:** die acht Zielclips mit den SPEs allein und mit RSX (16 von 16 Läufen) und 23 Sonderfälle (Ränder,
  ohne Superblock-Speicher, die Ströme mit großen Frames) bitgenau. Listenelemente Wald 72,7 %, London 81,1 %, Elden
  67,2 % von vorher.
- **SPU-Emulator** (ganze Aufträge, nichts nachgebildet): Bild und alle Ausgaben gleich 0.4.6 (Elden, Wald, London).
- **RPCS3:** sieben Ströme bitgenau, RUN END OK.
- **Konsole:** die acht Zielclips und die Ströme mit großen Frames bitgenau, RUN END OK (bis auf den bekannten Stopp oben),
  Takt vor und nach jedem Lauf 500/650.
- **Lokaler Speicher der Pixel-SPU:** 1.280 Byte frei (0.4.6: 6.752), die tiefste Kette ist der Loop-Filter.
- **Nicht geprüft:** 0.4.7 mit RSX auf der Konsole. Die Pixel-SPU nimmt dann den Weg von 0.4.6, und das Mac-Modell ist mit
  RSX bitgenau, aber TEE hat die RSX aufgegeben. Während er schläft, kann niemand die PS3 nach einem RSX-Hänger neu starten.

## Was im Player zu messen ist

- **Deine SPE-Liste wie in Test 19** (Blackmagic ab 1:40, Wald ab 1:00, Norwegen 1, London, Elden): Mit der Voraus-Kopie
  sollten weiter keine Bilder zu spät kommen. In 4K hat der Decoder jetzt 2–4 % mehr Luft, bei Elden ändert sich nichts.
- In der Logzeile `tee_vp9 waits` sieht man das an kleineren `busy`-Zeiten der Pixel-SPEs.
- Die Schnittstelle ist dieselbe. Du tauschst nur die 20 Dateien, an Build-Flags und Setups ändert sich nichts.
