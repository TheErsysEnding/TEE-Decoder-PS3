# Externe Techniken für schnelleres VP9 auf der PS3 – Blatt 1.1.5 (fps-plan, 25.11.2026)

Bericht 5 von 6. Was andere Decoder (libvpx, FFmpeg, dav1d), Arbeiten zur Videodekodierung auf der Cell und
Hardware-Decoder für Tempo tun, und was davon auf PPU + 6 SPEs + RSX passt. Eigene Prüfungen nur am Mac: die
Kopfdaten der 7 kanonischen Clips (ffmpeg) und ein instrumentiertes Mac-Modell der Pixel-SPU, das die
DMA-Listenelemente nach Art zählt (`results/fps-plan-2026-11-25/work-5/`, Anleitung in `LIESMICH.txt`). Keine
Konsolenläufe, keine Downloads. Alle Gewinne sind Modelle oder fremde Zahlen, bis die Konsole sie misst.

## Kurzfassung

- **Die Parallelisierung der anderen ist schon unsere.** libvpx und FFmpeg teilen die Entropie eines Bildes nur über
  Kachelspalten. Die Entropie mehrerer Bilder gleichzeitig geht nur ohne Rückwärtsanpassung. FFmpeg dekodiert sonst
  in zwei Durchgängen (erst Entropie, dann Rekonstruktion mit Fortschritt je Superblock-Zeile). libvpx' row-mt trennt
  Parse-, Rekonstruktions- und Filter-Aufträge. Das ist unser Aufbau Entropie-SPEs → Records → Pixel-SPEs. Bei
  rückwärts anpassenden Streams kam ffvp9 auf 2,5-3 Threads (35-40 % der Arbeit seriell).
- **Genau solche Streams sind unsere schweren Clips.** yt_elden, yt_forest4k und yt_fw4k haben in jedem Bild
  `frame_parallel_decoding_mode = 0`, die vier leichteren 1. Alle 7 Clips haben 8 Kachelspalten und 1 Kachelzeile.
  Das ist das Maximum der VP9-Regeln bei 2560 und 3840 px und Googles Empfehlung für 1440p und 2160p.
- **Der wichtigste übertragbare Hebel der Pixel-SPEs ist die Zahl ihrer DMA-Listenelemente.** Auf der Cell ist Listen-DMA
  etwa 5-mal langsamer als einfache DMA, 128-Byte-Zeilen erreichen ein Viertel des Durchsatzes von 2048-Byte-Zeilen.
  Hardware-Decoder holen überlappende Referenzdaten benachbarter Blöcke nur einmal (MC-Cache: bis −46 %
  MC-Bandbreite).
- **Im Mac-Modell (nur SPEs) sind die Referenzfenster 54-74 % aller Elemente.** Das sind 0,51-1,50 Mio. Elemente je
  decodiertem Bild, im Mittel 41-46 Byte je Element.
  - Fenster je 32×32-Viertel vereinigen spart 21-42 % davon. Modelliert: Pixel-SPE-Zeit −4 bis −11 % bei yt_elden
    und yt_forest4k, −2 bis −5 % bei yt_london4k (M5.1).
  - Paarweise nach dem Schleifenfilter zurückschreiben: −3 bis −7 % (M5.2), braucht aber 15-19 KB lokalen Speicher,
    den die Pixel-SPU heute nicht hat.
- **Entropie:** Mit 8 statt 4 Spalten lohnt die PPU als dritter Arbeiter jetzt, +14 bis +33 % Durchsatz (M5.3,
  gemessenes PPU-Tempo 0,71 SPU je Thread). Für 4K nur mit SPEs kann sie eine Entropie-SPE ersetzen, die dann als
  5. Pixel-SPE +15 bis +25 % Bilder/s bringt (M5.7).
- **Fremde Bitleser-Tricks bringen auf der SPU wenig, weil sie schon eingebaut sind** (verzweigungsfrei, clz statt
  Tabelle, gemessene Sprungwahrscheinlichkeiten).
  - Ein 128-Bit-Fenster, wie libvpx' 64 Bit, spart −1 bis −3 % (M5.4).
  - SIMD-Spekulation über zwei Entscheidungen, angelehnt an CABAC-Hardware mit Vorausschau (dort −53 % Takte), spart
    geschätzt −3 bis −10 % der Koeffizientenzeit (M5.5).
- **Neu gefunden: das Bild nach einem ARF hängt entropie-seitig nicht vom ARF ab.** In allen 7 Clips laden die
  versteckten ARFs Kontext 1, die übrigen Bilder Kontext 0 oder 2 (libvpx-Encoder: „context 1 for ALTREF“). Das
  Folgebild nutzt keine Vorgänger-Vektoren. Es ist also in 100 % der Fälle unabhängig (yt_elden: 53 von 53). Die
  ARFs tragen 26-61 % der Bytes.
- **Zusammen gerechnet (Modell, nur SPEs):**
  - yt_elden: 51,2 → 53-58 Bilder/s mit M5.1, 55-62 mit M5.1 + M5.2. Dann bremst die Entropie (allein heute 62,8
    gezeigte/s); M5.3 hebt sie auf 72-84.
  - yt_forest4k: 25,5 → 26,5-29 mit M5.1, 27-31 mit M5.1 + M5.2. M5.7 allein gibt etwa 32, mit M5.1 dazu 33-35;
    dort setzt die Entropie mit SPE + PPU die Grenze (etwa 35 gezeigte Bilder/s).
  - Das würde den SPE-Weg ohne RSX tragfähig machen. Die RSX bliebe frei für die Anzeige (K5).

## Quellen

- libvpx: Changelog, https://chromium.googlesource.com/webm/libvpx/+/refs/heads/main/CHANGELOG
- libvpx: Bitleser, https://chromium.googlesource.com/webm/libvpx/+/refs/heads/main/vpx_dsp/bitreader.h
- libvpx: Kachelgrenzen, https://chromium.googlesource.com/webm/libvpx/+/refs/heads/main/vp9/common/vp9_tile_common.c
- libvpx: row-mt-Aufträge, https://chromium.googlesource.com/webm/libvpx/+/refs/heads/main/vp9/decoder/vp9_decoder.h
- libvpx: zeilenweiser Schleifenfilter mit Messwerten,
  https://aomedia.googlesource.com/aom/+/903801f1ef7ac8d13d4f57571d048b604e8aaafd%5E%21/vp9/decoder
- libvpx-Encoder, Kontext je Bildart: https://android.googlesource.com/platform/external/libvpx/+/2294a2e99/vp9/encoder/vp9_encoder.c
- FFmpeg-VP9-Decoder (Zwei-Durchgang-Modus, Kachel-Threads, Fortschritt):
  https://raw.githubusercontent.com/FFmpeg/FFmpeg/master/libavcodec/vp9.c
- FFmpeg-Bitleser: https://raw.githubusercontent.com/FFmpeg/FFmpeg/master/libavcodec/vpx_rac.h
- dav1d-Bitleser (Fenstertyp, SIMD-Varianten): https://raw.githubusercontent.com/videolan/dav1d/master/src/msac.h
- ffvp9 gegen libvpx, Threads und Rückwärtsanpassung:
  https://blogs.gnome.org/rbultje/2014/02/22/the-worlds-fastest-vp9-decoder-ffvp9/ und
  https://blogs.gnome.org/rbultje/2015/09/28/vp9-encodingdecoding-performance-vs-hevch-264
- Google, VP9-Einstellungen für VOD (Kachelspalten, Bitraten): https://developers.google.com/media/vp9/settings/vod
- Chi, Juurlink, Meenderinck, H.264 auf der Cell (ICS 2010), Ring-Line gegen Task Pool, DMA-Lehren:
  https://depositonce.tu-berlin.de//handle/11303/6924
- Barnes, Lundgren, Steed, 2D-FFT auf der Cell (HPEC 2009), Listen-DMA und Zeilenlänge:
  https://archive.ll.mit.edu/HPEC/agendas/proc09/Day2/F3_0945_Lundgren_abstract.pdf
- Chen, Bader, Zufallszugriffe per DMA-Liste und TLB auf der Cell (2011): https://arxiv.org/pdf/1105.5881
- PS3-Linux Cell Programming Tutorial (DMA-Regeln, 128-Byte-Ausrichtung, Doppelpuffer):
  https://www.kernel.org/pub/linux/kernel/people/geoff/cell/ps3-linux-docs/CellProgrammingTutorial/AdvancedCellProgramming.html
- Chuang et al., MC mit Cache (ICASSP 2009):
  https://homepage.ntu.edu.tw/~lgchen/publication/paper/%5BC%5D%5B2009%5D%5BICASSP%5D%5BTzu-Der.Chuang%5D%5B1%5D.pdf
- Yang et al., CABAC-Hardware mit Vorausschau (ICME 2006): https://www.cecs.uci.edu/~papers/icme06/pdfs/0000357.pdf
- Eigene Auswertungen (Mac): results/fps-plan-2026-11-25/work-5/LIESMICH.txt,
  results/fps-plan-2026-11-25/work-5/vp9_headers_clips.md, results/fps-plan-2026-11-25/work-5/ctx_deps.txt,
  results/fps-plan-2026-11-25/work-5/union_summary.md, results/fps-plan-2026-11-25/work-5/elementkosten.txt,
  results/fps-plan-2026-11-25/work-5/gewinn_modell.txt
- Vorhandene Berichte: results/VP9-Optimierungsanalyse-nach-3.30-2026-11-09.md,
  results/Entropie-Stufe-3.68-2026-11-11.md, results/Pixel-Stufe-3.57-2026-11-11.md,
  results/VP9-Tiefenanalyse-2026-11-09.md, results/VP9-3.18-Analyse-Notizen.md, results/4K-Erkundung-2026-11-15.md,
  results/4K-Speicher-2026-11-15.md, results/RSX-Streifenflaeche-3.50-2026-11-11.md
- Code: ps3/spu_pixel/source/main.c (plan_win, plan_block, lf_store), common/vp9_parse.c (vp9_read, bool_fill)

## Messwerte

| Größe | Clip | Wert | Quelle |
|---|---|---|---|
| ffvp9 gegen libvpx, ein Thread (x86) | Sintel, Tears of Steel, Enter the Void (0,5-9,7 Mbit/s) | 25-50 % schneller | https://blogs.gnome.org/rbultje/2014/02/22/the-worlds-fastest-vp9-decoder-ffvp9/ |
| ffvp9 mit Bild-Threads bei Rückwärtsanpassung: serieller Anteil (Koeffizienten bis 30 %, Modi 5-10 %) | Enter the Void (1920x818, 9,7 Mbit/s) | 35-40 % seriell, Grenze 2,5-3 Threads | https://blogs.gnome.org/rbultje/2014/02/22/the-worlds-fastest-vp9-decoder-ffvp9/ |
| ffvp9 gegen libvpx, ein Thread | Tears of Steel (4 Mbit/s) | 30 % schneller | https://blogs.gnome.org/rbultje/2015/09/28/vp9-encodingdecoding-performance-vs-hevch-264 |
| libvpx: zeilenweiser Schleifenfilter in den Kachel-Threads, Desktop | 4K mit 8 Kacheln, 8 Threads | +70 bis +80 % | https://aomedia.googlesource.com/aom/+/903801f1ef7ac8d13d4f57571d048b604e8aaafd%5E%21/vp9/decoder |
| libvpx: zeilenweiser Schleifenfilter, Desktop | HD mit 4 Kacheln, 4 Threads | +35 % | https://aomedia.googlesource.com/aom/+/903801f1ef7ac8d13d4f57571d048b604e8aaafd%5E%21/vp9/decoder |
| libvpx: bildparallele Dekodierung entfernt | - | Version 1.7.0 (2018-01-04) | https://chromium.googlesource.com/webm/libvpx/+/refs/heads/main/CHANGELOG |
| VP9-Kachelbreite (MIN_TILE_WIDTH_B64 / MAX_TILE_WIDTH_B64) | - | 4 bis 64 Superblöcke (256 bis 4096 px): höchstens 8 Spalten bei 2560 und 3840 px | https://chromium.googlesource.com/webm/libvpx/+/refs/heads/main/vp9/common/vp9_tile_common.c |
| Google-Empfehlung VP9-VOD, Kachelspalten 1440p und 2160p | - | 8 Spalten | https://developers.google.com/media/vp9/settings/vod |
| Google-Empfehlung VP9-VOD, Zielbitrate 1440p60 / 2160p30 | - | 9 / 12 Mbit/s (höchstens 13,05 / 17,4 Mbit/s) | https://developers.google.com/media/vp9/settings/vod |
| libvpx-Encoder: Wahrscheinlichkeitskontext je Bildart | - | Kontext 1 für ALTREF, 0 für alle anderen | https://android.googlesource.com/platform/external/libvpx/+/2294a2e99/vp9/encoder/vp9_encoder.c |
| Kachelspalten / Kachelzeilen, alle Bilder | alle | 8 / 1 (tile_cols_log2 = 3) | results/fps-plan-2026-11-25/work-5/vp9_headers_clips.md:10, results/fps-plan-2026-11-25/work-5/vp9_headers_clips.md:30, results/fps-plan-2026-11-25/work-5/vp9_headers_clips.md:50, results/fps-plan-2026-11-25/work-5/vp9_headers_clips.md:70, results/fps-plan-2026-11-25/work-5/vp9_headers_clips.md:90, results/fps-plan-2026-11-25/work-5/vp9_headers_clips.md:110, results/fps-plan-2026-11-25/work-5/vp9_headers_clips.md:130 |
| frame_parallel_decoding_mode = 0 (Rückwärtsanpassung) | yt_elden, yt_forest4k, yt_fw4k | 533 von 533, 185 von 185, 81 von 81 Bildern | results/fps-plan-2026-11-25/work-5/vp9_headers_clips.md:71, results/fps-plan-2026-11-25/work-5/vp9_headers_clips.md:31, results/fps-plan-2026-11-25/work-5/vp9_headers_clips.md:51 |
| frame_parallel_decoding_mode = 1 | yt_blizzard, yt_confetti, yt_costarica, yt_london4k | 1197, 1053, 1196, 207 Bilder (alle) | results/fps-plan-2026-11-25/work-5/vp9_headers_clips.md:91, results/fps-plan-2026-11-25/work-5/vp9_headers_clips.md:111, results/fps-plan-2026-11-25/work-5/vp9_headers_clips.md:131, results/fps-plan-2026-11-25/work-5/vp9_headers_clips.md:11 |
| Größe versteckter Bilder gegen gezeigte Inter-Bilder | yt_elden | 311,3 gegen 42,3 KB (7,4-fach) | results/fps-plan-2026-11-25/work-5/vp9_headers_clips.md:69 |
| Anteil versteckter Bilder an den Bytes | alle | 25,8-60,6 % (yt_elden 43,9 %) | results/fps-plan-2026-11-25/work-5/ctx_deps.txt:1-7 |
| Bilder direkt nach einem versteckten Bild, entropie-seitig unabhängig davon (Regel: Vorgänger-Vektoren nur nach einem gezeigten Bild) | alle | 100 % (yt_elden 53 von 53) | results/fps-plan-2026-11-25/work-5/ctx_deps.txt:1-7, https://raw.githubusercontent.com/FFmpeg/FFmpeg/master/libavcodec/vp9.c |
| Cell H.264, Ring-Line gegen Task Pool, 16 SPEs (Entropie vorher auf der PPE, nicht mitgezählt) | HDVideoBench FHD | 139,6 gegen 76,6 Bilder/s; Skalierung 12- gegen 10,3-fach | https://depositonce.tu-berlin.de//handle/11303/6924 |
| Cell: Durchsatz Listen-DMA gegen einfache DMA | - | etwa 5-mal geringer | https://depositonce.tu-berlin.de//handle/11303/6924 |
| Cell: Listen-DMA mit 2048- gegen 128-Byte-Zeilen | 2D-FFT ab 512x512 | 4-facher Durchsatz, höchstens 22 GB/s mit 8 SPEs | https://archive.ll.mit.edu/HPEC/agendas/proc09/Day2/F3_0945_Lundgren_abstract.pdf |
| Cell: Zufallszugriffe per DMA-Liste, ein SPU (16-MB-Seiten); mit 4-KB-Seiten | GUPS über 512 MB (QS20) | 0,0294 GUPS; mit 4-KB-Seiten etwa 20 % davon | https://arxiv.org/pdf/1105.5881 |
| H.264-MC mit Cache (Wiederverwendung in und zwischen Makroblöcken) | Pedestrian_area 1080p, 15 Mbit/s | bis −46 % MC-Bandbreite (1,5 KB Cache) | https://homepage.ntu.edu.tw/~lgchen/publication/paper/%5BC%5D%5B2009%5D%5BICASSP%5D%5BTzu-Der.Chuang%5D%5B1%5D.pdf |
| CABAC-Hardware mit Vorausschau (bis 2 Bins je Takt) | H.264-Testsequenzen | −53 % Takte, 1,6-facher Durchsatz | https://www.cecs.uci.edu/~papers/icme06/pdfs/0000357.pdf |
| Bitfenster libvpx / Nachladen FFmpeg | - | 64 Bit auf 64-Bit-Hosts / 16 Bit je Nachladen | https://chromium.googlesource.com/webm/libvpx/+/refs/heads/main/vpx_dsp/bitreader.h, https://raw.githubusercontent.com/FFmpeg/FFmpeg/master/libavcodec/vpx_rac.h |
| DMA-Elemente je decodiertem Bild, nur SPEs, davon Referenzfenster (Mac-Modell, 120 Bilder) | yt_elden | 663 k, davon 481 k (73 %) | results/fps-plan-2026-11-25/work-5/union_summary.md:3 |
| dasselbe (40 Bilder) | yt_forest4k | 1498 k, davon 1102 k (74 %) | results/fps-plan-2026-11-25/work-5/union_summary.md:8 |
| dasselbe (40 Bilder) | yt_london4k | 829 k, davon 446 k (54 %) | results/fps-plan-2026-11-25/work-5/union_summary.md:7 |
| Mittlere Länge eines Referenzfenster-Elements | alle | 41-46 Byte | results/fps-plan-2026-11-25/work-5/union_summary.md:3-9 |
| Referenzfenster-Elemente bei Vereinigung je 32x32 (höchstens 16 KB) | yt_elden, yt_forest4k, yt_london4k | −35 %, −31 %, −25 % | results/fps-plan-2026-11-25/work-5/union_summary.md:3, results/fps-plan-2026-11-25/work-5/union_summary.md:8, results/fps-plan-2026-11-25/work-5/union_summary.md:7 |
| LF-Rückschreiben je Superblock | yt_elden | 151 Elemente | results/fps-plan-2026-11-25/work-5/union_summary.md:3 |
| Grenzkosten je DMA-Element, abgeleitet aus den Messläufen 3.56 und 3.50 | yt_blizzard, yt_confetti, yt_costarica | Put 25-50 ns, Get 15-27 ns (3.56), Get 44 ns (3.50) | results/fps-plan-2026-11-25/work-5/elementkosten.txt:3-9, results/Pixel-Stufe-3.57-2026-11-11.md:72-74 |
| PPU-Parse-Tempo 3.28, ein Thread / zwei Threads zusammen | harte Testclips 1080p60, 1440p30 | 0,71-0,72 SPU / 0,91 SPU | results/VP9-3.18-Analyse-Notizen.md:262-263 |
| PPU-Zeit für RSX-Rechtecke und Befehle | 1440p60 (Lauf E3) | 5,1 ms je Bild | results/RSX-Einbau-E3-Zwischenstand-2026-11-10.md:40 |
| Nachladen im Bool-Decoder | harter Testclip 1440p60 | 2,72 % der allgemeinen Entscheidungen | results/VP9-Tiefenanalyse-2026-11-09.md:54 |
| Modell M5.1 (32x32) + M5.2, nur SPEs, solange pixelgebunden | yt_elden, yt_forest4k | 51,2 → 54,8-61,7 und 25,5 → 27,4-30,9 Bilder/s | results/fps-plan-2026-11-25/work-5/gewinn_modell.txt:8, results/fps-plan-2026-11-25/work-5/gewinn_modell.txt:13 |

## Engpässe

- **Pixel-SPEs, nur SPEs (4K, 1440p ohne RSX): die DMA-Listenelemente.**
  - Das Mac-Modell zählt 0,51-1,50 Mio. Elemente je decodiertem Bild, davon 54-74 % Referenzfenster
    (`union_summary.md`).
  - Heute holt jeder Block je Referenz und Ebene sein Fenster mit einem Element je Zeile (`plan_win`, `list_rows`).
    Ein 8×8-Block mit Subpixel-Vektor braucht 15 + 11 + 11 = 37 Elemente für 64 Luma-Pixel. Benachbarte Blöcke holen
    überlappende Zeilen doppelt.
  - Ein Element kostet an der Grenze 15-50 ns (`elementkosten.txt`). Bei yt_forest4k sind das 22-75 ms SPE-Zeit je
    Bild von 137,2 ms.
  - Das Rückschreiben nach dem Schleifenfilter kostet 125-151 Elemente je Superblock, eine Zeile je Element (Luma
    80, Chroma 48 Byte).
- **Entropie: seriell je Kachelspalte, höchstens 8 Spalten.**
  - Die Kachelbreite ist mindestens 4 Superblöcke (256 px). Bei 2560 und 3840 px gibt es also höchstens 8 Spalten,
    YouTube nutzt sie alle.
  - 2 Entropie-SPEs nehmen je etwa 4 Spalten.
  - Mit Rückwärtsanpassung (yt_elden, yt_forest4k, yt_fw4k) darf das nächste Bild erst nach den Zählwerten des
    vorigen beginnen. Das ist dieselbe Grenze, die ffvp9 auf 2,5-3 Threads hält.
  - yt_elden: Entropie allein 69,7 decodierte Bilder/s, nötig 66,6 (`results/Entropie-Stufe-3.68-2026-11-11.md:25-26`).
  - yt_fw4k: 51 ms je Bild, also höchstens etwa 17 gezeigte Bilder/s (`results/4K-Erkundung-2026-11-15.md:147`).
- **ARF-Stöße.**
  - Versteckte Bilder sind bei yt_elden 7,4-mal so groß wie gezeigte Inter-Bilder und tragen 26-61 % der Bytes.
  - Ihre Entropie hält die Kette auf, obwohl jede Stufe im Mittel schnell genug wäre (3.68-Bericht).
  - Das Folgebild hängt entropie-seitig nicht vom ARF ab, die Pixel-Stufe braucht aber die ARF-Pixel als Referenz.
- **RSX und PPU sind belegt.**
  - Die RSX ist an ihrer Füllgrenze. Sagt sie vorher, kommt bei der Anzeige jedes fünfte Bild einen Bildwechsel zu
    spät (`results/Anzeige-4K-2026-11-21.md:14-16`, K5).
  - Die PPU braucht für die RSX-Rechtecke 5,1 ms je 1440p60-Bild (etwa 34 % eines Threads bei 66 Bildern/s) und 14-24
    ms je 4K-Bild. Ohne RSX ist sie bis auf Ton, Netz und Oberfläche frei.
- **Fremde Entropie-Tricks wirken auf der SPU klein.**
  - Hardware-CABAC holt mit Spekulation bis 2 Bins je Takt. In Software bleibt die Multiplikation in der Kette.
  - dav1ds SIMD-Bitleser gilt der Mehrsymbol-Kodierung von AV1 (CDF-Suche), nicht den Binärentscheidungen von VP9.
- **Speicher (K3):** 4K braucht heute 126-152 MB von etwa 166 MB. M5.1, M5.2, M5.4, M5.5 und M5.6 brauchen keinen
  zusätzlichen Hauptspeicher. M5.3 und M5.7 brauchen einen Record-Bereich für die PPU (bei 4K bis etwa 10 MB). M5.7 braucht dazu
  einen weiteren Task und Bildpuffer.

## Maßnahmen

| Nr | Maßnahme | Ziel | Gewinn | Aufwand | Risiko | Beleg | Quelle |
|---|---|---|---|---|---|---|---|
| M5.1 | Referenzfenster je 32x32-Viertel (oder Superblock) und Referenz vereinigen statt je Block holen (MC-Vereinigungsfenster) | beide | Pixel-SPE-Zeit −4 bis −11 % (yt_elden, yt_forest4k), −2 bis −5 % (yt_london4k); mit 24 KB je Superblock bis −18 % | mittel: Planer in der Pixel-SPU, Records eines Viertels vorauslesen | lokaler Speicher knapp (2,6 KB frei); Gewinn mit RSX kleiner | modelliert: Mac-Modell (Elemente) mal 15-45 ns je Get; extern: Chuang 2009 bis −46 % MC-Bandbreite | results/fps-plan-2026-11-25/work-5/gewinn_modell.txt:8-14, https://homepage.ntu.edu.tw/~lgchen/publication/paper/%5BC%5D%5B2009%5D%5BICASSP%5D%5BTzu-Der.Chuang%5D%5B1%5D.pdf |
| M5.2 | Nach dem Schleifenfilter zwei Superblöcke nebeneinander mit einer Liste zurückschreiben (Luma-Zeilen 144 statt 2 x 80 Byte) | beide | Pixel-SPE-Zeit −3 bis −7 % | großer Umbau: Pass 2 (lf_fetch, lf_store, lf_carry) und lokalen Speicher freimachen | lokaler Speicher fehlt: etwa 15-19 KB mehr, heute 2,6 KB frei | modelliert: halbe Rückschreib-Elemente mal 25-50 ns je Put; extern: Ring-Line fasst zwei Makroblöcke beim Rückschreiben zusammen | results/fps-plan-2026-11-25/work-5/gewinn_modell.txt:8-14, https://depositonce.tu-berlin.de//handle/11303/6924 |
| M5.3 | PPU-Thread als dritter Entropie-Arbeiter für 1-2 der 8 Kachelspalten (gleicher Parser, gleiche Records) | beide | Entropie-Durchsatz +14 bis +33 % (yt_elden, yt_forest4k, yt_fw4k) | großer Umbau: Vergabe mit drei Arbeitern, Zählertausch, Record- und MV-Bereiche | PPU-Last in TEE Vanced (RSX-Befehle, Netz, Ton); bis etwa 10 MB Speicher bei 4K | modelliert: Vergabe von 8 Spalten mit PPU 0,46-0,71 SPU (gemessen 3.28); extern: Kachel-Threads in libvpx und FFmpeg | results/VP9-3.18-Analyse-Notizen.md:262-263, https://raw.githubusercontent.com/FFmpeg/FFmpeg/master/libavcodec/vp9.c |
| M5.4 | Bool-Decoder mit 128-Bit-Fenster im Quadword: seltener nachladen, Normierung per Quadword-Verschiebung | beide | Entropie −1 bis −3 % | mittel: vp9_read-Familie und bool_fill in common/vp9_parse.c | Datenende (LOTS_OF_BITS) exakt nachbilden; Registerdruck | geschätzt: Nachladen bei 2,72 % der Entscheidungen, etwa 4-mal seltener; extern: libvpx 64 Bit, FFmpeg 16 Bit je Nachladen | results/VP9-Tiefenanalyse-2026-11-09.md:54, https://chromium.googlesource.com/webm/libvpx/+/refs/heads/main/vpx_dsp/bitreader.h |
| M5.5 | Zwei aufeinanderfolgende Entscheidungen der Koeffizienten-Schleife spekulativ in SIMD-Lanes rechnen (beide Folgezustände, danach auswählen) | beide | Koeffizienten-Zeit −3 bis −10 % (Entropie −2 bis −6 % bei yt_elden) | großer Umbau: decode_coefs in Vektor-Intrinsics | Gewinn unsicher; lokaler Speicher der Entropie-SPE (4,7 KB frei) | geschätzt: Kette 25 auf 19-23 Takte; extern: CABAC-Hardware mit Vorausschau −53 % Takte | results/Entropie-Stufe-3.68-2026-11-11.md:51-54, https://www.cecs.uci.edu/~papers/icme06/pdfs/0000357.pdf |
| M5.6 | Ring-Line statt Bildhälften: die zwei SPEs eines Bildes nehmen abwechselnd Superblock-Zeilen, die untere Kante geht gepackt LS-zu-LS weiter | beide | Pixel-SPE-Zeit −2 bis −8 % | großer Umbau: Aufteilung, Reihenfolge des Schleifenfilters, Fortschritt | Verklemmung oder Wartezeiten der Wellenfront; nicht im Mac-Modell prüfbar | extern: Ring-Line 139,6 gegen 76,6 Bilder/s auf 16 SPEs, Synchronisation nahe null; geschätzt für uns | https://depositonce.tu-berlin.de//handle/11303/6924, results/4K-Erkundung-2026-11-15.md:113 |
| M5.7 | 4K nur mit SPEs: 1 Entropie-SPE + PPU-Helfer statt 2 Entropie-SPEs, dafür 5 Pixel-SPEs (bildweise Wellenfront wie FFmpegs Bild-Threads) | 4K30 | +15 bis +25 % Bilder/s (yt_london4k, yt_forest4k); nicht yt_fw4k | großer Umbau: setzt M5.3 voraus, Pixel-Planung für 5 SPEs | braucht eine fast freie PPU; ein Task und Bildpuffer mehr (K3 knapp) | modelliert: Entropie 16,3-20,9 ms bei 1,25-facher Spaltenlast, Pixel 105,6-137,2 ms auf 5 statt 4 SPEs; extern: Bild-Threads mit Zeilenfortschritt in FFmpeg | results/4K-Erkundung-2026-11-15.md:106-108, results/4K-Speicher-2026-11-15.md:74-77, https://raw.githubusercontent.com/FFmpeg/FFmpeg/master/libavcodec/vp9.c |

### Details

**M5.1 – Referenzfenster vereinigen (MC-Vereinigungsfenster).**
- **Was sich ändert:** `ps3/spu_pixel/source/main.c`, und zwar `plan_block`, `plan_win`, `plan_chroma`,
  `prefetch_next`, `mc_block` und die Vorausschau `la_pos`.
  - Vor dem ersten Block eines 32×32-Viertels liest die SPU die Records aller Blöcke des Viertels. Heute schaut
    `prefetch_next` bis 8 Blöcke voraus.
  - Je Referenz und Ebene bildet sie das umschließende, 16-Byte-ausgerichtete Rechteck der Fenster und holt es mit
    einem Element je Zeile.
  - Die Deskriptoren der Blöcke (`mc_desc`, Wort 0: Offset und Zeilenabstand) zeigen in dieses Rechteck.
  - Passt die Vereinigung nicht in 16 KB, oder reicht ein Fenster über den gefüllten Rand (`plan_slow`), bleibt der
    Block beim heutigen Weg.
  - Die Rechnung (`mc_run`, `vp9_ref_convolve`) bleibt Bit für Bit gleich, nur Basis und Zeilenabstand ändern sich.
- **Warum es Zeit spart:** Hardware-Decoder sparen DRAM-Bandbreite, indem sie überlappende Referenzdaten
  benachbarter Blöcke einmal holen. Chuang 2009 misst bis −46 % MC-Bandbreite bei H.264 1080p mit 1,5 KB Cache. Auf
  der PS3 zählt nicht die Bandbreite, sondern die Zahl der Elemente, und die sinkt stärker als die Bytes.
- **Wie sich die Schätzung errechnet:**
  - Das instrumentierte Mac-Modell zählt je Gruppe die heutigen Zeilen-Elemente und die Zeilen des umschließenden
    Rechtecks.
  - Ersparnis je decodiertem Bild: yt_elden −168 k, yt_forest4k −341 k, yt_london4k −112 k Elemente (über die 7
    Clips −21 bis −42 % der Fensterelemente). Die Bytes sinken je Viertel um 8-22 %, weil überlappende Zeilen nur
    einmal kommen.
  - Das mal 15-45 ns je Get-Element, geteilt durch die Pixel-SPE-Zeit je Bild (67,6 / 137,2 / 105,6 ms), ergibt
    −3,7 bis −11,2 % / −3,7 bis −11,2 % / −1,6 bis −4,8 % (`gewinn_modell.txt`).
  - Die Variante je Superblock bis 24 KB spart 38-61 % der Fensterelemente (−6 bis −18 % bei yt_elden und
    yt_forest4k). Sie braucht aber 2 × 24 KB Fensterspeicher statt 2 × 16 KB.
  - Mit RSX holt die SPU nur die Fenster ihrer eigenen Blöcke (kleine Blöcke, Doppelvorhersage), dort ist der Gewinn
    kleiner.
- **Bitgenauigkeit prüfen:** Das Mac-Modell (`mac/spu_pixel_sim.c`) über alle 7 Clips, jedes Bild md5 gegen ffmpeg,
  auch mit `RSX=1 STRIPS=1`. Danach der Baustein-Test auf der Konsole, jedes Bild gegen ffmpeg, mit und ohne RSX.
- **Voraussetzungen und Wechselwirkungen:**
  - Der Planer wächst geschätzt um 1-2 KB; die Reserve ist 2,6 KB.
  - Das Vorausholen eines ganzen Viertels muss die Latenz verdecken; heute wird ein Block vorausgeholt (3.55).
  - M5.1 und M5.2 konkurrieren um lokalen Speicher.
  - Ob ein breiteres Element (im Mittel 50-56 Byte je Viertel, 72 Byte je Superblock, statt 41-46) so billig bleibt,
    klärt Offene Frage 1.
  - Übertragbarkeit: gut, weil sie genau den gemessenen Engpass trifft.

**M5.2 – Paarweises Rückschreiben nach dem Schleifenfilter.**
- **Was sich ändert:** Pass 2 in `ps3/spu_pixel/source/main.c`, also `lf_fetch`, `lf_store`, `lf_carry`, `lf_left` und
  das Layout `LF_SET` / `LF_LISTS`. Er arbeitet zwei nebeneinanderliegende Superblöcke einer Job-Hälfte gemeinsam ab.
  - Das Fenster ist 144 Spalten (−16..127) × 72 Zeilen Luma und 80 × 40 Chroma groß.
  - Nach dem Filtern beider geht eine Liste mit einem Element je Zeile hinaus: 152 statt 304 Elemente je Paar.
  - Die 8 Zeilen darüber kommen mit 24 statt 48 Elementen.
  - Die letzten 16 Spalten des Paares sind wie heute noch nicht final und gehen mit dem nächsten Paar hinaus.
- **Warum es Zeit spart:** Der Ring-Line-Decoder auf der Cell fasst aus demselben Grund zwei Makroblöcke beim
  Rückschreiben zusammen und schreibt jedes Pixel einmal. Der Task Pool schrieb es 3- bis 6-mal. Gedae misst bei
  Listen-DMA mit 2048-Byte-Zeilen den 4-fachen Durchsatz von 128-Byte-Zeilen. Bei uns kostet ein Element bis 192 Byte
  etwa gleich viel (Messungen 3.50 und 3.56), deshalb halbiert längeres Schreiben die Kosten.
- **Wie sich die Schätzung errechnet:**
  - Heute 125-151 Put-Elemente je Superblock. Die Hälfte davon mal 25-50 ns, dazu 12 Get-Elemente je Superblock mal
    15-45 ns.
  - Je Bild: −1,9 bis −4,0 ms bei yt_elden, −3,6 bis −7,5 ms bei yt_london4k, −4,2 bis −8,8 ms bei yt_forest4k.
  - Das sind −2,8 bis −7,1 % der Pixel-SPE-Zeit (`gewinn_modell.txt`). Mit RSX gilt dasselbe, weil das Rückschreiben
    gleich bleibt.
  - Vier Superblöcke je Element (272-Byte-Zeilen) sparten noch einmal ein Viertel, brauchen aber mehr lokalen Speicher.
- **Bitgenauigkeit prüfen:** Mac-Modell md5 für alle 7 Clips, mit und ohne Superblock-Zwischenspeicher; danach md5
  auf der Konsole.
- **Voraussetzungen – das Hindernis ist der lokale Speicher:**
  - Ein Fenstersatz für ein Paar braucht etwa 17,3 KB statt 9,9 KB (`LF_SET`). Doppelt gepuffert, mit
    Transponierfläche (144 statt 80 Spalten) und Listen sind das etwa 51 KB statt heute 32 KB im Fensterspeicher
    (`LF_LISTS` + Listen). Das sind 15-19 KB mehr, die Reserve ist 2,6 KB.
  - Mit nur einem Fenstersatz passt es in die heutigen 32 KB. Dann wartet aber jedes Paar auf sein Rückschreiben
    (152 Elemente, etwa 4-8 µs), und der Gewinn geht weitgehend verloren.
  - Teillösung: nur Luma paarweise (72 der 152 Elemente) bringt etwa die Hälfte und braucht etwa 10-14 KB mehr.
  - Denkbar, aber nicht durchgerechnet: Im Betrieb ohne RSX (4K) legt die SPU auch das gefilterte Superblock-Ergebnis
    in einem Stück ab, und die RSX kopiert es in die Zeilenform. Das kostet RSX-Zeit in derselben Befehlsschlange wie
    die Anzeige (K5) und verlängert den Weg bis zum Referenzbild.
  - Übertragbarkeit: Die Ersparnis an Elementen ist exakt rechenbar, die Umsetzung hängt am lokalen Speicher.

**M5.3 – Die PPU als dritter Entropie-Arbeiter.**
- **Was sich ändert:**
  - Ein PPU-Thread parst 1-2 der 8 Kachelspalten mit dem PPU-Build von `common/vp9_parse.c`. Der Parser ist ein
    Quelltext für Mac, PPU und SPU, 3.28 hat ihn auf der PS3 gemessen und die Records gegen den Mac geprüft.
  - In `ps3/source/tee_vp9.c` ändern sich die Spaltenvergabe (die PPU nimmt nur eine Spalte, die sie vor dem
    voraussichtlichen Ende der SPEs schafft), der Zählertausch am Bildende mit einer dritten Quelle (nur bei
    `frame_parallel_decoding_mode = 0`) und die Ablage ihrer Records und Bewegungsvektoren.
- **Warum es Zeit spart:** libvpx und FFmpeg parallelisieren die Entropie bei Rückwärtsanpassung nur über
  Kachelspalten. Bei 4 Spalten brachte ein dritter Arbeiter nichts (3.28: höchstens 4-5 %). Bei 8 Spalten, wie in
  allen YouTube-Clips, schon.
- **Wie sich die Schätzung errechnet:** Annahme 8 gleich teure Spalten. Heute rechnen 2 SPEs je 4 Spalten = 4
  Einheiten.
  - PPU mit 0,71 SPU (eigener freier Hardware-Thread): Vergabe 3 / 3 / 2. Die PPU braucht 2/0,71 = 2,8 Einheiten,
    das Bild also 3 Einheiten: −25 % Zeit, +33 % Durchsatz.
  - PPU mit 0,46 SPU (zweiter Thread neben RSX-Befehlen, SMT-Faktor 1,55 aus 3.28): 1 Spalte (2,2 Einheiten), die
    SPEs 3,5 Einheiten: +14 %.
  - yt_elden: Entropie allein 69,7 → 80-93 decodierte Bilder/s, nötig 66,6.
  - yt_fw4k: 51 → 38-45 ms je Bild, für 30 Bilder/s reicht das nicht.
  - Der Wert 0,71 stammt von einem älteren Parser und 4-Spalten-Clips; die SPU-Fassung ist seitdem mit
    SPU-eigenen Mitteln schneller geworden (Offene Frage 3).
- **Bitgenauigkeit prüfen:** EFAST mit den `.ref`-Dateien (jedes Bild gegen den Mac), danach md5 im Baustein-Test.
- **Voraussetzungen:**
  - Speicher: ein Record-Bereich für die PPU, bei 4K bis etwa 10 MB wie je Entropie-SPE
    (`results/4K-Speicher-2026-11-15.md:50`), weniger, wenn die PPU nur 1-2 Spalten nimmt. Bei 152 MB mit RSX ist das
    K3 knapp (bis 162 von 166 MB).
  - Die PPU-Last in TEE Vanced (Offene Frage 2).
  - Zusammen mit M5.1 und M5.2 wird der SPE-Weg ohne RSX für Elden-ähnliche Passagen plausibel. Ohne RSX ist die PPU
    am freiesten.

**M5.4 – 128-Bit-Fenster im Bool-Decoder.**
- **Was sich ändert:** Die SPU-Fassung von `vp9_bool`, `bool_fill`, `vp9_read`, `vp9_read_e`, `vp9_read_m`,
  `vp9_read_bit` und den `_f`-Varianten in `common/vp9_parse.c`.
  - Der Wert liegt als Quadword vor. Vergleich und Subtraktion laufen auf dem obersten Wort (Vorzugs-Slot); das geht,
    weil `bigsplit` nur das oberste Byte belegt.
  - Die Normierung um 0-7 Bit wird eine Quadword-Verschiebung (`shlqbi`).
  - Nachgeladen wird ein ganzes Quadword aus dem Datenring, wenn weniger als 32 Bit übrig sind.
- **Warum es Zeit spart:** libvpx hält 64 Bit (`BD_VALUE = size_t`), FFmpeg lädt 16 Bit nach, dav1d hält ein
  `size_t`-Fenster. Unser Fenster hat 32 Bit, nachgeladen werden 24-32 Bit.
- **Wie sich die Schätzung errechnet:**
  - Nachladen heute bei 2,72 % der allgemeinen Entscheidungen. Jedes kostet geschätzt 40-50 Takte, mit dem
    genommenen Sprung (18 Takte).
  - Das sind 1,1-1,4 Takte je Entscheidung von etwa 25-35. Viermal seltener spart 0,8-1,0 Takte, also 2-3 % je
    Entscheidung. Entscheidungen sind 70-85 % der Entropiezeit, das gibt −1 bis −3 %.
  - Nebenbei könnten die vier verbliebenen eingebetteten Nachladestellen (je etwa 70 Befehle) in die gemeinsame
    Funktion wandern, etwa 1 KB lokaler Speicher.
- **Bitgenauigkeit prüfen:** `mac/vp9parse` über alle Clips gegen die `.ref`-Dateien, danach EFAST auf der Konsole.
  Kritisch ist das Datenende (`bool_fill_slow`, `VP9_LOTS_OF_BITS`).
- **Übertragbarkeit:** mittel, der Gewinn ist klein und sicher nur, wenn der Compiler die Quadword-Operationen
  ohne zusätzliche Umordnungen erzeugt (Disassembly prüfen).

**M5.5 – Spekulative Doppelentscheidung in SIMD-Lanes.**
- **Was sich ändert:** `decode_coefs` in `common/vp9_parse.c`.
  - Für häufige Paare („Null?“ und dann „Eins?“, oder zweimal „Null?“ unter der Annahme Null, wie die Vorausschau
    von 3.68) werden nach dem Split der ersten Entscheidung beide möglichen Folgezustände gleichzeitig in Vektor-Lanes
    normiert, und ihr Split wird berechnet.
  - Erst danach wählt der Vergleich mit `spu_sel` aus.
- **Warum es Zeit spart:** CABAC-Hardware dekodiert so bis zu zwei Bins je Takt. Yang 2006 misst −53 % Takte und den
  1,6-fachen Durchsatz. In Software bleibt die Multiplikation (`mpyu`, 7 Takte) in der Kette. Die Spekulation nimmt
  nur Vergleich und Auswahl heraus.
- **Wie sich die Schätzung errechnet:** Die Kette einer Entscheidung ist etwa 25 Takte (3.68-Bericht). Ohne
  Vergleich und Auswahl sind es geschätzt 19-23. Lane-Verwaltung und Zählwerte kosten einen Teil davon zurück:
  −3 bis −10 % der Koeffizientenzeit. Bei yt_elden sind die Koeffizienten 8,67 von 14,35 ms, also −2 bis −6 %
  Entropie.
- **Bitgenauigkeit prüfen:** wie M5.4 (`.ref` am Mac, EFAST).
- **Risiko:** Der Gewinn ist unsicher. Die Entropie-SPE hat 4,7 KB Reserve, und frühere Mikro-Optimierungen am
  Bitleser blieben klein. Erst ein Mikrobenchmark auf der Konsole. Übertragbarkeit: schwach bis mittel.

**M5.6 – Ring-Line statt Bildhälften.**
- **Was sich ändert:** die Aufteilung eines Bildes auf seine zwei Pixel-SPEs (Job-Flags `PIXJ_HALF_*`, die Naht in
  `half_put` / `line_wait`, die Planung in `ps3/source/tee_vp9.c`).
  - Statt linker und rechter Hälfte nehmen die zwei SPEs abwechselnd Superblock-Zeilen.
  - Die untere Kante eines Superblocks (Zeilen für Intra-Vorhersage und Schleifenfilter) geht als ein Block LS-zu-LS
    an die andere SPE, mit einem Signal statt Fortschritt im Hauptspeicher.
- **Warum es Zeit spart:** Auf der Cell schlug Ring-Line den Task Pool mit 139,6 zu 76,6 Bildern/s (16 SPEs, ohne
  Entropie). Grund: feste Zuordnung, vorausgeholte Daten, Nachbardaten direkt von SPE zu SPE, Synchronisation nahe
  null.
- **Wie sich die Schätzung errechnet:**
  - Bei uns arbeiten die Pixel-SPEs zu 86-90 % parallel (`results/4K-Erkundung-2026-11-15.md:113`). Ein Teil davon
    sind Nahtwartezeiten.
  - Die 24 Zeilen-darüber-Elemente je Superblock schrumpfen auf 1-3, das sind etwa −0,3 bis −1 ms je 1440p-Bild.
  - Dafür kommen Wartezeiten der Wellenfront dazu, die nächste SPE läuft 2-3 Superblöcke hinterher.
  - Netto geschätzt −2 bis −8 %.
- **Bitgenauigkeit prüfen:** Das Mac-Modell rechnet ein Bild als eine Aufgabe und bildet die zwei SPEs nicht ab.
  Prüfen geht also nur auf der Konsole (md5), mit Blick auf Verklemmungen.
- **Wechselwirkung:** Alternative zu M5.7, das die Naht durch eine SPE je Bild ganz vermeidet. Übertragbarkeit:
  mittel; die Cell-Ergebnisse gelten für H.264-Makroblöcke ohne Entropie.

**M5.7 – 4K nur mit SPEs: 1 Entropie-SPE + PPU, 5 Pixel-SPEs.**
- **Was sich ändert:** die SPE-Rollen in `ps3/source/tee_vp9.c` für 4K ohne RSX. Eine Entropie-SPE nimmt mit dem
  PPU-Helfer aus M5.3 die 8 Spalten, fünf SPEs rekonstruieren.
  - Am einfachsten wird jedes Bild von einer SPE ganz gerechnet, mit 5 Bildern im Flug und Zeilenfortschritt wie
    FFmpegs Bild-Threads („3D-Welle“). Das vermeidet die Naht.
  - Alternativ bleiben die Hälften, und die 5. SPE nimmt ganze Bilder.
- **Warum es Zeit spart:** Bei yt_london4k und yt_forest4k hat die Entropie Luft: 16,3 / 20,9 ms je Bild bei etwa
  30 ms Budget (30 gezeigte Bilder/s sind wegen der versteckten Bilder etwa 32,5 decodierte). Die Pixel-SPEs sind der
  Engpass.
- **Wie sich die Schätzung errechnet:**
  - Entropie: SPE 5 Spalten, PPU 3 Spalten (3/0,71 = 4,2), das ist die 1,25-fache Zeit. 20,4 / 26,1 ms reichen für
    49 / 38 decodierte Bilder/s.
  - Pixel: 105,6 / 137,2 ms auf 5 statt 4 SPEs gibt 47 / 36 decodierte Bilder/s. Mit dem heutigen Verlust von etwa
    4 % sind das etwa 42 / 32 gezeigte Bilder/s statt 33,8 / 25,5: +24 %.
  - Als Spanne wegen Planungsverlusten bei 5 SPEs: +15 bis +25 %.
  - Mit nur 0,46 SPU von der PPU würde yt_forest4k entropiegebunden (31 ms je Bild, unter 30 Bilder/s).
  - yt_fw4k bleibt entropiegebunden.
- **Bitgenauigkeit prüfen:** md5 im Baustein-Test auf der Konsole. Die Entropie-Records prüft EFAST.
- **Voraussetzungen:**
  - M5.3.
  - Eine fast freie PPU (Offene Frage 2).
  - Speicher: Die PPU übernimmt den Record-Bereich der zweiten Entropie-SPE. 5 Bilder im Flug brauchen etwa einen
    Task und einen Bildpuffer mehr, rund 15 MB auf 142 MB, also etwa 157 von 166 MB (K3 knapp).
  - Mit M5.1 und M5.2 addieren sich die Gewinne näherungsweise, bis zur Entropie-Grenze von SPE + PPU (bei
    yt_forest4k etwa 35 gezeigte Bilder/s).
  - Übertragbarkeit: gut für ruhige 4K30-Videos; die Rechnung gilt nur ohne RSX.

## Schon versucht

- **Bitleser:**
  - Verzweigungsfreie Auswahl per Maske und Select (3.17-Leser, `vp9_read_m`), Normierung mit `clz` statt
    libvpx-/FFmpeg-Tabelle.
  - Gemessene Sprungwahrscheinlichkeiten für jede Verzweigung (3.52: −6,5 %), ausgeschriebene Entscheidungsbäume
    (3.52: −2,8 %).
  - Nachladen an seltenen Stellen als gemeinsame Funktion (3.68: −14 KB). Vier Nachlade-Bytes über eine
    Quadword-Grenze wurden versucht und verworfen (+2,9 KB).
  - `mpyu` statt 32-Bit-Multiplikation.
  - Die Koeffizienten-Vorausschau von 3.67 / 3.68 (Wahrscheinlichkeiten der nächsten Position unter der Annahme
    Null, −18 bis −30 % Token-Zeit) ist schon eine Art Software-Spekulation; M5.5 setzt erst danach an.
- **Kachelspalten:**
  - Vergabe nach Größe (LPT, 3.26); von beiden Enden (3.27, kein Gewinn).
  - 8 statt 4 Spalten mit 2 Entropie-SPEs: +1,3 % (Sondertest 3.38). Ein dritter Arbeiter war nicht gebaut.
- **PPU als Entropie-Helfer:** Tempo gemessen (3.28: 0,71-0,72 SPU je Thread, zwei Threads zusammen 0,91 SPU). Bei
  4 Kachelspalten verworfen (höchstens 4-5 %). Bei 8 Spalten nicht mehr bewertet. M5.3 und M5.7 greifen das neu auf.
- **Aufbau wie bei libvpx und FFmpeg:**
  - Entropie und Rekonstruktion sind getrennte Stufen mit Records dazwischen (FFmpegs Zwei-Durchgang-Modus, libvpx'
    PARSE/RECON/LPF-Aufträge).
  - Mehrere Bilder sind in der Pixel-Stufe gleichzeitig im Flug, mit Zeilenfortschritt der Referenzen (`rows_final`,
    `rsx_rows_there`), wie FFmpegs Bild-Threads.
  - Der Schleifenfilter läuft eine Superblock-Zeile hinter der Rekonstruktion in derselben SPU, wie libvpx' zeilenweiser
    Filter.
- **DMA der Pixel-SPEs:**
  - Zeile samt linkem Rand als ein Element (3.45: Rückschreiben halbiert, +5 bis +7 Bilder/s).
  - RSX-Zellen 192×32 (3.50: 32 statt 128 Elemente je Superblock).
  - Vorausschau, die RSX-Blöcke überspringt (3.55).
  - Superblock-Zwischenspeicher, jedes Pixel nur einmal ins Bild (3.57: −40 bis −50 % Elemente, +2 bis +7 Bilder/s).
    Das ist dasselbe Prinzip wie das einmalige Schreiben im Ring-Line-Decoder.
  - U/V-Geometrie einmal berechnet (`plan_chroma`). Eine Vereinigung von Fenstern über Blöcke gibt es noch nicht.
- **RSX als GPU-Hilfe für die Bewegungsvorhersage** (wie hybride GPU-Decoder):
  - kürzeres Programm W3T (−12 %);
  - Doppelvorhersage auf der RSX (bitgenau, aber langsamer);
  - gepackte Fläche (langsamer);
  - Ergebnis: die RSX ist ausgereizt.
- **Bilder ohne Nachfolger auslassen:** `tvp9_skip_before`, Baustein 0.3.2, bitgenau.

## Offene Fragen

1. **Was kostet ein DMA-Element genau?** Vorschlag: ein Messschalter wie `PIX_DIAG`, der bei 4K ohne RSX jedes
   Referenzfenster ein zweites Mal holt (Gets), einmal mit schmalen Zeilen innerhalb einer 128-Byte-Zeile, einmal über
   die Grenze.
   - Das kalibriert M5.1 und M5.2 (heute abgeleitet: Get 15-45 ns, Put 25-50 ns).
   - Es klärt, ob die Kosten je Element oder je berührter 128-Byte-Zeile anfallen. Die Cell-Regeln nennen
     128-Byte-Ausrichtung auf beiden Seiten als Bestfall (PS3-Linux Cell Programming Tutorial).
2. **Wie viel PPU ist in TEE Vanced frei?** Messung beider Hardware-Threads bei 1440p60 mit und ohne RSX und bei 4K:
   Ton (2-3 %), Netz und TLS bei 20-50 Mbit/s, Demux, Anzeige-Thread, Oberfläche. Das entscheidet M5.3 und M5.7.
3. **Wie schnell parst die PPU heute?** Der Parser von 3.68 auf der PPU mit 8 Spalten (yt_elden, yt_forest4k), mit
   1 und mit 2 Threads. Der Wert 0,71 SPU stammt aus 3.28 mit 4-Spalten-Clips.
4. **Welche Seitengröße haben die Decoder-Puffer?** Sie kommen per `memalign` vom Heap. PSL1GHTs
   `SYS_PROCESS_PARAM` setzt 1-MB-Seiten; was TEE Vanced mit Sonys SDK nutzt, ist nicht geprüft.
   - Mit 64-KB-Seiten decken 256 TLB-Einträge einer SPU nur 16 MB, bei 4K liegen etwa 50-60 MB im Zugriff (Bild,
     bis zu drei Referenzen, Zwischenspeicher, Records).
   - Auf der Cell verdoppelten große Seiten zufällige DMA-Zugriffe (Chen/Bader). Bei unserem zusammenhängenden
     Zugriff ist der Effekt vermutlich klein, aber billig zu prüfen.
5. **Bleibt die ARF-Unabhängigkeit auf weiteren YouTube-Streams?** In 7 von 7 Clips trifft sie zu, das sollte auf
   weiteren Streams nachgeschaut werden (`work-5/tools/ctx_deps.py`, nur ffmpeg).
   - Dazu auf der Konsole: Wie lange laufen die Pixel-SPEs bei yt_elden mit RSX leer, während die Entropie ein ARF
     liest (Zeitlinie je Bild)?
   - Erst damit lässt sich bewerten, ob Bildparallelität an ARF-Stellen mehr bringt als tiefere Puffer.
6. **Wie viel lokalen Speicher brauchen M5.1 und M5.2?** Probebau mit `spu-size`. Danach meldet die Test-App den
   Abstand zwischen Programm und tiefstem Stapel (`ps3/source/test.c:3113`). Zuletzt gemeldet: 2624 Byte, in
   `results/ps3-161-vp9-20261112-125450.log` (3.75); nach den 4K-Änderungen ist er nicht mehr gemeldet. Er darf nicht
   unter null fallen.
