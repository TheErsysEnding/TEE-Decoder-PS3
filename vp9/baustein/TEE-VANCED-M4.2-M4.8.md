# Aufträge an TEE Vanced: M4.2 (Anzeige entkoppeln) und M4.8 (Schwellen) – zum Baustein TEE VP9 0.4.0

Stand 26.11.2026. Vom VP9-Projekt (TEE-VP9-SPU-TEST) an die TEE-Vanced-Session. Alle Zahlen sind auf der PS3 gemessen
(<PS3-IP>, RSX im Originaltakt 500/650 MHz, von webMAN vor und nach jedem Lauf gelesen), jedes Bild bitgenau zu
ffmpeg. Quellen in Klammern sind Dateien im VP9-Projekt.

## 1. Was gemessen ist

### Tempo im Modul-Test der Test-App (Bilder/s, so schnell wie möglich, Bilder sofort zurückgegeben)

| Clip | Einstellung | 0.3.2 | 0.4.0 |
|---|---|---:|---:|
| yt_elden 1440p60 (38 Mbit/s) | SPEs allein, 10 Bilder, 5 Tasks | 52,2 | 68,1 |
| yt_elden | **TEE Vanced: 12 Bilder, 5 Tasks, 20 MB Eingabe** | – | **68,0** |
| yt_elden | mit RSX | 59,6 | 70,7 |
| yt_blizzard / confetti / costarica 1440p60 | SPEs allein | 63,0 / 66,5 / 65,5 | 87,0 / 88,5 / 90,5 |
| yt_london4k 4K30 (18 Mbit/s) | SPEs allein, 7/4 | 33,8 | 46,0 |
| yt_forest4k 4K30 (22 Mbit/s) | SPEs allein, 7/4 | 25,5 | 35,5 |
| yt_forest4k | **TEE Vanced: 8 Bilder, 4 Tasks, 10 MB** | – | **35,6** |
| yt_forest4k | **TEE Vanced: 7 Bilder, 4 Tasks, 10 MB** | – | **35,6** |
| yt_forest4k | mit RSX, 6/3 | 28,4 | 34,8 |
| yt_fw4k 4K (52 Mbit/s) | SPEs allein, 7/4 | 14,6 | 17,5 |

(Logs: `results/ps3-161-vp9-20261126-073303.log` für 0.4.0, `results/ps3-161-vp9-20261126-090941.log` für die
TEE-Vanced-Einstellungen, `results/ps3-161-vp9-20261126-012834.log` für 0.3.2.)

### Im Takt mit Anzeige (Takt-Lauf der Test-App: jedes Bild zu seiner Zeit, Bild mit vshow auf dem Fernseher)

| Clip | Einstellung | gezeigt | über 50 ms zu spät | spätestes Bild |
|---|---|---:|---:|---:|
| yt_elden | **TEE Vanced: SPEs allein, 12 Bilder, 5 Tasks, 20 MB**, nie ausgelassen | 60,1/s | 0 | 1 ms |
| yt_elden | mit RSX, nie ausgelassen (3.90) | 60,1/s | 0 | 6 ms |
| yt_elden | 0.3.2 mit RSX (3.79) | – | – | 107 ms |
| yt_forest4k | **TEE Vanced: SPEs allein, 8 Bilder, 4 Tasks, 10 MB**, nie ausgelassen | 30,1/s | 0 | 23 ms |
| yt_forest4k | **TEE Vanced: SPEs allein, 7 Bilder, 4 Tasks, 10 MB**, nie ausgelassen | 30,1/s | 0 | 22 ms |
| yt_forest4k | mit RSX 6/3, nie ausgelassen (3.90) | 30,1/s | 4 | 62 ms |
| yt_forest4k | 0.3.2 mit RSX 6/3 (3.79) | hinter der Uhr: 15,57 s für 14,97 s Video | – | – |
| yt_london4k | SPEs allein 7/4 und mit RSX (3.90) | 30,0/s | 0 | 12 ms |

(Logs: `results/ps3-161-vp9-20261126-091415.log` für die TEE-Vanced-Einstellungen, `results/ps3-161-vp9-20261126-081812.log`
für 3.90. „ON THE SCREEN“: vshow zeichnet jedes Bild zum Bildwechsel auf den Fernseher und gibt es nach dem Umschalten
zurück – also schon so, wie M4.2 es für den Player vorsieht.)

## 2. Wo im Player die 15–20 % verloren gehen

**Was bekannt ist:** TEE Vanced 3.1.1 Test 6, ein Norwegen-Film als 4K30 mit 17,6 Mbit/s, SPEs allein: 23 von 30
Bildern/s geliefert, der Decoder aber 29,5 Frames/s „busy“ (`video-player.c:115-117`). Bei etwa 1,08 Frames je Bild
hatte der Decoder bis zu 15–20 % der Zeit gar keinen SPE-Auftrag. Gemessen ist nicht, warum.

**Die Kandidaten, aus dem Code von TEE Vanced 3.1.1 Test 4 und den Messungen der Test-App:**

1. **Bildpuffer (am wahrscheinlichsten):**
   - Bei 4K hält TEE Vanced bis zu 3 Decoderbilder im Ring (`VP9_SLOTS_4K`). Das gezeigte Bild bleibt für seine
     ganze Standzeit belegt, denn die Oberfläche zeichnet bei jedem Present aus dem Decoderpuffer (`video-player.h`).
   - Der Decoder braucht für zwei Bilder in Arbeit etwa 6 Puffer. Mit 8 Puffern bleiben 2, und die hält der Ring.
   - Die Test-App hat gemessen: 6 statt 7 Puffer kosten im reinen Tempotest 3 %, im Takt mit Anzeige 8 % mit RSX
     und 13 % ohne. Hier zeigt sich der Abstand also.
   - Der Tempotest gibt jedes Bild sofort zurück. Deshalb ist dort 8/4 gleich 7/4 (35,6 / 35,6).
2. **Eingang/Netz:**
   - Der Zuführer hält höchstens 2 s Vorlauf (`VP9_AHEAD_NS`).
   - Stockt der Download, wartet die Entropie-Stufe. Der Decoder ist dann „idle“.
3. **PPU-Last im Player:**
   - Oberfläche, Ton und Netz laufen neben dem Decoder-Thread.
   - Bisher nicht messbar.

**Was 0.4.0 dafür mitbringt:**

- **Toter Referenzpuffer (M4.1):**
  - Fehlt ein Puffer, gibt der Decoder einen frei, den nur ungelesene Schlüsselbild-Plätze halten.
  - Je Decoder wurden in der Test-App 1–5 solche Puffer frei. Das wirkt wie ein Bildpuffer mehr.
- **Tempo-Spielraum:** Der Decoder ist bei 4K 35–40 % schneller.
- **Die Messung im Player, und das ist das Wichtigste:**
  - `tvp9_get_stats` liefert jetzt `wait_buffers_ms` (kein freier Bildpuffer), `wait_input_ms` (nichts zu
    dekodieren, nichts zugeführt), `idle_ms` (keine SPE hatte einen Auftrag), `busy_ms`, `ppu_ms`, `buffer_waits`,
    `refs_freed` und `refs_lost`.
  - Beim Schließen steht dasselbe im Log als `tee_vp9 waits: …` und `tee_vp9 refs: …`.
- **Vorschlag für den Bench:**
  - Alle 5 s und beim Schließen `wait_buffers_ms`, `wait_input_ms`, `idle_ms` und `busy_ms` loggen, dazu shown,
    late und toLow.
  - **Ist `wait_buffers_ms` groß, hilft M4.2. Ist `wait_input_ms` groß, liegt es am Netz/Zuführer. Dann hilft M4.8
    (früher nach unten) oder ein größerer Vorlauf.**

## 3. M4.2 – Anzeige entkoppeln (was im Player anders werden soll)

**Heute:**
- Jedes Present holt ein Bild und zeichnet es aus den Ebenen im Decoderpuffer.
- Das Bild bleibt belegt, bis nach dem Umschalten (DISPLAYING, RETIRING).
- Bei 4K30 liest die RSX dafür 60-mal je Sekunde die 4K-Ebenen aus dem Hauptspeicher.

**Neu:**
1. **Einmal zeichnen:** Jedes neue Bild wird einmal, sobald es fällig ist, in eine eigene 1080p-Fläche im
   RSX-Speicher gezeichnet (YUV nach RGB, verkleinert).
2. **Sofort zurückgeben:** Gleich danach gibt der Player das Decoderbild mit `tvp9_release_picture` zurück. Vorher
   muss eine Back-End-Marke der RSX zeigen, dass das Zeichnen fertig ist. Nicht erst nach dem Umschalten
   zurückgeben.
3. **Zusammensetzen:** Jedes Present setzt das Bild aus dieser Fläche zusammen (Oberfläche, Untertitel, Overlay).
4. **Optional, gegen Ruckler:** Das nächste Bild bis zu einem Bild früher in einen dritten Bildschirmpuffer zeichnen.
   Umgeschaltet wird zum richtigen Bildwechsel vom PPU aus, mit `cellGcmSetFlipImmediate` aus dem Vblank-Handler
   (`cellGcmSetVBlankHandler`).
   - Gemessen in 3.79: Steht das Umschalten in derselben Befehlsschlange wie andere RSX-Arbeit, kam etwa jedes fünfte
     Bild einen Bildwechsel zu spät.
   - Vom Befehl bis zum Umschalten vergingen mit RSX-Vorhersage im Mittel 14 ms, höchstens 29 ms.
   - Mit `vp9-rsx=off` ist der Gewinn kleiner, aber die Oberfläche zeichnet ja auch.

**Warum es hilft:**
- Bei 4K hält der Player dann 1–2 statt bis zu 3 Decoderbilder. Das wirkt wie 1–2 Puffer mehr, etwa so viel wie M4.1.
- Die 4K-Ebenen werden nur noch 30-mal statt 60-mal je Sekunde gelesen.

**Kosten:**
- Eine 1080p-Fläche X8R8G8B8 hat 8,3 MB, zwei gut 16 MB. Das ist RSX-Speicher, kein Hauptspeicher.
- Der Decoder bleibt unverändert, nichts daran ist bitkritisch.

**Regeln für das Teilen der RSX** (`ps3/versions/3.70-vshow/README.md`), solange der RSX-Teil des Decoders an ist:
1. eine Befehlsschlange, eine Sperre: Wer schreibt, hält sie vom ersten Befehl bis zum Flush;
2. vor dem Schreiben Platz schaffen; ist er knapp: Flush, warten, bis die RSX alles gelesen hat, am Anfang neu
   beginnen (nie umbrechen);
3. jede Seite setzt jeden Zustand, den sie braucht; die Anzeige meldet, wann sie gezeichnet hat (Zähler);
4. das Umschalten ohne Warten in der Befehlsschlange; der PPU wartet auf das Umschalten, bevor er in den anderen
   Puffer zeichnet;
5. ein Bild geht erst zurück, wenn es gezeichnet ist. Bei M4.2: nach der Marke des Zeichnens in die Fläche.

**Prüfen:**
- Bildvergleich auf der Konsole: Das Bild ist vor dem Zurückgeben wirklich gelesen.
- Dazu die Zähler aus Teil 2 vorher und nachher: `wait_buffers_ms` sollte deutlich sinken.

## 4. M4.8 – Schwellen nach den neuen Messungen

**Heute** (TEE Vanced 3.1.1 Test 6, `video-player.c`):
- 4K auf den SPEs allein: nach unten bei 16 Mbit/s, nach oben bei 13 Mbit/s (`VP9_DOWN_BPS_4K` / `VP9_UP_BPS_4K`).
- Ein 4K-Schlüsselbild über 1,2 MB geht in 1440p (`VP9_KEY_FRAME_BYTES_4K`).
- 1440p mit RSX nach unten bei 30 Mbit/s.

**Was sich mit 0.4.0 ändert:**

| Clip | Test-App | im Player bei 15–20 % Abstand | 30 fps? |
|---|---:|---:|---|
| Wald (22 Mbit/s) | 35,6 | etwa 28–30 | knapp |
| London (18 Mbit/s) | 46,0 | etwa 37–39 | sicher |
| Norwegen-Film (17,6 Mbit/s) | – | – | sollte halten (3.1.1 hatte schon 29,5 „busy“, jetzt rund 35–40 % mehr) |
| Feuerwerk (52 Mbit/s) | 17,5 | – | bleibt nicht 4K-tauglich |

- Bei 1440p60 hält Elden Ring (38 Mbit/s) mit SPEs allein 68 und mit Anzeige im Takt 60,1. Im Player wären es bei
  15–20 % Abstand etwa 54–58, also knapp unter 60. Die übrigen 1440p-Clips mit 87–91 halten sicher.

**Vorschlag:**
1. **Erst messen, dann die Schwellen heben.** Mit 0.4.0 im Player an den bekannten Videos (Norwegen-Film,
   London-Rain-Walk, eine dichte Wald-Szene, Elden Ring DLC 17:11) die Zähler aus Teil 2 loggen.
2. **4K, SPEs allein:**
   - Ist der Abstand nach M4.2 unter 10 %: nach unten bei etwa 20 Mbit/s, nach oben bei etwa 17 Mbit/s.
   - Ohne M4.2 vorsichtig: 18 und 15 Mbit/s.
   - Die Schwelle gehört zur dichtesten 10-s-Strecke, nicht zum Mittel.
3. **1440p, SPEs allein:** Die Schwelle kann von heute nach oben, auf etwa 33–36 Mbit/s. Elden Ring als
   Prüfstein: Hält es im Player 60 mit `tvp9_skip_before(+100 ms)`?
4. **Schlüsselbild-Grenze 1,2 MB bei 4K:** bleibt. Die Entropie hat bei 4K weiter 2 × 5 MB für die Records eines
   Frames. `entropy_spes = 1` ist bei 4K jetzt beim Öffnen abgewiesen.
5. **`vp9-rsx=off` als Standard:** bleibt richtig. Mit 0.4.0 sind die SPEs allein bei 4K und bei den normalen
   1440p-Clips genauso schnell oder schneller als mit RSX. Nur sehr dichte 1440p-Szenen (Elden Ring 70,7 gegen
   68,1) gewinnen noch etwas. Die RSX bleibt damit frei für die Anzeige (M4.2).
6. **Später:** Neben der Bitrate laufend die Fähigkeit nutzen, also 1000/Entropie-ms und 4000/Pixel-ms aus
   `tvp9_get_stats`, wie die Start-Probe schon.

## 5. Setups (Bilder, Tasks, Eingabe) bei 4K

- **Gemessen** (SPEs allein, Test-App 3.92, Schalter VANCED): Tempo 8/4/10 und 7/4/10 je 35,6 Bilder/s, im Takt mit
  Anzeige beide 30,1 gezeigt/s, kein Bild über 50 ms (spätestens 23 bzw. 22 ms). **In der Test-App bringt der
  8. Puffer nichts mehr; 7 Bilder, 4 Tasks reichen und sparen 17 MB.**
- **Die Bedingung:** vshow gibt das Bild nach dem Umschalten zurück. Der Player hält heute bis zu 3 Decoderbilder im
  Ring und das gezeigte für seine ganze Standzeit, also 1–2 mehr als vshow.
- **Empfehlung:**
  - **ohne M4.2:** 8/4/10 als erstes Setup behalten und mit `wait_buffers_ms` messen;
  - **mit M4.2:** 7/4/10 als erstes Setup, dann sind 17 MB frei, etwa für mehr Eingabe oder den Ton.
- **1440p:** 12 Bilder, 5 Tasks, 20 MB (154 MB) halten Elden Ring mit Anzeige im Takt (60,1 gezeigt/s, spätestens
  1 ms). Im Tempotest sind 12 Bilder gleich 10 Bildern (68,0 gegen 68,1). Die 2 Bilder mehr sind also nur der
  Platz für den Ring des Players.

## 6. Der Rückfall des toten Puffers (M4.1) im Player

- Liest ein Frame einen freigegebenen Platz, kommen bis zum nächsten Schlüsselbild keine Bilder heraus. Es kommt nie
  ein falsches Bild.
- Dazu gibt es eine Logzeile „TEE VP9: frame N reads reference slot S, whose picture buffer was given back …“, und
  `tvp9_stats.refs_lost` steigt.
- Danach gibt dieser Decoder bis zum Schließen keinen Puffer mehr frei.
- **Für den Player:** Kommt länger als etwa 0,5 s kein Bild und `refs_lost` ist gestiegen, zum nächsten
  Schlüsselbild springen oder auf den niedrigeren Stream gehen.
- Bei den 8 YouTube-Testclips (4.721 Inter-Bilder) kam das kein einziges Mal vor.

## 7. Eine Lehre für den eigenen Code des Players

- In 3.82 hat eine Logzeile mit `%.2f` im Decoder-Thread den Heap zerstückelt. Nach einigen Decoder-Öffnungen
  scheiterten große 1-MB-Blöcke mit „no memory“.
- Ursache: newlib legt für die Gleitkomma-Formatierung je Thread eigene Bigints an (`_reent`) und gibt sie beim
  Thread-Ende nie frei.
- Der Baustein formatiert seitdem nur ganze Zahlen.
- **Für TEE Vanced:** In Threads, die enden und neu gestartet werden (z. B. ein Decode-Thread je Video),
  `printf`/`snprintf` mit `%f`/`%e`/`%g` vermeiden. Langlebige Threads sind unkritisch.
