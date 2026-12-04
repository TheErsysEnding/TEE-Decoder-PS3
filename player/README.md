# TEE Media Player PS3 V0.0.2

Ein Mediaplayer für die PlayStation 3 (Homebrew, PSL1GHT) auf TEEs eigenen Decodern: **TEE VP9** und **TEE HEVC**
laufen auf den SPEs, der Ton auf dem PPU, die Oberfläche zeichnet der RSX – modern, ruhig, mit Klängen für jede
Aktion. Seit V0.0.2 mit einer **Galerie wie am Handy**: Videos, Musik und Bilder aus einem festen Ordner, live
beobachtet, mit Musikplayer und Bildbetrachter.

- Name im XMB: **TEE Media Player PS3 V0.0.2**, Title-ID `TEEM00001`
- Läuft auf CFW und HEN (zwei Pakete, siehe unten)
- Quelltext: dieser Ordner; Aufbau und Designsystem: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)

## Neu in V0.0.2

- **Mediathek** `/dev_hdd0/TEE_mediaplayer/` mit den Ordnern `video/`, `audio/` und `bilder/`. Fehlt ein Ordner,
  legt die App ihn an. Sie schaut alle 1,5 Sekunden nach, ob dort neue Ordner oder Dateien liegen. Neue Dateien
  tragen „NEU“, die Startseite meldet sie („2 neue Videos“).
- **Galerie**: die Reiter *Videos*, *Musik* und *Bilder*, jeweils mit Anzahl. Ordner lassen sich öffnen. Jede Datei
  zeigt ihr Format, Codec, Auflösung oder Länge, oder den Grund, warum sie nicht geht. Bilder erscheinen als
  Vorschaubilder.
- **Musikplayer**: MP3, FLAC, Ogg Vorbis, Opus, AAC (M4A, ADTS) und WAV. Der Ordner ist die Warteschlange; es gibt
  Zufall und Wiederholen. Die Musik spielt weiter, während man in der Galerie stöbert (Mini-Player unten).
- **Bildbetrachter**: JPEG (auch progressiv), PNG, BMP und GIF (erstes Bild) bis 8000 × 8000 Pixel. Man kann bis auf
  die Originalpixel zoomen und verschieben, es gibt eine Info-Tafel und eine Diashow.
- **Kleineres Statistikfeld** während der Wiedergabe (△).
- **Weniger verworfene Bilder**: Die Decoder arbeiten weiter voraus (VP9 bis 1080p 16 Bilder, 1440p 13; HEVC 24 / 20).

## Installieren

1. Aus den [Releases](https://github.com/TheErsysEnding/TEE-Media-Player-PS3/releases) `TEE-Media-Player-PS3-V0.0.2.pkg`
   (CFW) oder `TEE-Media-Player-PS3-V0.0.2-HEN.pkg` (HEN) – selbst gebaut `tee-media-player.pkg` bzw.
   `tee-media-player.gnpdrm.pkg` – auf einen USB-Stick kopieren
   (FAT32, Wurzelordner oder `PS3/PACKAGES` – je nach Paketinstaller).
2. Im XMB über *Paketinstaller* / *Package Manager → Install Package Files* installieren.
3. Unter *Spiel* erscheint **TEE Media Player PS3 V0.0.2**. Ein schon installiertes V0.0.1 wird ersetzt (gleiche
   Title-ID); die Einstellungen bleiben.

Die Einstellungen liegen in `/dev_hdd0/game/TEEM00001/USRDIR/settings.cfg`, die Vorschaubilder der Galerie in
`USRDIR/thumbs/`.

## Die Mediathek füllen

```
/dev_hdd0/TEE_mediaplayer/
  video/    Videos       (Unterordner bis 4 Ebenen tief, z. B. video/Serien/Staffel 1/)
  audio/    Musik        (ein Ordner je Album ergibt eine Warteschlange)
  bilder/   Bilder
```

Dateien kommen per FTP (z. B. über webMAN MOD) oder mit einem Dateimanager auf der PS3 dorthin. Die App muss dafür
nicht neu starten: Neue Dateien erscheinen nach wenigen Sekunden von selbst. Während ein Video läuft, schaut sie
nicht nach, damit die Festplatte dem Video gehört.

## Bedienung

| Taste | im Menü | Wiedergabe | Galerie | Musikplayer | Bildbetrachter |
|---|---|---|---|---|---|
| ✕ (bzw. ◯) | auswählen, öffnen | Pause / weiter | öffnen | Pause / weiter | hineinzoomen |
| ◯ (bzw. ✕) | zurück | Stopp, zurück | Ordner hoch, zurück | zurück (Musik spielt weiter) | zurück zur Galerie |
| ← → | Fokus bewegen | 10 s spulen | Fokus bewegen | 10 s spulen | voriges / nächstes Bild |
| ↑ ↓ | in Listen bewegen | Anzeige einblenden | Fokus bewegen | – | verschieben (gezoomt) |
| L1 / R1 | seitenweise blättern | 60 s spulen | Reiter wechseln | voriger / nächster Titel | heraus- / hineinzoomen |
| △ | – | Statistik ein / aus | – | Zufall | Info-Tafel |
| □ | – | – | – | Wiederholen (aus / alle / einer) | – |
| START | – | Pause / weiter | Musik Pause / weiter | Pause / weiter | Diashow |
| SELECT | – | – | Musikplayer öffnen | – | Musikplayer öffnen |

Welche Taste bestätigt, bestimmt die Konsole selbst (Systemeinstellung); die Tastensymbole in den Hinweisen passen
sich an. Im Bildbetrachter verschiebt auch der linke Stick. Jede Aktion hat ihren Klang – in den Einstellungen ein-
und ausschaltbar, mit Lautstärke.

## Bildschirme

- **Start**: kurzes Logo mit Startklang.
- **Startseite**: zuerst die breite Karte *Galerie* mit den Zahlen („12 Videos · 48 Titel · 5 Bilder“) und den
  neuesten Dateien, dann eine Karte je Laufwerk (USB-Sticks, interne Festplatte) mit freiem Platz, dazu
  *Einstellungen* und *Info*. Läuft Musik, sitzt unten der Mini-Player (↓ wählt ihn).
- **Galerie**: Reiter *Videos*, *Musik*, *Bilder*. Videos und Bilder als Kacheln (fünf je Reihe), Musik als Liste mit
  Cover, Titel, Interpret und Album aus den Tags. Darunter Format-Chips: Codec, Auflösung, Länge oder Größe.
- **Dateien**: Pfad oben, links die Liste (Ordner zuerst), rechts eine Infokarte zur gewählten Datei – Format,
  Video (Codec, Größe, Bildrate), Ton, Dauer – oder der Grund, warum sie (noch) nicht abspielbar ist.
- **Wiedergabe**: Bild im Vollbild mit Seitenverhältnis; die Anzeige (Titel, Uhrzeit, Fortschritt, Zeiten,
  Formatchips, Tastenhinweise) erscheint bei jedem Tastendruck und blendet nach 3 s aus; △ zeigt die Statistik
  (Decoder, Bilder pro Sekunde, verworfene Bilder, A/V-Abstand) – in V0.0.2 kleiner.
- **Musikplayer**: großes Cover (aus dem Titel erzeugt), Titel, Interpret, Album, Fortschritt, die Tasten für Zufall,
  zurück, Pause, weiter, Wiederholen, darunter die nächsten Titel.
- **Bildbetrachter**: das Bild bildschirmfüllend; oben Name, Position („3 / 12“), Format und Größe, unten die
  Hinweise. Beides blendet nach 3 s ohne Taste aus. Ein Bild, das nicht geht, zeigt den Grund („Bild zu groß
  (9000 × 9000)“).
- **Einstellungen**: Klänge und Lautstärke, Statistik standardmäßig, alle Dateien anzeigen, Sprache
  Deutsch / English.
- **Info**: Versionen (App, TEE VP9, TEE HEVC und die Bibliotheken), Tasten, Lizenzen.

## Formate (V0.0.2)

**Video**

| Container | Video | Ton |
|---|---|---|
| WebM / Matroska (.webm, .mkv) | VP9 (Profil 0), HEVC Main | Opus, AAC, MP3, FLAC, Vorbis |
| MP4 / MOV (.mp4, .m4v, .mov) | HEVC Main (hvc1 / hev1), VP9 (vp09) | AAC, Opus, MP3 |
| IVF (.ivf) | VP9 | – |
| HEVC-Rohstrom (.hevc, .265, .h265) | HEVC Main | – |

**Musik** (Ordner `audio/`): MP3, FLAC, Ogg (Vorbis, Opus), WAV (PCM, auch RF64), AAC als M4A oder ADTS, dazu WebM /
MKA / MP4 ohne Bild. Titel, Interpret und Album kommen aus den Tags (ID3, Vorbis-Kommentare, MP4).

**Bilder** (Ordner `bilder/`): JPEG (Baseline und progressiv, die EXIF-Drehung wird beachtet), PNG (auch mit
Transparenz), BMP, GIF (das erste Bild).

Erkannt wird am Inhalt, nicht an der Dateiendung. Nicht abspielbare Dateien zeigt die Liste mit Grund an.

## Leistung (gemessen auf der PS3)

Auf TEEs Konsole am 3. Dezember 2026, Standardtakt (GPU 500 / VRAM 650), Decoder nur auf den SPEs; die Oberfläche
läuft dabei mit 59,9 Bildern pro Sekunde weiter; Ton und Bild liegen höchstens 10 ms auseinander.

| Video | Ergebnis V0.0.2 (V0.0.1) |
|---|---|
| VP9 1080p60 (12 Mbit/s) | Echtzeit, 1 Bild verworfen (1) |
| VP9 1440p60 (YouTube, 13 / 23 Mbit/s) | Echtzeit; Blizzard 0, Elden Ring 3 von 2736 Bildern verworfen (33) |
| VP9 4K30 (YouTube, 18 / 22 Mbit/s) | Echtzeit, 0 verworfen (0) |
| HEVC 1080p60 (8 / 20 Mbit/s) | Echtzeit, 0 / 1 verworfen (0 / 1) |
| HEVC 1440p60 (15 / 35 Mbit/s) | Echtzeit, 0 verworfen (0) |
| HEVC 4K30 (20 Mbit/s) | Echtzeit; London 0, Forest 5 – 9 in einer schweren Szene (3) |
| VP9 4K30 32 Mbit/s, HEVC 4K30 50 Mbit/s | noch nicht in Echtzeit (24 / 26 Bilder pro Sekunde) |

| Bilder und Musik (V0.0.2) | Ergebnis |
|---|---|
| Foto 12 MP (JPEG 4000 × 3000) | 2,0 – 2,2 s bis zum scharfen Bild; progressiv 2,2 – 2,5 s; PNG mit Transparenz 1,4 s |
| JPEG 8000 × 8000 (64 MP) | 6,3 – 6,9 s |
| Oberfläche beim Dekodieren | 59,9 – 60 Bilder pro Sekunde (der Ton- und Bildaufbau läuft in eigenen Threads) |
| Diashow mit Musik | Musik ohne Aussetzer (1,000-fach über 79 s, 13 Fotos dekodiert) |
| Musik | alle Formate (MP3 32 – 320 kbit/s und VBR, FLAC bis 24 Bit / 96 kHz und 5.1, Vorbis, Opus, AAC, WAV) ohne Aussetzer bis zum Ende; Album-Warteschlange über sechs Decoder |
| Mediathek | neue Dateien per FTP nach höchstens 1,3 s in der Galerie |

Alle Läufe und ihre Logs: [docs/TESTING.md](docs/TESTING.md).

## Grenzen von V0.0.2

- Noch nicht: H.264, AV1, MPEG-1/2, HEVC Main10 / HDR, VP9 Profil 2 (10 Bit), Untertitel, Netzwerkquellen.
- Ton: AC-3, E-AC-3 und DTS noch nicht – das Bild läuft dann ohne Ton (mit Hinweis).
- Ein Video zur Zeit: jeder Decoder belegt alle sechs SPEs. Musik und Video gleichzeitig gehen nicht – ein Video
  beendet die laufende Musik (die Warteschlange bleibt).
- Bilder: höchstens 64 Megapixel (8000 × 8000) und höchstens 120 MB Arbeitsspeicher beim Dekodieren. Das heißt
  etwa: JPEG bis 64 MP, JPEG 4:4:4 bis 39 MP, progressives JPEG bis 25 MP, PNG bis 20 MP (mit Transparenz 15 MP).
  Ein zu großes Bild nennt direkt darunter seine Höchstgröße, z. B. „Bild zu groß (9000 × 9000)“ und darunter
  „Höchstens 8000 × 8000 Pixel“ (für genau diese Art Bild im selben Seitenverhältnis); in der Galerie steht sie in
  der Kachel unter dem Warnzeichen. Ein großes Foto braucht auf dem PPU einen Moment: 12 Megapixel etwa 2 s,
  8000 × 8000 etwa 6 s (die SPEs dekodieren Bilder noch nicht).
- Animierte GIFs zeigen nur ihr erstes Bild.
- Die Mediathek liest höchstens 4 Ordnerebenen und 4096 Einträge je Art.
- 4K60 (VP9 und HEVC) und sehr hohe Bitraten bei 4K30 schaffen die Decoder noch nicht in Echtzeit; dann werden
  Bilder verworfen, der Ton bleibt synchron.
- In sehr schweren Szenen kann VP9 1440p60 einzelne Bilder auslassen (ca. 1 % beim schwersten Testclip).
- Ein Screenshot (L3 + R3 mit dem Flag SHOTS) hält die Oberfläche 1,5 – 9 s an – nur für Tests gedacht.
- Spulen geht in allen Formaten außer fragmentierten MP4-Dateien ohne Index – die spielen nur vorwärts.
- Die Leistung hängt am Decoder: Was TEE VP9 0.4.12 und TEE HEVC 0.2.3 in Echtzeit schaffen, steht in
  [docs/TESTING.md](docs/TESTING.md) (Konsolenläufe).

## Bauen

Voraussetzungen: PSL1GHT-Toolchain unter `~/ps3dev` (ppu-gcc, spu-gcc, `make_self_npdrm`, `pkg`, `sfo`),
für den Mac-Simulator clang, FreeType (nur für die Schriften), ffmpeg (Testmedien).

```
sh player/third_party/build_libs.sh       # die Bibliotheken für PPU und Mac (einmal)
make -C player/ps3 -j8                    # -> player/ps3/build/tee-media-player.pkg und .gnpdrm.pkg
make -C player/mac -j8                    # -> player/mac/build/mp_sim (Simulator: PNG-Bilder, WAV-Ton)
```

`build_libs.sh` baut libopus, FAAD2, minimp3, dr_flac, stb_vorbis und stb_image aus einem Quellen-Cache und prüft
vorher deren Prüfsummen ([third_party/ORIGIN.md](third_party/ORIGIN.md)); ihre Quellen liegen nicht im Repository.
Die Decoder werden als Bausteine unverändert eingebunden (`vp9/baustein/tee_vp9`, `hevc/baustein/tee_hevc`).

## Tests

Jeder Teil hat seine Prüfungen unter `player/tests/` (Container, Ton, Renderer, Plattform, Wiedergabe, Mediathek,
Bilder, Oberfläche); welche es gibt, wie sie laufen und was die Konsolenläufe ergeben haben:
[docs/TESTING.md](docs/TESTING.md). Verlauf: [docs/HISTORY.md](docs/HISTORY.md).

## Lizenzen

Der Player steht wie das ganze Repository unter der GPL-3.0. Schriften Lato und Source Code Pro: SIL Open Font
License 1.1 (`OFL.txt` liegt neben der EBOOT.BIN); libopus: BSD; FAAD2: GPL-2.0 oder später – *Code from FAAD2 is
copyright (c) Nero AG, www.nero.com*; minimp3: CC0; dr_flac: Public Domain oder MIT-0; stb_vorbis und stb_image:
Public Domain oder MIT. Einzelheiten: [docs/CREDITS.md](docs/CREDITS.md).
