# Blatt 1.1.4 – PPU, RSX und Ablauf (fps-plan, 25.11.2026)

Analyse des Ablaufs von TEE VP9 für 1440p60 und 4K30: Baustein 0.3.2 (`ps3/source/tee_vp9.c`), RSX-Teil 3.78,
Test-App 3.79, TEE Vanced V3.1.1 Test 4 (nur gelesen, Daten). Eigene Auswertungen liegen in
`results/fps-plan-2026-11-25/work-4/`: eine Simulation der Referenzplätze aus den Frame-Köpfen (`refslots.py`) und
das Mac-Modell der Pixel-SPU mit RSX-Statistik, gebaut aus Kopien der Quellen (`sim/`). Keine Konsolenläufe.

## Kurzfassung

- **4K30 hängt am Bildpuffer-Haushalt.** Die 8 Referenzplätze halten bei allen 8 YouTube-Clips im Mittel
  3,84–3,96 Bildpuffer. Einer davon ist fast immer „tot“: die Kopie des Schlüsselbilds in den Plätzen 3–7, die kein
  Bild liest (0,89–0,97 Puffer im Mittel). Gelesen werden nur die Plätze 0–2.
  - Zwei Bilder in Arbeit brauchen damit alle 6 Puffer des gemessenen 4K-RSX-Setups (152 MB): die 4 der
    Referenzplätze (darunter das jüngere Bild in Arbeit), das ältere Bild in Arbeit und dessen Vorgänger, den es noch
    liest. Für die Anzeige und ein drittes Bild bleibt nichts.
  - Im Player kostet das rund 8 %: Wald mit RSX 27,8 Bilder/s und 1,2 s Rückstand mit 6 Puffern, mit 7 im Takt.
- **Der PPU ist bei 4K mit RSX nicht der Engpass, aber stark belegt.**
  - Bau-Thread 15,7–17,4 ms und Zeichen-Thread 7,1–10,3 ms je Frame (yt_forest4k). Das sind 69–83 % eines
    PPU-Hardware-Threads, netto ohne Warten auf die RSX 52–75 % (Wald und London, 3.79).
  - Der Zeichen-Thread wartet bis zu 7 ms je Frame auf die RSX (yt_london4k mit Anzeige). Ohne Arbeit schläft er beim
    Wald mindestens 53–61 % der Zeit, bei London 43–48 %.
  - Die RSX zeichnet je 4K-Bild 11,5–12,2 Mio. Bildpunkte (Mac-Modell), modelliert 15–20 ms. In Schüben ist sie am
    Anschlag: Das Label einer Zeile kommt im Mittel 2,2–5,9 ms nach ihren Befehlen.
- **Bei 1440p60 sind die Stufen ausgeglichen.** yt_elden: Entropie 69,4 Frames/s, Pixel mit RSX 69,8 Frames/s
  Kapazität. Bei 1,11 Frames je Bild sind das höchstens etwa 62,5 gezeigte Bilder/s, gemessen 58,8 (94 %). Der Ablauf
  allein holt dort nur wenig. Schwere Passagen mit 31–42 Mbit/s liegen darüber, und dort wächst vor allem die
  Entropie-Zeit mit der Bitrate.
- **Anzeige:** Sagt die RSX vorher, kommt bei 4K jedes fünfte Bild einen Bildwechsel zu spät (yt_london4k 113 von 601,
  nur SPEs 2). TEE Vanced hält bei 4K bis zu 3 Decoderbilder in seinem Ring und das gezeigte Bild für seine ganze
  Standzeit.
- **Beste Maßnahmen je Aufwand:**
  - M4.1: den toten Referenzpuffer wiederverwenden, nur PPU-Code. Wirkt wie ein Puffer mehr, +2 bis +3 Bilder/s
    yt_forest4k im Player.
  - M4.2: die Anzeige entkoppeln. Sie zeichnet einmal, gibt den Puffer sofort zurück und schaltet mit FlipImmediate um.
  - M4.7: Wartegründe zählen. Erst dann ist zu sehen, woher TEE Vanceds rund 15–20 % Leerlauf bei 4K kommen.
  - Danach M4.3 (RSX-Fläche als Zeilenring, −15 bis −18 MB) und M4.4 (dritter RSX-Platz gegen die Startblase).

## Quellen

- Ablauf und Planung: `ps3/source/tee_vp9.c:911-1133` (take_frame), `ps3/source/tee_vp9.c:1226-1383` (advance),
  `ps3/source/tee_vp9.c:1432-1489` (Decoder-Thread), `ps3/source/tee_vp9.h:173-185` (Statistik)
- Plattform: `ps3/source/tv9_plat_ps3.c:98-144` (eine SPU-Gruppe je SPE), `ps3/source/tv9_plat_ps3.c:177-212`
  (Ereigniswarteschlange)
- RSX-Teil: `ps3/source/rsx_mc.c:948-1068` (Bau- und Zeichen-Thread), `ps3/source/rsx_mc.c:691-878` (eine Zeile),
  `ps3/source/rsx_mc.c:2285-2310` (Bericht), `common/vp9_rsxmc.c:218-350` (Rechteckbau), `common/vp9_rsxmc.h:78-88`
  (Zellfläche)
- Pixel- und Entropie-SPU: `ps3/spu_pixel/source/main.c:669-673` (Zelladresse), `ps3/spu/source/main.c:466-473`
  (Spaltenzähler), `ps3/source/vp9_pix_job.h:135-206` (Wartezeiten der Pixel-SPU)
- Konsolen-Logs: `results/ps3-161-vp9-20261121-020755.log` (3.79, Anzeige), `results/ps3-161-vp9-20261115-161120.log`
  (4K mit RSX, 0.3.1), `results/ps3-161-vp9-20261115-155704.log` (4K ohne RSX),
  `results/ps3-161-vp9-20261111-141643-youtube-elden-3.65.log` (Test-App-Pipeline, Zeiten je Bild),
  `results/ps3-161-vp9-20261112-125450.log` (PPU-Anteil der Test-App-Pipeline)
- Berichte: `results/Anzeige-4K-2026-11-21.md`, `results/Auslassen-2026-11-21.md`, `results/4K-Speicher-2026-11-15.md`,
  `results/4K-Erkundung-2026-11-15.md`, `results/RSX-Kostenmessung-und-3.48-2026-11-11.md`,
  `results/Pixel-Stufe-3.57-2026-11-11.md`, `results/Entropie-Stufe-3.68-2026-11-11.md`,
  `results/YouTube-Clips-auf-der-PS3-2026-11-11.md`, `results/VP9-Sondertest-8-Kachelspalten-2026-11-10.md`
- Versionen: `ps3/versions/3.70-vshow/README.md`, `ps3/versions/3.79-anzeige/README.md`,
  `ps3/versions/3.75-size-change/README.md`, `ps3/versions/3.63-baustein-rsx/README.md`,
  `ps3/versions/3.77-speicher/README.md`, `baustein/TEE-VP9-INTEGRATION.md`
- TEE Vanced (Daten): `results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c`,
  `results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.h`
- Eigene Auswertung: `results/fps-plan-2026-11-25/work-4/refslots.py` mit Ausgabe
  `results/fps-plan-2026-11-25/work-4/refslots-ausgabe.txt`; Mac-Modell `results/fps-plan-2026-11-25/work-4/sim/rsx-forest4k.txt`,
  `results/fps-plan-2026-11-25/work-4/sim/rsx-london4k.txt`, `results/fps-plan-2026-11-25/work-4/sim/rsx-elden.txt`,
  `results/fps-plan-2026-11-25/work-4/sim/builder-forest4k.txt`
- Testclips: `~/Library/Caches/tee-vp9-streams/work-4k/sonder_hard_yt_forest4k.ivf`,
  `~/Library/Caches/tee-vp9-streams/youtube/yt_elden.ivf` (und die übrigen kanonischen Clips)

## Messwerte

| Größe | Clip | Wert | Quelle |
|---|---|---|---|
| Bildpuffer, die die 8 Referenzplätze halten, Mittel (Simulation aus den Frame-Köpfen) | yt_forest4k | 3,91 Puffer | results/fps-plan-2026-11-25/work-4/refslots-ausgabe.txt:2 |
| … davon tot: nur von Plätzen gehalten, die kein späteres Bild liest (Schlüsselbild-Kopie) | yt_forest4k | 0,95 Puffer | results/fps-plan-2026-11-25/work-4/refslots-ausgabe.txt:3 |
| Bildpuffer in den Referenzplätzen / davon tot | yt_elden | 3,89 / 0,94 Puffer | results/fps-plan-2026-11-25/work-4/refslots-ausgabe.txt:18-19 |
| Bildpuffer in den Referenzplätzen, Bereich über alle 8 YouTube-Clips | alle | 3,84–3,96 Puffer (tot 0,89–0,97) | results/fps-plan-2026-11-25/work-4/refslots-ausgabe.txt:1-32 |
| Gelesene Referenzplätze (ref_frame_idx), jeder Clip | alle | 3 von 8 Plätzen (0, 1, 2) | results/fps-plan-2026-11-25/work-4/refslots-ausgabe.txt:4 results/fps-plan-2026-11-25/work-4/refslots-ausgabe.txt:32 |
| Im Player, RSX, 6 Puffer, 3 Tasks, nie ausgelassen | yt_forest4k | 27,8 Bilder/s, 1,2 s Rückstand | results/Auslassen-2026-11-21.md:72 |
| Im Player, RSX, 7 Puffer, 3 Tasks (166 MB) | yt_forest4k | im Takt (30,1 Bilder/s), kein Rückstand | results/Auslassen-2026-11-21.md:73 baustein/TEE-VP9-INTEGRATION.md:37-39 |
| Speicher 4K mit RSX: 6 Puffer, 3 Tasks, 3 MB Eingang | - | 152 MB (81 + 42 + 29) | results/4K-Speicher-2026-11-15.md:64 |
| Entropie ms je Frame, 2 SPEs, Player-Tempo, RSX (3.79) | yt_forest4k | 21,18 ms | results/ps3-161-vp9-20261121-020755.log:210 |
| Pixel-SPEs ms je Frame (Summe der Hälften), RSX, ohne / mit Anzeige | yt_forest4k | 107,70 / 117,09 ms | results/ps3-161-vp9-20261121-020755.log:210 results/ps3-161-vp9-20261121-020755.log:224 |
| PPU je Frame: Rechteckbau / Ecken und Befehle, RSX, ohne Anzeige | yt_forest4k | 15,72 / 7,07 ms | results/ps3-161-vp9-20261121-020755.log:216 |
| PPU je Frame: Rechteckbau / Ecken und Befehle, RSX, mit Anzeige | yt_forest4k | 15,80 / 9,88 ms | results/ps3-161-vp9-20261121-020755.log:237 |
| Vertex-Ring voll (PPU wartet auf die RSX), mit Anzeige | yt_forest4k | 3319-mal, 1073 ms in 15,6 s | results/ps3-161-vp9-20261121-020755.log:237 results/ps3-161-vp9-20261121-020755.log:224 |
| Zeilen-Label der RSX nach den Befehlen, ohne / mit Anzeige (Mittel) | yt_forest4k | 2159 / 3693 µs | results/ps3-161-vp9-20261121-020755.log:216 results/ps3-161-vp9-20261121-020755.log:237 |
| Zeichen-Thread ohne Arbeit (je 50 µs Schlaf), RSX ohne Anzeige | yt_forest4k | 197841-mal in 16,15 s (mindestens 61 %) | results/ps3-161-vp9-20261121-020755.log:216 results/ps3-161-vp9-20261121-020755.log:210 |
| PPU je Frame mit Anzeige: Rechteckbau / Ecken und Befehle; davon Vertex-Ring-Warten gesamt | yt_london4k | 10,50 / 14,07 ms; 4551 ms in 20 s | results/ps3-161-vp9-20261121-020755.log:356 |
| Bilder einen Bildwechsel zu spät auf dem Schirm, RSX / nur SPEs | yt_london4k | 113 / 2 von 601 | results/ps3-161-vp9-20261121-020755.log:347 results/ps3-161-vp9-20261121-020755.log:309 |
| Pixel-SPEs ms je Frame, RSX, ohne / mit Anzeige | yt_london4k | 87,21 / 94,69 ms (+8,6 %) | results/ps3-161-vp9-20261121-020755.log:323 results/ps3-161-vp9-20261121-020755.log:339 |
| RSX-Bildpunkte je Bild, alle Blockgrößen, eine Referenz (Mac-Modell) | yt_forest4k | 12,20 Mio. | results/fps-plan-2026-11-25/work-4/sim/rsx-forest4k.txt:29 |
| RSX-Bildpunkte je Bild (Mac-Modell) | yt_london4k | 11,49 Mio. | results/fps-plan-2026-11-25/work-4/sim/rsx-london4k.txt:29 |
| RSX-Bildpunkte je Bild (Mac-Modell) | yt_elden | 6,56 Mio. | results/fps-plan-2026-11-25/work-4/sim/rsx-elden.txt:29 |
| Anteil zweifacher Durchgänge / reiner Kopien an den RSX-Bildpunkten | yt_forest4k | 48,7 % / 36,8 % | results/fps-plan-2026-11-25/work-4/sim/rsx-forest4k.txt:20-22 |
| Records je Frame im Mittel, größtes Frame (Mac-Modell) | yt_forest4k | 912 KB, 7,2 MB | results/fps-plan-2026-11-25/work-4/sim/rsx-forest4k.txt:1 |
| Rechteckbau je Frame am Mac (Vergleich: PPU 15,7 ms) | yt_forest4k | 0,60 ms bei 42570 Rechtecken | results/fps-plan-2026-11-25/work-4/sim/builder-forest4k.txt:2 |
| Kosten der RSX je gefiltertem Bildpunkt (großes Rechteck W3T / 8×8 W2 / 4×4 W2) | - | 1,18 / 1,72 / 4,98 ns | results/RSX-Kostenmessung-und-3.48-2026-11-11.md:66-69 results/RSX-Kostenmessung-und-3.48-2026-11-11.md:103 |
| 4K mit RSX, 2 / 3 RSX-Plätze, 6 Puffer | yt_forest4k | 28,4 / 28,3 Bilder/s | results/ps3-161-vp9-20261115-161120.log:55 results/ps3-161-vp9-20261115-161120.log:46 |
| Frames, die auf Platz im Entropie-Pool warteten (4K, RSX, 2 Plätze) | yt_forest4k | 125 von 185 Frames | results/ps3-161-vp9-20261115-161120.log:55 |
| PPU je Frame 4K mit RSX (3.76, 8-MB-Clip); Vertex-Ring voll | yt_costa4k | 24,3 ms; 2814-mal | results/4K-Erkundung-2026-11-15.md:171 results/4K-Erkundung-2026-11-15.md:180 |
| Entropie / Pixel-SPEs ms je Frame, RSX, Player-Tempo (3.79) | yt_elden | 14,40 / 57,28 ms | results/ps3-161-vp9-20261121-020755.log:78 |
| PPU je Frame 1440p mit RSX und Anzeige: Rechteckbau / Ecken und Befehle | yt_elden | 8,17 / 4,27 ms | results/ps3-161-vp9-20261121-020755.log:105 |
| Entropie allein (EFAST), nötig für 60 gezeigte Bilder/s | yt_elden | 69,7 Bilder/s, nötig 66,6 | results/Entropie-Stufe-3.68-2026-11-11.md:25-26 |
| Schlüsselbild-Entropie gegen Mittel (Test-App-Pipeline 3.65, 401-KB-Schlüsselbild) | yt_elden | 62,9 ms statt 16,6 ms | results/ps3-161-vp9-20261111-141643-youtube-elden-3.65.log:383 results/ps3-161-vp9-20261111-141643-youtube-elden-3.65.log:246 |
| Hälften eines Bildes warten aufeinander (Test-App-Pipeline 3.65, RSX) | yt_elden | 3,56 ms je Bild | results/ps3-161-vp9-20261111-141643-youtube-elden-3.65.log:245 |
| Hälften warten aufeinander (Test-App-Pipeline 3.65, RSX); Hälfte 22,6 ms | yt_blizzard | 5,07 ms je Bild | results/ps3-161-vp9-20261111-141643-youtube-elden-3.65.log:2441 |
| Auslastung Entropie- / Pixel-SPEs (Test-App-Pipeline 3.65, RSX) | yt_elden | 98 % / 86 % | results/ps3-161-vp9-20261111-141643-youtube-elden-3.65.log:246 |
| Anzeige bei 1440p mit RSX: ohne / mit Bild auf dem Schirm | yt_blizzard | 76,8 / 73,9 Bilder/s | ps3/versions/3.70-vshow/README.md:37 |
| 2 + 3 SPEs statt 2 + 4 (Pixelaufträge sind Bildhälften) | yt_blizzard | 35,3 statt 62,5 Bilder/s | baustein/TEE-VP9-INTEGRATION.md:210 |
| Hauptthread der Test-App-Pipeline (nicht der Baustein), RSX: PPU-Anteil | hard_1440p60_18M | 11,5 % (1,9 ms je Frame) | results/ps3-161-vp9-20261112-125450.log:47 results/ps3-161-vp9-20261112-125450.log:49 |
| TEE Vanced, 4K30-Video mit 17,6 Mbit/s, SPEs allein: geliefert / Decoder „busy“ | - | 23 Bilder/s / 29,5 Frames/s | results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:115-117 |
| TEE Vanced: Decoderbilder, die der Ring bei 4K hält | - | 3 Bilder (1440p: 4) | results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:130 results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:56 |
| TEE Vanced: Umschaltschwellen 1440p SPEs / 1440p RSX / 4K | - | 15 / 30 / 16 Mbit/s | results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:63-66 results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:120 |

## Engpässe

### Der Weg eines Bildes heute (Baustein 0.3.2)

1. **Füttern** (App-Thread): `tvp9_feed` zerlegt Superframes, prüft das erste Schlüsselbild und Größenwechsel und
   kopiert jeden Block in den Eingangsring (`ps3/source/tee_vp9.c:434-501`). Höchstens 256 Frames, Ring nach
   `input_bytes` (TEE Vanced 4K mit RSX: 3 MB, ein Block höchstens halb so groß). Kein Engpass.
2. **Entropie-Auftrag** (Decoder-Thread, `advance`):
   - höchstens `lead` = 3 Frames voraus (`DEPTH`, `ps3/source/tee_vp9.c:30`);
   - je Entropie-SPE ein Platz von `OUT_CAP` im Pool (`ent_place`, `ps3/source/tee_vp9.c:1209-1224`);
   - bei 4K ist der Pool nur 2 × 5 MB je SPE (`ps3/source/tee_vp9.c:243-248`), also höchstens 2 Frames in der Stufe;
   - beide SPEs arbeiten am selben Frame und holen sich Kachelspalten über einen gemeinsamen Zähler
     (`ps3/spu/source/main.c:466-473`), am Ende treffen sie sich (`ps3/spu/source/main.c:330-371`).
3. **Bild-Setup** (`take_frame`, in Dekodierreihenfolge, `ps3/source/tee_vp9.c:911-1133`):
   - Fehler und Größe prüfen;
   - Auslassen: gezeigt, `refresh_frame_flags` = 0 und pts < skip_pts;
   - einen freien Bildpuffer und Task suchen, sonst warten (`ps3/source/tee_vp9.c:961-966`);
   - die Records zählen und einmal in Superblockzeilen-Ordnung in den Task-Pool kopieren;
   - zwei Pixel-Aufträge (Hälften an der Kachelspalte mit der gleichmäßigsten Byteteilung);
   - die Referenzplätze umhängen (`ps3/source/tee_vp9.c:1123-1129`).
4. **RSX-Teil**:
   - `rsx_assign` gibt dem ältesten Task einen RSX-Platz (1440p 3, 4K 2: `ps3/source/tee_vp9.c:1577-1578`). Ohne Platz
     warten seine Pixel-Aufträge (`ps3/source/tee_vp9.c:1336-1337`).
   - Der Bau-Thread `teersxb` baut die Rechtecke Zeile für Zeile aus den Records voraus.
   - Der Zeichen-Thread `teersx` schreibt Ecken (16 Byte) und Befehle, sobald die gelesenen Referenzzeilen fertig sind,
     danach eine Marke je Zeile.
   - Beide schlafen 50 µs, wenn nichts zu tun ist (`ps3/source/rsx_mc.c:948-1068`).
5. **Pixel**:
   - Freie Pixel-SPEs bekommen Aufträge in Dekodierreihenfolge (`ps3/source/tee_vp9.c:1330-1350`).
   - Je Bild arbeiten 2 Hälften auf 2 SPEs, also 2 Bilder gleichzeitig auf 4 SPEs.
   - In ihrer Zeit stecken die Wartezeiten auf Referenzzeilen, auf RSX-Marken und auf die andere Hälfte
     (`ps3/source/vp9_pix_job.h:168-187`).
6. **Ausgabe und Rückgabe:** Fertige gezeigte Bilder gehen in Reihenfolge in die Ausgabeschlange (16). Ausgelassene
   verbrauchen nur ihre Nummer. Die App gibt Bilder über eine eigene Schlange zurück (`ps3/source/tee_vp9.c:1352-1381`).
7. **Statistik:**
   - entropy_waits und records_waits;
   - entropy_ms (die langsamere SPE) und pixel_ms (die Summe beider Hälften);
   - fps = Frames je Sekunde Wartezeit mit offenen SPE-Aufträgen (`ps3/source/tee_vp9.c:1461-1464`). Die PPU-Arbeit
     in `advance` zählt nicht mit, die „busy fps“ sind dadurch etwas zu hoch.
   - Warten auf Bildpuffer, Eingang, RSX und die Hälften zählt der Baustein nicht.

### 4K30: was begrenzt

- **Bildpuffer (der wichtigste Ablauf-Befund):**
  - Zwei Bilder in Arbeit (N, N+1) belegen mit 6 Puffern alles. LAST (= N+1), GOLDEN und ALTREF sind 3 Puffer, die
    Schlüsselbild-Kopie in den Plätzen 3–7 ist der 4. Der 5. ist N, das N+1 als LAST liest, der 6. ist N−1, das N noch
    liest (`readers`, `ps3/source/tee_vp9.c:1076-1082`).
  - Hält die Anzeige ein älteres Bild, kann das nächste Bild erst nach dem Umschalten genommen werden. Ein Pixel-Paar
    steht so lange still.
  - Gemessen: Im reinen Tempotest kosten 6 statt 7 Puffer 3 %, im Player 8 % mit RSX und 13 % ohne
    (`results/Auslassen-2026-11-21.md:100-102`; ohne RSX dort auch 3 statt 4 Tasks).
  - TEE Vanced hält bei 4K bis zu 3 Decoderbilder (`video-player.c:130`). Das gezeigte Bild bleibt dabei für seine
    ganze Standzeit belegt: Nach `video-player.h:3-7` holt die Oberfläche bei jedem Present ein Bild und zeichnet es
    aus dem Decoderpuffer (`video-player.h:78-89`). vshow in der Test-App gibt es dagegen nach seinem Umschalten
    zurück.
  - Selbst 8 Puffer, mit denen TEE Vanced 4K ohne RSX zuerst öffnet (`video-player.c:145-148`), reichen nicht ganz:
    6 für zwei Bilder in Arbeit, dazu 2–3 im Ring.
  - Das passt zu TEE Vanceds Messung an einem 4K30-Video mit 17,6 Mbit/s (SPEs allein): 23 Bilder/s geliefert, aber
    29,5 Frames/s „busy“ (`video-player.c:115-117`). Bei etwa 1,08 Frames je Bild hatte der Decoder bis zu rund
    15–20 % der Zeit gar keinen SPE-Auftrag. Weniger, falls der Player dekodierte Bilder als zu spät verwarf. Ob Puffer
    oder Netz der Grund waren, ist nicht gemessen.
- **Pixel-SPEs:**
  - Mit RSX 107,7 ms je Frame (Summe), mit Anzeige 117,1 ms (+8,7 %). Die Mehrzeit ist längeres Warten auf
    RSX-Zeilen (`results/Anzeige-4K-2026-11-21.md:92-93`).
  - Im Tempotest „arbeiten sie zu 86–89 % parallel“ (`results/4K-Erkundung-2026-11-15.md:113`).
  - In ihrer Zeit steckt auch eine **Startblase**: Bei 4K gibt es nur 2 RSX-Plätze, und mit 6 Puffern gibt es kein
    drittes Bild. Das nächste Bild bekommt seinen Platz erst am Ende eines anderen. Dann braucht Zeile 0 den Bau
    (~0,46 ms), die Befehle (~0,21 ms) und die RSX-Latenz (2,2–3,7 ms), bevor seine beiden SPEs rechnen. Das sind
    geschätzt 3–5 ms je Bild und Hälfte bei 54–60 ms je Hälfte.
  - Das erklärt auch, warum 3 RSX-Plätze bei 6 Puffern nichts bringen (28,3 statt 28,4 Bilder/s).
- **RSX:**
  - 11,5–12,2 Mio. Bildpunkte je Bild, davon 49–67 % in zweifachen Durchgängen (Mac-Modell).
  - Mit 1,18–1,5 ns je Bildpunkt sind das 14–18 ms, mit den Nebenkosten der Zeilen 15–20 ms je Bild. Bei 30–32
    Frames/s sind das im Mittel 45–60 % der RSX, dazu die Anzeige.
  - Die Zeilen werden in Schüben frei. Dann staut es sich: Zu Beginn einer Zeile liegen im Mittel 207–476 KB Ecken
    im Rückstand (3.79), das Zeilen-Label kommt 2,2–5,9 ms nach den Befehlen, der Vertex-Ring ist voll, bis zu 7 ms je
    Frame.
  - Ein Drittel der RSX-Bildpunkte beim Wald (36,8 %) sind reine Kopien. Die RSX zeichnet sie mit demselben Programm
    wie einen Filterdurchgang, sie kosten also gleich viel.
- **PPU:**
  - Bau-Thread 15,7–17,4 ms und Zeichen-Thread 7,1–10,3 ms je Frame (yt_forest4k). Bei London mit Anzeige
    10,5 / 14,1 ms, davon 7 ms Warten auf den Vertex-Ring.
  - Brutto sind das 69–83 % eines PPU-Hardware-Threads, netto ohne Warten auf die RSX (Vertex-Ring,
    Neustart des Befehlspuffers) 52–75 %. Gerechnet aus Zeit je Frame × Frames ÷ Laufzeit der sechs 4K-Läufe mit RSX
    in `results/ps3-161-vp9-20261121-020755.log`.
  - Der Zeichen-Thread wartet auf die RSX und auf freigegebene Zeilen. Der Bau-Thread baut voraus und steht nur bei
    Zeile 0 eines neuen Bildes auf dem kritischen Weg.
  - **Antwort auf die Frage:** In der Test-App ist der PPU nicht der Engpass. Engpässe sind die Pixel-SPEs mit ihren
    Wartezeiten, die RSX in Schüben und bei 6 Puffern der Pufferhaushalt.
  - In TEE Vanced teilen sich die zwei PPU-Hardware-Threads diese Last mit Oberfläche, Netz, TLS, Demuxer und Opus
    (2,4–3,5 %). Ob es dort knapp wird, ist nicht gemessen.
- **Entropie:**
  - 21,2 ms je Frame (Wald) bei 31–33 ms je Frame im Player: rund ein Drittel Luft. Trotzdem warteten 125 von
    185 Frames auf Platz im Pool, der Vorlauf ist auf 2 Frames gedeckelt.
  - Im Dauerlauf schadet das nicht, die Pixel-Stufe begrenzt. Vor großen Schlüsselbildern fehlt aber der Vorlauf: Am
    Anfang und nach dem 881-KB-Schlüsselbild hinkt der Wald bis 131–138 ms hinterher
    (`results/Auslassen-2026-11-21.md:97-99`, `results/Anzeige-4K-2026-11-21.md:63-68`).
  - Ein Schlüsselbild kostet die Entropie bei 1440p das 2,5- bis 3,8-Fache eines normalen Frames (yt_elden
    41,7–62,9 ms statt 16,6 ms, Test-App 3.65).
- **Feuerwerk (yt_fw4k):** Entropie 50,9 ms je Frame, beide Stufen am Anschlag. Der Ablauf kann dort fast nichts tun.

### 1440p60: was begrenzt

- **yt_elden, die Stufen sind gleich stark:**
  - Entropie 14,40 ms ergibt 69,4 Frames/s, Pixel mit RSX 57,28 ms / 4 SPEs ergibt 69,8 Frames/s.
  - Bei 533 Frames für 480 Bilder sind das höchstens 62,5 gezeigte Bilder/s. Gemessen 58,8
    (`ps3/versions/3.70-vshow/README.md:36`), das sind 94 %.
  - Ein stärkerer Ablauf kann nur die 6 % Kopplung zurückholen. Mehr bringen Entropie und Pixel selbst (Blätter 1.1.2
    und 1.1.3).
  - Ein Task mehr brachte schon 59,6 statt 58,8 Bilder/s (`ps3/versions/3.75-size-change/README.md:33-34`).
- **Schwere Passagen (31–42 Mbit/s) dürften vor allem an der Entropie hängen**, denn ihre Zeit wächst mit der
  Bitrate (yt_elden mit 38 Mbit/s liegt schon gleichauf). Zwei Entropie-SPEs teilen sich 8 Kachelspalten. Ein
  dritter Arbeiter würde je Frame bis zu einem Viertel sparen, nimmt aber eine Pixel-SPE weg: 2 + 3 SPEs sind schlecht
  (35–38 statt 62–66 Bilder/s), weil Pixelaufträge Bildhälften sind.
- **Hälften warten aufeinander:** 3,4–4,0 ms je Bild bei yt_elden, 5,1–7,4 ms bei yt_blizzard (Test-App-Pipeline 3.65).
  Das sind 6–13 % der Pixel-SPE-Zeit.
- **Anzeige bei 60 Hz:**
  - Sie kostet mit RSX 0,5–4 Bilder/s (`ps3/versions/3.70-vshow/README.md:36-39`).
  - Vom Befehl bis zum Umschalten vergehen 14,5 ms, höchstens 21 ms.
  - yt_elden mit RSX auf dem Schirm hatte 19 Bildwechsel mehr als einen Vblank nach dem vorigen
    (`results/ps3-161-vp9-20261121-020755.log:104`).
- **PPU:** Der RSX-Teil braucht 10,2–13,0 ms je Frame bei 62–66 Frames/s (yt_elden, vier Läufe 3.79). Das sind
  68–83 % eines Hardware-Threads, netto 67–79 %, so viel wie bei 4K.

## Maßnahmen

| Nr | Maßnahme | Ziel | Gewinn | Aufwand | Risiko | Beleg | Quelle |
|---|---|---|---|---|---|---|---|
| M4.1 | Toten Referenzpuffer wiederverwenden: Die Schlüsselbild-Kopie in Plätzen, die seit dem Schlüsselbild kein Frame gelesen hat, wird bei Puffermangel freigegeben | 4K30 | wie +1 Bildpuffer: +2 bis +3 Bilder/s yt_forest4k im Player mit RSX (27,8 auf etwa 30); mit Auslassen etwa 30 Bilder weniger ausgelassen je 15 s | klein bis mittel: nur Platzbuchhaltung und take_frame in tee_vp9.c | Liest ein Strom einen freigegebenen Platz doch, zeigt er bis zum nächsten Schlüsselbild keine Bilder (nie ein falsches); bei den 8 YouTube-Clips nie | gemessen (6 gegen 7 Puffer) und modelliert (Platz-Simulation, 8 Clips) | results/Auslassen-2026-11-21.md:72-73 results/fps-plan-2026-11-25/work-4/refslots-ausgabe.txt:1-32 ps3/source/tee_vp9.c:961-966 |
| M4.2 | Anzeige entkoppeln: jedes Bild einmal in eine eigene 1080p-Fläche im RSX-Speicher zeichnen, den Decoderpuffer gleich danach zurückgeben, mit Vorlauf in einen dritten Bildschirmpuffer, Umschalten per FlipImmediate im Vblank (TEE Vanced; vshow in der Test-App) | beide | 4K: 1–2 Decoderpuffer weniger gehalten, wirkt wie M4.1 (+2 bis +3 Bilder/s yt_forest4k); späte Bildwechsel mit RSX von 113 auf etwa 2 von 601 (yt_london4k) | mittel: TEE Vanceds Anzeige und video-player.c, vshow.c | Teilungsregeln aus 3.70 einhalten; Vblank-Handler und Oberflächen-Overlays; 8–17 MB RSX-Speicher | gemessen (späte Bildwechsel mit und ohne RSX, 6 gegen 7 Puffer) und geschätzt | results/Anzeige-4K-2026-11-21.md:100-113 results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:130 results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.h:34-38 |
| M4.3 | RSX-Vorhersagefläche als Ring von 8–12 Superblockzeilen je Platz statt eines ganzen Bildes; die RSX zeichnet Zeile r erst, wenn das Bild Zeile r − R verbraucht hat | 4K30 | −15 bis −18 MB bei 4K mit RSX; damit ein 7. Bildpuffer in 152 MB: +2 bis +3 Bilder/s yt_forest4k im Player; oder 3 RSX-Plätze in 13 statt 36 MB | mittel bis groß: rsx_mc.c (Fläche, Freigabe), vp9_rsxmc.c (Zelle), Pixel-SPU (Zelladresse, neues Jobfeld) | RSX überschreibt eine Zeile zu früh (Regel muss halten); neues SPU-Abbild, Sprungprofile neu | modelliert (Speicher aus dem Code) und gemessen (7 Puffer) | ps3/source/rsx_mc.c:1082-1107 common/vp9_rsxmc.h:83-88 ps3/spu_pixel/source/main.c:669-670 |
| M4.4 | Startblase bei 4K schließen: dritter RSX-Platz; das nächste Bild wird genommen, kopiert und vorgezeichnet, bevor sein Pixel-Paar frei ist | 4K30 | +3 bis +6 % yt_forest4k und yt_london4k (3–5 ms Blase je Hälfte bei 54–60 ms) | klein: rsx_slots 3, Reihenfolge in advance; braucht M4.1, M4.2 oder M4.3 | ohne M4.3 +13,5 MB (12,5 MB Fläche, 1 MB Zeilenring; passt in TEE Vanced nicht neben einem 7. Puffer); RSX-Last gleich, nur früher | modelliert (Zeilenlatenz und Bauzeit gemessen, Blase gerechnet) | results/ps3-161-vp9-20261121-020755.log:216 ps3/source/tee_vp9.c:1330-1340 results/4K-Speicher-2026-11-15.md:123 |
| M4.5 | Tieferer Entropie-Vorlauf bei 4K: je SPE nur ein Auftrag mit 5-MB-Reserve, beantwortete Frames bleiben mit ihrer echten Größe im Pool, Vorlauf 3 auf 6–8 Frames | 4K30 | Rückstand nach großen Schlüsselbildern −20 bis −70 ms (yt_forest4k, heute bis 131–138 ms); Dauerleistung ±0 % | mittel: DEPTH, Senden und Pool in tee_vp9.c | Pool zerstückelt; Schlüsselbilder bis 7,2 MB Records; mit TEE Vanceds kleinen Pools (6 MB) kein Platz | geschätzt | ps3/source/tee_vp9.c:1209-1224 ps3/source/tee_vp9.c:243-248 results/Anzeige-4K-2026-11-21.md:63-68 |
| M4.6 | PPU-Arbeit des RSX-Teils senken: Rechteckbau ohne Load-Hit-Store (Zähler in Registern), ohne Lauf über die Koeffizienten (Blocklänge im Record oder Liste der Inter-Blöcke von der Entropie-SPU), Ecken direkt aus dem Bau | beide | PPU −5 bis −8 ms je Frame yt_forest4k, −2 bis −4 ms yt_elden; fps nur, wenn der PPU in TEE Vanced knapp ist: 0 bis +3 % | mittel | Mit Blocklänge ändert sich das Record-Format (beide SPU-Programme, Sprungprofile neu); Rechtecke müssen gleich bleiben | geschätzt | common/vp9_rsxmc.c:51-77 common/vp9_rsxmc.c:185-209 results/ps3-161-vp9-20261121-020755.log:216 |
| M4.7 | Wartegründe zählen: tvp9_stats am Ende um Warten auf Bildpuffer, auf Eingang, auf RSX-Zeilen, der Hälften und Leerlauf ohne SPE-Auftrag erweitern; busy-Zeit mit der PPU-Arbeit | beide | macht rund 15–20 % Leerlauf in TEE Vanced (4K) zuordenbar; Voraussetzung, um M4.1, M4.2 und M4.8 in TEE Vanced zu bewerten | klein | keins (Felder am Ende, K4 bleibt) | gemessen (Lücke 23 Bilder/s gegen 29,5 Frames/s) | results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:116-117 ps3/source/tee_vp9.c:1461-1464 ps3/source/vp9_pix_job.h:168-187 |
| M4.8 | Rückfall in TEE Vanced nach Messung: eigene 4K-Schwelle mit RSX (heute gilt 16 Mbit/s auch mit RSX), 1440p-RSX-Schwelle mit Auslassen anheben, später nach laufender Fähigkeit (Entropie- und Pixel-ms) statt nur nach Bitrate | beide | 4K mit RSX: Schwelle +3 bis +5 Mbit/s (16 auf 19–21); 1440p mit RSX +3 bis +6 Mbit/s (30 auf 33–36); erst nach M4.1 oder M4.2 | klein: Konstanten und Regel in video-player.c | ohne Messung in TEE Vanced zu optimistisch, denn TEE Vanced hält mehr Puffer als der Test-Player | gemessen (Wald 21,8 Mbit/s mit RSX und Auslassen im Takt, yt_elden 38 Mbit/s mit RSX und Auslassen) | results/Auslassen-2026-11-21.md:72 results/Auslassen-2026-11-21.md:80 results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:536-539 |
| M4.9 | PPU als dritter Entropie-Arbeiter: der PPU holt sich über denselben Spaltenzähler eine von 8 Kachelspalten | 1440p60 | Entropie 0 bis −12 % je Frame; +0 bis +4 fps in schweren 1440p60-Passagen, yt_elden +0 bis +2 fps (dann begrenzt die Pixel-Stufe bei etwa 62 Bilder/s) | großer Umbau: Parser auf dem PPU, Zählertausch für drei, Records eines dritten Teils | PPU schon zu 0,5–0,8 Threads vom RSX-Teil belegt; ein verdrängter PPU hält das Bildende auf; Bitgenauigkeit der Anpassung | geschätzt | results/VP9-Sondertest-8-Kachelspalten-2026-11-10.md:15-16 ps3/spu/source/main.c:466-473 ps3/spu/source/main.c:330-371 |
| M4.10 | Dynamische SPE-Rolle: Die Entropie-SPEs übernehmen in ihrer Leerlaufzeit Pixelarbeit (etwa den Schleifenfilter-Teil eines Bildes) | 4K30 | +5 bis +10 % yt_forest4k und yt_london4k (Modell: Entropie-SPEs 31–47 % frei); 0 % yt_fw4k und 1440p60 | großer Umbau: zwei Programme in 256 KB oder Programmwechsel, Zustand sichern, feinere Pixelaufträge | Pixelaufträge sind Bildhälften (2 + 3 SPEs: 35 statt 62 Bilder/s); lokaler Speicher knapp; schwer zu prüfen | modelliert | baustein/TEE-VP9-INTEGRATION.md:208-213 results/ps3-161-vp9-20261121-020755.log:210 |
| M4.11 | RSX-Anteil je Bild nach Kostenmodell (Bildpunkte und Durchgänge aus dem Rechteckbau, ns je Bildpunkt, Rückstand der RSX) statt durch Probieren in 12-Frame-Epochen | beide | +0 bis +2 % (das Probieren kostete in 3.48 0,2–1,7 Bilder/s, damals mit Stufen der Doppelvorhersage) | mittel | Modell muss Anzeige und Schübe kennen; eine Fehlwahl kostet mehr als das Probieren | geschätzt | ps3/source/tee_vp9.c:543-583 results/RSX-Kostenmessung-und-3.48-2026-11-11.md:121-124 |

### Details

**M4.1 – toten Referenzpuffer wiederverwenden.**
- *Was sich ändert:* Nur `ps3/source/tee_vp9.c`.
  - Je Referenzplatz merkt sich der Decoder, ob ihn ein Schlüsselbild gesetzt hat und ob ihn seitdem ein Frame gelesen
    hat (`ref_frame_idx` steht im Entropie-Ergebnis).
  - Findet `take_frame` keinen freien Puffer (`ps3/source/tee_vp9.c:961-966`), sucht es einen Puffer, den nur noch
    solche ungelesenen Schlüsselbild-Plätze halten. Er darf nicht geschrieben, gelesen oder angezeigt werden.
  - Diese Plätze werden als „freigegeben“ markiert, der Puffer wird wiederverwendet.
  - Zeigt später ein Frame auf einen freigegebenen Platz (`ref_frame_idx` oder `show_existing_frame`), werden dieses und
    alle Frames bis zum nächsten Schlüsselbild dekodiert, aber nicht herausgegeben. Das ist der Weg von `rsx_lost`.
- *Warum es Zeit spart:* Bei YouTube liest kein Frame die Plätze 3–7 (alle 8 Clips, 4.721 Inter-Frames). Der Puffer
  dort ist also bis zum nächsten Schlüsselbild tot. Bei 4K mit 6 Puffern wird er zum 7. Puffer für die Pipeline. Der
  Gewinn ist der gemessene Schritt von 6 auf 7 Puffer im Player: 27,8 Bilder/s gegen im Takt; mit Auslassen 38 gegen
  8 ausgelassene Bilder in 15 s (`results/Auslassen-2026-11-21.md:72-73`). Er gilt, solange der tote Puffer da ist;
  im Mittel sind es 0,89–0,97 Puffer, er fehlt also nur kurz nach einem Schlüsselbild.
- *Bitgenauigkeit:* Jedes herausgegebene Bild bleibt exakt. Prüfen:
  - am Mac mit dem Pixel-Modell und einer künstlichen Puffergrenze;
  - auf der Konsole mit dem Modul-Check aller vier 4K-Clips und der 1440p-Clips mit nur 6 Puffern, damit die Freigabe
    oft greift;
  - für den Stummschalt-Weg mit einem eigenen Diagnose-Strom, der Platz 3 nach dem Schlüsselbild liest.
- *Wechselwirkung:* Die Gewinne von M4.1, M4.2 und M4.3 addieren sich nicht. Der erste zusätzliche Puffer bringt die
  8 %, ein zweiter weniger. Mit M4.1 kann TEE Vanced seine 4K-RSX-Setups mit größeren Pools fahren.

**M4.2 – Anzeige entkoppeln.**
- *Was sich ändert:*
  - TEE Vanceds Oberfläche holt bei jedem Present ein Bild (`video-player.h:3-7`) und zeichnet es aus den Ebenen im
    Decoderpuffer (`video-player.h:78-89`). Das Bild bleibt dafür bis nach dem Umschalten belegt (DISPLAYING,
    RETIRING; Ring bei 4K 3 Bilder: `video-player.c:130`, `video-player.h:34-38`).
  - Neu wird jedes neue Bild einmal, sobald es fällig wird, in eine eigene 1080p-Fläche im RSX-Speicher gezeichnet
    (YUV nach RGB, verkleinert). Nach diesem Zeichnen (eine Back-End-Marke) geht der Decoderpuffer zurück.
  - Die Oberfläche setzt jedes Present aus dieser Fläche zusammen.
  - Das nächste Bild wird bis zu einem Bild früher in einen dritten Bildschirmpuffer gezeichnet. Umgeschaltet wird im
    richtigen Vblank vom PPU aus (`cellGcmSetFlipImmediate` aus dem Vblank-Handler), so wie es
    `results/Anzeige-4K-2026-11-21.md:107-113` beschreibt.
  - In der Test-App gilt der zweite Teil für `vshow.c`. Sie zeichnet schon einmal in den hinteren Puffer.
- *Warum es Zeit spart:*
  - Bei 4K hält die App dann statt bis zu 3 nur noch 1–2 Decoderbilder: das fertige nächste und kurz das gerade
    gezeichnete. Das wirkt wie 1–2 Puffer mehr, also etwa der Gewinn von M4.1.
  - Zeichnet die Oberfläche heute bei jedem Present aus den 4K-Ebenen, liest die RSX sie bei 4K30 nur noch 30-mal statt
    60-mal je Sekunde aus dem Hauptspeicher. Das halbiert die Texturlesungen der Anzeige, gut für K5.
  - Das Umschalten hängt nicht mehr an der Befehlsschlange hinter den Vorhersage-Zeilen. Mit RSX vergehen dort im
    Mittel 14 ms, höchstens 29 ms, ohne RSX 12 ms, höchstens 14 ms. Die späten Bildwechsel sollten damit etwa auf den
    Stand ohne RSX zurückgehen (London heute 113, ohne RSX 2 von 601).
- *Bitgenauigkeit:* Der Decoder bleibt unverändert. Zu prüfen ist, dass das Bild vor dem Zurückgeben wirklich gelesen
  ist (Marke nach dem Zeichnen), mit dem SHOW- bzw. SKIPSHOW-Prüflauf der Test-App und einem Bildvergleich auf der
  Konsole.
- *Voraussetzungen:* Die fünf Teilungsregeln aus `ps3/versions/3.70-vshow/README.md:23-29` gelten weiter. Eine
  1080p-Fläche (X8R8G8B8) hat 8,3 MB, zwei gut 16 MB RSX-Speicher, kein Hauptspeicher (K3).

**M4.3 – Vorhersagefläche als Zeilenring.**
- *Was sich ändert:*
  - Ein RSX-Platz bei 4K belegt heute 3264 Zeilen × 3840 Byte = 12,5 MB (`common/vp9_rsxmc.h:83-88`). Zwei Plätze sind
    24 MB, auf ganze MB gerundet (`ps3/source/rsx_mc.c:1082-1107`).
  - Mit einem Ring von R Superblockzeilen (Zelle n = (r mod R) × Spalten + c) braucht ein Platz bei 4K (60
    Superblock-Spalten, 20 Zellen je Zeile) 96 × R Zeilen: R = 8 sind 2,9 MB, R = 12 sind 4,4 MB.
  - `rsx_mc.c` legt die Flächen kleiner an. Der Zeichen-Thread prüft vor Zeile r zusätzlich den Fortschritt des Bildes
    selbst (pix_prog.rows des Zielbildes ≥ r − R + 1, wie `released()` für die Referenzen). Zwei Zeilen Spielraum
    decken den Schleifenfilter-Abstand.
  - `put_last` in `common/vp9_rsxmc.c` und die Zelladresse in der Pixel-SPU (`ps3/spu_pixel/source/main.c:669-670`)
    rechnen r mod R. R kommt über ein Jobfeld (pad4).
- *Warum es Zeit spart:*
  - Bei 2 Plätzen sinkt der Bedarf von 24 auf 6–9 MB (−15 bis −18 MB). Das reicht für einen 7. Bildpuffer
    (13,5 MB) im heutigen 152-MB-Rahmen.
  - Oder für 3 Plätze in 13 MB statt 36 MB.
  - Die RSX ist ohnehin nur so weit voraus, wie die Referenzzeilen erlauben. 8–12 Zeilen decken ihre Latenz von 2–6 ms
    (eine Zeile dauert je Hälfte etwa 1,7 ms).
- *Bitgenauigkeit:*
  - Mac: Das Modell muss die Zeilen dann erst bei Bedarf nachbilden statt alle vorab.
  - Konsole: Modul-Check aller 4K-Clips mit RSX und der RSX-Prüfmodus PIXJ_RSX_CHECK, der jeden RSX-Block mit der
    eigenen Vorhersage vergleicht.
  - Danach `tools/pb_profile_pixel.sh` neu laufen lassen.
- *Wechselwirkung:* M4.3 macht M4.4 in TEE Vanceds Speicher erst möglich.

**M4.4 – Startblase bei 4K schließen.**
- *Was sich ändert:*
  - `rsx_slots` = 3 bei 4K.
  - Mit einem 7. wirksamen Puffer nimmt `advance` das übernächste Bild schon, während seine Vorgänger laufen. Das tut
    die Schleife in `ps3/source/tee_vp9.c:1307-1322` von selbst, sobald Puffer und Task frei sind. Dabei werden auch
    seine Records kopiert.
  - Mit dem 3. Platz bekommt es sofort einen RSX-Platz (`ps3/source/tee_vp9.c:599-653`). Der Bau-Thread baut seine
    Zeilen, der Zeichen-Thread zeichnet sie, sobald die Referenzzeilen fertig sind.
- *Warum es Zeit spart:*
  - Heute wartet ein Pixel-Paar am Bildanfang auf Bau, Befehle und RSX-Latenz von Zeile 0. Bauzeit 15,72 ms / 34 Zeilen
    = 0,46 ms, Befehle 7,07 / 34 = 0,21 ms, Zeilen-Label 2,2–3,7 ms. Mit Abfrage und Kopie sind das etwa 3–5 ms je
    Hälfte und Bild.
  - Bei 54–60 ms je Hälfte sind das 5–9 % der Pixel-SPE-Zeit. Abzüglich der Fälle, in denen die Referenz selbst noch
    fehlt, bleiben +3 bis +6 %.
  - Heute bringen 3 Plätze nichts (28,3 gegen 28,4 Bilder/s), weil bei 6 Puffern kein drittes Bild genommen werden
    kann.
- *Bitgenauigkeit:* Es werden nur Zeitpunkte verschoben. Prüfen mit Modul-Check und Flush-Test bei 4K mit RSX.
- *Voraussetzung:* ein 7. wirksamer Puffer (M4.1, M4.2 oder M4.3) und Speicher für den 3. Platz. Mit M4.3 sind das
  etwa +4–5 MB (Fläche und 1 MB Zeilenring), sonst +13,5 MB.

**M4.5 – tieferer Entropie-Vorlauf bei 4K.**
- *Was sich ändert:*
  - Heute reserviert jeder gesendete Frame je SPE `OUT_CAP` = 5 MB, bis er beantwortet ist. Der Pool hat 2 × 5 MB
    (`ps3/source/tee_vp9.c:243-248`). `ent_place` findet deshalb für einen dritten Frame keinen zusammenhängenden
    Platz, solange der älteste nicht genommen ist.
  - Neu bekommt jede Entropie-SPE nur einen offenen Auftrag mit 5-MB-Reserve. Beantwortete Frames bleiben mit ihrer
    echten Größe (Wald im Mittel 0,9 MB für beide SPEs) wie in einem Ring im Pool.
  - `DEPTH` steigt auf 8, `lead` bei 4K auf 6–8. Die Ergebnis-Felder und Zeilentabellen (je 4 KB) wachsen mit.
- *Warum es hilft:*
  - Die Entropie hat bei 4K rund ein Drittel Luft (21,2 ms bei 31–33 ms je Frame). Mit tieferem Vorlauf rechnet sie
    Frames voraus, statt zu warten (heute warten 125 von 185 Frames).
  - Kommt ein großes Schlüsselbild, dauert sein Lesen das Mehrfache (bei 1440p das 2,5- bis 3,8-Fache, bei 4K mit
    zehnfacher Größe vermutlich mehr). Die Pixel-SPEs arbeiten dann die vorausgelesenen Frames ab, statt leerzulaufen.
  - Die heutigen bis 131–138 ms Rückstand nach den Schlüsselbildern des Walds sollten um 20–70 ms kürzer werden.
    Ganz weg gehen sie nicht, denn das Schlüsselbild kostet auch die Pixel-SPEs mehr. Wie viel, hängt an der
    unbekannten Lesezeit eines 4K-Schlüsselbilds (Offene Frage 3).
- *Bitgenauigkeit:* Es ändern sich nur Reihenfolge und Platz. Prüfen mit Modul-Check und Flush-Test (`restart()` setzt
  den Vorlauf zurück) bei 4K und 1440p.
- *Wechselwirkung:*
  - Mit TEE Vanceds kleinen Pools (6 MB je SPE im ersten 4K-RSX-Setup) bleibt kein Platz für Vorlauf.
  - Der Ausfall-Weg muss bleiben (RES_OUT_FULL).
  - Die Reserve nach der Blockgröße zu bemessen wäre billiger, ist aber nicht sicher begrenzt.

**M4.6 – PPU-Arbeit des RSX-Teils senken.**
- *Was sich ändert:*
  - `put()` in `common/vp9_rsxmc.c:51-77` zählt `L->n[list]` und `L->rects` über den Speicher hoch. Auf dem PPU kostet
    jedes solche Lesen direkt nach dem Schreiben einen Load-Hit-Store-Stau von rund 40 Takten (Kommentar in
    `ps3/source/rsx_mc.c:555-556`). Neu bleiben die Zähler je Zeile in Registern.
  - `coefs_end` (`common/vp9_rsxmc.c:185-209`) läuft je Block über alle Transformblöcke, beim Wald 49.000 Einträge und
    576 KB je Frame. Das fällt weg, wenn die Entropie-SPU die Blocklänge in den Record schreibt (dann spart auch die
    Pixel-SPU ihr `ticks_coef`) oder je Zeile eine knappe Liste der Inter-Blöcke ausgibt.
  - Wahlweise schreibt der Bau die 16-Byte-Ecken direkt, ohne Umweg über `rsxmc_rect` und die Zeilenringe.
- *Warum es Zeit spart:*
  - Der Bau braucht auf dem PPU 15,7 ms je Frame, am Mac 0,60 ms (`results/fps-plan-2026-11-25/work-4/sim/builder-forest4k.txt:2`).
    Das 26-fache deutet auf Stalls (Load-Hit-Store, Cache-Fehlgriffe, geteilter Kern), nicht auf die Rechenmenge.
  - Geschätzt −30 bis −50 % Bauzeit: −5 bis −8 ms je 4K-Frame, −2 bis −4 ms bei 1440p.
  - Mehr fps gibt das nur, wenn der PPU in TEE Vanced knapp ist. Sonst bekommen TEE Vanceds übrige Threads Luft.
- *Bitgenauigkeit:* Am Mac die Rechtecklisten alt gegen neu Byte für Byte über alle Clips vergleichen. Auf der Konsole
  PIXJ_RSX_CHECK. Bei geändertem Record-Format zusätzlich EFAST und der Modul-Check.
- *Wechselwirkung:* M4.6 schafft PPU-Luft für M4.9.

**M4.7 – Wartegründe zählen.**
- *Was sich ändert:*
  - `tvp9_stats` bekommt am Ende Zähler: Frames, die auf einen Bildpuffer warteten (`ps3/source/tee_vp9.c:965-966`);
    Zeit ohne jeden SPE-Auftrag; Zeit, in der der Eingang leer war.
  - Aus `pix_result` kommen dazu die Summen von `ticks_wait_rsx`, `ticks_wait_half` und `ticks_wait_prog`
    (`ps3/source/vp9_pix_job.h:168-187`), die die Pixel-SPU schon liefert.
  - Die busy-Zeit zählt die PPU-Arbeit in `advance` mit (`ps3/source/tee_vp9.c:1461-1464`).
- *Warum es hilft:* TEE Vanced sah bei einem 4K30-Video 23 Bilder/s, „busy“ 29,5 Frames/s. Ob die bis zu rund
  15–20 % Leerlauf vom Netz, von den Puffern im Ring oder vom PPU kommen, entscheidet, ob M4.1/M4.2 oder M4.8 zuerst
  kommt.
- *Bitgenauigkeit:* nicht betroffen. K4 bleibt: neue Felder nur am Ende, wie 0.3.2 `skipped`.

**M4.8 – Rückfall in TEE Vanced nach Messung.**
- *Was sich ändert:*
  - In `video-player.c` gelten bei 4K auch mit RSX die Schwellen der SPEs (16/13 Mbit/s,
    `video-player.c:536-539`).
  - Neu bekommt 4K mit RSX eigene Schwellen. Messbar ist das in TEE Vanced nach M4.7, und erst nach M4.1 oder M4.2
    lohnt es sich. Die Test-App hält den Wald (21,8 Mbit/s) mit RSX, 6 Puffern und Auslassen im Takt.
  - Die 1440p-RSX-Schwelle (30 Mbit/s) kann mit Auslassen steigen: yt_elden mit 38 Mbit/s hält mit RSX und Auslassen,
    höchstens 58 ms zu spät, mit Anzeige 65 ms.
  - Später kann die Regel neben der Cue-Bitrate die laufende Fähigkeit nutzen (1000/Entropie-ms, 4000/Pixel-ms), wie
    TEE Vanceds Start-Probe schon.
- *Warum es hilft:* Mehr Zeit in 1440p bzw. 4K bei gleicher Flüssigkeit. Geschätzt +3 bis +5 Mbit/s Schwelle bei 4K
  und +3 bis +6 Mbit/s bei 1440p. Abgezogen ist schon, dass TEE Vanced mehr Puffer hält als der Test-Player und der
  PPU dort mehr zu tun hat.
- *Prüfung:* TEE Vanced mit dem Bench (Zähler shown, late, repeats, toLow) an Wald-, London- und Elden-Passagen.
  Der Decoder bleibt unverändert, also nicht bitkritisch.

**M4.9 – PPU als dritter Entropie-Arbeiter.**
- *Was sich ändert:*
  - Ein PPU-Thread holt sich über denselben Spaltenzähler (`ps3/spu/source/main.c:466-473`, lwarx/stwcx auf derselben
    Cache-Zeile) eine Kachelspalte. YouTube-1440p hat 8 Kachelspalten.
  - Er parst sie mit `common/vp9_parse.c`, schreibt Records in einen dritten Teil und die Vektoren in die gemeinsamen
    Puffer.
  - Beim Zählertausch (`ps3/spu/source/main.c:330-371`) sind es dann drei Teilnehmer.
- *Warum es hilft:*
  - Die Entropie ist bei schweren Passagen die Grenze. Mit 8 Spalten auf zwei SPEs liest jede 4. Holt der PPU eine,
    sind es 3,5. Das spart bis zu 12 %, wenn der PPU seine Spalte nicht langsamer liest als eine SPE ihre 3,5.
  - Bei yt_elden begrenzt danach die Pixel-Stufe (69,8 Frames/s), also +0 bis +2 fps; bei 31–42 Mbit/s bis +4 fps.
- *Bitgenauigkeit:* Am Mac den Parser mit drei Teilen gegen die Records von heute vergleichen (wie 3.76 Byte für
  Byte), auf der Konsole EFAST und den Modul-Check.
- *Risiko:*
  - Der RSX-Teil belegt schon 0,5–0,8 PPU-Threads. Ein verdrängter PPU-Thread hält das Bildende beider SPEs auf.
  - Erst nach M4.6 und einer PPU-Messung in TEE Vanced sinnvoll.

**M4.10 – dynamische SPE-Rolle.**
- *Was sich ändert:*
  - Eine Entropie-SPE, die auf Platz wartet (bei 4K 31–47 % ihrer Zeit: Wald 21,2 ms, London 16,3 ms bei 31–33 ms je
    Frame), lädt das Pixelprogramm nach oder trägt einen Pixel-Teilauftrag in sich und rechnet einen Teil eines
    Bildes. Dafür taugt etwa der Schleifenfilter, die Pixel-SPU kennt schon die Teilung in Rekonstruktion und Filter
    (PIXJ_PART_REC, PIXJ_PART_LF).
  - Dazu gehören das Sichern des Parserzustands (Wahrscheinlichkeiten, Kontexte) und ein Planer in `advance`.
- *Warum es hilft:*
  - Bei 4K ist die Pixel-Stufe die Grenze, die Entropie hat Luft. 2 × 0,31–0,47 SPE mehr Pixelzeit wären im
    Idealfall +15 bis +23 %.
  - Abzüglich Programmwechsel, grober Aufträge und Kopplung bleiben geschätzt +5 bis +10 %.
  - Bei 1440p60 (yt_elden ausgeglichen) und beim Feuerwerk (entropiegebunden) bringt es nichts.
  - Warnsignal: Pixelaufträge sind heute Bildhälften. Mit 2 + 3 SPEs fiel yt_blizzard von 62,5 auf 35,3 Bilder/s.
    Eine einzelne Zusatz-SPE ohne Partner hilft nur mit feinerer Aufteilung.
- *Bitgenauigkeit:* Modul-Check und EFAST. Der Zustandswechsel ist der heikle Teil.
- *Wechselwirkung:* M4.10 konkurriert mit M4.5 um dieselbe Leerlaufzeit der Entropie-SPEs.

**M4.11 – RSX-Anteil nach Kostenmodell.**
- *Was sich ändert:*
  - `rsx_epoch_end` (`ps3/source/tee_vp9.c:543-583`) probiert Nachbarstufen je 12 Frames aus.
  - Neu zählt der Rechteckbau je Zeile Bildpunkte nach Kopie, einem und zwei Durchgängen (das Mac-Modell kann das
    schon, `results/fps-plan-2026-11-25/work-4/sim/rsx-forest4k.txt:19-22`).
  - Mit dem Kostenmodell (1,18–1,5 ns je Bildpunkt, 80 ns je Rechteck) und dem Rückstand der RSX wird die Stufe je Bild
    gewählt.
- *Warum es hilft:* Das Probieren kostete in 3.48 0,2–1,7 Bilder/s, damals mit Stufen der Doppelvorhersage
  (`results/RSX-Kostenmessung-und-3.48-2026-11-11.md:121-124`). Seit 3.54 läuft es ruhiger, mit 0–2 Wechseln je Lauf.
  Bei Szenenwechseln greift das Modell sofort. Geschätzt +0 bis +2 %, der kleinste Hebel hier.
- *Bitgenauigkeit:* Welche Blöcke die RSX vorhersagt, ändert das Ergebnis nicht, beide Wege sind bitgenau. Prüfen
  mit PIXJ_RSX_CHECK.
- *Wechselwirkung:* Die Anzeige (M4.2) ändert die freie RSX-Zeit, das Modell muss sie mitrechnen.

**Randbedingungen K1–K6 für alle Maßnahmen.**
- **K1:** Jede Maßnahme lässt die Bytes jedes herausgegebenen Bildes gleich. M4.1 kann in einem nicht-YouTube-Strom
  Bilder zurückhalten, nie falsche ausgeben.
- **K2:** Keine braucht eine 7. SPE. M4.9 nutzt den PPU, M4.10 die vorhandenen 6 SPEs. Der Ton bleibt auf dem PPU;
  M4.6 gibt ihm eher Luft.
- **K3:** Unterm Strich kein Mehrbedarf an Hauptspeicher. M4.3 spart 15–18 MB, M4.4 braucht mit M4.3 davon wieder
  4–5 MB, M4.2 nur RSX-Speicher. M4.5 bleibt in den heutigen Pools.
- **K4:** `tee_vp9.h` wächst höchstens am Ende von `tvp9_stats` (M4.7).
- **K5:** M4.2 senkt die RSX-Last der Anzeige. M4.4 zeichnet dieselben Zeilen nur früher. M4.11 rechnet die Anzeige ein.
- **K6:** Grundlage sind die acht YouTube-Clips; eigene Kodierungen nur als Diagnose (M4.1, Stummschalt-Weg).

## Schon versucht

- **Pools statt fester Fächer (0.3.1):**
  - 4K passt mit RSX in 152 MB statt 188.
  - Die knappen Pools (2 × 6 + 12 MB) kosten 1–2 %, beim Feuerwerk 17 % (`results/4K-Speicher-2026-11-15.md:93-96`).
  - Die Records werden nur noch einmal kopiert.
- **RSX-Plätze:**
  - 2 statt 3 ab 4K sind gleich schnell, ±0,3 % (`results/4K-Speicher-2026-11-15.md:123`), und sparen 12 MB.
  - Der Grund ist der Puffermangel (siehe M4.4).
- **Mehr Tasks und Puffer bei 1440p mit RSX** (3.75): 6 Tasks / 10 Bilder 59,6 statt 58,8 Bilder/s auf yt_elden,
  7 / 9 59,2. 5 Tasks / 12 Bilder ließ den RSX-Teil in der Test-App nicht starten.
- **Auslassen (0.3.2):**
  - Marge 0 ms hilft kaum, 100 ms ist am besten, 200 ms lässt mehr aus ohne Nutzen
    (`results/Auslassen-2026-11-21.md:94-96`).
  - Der Wald mit RSX und 6 Puffern hält damit den Takt.
  - Das Feuerwerk bleibt entropiegebunden.
- **Anzeige:**
  - 3.70: Die Teilungsregeln gelten; die Anzeige kostet bei 1440p 0,5–4 Bilder/s.
  - Drei Bildschirmpuffer und ein Bild einen Vblank voraus sind dort nicht probiert
    (`ps3/versions/3.70-vshow/README.md:47-48`).
  - 3.79: bitgenau auch bei 4K, mit RSX jedes fünfte Bild einen Vblank spät. Die Abhilfe mit FlipImmediate ist
    beschrieben, aber nicht gebaut.
  - TEE Vanced gibt Bilder nach dem Umschalten zurück (vp9-release=early).
- **RSX-Fläche und Vorhersage:**
  - 3.44 gepackte Fläche: bitgenau, aber die RSX war doppelt so langsam, verworfen.
  - 3.50 Zellen 192 × 32: 32 statt 128 Listenelemente, in Gebrauch.
  - 3.76: bei 4K 20 Zellen je Zeile wegen der 4096-Zeilen-Grenze; die Marke trägt 6 Bit für die Zeile.
- **RSX-Last:**
  - 3.47/3.48 Doppelvorhersage auf der RSX: bitgenau, aber langsamer, weil die RSX schon voll ist, deshalb aus.
  - W3T: 12 % schneller, in Gebrauch.
  - 3.46: Größengrenze ~3.700 Blöcke je Bild, abgelöst durch Probieren (3.48), 3.54 ruhiger.
  - 3.50: Die RSX wartet nicht mehr auf ihr Back-End (34 µs je Zeile).
- **RSX-Synchronisation und Ausfall:**
  - 3.42: Marke statt Label, weil das Label rund 10 µs vor den letzten Pixeln kommt.
  - 3.72: Bei einem RSX-Ausfall läuft der Decoder auf den SPEs weiter.
  - 3.69/3.71: eigener Befehlsschreiber, Vertex-Ring 3 MB im eigenen Speicher.
- **SPE-Aufteilung** (3.63, yt_blizzard / yt_confetti / yt_costarica):
  - 1 + 4 SPEs mit RSX: 55,7 / 49,8 / 67,3 Bilder/s;
  - 2 + 3 SPEs mit RSX: 48,2 / 58,7 / 55,4;
  - beide deutlich unter 2 + 4 (77,2 / 73,4 / 76,0).
- **Entropie:** Gemeinsamer Spaltenzähler und Treffen am Bildende (3.43). 8 Kachelspalten mit 2 SPEs bringen nur
  +1,3 % (eigener Clip, `results/VP9-Sondertest-8-Kachelspalten-2026-11-10.md:15-16`).
- **Ton auf dem PPU** (3.58): Das Bildtempo bleibt gleich, Opus braucht 3,0–3,5 % eines Threads.
- **Größenwechsel ohne Flush** (0.2.2): kostet einmal etwa 5 Frames Pipeline-Tiefe. Dazu kommt das Löschen der
  Puffer in `geometry()`.
- **In TEE Vanced** (`video-player.c`):
  - 1440p ↔ 1080p nach Cue-Bitrate: 15/12 Mbit/s mit den SPEs, 30/25 mit RSX;
  - 4K ↔ 1440p bei 16/13 Mbit/s, früher 20/16;
  - Start-Probe nach Fähigkeit (1,05 × Bildrate) und Sicherheitsnetz;
  - Schlüsselbildgrenzen 600 KB (1440p) und 1200 KB (4K);
  - höchstens 2 s Vorlauf beim Füttern;
  - Ring 4 (1440p) / 3 (4K).

## Offene Fragen

Vorschläge für Konsolenläufe des Fahrers:

1. **TEE Vanced 4K30 mit RSX, Wartegründe.** Wie oft wartet `take_frame` auf einen Bildpuffer, wie lange gibt es gar
   keinen SPE-Auftrag, und wann war der Eingang leer? Gemessen am Norwegen- und London-Video, nach M4.7. Das entscheidet
   zwischen M4.1/M4.2 und Netz.
2. **Startblase messen:** `ticks_wait_rsx` der Pixel-SPU getrennt für die erste Zeile eines Bildes und den Rest, bei
   yt_forest4k und yt_london4k mit 2 Plätzen. Das bestätigt oder widerlegt die 3–5 ms je Hälfte von M4.4.
3. **Entropie eines 4K-Schlüsselbilds:** EFAST je Frame für yt_forest4k Frame 0 (951 KB) und das Schlüsselbild bei
   Bild 240 (881 KB) der ganzen Passage. Davon hängt der Gewinn von M4.5 ab.
4. **TEE Vanceds erstes 4K-RSX-Setup** (7 Puffer, 3 Tasks, Pools 6 + 12 MB, 156 MB) ist laut Kommentar nicht gemessen.
   In der Test-App im Player-Tempo an Wald und London messen, gegen 6 Puffer mit Standard-Pools.
5. **PPU-Last in TEE Vanced** bei 1440p60 und 4K30 mit RSX und Ton: Anteile der Threads (Oberfläche, Netz, Opus, RSX-Bau,
   RSX-Zeichnen, Decoder). Ist der PPU dort knapp? Das entscheidet über M4.6 und M4.9.
6. **Welche RSX-Stufe hält die Steuerung bei 4K?** Der Baustein schreibt die Stufe nicht ins Protokoll. Eine
   Logzeile in `tvp9_close` neben `rsx_mc_report` reicht (`ps3/source/tee_vp9.c:1620-1628`).
7. **Nach M4.1:** Wald und London 4K mit RSX, 6 Puffern und 3 statt 2 RSX-Plätzen im Player-Tempo, ohne und mit
   Anzeige. Zeigt, wie viel M4.4 dazu bringt.
8. **vshow mit drei Bildschirmpuffern und FlipImmediate:** späte Bildwechsel bei yt_london4k und yt_elden mit RSX, gegen
   die 113 von 601 von heute.
9. **Wohin die 15,7 ms des Rechteckbaus gehen:** In einer Messfassung `coefs_end`, die Fenster und `put()` sowie die
   Kopie in den Zeilenring auf dem PPU getrennt messen (Zeitbasis). Das Mac-Modell kann das nicht sagen, der Mac ist
   26-mal schneller. Davon hängt die Schätzung für M4.6 ab.
