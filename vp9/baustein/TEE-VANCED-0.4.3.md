# TEE VP9 0.4.3 für TEE Vanced – Übergabe über das Repo (27.11.2026)

0.4.3 hat noch einmal eine schnellere Pixel-Stufe: Die Pixel-SPEs brauchen je Frame 4 bis 5 % weniger Zeit. Die
Schnittstelle ist dieselbe wie in 0.4.2: Die 20 Dateien zu tauschen genügt.

## Holen

- **Stand:** Tag `vp9-0.4.3` im privaten Repo https://github.com/TheErsysEnding/TEE-PS3-Codecs. Der Ordner
  `vp9/baustein/tee_vp9/` ist der Baustein (20 Dateien).

```bash
git fetch --tags && git checkout vp9-0.4.3
```

- **Prüfen:** im Ordner `vp9/baustein/tee_vp9/`:

```bash
sha256sum -c tee_vp9.sha256
```

- **Windows:** Die `.gitattributes` ohne Zeilenende-Umwandlung ist im Tag enthalten. Die Prüfsummen stimmen also auch mit
  `core.autocrlf=true`.

## Was sich gegenüber 0.4.2 ändert

- **Drei Dateien:**
  - `tv9_spu_images.c`: die Pixel-SPU, Produktivfassung;
  - `tee_vp9.h`: nur `TEE_VP9_VERSION "0.4.3"`;
  - `tee_vp9.sha256`.
  - `tee_vp9.c`, Schnittstelle, `tvp9_stats`, Logzeilen, Speicher und SPE-Zahl sind gleich.
- **Was schneller rechnet** (jeder Schritt ist exakt: dieselben Bytes, dieselben Übertragungen in derselben Reihenfolge):
  - Bewegungsvorhersage: eine eigene Funktion je Blockbreite, Ebene und Filterform statt einer allgemeinen mit 4 bis 5
    falsch vorhergesagten Sprüngen je Aufruf.
  - Zeilenende des Schleifenfilters: Fensterkopien, Listen und das Holen des üblichen Superblocks ohne Schleifen.
  - Senkrechte Kanten: Transponiert werden nur noch die 16x16-Blöcke, die der Filter liest.
  - Blöcke mit nur dem DC-Koeffizienten: eine Funktion je Größe, drei statt acht Rechenschritte je Pixel.
- Das wirkt in allen Frame-Arten, am meisten bei Inter-Frames.

## Messwerte (Konsole im Originaltakt der RSX, jedes Bild bitgenau)

Modul-Test, SPEs allein, Bilder/s (Test-App 4.02; ihre SPU-Programme sind Byte für Byte die von 0.4.3):

| Clip | 0.4.2 | 0.4.3 | Pixel-Zeit je Frame |
|---|---:|---:|---|
| Elden Ring 1440p60 | 73,4 | 73,6 | 43,4 → 41,3 ms |
| Blizzard / Konfetti / Costa Rica 1440p60 | 96,7 / 94,1 / 99,6 | **100,7 / 97,6 / 104,0** | −4,1 / −3,6 / −4,3 % |
| London 4K30 (7/4) | 55,1 | **58,0** | 64,0 → 60,7 ms |
| Costa Rica 4K30 (7/4) | 46,8 | **48,9** | 76,4 → 73,0 ms |
| Wald 4K30 (7/4) | 41,0 | **43,0** | 83,8 → 79,6 ms |
| Feuerwerk 4K | 18,9 | 18,9 | 124,6 → 118,7 ms |

Mit RSX: Elden 72,5 → 72,5, Wald 4K (6/3) 38,0 → 38,7, London 4K 47,2 → 47,5.

Mit deinen Einstellungen (Test-App 4.03 mit Baustein 0.4.3, SPEs allein, `results/ps3-161-vp9-20261127-064847.log` und
`-065332.log`; 0.4.2 aus `-040517.log` und `-040957.log`):

| Einstellung | 0.4.2 | 0.4.3 | auf dem Fernseher, nie ausgelassen (0.4.2 → 0.4.3) |
|---|---:|---:|---|
| Elden 12/5/20 | 73,3 | **73,6** | 60,1/s, spätestens 7 → 4 ms |
| Wald 4K 8/4/10 | 40,7 | **43,1** | 30,1/s, spätestens 32 → 26 ms, keins über 50 ms |
| Wald 4K 7/4/10 | 40,7 | **43,0** | 30,1/s, spätestens 31 → 26 ms, keins über 50 ms |

- **9 Puffer mit Pools 6/12** bleiben schlechter, wenn auch weniger: 2 Bilder über 50 ms, spätestens 65–66 ms
  (0.4.2: 3–4, 71–80 ms). Also weiter 8/4/10.
- **Speicher wie 0.4.2:** Jede Speicherzeile der Läufe nennt einen Wert aus den Läufen von 0.4.2. 4K 7/4 142,96 MB, mit
  RSX 6/3 152,12 MB; deine Einstellungen 159,96 MB (8/4/10) und 154,00 MB (12/5/20).

## Was im Player zu messen ist

- **Stand mit 0.4.2:** Mit Test 9 (Voraus-Kopie) stehen deine schweren Stellen schon bei 0/0. Gemeint sind Norwegen 1
  (KLuTLF3x9sA ab 0:02) und Wald ab 1:00 (EsicYWht70M). Mit der Kopie waren es 2 / 16–18 und 1–2 / 13 („zu spät /
  ohne Bild“ von 900, 30 s, ohne Hybrid).
- **Mit 0.4.3 zu bestätigen:** dieselben Stellen ohne und mit Hybrid. Dazu:
  - „zu spät“ und „ohne Bild“ zählen;
  - busyfps (0.4.2: 34,3–34,5) und den Vorlauf des neuesten Bildes (0.4.2: 220–224 ms) notieren;
  - die Zeilen „tee_vp9 waits“ (halves und refs je Frame) mitschreiben.
- **Erwartet:** Die Pixel-Zeit je Frame sinkt um 4–5 %, bei 4K also um etwa 3–4 ms. Mit 0.4.2 waren es im Player 85,5
  bzw. 80,4 ms. busyfps sollte um einige Prozent steigen. Das ist Reserve für noch härtere Stellen. Wie viel davon im
  Player ankommt, zeigt erst deine Messung.
