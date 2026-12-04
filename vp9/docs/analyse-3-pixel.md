# fps-plan, Blatt 1.1.3: die Pixel-Seite (25.11.2026)

Analyse der Pixel-SPEs für 1440p60 und 4K30. Grundlage:

- **Konsolen-Logs:** die Zeitläufe mit Zählern je Bild (Test-App 3.56, 3.57 und 3.65) und die Baustein-Läufe 0.3.0 / 0.3.1.
- **Mac-Modell:** eine Zählkopie des Mac-Modells der Pixel-SPU in `results/fps-plan-2026-11-25/work-3/`. Sie lief über
  alle acht kanonischen Clips, alle Bilder gleich ffmpeg.
- **Code:** `ps3/spu_pixel/source/` und die Linker-Map der Pixel-SPU.

Alle ms-Werte sind SPE-Zeit je Bild, beide Bildhälften zusammen, wenn nicht anders gesagt.

## Kurzfassung

- **Zeit je Bild heute:**
  - 1440p60 mit SPEs allein: 54,8–67,7 ms (yt_elden 67,7), mit RSX 46,3–57,1 ms;
  - 4K (0.3.1) mit SPEs allein: yt_london4k 105,9 ms, yt_forest4k 137,0 ms, yt_fw4k 209,9 ms; mit RSX 92,9 bzw. 116,5 ms.
- **Was die Ziele verlangen** (bei der gemessenen Auslastung von 90–97 %):
  - yt_elden 60 Bilder/s: höchstens 57,7 ms, also −15 % mit SPEs allein; mit RSX −2 %, aber ohne die Anzeige gerechnet;
  - yt_forest4k 30 Bilder/s: −15 % mit SPEs allein, −6 % mit RSX;
  - yt_london4k hält 30 schon;
  - yt_fw4k bräuchte −51 % und hängt ohnehin an der Entropie.
- **Wohin die Zeit geht** (1440p, SPEs allein, 3.65):
  - MC-Rechnung 19,9–21,3 ms (31–39 %);
  - Loopfilter 13,9–18,2 ms, davon Filterrechnung 11,3–15,3;
  - Transform-Schleife 3,8–12,0 ms;
  - Verwaltung in Pass 1: 4,3–7,9 ms;
  - Warten der Bildhälften aufeinander 1,5–7,8 ms, auf Referenzzeilen 1,0–3,5 ms;
  - Warten auf DMA und Superblock-Ende zusammen nur 1,7–3,3 ms (mit und ohne RSX).
- **Der Befund aus 3.57 (MFC-gebunden; im Code steht „etwa 80 ns je Element“, `ps3/spu_pixel/source/main.c:889-890`) gilt so nicht mehr:**
  - Vor dem Zwischenspeicher kostete ein zusätzliches Element 16–44 ns SPE-Zeit (3.56).
  - Seit 3.57 sind es 7,4–8,5 ns (SPEs allein) und 8,8–15,8 ns (RSX). Gemessen ist das mit dem Zwischenspeicher an und aus im selben Build (3.65).
  - Die Pixel-SPEs sind heute überwiegend rechengebunden, obwohl es je Bild 496.000–668.000 Elemente sind (4K: 843.000–1,3 Mio.), zu 54–73 % MC-Fenster.
- **Die stärksten Hebel** (Takte gerechnet bei 3,2 GHz):
  - **M3.1, der MC-Kernel:** 5,6 Takte je Filterausgabe plus 468 je Vorhersage, die Befehlsgrenze liegt bei etwa 2,4. Gewinn −4 bis −8,5 ms je 1440p-Bild mit SPEs allein.
  - **M3.2, die festen Loopfilter-Kosten:** etwa 16.000–19.000 Takte je Superblock für das Aufstellen der Kantenlisten.
  - **M3.3, die Verwaltung in Pass 1:** etwa 930 Takte je Referenzfenster.
  - **M3.8, Fenster je Superblock:** halb so viele Fenster und 25–39 % weniger Elemente (Mac-Zählung), −1 bis −4 ms je Bild.
- **Alle Maßnahmen zusammen** (M3.1–M3.7, Bereiche addiert, nicht gemessen; M3.8 käme dazu, überlappt aber mit M3.3):
  - yt_elden mit SPEs allein −9 bis −17 ms, also 59,4–62,6 statt 51,2 Bilder/s; die obere Zahl ist die Entropie-Grenze;
  - yt_forest4k mit RSX −12 bis −23 ms, also 31,5–35 statt 28,3 Bilder/s;
  - die unteren Enden verfehlen die Ziele knapp. M3.1 muss liefern.

## Quellen

- Pixel-SPU: `ps3/spu_pixel/source/main.c`, `ps3/spu_pixel/source/simd_mc.h`, `ps3/spu_pixel/source/simd_lpf.h`,
  `ps3/spu_pixel/source/simd_itx.h`, `ps3/spu_pixel/source/simd_ipred.h`, Auftrag `ps3/source/vp9_pix_job.h`
- Verteilung und Hälften: `ps3/source/tee_vp9.c:983-1121`; RSX-Weg: `common/vp9_rsxmc.h:1-48`, `ps3/source/rsx_mc.c`
- Konsolen-Zähler je Bild: `results/ps3-161-vp9-20261111-141643-youtube-elden-3.65.log` (alle vier 1440p-Clips, je
  vier Läufe), `results/ps3-161-vp9-20261111-063323-youtube-3.57.log` (Selbsttest, LF-Bench)
- Messschalter 3.56: `results/ps3-161-vp9-20261111-055232-diag-plain-3.56.log`,
  `results/ps3-161-vp9-20261111-060525-diag-DIAG_OUT2-3.56.log`, `results/ps3-161-vp9-20261111-061844-diag-DIAG_LF2-3.56.log`
- Baustein-Zeiten: `results/ps3-161-vp9-20261115-075032.log` (1440p, 0.3.0), `results/ps3-161-vp9-20261115-155704.log`
  (4K SPEs allein, 0.3.1), `results/ps3-161-vp9-20261115-161120.log` (4K mit RSX, 0.3.1)
- Berichte: `results/Pixel-Stufe-3.57-2026-11-11.md`, `results/4K-Erkundung-2026-11-15.md`,
  `results/RSX-Kostenmessung-und-3.48-2026-11-11.md`, `results/RSX-Streifenflaeche-3.50-2026-11-11.md`,
  `results/Anzeige-4K-2026-11-21.md`, `results/VP9-3.39d-Diagnose-Vorladen-2026-11-10.md`,
  `results/VP9-Stand-2026-11-09-Uebergabe.md`, `results/VP9-3.35-Abstand-ungleich-2026-11-10.md`
- Lokaler Speicher: `ps3/spu_pixel/build/tee-vp9-spu-pixel.elf.map`, `results/ps3-161-vp9-20261112-125450-standard-375.log:10159`
- Eigene Auswertung (Arbeitsordner, alles reproduzierbar):
  - Zählkopie des Mac-Modells: `results/fps-plan-2026-11-25/work-3/sim/main_count.c`,
    `results/fps-plan-2026-11-25/work-3/sim/sim_count.c`, gebaut mit `results/fps-plan-2026-11-25/work-3/sim/build.sh`;
  - Ergebnisse: `results/fps-plan-2026-11-25/work-3/out/counts_spu.txt`, `results/fps-plan-2026-11-25/work-3/out/counts_rsx.txt`,
    `results/fps-plan-2026-11-25/work-3/out/counts_nostore.txt`;
  - Log-Auswertung: `results/fps-plan-2026-11-25/work-3/parse_pix.py`, dazu `results/fps-plan-2026-11-25/work-3/out/pix_3.65.txt`
    und `results/fps-plan-2026-11-25/work-3/out/pix_3.56.txt`;
  - Kosten-Fits und Modell: `results/fps-plan-2026-11-25/work-3/out/fits.txt`, `results/fps-plan-2026-11-25/work-3/out/element_cost.txt`;
  - Gewinne, Zeitbudget und Speicher: `results/fps-plan-2026-11-25/work-3/out/gains.txt`, `results/fps-plan-2026-11-25/work-3/out/targets.txt`,
    `results/fps-plan-2026-11-25/work-3/out/ls_code.txt`, `results/fps-plan-2026-11-25/work-3/out/sb_windows.txt`.

## Messwerte

| Größe | Clip | Wert | Quelle |
|---|---|---|---|
| Pixel-SPE-Zeit je Bild, SPEs allein, Baustein 0.3.0 | yt_elden | 67,70 ms | results/ps3-161-vp9-20261115-075032.log:29 |
| Pixel-SPE-Zeit je Bild, mit RSX, 0.3.0 | yt_elden | 57,10 ms | results/ps3-161-vp9-20261115-075032.log:35 |
| Pixel-SPE-Zeit je Bild, SPEs allein, 0.3.0 | yt_blizzard | 57,83 ms | results/ps3-161-vp9-20261115-075032.log:59 |
| Pixel-SPE-Zeit je Bild, SPEs allein, 0.3.0 | yt_confetti | 54,83 ms | results/ps3-161-vp9-20261115-075032.log:89 |
| Pixel-SPE-Zeit je Bild, SPEs allein, 0.3.0 | yt_costarica | 55,69 ms | results/ps3-161-vp9-20261115-075032.log:119 |
| Pixel-SPE-Zeit je Bild, SPEs allein, 0.3.1 (4 Tasks, 7 Bilder) | yt_forest4k | 136,99 ms | results/ps3-161-vp9-20261115-155704.log:30 |
| Pixel-SPE-Zeit je Bild, SPEs allein, 0.3.1 | yt_london4k | 105,85 ms | results/ps3-161-vp9-20261115-155704.log:161 |
| Pixel-SPE-Zeit je Bild, SPEs allein, 0.3.1 | yt_fw4k | 209,92 ms | results/ps3-161-vp9-20261115-155704.log:120 |
| Pixel-SPE-Zeit je Bild, mit RSX, 0.3.1 (3 Tasks, 6 Bilder) | yt_forest4k | 116,54 ms | results/ps3-161-vp9-20261115-161120.log:46 |
| Pixel-SPE-Zeit je Bild, mit RSX, 0.3.1 | yt_london4k | 92,92 ms | results/ps3-161-vp9-20261115-161120.log:191 |
| Zeitbudget für 30 Bilder/s bei 95,6 % Auslastung | yt_forest4k | 116,4 ms | results/fps-plan-2026-11-25/work-3/out/targets.txt:3 |
| Zeitbudget für 60 Bilder/s bei 96,2 % Auslastung | yt_elden | 57,7 ms | results/fps-plan-2026-11-25/work-3/out/targets.txt:1 |
| MC-Rechnung (inter) je Bild, SPEs allein, 3.65 | yt_elden | 21,10 ms | results/ps3-161-vp9-20261111-141643-youtube-elden-3.65.log:787 |
| Loopfilter (Pass 2) je Bild, SPEs allein, 3.65 | yt_elden | 18,22 ms | results/ps3-161-vp9-20261111-141643-youtube-elden-3.65.log:787 |
| Warten der Bildhälften aufeinander, SPEs allein, 3.65 | yt_elden | 3,86 ms | results/ps3-161-vp9-20261111-141643-youtube-elden-3.65.log:786 |
| Transform-Schleife (ptxl) je Bild, SPEs allein | yt_elden | 12,00 ms | results/fps-plan-2026-11-25/work-3/out/pix_3.65.txt:6 |
| Loopfilter-Rechnung (lf) je Bild, davon 2,23 ms Transponieren | yt_elden | 15,31 ms | results/fps-plan-2026-11-25/work-3/out/pix_3.65.txt:6 |
| MC-Rechnung je Bild, SPEs allein | yt_confetti | 21,26 ms | results/fps-plan-2026-11-25/work-3/out/pix_3.65.txt:38 |
| Verwaltung Pass 1 (Rest) je Bild, SPEs allein | yt_confetti | 7,91 ms | results/fps-plan-2026-11-25/work-3/out/pix_3.65.txt:39 |
| Warten der Bildhälften, SPEs allein | yt_costarica | 7,83 ms | results/fps-plan-2026-11-25/work-3/out/pix_3.65.txt:54 |
| Warten auf RSX-Zeilen (wrsx), RSX + Zwischenspeicher | yt_costarica | 11,24 ms | results/fps-plan-2026-11-25/work-3/out/pix_3.65.txt:50 |
| DMA-Listenelemente je Bild, SPEs allein (Mac-Modell, SPU-Geometrie) | yt_elden | 638.015 Elemente | results/fps-plan-2026-11-25/work-3/out/counts_spu.txt:2 |
| davon MC-Fenster (71 %) | yt_elden | 455.488 Elemente | results/fps-plan-2026-11-25/work-3/out/counts_spu.txt:2 |
| DMA-Listenelemente je Bild, SPEs allein | yt_forest4k | 1.296.894 Elemente | results/fps-plan-2026-11-25/work-3/out/counts_spu.txt:32 |
| DMA-Listenelemente je Bild, RSX nimmt alle Blöcke mit einer Referenz | yt_elden | 398.700 Elemente | results/fps-plan-2026-11-25/work-3/out/counts_rsx.txt:2 |
| Loopfilter-Elemente je Superblock (Holen + Schreiben) | yt_elden | 181 Elemente | results/fps-plan-2026-11-25/work-3/out/counts_spu.txt:2 |
| SPE-Zeit je zusätzlichem Element, 3.56 ohne Zwischenspeicher, SPEs allein | yt_blizzard | 29,6 ns | results/fps-plan-2026-11-25/work-3/out/element_cost.txt:3 |
| SPE-Zeit je Element, Zwischenspeicher aus minus an (3.65), SPEs allein | yt_elden | 7,4 ns | results/fps-plan-2026-11-25/work-3/out/element_cost.txt:15 |
| SPE-Zeit je Element, Zwischenspeicher aus minus an (3.65), mit RSX | yt_confetti | 15,8 ns | results/fps-plan-2026-11-25/work-3/out/element_cost.txt:20 |
| MC-Kosten je Filterausgabe (Fit, 4 Clips), dazu 468 je Vorhersage | alle | 5,62 Zyklen | results/fps-plan-2026-11-25/work-3/out/fits.txt:1 |
| MC-Selbsttest 1440 Fälle, SIMD (53,2-mal schneller als C) | - | 3,26 ms | results/ps3-161-vp9-20261111-063323-youtube-3.57.log:109 |
| LF-Lauf (16 Spuren): ohne Filter / filter4 / filter8 / filter16 | - | 305/471/491/684 Zyklen | results/ps3-161-vp9-20261111-063323-youtube-3.57.log:110 |
| LF feste Kosten je Superblock außer Läufen und Transponieren (Fit) | alle | 18.177 Zyklen | results/fps-plan-2026-11-25/work-3/out/fits.txt:6 |
| Fensterplanung je Referenzfenster (3.39d) | - | 390 Zyklen | results/VP9-3.39d-Diagnose-Vorladen-2026-11-10.md:13 |
| Programmtext der Pixel-SPU (0x24be0) | - | 150.496 Byte | ps3/spu_pixel/build/tee-vp9-spu-pixel.elf.map:296 |
| Code nur für Selbsttest und C-Rückfallwege | - | 51.912 Byte | results/fps-plan-2026-11-25/work-3/out/ls_code.txt:7 |
| freier lokaler Speicher über dem tiefsten Stack | - | 2.624 Byte | results/ps3-161-vp9-20261112-125450-standard-375.log:10159 |
| MC-Fenster je Bild, je Block / je Superblock zusammengelegt (Mac-Modell) | yt_elden | 23.513 / 10.426 Fenster | results/fps-plan-2026-11-25/work-3/out/sb_windows.txt:1 |
| Kachelspalten (tile_cols_log2 3) | yt_elden | 8 Spalten | results/fps-plan-2026-11-25/work-3/out/headers_yt_elden.txt:10 |
| längeres Warten auf RSX-Zeilen, wenn die RSX auch anzeigt | yt_london4k | +9 % | results/Anzeige-4K-2026-11-21.md:92 |

## Engpässe

- **MC-Rechnung, SPEs allein:**
  - 1440p 19,9–21,3 ms je Bild, das sind 31–39 % der Pixel-Zeit (`results/fps-plan-2026-11-25/work-3/out/pix_3.65.txt:6`, `:22`, `:38`, `:54`).
  - 4K im Modell 24,9–42,9 ms (`results/fps-plan-2026-11-25/work-3/out/fits.txt:37-40`).
  - Die Kernel brauchen 5,62 Takte je Filterausgabe und 468 Takte je Vorhersage. Die Befehlszahl erlaubt etwa 2,4 Takte (siehe M3.1).
- **Loopfilter:**
  - 1440p 13,9–18,2 ms (Pass 2), davon 11,3–15,3 ms Rechnung; 4K im Modell 31,9–51,5 ms. Bei 4K ist er im Modell der größte Posten, außer bei yt_fw4k.
  - Feste Kosten: etwa 16.400–19.400 Takte je Superblock zusätzlich zu den Läufen selbst (`results/fps-plan-2026-11-25/work-3/out/fits.txt:11-14`).
  - Das entspricht 4,3–5,2 ms je 1440p-Bild für das Aufstellen der Kantenlisten.
- **Transform-Schleife:** 3,8–12,0 ms (1440p). Bei yt_elden sind das 18 %: 12.024 volle Transformationen, 103.884 Koeffizienten und 28.862 durchlaufene Transformblöcke je Bild. Im 4K-Modell 12–25 ms, bei yt_fw4k mit 178.298 Intra-Vorhersagen je Bild 85 ms (`results/fps-plan-2026-11-25/work-3/out/fits.txt:27-30`).
- **Verwaltung in Pass 1:** 4,3–7,9 ms, gleichmäßig etwa 930 Takte je Referenzfenster. Davon sind etwa 390 die Fensterplanung (3.39d).
- **Warten:**
  - an der Naht 1,5–7,8 ms;
  - auf Referenzzeilen anderer Bilder 1,0–3,5 ms;
  - mit RSX zusätzlich auf deren Zeilen 3,7–11,2 ms; die RSX ist an ihrer Füllgrenze.
- **DMA:** Echte DMA-Wartezeit ist klein, 1,7–3,3 ms je Bild für Fenster, Ein/Aus und Superblock-Ende. Eingesparte Elemente bringen heute 0,7–1,6 ms je 100.000 Elemente.
- **Lokaler Speicher:** voll. 150.496 Byte Code und 98.736 Byte Daten, 2.624 Byte Reserve. Jeder Umbau, der Code oder Puffer braucht, muss erst Platz schaffen (M3.7).

### So arbeitet die Pixel-SPU heute (Code)

- **Verteilung:**
  - Jedes Bild wird an einer Kachelspalten-Grenze in zwei Aufträge geteilt (`ps3/source/tee_vp9.c:983-990`, `:1106-1121`). Die Naht teilt die Record-Bytes möglichst gleich.
  - YouTube-1440p hat 8 Kachelspalten, 4K ebenfalls 8.
  - Die 4 Pixel-SPEs nehmen Aufträge in Dekodier-Reihenfolge, so laufen zwei Bilder gleichzeitig. Bis zu 5 Tasks (4K: 4, mit RSX 3) sind in der Pixel-Stufe.
  - Ein späteres Bild wartet über Fortschrittswörter auf die Zeilen seiner Referenzen (`ps3/spu_pixel/source/main.c:1510-1559`).
- **Pass 1, Superblock für Superblock in Record-Reihenfolge** (`main.c:2005-2084`):
  - MC: je Block, Referenz und Ebene eine DMA-Liste mit einem Element je Bildzeile (`main.c:1371-1461`, `list_rows` `main.c:109-131`).
  - Es sind h + 7 Zeilen mit vertikalem Subpixel-Anteil, sonst h.
  - Die Fenster des nächsten Blocks kommen, während der aktuelle rechnet, in die andere Hälfte einer 2 × 16-KB-Arena (`main.c:1637-1709`).
  - Danach folgen Intra-Vorhersage und inverse Transformationen je Transformblock (`main.c:1859-1943`).
  - Am Superblock-Ende geht der ganze Puffer (8448 Byte) als ein Stück in den Zwischenspeicher (`main.c:930-931`). Die Maske des Loopfilters geht in den Hauptspeicher (1 Element).
  - Die Zeile darüber holen 3 Elemente (`main.c:549-562`).
  - Die Records kommen als Ring aus 4 × 2 KB (`main.c:161-202`).
- **Pass 2, eine Superblock-Zeile dahinter** (`main.c:2287-2325`):
  - Fenster: Zeilen −8..63 × Spalten −16..63, doppelt gepuffert.
  - Holen: 24 Elemente für die 8 Zeilen darüber aus dem Bild, 3 Stücke aus dem Zwischenspeicher und 1 Maske (`main.c:2117-2162`).
  - Schreiben: 152 Elemente, eine Zeile je Element (`main.c:2168-2187`).
- **Pass 3:** Ränder der Referenzbilder in Listen zu 16 Zeilen (`main.c:2339-2402`), 0,6–0,9 ms je Bild.

### Zeit je Bild nach Teilen (Konsole 3.65, ms, beide Hälften)

| Teil | yt_elden SPEs | yt_blizzard SPEs | yt_confetti SPEs | yt_costarica SPEs | yt_elden RSX | yt_costarica RSX |
|---|---:|---:|---:|---:|---:|---:|
| MC-Rechnung (inter) | 21,10 | 19,87 | 21,26 | 20,21 | 10,20 | 6,06 |
| Transform-Schleife (Intra, Residuum, Durchlauf) | 12,00 | 6,35 | 3,76 | 3,76 | 12,08 | 3,79 |
| Verwaltung Pass 1 (Rest, mit 0,3–0,6 DMA-Warten) | 6,85 | 4,70 | 7,91 | 4,34 | 6,04 | 3,27 |
| Warten auf Referenzzeilen / Referenzfenster | 3,52 / 0,63 | 2,55 / 0,99 | 0,98 / 0,83 | 2,91 / 1,21 | 1,36 / 0,71 | 0,14 / 1,20 |
| RSX: Warten auf Zeilen / Holen und Kopieren | – | – | – | – | 3,87 / 0,72 | 11,24 / 0,76 |
| Superblock-Ende mit Masken, Records-Warten | 0,28 | 0,75 | 0,75 | 0,88 | 0,38 | 0,95 |
| Loopfilter-Rechnung (mit Transponieren) | 15,31 | 12,39 | 14,54 | 11,26 | 15,31 | 11,27 |
| Loopfilter: Listen, Kopien, DMA-Warten | 2,91 | 2,68 | 2,71 | 2,63 | 3,10 | 2,79 |
| Ränder (Pass 3) | 0,56 | 0,61 | 0,64 | 0,62 | 0,65 | 0,71 |
| Warten der Hälften aufeinander | 3,86 | 7,42 | 1,47 | 7,83 | 3,56 | 5,03 |
| **Summe** | **67,03** | **58,32** | **54,85** | **55,66** | **57,98** | **47,21** |

Quelle: `results/fps-plan-2026-11-25/work-3/out/pix_3.65.txt` (Läufe d2 und d1). Die Summen stimmen mit dem Baustein
0.3.0 auf 1,5 % überein, zum Beispiel yt_elden 67,03 gegen 67,70 ms.

**4K im Modell** (`results/fps-plan-2026-11-25/work-3/out/fits.txt:32-40`):

- **Wie gerechnet:** Kosten je Einheit aus dem 1440p-Fit, mal die Mac-Zählung der 4K-Clips.
- **Rechnung, Verwaltung und Ränder** (MC + LF + TX + Verwaltung + Ränder, je Bild):
  - yt_london4k: 24,9 + 31,9 + 25,0 + 6,4 + 1,4 ms;
  - yt_forest4k: 28,4 + 39,8 + 19,4 + 15,1 + 1,4 ms.
- **Der Rest** zur gemessenen Zeit sind 16–42 ms (14–24 %). Das ist Warten oder Modellfehler; eine 4K-Zeitaufteilung von der Konsole fehlt.

### DMA-Listenelemente je Bild (Mac-Modell, SPU-Geometrie)

| Clip | Superblöcke | SPEs allein | je Superblock | MC-Fenster | Loopfilter | RSX nimmt alle Blöcke mit einer Referenz |
|---|---:|---:|---:|---:|---:|---:|
| yt_elden | 920 | 638.015 | 693 | 455.488 (71 %) | 166.624 | 398.700 |
| yt_blizzard | 920 | 512.029 | 557 | 330.818 (65 %) | 153.957 | 326.750 |
| yt_confetti | 920 | 668.415 | 727 | 487.186 (73 %) | 153.965 | 241.634 |
| yt_costarica | 920 | 496.382 | 540 | 315.826 (64 %) | 150.463 | 289.954 |
| yt_london4k | 2040 | 843.445 | 413 | 455.022 (54 %) | 327.708 | 517.138 |
| yt_forest4k | 2040 | 1.296.894 | 636 | 901.054 (69 %) | 368.672 | 828.526 |
| yt_fw4k | 2040 | 898.581 | 440 | 502.200 (56 %) | 368.672 | 639.268 |

Quelle: `results/fps-plan-2026-11-25/work-3/out/counts_spu.txt` und `results/fps-plan-2026-11-25/work-3/out/counts_rsx.txt`.

**Wie gezählt wurde:**

- **MC-Fenster:** Gezählt sind die Zeilen, wie die SPU sie holt; h + 7 nur mit vertikalem Subpixel-Anteil.
- **Das Mac-Modell selbst** holt immer volle Fenster, weil es mit libvpx' C faltet. Es zählt deshalb 6–22 % mehr Fenster-Elemente.
- **Die Zahlen von 3.57** waren RSX-Läufe des Modells. Die Zählung passt zu ihnen: yt_confetti 243.000 dort, 241.634 hier.

**Was die Zahlen zeigen:**

- **Feste Elemente je Superblock:** im Pass 1 1 + 3 + 1 (Zwischenspeicher, Zeile darüber, Maske), im Pass 2 24 + 3 + 1 + 152 (Zeilen darüber, Zwischenspeicher, Maske, Zurückschreiben).
- **MC-Fenster:** Sie sind mit 16–22 Zeilen je Fenster der größte Posten. Mit der RSX bleiben nur die Blöcke mit zwei Referenzen: yt_elden 1.641, yt_forest4k 3.756 je Bild.
- **Ein Element kostet die SPE heute 7,4–15,8 ns** (`results/fps-plan-2026-11-25/work-3/out/element_cost.txt:15-22`). Die 455.488 MC-Elemente von yt_elden stehen also für etwa 3,4–3,9 ms (SPEs allein). Das ist eine Obergrenze dessen, was weniger Elemente dort bringen können.

### Was sich mit der RSX ändert

- **Was die RSX übernimmt:**
  - Sie zeichnet die Blöcke mit einer Referenz in Zellen zu 192 × 32 Byte je Superblock.
  - Die SPU holt eine Zelle mit 32 Elementen (`main.c:662-690`) und kopiert sie in den Superblock-Puffer (`main.c:695-779`).
  - Vorher wartet die SPU auf die Zeilenmarke der RSX (`main.c:635-658`).
- **Was auf der SPU bleibt:**
  - Blöcke mit zwei Referenzen, die die RSX in dieser Form nie zeichnet (`common/vp9_rsxmc.h:40-46`);
  - die Blockgrößen, die die Steuerung der SPU lässt (Stufen 0–3, `ps3/source/tee_vp9.c:160-161`);
  - der ganze Loopfilter, alle Transformationen, die Intra-Vorhersage und die Verwaltung.
- **Bei yt_elden mit RSX** sind das noch 10,2 ms MC, 15,3 ms LF-Rechnung und 12,1 ms Transform-Schleife. Dazu kommen 3,9 ms Warten auf die RSX.
- **Mehr Arbeit an die RSX lohnt nicht:**
  - Sie ist an ihrer Füllgrenze (`results/RSX-Kostenmessung-und-3.48-2026-11-11.md:72-76`).
  - Zwei Referenzen auf der RSX waren bitgenau, aber langsamer (`results/RSX-Kostenmessung-und-3.48-2026-11-11.md:43-50`).
  - In TEE Vanced zeigt sie zusätzlich das Bild an. Die Pixel-SPEs warten dann 4–9 % länger auf ihre Zeilen (`results/Anzeige-4K-2026-11-21.md:91-93`, K5).
- **Was schnellere SPUs dort bewirken:** Die Steuerung gibt dann von selbst weniger an die RSX. Das entlastet sie für die Anzeige.

### Lokaler Speicher (256 KB)

- **Belegung** (`results/fps-plan-2026-11-25/work-3/out/ls_code.txt:1-8`):
  - Code 150.496 Byte, Daten 98.736 Byte, bis 252.976 Byte belegt.
  - Für den Stack bleiben 9.168 Byte; davon sind nach dem tiefsten Stack noch 2.624 Byte frei.
- **Die großen Puffer:**
  - Fenster-Arena 32 KB; sie dient MC-Fenstern, LF-Fenstern, Rändern und den RSX-Vorhersagen am Ende.
  - Superblock-Puffer 16,5 KB;
  - Records-Ring 8 KB;
  - MC-Zwischenzeilen 8,8 KB;
  - Modus-Infos 4 KB, Ausgabelisten 4 KB, LF-Schwellen 3,3 KB, Fensterlisten 3 KB, Transform-Puffer 6 KB.
- **Code, den der Produktivbetrieb nicht braucht:** 51.912 Byte gehören nur zum Selbsttest und zu den C-Rückfallwegen (PIXJ_C_*). Teile des Selbsttests in `main` kommen noch dazu.

## Maßnahmen

| Nr | Maßnahme | Ziel | Gewinn | Aufwand | Risiko | Beleg | Quelle |
|---|---|---|---|---|---|---|---|
| M3.1 | MC-Kernel neu planen: Akkumulator-Ketten verschränken, Schleifen ausrollen, Sprunghinweise; Einrichtung je Aufruf senken, U und V in einem Aufruf | beide | −4,2 bis −8,4 ms je Bild yt_elden SPEs allein (+3,4 bis +7,3 Bilder/s); mit RSX −2,0 bis −4,1 ms; yt_forest4k −5,7 bis −11,4 ms (+1,1 bis +2,3 Bilder/s) | mittel: nur simd_mc.h und mc_block, Selbsttest gegen C vorhanden | Ziel von 3–3,5 Takten je Ausgabe nicht belegt; mehr Code im vollen lokalen Speicher (braucht M3.7) | geschätzt: Fit 5,62 Takte je Filterausgabe + 468 je Vorhersage gegen etwa 2,4 Takte Befehlsgrenze; Selbsttest 5,1–5,4 | ps3/spu_pixel/source/simd_mc.h:430-458, results/fps-plan-2026-11-25/work-3/out/fits.txt:1, results/fps-plan-2026-11-25/work-3/out/gains.txt:2 |
| M3.2 | Loopfilter: Kantenlisten verzweigungsarm aus den Masken bauen (Quadword-Operationen, Tabellen) statt Schleifen mit lf_kind und lf_levels_h; Maskenkopien sparen | beide | −5.000 bis −10.000 Zyklen je Superblock: 1440p −1,3 bis −2,9 ms je Bild (+1,1 bis +2,3 Bilder/s yt_elden), 4K −2,8 bis −6,4 ms (yt_forest4k mit RSX +0,8 bis +1,6 Bilder/s) | mittel: lf_sb_plane2 in simd_lpf.h | Reihenfolge der Läufe muss libvpx' bleiben; Gewinn hängt an der Aufteilung des Fit-Rests | modelliert: Fit 577 Zyklen je Lauf + 18.177 je Superblock, LF-Bench 471–684 je Lauf | ps3/spu_pixel/source/simd_lpf.h:436-538, results/fps-plan-2026-11-25/work-3/out/fits.txt:6-14, results/ps3-161-vp9-20261111-063323-youtube-3.57.log:110 |
| M3.3 | Verwaltung in Pass 1: drei Fenster eines Blocks in Quadword-Lanes ohne Verzweigungen planen (Idee 3.39d), Durchlauf über leere Transformblöcke verkürzen (eob-Wörter am Stück lesen) | beide | yt_elden −1,9 bis −3,8 ms (+1,5 bis +3,0 Bilder/s), mit RSX −1,5 bis −3,1 ms; yt_forest4k −3,9 bis −7,4 ms (+0,7 bis +1,5 Bilder/s) | mittel: plan_block, plan_win, plan_chroma, do_block | Randfälle (Bildrand, Sub-8x8, zwei Referenzen); Anteil des Durchlaufs nur modelliert | gemessen (3.39d: 390 Zyklen je Fenster, 1180 je Block) und modelliert (930 je Fenster Rest, 617 je Transformblock) | ps3/spu_pixel/source/main.c:1371-1461, results/VP9-3.39d-Diagnose-Vorladen-2026-11-10.md:69-78, results/fps-plan-2026-11-25/work-3/out/fits.txt:22 |
| M3.4 | Loopfilter: die untersten 8 Zeilen jedes Superblocks gehen nach dem Filtern in seinen Platz im Zwischenspeicher, die nächste Zeile holt sie dort mit 3 statt 24 Elementen; ins Bild nur Zeilen −8..55 | beide | −38 Elemente je Superblock: 1440p −0,24 bis −0,55 ms je Bild, 4K −0,5 bis −1,2 ms (0,4–1,0 %) | klein: lf_fetch, lf_store | Ausnahmen an der Naht und am Zeilenanfang (nur Konsole prüft Hälften) | modelliert: Elemente aus Code und Mac-Zählung, ns je Element gemessen (3.65) | ps3/spu_pixel/source/main.c:2117-2187, results/fps-plan-2026-11-25/work-3/out/element_cost.txt:15-22 |
| M3.5 | Loopfilter-Fenster über zwei Superblöcke (Zeilen 144 Byte breit) in Pass 2, mit dem lokalen Speicher der Superblock-Puffer, der zwischen den Zeilen frei ist | beide | −88 Elemente je Superblock und halbe Listenarbeit: 1440p −0,8 bis −1,8 ms je Bild, 4K −1,7 bis −4,0 ms (yt_forest4k mit RSX +0,5 bis +1,0 Bilder/s) | mittel bis groß: pass2_row, lf_fetch, lf_store, lf_carry, Speicherplan | lokaler Speicher (44 KB in 48,5 KB, Arena und Puffer müssen zusammenhängen); Naht | modelliert: Elemente aus Code, ns je Element gemessen | ps3/spu_pixel/source/main.c:2088-2096, ps3/spu_pixel/source/main.c:2287-2325, results/fps-plan-2026-11-25/work-3/out/ls_code.txt:6 |
| M3.6 | Inverse Transformationen: Spaltendurchgang mit Nulleingängen auslassen, wenn nur die ersten 8 Zeilen Koeffizienten haben (16x16, 32x32; wie libvpx idct16x16_10 / idct32x32_34) | 4K30 | yt_london4k −2,0 bis −3,8 ms je Bild (+0,6 bis +1,6 Bilder/s), yt_forest4k −0,8 bis −1,4 ms; 1440p 0 bis −0,7 ms | mittel: tools/gen_itx.py, simd_itx_gen.h, itx_run | Code-Platz; Ersparnis je Transformation geschätzt | modelliert: 2.447 32x32 und 3.662 16x16 mit einer Zeilengruppe je Bild (yt_london4k), Ersparnis je Transformation geschätzt | ps3/spu_pixel/source/simd_itx.h:181-245, results/fps-plan-2026-11-25/work-3/out/counts_spu.txt:30 |
| M3.7 | Produktiv-Fassung des Pixel-SPU-Programms für den Baustein: ohne Selbsttest und C-Rückfallwege (außer verlustfrei), ohne Prüfsumme; die Test-App behält ihre Fassung | beide | direkt −0,2 ms je 1440p-Bild, −0,45 ms je 4K-Bild (Prüfsumme); gibt 51.912 Byte lokalen Speicher frei, Voraussetzung für M3.1, M3.2, M3.5 | klein: Schalter im Build, zweites Bild in tv9_spu_images.c | zwei Programmfassungen; ohne Selbsttest prüft der Baustein seine SIMD-Kerne nicht selbst | gemessen: Linker-Map (Code je Funktion), Prüfsumme 600 Quadwords je Superblock aus dem Code | results/fps-plan-2026-11-25/work-3/out/ls_code.txt:7, ps3/spu_pixel/source/main.c:248-262 |
| M3.8 | Referenzfenster je Superblock statt je Block: alle Fenster eines Superblocks mit derselben Referenz und Ebene als ein Fenster holen, wenn dessen Rechteck höchstens 4 KB und höchstens doppelt so viele Bytes hat | beide | SPEs allein: yt_elden −1,8 bis −2,2 ms je Bild, 1440p sonst −1,0 bis −2,7 ms; yt_forest4k −3,4 bis −4,1 ms (+0,6 bis +0,8 Bilder/s); mit RSX deutlich weniger | großer Umbau: Vorausschau über die Records eines Superblocks, Arena-Plan, Rückfall auf Fenster je Block | Arena von 16 KB je Hälfte; überlappt mit dem Planungsteil von M3.3 | modelliert: Mac-Zählung (−25 bis −39 % Elemente, −47 bis −58 % Fenster), Kosten je Element und Fenster gemessen | results/fps-plan-2026-11-25/work-3/out/sb_windows.txt:1-8, results/fps-plan-2026-11-25/work-3/sim/main_count.c |

### Details

**M3.1 – MC-Kernel neu planen.**

- **Was sich ändert:** `ps3/spu_pixel/source/simd_mc.h` (`mc_h16`, `mc_h8`, `mc_h4`, `mc_v16`, `mc_v8`, `mc_v4`, `mc_gather`, `mc_put`, `mc_run`) und die Schleife in `mc_block` (`main.c:1570-1600`).
- **Woher der Abstand kommt:**
  - Je 16 Ausgaben braucht ein Kernel 32 Multiplizier-Addier-Befehle und 7 weitere Befehle in der geraden Pipeline (`simd_mc.h:82-105`). Das ergibt eine Untergrenze von etwa 2,4 Takten je Ausgabe.
  - Gemessen sind 5,62 Takte je Filterausgabe und 468 Takte je Vorhersage. Das ist ein Fit über die vier 1440p-Clips mit höchstens 4 % Abweichung (`results/fps-plan-2026-11-25/work-3/out/fits.txt:1-5`).
  - Der Selbsttest auf der SPU ergibt unabhängig davon 5,1–5,4 Takte je Ausgabe: 1440 Fälle in 3,26 ms, im Mittel 1351 Filterausgaben je Fall (`results/fps-plan-2026-11-25/work-3/out/selftest_mc.txt:1-4`).
- **Was dahinter vermutet wird** (gemessen ist das nicht):
  - Abhängige Ketten: 8 Taps je Akkumulator; mpya hat 7 Takte Latenz.
  - Rückwärtssprünge ohne Hinweis.
  - Die Einrichtung je Aufruf: 16 Muster und 8 Koeffizienten.
  - Zwei Drittel aller Vorhersagen sind Chroma. U und V haben dieselbe Lage, denselben Filter und dieselben Subpixel; zusammen gerechnet halbiert das die Einrichtung.
- **Wie die Schätzung entsteht:**
  - Ziel 3–3,5 Takte je Ausgabe und halbe Einrichtung, das sind −20 bis −40 % der MC-Rechnung.
  - Bei yt_elden 21,10 ms ergibt das −4,2 bis −8,4 ms. In Bilder/s ist das gerechnet als Bilder/s × T / (T − ΔT), höchstens bis zur Entropie-Grenze (`results/fps-plan-2026-11-25/work-3/out/gains.txt:2`).
  - Mit RSX bleiben nur die Blöcke mit zwei Referenzen, die Hälfte des Gewinns.
- **Bitgenauigkeit:**
  - Der Selbsttest PIXJ_SELFTEST vergleicht 1440 Faltungen mit libvpx' C (`main.c:2752-2787`). Er sollte um feste Größen und alle Subpixel-Lagen erweitert werden.
  - Danach md5 aller Bilder auf der Konsole: Prüflauf gegen ffmpeg und Prüfsummen der Zeitläufe.
  - Das Mac-Modell faltet in C. Es prüft die SIMD-Kerne nicht.
- **Voraussetzungen:**
  - Zuerst eine Messung der Takte je Blockbreite (Offene Frage 2).
  - Mehr Code braucht Platz, den erst M3.7 schafft.

**M3.2 – Loopfilter-Listen.**

- **Was sich ändert:** In `lf_sb_plane2` (`simd_lpf.h:436-538`) entsteht die Liste der Kantenläufe heute in skalaren Schleifen:
  - 64 Durchgänge je Luma-Ebene für vertikale Kanten mit je zwei `lf_kind`;
  - je Blockzeile `lf_levels_h` mit verschachtelten Verzweigungen;
  - je Superblock zwei Kopien der 160-Byte-Maske (`lf_filter`, `lf_planes`).
- **Woher die Zahl kommt:**
  - Ein Fit über die vier Clips ergibt 577 Takte je Lauf und 18.177 Takte je Superblock fest (`results/fps-plan-2026-11-25/work-3/out/fits.txt:6-10`).
  - Rechnet man die Läufe mit den Bench-Takten (471–684), bleiben 16.400–19.400 Takte je Superblock (`fits.txt:11-14`).
  - Eine Abschätzung der Befehle des Listenaufbaus ergibt 10.000–15.000 Takte mit vielen Sprüngen.
- **Was die neue Fassung tut:**
  - Sie berechnet die Filterart aller 64 Positionen einer Richtung mit wenigen Quadword-Operationen aus den drei Masken.
  - Sie schreibt dann nur die Läufe, in derselben Reihenfolge wie heute.
- **Annahme:** −5.000 bis −10.000 Takte je Superblock. Das ergibt bei 920 bzw. 2040 Superblöcken die Werte der Tabelle (`gains.txt:3`, `:66`, `:75`).
- **Bitgenauigkeit:**
  - Ein Mac-Differentialtest wie `mac/test_chroma_plan.c` vergleicht alte und neue Liste auf Zufallsmasken; die Listenlogik ist bis auf `lf_run_put` skalares C.
  - Dazu der LF-Selbsttest auf der SPU (320 Superblöcke gegen libvpx' C) und md5 auf der Konsole.
- **Wechselwirkung:** Die Bench-Takte je Lauf bleiben. Version 3 (zwei Läufe zugleich) war schon langsamer (`simd_lpf.h:366-369`).

**M3.3 – Verwaltung in Pass 1.**

- **Was es heute kostet:**
  - Pass 1 kostet außerhalb von Rechnung und Warten gleichmäßig 853–990 Takte je Referenzfenster (`results/fps-plan-2026-11-25/work-3/out/pix_3.65.txt:7`, `:23`, `:39`, `:55` gegen die Fensterzahlen).
  - 3.39d hat davon die Planung gemessen: 390 Takte je Fenster, 1180 je Block. Ein volles Warten auf die Warteschlange gab es nie (`results/VP9-3.39d-Diagnose-Vorladen-2026-11-10.md:10-13`).
- **Was sich ändert:**
  - `plan_block`, `plan_win` und `plan_chroma` (`main.c:1371-1507`) rechnen Luma, U und V in den Lanes eines Quadwords.
  - Die Fallunterscheidung für Fenster am Bildrand geht über Masken statt Sprünge.
  - In der Transform-Schleife (`main.c:1859-1943`) werden leere Transformblöcke (eob 0) schneller übersprungen. Bei yt_elden sind das 13.446 von 28.862 je Bild. Dazu werden die eob-Wörter als Quadword gelesen statt mit je einem `rec_u16`.
- **Wie die Schätzung entsteht:** −150 bis −250 Takte je Fenster und −15 bis −35 % der modellierten 617 Takte je Transformblock (`fits.txt:22`, `gains.txt:4`).
- **Bitgenauigkeit:** Die Planung ist exakt nachprüfbar: `mac/test_chroma_plan.c` vergleicht Deskriptoren, DMA-Listen und Fensterbytes von alter und neuer Planung. Danach md5 auf der Konsole.
- **Wechselwirkung:** Mit RSX gibt es weniger Fenster, nur die zwei Referenzen und kleine Blöcke. Der Gewinn sinkt dort auf −1,5 bis −3,1 ms.

**M3.4 – Untere Zeilen über den Zwischenspeicher.**

- **Was sich ändert:**
  - `lf_store` schreibt bei Superblöcken innerhalb einer Hälfte (nicht der erste und nicht der letzte der Hälfte, nicht die letzte Zeile) nur die Zeilen −8..55 ins Bild. Bei Chroma sind es −8..23.
  - Die Zeilen 56..63 des Fensters gehen mit 3 Elementen an ihren Platz im Zwischenspeicher, über die Pufferzeilen 57..64. Diese Zeilen liegen dort zusammenhängend.
  - `lf_fetch` der nächsten Zeile holt die 8 Zeilen darüber von dort, mit 3 statt 24 Elementen.
- **Warum das sicher ist:**
  - Pass 1 der nächsten Zeile hat die ungefilterte Zeile 63 schon vorher aus dem Zwischenspeicher gelesen. Der Filter läuft eine Zeile hinter der Rekonstruktion (`main.c:2478-2481`).
  - Der Platz wird erst 4 Zeilen später wieder belegt.
  - Der Fortschritt gibt die Zeilen 56..63 ohnehin erst nach der nächsten Filterzeile frei (`main.c:2532`).
- **Die zwei Superblöcke an der Naht** behalten den alten Weg. Ihre Spalten −16..−1 bzw. 56..63 ändert die andere Hälfte über das Bild (`main.c:2292-2296`).
- **Gewinn:**
  - −21 Elemente beim Holen und −21 beim Schreiben, über 90–93 % der Superblöcke: −38 je Superblock.
  - Bei 7,4–15,8 ns je Element sind das −0,24 bis −0,55 ms je 1440p-Bild. Klein, aber billig.
- **Eine Bemerkung aus 3.57 stimmt nicht:** „Für die Farbebenen reichen 4 statt 8 Zeilen.“ Chroma-Kanten oben am Superblock bekommen bei 16x16- und 32x32-Chroma-Transformen den 16er-Filter, der 8 Zeilen darüber liest (Masken `common/vp9_refdsp.c:2280-2285`, `main.c:457-458`; `lf_fetch` `main.c:2119`).
- **Bitgenauigkeit:**
  - Das Mac-Modell führt `lf_fetch` und `lf_store` mit echten Kopien aus. md5 aller acht Clips gegen ffmpeg (`results/fps-plan-2026-11-25/work-3/sim/build.sh`).
  - Die Hälften und die Naht kennt das Modell nicht. Dafür braucht es den Kachel-Prüflauf und md5 auf der Konsole.

**M3.5 – Zwei Superblöcke je Loopfilter-Fenster.**

- **Was sich ändert:**
  - Pass 2 filtert die Superblöcke c und c+1 in einem Fenster aus Zeilen −8..63 × Spalten −16..127. Die Zeilen sind dann 144 Byte breit, Chroma 80 Byte.
  - Holen und Schreiben brauchen damit die Hälfte der Elemente: 24 + 152 je Paar statt je Superblock.
  - Das Übertragen der 16 Spalten (`lf_carry`) innerhalb des Paars entfällt.
- **Platz:**
  - Je Fenster 17,1 KB, doppelt gepuffert 34,2 KB, dazu Transponierfläche 5 KB und Listen 4,9 KB. Zusammen 44 KB.
  - Frei während Pass 2: Arena 32 KB + Superblock-Puffer 16,5 KB.
  - Die Puffer sind dann frei, weil `row_done` vorher auf alle Ausgaben wartet (`main.c:2473`). Die nächste Zeile beginnt erst danach (`main.c:2035-2071`).
  - Dazu kommt ein Warten auf TAG_ROW: `sb_begin` holt beim letzten Superblock einer Hälfte die Zeile darüber für die Spalte daneben schon in den anderen Puffer (`main.c:871-875`).
  - Arena und Superblock-Puffer müssen dafür in einem zusammenhängenden Bereich liegen.
- **Gewinn:** −88 Elemente je Superblock, dazu die halbe Listenarbeit. Pass 2 hat 2,2–2,5 ms ohne Filterrechnung und Warten; angenommen ist davon −0,25 bis −0,5 ms. Zusammen −0,8 bis −1,8 ms je 1440p-Bild, −1,7 bis −4,0 ms bei 4K.
- **Zusammen mit M3.4:** etwa 74 statt 180 Elemente je Superblock.
- **Bitgenauigkeit:** Die libvpx-Reihenfolge bleibt: Superblock c ganz, dann c+1. md5 im Mac-Modell und auf der Konsole; Hälften mit ungerader Superblock-Zahl filtern den letzten allein.
- **Risiko:** der Speicherplan und die Wartepunkte der Naht in `pass2_row`.

**M3.6 – Sparsame inverse Transformationen.**

- **Wo es heute fehlt:**
  - `itx_run` (`simd_itx.h:181-245`) lässt schon Zeilengruppen ohne Koeffizienten aus. Der DC-Weg (`simd_itx.h:154-176`) ist auch schon da.
  - Der Spaltendurchgang rechnet aber immer alle Eingänge, auch wenn nur die erste Zeilengruppe besetzt war.
- **Wie viele es betrifft:** Bei yt_london4k sind das je Bild 2.447 von 2.884 32x32- und 3.662 von 3.879 16x16-Transformationen (`results/fps-plan-2026-11-25/work-3/out/counts_spu.txt:30`).
- **Was sich ändert:** `tools/gen_itx.py` erzeugt 1-D-Fassungen mit nur 8 besetzten Eingängen, wie libvpx' `idct32x32_34`.
- **Annahme:** 400–600 Takte Ersparnis je 16x16 und 2.000–4.000 je 32x32. Das ist geschätzt aus den Selbsttest-Takten (`fits.txt:21`) und gibt die Tabellenwerte (`gains.txt:52`).
- **Bitgenauigkeit:** Sie ist exakt, weil nur Produkte mit null wegfallen. Der Selbsttest (2000 Fälle gegen libvpx' C) wird um dünn besetzte Blöcke mit vielen Koeffizienten in den ersten 8 Zeilen erweitert. Danach md5 auf der Konsole.

**M3.7 – Produktiv-Fassung der Pixel-SPU.**

- **Was wegfällt** (Build-Schalter, zum Beispiel `PIX_SELFTEST=0`):
  - der Selbsttest (`main.c:2702-3152`);
  - libvpx' C-Wege für MC, Loopfilter, Intra, Transformationen und Masken (`vp9_ref_*`, `vpx_lpf_*`, `vp9_setup_mask`);
  - die Prüfsumme (`csum_rows` in `lf_store`, `main.c:248-262` und `main.c:2181-2183`).
- **Was bleibt:** die WHT für verlustfreie Bilder.
- **Was es bringt:**
  - Laut Linker-Map 51.912 Byte Code außerhalb von `main` (`results/fps-plan-2026-11-25/work-3/out/ls_code.txt:7`). Davon bleibt der verlustfreie Teil, etwa 1–2 KB. Der Baustein schickt weder PIXJ_SELFTEST noch PIXJ_C_* (`ps3/source/tee_vp9.c`).
  - Die Prüfsumme liest etwa 600 Quadwords je Superblock, rund 700 Takte. Das sind 0,2 ms je 1440p-Bild und 0,45 ms je 4K-Bild.
- **Wer was bekommt:**
  - Der Baustein für TEE Vanced packt die Produktiv-Fassung in `tv9_spu_images.c`. `tee_vp9.c` liest die Prüfsumme nicht.
  - Die Test-App behält die volle Fassung für Selbsttest und Prüfläufe.
- **Bitgenauigkeit:** md5 aller Bilder mit der Produktiv-Fassung im Baustein-Lauf (MODUL). Die SIMD-Kerne sind dieselben wie in der Testfassung.
- **K4:** Die Schnittstelle bleibt. Aufträge mit PIXJ_C_* oder PIXJ_SELFTEST antworten dann PIX_BAD_JOB.

**M3.8 – Referenzfenster je Superblock.**

- **Was es heute gibt:** Je Block, Referenz und Ebene holt die SPU ein eigenes Fenster (`main.c:1371-1461`). Benachbarte Blöcke mit ähnlichen Vektoren holen dabei viele Zeilen doppelt.
- **Was gezählt wurde:** Die Zählkopie sammelt je Superblock, Referenz und Ebene das umschließende Rechteck aller Fenster (`results/fps-plan-2026-11-25/work-3/sim/main_count.c`, `kb_add` und `kb_flush`).
  - Zusammengelegt wird, wenn das Rechteck höchstens 4 KB und höchstens doppelt so viele Bytes hat wie die Fenster, die es ersetzt.
  - Ergebnis über alle Bilder: 25–39 % weniger Elemente, 47–58 % weniger Fenster, 7–19 % weniger Bytes, weil sich Fenster überlappen (`results/fps-plan-2026-11-25/work-3/out/sb_windows.txt:1-8`).
- **Wie die Schätzung entsteht:** 7,4–8,5 ns je eingespartem Element und 150–200 Takte je wegfallendem Fenster. Das ist der Teil der 390 Takte Planung, der auf Liste und DMA-Befehl entfällt. Die Beschreibung je Vorhersage bleibt.
- **Was sich ändert:**
  - Am Superblock-Anfang liest die SPU die Köpfe seiner Blöcke voraus, wie `prefetch_next` es schon über bis zu 8 Blöcke tut (`main.c:1637-1709`).
  - Sie plant die Rechtecke, holt sie in eine Arena-Hälfte und setzt die Beschreibungen der Vorhersagen auf Versätze darin.
  - Passt ein Superblock nicht in 16 KB, gilt der heutige Weg.
- **Bitgenauigkeit:** Die Faltung liest dieselben Referenz-Bytes, nur aus einem größeren Fenster. Das Mac-Modell prüft das vollständig, weil Fensterplanung und DMA dort C sind: md5 aller acht Clips. Danach md5 auf der Konsole.
- **Wechselwirkung:**
  - M3.3 und M3.8 sparen beide an der Fensterplanung; zusammen nicht voll addieren.
  - Mit RSX bleiben nur die Fenster der Blöcke mit zwei Referenzen, der Gewinn ist dann klein.
  - M3.8 ist in den Summen unten nicht enthalten.

**Was die Maßnahmen zusammen bringen** (`results/fps-plan-2026-11-25/work-3/out/gains.txt:9`, `:18`, `:72`, `:81`):

- **Annahme:** Die Wartezeiten bleiben gleich. Die Bereiche sind nur addiert; Wechselwirkungen sind nicht gemessen.
- **yt_elden, SPEs allein:** −9,3 bis −17,4 ms je Bild, also 59,4–62,6 Bilder/s. Die Entropie begrenzt bei 62,6.
- **yt_elden mit RSX:** Die Entropie-Grenze von 62,5 wird erreicht.
- **yt_forest4k:**
  - SPEs allein −16 bis −30 ms, das sind 29,0–32,7 Bilder/s;
  - mit RSX −12 bis −23 ms, das sind 31,5–35 Bilder/s, vor den 4–9 % für die Anzeige.
- **yt_fw4k:** bleibt bei höchstens 16,7 Bilder/s, der Entropie-Grenze.
- **Für 1440p60 ohne RSX und für 4K30 bei yt_forest4k** reicht das untere Ende nicht. Ohne einen guten Teil von M3.1 verfehlt die Pixel-Seite die Ziele.

**Alle Maßnahmen halten K1–K6 ein:**

- K1: Es sind nur exakte Umordnungen.
- K2: keine weitere SPE; Platz im lokalen Speicher schafft M3.7.
- K3: kein neuer Hauptspeicher; M3.4 nutzt die vorhandenen Plätze im Zwischenspeicher, M3.8 die vorhandene Arena.
- K4: `tee_vp9.h` bleibt.
- K5: keine Mehrlast auf der RSX.
- K6: Gemessen und gezählt ist an den YouTube-Clips.

## Schon versucht

- **Lazy-Filter** (PIXJ_HALF_LAZY, 3.7 und 3.11): Er halbierte bei einem harten Clip das Warten der Hälften. Die Gesamtzeit blieb gleich oder wurde schlechter, weil die Folgebilder ihre Zeilen später bekamen (`results/ERGEBNIS.md:973-1010`, `results/VP9-Stand-2026-11-09-Uebergabe.md:464`).
- **Ganze Bilder je Pixel-SPE statt Hälften** (3.11): langsamer, 63,4 / 27,8 / 36,7 gegen 74,8 / 33,1 / 43,7 beim besten Modus, drei damalige Testclips (`results/VP9-Stand-2026-11-09-Uebergabe.md:219`).
- **Naht:** Drei Versuche, alle ohne Gewinn (`results/VP9-3.35-Abstand-ungleich-2026-11-10.md:23-30`). Die Hälften sind Zeile für Zeile aneinander gebunden, etwa 0,15 ms Warten je Zeile und Hälfte (`results/VP9-3.33n-Naht-pro-Zeile-2026-11-10.md:5-7`).
  - 3.32: späterer Wartepunkt der linken Hälfte;
  - 3.34: Filter zwei Zeilen hinter der Rekonstruktion;
  - 3.35: ungleicher Abstand der beiden Hälften.
- **Sondertest mit 8 Kachelspalten** (eigene Kodierung): 1 ms weniger Warten an der Naht, 1,3 % schneller (`results/VP9-Sondertest-8-Kachelspalten-2026-11-10.md:39-45`). Die YouTube-Clips haben schon 8 Spalten.
- **Kleinarbeit Pass 1** (3.36–3.38): eine Zeitmessung je Block, Masken als Quadwords, Maskenabschluss. Das brachte je 0,3–0,7 ms, zusammen etwa 1 % (`results/VP9-3.37-Ergebnis-2026-11-10.md:27-28`, `results/VP9-3.38-Ergebnis-2026-11-10.md:54-55`).
- **Diagnose Vorladen** (3.39d): Das Vorladen der Fenster ist kein Warten, sondern Rechnen, etwa 390 Takte je Fenster. Die Idee einer Planung ohne Verzweigungen (−1,5 bis −2 ms) wurde nicht gebaut (`results/VP9-3.39d-Diagnose-Vorladen-2026-11-10.md:69-78`). M3.3 greift sie auf.
- **RSX-Flächen:**
  - 3.44: gepackte Fläche (1 Element je Superblock). Die SPE sparte 5 ms, aber die RSX war doppelt so langsam; netto schlechter (`ps3/versions/3.44-packed-surface/README.md:4-12`).
  - 3.50: Zellen 192 × 32 mit 32 statt 128 Elementen; die SPE-Zeit sank von 54,1 auf 50,2 ms (`results/RSX-Streifenflaeche-3.50-2026-11-11.md:82-90`).
  - Eine Feldform 384 × 16 (16 Elemente) wurde erwogen, nicht probiert. Erwartet war höchstens 1–2 Bilder/s, bei 7 % mehr RSX-Arbeit (`results/RSX-Streifenflaeche-3.50-2026-11-11.md:112-113`).
- **Zwei Referenzen auf der RSX** (3.47): bitgenau, aber langsamer, zum Beispiel 52,3 statt 65,0 Bilder/s bei yt_blizzard (`results/RSX-Kostenmessung-und-3.48-2026-11-11.md:41-50`).
- **Sprungwahrscheinlichkeiten für die Pixel-SPU** (3.53): bei YouTube 0,1–0,4 % (`results/Pixel-Stufe-3.57-2026-11-11.md:42-43`).
- **Vorausschau über RSX-Blöcke** (3.55): Das Warten auf Fenster sank von 4,0 auf 1,9 ms, netto aber nur 1,0 ms (`results/Pixel-Stufe-3.57-2026-11-11.md:57-63`).
- **Messschalter** (3.56): 128 Elemente mehr je Superblock kosteten 3,5–7,6 Bilder/s (`results/Pixel-Stufe-3.57-2026-11-11.md:70-77`). Daraus kam der Befund „MFC-gebunden“; diese Analyse rechnet ihn auf 16–44 ns je Element nach.
- **Zwischenspeicher für Superblöcke** (3.57): 40–50 % weniger Elemente, +2 bis +7 Bilder/s (`results/Pixel-Stufe-3.57-2026-11-11.md:83-106`).
  - Seitdem ist ein Element nur noch 7–16 ns wert.
  - Der Hinweis, das Zurückschreiben lasse sich im Zeilenformat nicht verkleinern, gilt nur für einen Superblock je Fenster; M3.5 umgeht ihn.
  - Der Hinweis „4 statt 8 Chroma-Zeilen“ ist falsch (siehe M3.4).
- **Auslassen von Bildern ohne Nachfolger** (0.3.2, `tvp9_skip_before`): bitgenau. Das ist keine Pixel-SPU-Änderung, senkt aber die Pixel-Arbeit je gezeigtem Bild (`results/Auslassen-2026-11-21.md`).

## Offene Fragen

Vorschläge für Konsolenläufe des Fahrers:

1. **4K-Zeitaufteilung:**
   - Den Zeitlauf der Test-App, nicht MODUL, mit den 4K-Clips laufen lassen, damit die Zähler je Bild auch für 4K ins Log kommen: p1, p2, p3, inter, ptxl, lf, whalf, wprog, wrsx.
   - Heute gibt es für 4K nur Summen. Das Modell lässt 16–42 ms je Bild (14–24 %) ungeklärt. Ob das Warten an der Naht oder auf Referenzzeilen ist, entscheidet, ob M3.1–M3.3 bei 4K wie gerechnet wirken.
2. **MC-Takte je Blockbreite:**
   - Ein Selbsttest-Lauf mit festen Größen: 4x4, 8x8, 16x16, 64x64, je mit Subpixel H, V und HV.
   - Das bestätigt oder widerlegt die 5,6 Takte je Ausgabe und zeigt, wo M3.1 ansetzen muss. Das ist die wichtigste Messung vor dem größten Umbau.
3. **Listenkosten im Loopfilter:** Ein Diagnose-Build mit einem Zeitmesser um den Listenaufbau in `lf_sb_plane2`. Er prüft die modellierten 16.000–19.000 Takte je Superblock.
4. **Grenzkosten eines Elements bei 4K:** Zwischenspeicher an und aus bei yt_forest4k (wie die Läufe 3 und 4 der Test-App bei 1440p). Er eicht M3.4 und M3.5 für 4K.
5. **Mit RSX und Anzeige:** Wie stark steigt das Warten auf RSX-Zeilen in einem TEE-Vanced-Aufbau? Wenn die SPEs schneller werden, gibt die Steuerung mehr an die SPEs zurück. Ob das die Anzeige-Ruckler (`results/Anzeige-4K-2026-11-21.md:14-17`) mindert, ist nicht gemessen.
6. **Warten an der Naht bei 4K** je Superblock-Zeile (wait_rows wie in 3.33n): Ist es bei 8 Kachelspalten und 34 Zeilen ähnlich verteilt wie bei 1440p?
