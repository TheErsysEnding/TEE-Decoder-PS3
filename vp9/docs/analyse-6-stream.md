# Stream-Eigenschaften der Zielclips (fps-plan, Blatt 1.1.6, 25.11.2026)

Gemessen an den 8 Zielclips und an den 5 längeren Abschnitten, aus denen sie geschnitten sind (zusammen 13 Dateien,
10 697 kodierte Bilder). Jedes Bild wurde mit einem eigenen Skript zerlegt: Superframes geteilt, unkomprimierter Kopf
gelesen, die 4-Byte-Kachelgrößen hinter dem komprimierten Kopf gelesen. Alle verglichenen Werte stimmen mit ffmpegs
`trace_headers` überein: 15 Kopffelder, die Größe des komprimierten Kopfs samt Bitposition und die Bildgröße. Daraus ist abgeleitet, was jedes Bild für die Entropie von früheren Bildern braucht. Dazu
kommen ein Kachelmodell, geprüft an den gemessenen EFAST-Wartezeiten, und der Bitratenverlauf je Sekunde.
Arbeitsdateien: `results/fps-plan-2026-11-25/work-6/`.

## Kurzfassung

- **Zwei Familien von YouTube-Streams.**
  - **Familie A** (yt_blizzard, yt_confetti, yt_costarica, yt_london4k, yt_costa4k): `frame_parallel_decoding_mode = 1`
    in jedem Bild, keine Rückwärtsanpassung, 2 Kontextplätze, keine Nicht-Referenzbilder.
  - **Familie B** (yt_elden, yt_forest4k, yt_fw4k, also genau die drei schweren Clips): Anpassung in 100 % der Bilder.
    Sie hat 3 Kontextplätze: 0 für gezeigte Referenzbilder, 1 für versteckte Bilder, 2 für Nicht-Referenzbilder.
  - Die längeren Abschnitte bestätigen das, z. B. 2889 von 2889 Bildern im 43,6 s langen Elden-Abschnitt.
  - Beim einzigen Video, das in 1440p und 4K vorliegt (Costa Rica), ist die Bildstruktur in beiden gleich. Die Familie
    hängt also wohl am Video, nicht an der Auflösung; ein Wechsel auf 1440p entkommt ihr nicht.
- **Erlaubte Parallelität der Entropie.**
  - In Familie A darf jedes Bild nach dem komprimierten Kopf seines Vorgängers anfangen. 90-92 % der Bilder warten
    dann nur spaltenweise auf die Vektoren des Vorgängers, 8-9 % gar nicht.
  - In Familie B brauchen 54-74 % der Bilder die Zähler des ganzen Vorgängers. Daran ändert keine Planung etwas.
  - Frei sind in allen 13 Dateien jedes Bild nach einem versteckten Bild und jedes versteckte Bild direkt nach einem
    Schlüsselbild.
- **Kacheln.**
  - Immer 8 Spalten und 1 Zeile, Spaltenbreite 320 px (1440p) bzw. 448/512 px (4K).
  - Die Bytes verteilen sich sehr ungleich: eine Spalte hat 0,3 bis 26 %, die größte Spalte eines Bildes im Mittel
    das 1,4- bis 2,3-Fache der mittleren.
  - Zwei Entropie-SPEs warten am Bildende gemessen 1,0-2,3 % ihrer Zeit, bei yt_fw4k 5,5 %. Mein Modell trifft das auf
    höchstens 0,6 Punkte genau.
  - Drei SPEs wären mit dem Treffen je Bild nur zu 89-96 % ausgelastet.
- **Auslassen.**
  - Familie B hat 8,9-17,6 % auslassbare gezeigte Bilder, Familie A keine.
  - Diese Bilder tragen nur 0,0-0,4 % der Bytes, und das Folgebild liest ihre Vektoren in 97-100 % der Fälle (sonst
    folgt ein Schlüsselbild).
  - Auslassen spart also Pixel- bzw. RSX-Arbeit, aber keine Entropie. Beim Feuerwerk, wo die Entropie begrenzt, hilft
    es deshalb nicht.
- **Versteckte Bilder (Alt-Ref).**
  - Sie sind 7,5-15,1 % der kodierten Bilder, tragen aber 25-61 % der Bytes.
  - 60 gezeigte Bilder/s bei 1440p brauchen deshalb 64,9-66,6 dekodierte, 30 bei 4K 32,4-35,3 (yt_fw4k 35,2).
  - Der größte Brocken ist das Paar aus Schlüsselbild und dem versteckten Bild danach: bei yt_forest4k 1636 KB.
    Hochgerechnet sind das 234-432 ms Entropie mit 2 SPEs, also 7-13 Bildabstände.
- **Bitrate.**
  - Im Elden-Abschnitt liegen 22 von 43 Sekunden über 30 Mbit/s, die höchste Sekunde hat 42,3 Mbit/s.
  - Der Clip yt_fw4k hat 52,0 Mbit/s, nicht die bisher genannten 44. Die 44,6 Mbit/s sind das Mittel seines ganzen
    Schlüsselbild-Abschnitts. Die stärkste Sekunde des Feuerwerks-Abschnitts hat 65,9 Mbit/s.

## Quellen

- Clips (nur gelesen): `~/Library/Caches/tee-vp9-streams/youtube/yt_elden.ivf`,
  `~/Library/Caches/tee-vp9-streams/youtube/yt_blizzard.ivf`, `~/Library/Caches/tee-vp9-streams/youtube/yt_confetti.ivf`,
  `~/Library/Caches/tee-vp9-streams/youtube/yt_costarica.ivf`
- 4K-Clips: `~/Library/Caches/tee-vp9-streams/work-4k/sonder_hard_yt_london4k.ivf`,
  `~/Library/Caches/tee-vp9-streams/work-4k/sonder_hard_yt_forest4k.ivf`,
  `~/Library/Caches/tee-vp9-streams/work-4k/sonder_hard_yt_fw4k.ivf`,
  `~/Library/Caches/tee-vp9-streams/work-4k/sonder_hard_yt_costa4k.ivf`
- Längere Abschnitte (nur gelesen): `~/Library/Caches/tee-vp9-streams/youtube/elden-dl/elden_1705.webm`,
  `~/Library/Caches/tee-vp9-streams/youtube/4k-dl/london4k_313.webm`,
  `~/Library/Caches/tee-vp9-streams/youtube/4k-dl/forest4k_313.webm`,
  `~/Library/Caches/tee-vp9-streams/youtube/4k-dl/fireworks4k_313.webm`,
  `~/Library/Caches/tee-vp9-streams/youtube/4k-dl/costarica4k_315.webm`
  - Die Clips sind darin Byte für Byte enthalten: yt_elden = Bilder 480-959, yt_fw4k = Bilder 320-388, die drei
    anderen 4K-Clips je ab Bild 0 (`results/fps-plan-2026-11-25/work-6/clip-in-section.md`).
- Projektwerkzeug: `tools/vp9_headers.py`, Ausgaben z. B. `results/fps-plan-2026-11-25/work-6/yt_elden-headers.md`
- Eigene Auswertung je Bild: `results/fps-plan-2026-11-25/work-6/vp9_frames.py`
  - schreibt je Datei `NAME-frames.tsv`, `NAME-seconds.tsv` und `NAME-stream.md`, z. B.
    `results/fps-plan-2026-11-25/work-6/yt_elden-frames.tsv`
- Übersicht und Modell: `results/fps-plan-2026-11-25/work-6/summary.py`, `results/fps-plan-2026-11-25/work-6/zusammenfassung.md`
- Aufteilungsmodell: `results/fps-plan-2026-11-25/work-6/split_model.py`, `results/fps-plan-2026-11-25/work-6/split-model.md`,
  `results/fps-plan-2026-11-25/work-6/split-noise.md`
- Gemessene Entropie-Zeiten je SPE (EFAST): `results/ps3-161-vp9-20261111-192853-efast-369self.log:19-40` (1440p, 3.69),
  `results/ps3-161-vp9-20261115-074232.log:19-40` (4K, 3.76 / 0.3.0)
- Code:
  - Kachelvergabe nach Bytes in `common/vp9_parse.c:2933-2988`;
  - Kontext und Vektoren in `common/vp9_parse.c:2910-2917` und `common/vp9_parse.c:3033-3050`;
  - Filterzuordnung in `common/vp9_parse.c:906`;
  - Treffen und Zähler in `ps3/spu/source/main.c:333-370` und `ps3/spu/source/main.c:416-436`;
  - Pixel-Aufträge folgen den Zeilen ihrer Referenzen: `ps3/source/tee_vp9.c:1075-1081`.
- TEE Vanced (nur gelesen): `results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:61-66` und
  `results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:120-135`
- Frühere Berichte:
  - `results/YouTube-Clips-auf-der-PS3-2026-11-11.md`, `results/Entropie-Stufe-3.68-2026-11-11.md`,
    `results/4K-Erkundung-2026-11-15.md` und `results/Auslassen-2026-11-21.md`;
  - `results/VP9-Sondertest-8-Kachelspalten-2026-11-10.md`, `results/Entropie-Stufe-3.52-2026-11-11.md` und
    `results/VP9-Stand-2026-11-09-Uebergabe.md`.

## Messwerte

| Größe | Clip | Wert | Quelle |
|---|---|---|---|
| Größe, Bildrate, Profil; gezeigte / kodierte / versteckte Bilder; tile_cols_log2 / tile_rows_log2 | yt_elden | 2560x1440, 60 fps, Profil 0; 480 / 533 / 53; 3 / 0 | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:10 |
| dasselbe | yt_blizzard | 2560x1440, 59,94 fps, Profil 0; 1105 / 1197 / 92; 3 / 0 | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:11 |
| dasselbe | yt_confetti | 2560x1440, 60 fps, Profil 0; 972 / 1053 / 81; 3 / 0 | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:12 |
| dasselbe | yt_costarica | 2560x1440, 59,94 fps, Profil 0; 1105 / 1196 / 91; 3 / 0 | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:13 |
| dasselbe | yt_london4k | 3840x2160, 29,97 fps, Profil 0; 191 / 207 / 16; 3 / 0 | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:14 |
| dasselbe | yt_forest4k | 3840x2160, 30 fps, Profil 0; 169 / 185 / 16; 3 / 0 | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:15 |
| dasselbe | yt_fw4k | 3840x2160, 29,97 fps, Profil 0; 69 / 81 / 12; 3 / 0 | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:16 |
| dasselbe | yt_costa4k | 3840x2160, 59,94 fps, Profil 0; 269 / 291 / 22; 3 / 0 | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:17 |
| Breite der 8 Kachelspalten | alle | 1440p: 8 × 320 px; 4K: 448 und 512 px im Wechsel | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:10-17 |
| error_resilient_mode, Segmentierung, intra-only, show_existing_frame | alle | 0 in jedem Bild aller 13 Dateien | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:10-22 |
| Rückwärtsanpassung an (frame_parallel_decoding_mode 0) | yt_elden | 533 von 533 Bildern; ganzer Abschnitt 2889 von 2889 | results/fps-plan-2026-11-25/work-6/yt_elden-stream.md:36, results/fps-plan-2026-11-25/work-6/yt_elden-lang-stream.md:36 |
| Rückwärtsanpassung an | yt_forest4k | 185 von 185; Abschnitt 491 von 491 | results/fps-plan-2026-11-25/work-6/yt_forest4k-stream.md:36, results/fps-plan-2026-11-25/work-6/yt_forest4k-lang-stream.md:36 |
| Rückwärtsanpassung an | yt_fw4k | 81 von 81; Abschnitt 728 von 728 | results/fps-plan-2026-11-25/work-6/yt_fw4k-stream.md:36, results/fps-plan-2026-11-25/work-6/yt_fw4k-lang-stream.md:36 |
| Rückwärtsanpassung an | yt_blizzard | 0 von 1197 (frame_parallel_decoding_mode 1 in jedem Bild, ebenso yt_confetti, yt_costarica, yt_london4k, yt_costa4k) | results/fps-plan-2026-11-25/work-6/yt_blizzard-stream.md:36, results/fps-plan-2026-11-25/work-6/zusammenfassung.md:28-40 |
| Kontextplatz frame_context_idx nach Bildart | yt_elden | Schlüsselbilder 0 (3), gezeigte Referenzbilder 0 (424), versteckte 1 (53), Nicht-Referenzbilder 2 (53) | results/fps-plan-2026-11-25/work-6/yt_elden-stream.md:30-33 |
| Nicht-Referenzbilder (refresh_frame_flags 0) je gezeigte Bilder | yt_elden | 53 von 480 = 11,0 %; Abschnitt 271 von 2616 = 10,4 % | results/fps-plan-2026-11-25/work-6/yt_elden-stream.md:43, results/fps-plan-2026-11-25/work-6/yt_elden-lang-stream.md:43 |
| Nicht-Referenzbilder je gezeigte Bilder | yt_forest4k | 15 von 169 = 8,9 %; Abschnitt 41 von 450 = 9,1 % | results/fps-plan-2026-11-25/work-6/yt_forest4k-stream.md:43, results/fps-plan-2026-11-25/work-6/yt_forest4k-lang-stream.md:43 |
| Nicht-Referenzbilder je gezeigte Bilder | yt_fw4k | 11 von 69 = 15,9 %; Abschnitt 109 von 618 = 17,6 % | results/fps-plan-2026-11-25/work-6/yt_fw4k-stream.md:43, results/fps-plan-2026-11-25/work-6/yt_fw4k-lang-stream.md:43 |
| Nicht-Referenzbilder je gezeigte Bilder | yt_costarica | 0 (ebenso yt_blizzard, yt_confetti, yt_london4k, yt_costa4k) | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:28-40 |
| Bytes der Nicht-Referenzbilder | yt_forest4k | 0,4 % aller Bytes, 3,5 KB je Bild (Abschnitt; im Clip 0,4 KB je Bild) | results/fps-plan-2026-11-25/work-6/yt_forest4k-lang-stream.md:44, results/fps-plan-2026-11-25/work-6/yt_forest4k-stream.md:44 |
| Bytes der Nicht-Referenzbilder | yt_elden | 0,2 % aller Bytes, 1,0 KB je Bild (Abschnitt; im Clip 0,3 %, 2,3 KB) | results/fps-plan-2026-11-25/work-6/yt_elden-lang-stream.md:44, results/fps-plan-2026-11-25/work-6/yt_elden-stream.md:44 |
| Folgebild liest die Vektoren des Nicht-Referenzbilds | yt_elden | 266 von 271 (Abschnitt; die 5 anderen stehen direkt vor einem Schlüsselbild) | results/fps-plan-2026-11-25/work-6/yt_elden-lang-stream.md:46 |
| Folgebild liest die Vektoren des Nicht-Referenzbilds | yt_fw4k | 106 von 109 (Abschnitt) | results/fps-plan-2026-11-25/work-6/yt_fw4k-lang-stream.md:46 |
| versteckte Bilder je kodierte Bilder | alle | 7,5 bis 15,1 %; yt_fw4k 14,8 % (Abschnitt 15,1 %) | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:28-40 |
| Bytes in versteckten Bildern | alle | 25,2 bis 60,6 % aller Bytes (yt_costarica 60,6 %, yt_confetti 25,8 %) | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:46-58 |
| mittleres verstecktes / mittleres gezeigtes Inter-Bild | yt_costarica | 21,9 × (yt_fw4k nur 2,2 ×) | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:49, results/fps-plan-2026-11-25/work-6/zusammenfassung.md:52 |
| kodierte Bilder je Sekunde Video | yt_elden | 66,62 (1,110 je gezeigtes Bild) | results/fps-plan-2026-11-25/work-6/yt_elden-stream.md:72 |
| kodierte Bilder je Sekunde Video | yt_fw4k | 35,18 (1,174 je gezeigtes Bild) | results/fps-plan-2026-11-25/work-6/yt_fw4k-stream.md:71 |
| Bild braucht die Zähler des ganzen Vorgängers (Treffen nötig) | yt_elden | 371 von 533 = 69,6 %; Abschnitt 71,3 % | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:64, results/fps-plan-2026-11-25/work-6/zusammenfassung.md:72 |
| Treffen nötig | yt_forest4k | 137 von 185 = 74,1 % | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:69 |
| Treffen nötig | yt_fw4k | 45 von 81 = 55,6 % | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:70 |
| Familie A: nur Vektoren des Vorgängers, spaltenweise / ganz frei | yt_blizzard | 91,8 % / 8,1 %; Treffen nötig 0 % | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:65 |
| Bild direkt nach einem versteckten Bild hängt nicht an diesem (frei) | alle | jedes; z. B. 273 von 273 (yt_elden, Abschnitt), 110 von 110 (yt_fw4k, Abschnitt) | results/fps-plan-2026-11-25/work-6/yt_elden-lang-stream.md:68, results/fps-plan-2026-11-25/work-6/yt_fw4k-lang-stream.md:68 |
| verstecktes Bild direkt nach einem Schlüsselbild hängt an keinem früheren Bild | alle | jedes in allen 13 Dateien; größtes Paar 1636 KB (yt_forest4k) | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:211-223 |
| Entropiezeit Schlüsselbild + verstecktes Bild, 2 SPEs, aus EFAST hochgerechnet | yt_forest4k | 234 bis 432 ms = 7,0 bis 12,9 Bildabstände | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:181 |
| dasselbe | yt_elden | 67 bis 90 ms = 4,0 bis 5,4 Bildabstände | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:176 |
| Schlüsselbild | yt_forest4k | 929 KB = 21,2 × mittleres gezeigtes Inter-Bild | results/fps-plan-2026-11-25/work-6/yt_forest4k-stream.md:54, results/fps-plan-2026-11-25/work-6/yt_forest4k-stream.md:56 |
| Schlüsselbilder im ganzen Abschnitt | yt_elden | 14 Stück, 110 bis 392 KB, Abstand 0 bis 300 Bilder (bis 5 s) | results/fps-plan-2026-11-25/work-6/yt_elden-lang-stream.md:13, results/fps-plan-2026-11-25/work-6/yt_elden-lang-stream.md:54-56 |
| gleiche Bildstruktur in 1440p und 4K desselben Videos | yt_costarica | je 1196 kodierte und 91 versteckte Bilder, Schlüsselbilder bei Bild 0, 252, 254, 464, 732, 950 | results/fps-plan-2026-11-25/work-6/yt_costarica-stream.md:12-13, results/fps-plan-2026-11-25/work-6/yt_costa4k-lang-stream.md:12-13, results/fps-plan-2026-11-25/work-6/yt_costarica-stream.md:53, results/fps-plan-2026-11-25/work-6/yt_costa4k-lang-stream.md:53 |
| Bitrate je Sekunde | yt_elden | 31,0 bis 42,3 Mbit/s, Mittel 38,5 | results/fps-plan-2026-11-25/work-6/yt_elden-stream.md:77 |
| Sekunden über 15 / über 30 Mbit/s, ganzer Abschnitt (43,6 s, im Mittel 22,85 Mbit/s) | yt_elden | 24 / 22 von 43 | results/fps-plan-2026-11-25/work-6/yt_elden-lang-stream.md:18, results/fps-plan-2026-11-25/work-6/yt_elden-lang-stream.md:78-79 |
| Bitrate des Clips | yt_fw4k | 51,97 Mbit/s (69 Bilder, 2,3 s) | results/fps-plan-2026-11-25/work-6/yt_fw4k-stream.md:18, results/fps-plan-2026-11-25/work-6/yt_fw4k-headers.md:8 |
| Bitrate je Sekunde, ganzer Abschnitt (20,6 s) | yt_fw4k | 12,5 bis 65,9 Mbit/s, 10 von 20 s über 30 Mbit/s | results/fps-plan-2026-11-25/work-6/yt_fw4k-lang-stream.md:77-79 |
| Abschnitt von Schlüsselbild zu Schlüsselbild, der den Clip enthält | yt_fw4k | 44,6 Mbit/s im Mittel, darin 1 s mit 61,9 Mbit/s | results/fps-plan-2026-11-25/work-6/yt_fw4k-lang-stream.md:82 |
| Bitrate je Sekunde, ganzer Abschnitt (15 s) | yt_forest4k | 17,0 bis 33,2 Mbit/s, 15 von 15 s über 15 Mbit/s | results/fps-plan-2026-11-25/work-6/yt_forest4k-lang-stream.md:77-78 |
| Bitrate je Sekunde, ganzer Abschnitt (20 s) | yt_london4k | 14,6 bis 24,1 Mbit/s, 19 von 20 s über 15 Mbit/s | results/fps-plan-2026-11-25/work-6/yt_london4k-lang-stream.md:75-76 |
| Bitrate je Sekunde | yt_blizzard | 11,2 bis 18,4 Mbit/s, 3 von 18 s über 15 Mbit/s | results/fps-plan-2026-11-25/work-6/yt_blizzard-stream.md:75-76 |
| höchste Bitrate über 6 aufeinanderfolgende Bilder | yt_fw4k | 126,0 Mbit/s (yt_elden 88,3 Mbit/s) | results/fps-plan-2026-11-25/work-6/yt_fw4k-stream.md:80, results/fps-plan-2026-11-25/work-6/yt_elden-stream.md:81 |
| Bytes je Kachelspalte, links nach rechts | yt_london4k | 2,8 bis 26,2 %; drei Spalten (21,1 / 26,2 / 22,9 %) tragen 70 % | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:193 |
| Bytes je Kachelspalte | yt_fw4k | linke Spalte 0,3 %, die übrigen 9,6 bis 16,5 % | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:195 |
| größte / mittlere Kachelspalte je Bild, Mittel über die Bilder | alle | 1,37 (yt_forest4k) bis 2,30 (yt_london4k) | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:189-196 |
| Warten am Bildende, 2 Entropie-SPEs, gemessen (EFAST, count swap) | yt_fw4k | 5,5 % (3,01 und 2,56 ms von 51,05 ms je Bild) | results/ps3-161-vp9-20261115-074232.log:32-34 |
| dasselbe | yt_elden | 1,4 % (0,21 und 0,20 ms von 14,35 ms je Bild) | results/ps3-161-vp9-20261111-192853-efast-369self.log:20-22 |
| dasselbe, übrige Clips | alle | 1,0 bis 2,3 % | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:105-112 |
| Modell (Spalten nach Bytes absteigend wie heute, Arbeit = Bytes) für dasselbe Warten | alle | 1,0 bis 2,6 %, yt_fw4k 5,6 %; höchstens 0,6 Punkte neben der Messung | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:105-112 |
| Modell: Spalten links nach rechts statt nach Bytes | alle | Warten 2,1 bis 9,4 % | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:105-112 |
| Modell (Arbeit = Bytes): Auslastung mit 3 Entropie-SPEs, Treffen je Bild / offene Bildgrenze | alle | 89,4 bis 95,6 % / 93,8 bis 99,9 % (Familie B höchstens 96,8 %) | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:118-133 |
| Modell: Durchsatz mit 3 statt 2 Entropie-SPEs | alle | ×1,35 bis ×1,45 mit Treffen je Bild; ×1,42 bis ×1,54 mit offener Bildgrenze | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:152-167 |
| Modell: feste beste Aufteilung statt Zähler, 2 SPEs; Zeit genau nach Bytes / mit 20 % Streuung und Nachziehen | yt_fw4k | 99,1 % statt 94,4 % / 95,5 % statt 95,9 % ausgelastet | results/fps-plan-2026-11-25/work-6/split-model.md:15, results/fps-plan-2026-11-25/work-6/split-noise.md:8-10 |
| eigene Kopfauswertung gegen ffmpeg trace_headers | alle | 0 Abweichungen in 13 Dateien; z. B. 46468 verglichene Feldwerte (yt_elden, Abschnitt) | results/fps-plan-2026-11-25/work-6/yt_elden-lang-stream.md:110-111 |
| Kachelketten (4-Byte-Größen enden genau am Bildende, Markerbit 0) | alle | 0 Fehler, z. B. 2889 von 2889 Bildern (yt_elden, Abschnitt) | results/fps-plan-2026-11-25/work-6/yt_elden-lang-stream.md:87 |
| Pixel: Bild ohne Bezug auf seinen Vorgänger | yt_elden | 266 im Abschnitt, jedes direkt nach einem Nicht-Referenzbild | results/fps-plan-2026-11-25/work-6/yt_elden-lang-stream.md:70 |
| Interpolationsfilter in tools/vp9_headers.py | yt_costarica | Beschriftung vertauscht: richtig sind regular 53 und smooth 17, das Werkzeug meldet 17 und 53 | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:235, common/vp9_parse.c:906 |

## Engpässe

- **Gerade die schweren Clips erlauben am wenigsten Parallelität über Bildgrenzen.**
  - yt_elden (1440p60), yt_forest4k und yt_fw4k (4K30) passen ihre Wahrscheinlichkeiten in jedem Bild an.
  - 69,6 / 74,1 / 55,6 % ihrer Bilder müssen deshalb warten, bis der Vorgänger ganz geparst und angepasst ist.
  - Frei von dieser Kette sind nur die versteckten Bilder (Kontext 1), die Nicht-Referenzbilder (Kontext 2) und das
    Bild nach einem versteckten Bild.
  - In Familie A, deren Zielclips ihr Ziel heute schon halten, wäre die Bildgrenze dagegen fast ganz offen.
- **Die Arbeit kommt in Brocken.**
  - Versteckte Bilder sind 7,5-15,1 % der Bilder, tragen aber 25-61 % der Bytes, im Mittel 2,2- bis 21,9-mal so viel
    wie ein gezeigtes Inter-Bild.
  - Am größten ist das Paar aus Schlüsselbild und dem versteckten Bild danach: 1636 KB bei yt_forest4k. Das sind
    234-432 ms Entropie mit 2 SPEs, 7-13 Bildabstände.
  - Genau dort lagen die Hänger im Player-Test (`results/Auslassen-2026-11-21.md:97-98`).
  - 60 gezeigte Bilder/s heißen 64,9-66,6 dekodierte Bilder/s, 30 gezeigte bei 4K 32,4-35,3.
- **Auslassen ist ausgeschöpft.**
  - Bitgenau auslassbar sind nur die Nicht-Referenzbilder. Das sind 8,9-17,6 % der gezeigten Bilder in Familie B und
    keine in Familie A.
  - Sie tragen 0,0-0,4 % der Bytes, ihre Vektoren braucht das Folgebild.
  - Auslassen entlastet also nur Pixel-SPEs und RSX, nie die Entropie. Bei yt_fw4k, wo die Entropie begrenzt
    (`results/4K-Erkundung-2026-11-15.md:148-149`), hilft es darum nicht.
- **Kachel-Parallelität: mit 2 SPEs fast ausgereizt, mit 3 SPEs wird das Treffen teuer.**
  - Die 8 Spalten sind sehr ungleich: eine Spalte trägt 0,3 bis 26 % der Bytes.
  - Mit 2 SPEs und der Vergabe nach Bytes (seit 3.26) bleiben gemessen 1,0-2,3 % Warten, bei yt_fw4k 5,5 %.
  - Mit 3 SPEs (8 Spalten = 3 + 3 + 2) und dem Treffen je Bild wären 4-11 % Leerlauf.
- **Die Bitrate liegt in schweren Passagen weit über den Schwellen von TEE Vanced.** Die Schwellen sind 15 / 30 Mbit/s
  bei 1440p (`results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:63-66`) und 16 Mbit/s bei 4K
  (`results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:120`).
  - Im Elden-Abschnitt liegen 22 von 43 s über 30 Mbit/s.
  - Der Wald liegt 15 von 15 s über 15 Mbit/s, London 19 von 20 s.
  - Das Feuerwerk liegt 10 von 20 s über 30 Mbit/s und erreicht bis 65,9 Mbit/s.
  - TEE Vanced entscheidet nach Cue-Abschnitten. Beim Feuerwerk deckt sich der Cue-Abschnitt 1:04-1:09 mit dem
    Abschnitt von Schlüsselbild zu Schlüsselbild (beide 44,6 Mbit/s).
  - In Abschnitten über 1 s liegt die stärkste Sekunde 1,1- bis 1,7-mal über dem Abschnittsmittel, beim Feuerwerk 61,9
    gegen 44,6 Mbit/s.

## Maßnahmen

| Nr | Maßnahme | Ziel | Gewinn | Aufwand | Risiko | Beleg | Quelle |
|---|---|---|---|---|---|---|---|
| M6.1 | Bildgrenze der Entropie öffnen, wo der Stream es erlaubt: kein Treffen am Bildende, wenn das nächste Bild nicht von den Zählern dieses Bildes ausgeht (Familie A immer; Familie B beim versteckten Bild, beim Nicht-Referenzbild und beim Bild nach einem versteckten); stattdessen wartet Spalte c des nächsten Bildes auf Spalte c dieses Bildes (Vektoren) | beide | Entropie −0,3 bis −2,6 % mit 2 SPEs; −3 bis −10 % mit 3 SPEs (Modell, je Clip) | großer Umbau (Protokoll der Entropie-SPUs, Zähler je Bild, 3 statt 2 Vektorpuffer, Auftragsfluss im PPU) | Reihenfolgefehler wie der Doppel-Lesefehler von 3.42; ein Vektorpuffer mehr (2 MB bei 4K, K3); mit 2 SPEs kaum fps, lohnt vor allem zusammen mit M6.2 | modelliert (Kachelmodell, trifft das gemessene Warten mit 2 SPEs auf höchstens 0,6 Punkte) | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:152-167 |
| M6.2 | Dritte Entropie-SPE (3 Entropie + 3 Pixel) für Streams, bei denen die Entropie begrenzt; voll wirksam erst mit M6.1 | 1440p60 | Entropie-Durchsatz ×1,35 bis ×1,45 mit Treffen je Bild, ×1,42 bis ×1,54 mit M6.1; yt_elden ×1,40 bis ×1,47 | großer Umbau (Aufteilung und Zählertausch für 3 SPEs, Verteilung im PPU) | kostet eine Pixel-SPE (K2: höchstens 6); lohnt nur, wo Pixel-SPEs und RSX Reserve haben; ob das bei yt_elden mit RSX reicht, ist ungemessen; Records-Puffer für die dritte SPE (K3) | modelliert (Kachelmodell mit k = 3) | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:152-167 |
| M6.3 | Schlüsselbild und das versteckte Bild direkt danach früh parsen: beide hängen an keinem früheren Bild, der Decoder schickt sie in Leerlaufzeit der Entropie-SPEs voraus, sobald sie im Eingang liegen | 4K30 | 0 bis −100 ms Verspätung nach Schlüsselbildern (yt_forest4k); dort kostet das Paar 234 bis 432 ms Entropie | großer Umbau (Planung im PPU, Parser-Zustand der SPU sichern, eigener Vektorpuffer) | Speicher (K3): die Records des Paars, grob 10-12 MB bei 4K, zusätzlich zum Vorlauf; Nutzen hängt davon ab, ob die Hänger von der Entropie oder den Pixeln kommen | geschätzt (Hochrechnung aus EFAST, Rechenweg unter Details) | results/fps-plan-2026-11-25/work-6/zusammenfassung.md:181 |
| M6.4 | Spaltenplan je Bild nach Bytes: beste feste Aufteilung der 8 Spalten auf die 2 SPEs; wer früher fertig ist, holt sich die kleinste noch nicht begonnene Spalte der anderen | 4K30 | Entropie −4,7 bis +1,4 % (yt_fw4k), bei 4 weiteren Clips −2,2 bis +2,1 % | klein (parse_tiles und tile_claim) | wirkt nur, wenn die Zeit einer Spalte auf etwa 10 % ihren Bytes folgt; bei größerer Streuung so gut wie heute oder etwas schlechter | modelliert (Aufteilungsmodell mit und ohne Streuung) | results/fps-plan-2026-11-25/work-6/split-noise.md:8-27 |

### Details

**M6.1 – Bildgrenze der Entropie öffnen.**
- **Was sich ändert:**
  - In `ps3/spu/source/main.c` gibt es das Treffen (`xchg_counts`, Zeilen 339-370) nur noch, wenn das nächste Bild von
    den Zählern dieses Bildes ausgeht. Das ist ein Bild aus Familie B mit demselben Kontextplatz; das steht schon im
    unkomprimierten Kopf.
  - `tile_claim` (Zeilen 416-436) bekommt je Bild einen eigenen Zähler, z. B. nach `fseq` modulo 4 in eigenen
    128-Byte-Zeilen, statt eines Zählers für alle Bilder.
  - Je Spalte gibt es ein Fertig-Zeichen, geschrieben nach dem Vektor-DMA mit Fence. Spalte c des nächsten Bildes
    beginnt erst, wenn Spalte c des Vorgängers fertig ist. VP9 liest die Vektoren des Vorgängers nur an der Stelle
    des Blocks selbst (`use_prev_frame_mvs`, `common/vp9_parse.c:2910-2911` und `common/vp9_parse.c:1642`), also in
    derselben Kachelspalte.
  - Die Vektorpuffer werden ein Ring aus 3 statt 2.
  - Bei Bildern ohne Anpassung wird der Kontext gleich nach dem komprimierten Kopf gesichert, nicht erst in
    `finish_frame` (`common/vp9_parse.c:3041-3042`).
  - Im PPU (`ps3/source/tee_vp9.c`) bekommen die SPEs den Auftrag des nächsten Bildes, sobald ein Slot frei ist. Jede
    SPU parst die Köpfe ohnehin selbst. Den zweiten Zustand eines Bildes braucht keine SPU, denn jede arbeitet ihre
    Bilder der Reihe nach ab.
  - In Familie B ist das der aufwendigste Teil. Vor einem Bild, das nicht von den Zählern seines Vorgängers ausgeht
    (verstecktes Bild, Nicht-Referenzbild, Bild nach einem versteckten), bleibt der Zählertausch des Vorgängers offen.
    Er muss nachgeholt werden, bevor ein späteres Bild von dessen Kontext ausgeht.
- **Warum es Zeit spart:**
  - Mit 2 SPEs warten sie heute gemessen 1,0-2,3 % der Zeit am Bildende, yt_fw4k 5,5 %.
  - Das Modell gibt an, wie viel davon der Stream freigibt: in Familie A fast alles (Zeitfaktor 0,974-0,997), in
    Familie B nur den Teil bei den freien Bildern (0,977-0,997).
  - Mit 3 SPEs kostet das Treffen 4-11 %. Dort bringt die offene Grenze −3 bis −10 % (Zeitfaktoren 0,897-0,970,
    `results/fps-plan-2026-11-25/work-6/zusammenfassung.md:152-167`).
  - Das Modell rechnet mit zwei Arbeitsmaßen, die Spannen umfassen beide. Das eine sind die Bytes je Spalte. Das
    andere rechnet die Token nach Bytes und den Rest nach Fläche, mit dem Token-Anteil `phi` aus EFAST.
- **Wie man die Bitgenauigkeit prüft:**
  - EFAST, Lauf C, vergleicht die Records jedes Bildes mit dem Mac (`ps3/source/test.c`). Eine Spalte, die zu früh
    Vektoren liest, fiele dort sofort auf.
  - Danach der Baustein-Test gegen ffmpeg (md5 je Bild).
- **Wechselwirkungen:**
  - Voraussetzung für den vollen Gewinn von M6.2.
  - Kein Einfluss auf die RSX (K5).
  - Ein Vektorpuffer mehr kostet 1024 Bytes je Superblock (`ps3/source/vp9_job.h:9`), mindestens für 40 × 40
    Superblöcke (`ps3/source/tee_vp9.c:245`). Das sind 1,6 MB bei 1440p und 2,0 MB bei 4K (K3).

**M6.2 – Dritte Entropie-SPE.**
- **Was sich ändert:**
  - `MAX_ENT` / `MAX_PIX` in `ps3/source/tee_vp9.c:28-29` als Einstellung 2+4 oder 3+3, z. B. über `tvp9_config`. Die
    Funktionen von K4 bleiben gleich.
  - `job.parts = 3`. `tile_claim` funktioniert für beliebig viele SPUs. `xchg_counts` ist für zwei geschrieben
    (`me ^ 1`) und muss die Zähler von drei summieren.
- **Warum es Zeit spart:**
  - 8 Spalten auf 3 SPEs: mit Treffen je Bild sind sie zu 89-96 % ausgelastet, mit M6.1 zu 94-100 %.
  - Gegenüber heute (2 SPEs, 94-99 %) gibt das ×1,35-1,45 bzw. ×1,42-1,54.
  - Bei yt_elden (EFAST 69,7 dekodierte Bilder/s, `results/Entropie-Stufe-3.68-2026-11-11.md:25-26`) wären es etwa
    98-102 Bilder/s Entropie.
  - Heute begrenzt dort mit RSX die Entropie bei 58,8 Bildern/s (`results/Entropie-Stufe-3.68-2026-11-11.md:32`).
- **Der Preis:**
  - Die Pixel-Stufe hat eine SPE weniger, also −25 %, solange sie MFC-gebunden bleibt.
  - Das lohnt nur, wo die RSX vorhersagt und die Pixel-SPEs Luft haben.
  - Mehr Vorhersage auf die RSX zu schieben ist keine freie Reserve: Sie zeichnet in TEE Vanced auch die Anzeige,
    das kostete bei 1440p 3-5 Bilder/s (K5, `results/Auslassen-2026-11-21.md:120-121`).
  - Bei yt_fw4k nicht: Entropie und Pixel liegen dort beide bei 17-19 Bildern/s
    (`results/4K-Erkundung-2026-11-15.md:148-149`).
- **Speicher (K3):**
  - Seit 0.3.1 hat jede Entropie-SPE einen eigenen Records-Pool: bei 1440p 3 × 4,5 = 13,5 MB, bei 4K 10 MB
    (`ps3/source/tee_vp9.c:230-250`).
  - Eine dritte SPE braucht einen dritten Pool, bei 1440p 13,5 MB mehr. Es sei denn, alle Pools werden kleiner, weil
    jede SPE nur noch ein Drittel eines Bildes parst.
  - TEE Vanceds 1440p-Setups mit RSX liegen schon bei 150-158 MB
    (`results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:150-152`).
- **Prüfung:** EFAST mit 3 SPEs (Records je Bild) und md5 im Baustein-Test.
- **Grenzen:** K2 bleibt eingehalten (6 SPEs). Ein 7. SPE kommt nicht in Frage.

**M6.3 – Schlüsselbild-Paar früh parsen.**
- **Warum das erlaubt ist:**
  - Ein Schlüsselbild setzt alle vier Kontexte zurück und liest keine Vektoren.
  - Das versteckte Bild direkt danach beginnt mit dem zurückgesetzten Kontext 1. Es liest keine Vektoren, weil sein
    Vorgänger ein Schlüsselbild ist (`common/vp9_parse.c:2910-2911`).
  - In allen 13 Dateien ist das so (`results/fps-plan-2026-11-25/work-6/zusammenfassung.md:211-223`).
  - Ihre Records sind also dieselben, wann immer sie geparst werden.
- **Was sich ändert:**
  - `ps3/source/tee_vp9.c` erkennt im Eingangsring ein Schlüsselbild am ersten Kopfbit.
  - Ist ein Entropie-Slot frei und warten die Entropie-SPEs, schickt der PPU das Paar voraus.
  - Die SPU sichert vorher ihren Parser-Zustand per DMA und holt ihn danach zurück. Im lokalen Speicher sind nur gut
    4 KB frei (`results/4K-Erkundung-2026-11-15.md:66`), ein zweiter Zustand passt dort nicht.
  - Die Vektoren des versteckten Bildes kommen in einen eigenen Puffer, denn das Bild danach liest sie.
- **Rechenweg:**
  - EFAST-Zeit je Bild × Bytes des Bildes / mittlere Bytes je Bild. Im gemischten Modell zählt nur der Anteil `phi`
    nach Bytes.
  - Für yt_forest4k gibt das 234-432 ms für 951 488 + 723 352 Bytes
    (`results/fps-plan-2026-11-25/work-6/zusammenfassung.md:181`).
- **Wann die Zeit da ist:**
  - Die Entropie ist dort im Takt zu etwa 68 % belegt (20,9 ms × 32,8 kodierte Bilder/s).
  - Der Eingang liegt bis 2 s voraus (`results/fps-plan-2026-11-25/quellen/tee-vanced-3.1.1-test4/video-player.c:129`).
  - Das Paar passt also in die Leerzeit der Sekunde davor.
- **Was es bringt:**
  - Heute stauen sich die Pixel-SPEs hinter dem Paar, sobald ihr Vorrat aufgebraucht ist.
  - Im Wald-Lauf (RSX, 6 Puffer) kamen Bilder bis 138 ms zu spät, gehäuft am Anfang und kurz nach Bild 240, also bei
    den beiden Paaren (`results/Auslassen-2026-11-21.md:72`, `results/Auslassen-2026-11-21.md:97-98`).
  - Die Spanne 0 bis −100 ms ist geschätzt. Die 0 gilt, wenn die Hänger von der Pixelzeit des Schlüsselbilds kommen.
    Die −100 ms gelten, wenn der Entropie-Anteil des Staus wegfällt.
- **Prüfung:** EFAST-Records und md5. Das frühe Paar muss dieselben Records geben wie in der Reihe.
- **Speicher (K3):**
  - Records sind ein Vielfaches der Bytes. Das größte 4K-Bild der Proben hat 7,0 MB Records
    (`ps3/source/tee_vp9.c:37-39`); das größte Bild nach Bytes ist das Schlüsselbild von yt_forest4k mit 929 KB.
  - Für das Paar (1636 KB) sind grob 10-12 MB zu erwarten, also 5-6 MB je Entropie-SPE.
  - Seit 0.3.1 hat jede Entropie-SPE bei 4K einen Pool von 10 MB, gedacht für zwei Bilder (`ps3/source/tee_vp9.c:230-247`).
    Früh geparst belegt das Paar also gut die Hälfte davon, solange die Bilder davor noch auf ihre Pixel warten.
  - Ein größerer Pool kostet Speicher: TEE Vanceds 4K-RSX-Setup belegt schon 152 von etwa 166 MB (K3).
  - Ohne mehr Speicher geht das frühe Parsen nur, wenn der Pool gerade Platz hat. Das schmälert den Nutzen.

**M6.4 – Spaltenplan nach Bytes.**
- **Was sich ändert:**
  - `parse_tiles` (`common/vp9_parse.c:2936-2988`) rechnet nach dem Größen-Durchgang die beste Zweiteilung der 8
    Spalten. Bei 8 Spalten sind das 128 Teilmengen; beide SPUs kommen deterministisch auf dieselbe.
  - Jede SPU parst ihre Spalten, die größte zuerst.
  - `tile_claim` wird eine Bitmaske der begonnenen Spalten (getllar/putllc wie heute). Eine SPU ohne eigene Spalten
    holt sich die kleinste nicht begonnene Spalte der anderen.
- **Rechenweg:**
  - Heute verteilt ein Zähler die Spalten nach Bytes absteigend (LPT). Das Modell bildet das ab und trifft die
    Messung.
  - Die feste beste Aufteilung hätte im Modell 99,0-99,7 % Auslastung statt 94,4-99,0 %
    (`results/fps-plan-2026-11-25/work-6/split-model.md:3-22`). Das gilt nur, wenn die Zeit genau den Bytes folgt.
  - Mit 10 % Streuung je Spalte bleibt nur bei yt_fw4k ein klarer Vorteil (97,1 statt 95,0 %).
  - Mit 20-30 % ist der Plan mit Nachziehen 0,4-2 % langsamer als heute
    (`results/fps-plan-2026-11-25/work-6/split-noise.md:8-27`).
  - Wie groß die Streuung wirklich ist, weiß ich nicht.
- **Prüfung:**
  - Ein EFAST-Lauf über die 8 Clips zeigt "count swap" vorher und nachher.
  - Records je Spalte hängen nicht davon ab, welche SPU sie parst (`results/VP9-3.18-Analyse-Notizen.md:235`), also
    bleibt alles bitgenau. Lauf C prüft es Bild für Bild.
  - Behalten nur, wenn yt_fw4k deutlich weniger wartet.
- **Wechselwirkung:** Mit M6.1 überschneidet sich der Gewinn, beide greifen das Warten am Bildende an.

## Schon versucht

- **Vergabe der Spalten nach Bytes (LPT), seit 3.26**
  (`results/VP9-Stand-2026-11-09-Uebergabe.md:99`, `results/VP9-3.18-Analyse-Notizen.md:238`):
  - Ohne sie wären es im Modell 2,1-9,4 % Warten statt 1,0-5,6 %.
  - Die Idee "Kachelspalten geschickter verteilen, etwa 1,5 %" aus 3.52 (`results/Entropie-Stufe-3.52-2026-11-11.md:100`)
    war damit schon umgesetzt. Übrig bleibt nur M6.4, und dessen Nutzen ist unsicher.
- **Treffen am Bildende auch ohne Zähler, seit 3.43** (`results/YouTube-Clips-auf-der-PS3-2026-11-11.md:44-47`):
  - Es ist nötig wegen des einen Zählers je Bild und der Vektoren.
  - Neu ist: Die Vektoren des Vorgängers werden nur spaltenweise gebraucht (83-92 % der Bilder). Die Zähler braucht
    nur Familie B.
  - Ein offenes Treffen (M6.1) braucht deshalb Spalten-Zeichen und Zähler je Bild, sonst kehrt der Fehler von 3.42
    zurück.
- **Sondertest 8 Kachelspalten** (`results/VP9-Sondertest-8-Kachelspalten-2026-11-10.md:13-15`):
  - Er brachte mit 2 SPEs nur +1,3 % und lohne erst "mit einem dritten Entropie-Arbeiter".
  - YouTube hat tatsächlich in jedem Bild 8 Spalten. Das Modell beziffert den dritten Arbeiter jetzt mit ×1,35-1,54.
- **Zähler nur bei Streams, die anpassen, seit 3.68** (`results/Entropie-Stufe-3.68-2026-11-11.md:100-102`):
  - yt_elden passt in allen 533 Bildern an.
  - Neu: Auch yt_forest4k und yt_fw4k passen in jedem Bild an, ebenso der ganze 43,6-s-Abschnitt von Elden. Die fünf
    übrigen Clips passen nie an.
- **Auslassen der Nicht-Referenzbilder, 0.3.2** (`results/Auslassen-2026-11-21.md:19-29`):
  - Die Zahlen stimmen genau: 53 von 480, 41 von 450, 109 von 618.
  - Neu: Diese Bilder tragen nur 0,0-0,4 % der Bytes, ihre Entropie kostet also fast nichts.
  - Beim Feuerwerk bleibt trotz 109 ausgelassener Bilder der Rückstand (`results/Auslassen-2026-11-21.md:86-89`). Dort
    begrenzt die Entropie der übrigen Bilder, und daran ändert Auslassen nichts.
  - Bitgenau lässt sich nicht mehr auslassen.
  - Pixel-Aufträge folgen schon heute den Zeilen ihrer Referenzen (`ps3/source/tee_vp9.c:1075-1081`). Das Bild nach
    einem Nicht-Referenzbild wartet also ohnehin nicht darauf.
- **4K-Erkundung** (`results/4K-Erkundung-2026-11-15.md:43-53`):
  - "8 Kachelspalten und eine Kachelzeile" ist bestätigt.
  - Damit gilt in jedem 4K-Bild auch die Voraussetzung des 4K-Wegs der Entropie-SPU: eine Kachelzeile, Spalten bis
    2560 Bildpunkte (`results/4K-Erkundung-2026-11-15.md:60-64`). Die Spalten sind 448/512 px breit.
  - Die "etwa 44 Mbit/s" für yt_fw4k sind das Mittel des Schlüsselbild-Abschnitts 1:04-1:09 (44,6 Mbit/s). Der Clip
    selbst hat 52,0 Mbit/s.
- **Bitraten von 11.11.** (`results/YouTube-Clips-auf-der-PS3-2026-11-11.md:16-20`):
  - Dort standen 13,3 / 11,9 / 9,4 Mbit/s.
  - Mit der Dauer aus der Bildrate komme ich auf 13,32 / 12,03 / 9,15 Mbit/s, bei denselben Dateien.
- **Tiefenanalyse vom 9.11.** (`results/VP9-Tiefenanalyse-2026-11-09.md:64-66`):
  - Damals lag das Ausgleichspotenzial beim alten 4-Spalten-Clip bei 1,58 ms je Bild.
  - Mit 8 Spalten und LPT wartet eine SPE heute im Mittel 0,08-0,32 ms je Bild (yt_fw4k 2,8 ms).

## Offene Fragen

- **Streuung der Zeit je Byte, je Spalte.** Ein EFAST-Lauf sollte die Zeit je Spalte und SPE ausgeben, nicht nur die
  Summe je Bild.
  - Das entscheidet M6.4: lohnt nur bei weniger als etwa 10 % Streuung.
  - Es schärft auch die Spannen von M6.1 und M6.2.
- **Pixel- und RSX-Zeit der Nicht-Referenzbilder.** Sie sind fast leer (0,4-3,5 KB). Wie viel Pixelzeit spart ein
  ausgelassenes Bild wirklich?
  - Dafür die Pixelzeit je Bild bei yt_forest4k, yt_fw4k und yt_elden nach `refresh_frame_flags` trennen.
- **Entropiezeit des Schlüsselbild-Paars je Bild**, dazu der Zeitpunkt, zu dem seine Records fertig sind, gegen den
  Beginn seiner Pixelarbeit.
  - Das zeigt, ob die Hänger nach Schlüsselbildern (bis 138 ms) von der Entropie kommen (M6.3 lohnt) oder von den
    Pixeln.
- **yt_elden mit RSX auf 3 Pixel-SPEs:** Schafft die Pixel- und RSX-Seite 66,6 dekodierte Bilder/s? Davon hängt M6.2
  ab.
- **Wie viele YouTube-Videos zu Familie B gehören.**
  - Unsere drei schweren Clips gehören dazu, die fünf ruhigen nicht.
  - Für eine Aussage reichen die ersten Bilder weiterer Videos. Ein Download geht nur mit TEEs Freigabe.
- **K1-Prüfpunkt im Parser.**
  - `common/vp9_parse.c` nimmt `frame_context_idx` auch bei Schlüssel-, Intra-only- und fehlerresistenten Bildern so,
    wie er im Kopf steht (Zeilen 919, 2912, 3041-3042). Die VP9-Spezifikation und libvpx nehmen dort Kontext 0.
  - In allen 13 Dateien steht dort 0, heute wirkt es also nicht.
  - Ein Stream mit einem anderen Wert würde abweichen. Mit einem Diagnose-Clip prüfen.
- **Werkzeug `tools/vp9_headers.py`:**
  - Die Filternamen für `raw_interpolation_filter_type` 0 und 1 sind vertauscht.
  - Bei `costarica4k_315.webm` nimmt es 60 statt 59,94 fps, weil ffprobe dort eine Zeile mit Komma liefert.
  - Beides ändert nichts an den Zahlen dieses Berichts, die aus `vp9_frames.py` kommen.
