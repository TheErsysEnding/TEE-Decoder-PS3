# Bericht 2: Entropie-Seite (fps-plan, Blatt 1.1.2, 25.11.2026)

Gegenstand ist die Entropie-Stufe von TEE VP9: Bool-Decoder und Parser auf den Entropie-SPEs, für YouTube 1440p60
(itag 308) und 4K30 (itag 313). Stand des Codes: Test-App 3.79, Baustein 0.3.2. Das SPU-Programm der Entropie-Stufe
ist seit 3.76 unverändert (`ps3/versions/3.79-anzeige/README.md:3-5`).

Alle Zahlen stammen aus den Konsolen-Logs, aus dem Code oder aus eigenen Messungen am Mac. Die Mac-Messungen liegen
in `results/fps-plan-2026-11-25/work-2/`:
- eine zählende Kopie des Parsers (Bins, Bits und Blöcke je Bild; gleiche Records wie die Referenzen des Projekts);
- die Disassemblierung des ausgelieferten SPU-Programms;
- das statische SPU-Zeitmodell des Projekts, angewendet auf die heißen Pfade.

Die Zeitangaben sind Taktzyklen der SPU (3,192 GHz = 40 × 79,8 MHz).

## Kurzfassung

- **Heute:** Zwei Entropie-SPEs teilen sich jedes Bild über dessen Kachelspalten. Alle acht Zielclips haben
  8 Kachelspalten und eine Kachelzeile.
  - Je Bild braucht die Stufe bei yt_elden 14,35 ms (EFAST). Im 60-fps-Takt ist sie damit zu 96 % ausgelastet.
  - yt_fw4k braucht im ganzen 20,6-s-Ausschnitt (31,7 Mbit/s) 31,22 ms je Bild. Das ist 1,10-fache Echtzeit, die
    Entropie allein ist dort also schon zu langsam.
  - yt_forest4k liegt bei 21,18 ms (Last 0,69), yt_london4k bei 16,34 ms (Last 0,53).
- **Wo die SPU-Zeit bleibt** (yt_elden und yt_fw4k):
  - 60 % in den Koeffizienten-Token, 21-26 % in den Modi;
  - 11-13 % in Partitionen, Fenster, DMA und Rest;
  - 3-6 % im Zählertausch und in der Anpassung.
- **Ein Kostenmodell** aus den am Mac gezählten Bins trifft die Konsole auf 1-8 %:
  - 65,8 Zyklen je Koeffizienten-Bin plus 416 je Transformblock;
  - 168 je Modus-Bin plus 304 je Block;
  - 991 je Block plus 3510 je Superblock.
  - Die Abhängigkeitskette des Bool-Decoders allein wäre 29-31 Zyklen je Bin.
- **Grenze bei heutigem Code** (Last 1,0, 2 SPEs):
  - 1440p60 mit Inhalt wie yt_elden: 40,5-40,9 Mbit/s.
  - 4K30: wie yt_fw4k 28,3-28,9, wie yt_forest4k 32,5-36,4, wie yt_london4k 35,6-42,0 Mbit/s.
  - Für 42 Mbit/s bei 1440p60 braucht die Entropie 1,02-1,14-mal so viel Tempo (Last 1,0 bzw. 0,9).
  - Für 44 Mbit/s bei 4K30 braucht sie das 1,04-1,49-Fache (Last 1,0) bzw. das 1,16-1,66-Fache (Last 0,9).
- **Drei neue Befunde im SPU-Code** (Zeitmodell):
  - Die häufigen Ausgänge der Koeffizienten-Schleife sind ungehintete genommene Sprünge: „Block geht weiter“, „ONE“
    und bei yt_elden auch „Null“. Das kostet 4,9 Mio. Zyklen je Bild, 5,4 % der Entropie-SPU-Zeit von yt_elden.
  - In der Kopie mit Zählern steht die Zähl-Erhöhung vor der EOB-Entscheidung. Eine EOB-Prüfung kostet dort 80 statt
    53 Zyklen. Das betrifft die Streams mit Rückwärtsanpassung: yt_elden, yt_forest4k, yt_fw4k.
  - Die Vorzeichen-Entscheidung beginnt etwa 48 Zyklen zu spät, weil ihre Nachfüll-Prüfung einen Grundblock beendet.
- **Beste Maßnahmen je Aufwand:**
  - M2.1: die Zähl-Erhöhung hinter die Entscheidung, klein, −2 bis −4 %;
  - M2.2: Vorzeichen und Nachschlagen in einem Grundblock, mittel, −2,5 bis −4,5 %;
  - M2.5: leere Transformblöcke billiger, mittel, bis −7 % bei yt_fw4k.
  - Zusammen mit M2.3, M2.6 und M2.7 sind je nach Clip −10 bis −21 % realistisch. Das sind zusammengerechnete
    geschätzte Bereiche, nicht gemessen.
  - Das reicht für 1440p60 bei 42 Mbit/s. Für 4K30 bei 44 Mbit/s reicht es nur bei Inhalt wie yt_london4k, bei Inhalt
    wie yt_forest4k nur knapp.
  - Inhalt wie yt_fw4k braucht bei 44 Mbit/s zusätzlich eine dritte Entropie-SPE (Kachelzeit ×0,68-0,73). Die würde
    der Pixel-Stufe fehlen, die dort selbst schon über der Echtzeit liegt.
- **Bilder ohne Nachfolger:** Ihre Entropie darf nicht ausgelassen werden. Das Folgebild nutzt in allen Fällen ihre
  Vektoren, im ganzen Feuerwerk-Ausschnitt 109 von 109. Es brächte auch nichts, denn auf sie entfallen nur 0,2-0,5 %
  der Bins.

## Quellen

- Code der Entropie-SPU: `ps3/spu/source/main.c` (DMA-Ring, Records, Vektoren, Kachelzähler, Zählertausch), `common/vp9_parse.c` (Parser), `common/vp9_parse_pb.c` (SPU-Fassung mit Sprungwahrscheinlichkeiten), `common/vp9_dec.h`, `ps3/source/vp9_job.h`
- Ablauf auf dem PPU: `ps3/source/tee_vp9.c` (advance, take_frame, rows_order, cfg_caps), `ps3/source/tee_vp9.h`
- Das ausgelieferte SPU-Programm: `ps3/spu/tee-vp9-spu.elf`, disassembliert in `results/fps-plan-2026-11-25/work-2/spu-entropy-3.79.dis`
- EFAST-Messungen: `results/ps3-161-vp9-20261111-155828-efast-368b.log` (1440p, 3.68), `results/ps3-161-vp9-20261115-074232.log` (4K, 3.76) und die Diagnose `results/ps3-161-vp9-20261111-151048-efast-367diag.log`
- Messungen im Player-Tempo: `results/ps3-161-vp9-20261120-235443.log`, `results/ps3-161-vp9-20261121-000909.log`, `results/ps3-161-vp9-20261121-020755.log`; der Durchsatz: `results/ps3-161-vp9-20261115-151017.log`
- Berichte: `results/Entropie-Stufe-3.68-2026-11-11.md`, `results/Entropie-Stufe-3.52-2026-11-11.md`, `results/4K-Erkundung-2026-11-15.md`, `results/VP9-Sondertest-8-Kachelspalten-2026-11-10.md`, `results/Auslassen-2026-11-21.md`, `results/VP9-Stand-2026-11-09-Uebergabe.md`, `results/YouTube-Clips-auf-der-PS3-2026-11-11.md`
- Zeitmodell des Projekts: `results/analyse-werkzeuge-2026-11-09/spusim.py`; der Kern unverändert übernommen in `results/fps-plan-2026-11-25/work-2/w2_spusim.py`
- TEE Vanced (Schwellen, Setups): `results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c`
- Kopfdaten der Clips (`tools/vp9_headers.py` mit ffmpeg): `results/fps-plan-2026-11-25/work-2/headers-1440p.md`, `results/fps-plan-2026-11-25/work-2/headers-4k.md`, `results/fps-plan-2026-11-25/work-2/headers-4k-full.md`
- Zählungen am Mac: `results/fps-plan-2026-11-25/work-2/w2_run.sh` (bauen, zählen und gegen den unveränderten Parser prüfen), `results/fps-plan-2026-11-25/work-2/cmp_ref.sh` (gegen die `.ref`-Dateien des Projekts)
- Auswertungen am Mac: `results/fps-plan-2026-11-25/work-2/summary.md`, `results/fps-plan-2026-11-25/work-2/fit.md`, `results/fps-plan-2026-11-25/work-2/predict.md`, `results/fps-plan-2026-11-25/work-2/limits.md`, `results/fps-plan-2026-11-25/work-2/sim_tiles.md`
- Weitere Auswertungen am Mac: `results/fps-plan-2026-11-25/work-2/w2_spusim.md`, `results/fps-plan-2026-11-25/work-2/outcomes.md`, `results/fps-plan-2026-11-25/work-2/predhint.md`, `results/fps-plan-2026-11-25/work-2/records.md`, `results/fps-plan-2026-11-25/work-2/spu-size.txt`
- Clips: `~/Library/Caches/tee-vp9-streams/youtube/yt_elden.ivf` (und die anderen 1440p-Clips dort, dazu die ganzen 4K-Ausschnitte `yt_fireworks4k.ivf`, `yt_forest4k.ivf`, `yt_london4k.ivf`), `~/Library/Caches/tee-vp9-streams/work-4k/sonder_hard_yt_fw4k.ivf` (und die anderen gekürzten 4K-Clips)

## Messwerte

| Größe | Clip | Wert | Quelle |
|---|---|---|---|
| Entropie ms je Bild, 2 SPEs, EFAST 3.68 | yt_elden | 14,35 ms | results/ps3-161-vp9-20261111-155828-efast-368b.log:21 |
| Entropie ms je Bild, 2 SPEs, EFAST 3.68 | yt_blizzard | 7,15 ms | results/ps3-161-vp9-20261111-155828-efast-368b.log:27 |
| Entropie ms je Bild, 2 SPEs, EFAST 3.68 | yt_confetti | 8,82 ms | results/ps3-161-vp9-20261111-155828-efast-368b.log:33 |
| Entropie ms je Bild, 2 SPEs, EFAST 3.68 | yt_costarica | 5,52 ms | results/ps3-161-vp9-20261111-155828-efast-368b.log:39 |
| Entropie ms je Bild, 2 SPEs, EFAST 3.76 (gekürzter Clip) | yt_london4k | 16,33 ms | results/ps3-161-vp9-20261115-074232.log:40 |
| Entropie ms je Bild, 2 SPEs, EFAST 3.76 (gekürzter Clip) | yt_forest4k | 20,87 ms | results/ps3-161-vp9-20261115-074232.log:22 |
| Entropie ms je Bild, 2 SPEs, EFAST 3.76 (69-Bilder-Clip) | yt_fw4k | 51,05 ms | results/ps3-161-vp9-20261115-074232.log:34 |
| Entropie ms je Bild, 2 SPEs, EFAST 3.76 (4K60, Vergleich) | yt_costa4k | 14,53 ms | results/ps3-161-vp9-20261115-074232.log:28 |
| SPU 0 je Bild: Kacheln / Token / Modi / Partitionen+DMA / Zählertausch / Anpassung | yt_elden | 13,92 / 8,67 / 3,67 / 1,07 / 0,19 / 0,21 ms | results/ps3-161-vp9-20261111-155828-efast-368b.log:19 |
| SPU 0 je Bild: Kacheln / Token / Modi / Partitionen+DMA / Zählertausch | yt_fw4k | 47,67 / 30,44 / 10,71 / 4,70 / 3,01 ms | results/ps3-161-vp9-20261115-074232.log:32 |
| Zeit in der Koeffizienten-Schleife von der Token-Zeit, Diagnosebau 3.67 | yt_elden | 8,3 von 10,1 ms | results/Entropie-Stufe-3.68-2026-11-11.md:153-154 |
| Entropie / Pixel-SPEs (Summe) ms je Bild im Player-Tempo, ganzer Ausschnitt 31,7 Mbit/s, SPEs allein | yt_fw4k | 31,22 / 159,12 ms | results/ps3-161-vp9-20261120-235443.log:122 |
| Pixel-SPEs ms je Bild dabei mit RSX | yt_fw4k | 148,60 ms | results/ps3-161-vp9-20261120-235443.log:189 |
| Entropie / Pixel-SPEs ms je Bild im Player-Tempo, SPEs allein | yt_elden | 14,39 / 67,16 ms | results/ps3-161-vp9-20261121-020755.log:26 |
| Entropie / Pixel-SPEs ms je Bild im Player-Tempo, mit RSX | yt_elden | 14,40 / 57,28 ms | results/ps3-161-vp9-20261121-020755.log:78 |
| Entropie / Pixel-SPEs ms je Bild im Player-Tempo, SPEs allein, ganzer Ausschnitt | yt_forest4k | 21,18 / 134,55 ms | results/ps3-161-vp9-20261121-020755.log:158 |
| Entropie / Pixel-SPEs ms je Bild im Player-Tempo, SPEs allein, ganzer Ausschnitt | yt_london4k | 16,34 / 108,13 ms | results/ps3-161-vp9-20261121-020755.log:290 |
| Baustein 0.3.1 im Durchsatztest, ohne / mit RSX | yt_elden | 52,2 / 59,6 Bilder/s | results/ps3-161-vp9-20261115-151017.log:29, results/ps3-161-vp9-20261115-151017.log:35 |
| Bitrate (tools/vp9_headers.py) | yt_elden | 38,53 Mbit/s | results/fps-plan-2026-11-25/work-2/headers-1440p.md:8 |
| Bitrate des 69-Bilder-Clips / des ganzen Ausschnitts | yt_fw4k | 51,97 / 31,71 Mbit/s | results/fps-plan-2026-11-25/work-2/headers-4k.md:48, results/fps-plan-2026-11-25/work-2/headers-4k-full.md:8 |
| Kachelspalten (tile_cols_log2 = 3) und Kachelzeilen | alle | 8 Spalten, 1 Zeile | results/fps-plan-2026-11-25/work-2/headers-1440p.md:10-70, results/fps-plan-2026-11-25/work-2/headers-4k.md:10-70 |
| frame_parallel_decoding_mode = 0 (Rückwärtsanpassung nach jedem Bild) | yt_elden | 533 von 533 Bildern | results/fps-plan-2026-11-25/work-2/headers-1440p.md:11 |
| Bins je Bild: Kopf / Modi+Partitionen / Koeffizienten | yt_elden | 219 / 123467 / 648153 | results/fps-plan-2026-11-25/work-2/summary.md:3 |
| Bins je Bild: Kopf / Modi+Partitionen / Koeffizienten | yt_fw4k | 221 / 346183 / 1666704 | results/fps-plan-2026-11-25/work-2/summary.md:9 |
| Transformblöcke je Bild (davon mit Koeffizienten) | yt_fw4k | 206411 (95477) | results/fps-plan-2026-11-25/work-2/summary.md:9 |
| Kostenmodell Token: je Koeffizienten-Bin + je Transformblock | alle | 65,8 + 416 Zyklen | results/fps-plan-2026-11-25/work-2/fit.md:1 |
| Kostenmodell Modi: je Modus-Bin + je Block; Rest: je Block + je Superblock | alle | 168 + 304 Zyklen; 991 + 3510 Zyklen | results/fps-plan-2026-11-25/work-2/fit.md:2-3 |
| Modell gegen Konsole, ganzer Ausschnitt (nicht im Fit) | yt_fw4k | 30,92 gegen 31,22 ms | results/fps-plan-2026-11-25/work-2/predict.md:3 |
| Durchsatz je Entropie-SPE über die Kachelzeit | yt_elden | 20,8 Mbit/s, 27,7 Mio. Bins/s | results/fps-plan-2026-11-25/work-2/fit.md:18 |
| Durchsatz je Entropie-SPE über die Kachelzeit | yt_fw4k | 15,4 Mbit/s, 21,0 Mio. Bins/s | results/fps-plan-2026-11-25/work-2/fit.md:24 |
| Zeitmodell, Kopie mit Zählern: Null-Token / EOB weiter / ONE-Token | alle | 78 / 80 / 165 Zyklen | results/fps-plan-2026-11-25/work-2/w2_spusim.md:3-5 |
| Zeitmodell, Kopie ohne Zähler: Null-Token / EOB weiter / ONE-Token | alle | 73 / 53 / 166 Zyklen | results/fps-plan-2026-11-25/work-2/w2_spusim.md:6-8 |
| Sprungstrafe je Bild heute (ungehintete genommene Sprünge der drei Entscheidungen) | yt_elden | 4,94 Mio. Zyklen | results/fps-plan-2026-11-25/work-2/predhint.md:3 |
| Anteil EOB-Ende / nicht null / größer als ONE an den drei Entscheidungen | yt_elden | 0,217 / 0,507 / 0,330 | results/fps-plan-2026-11-25/work-2/outcomes.md:3 |
| Ungleichgewicht der beiden SPEs (Simulation der Kachelvergabe) | yt_fw4k | 5,3 % | results/fps-plan-2026-11-25/work-2/sim_tiles.md:9 |
| Kachelzeit mit 3 bzw. 4 Entropie-SPEs gegenüber 2 (Simulation) | alle | 0,68-0,73 bzw. 0,52-0,54 × | results/fps-plan-2026-11-25/work-2/sim_tiles.md:3-10 |
| Bitrate bei Entropie-Last 1,0 (heute, 2 SPEs) | yt_elden | 40,5-40,9 Mbit/s | results/fps-plan-2026-11-25/work-2/limits.md:3-4 |
| Bitrate bei Entropie-Last 1,0, ganzer Ausschnitt | yt_fw4k | 28,3-28,9 Mbit/s | results/fps-plan-2026-11-25/work-2/limits.md:15-16 |
| Records je Bild: Mittel / größtes; Records je Sekunde | yt_elden | 665 / 3829 KB; 45,4 MB/s | results/fps-plan-2026-11-25/work-2/records.md:3 |
| DMA-Warten je Bild: Datenstrom / Records / Vektoren (alte Messung, Version 1.1, 1 SPE) | karts_1440p60_12M | 0,0008 / 0,0041 / 0,1365 ms | results/vp9-20261107-201518.log:532 |
| Lokaler Speicher belegt (Text + Daten + bss) | - | 250960 von 262144 Byte | results/fps-plan-2026-11-25/work-2/spu-size.txt:3 |
| Stapelbedarf der Entropie-SPU | - | 7,1 KB | results/Entropie-Stufe-3.68-2026-11-11.md:112 |
| PPU als Entropie-Arbeiter: 1 Thread / 2 Threads zusammen | - | 0,71 / 0,91 × SPU-Tempo | results/VP9-Stand-2026-11-09-Uebergabe.md:331-332 |
| 8 statt 4 Kachelspalten mit 2 Entropie-SPEs (Diagnose-Clip, eigene Kodierung) | hard_1440p60_18M_tc8 | +1,3 % Bilder/s | results/VP9-Sondertest-8-Kachelspalten-2026-11-10.md:13 |
| TEE Vanced schaltet 1440p herunter: SPEs allein / mit RSX | - | 15 / 30 Mbit/s | results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:63, results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:65 |
| TEE Vanced: busy 1440p60-Szene (Elden-Ring-DLC), eine halbe Minute | - | 27-37 Mbit/s | results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:139 |
| TEE Vanced, erstes 4K-Setup mit RSX: Entropie-Pool je SPE (OUT_CAP 5 MB) | - | 6 MB | results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:155, ps3/source/tee_vp9.c:244 |
| Bilder ohne Nachfolger: Anteil an Bytes / an Bins; Folgebilder mit Vektoren des Vorbilds, ganzer Ausschnitt | yt_fw4k | 0,09 / 0,28 %; 109 von 109 | results/fps-plan-2026-11-25/work-2/skippable.md:6 |

## Engpässe

### Wie die Stufe heute arbeitet

1. **PPU, App-Thread:** `tvp9_feed` zerlegt Superframes in einzelne Bilder. Es legt jedes Bild 128-Byte-ausgerichtet
   in den Eingangsring (`ps3/source/tee_vp9.c:434-501`). Köpfe parst der PPU nicht, er prüft nur die Größe des
   Schlüsselbilds.
2. **PPU, Decoder-Thread:** `advance` gibt bis zu `lead` = 3 Bilder voraus aus (`DEPTH` 3, `tee_vp9.c:30`,
   `tee_vp9.c:1247-1305`).
   - Jedes Bild geht an **beide** Entropie-SPEs (`parts` = 2, gleiche `fseq`).
   - Jede SPE bekommt einen Platz in ihrem eigenen Records-Pool. Reserviert wird OUT_CAP: 4,5 MB bis 2560 × 1472,
     darüber 5 MB. Der Pool fasst bei 1440p 13,5 MB, bei 4K 10 MB (`tee_vp9.c:243-247`).
   - TEE Vanced setzt im ersten 4K-Setup mit RSX nur 6 MB je SPE
     (`results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:155`). Dann passt neben einem
     reservierten Bild (5 MB) kein zweites. Die SPE hat kein Bild in der Warteschlange und wartet nach jeder Antwort
     auf den PPU. Dieses Setup ist laut TEE Vanced nicht gemessen (`video-player.c:153`).
3. **SPU, Köpfe:** Beide SPEs parsen den unkomprimierten und den komprimierten Kopf selbst (`ps3/spu/source/main.c:456`,
   `common/vp9_parse.c:2892-2931`). Das kostet etwa 0,05 ms (alte Messung, `results/vp9-20261107-201518.log:532`)
   und nur 219-1634 Bins je Bild.
4. **SPU, Kacheln:** Die Kachelspalten sind nach Bytes sortiert, die größte zuerst. Ein gemeinsamer atomarer Zähler gibt
   die nächste Spalte an die SPE, die zuerst frei ist (`common/vp9_parse.c:2936-2990`,
   `ps3/spu/source/main.c:418-436`).
5. **SPU, je Kachel:**
   - Der Datenstrom kommt über einen DMA-Ring aus 4 × 4 KB, bis zu 3 Stücke im Voraus (`main.c:63-127`).
   - Die Vektoren des Vorbilds werden je Superblock einen Superblock voraus geholt (1 KB), die eigenen ebenso
     hinausgeschrieben (`main.c:200-248`).
   - Die Records gehen über zwei 4-KB-Puffer per DMA hinaus (`main.c:145-177`), dazu je Kachel die Zeilen-Offsets
     (`main.c:255-270`).
6. **SPU, je Block** (`common/vp9_parse.c:2446-2568`):
   - Partition, Modus-Infos, Vektoren mit Kandidatensuche und der Record-Kopf;
   - danach die Transformblöcke mit `decode_coefs`. Den Leser gibt es zweimal, mit und ohne Zähler
     (`vp9_parse.c:2519`).
   - Mitgezählt wird nur bei `count_enabled` (`vp9_parse.c:2917`).
7. **SPU, Bildende:** `xchg_counts` ist ein Treffpunkt, an dem beide SPEs aufeinander warten (`main.c:339-371`).
   - Bei Rückwärtsanpassung tauschen sie dabei ihre Zählwerte (13 KB) und addieren sie.
   - Danach rechnen beide dieselbe Anpassung (`finish_frame`, `vp9_parse.c:3034-3061`). Dann folgen Ergebnis und
     Ereignis an den PPU (`main.c:575-583`).
8. **PPU, danach:** `take_frame` arbeitet, sobald beide SPEs geantwortet haben (`tee_vp9.c:911-1133`).
   - Es prüft den Status und `show_existing` und entscheidet über das Auslassen (`tee_vp9.c:957`).
   - Es sucht Bildpuffer und Task.
   - `rows_order` kopiert alle Records in Superblock-Zeilen-Reihenfolge in den Task-Puffer (`tee_vp9.c:797-883`).
   - Records: 195-2412 KB je Bild, 13-87 MB/s, davon 28-61 % Koeffizienten-Paare
     (`results/fps-plan-2026-11-25/work-2/records.md:3-10`).

### Was zwischen Bildern seriell ist

- **Bei allen Zielclips** ist `refresh_frame_context` = 1 und `error_resilient_mode` = 0.
- **Rückwärtsanpassung** (`frame_parallel_decoding_mode` = 0) haben yt_elden, yt_forest4k und yt_fw4k
  (`work-2/headers-1440p.md:11`, `work-2/headers-4k-full.md:11`, `work-2/headers-4k-full.md:31`).
  - Ein Bild mit demselben `frame_context_idx` wie sein Vorgänger braucht dessen ganze Anpassung, also beide
    SPE-Hälften. Das ist streng seriell.
  - Bei yt_elden haben 427 von 533 Bildern Index 0, die versteckten ARF Index 1 und die Overlays Index 2
    (`work-2/summary.md:14`).
  - Denselben Index wie ihr Vorgänger haben bei yt_elden 371 von 533 Bildern, im ganzen Feuerwerk-Ausschnitt 395
    von 728 (`work-2/samectx.md:3-7`).
- **Nur Vorwärts-Updates** (`= 1`) haben die übrigen fünf Clips. Dort ist der Kontext nach dem komprimierten Kopf
  des Vorbilds fertig.
- **Vektoren des Vorbilds:** `use_prev_frame_mvs` = 1 gilt bei yt_elden in 476 von 533 und bei yt_fw4k in 67 von
  81 Bildern (`work-2/summary.md:14`, `work-2/summary.md:20`). Gebraucht werden dabei nur die Vektoren des gleichen
  Superblocks.
- **Treffpunkt je Bild:** Das 2-SPE-Protokoll trifft sich nach jedem Bild, auch ohne Zählwerte. Der Grund sind der
  Zähler je Bild und die Vektoren (`main.c:333-338`).

### Wo die Zeit bleibt

Summe beider SPEs je Bild, aus EFAST:

| Anteil | yt_elden (28,70 ms) | yt_fw4k (102,10 ms) |
|---|---|---|
| Token | 60 % | 60 % |
| Modi | 26 % | 21 % |
| Partitionen und DMA | 7 % | 9 % |
| Rest | 4 % | 4 % |
| Zählertausch | 1 % | 5,5 % |
| Anpassung | 1 % | 0,4 % |

Bei yt_confetti machen die Modi 50 % aus (`work-2/fit.md:9`).

**Das Kostenmodell** (`work-2/fit.md:1-14`) ist über 8 Clips angepasst. Es trifft auch die ganzen 4K-Ausschnitte, die
nicht im Fit waren, auf 0,5-1,1 % (`work-2/predict.md:3-5`). Was es zeigt:
- Ein Koeffizienten-Bin kostet alles in allem 65,8 Zyklen. Die Kette des Bool-Decoders allein wären 29 Zyklen,
  verzweigungsfrei 31:
  - Bereich − 1 (2), mpyu (7), >> 8 (4), + 1 (2), << 24 (4), Vergleich (2);
  - clz (2), − 24 (2), Normieren (4).
- Der Rest geht auf drei Posten:
  - ungehintete genommene Sprünge;
  - Zähl-Erhöhungen vor der Entscheidung;
  - die Vorzeichen-Entscheidung hinter den Nachschlage-Befehlen (siehe die Pfade unten).
- **Je Transformblock** fallen außerhalb der Schleife 416 Zyklen an. Im Code sind das grob 150-180 Befehle je
  Transformblock: Vorspann von `decode_coefs`, Kontexte, Record-Kopf und Nachspann. In der Disassemblierung stehen
  dafür statisch 617 + 121 + 46 Befehle in beiden Kopien (`work-2/spu/decode_block-annot.txt`).
  - Bei yt_fw4k mit 206411 Transformblöcken je Bild sind das 26 % der Entropie-SPU-Zeit, bei yt_elden 13 %.
- **Ein Modus-Bin** kostet 168 Zyklen, also gut 2,5-mal so viel wie ein Koeffizienten-Bin. Darin stecken die
  Kandidatensuche, der Aufruf von `read_mv_fn` und die Ablage. Die Regression schreibt den Bins dabei auch Arbeit je
  Block zu.
- **Je Superblock** fallen 3510 Zyklen an: Fenster kopieren, `above3` und Vektor-DMA. Das sind bei 1440p 3,5 %
  (yt_elden) bis 9 % (yt_costarica) und bei den 4K30-Clips 2 % (yt_fw4k) bis 7 % (yt_london4k) der
  Entropie-SPU-Zeit.
- **Das DMA-Warten** ist klein: Datenstrom 0,0008 ms, Records 0,0041 ms, Vektoren 0,14 ms je Bild. Diese Messung ist
  alt (Version 1.1, `results/vp9-20261107-201518.log:532`). Das SPU-Programm von heute meldet DMA nur zusammen mit
  den Partitionen.

**Die heißen Pfade im Zeitmodell** (Kopie mit Zählern, `work-2/w2_spusim.md:3-8`):
- Ein Null-Token kostet 78 Zyklen, eine EOB-Prüfung mit „weiter“ 80 und ein ONE-Token mit Vorzeichen 165. Je 18
  davon sind die Strafe für den häufigen Ausgang, der als genommener Sprung ohne Hinweis angelegt ist.
- Ohne Zähler kostet die EOB-Prüfung 53 Zyklen.
- Im ONE-Pfad sind Bereich und Wert nach Takt 82 fertig. Die Vorzeichen-Entscheidung beginnt trotzdem erst bei Takt
  130, denn die Nachfüll-Prüfung `brz $31` steht am Ende des Grundblocks hinter den Nachschlage-Befehlen. Die SPU
  gibt in Reihenfolge aus.
- Das erklärt die offene Frage aus 3.68, warum das Nachschlagen vor dem Vorzeichen den Clips mit Zählern kaum half
  (`results/Entropie-Stufe-3.68-2026-11-11.md:104-105`): Dort verzögert zusätzlich die Zähl-Erhöhung jede
  EOB-Entscheidung.

### Kachel-Parallelität

- Alle Zielclips haben 8 Kachelspalten (`work-2/headers-1440p.md:10-70`, `work-2/headers-4k.md:10-70`).
- **Mit 2 SPEs** liegt das Ungleichgewicht bei 1,0-2,3 %, nur bei yt_fw4k bei 5,3 % (`work-2/sim_tiles.md:3-10`).
- **Bessere Vergabe:** Eine Vergabe nach geschätzter Arbeit statt nach Bytes bringt nichts (`work-2/sim_order.md:3-10`).
  - Eine feste Teilung nach Bytes hilft nur yt_fw4k (−4,3 %) und schadet den anderen um bis zu +2,7 %
    (`work-2/sim_part.md:3-10`).
  - Auch eine Wahl je Bild nach den Bytes ist unzuverlässig (`work-2/sim_hybrid.md:3-10`).
- Eine Spalte ist nicht teilbar: ein Bool-Decoder, oben nach unten.
- **Mit 3 SPEs** wäre die Kachelzeit 0,68-0,73-mal so lang, mit 4 SPEs 0,52-0,54-mal (`work-2/sim_tiles.md:3-10`).

### Durchsatz und Bitraten-Grenzen

- **Je Entropie-SPE heute** (Kachelzeit): yt_elden 20,8 Mbit/s bzw. 27,7 Mio. Bins/s, yt_fw4k 15,4 Mbit/s bzw.
  21,0 Mio. Bins/s, yt_confetti nur 10,7 Mbit/s (`work-2/fit.md:18-25`).
- **Mbit/s sind kein festes Maß der Arbeit.** Bei wenig Bits je Block überwiegen die Kosten je Block und je
  Superblock.
- **Last** heißt: Sekunden Entropie je Sekunde Video, gemessen im Player-Tempo.
  - yt_elden 0,96, yt_fw4k (ganzer Ausschnitt) 1,10, yt_forest4k 0,69, yt_london4k 0,53 (`work-2/predict.md:3-6`).
  - Zum Vergleich die Pixel-Stufe (4 SPEs, ideal parallel gerechnet): yt_elden 1,12 ohne und 0,96 mit RSX;
    yt_forest4k 1,10 ohne RSX; yt_fw4k 1,41 ohne und 1,31 mit RSX. Das folgt aus den Pixel-ms der Messwerte.
- **1440p60:**
  - Die Entropie wird ab 40,5-40,9 Mbit/s zum Engpass (Inhalt wie yt_elden, `work-2/limits.md:3-4`).
  - Mit Reserve (Last 0,9) liegt die Grenze bei 35,7-36,2 Mbit/s.
  - Für 42 Mbit/s braucht es das 1,02-1,14-Fache.
  - Hochgerechnete ruhige Clips haben ihre Grenze bei 22-42 Mbit/s (`work-2/limits.md:5-10`). Das ist unsicher, weil
    sie bei hoher Bitrate anders kodiert wären.
  - Mit RSX sind bei yt_elden beide Stufen zu etwa 95 % belegt. Der Durchsatztest bleibt deshalb bei 59,6 Bilder/s.
- **4K30:**
  - Die Entropie wird zum Engpass ab 28,3-28,9 Mbit/s (Inhalt wie yt_fw4k), 32,5-36,4 (wie yt_forest4k) bzw.
    35,6-42,0 Mbit/s (wie yt_london4k) (`work-2/limits.md:11-16`).
  - Bei 44 Mbit/s liegt die Last bei 1,04-1,49. Nötig ist also das 1,04-1,49-Fache, für Last 0,9 das 1,16-1,66-Fache.
  - Die Pixel-Stufe bremst bei 4K30 viel früher: TEE Vanced schaltet bei 16 Mbit/s herunter (`video-player.c:120`).

### Engpässe in einem Satz je Fall

- **1440p60, Inhalt wie yt_elden:** Entropie und Pixel (mit RSX) sind beide zu 95-96 % belegt. Jedes Prozent
  Entropie-Tempo gibt der Kette Luft. Ab etwa 40,7 Mbit/s ist die Entropie allein zu langsam.
- **4K30, Inhalt wie yt_fw4k:** Die Entropie ist mit Last 1,10 schon bei 31,7 Mbit/s zu langsam, die Pixel-Stufe mit
  1,31-1,41 noch mehr. Das Auslassen hilft der Entropie nicht (`results/Auslassen-2026-11-21.md:86-89`).
- **4K30, Inhalt wie yt_forest4k und yt_london4k:** Die Entropie hat Luft (Last 0,53-0,69). Engpass ist die
  Pixel-Stufe.
- **Bilder ohne Nachfolger:** Ihre Entropie auslassen ist nicht erlaubt.
  - Das nächste Bild liest ihre Vektoren: `use_prev_frame_mvs` ist nach jedem solchen Bild gesetzt.
  - Bei Rückwärtsanpassung braucht es auch ihre Zählwerte.
  - Lohnen würde es sich auch nicht: Sie sind 0,05-0,36 % der Bytes und 0,16-0,49 % der Bins. Das Folgebild nutzt
    ihre Vektoren in allen Fällen, z. B. 52 von 52 bei yt_elden (`work-2/skippable.md:3-7`).
  - Records muss man für sie nicht schicken, aber das Warten auf Record-DMA ist ohnehin fast null.
- **Lokaler Speicher:** Er ist die Schranke für jede Code-Maßnahme. Belegt sind 250960 von 262144 Byte, der Stapel
  braucht 7,1 KB. Es bleiben etwa 4 KB.
  - Platz freimachen ließe sich vor allem an zwei Stellen (`work-2/spu-size.txt:5-34`):
    - `read_mv_fn` hat 31 eingebettete Nachfüll-Stellen. Mit der gemeinsamen Nachfüll-Funktion spart das etwa 6 KB.
    - `__udivdi3` (2,4 KB, 64-Bit-Division) wird nur von der Anpassung gerufen.

## Maßnahmen

| Nr | Maßnahme | Ziel | Gewinn | Aufwand | Risiko | Beleg | Quelle |
|---|---|---|---|---|---|---|---|
| M2.1 | Zähl-Erhöhungen der Kopie mit Zählern hinter die Entscheidungen legen (EOB-Zähler, Token-Zähler) | beide | Entropie −2 bis −4 % (yt_elden, yt_forest4k, yt_fw4k); 0 % bei den Streams ohne Anpassung | klein | GCC ordnet zurück; nur Streams mit frame_parallel_decoding_mode = 0 | modelliert: EOB-Prüfung 80 statt 53 Zyklen im Zeitmodell | results/fps-plan-2026-11-25/work-2/w2_spusim.md:4 |
| M2.2 | Vorzeichen-Entscheidung und Nachschlagen der nächsten Position in einen Grundblock: Nachfüll-Prüfung einmal je Koeffizient vor dem Nachschlagen | beide | Entropie −2,5 bis −4,5 % (yt_elden, yt_fw4k, yt_london4k) | mittel | Planung des Compilers schwer zu steuern; Nachfüll-Garantie muss für Vorzeichen und nächste Entscheidung reichen | modelliert: Vorzeichen beginnt 48 Zyklen nach Bereitschaft | results/fps-plan-2026-11-25/work-2/w2_spusim_trace.txt:100-231 |
| M2.3 | Sprünge der drei Entscheidungen neu anlegen: häufiger Ausgang fällt durch, oder Hinweis je Entscheidung nach ihrer Wahrscheinlichkeit (hbr auf indirekten Sprung) | beide | Entropie −1 bis −3 % (alle Clips) | mittel | asm goto bzw. Inline-Assembler nötig; Mehrbefehle fressen Teil des Gewinns | modelliert: Strafe 4,94 statt 1,94 Mio. Zyklen je Bild bei yt_elden | results/fps-plan-2026-11-25/work-2/predhint.md:3 |
| M2.4 | Koeffizienten-Schleife als handgeplanter SPU-Assembler-Kern (beide Kopien), mit M2.1-M2.3, 128-Bit-Fenster des Bool-Decoders und Doppelausgabe im Null-Lauf | beide | Entropie −8 bis −18 % (yt_elden, yt_fw4k), schließt M2.1-M2.3 ein | großer Umbau | Bitgenauigkeit nur auf der Konsole bzw. in RPCS3 prüfbar; Wartung; lokaler Speicher | geschätzt: Kette 29-31 Zyklen je Bin gegen 65,8 gemessen | results/fps-plan-2026-11-25/work-2/fit.md:1 |
| M2.5 | Weniger Arbeit je Transformblock: leerer Block nach der ersten EOB-Entscheidung ohne vollen Vorspann, eigene 4×4-Fassung; Platz dafür aus read_mv_fn (gemeinsame Nachfüll-Funktion) | beide | Entropie −1,5 bis −3 % (yt_elden), −3 bis −7 % (yt_fw4k) | mittel | lokaler Speicher (4 KB Reserve); Stapel | geschätzt; Anteil modelliert: 416 Zyklen je Transformblock, 110934 leere je Bild bei yt_fw4k | results/fps-plan-2026-11-25/work-2/summary.md:9 |
| M2.6 | Modus-Seite: Vektorlesen mit gemeinsamer Nachfüll-Funktion, Kandidatensuche mit 128-Bit-Vergleichen, Ablage ohne Schleifen, Superblock-Fenster als Ring statt Kopie | beide | Entropie −2 bis −6 % (yt_elden), −5 bis −11 % (yt_confetti) | mittel | Regeln der Kandidatensuche verwickelt (Bitgenauigkeit); 3.23d: Suche nur 13 % der Modus-Zeit | geschätzt: 168 Zyklen je Modus-Bin, 3510 je Superblock | results/fps-plan-2026-11-25/work-2/fit.md:2-3 |
| M2.7 | Anpassung billiger: 32-Bit- statt 64-Bit-Division in get_prob (Zähler bleiben unter 2^24) | beide | Entropie −0,3 bis −1 % (yt_elden, yt_forest4k, yt_fw4k); 2,4 KB lokaler Speicher frei | klein | Überlauf nur theoretisch, Grenze im Code festhalten | geschätzt: Anpassung 0,18-0,21 ms je Bild, meist Division | results/ps3-161-vp9-20261111-155828-efast-368b.log:19 |
| M2.8 | Drei Entropie-SPEs je Bild (Protokoll für N Teile: Zählertausch als Summe, Treffpunkt für N; der Kachelzähler passt schon) | beide | Entropie-Wandzeit −27 bis −32 % (Simulation, alle Clips); ohne M2.9 heute 0 fps, weil die Pixel-Stufe eine von 4 SPEs verliert | mittel | Pixel-Stufe −25 %; ein Records-Pool mehr (K3: +10 MB bei 4K) | modelliert: Simulation der Kachelvergabe | results/fps-plan-2026-11-25/work-2/sim_tiles.md:3-10 |
| M2.9 | SPEs mit wechselnder Rolle: jede SPE nimmt Entropie- oder Pixel-Aufträge, je nach Warteschlange (residenter Lader, Zustand der Entropie über den Hauptspeicher) | beide | +1 bis +3,5 fps yt_elden (SPEs allein), +1 bis +3 fps yt_forest4k (SPEs allein); mit RSX bei yt_elden etwa 0 fps | großer Umbau | Umbau beider SPU-Programme und der Planung; Wechselkosten; Pools je Rolle | modelliert: gemessene Stufenlasten, ideale Teilung | results/ps3-161-vp9-20261121-020755.log:26 |
| M2.10 | Nächstes Bild früher beginnen, wo erlaubt: Wellenfront über die Bildgrenze mit Vektor-Fortschritt je Superblock-Zeile; bei Rückwärtsanpassung nur für Bilder mit anderem frame_context_idx | beide | Entropie −1 bis −3 % (Treffpunkt-Warten), bei yt_fw4k bis −3 % | großer Umbau | Protokoll fehleranfällig (siehe 3.43: Spalte doppelt geparst); Zähler je Bild | modelliert: Zählertausch 0,09-0,32 ms, bei yt_fw4k 2,6-3,0 ms je SPE | results/ps3-161-vp9-20261115-074232.log:32-33 |
| M2.11 | Tiefere Entropie-Vorausschau bei 1440p: DEPTH 3 auf 6 im bestehenden 13,5-MB-Pool, höchstens 2 Bilder je SPE unbeantwortet | 1440p60 | +0 bis +1,5 fps yt_elden mit RSX (Durchsatz 59,6 Bilder/s); weniger verspätete Bilder | klein | bei 4K kein Platz im Pool (dort lead 3 lassen); Überschneidung mit Bericht 4 | geschätzt: beide Stufen zu 95 % belegt, Kopplungsverlust etwa 5 % | results/ps3-161-vp9-20261115-151017.log:35 |
| M2.12 | Sprungprofil des SPU-Baus mit den YouTube-Zielclips neu messen (yt_elden, yt_blizzard, yt_confetti, yt_costarica, die 4K-Clips) statt mit den eigenen harten Kodierungen | beide | Entropie −0 bis −2 % (alle Clips) | klein | Größe des Programms kann sich um einige hundert Byte ändern (lokaler Speicher) | geschätzt: der PB-Bau brachte 3.52 −6,5 %, sein Profil enthält keinen der Clips mit Anpassung oder 4K | tools/pb_profile.sh:13-14 |

### Details

**M2.1 – Zähl-Erhöhungen hinter die Entscheidungen.**
- **Was sich ändert:** In `decode_coefs` (`common/vp9_parse.c:2182-2193`) steht `eob_counts[pr - pbase]++` vor
  `vp9_read_e`. Ebenso stehen die `COEF_COUNT`-Erhöhungen vor dem Nachschlagen. Beide wandern hinter die Entscheidung,
  bzw. in die beiden Nachfolger-Blöcke.
- **Warum es spart:** Die SPU gibt in Reihenfolge aus. Die Kette Laden-Drehen-Addieren-Mischen-Speichern (6 Befehle,
  16 Takte Latenz) hält heute die Entscheidung auf. Das Zeitmodell zeigt 80 statt 53 Zyklen je EOB-Prüfung
  (`work-2/w2_spusim.md:4`, `work-2/w2_spusim.md:7`) und 78 statt 73 je Null-Token.
- **Die Schätzung:** Sie nimmt an, dass hinter der Entscheidung 15-25 der 27 Zyklen frei werden und 3-5 je Null-Token.
  - yt_elden: 132738 EOB-Prüfungen und 100816 Null-Token je Bild (`work-2/summary.md:14`). Das sind 2,3-3,8 Mio.
    Zyklen = 0,72-1,20 ms von 28,70 ms SPU-Zeit, also −2,5 bis −4,2 %.
  - yt_fw4k: 7,6-12,6 Mio. Zyklen, −2,3 bis −3,9 %. yt_forest4k: −2,0 bis −3,3 %.
- **Bitgenau prüfen:**
  - am Mac `mac/vp9parse -r` über alle Clips gegen die vorhandenen `.ref`-Dateien;
  - danach `tools/pb_profile.sh` neu laufen lassen, denn `common/vp9_parse_pb.c` muss zum Quelltext passen;
  - auf der Konsole EFAST mit den `.ref`-Dateien (jedes Bild); dann der Baustein-Test (jedes Bild gegen ffmpeg).
- **Wechselwirkung:** M2.4 enthält M2.1. Die Arbeit ist klein und unabhängig, deshalb lohnt sie zuerst. Sie bestätigt
  auch das Zeitmodell.

**M2.2 – Vorzeichen und Nachschlagen in einem Grundblock.**
- **Was sich ändert:** Im ONE- und im Größer-Pfad von `decode_coefs` (`common/vp9_parse.c:2263-2283`) beendet die
  Nachfüll-Prüfung von `vp9_read_bit_m` den Grundblock. GCC kann die Vorzeichen-Befehle (gerade Pipeline) deshalb
  nicht zwischen die Nachschlage-Befehle (ungerade Pipeline: Laden, Drehen, Mischen) legen.
- **Abhilfe:** Eine einzige Nachfüll-Prüfung je Koeffizient vor dem Nachschlagen. Sie muss genug Bits für das
  Vorzeichen (es verschiebt um höchstens 1 Bit) und die nächste EOB-Entscheidung zusichern: `count` ≥ 1 statt ≥ 0
  nach dem Normieren der ONE-Entscheidung. Das Vorzeichen und die nächste EOB-Entscheidung lesen dann ohne eigene
  Prüfung. Die `VP9_KEEP`-Sperren (`vp9_parse.c:2275-2278`) müssen erhalten
  bleiben oder neu gesetzt werden.
- **Warum es spart:** Im Zeitmodell sind Bereich und Wert bei Takt 82 fertig. Die Vorzeichen-Entscheidung beginnt
  aber erst bei Takt 130 und endet bei 161 (`work-2/w2_spusim_trace.txt:100-231`). Gut verschränkt endet sie um Takt
  115-130.
- **Die Schätzung:** 30-40 Zyklen je Koeffizient ungleich null.
  - yt_elden: 103884 je Bild → 3,1-4,2 Mio. Zyklen = −3,4 bis −4,5 %.
  - yt_fw4k: 271546 → −2,5 bis −3,3 %. yt_london4k: 91399 → −2,6 bis −3,5 %. yt_confetti nur etwa −1,3 %.
- **Bitgenau prüfen:** wie M2.1. Die Änderung ist C-Code und läuft am Mac mit, die Mac-`.ref` fängt Logikfehler ab.
- **Zum Nachfüllen:** Ein früheres Nachfüllen ändert keine Entscheidung, auch nicht am Kachelende, wo der langsame Weg
  Nullen liefert (`common/vp9_parse.c:167-186`). `bool_bits_used` und damit die Prüfung auf Überlesen
  (`VP9_E_TILE_OVERREAD`) bleiben gleich.
- **Voraussetzung:** Lokaler Speicher; die Kopie wird eher kleiner.

**M2.3 – Sprünge der drei Entscheidungen neu anlegen.**
- **Heute:** „Block geht weiter“ (57-78 % der EOB-Prüfungen), „ONE“ (58-79 %) und bei der Null-Prüfung „null“ sind
  genommene Sprünge ohne Hinweis. Das kostet je 18 Zyklen.
  - Die Anteile stehen in `work-2/outcomes.md:3-10`. Bei yt_elden ist die Null-Prüfung ein Münzwurf (0,507), bei
    yt_fw4k ist „nicht null“ häufiger (0,669).
  - Im Bau stecken die Wahrscheinlichkeiten 0,347, 0,433 und 0,239 (`common/vp9_parse_pb.c:2185`,
    `common/vp9_parse_pb.c:2191`, `common/vp9_parse_pb.c:2210`). Sie stammen aus drei eigenen Kodierungen und drei
    YouTube-Clips, ohne yt_elden und ohne 4K (`tools/pb_profile.sh:13-14`); siehe M2.12.
- **Zwei Wege:**
  - (a) Die Blöcke so anlegen, dass der häufigere Ausgang durchfällt, mit `asm goto` für die drei Entscheidungen. Das
    spart bei yt_elden 0,62 ms je Bild (2,2 %), bei yt_fw4k 0,9 % (`work-2/outcomes.md:3-10`).
  - (b) Je Entscheidung den Hinweis nach ihrer Wahrscheinlichkeit setzen. Ist `prob` < 128, ist eine 1 wahrscheinlicher.
    Technik: indirekter Sprung `bi` auf ein mit `selb` gewähltes Ziel, `hbr` darauf. Die Wahrscheinlichkeit liegt
    schon eine Position vorher bereit.
- **Wie oft Weg (b) daneben läge:** in 13-31 % der Entscheidungen. Die Strafe fiele bei yt_elden von 4,94 auf 1,94
  Mio. Zyklen je Bild, also −3,3 %; bei yt_fw4k −1,7 %, bei yt_blizzard −3,1 % (`work-2/predhint.md:3-10`).
- **Abzug:** 3-4 Zusatzbefehle je Entscheidung, deshalb −1 bis −3 %.
- **Vorher prüfen:** ob `hbr` mit Registerziel auf der Konsole wirklich keine Strafe kostet, mit einem
  Mikro-Benchmark (`JOB_MICRO` gibt es).
- **Bitgenau:** Die Logik ändert sich nicht. Prüfen mit EFAST `.ref` und dem Baustein-Test. Die Hinweise sind
  SPU-Code, für den es kein Mac-Modell gibt.

**M2.4 – Koeffizienten-Schleife als Assembler-Kern.**
- **Was sich ändert:** `decode_coefs` in beiden Kopien als `.s` bzw. Inline-Assembler, mit der Schnittstelle von heute
  (`common/vp9_parse.c:2139-2311`).
- **Was hinzukommt:**
  - M2.1-M2.3;
  - ein Bool-Decoder-Wert im ganzen 128-Bit-Register: Normieren mit einem `shlqbi` (≤ 7 Bits), Vergleich nur im
    obersten Wort, Nachfüllen alle 10-12 Bytes statt etwa alle 32 Bins;
  - planvolle Doppelausgabe im Null-Lauf (heute 58 Befehle in 60 Takten ohne Strafe, die Kette braucht 29).
- **Die Schätzung:** M2.1-M2.3 zusammen ergeben −5 bis −11 %. Dazu kommen Null-Lauf (−1 bis −3 %), schlankerer
  ONE-Pfad (−2 bis −4 %) und Nachfüllen (−0,5 bis −1 %). Das ergibt −8 bis −18 %. Es ist nicht gemessen.
- **Zum Vergleich:** 3.66 → 3.68 brachte auf C-Ebene −18 bis −30 % Token-Zeit
  (`results/Entropie-Stufe-3.68-2026-11-11.md:5-6`).
- **Was nicht hilft:**
  - Ein verzweigungsfreier Leser für alles: 3.17 war bei den Token 7,6 % langsamer.
  - Token-Tabellen: Der Baum ist schon ausgeschrieben, und jedes Bin hängt vom vorigen ab.
- **Bitgenau prüfen:**
  - am Mac ist es nicht prüfbar (`mac/spu_sim` baut nicht);
  - zuerst in RPCS3 mit `.ref` (tools/rpcs3_run.sh, nur Records, keine Zeiten);
  - dann EFAST auf der Konsole mit allen Clips, dann der Baustein-Test.
- **Risiken:** Wartung, denn jede Änderung am Leser muss zweimal gemacht werden.
- **Voraussetzung:** Lokaler Speicher. Ein Kern ist eher kleiner als GCCs zwei Kopien.

**M2.5 – Weniger Arbeit je Transformblock.**
- **Was sich ändert:** In `read_tokens`/`decode_coefs` (`common/vp9_parse.c:2314-2400`) läuft zuerst die erste
  EOB-Entscheidung. Sie braucht nur `w = pbase[ctx]`.
  - Erst wenn der Block Koeffizienten hat, folgt der volle Vorspann: Scan, Nachbarn, nächste Wahrscheinlichkeiten.
    Das sind statisch 121 Befehle in beiden Kopien zusammen, etwa 60 je Kopie.
  - Dazu eine eigene Fassung für 4×4, in der Konstanten gefaltet sind: `max_eob` 16, `dq_shift` 0, drei Tabellen.
- **Warum es spart:** Im Modell kostet ein Transformblock 416 Zyklen außerhalb der Schleife.
  - yt_fw4k hat 206411 je Bild, davon 110934 leere und 161053 der Größe 4×4 (`work-2/summary.md:9`,
    `work-2/summary.md:31`).
  - Angenommen, ein leerer Block spart 100-200 Zyklen: yt_fw4k 3,5-7,0 ms je Bild = −3,4 bis −6,8 %, yt_elden (13446
    leere) −1,5 bis −2,9 %, yt_forest4k −2 bis −4 %.
- **Platz:** Die 4×4-Fassung kostet 1-2,5 KB lokalen Speicher, die Reserve ist etwa 4 KB. Den Platz bringt
  `read_mv_fn`: Mit `bool_fill_far` an den 31 Nachfüll-Stellen sind es etwa 6 KB (`work-2/spu-size.txt:18`,
  `work-2/spu-size.txt:23`). Das kostet kaum Tempo: Nachgefüllt wird etwa alle 30 Bins, und über die gemeinsame
  Funktion kostet das etwa 30 Zyklen mehr (`common/vp9_parse.c:310-315`).
- **Bitgenau prüfen:** wie M2.1. Die Änderung ist C-Code, also läuft die Mac-`.ref` mit. Danach `tools/pb_profile.sh`
  und der Stapel-Check mit `results/analyse-werkzeuge-2026-11-09/su.sh`.

**M2.6 – Modus-Seite.**
- **Was sich ändert** (`common/vp9_parse.c:1489-1591`, `vp9_parse.c:1639-1737`, `vp9_parse.c:2080-2091`,
  `vp9_parse.c:2529-2554`, `vp9_parse.c:2571-2603`):
  - `read_mv_fn` mit gemeinsamer Nachfüll-Funktion (gehört zu M2.5);
  - `find_mv_refs`: die bis zu 8 Nachbarn je Referenz mit Byte-Vergleichen im 128-Bit-Register und `gb`/`clz` statt
    Schleife mit Sprüngen;
  - die Ablage von Fenster und Vektoren für große Blöcke mit Quadwort-Stores ohne Schleife je 8×8;
  - das Superblock-Fenster als Ring statt 3 Spalten und 3 Zeilen zu kopieren (`sb_begin`, `sb_rows_out`).
- **Die Schätzung:** Laut 3.52 gehen von der Modus-Zeit 31 % auf das Vektorlesen, 19 % auf Referenz, Modus und
  Filter, 17 % auf den Kopf, 16 % auf Intra und Ablage und 16 % auf die Suche
  (`results/Entropie-Stufe-3.52-2026-11-11.md:85-93`).
  - Laut 3.23d sind es nur 13 % für die Suche, „kein Hebel“ (`results/VP9-Stand-2026-11-09-Uebergabe.md:241`).
  - Ich rechne mit −10 bis −20 % der Modus-Zeit und −30 bis −50 % der Superblock-Kosten. Das ergibt yt_elden −2 bis
    −6 % und yt_confetti −5 bis −11 %, wo Modi 50 % ausmachen.
- **Bitgenau prüfen:** C-Code, Mac-`.ref` über alle Clips; die Kandidatensuche ist die heikelste Stelle. Dann EFAST
  und der Baustein-Test.

**M2.7 – Anpassung billiger.**
- **Was sich ändert:** `get_prob` (`common/vp9_parse.c:2753-2758`) teilt heute 64-bittig. Auf der SPU ist das ein
  Aufruf von `__udivdi3` (2,4 KB), etwa 1900-mal je Bild mit Anpassung.
- **Warum 32 Bit reichen:** Die Zähler je Kontext bleiben unter 2^24, denn ein 4K-Bild hat höchstens 12,5 Mio.
  Koeffizienten-Entscheidungen. Damit passt `num` × 256 in 32 Bit.
- **Die Schätzung:** Die Anpassung kostet 0,18-0,21 ms je Bild
  (`results/ps3-161-vp9-20261111-155828-efast-368b.log:19`, `results/ps3-161-vp9-20261115-074232.log:20`). Sie
  dürfte um 30-70 % sinken, das sind −0,3 bis −1 % der Bildzeit.
- **Dazu:** 2,4 KB lokaler Speicher werden frei. Die Antwort an den PPU vor der Anpassung zu schicken bringt keinen
  Durchsatz, nur 0,2 ms Latenz.
- **Bitgenau prüfen:** Mac-`.ref` über yt_elden, yt_forest4k und yt_fw4k, denn nur diese passen an. Dann EFAST.

**M2.8 – Drei Entropie-SPEs je Bild.**
- **Was sich ändert:**
  - `xchg_counts` (`ps3/spu/source/main.c:339-371`) arbeitet mit `other = me ^ 1`. Daraus wird ein Treffpunkt für N
    und eine Summe über N-1 Zählwert-Sätze; der Ring fasst einen Satz zur Zeit.
  - `tile_claim` passt schon.
  - `MAX_ENT` 2 → 3, `results[MAX_ENT][DEPTH]` und ein dritter Records-Pool (`ps3/source/tee_vp9.c:28`,
    `tee_vp9.c:110-111`). `rows_order` geht schon über alle `nent`.
  - `tvp9_open` nimmt heute nur 1 oder 2 Entropie-SPEs (`tee_vp9.c:1523`). Das Feld `entropy_spes` bleibt (K4), nur
    der erlaubte Bereich wächst.
- **Gewinn:** Die Simulation mit dem Modell je Kachel ergibt 0,68-0,73-mal die Kachelzeit (`work-2/sim_tiles.md:3-10`).
- **Aber:** Als feste 3 + 3 verliert die Pixel-Stufe 25 %.
  - Pixel-Last mit 3 SPEs: yt_elden mit RSX etwa 1,27, yt_fw4k 1,75-1,88. Für die Zielclips gewinnt die feste Teilung
    also nichts.
  - Sie lohnt nur zusammen mit M2.9 oder wenn Bericht 3 die Pixel-Stufe um mehr als ein Drittel beschleunigt.
- **K2:** bleibt bei 6 SPEs. **K3:** Ein Pool mehr kostet bei 1440p 13,5 MB und bei 4K 10 MB, das ist bei 4K mit RSX
  zu viel. Die Pools müssten dann geteilt werden.
- **Bitgenau prüfen:** Die Records je Kachel ändern sich nicht. Prüfen mit EFAST `.ref` und dem Baustein-Test. Der
  Fehler von 3.43 (eine Spalte doppelt) ist der Prüfstein.

**M2.9 – SPEs mit wechselnder Rolle.**
- **Was sich ändert:**
  - Jede SPE bekommt einen kleinen residenten Lader. Er holt je nach Auftrag das Entropie- oder das Pixel-Programm,
    bei 10-20 GB/s in 10-30 µs. Text und Tabellen sind etwa 142 bzw. 153 KB groß; beide Programme belegen mit Daten
    je etwa 250 KB des lokalen Speichers (`results/fps-plan-2026-11-25/work-2/spu-size.txt:3`,
    `results/fps-plan-2026-11-25/work-2/spu-size.txt:37`).
  - Der bleibende Zustand der Entropie geht nach jedem Bild in den Hauptspeicher: die vier Kontexte, Referenzgrößen,
    Loopfilter-Deltas, zusammen etwa 9 KB.
  - Der PPU vergibt Aufträge an die freie SPE, mit dem N-Teile-Protokoll aus M2.8.
- **Gewinn:** Die gemessenen Stufenlasten summieren sich so (`results/ps3-161-vp9-20261121-020755.log:26`,
  `…:78`, `…:158`):
  - yt_elden, SPEs allein: (2 × 14,39 + 67,16) ms × 533 Bilder / 7,98 s / 6 SPEs = 1,07. Das erlaubt höchstens 56
    gezeigte Bilder/s statt 52,7. Die Obergrenze ist +3,5 fps; mit Wechselkosten und dem Warten in den Pixel-Aufträgen
    rechne ich mit +1 bis +3,5 fps.
  - yt_forest4k, SPEs allein: 0,97, also bis 30 statt 26,9 (+1 bis +3 fps).
  - yt_fw4k: 1,31, also bis 23 statt 20,3. Das rettet den Clip nicht.
  - Mit RSX ist yt_elden schon ausgeglichen (0,96), dort bringt es etwa 0 fps.
- **K5:** keine RSX-Last. **K2:** 6 SPEs.
- **Bitgenau prüfen:** Die Programme bleiben die von heute. Prüfen mit dem Baustein-Test, jedes Bild gegen ffmpeg,
  mit und ohne RSX.

**M2.10 – Nächstes Bild früher beginnen.**
- **Was erlaubt ist:** Ein Bild darf beginnen, wenn drei Bedingungen gelten. Die Köpfe aller früheren Bilder sind
  dabei ohnehin der Reihe nach gelesen (Referenzplätze, Loopfilter-Deltas).
  - (a) Sein Kontext `frame_contexts[frame_context_idx]` ist fertig. Er stammt vom letzten Bild mit demselben Index.
    Ohne Rückwärtsanpassung ist er nach dessen komprimiertem Kopf fertig, mit Rückwärtsanpassung erst nach dessen
    ganzer Anpassung.
  - (b) Die Vektoren des Vorbilds im gleichen Superblock sind geschrieben, falls `use_prev_frame_mvs`.
  - (c) Es gibt keine Größen- oder Schlüsselbild-Grenze.
- **Wo das bei Rückwärtsanpassung greift:** Es betrifft die Bilder nach einem Index-Wechsel.
  - Das sind das Overlay (Index 2), das ARF (Index 1) und das Bild nach dem ARF (Index 0, `use_prev_frame_mvs` = 0,
    Kontext vom letzten Index-0-Bild).
  - Bei yt_elden sind das 162 von 533 Bildern (30 %), im ganzen Feuerwerk-Ausschnitt 333 von 728 (46 %), weil die
    Gruppen dort kürzer sind (`work-2/samectx.md:3-7`).
- **Was sich ändert:** Vektor-Fortschritt je Superblock-Zeile im Hauptspeicher (ähnlich `pix_prog`); zwei Kachelzähler
  nach `fseq`-Parität; der Zählertausch nur bei Rückwärtsanpassung.
- **Gewinn:** Das Treffpunkt-Warten entfällt, wo es erlaubt ist. Es beträgt 0,09-0,32 ms je SPE und Bild, bei
  yt_fw4k 2,6-3,0 ms (`results/ps3-161-vp9-20261115-074232.log:32-33`). Ergebnis: −1 bis −3 %.
- **Nicht** gewinnt die Pixel-Stufe. Sie braucht das ARF ohnehin vor den Bildern danach.
- **Bitgenau prüfen:** EFAST `.ref` und der Baustein-Test; dazu gezielt Streams mit wechselndem Kontext-Index
  (yt_elden).

**M2.11 – Tiefere Entropie-Vorausschau bei 1440p.**
- **Was sich ändert:** `DEPTH` 3 → 6 (`ps3/source/tee_vp9.c:30`). `cfg_caps` darf den Pool dabei nicht mitwachsen
  lassen (`tee_vp9.c:247`: `DEPTH * OUT_CAP`). `advance` begrenzt die unbeantworteten Bilder je SPE auf 2
  (`tee_vp9.c:1248`); beantwortete belegen nur ihre echten Records, im Mittel 0,33 MB je SPE bei yt_elden.
- **K4:** `lead` gibt es schon (`ps3/source/tee_vp9.h:83`). TEE Vanced setzt es nicht, also gilt 3; nötig wären 5-6.
- **Warum es helfen kann:**
  - Bei yt_elden mit RSX sind beide Stufen zu etwa 95 % belegt. Der Durchsatz liegt trotzdem bei 59,6 statt der
    möglichen etwa 62,8 Bilder/s.
  - Die großen ARF (Mittel 311 KB, `work-2/headers-1440p.md:9`) halten die Kette auf. Vermutlich wartet die Entropie
    davor an der Grenze von 3 Bildern; das ist nicht gemessen.
  - Mehr Vorlauf gibt der Pixel-Stufe einen Vorrat für diese Zeit.
- **Schätzung:** +0 bis +1,5 fps, nur auf der Konsole zu messen.
- **K3:** Bei 1440p ist es kein Mehrspeicher. Bei 4K reicht der Pool (2 × 5 MB) nicht, dort bleibt es bei 3.
  - Im ersten 4K-Setup mit RSX von TEE Vanced (6 MB Pool) ist schon heute praktisch nur ein Bild je SPE unterwegs.
  - Dort hülfe eher eine kleinere Reservierung je Bild, etwa das Doppelte des letzten Bilds statt OUT_CAP. Die
    braucht aber einen Überlaufbereich.
  - Heute ist `RES_OUT_FULL` ein Abbruch (`ps3/source/tee_vp9.c:923-931`). Die SPE hat ihren Zustand (Kontexte,
    Vektoren) dann schon fortgeschrieben, ein zweiter Versuch ginge nicht. Das gehört in Bericht 4.
- **Überschneidung:** Bericht 4 (Ablauf).
- **Bitgenau:** Nur die Planung ändert sich. Prüfen mit dem Baustein-Test.

**M2.12 – Sprungprofil mit den Zielclips.**
- **Was sich ändert:** In `tools/pb_profile.sh:13-14` stehen heute drei eigene harte Kodierungen und drei YouTube-Clips.
  Statt der harten Kodierungen kommen yt_elden und die vier gekürzten 4K-Clips hinein. Dann wird
  `common/vp9_parse_pb.c` neu geschrieben.
- **Warum es helfen kann:** Die SPU hat keine Sprungvorhersage. GCC legt die Blöcke nach diesen Wahrscheinlichkeiten an.
  - Bisher fehlt der Fall mit Rückwärtsanpassung bei YouTube (yt_elden), und 4K fehlt ganz.
  - Die Anteile der Zielclips weichen deutlich ab, z. B. EOB-Ende 0,217 bei yt_elden und 0,432 bei yt_fw4k statt
    0,347 (`work-2/outcomes.md:3-10`).
- **Die Schätzung:** −0 bis −2 %. Die Koeffizienten-Schleife folgt den Hinweisen ohnehin schlecht (M2.3); der Gewinn
  läge eher auf der Modus-Seite.
- **K6:** Die Ausrichtung auf YouTube-typische Streams verlangt das ohnehin.
- **Bitgenau:** `tools/pb_check.py` sichert, dass die Kopie Zeichen für Zeichen der Quelltext ist. Danach EFAST `.ref`
  und der Baustein-Test.
- **Messung:** EFAST alt gegen neu auf allen acht Clips.
- **Wechselwirkung:** Nach jeder Änderung an `common/vp9_parse.c` muss das Profil ohnehin neu laufen (M2.1, M2.2,
  M2.5-M2.7). Am besten zieht man es gleich auf die neue Clip-Liste um.

**Zusammen** (M2.1-M2.3 und M2.5-M2.7; M2.4 würde M2.1-M2.3 ersetzen):
- Die Bereiche sind je Clip aus den Anteilen oben gerechnet und multipliziert, nicht addiert
  (`results/fps-plan-2026-11-25/work-2/combine.md:3-6`).
  - yt_elden −10 bis −20 %, yt_fw4k −11 bis −20 %;
  - yt_forest4k −12 bis −21 %, yt_london4k −10 bis −17 % (ohne M2.1, weil der Clip nicht anpasst).
- Das ist das 1,11-1,27-fache Tempo.
- **Bedarf aus den Grenzen oben:**
  - 1440p60 bei 42 Mbit/s braucht das 1,02-1,14-Fache. Das ist erreichbar.
  - 4K30 bei 44 Mbit/s braucht bei Inhalt wie yt_london4k das 1,04-1,23-Fache (erreichbar), wie yt_forest4k das
    1,16-1,34-Fache (knapp) und wie yt_fw4k das 1,42-1,49-Fache (nur mit M2.8 und Luft in der Pixel-Stufe).
- Alle Bereiche sind geschätzt bzw. modelliert und müssen auf der Konsole bestätigt werden, zuerst M2.1 (Offene
  Fragen 1).

## Schon versucht

| Version | Versuch | Ergebnis |
|---|---|---|
| 3.14 | gepackte Koeffizienten-Wahrscheinlichkeiten | ohne Gewinn, verworfen (`results/VP9-Stand-2026-11-09-Uebergabe.md:464`) |
| 3.17 | allgemeiner Masken-Leser ohne Sprünge | schlechter: Token +7,6 %, Modi −2,6 % (`results/VP9-Stand-2026-11-09-Uebergabe.md:233`) |
| 3.19 | Vorzeichen ohne Sprung, `__builtin_expect` für EOB, ZERO und TWO | Token −3 %, behalten |
| 3.20 | Zähler ohne NULL-Prüfung | Token −4,7 %, Modi −1,8 % |
| 3.23 | Hybrid: Masken-Leser für Bäume und Modi, Koeffizienten mit Sprüngen | behalten |
| 3.23d | Diagnose der Kandidatensuche | nur 13 % der Modus-Zeit, „kein Hebel“ |
| 3.24 | `is_inside` ohne Sprünge | Modi −4 %; PPU nur 7-9 % belegt |
| 3.25 | Vektoren (CUR_MV) zeilenweise ablegen | ohne Gewinn |
| 3.26 | dynamische Kachelvergabe (die größte Spalte zuerst, atomarer Zähler) | Entropie −5 %, Ungleichgewicht 2,98 → 1,10 ms; die Grundlage von heute (`results/VP9-Stand-2026-11-09-Uebergabe.md:244`) |
| 3.27 | Kachelvergabe von beiden Enden | ohne Gewinn |
| 3.28 | PPU als Entropie-Arbeiter (Messung) | 0,71 × SPU-Tempo, zwei Threads 0,91 ×; bei 4 Kachelspalten höchstens 4-5 %; bei 1440p fehlte Speicher; nicht gebaut (`results/VP9-Stand-2026-11-09-Uebergabe.md:329-335`) |
| 3.38 | 8 statt 4 Kachelspalten, Diagnose mit eigener Kodierung | mit 2 SPEs nur +1,3 %, erst mit einem dritten Arbeiter sinnvoll (`results/VP9-Sondertest-8-Kachelspalten-2026-11-10.md:13-16`) |
| 3.43 | Treffpunkt am Bildende auch ohne Zählwerte | Fehlerbehebung: vorher wurde eine Spalte doppelt geparst (`results/YouTube-Clips-auf-der-PS3-2026-11-11.md:41-47`) |
| 3.52 | Zählwerte der anderen SPE im Ring | −13 KB lokaler Speicher |
| 3.52 | gemessene Sprungwahrscheinlichkeiten (PB-Bau), gemessen über 3 eigene und 3 YouTube-Clips (`tools/pb_profile.sh:13-14`) | −6,5 % |
| 3.52 | kleine Bäume ausgeschrieben | −2,8 % |
| 3.52 | `-mhint-max-nops=8` und `-O3` | +14 KB und 0,6 % langsamer bzw. passt nicht in den Speicher (`results/Entropie-Stufe-3.52-2026-11-11.md:39-81`) |
| 3.66-3.68 | Koeffizienten-Leser neu gebaut: Nachschlagen im Voraus, leerer Token-Cache, Tabelle `nbx`, Kopien mit und ohne Zähler, Nachfüll-Funktion für seltene Stellen (−14 KB) | Token −18 bis −30 %, Entropie −6 bis −16 % |
| 3.66-3.68 | Nachfüllen über die 16-Byte-Grenze | +2,9 KB, verworfen |
| 3.66-3.68 | Hinweis am ersten Vergleich | wirkungslos (`results/Entropie-Stufe-3.68-2026-11-11.md:121-124`) |
| 3.76 | 4K: obere Kontexte je Kachelspalte | +648 Byte, bitgenau (`results/4K-Erkundung-2026-11-15.md:57-66`) |
| 0.3.2 | Bilder ohne Nachfolger auslassen | nur die Pixel-Arbeit; die Entropie liest sie weiter ganz, weil Vektoren und Wahrscheinlichkeiten weitergehen (`results/Auslassen-2026-11-21.md:19-21`) |

Quelle der Zeilen 3.17 bis 3.27: `results/VP9-Stand-2026-11-09-Uebergabe.md:233-245`.

In dieser Analyse habe ich am Mac simuliert und verworfen:
- **Kachelvergabe nach geschätzter Arbeit:** ±0 % (`results/fps-plan-2026-11-25/work-2/sim_order.md:3-10`).
- **Feste Teilung nach Bytes:** yt_fw4k −4,3 %, die anderen bis +2,7 %
  (`results/fps-plan-2026-11-25/work-2/sim_part.md:3-10`).
- **Wahl je Bild nach Bytes:** unzuverlässig (`results/fps-plan-2026-11-25/work-2/sim_hybrid.md:3-10`).

## Offene Fragen

Vorschläge für den Fahrer; nur eine Konsolenmessung kann sie klären:

1. **EFAST mit nur M2.1** auf yt_elden, yt_forest4k und yt_fw4k. Das Modell sagt −2 bis −4 % voraus. Das Ergebnis
   eicht das statische Zeitmodell; es kennt keine Konflikte von DMA und Ladebefehlen.
2. **Diagnosebau `SPUOPT=-DVP9_COEF_TICKS` auf den 4K-Clips.** Wie viel der Token-Zeit liegt außerhalb der Schleife?
   Das Modell sagt 416 Zyklen je Transformblock und bei yt_fw4k 26 % der Entropie-Zeit. Das entscheidet über M2.5.
3. **Mikro-Benchmark (`JOB_MICRO`):** Kostet ein indirekter Sprung mit `hbr` auf das richtige Ziel wirklich nichts,
   und wie viel kostet ein falscher (M2.3 b)?
4. **Die Zeilen je Bild** („frame ...“) des Prüflaufs für yt_elden und yt_fw4k. Wie lang sind ARF- und
   Schlüsselbilder einzeln? Grundlage für M2.11.
5. **yt_elden mit RSX im Durchsatztest mit DEPTH 6 und lead 5-6** (eigener Bau) gegen 59,6 Bilder/s heute.
6. **3 Entropie- + 3 Pixel-SPEs mit RSX auf yt_london4k und yt_forest4k.** Hat die Pixel-Stufe mit RSX dort genug
   Luft, dass M2.8 allein je positiv wird?
7. **DMA-Warten des heutigen SPU-Programms** (Datenstrom, Records, Vektoren) bei 4K. EFAST meldet es nur zusammen mit
   den Partitionen, die letzte getrennte Messung ist von Version 1.1.
8. **TEE Vanced, 4K mit RSX, erstes Setup (6 MB Entropie-Pool):** Wie hoch sind `entropy_waits` und die Leerzeit der
   Entropie-SPEs (`ticks_idle`) gegenüber 10 MB? Mit nur einem Bild je SPE unterwegs ist eine Lücke je Bild zu
   erwarten.
9. **Ein längerer 1440p60-Ausschnitt mit 40 Mbit/s und mehr,** etwa die busy Elden-Ring-DLC-Szene, die TEE Vanced mit
   27-37 Mbit/s nennt. Damit ließe sich die Grenze von 40,5-40,9 Mbit/s an echtem Material prüfen. Ein Download
   braucht TEEs Freigabe.
