# TEE VP9 0.4.1 für TEE Vanced – Übergabe über das Repo (26.11.2026)

Ab jetzt kommt der VP9-Baustein über das private GitHub-Repo statt als ZIP. Diese Datei sagt, wo er liegt, was sich
gegenüber 0.4.0 ändert und was im Player zu messen ist. Die Aufträge M4.2 (Anzeige entkoppeln) und M4.8 (Schwellen)
aus `TEE-VANCED-M4.2-M4.8.md` gelten unverändert weiter.

## Holen

- **Repo:** https://github.com/TheErsysEnding/TEE-PS3-Codecs (privat). Der PC braucht dafür Zugriff, z. B.
  `gh auth login` mit TEEs Konto.
- **Stand:** Tag `vp9-0.4.1`. Der Ordner `vp9/baustein/tee_vp9/` ist der Baustein (20 Dateien).

```bash
git clone https://github.com/TheErsysEnding/TEE-PS3-Codecs.git
```

```bash
cd TEE-PS3-Codecs && git checkout vp9-0.4.1
```

- **Prüfen:** im Ordner `vp9/baustein/tee_vp9/` alle Prüfsummen gegen `tee_vp9.sha256` (z. B. in Git Bash):

```bash
sha256sum -c tee_vp9.sha256
```

- **Einbauen:** die 20 Dateien von 0.4.0 durch diese ersetzen. Am Code von TEE Vanced ist nichts zu ändern.
- Später reicht `git fetch --tags` und `git checkout vp9-<version>`. Ich schicke dann nur noch die Erklärung.

## Was sich gegenüber 0.4.0 ändert

- **Nur die Pixel-SPU und die Versionsnummer:** `tv9_spu_images.c` (das Programm der Pixel-SPU, Produktivfassung) und
  `TEE_VP9_VERSION "0.4.1"` in `tee_vp9.h`.
  - Schnittstelle, Strukturen, `tvp9_stats`, Logzeilen, Speicher und SPE-Zahl sind unverändert.
  - Die übrigen Dateien sind Byte für Byte wie in 0.4.0, nur `tee_vp9.sha256` ist neu erzeugt.
- **Pass 1 ohne Sprünge (Blatt 2.3.3):** Vorhersage-Fenster werden mit Masken statt Sprüngen geplant, DMA-Listen zu
  viert geschrieben, und nur Transformblöcke mit Koeffizienten werden durchlaufen.
- **Verkürzte Transformationen (Blatt 2.3.4):** 16x16 und 32x32 rechnen mit eigenen Kernen, wenn nur die ersten 4 oder 8
  Zeilen bzw. Spalten Koeffizienten haben. Das ist exakt, weil nur Produkte mit Null wegfallen.
- **Bitgenau:** jedes Bild der Zielclips gleich ffmpeg (Modul-Test 3.96 mit denselben SPU-Programmen, 11 Streams;
  Takt-Läufe 3.97 mit 0.4.1).

## Messwerte (Test-App, Konsole im Originaltakt der RSX)

Tempo im Modul-Test, Bilder/s:

| Clip | 0.4.0 (3.90) | 0.4.1 (3.96) |
|---|---:|---:|
| Elden Ring 1440p60, SPEs allein | 68,1 | **72,0** |
| Elden Ring 1440p60, mit RSX | 70,7 | 72,0 |
| Blizzard / Konfetti / Costa Rica 1440p60, SPEs allein | 87,0 / 88,5 / 90,5 | **92,0 / 91,5 / 94,9** |
| London 4K30, SPEs allein (7/4) | 46,0 | **49,9** |
| Costa Rica 4K30, SPEs allein (7/4) | 42,9 | **45,6** |
| Wald 4K30, SPEs allein (7/4) | 35,5 | **38,1** |
| Wald 4K30, mit RSX (6/3) | 34,8 | 36,1 |
| Feuerwerk 4K (52 Mbit/s), SPEs allein | 17,5 | 17,9 |

Die Entropie-Zeiten sind gleich geblieben. Die Pixel-Zeit je Bild sank um 3 bis 8 %:

| Clip | 0.4.0 | 0.4.1 |
|---|---:|---:|
| Elden Ring | 51,30 ms | 46,98 ms |
| London 4K | 76,98 ms | 70,71 ms |
| Wald 4K | 97,17 ms | 90,40 ms |

Im Takt mit Bild auf dem Fernseher (Test-App 3.97 mit 0.4.1, nie ausgelassen):

| Clip | gezeigt/s | SPEs allein: spätestens | mit RSX |
|---|---:|---|---|
| Elden Ring 1440p60 | 60,1 | 6 ms | 22 ms |
| Wald 4K30 | 30,1 | 32 ms | 4 Bilder über 50 ms, keins über 100 ms (6/3) |
| London 4K30 | 30,0 | 0 ms | 7 ms |

## Mit TEE Vanceds Einstellungen (SPEs allein, Test-App 3.97)

| Einstellung | 0.4.0 (3.92) | 0.4.1 (3.97) | Speicher |
|---|---:|---:|---:|
| Elden Ring 1440p60: 12 Bilder, 5 Tasks, 20 MB Eingabe | 68,0 | **71,9** | 154,00 MB |
| Wald 4K30: 8 Bilder, 4 Tasks, 10 MB Eingabe | 35,6 | **38,0** | 159,96 MB |
| Wald 4K30: 7 Bilder, 4 Tasks, 10 MB Eingabe | 35,6 | **38,0** | 146,96 MB |

- **Bei 4K reichen 7 Bilder für das Tempo.** 8 bringen keine Bilder/s mehr (38,0 gegen 38,0) und kosten 13 MB mehr.

Im Takt mit Bild auf dem Fernseher, nie ausgelassen:

| Einstellung | 0.4.0 (3.92) | 0.4.1 (3.97) |
|---|---|---|
| Elden Ring 12/5/20 | 60,1/s, spätestens 1 ms | 60,1/s, spätestens 0 ms |
| Wald 4K 8/4/10 | 30,1/s, spätestens 23 ms | 30,1/s, spätestens 12 ms |
| Wald 4K 7/4/10 | 30,1/s, spätestens 22 ms | 30,1/s, spätestens 30 ms (3 Bilder über 17 ms, keins über 50) |

- **Beide 4K-Einstellungen halten die Uhr.** Mit 8 Bildern sind einzelne Bilder etwas weniger spät.
- **Empfehlung:** Im Player 8/4 behalten, solange die Anzeige nicht entkoppelt ist (M4.2), denn TEE Vanced hält für
  die Anzeige mehr Bilder als die Test-App. Danach reichen 7/4, das spart 13 MB.

## Was im Player zu messen ist

- **Abstand Test-App zu Player:** Mit `tvp9_stats` (Felder am Ende) und den Zeilen „tee_vp9 waits: …“ beim Schließen
  lässt sich zeigen, wo die Bilder im Player fehlen: Puffer, Eingang (Netz) oder Leerlauf. Bitte dieselben Clips und
  Einstellungen wie oben messen und die Zeilen „tee_vp9 waits“ und „tee_vp9 memory“ mitschicken.
- **Schwellen:** Die Vorschläge in `TEE-VANCED-M4.2-M4.8.md` (M4.8) stammen von 0.4.0. Mit 0.4.1 ist die Pixel-Stufe
  schneller. Die Schwellen bitte erst nach einer Messung im Player anheben, nicht nach den Zahlen der Test-App.

## Hinweise

- **RSX:** Der dritte RSX-Platz (Blatt 2.4.3) ist verworfen. Mit 3 Plätzen bräuchte 4K 165 statt höchstens 152 MB,
  und die RSX käme damit nur auf das Niveau der SPEs allein. Mit SPEs allein ist 0.4.1 fast überall mindestens so
  schnell wie mit RSX. Nur Blizzard ist mit RSX schneller (95,1 gegen 92,0), Elden Ring ist gleich (72,0 gegen 72,0).
  `vp9-rsx=off` bleibt also eine gute Voreinstellung.
- **Speicher:** wie in 0.4.0 (4K SPEs allein 7/4: 142,96 MB, mit RSX 6/3: 152,12 MB).
- **12/5/20 nach einem Stream mit RSX:** In der Test-App öffnete Elden Ring mit 12/5/20 nicht mehr, als vorher im
  selben Prozess ein 1440p-Stream mit RSX gelaufen war. Gebraucht wurden 78 + 76 MB.
  - Beim nächsten Öffnen hielt der RSX-Teil noch 20 MB („the RSX part keeps … bytes of an earlier stream“).
  - Der Heap gibt nie Speicher zurück: Danach waren nur noch 19 statt 198 MB frei.
  - Mit `vp9-rsx=off` tritt das nicht auf. Wenn der Player die RSX erlaubt, bitte nachmessen, ob 12/5/20 nach einem
    Stream mit RSX noch öffnet. Die Zeile „tee_vp9 memory“ beim Öffnen zeigt es.
- **Testfassung der Pixel-SPU** (nur in der Test-App): Der Diagnoseschalter `TVP9_PIX_C_DECODE=1` passt seit 2.3.3
  nicht mehr in den lokalen Speicher. Den Baustein betrifft das nicht.
