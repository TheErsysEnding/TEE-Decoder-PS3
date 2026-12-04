# TEE VP9 0.4.4 für TEE Vanced – Übergabe über das Repo (27.11.2026)

0.4.4 verträgt größere 4K-Schlüsselbilder: **sicher bis 1,5 MB (1.536.000 Byte)** statt etwa 1,2 MB, ohne mehr Speicher.
Dazu rechnet die Pixel-Stufe noch einmal 2–3 % schneller. Die Schnittstelle ist dieselbe wie in 0.4.3: Die 20 Dateien zu
tauschen genügt.

## Holen

- **Stand:** Tag `vp9-0.4.4` im privaten Repo https://github.com/TheErsysEnding/TEE-PS3-Codecs. Der Ordner
  `vp9/baustein/tee_vp9/` ist der Baustein (20 Dateien).

```bash
git fetch --tags && git checkout vp9-0.4.4
```

- **Prüfen:** im Ordner `vp9/baustein/tee_vp9/`:

```bash
sha256sum -c tee_vp9.sha256
```

## Was sich gegenüber 0.4.3 ändert

- **Drei Dateien und die Prüfsummen:**
  - `tee_vp9.c`: Platz für große Schlüsselbilder im Entropy-Pool;
  - `tv9_spu_images.c`: die Pixel-SPU, Produktivfassung;
  - `tee_vp9.h`: nur `TEE_VP9_VERSION "0.4.4"`;
  - `tee_vp9.sha256`.
  - Schnittstelle, `tvp9_stats`, Logzeilen, Speicher und SPE-Zahl sind gleich.

### Große 4K-Schlüsselbilder

- **Bisher:** Jede der zwei Entropy-SPEs hatte je Frame 5 MB für ihren Teil der Records. Die Kachelspalten (YouTube-4K: 8)
  holen sich die SPEs, sobald sie frei sind; gleich verteilt ist das nicht immer. Lief ein Teil über, stoppte der Decoder:
  „the entropy stage reports status 2 … - its records do not fit“.
- **Records je Byte, gemessen:** 4K-Schlüsselbilder haben 7,3–9,0 Byte Records je Byte. Dein Wald-Schlüsselbild bei
  66,7 s (1.277.442 Byte) hat 9,50 MB, die von Norwegen 1 das 9,0-Fache.
- **Neu:** Ein Schlüsselbild über 776 KB (bei Strömen über 2560 x 1472) bekommt je SPE den ganzen Pool, 10 MB statt 5. Es
  wartet dafür, bis die Frames davor abgeholt sind. Mehr Speicher braucht das nicht.
- **Kleinere Schlüsselbilder** laufen wie in 0.4.3, ohne Wartezeit. Bei 4K liegen sie damit sicher unter 5 MB je SPE.
  Eine erste Fassung, in der jedes Schlüsselbild wartete, kostete London 4K 1 %.
- **Sicher bis 1,5 MB (1.536.000 Byte)** mit 8/4/10 oder 7/4/10 (Pools des Decoders):
  - je SPE 10 MB: bei höchstens 9 Byte Records je Byte und höchstens 3/4 auf einer SPE sind das 1.553.446 Byte;
  - zusammen der Task-Pool 16,5 MB: 1.922.389 Byte;
  - mit RSX (6/3, Task-Pool 14 MB): etwa 1,45 MB;
  - mit Pools, die die App setzt (z. B. 2 x 6 + 12 MB): etwa 0,9 MB. Deine 1200 KB sind dort rechnerisch nicht
    sicher. Sie haben bisher gehalten, aber ohne Reserve.
  - Außerdem darf ein Block höchstens den halben Eingabepuffer haben (`input_bytes`, bei dir 10 MB, also 5 MB).
- **Bei 1440p** ändert 0.4.4 nichts: 4,5 MB je SPE, sicher etwa 680 KB (deine 600 KB passen).

### Pixel-Stufe

- Weniger falsch vorhergesagte Sprünge im Kopf jedes Blocks und bei den Koeffizienten (`itx_run` ohne `switch`), nur in
  der Produktivfassung. Jeder Schritt ist exakt.
- Pixel-Zeit je Frame 1,6–3,2 % weniger.

## Messwerte (Konsole im Originaltakt der RSX, jedes Bild bitgenau)

Modul-Test, SPEs allein, Bilder/s (0.4.3: Test-App 4.02; 0.4.4: 4.05 für 1440p, 4.06 für 4K):

| Clip | 0.4.3 | 0.4.4 | Pixel-Zeit je Frame |
|---|---:|---:|---|
| Elden Ring 1440p60 | 73,6 | 73,8 | 41,3 → 40,0 ms |
| Blizzard / Konfetti / Costa Rica 1440p60 | 100,7 / 97,6 / 104,0 | **102,7 / 99,3 / 105,8** | −2,0 / −1,8 / −1,6 % |
| London 4K30 (7/4) | 58,0 | **58,7** | 60,7 → 59,6 ms |
| Wald 4K30 (7/4) | 43,0 | **44,3** | 79,6 → 77,1 ms |
| Costa Rica 4K30 (7/4) | 48,9 | **49,8** (4.04) | 73,0 → 71,7 ms |
| Feuerwerk 4K | 18,9 | 18,9 (4.04) | 118,7 → 115,1 ms |

- Costa Rica 4K und das Feuerwerk sind mit 4.04 gemessen. Das ist dasselbe SPU-Programm, und ihre Schlüsselbilder sind
  kleiner als 776 KB: 0.4.4 rechnet sie genau wie 4.04.
- Mit RSX (6/3, 2 Slots): Elden 72,5 → 72,6, Wald 4K 38,7 → 38,6, London 4K 47,5 → 47,8.
- **Deine Stellen** (neu als Testclips, SPEs allein 7/4): Wald ab 1:05 40,6 → 40,3, Norwegen 1 41,0 → 40,8 Bilder/s. Das
  Warten großer Schlüsselbilder auf den leeren Pool kostet dort 0,4–0,7 %.

Mit deinen Einstellungen (Test-App 4.06, SPEs allein, `results/ps3-161-vp9-20261127-115115.log` und `-115550.log`):

| Einstellung | 0.4.3 | 0.4.4 | auf dem Fernseher, nie ausgelassen (0.4.3 → 0.4.4) |
|---|---:|---:|---|
| Elden 12/5/20 | 73,6 | **73,7** | 60,1/s, spätestens 4 → 0 ms |
| Wald 4K 8/4/10 | 43,1 | **44,2** | 30,1/s, spätestens 26 → 33 ms, keins über 50 ms |
| Wald 4K 7/4/10 | 43,0 | **44,2** | 30,1/s, spätestens 26 → 38 ms, keins über 50 ms |

- **Auf dem Fernseher:** Das Wald-Schlüsselbild (951 KB) wartet jetzt auf den leeren Pool, das späteste Bild kommt
  dadurch etwa 10 ms später. Mit deiner Voraus-Kopie (220 ms Vorlauf) sollte das nicht ins Gewicht fallen.
- **9 Puffer mit Pools 6/12** bleiben schlechter: 2–3 Bilder über 50 ms, spätestens 72–73 ms. Also weiter 8/4/10.
- **Speicher wie 0.4.3:** Jede Speicherzeile der Läufe nennt einen Wert aus den Läufen von 0.4.2. Deine Einstellungen
  brauchen 159,96 MB (8/4/10) und 154,00 MB (12/5/20).

## Was im Player zu messen ist

- **Wald ab 1:00 mit Hybrid:** Das Schlüsselbild bei 66,7 s (1247 KB) bleibt jetzt in 4K. Dazu „zu spät / ohne Bild“ und
  die Zeilen „tee_vp9 waits“.
- **Norwegen 1 und Wald ab 1:00 ohne Hybrid:** wie Test 10 (0/0), busyfps und Vorlauf.

## Geprüft

- **Prüfstrom:** ein 4K-Strom mit einem Schlüsselbild von 1.686.615 Byte (13,04 MB Records), aus dem Wald neu kodiert.
  0.4.3 stoppt daran beim ersten Frame mit „its records do not fit“, 0.4.4 dekodiert ihn 45/45 bitgenau, auch nach fünf
  Flushes.
- **Deine Stellen,** mit TEEs Freigabe geladen: Wald ab 1:05 (EsicYWht70M, Schlüsselbilder 1.221.340 und 1.277.442 Byte)
  und Norwegen 1 ab 0:08 (KLuTLF3x9sA). Mit 0.4.4 bitgenau, mit und ohne RSX, auch mit kleinen Pools.
- **Alle 8 Zielclips** mit und ohne RSX bitgenau (Test-App 4.05). In der üblichen Reihe gab es nur das bekannte eine
  „did not open“ (Elden, RSX, 12 Bilder).
- **Nebenbefund:** In einer Reihe nur mit 4K-Strömen öffnet die Test-App „RSX auf 3 Slots“ (165 MB) nach dem ersten Strom
  nicht mehr. 4.04 ohne die Änderung scheitert an derselben Stelle: Das ist der Heap der Test-App, nicht 0.4.4. Du
  nutzt bei 4K 2 Slots.
