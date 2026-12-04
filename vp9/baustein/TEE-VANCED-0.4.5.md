# TEE VP9 0.4.5 für TEE Vanced – Übergabe über das Repo (27.11.2026)

0.4.5 verträgt auch bei 1440p größere Schlüsselbilder: **sicher bis 2 MB (2.048.000 Byte)** statt etwa 680 KB, ohne mehr
Speicher. Sonst rechnet 0.4.5 wie 0.4.4, auch bei 4K. Die Schnittstelle ist dieselbe: Die 20 Dateien zu tauschen genügt.

## Holen

- **Stand:** Tag `vp9-0.4.5` im privaten Repo https://github.com/TheErsysEnding/TEE-PS3-Codecs. Der Ordner
  `vp9/baustein/tee_vp9/` ist der Baustein (20 Dateien).

```bash
git fetch --tags && git checkout vp9-0.4.5
```

- **Prüfen:** im Ordner `vp9/baustein/tee_vp9/`:

```bash
sha256sum -c tee_vp9.sha256
```

## Was sich gegenüber 0.4.4 ändert

- **Zwei Dateien und die Prüfsummen:**
  - `tee_vp9.c`: Die Schlüsselbild-Regel aus 0.4.4 gilt jetzt für alle Größen, und drei Kommentare sind berichtigt.
  - `tee_vp9.h`: nur `TEE_VP9_VERSION "0.4.5"`.
  - `tee_vp9.sha256`.
  - `tv9_spu_images.c` ist gleich, die SPU-Programme sind also dieselben wie in 0.4.4.
- **Die Regel:** Ein Schlüsselbild über `OUT_CAP` x 4 / 27 bekommt je Entropy-SPE den ganzen Pool und wartet dafür, bis
  die Frames davor abgeholt sind.
  - 1440p: über 699 KB bekommt es 13,5 MB statt 4,5 MB (neu).
  - 4K: über 776 KB bekommt es 10 MB statt 5 MB, wie in 0.4.4.
  - Kleinere Schlüsselbilder laufen wie bisher, ohne Wartezeit.
- **Records je Byte bei 1440p:** 7,0–8,4 (Elden, Blizzard, Costa Rica). Kleine Schlüsselbilder um 80 KB (Konfetti) haben
  10, aber nur 0,8 MB zusammen. 8 Kachelspalten wie bei 4K.

## Bis zu welcher Größe es sicher ist

- **1440p (deine 12/5/20 und der Standard): 2 MB (2.048.000 Byte).**
  - Je SPE 13,5 MB: 14.155.776 / (9 x 0,75) = 2.097.152 Byte.
  - Zusammen der Task-Pool 25 MB (5 Tasks): 26.214.400 / 9 = 2.912.711 Byte.
  - Annahmen wie bei 4K: höchstens 9 Byte Records je Byte, höchstens 3/4 auf einer SPE.
  - **Mit RSX bei 1440p** ebenfalls 2 MB, solange die Pools die des Decoders sind: Die RSX ändert bei 1440p weder den
    Entropy-Pool noch den Task-Pool, und der Prüfstrom lief auch mit RSX bitgenau.
  - **Setzt die App die Pools selbst** (Entropy-Pool E je SPE, Task-Pool R), ist es min(E / 6,75, R / 9). Bei 6/12 MB
    sind das etwa 0,9 MB.
- **4K wie in 0.4.4:** 1.536.000 Byte mit 8/4/10 oder 7/4/10, mit RSX etwa 1,45 MB, mit eigenen Pools 6/12 etwa 0,9 MB.
- **Ein Block** darf höchstens den halben Eingabepuffer haben (bei 1440p 20 MB, also 10 MB).
- **Inter-Frames** behalten 4,5 MB (1440p) bzw. 5 MB (4K) je SPE. Bei YouTube-1440p haben sie höchstens etwa 3,8 MB
  zusammen. Ein extrem großer Inter-Frame bleibt eine Grenze, siehe „Geprüft“.

## Messwerte (Konsole im Originaltakt der RSX, jedes Bild bitgenau)

Modul-Test, 1440p, Bilder/s (0.4.4: Test-App 4.05; 0.4.5: 4.07):

| Clip | 0.4.4 | 0.4.5 | mit RSX (0.4.5) |
|---|---:|---:|---:|
| Elden Ring 1440p60 | 73,8 | 73,8 | 72,5 |
| Blizzard 1440p60 | 102,7 | 103,1 | 101,1 |
| Konfetti 1440p60 | 99,3 | 99,3 | 94,4 |
| Costa Rica 1440p60 | 105,8 | 106,0 | 101,1 |

Alle Schlüsselbilder dieser Clips liegen unter 699 KB: Für sie hat sich nichts geändert.

Mit deinen Einstellungen (Test-App 4.07, SPEs allein, `results/ps3-161-vp9-20261127-123816.log` und `-124256.log`):

| Einstellung | 0.4.5 | auf dem Fernseher, nie ausgelassen |
|---|---:|---|
| Elden 12/5/20 | 73,7 | 60,1/s, spätestens 4 ms |
| Wald 4K 8/4/10 | 44,2 | 30,1/s, spätestens 24 ms, keins über 50 ms |
| Wald 4K 7/4/10 | 44,3 | 30,1/s, spätestens 34 ms, keins über 50 ms |

- **Korrektur zu 0.4.4:** Mit demselben 4K-Code war das späteste Wald-Bild mit 0.4.4 33 ms zu spät, jetzt 24 ms. Der Wert
  schwankt also zwischen Läufen um etwa 10 ms. Dass das große Schlüsselbild ihn später macht, ist damit nicht belegt; dein
  Test 13 zeigte es auch nicht.
- **Speicher wie 0.4.4:** Jede Speicherzeile der Läufe nennt einen Wert aus den Läufen von 0.4.2.

## Geprüft

- **1440p-Prüfstrom:** Der Wald auf 1440p verkleinert und neu kodiert (libvpx crf 14, 8 Kachelspalten), 40 Frames. Sein
  Schlüsselbild hat 2.134.167 Byte und erzeugt 14,62 MB Records.
  - 0.4.4 stoppt daran beim ersten Frame: „its records do not fit“.
  - 0.4.5 dekodiert ihn 40/40 bitgenau, ohne und mit RSX, auch nach fünf Flushes.
  - Ursprünglich hatte der Strom 45 Frames. Frame 40 war ein Inter-Frame mit 1.172.525 Byte und 10,06 MB Records; den hält
    auch 0.4.5 nicht, weil Inter-Frames bei ihrer Grenze bleiben. Darum ist er auf 40 Frames gekürzt.
- **Die vier 1440p-Zielclips** mit und ohne RSX bitgenau. Es gab nur das bekannte eine „did not open“ (Elden, RSX,
  12 Bilder).
- **Deine Einstellungen** bitgenau.

## Was im Player zu messen ist

- **Eine 1440p-Stelle mit großem Schlüsselbild,** zum Beispiel LHGughAkidk (681 KB) oder die Stellen mit 644 und 998 KB
  aus deinen Logs, mit der neuen Grenze. Sie sollten in 1440p bleiben.
- **Elden 1440p60** wie in Test 13: sollte gleich bleiben.
