# Bericht 1: Messlage und Bedarf (fps-plan, Stand 2026-11-25)

Blatt 1.1.1 der Pipeline `fps-plan`. Grundlage sind die Konsolen-Logs bis zum 21.11.2026 (Test-App 3.79, Baustein
0.3.2), die Berichte unter `results/`, die READMEs unter `ps3/versions/` und TEE Vanced V3.1.1 Test 4 (nur gelesen, als
Daten). Es gab keine neue Konsolenmessung. Die Hilfsrechnungen liegen mit ihren Skripten in
`results/fps-plan-2026-11-25/work-1/` (gelaufen mit `python3 -I`, die Bitraten mit ffprobe über die Testclips).

**Lesehilfe**

- **Bilder/s** sind immer gezeigte Bilder je Sekunde. Ein **Frame** ist ein dekodiertes Bild, versteckte Bezugsbilder
  eingeschlossen. r = Frames / Bilder, je nach Clip 1.08 bis 1.17.
- **Höchsttempo** ist ein Zeitlauf ohne Takt: Der Clip liegt ganz im Speicher, der Decoder läuft so schnell er kann
  (`timing` im Log). **Takt** ist `play_rt` im Tempo eines Players (3.78 und 3.79): Ein Thread liest von der Platte,
  die Uhr läuft ab dem ersten Bild, bei 4K über die ganze Passage (`.full`).
- **Stufenzeiten** kommen aus `tvp9_stats` (`ps3/source/tee_vp9.h:179-180`):
  - Entropie-ms ist die mittlere Zeit eines Frames auf seinen zwei Entropie-SPEs (die langsamere zählt).
  - Pixel-ms ist die Summe der vier Pixel-SPEs je Frame. Ihr Warten auf DMA, Referenzen, die Naht und den RSX ist
    eingeschlossen.
  - PPU-ms (nur mit RSX) sind Rechtecke plus Ecken und Befehle je Frame. Das Warten auf einen vollen Vertex-Ring ist
    in den Ecken enthalten (`ps3/source/rsx_mc.c:1025-1039`).
- **Kapazität** einer Stufe in Bilder/s: Entropie 1000 / (E · r), Pixel 4000 / (P · r), PPU 1000 / (PPU · r). Die
  Stufen arbeiten überlappend. Der Engpass ist die Stufe mit der kleinsten Kapazität. η = gemessen / kleinste
  Kapazität.
- **Bedarf:** Für das Ziel T darf eine Stufe höchstens 1000 / (T · r) ms (Entropie) bzw. 4000 · η / (T · r) ms (Pixel)
  brauchen. Der gesamte Faktor ist T / heute.
- Zahlen stehen mit Dezimalpunkt wie in den Logs. „7/4“ heißt 7 Bildpuffer und 4 Tasks.

## Kurzfassung

- **1440p60 mit SPEs allein** (2 + 4, wie TEE Vanced heute ohne RSX):
  - Die drei normalen YouTube-Clips schaffen 62.7 / 66.4 / 65.5 Bilder/s (yt_blizzard / yt_confetti / yt_costarica,
    3.77). Das ist nur 5 bis 11 % über 60.
  - yt_elden (38.5 Mbit/s) schafft 52.2 Bilder/s. Es fehlt der Faktor 1.15, und zwar allein in der Pixel-Stufe:
    67.18 ms je Frame auf vier SPEs, erlaubt sind 58.4 ms. Die Entropie reicht noch (14.39 ms, erlaubt 15.0 ms).
- **1440p60 mit RSX:** 78.2 / 74.8 / 75.4 Bilder/s, yt_elden 59.6 (Faktor 1.01).
  - Bei yt_elden liegen Entropie (Kapazität 62.6 Bilder/s) und Pixel-SPEs samt RSX (62.8) gleichauf, nur 4 bis 5 %
    über dem Bedarf. Das Zusammenspiel verliert weitere 5 % (η 0.952).
  - Im Takt hält yt_elden die Uhr (60.1), aber 84 von 480 Bildern kommen mehr als 50 ms zu spät. Mit Auslassen
    (Uhr + 100 ms) sind es noch 4, dafür fallen 19 Bilder weg.
- **4K30, yt_london4k hält:** 33.8 Bilder/s mit SPEs allein, 36.9 mit RSX, im Takt 30.0 ohne ein Bild über 50 ms.
- **4K30, yt_forest4k hält nicht:**
  - SPEs allein 25.5 Bilder/s: Pixel 136.99 ms, erlaubt 116.4 ms, also Faktor 1.18.
  - Mit RSX bei 6 Bildpuffern 28.4 (Faktor 1.06). Dort sind die Pixel-SPEs im Takt nur zu 82 % belegt.
  - Mit 7 Bildpuffern (166 MB, TEE Vanceds ganzer Rahmen) hält er im Takt 30.1, aber 85 Bilder kommen mehr als 50 ms
    zu spät. Mit 6 Bildpuffern hält er die Uhr nur mit Auslassen (38 von 450 Bildern ausgelassen).
- **4K30, yt_fw4k braucht den Faktor 2.05.** Entropie (50.89 ms, erlaubt 28.4 ms) und Pixel (209.92 ms, erlaubt
  102.2 bis 113.6 ms) sind beide 1.8- bis 2.05-mal zu langsam. Ein Faktor in nur einer Stufe hilft dort kaum.
- **Bitratengrenzen heute:**
  - 1440p60 mit SPEs allein bis etwa 15 bis 20 Mbit/s (TEE Vanced schaltet bei 15 herunter).
  - 1440p60 mit RSX bis etwa 38 Mbit/s: yt_elden mit 38.5 Mbit/s schafft 59.6, mit Anzeige 58.3 (TEE Vanced schaltet
    bei 30 herunter).
  - 4K30 mit SPEs allein zwischen 18.8 Mbit/s (hält) und 21.3 Mbit/s (hält nicht). Im Feld hielt ein Film mit
    17.6 Mbit/s schon nicht (TEE Vanced schaltet bei 16 herunter).
  - Die Entropie-Stufe trägt 4K30 bis etwa 29 Mbit/s (geschätzt).
- **Messrauschen:** Zwischen Wiederholungen schwanken die SPEs allein um höchstens ±0.16 %, mit RSX um ±0.25 bis
  0.96 % (bei 4K bis ±1.91 %). Unterschiede unter etwa 0.5 % (SPEs) bzw. 2 % (RSX) sind kein Gewinn.
- **Beim Nachrechnen gefunden:**
  1. Der Feuerwerk-Ausschnitt hat 52.0 Mbit/s, nicht 44. Die 44.6 sind der 5-s-Cue-Abschnitt, die ganze Passage hat
     31.7.
  2. Zählt man die versteckten Frames mit, liefern die Pixel-SPEs 96 bis 98 % ihrer Kapazität. Der 4K-Bericht nennt
     86 bis 89 %, weil er sie nicht mitzählt (`results/4K-Erkundung-2026-11-15.md:113`).
  3. Beim Feuerwerk ist die Pixel-Stufe genauso knapp wie die Entropie (16.2 gegen 16.7 Bilder/s). Der 4K-Bericht nennt
     für die Pixel-SPEs 19 Bilder/s, ohne die versteckten Frames (`results/4K-Erkundung-2026-11-15.md:148-149`).
  4. Die 1+4-Messungen (TEE Vanced mit Sonys AAC-Ton) stammen von 3.59 und 3.63, also vor der Entropie-Arbeit von 3.68.
     Geschätzt hätte yt_elden dort heute etwa 32 Bilder/s, yt_london4k etwa 29.
  5. Die oft genannten 4K-Werte mit RSX (London / Costa Rica / Wald 36.2 / 31.3 / 26.5 Bilder/s, PPU 14 bis 24 ms)
     sind von 3.76 mit 8-MB-Ausschnitten (`results/4K-Erkundung-2026-11-15.md:169-171`). Der Endstand 3.77 mit den
     15-MB-Ausschnitten hat 36.9 / 32.4 / 28.4 Bilder/s (`results/4K-Speicher-2026-11-15.md:83-85`) und PPU 17.70 bis
     27.55 ms je Frame.

## Quellen

- `results/ps3-161-vp9-20261115-151017.log`: 1440p-Zeitläufe 3.77 (neuester 1440p-Stand, SPEs allein und RSX).
- `results/ps3-161-vp9-20261115-155704.log`: 4K mit SPEs allein, 3.77-Endstand (7/4, 6/3, Pool-Größen).
- `results/ps3-161-vp9-20261115-161120.log`: 4K mit RSX, 3.77-Endstand (2 und 3 Fächer).
- `results/ps3-161-vp9-20261121-020755.log`: 3.79, Takt ohne und mit Anzeige, ohne und mit Auslassen.
- `results/ps3-161-vp9-20261121-000909.log`: 3.78, Takt und Auslassen, auch 4K mit 7 Bildpuffern und RSX.
- `results/ps3-161-vp9-20261120-235443.log`: 3.78, Takt über ganze 4K-Passagen, Feuerwerk und Costa Rica 4K60.
- `results/ps3-161-vp9-20261111-224730-youtube-370show2.log`: 3.70, Anzeige bei 1440p.
- `results/ps3-161-vp9-20261111-120353-modul-3.59.log`: 1 + 4 und 2 + 3 SPEs.
- `results/ps3-161-vp9-20261111-131805-modul-rsx-all-3.63.log`: 1 + 4 SPEs mit RSX.
- `results/ps3-161-vp9-20261111-155828-efast-368b.log`: Entropie allein (EFAST) je SPE, 1440p.
- `results/ps3-161-vp9-20261115-074232.log`: Entropie allein (EFAST) je SPE, 4K.
- `results/ps3-161-vp9-20261111-063323-youtube-3.57.log`: Bitraten der drei älteren 1440p-Clips laut Konsole.
- `results/ps3-161-vp9-20261111-141643-youtube-elden-3.65.log`: Bitrate von yt_elden laut Konsole.
- `results/Anzeige-4K-2026-11-21.md` und `results/Auslassen-2026-11-21.md`: die Berichte von 3.79 und 3.78.
- `results/4K-Speicher-2026-11-15.md` und `results/4K-Erkundung-2026-11-15.md`: 4K mit 0.3.0 und 0.3.1.
- `results/Entropie-Stufe-3.68-2026-11-11.md` und `results/Entropie-Stufe-3.52-2026-11-11.md`: die Entropie-Runden.
- `results/Pixel-Stufe-3.57-2026-11-11.md`: die Pixel-Runden 3.53 bis 3.58, die DMA-Messung 3.56.
- `results/RSX-Kostenmessung-und-3.48-2026-11-11.md` und `results/RSX-Streifenflaeche-3.50-2026-11-11.md`: der RSX.
- `results/YouTube-Clips-auf-der-PS3-2026-11-11.md` und `results/VP9-Sondertest-8-Kachelspalten-2026-11-10.md`.
- `results/VP9-Stand-2026-11-09-Uebergabe.md` und `results/VP9-Stand-2026-11-10-Uebergabe-Claude-Code.md`: die frühen
  Runden 3.10 bis 3.31.
- `ps3/versions/3.62-baustein-0.1.0/README.md`, `ps3/versions/3.63-baustein-rsx/README.md`: der Baustein 0.1 und 0.2.
- `ps3/versions/3.70-vshow/README.md`, `ps3/versions/3.69-rsx-emit/README.md`: Anzeige und eigener RSX-Befehlsschreiber.
- `ps3/versions/3.73-opus-block/README.md`, `ps3/versions/3.75-size-change/README.md`: Ton und Qualitätswechsel.
- `ps3/versions/3.77-speicher/README.md`, `ps3/versions/3.78-auslassen/README.md`: Speicher und Auslassen.
- `ps3/source/tee_vp9.h` und `ps3/source/rsx_mc.c`: was die Statistik misst.
- `results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c`: Schwellen, Setups und Feldmessungen.
- `results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.h`: die SPE-Modi von TEE Vanced.
- `~/Library/Caches/tee-vp9-streams/youtube/yt_elden.ivf`: 1440p-Clips, ebenso die anderen `yt_*.ivf` dort.
- `~/Library/Caches/tee-vp9-streams/youtube/elden-dl/elden_1705.webm`: der 44-s-Download der Elden-Passage.
- `~/Library/Caches/tee-vp9-streams/work-4k/sonder_hard_yt_fw4k.ivf`: 4K-Ausschnitte, ebenso die anderen dort.
- `results/fps-plan-2026-11-25/work-1/bedarf.txt`: Kapazitäten, Belegung und Bedarf (aus `bedarf.py`).
- `results/fps-plan-2026-11-25/work-1/bitrate.txt`: Bitraten aus ffprobe (aus `bitrate.py`).
- `results/fps-plan-2026-11-25/work-1/noise.txt`: Streuung zwischen Wiederholungen (aus `noise.py` und `timings.tsv`).
- `results/fps-plan-2026-11-25/work-1/grenzen.txt` und `results/fps-plan-2026-11-25/work-1/dma.txt`: Schätzungen.

## Messwerte

### Übersicht 1440p60 (Bilder/s, Höchsttempo)

| Clip | Mbit/s Mittel (größte Sekunde) | Bilder / Frames | SPEs 2+4 (3.77) | RSX 2+4 (3.77) | SPEs mit Anzeige (3.70) | RSX mit Anzeige (3.70) | 1+4 SPEs / RSX (3.59 / 3.63) |
|---|---|---|---|---|---|---|---|
| yt_elden | 38.5 (42.2) | 480 / 533 | 52.2 | 59.6 | 50.9 | 58.3 | nicht gemessen, geschätzt etwa 32 |
| yt_blizzard | 13.3 (18.3) | 1105 / 1197 | 62.7 | 78.2 | 61.9 | 73.9 | 55.6 / 55.7 |
| yt_confetti | 12.0 (13.5) | 972 / 1053 | 66.4 | 74.8 | 65.0 | 71.2 | 49.8 / 49.8 |
| yt_costarica | 9.2 (16.3) | 1105 / 1196 | 65.5 | 75.4 | 64.6 | 71.1 | 63.3 / 67.3 |

Im Takt bei 60 Hz, jedes Bild in Reihenfolge gezeigt (3.70), schaffen die drei normalen Clips mit RSX 59.8 bis 59.9
Bildwechsel je Sekunde mit 0 bis 3 späten. Mit SPEs allein gab es 5 / 1 / 10 späte Bildwechsel, bei yt_elden 84
(`ps3/versions/3.70-vshow/README.md:36-41`).

Quellen der Tabelle:
- `results/ps3-161-vp9-20261115-151017.log:29-125` (3.77);
- `results/ps3-161-vp9-20261111-224730-youtube-370show2.log:25-191` (3.70);
- `results/ps3-161-vp9-20261111-120353-modul-3.59.log:30-74` und
  `results/ps3-161-vp9-20261111-131805-modul-rsx-all-3.63.log:53-167` (1 + 4);
- `results/fps-plan-2026-11-25/work-1/bitrate.txt:2-6` (Bitraten).

Die Einzelwerte unten nennen jede Zeile.

### Übersicht 4K (Bilder/s)

| Clip | Ziel | Mbit/s Ausschnitt / ganze Passage / größte Sekunde | Bilder / Frames (Ausschnitt) | SPEs 7/4 | SPEs 6/3 | RSX 6/3 | Takt SPEs 7/4 | Takt RSX 6/3 | Takt RSX 6/3 mit Auslassen |
|---|---|---|---|---|---|---|---|---|---|
| yt_london4k | 4K30 | 18.8 / 18.3 / 24.1 | 191 / 207 | 33.8 | 32.7 | 36.9 | 30.0, kein Bild über 50 ms | 30.0, kein Bild über 50 ms | nichts auszulassen |
| yt_forest4k | 4K30 | 21.3 / 21.8 / 33.2 | 169 / 185 | 25.5 | 24.7 | 28.4 | 26.9, am Ende 1.8 s zurück | 27.9, am Ende 1.2 s zurück | 38 ausgelassen, kein Rückstand, spätestes 137 ms |
| yt_fw4k | 4K30 | 52.0 / 31.7 / 65.9 | 69 / 81 | 14.6 | 13.5 | 13.5 | 20.3, am Ende 9.8 s zurück | 15.9, am Ende 18.3 s zurück | 107 ausgelassen, 8.9 s zurück |
| yt_costa4k | 4K60 | 26.7 / 24.9 / 32.7 | 269 / 291 | 31.3 | 30.3 | 32.4 | 29.9, am Ende 18.6 s zurück | 31.6, am Ende 16.6 s zurück | nichts auszulassen |

Die Takt-Spalten gelten für die ganzen Passagen (601 / 450 / 618 / 1105 Bilder), die anderen für die Ausschnitte. Mit
7 Bildpuffern und RSX (166 MB) hält yt_forest4k im Takt 30.1 Bilder/s ohne Auslassen, mit 85 Bildern über 50 ms
(spätestens 112 ms). Quellen:
`results/ps3-161-vp9-20261115-155704.log:30-165`, `results/ps3-161-vp9-20261115-161120.log:55-200`,
`results/ps3-161-vp9-20261121-020755.log:158-323`, `results/ps3-161-vp9-20261120-235443.log:69-237` und
`results/fps-plan-2026-11-25/work-1/bitrate.txt:7-14`.

### Stufenzeiten je Frame (Höchsttempo 3.77, EFAST je SPE aus 3.68 bzw. 3.76)

| Clip | Entropie ms, 2 SPEs | EFAST, SPE 0 (Feuerwerk: beide): Kacheln ms (Modi / Koeffizienten) | Abgleich ms, ebenso | Pixel ms, SPEs allein | Pixel ms, RSX | PPU ms, RSX | Zeilenmarke ms | Vertex-Ring voll | Pool-Wartefälle |
|---|---|---|---|---|---|---|---|---|---|
| yt_elden | 14.39 | 13.92 (3.67 / 8.67) | 0.19 | 67.18 | 57.33 | 9.30 | 1.5 | 0 % | 0 + 0 |
| yt_blizzard | 7.19 | 6.92 (2.58 / 3.08) | 0.17 | 57.82 | 45.82 | 9.03 | 2.9 | 5 % | 0 + 0 |
| yt_confetti | 8.89 | 8.67 (4.43 / 2.21) | 0.09 | 54.57 | 47.93 | 7.35 | 1.9 | 6 % | 0 + 0 |
| yt_costarica | 5.56 | 5.34 (2.23 / 1.88) | 0.12 | 55.44 | 47.76 | 12.28 | 4.7 | 25 % | 0 + 0 |
| yt_london4k | 16.33 | 15.97 (4.70 / 8.39) | 0.24 | 105.85 | 92.81 | 17.70 | 3.3 | 5 % | 133 + 1 von 207 |
| yt_forest4k | 20.86 | 20.32 (6.92 / 10.01) | 0.32 | 136.99 | 114.90 | 21.96 | 2.4 | 2 % | 142 + 0 von 185 |
| yt_fw4k | 50.89 | 47.67 / 48.12 (10.71 / 30.44) | 3.01 / 2.56 | 209.92 | 202.97 | 19.33 | 1.5 | 0 % | 72 + 11 von 81 |
| yt_costa4k | 14.53 | 14.13 (5.61 / 5.56) | 0.31 | 114.91 | 106.34 | 27.55 | 5.6 | 20 % | 185 + 0 von 291 |

„Vertex-Ring voll“ ist der Anteil der Laufzeit, in dem die PPU auf Platz im Ring wartete, also auf den RSX. Die
Pool-Wartefälle sind `entropy_waits + records_waits` (seit 0.3.1). Quellen: die Zeitläufe wie oben,
`results/ps3-161-vp9-20261111-155828-efast-368b.log:19-37`, `results/ps3-161-vp9-20261115-074232.log:20-38` und
`results/fps-plan-2026-11-25/work-1/bedarf.txt:1-48`.

### Einzelwerte

| Größe | Clip | Wert | Quelle |
|---|---|---|---|
| Bitrate des Clips laut Konsole (Video-Nutzdaten, 480 Bilder) | yt_elden | 38.531 Mbit/s | results/ps3-161-vp9-20261111-141643-youtube-elden-3.65.log:120 |
| Bitrate, größte und kleinste volle Sekunde (ffprobe) | yt_elden | 42.25 und 31.04 Mbit/s | results/fps-plan-2026-11-25/work-1/bitrate.txt:2 |
| Bitrate, größtes 3-s-Fenster (etwa ein Cue-Abschnitt) | yt_elden | 40.56 Mbit/s | results/fps-plan-2026-11-25/work-1/bitrate.txt:2 |
| Elden-Passage im 44-s-Download: 22 Sekunden am Stück mit diesem Wert, davor und danach 5.4 bis 15.9 Mbit/s | yt_elden | 31.0 bis 42.2 Mbit/s | results/fps-plan-2026-11-25/work-1/bitrate.txt:32 |
| Bilder und Frames im Clip (53 versteckte Bezugsbilder) | yt_elden | 480 Bilder, 533 Frames | results/ps3-161-vp9-20261115-151017.log:29 |
| Höchsttempo SPEs 2+4, 3.77 (Baustein 0.3.1) | yt_elden | 52.2 Bilder/s | results/ps3-161-vp9-20261115-151017.log:29 |
| Höchsttempo RSX 2+4, 3.77 | yt_elden | 59.6 Bilder/s | results/ps3-161-vp9-20261115-151017.log:35 |
| Höchsttempo 3.68 bis 3.75 (13 Läufe SPEs allein, 12 mit RSX) | yt_elden | 51.1 bis 51.2 bzw. 58.8 bis 59.1 Bilder/s | results/fps-plan-2026-11-25/work-1/noise.txt:32-39 |
| Entropie je Frame, 2 SPEs, 3.77 | yt_elden | 14.39 ms | results/ps3-161-vp9-20261115-151017.log:29 |
| Pixel je Frame (Summe der 4 SPEs), SPEs allein und mit RSX | yt_elden | 67.18 und 57.33 ms | results/ps3-161-vp9-20261115-151017.log:29, results/ps3-161-vp9-20261115-151017.log:35 |
| PPU je Frame für den RSX (Rechtecke + Ecken und Befehle), Zeilenmarke nach den Befehlen | yt_elden | 6.33 + 2.97 ms, 1514 us | results/ps3-161-vp9-20261115-151017.log:36 |
| Entropie allein (EFAST 3.68), 2 SPEs | yt_elden | 14.350 ms je Frame = 69.7 Frames/s | results/ps3-161-vp9-20261111-155828-efast-368b.log:21 |
| EFAST 3.68 je SPE: Kacheln (Modi, Koeffizienten, Rest; Aufteilung und DMA), Abgleich, Anpassung | yt_elden | 13.924 ms (3.669, 8.668, 0.520; 1.068), 0.193 ms, 0.208 ms | results/ps3-161-vp9-20261111-155828-efast-368b.log:19 |
| Kapazität SPEs allein: Entropie und Pixel, η | yt_elden | 62.6 und 53.6 Bilder/s, η 0.974 | results/fps-plan-2026-11-25/work-1/bedarf.txt:2 |
| Kapazität mit RSX: Entropie, Pixel, PPU, η | yt_elden | 62.6, 62.8, 96.8 Bilder/s, η 0.952 | results/fps-plan-2026-11-25/work-1/bedarf.txt:4 |
| Höchsttempo mit Anzeige (3.70), SPEs allein | yt_elden | 50.9 Bilder/s | results/ps3-161-vp9-20261111-224730-youtube-370show2.log:25 |
| Höchsttempo mit Anzeige (3.70), RSX | yt_elden | 58.3 Bilder/s | results/ps3-161-vp9-20261111-224730-youtube-370show2.log:32 |
| Takt SPEs 2+4, nie ausgelassen (3.79): Tempo, Rückstand am Ende, Bilder über 50 ms zu spät | yt_elden | 52.7 Bilder/s, 1117 ms, 451 | results/ps3-161-vp9-20261121-020755.log:26 |
| Takt SPEs 2+4, ausgelassen vor Uhr + 100 ms (3.79) | yt_elden | 53 ausgelassen, 512 ms Rückstand | results/ps3-161-vp9-20261121-020755.log:51 |
| Takt RSX, nie ausgelassen (3.79) | yt_elden | 60.1 Bilder/s, 84 Bilder über 50 ms, spätestes 110 ms | results/ps3-161-vp9-20261121-020755.log:78 |
| Takt RSX, ausgelassen vor Uhr + 100 ms (3.79) | yt_elden | 19 ausgelassen, 4 Bilder über 50 ms, spätestes 58 ms | results/ps3-161-vp9-20261121-020755.log:113 |
| Takt RSX mit Anzeige, ausgelassen vor Uhr + 100 ms (3.79) | yt_elden | 32 ausgelassen, 11 Bilder über 50 ms, spätestes 65 ms | results/ps3-161-vp9-20261121-020755.log:127 |
| Belegung im Takt, RSX, nie ausgelassen: Entropie- und Pixel-SPEs | yt_elden | 96 % und 96 % | results/fps-plan-2026-11-25/work-1/bedarf.txt:52 |
| Bilder ohne Nachfolger (auslassbar) | yt_elden | 53 von 480 (11 %) | results/Auslassen-2026-11-21.md:28 |
| TEE Vanced am Elden-Kampf, SPEs allein (Feld, TEE Vanceds Log); im Labor an den schwersten 8 s | yt_elden | 53 bis 57 Bilder/s; 51 | ps3/versions/3.75-size-change/README.md:5-6 |
| 1 + 4 SPEs, geschätzt für den Stand 3.77 (nicht gemessen) | yt_elden | etwa 32 Bilder/s | results/fps-plan-2026-11-25/work-1/bedarf.txt:74 |
| Bitrate des Clips laut Konsole (1105 Bilder) | yt_blizzard | 13.318 Mbit/s | results/ps3-161-vp9-20261111-063323-youtube-3.57.log:120 |
| Bitrate, größte volle Sekunde | yt_blizzard | 18.35 Mbit/s | results/fps-plan-2026-11-25/work-1/bitrate.txt:4 |
| Bitrate, größtes 3-s-Fenster | yt_blizzard | 15.53 Mbit/s | results/fps-plan-2026-11-25/work-1/bitrate.txt:4 |
| Höchsttempo SPEs 2+4, 3.77 (1105 Bilder, 1197 Frames) | yt_blizzard | 62.7 Bilder/s | results/ps3-161-vp9-20261115-151017.log:59 |
| Höchsttempo RSX 2+4, 3.77 | yt_blizzard | 78.2 Bilder/s | results/ps3-161-vp9-20261115-151017.log:65 |
| Entropie (2 SPEs), Pixel SPEs allein, Pixel mit RSX | yt_blizzard | 7.19, 57.82, 45.82 ms | results/ps3-161-vp9-20261115-151017.log:59, results/ps3-161-vp9-20261115-151017.log:65 |
| PPU für den RSX, Vertex-Ring voll, Zeilenmarke | yt_blizzard | 4.89 + 4.14 ms, 3516-mal, 2912 us | results/ps3-161-vp9-20261115-151017.log:66 |
| EFAST 3.68 je SPE: Kacheln (Modi, Koeffizienten) | yt_blizzard | 6.923 ms (2.582, 3.084) | results/ps3-161-vp9-20261111-155828-efast-368b.log:25 |
| Höchsttempo mit Anzeige (3.70), SPEs allein und RSX | yt_blizzard | 61.9 und 73.9 Bilder/s | results/ps3-161-vp9-20261111-224730-youtube-370show2.log:78, results/ps3-161-vp9-20261111-224730-youtube-370show2.log:85 |
| Jedes Bild in Reihenfolge bei 60 Hz mit RSX (3.70): Bildwechsel je s, späte | yt_blizzard | 59.9, 0 von 1103 | ps3/versions/3.70-vshow/README.md:37 |
| 1 + 4 SPEs (3.59, Entropie vor 3.67): Tempo, Entropie auf 1 SPE | yt_blizzard | 55.6 Bilder/s, 16.56 ms | results/ps3-161-vp9-20261111-120353-modul-3.59.log:30 |
| 1 + 4 SPEs mit RSX (3.63) | yt_blizzard | 55.7 Bilder/s | results/ps3-161-vp9-20261111-131805-modul-rsx-all-3.63.log:53 |
| Warten der Pixel-SPEs auf den RSX (3.57, beide SPEs eines Bildes) | yt_blizzard | 3.9 ms je Bild | results/Pixel-Stufe-3.57-2026-11-11.md:116 |
| DMA-Listenelemente je Bild im Mac-Modell, vor und nach dem Superblock-Speicher (3.57) | yt_blizzard | 537 000 und 322 000 | results/Pixel-Stufe-3.57-2026-11-11.md:98 |
| Bitrate des Clips laut Konsole (972 Bilder) | yt_confetti | 12.029 Mbit/s | results/ps3-161-vp9-20261111-063323-youtube-3.57.log:4972 |
| Bitrate, größte volle Sekunde | yt_confetti | 13.48 Mbit/s | results/fps-plan-2026-11-25/work-1/bitrate.txt:5 |
| Bitrate, größtes 3-s-Fenster | yt_confetti | 12.55 Mbit/s | results/fps-plan-2026-11-25/work-1/bitrate.txt:5 |
| Höchsttempo SPEs 2+4, 3.77 (972 Bilder, 1053 Frames) | yt_confetti | 66.4 Bilder/s | results/ps3-161-vp9-20261115-151017.log:89 |
| Höchsttempo RSX 2+4, 3.77 | yt_confetti | 74.8 Bilder/s | results/ps3-161-vp9-20261115-151017.log:95 |
| Entropie (2 SPEs), Pixel SPEs allein, Pixel mit RSX | yt_confetti | 8.89, 54.57, 47.93 ms | results/ps3-161-vp9-20261115-151017.log:89, results/ps3-161-vp9-20261115-151017.log:95 |
| PPU für den RSX, Vertex-Ring voll, Zeilenmarke | yt_confetti | 3.94 + 3.41 ms, 3768-mal, 1878 us | results/ps3-161-vp9-20261115-151017.log:96 |
| EFAST 3.68 je SPE: Kacheln (Modi, Koeffizienten) | yt_confetti | 8.671 ms (4.429, 2.212) | results/ps3-161-vp9-20261111-155828-efast-368b.log:31 |
| Höchsttempo mit Anzeige (3.70), SPEs allein und RSX | yt_confetti | 65.0 und 71.2 Bilder/s | results/ps3-161-vp9-20261111-224730-youtube-370show2.log:131, results/ps3-161-vp9-20261111-224730-youtube-370show2.log:138 |
| 1 + 4 SPEs (3.59): Tempo, Entropie auf 1 SPE | yt_confetti | 49.8 Bilder/s, 18.51 ms | results/ps3-161-vp9-20261111-120353-modul-3.59.log:52 |
| 1 + 4 SPEs mit RSX (3.63) | yt_confetti | 49.8 Bilder/s | results/ps3-161-vp9-20261111-131805-modul-rsx-all-3.63.log:110 |
| Anteil der Blöcke mit nur 8×8 | yt_confetti | 47 % | results/YouTube-Clips-auf-der-PS3-2026-11-11.md:19 |
| DMA-Listenelemente je Bild im Mac-Modell, vor und nach dem Superblock-Speicher (3.57) | yt_confetti | 474 000 und 243 000 | results/Pixel-Stufe-3.57-2026-11-11.md:98 |
| Bitrate des Clips laut Konsole (1105 Bilder) | yt_costarica | 9.155 Mbit/s | results/ps3-161-vp9-20261111-063323-youtube-3.57.log:9248 |
| Bitrate, größte volle Sekunde (mit dem Schlüsselbild am Anfang) | yt_costarica | 16.31 Mbit/s | results/fps-plan-2026-11-25/work-1/bitrate.txt:6 |
| Bitrate, größtes 3-s-Fenster | yt_costarica | 13.97 Mbit/s | results/fps-plan-2026-11-25/work-1/bitrate.txt:6 |
| Höchsttempo SPEs 2+4, 3.77 (1105 Bilder, 1196 Frames) | yt_costarica | 65.5 Bilder/s | results/ps3-161-vp9-20261115-151017.log:119 |
| Höchsttempo RSX 2+4, 3.77 | yt_costarica | 75.4 Bilder/s | results/ps3-161-vp9-20261115-151017.log:125 |
| Entropie (2 SPEs), Pixel SPEs allein, Pixel mit RSX | yt_costarica | 5.56, 55.44, 47.76 ms | results/ps3-161-vp9-20261115-151017.log:119, results/ps3-161-vp9-20261115-151017.log:125 |
| PPU für den RSX, Vertex-Ring voll (Wartezeit), Zeilenmarke | yt_costarica | 4.99 + 7.29 ms, 18733-mal (3694.88 ms), 4701 us | results/ps3-161-vp9-20261115-151017.log:126 |
| Warten auf den Vertex-Ring: Anteil der Laufzeit, je RSX-Frame | yt_costarica | 25 %, 3.15 ms | results/fps-plan-2026-11-25/work-1/bedarf.txt:23 |
| EFAST 3.68 je SPE: Kacheln (Modi, Koeffizienten) | yt_costarica | 5.338 ms (2.231, 1.882) | results/ps3-161-vp9-20261111-155828-efast-368b.log:37 |
| Höchsttempo mit Anzeige (3.70), SPEs allein und RSX | yt_costarica | 64.6 und 71.1 Bilder/s | results/ps3-161-vp9-20261111-224730-youtube-370show2.log:184, results/ps3-161-vp9-20261111-224730-youtube-370show2.log:191 |
| 1 + 4 SPEs (3.59): Tempo, Entropie auf 1 SPE | yt_costarica | 63.3 Bilder/s, 11.92 ms | results/ps3-161-vp9-20261111-120353-modul-3.59.log:74 |
| 1 + 4 SPEs mit RSX (3.63) | yt_costarica | 67.3 Bilder/s | results/ps3-161-vp9-20261111-131805-modul-rsx-all-3.63.log:167 |
| Bitrate Ausschnitt, ganze Passage, größte volle Sekunde (ffprobe) | yt_london4k | 18.76, 18.26, 24.05 Mbit/s | results/fps-plan-2026-11-25/work-1/bitrate.txt:7-8 |
| Bitrate, größtes 3-s-Fenster der ganzen Passage | yt_london4k | 20.31 Mbit/s | results/fps-plan-2026-11-25/work-1/bitrate.txt:8 |
| Bitrate laut 4K-Bericht | yt_london4k | 18.3 Mbit/s | results/4K-Erkundung-2026-11-15.md:41 |
| Höchsttempo SPEs 7/4, 3.77 (191 Bilder, 207 Frames) | yt_london4k | 33.8 Bilder/s | results/ps3-161-vp9-20261115-155704.log:161 |
| Höchsttempo SPEs 6/3, 3.77 | yt_london4k | 32.7 Bilder/s | results/ps3-161-vp9-20261115-155704.log:165 |
| Höchsttempo RSX 6/3 mit 2 bzw. 3 Fächern, 3.77 | yt_london4k | 36.9 bzw. 37.0 Bilder/s | results/ps3-161-vp9-20261115-161120.log:200, results/ps3-161-vp9-20261115-161120.log:191 |
| Entropie (2 SPEs), Pixel SPEs 7/4, Pixel mit RSX | yt_london4k | 16.33, 105.85, 92.81 ms | results/ps3-161-vp9-20261115-155704.log:161, results/ps3-161-vp9-20261115-161120.log:200 |
| PPU für den RSX, Zeilenmarke | yt_london4k | 10.45 + 7.25 ms, 3263 us | results/ps3-161-vp9-20261115-161120.log:201 |
| EFAST 3.76 je SPE: Kacheln (Modi, Koeffizienten) | yt_london4k | 15.974 ms (4.699, 8.388) | results/ps3-161-vp9-20261115-074232.log:38 |
| Pool-Wartefälle 7/4; 6/3 mit den Größen von 0.3.0 | yt_london4k | 133 + 1 von 207; 0 + 0 und 32.9 Bilder/s | results/ps3-161-vp9-20261115-155704.log:161, results/ps3-161-vp9-20261115-155704.log:169 |
| Takt SPEs 7/4, ganze Passage (601 Bilder, 3.79) | yt_london4k | 30.0 Bilder/s, 0 über 50 ms, spätestes 26 ms | results/ps3-161-vp9-20261121-020755.log:290 |
| Takt RSX 6/3, ganze Passage (3.79) | yt_london4k | 30.0 Bilder/s, 0 über 50 ms, spätestes 30 ms | results/ps3-161-vp9-20261121-020755.log:323 |
| Mit Anzeige: Bilder auf ihrem Bildwechsel, SPEs allein und RSX | yt_london4k | 599 und 488 von 601 | results/Anzeige-4K-2026-11-21.md:78-79 |
| Pixel im Takt mit RSX, ohne und mit Anzeige | yt_london4k | 87.21 und 94.69 ms | results/ps3-161-vp9-20261121-020755.log:323, results/ps3-161-vp9-20261121-020755.log:339 |
| PPU für den RSX bei laufender Anzeige, Vertex-Ring voll (Wartezeit in 20 s) | yt_london4k | 10.50 + 14.07 ms, 13014-mal (4551.26 ms) | results/ps3-161-vp9-20261121-020755.log:356 |
| 1 + 4 SPEs, geschätzt für den Stand 3.77 (nicht gemessen) | yt_london4k | etwa 29 Bilder/s | results/fps-plan-2026-11-25/work-1/bedarf.txt:78 |
| Bitrate Ausschnitt, ganze Passage, größte volle Sekunde (ffprobe) | yt_forest4k | 21.28, 21.76, 33.22 Mbit/s | results/fps-plan-2026-11-25/work-1/bitrate.txt:9-10 |
| Bitrate, größtes 3-s-Fenster der ganzen Passage | yt_forest4k | 25.05 Mbit/s | results/fps-plan-2026-11-25/work-1/bitrate.txt:10 |
| Höchsttempo SPEs 7/4, 3.77 (169 Bilder, 185 Frames) | yt_forest4k | 25.5 Bilder/s | results/ps3-161-vp9-20261115-155704.log:30 |
| Höchsttempo SPEs 6/3, 3.77 | yt_forest4k | 24.7 Bilder/s | results/ps3-161-vp9-20261115-155704.log:34 |
| Höchsttempo RSX 6/3, 2 Fächer, 3.77 | yt_forest4k | 28.4 Bilder/s | results/ps3-161-vp9-20261115-161120.log:55 |
| Entropie (2 SPEs), Pixel SPEs 7/4, Pixel mit RSX | yt_forest4k | 20.86, 136.99, 114.90 ms | results/ps3-161-vp9-20261115-155704.log:30, results/ps3-161-vp9-20261115-161120.log:55 |
| PPU für den RSX, Zeilenmarke | yt_forest4k | 14.51 + 7.45 ms, 2368 us | results/ps3-161-vp9-20261115-161120.log:56 |
| EFAST 3.76 je SPE: Kacheln (Modi, Koeffizienten), Anpassung | yt_forest4k | 20.318 ms (6.922, 10.009), 0.190 ms | results/ps3-161-vp9-20261115-074232.log:20 |
| Pool-Wartefälle 7/4 | yt_forest4k | 142 + 0 von 185 | results/ps3-161-vp9-20261115-155704.log:30 |
| Takt SPEs 7/4, ganze Passage (450 Bilder), nie ausgelassen (3.79) | yt_forest4k | 26.9 Bilder/s, 1760 ms Rückstand | results/ps3-161-vp9-20261121-020755.log:158 |
| Takt SPEs 7/4, ausgelassen vor Uhr + 100 ms (3.79) | yt_forest4k | 41 ausgelassen, 377 ms Rückstand | results/ps3-161-vp9-20261121-020755.log:183 |
| Takt SPEs 6/3, nie ausgelassen (3.78) | yt_forest4k | 23.5 Bilder/s, 4162 ms Rückstand | results/ps3-161-vp9-20261121-000909.log:171 |
| Takt RSX 6/3, nie ausgelassen (3.79) | yt_forest4k | 27.9 Bilder/s, 1183 ms Rückstand | results/ps3-161-vp9-20261121-020755.log:210 |
| Takt RSX 6/3, ausgelassen vor Uhr + 100 ms (3.79) | yt_forest4k | 38 ausgelassen, 0 ms Rückstand, 59 über 50 ms, spätestes 137 ms | results/ps3-161-vp9-20261121-020755.log:245 |
| Takt RSX 6/3 mit Anzeige, ausgelassen vor Uhr + 100 ms (3.79) | yt_forest4k | 39 ausgelassen, 175 über 50 ms, spätestes 131 ms | results/ps3-161-vp9-20261121-020755.log:259 |
| Takt RSX 7/3 (166 MB), nie ausgelassen (3.78) | yt_forest4k | 30.1 Bilder/s, 0 ms Rückstand, 85 über 50 ms, spätestes 112 ms | results/ps3-161-vp9-20261121-000909.log:209 |
| Belegung der Pixel-SPEs im Takt: SPEs 7/4, RSX 6/3, RSX 7/3 | yt_forest4k | 99 %, 82 %, 92 % | results/fps-plan-2026-11-25/work-1/bedarf.txt:54-55, results/fps-plan-2026-11-25/work-1/bedarf.txt:59 |
| Längeres Warten der Pixel-SPEs auf den RSX, wenn er auch anzeigt | yt_forest4k | plus 5 % | results/Anzeige-4K-2026-11-21.md:92-93 |
| Schlüsselbild bei Bild 240 der Passage | yt_forest4k | 881 KB | results/Anzeige-4K-2026-11-21.md:65 |
| Bilder ohne Nachfolger in der Passage | yt_forest4k | 41 von 450 (9 %) | results/Auslassen-2026-11-21.md:26 |
| 1 + 4 SPEs, geschätzt für den Stand 3.77 (nicht gemessen) | yt_forest4k | etwa 22 Bilder/s | results/fps-plan-2026-11-25/work-1/bedarf.txt:79 |
| Bitrate Ausschnitt (69 Bilder, 2.30 s), ganze Passage (618 Bilder), größte volle Sekunde | yt_fw4k | 51.97, 31.71, 65.91 Mbit/s | results/fps-plan-2026-11-25/work-1/bitrate.txt:11-12 |
| Bitrate, größtes 3-s-Fenster der ganzen Passage | yt_fw4k | 51.83 Mbit/s | results/fps-plan-2026-11-25/work-1/bitrate.txt:12 |
| Bitrate laut 4K-Bericht: Clip „etwa 44“, Cue-Abschnitt 1:04 bis 1:09 | yt_fw4k | 44.6 Mbit/s | results/4K-Erkundung-2026-11-15.md:43, results/4K-Erkundung-2026-11-15.md:48 |
| Höchsttempo SPEs 7/4, 3.77 (69 Bilder, 81 Frames) | yt_fw4k | 14.6 Bilder/s | results/ps3-161-vp9-20261115-155704.log:120 |
| Höchsttempo SPEs 6/3 und 6/3 mit den Records-Größen von 0.3.0, 3.77 | yt_fw4k | 13.5 und 14.3 Bilder/s | results/ps3-161-vp9-20261115-155704.log:124, results/ps3-161-vp9-20261115-155704.log:128 |
| Höchsttempo RSX 6/3, 2 Fächer, 3.77 | yt_fw4k | 13.5 Bilder/s | results/ps3-161-vp9-20261115-161120.log:153 |
| Entropie (2 SPEs), Pixel SPEs 7/4, Pixel mit RSX | yt_fw4k | 50.89, 209.92, 202.97 ms | results/ps3-161-vp9-20261115-155704.log:120, results/ps3-161-vp9-20261115-161120.log:153 |
| EFAST 3.76 je SPE: Kacheln, Koeffizienten, Abgleich | yt_fw4k | 47.671 und 48.119 ms, 30.440 und 30.804 ms, 3.012 und 2.564 ms | results/ps3-161-vp9-20261115-074232.log:32-33 |
| EFAST 3.76, 2 SPEs | yt_fw4k | 51.048 ms je Frame = 19.6 Frames/s | results/ps3-161-vp9-20261115-074232.log:34 |
| Pool-Wartefälle 7/4 | yt_fw4k | 72 + 11 von 81 | results/ps3-161-vp9-20261115-155704.log:120 |
| Kapazität SPEs allein: Entropie und Pixel | yt_fw4k | 16.7 und 16.2 Bilder/s | results/fps-plan-2026-11-25/work-1/bedarf.txt:38 |
| Takt ganze Passage, SPEs, nie ausgelassen (3.78): Tempo, Rückstand, Entropie, Pixel | yt_fw4k | 20.3 Bilder/s, 9827 ms, 31.22 ms, 159.12 ms | results/ps3-161-vp9-20261120-235443.log:122 |
| Takt ganze Passage, SPEs, ausgelassen vor Uhr + 100 ms (3.78) | yt_fw4k | 97 ausgelassen, 8081 ms Rückstand | results/ps3-161-vp9-20261120-235443.log:155 |
| Takt ganze Passage, RSX, nie ausgelassen (3.78) | yt_fw4k | 15.9 Bilder/s, 18259 ms Rückstand | results/ps3-161-vp9-20261120-235443.log:189 |
| Takt ganze Passage, RSX, ausgelassen vor Uhr + 100 ms (3.78) | yt_fw4k | 107 ausgelassen, 8930 ms Rückstand | results/ps3-161-vp9-20261120-235443.log:237 |
| Belegung im Takt (Entropie und Pixel): SPEs; SPEs mit Auslassen; RSX | yt_fw4k | 75 und 95 %; 69 und 80 %; 59 und 70 % | results/fps-plan-2026-11-25/work-1/bedarf.txt:64-66 |
| Bilder ohne Nachfolger in der Passage | yt_fw4k | 109 von 618 (18 %) | results/Auslassen-2026-11-21.md:27 |
| Bitrate Ausschnitt, ganze Passage, größte volle Sekunde | yt_costa4k | 26.66, 24.92, 32.70 Mbit/s | results/fps-plan-2026-11-25/work-1/bitrate.txt:13-14 |
| Bitrate, größtes 3-s-Fenster der ganzen Passage | yt_costa4k | 28.17 Mbit/s | results/fps-plan-2026-11-25/work-1/bitrate.txt:14 |
| Höchsttempo SPEs 7/4 und 6/3, 3.77 (269 Bilder, 291 Frames) | yt_costa4k | 31.3 und 30.3 Bilder/s | results/ps3-161-vp9-20261115-155704.log:71, results/ps3-161-vp9-20261115-155704.log:75 |
| Höchsttempo RSX 6/3, 2 Fächer, 3.77 | yt_costa4k | 32.4 Bilder/s | results/ps3-161-vp9-20261115-161120.log:102 |
| Entropie (2 SPEs), Pixel SPEs 7/4, Pixel mit RSX | yt_costa4k | 14.53, 114.91, 106.34 ms | results/ps3-161-vp9-20261115-155704.log:71, results/ps3-161-vp9-20261115-161120.log:102 |
| PPU für den RSX, Vertex-Ring voll (Wartezeit), Zeilenmarke | yt_costa4k | 14.04 + 13.51 ms, 5934-mal (1649.96 ms), 5580 us | results/ps3-161-vp9-20261115-161120.log:103 |
| PPU für den RSX ohne das Warten auf den Ring | yt_costa4k | 21.82 ms je Frame | results/fps-plan-2026-11-25/work-1/bedarf.txt:47 |
| Takt ganze Passage (1105 Bilder), SPEs und RSX, Rückstand am Ende | yt_costa4k | 29.9 und 31.6 Bilder/s, 18583 und 16558 ms | results/ps3-161-vp9-20261120-235443.log:69, results/ps3-161-vp9-20261120-235443.log:97 |
| Decoder-Speicher bei 4K: SPEs 7/4, SPEs 6/3, RSX 6/3 (0.3.1) | alle | 142, 126, 152 MB | results/4K-Speicher-2026-11-15.md:62-64 |
| Decoder-Speicher bei 4K mit RSX und 7 Bildpuffern | alle | 166 MB | results/Auslassen-2026-11-21.md:73 |
| Speicher, den TEE Vanced für den Decoder frei hat | alle | etwa 166 MB | results/4K-Speicher-2026-11-15.md:66 |
| TEE Vanced: Schwelle herunter und hinauf, 1440p mit SPEs allein | alle | 15 und 12 Mbit/s | results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:63-64 |
| TEE Vanced: Schwelle herunter und hinauf, 1440p mit RSX | alle | 30 und 25 Mbit/s | results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:65-66 |
| TEE Vanced: Schwelle herunter und hinauf, 4K (auch mit RSX) | alle | 16 und 13 Mbit/s | results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:120-121, results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:535 |
| TEE Vanced: 4K-Setups mit SPEs allein (Bilder, Tasks, Eingang in MB) | alle | 8 4 10, 7 4 10, 7 4 6, 6 3 6 | results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:148 |
| TEE Vanced: 4K-Setups mit RSX (erstes nicht gemessen) | alle | 7 Bilder 3 Tasks 156 MB, 6 Bilder 3 Tasks 152 MB | results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:149-155 |
| Feld (TEE Vanced, 4K30, SPEs allein): Film mit 17.6 Mbit/s auf dem Schirm, Decoder | - | 23 von 30 Bildern/s, 29.5 je s | results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:115-117 |
| Feld (TEE Vanced, 1440p60, nach 8 Frames): Kapazität bei Starts, die hielten, und solchen, die nicht hielten | - | 68.5 bis 78.6 und 43.4 bis 53.6 je s | results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:90-91 |
| Feld (TEE Vanced): Anteil der Kapazität, den ein Stream erreicht | - | etwa 0.87 | results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:93 |
| TEE Vanced mit AAC über Sonys cellAdec: SPEs für den Decoder | alle | 1 Entropie + 4 Pixel | results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:1930, results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.h:70-72 |
| Ton auf dem PPU (TEE Opus), Anteil eines PPU-Threads | alle | 2.1 % (28.4 ms je s mit belegtem Nachbar-Thread) | ps3/versions/3.73-opus-block/README.md:17-19 |
| 2 + 3 SPEs (3.59), die drei älteren 1440p-Clips | alle | 35.3 bis 38.0 Bilder/s | results/ps3-161-vp9-20261111-120353-modul-3.59.log:26, results/ps3-161-vp9-20261111-120353-modul-3.59.log:70 |
| Eine Entropie-SPE gegen zwei (3.59, Mittel dreier Clips) | alle | 1.954-fache Zeit | results/fps-plan-2026-11-25/work-1/bedarf.txt:73 |
| 128 DMA-Elemente mehr je Superblock kosten (3.56) | alle | 3.5 bis 7.6 Bilder/s | results/Pixel-Stufe-3.57-2026-11-11.md:76-77 |
| Daraus je zusätzliches DMA-Element (SPEs allein 32 bis 33 ns) | alle | 25 bis 50 ns | results/fps-plan-2026-11-25/work-1/dma.txt:1-3 |
| Füllleistung des RSX bei 1440p | alle | 8 bis 9 Millionen gefilterte Bildpunkte in rund 15 ms | results/RSX-Kostenmessung-und-3.48-2026-11-11.md:74 |
| Anzeige: vom Befehl bis zum Umschalten, mit RSX (Mittel, höchstens) und nur SPEs | alle | 14 und 29 ms; 12 und 14 ms | results/Anzeige-4K-2026-11-21.md:103-104 |
| Anzeige bei 1440p mit RSX (3.70): yt_blizzard, yt_confetti, yt_costarica ohne und mit Anzeige | alle | 76.8 und 73.9, 73.9 und 71.2, 75.1 und 71.1 Bilder/s | ps3/versions/3.70-vshow/README.md:37-39 |
| YouTube-4K-Bitraten im Mittel, itag 313 und 315 | alle | 13 bis 23 und 15 bis 27 Mbit/s | results/4K-Erkundung-2026-11-15.md:30-31 |
| Messrauschen SPEs allein, 3.68 bis 3.75 (je 12 bis 13 Läufe), halbe Spannweite | alle | 0.00 bis 0.16 % | results/fps-plan-2026-11-25/work-1/noise.txt:6, results/fps-plan-2026-11-25/work-1/noise.txt:28 |
| Messrauschen mit RSX, 3.68 bis 3.75 (je 11 bis 12 Läufe) | alle | 0.25 bis 0.96 % | results/fps-plan-2026-11-25/work-1/noise.txt:10, results/fps-plan-2026-11-25/work-1/noise.txt:32 |
| Messrauschen 4K mit RSX, Bauten von 3.77 (6 bis 7 Läufe) | alle | 0.46 bis 1.91 % | results/fps-plan-2026-11-25/work-1/noise.txt:18, results/fps-plan-2026-11-25/work-1/noise.txt:52 |
| EFAST wiederholt mit demselben SPU-Programm (3.68b, 3.69) | yt_elden | 14.350 und 14.350 ms | results/ps3-161-vp9-20261111-155828-efast-368b.log:21, results/ps3-161-vp9-20261111-192853-efast-369self.log:22 |
| Takt dreimal wiederholt, SPEs allein (3.78, 3.78, 3.79) | yt_elden | 52.7, 52.8, 52.7 Bilder/s | results/ps3-161-vp9-20261120-235443.log:19, results/ps3-161-vp9-20261121-000909.log:28, results/ps3-161-vp9-20261121-020755.log:26 |
| Takt dreimal wiederholt, SPEs 7/4 (3.78, 3.78, 3.79) | yt_forest4k | 26.9, 26.9, 26.9 Bilder/s | results/ps3-161-vp9-20261120-235443.log:44, results/ps3-161-vp9-20261121-000909.log:135, results/ps3-161-vp9-20261121-020755.log:158 |
| Entropie-Grenze 1440p60 mit 2 SPEs (geschätzt) | alle | etwa 40.7 Mbit/s | results/fps-plan-2026-11-25/work-1/grenzen.txt:2 |
| Pixel-Grenze 1440p60 mit SPEs allein (geschätzt, je nach Clip) | alle | 15.1 bis 20.4 Mbit/s | results/fps-plan-2026-11-25/work-1/grenzen.txt:3-4 |
| Pixel-Grenze 1440p60 mit RSX (geschätzt, wie yt_elden) | alle | 38.2 Mbit/s | results/fps-plan-2026-11-25/work-1/grenzen.txt:7 |
| Entropie-Grenze 4K30 mit 2 SPEs (geschätzt) | alle | 28.9 bis 29.5 Mbit/s | results/fps-plan-2026-11-25/work-1/grenzen.txt:5-6 |

## Bedarf

Die Zeilen mit „SPEs“ entsprechen TEE Vanced heute ohne RSX. Der RSX-Teil ist dort ein Schalter (`vp9-rsx=`) und
standardmäßig aus (`results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.h:109-113`, eine statische
Variable mit 0 in `results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:166`). Die Zeilen
mit „1+4“ entsprechen TEE Vanced mit AAC-Ton über Sonys cellAdec
(`results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.h:69-72`).

| Clip | Ziel | heute fps | Engpass | nötiger Faktor | Quelle |
|---|---|---|---|---|---|
| yt_elden | 1440p60 | 52.2 (SPEs 2+4, 3.77) | pixel | 1.15: Pixel 67.18 auf höchstens 58.4 ms; Entropie 14.39 reicht bis 15.0 ms | results/fps-plan-2026-11-25/work-1/bedarf.txt:3, results/ps3-161-vp9-20261115-151017.log:29 |
| yt_elden | 1440p60 | 59.6 (RSX 2+4, 3.77) | entropie+pixel | 1.01: die kleinste Kapazität muss von 62.6 auf 63.0 Bilder/s; Entropie (62.6) und Pixel samt RSX (62.8) liegen gleichauf | results/fps-plan-2026-11-25/work-1/bedarf.txt:4-6, results/ps3-161-vp9-20261115-151017.log:35 |
| yt_elden | 1440p60 | etwa 32 (1+4, geschätzt, nicht gemessen) | entropie | etwa 1.87: eine Entropie-SPE etwa 28.1 ms, erlaubt 15.0 ms | results/fps-plan-2026-11-25/work-1/bedarf.txt:74, results/fps-plan-2026-11-25/work-1/bedarf.txt:3 |
| yt_blizzard | 1440p60 | 62.7 (SPEs 2+4) | pixel | 0.96, erfüllt, Reserve +5 % | results/fps-plan-2026-11-25/work-1/bedarf.txt:9, results/ps3-161-vp9-20261115-151017.log:59 |
| yt_blizzard | 1440p60 | 78.2 (RSX 2+4) | pixel+rsx | 0.77, erfüllt | results/fps-plan-2026-11-25/work-1/bedarf.txt:12 |
| yt_blizzard | 1440p60 | 55.6 (1+4, 3.59) | entropie | 1.08 mit der Entropie von 3.59 (16.56 auf 15.4 ms); geschätzt heute 0.96 | results/fps-plan-2026-11-25/work-1/bedarf.txt:70, results/fps-plan-2026-11-25/work-1/bedarf.txt:75 |
| yt_confetti | 1440p60 | 66.4 (SPEs 2+4) | pixel | 0.90, erfüllt, Reserve +11 % | results/fps-plan-2026-11-25/work-1/bedarf.txt:15, results/ps3-161-vp9-20261115-151017.log:89 |
| yt_confetti | 1440p60 | 74.8 (RSX 2+4) | pixel+rsx | 0.80, erfüllt | results/fps-plan-2026-11-25/work-1/bedarf.txt:18 |
| yt_confetti | 1440p60 | 49.8 (1+4, 3.59) | entropie | 1.20 mit der Entropie von 3.59 (18.51 auf 15.4 ms); geschätzt heute 1.13 | results/fps-plan-2026-11-25/work-1/bedarf.txt:71, results/fps-plan-2026-11-25/work-1/bedarf.txt:76 |
| yt_costarica | 1440p60 | 65.5 (SPEs 2+4) | pixel | 0.92, erfüllt, Reserve +9 % | results/fps-plan-2026-11-25/work-1/bedarf.txt:21, results/ps3-161-vp9-20261115-151017.log:119 |
| yt_costarica | 1440p60 | 75.4 (RSX 2+4) | rsx | 0.80, erfüllt; der Vertex-Ring ist 25 % der Laufzeit voll | results/fps-plan-2026-11-25/work-1/bedarf.txt:22-24 |
| yt_costarica | 1440p60 | 63.3 (1+4, 3.59) | pixel | 0.95, erfüllt | results/fps-plan-2026-11-25/work-1/bedarf.txt:72 |
| yt_london4k | 4K30 | 33.8 (SPEs 7/4, 3.77) | pixel | 0.89, erfüllt, Reserve +13 % (Pixel 105.85, erlaubt 119.3 ms) | results/fps-plan-2026-11-25/work-1/bedarf.txt:27, results/ps3-161-vp9-20261115-155704.log:161 |
| yt_london4k | 4K30 | 36.9 (RSX 6/3) | pixel | 0.81, erfüllt; mit Anzeige ist jedes fünfte Bild einen Bildwechsel zu spät | results/fps-plan-2026-11-25/work-1/bedarf.txt:30, results/Anzeige-4K-2026-11-21.md:79 |
| yt_london4k | 4K30 | etwa 29 (1+4, geschätzt) | entropie | etwa 1.04: eine Entropie-SPE etwa 31.9 ms, erlaubt 30.8 ms | results/fps-plan-2026-11-25/work-1/bedarf.txt:78, results/fps-plan-2026-11-25/work-1/bedarf.txt:27 |
| yt_forest4k | 4K30 | 25.5 (SPEs 7/4) | pixel | 1.18: Pixel 136.99 auf höchstens 116.4 ms; Entropie 20.86 reicht bis 30.5 ms | results/fps-plan-2026-11-25/work-1/bedarf.txt:33, results/ps3-161-vp9-20261115-155704.log:30 |
| yt_forest4k | 4K30 | 28.4 (RSX 6/3, 152 MB) | pixel+speicher | 1.06: Pixel samt RSX 114.90 auf höchstens 108.8 ms, oder 7 statt 6 Bildpuffer (im Takt 30.1, aber 166 MB) | results/fps-plan-2026-11-25/work-1/bedarf.txt:36, results/ps3-161-vp9-20261121-000909.log:209, results/4K-Speicher-2026-11-15.md:64, results/Auslassen-2026-11-21.md:73 |
| yt_fw4k | 4K30 | 14.6 (SPEs 7/4) | entropie+pixel+speicher | 2.05: Entropie 50.89 auf 25.5 bis 28.4 ms und Pixel 209.92 auf 102.2 bis 113.6 ms, beide | results/fps-plan-2026-11-25/work-1/bedarf.txt:38-39, results/ps3-161-vp9-20261115-155704.log:120 |
| yt_fw4k | 4K30 | 13.5 (RSX 6/3) | entropie+pixel | 2.22: Entropie 50.90 auf höchstens 28.4 ms, Pixel 202.97 auf 91.6 ms | results/fps-plan-2026-11-25/work-1/bedarf.txt:40-42 |
| yt_costa4k | 4K60 | 31.3 (SPEs 7/4) | pixel | 1.92: Pixel 114.91 auf höchstens 59.9 ms; Entropie 14.53 reicht knapp bis 15.4 ms | results/fps-plan-2026-11-25/work-1/bedarf.txt:45, results/ps3-161-vp9-20261115-155704.log:71 |
| yt_costa4k | 4K60 | 32.4 (RSX 6/3) | rsx+ppu+pixel | 1.85: PPU 27.55 auf 15.4 ms (ohne Ring-Warten 21.82 ms), Pixel 106.34 auf 59.5 ms | results/fps-plan-2026-11-25/work-1/bedarf.txt:46-48 |

### So ist der Bedarf gerechnet, und wie sicher er ist

- **Grundlage** ist je Clip der neueste Zeitlauf ohne Takt (3.77). Bei 1440p hat 0.3.2 nur das Auslassen dazu gebracht,
  das in Zeitläufen nichts ändert. Die Stufenzeiten und Kapazitäten stehen in
  `results/fps-plan-2026-11-25/work-1/bedarf.txt:1-48`.
- **Stufen überlappen:** Die Entropie-SPEs lesen bis zu drei Bilder voraus („3 frames ahead“,
  `results/ps3-161-vp9-20261115-151017.log:10`). Die vier Pixel-SPEs rechnen zugleich zwei Bilder, je zwei SPEs ein
  Bild (`results/VP9-Stand-2026-11-10-Uebergabe-Claude-Code.md:19-20`). Deshalb zählt die kleinste Kapazität, nicht die
  Summe der Zeiten.
  - Gemessen kommen 95.6 bis 98.3 % der kleinsten Kapazität heraus, wenn eine Stufe allein begrenzt (SPEs allein).
  - Mit RSX bei 4K und 6/3 sind es 89 bis 97 %. Bei 6 Bildpuffern und 3 Tasks fehlt dort Tiefe in der Pipeline.
  - Beim Feuerwerk sind es 90 % (SPEs) bzw. 81 % (RSX). Dort begrenzen zwei Stufen zugleich. 72 + 11 Wartefälle auf
    Platz in den Pools bei 81 Frames zeigen, dass die Stufen aufeinander warten.
- **TEE Vanceds Faustregel passt dazu:** „Ein Stream erreicht etwa 0.87 seiner Kapazität“
  (`results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:89-93`). TEE Vanced rechnet die Kapazität
  je Frame und vergleicht sie mit Bildern. Teilt man durch r (1.08 bis 1.11) und nimmt η (0.97 bis 0.98) dazu, kommt
  0.88 bis 0.91 heraus.
- **Faktoren unter 1** heißen: Das Ziel ist im Höchsttempo erreicht.
  - Mit Anzeige kostet es bei 1440p und RSX 2.7 bis 4.0 Bilder/s (yt_elden 0.5), mit SPEs allein 0.3 bis 0.7 Bilder/s
    (`ps3/versions/3.70-vshow/README.md:36-39`).
  - Im Feld kommen Ton, Netz und die Oberfläche von TEE Vanced dazu. Das ist nicht gemessen.
- **Ein Faktor je Stufe gilt nur, solange diese Stufe allein begrenzt.**
  - Wird die Pixel-Stufe bei yt_elden 1.15-mal schneller, steht die Entropie bei 62.6 Bilder/s Kapazität, also nur
    4 % über 60.
  - Mit RSX liegen beide schon so nah, dass jede weitere Verbesserung beide Stufen braucht.
- **Die 1+4-Schätzungen** nehmen an, dass eine Entropie-SPE das 1.954-fache von zweien braucht (3.59, drei Clips,
  1.944 bis 1.971). Sie gelten für die Entropie von 3.77, die nie mit 1+4 lief. Ihre Unsicherheit schätze ich auf etwa
  ±5 %.

## Engpässe

- **1440p60, SPEs allein, ist überall pixelgebunden.**
  - Die Pixel-SPEs sind im Takt zu 98 % belegt (yt_elden, `results/fps-plan-2026-11-25/work-1/bedarf.txt:51`), die
    Entropie-SPEs zu 84 %.
  - Für 60 Bilder/s dürfen die vier Pixel-SPEs zusammen höchstens 58.4 ms je Frame brauchen (r 1.110) bzw. 60.4 ms
    (r 1.083). Heute sind es 54.57 bis 57.82 ms bei den normalen Clips und 67.18 ms bei yt_elden.
  - Die Pixel-Zeit wächst nur schwach mit der Bitrate. Viermal so viele Bits (9.2 auf 38.5 Mbit/s) kosten 21 % mehr
    (55.44 auf 67.18 ms), und yt_confetti braucht mit 12.0 Mbit/s weniger (54.57 ms) als yt_costarica mit 9.2.
- **1440p60 mit RSX, yt_elden: zwei Stufen gleichauf.**
  - Entropie 14.39 ms (Kapazität 62.6 Bilder/s, im Takt zu 96 % belegt) und Pixel-SPEs samt RSX-Warten 57.33 ms
    (Kapazität 62.8, zu 96 % belegt).
  - Die Verspätungen im Takt (84 Bilder über 50 ms, bis 110 ms) kommen von Spitzen, nicht vom Mittel. Der Clip hat
    Pakete bis 574.8 KB und Sekunden bis 42.25 Mbit/s (`results/fps-plan-2026-11-25/work-1/bitrate.txt:2`).
  - Die großen versteckten Bezugsbilder halten die Kette auf (`results/Entropie-Stufe-3.68-2026-11-11.md:142-144`).
- **Der RSX ist nahe an seiner Füllgrenze.**
  - Bei yt_costarica wartet die PPU 25 % der Laufzeit auf Platz im Vertex-Ring, bei yt_costa4k 20 %, bei yt_blizzard
    und yt_confetti 5 bis 6 % (`results/fps-plan-2026-11-25/work-1/bedarf.txt:11`, `:17`, `:23`, `:47`).
  - Gemessen schafft der RSX etwa 8 bis 9 Millionen gefilterte Bildpunkte in 15 ms, und Blöcke mit Bewegung in beide
    Richtungen kosten ihn das Doppelte (`results/RSX-Kostenmessung-und-3.48-2026-11-11.md:72-76`).
  - Mit RSX warten die Pixel-SPEs vor allem auf seine Zeilen (3.9 ms je Bild bei yt_blizzard, 3.57,
    `results/Pixel-Stufe-3.57-2026-11-11.md:108-118`).
- **4K30, SPEs allein: pixelgebunden.**
  - yt_london4k hat 13 % Reserve (Pixel 105.85 ms, erlaubt 119.3 ms).
  - yt_forest4k braucht den Faktor 1.18 (136.99 ms auf 116.4 ms). Die Entropie hat dort viel Luft (20.86 ms, erlaubt
    30.5 ms; im Takt zu 62 % belegt).
  - 6/3 statt 7/4 kostet 3 % im Höchsttempo und im Player 13 % (yt_forest4k 23.5 statt 26.9 Bilder/s,
    `results/Auslassen-2026-11-21.md:100-102`).
- **4K30 mit RSX: zusätzlich der Speicher.**
  - Bei 6/3 (152 MB) sind die Pixel-SPEs im Takt nur zu 82 % belegt, die Entropie zu 64 %. Keine Stufe ist voll, die
    Pipeline ist zu kurz.
  - Mit 7/3 (166 MB) sind die Pixel-SPEs zu 92 % belegt, und yt_forest4k hält 30.1 Bilder/s.
  - 166 MB sind aber der ganze Rahmen von TEE Vanced. Dessen erstes RSX-Setup mit 7 Bildpuffern und kleineren Pools
    (156 MB) ist nicht gemessen.
- **Mit RSX: die PPU.**
  - Bei 4K30 braucht die PPU 17.70 bis 21.96 ms je Frame für Rechtecke und Befehle. Bei 30 Bildern/s belegt das 58 bis
    72 % eines PPU-Threads, das Warten auf den Ring eingeschlossen (`results/fps-plan-2026-11-25/work-1/bedarf.txt:29`,
    `:35`, `:41`).
  - Mit laufender Anzeige sind es bei yt_london4k 24.57 ms, also 80 % eines PPU-Threads, und die PPU wartet 4.6 von
    20 s auf den Vertex-Ring (`results/fps-plan-2026-11-25/work-1/bedarf.txt:84`).
  - Bei 1440p60 belegt die RSX-Arbeit 48 bis 80 % eines PPU-Threads (`results/fps-plan-2026-11-25/work-1/bedarf.txt:17`,
    `:23`). Ton, Netz und Oberfläche von TEE Vanced kommen dazu.
  - Bei 4K60 (yt_costa4k) begrenzen PPU und RSX: Erlaubt wären 15.4 ms, die eigene Arbeit der PPU ohne Warten beträgt
    schon 21.82 ms.
- **yt_fw4k: Entropie und Pixel zugleich, beide 1.8- bis 2.05-mal zu langsam.**
  - Kapazität Entropie 16.7, Pixel 16.2 Bilder/s (SPEs allein). Nach der kleinsten Kapazität ist das knapp die
    Pixel-Stufe, mit RSX (Pixel 16.8) knapp die Entropie. Frühere Berichte nannten nur die Entropie, weil sie die
    Pixel-Kapazität ohne die versteckten Frames rechneten.
  - Die Koeffizienten machen 30.4 von 47.7 ms Kachelzeit aus, der Abgleich zwischen den beiden Entropie-SPEs 2.6 bis
    3.0 ms.
  - Über die ganze Passage (31.7 Mbit/s) sind die Pixel-SPEs zu 95 % belegt, die Entropie zu 75 %. Auch dort fehlt der
    Faktor 1.48 (20.3 Bilder/s).
  - Auslassen hilft wenig: Die übrigen Bilder sind die schweren (172.73 statt 159.12 ms Pixel je Frame).
  - Mit RSX bei 6/3 ist es langsamer als mit SPEs allein bei 7/4 (15.9 gegen 20.3 Bilder/s im Takt). Pixel 70 % und
    Entropie 59 % belegt: auch hier zu wenig Pipeline.
  - Die Pools kosten 6 % (14.3 statt 13.5 Bilder/s mit den Größen von 0.3.0, `results/4K-Speicher-2026-11-15.md:93-95`).
- **1+4 (TEE Vanced mit AAC über Sonys cellAdec): die Entropie auf einer SPE.**
  - Gemessen 55.6 / 49.8 / 63.3 Bilder/s (3.59). Bei yt_blizzard und yt_confetti passte das genau zur Kapazität einer
    Entropie-SPE (16.56 und 18.51 ms).
  - yt_elden wäre heute etwa bei 32, yt_london4k bei 29, yt_forest4k bei 22 Bilder/s (geschätzt). 4K30 hält mit 1+4
    also nicht einmal bei London.
- **Feld gegen Labor bei 4K.**
  - TEE Vanced hielt 4K30 mit SPEs allein schon bei 17.6 Mbit/s nicht (23 von 30 Bildern/s auf dem Schirm, der Decoder
    29.5 je s, `results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:115-117`).
  - Im Labor hält yt_london4k (18.8 Mbit/s im Ausschnitt) im Takt 30.0 ohne Verspätung.
  - Was den Unterschied macht (Inhalt, Setup, Opus auf dem PPU, Netz, Oberfläche, Anzeige mit RSX), ist nicht
    gemessen.

### Bitratengrenzen heute

| Bereich | hält (gemessen) | hält nicht (gemessen) | Schätzung der Grenze | TEE Vanced schaltet herunter / hinauf |
|---|---|---|---|---|
| 1440p60, SPEs allein | bis 13.3 Mbit/s (yt_blizzard, Reserve +5 %) | 38.5 Mbit/s (yt_elden, 52.2) | 15 bis 20 Mbit/s je nach Inhalt (Pixel) | 15 / 12 Mbit/s |
| 1440p60, RSX | bis 13.3 Mbit/s mit Reserve +25 bis +30 % | 38.5 Mbit/s knapp nicht (59.6; im Takt 60.1, aber 84 Bilder über 50 ms) | 38 Mbit/s (Pixel samt RSX), 41 Mbit/s (Entropie) | 30 / 25 Mbit/s |
| 4K30, SPEs allein | 18.8 Mbit/s (yt_london4k, Reserve +13 %) | 21.3 Mbit/s (yt_forest4k, 25.5); im Feld 17.6 Mbit/s | zwischen 18.8 und 21.3 Mbit/s, stark vom Inhalt abhängig | 16 / 13 Mbit/s |
| 4K30, RSX 6/3 | 18.8 Mbit/s (36.9) | 21.3 Mbit/s (28.4; mit Auslassen hält die Uhr, mit 7 Bildpuffern auch) | knapp unter 21.3 Mbit/s bei Inhalt wie yt_forest4k | 16 / 13 Mbit/s (die SPE-Schwellen) |
| 4K30, Entropie allein betrachtet | 21.3 Mbit/s (yt_forest4k, 20.86 ms von erlaubten 30.5) | 31.7 Mbit/s (Feuerwerk-Passage, 31.22 ms, erlaubt 28.3) | etwa 29 Mbit/s | – |

Die Schätzungen in Spalte 4 sind Geraden durch zwei Messpunkte (`results/fps-plan-2026-11-25/work-1/grenzen.txt:1-7`).
Bei 1440p und bei 4K liegen dafür nur je vier Clips vor.

- **Der Inhalt wiegt mehr als die Bitrate:** yt_forest4k hat bei 21.3 Mbit/s mehr Pixelarbeit als yt_costa4k bei
  26.7 Mbit/s. yt_costa4k ist 4K60-Inhalt mit 411 kbit je Frame, so viel wie ein 4K30-Strom mit etwa 13 Mbit/s
  (`results/fps-plan-2026-11-25/work-1/bitrate.txt:27`). Seine 31.3 Bilder/s sagen deshalb nichts über 4K30 bei
  26.7 Mbit/s.
- **TEE Vanced schaltet nach dem dichtesten Cue-Abschnitt der nächsten 10 s**
  (`results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:516-526`). Das größte 3-s-Fenster von
  yt_blizzard (15.5 Mbit/s) liegt schon über der SPE-Schwelle von 15. Je nach Lage der Abschnitte ginge TEE Vanced dort
  also auf 1080p, obwohl der Clip mit SPEs allein 62.7 Bilder/s schafft. Das ist nicht nachgeprüft, die Cues des ganzen
  Videos liegen hier nicht vor.
- **TEE Vanceds Schwellen passen zu den Messungen.** Die RSX-Schwelle für 1440p (30) lässt etwa 8 Mbit/s Luft für
  Anzeige und Spitzen.

### Messrauschen

- **Höchsttempo SPEs allein:** Über 12 bis 13 Läufe von 3.68 bis 3.75 (gleiche SPU-Programme) beträgt die halbe
  Spannweite 0.00 bis 0.16 % (`results/fps-plan-2026-11-25/work-1/noise.txt:6`, `:14`, `:28`, `:36`).
- **Höchsttempo mit RSX:** 0.25 bis 0.96 %, bei yt_confetti 72.5 bis 73.9 Bilder/s. Das ist die Steuerung des
  RSX-Anteils. Mit Anzeige sind es bis 1.49 %.
- **4K mit RSX (Bauten von 3.77):** 0.46 bis 0.75 %, bei yt_london4k 1.91 %
  (`results/fps-plan-2026-11-25/work-1/noise.txt:18`, `:40`, `:46`, `:52`). Einer der London-Läufe gab dem RSX nur
  179 von 207 Frames (`results/ps3-161-vp9-20261115-145410.log:191`).
- **EFAST** ist mit demselben Programm auf 0.04 % gleich. **Takt-Läufe** wiederholen sich auf ±0.1 Bilder/s.
- **Folgerung:** Unterschiede unter etwa 0.5 % bei SPEs allein bzw. 2 % mit RSX sind kein Gewinn. Für eine Maßnahme mit
  RSX braucht es mindestens drei Läufe.

## Schon versucht

| Runde | Was | gemessener Effekt | Quelle |
|---|---|---|---|
| 3.12 bis 3.24 | kleine Entropie- und Pixel-Schritte an den eigenen harten Clips (Bitleser, Zähler ohne Prüfung, Loopfilter-Fence, Naht, Hybrid-Leser) | je 0.1 bis 4.7 %, zusammen beim harten 1440p60-Clip 20.723 auf 19.727 s für 15 s Inhalt | results/VP9-Stand-2026-11-09-Uebergabe.md:220-242, results/VP9-Stand-2026-11-09-Uebergabe.md:44 |
| 3.14, 3.17, 3.25, 3.27 | gepackte Koeffizienten-Wahrscheinlichkeiten, allgemeiner Maskenleser, CUR_MV zeilenweise, Kachelvergabe von beiden Enden | verworfen: 0.2 bis 0.5 % langsamer, Tokens +7.6 %, kein Gewinn | results/VP9-Stand-2026-11-09-Uebergabe.md:222, results/VP9-Stand-2026-11-09-Uebergabe.md:233, results/VP9-Stand-2026-11-09-Uebergabe.md:243-245 |
| 3.26 | dynamische Kachelvergabe (LPT) | Entropie −5 %, Ungleichgewicht 2.98 auf 1.10 ms | results/VP9-Stand-2026-11-09-Uebergabe.md:244 |
| 3.28 | Entropie auf dem PPU als dritter Arbeiter | ein PPU-Thread etwa 0.71 SPU, zwei zusammen 0.91; Puffer passten bei 1440p60 nicht | results/VP9-Stand-2026-11-10-Uebergabe-Claude-Code.md:67 |
| 3.30, 3.31 | Koeffizienten-Endsuche, gemeinsame U/V-Planung | 0.194 bis 1.048 % bzw. 0.181 bis 0.303 % weniger Zeit | results/VP9-Stand-2026-11-10-Uebergabe-Claude-Code.md:37, results/VP9-3.31-Abschluss-2026-11-10.md:11-13 |
| 3.38 Sondertest | 8 statt 4 Kachelspalten mit 2 Entropie-SPEs | 1.3 % schneller; erst ein dritter Entropie-Arbeiter hätte Nutzen | results/VP9-Sondertest-8-Kachelspalten-2026-11-10.md:13-16 |
| 3.44 | gepackte Vorhersagefläche (ein Transfer je Superblock) | SPEs −5 ms je Bild, aber der RSX doppelt so langsam: yt_confetti 40.2 statt 50.0 | results/YouTube-Clips-auf-der-PS3-2026-11-11.md:66-69 |
| 3.45 | Zurückschreiben einer Zeile samt Rand als ein Stück | SPEs allein +5 bis 7 Bilder/s | results/YouTube-Clips-auf-der-PS3-2026-11-11.md:51-55 |
| 3.47 | Doppelvorhersage auf dem RSX | bitgenau, aber langsamer: yt_blizzard 65.0 auf 52.3 | results/RSX-Kostenmessung-und-3.48-2026-11-11.md:43-47 |
| 3.48 | kürzeres Filterprogramm W3T; W3 und W3K | W3T 12 % schneller je Bildpunkt (yt_costarica 64.5 auf 66.6); W3 und W3K nicht bitgenau | results/RSX-Kostenmessung-und-3.48-2026-11-11.md:98-108 |
| 3.50 | Vorhersagefläche in Zellen von 192 × 32; RSX wartet nicht mehr auf sich selbst | +3 bis +6 Bilder/s (71.3 / 65.8 / 71.8); das Warten allein 0.4 bis 1.6 | results/RSX-Streifenflaeche-3.50-2026-11-11.md:12-21, results/RSX-Streifenflaeche-3.50-2026-11-11.md:97-103 |
| 3.52 | gemessene Sprungwahrscheinlichkeiten im Parser, Bäume ausgeschrieben | Entropie −9.3 % (harte Clips); YouTube unverändert, weil pixelgebunden | results/Entropie-Stufe-3.52-2026-11-11.md:5-7, results/Entropie-Stufe-3.52-2026-11-11.md:20-23 |
| 3.52, verworfen | `-mhint-max-nops=8`, `-O3`, mehr Kerne für 4 Kachelspalten | 0.6 % langsamer; passt nicht in den Speicher; höchstens 4 bis 5 % | results/Entropie-Stufe-3.52-2026-11-11.md:77-81 |
| 3.53 | Sprungwahrscheinlichkeiten auch in der Pixel-SPU | YouTube −0.1 bis −0.4 % SPE-Zeit | results/Pixel-Stufe-3.57-2026-11-11.md:40-43 |
| 3.54 | ruhigere Steuerung des RSX-Anteils | 0 bis 2 Wechsel je Lauf, +2 Bilder/s bei zwei Clips | results/Pixel-Stufe-3.57-2026-11-11.md:47-53 |
| 3.55 | Referenzdaten früher anfordern (an RSX-Blöcken vorbei) | 2.1 ms weniger Warten, aber nur 1.0 ms schneller | results/Pixel-Stufe-3.57-2026-11-11.md:55-63 |
| 3.56 | Messung: doppelte Transfers | 128 Elemente mehr je Superblock kosten 3.5 bis 7.6 Bilder/s: MFC-gebunden | results/Pixel-Stufe-3.57-2026-11-11.md:65-77 |
| 3.57 | Superblock-Speicher (fertige Superblöcke als ein Stück) | 40 bis 50 % weniger DMA-Elemente; mit RSX 72.8 / 66.0 / 72.9 auf 77.6 / 73.0 / 74.7, SPEs allein 60.2 / 63.5 / 62.8 auf 62.4 / 65.7 / 65.0 | results/Pixel-Stufe-3.57-2026-11-11.md:5-7, results/Pixel-Stufe-3.57-2026-11-11.md:29-31 |
| 3.58 | Ton auf dem PPU neben dem Decoder | Bildtempo unverändert, kein Tonstück über 6.2 ms zu spät | results/Pixel-Stufe-3.57-2026-11-11.md:154-155 |
| 3.62, 3.63 (0.1.0, 0.2.0-dev) | Baustein; 2 + 3 und 1 + 4 SPEs | 2 + 3: 35 bis 38; 1 + 4: 50 bis 63, mit RSX 49.8 bis 67.3 | ps3/versions/3.62-baustein-0.1.0/README.md:8-10, ps3/versions/3.63-baustein-rsx/README.md:7-10 |
| 3.67, 3.68 | Koeffizienten-Leser neu (Vorausschau, leerer Zwischenspeicher, zwei Leser) | Entropie −6 bis −16 %; yt_elden mit RSX 53.3 auf 58.8, ohne RSX unverändert 51.2 | results/Entropie-Stufe-3.68-2026-11-11.md:12-17, results/Entropie-Stufe-3.68-2026-11-11.md:30-35 |
| 3.68, verworfen | 4 Nachlade-Bytes über die 16-Byte-Grenze; Sprunghinweis am ersten Vergleich | 2.9 KB Programm mehr; kein Effekt | results/Entropie-Stufe-3.68-2026-11-11.md:119-124 |
| 3.69 (0.2.0) | eigener Schreiber für die RSX-Befehle | Tempo gleich (59.0 / 77.0 / 73.2 / 75.2) | ps3/versions/3.69-rsx-emit/README.md:29-32 |
| 3.70 | Anzeige und Vorhersage teilen sich den RSX | geht; mit RSX 58.8 / 76.8 / 73.9 / 75.1 auf 58.3 / 73.9 / 71.2 / 71.1, mit SPEs allein 51.2 / 62.5 / 65.7 / 65.0 auf 50.9 / 61.9 / 65.0 / 64.6 | ps3/versions/3.70-vshow/README.md:34-39 |
| 3.72, 3.75 (0.2.1, 0.2.2) | Weiterlaufen ohne RSX, Größenwechsel ohne Flush | Tempo unverändert | ps3/versions/3.75-size-change/README.md:28-30 |
| 3.76 (0.3.0) | 4K | London 33.5, Costa Rica 30.9, Wald 25.2, Feuerwerk 14.4; RSX +6 bis 11 % | results/4K-Erkundung-2026-11-15.md:14-18 |
| 3.77 (0.3.1) | Records in Pools, 2 RSX-Fächer bei 4K, Records nur einmal kopiert | 4K 126 / 142 / 152 MB statt 149 / 172 / 188; Feuerwerk 13.5 statt 14.3; RSX bei 4K +7 bis 15 %; 1440p etwas schneller (yt_elden 52.2 statt 51.2) | results/4K-Speicher-2026-11-15.md:8-12, results/4K-Speicher-2026-11-15.md:88-91, results/4K-Speicher-2026-11-15.md:107-110 |
| 3.78 (0.3.2) | Bilder ohne Nachfolger auslassen | yt_forest4k mit RSX 6/3 hält die Uhr (38 ausgelassen); yt_elden mit RSX spätestens 58 statt 107 ms; hilft nicht beim Feuerwerk, bei 4K60 und beim Wald ohne RSX | results/Auslassen-2026-11-21.md:8-15, results/Auslassen-2026-11-21.md:72-80 |
| 3.79 | 4K-Anzeige während der Vorhersage | bitgenau; späte Abschnitte doppelt so lang; mit RSX jedes fünfte Bild einen Bildwechsel zu spät | results/Anzeige-4K-2026-11-21.md:8-17 |
| TEE Vanced 3.0 bis 3.1.1 | Qualitätswechsel nach Cue-Bitrate, Startprobe, Auslassen mit + 100 ms | Schwellen 15 / 12, 30 / 25, 16 / 13 Mbit/s; Startprobe nach der Kapazität | results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:63-66, results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:120-121, results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:88-96 |

Noch nie gemessen, obwohl schon genannt:
- 1 + 4 nach 3.68;
- das 4K-Setup 8/4 mit SPEs allein und 7/3 mit RSX und kleinen Pools (beide in TEE Vanced eingetragen);
- Bildwechsel mit Vorlauf und drei Bildschirmpuffern (`cellGcmSetFlipImmediate`);
- die Sony-SDK-Übersetzung von 0.3.x auf der Konsole;
- Blöcke für den RSX nach Aufwand wählen;
- ein dritter Entropie-Arbeiter für die 8 Kachelspalten. Der kostet eine Pixel-SPE, weil höchstens 6 SPEs gehen (K2).

## Offene Fragen

Vorschläge für Konsolenläufe, die nur der Fahrer macht:

1. **1 + 4 mit dem heutigen Stand** (3.79, Baustein 0.3.2), Zeitlauf und Takt für alle vier 1440p-Clips und
   yt_london4k. Heute gibt es nur Messungen von 3.59 und 3.63, vor der Entropie-Arbeit. Die Schätzung sagt yt_elden etwa
   32 und yt_london4k etwa 29 Bilder/s voraus. Das ist TEE Vanceds Modus mit AAC-Ton.
2. **4K mit RSX und 7 Bildpuffern in 156 MB** (TEE Vanceds erstes RSX-Setup: 7/3, Eingang 3 MB, Pools 6 + 12 MB),
   im Takt mit Anzeige auf yt_forest4k. Dazu das SPE-Setup 8/4 mit 10 MB Eingang (159 MB). Ist die Pipeline-Tiefe der
   Hebel, den die Belegung von 82 % zeigt?
3. **Zeitläufe ohne Takt mit Anzeige bei 4K.** Es gibt nur Takt-Läufe. Damit wäre der Abstand der Anzeige zur Kapazität
   bekannt, so wie bei 1440p in 3.70.
4. **Die Lücke zwischen Feld und Labor bei 4K30:** derselbe Takt-Lauf mit Opus-Dekodierung auf dem PPU, eingestreuten
   Netz-Pausen und der Anzeige; oder Entropie- und Pixel-ms aus TEE Vanceds dbg.txt an der Norway-Stelle.
5. **Feuerwerk über die ganze Passage ohne Takt**, mit den Pool-Wartefällen im Log. Warum ist RSX 6/3 im Takt langsamer
   als SPEs allein 7/4 (15.9 gegen 20.3), obwohl die Pixel-SPEs nur zu 70 % belegt sind?
6. **Wiederholungen bei 4K mit RSX:** Je Einstellung gibt es nur ein bis zwei Läufe des Endstands. Drei Läufe je
   Einstellung würden die Streuung von bis zu ±1.9 % absichern.
7. **yt_elden mit RSX, Anzeige und Auslassen, dazu Ton auf dem PPU:** Wie viele Bilder kommen dann über 50 ms zu spät?
   Ohne Ton sind es 11, spätestens 65 ms.
8. **DMA-Elemente je Frame für die 4K-Clips und yt_elden im Mac-Modell.** Das kann Blatt 1.1.3 ohne Konsole liefern. Die
   „70 ns je Element“ aus der Orientierung habe ich in keinem Bericht gefunden. Aus 3.56 folgen 25 bis 50 ns.
