# TEE VP9 0.4.2 für TEE Vanced – Übergabe über das Repo (27.11.2026)

0.4.2 rechnet Intra-Blöcke schneller und teilt die beiden Bildhälften besser auf. Die Schnittstelle ist dieselbe wie
in 0.4.1: Die 20 Dateien zu tauschen genügt.

## Holen

- **Stand:** Tag `vp9-0.4.2` im privaten Repo https://github.com/TheErsysEnding/TEE-PS3-Codecs. Der Ordner
  `vp9/baustein/tee_vp9/` ist der Baustein (20 Dateien).

```bash
git fetch --tags && git checkout vp9-0.4.2
```

- **Prüfen:** im Ordner `vp9/baustein/tee_vp9/`:

```bash
sha256sum -c tee_vp9.sha256
```

- **Windows:** Seit Commit d6dce51 hat das Repo eine `.gitattributes` ohne Zeilenende-Umwandlung, und der Tag
  `vp9-0.4.2` enthält sie. Die Prüfsummen stimmen also auch mit `core.autocrlf=true`.

## Was sich gegenüber 0.4.1 ändert

- **Vier Dateien:**
  - `tee_vp9.c`: die Naht der Hälften;
  - `tv9_spu_images.c`: die Pixel-SPU, Produktivfassung;
  - `tee_vp9.h`: nur `TEE_VP9_VERSION "0.4.2"`;
  - `tee_vp9.sha256`.
  - Schnittstelle, `tvp9_stats`, Logzeilen, Speicher und SPE-Zahl sind gleich.
- **Naht der Hälften:**
  - Die beiden Pixel-SPEs eines Frames teilen jetzt nach der geschätzten Rechenarbeit, nicht mehr nur nach der
    Datenmenge.
  - In der Test-App warten sie dadurch beim Wald 27 % weniger aufeinander, bei Costa Rica und Blizzard 1440p etwa
    30 %.
  - Die Naht ist weiter eine Kachelgrenze, die Bilder sind also gleich.
- **Intra schneller:** eigene Vorhersage-Funktionen je Modus und Größe ohne Sprünge und eine eigene Schleife für
  Intra-Blöcke.
  - Das trifft vor allem Schlüsselbilder und die versteckten Alt-Ref-Frames. Sie sind je Bildgruppe die teuersten
    Frames, und das gezeigte Bild danach hängt an ihnen.
  - Die Pixel-Zeit je Frame sinkt bei London 4K um 9 %, beim Feuerwerk um 26 %.

## Messwerte (Test-App 4.00 / 4.01, Konsole im Originaltakt der RSX, jedes Bild bitgenau)

Modul-Test, SPEs allein, Bilder/s:

| Clip | 0.4.1 | 0.4.2 |
|---|---:|---:|
| Elden Ring 1440p60 | 72,0 | **73,4** |
| Blizzard / Konfetti / Costa Rica 1440p60 | 92,0 / 91,5 / 94,9 | **96,7 / 94,1 / 99,6** |
| London 4K30 (7/4) | 49,9 | **55,1** |
| Costa Rica 4K30 (7/4) | 45,6 | **46,8** |
| Wald 4K30 (7/4) | 38,1 | **41,0** |
| Feuerwerk 4K | 17,9 | **18,9** |

Mit RSX: Elden 72,0 → 72,5, Wald 4K (6/3) 36,1 → 38,0, London 4K 44,8 → 47,2.

Mit deinen Einstellungen (SPEs allein, `results/ps3-161-vp9-20261127-040517.log` und `-040957.log`):

| Einstellung | 0.4.1 | 0.4.2 | auf dem Fernseher (0.4.2) |
|---|---:|---:|---|
| Elden 12/5/20 | 71,9 | **73,3** | 60,1/s, spätestens 7 ms |
| Wald 4K 8/4/10 | 38,0 | **40,7** | 30,1/s, spätestens 32 ms, keins über 50 ms |
| Wald 4K 7/4/10 | 38,0 | **40,7** | 30,1/s, spätestens 31 ms |

- **9 Puffer mit Pools 6/12** bleiben auch mit 0.4.2 schlechter: 3–4 Bilder über 50 ms, spätestens 71–80 ms. Also
  weiter 8/4/10.
- **Speicher wie 0.4.1:** 4K 7/4 142,96 MB, mit RSX 6/3 152,12 MB; deine Einstellungen 159,96 MB (8/4/10) und
  154,00 MB (12/5/20).

## Was im Player zu messen ist

- **Deine schweren Stellen**, je 30 s, mit copy und nohybrid: Norwegen 1 (KLuTLF3x9sA ab 0:02) und Wald ab 1:00
  (EsicYWht70M).
  - Zählen: „zu spät“ und „ohne Bild“.
  - Dazu die Zeilen „tee_vp9 waits“ (halves und refs je Frame).
  - Mit 0.4.1 waren es zu spät / ohne Bild: Norwegen 1 4–5 / 29–33, Wald 5–6 / 22–25; halves 8,5 und refs 7,0 ms je
    Frame (Wald).
- **Erwartet:** Weniger halves-Warten (Naht) und schnellere Alt-Ref-Frames. Wie viel das an fehlenden Bildern spart,
  zeigt erst deine Messung.
- **Vielleicht 0.4.3:** Ein weiteres Blatt (Vorhersage, Zeilenende, Filter) läuft noch. Ist es bis etwa 14 Uhr
  verifiziert, kommt es als 0.4.3.
