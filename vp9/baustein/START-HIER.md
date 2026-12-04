# TEE VP9-Baustein 0.4.12 – Stand 02.12.2026

Das ist der VP9-Decoder als Baustein für TEE Vanced. **0.4.12 ist 0.4.11 mit einem schnelleren Entropy-Programm für hohe
Bitraten.** Auf der Konsole braucht die Entropy-Stufe 6–13 % weniger Zeit je Frame (EFAST, 2 Entropy-SPEs): Elden
1440p60 10,94 → 10,21 ms (−6,7 %), Feuerwerk 4K 38,72 → 36,30 ms (−6,3 %), Konfetti −12,9 %. Die Records sind
byte-gleich mit 0.4.11, jedes Bild ist bitgenau zu ffmpeg. Wie in 0.4.11 sind:

- Schnittstelle, `tvp9_config`, `tvp9_stats` und Logzeilen;
- Speicher, SPE-Zahl, die Verteilung der Aufträge und die Grenzen für 4K-Schlüsselbilder;
- `tee_vp9.c` und das Pixel-Programm.

Geändert sind nur das Entropy-Programm in `tv9_spu_images.c` und die Versionsnummer in `tee_vp9.h`. Das Pixel-Programm
darin lädt byte-gleich; nur seine Debugger-Notiz, die nicht geladen wird, ist 32 Byte kürzer. Bezug über das Repo: Tag
`vp9-0.4.12`, siehe `TEE-VANCED-0.4.12.md`. **Wann TEE Vanced umstellt, entscheidet TEE Vanced; bis dahin bleibt es bei
0.4.11.**

## Neu in 0.4.12 in Kürze

- **Anlass:** TEE: „versuch videos bei 60 /30 fps mit mehr mbits zu unterstützen“. Elden 1440p60 (38,5 Mbit/s) und das
  Feuerwerk 4K30 (etwa 52 Mbit/s) hängen an der Entropy-Stufe.
- **Was** (nur das Entropy-Programm, ohne Assembler von Hand): Superblöcke ohne Rekursion, das Bitfenster aus zwei
  Quadwords nachgeladen, keine Zeitmessung je Block, Kontexte ohne Sprünge, Fensterkopien in Quadwords, der zählende
  Token-Leser als eigene Funktion, der Kopf des Block-Records ohne Verzweigungen, der Platz des Blocks in drei
  Quadwords. Lokaler Speicher 13.584 Byte frei (0.4.11: 11.344).
- **Tempo** (Konsole, Originaltakt 500/650, EFAST = die Entropy-Stufe allein, ms je Frame auf 2 SPEs, 0.4.11 → 0.4.12):
  Konfetti −12,9 %, Costa Rica 1440p −9,6 %, Costa Rica 4K60 −9,1 %, Wald 4K −8,6 %, Blizzard −7,9 %, London 4K −7,8 %,
  Elden −6,7 %, Feuerwerk −6,3 %. Im SPU-Emulator waren es 4,1–9,9 % Takte; auf der Konsole kam mehr an.
- **Bilder/s im Modul-Test der Konsole** (gegen 0.4.11, direkt nacheinander, jedes Bild der acht Zielclips bitgenau):
  Elden 81,3 → 86,6 (+6,5 %), Feuerwerk 4K 20,5 → 21,4 (+4,4 %), Wald 4K +2,5 %, London 4K +0,9 %, Costa Rica 4K60
  +0,5 %, die 1440p-Clips an der Pixel-Stufe +0,1 bis +0,4 %; kein Clip und kein Setup langsamer
  (`TEE-VANCED-0.4.12.md`, „Messwerte“).
- **Geprüft:**
  - Mac-Modell: die Records auf allen acht Clips mit 1 und 2 SPEs; das Pixel-Modell mit dem geänderten gemeinsamen
    Parser auf den acht Zielclips mit und ohne RSX.
  - SPU-Emulator: jedes Frame der acht Clips, Records gleich dem Mac-Parser.
  - RPCS3: sieben Ströme.
  - Konsole: EFAST, alle Records der acht Clips gleich.
  - Nicht gefahren: der Modul-Test mit Bildern auf der Konsole und 0.4.12 mit RSX.

---

# (frühere Fassung) TEE VP9-Baustein 0.4.11 – Stand 28.11.2026

Das ist der VP9-Decoder als Baustein für TEE Vanced. **0.4.11 ist 0.4.10 mit einer schnelleren Pixel-SPU für 4K60.** Der
Loop-Filter (filter4, flat-Tests, Läufe der Größe 16) und die MC-Schleife `mc_h16` rechnen billiger. Auf der Konsole:
Costa Rica 4K60 +1,5 %, London 4K +1,1 %, 1440p +0,9 bis +1,3 %, nichts langsamer. Costa Rica 4K60 im Takt mit 8/5 jetzt
praktisch in Echtzeit (am Ende 22 ms hinten). Jedes Bild ist bitgenau zu ffmpeg. Wie in 0.4.10 sind:

- Schnittstelle, `tvp9_config`, `tvp9_stats` und Logzeilen;
- Speicher (bei jedem `tvp9_open` auf das Byte), SPE-Zahl und die Verteilung der Aufträge;
- `tee_vp9.c` und das Entropy-Programm.

Geändert sind nur das Pixel-Programm in `tv9_spu_images.c` und die Versionsnummer in `tee_vp9.h`. Bezug über das Repo:
Tag `vp9-0.4.11`, siehe `TEE-VANCED-0.4.11.md`.

## Neu in 0.4.11 in Kürze

- **Anlass:** TEE: „können wir nicht sogar mittlerweile TEE Vanced auf 4k 60 fps mal ausprobieren?“ Der Versuch im Player
  mit 0.4.10 (TEE Vanced Test 25) fehlte knapp: 58,5 von 59,94 Bildern/s, gebremst von der Pixel-Stufe.
- **Was:** filter4 in Halbwörtern über Shuffles und mit einer Begrenzung weniger (gegen libvpx über alle
  Pixelkombinationen geprüft), ein Vergleich für die flat-Tests, Läufe der Größe 16 als erwarteter Zweig, eine schlankere
  `mc_h16`-Schleife. Lokaler Speicher 1.776 Byte frei.
- **Tempo** (Modul-Test, SPEs allein, Voreinstellungen, Bilder/s gegen 0.4.10): Costa Rica 4K60 58,3 → 59,2 (+1,5 %),
  Konfetti +1,3 %, London 4K +1,1 %, Blizzard +1,0 %, Costa Rica +0,9 %, Wald 4K +0,6 %, Elden und Feuerwerk ±0
  (Entropy-gebunden). Große Frames +0,6 bis +0,9 %. Im SPU-Emulator waren es 2,3–3,1 % Takte; auf der Konsole kommt etwa
  die Hälfte an.
- **4K60 im Takt** (Costa Rica, 8 Bilder, 5 Tasks): 59,9 gezeigt/s, höchstens 109 ms zu spät, am Ende 22 ms hinten (0.4.10:
  59,8 / 135 / 65 ms).
- **Geprüft:**
  - Mac-Modell: acht Zielclips mit und ohne RSX, 23 Sonderfälle, die Testfassung.
  - SPU-Emulator: Bild und Ausgaben gleich 0.4.10.
  - RPCS3: sieben Ströme.
  - Konsole: die acht Zielclips mit allen Setups, Costa Rica 4K60 im Takt, die Ströme mit großen Frames, je SPEs allein.
  - Mit RSX wurde 0.4.11 auf der Konsole nicht gefahren.

## 4K-Schlüsselbilder bis 1,9 MB (28.11.2026, der Baustein bleibt 0.4.11)

- **Entscheidung:** TEE hat die Grenze von TEE Vanced für 4K-Schlüsselbilder von 1.536.000 auf 1.945.600 Byte angehoben
  (1,9 × 1.024.000). Das gilt für die Setups mit 4 oder 5 Tasks und den Pools des Decoders. Ein größeres Schlüsselbild
  schaltet weiter nahtlos auf 1440p. Am Baustein ändert sich keine Datei.
- **Die Grenzen:**
  - 4 Tasks (8/4/10, 7/4/10) und 5 Tasks (8/5/6, 8/5/10): 1.945.600 Byte.
  - 3 Tasks (6/3/6): 1.536.000 Byte, denn der Task-Pool hat dort nur 14 MB.
  - Pools der App (2 × 6 + 12 MB): etwa 0,9 MB wie bisher.
- **Worauf die Grenze beruht:** auf Messwerten, nicht auf dem schlimmsten Fall der sicheren Größen von 0.4.6.
  - Die Schlüsselbilder ab 1,35 MB haben 7,19–7,76 Byte Records je Byte. Am meisten hat das 2,02-MB-Schlüsselbild von
    Blackmagic (15.658.608 Byte im Task-Pool).
  - Mit 4 Tasks passen an der Grenze 8,89 Byte je Byte in den Task-Pool. Das sind 15 % Reserve.
  - Die beiden Entropy-SPEs teilen ein großes Schlüsselbild nach seinen 8 Kachelspalten. Keine SPE bekommt mehr als etwa
    59 %, damit passen in jeden Entropy-Pool 9,1 Byte je Byte.
- **Konsole** (Test-App 4.26 = 0.4.11, Originaltakt, SPEs allein, im Takt des Videos):
  - `bmpc4k24` mit 4 Tasks / 7 Bildern: 415 von 415 gezeigt, bitgenau, höchstens 138 ms zu spät (3 Bilder über 100 ms,
    am 2,02-MB-Schlüsselbild).
  - Mit 8 Bildern (Test-App 4.27): höchstens 97 ms zu spät mit 4 Tasks und 92 ms mit 5 Tasks, keins über 100 ms. Das
    sind die 4K-Setups von TEE Vanced.
  - Mit 3 Tasks / 6 Bildern stoppt er an diesem Schlüsselbild, weil seine Records nicht in den Task-Pool von 14 MB passen.
    Deshalb bleibt die Grenze bei 3 Tasks 1.536.000 Byte.
  - `bmpcstop4k`: bitgenau, höchstens 84 ms zu spät mit 4/7 und 44 ms mit 8 Bildern.
  - `keybig4k` (eigene Neukodierung, 1,69 MB): bitgenau.
- **Offen:** Kein echtes YouTube-Schlüsselbild der Prüfströme liegt zwischen 1,536 und 1,9456 MB. TEE Vanced prüft das
  neue Fenster im Player mit anderen Videos (Test 31).

---

# (frühere Fassung) TEE VP9-Baustein 0.4.10 – Stand 28.11.2026

Das ist der VP9-Decoder als Baustein für TEE Vanced. **0.4.10 ist 0.4.9 mit einem noch schnelleren Entropy-Programm**
(dritte Entropy-Runde). Es hilft vor allem den Clips, die an der Entropy-Stufe hängen: Elden 1440p60 +3,7 %, Wald 4K
+2,6 %, Feuerwerk 4K +2,0 % Bilder/s gegen 0.4.9. Alle Zahlen sind auf der Konsole im Originaltakt gemessen, jedes Bild
ist bitgenau zu ffmpeg. Wie in 0.4.9 sind:

- Schnittstelle, `tvp9_config`, `tvp9_stats` und Logzeilen;
- Speicher (bei jedem `tvp9_open` auf das Byte), SPE-Zahl und die Verteilung der Aufträge;
- `tee_vp9.c` und das Pixel-Programm.

Geändert sind nur das Entropy-Programm in `tv9_spu_images.c` und die Versionsnummer in `tee_vp9.h` (`"0.4.10"`, als Text
vor `"0.4.9"` sortiert). Bezug über das Repo: Tag `vp9-0.4.10`, siehe `TEE-VANCED-0.4.10.md`.

## Neu in 0.4.10 in Kürze

- **Was:**
  - `find_mv_refs` hält die Kandidaten in Registern und lädt die Kachel-Felder nicht mehr nach jedem Nachbarn; Runden
    und Begrenzen der Vektoren gehen ohne Sprung.
  - Inter-Modus-Kontext und Kontext der Transformgröße sind ohne Sprünge.
  - Die Partitions-Tabelle wird einmal je Kachel gewählt.
  - Der Token-Cache wird ohne Sprung geleert.
  - Lokaler Speicher 11.344 Byte frei.
- **Tempo** (Modul-Test, SPEs allein, Voreinstellungen, Bilder/s gegen 0.4.9): Elden 78,3 → 81,2 (+3,7 %), Wald 4K
  50,7 → 52,0 (+2,6 %), Feuerwerk 4K 20,0 → 20,4 (+2,0 %), London 4K +1,4 %, die anderen +0,2 bis +0,3 %. Entropy je
  Frame −2,8 bis −7,6 %.
  - Große Frames: Blackmagic-Stopp 71,2 → 71,5, Wald ab 1:00 45,7 → 46,3, Norwegen 45,3 → 46,2, inter1440 20,2 → 21,2.
  - Gegen 0.4.7 (27.11.): Elden +9,9 %, Wald 4K +12,6 %, Costa Rica 4K +13,9 %, Blizzard +20,2 %.
- **Nebenbei gemessen:** Die PPU als dritter Entropy-Arbeiter lohnt sich nicht. Sie ist 1,9-mal so langsam wie eine SPE,
  neben einem beschäftigten zweiten Thread 3,8-mal; siehe `TEE-VANCED-0.4.10.md`.
- **Geprüft:**
  - Mac-Modell: Entropy auf allen Clips mit 1 und 2 SPEs, Selbsttest; Pixel mit dem geänderten Parser auf acht
    Zielclips mit und ohne RSX, 23 Sonderfälle; die neuen Vektor-Hilfen im SPU-Emulator.
  - RPCS3: sieben Ströme.
  - Konsole: die acht Zielclips mit allen Setups und die Ströme mit großen Frames, je SPEs allein.
  - Mit RSX wurde 0.4.10 auf der Konsole nicht gefahren.

---

# (frühere Fassung) TEE VP9-Baustein 0.4.9 – Stand 28.11.2026

Das ist der VP9-Decoder als Baustein für TEE Vanced. **0.4.9 ist 0.4.8 mit einem schnelleren Entropy-Programm.** Es
hilft vor allem den Clips, die an der Entropy-Stufe hängen: Elden 1440p60 +2,1 %, Feuerwerk 4K +2,6 % Bilder/s. Alle
Zahlen sind auf der Konsole im Originaltakt gemessen, jedes Bild ist bitgenau zu ffmpeg. Wie in 0.4.8 sind:

- Schnittstelle, `tvp9_config`, `tvp9_stats` und Logzeilen;
- Speicher (bei jedem `tvp9_open` auf das Byte), SPE-Zahl und die Verteilung der Aufträge;
- `tee_vp9.c` und das Pixel-Programm.

Geändert sind nur das Entropy-Programm in `tv9_spu_images.c` und die Versionsnummer in `tee_vp9.h`. Bezug über das Repo:
Tag `vp9-0.4.9`, siehe `TEE-VANCED-0.4.9.md`.

## Neu in 0.4.9 in Kürze

- **Anlass:** Elden und das Feuerwerk hängen an der Entropy-Stufe (Befund der Potenzial-Runde zu 0.4.8). Ein Agent hat die
  Maßnahmen 2 und 3 zum Teil umgesetzt.
- **Was:** Der häufige Ausgang einer Entscheidung des arithmetischen Decoders ist jetzt der Durchfall, nicht der
  genommene Sprung (18 Takte). Das gilt im Token-Baum über ONE, in den Bewegungsvektor-Bäumen und beim Intra-Modus
  DC_PRED, der ohne Funktionsaufruf auskommt. Dazu kommt eine bessere Planung der Koeffizientenschleife, alles in C.
- **Tempo** (Modul-Test, SPEs allein, Voreinstellungen, Bilder/s gegen 0.4.8): Elden 76,7 → 78,3 (+2,1 %), Feuerwerk 4K
  19,5 → 20,0 (+2,6 %), London 4K +1,3 %, Wald 4K +1,0 %, die anderen ±0 bis +0,3 %. Entropy je Frame −0,9 bis −3,2 %.
  - Große Frames: Blackmagic-Stopp 70,8 → 71,2, Wald ab 1:00 45,4 → 45,7, Norwegen 45,1 → 45,3, inter1440
    19,9 → 20,2.
- **Verworfen:** die Teilung in Hälften, sobald zwei Pixel-SPEs frei sind (4.21): Feuerwerk +2,5 %, aber Wald −4,9 %,
  London −2,8 %.
- **Geprüft:**
  - Mac-Modell: Entropy auf allen Clips mit 1 und 2 SPEs, Selbsttest; Pixel mit dem geänderten Parser auf acht
    Zielclips mit und ohne RSX, 23 Sonderfälle.
  - RPCS3: sieben Ströme.
  - Konsole: die acht Zielclips mit allen Setups und die Ströme mit großen Frames, je SPEs allein.
  - Mit RSX wurde 0.4.9 auf der Konsole nicht gefahren.

---

# (frühere Fassung) TEE VP9-Baustein 0.4.8 – Stand 28.11.2026

Das ist der VP9-Decoder als Baustein für TEE Vanced. **0.4.8 kommt aus der Agentenrunde der Nacht zum 28.11.**, alles
ohne RSX:

- Die Pixel-SPU rechnet 10–13 % weniger Takte.
- Die Entropy-SPU braucht 1,4–6,7 % weniger Zeit je Frame (Elden −3,4 %, Feuerwerk 4K −6,7 %).
- Die PPU gibt gezeigte Inter-Frames als ganzen Auftrag an eine Pixel-SPE, wenn mindestens 4 Tasks da sind.

Alle Zahlen sind auf der Konsole im Originaltakt gemessen, jedes Bild ist bitgenau zu ffmpeg. Wie in 0.4.7 sind:

- Schnittstelle, `tvp9_config`, `tvp9_stats` und Logzeilen;
- Speicher (bei jedem `tvp9_open` auf das Byte) und SPE-Zahl.

Geändert sind beide Programme in `tv9_spu_images.c`, `tee_vp9.c` und die Versionsnummer in `tee_vp9.h`. Bezug über das
Repo: Tag `vp9-0.4.8`, siehe `TEE-VANCED-0.4.8.md`.

## Neu in 0.4.8 in Kürze

- **Anlass:** TEE: „schaut mal mit agenten ob dort noch potenzial ist. erstmals ohne rsx beschleunigung“. Fünf
  Agenten haben je einen Bereich untersucht: Ablauf, Entropy, Loop-Filter, MC/Transformationen, Verwaltung/DMA.
- **Wer begrenzt wen:**
  - Elden 1440p hängt an der Entropy-Stufe: 99 % ausgelastet, die Pixel-SPEs zu 80 %. Die Erklärung zu 0.4.7 („die
    Pixel-SPEs warten aufeinander“) war falsch.
  - Die 4K-Clips, Blizzard, Konfetti und Costa Rica hängen an der Pixel-Stufe.
- **Pixel-SPU:** Vorladen in den MC-Schleifen, ein flat-Test im Loop-Filter, Kopien in Achterpaketen, eine bessere
  M9-Gruppenregel, kein doppelter Durchlauf. SPU-Emulator: Elden −10,5 %, Wald −12,9 %, London −12,3 % Takte.
- **Entropy-SPU:** Nachbar-Flags als Bitmasken in Registern. Entropy je Frame: Elden 12,05 → 11,64 ms, Feuerwerk 4K
  43,94 → 41,01 ms.
- **PPU:**
  - Gezeigte Inter-Frames als ganzer Auftrag, Hälften nur noch für Schlüsselbilder, Intra-only und Alt-Refs.
  - Das gilt nur mit mindestens so vielen Tasks wie Pixel-SPEs. Mit 3 Tasks waren ganze Frames bis 16 % langsamer, dort
    bleibt es bei den Hälften.
  - Freie SPEs werden vor der Records-Kopie bedient.
- **Tempo** (Modul-Test, SPEs allein, Voreinstellungen, Bilder/s gegen 0.4.7): Blizzard 104,7 → 125,2 (+19,6 %),
  Costa Rica 109,0 → 128,1 (+17,5 %), Costa Rica 4K 51,2 → 58,1 (+13,5 %), Konfetti 106,6 → 119,0 (+11,6 %), Wald 4K
  46,2 → 50,2 (+8,7 %), London 4K 59,3 → 62,9 (+6,1 %), Elden 73,9 → 76,7 (+3,8 %), Feuerwerk 4K 18,9 → 19,5 (+3,2 %).
  - Mit 3 Tasks und 6 Bildern (4K): London 59,3 → 63,9 (+7,8 %), Wald +9,5 %, Costa Rica 4K +9,1 %, Feuerwerk +7,5 %.
  - Große Frames: Blackmagic-Stopp 64,3 → 70,8 (+10,1 %), Wald ab 1:00 41,8 → 45,4 (+8,6 %), Norwegen
    41,7 → 45,1 (+8,2 %); mit 3 Tasks +5,2 bis +6,8 %.
- **Geprüft:**
  - Mac-Modell: acht Zielclips mit und ohne RSX, 23 Sonderfälle; Entropy auf allen Clips mit 1 und 2 SPEs.
  - SPU-Emulator: Bild und alle Ausgaben gleich 0.4.7.
  - RPCS3: sieben Ströme.
  - Konsole: die acht Zielclips mit allen Setups und die Ströme mit großen Frames, je SPEs allein.
  - Mit RSX wurde 0.4.8 auf der Konsole nicht gefahren.

---

# (frühere Fassung) TEE VP9-Baustein 0.4.7 – Stand 27.11.2026

Das ist der VP9-Decoder als Baustein für TEE Vanced. **0.4.7 macht die Pixel-SPU ohne RSX schneller: Sie holt die
Referenzfenster für Gruppen von bis zu 8 Blöcken zusammen** (M9), je Referenz und Ebene als ein Rechteck, wo das
DMA-Listenelemente spart. Alle Zahlen sind auf der Konsole im Originaltakt gemessen, jedes Bild ist bitgenau zu ffmpeg.
Wie in 0.4.6 sind:

- Schnittstelle, `tvp9_config`, `tvp9_stats` und Logzeilen;
- Speicher und SPE-Zahl;
- das Entropy-Programm und `tee_vp9.c`.

Geändert sind nur das Pixel-Programm in `tv9_spu_images.c` und die Versionsnummer in `tee_vp9.h`. Bezug über das Repo:
Tag `vp9-0.4.7`, siehe `TEE-VANCED-0.4.7.md`.

## Neu in 0.4.7 in Kürze

- **Anlass:** Ein DMA-Listenelement kostet die Pixel-SPU 22–28 ns. Gemessen wurde das mit einer Messfassung, die jedes
  Fenster doppelt holte (Wald 4K 44,3 → 35,4 Bilder/s). Bisher holte jeder Block jedes Fenster mit eigener Liste, eine
  Zeile ein Element.
- **M9:** Die Pixel-SPU schaut in derselben Superblock-Zeile voraus und bildet Gruppen von bis zu 8 Inter-Blöcken. Je
  Referenz und Ebene holt sie das Rechteck um alle Fenster der Gruppe, wenn es höchstens 4 KB hat und höchstens die
  doppelten Bytes. Eine DMA-Liste holt die ganze Gruppe, während die SPU an der vorigen rechnet. Wald −27 %, London
  −19 %, Elden −33 % Listenelemente.
- **Nur ohne RSX.** Mit `tvp9_config.rsx = 1` rechnet die Pixel-SPU wie in 0.4.6. TEE hat die RSX am 27.11.
  aufgegeben; TEE Vanced baut den Baustein jetzt ohne `-DTV9_RSX`.
- **Tempo** (Modul-Test, SPEs allein, Bilder/s gegen 0.4.6): Konfetti 100,2 → 106,6 (+6,4 %), Wald 4K 44,3 → 46,2
  (+4,3 %), Costa Rica 4K 49,7 → 51,2 (+3,0 %), Costa Rica 105,9 → 109,0 (+2,9 %), Blizzard 102,8 → 104,7 (+1,8 %),
  London 4K 58,6 → 59,3 (+1,2 %), Elden 73,8 → 73,9, Feuerwerk 4K 18,9 → 18,9.
  - Elden: Die Pixelzeit sinkt um 2,5 %, die Bilder/s nicht. (Korrektur 28.11.: Elden hängt an der Entropy-Stufe, nicht
    am Warten der Pixel-SPEs aufeinander; siehe 0.4.8.)
  - Feuerwerk hängt an der Entropy-Stufe.
- **Geprüft:**
  - Mac-Modell: acht Zielclips mit und ohne RSX, 23 Sonderfälle.
  - SPU-Emulator: Bild und alle Ausgaben gleich 0.4.6.
  - RPCS3: sieben Ströme.
  - Konsole: die acht Zielclips und die Ströme mit großen Frames, je SPEs allein.
  - Mit RSX wurde 0.4.7 auf der Konsole nicht mehr gefahren; ihr Weg in der Pixel-SPU ist der von 0.4.6.

---

# (frühere Fassung) TEE VP9-Baustein 0.4.6 – Stand 27.11.2026


Das ist der VP9-Decoder als Baustein für TEE Vanced. **0.4.6 behebt einen Stopp an großen Inter-Frames: Jeder große
Frame bekommt jetzt so viel Platz, wie er nach der Rechnung brauchen kann, nicht nur ein Schlüsselbild.** Mehr Speicher
braucht das nicht. Alle Zahlen sind auf der Konsole im Originaltakt der RSX gemessen, jedes Bild ist bitgenau zu ffmpeg.
Wie in 0.4.5 sind:

- Schnittstelle, `tvp9_config`, `tvp9_stats` und Logzeilen;
- Speicher und SPE-Zahl;
- die SPU-Programme.

Geändert sind nur `tee_vp9.c` und die Versionsnummer in `tee_vp9.h`. Bezug über das Repo: Tag `vp9-0.4.6`, siehe
`TEE-VANCED-0.4.6.md`.

## Neu in 0.4.6 in Kürze

- **Anlass:** Im Blackmagic-Video C3VFHgxrkTU (4K, 24 fps, Filmkorn) stoppte 0.4.5 bei etwa 1:56 an einem versteckten
  Inter-Frame. Er hat 1.579.296 Byte und 11,6 MB Records; Inter-Frames hatten je Entropy-SPE nur 5 MB.
- **Die Regel:** Ein Frame über `OUT_CAP` x 4/27 (4K: ab 776.723 Byte, 1440p: ab 699.051 Byte), egal welcher Art,
  reserviert je SPE Größe x 27/4, höchstens den ganzen Pool. Kleinere Frames laufen wie bisher.
- **Geprüft auf der Konsole:** Der Blackmagic-Prüfstrom (423 Bilder ab etwa 1:54) stoppt mit 0.4.5 und läuft mit 0.4.6
  bitgenau, auch mit den Pools 6/12. Im 24-fps-Takt kommt dort mit 8/4/10 ein Bild bis 56 ms zu spät, mit 9 Bildern
  keins.
- **Große Frames warten kürzer:** nur, bis ihr Bedarf frei ist. Auf den leeren Pool wartet nur noch ein Frame, der ihn
  ganz braucht (4K ab 1.553.428 Byte, 1440p ab 2.097.134 Byte).
  - Dieses Warten kostete in 0.4.4/0.4.5 etwa 30 ms je großem Schlüsselbild.
  - Norwegen und der Wald ab 1:00 laufen mit 0.4.6 wieder so schnell wie ohne die Regel (41,0 und 40,6 Bilder/s).
  - Im Wald mit 7/4/10 kommen im Takt des Bildschirms nach dem Schlüsselbild bei Bild 240 keine Bilder mehr zu spät
    (0.4.5: drei, bis 44 ms).
- **Sicher bleiben 1,5 MB bei 4K und 2 MB bei 1440p**, jetzt für jeden Frame. Mit App-Pools 6/12 sind es etwa 0,9 MB.
  - Bei 4K mit RSX reichen die Records ebenfalls für 1,5 MB; bisher stand hier „etwa 1,45 MB“.
  - Enger ist dort der Eingabepuffer: Ein Block darf höchstens `input_bytes` / 2 haben, bei den 3 MB der
    RSX-Einstellung also 1.572.864 Byte. Ein versteckter Alt-Ref kommt mit dem nächsten Bild in einem Block; der
    Blackmagic-Block hat so 1.631.207 Byte.
- **Tempo unverändert** (Modul-Test, SPEs allein): Elden 73,8, Blizzard 102,8, Konfetti 100,2, Costa Rica 105,9; 4K London
  58,6, Wald 44,3, Costa Rica 49,7, Feuerwerk 18,9 Bilder/s. Alle Abweichungen gegen 0.4.5 liegen unter 1 %.

---

# (frühere Fassung) TEE VP9-Baustein 0.4.5 – Stand 27.11.2026

Das ist der VP9-Decoder als Baustein für TEE Vanced. **0.4.5 verträgt auch bei 1440p größere Schlüsselbilder: Sicher sind
jetzt bis 2 MB, bisher etwa 680 KB, ohne mehr Speicher.** Sonst rechnet 0.4.5 wie 0.4.4, auch bei 4K. Alle Zahlen sind auf
der Konsole im Originaltakt der RSX gemessen, jedes Bild ist bitgenau zu ffmpeg. Schnittstelle, `tvp9_stats`, Logzeilen,
Speicher, SPE-Zahl und die SPU-Programme sind wie in 0.4.4. Geändert sind nur `tee_vp9.c` und die Versionsnummer in
`tee_vp9.h`. Bezug über das Repo: Tag `vp9-0.4.5`, siehe `TEE-VANCED-0.4.5.md`.

## Neu in 0.4.5 in Kürze

- **Die Regel aus 0.4.4 gilt jetzt für alle Größen:** Ein Schlüsselbild über `OUT_CAP` x 4/27 bekommt je Entropy-SPE den
  ganzen Pool.
  - 1440p: über 699 KB bekommt es 13,5 MB statt 4,5 MB.
  - 4K: über 776 KB bekommt es 10 MB statt 5 MB.
  - Kleinere Schlüsselbilder laufen wie bisher.
- **Sicher bei 1440p bis 2 MB (2.048.000 Byte)** mit den Pools des Decoders, auch mit RSX. Bei 4K bleibt es bei 1,5 MB.
  Ein Block darf höchstens den halben Eingabepuffer haben.
- **Geprüft auf der Konsole:** Ein 1440p-Strom mit einem Schlüsselbild von 2,13 MB (14,6 MB Records) stoppt 0.4.4 und läuft
  mit 0.4.5 bitgenau, mit und ohne RSX.
- **Tempo bei 1440p unverändert** (Modul-Test, SPEs allein): Elden 73,8, Blizzard 103,1, Konfetti 99,3, Costa Rica
  106,0 Bilder/s. Die Schlüsselbilder dieser Clips liegen alle unter 699 KB.

---

# (frühere Fassung) TEE VP9-Baustein 0.4.4 – Stand 27.11.2026

Das ist der VP9-Decoder als Baustein für TEE Vanced. **0.4.4 verträgt größere 4K-Schlüsselbilder: Sicher sind jetzt bis
1,5 MB, bisher etwa 1,2 MB, und mehr Speicher braucht das nicht. Dazu ist die Pixel-Stufe noch einmal 2–3 % schneller.**
Alle Zahlen sind auf der Konsole im Originaltakt der RSX gemessen, jedes Bild ist bitgenau zu ffmpeg. Schnittstelle,
`tvp9_stats`, Logzeilen, Speicher und SPE-Zahl sind wie in 0.4.3. Geändert sind `tee_vp9.c` (Platz für große
Schlüsselbilder), `tv9_spu_images.c` (die Pixel-SPU) und die Versionsnummer in `tee_vp9.h`. Bezug über das Repo: Tag
`vp9-0.4.4`, siehe `TEE-VANCED-0.4.4.md`.

## Neu in 0.4.4 in Kürze

- **Große 4K-Schlüsselbilder:**
  - Bisher hatte jede der zwei Entropy-SPEs je Frame 5 MB für ihren Teil der Records. Ein 4K-Schlüsselbild erzeugt
    7,3–9,0 Byte Records je Byte, und die SPEs teilen sie nach Kachelspalten, nicht immer gleich. Ab etwa 1,2 MB konnte
    der Decoder deshalb stoppen („its records do not fit“).
  - Jetzt bekommt ein Schlüsselbild über 776 KB (bei Strömen über 2560 x 1472) je SPE den ganzen Pool, 10 statt 5 MB. Es
    wartet dafür, bis die Frames davor abgeholt sind. Kleinere Schlüsselbilder laufen wie bisher.
  - **Sicher bis 1,5 MB (1.536.000 Byte)** mit 8/4/10 oder 7/4/10, mit RSX (6/3) etwa 1,45 MB. Ein Block darf
    außerdem höchstens den halben Eingabepuffer haben. Bei 1440p ändert sich nichts, dort sind etwa 680 KB sicher.
  - Geprüft auf der Konsole mit einem Strom, dessen Schlüsselbild 1,69 MB hat (13 MB Records). 0.4.3 stoppt daran,
    0.4.4 dekodiert ihn bitgenau.
- **Pixel-Stufe** (nur Produktivfassung): weniger falsch vorhergesagte Sprünge im Kopf jedes Blocks und bei den
  Koeffizienten. Die Pixel-Zeit je Frame sinkt um 1,6–3,2 %.

| Clip (Test-App, Modul-Test, SPEs allein) | 0.4.3 | 0.4.4 |
|---|---:|---:|
| Elden Ring 1440p60 | 73,6 | 73,8 |
| Blizzard / Konfetti / Costa Rica 1440p60 | 100,7 / 97,6 / 104,0 | **102,7 / 99,3 / 105,8** |
| London 4K30 (7/4) | 58,0 | **58,7** |
| Wald 4K30 (7/4) | 43,0 | **44,3** |
| Costa Rica 4K30 (7/4) | 48,9 | **49,8** |
| Feuerwerk 4K | 18,9 | 18,9 |

- Gemessen mit Test-App 4.05 (1440p) und 4.06 (London, Wald). Costa Rica 4K und das Feuerwerk mit 4.04: Das ist dasselbe
  SPU-Programm, und ihre Schlüsselbilder sind kleiner als 776 KB.
- Mit RSX: Elden 72,5 → 72,6, Wald 4K (6/3) 38,7 → 38,6, London 4K 47,5 → 47,8.
- **Speicher unverändert.** Der lokale Speicher der Pixel-SPU ist noch zu 6,6 KB frei.
- **Seit 0.4.1 zusammen** (gestern Abend): London 4K 49,9 → 58,7 (+18 %), Wald 4K 38,1 → 44,3 (+16 %), Blizzard
  92,0 → 102,7 (+12 %).

---

# (frühere Fassung) TEE VP9-Baustein 0.4.3 – Stand 27.11.2026

Das ist der VP9-Decoder als Baustein für TEE Vanced. **0.4.3 hat noch einmal eine schnellere Pixel-Stufe: Die
Pixel-SPEs brauchen je Frame 4 bis 5 % weniger Zeit.** Alle Zahlen sind auf der Konsole im Originaltakt der RSX gemessen,
jedes Bild ist bitgenau zu ffmpeg. Schnittstelle, `tvp9_stats`, Logzeilen, Speicher und SPE-Zahl sind wie in 0.4.2.
Geändert sind nur `tv9_spu_images.c` (die Pixel-SPU) und die Versionsnummer in `tee_vp9.h`. Bezug über das Repo: Tag
`vp9-0.4.3`, siehe `TEE-VANCED-0.4.3.md`.

## Neu in 0.4.3 in Kürze

| Clip (Test-App, Modul-Test, SPEs allein) | 0.4.2 | 0.4.3 | Pixel-Zeit je Frame |
|---|---:|---:|---|
| Elden Ring 1440p60 | 73,4 | 73,6 | 43,4 → 41,3 ms (−4,9 %) |
| Blizzard / Konfetti / Costa Rica 1440p60 | 96,7 / 94,1 / 99,6 | **100,7 / 97,6 / 104,0** | −4,1 / −3,6 / −4,3 % |
| London 4K30 (7/4) | 55,1 | **58,0** | 64,0 → 60,7 ms (−5,0 %) |
| Costa Rica 4K30 (7/4) | 46,8 | **48,9** | 76,4 → 73,0 ms (−4,4 %) |
| Wald 4K30 (7/4) | 41,0 | **43,0** | 83,8 → 79,6 ms (−5,0 %) |
| Feuerwerk 4K (52 Mbit/s) | 18,9 | 18,9 | 124,6 → 118,7 ms (−4,7 %) |

Mit RSX: Elden 72,5 → 72,5, Wald 4K (6/3) 38,0 → 38,7, London 4K 47,2 → 47,5.

- **Was schneller rechnet** (nur in der Produktivfassung der Pixel-SPU; jeder Schritt ist exakt: dieselben Bytes,
  dieselben Übertragungen in derselben Reihenfolge):
  - Bewegungsvorhersage: eine eigene Funktion je Blockbreite, Ebene und Filterform statt einer allgemeinen mit 4 bis 5
    falsch vorhergesagten Sprüngen je Aufruf.
  - Zeilenende des Schleifenfilters: Fensterkopien, Listen und das Holen des üblichen Superblocks ohne Schleifen.
  - Senkrechte Kanten: Transponiert werden nur noch die 16x16-Blöcke, die der Filter liest.
  - Blöcke mit nur dem DC-Koeffizienten: eine Funktion je Größe, drei statt acht Rechenschritte je Pixel.
- **Wo es wirkt:** in allen Frame-Arten, am meisten bei Inter-Frames. Bei Elden 1440p begrenzt die Pixel-Stufe das Tempo
  nicht, dort bleibt es bei 73,6.
- **Speicher unverändert:** Jede Speicherzeile der Läufe nennt dieselben Werte wie bei 0.4.2 (4K 7/4 142,96 MB, mit RSX
  6/3 152,12 MB). Der lokale Speicher der Pixel-SPU ist noch zu 9 KB frei (vorher 26 KB).
- **Seit 0.4.1 zusammen** (gestern Abend): London 4K 49,9 → 58,0 (+16 %), Wald 4K 38,1 → 43,0 (+13 %), Blizzard 92,0 →
  100,7.

---

# (frühere Fassung) TEE VP9-Baustein 0.4.2 – Stand 27.11.2026

Das ist der VP9-Decoder als Baustein für TEE Vanced. **0.4.2 rechnet Intra-Blöcke schneller und teilt die Bildhälften
besser auf.** Alle Zahlen sind auf der Konsole im Originaltakt der RSX gemessen, jedes Bild ist bitgenau zu ffmpeg.
Schnittstelle, `tvp9_stats`, Logzeilen, Speicher und SPE-Zahl sind wie in 0.4.1. Geändert sind `tee_vp9.c` (die Naht),
`tv9_spu_images.c` (die Pixel-SPU) und die Versionsnummer in `tee_vp9.h`. Bezug über das Repo: Tag `vp9-0.4.2`,
siehe `TEE-VANCED-0.4.2.md`.

## Neu in 0.4.2 in Kürze

| Clip (Test-App, Modul-Test) | 0.4.1 | 0.4.2 |
|---|---:|---:|
| Elden Ring 1440p60, SPEs allein | 72,0 | **73,4** |
| Elden Ring 1440p60, mit RSX | 72,0 | 72,5 |
| Blizzard / Konfetti / Costa Rica 1440p60, SPEs allein | 92,0 / 91,5 / 94,9 | **96,7 / 94,1 / 99,6** |
| London 4K30, SPEs allein (7/4) | 49,9 | **55,1** |
| Costa Rica 4K30, SPEs allein (7/4) | 45,6 | **46,8** |
| Wald 4K30, SPEs allein (7/4) | 38,1 | **41,0** |
| Wald 4K30, mit RSX (6/3) | 36,1 | 38,0 |
| Feuerwerk 4K (52 Mbit/s), SPEs allein | 17,9 | **18,9** |

- **Naht der Bildhälften:**
  - Die beiden Pixel-SPEs eines Frames teilen jetzt nach der geschätzten Rechenarbeit (je Kachelspalte 58.800 Takte
    je Superblock und 118 je Record-Byte), nicht mehr nur nach der Datenmenge.
  - Dadurch warten sie beim Wald 27 % weniger aufeinander, bei Costa Rica und Blizzard 1440p etwa 30 %.
  - Die Naht bleibt eine Kachelgrenze wie bisher, das Ergebnis ist also unverändert.
- **Intra schneller** (nur Produktivfassung): eigene Vorhersage-Funktionen je Modus und Größe ohne Sprünge und eine
  eigene Schleife für Intra-Blöcke.
  - Schlüsselbilder und die versteckten Alt-Ref-Frames rechnen deutlich schneller, sie sind je Bildgruppe die teuersten
    Frames.
  - Die Pixel-Zeit je Frame sinkt bei London 4K um 9 %, beim Feuerwerk um 26 %.
- **Speicher unverändert:** 4K mit SPEs allein (7/4) 142,96 MB, mit RSX (6/3) 152,12 MB. Der lokale Speicher der
  Pixel-SPU ist jetzt zu 26 KB frei (vorher 55 KB).

---

# (frühere Fassung) TEE VP9-Baustein 0.4.1 – Stand 26.11.2026

Das ist der VP9-Decoder als Baustein für TEE Vanced. **0.4.1 hat eine schnellere Pixel-Stufe.** Alle Zahlen sind auf
der Konsole im Originaltakt der RSX gemessen, jedes Bild bitgenau zu ffmpeg. Schnittstelle, `tvp9_stats`,
Logzeilen, Speicher und SPE-Zahl sind wie in 0.4.0. Geändert sind nur `tv9_spu_images.c` (das Programm der
Pixel-SPU) und die Versionsnummer in `tee_vp9.h`.

**Neu ist der Weg:** Der Baustein liegt ab jetzt im privaten Repo `TheErsysEnding/TEE-PS3-Codecs`, Tag `vp9-0.4.1`,
Ordner `vp9/baustein/tee_vp9/`. Wie man ihn holt und prüft, steht in `TEE-VANCED-0.4.1.md`.

## Neu in 0.4.1 in Kürze

| Clip (Test-App, Modul-Test) | 0.4.0 | 0.4.1 |
|---|---:|---:|
| Elden Ring 1440p60 (38 Mbit/s), SPEs allein | 68,1 | **72,0** |
| Elden Ring 1440p60, mit RSX | 70,7 | 72,0 |
| Blizzard / Konfetti / Costa Rica 1440p60, SPEs allein | 87,0 / 88,5 / 90,5 | **92,0 / 91,5 / 94,9** |
| London 4K30, SPEs allein (7 Bilder, 4 Tasks) | 46,0 | **49,9** |
| Costa Rica 4K30, SPEs allein (7/4) | 42,9 | **45,6** |
| Wald 4K30, SPEs allein (7/4) | 35,5 | **38,1** |
| Wald 4K30, mit RSX (6/3) | 34,8 | 36,1 |
| Feuerwerk 4K (52 Mbit/s), SPEs allein | 17,5 | 17,9 |

- **Woher:** nur aus der Pixel-SPU. Ihre Zeit je Bild sank um 3 bis 8 %, zum Beispiel bei Elden Ring von 51,3 auf
  47,0 ms und bei London 4K von 77,0 auf 70,7 ms. Die Entropie ist unverändert.
  - Pass 1 plant die Vorhersage-Fenster mit Masken statt Sprüngen, schreibt die DMA-Listen zu viert und läuft nur
    über Transformblöcke mit Koeffizienten.
  - 16x16- und 32x32-Transformationen rechnen mit verkürzten Kernen, wenn nur die ersten 4 oder 8 Zeilen bzw. Spalten
    Koeffizienten haben. Das ist exakt, weil nur Produkte mit Null wegfallen.
- **Im Takt mit Bild auf dem Fernseher** (Test-App 3.97 mit 0.4.1, nie ausgelassen):
  - Elden Ring 60,1 Bilder/s, mit SPEs allein höchstens 6 ms zu spät, mit RSX höchstens 22 ms.
  - Wald 4K30 30,1/s, mit SPEs allein höchstens 32 ms; mit RSX (6/3) 4 Bilder über 50 ms, keins über 100 ms.
  - London 4K30 30,0/s, mit SPEs allein kein Bild zu spät.
- **RSX:** Mit SPEs allein ist 0.4.1 fast überall mindestens so schnell wie mit RSX. Nur Blizzard ist mit RSX
  schneller (95,1 gegen 92,0), Elden Ring ist gleich. Ein dritter RSX-Platz kommt nicht: Er bräuchte bei 4K 165 statt
  höchstens 152 MB, und die RSX käme damit nur auf das Niveau der SPEs allein.
- **Speicher unverändert:** 4K mit SPEs allein (7/4) 142,96 MB, mit RSX (6/3) 152,12 MB.

Details: `TEE-VANCED-0.4.1.md` (Übergabe mit den Werten bei TEE Vanceds Einstellungen); im Projekt
`results/fps-umsetzung/leaf-2.3.3/BERICHT.md` und `leaf-2.3.4/BERICHT.md`.

---

# (frühere Fassung) TEE VP9-Baustein 0.4.0 – Stand 26.11.2026

Das ist der VP9-Decoder als Baustein für TEE Vanced. **0.4.0 ist deutlich schneller** (Nachtlauf vom 26.11.2026,
alle Zahlen auf der Konsole im Originaltakt der RSX gemessen, jedes Bild bitgenau zu ffmpeg). Die Schnittstelle ist
dieselbe wie in 0.3.2; neu sind nur Felder am Ende von `tvp9_stats` und drei Logzeilen.

## Neu in 0.4.0 in Kürze

| Clip (Test-App, Modul-Test) | 0.3.2 | 0.4.0 |
|---|---:|---:|
| Elden Ring 1440p60 (38 Mbit/s), SPEs allein | 52,2 | **68,1** |
| Elden Ring 1440p60, mit RSX | 59,6 | **70,7** |
| Blizzard / Konfetti / Costa Rica 1440p60, SPEs allein | 63–66 | **87–91** |
| London 4K30, SPEs allein (7 Bilder, 4 Tasks) | 33,8 | **46,0** |
| Wald 4K30, SPEs allein (7/4) | 25,5 | **35,5** |
| Wald 4K30, mit RSX (6/3) | 28,4 | **34,8** |
| Feuerwerk 4K (52 Mbit/s), SPEs allein | 14,6 | **17,5** |

- **Im Takt mit Bild auf dem Fernseher:** Elden Ring mit RSX höchstens 6 ms zu spät (vorher bis 107 ms), mit SPEs
  allein 0 ms. Der Wald 4K30 hält die Uhr, mit SPEs allein höchstens 21 ms zu spät, mit RSX kein Bild über 100 ms.
- **SPEs allein reichen jetzt:** Bei den normalen 1440p-Clips und beim Wald ist „SPEs allein“ sogar etwas schneller
  als „mit RSX“ (die RSX ist an ihrer Füllgrenze). Nur Elden Ring gewinnt noch mit RSX. Damit bleibt die RSX in TEE
  Vanced frei für die Anzeige.
- **Woher:** Entropie −16 % je Bild (Zähler hinter den Entscheidungen, 32-Bit-get_prob, Koeffizienten-Schleife,
  Modus-Seite), Pixel-Stufe −24 bis −29 % (MC-Kernel neu geplant, Schleifenfilter ohne Sprünge, untere Zeilen über
  den Superblock-Speicher), dazu bei 4K ein Bildpuffer mehr (siehe unten).
- **Toter Referenzpuffer (4K):** Ein Schlüsselbild füllt alle 8 Referenzplätze, YouTube liest nur 0–2. Fehlt ein
  freier Bildpuffer, gibt der Decoder einen Puffer frei, den nur noch ungelesene Schlüsselbild-Plätze halten. Liest
  ein Frame später doch einen solchen Platz, gibt der Decoder bis zum nächsten Schlüsselbild **kein** Bild heraus –
  nie ein falsches (Logzeile „reads reference slot …“, `tvp9_stats.refs_lost`). Bei den YouTube-Clips kam das nie vor.
- **Wartegründe für den Player:** `tvp9_stats` hat am Ende `buffer_waits`, `wait_buffers_ms`, `wait_input_ms`,
  `idle_ms`, `wait_tasks_ms`, `wait_pools_ms`, `wait_slots_ms`, `busy_ms`, `ppu_ms`, `wait_rsx_ms`,
  `wait_halves_ms`, `wait_refs_ms`, `refs_freed`, `refs_lost`. Beim Schließen schreibt der Decoder
  „tee_vp9 waits: …“ und „tee_vp9 refs: …“, beim Öffnen und beim Einrichten „tee_vp9 memory: … bytes …“. Damit lässt
  sich im Player messen, ob Puffer, Eingang (Netz) oder Leerlauf die Bilder kosten.
- **Speicher unverändert:** 4K mit SPEs allein (7/4) 142,96 MB, mit RSX (6/3) 152,12 MB, 1440p mit 12 Bildern und
  20 MB Eingabe 154 MB.
- **Abgewiesen:** `entropy_spes = 1` über 2560 × 1472 (eine Entropie-SPE hat für 4K-Schlüsselbilder zu wenig Platz;
  vorher stoppte der Decoder beim ersten Bild).
- **Die Pixel-SPU ist im Baustein die Produktivfassung** (ohne Selbsttest und C-Rückfallwege, 65 KB lokaler Speicher
  frei). Die Test-App behält ihre Testfassung.
- **Hinweis für eigenen Code:** Gleitkommazahlen mit `printf("%f")` in Threads, die enden, kosten unter newlib jedes
  Mal ein paar Byte Heap, die nie frei werden (eigene Bigints je Thread); das zerstückelt den Speicher. Der Baustein
  formatiert deshalb nur ganze Zahlen.

Details und Messungen: `results/fps-umsetzung/MORGENBERICHT-2026-11-26.md` im Projekt, die Aufträge an TEE Vanced in
`TEE-VANCED-M4.2-M4.8.md` im ZIP.

---

# (frühere Fassungen) TEE VP9-Baustein 0.3.2 – Stand 21.11.2026

Das ist der VP9-Decoder als Baustein für TEE Vanced. **Neu in 0.3.2: Bilder ohne Nachfolger auslassen**, wenn der
Player hinterherhinkt (`tvp9_skip_before`, siehe unten). **Seit 0.3.1 braucht 4K weniger Speicher** und passt in
TEE Vanced, auch mit RSX. **Seit 0.3.0 gibt es 4K:** Der Decoder nimmt Videos bis 3840 × 2160 an, wenn man
`max_width` / `max_height` beim Öffnen so setzt. Bis 1440p ist alles wie in 0.2.2: gleiche Puffer, gleiches Tempo
(neu gemessen).

**Neu seit 0.2 ist der RSX-Teil**: Der Grafikchip rechnet einen Teil der Vorhersage, die Pixel-SPEs holen sie ab. Er
ist eine Option (`rsx = 1`). Ohne ihn verhält sich der Baustein wie 0.1.1. Seit 0.2.2 braucht der Wechsel zwischen
1440p und 1080p kein `tvp9_flush` mehr; der Decoder stellt ohne Bildverlust um. Seit 0.2.1 bricht er auch nicht mehr
ab, wenn der RSX mitten im Video ausfällt.

## Auslassen in Kürze (0.3.2)

- **Was:** `tvp9_skip_before(d, uhr + 100)` bei jedem Anzeigetakt (Uhr in den Einheiten der Zeitstempel, bei WebM
  Millisekunden). Der Decoder lässt dann angezeigte Bilder aus, auf die sich kein anderes Bild bezieht und die sonst
  zu spät kämen. Alle anderen Bilder bleiben Bit für Bit gleich ffmpeg (geprüft an fünf YouTube-Clips, ohne und
  mit RSX).
- **Wo es hilft:** Schwere YouTube-Videos haben solche Bilder (Wald 4K 9 %, Feuerwerk 18 %, Elden Ring 11 %), ruhige
  meist keine.
  - **Wald 4K30 mit RSX, 6 Bildpuffer (152 MB):** ohne Auslassen nach 15 s 1,2 s Rückstand, mit Auslassen im
    Takt. Etwa jedes 12. Bild fällt weg, nach Schlüsselbildern gibt es kurze Hänger bis etwa 140 ms.
  - **Elden Ring 1440p60 mit RSX:** fast ohne Verspätung (höchstens 58 ms statt 107 ms).
- **Wo nicht:** beim Feuerwerk (dort ist das Lesen des Datenstroms die Grenze), bei 4K60 und beim Wald ohne RSX.
- **6 Bildpuffer sind bei 4K im Player knapp:** Die Anzeige hält ein Bild fest. Mit Auslassen reicht es mit RSX.
- Die Einbau-Anleitung hat dazu das Kapitel „What changed since 0.3.1“. Die Messung steht in
  `4K-AUSLASSEN-2026-11-21.md` im ZIP.

## 4K mit Anzeige in Kürze (Test-App 3.79, Baustein unverändert)

- **Bitgenau:** Der RSX hat bei jedem Bildwechsel ein 4K-Bild auf 1080p verkleinert und gezeigt, während er
  vorhersagte. Jedes Bild blieb gleich ffmpeg (Wald, London, Elden Ring).
- **Wald 4K30 mit RSX, 6 Puffern und Auslassen:** hält auch mit Anzeige die Uhr. Nach dem Start und nach dem großen
  Schlüsselbild hinkt das Bild aber doppelt so lange hinterher (zusammen etwa 7 von 15 s, bis 130 ms). London läuft
  ohne Rückstand.
- **Kleine Ruckler:** Sagt der RSX vorher, kommt etwa jedes fünfte Bild einen Bildwechsel (17 ms) zu spät auf den
  Schirm. Das Zeichnen wartet in derselben Befehlsschlange hinter der Vorhersage. Abhilfe für TEE Vanceds Anzeige:
  das Bild früher in einen dritten Puffer zeichnen und zum richtigen Bildwechsel vom PPU umschalten
  (`cellGcmSetFlipImmediate`). Das ist noch nicht gebaut.
- Die Einbau-Anleitung hat dazu das Kapitel „4K on the screen“, die Messung steht in `4K-ANZEIGE-2026-11-21.md`.

## 4K in Kürze (0.3.0 und 0.3.1)

- **YouTube liefert 4K als VP9** (itag 313 bei 24/25/30 fps, 315 bei 60 fps), daneben AV1. Ein 60-fps-Video hat
  keine 4K30-Spur.
- **Speicher (0.3.1)**, in den Zahlen des Decoders:
  - 142 MB mit 7 Bildpuffern und 4 Tasks (0.3.0: 172);
  - 126 MB mit 6 Bildpuffern und 3 Tasks (0.3.0: 149);
  - mit RSX 152 MB (0.3.0: 188).

  TEE Vanced hat etwa 166 MB für den Baustein frei. Alle drei passen.
- **Gemessen ohne RSX**, 7 Bildpuffer, in Bildern/s:
  - London-Regenspaziergang (4K30) 33,8;
  - Costa Rica (4K60-Video) 31,3;
  - Wald im Wind (4K30) 25,5;
  - Feuerwerks-Finale (44 Mbit/s) 14,6.

  Ein normales 4K30-Video schafft die PS3 also, ein schweres nicht.
- **Mit RSX** (bitgenau, 6 Bildpuffer), in Bildern/s: London 36,9, Costa Rica 32,4, Wald 28,4. Das sind 7–15 % mehr
  als ohne RSX mit 6 Bildpuffern.
- **Was 0.3.1 anders macht:** Die Records liegen in gemeinsamen Bereichen statt in festen Fächern, und der RSX hat
  bei 4K 2 statt 3 Vorhersageflächen. Nur PPU-Code ist geändert, die SPU-Programme sind die von 0.3.0. Bei normalen
  Videos ist das Tempo gleich. Nur an der schwersten Stelle (Feuerwerk) sind es 13,5 statt 14,3 Bilder/s, es sei
  denn, man gibt 7 MB mehr (`entropy_pool`, `records_pool`).
- Die Einbau-Anleitung hat dazu eigene Kapitel („What changed since 0.3.0“ und „from 0.2.2 to 0.3.0“).

## Empfohlene Reihenfolge

1. **Erst das Bild ohne RSX zum Laufen bringen** (`rsx = 0`). Dafür braucht die App vom RSX-Teil nichts.
2. **Dann den RSX-Teil einschalten.** Dafür muss der Anzeige-Code der App neun Funktionen bereitstellen und fünf
   Regeln einhalten. Beides steht in `tee_vp9/tv9_rsx_host.h`.

## Was der RSX-Teil bringt

Gemessen in meiner Test-App, 1440p60, Bilder pro Sekunde:

| Clip | ohne RSX | mit RSX | mit RSX, während der RSX das Bild zeigt |
|---|---:|---:|---:|
| YouTube Schneesturm | 62,5 | 77,0 | 74,0 |
| YouTube Konfetti | 65,8 | 73,9 | 71,2 |
| YouTube Costa Rica | 65,0 | 75,1 | 70,9 |
| YouTube Elden Ring (38 Mbit/s) | 51,1 | 58,8 | 57,7 |

Die Bilder sind mit und ohne RSX Bit für Bit dieselben.

## Was geprüft ist

- **Alle Bilder gleich ffmpeg**, mit und ohne RSX: vier YouTube-Clips (3662 Bilder) und die drei harten Testclips.
- **Anzeige und Vorhersage zugleich:** In der Test-App hat der RSX bei jedem Bildwechsel ein Bild gezeichnet und
  dabei weiter vorhergesagt. Kein Hänger, kein falsches Bild. Bei drei der vier Clips lief die Wiedergabe mit 60 Hz
  ohne oder fast ohne Ruckler (0 / 3 / 0), an der Elden-Stelle mit 9 Rucklern in 8 Sekunden.
- **RSX-Befehle:** Der Baustein schreibt sie selbst, ohne Sonys oder PSL1GHTs Befehlsfunktionen. Gegen die bisherige
  Bibliothek verglichen: 284 Millionen Befehlswörter, kein Unterschied.
- **Ausfall des RSX mitten im Clip** (in der Test-App absichtlich ausgelöst): Der Decoder läuft auf den SPEs allein
  weiter. Bis zum nächsten Schlüsselbild kommt kein Bild (bei YouTube etwa alle 5 Sekunden eins); jedes Bild, das
  kommt, stimmt. Ein Stillstand von einer halben Sekunde wird ohne Verlust überstanden.
- **Qualitätswechsel ohne Flush:** Ein Teststrom 1440p → 1080p → 1440p, alle 500 Bilder gleich ffmpeg, mit und ohne
  RSX. Die längste Pause zwischen zwei Bildern beim Wechsel: 114 ms ohne RSX, 127 ms mit RSX.
- **Sony-SDK:** Alle Dateien von 0.2.2, auch der RSX-Teil, lassen sich mit dem SDK 4.75 auf dem Mini-PC ohne Warnung übersetzen.

## Was noch nicht geprüft ist

- **Die Sony-Fassung auf der Konsole**, weder ohne noch mit RSX. Gelaufen ist bei mir nur die PSL1GHT-Fassung.
- **0.3.0 bis 0.3.2 mit Sonys SDK übersetzt:** noch nicht. Am Mini-PC war der ssh-Port am 15. und 21.11. zu.
- **Der Anzeige-Code von TEE Vanced** mit den fünf Regeln. In meiner Test-App halten sie; in der App muss die andere
  Session sie einbauen.
- **Menüs und Einblendungen** der App zwischen den Bildern, Ton. Wiedergabe nach Zeitstempeln nur in der Test-App.

## Was du wissen solltest

- **Beim ersten Versuch mit RSX kann die PS3 hängen bleiben** (schwarzes oder stehendes Bild). Dann hilft nur der
  Neustart von Hand. Sei bei den ersten Tests am Gerät.
- **Speicher:** Der RSX-Teil braucht 23 MB Hauptspeicher zusätzlich zu den 126 MB und 1,3 MB Grafikspeicher.
- **Befehlspuffer:** Die App hat heute 64 KB. Der RSX-Teil braucht mindestens 512 KB; getestet ist 1 MB.
- **1440p60 braucht weiter alle 6 SPEs.** Der Ton muss auf dem Hauptprozessor laufen.
- **Schwere Stellen** wie Elden Ring bleiben knapp unter 60 Bildern/s, auch mit RSX.
- **Lizenz:** Zu libvpx kommt PSL1GHT (MIT) dazu, weil die RSX-Befehle davon abgeleitet sind. Beide Lizenztexte
  liegen bei und müssen mit der App weitergegeben werden. Der Baustein selbst hat noch keine eigene Lizenz.

## Was drin ist

- **`tee_vp9/`**: der Baustein. Nichts darin von Hand ändern.
- **`TEE-VP9-INTEGRATION.md`**: die Einbau-Anleitung auf Englisch für die Session, die TEE Vanced baut. Das Kapitel
  „The RSX prediction“ beschreibt den RSX-Teil.
- **`reference/`**: der Anzeige-Code meiner Test-App als Vorlage (PSL1GHT, so auf der Konsole gelaufen).
