# Potenzial nach 0.4.7 – Befunde der fünf Agenten, Umsetzung, Konsolenplan (28.11.2026)

Auftrag TEE: „schaut mal mit agenten ob dort noch potenzial ist. erstmals ohne rsx beschleunigung“.

- Fünf Agenten haben je einen Bereich untersucht: Ablauf, Entropy, Loop-Filter, MC/Transformationen, Verwaltung/DMA.
- Sie haben nur gelesen und in eigenen Kopien gearbeitet, ohne Konsole und ohne Repo.
- Ihre Berichte und Werkzeuge liegen in `results/potenzial-2026-11-28/<bereich>/`.
- Kennzeichnung der Zahlen:
  - „gemessen“: SPU-Emulator, Mac-Modell oder Konsolen-Log.
  - „modelliert“: Ereignismodell von `tee_vp9.c`; es liegt −5,5 bis +3,7 % neben der Konsole.

## Was die Agenten gefunden haben

### Wer begrenzt wen

- **Elden 1440p ist durch die Entropy-Stufe begrenzt** (gemessen):
  - Beide Entropy-SPEs teilen sich dasselbe Frame (Kachelspalten).
  - 12,05 ms × 533 Frames = 6,42 s Entropy bei 6,50 s Laufzeit, also 99 % ausgelastet; die Pixel-SPEs zu 80 %.
  - Meine Erklärung von gestern („die Pixel-SPEs warten aufeinander“) war falsch.
  - Mehr Pixel-Tempo bringt bei Elden keine Bilder/s, nur eine schnellere Entropy.
- **Die 4K-Clips, Blizzard, Konfetti und Costa Rica sind durch die Pixel-Stufe begrenzt.** Dort zählt jede eingesparte
  Pixel-Rechnung.
- **Andere SPE-Aufteilungen (1 + 5, 3 + 3) sind schlechter.** 2 + 4 bleibt.

### Die Maßnahmen

| Bereich | Maßnahme | Wirkung | Stand |
|---|---|---|---|
| MC/Transformationen | Vorladen in den MC-Schleifen, letztes Paar nach der Schleife, billigeres Begrenzen in itx | Elden −5,95 %, Wald −4,16 %, London −3,42 % Pixel-Takte (gemessen) | in 4.16 |
| Loop-Filter | ein flat-Test, Filter4 zuerst, mask_block ohne Sprünge, lf_carry_dp lädt vor; toter Code entfernt | Wald −5,6 %, Elden −3,45 % (gemessen); +1.888 Byte lokaler Speicher | in 4.16 |
| Verwaltung/DMA | Kopien in Achterpaketen (sb_begin), itx_ct bleibt null (statt Löschen), M9-Gruppenregel + BOX_MAX 8192, Sprunghinweise, borders_lr-Listen | weitere −2,9 % (Wald), −3,9 % (London), −1,2 % (Elden) Takte (gemessen); 7,7–9,5 % weniger Fenster-DMA | in 4.16 |
| M9 | aufgehobener Durchlauf (Block ohne Platz wird nicht doppelt durchlaufen) | Wald −0,5 % | in 4.16 |
| Ablauf (PPU) | gezeigte Inter-Frames als ein ganzer Auftrag, Hälften nur für Schlüsselbild/Intra-only/versteckte Frames; freie SPEs vor der Records-Kopie bedienen | Blizzard +10,5 %, Costa Rica +7,5 %, Costa Rica 4K +5,7 %, Wald +4,2 %, London +3,9 %, Konfetti +3,7 % Bilder/s; Elden −0,2 %, Feuerwerk −1,7 % (modelliert) | in 4.17 |
| Entropy | weniger Aufwand je Transformblock (Maßnahme 1, Teil: Nachbar-Flags als Bitmasken, Schreibposition im Register) | Elden −3,4 %, Feuerwerk −6,7 % Entropy-Zeit (Konsole) | in 4.18 |
| Entropy | Rest von Maßnahme 1, Koeffizientenschleife umplanen, Modus-Seite in Registern, Partitionen ohne Aufruf | Elden geschätzt bis −15 bis −25 % Entropy-Zeit, bis etwa 85–90 Bilder/s | noch nicht umgesetzt |
| Ablauf (PPU) | Alt-Refs und Schlüsselbilder auf 4 Pixel-SPEs | Wald +9 % (modelliert), London −3 % ohne Schwelle; nicht zusammen mit „adaptive“ | noch nicht |
| Ablauf (PPU) | billigere Records-Kopie (heute 0,63 GB/s) | Wald +1,3 % (modelliert) | noch nicht |

## Was umgesetzt und geprüft ist (Stand 04:50)

Pixel-SPU 4.16 (`ps3/spu_pixel/source`), zusammengeführt aus den vier Pixel-Agenten:
- MC var11, Loop-Filter exp3b, aufgehobener Durchlauf;
- dazu die Verwaltungsstücke ohne deren Speicherverschiebungen. Die doppelte `lf_carry_dp`-Änderung kommt aus dem
  Loop-Filter-Stand, das Inline-`mask_block` ist weggelassen.

| Prüfung | Ergebnis |
|---|---|
| Lokaler Speicher | Produktivfassung 1.648 Byte frei (0.4.7: 1.280), Testfassung 3.856 |
| Mac, Zwischenstand 4.14 (MC + Loop-Filter + Durchlauf) | 16/16 Läufe und 23/23 Sonderfälle bitgenau, Testfassung bitgenau |
| Emulator 4.14 (Produktivfassung) | Elden 60 −9,5 %, Wald 65 −10,3 %, London 43 −8,7 % gegen 0.4.7; Bild und Ausgaben gleich |
| Emulator 4.16 (Produktivfassung) | **Elden 60 −10,5 %, Wald 65 −12,9 %, London 43 −12,3 % gegen 0.4.7**; Bild und Ausgaben gleich |
| Mac 4.16 | 16/16 Läufe und 23/23 Sonderfälle bitgenau; Testfassung bitgenau (Wald, Elden, London); Fenster-DMA Wald 69,1 %, London 77,3 %, Elden 63,9 % von vor M9 |
| RPCS3 4.14 und 4.15 | je 7 Ströme bitgenau, RUN END OK |
| RPCS3 4.16 und 4.17 | je 7 Ströme bitgenau, alle 24 Prüfzeilen ohne Abweichung, RUN END OK |

- **4.18** = 4.17 + Entropy-Prototyp (Maßnahme 1 ohne „eob und nnz als ein Wort“: die Nachbar-Flags einer Ebene als
  Bitmasken in Registern, die Schreibposition der Records im Register). Mac-Entropie bitgenau auf allen 8 Clips mit 1 und 2
  SPEs, Selbsttest OK, Pixel-Clips mit dem geänderten vp9_parse.c bitgenau, RPCS3 7 Ströme bitgenau; Entropy-SPU 10.448
  Byte frei. Geschätzt (statisches Modell, nicht gemessen): Elden −0,30 ms Entropy je Frame (etwa 73,9 → 75,8 Bilder/s),
  Feuerwerk −2,1 ms (+1 Bild/s), Wald −0,5 ms (ohne Wirkung auf die Bilder/s).

## Konsole am 28.11. ab 8:04 (Originaltakt 500/650, SPEs allein, Modul-Test, jedes Bild bitgenau)

Bilder/s mit den Voreinstellungen (1440p 5 Tasks / 10 Bilder, 4K 4 Tasks / 7 Bilder), gegen 4.13 = Baustein 0.4.7:

| Clip | 4.13 (0.4.7) | 4.16 (Pixel-SPU) | 4.18 (+ PPU-Aufteilung + Entropy) |
|---|---:|---:|---:|
| Blizzard 1440p | 104,7 | 112,8 (+7,7 %) | 125,3 (+19,7 %) |
| Costa Rica 1440p | 109,0 | 117,4 (+7,7 %) | 128,1 (+17,5 %) |
| Costa Rica 4K | 51,2 | 55,3 (+8,0 %) | 58,0 (+13,3 %) |
| Konfetti 1440p | 106,6 | 115,7 (+8,5 %) | 119,2 (+11,8 %) |
| Wald 4K | 46,2 | 49,7 (+7,6 %) | 50,1 (+8,4 %) |
| London 4K | 59,3 | 63,4 (+6,9 %) | 63,1 (+6,4 %) |
| Elden 1440p | 73,9 | 74,1 (+0,3 %) | 76,7 (+3,8 %) |
| Feuerwerk 4K | 18,9 | 18,9 (±0 %) | 19,5 (+3,2 %) |

- Lauf B mit 4.18 (große Frames, 4 Tasks / 7 Bilder): Blackmagic-Stopp 64,3 -> 70,8, Norwegen 41,7 -> 45,1, Wald ab 1:00
  41,8 -> 45,4, inter1440 19,9 -> 19,9; bitgenau bis auf den bekannten Stopp von bmpc4k24 mit den Pools 6/12 (Frame 75).
- Entropy je Frame mit dem Prototyp: Elden 12,05 -> 11,64 ms (-3,4 %; geschätzt waren -2,5 %), Feuerwerk -6,7 %.
- **Gefunden beim Prüfen: mit 3 Tasks ist 4.18 in 4K langsamer als 0.4.7** (London 59,3 -> 52,9, -10,8 %; Costa Rica
  4K -3,8 %, Wald -2,0 %, Feuerwerk -4,3 %). Mit 3 Tasks halten ganze Frames als Aufträge nur 3 der 4 Pixel-SPEs
  beschäftigt; 4.16 mit Hälften war dort +5,9 bis +8,3 % schneller als 0.4.7. TEE Vanced nimmt 3 Tasks nur als letzten
  Rückfall (6/3/6), sonst 8/4/10.
- **4.19** = 4.18 + ganze Frames nur mit mindestens so vielen Tasks wie Pixel-SPEs (sonst Hälften wie 0.4.7). Die
  SPU-Programme sind ladegleich mit 4.18. Lauf A (results/ps3-161-vp9-20261128-091148.log): bitgenau, die
  Voreinstellungen wie 4.18 (Blizzard +19,6 %, Costa Rica +17,5 %, Costa Rica 4K +13,5 %, Konfetti +11,6 %, Wald +8,7 %,
  London +6,1 %, Elden +3,8 %, Feuerwerk +3,2 % gegen 0.4.7), und mit 3 Tasks jetzt +7,5 bis +9,5 % statt bis −10,8 %
  (London 59,3 -> 63,9). 4.19 wird als 0.4.8 ausgeliefert (Abnahme: `.unlazy/v048/GATES.md`).

## Danach: 0.4.9 (Test-App 4.20) und die verworfene 4.21

- **4.20** = 0.4.8 + Entropy-Agent 2 (Maßnahmen 2 und 3 zum Teil: Token-Baum über ONE mit dem häufigen Ausgang als
  Durchfall, Koeffizientenschleife, DC_PRED ohne Aufruf, Bewegungsvektor-Bäume). Gerechnet: Elden −2,4 %, Feuerwerk
  −3,2 % Entropy-Zeit. Konsole (Läufe 102943 und 110937): bitgenau, Speicher gleich; gegen 0.4.8 Elden 76,7 → 78,3
  (+2,1 %; Entropy −2,1 %), Feuerwerk 19,5 → 20,0 (+2,6 %; −3,2 %), London +1,3 %, Wald +1,0 %, sonst ±0 bis +0,3 %,
  große Frames +0,4 bis +1,5 %. **Als 0.4.9 ausgeliefert** (Abnahme `.unlazy/v049/GATES.md`).
- **4.21** = 4.20 + Teilung in Hälften, sobald zwei Pixel-SPEs frei sind und kein Auftrag wartet: Feuerwerk +2,5 %,
  aber Wald 4K −4,9 % und London −2,8 % (Lauf 104926, Regel vorher festgelegt) – verworfen.

## Danach: 0.4.10 (Test-App 4.23) und die PPU-Messung

- **PPU als dritter Entropy-Arbeiter** (TEE gefragt, Test-App 4.22 mit EFAST + EPPU, Lauf 114548): der Parser auf der PPU
  ist allein 1,9-mal, neben einem beschäftigten zweiten Thread 3,8-mal so langsam wie eine SPE (Elden 43,3 / 85,3 ms
  gegen ~22,7 ms für das ganze Frame). Bei 8 Kachelspalten bestenfalls -5 % (Elden) / -10 % (Feuerwerk), im Player nichts.
  Nicht weiter verfolgt.
- **4.23** = 0.4.9 + Entropy-Agent 3 (find_mv_refs ohne Neuladen, Inter-Kontext und ctx_tx_size ohne Sprünge,
  Partitions-Tabelle je Kachel, Cache-Leeren). Gerechnet Elden -3,4 %; Konsole (Läufe 124519, 130546): Elden 78,3 ->
  81,2 (+3,7 %; Entropy -3,9 %), Wald +2,6 %, Feuerwerk +2,0 %, London +1,4 %, sonst +0,2 bis +0,3 %, große Frames +0 bis
  +5 %. **Als 0.4.10 ausgeliefert** (Abnahme `.unlazy/v0410/GATES.md`).

## Danach: vierte Entropy-Runde (4.24), nicht ausgeliefert

- **4.24** = 0.4.10 + Entropy-Agent 4: die Kachelspalten der beiden Entropy-SPUs nach Bytes geteilt, wo die alte Regel
  einer SPU etwa eine Spalte mehr lässt (geteilte Bitmaske statt Zähler), dazu das Vorzeichen in der zählenden
  Koeffizientenschleife früher. Konsole EFAST (Lauf 143124): bitgenau; beim Feuerwerk Warten 2,2 -> 0,4–1,0 ms je SPU,
  Entropy -3,5 %; sonst unverändert.
- **Nicht ausgeliefert:** TEE Vanced spielt Ströme über 28 Mbit/s in 1440p, das Feuerwerk läuft dort nie in 4K; sonst kein
  Gewinn, aber 944 Byte lokaler Speicher und ein neues SPU-Protokoll. Geprüfter Kandidat in `entropie-4/`.

## Abends: 4K60 und 0.4.11 (Test-App 4.26)

- TEE: „können wir nicht sogar mittlerweile TEE Vanced auf 4k 60 fps mal ausprobieren?“ Costa Rica 4K (LXb3EKWsInQ) ist
  ein echter 4K60-Strom ohne auslassbare Frames. Modul-Test im Takt mit 0.4.10: 8/5 59,8 gezeigt/s, höchstens 135 ms zu
  spät. Im Player (TEE Vanced Test 25, 8/5/6): 58,5 von 59,94, ~100 ms hinten, viele Bilder zu spät - es fehlen etwa
  2 %, mit Luft 5–10 %.
- **0.4.11** = 0.4.10 + Pixel-Runde für 4K60 (filter4, flat-Tests, Läufe der Größe 16, mc_h16): Emulator -2,3 bis -3,1 %
  Takte, Konsole Costa Rica 4K60 +1,5 %, London +1,1 %, Wald +0,6 % (die vorher gesetzte Schwelle +1 % verfehlt), nichts
  langsamer; im Takt 8/5 59,9 gezeigt/s, am Ende 22 ms hinten. Ausgeliefert mit offen genannter Ausnahme.

## Konsolenplan ab 7:55 (vor dem ersten Lauf mit TEE Vanced abzustimmen; so gelaufen, siehe oben)

1. **4.16** (Pixel-SPU neu, PPU wie 0.4.7): Lauf A, acht Zielclips, SPEs allein, Modul-Test. Gegen 4.13 zeigt das den Gewinn
   der Pixel-SPU.
2. **4.18** (dazu PPU-Aufteilung und Entropy-Prototyp): derselbe Lauf.
   - Bei den Pixel-gebundenen Clips zeigt der Unterschied zu 4.16 die Aufteilung.
   - Bei Elden zeigt er die Entropy (die Aufteilung ändert dort laut Modell nichts).
   - 4.17 (ohne Entropy-Prototyp) nur, wenn das nicht eindeutig ist.
3. **Für die bessere Fassung:** Lauf B mit den großen Frames (Blackmagic-Stopp, Wald ab 1:00, Norwegen, inter1440).
4. Ausgeliefert wird nur, was bitgenau und schneller ist, als 0.4.8. Danach misst TEE Vanced im Player.

## Was danach am meisten verspricht

- **Für Elden (1440p60, Entropy-gebunden):** die Entropy-Maßnahmen. Zuerst ein Konsolenlauf mit dem vorhandenen Schalter
  `VP9_COEF_TICKS`; er zeigt, wie viel Token-Zeit außerhalb der Koeffizientenschleife liegt.
- **Für 4K:** je nach Konsolenergebnis von 4.17 die Alt-Refs auf 4 SPEs, die billigere Records-Kopie und der günstigere
  MC-Verteiler (`mc_block`, −35 bis −45 Takte je Aufruf, geschätzt).
