# TEE VP9 0.4.11 für TEE Vanced – Übergabe über das Repo (28.11.2026)

0.4.11 ist 0.4.10 mit einer **schnelleren Pixel-SPU für 4K60**. TEE fragte nach 4K60, und dein Test 25 mit 0.4.10 fehlte
knapp: 58,5 von 59,94 Bildern/s, gebremst von der Pixel-Stufe. 0.4.11 rechnet den Loop-Filter und die
Bewegungskompensation etwas billiger. Jedes Bild bleibt bitgenau. Die Schnittstelle, `tvp9_config`, der Speicher und die
SPE-Zahl sind gleich. Die 20 Dateien zu tauschen genügt.

## Holen

- **Stand:** Tag `vp9-0.4.11` im privaten Repo https://github.com/TheErsysEnding/TEE-PS3-Codecs. Der Ordner
  `vp9/baustein/tee_vp9/` ist der Baustein (20 Dateien).

```bash
git fetch --tags && git checkout vp9-0.4.11
```

- **Prüfen:** im Ordner `vp9/baustein/tee_vp9/`:

```bash
sha256sum -c tee_vp9.sha256
```

## Was sich gegenüber 0.4.10 ändert

- **Drei Dateien:**
  - `tv9_spu_images.c`: nur das Pixel-Programm. Das Entropy-Programm darin ist byte-gleich mit 0.4.10.
  - `tee_vp9.h`: nur `TEE_VP9_VERSION "0.4.11"`.
  - `tee_vp9.sha256`.
  - `tee_vp9.c` und alle anderen Dateien sind byte-gleich mit 0.4.10.
- **Unverändert:** Schnittstelle, `tvp9_config`, `tvp9_stats`, Logzeilen, SPE-Zahl (2 + 4) und die Verteilung der
  Aufträge. Der Speicher ist bei jedem `tvp9_open` der Konsolenläufe auf das Byte derselbe wie mit 0.4.10.
- **Ohne RSX gemessen.** An deinem Build ohne `-DTV9_RSX` und an deinen Setups ändert sich nichts.

## Was die Pixel-SPU anders macht

- **Loop-Filter, schmaler Filter (filter4):**
  - Die Pixel gehen über Shuffles in Halbwörter, statt über Schiebebefehle der geraden Pipeline.
  - Das Ergebnis kommt über einen Clip aus drei Befehlen zurück.
  - Eine Begrenzung fällt weg: Begrenzt man den Zwischenwert auf 123 statt 127, ergeben filter1 und filter2 dasselbe.
  - Auf dem Mac gegen den filter4 von libvpx über alle Pixelkombinationen geprüft: 0 Abweichungen.
- **Loop-Filter, flat-Tests:** ein Vergleich über das ODER der Abstände statt sechs oder acht Vergleiche.
- **Loop-Filter, Läufe der Größe 16:** sind jetzt der erwartete Zweig. In 4K sind es etwa 80 %.
- **MC, `mc_h16`:** Die Schleife ist schlanker, 80 statt 83 Takte je Runde.
- **Lokaler Speicher der Pixel-SPU:** 1.776 Byte frei (0.4.10: 1.648).

## Messwerte (Konsole, Originaltakt 500/650, SPEs allein, jedes Bild bitgenau)

**Die acht Zielclips** (Test-App 4.26 = Baustein 0.4.11 gegen 4.23 = 0.4.10, Modul-Test, Voreinstellungen):

| Clip | 0.4.10 | 0.4.11 | Bilder/s | Pixelzeit je Frame | gegen 0.4.7 |
|---|---:|---:|---:|---:|---:|
| Costa Rica 4K60 | 58,3 | 59,2 | +1,5 % | −1,6 % | +15,6 % |
| Konfetti 1440p | 119,6 | 121,2 | +1,3 % | −1,3 % | +13,7 % |
| London 4K | 64,6 | 65,3 | +1,1 % | −1,3 % | +10,1 % |
| Blizzard 1440p | 125,8 | 127,0 | +1,0 % | −1,0 % | +21,3 % |
| Costa Rica 1440p | 128,8 | 130,0 | +0,9 % | −1,0 % | +19,3 % |
| Wald 4K | 52,0 | 52,3 | +0,6 % | −1,2 % | +13,2 % |
| Elden 1440p | 81,2 | 81,3 | +0,1 % | −1,5 % | +10,0 % |
| Feuerwerk 4K | 20,4 | 20,4 | ±0 % | −0,9 % | +7,9 % |

- **Ehrlich dazu:** Im SPU-Emulator waren es 2,3–3,1 % weniger Pixel-Takte. Auf der Konsole kommt davon etwa die Hälfte
  an. Meine vor dem Lauf festgelegte Schwelle für den Wald (+1 %) wurde mit +0,6 % verfehlt. Ausgeliefert wird trotzdem,
  weil kein Clip langsamer wird und 4K60 deutlich besser läuft (unten).
- **Elden und Feuerwerk** hängen an der Entropy-Stufe. Dort ändert die Pixel-SPU die Bilder/s nicht.

**Costa Rica 4K60 im Takt des Videos** (18,4 s, 1105 Bilder, ohne auslassbare Frames, Modul-Test der Konsole):

| Setup (Bilder/Tasks) | 0.4.10: gezeigt/s, höchstens zu spät, am Ende hinten | 0.4.11 |
|---|---|---|
| 8/5 | 59,8 – 135 ms – 65 ms (20 Bilder über 100 ms) | **59,9 – 109 ms – 22 ms (1 Bild über 100 ms)** |
| 8/4 | 59,4 – 249 ms – 177 ms | 59,7 – 213 ms – 84 ms |
| 7/4 | 59,2 – 284 ms – 256 ms | 59,5 – 244 ms – 164 ms |

**Die Ströme mit großen Frames** (Lauf B, Bilder/s gegen 0.4.10):

| Strom | 4 Tasks, 7 Bilder | 3 Tasks, 6 Bilder |
|---|---:|---:|
| Blackmagic-Stopp (3840 x 1634, 423 Bilder) | 71,5 → 71,9 (+0,6 %) | 67,1 → 67,5 (+0,6 %) |
| Wald ab 1:00 (160 Bilder) | 46,3 → 46,6 (+0,6 %) | 42,8 → 43,1 (+0,7 %) |
| Norwegen 1 (201 Bilder) | 46,2 → 46,6 (+0,9 %) | 42,9 → 43,3 (+0,9 %) |
| 1440p-Prüfstrom mit großem Inter-Frame (45 Bilder, 5 Tasks) | 21,2 → 21,2 | – |

- Alle bitgenau, auch mit den Pools 6/12 und mit den Flushes.
- **Wie bei 0.4.6 bis 0.4.10:** `bmpc4k24` stoppt mit den kleinen Pools 6/12 bei Frame 75 („its records do not fit“).
  Mit den Pools des Decoders läuft er 415/415.

## Geprüft

- **Mac-Modell:** die acht Zielclips mit den SPEs allein und mit RSX (16 von 16 Läufen) und 23 Sonderfälle bitgenau;
  die Testfassung auf Wald, London, Elden und Costa Rica 4K bitgenau.
- **SPU-Emulator** (ganze Aufträge, nichts nachgebildet): Bild und alle Ausgaben gleich 0.4.10 (Wald, London, Elden, zwei
  Aufträge Costa Rica 4K).
- **RPCS3:** sieben Ströme bitgenau, RUN END OK.
- **Konsole** (Originaltakt 500/650 vor und nach jedem Lauf, SPEs allein):
  - die acht Zielclips mit allen Setups, RUN END OK;
  - Costa Rica 4K60 im Takt;
  - die Ströme mit großen Frames, bitgenau bis auf den bekannten Stopp von `bmpc4k24` mit den Pools 6/12.
- **Speicher:** In beiden Konsolenläufen braucht jedes `tvp9_open` genau so viele Bytes wie mit 0.4.10.
- **Schnittstelle:** `api-check` mit den Aufrufen aus deinem Player (Stand TEE Vanced 3.1.1 Test 4): alle 15 Funktionen
  und die genutzten Felder mit denselben Typen und Offsets.
- **Nicht geprüft:** 0.4.11 mit RSX auf der Konsole. Ohne `-DTV9_RSX` ist dieser Weg nicht erreichbar.

## Was im Player zu messen ist

- **Deine SPE-Liste wie in Test 24:** Es sollten weiter keine Bilder zu spät kommen. Die Pixelzeit je Frame sollte um
  1–1,5 % sinken.
- **Costa Rica 4K60 mit deiner Bench-Option 4k60** (8/5/6): Im Modul-Test fehlen jetzt nur noch 22 ms am Ende, statt
  65 ms. Dein Player braucht etwa 2 % mehr als der Modul-Test, 0.4.11 bringt bei diesem Clip 1,5 %. Ob das im Player
  reicht, zeigt erst deine Messung. Ich erwarte es knapp.
- **Die Schnittstelle ist dieselbe.** Du tauschst nur die 20 Dateien.

## Nachtrag 28.11.2026: Schlüsselbild-Grenze in 4K

- **TEE:** „Grenze auf 1,9 MB“. Für deine Setups mit 4 oder 5 Tasks gilt keyLimit 1.945.600 Byte. Mit 3 Tasks (6/3/6)
  bleibt es bei 1.536.000 Byte, mit den Pools 6/12 bei etwa 0,9 MB.
- **Grund für die Trennung:** Der Task-Pool von 3 Tasks hat nur 14 MB. Auf der Konsole stoppt `bmpc4k24` mit 3 Tasks und
  6 Bildern an seinem 2,02-MB-Schlüsselbild: „frame 75: its records (15658608 bytes) do not fit the records pool
  (14680064 bytes)“. Mit 4 Tasks und 7 Bildern läuft er bitgenau, 415 von 415 Bildern, höchstens 138 ms zu spät.
- **Mit deinen 8-Bilder-Setups** (Test-App 4.27, SPEs allein, im Takt): Das 2,02-MB-Schlüsselbild kostet höchstens 97 ms
  mit 4 Tasks und 92 ms mit 5 Tasks, 3 Bilder über 50 ms, keins über 100 ms. Ein Schlüsselbild knapp unter der Grenze
  kostet also höchstens etwa so viel.
- **Ein Stopp ist endgültig** (`tvp9_error` bis `tvp9_close`). Die Grenze muss deshalb vor `tvp9_feed` greifen.
- **Rechnung und Messwerte:** `TEE-VP9-INTEGRATION.md`, Abschnitt „4K key frames up to 1.9 MB“.
