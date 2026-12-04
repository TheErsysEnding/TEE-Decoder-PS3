# TEE VP9 0.4.12 für TEE Vanced – Übergabe über das Repo (02.12.2026)

0.4.12 ist 0.4.11 mit einem **schnelleren Entropy-Programm für hohe Bitraten** (fünfte Entropy-Runde). TEE wollte
Videos mit mehr Mbit/s bei 30 und 60 fps. Auf der Konsole braucht die Entropy-Stufe jetzt 6–13 % weniger Zeit je
Frame, Elden 1440p60 −6,7 %, das Feuerwerk 4K −6,3 %. Die Records bleiben byte-gleich, jedes Bild bitgenau. Die
Schnittstelle, `tvp9_config`, der Speicher, die SPE-Zahl und `tee_vp9.c` sind die von 0.4.11. Die 20 Dateien zu
tauschen genügt.

**Wann du umstellst, entscheidest du.** Bis dahin bleibt TEE Vanced bei 0.4.11. Auf der Konsole lief 0.4.12 im
EFAST-Lauf (die Entropy-Stufe allein) und im Modul-Test mit Bildern gegen 0.4.11: jedes Bild der acht Zielclips
bitgenau, Elden 1440p60 +6,5 % Bilder/s, kein Clip und kein Setup langsamer (siehe „Messwerte“).

## Holen

- **Stand:** Tag `vp9-0.4.12` im privaten Repo https://github.com/TheErsysEnding/TEE-PS3-Codecs. Der Ordner
  `vp9/baustein/tee_vp9/` ist der Baustein (20 Dateien).

```bash
git fetch --tags && git checkout vp9-0.4.12
```

- **Prüfen:** im Ordner `vp9/baustein/tee_vp9/`:

```bash
sha256sum -c tee_vp9.sha256
```

- **Zurück:** Tag `vp9-0.4.11`, jederzeit.

## Was sich gegenüber 0.4.11 ändert

- **Drei Dateien:**
  - `tv9_spu_images.c`: nur das Entropy-Programm.
    - Das Pixel-Programm darin ist dasselbe Programm wie in 0.4.11: Seine geladenen Segmente sind byte-gleich.
    - Nur seine Debugger-Notiz `.note.spu_name` ist 32 Byte kürzer. Sie hält bloß den Dateinamen und wird nicht
      geladen. 0.4.12 wurde in einem Ordner mit kürzerem Pfad gebaut.
    - Darum hat das Array 160.768 statt 160.800 Byte.
  - `tee_vp9.h`: nur `TEE_VP9_VERSION "0.4.12"`.
  - `tee_vp9.sha256`.
  - `tee_vp9.c` und alle anderen Dateien sind byte-gleich mit 0.4.11.
- **Unverändert:** Schnittstelle, `tvp9_config`, `tvp9_stats`, Logzeilen, SPE-Zahl (2 + 4) und die Verteilung der
  Aufträge.
  - Die Records, die das Entropy-Programm für die Pixel-SPUs schreibt, sind byte-gleich mit 0.4.11.
  - Den Speicher legt nur `tee_vp9.c` fest, und das ist byte-gleich. Jedes `tvp9_open` braucht also dieselben Bytes wie
    mit 0.4.11. Auf der Konsole wurde das für 0.4.12 nicht eigens gemessen.
  - Die Grenzen für 4K-Schlüsselbilder gelten unverändert: 1.945.600 Byte mit 4 oder 5 Tasks, 1.536.000 mit 3 Tasks.
- **Ohne RSX gemessen.** An deinem Build ohne `-DTV9_RSX` und an deinen Setups ändert sich nichts.

## Was das Entropy-Programm anders macht

Alles in C, ohne Assembler von Hand. Wo ein Punkt „gemeinsam“ heißt, rechnet der Parser auf dem Mac und der PPU
genauso; sonst gilt er nur auf der SPU.

- **Superblöcke ohne Rekursion:** Die SPU geht die Superblöcke einer Kachel und ihre Partitionsbäume in einer Schleife
  ab, statt `decode_partition` rekursiv aufzurufen.
  - Der Block-Code steht einmal inline in dieser Schleife.
  - Der Zustand des Wegs liegt in einem Wort im Speicher. So behält der Block-Code seine Register.
  - Der Mac und die PPU behalten den rekursiven Weg. Er ist die Referenz, gegen die geprüft wurde.
- **Nachladen des Bitfensters:** Die 4 Bytes kommen aus den zwei Quadwords an der Leseposition, über zwei
  Schiebebefehle. Den langsamen Aufruf für die 3 von 16 Positionen, die über eine Quadword-Grenze reichen, gibt es
  nicht mehr.
- **Keine Zeitmessung je Block:** Das Programm liest den Decrementer nicht mehr bei jedem Block, nur in Mess-Builds.
  - In den EFAST-Zeilen der Test-App stehen deshalb für Modi, Tokens und den Rest 0,000 ms.
  - Der Baustein nutzt diese Felder nicht. Seine Logzeilen und `tvp9_stats` sind wie in 0.4.11.
- **Kontexte ohne Sprünge** (gemeinsam): skip, intra/inter, Interpolationsfilter, Referenz-Modus und die Vorhersage
  des Segments, mit Masken gerechnet.
- **Fensterkopien in Quadwords:** die Kopien am Anfang eines Superblocks und am Ende einer Superblock-Zeile.
- **Zählender Token-Leser als eigene Funktion:** Er läuft bei Frames, deren Wahrscheinlichkeiten sich anpassen (Elden,
  Feuerwerk, Wald). Der Leser ohne Zähler bleibt inline in der Schleife.
- **Kopf des Block-Records** (gemeinsam): mit Rechnung und Maske statt mit Verzweigungen. Partitions-, Inter-Modus- und
  Filter-Baum legen den gemessen häufigeren Ausgang auf den Durchfall.
- **Platz des Blocks:** drei Quadword-Schreibzugriffe statt elf Wort-Schreibzugriffen.
- **Lokaler Speicher:** 13.584 Byte frei (0.4.11: 11.344). Das Programm hat im Baustein 134.380 statt 136.332 Byte.

## Messwerte (Konsole, Originaltakt 500/650, EFAST)

**EFAST misst die Entropy-Stufe allein:** Zwei Entropy-SPEs zerlegen jedes Frame des Clips, und die Test-App vergleicht
alle Records mit denen des Macs. Test-App 4.28 (= Baustein 0.4.12) gegen 4.27 (= 0.4.11), ms je Frame auf 2 SPEs:

| Clip | Frames | 0.4.11 | 0.4.12 | Entropy je Frame | Records |
|---|---:|---:|---:|---:|---|
| Konfetti 1440p | 1053 | 7,025 | 6,117 | −12,9 % | alle gleich |
| Costa Rica 1440p | 1196 | 4,281 | 3,870 | −9,6 % | alle gleich |
| Costa Rica 4K60 | 291 | 11,245 | 10,220 | −9,1 % | alle gleich |
| Wald 4K | 185 | 15,872 | 14,502 | −8,6 % | alle gleich |
| Blizzard 1440p | 1197 | 5,499 | 5,065 | −7,9 % | alle gleich |
| London 4K | 207 | 12,647 | 11,664 | −7,8 % | alle gleich |
| Elden 1440p60 | 533 | 10,937 | 10,209 | −6,7 % | alle gleich |
| Feuerwerk 4K | 81 | 38,722 | 36,302 | −6,3 % | alle gleich |

- **SPU-Emulator** (ganze Clips, jedes Frame, eine SPE): 4,1–9,9 % weniger Takte je Frame, Elden −5,2 %. Auf der
  Konsole kam mehr an, als der Emulator erwarten ließ.
- **Bilder/s im Modul-Test** (Konsole, 500/650, SPEs allein, 2 + 4 SPEs; Test-App 4.28 = 0.4.12 gegen 4.27 = 0.4.11, direkt
  nacheinander am 02.12.2026; jedes Bild bitgenau):

  | Clip | Setup | 0.4.11 | 0.4.12 | Änderung |
  |---|---|---:|---:|---:|
  | Elden 1440p60 | Standard (5 Tasks, 10 Bilder) | 81,3 | 86,6 | +6,5 % |
  | Blizzard 1440p | Standard | 126,9 | 127,1 | +0,2 % |
  | Konfetti 1440p | Standard | 121,1 | 121,2 | +0,1 % |
  | Costa Rica 1440p | Standard | 130,0 | 130,5 | +0,4 % |
  | Wald 4K | 4K, 4 Tasks, 7 Bilder | 52,3 | 53,6 | +2,5 % |
  | London 4K | 4K, 4 Tasks, 7 Bilder | 65,3 | 65,9 | +0,9 % |
  | Costa Rica 4K60 | 4K, 4 Tasks, 7 Bilder | 59,0 | 59,3 | +0,5 % |
  | Feuerwerk 4K | 4K, 4 Tasks, 7 Bilder | 20,5 | 21,4 | +4,4 % |

  Die übrigen 4K-Setups (3 Tasks, kleinere Record-Pools) liegen zwischen 0,0 und +1,8 %, keines langsamer. Logs:
  `results/ps3-161-vp9-20261202-101222.log` / `-103654.log` (1440p-Clips und Wald), `-111655.log` / `-121551.log`
  (Costa Rica 4K), `-122708.log` / `-123328.log` (London 4K) und `-124202.log` / `-124812.log` (Feuerwerk 4K).
  - Sie steigen nur, wo die Entropy-Stufe bremst: bei Strömen mit hoher Bitrate wie Elden 1440p60 (38,5 Mbit/s) und dem
    Feuerwerk 4K (etwa 52 Mbit/s). Bei Elden höchstens etwa um den EFAST-Gewinn, also rund +7 %, wenn die Pixel-Stufe
    mitkommt.
  - Zum Vergleich 0.4.10, auch eine Entropy-Runde: Elden und Feuerwerk bekamen den Gewinn ganz, Wald und London 4K zum
    Teil. Costa Rica 4K und die 1440p-Clips außer Elden hängen an der Pixel-Stufe, ihre Bilder/s stiegen nur um
    0,2–0,3 %.
  - Das Feuerwerk bleibt auch mit 0.4.12 an der Entropy-Stufe deutlich unter Echtzeit.

## Geprüft

- **Mac-Modell:**
  - Entropy: alle acht Clips mit 1 und mit 2 SPEs, jedes Frame gleich den eingefrorenen Records, das Record-Format
    unverändert. Der Selbsttest erkennt alle eingebauten Fehler.
  - Pixel mit dem geänderten gemeinsamen Parser: die acht Zielclips mit den SPEs allein und mit RSX (16 von 16
    Läufen), jedes Bild gleich ffmpeg.
  - Der Parser des Macs gibt auf allen acht Clips die eingefrorenen Referenzen.
- **SPU-Emulator:** das fertige Entropy-Programm auf jedem Frame der acht Clips, alle Records gleich denen des
  Mac-Parsers.
- **RPCS3:** Test-App 4.28 im Modul-Test, sieben Ströme bitgenau, RUN END OK. Sie meldete damals noch die Versionsnummer
  0.4.11; der Code ist der von 0.4.12.
- **Konsole, Modul-Test** (500/650, 02.12.2026 10:12 – 12:55): 4.28 auf allen acht Zielclips, jedes Bild gleich ffmpeg,
  auch die Prüfungen mit dem RSX, RUN END OK. In mehreren Teilen: Drei 4K-Clips in einem Modul-Test lassen der Test-App
  nach den RSX-Prüfungen keinen Speicher für die SPU-Gruppen (0x80010004, mit 4.27 genauso), darum liefen die 4K-Clips
  einzeln bzw. zu zweit. Das betrifft nur die Test-App mit ihren vielen Setups hintereinander, nicht den Baustein.
- **Konsole** (Originaltakt 500/650, vor dem Lauf geprüft): EFAST mit 4.27 und 4.28 auf den acht Zielclips, alle
  Records gleich denen des Macs, RUN END OK.
- **Baustein:**
  - Prüfsummen: 20 von 20.
  - `api-check` mit den Aufrufen aus deinem Player (Stand TEE Vanced 3.1.1 Test 4): alle 15 Funktionen und die genutzten
    Felder mit denselben Typen und Offsets.
  - Der Ordner übersetzt allein ohne Warnung, mit und ohne `-DTV9_RSX`.
  - Die geladenen Segmente beider SPU-Programme sind die der geprüften Programme: Entropy wie in den Läufen oben, Pixel
    wie in 0.4.11.
- **Lokaler Speicher:** statisch geprüft, 13.584 Byte frei. Die Grenze der Runde war 8.192.
- **Nicht geprüft:**
  - auf der Konsole: die Speicherzeilen, die Ströme mit großen Frames, die Läufe im
    Takt des Videos;
  - die Bilder/s mit dem RSX: Im Modul-Test liefen nur die Prüfungen mit dem RSX, alle bitgenau. Ohne `-DTV9_RSX` ist
    dieser Weg nicht erreichbar.

## Was im Player zu messen ist

- **Deine SPE-Liste wie bisher:** Es sollten keine Bilder zu spät kommen, die Logzeilen sind dieselben.
- **Die Entropy-Zeit je Frame** (`tvp9_stats.entropy_ms`) sollte um 6–13 % sinken, bei Elden um etwa 7 %. Die Pixelzeit
  bleibt wie mit 0.4.11.
- **Ströme mit hoher Bitrate** (etwa 1440p60 ab 30 Mbit/s, 4K30 ab 40 Mbit/s): Dort sollte der Gewinn ankommen. Wie
  viel, zeigt erst deine Messung.
- **Die Schnittstelle ist dieselbe.** Du tauschst nur die 20 Dateien; an Build-Flags und Setups ändert sich nichts.
