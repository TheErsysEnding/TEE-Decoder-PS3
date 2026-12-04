# Morgenbericht 2026-11-26 – Nachtlauf „mehr fps für 1440p60 und 4K30“ (TEE VP9)

Stand: 08:45. Freigabe durch TEE um 00:20, Nachtlauf bis 08:30. Alle Zahlen sind auf der PS3 gemessen, im Originaltakt
der RSX (500 MHz GPU / 650 MHz VRAM, von webMAN vor und nach jedem Lauf gelesen). Jedes Bild jedes Laufs ist bitgenau
zu ffmpeg. Geführt mit dem unlazy-Skill (Scope `.unlazy/fps-umsetzung`), Protokoll: `results/fps-umsetzung/NACHT-2026-11-26.md`.

## Kurz gesagt

- **Alle Leistungsziele des Plans sind auf der Konsole erreicht** (Abnahme-Gates R2–R13 bestanden).
- **1440p60:** Alle vier Zielclips liegen mit den SPEs allein über 60 Bilder/s; yt_elden (38 Mbit/s) von 52,2 auf
  68,1, mit RSX von 59,6 auf 70,7.
- **4K30:** yt_forest4k von 25,5 auf 35,5 (SPEs allein), mit RSX von 28,4 auf 34,8; mit Bild auf
  dem Fernseher hält der Wald jetzt die Uhr (30,1 gezeigte Bilder/s, kein Bild über 100 ms zu spät).
- **Woher:** Entropie −16 % (drei Schritte), neue MC-Kernel und Schleifenfilter (Pixelzeit zusammen etwa −22 %), toter
  Referenzpuffer bei 4K (wie ein 7. Bildpuffer).
- **Nicht geschafft heute Nacht:** 2.3.3, 2.3.4, 2.4.3 und der Baustein 0.4.0 (2.5). Ein Blatt (2.4.2) habe ich nach
  Messung aufgegeben, weil es langsamer machte.

## Messwerte (Bilder/s, Konsole, Originaltakt)

Vorher = 3.80 (Decoder wie 3.79/0.3.2, 01:31 nach dem Neustart im Originaltakt; deckungsgleich mit der Basis 3.77).
Nachher = 3.90 (alle verifizierten Blätter; der Baustein in 3.91 ist byte-gleich).

| Clip | Modus | vorher | nachher | Plus | Ziel des Plans |
|---|---|---:|---:|---:|---|
| yt_elden 1440p60 (38 Mbit/s) | SPEs allein | 52,2 | **68,1** | +30 % | ≥ 58 erreicht |
| yt_elden | mit RSX | 59,6 | **70,7** | +19 % | ≥ 64 erreicht |
| yt_blizzard 1440p60 | SPEs allein | 63,0 | **87,0** | +38 % | ≥ 68 erreicht |
| yt_confetti 1440p60 | SPEs allein | 66,5 | **88,5** | +33 % | ≥ 70 erreicht |
| yt_costarica 1440p60 | SPEs allein | 65,5 | **90,5** | +38 % | ≥ 70 erreicht |
| yt_london4k 4K30 | SPEs allein (7/4) | 33,8 | **46,0** | +36 % | ≥ 36 erreicht |
| yt_forest4k 4K30 | SPEs allein (7/4) | 25,5 | **35,5** | +39 % | ≥ 29 erreicht |
| yt_forest4k | mit RSX (6/3) | 28,4 | **34,8** | +23 % | ≥ 31,5 erreicht |
| yt_fw4k 4K (52 Mbit/s) | SPEs allein (7/4) | 14,6 | **17,5** | +20 % | nicht zurückfallen: erreicht |
| yt_costa4k 4K60 | SPEs allein (7/4) | 31,3 | **42,9** | +37 % | (kein Ziel) |

Im Takt mit Bild auf dem Fernseher, nie ausgelassen (3.90, `results/ps3-161-vp9-20261126-081812.log`):

| Clip | Modus | vorher (3.79) | nachher (3.90) |
|---|---|---|---|
| yt_elden | mit RSX | spätestes Bild 107 ms zu spät | 60,1 gezeigt/s, spätestens 6 ms, keins über 17 ms |
| yt_elden | SPEs allein | 86 Bilder über 100 ms (3.86) | spätestens 0 ms |
| yt_forest4k | mit RSX 6/3 | hinter der Uhr (15,57 s für 14,97 s) | 30,1 gezeigt/s, 4 über 50 ms, 0 über 100 ms |
| yt_forest4k | SPEs allein 7/4 | - | 30,1 gezeigt/s, spätestens 21 ms |
| yt_london4k | beide | im Takt | im Takt, spätestens 12 ms |

Entropie je Bild (EFAST): yt_elden 14,38 → 12,04 ms (−16 %), yt_forest4k 20,87 → 17,50 ms (−16 %), yt_fw4k 51,05 →
44,09 ms (−14 %). Pixel-Stufe je Bild (SPEs allein): yt_elden 67,16 → 51,30 ms (−24 %), yt_forest4k 137,1 → 97,2 ms
(−29 %). Speicher bei 4K unverändert: 142,96 MB mit SPEs allein (7/4), 152,12 MB mit RSX (6/3).

**Neu und wichtig für TEE Vanced:** Die SPEs sind jetzt so schnell, dass die RSX kaum noch hilft. Bei den normalen
1440p-Clips und beim Wald in 4K ist „SPEs allein“ sogar schneller als „mit RSX“ (z. B. blizzard 87,0 gegen 85,9,
Wald 35,5 gegen 34,8), und der Wald hält mit SPEs allein die Uhr mit weniger späten Bildern. Nur yt_elden profitiert
noch von der RSX (70,7 gegen 68,1). Die RSX könnte im Player damit für die Anzeige frei bleiben.

**Grenze der Aussage:** Das sind Messungen der Test-App (Modul-Test des Bausteins), nicht im Player. Die Analyse fand
bei 4K etwa 15–20 % Abstand zwischen Test-App und TEE Vanced; wie viel davon im Feld ankommt, zeigt erst der Baustein
in TEE Vanced.

## Was in den Decoder kam (verifiziert = alle Gates des Blatts auf Mac und Konsole erfüllt)

| Blatt | Maßnahme | Ergebnis |
|---|---|---|
| 2.1.4 | Prüfwerkzeuge (Bau, Mac-Pixel, API, Selbsttest) | verifiziert |
| 2.1.2 | Mac-Entropie-Simulator wieder lauffähig, eingefrorene Referenzen | verifiziert |
| 2.1.1 | M4.7 Wartegründe in tvp9_stats und Zeilen „tee_vp9 waits/memory“ | verifiziert (mit Nacharbeit, siehe Lehren) |
| 2.1.3 | M3.7 Produktivfassung der Pixel-SPU im Baustein (65 KB statt 0,5 KB frei) und SIMD-Kerne am Mac prüfbar | verifiziert |
| 2.2.1 | M2.1, M2.7, M2.12, frame_context_idx nach der Norm | verifiziert, Entropie −4 bis −5 % |
| 2.2.2 | M2.2, M2.3, M2.5 Koeffizienten-Schleife | verifiziert, Entropie −4 bis −6 % |
| 2.2.3 | M2.6 Modus-Seite | verifiziert, Entropie −5 bis −12 % |
| 2.3.1 | M3.1 MC-Kernel neu geplant | verifiziert, Pixelzeit −10 bis −14 % |
| 2.3.2 | M3.2, M3.4 Schleifenfilter | verifiziert, Pixelzeit −12 bis −15 % |
| 2.4.1 | M4.1 toter Referenzpuffer (Regel: lieber kein Bild als ein falsches) | verifiziert, 4K im Takt |
| 2.4.2 | M2.11/M4.5 tieferer Entropie-Vorlauf | **aufgegeben**: yt_elden mit RSX −2,0 %, 4K mehr späte Bilder |
| 2.3.3, 2.3.4, 2.4.3, 2.5 | Pass 1, Transformationen bei 4K, 3. RSX-Platz, Baustein 0.4.0 | offen (keine Zeit mehr) |

Zweig 2.2 (Entropie) ist komplett verifiziert. Zweig 2.1 hat ein offenes Gate (siehe Entscheidungen, Punkt 2).

## Fehler und Lehren der Nacht

1. **RSX übertaktet:** Um 00:39 zeigte webMAN 750/950 statt 500/650. Nach deinem Neustart-Auftrag habe ich um 01:31 per
   webMAN `/restart.ps3` neu gestartet; danach 500/650. `tools/ps3_cycle.sh` bricht seitdem ab, wenn der Takt nicht
   500/650 ist, und warnt, wenn er sich während eines Laufs ändert.
2. **Speicher-Regression (3.82), behoben:** Die neue Speicherzeile formatierte Kommazahlen (`%.2f`) im Decoder-Thread.
   newlib legt dafür pro Thread Speicher an, der nie frei wird; der Heap zerstückelte, 28 Decoder-Öffnungen scheiterten
   an „no memory“. Seit 3.83 formatiert der Baustein nur noch ganze Zahlen; zwei neue Gates zählen die nicht geöffneten
   Durchgänge (höchstens 1 wie vor der Nacht). Das hätte TEE Vanced nach vielen Videos getroffen.
3. **Mein Fehler PICK_i:** Der Schalter passte auf jede Datei (das i in .ivf), der erste Vergleichslauf nahm 11 statt 8
   Clips. Seit 3.80 erlaubt die Test-App 8 PICK_-Dateien.
4. **Prüfsumme im Kachel-Check (3.89):** nur die Zählung der Diagnose-Prüfsumme der Testfassung (8 Nahtzeilen doppelt),
   kein Bildfehler; in 3.91 behoben, die Produktivfassung blieb byte-gleich.
5. **03:37 API-Verbindungsfehler:** zwei Agenten brachen ab und liefen nach Wiederaufnahme an derselben Stelle weiter.

## Zustand der PS3

- Test-App 3.91 (Baustein byte-gleich 3.90, Probelauf yt_elden um 08:40 bitgenau) auf `TEEVP9SP1`; Sicherungen aller vorherigen EBOOTs in `results/ps3-eboot-backups/`.
- Schalter im Stream-Ordner wieder wie vor der Nacht: DUMP, RSX, HARD_ONLY aktiv, alles andere OFF_. Neu angelegt habe
  ich nur leere Auswahl-Dateien, jetzt als OFF_PICK_zzard, OFF_PICK_fetti, OFF_PICK_arica, OFF_PICK_4k., OFF_PICK_i,
  OFF_PICK_k. (nichts gelöscht).
- RSX-Takt 500/650. Kein Hänger in der Nacht.

## Was du entscheiden musst

1. **Baustein 0.4.0 für TEE Vanced** jetzt aus dem verifizierten Stand bauen (ohne 2.3.3/2.3.4/2.4.3), oder erst nach
   den restlichen Blättern?
2. **Platz in der Pixel-Testfassung:** Nach MC-Kernel und Schleifenfilter hat die Testfassung (Test-App, Selbsttest) nur
   noch 320 Byte frei; das Gate leaf-2.1.3:G2 verlangt 2.048. Die Produktivfassung im Baustein hat 65 KB frei. Entweder
   kommen die C-Rückfallwege der Test-App hinter einen eigenen Schalter (dann fehlt der automatische C-Rückfall, wenn
   ein SIMD-Selbsttest scheitert), oder die Schwelle wird gesenkt.
3. **Blatt 2.4.2 (tieferer Vorlauf):** endgültig verwerfen oder eine Gegenprobe mit lead 3/4 bzw. nur bei 4K?
4. **Weiter mit** 2.3.3 (Pass 1), 2.3.4 (Transformationen 4K) und 2.4.3 (3. RSX-Platz)?
5. Unverändert offen von gestern: Aufträge an die TEE-Vanced-Session (M4.2 Anzeige entkoppeln, M4.8 Schwellen) und die
   H.264-Fix-Session.

## Stand der Gates (unlazy, gemessen 08:45)

- 131 Gates: **91 erfüllt, 39 offen, 1 aufgegeben** (leaf-2.4.2:G5, Übergabe an dich).
- Verifiziert: 2.1.1–2.1.4, 2.2.1–2.2.3, 2.3.1, 2.3.2, 2.4.1; Zweig 2.2 komplett.
- Offen: 2.3.3, 2.3.4, 2.4.3 (nicht begonnen), 2.5 (Baustein 0.4.0), die Zweige 2.1 (nur leaf-2.1.3:G2, Platz der
  Testfassung), 2.3 und 2.4, Wurzel R1 (Zweige und Baustein), R14 und R16.
- **R14 (Speicher):** Die Grenzen „142 / 152 MB“ im Plan waren gerundete Summen; gemessen sind 142,96 / 152,12 MB, genau
  so viel wie vor der Nacht (der tote Puffer kostet keinen Speicher). Wörtlich ist das Gate damit nicht erfüllt - ich
  habe es offen gelassen, bitte entscheide, ob die Grenze als „nicht mehr als vorher“ gemeint war.
- **R15 (Schnittstelle):** besteht, prüft aber den alten Baustein-Ordner (0.3.2); die Schnittstelle des neuen Stands
  ist über `api-check.mjs` gegen `ps3/source/tee_vp9.h` in jedem Ablauf-Blatt geprüft (API OK, nur neue Felder am Ende
  von tvp9_stats).

## Dateien

- Dieses Dokument: `results/fps-umsetzung/MORGENBERICHT-2026-11-26.md`
- Nachtprotokoll: `results/fps-umsetzung/NACHT-2026-11-26.md`
- Berichte der Blätter: `results/fps-umsetzung/leaf-*/BERICHT.md`
- Konsolen-Logs der Nacht: `results/ps3-161-vp9-20261126-*.log`
- Plan und Ledger: `.unlazy/fps-umsetzung/` (PLAN.md, GATES.md, gates/, laeufe/, status.log)
- Bauten der Nacht: `results/fps-umsetzung/baum/3.80` … `3.91` (je eine Kopie des Baums mit EBOOT)
