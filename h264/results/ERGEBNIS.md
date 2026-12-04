# TEE Decoder – erster Echtzeit-Test: Ergebnis

PS3 <PS3-IP>, 6. Nov. 2026. Die Messung lief mit Version 1.0, der Bildtest mit Version 1.0.1, der Stresstest mit Version 1.0.2, der schnellere CABAC-Teil mit den Versionen 1.1.0 und 1.1.1, die Pixelseite mit 1.2.0 und 1.2.1. Gespielt wurde dein Video `97id4jD7keo`, ein 2-Minuten-Ausschnitt von der Festplatte: YouTube-Format 299, 1080p60, H.264 High, 3,6 Mbit/s, 7393 Bilder. Kein Ton, kein Netz.

## Antwort

**Ja. Der eigene Decoder spielt dieses Video in Echtzeit mit 60 Bildern/s ab, und zwar mit 4 SPEs: 1 CABAC-SPE und 3 Pixel-SPEs.**
- Über die ganzen 2 Minuten kam kein Bild zu spät und keines wurde ausgelassen.
- Alle 7393 Bilder sind bit-gleich zu ffmpeg.
- Mit voller Geschwindigkeit schaffen diese 4 SPEs 87 Bilder/s, also 45 % Reserve.

**3 SPEs (1 + 2) reichen für dieses Video nicht sicher.**
- Im Schnitt sind es genau 60,1 Bilder/s.
- In aufwendigeren Stellen sinkt die Rate auf 57–58 Bilder/s, und die Reserve reicht danach nicht zum Aufholen.

**Stresstest mit höheren Bitraten** (Version 1.0.2, eigener Abschnitt weiter unten):
- Bis 12 Mbit/s reichen 4 SPEs (1 + 3).
- Bei 20 Mbit/s braucht es 5 SPEs (2 CABAC + 3 Pixel).
- Alle 21 000 geprüften Bilder sind bit-gleich zur Referenz.

**CABAC schneller** (Versionen 1.1.0 und 1.1.1, eigene Abschnitte weiter unten):
- Die CABAC-SPE ist jetzt 1,26- bis 1,39-mal so schnell wie in 1.0.2, bit-gleich.
- **Stufe 1 (1 + 3, 4 SPEs) hält bei 16 Mbit/s alle drei Testvideos mit 60 Bildern/s.** Das ist nach deiner Erfahrung YouTubes oberes Ende für 1080p60.
- Bei 20 Mbit/s hält Stufe 1 synth und mandel (in 1.2.0 nachgemessen). karts verpasst noch etwa 110 Bilder; dort begrenzt jetzt die Pixelseite.

## Die Läufe

| Lauf | SPEs | Modus | Bilder/s | gezeigt | verspätet | ausgelassen | Prüfung |
|---|---|---|---|---|---|---|---|
| 1+3-60Hz | 1 + 3 | 60-Hz-Takt | **60,0** | 7393 | **0** | **0** | 7393 gleich, 0 abweichend |
| 1+2-60Hz | 1 + 2 | 60-Hz-Takt | 59,7 | 5497 | 2484 | 1896 | 7393 gleich, 0 abweichend |
| 1+1-60Hz | 1 + 1 | 60-Hz-Takt, 1800 Bilder | 30,8 | 1012 | 995 | 788 | 1800 gleich, 0 abweichend |
| 1+3-max | 1 + 3 | volle Geschwindigkeit | **87,2** | – | – | – | – |
| 1+2-max | 1 + 2 | volle Geschwindigkeit | 60,1 | – | – | – | – |
| 1+1-max | 1 + 1 | volle Geschwindigkeit, 1800 Bilder | 30,8 | – | – | – | – |
| 1+4-max | 1 + 4 | volle Geschwindigkeit, 1800 Bilder | **109,9** | – | – | – | 1800 gleich, 0 abweichend |
| photo | 1 + 3 | 60-Hz-Takt, 600 Bilder | 60,4 | 568 | 20 | 32 | aus |

So sind die Spalten zu lesen:
- **„verspätet“** heißt: Das Bild kam nach seinem Austastsignal (vertical blank). Die Zeitachse ist fest, Bild k ist beim Blank v0 + k fällig.
- **„ausgelassen“** heißt: Ein neueres Bild war schon fällig, deshalb wurde dieses nie gezeigt.
- **Im Lauf „photo“** kommen die Aussetzer allein vom Bildschirmfoto: Der PPU liest dabei Videospeicher und hält die Anzeige kurz an.

Insgesamt hat die Prüfung 18 386 Bilder gegen die Referenz verglichen (7393 + 7393 + 1800 + 1800), keines wich ab.

**Warum 1 + 2 nicht reicht.** Die Rate im 60-Hz-Lauf, je 10 Sekunden:
- **Bis Sekunde 50:** 2 Pixel-SPEs schaffen 59,4–61,3 Bilder/s, nichts fällt aus.
- **Sekunde 50 bis 70:** eine aufwendigere Stelle, dort sind es nur 57,1 und 58,6 Bilder/s. Der Decoder fällt hinter den Takt zurück.
- **Danach:** wieder 60,4–60,7 Bilder/s. Das ist zu wenig über den 59,87 Hz der Anzeige, um aufzuholen. Ab da wird bis zum Ende etwa jedes zweite Bild ausgelassen und jedes andere kommt zu spät.

**Wo 1 + 4 an seine Grenze kommt:** Bei 110 Bildern/s ist die CABAC-SPE zu 97 % ausgelastet und wird damit selbst zum Engpass.

## Auslastung der SPEs (Lauf 1+3-60Hz)

| SPE | Aufgabe | Jobs | ausgelastet (Anteil der 123,3 s) | davon Warten |
|---|---|---|---|---|
| 0 | CABAC | 7393 | 51,3 % | 0,0 % |
| 1 | Pixel | 3400 | 90,3 % | 0,0 % |
| 2 | Pixel | 2476 | 67,7 % | 0,0 % |
| 3 | Pixel | 1517 | 41,9 % | 0,0 % |

- **Verteilung:** Der Decoder gibt das nächste Bild immer der ersten freien Pixel-SPE. Deshalb arbeitet SPE 1 am meisten.
- **Arbeit in SPEs gerechnet:** Zusammen sind es 2,0 Pixel-SPEs und 0,51 CABAC-SPE, also rund **2,5 SPEs Arbeit für 60 Bilder/s**.
- **Warten auf Referenzzeilen:** Pixel-SPEs warten praktisch nie auf die Zeilen ihrer Referenzbilder, im Höchstfall 0,3 %. Die bildweise Verteilung kostet also so gut wie nichts.
- **Vorsprung der CABAC-SPE:** Sie ist im Mittel 390 ms (gut 23 Bilder) vor der Pixelseite. Das fängt die IDR-Bilder locker ab.

## Zeit pro Stufe, je Bild auf einer SPE (Lauf 1+3-60Hz)

| | P | B | I (IDR) | alle | 99 %-Wert | schlechtestes |
|---|---|---|---|---|---|---|
| CABAC (ms) | 8,39 | 8,46 | 39,97 | 8,56 | 12,81 | 64,57 |
| Pixelseite (ms) | 32,32 | 34,03 | 46,26 | 33,34 | 37,96 | 48,53 |

**CABAC.** Die IDR-Bilder brauchen im Mittel 40 ms und höchstens 65 ms, also 2,4 bis 3,9 Bildzeiten. Geschätzt waren 65–118 ms.

**Pixelseite**, ms pro Bild:

| Teil | ms |
|---|---|
| Stufe A (Bewegungsvektoren, Direct-Modi, MC-Plan) | 9,84 |
| Bewegungskompensation | 6,15 |
| Residuum (IDCT) | 2,68 |
| Zeilen-DMA fürs Deblocking | 2,51 |
| Deblocking-Stärken | 2,46 |
| Deblocking-Filter | 2,12 |
| MB-Puffer | 2,06 |
| Records lesen | 1,25 |
| Warten auf Referenzblöcke | 0,51 |
| Intra | 0,45 |
| Ränder | 0,20 |
| Warten auf Referenzzeilen | 0,00 |

Rund 3 ms gehen auf Schleifen und Verwaltung zwischen den gemessenen Teilen.

- **Vergleich mit der Schätzung:** Geschätzt hatte ich etwa 21 ms. Die Mac-Zeiten haben die Konsole hier zu gut aussehen lassen.
- **Vergleich mit dem Pixeltest** (35,5 ms bei 8 Mbit/s):
  - Dieser Stream ist leichter.
  - Dafür kostet das zeilenweise Deblocking 2,5 ms DMA. Im Pixeltest waren es für Referenzblöcke und Deblocking zusammen 1,3 ms.
- **Bei mehr Pixel-SPEs** steigt die Zeit pro Bild leicht, durch mehr DMA auf dem Speicherbus:
  - Auf denselben ersten 1800 Bildern: 32,4 ms mit einer, 36,2 ms mit vier Pixel-SPEs.
  - Über den ganzen Stream bei voller Geschwindigkeit: 33,2 ms mit zwei, 34,4 ms mit drei.

## Die Anzeige: der grüne Bildschirm, behoben in 1.0.1

Du hast in Version 1.0 am Anfang jedes Laufs kurz das richtige Bild gesehen, danach nur Grün. Das Bildschirmfoto von der Konsole bestätigt es: Es ist durchgehend RGB (0, 77, 0). Genau diese Farbe kommt heraus, wenn alle drei Texturen (Y, Cb, Cr) 0 liefern.

- **Ursache:** Die Textur- und Shader-Einstellungen wurden nur einmal pro Lauf gesetzt. Der RSX behält sie aber nicht über die Bildwechsel. RPCS3 zeigt dasselbe.
- **Warum ich es übersehen hatte:** Mein früheres RPCS3-Foto stammte noch aus der Fassung, die alles pro Bild setzte.
- **Korrektur in 1.0.1:** Alles wird für jedes Bild neu gesetzt, das sind 1,2 KB Befehle pro Bild. Der Befehlspuffer wurde auf 16 MB vergrößert, damit ein ganzer Lauf hineinpasst.

**Kurzer Bildtest mit 1.0.1 auf der Konsole** (6. Nov. 2026, 19:44, `results/display-check/`):
- **Lauf 1+3-60Hz, 1800 Bilder:** 60,1 Bilder/s, 1800 gezeigt, 0 verspätet, 0 ausgelassen, alle 1800 gleich zur Referenz. Die Zeiten pro Bild sind wie in der großen Messung (CABAC 8,8 ms, Pixelseite 33,7 ms). Das Setzen der Einstellungen pro Bild kostet also nichts Messbares.
- **Bildschirmfoto nach 300 Bildern:** Es ist das richtige Bild, mit 40,4 dB gegenüber ffmpegs BT.709-Umrechnung und im Mittel gut 1 Stufe Abweichung. Der Rest kommt von der anderen Chroma-Interpolation. Das Foto liegt in `results/display-check/console_snapshot_out300.png`.
- **Im Foto-Lauf** kamen 23 Bilder zu spät und 36 wurden ausgelassen. Das kommt allein vom Foto: Der PPU liest dabei Videospeicher und hält die Anzeige kurz an.

**Was das Grün in 1.0 nicht berührt:**
- **Die Messung:** Bildwechsel, Takt und Zählung liefen normal, nur der Inhalt war grün.
- **Die Prüfung:** Sie hasht die dekodierten Bilder direkt.

## Stresstest: 8, 12 und 20 Mbit/s (Version 1.0.2)

PS3 <PS3-IP>, 6. Nov. 2026, 20:40: ein App-Start mit 30 Läufen, knapp 6 Minuten.

**Die Testvideos** kommen aus dem CABAC-Test:
- karts, synth und mandel, jedes mit 8, 12 und 20 Mbit/s.
- Alle in 1080p60, H.264 High, mit 4 Referenzen, B-Pyramide, gewichteter Vorhersage und einem IDR-Bild alle 2 Sekunden.
- karts hat 900 Bilder, synth und mandel je 600.

Jeder Lauf hat jedes Bild mit der ffmpeg-Referenz verglichen.

**Ergebnis:**
- **Bis 12 Mbit/s reichen 4 SPEs (1 + 3).** In allen sechs 60-Hz-Läufen mit 8 und 12 Mbit/s kam kein Bild zu spät und keines wurde ausgelassen.
- **Bei 20 Mbit/s reichen 4 SPEs nicht sicher.**
  - karts und synth schaffen mit 1 + 3 nur 53 Bilder/s; 490 bzw. 432 Bilder kamen zu spät.
  - mandel schafft es knapp.
- **Mit 5 SPEs (2 + 3) laufen auch alle drei 20-Mbit/s-Videos mit 60 Bildern/s,** ohne verspätete oder ausgelassene Bilder. Die Reserve ist aber klein: Mit voller Geschwindigkeit sind es 67–70 Bilder/s.
- **6 SPEs (2 + 4)** schaffen bei 20 Mbit/s 82–87 Bilder/s.
- **Prüfung:** 21 000 Bilder in 30 Läufen, alle bit-gleich zur Referenz.

| Video | Mbit/s | 1+3, 60 Hz: verspätet / ausgelassen | 1+3 max | 2+3, 60 Hz: verspätet / ausgelassen | 2+3 max | 2+4 max |
|---|---|---|---|---|---|---|
| karts | 7,7 | **0 / 0** | 73,7 | – | – | – |
| synth | 8,0 | **0 / 0** | 81,3 | – | – | – |
| mandel | 8,1 | **0 / 0** | 72,3 | – | – | – |
| karts | 11,6 | **0 / 0** | 67,6 | – | 71,3 | – |
| synth | 11,9 | **0 / 0** | 77,4 | – | 78,0 | – |
| mandel | 12,2 | **0 / 0** | 71,5 | – | 71,5 | – |
| karts | 19,2 | 490 / 311 | 53,1 | **0 / 0** | 66,9 | 81,8 |
| synth | 20,0 | 432 / 126 | 53,4 | **0 / 0** | 69,9 | 85,2 |
| mandel | 20,0 | **0 / 0** | 66,2 | **0 / 0** | 70,4 | 86,7 |

So ist die Tabelle zu lesen:
- **„max“** ist volle Geschwindigkeit, in Bildern/s.
- **„–“** heißt: nicht gemessen.
- **Die Mbit/s** sind aus Dateigröße und Bildzahl gerechnet.

**Zeit pro Bild auf einer SPE** (aus den 60-Hz-Läufen mit 1 + 3; jeder Lauf eines Videos macht dieselbe Arbeit):

| Video | Mbit/s | CABAC, alle Bilder (ms) | CABAC, I-Bilder: Mittel / max (ms) | Pixelseite (ms) | SPE-Arbeit für 60 Bilder/s |
|---|---|---|---|---|---|
| karts | 7,7 | 9,37 | 53,8 / 74,4 | 40,1 | 3,0 |
| synth | 8,0 | 7,58 | 24,3 / 28,1 | 35,7 | 2,6 |
| mandel | 8,1 | 8,33 | 30,7 / 35,2 | 41,4 | 3,0 |
| karts | 11,6 | 11,92 | 67,2 / 91,6 | 41,6 | 3,2 |
| synth | 11,9 | 11,41 | 45,0 / 65,7 | 37,6 | 2,9 |
| mandel | 12,2 | 10,68 | 34,5 / 39,7 | 41,9 | 3,2 |
| karts | 19,2 | 16,50 | 87,6 / 114,7 | 44,2 | 3,6 |
| synth | 20,0 | 18,60 | 96,0 / 102,8 | 41,7 | 3,6 |
| mandel | 20,0 | 14,97 | 41,9 / 48,4 | 42,7 | 3,5 |

**Warum 1 + 3 bei 20 Mbit/s nicht reicht:** Engpass ist die eine CABAC-SPE.
- **synth:** Sie braucht im Mittel 18,6 ms pro Bild und ist zu 100 % ausgelastet. Mehr als 54 Bilder/s gehen damit nicht.
- **karts:** Im Mittel sind es 16,5 ms, rechnerisch also 61 Bilder/s. Aber I-Bilder brauchen bis 115 ms, also 7 Bildzeiten.
  - In leichten Stellen ist die CABAC-SPE 24 Bilder voraus. Mehr erlaubt der Decoder nicht, also wartet sie dort (12 % der Zeit).
  - In schweren Stellen warten dann die Pixel-SPEs auf sie.
  - Zusammen ergibt das 53 Bilder/s.
- **mandel:** Die I-Bilder sind billiger (höchstens 48 ms). Mit 15,0 ms im Mittel reicht eine CABAC-SPE gerade noch.

**Weitere Beobachtungen:**
- **Pixelseite:** Bei diesen Testvideos braucht sie 36–44 ms pro Bild, mehr als bei deinem Video (33 ms). 3 Pixel-SPEs schaffen damit höchstens 68–83 Bilder/s. Bei 8 Mbit/s sind sie der Engpass.
- **Knappster Fall mit 4 SPEs: karts mit 12 Mbit/s.**
  - Mit voller Geschwindigkeit sinkt die Rate in der schwierigsten Sekunde auf 52 Bilder/s (60 Bilder in Folge, gemessen am Ende der Pixelseite).
  - Im 60-Hz-Lauf fängt der Vorsprung der CABAC-SPE das ab: 0 verspätet.
- **Mit 4 Pixel-SPEs wird jede einzelne langsamer,** bei karts mit 20 Mbit/s 47,9 statt 44,5 ms pro Bild. Grund ist der vollere Speicherbus:
  - Warten auf DMA: 3,4 statt 1,6 ms.
  - Warten auf Referenzzeilen: 1,0 statt 0,1 ms.
- **Mehrere Streams pro Start (neu in 1.0.2):**
  - Die Bildpuffer (65 MB) werden einmal angelegt und bleiben für den RSX gemappt.
  - Mit dem größten Stream (36 MB) waren noch 51 MB Speicher frei.

**Was das für TEE Vanced heißt:**
- **Dein Video** hat 3,6 Mbit/s, in der stärksten Sekunde 6,8 Mbit/s. Bis 12 Mbit/s haben 4 SPEs in allen Tests gehalten.
- **YouTube** liefert 1080p60 in H.264 nach meiner Kenntnis meist mit deutlich weniger als 12 Mbit/s. 1 + 3 reicht also.
- **Wo die Grenze liegt** zwischen 12 und 20 Mbit/s, ist nicht gemessen. Nach den CABAC-Zeiten schätze ich sie auf etwa 15 Mbit/s, je nach Inhalt.
- **Für Videos darüber** kann der Player auf 2 + 3 umschalten. Das hat bei 20 Mbit/s gehalten.

## CABAC schneller (Version 1.1.0)

PS3 <PS3-IP>, 6. Nov. 2026, 22:02: ein App-Start, knapp 4 Minuten.

**Was geändert ist** (`common/cabac_slice.c`, nur der Rechenweg, die Ausgabe ist dieselbe):
- Jeder Kontext zeigt direkt auf seine Tabellenzeile. Eine Entscheidung braucht keine Index-Rechnung mehr und läuft ohne Verzweigung.
- Die Signifikanz-Karten (4×4 und 8×8) laden den nächsten Kontext schon einen Schritt vorher.
- Die Level-Präfixe halten ihren Kontext im Register.
- Pro Makroblock gibt es keine Divisionen mehr.
- Die alte Fassung (1.0.2) liegt eingefroren in `ps3/spu_cabac/v0`.

**So wurde gemessen:** Ein neuer Benchmark-Lauf gibt jedes Bild gleichzeitig an drei SPEs:
- die alte Fassung,
- die neue,
- die neue mit Zeitmessung pro Teil.

Die App vergleicht die Ausgaben Byte für Byte; die der alten Fassung prüft sie zusätzlich gegen die Mac-Referenz des CABAC-Tests.

**Ergebnis:**
- **Die neue Fassung ist 12–23 % schneller**, im Mittel etwa 16 %.
- **Alle 6480 Bilder des Benchmarks sind gleich**, in allen drei Fassungen und gegen die Mac-Referenz.
- **Die 4200 Bilder der Decoder-Läufe** mit dem neuen CABAC sind alle gleich zur ffmpeg-Referenz.

| Video | ms pro Bild alt | neu | schneller | I-Bild, schlechtestes: alt / neu |
|---|---|---|---|---|
| karts 8 Mbit/s | 9,37 | 8,33 | 1,12× | 74,4 / 60,5 |
| synth 8 Mbit/s | 7,58 | 6,44 | 1,18× | 28,1 / 23,9 |
| mandel 8 Mbit/s | 8,33 | 7,12 | 1,17× | 35,2 / 29,4 |
| karts 12 Mbit/s | 11,92 | 10,53 | 1,13× | 91,6 / 74,5 |
| synth 12 Mbit/s | 11,41 | 9,84 | 1,16× | 65,7 / 53,0 |
| mandel 12 Mbit/s | 10,68 | 9,03 | 1,18× | 39,7 / 33,1 |
| karts 20 Mbit/s | 16,49 | 14,35 | 1,15× | 114,7 / 93,6 |
| synth 20 Mbit/s | 18,60 | 16,18 | 1,15× | 102,8 / 81,1 |
| mandel 20 Mbit/s | 14,97 | 12,56 | 1,19× | 48,4 / 40,4 |
| verify_allparts (alle Partitionen) | 82,07 | 66,47 | 1,23× | 157,5 / 122,9 |
| verify_lowqp (sehr niedrige QP) | 61,21 | 51,40 | 1,19× | 114,1 / 92,6 |

**Wo die Zeit jetzt bleibt** (neue Fassung, Anteile an der Zeit pro Bild):

| Video | Koeffizienten (Residuum) | Bewegungs-Syntax (Referenzen, MVDs) | übrige Makroblock-Syntax |
|---|---|---|---|
| 8 Mbit/s | 23–37 % | 17–29 % | 29–35 % |
| 12 Mbit/s | 30–42 % | 19–29 % | 27–31 % |
| 20 Mbit/s | 40–51 % | 18–27 % | 22–26 % |

**Stufe 1 (1 CABAC + 3 Pixel) bei 20 Mbit/s mit dem neuen CABAC:**

| Video | 60-Hz-Lauf vorher (1.0.2) | 60-Hz-Lauf jetzt | volle Geschwindigkeit vorher / jetzt |
|---|---|---|---|
| synth | 432 verspätet, 126 ausgelassen | **0 / 0** | 53,4 / 61,3 Bilder/s |
| mandel | 0 / 0 | **0 / 0** | 66,2 / 70,4 Bilder/s |
| karts | 490 verspätet, 311 ausgelassen | 343 verspätet, 241 ausgelassen | 53,1 / 58,4 Bilder/s |

**Warum karts noch nicht reicht:** Bei karts sind beide Seiten knapp; die CABAC-SPE ist rechnerisch für 70 Bilder/s gut, die Pixel-SPEs für 68.
- Die CABAC-SPE steht 16 % der Zeit, weil sie die Grenze von 24 Bildern Vorlauf erreicht.
- In schweren Stellen warten dann die Pixel-SPEs auf sie.
- Ein größerer Vorlauf (48 Bilder, 64 MB für die Records) könnte das schon lösen. Das ist noch nicht gemessen.

**Einordnung:** Ich hatte mehr erwartet. Mein grobes Zeitmodell versprach für die heißeste Schleife etwa 30 % weniger Takte.
- Auf der SPU zählt die Reihenfolge der Befehle sehr, und spu-gcc ordnet sie nicht optimal.
- Der größere Teil der Zeit steckt inzwischen außerhalb der Koeffizienten-Schleifen.

Rohdaten: `results/cabac/decoder-20261106-220231.log`. Tabellen: `results/cabac/bench-console-1.1.0.md` und `results/cabac/decoder-runs-console-1.1.0.md`. Der gemessene Quelltext: `results/cabac/cabac_slice-1.1.0-measured.c`.

## CABAC Runde 2 (Version 1.1.1)

PS3 <PS3-IP>, 6. Nov. 2026, 22:31: ein App-Start, gut 5 Minuten.

**Was dazukam** (wieder nur der Rechenweg, die Ausgabe ist dieselbe):
- **Bewegungsvektor-Felder:** Sie werden mit einer Maske in einem Schritt gefüllt statt mit bis zu 16 einzelnen Bytes.
- **Nachbar-Info:** Sie entsteht mit Shuffles.
- **Kopf jedes Makroblocks:** Er wird in Registern gebaut und einmal geschrieben statt Feld für Feld.
- **Rechenkern:** Er bleibt für das ganze Bild in Registern.
- **Neue Testvideos mit 16 Mbit/s** (karts, synth, mandel; `tools/make_streams16.sh`), weil YouTube in 1080p60 nach deiner Erfahrung darunter bleibt. Alle Bilder sind gleich zu ffmpeg geprüft.

**Ergebnis: Der CABAC-Teil ist jetzt 1,26- bis 1,39-mal so schnell wie in 1.0.2,** im Mittel etwa 1,36-mal. Nach Runde 1 war es 1,16-mal.
- Alle Benchmark-Bilder sind gleich, in allen drei Fassungen und gegen die Mac-Referenz.
- Alle Bilder der Decoder-Läufe sind gleich zur ffmpeg-Referenz.

| Video | ms pro Bild: 1.0.2 | Runde 1 | Runde 2 | schneller als 1.0.2 |
|---|---|---|---|---|
| karts 8 Mbit/s | 9,37 | 8,33 | 6,75 | 1,39× |
| synth 8 Mbit/s | 7,58 | 6,44 | 5,61 | 1,35× |
| mandel 8 Mbit/s | 8,33 | 7,12 | 6,02 | 1,38× |
| karts 12 Mbit/s | 11,92 | 10,53 | 8,75 | 1,36× |
| synth 12 Mbit/s | 11,41 | 9,84 | 8,25 | 1,38× |
| mandel 12 Mbit/s | 10,68 | 9,03 | 7,78 | 1,37× |
| karts 16 Mbit/s | 14,28 | – | 10,61 | 1,35× |
| synth 16 Mbit/s | 15,38 | – | 11,07 | 1,39× |
| mandel 16 Mbit/s | 12,90 | – | 9,47 | 1,36× |
| karts 20 Mbit/s | 16,49 | 14,35 | 12,37 | 1,33× |

Die schlimmsten I-Bilder: bei 16 Mbit/s 84 statt 104 ms, bei 20 Mbit/s (karts) 92 statt 115 ms.

**Stufe 1 (1 CABAC + 3 Pixel) bei 16 Mbit/s: alle drei Videos halten 60 Bilder/s.**

| Video | 60-Hz-Lauf: verspätet / ausgelassen | volle Geschwindigkeit | CABAC-SPE ausgelastet | Pixel-SPEs ausgelastet |
|---|---|---|---|---|
| karts 16 Mbit/s | **0 / 0** | 68,9 Bilder/s | 64 % | 86 % |
| synth 16 Mbit/s | **0 / 0** | 73,5 Bilder/s | 66 % | 80 % |
| mandel 16 Mbit/s | **0 / 0** | 70,9 Bilder/s | 57 % | 85 % |

**Stufe 1 bei 20 Mbit/s, karts:**
- Jetzt 106 verspätet und 82 ausgelassen (Runde 1: 343 / 241, Version 1.0.2: 490 / 311).
- Der doppelte Vorlauf (48 Bilder) ändert nichts mehr, weil die CABAC-SPE nicht mehr der Engpass ist: Sie ist zu 74 % ausgelastet, die Pixel-SPEs zu 88 %.
- **Bei 20 Mbit/s begrenzt jetzt die Pixelseite:** 44 ms pro Bild, also höchstens 68 Bilder/s mit 3 Pixel-SPEs.

synth und mandel mit 20 Mbit/s wurden in diesem Lauf versehentlich nicht gemessen:
- Die Konfiguration hatte 14 Streams, die App nahm aber nur 12. Die letzten Läufe spielten deshalb noch einmal karts.
- Behoben ist das in der App: jetzt bis 24 Streams, und zu viele bricht sie mit einer Meldung ab, statt still einen anderen Stream zu nehmen.
- Beide hielten schon mit dem langsameren CABAC aus Runde 1.

**Wo die Zeit jetzt bleibt** (16–20 Mbit/s):
- Koeffizienten: 41–54 %.
- Bewegungs-Syntax: 14–24 %.
- Übrige Makroblock-Syntax: 21–24 %.

Die gut 0,3 ms pro Bild außerhalb der Makroblöcke sind fast ganz die Zeitmessung selbst; vor und nach der Makroblock-Schleife vergehen nur 0,01 ms.

Rohdaten: `results/cabac/decoder-20261106-223130.log`. Tabellen: `results/cabac/bench-console-1.1.1.md` und `results/cabac/decoder-runs-console-1.1.1.md`. Quelltext: `results/cabac/cabac_slice-1.1.1-measured.c`.

## Pixelseite Runde 1 (Version 1.2.0)

PS3 <PS3-IP>, 6. Nov. 2026, 22:59: 15 Decoder-Läufe mit den 16- und 20-Mbit/s-Videos.

**Was geändert ist:**
- **Deblocking doppelt gepuffert:** Bisher wurde jeder Block einer Bildzeile geladen, gefiltert und zurückgeschrieben, und jedes Mal wartete die SPU auf den Speicher. Jetzt kommt der nächste Block herein und der vorige hinaus, während einer gefiltert wird.
- **Zeitmessung in Stufe A pro Makroblock-Art:** Damit sehe ich, wo die Bewegungsvektoren ihre Zeit brauchen.

**Ergebnis Deblocking:** Die Wartezeit fürs Deblocking sinkt von etwa 3,1 auf 1,7–2,0 ms pro Bild. Die ganze Pixelseite wird dadurch nur 0,4–0,8 ms schneller (1–2 %), denn die neuen Messpunkte kosten selbst etwas.

| Video | Pixelseite ms pro Bild vorher → jetzt | davon Deblocking-DMA |
|---|---|---|
| karts 16 Mbit/s | 43,18 → 42,65 | 3,09 → 1,99 |
| synth 16 Mbit/s | 40,17 → 39,35 | 3,07 → 1,70 |
| mandel 16 Mbit/s | 42,02 → 41,31 | 3,11 → 1,77 |
| karts 20 Mbit/s | 44,30 → 43,86 | 3,04 → 1,96 |

Alle Bilder sind gleich zur Referenz.

**Stufe 1 (1 + 3) und Stufe 2 (2 + 4) jetzt:**

| Video | Stufe 1, 60 Hz: verspätet / ausgelassen | Stufe 1 max | Stufe 2 max |
|---|---|---|---|
| karts 16 Mbit/s | **0 / 0** | 69,8 Bilder/s | – |
| synth 16 Mbit/s | **0 / 0** | 75,0 | – |
| mandel 16 Mbit/s | **0 / 0** | 72,1 | – |
| karts 20 Mbit/s | 109 / 83 | 64,7 | 83,2 |
| synth 20 Mbit/s | **0 / 0** | 70,6 | 87,4 |
| mandel 20 Mbit/s | **0 / 0** | 71,6 | 87,8 |

Damit ist auch nachgemessen: Stufe 1 hält synth und mandel mit 20 Mbit/s.

**Wo Stufe A ihre Zeit braucht** (Bewegungsvektoren, SPU-Takte pro Makroblock):

| Makroblock-Art | Takte pro Makroblock | Anteil an Stufe A |
|---|---|---|
| P_Skip | 850–1020 | klein |
| B_Skip / B_Direct_16x16 | **2800–3000** | bei mandel 3,6 ms pro Bild |
| 16×16, 16×8, 8×16 | 1460–2000 | 1,2–2,3 ms pro Bild |
| 8×8 | 7400–7700 | 0,5–1,5 ms pro Bild |

Die Wartezeiten auf das Bewegungsfeld des Referenzbilds sind vernachlässigbar (0,04–0,14 ms pro Bild).

**Folgerung:** B-Direct ist der teuerste häufige Fall. Er ruft zweimal die allgemeine Nachbarsuche auf, rechnet die Vorhersage mit vielen Verzweigungen und prüft vier Blöcke des Referenzbilds einzeln. Eine Fassung, die den häufigen 16×16-Fall ohne Aufrufe und Verzweigungen rechnet, sollte hier am meisten bringen. Danach kommen der MC-Plan (3,5–4,6 ms pro Bild) und die 16×16-Partitionen.

Rohdaten: `results/pixel/decoder-20261106-225918.log`. Tabelle: `results/pixel/decoder-runs-console-1.2.0.md`.

## Pixelseite Runde 2: Stufe A (Version 1.2.1)

PS3 <PS3-IP>, 6. Nov. 2026, 23:21: dieselben 15 Läufe wie in Runde 1.

**Was geändert ist:**
- **B-Skip/B-Direct (16×16):** Ein eigener schneller Weg liest die Nachbarn beider Listen einmal, ohne Funktionsaufrufe. Referenz, Vorhersage und die Prüfung der vier Blöcke im Referenzbild laufen mit Auswahl-Befehlen statt Verzweigungen. Der seltene Fall, dass die Bewegung pro 8×8-Block verschieden ist, geht weiter den alten Weg.
- **P_Skip und die 16×16-Vorhersage:** Sie nutzen denselben schnellen Weg.
- **MC-Plan:**
  - Die Grenzen der Referenzblöcke werden ohne Verzweigungen geklemmt.
  - Die Prüfung, ob das Referenzbild schon so weit ist, ruft nur noch eine Funktion auf, wenn es nötig ist.

**Ergebnis: Die Pixelseite ist 1,2–1,9 ms pro Bild schneller (3,5–4,7 %).** Alle Bilder sind gleich zur Referenz.

| Lauf (volle Geschwindigkeit) | Pixelseite ms pro Bild | Stufe A | Bilder/s Runde 1 → 2 |
|---|---|---|---|
| karts 16 Mbit/s, Stufe 1 | 42,65 → 41,18 | 13,2 → 11,1 | 69,8 → 71,6 |
| synth 16 Mbit/s, Stufe 1 | 39,35 → 37,90 | 10,9 → 9,1 | 75,0 → 77,9 |
| mandel 16 Mbit/s, Stufe 1 | 41,31 → 39,37 | 12,7 → 10,1 | 72,1 → 75,6 |
| karts 20 Mbit/s, Stufe 1 | 43,86 → 42,36 | 13,8 → 11,7 | 64,7 → 65,6 |
| synth 20 Mbit/s, Stufe 1 | 41,44 → 40,00 | 11,4 → 9,7 | 70,6 → 72,9 |
| mandel 20 Mbit/s, Stufe 1 | 41,62 → 39,70 | 12,7 → 10,2 | 71,6 → 75,0 |
| karts 20 Mbit/s, Stufe 2 | 47,18 → 46,38 | 13,9 → 11,7 | 83,2 → 84,6 |
| synth 20 Mbit/s, Stufe 2 | 44,62 → 43,44 | 11,4 → 9,7 | 87,4 → 89,7 |
| mandel 20 Mbit/s, Stufe 2 | 44,50 → 42,68 | 12,8 → 10,2 | 87,8 → 91,6 |

**Takte pro Makroblock in den Bewegungsvektoren:**
- **P_Skip:** 850–1020 → 453, also halbiert.
- **B-Direct:** 2800–3000 → 1725–1850, gut ein Drittel weniger.
- **16×16, 16×8, 8×16:** 1460–2000 → 1025–1730.
- **8×8:** unverändert etwa 7500; daran habe ich noch nichts gemacht.

**Stufe 1 im 60-Hz-Lauf:**
- Bei 16 Mbit/s halten alle drei Videos weiter, jetzt mit 19–30 % Reserve (71,6–77,9 Bilder/s).
- Bei 20 Mbit/s halten synth und mandel. karts verpasst noch 104 Bilder; dafür fehlen der Pixelseite etwa 10 %.

**Seit Beginn der Pixel-Arbeit** (1.1.1 → 1.2.1) ist die Pixelseite 4,6–6,3 % schneller. Am meisten bleibt jetzt in:
- MC: 8,3–9,7 ms.
- Deblocking-Filter: 3,0–4,8 ms.
- MC-Plan: 3,1–3,9 ms.
- Stärken: 2,5 ms.
- Residuum: 3,4–3,9 ms.
- 8×8-Makroblöcke: bis 1,5 ms.

Rohdaten: `results/pixel/decoder-20261106-232123.log`. Tabelle: `results/pixel/decoder-runs-console-1.2.1.md`.

## Der Decoder als Baustein (Version 1.3.0)

Der Decoder ist jetzt ein fertiger Baustein für Apps, zuerst für TEE Vanced. Eine kurze Erklärung steht in `baustein/ERKLAERUNG.md`. Die Anleitung zum Einbauen für eine Claude-Sitzung steht in `TEE-DECODER-INTEGRATION.md` (englisch).

**Was sich geändert hat:**
- **Füttern:** Er liest keine ganze Datei mehr. Eine App gibt ihm die Daten Bild für Bild aus dem Speicher, mit Zeitstempel: aus einer MP4- oder MKV-Datei (avcC und Samples) oder aus einem .264- oder TS-Stream.
- **Ausgabe:** Die Bilder kommen in Anzeigereihenfolge heraus, jedes mit seinem Zeitstempel. Die App malt sie direkt aus dem Speicher des Decoders über den RSX, ohne Kopie, oder kopiert sie mit `tdec_copy_i420`.
- **Spulen:** `tdec_flush`, vor und zurück. Der Start mitten im Video geht ab dem nächsten Keyframe.
- **Zwei Stufen:** Stufe 1 (1 + 3 SPEs, 2 bleiben frei) und Stufe 2 (2 + 4).
- **Zwei Plattformen:** PSL1GHT, wie die Test-App, und Sonys Cell SDK, wie TEE Vanced.
- **SPU-Programme fertig im Baustein:** Sie liegen als C-Arrays bei, genau die gemessenen. Eine App braucht keine SPU-Toolchain.
- **Keine Namenskonflikte:** Alle internen Dateien heißen `td_*`, alle internen Funktionen `tdec__*`. Mit der App gibt es keinen Konflikt.
- **Test-App:** Sie ist jetzt das Vorbild für den Einbau. Ein eigener Thread füttert, die Anzeige holt die Bilder und gibt sie zurück, sobald der RSX sie gelesen hat.

**Geprüft:**
- **Mac:**
  - Alle Testvideos bitgenau: wie aus einer MP4 gefüttert, mit stockendem Nachschub, mit kleinem Eingangspuffer, mit Spulen vor und zurück, mit Start mitten im Video, auch mit wenig Speicher (66 statt 112 MB).
  - Die Zeitstempel stimmen.
  - Geprüft ist auch die Kopie des Baustein-Ordners genau so, wie Apps sie bekommen.
- **RPCS3:**
  - Beide Stufen bitgenau, der CABAC-Benchmark läuft weiter.
  - Der 60-Hz-Lauf hatte 0 verspätete und 0 ausgelassene Bilder.
- **Sonys SDK 4.75 auf dem Mini-PC:**
  - Der Baustein kompiliert ohne Warnung.
  - Ein C++-Programm bindet ihn ein und linkt.
  - Der Testordner dort ist wieder gelöscht.

**Konsole (PS3 <PS3-IP>, 7. Nov. 2026, 01:01):** 18 Läufe mit `ps3/tools/decoder_baustein.cfg`, also die Läufe von 1.2.1 plus Stufe 2 im 60-Hz-Lauf bei 20 Mbit/s.
- **Bilder:** Alle 12 600 sind gleich zur Referenz.
- **Zeitstempel und Zufuhr:** Kein Zeitstempel ist falsch. Der Füll-Thread hat jede Zugriffseinheit abgeliefert. Er war dem Decoder immer voraus und musste oft auf Platz warten; so soll es sein.
- **Geschwindigkeit wie 1.2.1:** Die neue Eingabe kostet nichts Messbares; die Abweichungen sind Messrauschen (unter 1 %).

| Lauf (volle Geschwindigkeit) | 1.2.1 Bilder/s | 1.3.0 Bilder/s |
|---|---|---|
| karts 16 Mbit/s, Stufe 1 | 71,6 | 71,4 |
| synth 16 Mbit/s, Stufe 1 | 77,9 | 77,6 |
| mandel 16 Mbit/s, Stufe 1 | 75,6 | 75,3 |
| karts 20 Mbit/s, Stufe 1 | 65,6 | 65,5 |
| synth 20 Mbit/s, Stufe 1 | 72,9 | 72,6 |
| mandel 20 Mbit/s, Stufe 1 | 75,0 | 74,8 |
| karts 20 Mbit/s, Stufe 2 | 84,6 | 85,1 |
| synth 20 Mbit/s, Stufe 2 | 89,7 | 89,4 |
| mandel 20 Mbit/s, Stufe 2 | 91,6 | 90,9 |

**60-Hz-Läufe, Bild für Bild aus dem Log geprüft:**
- **Grün heißt flüssig:** In jedem grünen 60-Hz-Lauf kam jedes einzelne Bild genau zu seinem Bildwechsel. Das gilt für Stufe 1 bei 16 Mbit/s auf allen drei Videos und bei 20 Mbit/s für synth und mandel.
- **Neu: Stufe 2 bei 20 Mbit/s** hält alle drei Videos, auch karts: 0 verspätet, 0 ausgelassen.
- **Unverändert:** Stufe 1 schafft karts bei 20 Mbit/s nicht (103 verspätet, 82 ausgelassen, einmal 16 Bildwechsel hängend). Das passiert in der schweren Stelle zwischen Sekunde 3,2 und 6,4 des Clips; dafür ist Stufe 2 da.
- **Ruckeln trotz Grün:** Das sieht man in den „max“-Läufen. Sie zeigen nur das jeweils neueste fertige Bild und messen die Höchstgeschwindigkeit, nicht die flüssige Wiedergabe. Das Original des karts-Videos (dein TEE-Karts-Intro) hat übrigens keine doppelten Bilder; alle 900 im Ausschnitt sind verschieden.

**Noch offen:** Der Cell-SDK-Teil (`td_plat_cell.c`) ist auf der Konsole noch nicht gelaufen. Das prüft TEE Vanced beim Einbau.

Rohdaten: `results/baustein/decoder-20261107-010122.log`. Tabelle: `results/baustein/decoder-runs-console-1.3.0.md`.

## Vor der Konsole geprüft

- **Mac, Pixelseite:** Auf diesem Stream lief sie vorher nie. Alle 7393 Bilder sind gleich zu ffmpeg.
- **Mac, Simulation des ganzen Decoders:**
  - Aufbau: echte parallele SPE-Prozesse, die Pixel-SPEs mit dem echten SPU-Programm.
  - Der ganze Stream mit 1 + 3, 1 + 2 und 2 + 4 SPEs: alle Bilder bit-gleich.
  - Ebenso unter zufälligen DMA-Verzögerungen und mit knappen Puffern.
- **RPCS3:**
  - 4700 Bilder sind gleich zur Referenz; der 60-Hz-Lauf mit 1 + 2 hatte 0 Aussetzer.
  - Dabei kamen zwei Fehler im Befehlspuffer des RSX ans Licht; beide sind behoben.
  - Die Zeiten aus RPCS3 sagen nichts über die Konsole.
- **Vor dem Stresstest:**
  - Mac: Die Pixelseite gibt alle Bilder der 9 Testvideos gleich zu ffmpeg aus. Die Simulation des ganzen Decoders mit 1 + 3 und 2 + 3 ist auf allen 9 Videos bit-gleich.
  - RPCS3: Version 1.0.2 mit 2 Streams pro Start, 450 Bilder gleich zur Referenz.
  - Dabei kam ein Fehler im Lesen der Konfiguration ans Licht: Eine Zeile `stream <Datei>` las das erste Wort der nächsten Zeile als Namen der Referenz. Behoben in 1.0.2.

## Wie es weitergehen kann (Vorschläge, nicht gemessen)

**Mit 3 SPEs für dieses Video:** Die Pixelseite müsste etwa 15 % schneller werden, auf unter 29 ms. Dann hätten 2 Pixel-SPEs auch in den aufwendigen Stellen Reserve. Die größten Posten:
- **Stufe A, 9,8 ms:** weiter vektorisieren; der Pixeltest schätzte 6–7 ms.
- **Zeilen-DMA, 2,5 ms:** die Zeile im Local Store behalten, statt sie zum Deblocken neu zu lesen.

**Die freie Hälfte der CABAC-SPE nutzen:** Sie ist nur zu 51 % ausgelastet, und die Gesamtarbeit sind 2,5 SPEs. Sie könnte also Pixelarbeit mit übernehmen. Dagegen spricht der Local Store: Die Programme sind 127 und 216 KB groß.

**Bitraten:** Der Stresstest zeigt, dass über etwa 12 Mbit/s die CABAC-SPE zum Engpass wird.
- Eine zweite CABAC-SPE hilft sofort (2 + 3, gemessen).
- Ohne fünfte SPE ginge es nur mit schnellerem CABAC.
- Ein größerer Vorsprung (mehr Speicher für die Records) würde bei karts mit 20 Mbit/s die 12 % Wartezeit der CABAC-SPE beseitigen. Für 60 Bilder/s mit Reserve reicht das allein nicht.

## Dateien

- **`results/decoder-20261106-191142.log`:** das ganze Konsolen-Log, mit einer Zeile pro Bild und Lauf.
- **`results/tables-console-run1.md`:** die Tabellen pro Lauf, erzeugt mit `tools/analyze_log.py`.
- **`results/snapshot-photo-out300-pic301.ppm`:** das Bildschirmfoto von der Konsole (Version 1.0, grün).
- **`results/display-check/`:** der Bildtest mit 1.0.1: Log und Bildschirmfoto (richtig).
- **`results/rpcs3_checks.txt`, `results/sim_*.txt`, `results/pixel_yt299.txt`:** die Prüfungen vor dem Konsolenlauf.
- **`results/stress/`:** der Stresstest.
  - `decoder-20261106-204011.log`: das Konsolen-Log.
  - `tables-console-stress.md`: die Übersicht, erzeugt mit `tools/analyze_stress.py`.
  - `tables-console-stress-detail.md`: die Tabellen pro Lauf.
  - `rpcs3_stress_check.md`, `pixel_*.txt`, `sim_stress.txt`: die Prüfungen vorher.
