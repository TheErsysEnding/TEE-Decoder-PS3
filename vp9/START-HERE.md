# TEE VP9-Decoder für die PS3 – Stand 3.58 vom 11.11.2026

Dieses Paket enthält den ganzen Quelltext des VP9-Decoders und alle Erklärungen dazu. Es ist für die Session gedacht,
die TEE Vanced baut, und für dich zum Nachlesen.

## Das Wichtigste zuerst

- **Es ist eine Test-App, noch kein Baustein.** Sie lädt einen Clip, dekodiert ihn und prüft jedes Bild. Sie zeigt
  kein Bild und spielt keinen Ton.
- **Tempo auf der PS3:** drei echte YouTube-Clips in 1440p60 laufen mit 77,6 / 73,0 / 74,7 Bildern/s, alle bitgenau.
- **Für TEE Vanced fehlt noch einiges.** Die Liste steht in `VP9-HANDOVER.md` unter „What is missing for TEE Vanced".

## Was wo liegt

| Ordner oder Datei | Inhalt |
|---|---|
| `VP9-HANDOVER.md` | technische Übergabe auf Englisch: Aufbau, Grenzen, Bau, was für den Einbau fehlt |
| `docs/` | alle Ergebnis-Dokumente auf Deutsch; die neuesten sind `Pixel-Stufe-3.57…` und `Entropie-Stufe-3.52…` |
| `docs/aeltere-uebergaben/` | frühere Übergaben und Zwischenstände, nur zum Nachschlagen |
| `common/` | der Parser und die Rechenkerne, die PS3 und Mac gemeinsam nutzen |
| `ps3/` | die Test-App, die beiden SPU-Programme und das RSX-Modul |
| `mac/` | Mac-Modelle zum Prüfen ohne Konsole |
| `tools/` | Hilfsskripte zum Bauen, Messen und Starten |
| `rsx-probe4/` | die Messprobe für die RSX |
| `refs/` | kleine Prüfdateien zu den Testclips |
| `binary/EBOOT-3.58.BIN` | das Programm, mit dem die Zahlen gemessen wurden |

Nicht enthalten sind die Testclips, die Logs (886 MB) und alle Bauprodukte.

## Angaben vom Rechner des Autors

Die Skripte unter `tools/` lesen die Adresse der PS3 aus `PS3_IP` (oder `~/.tee-ps3-ip`), Pfade beginnen bei
`$HOME`, das Quellvideo der Karts-Clips nennt `KARTS`. In Dokumenten steht statt der Adresse `<PS3-IP>`.

## Lizenzen fremder Teile

- `common/vp9_refdsp.c` und Teile des Parsers folgen libvpx (BSD).
- Der Ton-Test nutzt FAAD2 (GPL) und libopus (BSD). Beide Bibliotheken liegen nicht im Paket, sie werden beim Bauen
  geholt (`tools/get_audio_src.sh`).
- Das Projekt selbst hat noch keine eigene Lizenzdatei.
