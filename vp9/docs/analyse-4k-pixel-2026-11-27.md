# Blatt 3.1 – Pixel-Stufe bei 4K: wo die Zeit hingeht und was hilft (Stand 0.4.1)

Stand 2026-11-27, Scope `feinschliff`, nur gelesen. Grundlage: die Konsolen-Logs der Test-App 3.96/3.97 (Baustein-Modul,
SPEs allein), ein SPU-Emulator-Lauf ganzer 4K-Aufträge ohne Stubs am übersetzten Programm von 0.4.1 und Zählungen am
Mac-Modell. Alle Werkzeuge, Rohausgaben und Auswertungen liegen in `w/` (Liste am Ende). Zahlen ohne Kennzeichnung sind
gemessen (Konsole) oder gerechnet (Emulator, Mac); **Schätzungen sind als solche markiert**.

## Kurzfassung

- **Die 86 % stimmen nicht.** Sie teilen Bilder (169) durch Frames (185): Wald und London haben je 16 versteckte
  Alt-Ref-Frames. Je Frame stehen 4 × 24,00 ms = 96,00 ms SPE-Zeit zur Verfügung, die Aufträge belegen davon 94,2 %
  (London 95,8 %). Echte Arbeit sind aber nur **77,0 %** (London 88,8 %): In den Aufträgen warten die SPEs 7,9 % auf
  die andere Bildhälfte und 9,2 % auf Referenzzeilen (London 5,5 % und 1,4 %). Ohne Auftrag sind sie 5,8 % (4,2 %).
- **Zeitverteilung bei 4K** (Emulator, ganze Frames auf echten Daten, mittleres Frame, nur Rechnung): MC 25–28 %,
  Schleifenfilter-Rechnung 25–26 %, Pass 1 (Verwaltung und Planung) 24–25 %, inverse Transformationen 11–13 %,
  Filter-Datenwege 6 %, Intra 2–5 %, Masken 2–3 %.
  - Fest je Superblock, unabhängig vom Inhalt: 4,40 ms Transponieren, 3,0 ms Fensterkopien und Zurückschreiben, 0,7 ms
    Holen, zusammen gut 8 ms je 4K-Frame.
  - Sprungstrafen sind 14–17 % aller Takte (Alt-Ref 20–23 %). In `ipred` sind es 57–70 %.
  - Die Emulator-Rechnung erklärt 86 % (Wald) und 91 % (London) der Arbeitszeit der Konsole; der Rest passt zu den
    DMA-Elementen (7,9 bzw. 7,4 ns je Element).
- **Die Hälften warten vor allem, weil sie ungleich schwer sind.** Das Modell mit den Superblock-Kosten aus dem
  Emulator ergibt 5,6 ms (Wald) und 6,6 ms (London) Warten je Frame, nah an der Konsole (7,6 / 4,1 ms). Die Naht nach
  Record-Bytes liegt bei 2 von 5 Wald-Frames eine Kachelspalte daneben; ein Kostenmodell (58.800 Takte je Superblock +
  118 je Record-Byte) trifft in 11 von 11 Proben die beste Naht.
- **Im Player fehlt Vorlauf, nicht Tempo.** Auch die Test-App wartet im Takt 84–86 % der Zeit auf Bildpuffer und zeigt
  trotzdem jedes Bild pünktlich (8/4/10, mit Bild auf dem Fernseher).
  - Der Vorlauf hängt an den 3 Puffern, die neben 2 reinen Referenzen und 3 Anzeigebildern übrig bleiben, und an der
    Zeit, bis ein genommener Frame fertig ist.
  - Das teuerste Frame je GOP ist das versteckte Alt-Ref: 117,7 ms (Wald) und 82,1 ms (London) Rechnung statt etwa
    61 ms, überwiegend Intra. Das gezeigte Bild danach hängt an ihm.
- **Rangliste** (Tabelle im Abschnitt Maßnahmen):
  1. M1 schmale Bildränder: 9 Bildpuffer in 110 MiB (16/8 statt 80/48; heute 8 in 108 MiB): ein Bild mehr Vorlauf;
  2. M2 ein Frame auf 4 statt 2 SPEs, wenn SPEs frei sind: Latenz je Frame −45 % (Modell);
  3. M3/M4 der Intra-Weg (`ipred` ohne Fehlsprünge, Intra-Schleife): Alt-Ref und Schlüsselbilder 10–25 ms schneller
     (**Schätzung**; 57–70 % der `ipred`-Zeit sind gemessene Sprungstrafen);
  4. kleinere Rechen-Maßnahmen M5–M10 mit je 0,3–3,5 ms je Frame; M3–M10 zusammen etwa 6,5–9 ms (**Schätzung**).

## Zeitverteilung

### Wie gemessen

- **Konsole:** Die Modul-Zeitläufe loggen nur Summen je Lauf (Pixel-Zeit, Wartezeiten), keine Aufteilung nach
  Funktionen. Eine 4K-Aufteilung von der Konsole gibt es nicht (so auch `results/fps-plan-2026-11-25/3-pixel.md`).
- **Emulator, ganze Aufträge ohne Stubs** (`w/emu/fullemu.py`):
  - Grundlage ist der SPU-Emulator aus 2.3.1/2.3.3 (in-order, Doppelausgabe, Latenzen, Sprunghinweise, 18 Takte je
    Fehlsprung; kein Befehlsholen, keine DMA-Zeit).
  - Er führt das übersetzte Produktivprogramm von 0.4.1 aus (`results/fps-umsetzung/leaf-2.3.4/w/bau-v6/`, Programm-Bytes
    wie im Baustein), von `main()` an durch einen ganzen Frame: Faltungen, Intra, Transformationen, Masken, Pass 2 und 3.
  - Neu ist ein Hauptspeicher: Jedes PUT schreibt, jedes GET liest. Der Filter und der Superblock-Speicher sehen also, was
    Pass 1 schrieb. Die Referenzbilder kommen aus dem Mac-Modell (`w/dump/`, je Auftrag die drei Referenzpuffer).
  - Der Lauf rechnet also auf echten Pixeln; die Sprünge des Filters (welche Spuren filtern) sind die echten.
  - Fortschrittswörter melden „fertig“, Warten gibt es nicht: Gemessen ist reine Rechnung bei 3,2 GHz.
- **Stichprobe** (`w/pick.py`, `w/out/gop.txt`):
  - Wald: 5 Inter-Frames aus 5 Schichten nach Record-Größe, das Alt-Ref 169, das Overlay 12, das Schlüsselbild 0;
  - London: 6 Inter-Frames, das Alt-Ref 105, das Overlay 13, das Schlüsselbild 0.
  - Overlay heißt hier: ein gezeigtes Inter-Frame unter 5.000 Byte (das gezeigte Alt-Ref; `w/gop.py`).
  - Ein Inter-Frame je Clip ist der lineare Fit über die Proben bei der mittleren Record-Größe; gewichtet wird nach der
    Zahl der Bildarten (`w/combine.py`).
  - Dazu je Clip das Schlüsselbild von Frame 0 (London hat 2; beide zählen mit dem Wert von Frame 0).
- **Proben der Richtigkeit:**
  - Jeder Lauf des Mac-Modells, aus dem die Aufträge stammen, ist bitgenau (`w/jobs/forest/sim.out`,
    `w/jobs/london/sim.out`: 169 bzw. 191 Bilder gleich ffmpeg).
  - Der Emulator dekodiert dabei wirklich: Wald-Frame 23, durch das übersetzte Programm im Emulator, ist Byte für Byte
    gleich dem Bild des Mac-Modells (3840 × 2160, sha1 `edf7d654…`, `w/out/check-emu.txt`). Er rechnet also die echten
    Wege, auch die datenabhängigen Sprünge des Filters. Zwei Läufe desselben Auftrags geben dieselben Takte.

### Wohin die Rechenzeit geht (Emulator, mittleres Frame, beide Hälften zusammen)

| Teil (Funktionen) | Wald | Anteil | London | Anteil |
|---|---:|---:|---:|---:|
| MC: Faltungskerne `mc_h16`, `mc_v16`, … und die Verteilung `mc_pred` | 17,63 ms | 27,7 % | 14,85 ms | 25,0 % |
| Schleifenfilter, Rechnung: `lf_do_runs`, Transponieren, Kantenlisten | 16,46 ms | 25,8 % | 14,64 ms | 24,7 % |
| Pass 1, Rest: `pass1` mit `do_block` (Kopf, Koeffizienten, Intra-Schleife), `tx_walk`, Records | 12,70 ms | 19,9 % | 12,53 ms | 21,1 % |
| Inverse Transformationen: `itx_run`, `itx_dc`, Kerne | 6,79 ms | 10,7 % | 7,55 ms | 12,7 % |
| Schleifenfilter, Datenwege: Fensterkopien, Zurückschreiben, Ränder (`rows_final`), `lf_fetch` | 3,70 ms | 5,8 % | 3,46 ms | 5,8 % |
| Pass 1, Fensterplanung und DMA-Listen: `plan_block`, `plan` | 3,26 ms | 5,1 % | 1,55 ms | 2,6 % |
| Schleifenfilter, Masken: `mask_block`, `sb_masks_*` | 1,63 ms | 2,6 % | 1,22 ms | 2,1 % |
| Intra-Vorhersage: `ipred` | 1,13 ms | 1,8 % | 3,12 ms | 5,3 % |
| Superblock-Ende und -Speicher: `sb_end`, `sb_put_plane`, `sb_store_ea` | 0,39 ms | 0,6 % | 0,43 ms | 0,7 % |
| **Rechnung je Frame** (alle Bildarten, gewichtet) | **63,69 ms** | | **59,35 ms** | |
| Konsole: Arbeit je Frame (Aufträge ohne Warten, siehe Leerlauf) | 73,94 ms | | 65,55 ms | |
| Unterschied: DMA, Befehlsholen, Modellfehler | 10,25 ms | | 6,20 ms | |

Quellen: `w/out/combine.txt` (Mittel und Bildarten), `w/out/anal.txt` (je Auftrag, Funktionen, Zeitgeber des
Programms). Die Gruppen sind Symbole des Programms; eingebettete Funktionen zählen zu ihrem Aufrufer (`itx_put` und
`predict_intra` stecken in `pass1`, die Ränder von Pass 3 in `rows_final`).

- **Der Unterschied zur Konsole passt zur DMA:** Wald 10,25 ms auf 1,30 Mio. DMA-Listenelemente je Frame (7,9 ns je
  Element), London 6,20 ms auf 0,84 Mio. (7,4 ns; Elemente aus der Zählung des fps-Plans,
  `results/fps-plan-2026-11-25/work-3/out/counts_spu.txt:26`, `:32`, Stand vor 2.3.x). Das liegt im Bereich, den der
  Plan für 3.65 maß (7,4–8,5 ns je Element, `3-pixel.md`, Messwerte).
- **Feste Kosten je Superblock**, in jeder Probe mit Schleifenfilter gleich (2040 Superblöcke je 4K-Frame):
  - Transponieren für die senkrechten Kanten 4,40 ms (`ticks_lf_tr`), in `lf_sb_luma` / `lf_sb_chroma` (2,88 + 1,96 ms);
  - `rows_final` (Fensterkopien `lf_fix`, `lf_carry`, Listen und Zurückschreiben `lf_store`, Ränder) 3,01 ms (beim
    Overlay ohne Pass 3: 2,65 ms);
  - `lf_fetch` 0,72 ms, Superblock-Ende 0,39 ms.
  - Zusammen etwa 8,5 ms je Frame, auch beim fast leeren Overlay (`w/out/anal.txt:50-51`).
- **Sprungstrafen** sind 13,8–17,0 % aller Takte eines Inter-Frames, beim Alt-Ref 19,5 % (Wald) und 22,8 % (London);
  Wartezyklen auf Operanden 9–11 % bzw. 14–15 % (`w/out/anal.txt`, Zeilen „job“).

### Nach Bildart (Emulator; Latenz = beide Hälften fertig, Hälften-Modell)

| Bildart | Wald: Frames | Rechnung | Latenz 2 Hälften | London: Frames | Rechnung | Latenz 2 Hälften |
|---|---:|---:|---:|---:|---:|---:|
| Inter (gezeigt, frischt LAST auf) | 153 | 61,86 ms | 32,92 ms | 174 | 61,38 ms | 34,24 ms |
| Alt-Ref (versteckt) | 16 | 117,74 ms | 64,14 ms | 16 | 82,14 ms | 43,35 ms |
| Overlay (zeigt das Alt-Ref, unter 5.000 Byte; Wald: frischt nichts auf, London: einen Platz) | 15 | 19,55 ms | 10,08 ms | 15 | 8,27 ms | 4,69 ms |
| Schlüsselbild | 1 | 141,54 ms | 75,25 ms | 2 | 83,73 ms | 47,89 ms |

Quellen: `w/out/combine.txt:2-5`, `:19-22`, `w/out/partsall.txt:1-8`.

- **Das Alt-Ref ist anders:** Es ist überwiegend Intra. London: MC 2,36 ms, aber Intra 10,06 ms und die
  Transformschleife (`ticks_txloop`) 47,68 ms von 82,07 ms. Davon sind nach Abzug von `ipred` (9,86), den
  Transformationen (15,74) und `tx_walk` (3,32) etwa **18,8 ms reine Schleifenverwaltung** in `pass1`. Beim Wald-Alt-Ref
  sind es etwa 21,0 ms von 117,7 ms (Zeitgeber des Programms, Rechnung in `w/out/txloop.txt:2`, `:15`). In `ipred`
  sind beim London-Alt-Ref 5,66 von 9,86 ms Sprungstrafen (`w/out/penalties.txt:50`).
- **Wald gegen London:** Der Wald hat mehr und kleinere Fenster (Fensterplanung 3,26 gegen 1,55 ms; `mc_pred` 3,33
  gegen 1,65 ms im Mittel der Inter-Proben, `w/out/anal-inter.txt:19`, `:56`), London mehr Intra-Blöcke und
  Transformationen (Intra 3,12, ITX 7,55 ms).
- **Schlüsselbilder** rechnen 141,5 ms (Wald) und 83,7 ms (London); davon sind 54,7 bzw. 30,2 ms Verwaltung der
  Intra-Schleife (`w/out/txloop.txt:7`, `:16`).

## Leerlauf

### So verteilt `tee_vp9.c` Hälften und Tasks

- **Ein Frame wird genommen** (`take_frame`, `ps3/source/tee_vp9.c:1103`), wenn die Entropie-Stufe ihn fertig hat, ein
  Task frei ist und ein Bildpuffer frei ist. Frei heißt: kein Referenzplatz hält ihn, niemand schreibt, kein laufender
  Auftrag liest ihn, und er ist nicht auf dem Weg zur App oder bei ihr (`tee_vp9.c:1174`). Sonst wartet der Frame
  (`T_BUFFERS`, `T_TASKS`; kein Platz im Record-Pool: `T_POOLS`).
- **Die Naht:** `rows_order` (`tee_vp9.c:928`) nimmt unter den Kachelspalten-Anfängen den, bei dem die linken
  Record-Bytes am nächsten an der Hälfte liegen (`tee_vp9.c:990`). Beide 4K-Clips haben 8 Kachelspalten
  (`w/out/gop.txt:1`, `:8`), mögliche Nähte also bei Superblock-Spalte 7, 15, 22, 30, 37, 45, 52.
- **Die Aufträge** stehen in Dekodier-Reihenfolge in der Schlange, erst die linke, dann die rechte Hälfte
  (`tee_vp9.c:1352`, `:1371`). Jede frei werdende Pixel-SPE nimmt den vordersten (`tee_vp9.c:1601`). Mit 4 SPEs laufen
  so zwei Frames zugleich, je auf zwei SPEs.
- **Fertig ist ein Frame erst mit beiden Hälften** (`tee_vp9.c:1423`): Erst dann wird der Puffer frei zum Lesen, die
  Leser-Zähler seiner Referenzen sinken, der Task wird frei und das Bild geht in die Ausgabe (`tee_vp9.c:1625`).
- **Die Hälften sind je Superblock-Zeile gekoppelt** (libvpx' Filter-Reihenfolge über die Naht, bitgenau):
  - Die linke Hälfte filtert Zeile k bis vor ihren letzten Superblock und wartet dort, bis die rechte die ersten zwei
    Superblöcke von Zeile k−1 gefiltert hat (`ps3/spu_pixel/source/main.c:2722`).
  - Die rechte Hälfte wartet vor Zeile k, bis die linke ganz Zeile k gefiltert hat (`main.c:2956`).
- **Referenzzeilen:** Ein Fenster, dessen Zeilen in der Referenz noch nicht fertig sind, lässt die Planung warten
  (`main.c:1551`, gezählt als `ticks_wait_prog`).
- Job-Schalter für mehr Spielraum gibt es (`PIXJ_HALF_LAZY`, `PIXJ_LF_LAG2`), der Baustein setzt sie nicht
  (`tee_vp9.c:1300`). In 3.33n–3.35 (1440p) brachten zwei Zeilen Abstand oder ungleicher Abstand nichts
  (`results/VP9-3.35-Abstand-ungleich-2026-11-10.md`).

### Wohin die SPE-Zeit geht (Konsole, je Frame, Summe der 4 Pixel-SPEs)

SPE-Zeit je Frame = 4 × Laufzeit / Frames. Die Wartezeiten stehen in der Zeile „tee_vp9 waits“ nach jedem Zeitlauf
(halves, refs: Summe der Pixel-SPEs); „Arbeit“ ist die Auftragszeit (`pixel SPEs … ms a frame`) ohne diese Wartezeiten.

| | Wald 7/4, so schnell wie möglich | London 7/4 | Wald 8/4/10 im Takt | Player Norwegen 1 (Auftrag) |
|---|---:|---:|---:|---:|
| Frames je Bild | 1,095 | 1,084 | 1,091 | – |
| SPE-Zeit je Frame | 96,00 ms | 73,82 ms | – | – |
| Aufträge | 90,40 ms (94,2 %) | 70,71 ms (95,8 %) | 79,53 ms | – |
| davon Arbeit | 73,94 ms (77,0 %) | 65,55 ms (88,8 %) | 72,38 ms | – |
| Warten auf die andere Hälfte | 7,62 ms (7,9 %) | 4,09 ms (5,5 %) | 4,68 ms | 7,79 ms |
| Warten auf Referenzzeilen | 8,84 ms (9,2 %) | 1,07 ms (1,4 %) | 2,47 ms | 4,33 ms |
| ohne Auftrag | 5,60 ms (5,8 %) | 3,11 ms (4,2 %) | – | – |

Quellen: `results/ps3-161-vp9-20261126-160722.log:399/400` (Wald), `:801/802` (London),
`results/ps3-161-vp9-20261126-175603.log:80/86` (Wald im Takt, nicht gezeigt; die 15-s-Fassung des Clips mit 491
Frames), ausgewertet in `w/out/waits-3.96.txt:1`, `:28` und `w/out/paced-3.97.txt:5`; Player: die Wartezeile aus dem
Auftrag (8649,3 ms bzw. 4814,3 ms für 1111 Frames).

- **Die 86 % im Auftrag** rechnen 26,2 ms je Bild × 4 = 105 ms. Je Frame sind es aber 4,44 s / 185 = 24,00 ms, also
  96,00 ms. Die Aufträge belegen die SPEs zu 94–96 %. Was fehlt, steckt in den Aufträgen: Warten auf die Hälfte und auf
  Referenzen, zusammen 17,1 % beim Wald und 6,9 % bei London.

### Warum die Hälften warten

- **Ungleiche Hälften.** Das Hälften-Modell (`w/halves.py`, `w/parts.py`) nimmt die Kosten jedes Superblocks aus dem
  Emulator (Pass 1 und Schleifenfilter, `w/emu/fullemu.py`) und spielt die Kopplung oben nach. Es ergibt im Mittel
  5,58 ms (Wald) und 6,60 ms (London) Warten je Frame (`w/out/partsall.txt:2`, `:6`), also dieselbe Größe wie die Konsole
  (7,62 / 4,09 ms). DMA und Referenz-Warten kennt das Modell nicht.
- **Die Naht nach Bytes liegt manchmal daneben:** Bei Wald-Frame 162 legt `rows_order` die Naht auf Spalte 22 (links
  26,7 ms, rechts 38,6 ms Rechnung, 11,19 ms Warten); auf Spalte 30 wären es 7,17 ms (`w/out/seamfit.txt:2`). Grund:
  Ein Superblock kostet fest etwa 58.800 Takte, ein Record-Byte 118 (Fit über 11 Frames, `w/out/seamfit.txt:1`), und
  die Kachelspalten sind abwechselnd 7 und 8 Superblöcke breit.
- **Grobe Teilung:** Bei London ist Spalte 37 (5 von 8 Kachelspalten links) schon die beste Naht, trotzdem rechnet die
  linke Hälfte 32,2 statt 27,5 ms (Frame 152, `w/out/seamfit.txt:8`). Feiner als eine Kachelspalte lässt sich nicht
  teilen: Nur dort sind die Hälften in Pass 1 unabhängig.
- **Kopplung mit dem Referenz-Warten:** Wartet eine Hälfte auf Referenzzeilen, wartet die andere an der Naht. Im Takt
  (weniger Frames zugleich) sinken beide: Referenzen 8,84 → 2,47 ms, Hälften 7,62 → 4,68 ms (Wald).

### Warum auf Referenzzeilen gewartet wird

- So schnell wie möglich laufen zwei Frames zugleich. Frame n+1 beginnt, wenn n etwa halb fertig ist, und seine
  Fenster brauchen Zeilen, die n noch filtert.
- Der Wald hat 2,4-mal so viele MC-Fenster wie London (51.976 gegen 21.931 je Frame) und 9-mal so viele
  Compound-Blöcke (3.756 gegen 425; `results/fps-plan-2026-11-25/work-3/out/counts_spu.txt:27-28`, `:33-34`). Daher
  8,84 gegen 1,07 ms.
- Im Player laufen selten zwei Frames voll zugleich (Puffer knapp). Dort sind es 4,33 ms (Norwegen 1).

### Warten auf Records

- `bwait` der alten `d2`-Zeilen war das Hälften-Warten des zweiten Auftrags, `wrec` das Warten der SPU auf ihre Records
  (`ps3/source/test.c:1742`, `:1752`). Die Modul-Zeitläufe loggen nur die Summe der Hälften (oben), `ticks_wait_rec`
  gar nicht.
- Im Emulator (DMA sofort fertig) sind es 0,02–0,06 ms je Frame (`w/out/anal.txt`, Zeitgeber). Auf der Konsole lag
  „Superblock-Ende mit Masken und Records-Warten“ bei 1440p bei 0,28–0,95 ms je Frame
  (`results/fps-plan-2026-11-25/3-pixel.md`, Tabelle „Zeit je Bild nach Teilen“). Der Ring aus 4 × 2 KB holt voraus;
  ein Engpass ist das nicht.
- Auf der PPU-Seite warten Frames auf Platz im Record-Pool (Wald 64 % der Zeit, `w/out/waits-3.96.txt:1`). Das bremst
  nur, wenn der Task-Pool zu klein ist (Abschnitt Speicher).

### Ohne Auftrag (5,8 % / 4,2 %)

- Darin stecken Anlauf und Auslauf des Zeitlaufs: Das erste Frame wartet auf die Entropie, das Schlüsselbild läuft auf
  zwei SPEs, und am Ende werden SPEs nacheinander frei. **Schätzung:** 1–2 ms je Frame. Der Rest sind Lücken zwischen
  Aufträgen.
- Belegen lässt sich das nur mit Zeitstempeln je Auftrag; die Modul-Zeitläufe loggen keine Zeilen je Frame (die
  `d2`-Zeilen gibt es nur im alten Direktweg von `test.c`, zuletzt am 12.11., nicht bei 4K mit 0.4.1).

### Im Player: Puffer und Latenz

- **Puffer-Bilanz bei 8 Puffern:**
  - 2 halten nur Referenzen: ALTREF ist das kommende, versteckte Alt-Ref, GOLDEN das vorige (Wald) bzw. das Overlay,
    das es gezeigt hat (London; Auffrischungsmuster in `w/jobs/hdr-*.txt`, Reihenfolge in `w/out/gop.txt:7`, `:14`);
  - 3 hält der Player für die Anzeige;
  - 3 bleiben für das neueste Bild (LAST), fertige Bilder und Frames in Arbeit.
- **Warten auf Puffer ist der Normalfall:** Auch die Test-App wartet im Takt 84–86 % der Zeit auf einen Bildpuffer
  und zeigt trotzdem jedes Bild rechtzeitig (8/4/10 mit Bild auf dem Fernseher: 0 Bilder über 17 ms zu spät,
  `w/out/paced-3.97.txt:6`). Ein Decoder, der schneller als die Uhr ist, wartet immer auf etwas.
- **Entscheidend ist der Vorlauf:** Er ist ungefähr (freie Bilder vor der Anzeige) × 33 ms minus der Zeit, bis der
  nächste genommene Frame fertig ist. Mit 3 freien Puffern bleiben nach einer Latenz von 40–45 ms je Frame (Auftragszeit
  / 2, im Takt 79,5 / 2) nur gut 50 ms. Das passt zu „1–60 ms vor der Uhr“.
- **Das Alt-Ref-Frame ist die Spitze:**
  - Je GOP (Wald 12, London 13 Frames) kommt ein verstecktes Alt-Ref mit 3,67 MB bzw. 2,03 MB Records, 5,3- bzw.
    3,6-mal so viel wie ein Inter-Frame (`w/out/gop.txt:3-4`, `:10-11`).
  - Es rechnet 117,7 ms (Wald) bzw. 82,1 ms (London) statt 61,9 / 61,4 ms (Emulator, `w/out/combine.txt:3-4`,
    `:20-21`). Auf zwei Hälften ist es frühestens nach 64,1 / 43,4 ms fertig (Modell, `w/out/partsall.txt:1`, `:5`).
  - Das nächste gezeigte Frame liest es als ALTREF und kann nicht früher fertig werden. Ein Bild je 11–12 Bilder hängt
    so an der teuersten Latenz des GOPs. Gut 5 % ohne Bild im Player entsprechen etwa einem Bild je 20 Bildwechsel.
- **Was hilft** (Bewertung im Abschnitt Maßnahmen):
  - mehr Puffer im selben Speicher (M1);
  - kürzere Latenz je Frame, vor allem beim Alt-Ref (M2, M3, M4 und die Rechen-Maßnahmen).
- **Referenzpuffer früher frei** bringt wenig:
  - Leser halten einen Puffer nur, wenn er schon aus allen Plätzen verdrängt und nicht in der Anzeige ist. Das trifft
    das alte GOLDEN einmal je GOP.
  - Der Leser braucht ihn nur bis zum Ende seines Pass 1; danach kommen noch eine Superblock-Zeile Filter und die
    Ränder. **Schätzung:** unter 1 ms früher frei, einmal je GOP (M11).
- Außerhalb dieses Blatts, aber der größte Hebel: M4.2 im Player (Bild einmal zeichnen und sofort zurückgeben), 1–2
  Puffer mehr (`baustein/TEE-VANCED-M4.2-M4.8.md`, Abschnitt 3).

## Maßnahmen

Gerankt nach der Wirkung auf den Engpass im Player (Bildpuffer und Vorlauf), dann nach der Rechenzeit. „ms je Frame“
ist SPE-Rechenzeit je Frame, beide Hälften zusammen (Emulator, 3,2 GHz). Auf der Konsole kamen bei 2.3.1–2.3.4 etwa
60–100 % des Modells an; die Bereiche unten sind Modellwerte, **Schätzungen sind markiert**. Lokaler Speicher: die
Testfassung hat 4.480 Byte frei, Schwelle 2.048 (`results/fps-umsetzung/leaf-2.3.4/BERICHT.md`, Abschnitt 4);
Produktivfassung 55.456. „Nur Produktivfassung“ heißt: hinter `#if TVP9_PIX_PRODUCTION`, die Testfassung behält den
alten Weg (so schon `-Os` in 2.3.4); geprüft wird der neue Weg dann vom Modul-Test, nicht vom Selbsttest.

| Nr. | Maßnahme (bitgenau) | Wald 4K: ms je Frame | London 4K: ms je Frame | Wirkung im Player | Aufwand | Risiko | Lokaler Speicher |
|---|---|---|---|---|---|---|---|
| M1 | Schmale Bildränder: 16 waagrecht / 8 senkrecht statt 80/48, Randbreite als Job-Feld; nur mit `vp9-rsx=off` | Rechnung ±0 ms (Pass 3 heute 0,36 ms, wird kleiner; höchstens etwa 10 Randfenster je Frame über `plan_slow`: < 0,1 ms) | ±0 ms (höchstens etwa 23 Randfenster, < 0,1 ms) | 9 statt 8 Puffer für 110 statt 108 MiB (ohne Ränder: 108 MiB): ein Bild = 33 ms mehr Vorlauf; die 2 MiB etwa aus dem Entropie-Pool, der zwischen 2 × 8 und 2 × 12 MB kaum wirkt (Abschnitt Speicher) | mittel: `win_setup`, Pass 3, Job-Prüfung, `fb_size`, Mac-Modell | mittel: seltene Randfenster über den vorhandenen exakten Weg; RSX-Weg ausgenommen | +100–200 B (**Schätzung**), Testfassung bleibt über 2.048 |
| M2 | Ein Frame auf 4 Teile (je 2 Kachelspalten), wenn SPEs frei sind, Schnitte nach Kostenmodell; Kopplung als Kette (Mitte: beide Rollen) | Latenz Inter 32,9 → 17,7 ms, Alt-Ref 64,1 → 32,6 ms, Schlüsselbild 75,3 → 39,3 ms; Nahtwarten 5,6 → 9,0 ms je Frame (Modell). Immer 4 Teile: −4 ms je Frame, weil das Referenz-Warten (8,8 ms) fast wegfällt (**Schätzung**) | Latenz 34,2 → 19,0 ms, Alt-Ref 43,4 → 26,3 ms; Nahtwarten 6,6 → 13,3 ms. Immer 4 Teile: +5 ms je Frame (**Schätzung**), also nur adaptiv | jedes Bild etwa 15 ms früher fertig, das Bild nach dem Alt-Ref 17–32 ms | hoch: `pass2_row`/`rows_final`, zweiter Partner im Job (neues Feld am Ende), Verteilung in `tee_vp9.c` | mittel: Verklemmung bei Fehlern im Protokoll, RPCS3-Übersetzerfehler wie in 3.95; die Filterreihenfolge bleibt die von libvpx | +0,5–1 KB (**Schätzung**), Testfassung bleibt über 2.048 |
| M3 | `ipred` ohne Fehlsprünge: Verteilung über eine Tabelle mit Hinweis statt `switch`, feste Schleifen je Größe | Inter −0,2 ms, Alt-Ref −4 ms, Schlüsselbild −8 ms; Mittel −0,6 ms (**Schätzung**: 50–60 % weniger `ipred`-Zeit) | Inter −1,6 bis −2,0 ms (70 % der `ipred`-Zeit sind Sprungstrafen: 2,31 von 3,29 ms), Alt-Ref −5 bis −6 ms (5,66 von 9,86 ms); Mittel −2,0 ms | Alt-Ref und Schlüsselbild schneller, also das kritische Bild je GOP | klein–mittel: `simd_ipred.h` | klein: Selbsttest `ipred` 4.000 Fälle, Modul-Test | Tabelle +100–300 B; feste Schleifen nur Produktivfassung (**Schätzung**) |
| M4 | Intra-Schleife in `do_block` wie `tx_resid_nz`: eob, Anzahl und Koeffizienten direkt aus dem Ring, zwei je Durchgang, Kanten ohne Sprünge | Verwaltung heute: Inter 0,1–1,0 ms, Alt-Ref 21,0 ms, Schlüsselbild 54,7 ms; bei −30 %: Mittel −0,8 ms je Frame, Alt-Ref −6,3 ms (**Schätzung**) | Verwaltung Inter 2,5–5,6 ms, Alt-Ref 18,8 ms; Mittel −1,6 ms, Alt-Ref −5,6 ms (**Schätzung**) | Alt-Ref/Schlüsselbild 3–8 ms früher (je Hälfte) | mittel–hoch: Intra-Reihenfolge je Transformblock bleibt | mittel: Mac-Modell (G2), Emulator-Protokoll, Konsole | +1–2 KB, nur Produktivfassung (**Schätzung**) |
| M5 | `mc_pred`: Verteilung ohne Fehlsprünge (je Fall ein Einstieg mit Hinweis, Kerne direkt statt über Zeiger) | −0,6 bis −1,0 ms (`mc_pred` 3,15 ms, davon 0,90 ms Sprungstrafen; **Schätzung**: die meisten Strafen und etwas Verwaltung) | −0,3 bis −0,5 ms (1,47 ms, davon 0,47) | alle Frames, Latenz −0,5 ms je Hälfte | mittel: `simd_mc.h` | klein: Selbsttest `conv` 1.440 Fälle, Modul-Test | ±300 B (**Schätzung**) |
| M6 | `rows_final`/`pass2_row` ohne Fehlsprünge (Fensterkopien, Listen, Zurückschreiben) | −0,7 bis −1,0 ms (3,01 ms je Frame fest, davon 1,04 ms Sprungstrafen) | −0,7 bis −1,0 ms (gleich, fest je Superblock) | jedes Frame gleich, auch Overlay | mittel | klein–mittel: DMA-Reihenfolge des Filters bleibt | ±300 B (**Schätzung**) |
| M7 | Naht nach Kostenmodell: je Kachelspalte 58.800 Takte × Superblöcke + 118 × Record-Bytes statt nur Bytes (`rows_order`) | −1,2 ms SPE-Zeit (Nahtwarten 5,58 → 4,42 ms), Latenz −0,7 ms (Modell, 2 von 5 Proben besser) | 0 ms (die Bytes-Naht ist dort schon die beste) | Latenz −0,7 ms beim Wald | klein: eine Zeile Gewichtung in `tee_vp9.c` | klein: nur Planung, jede Naht ist bitgenau | 0 B (PPU) |
| M8 | Transponieren für senkrechte Kanten nur für 16×16-Blöcke, die eine Kante liest | −0,6 ms (4,40 ms Transponieren; 20,2 % der Luma- und 9,1 % der Chroma-Blöcke liest keine Kante; abzüglich etwa 0,1 ms für die Maske) | −0,7 ms (19,4 % / 14,5 %) | jedes Frame, beim Overlay mehr | klein–mittel: `simd_lpf.h` | klein: ungelesene Blöcke bleiben, wie sie sind | +300–500 B im schnellen Zweig, nur Produktivfassung (**Schätzung**) |
| M9 | Referenzfenster je Superblock zusammenlegen (M3.8 aus dem fps-Plan) | −2 bis −3,5 ms (**Schätzung**: 25–39 % weniger der 0,90 Mio. Fenster-Elemente zu 7,9 ns, dazu weniger Planung; nicht emuliert) | −0,5 bis −1 ms (**Schätzung**) | alle Frames | hoch: Planung und Arena | mittel | +1–2 KB und Arena-Platz (**Schätzung**), knapp in der Testfassung |
| M10 | Transformationen: `itx_dc` zwei Zeilen je Durchgang, Teilkerne `idct32_16` und ADST 16×16 (offene Punkte aus 2.3.4) | −0,3 ms (`itx_dc` 0,79 ms, 34 % Sprungstrafen) | −0,6 bis −0,9 ms (`itx_dc` 1,69 ms; Teilkerne etwa −0,3 ms nach 2.3.4) | klein; Alt-Ref etwas mehr | klein (`itx_dc`), mittel (Teilkerne) | klein: Kerntest wie 2.3.4 | `itx_dc` +100 B; Teilkerne +3,8 KB nur Produktivfassung (Testfassung fiele sonst unter 2.048) |
| M11 | Referenzpuffer schon nach Pass 1 des lesenden Frames freigeben (SPU meldet „Pass 1 fertig“) | 0 ms Rechnung | 0 ms Rechnung | ein Puffer unter 1 ms früher frei, einmal je GOP (**Schätzung**) | klein–mittel | klein | +50 B (**Schätzung**) |

Belege: Sprungstrafen je Funktion `w/out/penalties.txt` (Aufträge Wald 65, London 43, `w/emu/fullemu2.py`);
Verwaltung der Intra-Schleife `w/out/txloop.txt`; Nähte `w/out/seamfit.txt`; Teile `w/out/partsall.txt`;
Transponieren `w/out/lfc-forest4k.txt`, `w/out/lfc-london4k.txt` (Mac-Zählung aller Frames: Luma 7.548.000 Blöcke, davon
6.024.394 gelesen, Chroma 2.264.400 / 2.058.552; London 7.507.200 / 6.049.257 und 2.252.160 / 1.925.155); Ränder
`w/out/brd-*.txt`, `w/out/fbsize.txt`.

- **Zusammen** bringen die Rechen-Maßnahmen M3–M10 nach diesen Zahlen etwa 7–9 ms je Frame beim Wald und 6,5–8 ms bei
  London (**Schätzung**, nicht einfach addierbar). Das wären 9–12 % der Arbeit je Frame.
- **Weitere Sprungstrafen ohne Prototyp:** `pass1` 2,6–2,9 ms je Inter-Frame (Kopf von `do_block`, Koeffizienten;
  offene Punkte aus 2.3.3) und `lf_do_runs` 1,4–1,6 ms (`w/out/penalties.txt:3`, `:26`, `:2`, `:25`). Die Reihenfolge
  der Filterläufe ist bitkritisch; dort habe ich nichts beziffert.
- **Für das Tempo in der Test-App** wäre die Reihenfolge eine andere: M9 und M2 (nur Wald), dann M3/M4 (London), M5,
  M6, M7, M8.
- **Nicht empfohlen:**
  - `PIXJ_HALF_LAZY` oder `PIXJ_LF_LAG2` bei 4K: bei 1440p ohne Gewinn (3.34/3.35). Mehr Spielraum bräuchte einen
    größeren Superblock-Ring (je 4 Zeilen gut 2 MB je Task, gegen K3).
  - `itx_run` in klein/groß teilen: 5 Takte je 4×4/8×8, etwa 0,015 ms je Wald-Frame (2.3.4).

## Speicher

### Was ein 4K-Bildpuffer kostet

- **Aufbau** (`fb_size`, `ps3/source/tee_vp9.c:366`): jede Ebene auf 64 (Luma) bzw. 32 (Chroma) Zeilen und Spalten
  ausgerichtet, dazu 80 bzw. 48 Randpixel auf jeder Seite, auf 128 Byte gerundet.
  - Luma 4000 × 2336 = 9.344.000 Byte, U und V je 2016 × 1184 = 2.386.944 Byte, zusammen **14.117.888 Byte =
    13,46 MiB** (`w/out/fbsize.txt:2`; Log: „7 buffers of 13.46 MB“, Strides 4000 / 2016,
    `results/ps3-161-vp9-20261126-160722.log:337-338`).
  - Davon sind 11,87 MiB das sichtbare Bild (`w/out/fbsize.txt:1`), 1,51 MiB Ränder und 0,09 MiB die 16
    Ausrichtungszeilen (2176 statt 2160): zusammen 1,60 MiB, 11,9 %.
- **Im Player** (8 Bilder, 4 Tasks, 10 MB Eingabe): Bilder 113.246.208 Byte (108 MiB) von 159,96 MB
  (`results/ps3-161-vp9-20261126-175120.log:52`).

### Ließe er sich bitgenau verkleinern?

- **Ja, über die Ränder.** Sie sind nur dafür da, dass Referenzfenster außerhalb des Bildes ohne Sonderweg gelesen
  werden. Ein Fenster jenseits des gefüllten Randes geht heute schon zeilenweise mit geklemmten Koordinaten durch
  `plan_slow` (`ps3/spu_pixel/source/main.c:1417`, libvpx' build_mc_border). Das ist für jede Randbreite exakt.
- **Wie viele Fenster dann den langsamen Weg brauchen** (Mac-Modell, alle Frames, `w/out/brd-forest4k.txt`,
  `w/out/brd-london4k.txt`; Fenster, die mehr als B Pixel über die ausgerichtete Bildgröße hinausreichen):

| Rand Luma / Chroma | Wald: Fenster je Frame | London: Fenster je Frame | Puffer | 9 Puffer |
|---|---:|---:|---:|---:|
| 80 / 48 (heute) | 0 | 0 | 13,46 MiB | 122 MiB (8: 108 MiB) |
| 32 / 16 | 0,3 | 2,2 | 12,51 MiB | 113 MiB |
| 16 / 16 | 1,1 | 5,0 | 12,32 MiB | 111 MiB |
| 16 waagrecht, 8 senkrecht (beide Ebenen) | ≤ 10,2 | ≤ 23,0 | 12,20 MiB | 110 MiB |
| 0 / 0 | 436 | 156 | 11,95 MiB | 108 MiB |

  (Fenster je Frame = Summe über den Clip / Frames: Wald 185, London 207. „32 / 16“ aus den Zählungen mit Luma 32 und
  Chroma 16; „16 waagrecht, 8 senkrecht“ aus der Zählung mit 8 in beiden Richtungen, also eine obere Grenze.
  Puffergrößen `w/out/fbsize.txt:2-7`; „16 waagrecht, 8 senkrecht“ mit derselben Formel gerechnet:
  3872 × 2192 + 2 × 1952 × 1104 = 12.797.440 Byte.)
- **Waagrecht** muss der Rand ein Vielfaches von 16 bleiben, damit das erste sichtbare Pixel 16-Byte-ausgerichtet ist
  (`ps3/source/vp9_pix_job.h:3-7`); senkrecht ist jede Breite möglich.
- **Folgerung:** Mit 16/8 statt 80/48 passen **9 Puffer in 110 MiB**, heute brauchen 8 schon 108 MiB. Ohne Ränder
  passen 9 genau in die 108 MiB, dann aber mit 156–436 langsamen Fenstern je Frame. **Schätzung** für den heutigen
  `plan_slow` (eine DMA-Wartezeit je Zeile, Bytes einzeln kopiert): 5.000–35.000 Takte je Fenster, also 1–3 ms je Frame.
  Bei 16/8 sind es höchstens 10–23 Fenster je Frame, unter 0,1 ms.
- **Pass 3** (Ränder füllen) kostet heute 0,36 ms je Frame (Emulator, `ticks_pass3`, `w/out/txloop.txt`). Mit
  schmalen Rändern wird er kleiner.
- **Grenzen:**
  - Der RSX-Weg (`vp9-rsx=on`) liest die Referenzen als Texturen mitsamt Rand. Schmale Ränder also nur mit
    `vp9-rsx=off` (seit 0.4.1 empfohlen) oder mit eigener Behandlung des Randes auf der RSX.
  - Die Randbreiten sind heute Konstanten im SPU-Programm (`main.c:1388`, Pass 3, Job-Prüfung `main.c:3714`). Sie
    müssten Job-Felder werden, neu am Ende von `pix_job`.

### Was die Record-Pools im Tempo kosten

Test-App 3.96, SPEs allein, Bilder/s (`results/ps3-161-vp9-20261126-160722.log`, Zeilen in Klammern; die letzte Zahl
der Zeile: Frames, die auf Platz in einem Pool gewartet haben, Entropie + Tasks):

| Pools (Entropie + Tasks) | Wald | London | Feuerwerk |
|---|---:|---:|---:|
| 4 Tasks, 7 Bilder: 2 × 10 + 16,5 MB (Vorgabe) | 38,1 (:399; 146+3) | 49,9 (:801) | 17,9 (:671; 73+23) |
| 3/6: 2 × 15 + 27 MB (wie 0.3.0) | 38,5 (:413; 0+0) | 50,1 (:815) | 18,0 (:685; 0+0) |
| 3/6: 2 × 12 + 17 MB | 38,5 (:434) | 50,1 (:836) | 17,9 (:706) |
| 3/6: 2 × 10 + 17 MB | 38,5 (:427) | 50,0 (:829) | 17,9 (:699; 77+3) |
| 3/6: 2 × 10 + 14 MB (Vorgabe für 3 Tasks) | 38,1 (:406) | 50,1 (:808) | 16,8 (:678; 68+29) |
| 3/6: 2 × 8 + 14 MB | 38,1 (:420) | 50,1 (:822) | 16,5 (:692) |
| 3/6: 2 × 6 + 12 MB (klein) | 38,0 (:441; 181+14) | 49,5 (:843) | 14,2 (:713; 80+33) |

- **Der Task-Pool entscheidet:** Beim Feuerwerk (52 Mbit/s) kosten 14 MB für 3 Tasks −6,7 % gegen 27 MB, 17 MB sind so
  schnell wie 27 MB. Der Entropie-Pool wirkt kaum: 2 × 10 statt 2 × 12 MB kostet nichts (77 Frames warteten auf ihn,
  Tempo 17,9 wie mit 2 × 12 MB), 2 × 8 statt 2 × 10 MB beim Feuerwerk −1,8 % (16,5 gegen 16,8).
- **Kleine Pools** (2 × 6 + 12 MB) kosten Wald und London etwa 1 %, das Feuerwerk −21 % (14,2 gegen 18,0).
- **Für einen 9. Puffer** (Blatt 3.2) heißt das: beim Entropie-Pool sparen, den Task-Pool bei 4 Tasks nicht unter etwa
  17 MB.

## Werkzeuge und Belege

Alles in `results/feinschliff/leaf-3.1/w/`, Python mit `python3 -I` (der Emulator mit `-I -B`, damit kein Cache außerhalb
geschrieben wird).

- **Mac-Modell mit Auftrags-Abzug:** `dump/mk.sh`, `dump/patch_dump2.py` (wie 2.3.3, dazu die drei Referenzpuffer je
  Auftrag und `jobs.txt`), `dump/patch_hdr.py` (Kopfdaten je Frame: `jobs/hdr-*.txt`). Die Abzüge `jobs/*/job*.mem`
  (je 42 MB) sind nach den Läufen gelöscht; `sh dump/mk.sh` und `JOBDUMP_DIR=… JOBDUMP_LIST=21,23,… dump/spu_pixel_sim_dump
  <clip>.ivf <clip>.framemd5` erzeugen sie neu (Auftrag und Abzug müssen aus demselben Lauf stammen: die Adressen sind
  die des Mac-Prozesses).
- **Probe des Emulators:** `check/` mit `DUMP=… DUMPN=23` (Bild des Mac-Modells) und `emu/fullemu.py … OUT.i420`;
  Ergebnis `out/check-emu.txt`.
- **Emulator:** `emu/spusim.py` und `emu/p1emu.py` (Kopien aus 2.3.1/2.3.3, in `spusim.py` neu: `sumb`, `cntb`),
  `emu/fullemu.py` (ganzer Auftrag, Hauptspeicher, Spur je Superblock), `emu/fullemu2.py` (dazu Sprungstrafen und
  Wartezyklen je Adresse). Läufe: `runs/*.json`, `runs/*.txt`, `runs2/*.json`.
- **Auswertung:** `anal.py` (`out/anal.txt`, `out/anal-inter.txt`), `combine.py` (`out/combine.txt`), `txloop.py`
  (`out/txloop.txt`), `penal.py` (`out/penalties.txt`), `halves.py`, `parts.py`, `partsall.py` (`out/partsall.txt`),
  `seamfit.py` (`out/seamfit.txt`), `gop.py` (`out/gop.txt`), `pick.py`, `fbsize.py` (`out/fbsize.txt`).
- **Konsolen-Logs:** `waits.py` (`out/waits-3.96.txt`, `out/waits-3.97-vanced.txt`), `paced.py` (`out/paced-3.97.txt`).
- **Mac-Zählungen:** `lfcount/patch_lfc.py` (Transponieren, `out/lfc-*.txt`), `lfcount/patch_brd.py` (Randfenster,
  `out/brd-*.txt`); beide Läufe bitgenau (169 bzw. 191 Bilder gleich ffmpeg).
- **Grenzen der Belege:**
  - Der Emulator kennt weder DMA-Zeit noch Befehlsholen; was die Konsole mehr braucht, steht oben (10,25 / 6,20 ms).
  - Die Stichprobe hat 5 bzw. 6 Inter-Frames und je ein Alt-Ref, Overlay und Schlüsselbild.
  - Das Hälften-Modell kennt keine DMA und kein Referenz-Warten.
  - Für M2, M4, M6 und M9 gibt es keinen Prototyp; ihre Zahlen sind Modell- oder Schätzwerte.
