# TEE HEVC – HEVC-Decoder auf den SPEs der PS3

Stand 2.12.2026: Baustein **tee_hevc 0.2.3**, Test-App **TEE HEVC SPU Test** (Titel-ID `TEEHEVC01`). Die technischen
Dokumente auf Englisch: [Aufbau](docs/ARCHITECTURE.md), [Prüfen](docs/TESTING.md), [Messwerte](docs/RESULTS.md),
[Verlauf](docs/HISTORY.md). Pfade im Text gelten ab der Wurzel des Repos.

## Was es ist

- Ein eigener HEVC-Decoder (H.265). Die PPU liest NAL-Einheiten, Parametersätze und Slice-Köpfe und führt POC,
  Referenzlisten, DPB und Ausgabereihenfolge. Die Arbeit machen die SPEs:
  - **Entropy-SPEs** (`spu_entropy`), je Slice-Segment ein Auftrag: CABAC, CTU-Syntax, Bewegungsvektoren (Merge, AMVP,
    TMVP), Boundary Strength. Heraus kommen Records (`hevc/common/hevc_rec.h`).
  - **Pixel-SPEs** (`spu_pixel`), je Bild ein Auftrag: Intra- und Inter-Prädiktion, Transformationen, Deblocking, SAO.
    Heraus kommt das fertige Bild.
- Alle sechs SPEs: am Anfang 1 Entropy + 5 Pixel, danach folgt die Aufteilung der Last des Stroms. Ist eine Seite
  ausgelastet und die andere nicht, pendelt seit 0.2.2 eine SPE zwischen beiden Programmen hin und her, so wie die
  Bilder zwischen den Seiten warten (die Schwenk-SPE, [Aufbau](docs/ARCHITECTURE.md) Abschnitt 9).
- **Bitgenau:** Jedes Bild gleicht der Referenz. Das ist ffmpegs framemd5; wo ffmpeg 9.0.2 abweicht (f08_ctu16,
  f11_culossless), entscheiden Apples VideoToolbox und die MD5-SEIs des Encoders, die beide mit diesem Decoder
  übereinstimmen.
- Ein Mac-Modell aus denselben Quellen (`hevc/common/`, `hevc/mac/`) ist das Orakel: Jedes SPU-Programm wird Byte für
  Byte dagegen geprüft.

## Was es dekodiert und was es ablehnt (Version 1)

- **Dekodiert:** HEVC Main, 8 Bit, 4:2:0, alle Main-Werkzeuge außer Kacheln und abhängigen Slice-Segmenten. Also auch
  WPP, mehrere Slices je Bild, AMP, Transform Skip, gewichtete Prädiktion, Skalierungslisten, PCM, verlustfreie CUs,
  Langzeit-Referenzen und CRA / BLA / RASL / RADL. Bis 4096 × 2304, als Annex-B-Strom in beliebigen Stücken oder als
  MP4/MKV-Samples mit hvcC.
- **Lehnt ab**, mit Fehlermeldung und ohne ein einziges Bild (nie Müll): Main10 und andere Bittiefen, 4:0:0 / 4:2:2 /
  4:4:4 und die Range Extensions, Kacheln (tiles), abhängige Slice-Segmente, Bilder größer als eingestellt, einen DPB,
  der mehr als `pictures − 2` Puffer braucht. `thevc_probe` sagt das schon an den Parametersätzen.

## Tempo auf der Konsole

**Stand 2.12.2026, 11:34.** Baustein 0.2.3 mit dem Pixel-Programm `52213ae57d3139c2` (Strukturrunde, Blatt 1.4.4) und
dem Entropy-Programm `b01f841298bdb2bc` (Entropy-Runde 4, Blatt 1.3.6). Modul-Test, SPEs allein, Originaltakt
GPU 500 / VRAM 650, je Strom die ersten 300 Bilder.

- Zeitlauf: `hevc/results/ps3-hevc-136-timed.log`
- Im Takt des Videos (Anzeige-Thread, 500 ms Startpuffer, höchstens 3 Bilder gehalten):
  `hevc/results/ps3-hevc-136-paced.log`

| Ziel | Rate | Bilder/s: langsamster Strom (Mittel) | hält | im Takt: zu späte Bilder |
|---|---:|---:|---|---|
| 1080p60 | 8 Mbit/s | 127,5 (133,3) | ja | keins |
| 1080p60 | 20 Mbit/s | 87,3 (99,4) | ja | keins |
| 1440p30 | 10 Mbit/s | 82,2 (83,4) | ja | keins |
| 1440p30 | 25 Mbit/s | 58,2 (59,0) | ja | keins |
| 1440p60 | 15 Mbit/s | 85,5 (92,1) | ja | keins |
| 1440p60 | 35 Mbit/s | 65,1 (70,7) | ja | keins |
| 4K30 | 20 Mbit/s | 38,9 (49,8) | ja | keins |
| 4K30 | 50 Mbit/s | 27,1 (35,3) | nein | 300 von 1194, davon 242 beim Wald, höchstens 614,4 ms |
| 4K60 | 30 Mbit/s | 40,0 | nein | 282 von 298 |
| 4K60 | 50 Mbit/s | 33,8 | nein | 284 von 298 |

- **Hält** heißt: Jeder Strom des Ziels schafft im Zeitlauf die Bildrate des Ziels.
- **Bitgenau auf der Konsole:** Der volle Genau-Durchgang mit genau diesem Bau (alle 54 Ströme ganz, 13.222
  Bilder, 11:41 bis 12:13) ist bitgenau: `hevc/results/ps3-hevc-136-exact.log` (`MODULE BITEXACT 54/54`).
- **Gegen 0.2.2** (09:03, Entropy-Runde 3): im Mittel der 24 echten Ströme 4,8 % schneller, über die sechs Ströme, deren
  Entropy-Seite bei 1 + 5 ausgelastet ist, 6,3 %; im Takt bei 4K30 50 Mbit/s 300 statt 376 zu späte Bilder. Gegen den
  Stand von 03:05 (0.2.1) sind es 28,0 %. Die Entropy-SPE braucht je Bild 10,2 bis 12,9 % weniger Zeit (Stufe 1, jeder
  echte Strom: `hevc/results/ps3-hevc-136-stage1.log`). Einzelheiten: [RESULTS.md](docs/RESULTS.md), Abschnitte 3
  und 7.
- **Gegen VP9 0.4.11** (gleicher Inhalt, HEVC als x265-Neukodierung bei ähnlicher Rate): HEVC schafft das 0,68- bis
  0,82-Fache der Bilder/s von VP9 (Blizzard, Elden, London, Wald, Costa Rica 4K60; mit 0.2.2 waren es 0,66 bis 0,78).
  Beim Feuerwerk ist HEVC 2,26-mal so schnell, weil VP9 dort an seiner Entropy-Stufe hängt. Der Kandidat VP9 0.4.12
  schafft im Modul-Test (Teil 1, 5 Clips, jedes Bild bitgenau) bei Elden 86,6 statt 81,3 Bilder/s; verglichen wird
  weiter mit 0.4.11. Einzelheiten: [RESULTS.md](docs/RESULTS.md), Abschnitt 12.
- **Seit dem ersten Modul-Test** (1.12., 21:24) ist der Decoder im Mittel der 24 echten Ströme 3,5-mal so schnell.
- **Laufend:** keine Tempo-Runde. Die Entropy-Runde 4 (Blatt 1.3.6) wartet nur noch auf ihre Durchsicht.

## Bauen

- **PS3:** `sh hevc/ps3/build.sh` (alles neu; `fast`: nur Geändertes; `clean`). Nur mit der Toolchain in `~/ps3dev`
  (ppu-gcc 13, spu-gcc 9.5), das Skript lehnt andere ab. Ergebnis: `hevc/ps3/tee-hevc-spu-test.pkg` und
  `hevc/ps3/build/pkg/USRDIR/EBOOT.BIN`.
- **Baustein:** danach `sh hevc/baustein/make_baustein.sh`, Prüfung mit `node hevc/tools/analyze_module.mjs baustein`
  (`BAUSTEIN OK`).
- **Mac-Modell:** `make -s -C hevc/mac hevcdec-full`.
- **Testströme** liegen nicht im Repo: `sh hevc/tools/make_streams.sh` legt die 54 Ströme mit ihren Referenzen nach
  `$HEVC_STREAMS` (sonst `~/Library/Caches/tee-hevc-streams`), `sh hevc/tools/make_vt_refs.sh` die
  VideoToolbox-Referenzen dazu.

## Prüfen auf dem Mac

Jedes Skript druckt am Ende eine Zeile, die nur bei Erfolg kommt.

| Befehl | prüft | Erfolg |
|---|---|---|
| `node hevc/tools/check_streams.mjs` | die Testströme | `STREAMS OK 54` |
| `node hevc/tools/check_mac.mjs full all` | das Mac-Modell gegen die Referenzen, jede Hash-SEI | `MAC BITEXACT 54/54` |
| `node hevc/tools/check_refuse.mjs` | Main10 und 4:2:2 werden abgelehnt | `REFUSE OK` |
| `node hevc/tools/check_spu_entropy.mjs sim all` | das Entropy-Programm auf dem Mac gegen das Mac-Modell | `SPU RECORDS EQUAL` |
| `node hevc/tools/check_spu_pixel.mjs sim all` | das Pixel-Programm auf dem Mac (mit Alignment-Prüfung) | `SPU PIXELS EQUAL` |
| `node hevc/tools/check_module_mac.mjs all` | der ganze Baustein, SPEs als Prozesse | `MODULE MAC BITEXACT` |
| `node hevc/tools/emu_pixel.mjs feat` / `stubtest` | das Pixel-Programm im SPU-Emulator / die Mac-Ersatz-Intrinsics | `PIXEL EMU FEATURES EQUAL` / `STUB INTRINSICS EQUAL` |
| `sh hevc/tools/rpcs3_run.sh module` | der Baustein in RPCS3 (dort sagen die Zeiten nichts) | `RPCS3 MODULE OK` |

Alle weiteren Prüfungen, der SPU-Emulator und die Orakel des Plans: [TESTING.md](docs/TESTING.md).

## Prüfen auf der Konsole

1. **Ströme hochladen:** `sh hevc/tools/ps3_upload.sh --skip-same <Ströme und Referenzen>` – für Stufe 1 die `.rhash`,
   für Stufe 2 und den Modul-Test die `.framemd5` (dazu `.vt.framemd5` bei f08_ctu16 und f11_culossless).
2. **Flags setzen:** `sh hevc/tools/ps3_flags.sh on MODULE LIMIT300 NOEXACT` (aus: `off NAME`; nur im XMB).
3. **Lauf:** `sh hevc/tools/ps3_cycle.sh --deploy` prüft XMB und Takt, spielt die EBOOT.BIN ein (mit Sicherung), startet
   über webMAN, wartet auf `TEEHEVC RUN END`, beendet die App erst danach, prüft den Takt wieder und legt das Log nach
   `hevc/results/`. Am Ende steht `CONSOLE FREE`.
4. **Auswerten:** `node hevc/tools/analyze_module.mjs exact` und `table` (Stufe 1: `analyze_stage1.mjs exact|table`,
   Stufe 2: `analyze_stage2.mjs pixels|pixeltable`).

Die Adresse der Konsole kommt nur aus `$TEE_PS3_IP` oder `~/.tee-ps3-ip`, nie aus dem Repo.

| Flag | wirkt |
|---|---|
| `STAGE1` | Stufe 1: jedes Slice-Segment auf EINER Entropy-SPE, Record-Hash jedes Bildes gegen den Mac |
| `STAGE2` | Stufe 2: Entropy auf SPE 0, Pixel auf SPE 1, MD5 jedes Bildes gegen die Referenz |
| `MODULE` | Modul-Test: jeder Strom durch tee_hevc auf allen SPEs, ein Zeit- und ein Genau-Durchgang |
| `LIMIT<n>` | höchstens n Bilder je Strom |
| `NOEXACT`, `NOTIMED` | Genau- bzw. Zeit-Durchgang weglassen |
| `PACED`, `PACED<ms>` | Zeit-Durchgang im Takt des Videos mit Anzeige-Thread, zählt zu späte Bilder |
| `SPLIT<e>x<p>`, `AUTO<e>x<p>` | feste bzw. anfängliche Aufteilung der SPEs |
| `BANDS<0/1/2>`, `ROWS<n>`, `PICS<n>`, `FLIGHT<n>`, `SWITCH<n>`, `TRY`, `TRYSWING`, `NOSWING`, `COLWAIT`, `QUEUE1`, `PQUEUE2`, `REFWAIT`, `FIT`, `LENGTH`, `HASHSEI` | Einstellungen des Modul-Tests (`hevc/ps3/source/th_test.h`) |
| `SELFTEST` (oder kein Flag) | Selbsttest der SPE-Plattform auf 1–6 SPEs |

**Regeln für die Konsole:** nur über diese Skripte und aus dem XMB; Originaltakt GPU 500 / VRAM 650 vor und nach jedem
Lauf; Läufe bei der TEE-Vanced-Session ansagen und danach „Konsole frei“ melden; die App nie vor ihrer Endzeile
beenden; nie webMANs `install.ps3`, kein Ausschalten, kein Neustart; bei einem Hänger auslesen, was geht, und TEE
Bescheid geben; höchstens 6 SPEs.

## Der Baustein für Apps

- Ordner `hevc/baustein/tee_hevc/`, gemacht von `make_baustein.sh` (dort nichts von Hand ändern), Prüfsummen in
  `tee_hevc.sha256`. Der Baustein 0.2.3 besteht aus den SPU-Programmen der Läufe ab 11:28: Entropy
  `b01f841298bdb2bc`, Pixel `52213ae57d3139c2` (die Ladesegmente, gehasht wie `.unlazy/hevc/tools/pixel_gain.mjs`);
  `make_baustein.sh` legt sie in `thevc_spu_images.c`. 0.2.2 (Entropy `b9423d10ee2306b4`) trägt den Tag `hevc-0.2.2`.
- **Einbau:** `hevc/baustein/README.md` (Englisch). Die Schnittstelle folgt `tee_vp9.h` Funktion für Funktion
  (`tvp9_` → `thevc_`): `thevc_default`, `thevc_open`, `thevc_feed`, `thevc_get_picture`, `thevc_release_picture`,
  `thevc_flush`, `thevc_end_of_stream`, `thevc_close`, dazu `thevc_probe` und `thevc_copy_i420`.
- **Anders als VP9:** HEVC ordnet um (Bilder kommen in POC-Reihenfolge mit ihrem pts), die Parametersätze von MP4/MKV
  kommen als hvcC-Record beim Öffnen, der Decoder beginnt beim ersten IRAP-Bild, höchstens 3 Bilder gleichzeitig halten.
- **Speicher bei 4K:** 167,8 MB mit 10 Bildpuffern (Voreinstellung), 192,8 MB mit 12 wie im Modul-Test (Log oben:
  `MODULE memory`); die Test-App hat 211 MB.

## Grenzen

- Nur Version 1 (siehe oben): kein Main10, kein 4:2:2 / 4:4:4, keine Kacheln, keine abhängigen Slice-Segmente.
- **Noch nicht in Echtzeit:** 4K30 bei 50 Mbit/s (langsamster Strom: der Wald, 27,1 Bilder/s) und 4K60 bei beiden
  Raten (40,0 und 33,8 Bilder/s); im Takt kommen bei 4K30 50 Mbit/s 300 von 1194 Bildern zu spät, die meisten (242)
  beim Wald.
- Die Schwenk-SPE wechselt ihr Programm oft (im Zeitlauf von 0.2.3 bis zu 60-mal in 300 Bildern). Ein solcher Wechsel
  kostete den Decoder-Thread im Mittel 3,3 ms (0.2.2: 4,9 ms), ein einzelner, protokollierter Wechsel 0,6 bis 0,8 ms;
  woran das liegt, ist noch nicht gemessen ([RESULTS.md](docs/RESULTS.md) Abschnitt 6, [Aufbau](docs/ARCHITECTURE.md)
  Abschnitt 9).
- In der Voreinstellung nimmt er alle sechs SPEs: daneben kein Ton auf einer SPE (cellAdec), nur ein Decoder
  zugleich, TEE VP9 und den TEE Decoder vorher schließen. Ein 7. SPU-Thread hat die Konsole eingefroren.
- **Für TEE Vanced fehlt** die Plattform-Datei für Sonys SDK (`thp_plat_cell.c` nach dem Vorbild von TEE VP9); gebaut
  und gemessen ist alles mit PSL1GHT.
- Kein RSX-Teil: alles läuft auf den SPEs.
- PCM ist eingebaut, aber kein Teststrom enthält es (x265 erzeugt keins).
- Die Logs und Tabellen in `hevc/results/` und der Plan in `.unlazy/` bleiben lokal (`.gitignore`); die Dokumente
  nennen sie, damit man sie auf dem Bau-Mac findet.
