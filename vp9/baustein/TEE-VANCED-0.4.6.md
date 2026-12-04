# TEE VP9 0.4.6 für TEE Vanced – Übergabe über das Repo (27.11.2026)

0.4.6 behebt den Stopp im Blackmagic-Video (C3VFHgxrkTU, 4K, 24 fps, bei etwa 1:56). **Jeder große Frame bekommt jetzt so
viel Platz, wie er nach der Rechnung brauchen kann, nicht nur ein Schlüsselbild.** Mehr Speicher braucht das nicht. Die
Schnittstelle ist dieselbe: Die 20 Dateien zu tauschen genügt.

## Holen

- **Stand:** Tag `vp9-0.4.6` im privaten Repo https://github.com/TheErsysEnding/TEE-PS3-Codecs. Der Ordner
  `vp9/baustein/tee_vp9/` ist der Baustein (20 Dateien).

```bash
git fetch --tags && git checkout vp9-0.4.6
```

- **Prüfen:** im Ordner `vp9/baustein/tee_vp9/`:

```bash
sha256sum -c tee_vp9.sha256
```

## Was sich gegenüber 0.4.5 ändert

- **Zwei Dateien und die Prüfsummen:**
  - `tee_vp9.c`: Die Platzregel gilt für jeden Frame. Das Feld `in_frame.key` und sein `tvp9_probe`-Aufruf je Frame
    fallen weg.
  - `tee_vp9.h`: nur `TEE_VP9_VERSION "0.4.6"`.
  - `tee_vp9.sha256`.
  - `tv9_spu_images.c` ist gleich, die SPU-Programme sind also dieselben wie in 0.4.4 und 0.4.5.
- **Die Regel:** Ein Frame über `OUT_CAP` x 4/27 (4K: 776 KB, 1440p: 699 KB), egal welcher Art, reserviert je
  Entropy-SPE Größe x 27/4, höchstens den ganzen Pool. Kleinere Frames laufen wie bisher.
- **Große Inter-Frames** (versteckte Alt-Refs mit Filmkorn) halten jetzt bis zur selben Größe wie Schlüsselbilder. Der
  Blackmagic-Frame hat 1.579.296 Byte und 11.630.256 Byte Records. 0.4.5 gab ihm 5 MB je SPE, 0.4.6 gibt ihm den ganzen
  Pool, 10 MB je SPE.
- **Große Schlüsselbilder warten kürzer.**
  - Bisher wartete ein großes Schlüsselbild, bis alle Frames davor abgeholt waren.
  - Jetzt wartet es nur, bis sein Bedarf frei ist. Bei 1440p braucht ein Schlüsselbild von 1 MB 6,75 der 13,5 MB.
  - Gemessen kostete das Warten auf den leeren Pool etwa 30 ms je großem Frame. Mit 0.4.6 ist es bei Norwegen und dem
    Wald ab 1:00 nicht mehr messbar, und im Takt des Bildschirms kommt im Wald mit 7/4/10 nach dem großen Schlüsselbild
    kein Bild mehr zu spät. Einzelheiten stehen unten bei deinen Fragen.
  - Das betrifft deinen Test 16 (keys=all ohne Kopieren im Voraus).

## Deine Fragen

### Welche Größen sind jetzt sicher?

**Kurz: Deine Werte bleiben sicher, und mit 0.4.6 gelten sie für jeden Frame, nicht nur für Schlüsselbilder.** Neu ist:
Mit RSX sind bei 4K für die Records ebenfalls 1.536.000 Byte sicher, nicht nur 1200 KB. Dann muss aber der
Eingabepuffer reichen, siehe „Mit RSX“ unter der Tabelle.

| Einstellung | bei dir heute | sicher mit 0.4.6 | Rechnung |
|---|---:|---:|---|
| 4K, Pools des Decoders (8/4/10 oder 7/4/10) | 1.536.000 | **1.536.000** | je SPE 10.485.760 / 6,75 = 1.553.446; Task-Pool 17.301.504 / 9 = 1.922.389 |
| 4K mit RSX (6/3), Pools des Decoders | 1200 KB | **1.536.000** (Block höchstens `input_bytes` / 2) | je SPE wie oben 1.553.446; Task-Pool 14 MB: 14.680.064 / 9 = 1.631.118 |
| 4K, App-Pools 6/12 | 900 KB | **900 KB** (Grenze 932.067) | je SPE 6.291.456 / 6,75 = 932.067; Task-Pool 12.582.912 / 9 = 1.398.101 |
| 1440p (12/5/20 und Standard), mit und ohne RSX | 2.048.000 | **2.048.000** | je SPE 14.155.776 / 6,75 = 2.097.152; Task-Pool 26.214.400 / 9 = 2.912.711 |
| 1440p ohne Voraus-Kopie | 600 KB | **2.048.000** | wie die Zeile darüber; zur Wartezeit siehe unten |

- **Die Rechnung:** Sicher ist min(E / 6,75, R / 9). E ist der Entropy-Pool je SPE, R der Task-Pool. 6,75 = 9 Byte
  Records je Byte x 3/4 auf einer SPE.
- **Mit RSX:** Die Records-Pools sind dieselben wie ohne RSX, je SPE 10 MB und der Task-Pool 14 MB. Die Daten der RSX
  (Vorhersageflächen, Vertex-Ring, Zeilen) liegen nicht darin. Für die Records sind also auch mit RSX 1.536.000 Byte je
  Frame sicher. In 0.4.4 und 0.4.5 stand hier „etwa 1,45 MB“; nachgerechnet geben die Records mit RSX dieselbe Grenze
  wie ohne.
- **Enger ist mit RSX der Eingabepuffer,** wenn er wie in der RSX-Einstellung der Anleitung 3 MB hat (6/3, zusammen
  152 MB):
  - Ein Block, also das Paket für `tvp9_feed`, darf höchstens `input_bytes` / 2 haben, bei 3 MB also 1.572.864 Byte.
    Ein größerer Block wird mit -1 abgelehnt; der Decoder läuft weiter, aber dem Strom fehlt dieser Block.
  - Ein versteckter Alt-Ref kommt mit dem nächsten Bild in einem Block (Superframe). Der Blackmagic-Block hat deshalb
    1.631.207 Byte (1.579.296 + 51.911) und wäre mit 3 MB Eingabepuffer zu groß.
  - Misst deine Grenze den Block, sind mit 3 MB also 1.536.000 Byte sicher. Misst sie einzelne Frames, rechne den
    Partner im Superframe dazu, oder nimm `input_bytes` = 4 MB: Das sind 1 MB mehr Speicher und Blöcke bis 2 MB.
- **Ohne RSX** ist der Eingabepuffer bei deinen 10 MB (4K) bzw. 20 MB (1440p) kein Engpass: Blöcke bis 5 bzw. 10 MB.
- **Die Annahmen:**
  - Höchstens 9 Byte Records je Byte. Gemessen über der Schwelle in allen Prüfströmen 6,85–8,95; der höchste Wert ist das
    Norway-Schlüsselbild.
  - Höchstens 3/4 davon auf einer SPE. Das wird nicht gemessen. Der Wald lief mit 0.4.3 bei höchstens 73 % auf einer
    SPE, die Annahme ist also eher vorsichtig.
- **Der Blackmagic-Frame** liegt mit 1.579.296 Byte knapp über 1,5 MB. Er läuft trotzdem, weil er nur 7,36 Byte Records
  je Byte hat.
- **Was 0.4.6 nicht ändert:** Ein Frame mit mehr Records, als der ganze Pool fasst, stoppt den Decoder weiter.
  - Bei 4K kann das ab etwa 1,8 MB passieren, bei 7,5 Byte Records je Byte und 3/4 auf einer SPE.
  - Bei gleichmäßiger Aufteilung liegt die Grenze erst bei etwa 2,7 MB.
  - Ein Fallback nach Bitrate bleibt also sinnvoll.

### Wartet ein großer Inter-Frame jetzt auch auf den leeren Pool?

**Nur wenn er den ganzen Pool braucht. Sonst wartet er, bis sein Bedarf frei ist.** Große Inter-Frames und große
Schlüsselbilder behandelt 0.4.6 gleich.

- **Welche Frames warten:** die über der Schwelle, bei 4K ab 776.723 Byte, bei 1440p ab 699.051 Byte.
  - Kleinere Frames bekommen wie bisher `OUT_CAP` und warten nicht länger als sonst.
  - Bei 1440p gilt das auch für deine 600 KB ohne Voraus-Kopie: Bis 699.050 Byte ändert sich an der Wartezeit nichts.
- **Worauf sie warten:** bis in beiden Entropy-Pools ein zusammenhängender Bereich der Größe ihres Bedarfs frei ist.
  Der Bedarf ist Größe x 27/4.
  - **Den ganzen Pool** braucht ein Frame bei 4K ab 1.553.428 Byte und bei 1440p ab 2.097.134 Byte. Er wartet, bis alle
    Frames davor aus den Entropy-Pools in die Pixel-Stufe übernommen sind. So hat in 0.4.4 und 0.4.5 jedes große
    Schlüsselbild gewartet.
  - **Bei kleinerem Bedarf** hängt es davon ab, wo die Frames davor im Pool liegen. Bei 4K sind die Pools klein: Ein Frame
    von 1,2 MB braucht schon knapp 8 der 10 MB, einer von 1,5 MB fast den ganzen Pool.
- **Wie lange, gemessen** (Modul-Test, SPEs allein, 4K mit 4 Tasks und 7 Bildern). Norwegen und der Wald ab 1:00 haben je
  ein großes Schlüsselbild mitten im Clip. Die Pixel-Stufe ist in allen drei Fassungen dieselbe.

| Clip | großes Schlüsselbild | ohne die Regel (Test-App 4.04) | ganzer Pool (0.4.4, 0.4.5) | 0.4.6 |
|---|---:|---:|---:|---:|
| Norwegen, 201 Bilder | 781.329 Byte | 4,90 s | 4,93 s | **4,90 s** (Bedarf 5,27 MB) |
| Wald ab 1:00, 160 Bilder | 1.277.442 Byte | 3,94 s | 3,97 s | **3,94 s** (Bedarf 8,62 MB) |

  - Das Warten auf den leeren Pool kostet also etwa 30 ms je großem Frame.
  - Mit 0.4.6 ist es bei diesen zwei Frames nicht mehr messbar. Die Uhr des Modul-Tests löst 10 ms auf.
  - Mit 3 Tasks und 6 Bildern hilft 0.4.6 nur bei Norwegen (5,18 → 5,15 s). Beim Wald bleibt es bei 4,15 s wie mit
    0.4.4: Dort wartet der Frame ohnehin, bis eine Task frei ist.
  - **Der Blackmagic-Frame** von 1,58 MB braucht den ganzen Pool. Er wartet also so lange wie bisher ein großes
    Schlüsselbild.
  - **Im Blackmagic-Prüfstrom** (423 Bilder, vier Frames über der Schwelle) kostet alles Warten auf Platz zusammen 80 ms.
    Gemessen mit 3 Tasks und 6 Bildern: 6,80 s mit den Pools des Decoders, 6,72 s mit den großen Pools von 0.3.0, in
    denen kein Frame wartet. Der Decoder schafft dort 62,8 Bilder/s (4/7), das 2,6-Fache der 24 fps des Videos.
- **Im Takt des Videos gemessen** (SKIPSHOW, 24 fps, deine Einstellungen, SPEs allein). Der Prüfstrom hat 423 Bilder,
  etwa 1:54 bis 2:12; nichts wurde ausgelassen.

| Einstellung | zu spät (mehr als 17 ms) | am spätesten, nicht gezeigt / auf dem Bildschirm | wo |
|---|---:|---:|---|
| 8/4/10 | 1–2 Bilder | 56 / 19 ms | direkt nach dem Schlüsselbild von 1,5 MB (Bild 144) |
| 7/4/10 | 2–7 Bilder | 97 / 69 ms | nach dem Alt-Ref von 1,58 MB (Bild 50) und nach dem Schlüsselbild |
| 9/4/10 und 9/4/6, Pools 6/12 | keins | 13 / 0 ms | – |

  - **Mit 8 Bildern hält der Decoder die Blackmagic-Stelle also fast pünktlich.** Mit 9 Bildern Vorlauf kam kein Bild
    zu spät; gemessen ist das nur mit den Pools 6/12.
  - Mit den Pools 6/12 lief der Strom hier durch. Der Frame von 1,58 MB liegt aber über der sicheren Größe dieser Pools
    (932.067 Byte); er passte nur, weil seine Records gleichmäßig auf die SPEs fielen.

### Ändert sich an der API oder an `tvp9_config` etwas?

**Nein.**

- `tee_vp9.h` unterscheidet sich von 0.4.5 nur in `TEE_VP9_VERSION`.
- `tvp9_config`, alle Funktionen, `tvp9_stats` und die Logzeilen sind gleich. Die 15 Funktionen, die du aufrufst,
  übersetzen gegen die `tee_vp9.h` von 0.4.6.
- Speicher und SPE-Zahl sind gleich: 8/4/10 braucht weiter 167.727.872 Byte, 12/5/20 161.481.856 Byte.

## Messwerte (Konsole im Originaltakt der RSX, jedes Bild bitgenau)

Modul-Test, Bilder/s. „Vorher“ ist 0.4.5 (Test-App 4.07) für 1440p und 0.4.4 für 4K; bei den 4K-Clips rechnet 0.4.5
genauso.

| Clip | SPEs allein, vorher | SPEs allein, 0.4.6 | mit RSX, vorher | mit RSX, 0.4.6 |
|---|---:|---:|---:|---:|
| Elden Ring 1440p60 | 73,8 | 73,8 | 72,5 | 72,4 |
| Blizzard 1440p60 | 103,1 | 102,8 | 101,1 | 101,4 |
| Konfetti 1440p60 | 99,3 | 100,2 | 94,4 | 94,4 |
| Costa Rica 1440p60 | 106,0 | 105,9 | 101,1 | 101,1 |
| London 4K30 (7/4, mit RSX 6/3) | 58,7 | 58,6 | 47,8 | 47,8 |
| Wald 4K30 | 44,3 | 44,3 | 38,6 | 38,5 |
| Costa Rica 4K30 | 49,8 | 49,7 | 37,2 | 37,4 |
| Feuerwerk 4K | 18,9 | 18,9 | 18,5 | 18,7 |

- **Kein Clip ist langsamer.** Alle Abweichungen liegen unter 1 %, das ist Messrauschen. Die acht Zielclips haben außer
  dem ersten Schlüsselbild des Walds keinen Frame über der Schwelle.
- **Die Ströme mit großen Frames** (SPEs allein, 4K 7/4):
  - Blackmagic mit dem Stopp-Frame (3840 x 1634, 24 fps): 62,8 Bilder/s, 423 von 423 Bildern bitgenau, auch mit den
    kleinen Pools 6/12.
  - Norwegen 41,0 und der Wald ab 1:00 40,6 Bilder/s, so schnell wie ohne die Regel; mit 0.4.4 und 0.4.5 waren es 40,8
    und 40,3.
- **Mit deinen Einstellungen** (SPEs allein), 0.4.5 → 0.4.6:
  - Elden 12/5/20: 73,7 → 73,7.
  - Wald 8/4/10: 44,2 → 44,3; 7/4/10: 44,3 → 44,3; 9/4/10 mit den Pools 6/12: 43,6 → 43,6; 9/4/6 mit 6/12: 43,6 → 43,6.
  - Der Speicher ist derselbe: 167.727.872 Byte für 8/4/10, 161.481.856 Byte für 12/5/20.
- **Im Takt des Bildschirms** (SKIPSHOW, deine Einstellungen; 0.4.5 → 0.4.6):
  - Elden 12/5/20: alle 480 Bilder pünktlich, am spätesten 5 ms (0.4.5: 6 ms).
  - Wald, 15-s-Ausschnitt mit 450 Bildern, 8/4/10: wie mit 0.4.5 zwei Bilder am Anfang bis 32 ms.
  - Wald 7/4/10: Mit 0.4.5 kamen nach dem Schlüsselbild bei Bild 240 (902.786 Byte) drei Bilder bis 44 ms zu spät.
    Mit 0.4.6 ist dort keins mehr zu spät; es bleiben ein bis zwei Bilder am Anfang, am spätesten 27 ms. Das Schlüsselbild
    braucht jetzt 6,09 MB statt des ganzen Pools.
  - Wald mit den Pools 6/12: unverändert bis 80 ms. Das erste Schlüsselbild braucht dort weiter den ganzen Pool von
    6 MB.

## Geprüft

- **Der Blackmagic-Stopp ist behoben.**
  - Der Prüfstrom ab etwa 1:54 (423 Bilder) stoppt mit 0.4.5 auf der Konsole nach 49 Bildern („its records do not
    fit“).
  - Mit 0.4.6 ist er in jedem Bild gleich ffmpeg, mit den Pools des Decoders und mit 6/12, auch in den Flushes.
- **Bitgenau auf der Konsole** (Test-App 4.08, Originaltakt 500/650):
  - die acht Zielclips mit und ohne RSX und die älteren 4K-Varianten, 11 Ströme;
  - die Ströme mit großen Frames: ein 1440p-Prüfstrom mit einem Inter-Frame von 1,17 MB (45/45), der Wald ab 1:00
    (160/160), Norwegen (201/201) und ein zweiter Blackmagic-Ausschnitt mit Schlüsselbildern bis 2,02 MB (415/415);
  - deine Einstellungen, auch im Takt des Bildschirms, und der Blackmagic-Prüfstrom im 24-fps-Takt.
- **Wie erwartet gestoppt:** der zweite Blackmagic-Ausschnitt mit den Pools 6/12, an seinem Schlüsselbild von 2,02 MB.
  Dieser Frame liegt über der sicheren Größe dieser Pools; auch 0.4.5 stoppt dort.
- **Prüfsummen und Schnittstelle:** Die 20 Dateien stimmen mit `tee_vp9.sha256` überein. Die 15 Funktionen, die du
  aufrufst, übersetzen gegen die neue `tee_vp9.h`.
- **RPCS3** (Test-App 4.08): der Blackmagic-Prüfstrom 423/423 und der 1440p-Prüfstrom 45/45 bitgenau.
- **Logs im Projekt** (`results/`): ps3-161-vp9-20261127-140333, -160822, -162247, -162745 und -163420; die Gegenprobe
  mit 0.4.5 ist -135119.

## Was im Player zu messen ist

- **C3VFHgxrkTU ab 1:40:** kein Stopp mehr und keine fehlenden Bilder um 1:56. Um 2:00 (Schlüsselbild von 1,5 MB)
  höchstens ein spätes Bild mit 8/4/10, so wie im Modul-Test.
- **4K mit RSX:** ob deine RSX-Einstellung `input_bytes` = 3 MB hat und ob deine Grenze Blöcke oder Frames misst (siehe
  „Mit RSX“ oben).
- **Dein Test 16 wie geplant:** nNBsYTzPxbc ab 92 s mit 600 KB und mit keys=all, DJbxiP6hDMs und LHGughAkidk mit keys=all,
  der Wald in 4K mit Hybrid und Elden 1440p60.
