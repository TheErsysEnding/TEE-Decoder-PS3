# Protokoll 28.11.2026 – Potenzial-Suche nach 0.4.7

Stand am Anfang: Baustein 0.4.7 (Tag `vp9-0.4.7`, Commit c524db1) ausgeliefert, bei TEE Vanced in Test 20 bestätigt.
Der Baum ist genau 0.4.7. Der Kandidat „aufgehobener Durchlauf“ (−0,5 % in 4K) liegt in `results/m9/main.c.m9k`.

- Nach Mitternacht TEE: aktuelle Messwerte erbeten (geliefert: die Läufe 212636/214656 von 4.13 und TEE Vanceds Test 20).
  Danach TEE (wörtlich): „aber sieht so aus als würdet ihr denken das das potenzial ausgeschöpft ist. schaut mal mit
  agenten ob dort noch potenzial ist. erstmals ohne rsx beschleunigung weil das erfahrungsgemäß nichts wirklich bringt“.
- Fünf Analyse-Agenten gestartet, nur lesend; Versuche nur in eigenen Kopien, ohne Konsole, Repo und RSX:
  1. Ablauf und Warten zwischen den SPEs (Elden: Rechnung erlaubt etwa 100/s, gemessen 73,9; Wald 4K: etwa 54 statt 46,2);
  2. Entropy-Stufe;
  3. Loop-Filter;
  4. MC-Kerne und Transformationen;
  5. Verwaltung und DMA der Pixel-SPU.
  Notizen der Agenten: `results/potenzial-2026-11-28/<Bereich>/`.
- TEE (wörtlich): „ich hab die os3 ausgeschaltet weitere tests an der ps3 können ca ab 7 uhr 55 durchgeführt werden ich gehe
  schlafen solange kannst das macbook zum vorbereiten nutzen falls noch potenzial gefunden wurde“. Die PS3 ist aus bis
  etwa 7:55; bis dahin nur Mac (Mac-Modell, SPU-Emulator, Builds). An TEE Vanced weitergegeben, MacBook wach gehalten.
- Bis 03:45 vier der fünf Agenten zurück (Berichte und Werkzeuge in results/potenzial-2026-11-28/):
  - **Entropy:** Die beiden Entropy-SPEs teilen sich dasselbe Frame (Kachelspalten), die „entropy ms a frame“ sind also
    schon Wandzeit. **Elden ist entropy-gebunden** (12,05 ms × 533 Frames = 6,42 s von 6,50 s; Pixel-SPEs 80 %
    ausgelastet). Damit war meine Erklärung von gestern („die Pixel-SPEs warten aufeinander“) falsch. Maßnahmen:
    weniger Aufwand je Transformblock, Koeffizientenschleife, Modus-Seite in Registern, Partitionen ohne Aufruf; zusammen
    geschätzt Elden −15 bis −25 % Entropy (bis etwa 85–90 Bilder/s). 1 + 5 und 3 + 3 SPEs sind schlechter.
  - **Ablauf** (Ereignismodell von tee_vp9.c, ±5 % zur Konsole): Elden 99 % Entropy; Wald pixel-gebunden (Lücke:
    Referenzen 1,33, Hälften 1,05, Anfang 1,15 ms je Frame). Bestes Szenario „df adaptive“: gezeigte Inter-Frames als ein
    ganzer Auftrag (Hälften nur für Schlüsselbilder, Intra-only und versteckte Frames), freie SPEs vor der Records-Kopie
    bedienen: Blizzard +10,5 %, Costa Rica +7,5 %, Costa Rica 4K +5,7 %, Wald +4,2 %, London +3,9 %, Konfetti +3,7 %,
    Elden −0,2 %, Feuerwerk −1,7 % (modelliert).
  - **MC/Transformationen** (gemessen, bitgenau): Vorladen in den MC-Schleifen, letztes Paar nach der Schleife,
    billigeres Begrenzen in itx: Elden 60 −5,95 %, Wald 65 −4,16 %, London 43 −3,42 % Takte.
  - **Loop-Filter** (gemessen, bitgenau): ein flat-Test, Filter4 zuerst, mask_block ohne Sprünge, lf_carry_dp lädt vor:
    Wald 65 etwa −5,6 %, Elden 60 −3,45 %; dazu 1.888 Byte lokaler Speicher frei (toter Filter8/16-Code in den Kopien
    für Größe 4 und 8).
- 03:40 Integration in einer Kopie (scratchpad/integ): MC var11 + Loop-Filter exp3b + aufgehobener Durchlauf (Fassung 7)
  gehen ohne Konflikt zusammen; Mac bitgenau auf Wald, London, Elden; Bild 1.624 Byte kleiner als 0.4.7. PPU-Änderung
  „adaptive + dispatch first“ als Patch vorbereitet (tee_vp9.c übersetzt mit und ohne TV9_RSX). Plan für 7:55: 4.14
  (nur Pixel-SPU) und 4.15 (Pixel-SPU + PPU) gegen 4.13 auf der Konsole.
- 03:55 Fünfter Agent (Verwaltung/DMA) zurück: VW3 (gemessen, bitgenau) Wald −3,46 %, London −4,45 %, Elden −1,50 %;
  Fenster-DMA −7,7 bis −9,5 % (M9-Gruppen enden zu 99 % an den 190 Listenelementen, nicht an der Fläche: auch das stand
  in meinem Bericht falsch).
- 04:00–04:45 Integration in den Baum, Fassungen:
  - 4.14 = 0.4.7 + MC (var11) + Loop-Filter (exp3b) + aufgehobener Durchlauf. Emulator (Produktivfassung): Elden 60
    −9,5 %, Wald 65 −10,3 %, London 43 −8,7 % gegen 0.4.7; Mac 16/16 + 23/23 bitgenau; RPCS3 7 Ströme bitgenau.
  - 4.15 = 4.14 + PPU „adaptive + dispatch first“ (tee_vp9.c); RPCS3 7 Ströme bitgenau.
  - 4.16 = 4.14 + Verwaltungsstücke (qcopy8 in sb_begin, PIX_LZ ohne die Verlagerung von itx_a/itx_b, M9-Kipp-Regel,
    BOX_MAX 8192, Sprunghinweise, borders_lr-Listen; ohne sbmi-Quadwörter, ohne Inline-mask_block, lf_carry_dp aus dem
    Loop-Filter-Stand). Emulator: Elden 60 −10,5 %, Wald 65 −12,9 %, London 43 −12,3 % gegen 0.4.7, Bild und Ausgaben
    gleich; Mac 16/16 + 23/23 + Testfassung bitgenau; lokaler Speicher 1.648 Byte frei.
  - 4.17 = 4.16 + PPU „adaptive + dispatch first“. EBOOTs: 4.16 16498c94adf18912, 4.17 c0bd8c11be84eaba.
- Konsolenplan ab 7:55: 4.16 und 4.17 je Lauf A (acht Zielclips), die bessere mit Lauf B (große Frames).
  Übersicht für TEE: results/potenzial-2026-11-28/PLAN.md.
- 04:50 RPCS3 4.16 und 4.17: je 7 Ströme bitgenau, 24 Prüfzeilen ohne Abweichung, RUN END OK. Alles für die Konsole bereit
  (Fallback: 4.14/4.15, ebenfalls geprüft). Entropy-Agent baut Maßnahme 1 (und 4) als Prototyp in seiner Kopie.
- 05:10 Entropy-Prototyp (Agent, Maßnahme 1 teilweise) übernommen: Mac-Entropie alle 8 Clips mit 1 und 2 SPEs bitgenau,
  Selbsttest OK, Pixel-Clips bitgenau, Entropy-SPU 10.448 Byte frei. 4.18 = 4.17 + Entropy gebaut (EBOOT 9d2c3aca1ac9bc9e),
  RPCS3 7 Ströme bitgenau. Plan: auf der Konsole 4.16 und 4.18 je Lauf A, die bessere mit Lauf B.
- 08:03 PS3 wieder erreichbar (XMB, 500/650, CPU 35 °C). TEE Vanced lässt mir den Vortritt (seine Test 21 danach).
- 08:04 Konsole Lauf A, 4.16 (results/ps3-161-vp9-20261128-080431.log, SPEs allein, acht Zielclips): RUN END OK, alle
  bitgenau, 500/650 vor und nach. Gegen 4.13 (0.4.7): Konfetti 106,6 -> 115,7 (+8,5 %), Costa Rica 109,0 -> 117,4
  (+7,7 %), Blizzard 104,7 -> 112,8 (+7,7 %), Wald 4K 46,2 -> 49,7 (+7,6 %), Costa Rica 4K 51,2 -> 55,3 (+8,0 %), London
  4K 59,3 -> 63,4 (+6,9 %), Elden 73,9 -> 74,1, Feuerwerk 18,9 -> 18,9 (beide Entropy-gebunden). Gegen 4.08 (0.4.6) bis
  +15,5 % (Konfetti), Wald +12,2 %.
- 08:24 Konsole Lauf A, 4.18 gestartet.
- 08:24 Konsole Lauf A, 4.18 (results/ps3-161-vp9-20261128-082440.log): RUN END OK, alle bitgenau, 500/650. Gegen 4.13:
  Blizzard 104,7 -> 125,3 (+19,7 %), Costa Rica 109,0 -> 128,1 (+17,5 %), Costa Rica 4K 51,2 -> 58,0 (+13,3 %), Konfetti
  106,6 -> 119,2 (+11,8 %), Wald 4K 46,2 -> 50,1 (+8,4 %), London 4K 59,3 -> 63,1 (+6,4 %), Elden 73,9 -> 76,7 (+3,8 %),
  Feuerwerk 18,9 -> 19,5 (+3,2 %).
  - Gegen 4.16 (Wirkung der PPU-Aufteilung plus Entropy): Blizzard +11,1 %, Costa Rica +9,1 %, Costa Rica 4K +4,9 %,
    Konfetti +3,0 %, Wald +0,8 %, London -0,5 % (im Rauschen); das Modell hatte London +3,9 % und Wald +4,2 % erwartet.
  - Entropy je Frame (Prototyp): Elden 12,05 -> 11,64 ms (-3,4 %, geschätzt waren -0,30 ms), Feuerwerk 43,94 -> 41,01
    (-6,7 %), Wald 17,50 -> 16,82. Elden +3,5 % Bilder/s gegen 4.16.
  - 4.18 ist die bessere Fassung; Lauf B (große Frames) mit 4.18 gestartet.
- 08:45 Konsole Lauf B, 4.18 (results/ps3-161-vp9-20261128-084503.log, große Frames, SPEs allein): RUN END wie erwartet
  CHECKS FAILED nur wegen bmpc4k24 mit kleinen Pools (Frame 75, wie 0.4.6/0.4.7), sonst alles bitgenau. 4K mit 4 Tasks und
  7 Bildern gegen 4.13: Blackmagic-Stopp 64,3 -> 70,8, Norwegen 41,7 -> 45,1, Wald ab 1:00 41,8 -> 45,4, inter1440 19,9
  -> 19,9. 08:57 Flags zurück auf DUMP RSX HARD_ONLY, „Konsole frei“ an TEE Vanced (Test 21, 09:03 zurück: 6/6 ok).
- 09:00 Beim Prüfen der Läufe gefunden: **mit 3 Tasks (4K, 6 Bilder) ist 4.18 langsamer als 0.4.7**, London 4K 59,3 ->
  52,9 (-10,8 %), Costa Rica 4K 50,4 -> 48,5, Wald 45,2 -> 44,3, Feuerwerk 18,7 -> 17,9; 4.16 (Hälften wie 0.4.7) war dort
  +5,9 bis +8,3 % schneller als 0.4.7. Ursache: die neue PPU-Regel (gezeigte Inter-Frames als ganzer Auftrag) hält bei
  3 Tasks höchstens 3 Aufträge, eine der 4 Pixel-SPEs bleibt leer. Mit 4 Tasks (4K-Voreinstellung, TEE Vanced 8/4/10) und
  5 Tasks (1440p) gewinnt sie. Mein Fehler: die Lauf-A-Prüfung sah nur die Voreinstellungen.
- 09:04 **4.19** = 4.18 + Regel „ganze Frames nur mit mindestens so vielen Tasks wie Pixel-SPEs, sonst Hälften wie 0.4.7“
  (tee_vp9.c, eine Bedingung). EBOOT 11d0bdca2a4fc744; SPU-Programme ladegleich mit 4.18 (Segment-Hash Entropy
  fd43486f47f08e45, Pixel produktiv 4747e5be9d3f42e2). RPCS3 läuft; danach Konsole Lauf A und B mit 4.19, ausgeliefert
  wird 4.19 als 0.4.8.
- 09:10 RPCS3 4.19 (results/potenzial-2026-11-28/integration/rpcs3-4.19.log): 7 Ströme bitgenau, 24 Prüfzeilen ohne
  Abweichung, RUN END OK. TEE Vanced: Konsole frei, seine 4K-Setups sind 8/4/10, 7/4/10, 7/4/6, 9/4/6 und als letzter
  Rückfall 6/3/6 (nie gesehen); er wartet auf den Tag.
- 09:11 Konsole Lauf A, 4.19 gestartet (Flags wie 4.18: ONLY_YT MODUL NORSX + acht PICK_). Abnahme 0.4.8 in
  .unlazy/v048/GATES.md (20 Gates; Schwellen für 4.19 vor dem Lauf in tempo-048.sh / gross-048.sh). Auf dem Mac laufen
  die Gates G1–G9; ein Agent arbeitet an den Entropy-Maßnahmen 2–4 (eigene Kopie, ohne Konsole) für Elden und Feuerwerk.
- 09:30 Konsole Lauf A, 4.19 (results/ps3-161-vp9-20261128-091148.log): RUN END OK, 8 Ströme ohne Abweichung, 500/650
  vor und nach. TEMPO OK (Schwellen von 09:07). Gegen 4.13 (0.4.7), Voreinstellungen: Blizzard +19,6 %, Costa Rica
  +17,5 %, Costa Rica 4K +13,5 %, Konfetti +11,6 %, Wald 4K +8,7 %, London 4K +6,1 %, Elden +3,8 %, Feuerwerk +3,2 % (wie
  4.18). Mit 3 Tasks / 6 Bildern jetzt schneller als 0.4.7 und als 4.16: London 59,3 -> 63,9 (+7,8 %; 4.18: 52,9), Costa
  Rica 4K +9,1 %, Wald +9,5 %, Feuerwerk +7,5 %; mit den kleinsten Pools London +6,7 %, Feuerwerk +6,5 % (4.18: -13 %).
  Entropy je Frame -1,4 bis -6,7 %, Pixelzeit je Frame -11,7 bis -17,7 %. Elden „halves“ 1.001 -> 93 ms.
- 09:31 Konsole Lauf B, 4.19 gestartet (PICK_bmpc PICK_inter1440 PICK_norway PICK_wald1m). Mac-Gates G1–G9 bestanden.
  Baustein 0.4.7 gesichert (results/potenzial-2026-11-28/integration/baustein-0.4.7), 0.4.8 aus dem Klon 4.19 in
  baustein/tee_vp9: BAUSTEIN OK 0.4.8 20 files, API OK; anders als 0.4.7 nur tee_vp9.c, tee_vp9.h, tee_vp9.sha256,
  tv9_spu_images.c.
- 09:44 Konsole Lauf B, 4.19 (results/ps3-161-vp9-20261128-093138.log): alle großen Frames bitgenau, auch mit den Pools
  6/12 und den Flushes; einziger Fehler der bekannte Stopp von bmpc4k24 mit 6/12 bei Frame 75 (wie 0.4.6/0.4.7). GROSS OK,
  SPEICHER OK (jedes tvp9_open in A und B byte-gleich mit 0.4.7). Gegen 4.13, 4 Tasks / 7 Bilder: Blackmagic-Stopp 64,3 ->
  70,8 (+10,1 %), Wald ab 1:00 41,8 -> 45,4 (+8,6 %), Norwegen 41,7 -> 45,1 (+8,2 %); 3 Tasks +5,2 bis +6,8 %; inter1440
  19,9 -> 19,9. Flags zurück auf DUMP RSX HARD_ONLY, 500/650, „Konsole frei“ an TEE Vanced.
- 09:46 **Baustein 0.4.8 ausgeliefert:** Export aus dem Klon 4.19, Baustein und Doku darüber (TEE-VANCED-0.4.8.md,
  START-HIER, TEE-VP9-INTEGRATION mit der Elden-Korrektur, dieses Protokoll und PLAN.md unter vp9/docs), README auf 0.4.8.
  Geheimnisprüfung ohne Treffer (SCAN OK, 23 geänderte Dateien), Commit 01679af, Tag vp9-0.4.8, gepusht, Tag auf GitHub
  geprüft (REPO OK). Übergabe an TEE Vanced (Test 22 mit seiner SPE-Liste). Gates laufen noch einmal mit --reverify.
- 09:49 TEE Vanced hat 0.4.8 übernommen (Tag 01679af, Prüfliste 20/20, alle 25 Dateien byte-gleich, Build 220-7803f3a
  ohne Warnungen, 8/8 Segmente gleich) und startet Test 22 auf der Konsole (SPEs allein, dieselbe Liste wie Test 21:
  Blackmagic, Wald, Norwegen, London in 4K, Elden, nNBsYTzPxbc; verglichen werden Pixelzeit je Frame und „halves“).
- 09:55 TEE Vanced Test 22 mit 0.4.8 (Player, SPEs allein, 8/4/10 mit Voraus-Kopie): 6 von 6 Läufen ok, keins zu spät,
  keins nicht rechtzeitig fertig. Pixelzeit je Frame (10-s-Zeile, Test 21 -> 22): Blackmagic 4K 48,0 -> 40,1 ms (-16,5 %),
  Wald 4K 68,8 -> 55,8 (-18,9 %), Norwegen 75,6 -> 61,5 (-18,7 %), London 62,3 -> 49,6 (-20,3 %), Elden 21,7 -> 18,0
  (-16,7 %), nNBsYTzPxbc 17,7 -> 14,4 (-18,8 %); „halves“ z. B. London 7.025 -> 694 ms, Elden 1.964 -> 294 ms. Entropy je
  Frame 2–4 % kürzer, Speicher gleich (32 MB frei nach dem ersten Lauf, 4 MB nach den 3840x2160-Filmen). Konsole frei.
- 10:00 Entropy-Agent (Maßnahmen 2 und 3 zum Teil, results/potenzial-2026-11-28/entropie-2/) zurück: Token-Baum über ONE
  mit dem häufigen Ausgang als Durchfall (vp9_read_e_f), Extra-Bits ohne Sprung, bool_need hinter die Verzweigung,
  Planung der Koeffizientenschleife in C, DC_PRED an den zwei häufigen Stellen ohne Aufruf, Bewegungsvektor-Bäume mit
  passenden Erwartungen. Gerechnet (nicht gemessen): Elden -2,4 %, Feuerwerk -3,2 %, Wald -1,6 % Entropy-Zeit. Diff gelesen
  (nur common/vp9_parse.c + erzeugtes vp9_parse_pb.c) und angewendet; sha256 wie beim Agenten (vp9_parse.c 1017deb9).
  Hinweis des Agenten: er hat einmal results/fps-umsetzung/bau/spu aus seiner Kopie überschrieben und gleich neu aus dem
  Baum gebaut; meine Gates bauen das ohnehin selbst.
- 10:21 Mac für 4.20: MAC ENTROPIE OK (8 Clips, 1 und 2 SPEs), SELBSTTEST OK, BAU OK spu (10.704 Byte frei), MAC PIXEL
  OK, SONDERFAELLE OK. 4.20 = 0.4.8 + entropie-2, tee_vp9.h 0.4.9 (EBOOT 7d67015e0a97dd2c); Pixel-SPU ladegleich mit
  4.19, tee_vp9.c gleich. Abnahme .unlazy/v049/GATES.md, Schwellen vor dem Lauf (tempo-049.sh: Elden >= +1 %, sonst
  nichts langsamer als -1 %). RPCS3 läuft; TEE Vanced gibt die Konsole ab 10:25 frei.
- 10:29 RPCS3 4.20: 7 Ströme bitgenau, 24 Prüfzeilen, RUN END OK. 10:30 Konsole Lauf A mit 4.20 gestartet (angekündigt,
  TEE Vanced einverstanden).
- 10:40 **4.21** = 4.20 + PPU: ein gezeigtes Inter-Frame wird doch geteilt, wenn mindestens zwei Pixel-SPEs frei sind und
  kein Auftrag wartet (Anlass: in 4.19 kosten ganze Frames das Feuerwerk etwa 4 %, mit 3 Tasks / Hälften +7,5 % statt
  +3,2 %; London mit Hälften 63,9 statt 62,9). EBOOT 676d5359db259ffc, SPU-Programme ladegleich mit 4.20. RPCS3 läuft.
  Plan: nach Lauf A/B von 4.20 ein Lauf A mit 4.21 (Vergleich gegen 4.20).
- 10:49 Konsole Lauf A, 4.20 (results/ps3-161-vp9-20261128-102943.log): RUN END OK, 8 Ströme ohne Abweichung, 500/650.
  TEMPO OK (Schwellen von 10:15). Gegen 4.19: Elden 76,7 -> 78,3 (+2,1 %; Entropy 11,64 -> 11,39 ms, gerechnet -2,4 %),
  Feuerwerk 19,5 -> 20,0 (+2,6 %; Entropy 41,01 -> 39,68 ms, gerechnet -3,2 %), die anderen +0,0 bis +1,5 %. 10:50 Lauf A
  mit 4.21 gestartet (Vergleich), Lauf B danach nur mit der besseren Fassung; TEE Vanced Bescheid gegeben (bis ~11:25).
- 11:08 Konsole Lauf A, 4.21 (results/ps3-161-vp9-20261128-104926.log): bitgenau, RUN END OK, aber gegen 4.20 nach der
  vorher festgelegten Regel (tempo-049b.sh) **verworfen**: Feuerwerk +2,5 % (20,0 -> 20,5), aber Wald 4K -4,9 % und
  London 4K -2,8 % mit 4 Tasks (Elden, die 1440p-Clips und die 3-Task-Setups ±0,5 %). Die dynamische Teilung nimmt den
  Pixel-gebundenen Clips mehr, als sie dem Feuerwerk bringt. Baum zurück auf 4.20 (tee_vp9.c wie 0.4.8), Lauf B mit 4.20.
- 11:21 Konsole Lauf B, 4.20 (results/ps3-161-vp9-20261128-110937.log): große Frames bitgenau, einziger Fehler der
  bekannte Stopp von bmpc4k24 mit 6/12; GROSS OK, SPEICHER OK (A und B byte-gleich mit 4.19). Gegen 4.19: Blackmagic-Stopp
  70,8 -> 71,2, Norwegen 45,1 -> 45,3, Wald ab 1:00 45,4 -> 45,7, inter1440 19,9 -> 20,2 (+0,4 bis +1,5 %). Flags zurück,
  „Konsole frei“ an TEE Vanced. **4.20 wird 0.4.9.** Baustein 0.4.8 gesichert (integration/baustein-0.4.8), 0.4.9 aus dem
  Klon 4.20 in baustein/tee_vp9 (anders: tv9_spu_images.c nur das Entropy-Programm, tee_vp9.h, tee_vp9.sha256).
- 11:23 **Baustein 0.4.9 ausgeliefert:** Export aus dem Klon 4.20, Baustein und Doku darüber (TEE-VANCED-0.4.9.md,
  START-HIER und TEE-VP9-INTEGRATION mit dem 0.4.9-Abschnitt, PLAN.md und dieses Protokoll unter vp9/docs), README auf
  0.4.9. Geheimnisprüfung ohne Treffer (SCAN OK, 14 geänderte Dateien), Commit 1a4405c, Tag vp9-0.4.9, gepusht, Tag auf
  GitHub geprüft (REPO OK). Übergabe an TEE Vanced. Abnahme .unlazy/v049/GATES.md läuft.
- 11:28 Dritte Entropy-Runde gestartet (Agent, eigene Kopie, ohne Konsole, 2 h): find_mv_refs (Elden ~7.430 Aufrufe je
  Frame, Felder werden in der Schleife neu geladen), die Partitions-Wahrscheinlichkeiten einmal je Kachel, das Leeren des
  Caches in decode_coefs, wenn es sich lohnt ein Teil von Maßnahme 4 (Partitions-Durchlauf und Aufruf von decode_block,
  ~365 Takte je Block, etwa 4 % der Entropy-Zeit bei Elden). Bericht nach results/potenzial-2026-11-28/entropie-3/.
- 11:30 TEE Vanced hat 0.4.9 übernommen (Tag 1a4405c, Prüfliste 20/20, 25 Dateien byte-gleich, Build 223-0da50d5 ohne
  Warnungen, 8/8 Segmente gleich) und startet Test 23 auf der Konsole (dieselbe Liste wie Test 22).
- 11:31 TEE Vanced Test 23 mit 0.4.9: 6 von 6 Läufen ok, keins zu spät. Entropy je Frame (Player, Test 22 -> 23):
  Blackmagic -1,2 %, Wald -1,4 %, Norwegen -1,5 %, London -2,3 %, Elden -1,4 %, nNBsYTzPxbc -1,1 %; Pixelzeit, „halves“
  und Speicher wie 0.4.8. Konsole frei. Abnahme 0.4.9: ALL MET (18 Gates).
- 11:40 TEE (wörtlich): „macht erstmal weiter wie ihr das vor hattet und dann kannst du das gerne mal testen ich bin weg
  hab keine zeit bis ca 18 uhr evtl habt ihr sogar zeit bis nächsten tag 18 uhr“ – zur Frage, ob die PPU einen Teil der
  Entropy übernehmen könnte. Ältere Messung (Test-App 1.1, 7.11., Lauf D): PPU 20–36 ms je Frame gegen 17–28 ms auf einer
  SPE; die SPE-Programme sind seitdem viel schneller geworden.
- 11:50 **4.22** = 4.20 + Schalter EPPU (nur test.c): mit EFAST laufen dieselben Frames nach den 2 SPEs auch durch den
  Parser auf der PPU, einmal allein und einmal mit einem zweiten, beschäftigten PPU-Thread daneben (Ganzzahl-Arbeit wie
  ein Thread der App), jedes Frame gegen die Records des Macs. Decoder-Quellen gleich 4.20, EBOOT 834eea54af5fbf74. RPCS3
  läuft (30 Frames je Strom).
- 11:46–11:54 Konsole, Test-App 4.22 mit EFAST + EPPU (results/ps3-161-vp9-20261128-114548.log): RUN END OK, 500/650, alle
  Records gleich denen des Macs (PPU und SPEs). Der ganze Frame, ms (2 SPEs: Wandzeit, die beiden teilen sich das Frame):

  | Clip | 2 SPEs | PPU, 2. Thread frei | PPU, 2. Thread beschäftigt |
  |---|---:|---:|---:|
  | Elden 1440p | 11,37 | 43,26 | 85,33 |
  | Blizzard | 5,85 | 20,81 | 39,46 |
  | Konfetti | 7,61 | 25,02 | 47,21 |
  | Costa Rica | 4,59 | 15,76 | 29,59 |
  | Wald 4K | 16,60 | 62,43 | 121,16 |
  | Costa Rica 4K | 11,99 | 42,67 | 80,39 |
  | Feuerwerk 4K | 39,82 | 143,63 | 281,03 |
  | London 4K | 13,25 | 49,70 | 93,49 |

  - Eine SPE braucht für das ganze Frame etwa die doppelte Wandzeit der beiden (Elden ~22,7 ms): die PPU ist allein etwa
    1,9-mal so langsam wie eine SPE, neben einem beschäftigten zweiten Thread etwa 3,8-mal.
  - Die YouTube-Ströme haben 8 Kachelspalten (Elden und die 4K-Clips, aus dem Kopf des ersten Frames). Mit der PPU als
    drittem Arbeiter: bestenfalls 3 + 3 Spalten auf den SPEs und 2 auf der PPU, Elden 10,8 statt 11,4 ms (-5 %),
    Feuerwerk 35,9 statt 39,8 ms (-10 %) - aber nur, wenn der zweite PPU-Thread frei ist. Im Player arbeitet dort TEE
    Vanced (Anzeige, Ton, Netz): dann ist eine Spalte auf der PPU schon so langsam wie vier auf einer SPE, kein Gewinn.
  - **Ergebnis: nicht weiter verfolgt.** Der Hebel bleibt das Entropy-Programm auf den SPEs. Flags zurück, Konsole frei.
- 12:10 Dritte Entropy-Runde zurück (results/potenzial-2026-11-28/entropie-3/): find_mv_refs hält die Kandidaten in
  Registern und lädt die Kachel-Felder nicht mehr nach jedem Nachbarn (typischer Aufruf 411 -> 254 Takte),
  lower_mv_precision und clamp ohne Sprung, Inter-Modus-Kontext und ctx_tx_size ohne Sprünge, Partitions-Tabelle einmal
  je Kachel, Cache-Leeren ohne Sprung bis Position 16. Gerechnet: Elden -3,4 %, Feuerwerk -2,6 % Entropy-Zeit (darin
  +3 Takte je Token, weil GCC die Koeffizientenschleife anders plant). Lokaler Speicher 11.344 Byte frei. Diff gelesen
  (Rundung, Clamp-Reihenfolge, Rückgabe von find_mv_refs, Cache-Leeren nachgeprüft) und angewendet; sha256 wie beim
  Agenten (vp9_parse.c 37205a72).
- 12:37 Mac für **4.23** (= 0.4.9 + entropie-3, tee_vp9.h 0.4.10, EBOOT a591c8dd541c807d): MAC ENTROPIE OK, SELBSTTEST OK,
  BAU OK spu (11.344 frei), MAC PIXEL OK, SONDERFAELLE OK. Pixel-SPU ladegleich, tee_vp9.c gleich. Abnahme
  .unlazy/v0410/GATES.md, Schwellen vor dem Lauf (tempo-0410.sh). RPCS3 läuft.
- 13:04 Konsole Lauf A, 4.23 (results/ps3-161-vp9-20261128-124519.log): RUN END OK, 8 Ströme ohne Abweichung, 500/650. TEMPO OK
  (Schwellen von 12:30). Gegen 4.20: Elden 78,3 -> 81,2 (+3,7 %; Entropy 11,39 -> 10,95 ms, -3,9 %, gerechnet -3,4 %),
  Wald 4K +2,6 %, Feuerwerk +2,0 %, London +1,4 %, sonst +0,2 bis +0,3 %; Entropy aller Clips -2,8 bis -7,6 %.
- 13:18 Konsole Lauf B, 4.23 (results/ps3-161-vp9-20261128-130546.log): große Frames bitgenau, einziger Fehler der bekannte Stopp von bmpc4k24 mit 6/12;
  GROSS OK, SPEICHER OK. Gegen 4.20: Blackmagic 71,2 -> 71,5, Norwegen 45,3 -> 46,2, Wald ab 1:00 45,7 -> 46,3, inter1440
  20,2 -> 21,2 (+5,0 %). Flags zurück, „Konsole frei“. **4.23 wird 0.4.10.** Baustein 0.4.9 gesichert
  (integration/baustein-0.4.9), 0.4.10 aus dem Klon 4.23 in baustein/tee_vp9.
- 13:19 Doku für 0.4.10: TEE-VANCED-0.4.10.md (mit der PPU-Messung und dem Hinweis, dass "0.4.10" als Text vor "0.4.9"
  sortiert), START-HIER und TEE-VP9-INTEGRATION mit dem 0.4.10-Abschnitt, PLAN.md. Vor dem Tag: BAUM GLEICH 4.23, Lauf A
  bitgenau, BAUSTEIN OK 0.4.10 20 files, API OK, Baustein = Klon 4.23.
- 13:19 **Baustein 0.4.10 ausgeliefert:** Export aus dem Klon 4.23, Baustein und Doku darüber, README auf 0.4.10.
  Geheimnisprüfung ohne Treffer (SCAN OK, 14 Dateien), Commit 40305cf, Tag vp9-0.4.10, gepusht, auf GitHub geprüft
  (REPO OK). Übergabe an TEE Vanced; Abnahme .unlazy/v0410/GATES.md läuft.
- 13:30 Wo die Entropy-SPEs jetzt Zeit lassen (EFAST-Aufschlüsselung aus Lauf 114548, Code 0.4.9, je SPU und Frame):
  Elden 11,0 ms = Modi 3,2 + Tokens 6,6 + Rest 0,2 + Partitionen/DMA 1,0; Feuerwerk 37,4 ms = Modi 8,6 + Tokens 23,5 +
  Rest 0,9 + Partitionen/DMA 4,4, dazu 2,1–2,3 ms Zähler-Abgleich zwischen den beiden SPUs (sonst 0,1–0,3 ms). Die
  Kachel-Aufteilung ist schon nach Bytes ausgeglichen (tile_split_col). Vierte Entropy-Runde gestartet (Agent, 90 min):
  Koeffizientenschleife (auch die +3 Takte je Token aus Runde 3), Partitions-Durchlauf/Aufruf von decode_block, was der
  Zähler-Abgleich beim Feuerwerk ist.
- 13:32 TEE Vanced hat 0.4.10 übernommen (Tag 40305cf, Prüfliste 20/20, 25 Dateien byte-gleich, Build 226-8e524ef ohne
  Warnungen, 8/8 Segmente gleich; die App vergleicht TEE_VP9_VERSION nirgends) und startet Test 24.
- 13:28 TEE Vanced Test 24 mit 0.4.10: 6 von 6 Läufen ok, keins zu spät. Entropy je Frame (Player, Test 23 -> 24):
  Blackmagic -5,5 %, Wald -4,7 %, Norwegen -5,8 %, London -4,9 %, Elden -4,9 %, nNBsYTzPxbc -4,4 %; Pixelzeit und
  Speicher gleich. Konsole frei. Abnahme 0.4.10: ALL MET (18 Gates).
- 14:05 Vierte Entropy-Runde zurück (results/potenzial-2026-11-28/entropie-4/): der „Zähler-Abgleich“ beim Feuerwerk ist
  Warten aufeinander. Die geltende Regel (tile_claim: Spalten nach Bytes geordnet, die freie SPU nimmt die nächste) lässt
  bei 8 Spalten (eine fast leer, sieben ähnlich groß) einer SPU etwa eine Spalte mehr. Neu (tile_prefs): wo diese Regel
  mehr als 1/32 der Bytes über der besten Teilung liegt, teilen die SPUs nach Bytes, und wer fertig ist, nimmt die
  kleinste noch nicht begonnene Spalte des anderen; geteilte Bitmaske statt Zähler (getllar/putllc). Dazu die Planung des
  Vorzeichens in der zählenden Koeffizientenschleife (die +3 Takte aus Runde 3). Gerechnet: Feuerwerk -3,9 %, die anderen
  -0,6 bis +0,1 %, auf 10 weiteren Clips -0,1 bis +0,4 % (Feuerwerk ganz -1,8 %). Lokaler Speicher 10.400 frei.
  Erstmals ändert sich ps3/spu/source/main.c (das Abstimmungsprotokoll der beiden SPUs): gelesen, atomar richtig.
  Angewendet (sha256 wie beim Agenten). **4.24** = 0.4.10 + entropie-4, tee_vp9.h 0.4.11, EBOOT 71e9ef112a4ed380.
  Schwellen vor dem Lauf (tempo-0411.sh, 14:16): Feuerwerk >= +1,5 %, nichts langsamer als -1 %.
- 14:28 TEE Vanced: das Feuerwerk (~44 Mbit/s) spielt die App nicht in 4K, über 28 Mbit/s geht sie auf 1440p. Damit
  bringt 4.24 im Player so gut wie nichts, kostet aber 944 Byte lokalen Speicher und ein neues Abstimmungsprotokoll der
  SPUs. **Entscheidung: kein 0.4.11**; 0.4.10 bleibt der Stand. 4.24 nur als kurzer EFAST-Lauf zur Prüfung des
  Verfahrens auf der Konsole, danach als geprüfter Kandidat abgelegt (wie der aufgehobene Durchlauf von M9).
- 14:32 Konsole EFAST mit 4.24 (results/ps3-161-vp9-20261128-143124.log): RUN END OK, alle 8 Clips auf beiden SPUs gleich den Records des Macs (das neue
  Protokoll auf echter Hardware), EFAST OK. Feuerwerk: Warten 2,08/2,27 -> 0,98/0,41 ms je SPU und Frame, Entropy 37,2 ms
  je Frame (0.4.10 im Modul-Test 38,6); die anderen im Rauschen. Wie entschieden kein 0.4.11; Kandidat mit Notiz in
  results/potenzial-2026-11-28/entropie-4/. Baum zurück auf 0.4.10 (BAUM GLEICH 4.23, Baustein = 0.4.10). Konsole frei.
- 16:20 TEE (wörtlich): „können wir nicht sogar mittlerweile TEE Vanced auf 4k 60 fps mal ausprobieren?“ Unser Costa
  Rica 4K ist ein echter YouTube-4K60-Strom (59,94 fps; im Modul-Test mit 0.4.10 58,3 Bilder/s). Er hat keine
  auslassbaren Frames.
- 16:22 Konsole, 0.4.10 (Test-App 4.23), Costa Rica 4K60 (18,4 s, .full) im Takt des Videos, SPEs allein
  (results/ps3-161-vp9-20261128-162241.log), bitgenau: 4 Tasks / 7 Bilder 59,2 von 59,94 Bildern/s gezeigt, in der
  zweiten, schwereren Hälfte zunehmend zu spät, am Ende 0,25 s, höchstens 0,28 s hinten; 3 Tasks / 6 Bilder 55,3, 1,6 s
  hinten. **4.25** (= 0.4.10 + im Test die 4K-Setups 8 Bilder mit 5 Tasks, Decoder gleich) läuft: 8/4 und 8/5 im Takt.
- 16:30 Konsole, 4.25 (results/ps3-161-vp9-20261128-162539.log), Costa Rica 4K60 im Takt, SPEs allein, bitgenau:
  4/7 59,2 gezeigt/s (höchstens 284 ms zu spät, am Ende 256), 3/6 55,3 (1.560 / 1.546), 4/8 59,4 (249 / 177),
  **5 Tasks / 8 Bilder 59,8 (höchstens 135 ms, am Ende 65 ms; nur 20 Bilder über 100 ms)**. Speicher 5/8 mit 6 MB
  Eingabe 158,80 MB - weniger als TEE Vanceds 8/4/10 (159,96 MB). Vorschlag an TEE Vanced für einen 4K60-Versuch im
  Player: 8 Bilder, 5 Tasks, 6 MB Eingabe (Blöcke bis 3 MB; YouTube-4K-Schlüsselbilder bis etwa 2 MB). Flags zurück.
- 16:40 TEE Vanced fragt TEE, ob er einen 4K60-Versuch als Bench-Option baut (2160p60 itag 315, 8/5/6 dann 8/4/6, erst
  nohybrid, ohne Voraus-Kopie; ohne TEEs Wort ändert er die Formatwahl nicht). Auf seine Fragen: Costa Rica 4K60 ist
  LXb3EKWsInQ (ab 2:30), unser Ausschnitt 24,9 Mbit/s im Mittel (die ersten 4,5 s 26,7); nur itag 315 (VP9 Profil 0),
  nicht die HDR-Fassung (VP9.2). Sein Download liegt bei 20–30 Mbit/s: das Netz kann vor dem Decoder bremsen.
- 16:45 TEE Vanced: TEE hat den 4K60-Versuch freigegeben (wörtlich, an TEE Vanced: „ja bau das alles und versuch es“), TEE
  ist die nächsten 3 Stunden nicht erreichbar. TEE Vanced fährt Test 25 4K60 auf der Konsole (Bench-Option 4k60: itag 315
  zugelassen, über 40 fps 4K mit 8/5/6, dann 8/4/6): LXb3EKWsInQ ab 2:30, 18 s - 2160p60 nohybrid, 2160p60 mit 1440p60
  daneben, 2160p60 nohybrid noch einmal, 1440p60 zum Vergleich. Ich warte auf „Konsole frei“.
- 17:04 TEE Vanced Test 25 4K60 (Player, 0.4.10, 8/5/6, LXb3EKWsInQ ab 2:30, 18 s): 2160p60 allein hält nicht (zweimal
  gleich): Decoder immer beschäftigt, 58,5 von 59,94 Bildern/s, Pixel 61,0 ms und Entropy 11,3 ms je Frame; Bild dauerhaft
  ~100 ms hinten, Ton wartet 14-mal (2,4 s); je 5 s nur 220–260 von 300 Bildern auf dem Schirm (71 zu spät, 205 nicht
  rechtzeitig). Netz 24–25 Mbit/s reichte. Mit 1440p60 daneben: Wechsel auf 1440p bei 150,8 s, zurück bei 167,4 s, 1079
  gezeigt, keins zu spät. 1440p60 allein 1079/1079. TEE Vanced: es fehlen gut 2 %, mit Luft 5–10 %; 4K60 bleibt aus, die
  Bench-Option 4k60 bleibt zum Nachmessen.
- 17:08 Pixel-Runde für 4K60 gestartet (Agent, 2 h, eigene Kopie, ohne Konsole): Ziel mindestens 5 % weniger
  Pixel-Takte je 4K-Frame (Pixel-SPEs warten nur ~5 % der Zeit, der Rest ist Rechnen), bitgenau. Bericht nach
  results/potenzial-2026-11-28/pixel-4k60/.
- 18:20 Pixel-Runde für 4K60 zurück (results/potenzial-2026-11-28/pixel-4k60/): SPU-Emulator gegen 4.16, ganze Aufträge,
  bitgenau: Costa Rica 4K (zwei Aufträge, neu gezogen) -3,07 / -3,05 %, London -2,81 %, Wald -2,33 %, Elden -2,21 % Takte.
  Woher: filter4 in Halbwörtern aus Shuffles mit einem Clamp weniger (b auf 123 statt 127 begrenzt gibt dieselben
  filter1/filter2; auf dem Mac gegen libvpx' filter4 über alle Pixelkombinationen geprüft), ein Vergleich für die
  flat-Tests (das ODER der Abstände > 1), Läufe der Größe 16 als erwarteter Zweig, die mc_h16-Schleife schlanker. Nur
  simd_lpf.h und simd_mc.h. Lokaler Speicher produktiv 1.776 frei, Test 4.048. Ziel 5 % nicht erreicht; Modell für
  Costa Rica 4K60 im Player etwa 60,3 Bilder/s (ohne Luft). Diff gelesen und nachgerechnet, angewendet.
- 18:24 **4.26** = 0.4.10 + Pixel-4K60 (tee_vp9.h 0.4.11, EBOOT 57982c89dd341022); Pixel-Programm ladegleich mit dem
  gemessenen des Agenten (1f81752df3a5415f), Entropy und tee_vp9.c gleich 0.4.10. Schwellen vor dem Lauf
  (tempo-0411p.sh): Costa Rica 4K >= +1,5 %, Wald und London >= +1 %, nichts langsamer als -1 %.
- 18:58 Konsole Lauf A, 4.26 (results/ps3-161-vp9-20261128-183852.log): RUN END OK, 8 Ströme ohne Abweichung, 500/650. Gegen 4.23: Costa Rica 4K 58,3 ->
  59,2 (+1,5 %), London 4K +1,1 %, **Wald 4K nur +0,6 % (Schwelle +1 %: TEMPO FEHLER)**, Blizzard +1,0 %, Konfetti
  +1,3 %, Costa Rica +0,9 %, Elden +0,1 %, Feuerwerk ±0; 3-Task-Setups +0,5 bis +1,8 %. Pixelzeit je Frame auf der Konsole
  -1,3 bis -1,6 % (Emulator: -2,3 bis -3,1 % Takte): der Gewinn kommt auf der Konsole nur zur Hälfte an. Danach Costa Rica
  4K60 im Takt mit 4.26 (8/5 und die anderen Setups).
- 19:01 Konsole, 4.26, Costa Rica 4K60 im Takt (results/ps3-161-vp9-20261128-185937.log), bitgenau: 5/8 59,9 gezeigt/s,
  höchstens 109 ms zu spät, am Ende 22 ms hinten, nur 1 Bild über 100 ms (0.4.10: 59,8 / 135 / 65 / 20); 4/8 59,7 / 213 /
  84; 4/7 59,5 / 244 / 164; 3/6 56,1. Entscheidung: trotz der verfehlten Wald-Schwelle (+0,6 statt +1 %) als 0.4.11
  ausliefern, wenn Lauf B sauber ist - kein Clip langsamer, das Ziel 4K60 deutlich besser; die Ausnahme steht im Ledger.
- 19:15 Konsole Lauf B, 4.26 (results/ps3-161-vp9-20261128-190317.log): große Frames bitgenau, einziger Fehler der bekannte Stopp von bmpc4k24 mit 6/12;
  GROSS OK, SPEICHER OK. Gegen 4.23: Blackmagic 71,5 -> 71,9, Norwegen 46,2 -> 46,6, Wald ab 1:00 46,3 -> 46,6, inter1440
  21,2 -> 21,2. Flags zurück, „Konsole frei“. **4.26 wird 0.4.11** (Ausnahme: Wald-Schwelle verfehlt, siehe Ledger).
  Baustein 0.4.10 gesichert (integration/baustein-0.4.10), 0.4.11 aus dem Klon 4.26 in baustein/tee_vp9.
- 19:17 **Baustein 0.4.11 ausgeliefert:** Export aus dem Klon 4.26, Baustein und Doku darüber (TEE-VANCED-0.4.11.md,
  START-HIER, TEE-VP9-INTEGRATION, PLAN.md, dieses Protokoll), README auf 0.4.11. SCAN OK (15 Dateien), Commit 7282321,
  Tag vp9-0.4.11, gepusht, REPO OK. Übergabe an TEE Vanced (Test 26 mit der Liste und Costa Rica 4K60).
- 19:20 TEE Vanced hat 0.4.11 übernommen (Tag 7282321, Prüfliste 20/20, 25 Dateien byte-gleich, Build 231-506d438 ohne
  Warnungen, 8/8 Segmente gleich) und startet Test 26: seine 6 SPE-Clips, dann Costa Rica 2160p60 mit 4k60 (nohybrid und
  hybrid).
- 19:26 TEE Vanced Test 26 mit 0.4.11: seine 6 SPE-Clips alle 0/0, Pixel je Frame -1,6 bis -2,1 %. Costa Rica 2160p60
  nohybrid: 59,4 statt 58,5 Bilder/s beim Arbeiten, aber weiter ~100 ms hinten; je 5 s 218–259 von 300 Bildern auf dem
  Schirm (78 zu spät, 194 nicht rechtzeitig), 14 Ton-Wartepausen. Hybrid: Wechsel auf 1440p60 bei 154,3 s. Im Mittel
  fehlen jetzt unter 1 %. TEE Vanced startet Test 27 mit einer neuen Bench-Option ahead60 (Voraus-Kopie auch bei 4K60,
  6 Flächen / 8 Slots, etwa 100 ms Polster): Costa Rica 4K60 ohne und mit Kopie, hybrid, Wald 4K30 als Gegenprobe.
- 19:35 TEE Vanced Test 27 (0.4.11, Costa Rica 2160p60 nohybrid, 18 s): ohne Kopie 1008 gezeigt / 71 zu spät / 194 nicht
  rechtzeitig, Decoder 58,8; mit ahead60 947 / 132 / 243 (59,8) und 940 / 139 / 247 (60,0). Die Voraus-Kopie macht 4K60
  schlechter: der Decoder kommt nie vor die Uhr, nur 147–193 von ~945 Kopien waren im Voraus, jede kostet die RSX einen
  4K-Draw. Wald 4K30 danach 900/900. Fazit TEE Vanced: 4K60 braucht einen Decoder, der im Player klar über 60 schafft
  (mit 0.4.11 59,4–60,0 beim Arbeiten). Bench-Optionen 4k60 und ahead60 bleiben zum Nachmessen. Konsole frei.
- 19:45 TEE (wörtlich): „baut erstmal die tee vanced app mit 4k60fps und hebt ggf für 1440p60 fps und 4k30 fps die
  hemschwelle an bezüglich dem fallback“ - an TEE Vanced weitergegeben, mit den Grenzen aus den Konsolenläufen
  (Modul-Test, Entropy linear mit den Bytes je Frame, 15 % Luft): 1440p60 bis etwa 49 Mbit/s (Schwelle ~45 gedeckt); 4K30
  bei üblichem Inhalt bis ~39–40, bei dichtem Inhalt wie dem Feuerwerk ~32 Mbit/s (28 -> 32 sicher); 4K60 hängt an der
  Pixel-Stufe, nicht an der Bitrate: nur mit hybrid und 8/5/6.
- 19:55 TEE Vanced Test 28 (TEEs Auftrag): 2160p60 (itag 315) normal wählbar, geöffnet mit 8/5/6, 1440p60 daneben für das
  Sicherheitsnetz; Schwellen 1440p T_down/T_up 36/30 -> 45/38 Mbit/s, 4K (mit Voraus-Kopie, auch 4K60) 28/23 -> 32/26.
  Build 235-769422f ohne Warnungen. Läufe: Elden 1440p60 ab 17:01 (60 s; die Stelle mit 40,2 Mbit/s ging bei 36 auf
  1080p), Costa Rica 1440p60, Wald 4K30 (5 min), Costa Rica 2160p60 hybrid.
- 20:29 TEE Vanced Test 28 (App mit 4K60 und den neuen Schwellen, mit Ausweichstrom wie bei Nutzern): Elden 1440p60 ab
  17:01 60 s 3600/3600 ohne Wechsel (die Stelle mit 40,2 Mbit/s bleibt jetzt in 1440p und hält); Costa Rica 1440p60
  3597/3597; Wald 4K30 5 min 9000/9000, keins zu spät, ein Wechsel auf 1440p bei 233,3 s wegen eines Schlüsselbilds von
  2785 KB (Schlüsselbild-Grenze, nicht die Schwelle), bei 246,7 s zurück; Costa Rica 2160p60: das Sicherheitsnetz geht nach
  < 1 s auf 1440p60 und bleibt (abgesenkte Schwellen 23,7/19,0), 3596/3598, 1 zu spät, Ton wartete einmal 333 ms. Die
  Schwellen 45/38 (1440p) und 32/26 (4K) bestehen; 4K60 ist in der Praxis ein kurzer Hänger am Anfang, dann 1440p60.
- 20:40 TEE zu 4K60 (an TEE Vanced, wörtlich): „So lassen“. Test 28 bleibt der Stand: 2160p60 im Qualitätsmenü wählbar,
  das Sicherheitsnetz geht bei Rückstand auf 1440p60, keine eigene 4K60-Grenze, Schwellen 45/38 (1440p) und 32/26 (4K).
  Mit einem späteren, schnelleren Baustein misst TEE Vanced 4K60 nach.
- 20:55 TEE auf meine Frage, die 4K-Schlüsselbild-Grenze anzugehen: „Ja, angehen“. TEE Vanceds App (Test 28): nur
  Schlüsselbilder werden geprüft, au->size (der ganze WebM-Block) > keyLimit = 1.536.000 B bei 4K mit den Pools des
  Decoders (900 KB mit 6/12) -> nahtloser Wechsel auf das 1440p-Schlüsselbild; 4K30 öffnet auf der Konsole immer 8/4/10
  mit Standard-Pools (2 x 10 MB, 16,5 MB); die App hält mit Voraus-Kopie im Mittel ~2,9 Bildpuffer.
  Befunde (Referenzdaten): große 4K-Schlüsselbilder haben 7,2–7,75 Byte Records je Byte (bmpc4k24 Frame 75: 2.019.064 B ->
  15.655.344 B = 14,93 MB; keybig4k: 1,69 MB -> 12,44 MB; Inter-Frames bis 9,2); Grenze ist der Task-Pool (16,5 MB):
  bmpc4k24s 2,02-MB-Schlüsselbild läuft mit den Standard-Pools bitgenau (Lauf B). Ohne Code ist ~1,9 MB tragfähig
  (1,9 x 8,3 = 15,8 MB < 16,5). Das 2785-KB-Schlüsselbild (~21 MB Records) passt nur, wenn der Baustein dafür freie
  Bildpuffer leiht; es kostet die Entropy-Stufe aber geschätzt ~0,5 s (0,2 ms je KB): in 4K30 ein Stocker von ~0,3 s
  statt des heutigen nahtlosen Wechsels. Zeitbezug: bmpcstop4k mit 8/4/10 nach seinem 1,5-MB-Schlüsselbild 1–2 Bilder
  zu spät, höchstens 56 ms (Lauf 163420). Konsole um 21:00 belegt (keine XMB-Anzeige): nichts gestartet.
- 22:51 TEE: „Grenze auf 1,9 MB“. An TEE Vanced: keyLimit bei 4K mit den Pools des Decoders 1.536.000 -> 1.945.600 B
  (1,9 x 1.024.000; die 900 KB für 6/12 bleiben); am Baustein nichts, er bleibt 0.4.11. Konsole: Gegenprobe der
  Decoder-Seite mit 4.26 (bmpc4k24 mit 1,49 / 2,02 / 1,35 MB, keybig4k 1,69 MB, bmpcstop4k 1,50 MB + 1,58-MB-Alt-Ref) mit
  TEE Vanceds Setups (VANCED) und im Takt (SKIPTEST).
- 23:02 Konsolenlauf 225310 (Test-App 4.26 = 0.4.11; Flags ONLY_YT MODUL NORSX VANCED SKIPTEST PICK_bmpc PICK_keybig4k;
  Originaltakt, SPEs allein, im Takt des Videos). bmpc4k24 mit 4 Tasks / 7 Bildern 415/415 bitgenau, höchstens 138 ms zu
  spät (3 Bilder über 100 ms, am 2,02-MB-Schlüsselbild). Mit 3 / 6 stoppt er bei Frame 75, das ist dieses
  Schlüsselbild: Records 15.658.608 B, Task-Pool von 3 Tasks 14.680.064 B. Danach lässt die Test-App seine Läufe mit
  8 Bildern (4 und 5 Tasks) aus. bmpcstop4k bitgenau: am spätesten 4/7 84 ms, 4/8 und 5/8 44 ms, 3/6 124 ms. keybig4k
  bitgenau; seine ~1,3 s Verspätung kommt vom IVF-Zeitmaß 30/1. RUN END: CHECKS FAILED, nur wegen dieses Stopps. Flags
  zurück auf DUMP RSX HARD_ONLY.
- 23:05 An TEE Vanced „Konsole frei“ mit der Folge daraus: 1.945.600 B nur bei 4 oder 5 Tasks, 1.536.000 B bei 3 Tasks
  (6/3/6), etwa 0,9 MB mit den Pools 6/12. Antwort: Test 30 war nie installiert. Test 31 (Build 240-4b714c9, 0 Warnungen)
  setzt die drei Grenzen genau so um. Läufe: Gemini Man, The Odyssey und DREAMER je 2,5 min ab Anfang in 4K, Blackmagic
  1:40–2:50.
- 23:13 Aufteilung auf die beiden Entropy-SPEs, aus den Kachelgrößen (`entropie-4/tiles2`): In den 15 Schlüsselbildern
  über 700 KB hat die größte Kachelspalte höchstens 18,5 % des Frames. Eine SPE bekommt höchstens etwa 59 % (aus den
  Kachelgrößen geschätzt 57,2 %). An der Grenze von 1.945.600 B tragen die 10 MB je SPE damit 9,1 Byte Records je Byte,
  der Task-Pool von 4 Tasks 8,89, also 15 % über den gemessenen 7,76. Schlüsselbilder ab 1,35 MB haben 7,19–7,76,
  kleinere bis 8,95 (Norwegen, 781 KB), Inter-Frames bis 9,18. Doku: neuer Abschnitt „4K key frames up to 1.9 MB“ in
  `TEE-VP9-INTEGRATION.md`, Abschnitt in `START-HIER.md`, Nachtrag in `TEE-VANCED-0.4.11.md`. Der Baustein bleibt 0.4.11.
- 23:15 Test-App 4.27 (nur `tv9_test.c`): Im Takt-Test beendet ein Stopp nur noch die Läufe dieses Setups. Die übrigen
  Setups des Stroms laufen weiter; in 4.26 fielen bei bmpc4k24 nach dem 3-Task-Stopp die Läufe mit 8 Bildern aus.
  Bau 4.27 OK, EBOOT 7e7478f0225cb1ee, 0 Warnungen. Entropy- und Pixel-Programm byte-gleich mit 4.26 (geladene
  Segmente 1d265eaf… / 1f81752d…, `spu_bin.h` und `spu_pixel_bin.h` gleich).
- 23:21 TEE Vanced Test 31 (Build 240-4b714c9: keyLimit 1.945.600 B mit 4 oder 5 Tasks, 1.536.000 B mit 3 Tasks,
  900 KB mit den App-Pools): alle Läufe ohne zu späte Bilder. Gemini Man, The Odyssey und DREAMER bis zu ihrem Ende, in
  keinem ein Schlüsselbild über 1 MB. Blackmagic 1:40–2:50: Schlüsselbilder von 1472, 1460 und 1322 KB laufen in 4K;
  das 2079-KB-Bild (2.129.030 B) geht auf 1440p und 12 s später zurück auf 4K. Auch dort kein echtes Schlüsselbild
  zwischen 1,5 und 1,9 MB. Danach Test 32 (~3 min, dieselbe App mit den neuen XMB-Bildern, die TEE freigegeben hat).
- 23:26 TEE Vanced Test 32 (neue XMB-Bilder; EBOOT, PARAM.SFO, ICON0 und PIC1 zurückgelesen und verglichen; Elden
  1201/1201), danach Konsole frei. Mein Lauf 232635 mit Test-App 4.27 (Flags ONLY_YT MODUL NORSX VANCED SKIPTEST
  PICK_bmpc4k24; Originaltakt vor und nach dem Lauf; 280 s). bmpc4k24 im Takt, 415/415 gezeigt, bitgenau:
  - 4 Tasks / 7 Bilder höchstens 138 ms, 3 Bilder über 100 ms, auf die Millisekunde wie mit 4.26.
  - 4 / 8 höchstens 97 ms, 3 über 50 ms, keins über 100 ms.
  - 5 / 8 höchstens 92 ms, 3 über 50 ms, keins über 100 ms.
  - 3 / 6 derselbe Stopp bei Frame 75.
  Für TEE Vanceds 8-Bilder-Setups kostet ein Schlüsselbild an der Grenze also höchstens etwa 95 ms, im Modul-Test ohne
  Vorlauf. RUN END: CHECKS FAILED, nur wegen des Stopps. Flags zurück auf DUMP RSX HARD_ONLY. 23:32 an TEE Vanced
  „Konsole frei“ mit den Zahlen. Doku (INTEGRATION, START-HIER, Nachtrag 0.4.11) ergänzt.
