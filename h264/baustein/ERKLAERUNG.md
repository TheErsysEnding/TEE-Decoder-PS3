# TEE Decoder als Baustein – kurz erklärt

## Was ist das?

Dein eigener H.264-Decoder für die SPEs, als fertiges Teil zum Einbauen in Apps. Zuerst ist er für TEE Vanced
gedacht, später für einen Movian-ähnlichen Player oder ein Spiel. Er funktioniert so ähnlich wie der TEE-Live-Baustein:

- Ein Ordner `tee_decoder/` wird mit `install.sh` in die App kopiert.
- Die App ruft ein paar Funktionen auf, alle beginnen mit `tdec_`.
- Die Anleitung für die Claude-Sitzung, die ihn einbaut, steht in `TEE-DECODER-INTEGRATION.md` im Projektordner
  (englisch).

## Was kann er?

- **Inhalt:** YouTube-Videos in H.264 bis 1080p60, so wie YouTube sie als `avc1` liefert, und alles, was x264
  normal erzeugt.
- **Zwei Stufen:**
  - **Stufe 1:** 1 CABAC-SPE + 3 Pixel-SPEs, also 4 SPEs. 2 SPEs bleiben für die App frei, z. B. für den Ton.
    Gemessen: 60 fps bis 16 Mbit/s mit 19–30 % Reserve.
  - **Stufe 2:** 2 + 4, also alle 6 SPEs. 84–92 Bilder/s bei 20 Mbit/s.
  - YouTube liefert 1080p60 mit 3–12 Mbit/s, deshalb ist Stufe 1 die Voreinstellung.
- **Vergleich:** Sonys Decoder (cellVdec), den TEE Vanced bisher nimmt, schafft bei 1080p nur etwa 35 fps.
- **Genauigkeit:** Jedes Bild ist exakt gleich zu ffmpeg. Das ist auf dem Mac, in RPCS3 und auf der Konsole
  geprüft.

## Was kann er nicht?

- Videos mit mehreren Slices pro Bild. Die kommen oft von Kameras und aus TV-Aufnahmen, bei YouTube nicht.
- Interlaced, 10 Bit, 4:2:2 und Baseline-Profil (CAVLC).

In diesen Fällen hält er mit einer klaren Fehlermeldung an. Kaputte Bilder zeigt er nie.

## Und der Ton?

Der Baustein dekodiert nur das Bild. Der Ton bleibt Sache der App.

- **In TEE Vanced ist der Ton schon da und bleibt, wie er ist:**
  - Yo! Player dekodiert den AAC-Ton, auch YouTubes getrennte Tonspur, mit Sonys `cellAdec` auf 1 SPU.
  - Die Tonausgabe gibt den Takt vor. Jedes Bild wird gezeigt, wenn seine Zeit erreicht ist.
- **Lippensynchron:** Dafür bekommt jedes Bild genau den Zeitstempel zurück, mit dem es hineingegeben wurde. Auf
  der Konsole war das bei allen 12 600 Bildern richtig. Das funktioniert also genauso wie heute mit cellVdec.
- **SPEs:** Der Ton belegt 1 SPE. In TEE Vanced kommt deshalb **Stufe 1** zum Einsatz: 4 SPEs für das Bild plus
  1 für den Ton ergibt 5 von 6. Stufe 2 mit allen 6 SPEs geht nicht neben dem Ton-Decoder.
  - Für YouTube reicht Stufe 1, weil 1080p60 dort höchstens etwa 12 Mbit/s hat.
- **Andere Apps** brauchen einen eigenen Ton-Decoder. Der kann auch auf der PPU laufen, die hat Platz, weil das
  Bild auf den SPEs läuft.

## Wie benutzt eine App ihn?

1. **Öffnen:** `tdec_open`. Die SPEs starten.
2. **Füttern:** Ein Thread der App gibt Bild für Bild die Videodaten mit Zeitstempel hinein (`tdec_feed`).
   - Das geht direkt aus einer MP4- oder MKV-Datei: einmal die avcC-Daten, dann die Samples.
   - Es geht auch aus einem .264- oder TS-Stream.
   - Ist der Eingang voll, wartet der Thread kurz und versucht es nochmal.
3. **Bilder holen:** Der Anzeige-Thread holt die Bilder in der richtigen Reihenfolge ab (`tdec_get_picture`).
   - Er malt sie direkt aus dem Speicher des Decoders über den RSX, ohne Kopie.
   - Danach gibt er sie zurück (`tdec_release_picture`).
   - Wer lieber kopiert, nimmt `tdec_copy_i420`.
4. **Spulen:** `tdec_flush`, dann ab einem Keyframe weiter füttern.
5. **Ende:** `tdec_close`. Die SPEs werden wieder frei.

Für TEE Vanced passt das fast eins zu eins auf die Funktionen, mit denen es heute cellVdec benutzt. Die
Tabelle dazu steht in der Anleitung.

## Was ist neu daran (Version 1.3.0)?

- **Daten aus dem Speicher:** Vorher hat der Decoder eine ganze Datei auf einmal gelesen. Jetzt bekommt er die
  Daten Bild für Bild, wie aus dem Netz oder aus einem Demuxer.
- **Mitten im Video anfangen:** Er kann mitten im Video anfangen. Bilder vor dem ersten Keyframe lässt er weg.
- **Zeitstempel:** Jedes Bild kommt mit seinem eigenen Zeitstempel heraus, das ist wichtig für den Ton.
- **Spulen:** vor und zurück geht.
- **Zwei Plattformen:**
  - PSL1GHT, so wie deine Spiele und die Test-App.
  - Sonys Cell SDK, so wie TEE Vanced.
- **Keine SPU-Toolchain nötig:** Die SPU-Programme stecken fertig gebaut im Baustein, genau die gemessenen.
  Eine App braucht keine eigene SPU-Toolchain dafür.
- **Keine Namenskonflikte:** Alle internen Namen sind umbenannt. Es gibt keinen Streit mit Dateien oder
  Funktionen der App.

## Was ist geprüft, was noch nicht?

**Geprüft:**

- **Mac:** Alle Testvideos, bitgenau. Getestet sind:
  - wie aus einer MP4 gefüttert,
  - mit stockendem Nachschub,
  - mit kleinem Eingangspuffer,
  - mit Spulen vor und zurück,
  - mit Start mitten im Video,
  - mit wenig Speicher (66 statt 112 MB).

  Die Zeitstempel stimmen. Geprüft ist der Baustein genau so, wie er in Apps kopiert wird.
- **RPCS3:** Die neue Test-App mit beiden Stufen, dem CABAC-Benchmark und einem 60-Hz-Lauf. Alles bitgenau,
  0 verspätete Bilder.
- **Sonys SDK** (auf deinem Mini-PC, nur kompiliert, nichts installiert): Alle Dateien kompilieren ohne Warnung.
  Ein C++-Programm bindet ihn ein und linkt. Den Testordner habe ich danach wieder gelöscht.

- **Konsole** (7. Nov. 2026):
  - Alle 18 Läufe mit 12 600 Bildern sind gleich zur Referenz, und alle Zeitstempel stimmen.
  - Er ist genauso schnell wie 1.2.1.
  - In jedem grünen 60-Hz-Lauf kam jedes Bild genau pünktlich.
  - Stufe 2 hält bei 20 Mbit/s alle drei Testvideos ohne einen Aussetzer.

**Noch offen:**

- **Cell-SDK-Teil:** Er ist auf der Konsole noch nie gelaufen. Das prüft die erste Sony-SDK-App, also TEE
  Vanced.

## Wo liegt was?

| Was | Wo |
|---|---|
| Der Baustein | `baustein/source/tee_decoder/` |
| Kopieren in eine App | `baustein/install.sh <Quellordner der App>` |
| Anleitung zum Einbauen (englisch) | `TEE-DECODER-INTEGRATION.md` |
| Neu bauen aus dem Projekt | `ps3/build.sh`, dann `tools/make_baustein.sh` |
| Vorbild, wie eine App ihn nutzt | die Test-App: `ps3/source/main.c` und `gfx.c` |
