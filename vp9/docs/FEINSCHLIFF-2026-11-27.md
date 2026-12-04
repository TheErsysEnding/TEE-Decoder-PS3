# Feinschliff nach 0.4.1 – Protokoll 2026-11-27

Auftrag (TEE, 00:10): „schick du das mal direkt der hat bis 17 uhr heute zeit alles mögliche zu optimieren bzw mit
dir zusammen zu arbeiten den dekoder weiter zu optimieren falls da überhaupt noch luft nach oben ist die konsole läuft
weiterhin“. Scope `.unlazy/feinschliff`. Die Konsole wird mit der TEE-Vanced-Session geteilt (ansagen, nur aus dem XMB).

- 00:15 Nachricht an TEE Vanced: Anleitung für den unlazy-Skill (Leonxlnx/unlazy, Commit 1667149), Arbeitsteilung,
  Konsolenregel, Vorschlag „9. Bildpuffer über kleinere Record-Pools“.
- 00:20 Antwort TEE Vanced: Sie baut M4.2 (Test 7 Copy) und übernimmt die Konsolenregel. Den Skill installiert sie nur
  auf TEEs eigenes Wort (für diese Session gilt „keine Agenten“). Für sie kommt nur die Variante mit 6 MB Eingabe in
  Frage, weil bei Hybrid nur 2–3 MB frei bleiben.
- 00:20 Plan feinschliff angelegt (C1–C9, Blätter 3.1–3.4). Analyse-Agent 3.1 gestartet (nur lesen).
- 00:25 Test-App 3.98 (= 3.97 + VANCED-Einstellungen 9/4/10 und 9/4/6 mit Pools 6/12, Tempo und Takt) gebaut;
  Baustein und SPU-Programme gleich 3.97; RPCS3 ok.
- 00:18–00:31 TEE Vanced auf der Konsole. M4.2 (copy) gegen direct, 4K30, je 900 Bilder ohne Bild: Norwegen 1 32/29
  gegen 45/47, Wald 23/26 gegen 43/42. Die Kopie ist bitgenau.
- 00:33 Tempo-Lauf 3.98 (results/ps3-161-vp9-20261127-003147.log, VANCED NORSX, forest4k./london4k./fw4k.): RUN END OK,
  bitgenau, kein „did not open“.
  - Wald 38,0 in allen vier Einstellungen.
  - London 49,9 (8/4/10) gegen 49,5 (9 mit Pools 6/12).
  - Feuerwerk 17,9 gegen 14,2 (−21 %).
  - Speicher: 9/4/6 mit 6/12 157,46 MB, 9/4/10 161,46 MB, 8/4/10 159,96 MB.
- 00:58 Takt-Lauf 3.98 (results/ps3-161-vp9-20261127-004032.log): bitgenau.
  - Wald auf dem Bildschirm: 8/4/10 30,1/s, spätestens 17 ms; 9 mit 6/12 30,1/s, aber 3–4 Bilder über 50 ms
    (spätestens 65–78 ms).
  - London überall sauber; das Feuerwerk hält nie.
  - Blatt 3.2: G1, G2, G4, G5 erfüllt, G3 verworfen. Den Tausch entscheidet die A/B-Messung im Player.
  - Konsole frei an TEE Vanced; Zahlen über die bridge-Adresse und als Kurzfassung über den Namen geschickt.
- 01:00 TEE Vanced auf der Konsole: Build 176, A/B 9 gegen 8 Puffer mit copy, 11 Läufe, etwa 12 min.
- 01:08 Player-A/B von TEE Vanced (Build 176, copy, nohybrid, je 30 s; „zu spät / ohne Bild“ von 900):
  - Norwegen 1 mit 9/4/6 und Pools 6/12: 7/31, 7/30, mit Hybrid 6/30; mit 8/4/10: 4/30.
  - Wald 8/4/10: 6/23 und 5/27 (die Läufe mit 9 Puffern waren vom Netz gestört).
  - London überall 0/0.
  - Mit 9 Puffern wartet der Decoder seltener auf Puffer (65 statt 81 %), busy bleibt bei 34,1 gegen 33,7.
  - TEE Vanced bleibt bei 8/4/10. Der Engpass im Player ist danach der Durchsatz des Decoders: busy 34 gegen 38 in
    der Test-App.
  - Bitte an TEE Vanced: die vollständigen Wartezeilen von Wald und Norwegen 1 mit 8/4/10 und copy.
- 01:10 TEE Vanced auf der Konsole: H.264-Gegencheck, etwa 5 min.
- 01:11 Konsole frei (TEE Vanced, H.264 in Ordnung). Wartezeilen aus dem Player bekommen.
- 01:12 Vergleich Wald 8/4/10 im Takt mit Bild, Test-App (results/ps3-161-vp9-20261127-004032.log, 491 Frames,
  0 Fehler) gegen Player (TEE Vanced, copy, 1153 Frames, 23 ohne Bild):
  - Die Pixel-Arbeit je Frame ist gleich (80,9 bzw. 88,1 ms).
  - Die SPEs warten im Player länger aufeinander: Hälften 8,5 gegen 4,7 ms je Frame, Referenzzeilen 7,1 gegen
    2,6 ms, Tasks 1,6 gegen 0,7 ms; Pools etwa gleich (14,7 gegen 13,6 ms).
  - Verdacht: Der Decoder-Thread des Bausteins (PPU-Priorität 1000) kommt im Player zu spät dran, weil TLS
    (BearSSL), UI mit 60 Presents/s, Opus und die Kopie den PPU belegen.
  - Frage nach den Thread-Prioritäten an TEE Vanced. Idee für 0.4.2: Priorität über tvp9_config einstellbar, vorher
    Nachweis in der Test-App mit künstlicher PPU-Last.
- 01:15 Antwort TEE Vanced: Kein Thread über 1000 rechnet viel. Die Prioritäten:
  - Audio-Mixer 1000;
  - Haupt-Thread mit UI, Present und Kopie 1001;
  - Log-Writer 1010;
  - Decode-Thread, Zuführer, Opus und BearSSL/HTTP 1024;
  - Downloads 1280.
  - Ihr Verdacht: Prioritätsumkehr über eine Sperre. Im Baustein gibt es keine (tee_vp9.c: Ringe mit je einem
    Schreiber, tv9p_wake über ein Event, feed/get/release blockieren nie).
  - Wahrscheinlicher Kern: Das Zurückgeben der Puffer kommt verspätet. Der Decode-Thread (1024) pollt mit 1 ms im
    Round-Robin neben BearSSL.
  - Vorschläge an TEE Vanced: Decode-Thread höher (1000 oder 900); Rückgabe ans Flip-Ereignis statt ans Polling.
    Ihr A/B mit 1000 läuft.
- 01:30 TEE Vanced: Die Thread-Prioritäten (1024 / 1000 / 900) ändern nichts. Alle Stufen liegen im Rauschen, die
  Rückgabe-Latenz ist es also nicht.
- 01:35 Ursache für den Vergleich gefunden: Die Clips stammen von anderen Stellen. yt_forest4k ist EsicYWht70M ab
  1:00:00 (TEE Vanced: ab 1:00), yt_london4k ist Ueqm3PQKYPk ab 20:00 (TEE Vanced: ab 2:00). TEE Vanced misst jetzt
  im Player meine Stellen.
- 01:28 Blatt 3.1 verifiziert (G1, G2). Plan-Revision 2: 3.3 = M3+M4 (Intra), neu 3.5 = M7 (Naht, Fahrer) und 3.6 =
  M5/M6/M8/M10. M1 und M2 zurückgestellt. Agent 3.3 gestartet.
- 01:32 M7 in tee_vp9.c (rows_order: Naht nach 58.800 Takten je Superblock + 118 je Record-Byte), PPU-Bau ohne
  Warnung. Test-App 3.99 (= 3.98 + M7) gebaut. RPCS3 mit MODUL läuft, damit der Baustein-Weg selbst geprüft wird.
- 01:36 TEE Vanced im Player an meinen Stellen (Build 179, 8/4/10, copy):
  - EsicYWht70M ab 1:00:00: 0 zu spät / 1 ohne Bild in 30 s, 0/0 in 15 s.
  - Ueqm3PQKYPk ab 20:00: 0/0.
  - Wartezeit je Frame beim Wald: refs 2,0 ms, halves 5,7 ms. An ihren Stellen: refs 7,0 / halves 8,5 (Wald ab 1:00),
    refs 4,3 / halves 7,7 (Norwegen 1).
  - Folgerung: Der Player ist in Ordnung, die Lücken kommen vom schwereren Inhalt. Dort hilft nur Decoder-Tempo.
  - TEE Vanced macht für die Nacht keine eigenen Läufe mehr und ist bis 17 Uhr erreichbar.
- 01:40 RPCS3 mit MODUL:
  - 3.99: Durchgänge mit SPEs allein bitgenau (karts 900, mandel 300, synth 600, Flush gleich). Der Durchgang mit
    RSX weicht ab (306/271/591 Bilder).
  - Gegenprobe 3.98 ohne M7: Der RSX-Durchgang weicht genauso ab (855/262, synth bricht nach 147 Bildern ab).
  - Folgerung: RPCS3 bildet die RSX-Vorhersage nicht bitgenau nach. Das ist kein Fehler von M7; die RSX prüft die
    Konsole. MODUL in RPCS3 wieder aus (OFF_MODUL).
- 02:28 Konsole 3.99 (M7; results/ps3-161-vp9-20261127-014357.log): RUN END OK, 8 Streams mit und ohne RSX bitgenau,
  Takt 500/650, did not open 1 (RSX 5/12 wie immer).
  - Warten auf die andere Hälfte je Frame: forest4k −27 %, costarica −29 %, blizzard −31 %, elden −10 %.
  - Bilder/s: forest4k 38,1 → 39,4, costarica 94,9 → 98,0, blizzard 92,0 → 93,8, elden 72,0 → 72,3; kein Clip langsamer.
  - Blatt 3.5 verifiziert (G1–G5), Lease frei.
- Hinweis zu den Uhrzeiten: Einige Einträge oben hatte ich zuerst mit geschätzten Zeiten notiert. Sie sind nach status.log und den Dateizeiten berichtigt.
- 03:08 Blatt 3.3 zurück: Intra schneller (M3+M4), nur in der Produktivfassung (PIX_IP2). Die Testfassung ist Byte
  für Byte wie 0.4.1.
  - Lokaler Speicher frei: Produktivfassung 26.000 Byte (vorher 55.456), Testfassung 4.480 Byte.
  - G1–G3 am Mac bestanden; Kerntest mit 5 Mio. Fällen; 4 eingepflanzte Fehler gefunden; 6 ganze 4K-Aufträge im
    Emulator gleich.
  - Modell: Schlüsselbild −25 / −31 %, Alt-Ref −13 / −21 %, je Frame Wald −2,05 ms, London −5,98 ms.
- 03:25 Fahrer: rechter und unterer Rand mit den 1000x562-Strömen aus 2.3.3 im Produktiv-Simulator geprüft, SPEs
  allein und RSX bitgenau (48/48, 36/36); Diff gelesen (G7).
  - G5/G6 von 3.3 auf die Basis 3.99 umgestellt, weil die Pixel-Zeit das Warten der Hälften enthält (M7 senkte
    Wald 90,40 → 87,26 ms).
- 03:12 Test-App 4.00 (= 3.99 + 3.3) gebaut; RPCS3 MODUL ohne RSX bitgenau, kein „Illegal instruction“.
- 03:14 Konsolenlauf 4.00 gestartet (an TEE Vanced irrtümlich mit „05:16“ angesagt: RPCS3-Logs laufen der Uhr 2 h voraus) (MODUL, 8 Zielclips); bei TEE Vanced angesagt.
- 03:59 Konsole 4.00 (results/ps3-161-vp9-20261127-031531.log): RUN END OK, 8 Streams mit und ohne RSX bitgenau.
  - Gegen 3.99: London 4K 50,1 → 55,1 (Pixel −9,4 %), Wald 39,4 → 41,0 (−4,0 %), Feuerwerk 17,9 → 18,9 (Pixel 168,9 →
    124,6 ms), Elden 72,3 → 73,4, Blizzard 93,8 → 96,7, Konfetti 91,4 → 94,1, Costa Rica 98,0 → 99,6.
  - Blatt 3.3 verifiziert (G1–G7). Plan-Revision 3: 0.4.2 jetzt aus 3.3 und 3.5, 3.6 parallel, später als 0.4.3.
  - Agent 3.6 gestartet.
- 04:05 Baustein 0.4.2 in Test-App 4.01 gebaut; gegen 0.4.1 sind genau 4 Dateien anders (tee_vp9.c, tee_vp9.h,
  tv9_spu_images.c, tee_vp9.sha256). BAUSTEIN OK 0.4.2, API OK.
- 04:20 VANCED-Läufe 4.01 (results/ps3-161-vp9-20261127-040517.log, -040957.log): bitgenau, Baustein 0.4.2 im Log.
  - Elden 12/5/20 73,3; Wald 8/4/10 und 7/4/10 40,7.
  - Auf dem Bildschirm: Elden 60,1/s spätestens 7 ms, Wald 30,1/s spätestens 32 ms.
  - 9 Puffer mit 6/12 weiter 3–4 Bilder über 50 ms.
- 04:22 Repo: Commit c27dbb9, Tag vp9-0.4.2 gepusht (Geheimnis-Scan 0 Treffer), Übergabe an TEE Vanced. Blatt 3.4
  verifiziert (G1–G7).
- 04:27 TEE Vanced Test 8 (183-6265a9c) mit 0.4.2 im Player (copy, 8/4/10, nohybrid, 30 s; „zu spät / ohne Bild“
  von 900):
  - Norwegen 1: 2/16, 2/18 (0.4.1: 4–5 / 29–33). Wald ab 1:00: 2/13, 2/13 (0.4.1: 5–6 / 22–25). Meine Stellen: 0/0.
  - Mit Hybrid: Norwegen 1 2/18, Elden 0 zu spät, London 0/0.
  - Wartezeit je Frame: Norwegen 1 halves 7,7 → 5,2 ms, refs 4,3 → 4,1, Pixel 89,7 → 85,5. Wald ab 1:00 halves 8,5
    → 4,4, refs 7,0 → 4,7, Pixel 88,1 → 80,4.
  - Zusammen mit copy fehlen 60–70 % weniger Bilder als mit 0.4.1 direct.
- 05:38 Blatt 3.6 zurück (M5 Vorhersage je Fall, M6 Zeilenende ohne Schleifen, M8 nur gelesene Blöcke transponieren,
  M10 itx_dc ohne Sprünge), nur in der Produktivfassung; die Testfassung ist Byte für Byte wie vorher.
  - Produktivfassung frei 9.344 Byte (vorher 26.000). Kerntest 10,3 Mio. Fälle, 6 eingepflanzte Fehler gefunden,
    15 ganze Aufträge im Emulator gleich.
  - Modell je Frame: Wald −5,68 ms (−9,4 %), London −4,24 ms (−7,8 %), Elden −8,6 / −7,6 %.
- 05:45 Fahrer: Diff gelesen (G7), G1–G3 am Mac bestanden, 1000x562-Randströme im Produktiv-Simulator mit und ohne
  RSX bitgenau (48/48, 36/36). Test-App 4.02 (= 4.01 + 3.6, Baustein-Bezeichnung noch 0.4.2) im Klon gebaut,
  0 Warnungen; RPCS3-Modul-Lauf ohne RSX mit London 4K und Wald 4K gestartet.
- 05:48 RPCS3, erster Versuch: Absturz „Illegal instruction“ in RPCS3s übersetztem Code. Zwei SPU-Threads hatten
  denselben Block übersetzt, bei `plan` + 0x84 wie in 2.3.3 (von 3.6 unverändert); der bekannte Emulatorfehler.
  Auszug: results/feinschliff/leaf-3.6/rpcs3-4.02-absturz-auszug.txt. RPCS3 beendet, Lauf unverändert wiederholt.
- 05:50 RPCS3, zweiter Versuch: Wald 4K 169/169 bitgenau, auch mit kleinen Pools.
- 05:52 RPCS3, zweiter Versuch fertig: Wald 4K 169/169, London 4K 191/191, auch mit kleinen Pools und Flushes, RUN END
  OK, kein „Illegal instruction“ (results/feinschliff/leaf-3.6/rpcs3-4.02-vp9-20261127-074948.log).
- 05:53 Konsole 4.02 gestartet (MODUL, 8 Zielclips, mit und ohne RSX), bei TEE Vanced angesagt; die Session hat
  bestätigt. Test-App 4.03 (Baustein-Bezeichnung 0.4.3, SPU-Bilder Byte für Byte wie 4.02) gebaut.
- 05:55 Konsole 4.02: Elden mit und ohne RSX bitgenau, Pixel-Zeit 43,44 → 41,30 ms je Frame (−4,9 %), 73,4 → 73,6
  Bilder/s.
- 06:20 TEE Vanced meldet Test 9 „Ahead“ (Kopie gleich nach dem Eintreffen, Puffer nach etwa 25 ms zurück), 15 min
  Konsole nach meinem Lauf. Abgestimmt: erst TEE Vanceds A/B auf 0.4.2, danach meine 4.03-Läufe, 0.4.3 nicht vor etwa
  07:15.
- 06:37 Konsole 4.02 (results/ps3-161-vp9-20261127-055310.log): RUN END OK, 8 Streams mit und ohne RSX bitgenau, Takt
  500/650 am Anfang und Ende. Gegen 4.00, SPEs allein (Bilder/s, Pixel-Zeit je Frame):
  - London 4K 55,1 → 58,0 (63,95 → 60,73 ms, −5,0 %), Wald 4K 41,0 → 43,0 (83,77 → 79,62, −5,0 %), Costa Rica 4K
    46,8 → 48,9 (76,37 → 73,02), Feuerwerk 18,9 → 18,9 (124,59 → 118,73).
  - Elden 73,4 → 73,6 (43,44 → 41,30), Blizzard 96,7 → 100,7, Konfetti 94,1 → 97,6, Costa Rica 99,6 → 104,0.
  - Mit RSX (2 Slots): Wald 38,0 → 38,7, London 47,2 → 47,5, Elden 72,5 → 72,5.
  - Blatt 3.6 verifiziert (G1–G7 ALL MET), Lease frei. Konsole an TEE Vanced freigegeben (Test 9, bis etwa 06:55).
- 06:40 Blatt 3.7: Baustein 0.4.3 aus dem Klon 4.03 ins Projekt (BAUSTEIN OK 0.4.3, API OK; gegen 0.4.2 genau
  tee_vp9.h, tee_vp9.sha256, tv9_spu_images.c anders); START-HIER.md und TEE-VP9-INTEGRATION.md mit 0.4.3-Abschnitt.
- 06:48 TEE Vanced: Test 9 „Ahead“ (Kopie gleich nach dem Eintreffen) schließt die 4K30-Lücke schon auf 0.4.2 ganz
  („zu spät / ohne Bild“ von 900, 30 s, ohne Hybrid):
  - Norwegen 1: Voraus 0/0 und 0/0, Kopie 2/18 und 2/17. Wald ab 1:00: Voraus 0/0 und 0/0, Kopie 1/13 und 2/13.
  - Das neueste Bild liegt mit Voraus-Kopie 220–224 ms vor der Uhr (Kopie 51–57 ms). busyfps unverändert 34,3–34,5:
    Der Decoder ist nicht schneller, er hat nur den Vorlauf für die Schübe.
- 06:49–06:58 Konsole 4.03 (Baustein 0.4.3, VANCED, NORSX; results/ps3-161-vp9-20261127-064847.log und -065332.log):
  RUN END OK, bitgenau.
  - Elden 12/5/20 73,3 → 73,6; Wald 8/4/10 40,7 → 43,1, 7/4/10 40,7 → 43,0.
  - Auf dem Fernseher (nie ausgelassen): Elden 60,1/s, spätestens 7 → 4 ms; Wald 8/4/10 30,1/s, spätestens 32 → 26 ms,
    keins über 50 ms. 9 Puffer mit Pools 6/12: 2 über 50 ms (0.4.2: 3–4).
  - Schalter zurück auf DUMP RSX HARD_ONLY, Konsole um 06:59 an TEE Vanced freigegeben.
- 07:01 Repo: Commit 361313a, Tag vp9-0.4.3 gepusht (Geheimnis-Scan 0 Treffer, der Commit bringt keine Adresse und
  keine Pfade hinein), Übergabe an TEE Vanced. Blatt 3.7 verifiziert (G1–G7).
- 07:05 TEE Vanced: Build 187 mit ahead als Standard installiert und geprüft (Norwegen 1 4K mit Hybrid 0/0); baut 0.4.3
  als Test 10 ein und misst.
- 07:10 Wurzel-Gates des Feinschliffs F0–F3 erfüllt: Blätter 3.1, 3.3, 3.5, 3.6, 3.7 gegengeprüft, Baustein 0.4.2 im Repo
  unverändert prüfbar, Blatt 3.2 genau mit G3 verworfen.
- 07:15 Plan-Revision 4: TEEs Auftrag gilt bis 17 Uhr, 3.1 nennt noch M9 (Referenzfenster je Superblock) und die
  Fehlsprünge im Kopf von do_block. Blatt 3.8 als Agent gestartet (Welle w4); 0.4.4 nur, wenn 3.8 bis etwa 14 Uhr auf
  der Konsole verifiziert ist.
- 07:25 TEE Vanced Test 10 (189-5c41ddb, 0.4.3, ahead), je 30 s, „zu spät / ohne Bild“, busyfps (0.4.2 mit ahead),
  Pixel-Zeit je Frame:
  - Norwegen 1 ohne Hybrid 0/0, 35,2 (34,4), 79,1 ms (84,4); mit Hybrid (bleibt 4K) 0/0, 35,2, 79,3.
  - Wald ab 1:00 ohne Hybrid 0/0, 34,7 (34,3–34,4), 73,7 ms (79,0); mit Hybrid fällt er wegen der 4K-Schwelle
    (T_down 18 Mbit/s, der Stream hat 23,9) auf 1440p, dort 0/0.
  - Wald ab 1:00:00 0/0, 35,0 (34,8), 72,5 ms (77,7). Elden 1440p60 mit Hybrid 3606 von 3606, 97,1 (92,5), 22,0 ms
    (23,4).
  - Vorlauf 210–224 ms in allen 4K30-Läufen. Waits Norwegen 1: halves 5571 ms (0.4.2: 5950), refs 4267 (4660).
  - Fazit der Session: 4K30 ist mit ahead schon auf 0.4.2 fehlerfrei; 0.4.3 bringt 2–3 % mehr busyfps und 6–7 %
    weniger Pixel-Zeit als Reserve. Ob die 4K-Schwelle für Hybrid steigt, entscheidet TEE.
- 07:50 TEE Vanced: Konsole frei. Installiert ist Test 11 (191-081554f): 0.4.3, Voraus-Kopie als Standard, ein VRAM-Leck
  behoben (Hinweiszeile des Optionsmenüs, etwa 34 KB je Video). Langtest auf Test 10 sauber: London 10 min in 4K 17982
  von 17982, Norwegen 2 fünf Minuten 8991 von 8991, kein verpasster Flip, A/V 5–9 ms. Die Session startet bis 0.4.4
  nichts mehr auf der Konsole.
- 08:15 TEE (Zwischenstand): „hmm stimmt dann können wir die fallback grenze erhöhen das ist gut bzw die schwelle das
  könnt ihr auch direkt einbauen“. An TEE Vanced weitergegeben, mit Datenpunkten (SPEs allein, 4K30): London 58,0 bei
  etwa 19 Mbit/s, Costa Rica 48,9 bei 13, Wald 43,0 bei 21 (Player-Stelle 23,9), Feuerwerk 18,9 bei 52. Vorschlag
  T_down zuerst etwa 28 Mbit/s, dann Norwegen 1 und Wald ab 1:00 mit Hybrid prüfen; Zahl und Hysterese legt die
  Session fest. Korrigiert: Hybrid wählt die Auflösung, der Decoder rechnet bei 4K wie ohne Hybrid (nicht RSX).
- 08:24 TEE Vanced Test 12 (193-ca30257): 4K-Schwellen T_down/T_up 28/23 Mbit/s, nur mit Voraus-Kopie und SPEs allein;
  mit RSX-Teil oder ohne Voraus-Kopie bleibt es bei 18/15. Konsole bis etwa 08:35 bei TEE Vanced (7 Läufe mit Hybrid).
- 08:30 TEE Vanced Test 12 (Schwellen 28/23): alle Läufe mit Hybrid 0/0. Feuerwerk startet in 1440p und geht bei
  74,7 s auf 4K; Wald ab 1:00:00 geht bei 28,2 Mbit/s auf 1440p. Wald ab 1:00 geht bei 66,7 s auf 1440p, weil ein
  Schlüsselbild 1247 KB hat und die Grenze des Players 1200 KB ist (VP9_KEY_FRAME_BYTES_4K aus 0.3.x).
- 08:34 Fahrer zur Schlüsselbild-Grenze (tee_vp9.c cfg_caps, Entropy-SPU tile_claim):
  - Je Entropy-SPE und Frame gilt 5 MB (OUT_CAP über 2560 x 1472, nicht einstellbar). Ein Überlauf stoppt den Decoder
    (RES_OUT_FULL).
  - Die Kachelspalten holen sich die SPEs, sobald sie frei sind; eine feste Teilung gibt es nicht.
  - Records je komprimiertem Byte: Wald-Schlüsselbild 951 KB → 7,20 MB (7,6-fach), Feuerwerk 716 KB → 6,17 MB
    (8,6-fach). Bei halber Teilung ist die Grenze damit etwa 1190–1350 KB.
  - Antwort an TEE Vanced: mit 0.4.3 bei 1200 KB bleiben. Vorschlag für 0.4.4: für Schlüsselbilder den ganzen Pool von
    10 MB je SPE freihalten, ohne mehr Speicher; dann wären etwa 1,6 MB sicher.
- 08:50 TEE: „ja bau mal ein und probier aus“ (Schlüsselbilder mit ganzem Pool), Download der zwei Stellen erlaubt; bei
  einem Hänger erst alles zur Fehlersuche sichern, dann einen Neustart versuchen. TEE plant zwei weitere Konsolen ohne
  Übertaktung; die .161 hat eine SSD.
- 09:00 Geladen (yt-dlp, itag 313): Wald EsicYWht70M 60–100 s, Norwegen 1 KLuTLF3x9sA 0–40 s. Clips mit ffmpeg- und
  libvpx-Referenz (gleich):
  - sonder_hard_yt_wald1m4k ab 65,3 s (Schlüsselbilder 1.221.340 und 1.277.442 Byte);
  - sonder_hard_yt_norway4k ab 6,0 s;
  - Prüfstrom sonder_hard_yt_keybig4k aus dem Wald neu kodiert (libvpx crf 33, 8 Kachelspalten, Schlüsselbild 1.686.615
    Byte).
  - Records je Schlüsselbild (vp9parse): Wald 8,96 und 9,50 MB (7,3–7,4-fach), Norwegen 6,88 und 6,99 MB (9,0-fach),
    Prüfstrom 13,04 MB (7,7-fach).
- 09:05 Blatt 3.8 zurück: P1 (Fehlsprünge im Kopf von do_block, Koeffizienten, itx_run ohne switch), M9 weggefallen.
  Modell Wald −4,3 %, London −2,8 %. Diff gelesen; G1–G3 am Mac bestanden (Produktivfassung 6.752 Byte frei).
- 09:10 Blatt 3.10 (Fahrer, tee_vp9.c): ein Schlüsselbild über 2560 x 1472 bekommt je Entropy-SPE den ganzen Pool
  (10 statt 5 MB) und wartet dafür, bis die Frames davor abgeholt sind; die Grenzen beim Abholen und Prüfen folgen der
  Grenze des Auftrags. PPU-Bau ohne Warnung.
- 09:13 RPCS3 4.04 (0.4.3 + 3.8): London, Wald, Norwegen 1, Wald ab 1:00 bitgenau, RUN END OK.
- 09:15 Konsole: Lauf A 4.04 (8 Zielclips) gestartet, bei TEE Vanced angesagt (Block bis etwa 11:00).
- 09:20 RPCS3 Gegenprobe 4.04 am Prüfstrom: „TEE VP9 stops: frame 0 … its records do not fit“. RPCS3 4.05 (0.4.4):
  Prüfstrom 45/45 bitgenau, die anderen vier 4K-Clips bitgenau; nur der Durchgang mit kleinen Pools (2 x 6 + 12 MB)
  stoppt am Prüfstrom, wie erwartet.
- 09:57 Konsole Lauf A 4.04 (results/ps3-161-vp9-20261127-091336.log): RUN END OK, 8 Streams mit und ohne RSX
  bitgenau, Takt 500/650. Gegen 4.02 (SPEs allein, Bilder/s, Pixel-Zeit je Frame):
  - Wald 4K 43,0 → 44,4 (79,62 → 77,10 ms, −3,2 %), London 4K 58,0 → 58,7 (60,73 → 59,68, −1,7 %), Costa Rica 4K
    48,9 → 49,8, Feuerwerk 18,9 → 18,9 (118,73 → 115,07).
  - Elden 73,6 → 73,8 (41,30 → 40,00, −3,1 %), Blizzard 100,7 → 102,6, Konfetti 97,6 → 99,3, Costa Rica 104,0 → 105,7.
  - Mit RSX (2 Slots): Wald 38,7 → 39,7, London 47,5 → 47,8, Elden 72,5 → 72,4.
  - Blatt 3.8 verifiziert (G1–G7), Lease frei.
- 10:05 Konsole Gegenprobe 4.04 (results/ps3-161-vp9-20261127-095840.log): Prüfstrom stoppt beim ersten Frame mit „its
  records do not fit“; Wald ab 1:05 und Norwegen 1 bitgenau, auch mit kleinen Pools.
- 10:06 Konsole 4.05 mit 0.4.4 (results/ps3-161-vp9-20261127-100534.log): Prüfstrom 45/45 bitgenau, auch nach Flushes.
  „RSX on 3 slots“ lehnt den Block ab („too large“): Die Test-App hat dort nur 3 MB Eingabe, ein Block darf höchstens
  die Hälfte haben. TEE Vanced hat bei 4K 10 MB.
- 10:07 Konsole Lauf C1 4.05 (London, Wald, Wald ab 1:05, Norwegen 1, mit RSX-Durchgängen) gestartet.
- 10:27 Konsole Lauf C1 4.05 (results/ps3-161-vp9-20261127-100703.log): RUN END OK, London, Wald, Wald ab 1:05 und
  Norwegen 1 in jedem geprüften Durchgang bitgenau, mit und ohne RSX.
  - SPEs allein (7/4): Wald 44,2 (4.04: 44,4), London 58,0 (58,7), Wald ab 1:05 40,3, Norwegen 1 40,7 Bilder/s.
  - Auffällig: 7-mal „did not open … no memory for the RSX's prediction surfaces“, alle bei „RSX auf 3 Slots“
    (165 MB), ab dem Zeitlauf des ersten Stroms (Norwegen 1). Die Läufe 4.02 und 4.04 mit den 8 Zielclips (1440p zuerst)
    hatten nur das bekannte eine „did not open“. 3.10 legt keinen Speicher an. Zur Klärung: 4.05 auf den 8 Zielclips
    (zugleich Abnahmelauf 0.4.4) und 4.04 auf der Reihe von C1. Konsolenblock bei TEE Vanced bis etwa 12:00 verlängert.
- 10:40 TEE Vanced: setzt rsx_slots nicht, bei 4K also 2 Slots (etwa 25 MB), bei 1440p 3 (17 MB); 4K mit 3 Slots gibt
  es dort nicht. rsx_mc_prealloc behält einen großen genug alten Block. Höchstens der Wechsel 1440p mit RSX → 4K mit RSX
  könnte den 25-MB-Block nicht bekommen; dann öffnet der Player ohne RSX-Teil (kein Absturz). Die Session sieht in RPCS3
  nach, warum der freie Speicher nach dem ersten Hybrid-Lauf auf 10–11 MB fällt.
- 11:12 Konsole 4.05 auf den 8 Zielclips (results/ps3-161-vp9-20261127-103002.log): RUN END OK, alles bitgenau, nur das
  bekannte eine „did not open“ (Elden, RSX, 12 Bilder). In der üblichen Reihe also kein Effekt von 3.10 auf das Öffnen.
  - Zahlen wie 4.04: Wald 4K 44,3, London 58,4, Costa Rica 4K 49,5, Elden 73,8, Blizzard 102,7 Bilder/s.
  - Aber in C1 London 58,0 gegen 58,7 (4.04): Das Schlüsselbild bei Frame 177 (335 KB) wartet auf den leeren Pool, die
    Pipeline bekommt eine Lücke. Nachbesserung: nur Schlüsselbilder über 776 KB (OUT_CAP x 4/27) bekommen den ganzen
    Pool. Test-App 4.06 gebaut, RPCS3 wie 4.05 (Prüfstrom 45/45, die anderen 4K-Clips bitgenau).
- 11:20 Konsole 4.06 auf Norwegen 1, Wald ab 1:05, Wald, London (mit RSX) gestartet; TEE Vanced: Konsole bis etwa 12:30,
  0.4.4 gegen 13:00.
- 11:35 TEE Vanced: Grenze 1.536.000 Byte für Test 13 vorbereitet, nur für 4K ohne RSX mit den eigenen Pools des
  Decoders; sonst 1200 KB. Frage zu 1440p (Player-Grenze 600 KB; LHGughAkidk hat 681 KB). Antwort: In 0.4.4 bei 1440p
  wie 0.4.3, 4,5 MB je SPE. Gemessen 1440p-Schlüsselbilder 7,0–8,4 Byte Records je Byte (kleine bis 10), 8
  Kachelspalten. Rechnerisch sicher etwa 680 KB (699.051 Byte). Angebot: 0.4.5 mit ganzem Pool auch bei 1440p (13,5 MB
  je SPE, sicher etwa 2 MB).
- 11:40 TEE Vanced zu 0.4.5 (1440p): ja, nach 0.4.4 und nur, wenn die Zeit reicht; Nutzen klein (ein zu großes
  1440p-Schlüsselbild bekommt im Player nahtlos 1080p für bis zu 10 s; in den Logs 2 Wechsel mit 644 und 998 KB, dazu
  LHGughAkidk 681 KB und das Elden-DLC). Bedingung: kein Verlust bei kleinen Schlüsselbildern (Schwelle wie bei 4K).
- 11:41 Konsole 4.06 (results/ps3-161-vp9-20261127-112048.log): RUN END OK, Norwegen 1, Wald ab 1:05, Wald, London mit
  und ohne RSX bitgenau. SPEs allein: London 58,7 (= 4.04), Wald 44,3, Wald ab 1:05 40,3, Norwegen 1 40,8. RSX auf
  3 Slots wieder 7-mal „did not open“ in dieser Reihe.
- 11:49 Gegenprobe 4.04 nur Norwegen 1 mit RSX (results/ps3-161-vp9-20261127-114212.log): derselbe Fehlstart beim
  Zeitlauf „RSX auf 3 Slots“. Ursache ist die Reihenfolge im Heap der Test-App, nicht 3.10.
- 11:50 4.06 mit dem Prüfstrom (results/ps3-161-vp9-20261127-115009.log): 45/45 bitgenau, auch nach Flushes.
- 11:51–12:01 4.06 mit TEE Vanceds Einstellungen (-115115.log, -115550.log): Elden 12/5/20 73,7, Wald 8/4/10 und
  7/4/10 44,2 Bilder/s; auf dem Fernseher Elden 60,1/s spätestens 0 ms, Wald 30,1/s spätestens 33 bzw. 38 ms (0.4.3:
  26), keins über 50 ms. Blatt 3.10 verifiziert (G1–G7). Schalter zurück, Konsole an TEE Vanced frei (12:02; in der Nachricht an TEE Vanced irrtümlich „12:12“).
- 12:04 Blatt 3.9: Baustein 0.4.4 aus dem Klon 4.06 ins Projekt (BAUSTEIN OK 0.4.4, API OK, G1–G5 bestanden), Doku
  START-HIER, TEE-VP9-INTEGRATION und Übergabe TEE-VANCED-0.4.4.md.
- 12:05 Repo: Commit 1a0f17e, Tag vp9-0.4.4 gepusht (Geheimnis-Scan 0 Treffer, keine Adresse und keine Pfade neu),
  Übergabe an TEE Vanced mit der sicheren Grenze 1.536.000 Byte. Blatt 3.9 verifiziert (G1–G7).
- 12:10 Plan-Revision 6: Blatt 3.11 (Fahrer, tee_vp9.c: die Schlüsselbild-Regel auch bis 2560 x 1472, Schwelle 699 KB)
  und 3.12 (Baustein 0.4.5). Test-App 4.07 (0.4.5) gebaut. 1440p-Prüfstrom sonder_hard_yt_keybig1440 (Wald auf 1440p
  verkleinert, libvpx crf 14, Schlüsselbild 2.134.167 Byte, 14,62 MB Records); auf 40 Frames gekürzt, weil Frame 40 ein
  Inter-Frame mit 10 MB Records ist (für Inter-Frames bleibt die Grenze 4,5 MB je SPE).
- 12:12 RPCS3: 4.06 (0.4.4) stoppt am 1440p-Prüfstrom beim ersten Frame, 4.07 (0.4.5) dekodiert ihn 40/40 bitgenau.
- 12:14 TEE Vanced hat 0.4.4 übernommen (1a0f17e, Prüfsummen ok); Grenzen in Test 13: 1.536.000 Byte für 4K mit den
  Pools des Decoders, 1200 KB mit RSX, 900 KB mit eigenen Pools, 1440p 600 KB. Konsole bis etwa 12:30 bei TEE Vanced.
- 12:15 TEE Vanced Test 13 (196-350e669, 0.4.4), 30 s je Lauf, gegen Test 12 (0.4.3): überall 0/0 in allen 6 Läufen.
  - Norwegen 1 ohne Hybrid: busy 35,2 → 35,6 Bilder/s, Pixel 79,2 → 76,9 ms (−2,9 %); Wald ab 1:00 ohne Hybrid 34,7 →
    35,0, Pixel 73,6 → 71,2 ms (−3,3 %); Norwegen 1 mit Hybrid 35,2 → 35,5.
  - Wald ab 1:00 mit Hybrid: Das 1247-KB-Schlüsselbild bei 66,7 s bleibt in 4K (Test 12: 66,7–93,3 s auf 1440p); 21,1
    statt 11,7 Mbit/s. Wald ab 1:00:00 mit Hybrid geht wie bisher bei 28,2 Mbit/s auf 1440p (Schwelle 28).
  - Elden 1440p60 3606 von 3606, busy 97,2 → 98,3, Pixel 22,0 → 21,6 ms.
  - Kleinster Vorlauf je 5-s-Fenster bei 4K30 94–213 ms, im Fenster mit dem großen Schlüsselbild 121 ms: Das Warten auf
    den leeren Pool fängt die Voraus-Kopie ab.
- 12:17 Konsole: Gegenprobe 4.06 (0.4.4) am 1440p-Prüfstrom (results/ps3-161-vp9-20261127-121652.log): stoppt beim
  ersten Frame mit „its records do not fit“.
- 12:18 Konsole 4.07 (0.4.5) am 1440p-Prüfstrom (results/ps3-161-vp9-20261127-121735.log): 40/40 bitgenau ohne und mit
  RSX, auch nach Flushes, RUN END OK. Danach 4.07 auf den vier 1440p-Zielclips gestartet.
- 12:37 Konsole 4.07 auf den vier 1440p-Zielclips (results/ps3-161-vp9-20261127-121912.log): RUN END OK, mit und ohne
  RSX bitgenau, nur das bekannte eine „did not open“. Elden 73,8, Blizzard 103,1, Konfetti 99,3, Costa Rica 106,0
  Bilder/s (4.05: 73,8 / 102,7 / 99,3 / 105,8).
- 12:48 Konsole 4.07 mit TEE Vanceds Einstellungen (-123816.log, -124256.log): RUN END OK, bitgenau. Elden 12/5/20 73,7,
  Wald 8/4/10 44,2, 7/4/10 44,3; auf dem Fernseher Elden 60,1/s spätestens 4 ms, Wald 30,1/s spätestens 24 bzw. 34 ms
  (mit demselben 4K-Code in 4.06: 33/38 ms - der Wert schwankt um etwa 10 ms). Schalter zurück, Konsole frei (12:49).
  Blatt 3.11 verifiziert (G1–G7).
- 12:50 Blatt 3.12: Baustein 0.4.5 aus dem Klon 4.07 ins Projekt (gegen 0.4.4 nur tee_vp9.c, tee_vp9.h, Prüfsummen),
  Doku und Übergabe mit der sicheren 1440p-Grenze 2.048.000 Byte (auch mit RSX bei den Pools des Decoders).
- 12:51 Repo: Commit 9068877, Tag vp9-0.4.5 gepusht (Geheimnis-Scan 0 Treffer, keine Adresse und keine Pfade neu),
  Übergabe an TEE Vanced mit der 1440p-Grenze 2.048.000 Byte. Blatt 3.12 verifiziert (G1–G7).
- 13:00 Wurzel-Gates F0–F6 erfüllt (F1: Blätter 3.1, 3.3, 3.5, 3.6, 3.8, 3.10, 3.11, 3.12 neu geprüft; F2, F5, F6:
  Bausteine 0.4.2 bis 0.4.4 unter ihren Tags im Repo unverändert; F3: leaf-3.2:G3 verworfen). Zusammen 81 Gates
  erfüllt, 1 verworfen, 0 offen. Scope freigegeben, Schlussbericht an TEE.
- 13:18 TEE Vanced Test 14 (199-5c8b6b6, 0.4.5, 1440p-Grenze 2 MB für alle) und Test 15 (202-c97f2ba):
  - Test 14: Alle drei 1440p60-Stellen bleiben in 1440p. DJbxiP6hDMs (644 KB) und LHGughAkidk (911/664 KB) 0/0.
    nNBsYTzPxbc (1440p60) am 998-KB-Schlüsselbild bei 100,3 s 4 von 1200 zu spät und 4 ohne Bild (53 ms hinter der
    Uhr): Bei 60 fps gibt es keine Voraus-Kopie, der Vorlauf ist nur etwa 30 ms, das Warten auf den leeren Pool fängt er
    nicht ab. Ein 1563-KB-Bild direkt nach dem Start machte keine Probleme.
  - Test 15 (Folgerung der Session): 2 MB bei 1440p nur mit Voraus-Kopie (bis 40 fps, etwa 220 ms Vorlauf), sonst 600 KB
    wie bisher (unter 699 KB, ohne Warten). Die drei 1440p60-Stellen gehen wieder auf 1080p, alle 0/0. Der Wald in
    1440p30 ab 1:00 (Schlüsselbild 710 KB, wartet) bleibt in 1440p, 900 von 900, kleinster Vorlauf 213 ms. Elden 1440p60
    wie bisher, Norwegen 1 4K 35,4 Bilder/s, 0/0.
  - Einordnung: 0.4.5 hilft bei 1440p dort, wo der Vorlauf das Warten abfängt. Bei 60 fps kostet ein großes
    Schlüsselbild etwa 50–80 ms. Nächster Hebel (nicht mehr heute): nicht den ganzen Pool, sondern nur den
    rechnerischen Bedarf reservieren (Größe x 27/4, höchstens der Pool); dann muss ein großes Schlüsselbild meist nicht
    warten, bis alle Frames davor abgeholt sind.
  - Nebenbei bei TEE Vanced: pkg_custom stürzt bei einem EBOOT von genau 1.466.304 Byte ab (Exit 139, leere .pkg).
- 13:35 TEE Vanced Langtest mit Test 15 (0.4.5), alles mit Hybrid, „zu spät / ohne Bild“ überall 0/0:
  - Wald 4K, 5 min ab 0:30: 9009 Bilder, busy 38,1 Bilder/s. Viele Schlüsselbilder über 776 KB bis 1250 KB blieben in 4K;
    eines mit 2785 KB bei 233,3 s ging wegen der 1,5-MB-Grenze 13 s auf 1440p.
  - Elden 1440p60, 3 min: 10812 Bilder. Ein Schlüsselbild mit 730 KB bei 1161,4 s gab 10 s 1080p (600-KB-Grenze bei 60 fps).
  - Norwegen 1 4K, 2 min: 3603 Bilder. Fast alle Schlüsselbilder liegen bei 736–978 KB und warten auf den leeren Pool,
    alles im Takt.
  - Speicher und VRAM nach jedem Lauf gleich (11 MB frei, VRAM 34798 KB belegt).
- 13:40 TEE: „keine ahnung entscheid du aber tee vanced fragt mich irgendwie nach 4k videos in 24 fps könnt ihr nicht
  selbe die ganzen dateien runterladen?“ Entscheidung zu 0.4.6 (nur den Bedarf reservieren): heute nicht mehr. Der
  Nutzen ist klein (1440p60-Schlüsselbilder über 600 KB, im Player 10 s 1080p), und die TEE-Vanced-Session hat ihre
  Messungen abgeschlossen. Ein neuer Baustein ohne Player-Messung wäre nur Risiko.
- 13:42 4K24: TEE Vanced braucht nur Video-IDs (die Frage an TEE war ein Blick auf den Fernseher: Ruckeln, Flackern).
  Kandidaten per yt-dlp-Metadaten geprüft (itag 313, 24 fps):
  - Iv4-15Oc9AA (Gemini Man Chase, 24 fps), hSX-Y6tDJEc (The Odyssey IMAX Trailer), C3VFHgxrkTU (Blackmagic BMPC 4K,
    3840x1634);
  - dazu 80bkVen5CJI, eh0_1b5oNTI, CheYVxVhbcI.
  - An TEE Vanced geschickt; die Session misst vier davon mit Hybrid.
- 13:44 Mit TEEs Freigabe geladen und geschnitten: sonder_hard_yt_gemini4k24 (205 Bilder, Schlüsselbilder 84–342 KB) und
  sonder_hard_yt_bmpc4k24 (3840x1634 mit Filmkorn, 415 Bilder, Schlüsselbilder 0,89–2,02 MB). Das größte Schlüsselbild hat
  2.019.064 Byte und 15,66 MB Records (7,75-fach), knapp unter dem Task-Pool von 16,5 MB. ffmpeg vp9 = libvpx.
- 13:48 TEE Vanced: ein echter Stopp in 4K. Blackmagic C3VFHgxrkTU mit Hybrid, bei etwa 1:56 „[tee-vp9] TEE VP9 stops:
  frame 1467: … its records do not fit“, etwa 1 s Standbild, 55 Bilder fehlen.
  - Ursache (Abschnitt 108–128 s geladen und mit vp9parse gezählt): ein versteckter Alt-Ref-Frame, also ein Inter-Frame,
    mit 1.579.296 Byte und 11.630.256 Byte Records (7,36-fach). Inter-Frames hatten je Entropy-SPE weiter 5 MB.
  - Prüfstrom sonder_hard_yt_bmpcstop4k: ab 6,006 s des Abschnitts, 423 Bilder; Frame 54 (Zählung mit Superframes
    zerlegt) ist der große Frame. ffmpeg vp9 = libvpx.
  - Entscheidung neu: Das ist kein kleiner Nutzen mehr, sondern ein Fehler im Player. 0.4.6 kommt, wenn es bis etwa 16 Uhr
    auf der Konsole verifiziert ist: Jeder Frame über OUT_CAP x 4/27, egal welcher Art, reserviert Größe x 27/4, höchstens
    den Pool. TEE Vanced: „16:15 reicht mir, die Konsole gehört dir bis dahin“; Test 16 danach.
- 13:51–13:56 Gegenprobe auf der Konsole mit 4.07 (0.4.5), results/ps3-161-vp9-20261127-135119.log:
  - bmpcstop4k stoppt: „ERROR after 49 pictures: frame 53: … its records do not fit“.
  - Gemini 4K24 205/205 bitgenau, auch mit kleinen Pools, 41,9 Bilder/s.
  - bmpc4k24 415/415 bitgenau mit den Standard-Pools. Mit kleinen Pools (6/12 MB) stoppt es am Schlüsselbild von 2,02 MB;
    das liegt über der sicheren Größe dieser Pools (0,9 MB), auch mit 0.4.6.
- 13:59 Blatt 3.13 umgesetzt (ent_need für alle Frames; in_frame.key und sein tvp9_probe-Aufruf fallen weg), PPU ohne
  Warnung, Test-App 4.08 (0.4.6) im Klon gebaut. Prüfstrom sonder_hard_yt_inter1440 (der ursprüngliche 1440p-Prüfstrom
  mit 45 Frames, Frame 40 Inter mit 1.172.525 Byte und 10,06 MB Records) auf die PS3 geladen.
- 14:04 RPCS3 4.08: bmpcstop4k 423/423 bitgenau, auch mit kleinen Pools; inter1440 45/45 bitgenau; RUN END OK.
- 14:03 Konsole 4.08 (0.4.6) auf den acht Zielclips, versehentlich mit den älteren Varianten london4kr, costa4kr und
  forest4kr (PICK ohne Punkt), also 11 Ströme, results/ps3-161-vp9-20261127-140333.log. Stand 14:39: alle 20
  Prüfungen bitgenau, nur das bekannte eine „did not open“ (Elden, RSX, 12 Bilder).
  - Bilder/s: Elden 73,8 (0.4.5: 73,8), Blizzard 102,8 (103,1), Konfetti 100,2 (99,3), Wald 4K 44,3 (4.06: 44,3,
    4.04: 44,4).
  - Der Wald ist der einzige Zielclip mit einem Frame über der Schwelle: Sein erstes Schlüsselbild reserviert jetzt
    6.422.656 statt 10.485.760 Byte je SPE.
- 14:35 TEE: Das MacBook muss mit, der Test soll weiterlaufen, die Logs holen wir später. Auf die Frage „0.4.6 jetzt als
  Vorabstand ins Repo (8–10 min) oder MacBook sofort, später“: MacBook sofort, später.
  - Abfrage-Skript (ps3_cycle.sh) und Monitor gestoppt. Sonst hätte das Skript nach dem Aufwachen des MacBooks die App
    beenden können, obwohl dann vielleicht schon TEE Vanceds App läuft.
  - TEE Vanced darf meine App beenden, sobald „TEEVP9 RUN END“ im Log steht; Test 16 misst es mit 0.4.5.
  - Offen für später: Log 140333 holen und prüfen (G2, G7), kurzer Nachlauf ohne RSX auf bmpcstop4k, inter1440, norway4k,
    wald1m4k und bmpc4k24 (G3, G6), dann der Baustein 0.4.6 (Blatt 3.14), die Flags zurücksetzen (DUMP RSX HARD_ONLY).
- 14:42 TEE Vanced bestätigt:
  - Ein Wächter liest einmal pro Minute das Ende von vp9-20261127-140333.log. Erst bei „TEEVP9 RUN END“ schickt er
    /xmb.ps3$exit und prüft das XMB; kommt die Zeile bis etwa 16:25 nicht, beendet er nichts.
  - Log und Flags fasst TEE Vanced nicht an.
  - Test 16 kommt erst mit 0.4.6: keys=all mit 0.4.5 wäre Test 14. Test 15 bleibt installiert, keys=all ist schon
    eingebaut.
  - Heute startet TEE Vanced auf der Konsole nichts Größeres mehr.
- 15:00 TEE Vanced meldet:
  - „TEEVP9 RUN END“ stand um 14:59:42 im Log (280.691 Byte). TEE Vanceds Wächter schickte um 14:59:58 /xmb.ps3$exit,
    um 15:00:08 war die PS3 im XMB (CPU 59 °C, RSX 63 °C).
  - Log und Flags sind unverändert, auf der .161 ist Test 15 installiert.
  - Das MacBook ist nicht im Heimnetz: Das Log hole ich, wenn es zurück ist. Die Kopie hier endet bei 14:39.
- 16:00 TEE ist zurück: „keine Zeitbegrenzung bis 17 Uhr“. Der Feinschliff läuft weiter, bis 0.4.6 abgenommen ist.
- 16:03 Log 140333 vollständig geholt (280.716 Byte; die 145.893 Byte der Kopie von 14:39 sind sein Anfang). RUN END OK
  (4.08), „MODUL done: 11 streams tested, 0 with a difference or an error“. Blatt 3.13: G2 und G7 erfüllt.
  - Bilder/s gegen 0.4.4/0.4.5 (4K: 4.04, 1440p: 4.07): London 4K 58,6 (58,7), Wald 44,3 (44,4), Costa Rica 4K 49,7
    (49,8), Feuerwerk 18,9 (18,9), Elden 73,8 (73,8), Blizzard 102,8 (103,1), Konfetti 100,2 (99,3), Costa Rica 105,9
    (106,0). Alle Abweichungen unter 1 %.
- 16:09 Konsole: an TEE Vanced angekündigt (drei Läufe, etwa 40 min), TEE Vanced bestätigt, startet nichts. PS3 im XMB,
  500/650, CPU 59 °C, RSX 67 °C, EBOOT auf der PS3 = Test-App 4.08 (verglichen). Schalter: die sieben PICK des Laufs
  140333 aus, NORSX PICK_bmpc PICK_inter1440 PICK_norway PICK_wald1m an. Lauf 1 (große Frames, SPEs allein) gestartet.
- 16:12 TEE Vanceds Fragen für die Übergabe: sichere Größen für 4K mit den Pools des Decoders, mit RSX (bei ihm heute
  1200 KB) und mit App-Pools 6/12 (900 KB), für 1440p (2.048.000 Byte, ohne Voraus-Kopie 600 KB); ob ein großer
  Inter-Frame jetzt auch auf den leeren Pool wartet und wie lange; ob sich API oder tvp9_config ändern.
  - Nachgerechnet: Mit RSX (6/3) hat jede Entropy-SPE wie ohne RSX 10 MB, der Task-Pool 14 MB reicht bis 1.631.118 Byte;
    die RSX-Daten liegen nicht im Records-Pool. Die Grenze ist also auch mit RSX 1.553.446 Byte, sicher 1.536.000. Die
    „etwa 1,45 MB“ aus 0.4.4 waren vorsichtiger gerundet als nötig.
- 16:20 Konsole Lauf 1 (results/ps3-161-vp9-20261127-160822.log, 4.08, SPEs allein): RUN END „CHECKS FAILED“ nur wegen
  des erwarteten Stopps von bmpc4k24 mit den kleinen Pools 6/12 (Schlüsselbild 2,02 MB, über der sicheren Größe für diese
  Pools, wie mit 0.4.5). Alles andere bitgenau:
  - **bmpcstop4k (der Blackmagic-Stopp) 423/423, auch mit kleinen Pools, auch die Flushes.** 0.4.5 stoppte hier bei Frame
    53 (135119).
  - inter1440 45/45, wald1m4k 160/160, norway4k 201/201 (je auch mit kleinen Pools), bmpc4k24 415/415 (Standard-Pools).
  - Bilder/s, 4K 4/7: bmpcstop4k 62,8 (3840 x 1634), norway4k 41,0, wald1m4k 40,6; inter1440 19,8 (Prüfstrom, 45 Frames).
  - Warten auf den leeren Pool, gemessen (4/7, dieselbe Pixel-Stufe): Norwegen 4,90 s (4.04, ohne Regel) / 4,93 s (0.4.4,
    ganzer Pool) / 4,90 s (0.4.6, Bedarf 5,27 MB); Wald ab 1:00 3,94 / 3,97 / 3,94 s (Bedarf 8,62 MB). Das Warten kostete
    also etwa 30 ms je großem Frame; mit 0.4.6 ist es bei beiden nicht mehr messbar. Mit 3/6 beim Wald unverändert 4,15 s.
  - Blackmagic: alle Wartezeiten auf Platz zusammen (3/6) 6,80 s gegen 6,72 s mit den großen Pools von 0.3.0, also 80 ms
    auf 17,6 s Video; der Decoder läuft mit 62,8 Bildern/s, das 2,6-Fache von 24 fps.
  - App danach beendet (xmb.ps3$exit), PS3 im XMB, Takt 500/650 am Anfang und Ende.
- 16:25 Blatt 3.13 verifiziert: reverify ALL MET (8), G8 mit dem Diff (nur ent_need, in_frame.key fällt weg, Kommentare),
  K1–K4 und BERICHT. Lease freigegeben, Blatt 3.14 beansprucht.
- 16:22 Konsole Lauf 2 mit TEE Vanceds Einstellungen (VANCED NORSX, elden und forest4k.) gestartet.
- 16:27 Konsole Lauf 2, TEE Vanceds Einstellungen (results/ps3-161-vp9-20261127-162247.log, VANCED NORSX): RUN END OK,
  bitgenau. Elden 12/5/20 73,7 (0.4.5: 73,7); Wald 8/4/10 44,3 (44,2), 7/4/10 44,3 (44,3), 9/4/10 mit 6/12 43,6 (43,6),
  9/4/6 mit 6/12 43,6 (43,6). Dieselben acht Speicherzahlen wie 123816, darunter 167.727.872 (8/4/10) und 161.481.856
  (12/5/20).
- 16:24 Baustein 0.4.6 in baustein/tee_vp9 (tee_vp9.c, tee_vp9.h, tee_vp9.sha256 aus dem Klon 4.08; die 0.4.5-Fassungen
  in results/feinschliff/leaf-3.14/baustein-0.4.5/): BAUSTEIN OK 0.4.6 20 files, API OK.
- 16:27 Konsole Lauf 3 (dasselbe mit SKIPSHOW, im Takt des Bildschirms) gestartet.
- 16:33 Konsole Lauf 3, im Takt des Bildschirms (results/ps3-161-vp9-20261127-162745.log, VANCED NORSX SKIPSHOW): RUN END
  OK. Elden 12/5/20 alle 480 Bilder pünktlich, am spätesten 5 ms (0.4.5: 6). Wald (15 s, 450 Bilder) 8/4/10 wie 0.4.5 zwei
  Bilder am Anfang bis 32 ms; 7/4/10: Mit 0.4.5 kamen nach dem Schlüsselbild bei Bild 240 (902.786 Byte, Bedarf jetzt
  6,09 MB statt 10) drei Bilder bis 44 ms zu spät, mit 0.4.6 keins mehr, am spätesten 27 ms am Anfang; 6/12 unverändert
  bis 80 ms.
- 16:37 Nachgerechnet für TEE Vanceds RSX-Frage: Ein Block darf höchstens input_bytes / 2 haben. Mit den 3 MB der
  RSX-Einstellung der Anleitung sind das 1.572.864 Byte, und der Blackmagic-Block (Superframe aus dem Alt-Ref und dem
  nächsten Bild) hat 1.631.207 Byte; tvp9_feed lehnt ihn mit -1 ab. Steht in der Übergabe: eine Grenze von 1.536.000
  Byte je Block ist dort sicher, input_bytes = 4 MB erlaubt Blöcke bis 2 MB.
- 16:39 Konsole Lauf 4, der Blackmagic-Prüfstrom im 24-fps-Takt mit TEE Vanceds Einstellungen
  (results/ps3-161-vp9-20261127-163420.log): RUN END OK, nichts ausgelassen.
  - 8/4/10: ein bis zwei Bilder zu spät, am spätesten 56 ms (auf dem Bildschirm 19 ms), direkt nach dem Schlüsselbild von
    1,5 MB (Bild 144).
  - 7/4/10: bis 97 ms (Bildschirm 69 ms) nach dem Alt-Ref von 1,58 MB (Bild 50) und nach dem Schlüsselbild.
  - 9/4/10 und 9/4/6 mit den Pools 6/12: kein Bild zu spät.
- 16:41 Schalter zurück auf DUMP RSX HARD_ONLY, PS3 im XMB (500/650, CPU 59 °C, RSX 64 °C), Konsole an TEE Vanced frei.
- 16:43 Blatt 3.14: Übergabe TEE-VANCED-0.4.6.md (TEE Vanceds vier Fragen beantwortet), START-HIER.md und
  TEE-VP9-INTEGRATION.md mit dem 0.4.6-Abschnitt; leaf-3.14 G1–G5 erfüllt (Abnahmelauf 140333, 162247, 162745).
- 16:49 0.4.6 im Repo: Commit a583e40, Tag vp9-0.4.6, gepusht (Geheimnis-Scan sauber). Blatt 3.14 verifiziert (G1–G7);
  Nachricht mit den Antworten auf die vier Fragen an TEE Vanced.
- 16:52 TEE Vanced: 0.4.6 übernommen (sha256 der 20 Dateien stimmt, alle 25 byte-gleich), Test 16 gebaut (207-0144e93,
  0 Warnungen), nicht installiert; Installieren und Messen erst auf TEEs Wort. Seine 4K-RSX-Einstellungen haben
  input_bytes 3 MB, seine Grenze prüft nur Schlüsselbild-Blöcke; mit RSX bleibt er vorerst bei 1200 KB, 4 MB Eingabe
  erst mit TEE.
- 16:58 Wurzel des Feinschliffs: F0–F7 erfüllt (reverify ALL MET 8). Schlussmeldung in
  results/feinschliff/SCHLUSSMELDUNG-2026-11-27.md. Scope freigegeben.

## M9 (nach der Abnahme des Feinschliffs)

- 17:25 TEE: „ok mach das“ auf die Frage, ob ich M9 angehe (Referenzfenster je Superblock zusammenlegen, der größte
  offene Hebel der Pixel-Stufe). Die Konsole läuft, das MacBook hängt am Ladekabel. TEE hat die PS3 einmal neu gestartet
  und den Lüfter höher gedreht. Arbeitsordner results/m9, Gates .unlazy/m9/GATES.md.
- 17:45 Zählmodell (Kopie in results/m9/sim, neu: Gruppen von N aufeinanderfolgenden Blöcken): Gruppen von 8 holen beim
  Wald 28,7 % der Fenster-Elemente heraus, je Superblock wären es 30,8 %; London 27,4 / 28,8 %, Elden 35,0 / 36,0 %.
- 17:46 TEE Vanced startet Test 16 (0.4.6), 17:52 fertig: 7 von 7 Läufen ok. Blackmagic ab 1:40 719/719, keins zu spät;
  1440p keys=all 1 spätes und 1 nicht fertiges Bild (0.4.5: 4/4); Wald 4K 900/900; Elden 1800/1800.
- 17:55 Messfassung 4.08w (Klon results/m9/baum/4.08w; jedes direkte Fenster zweimal geholt, bitgenau),
  results/ps3-161-vp9-20261127-175543.log: Wald 4K 44,3 → 35,4, London 58,6 → 50,5, Elden 73,8 → 66,1 Bilder/s. Ein
  Fenster-Element kostet also 22–28 ns, nicht 7–8 ns. M9 lohnt sich.
- 18:30 M9 in ps3/spu_pixel/source/main.c umgesetzt (`PIX_M9`, nur Produktivfassung, nur ohne RSX):
  - Gruppen von bis zu 8 Inter-Blöcken, ihre Fenster zusammen geplant und je Referenz und Ebene als Rechteck geholt;
  - Vorausschau bis vor den dritten Chunk des Records-Rings, Ende und Liste je Block aufgehoben;
  - plan_block aus denselben Bausteinen zusammengesetzt, damit der lokale Speicher reicht.
- 18:40 Prüfungen auf dem Mac und in RPCS3:
  - Produktivfassung ohne Warnung, 1.360 Byte frei (G1). Die Testfassung ist dasselbe Programm wie vorher (G2), mit
    -DPIX_M9=0 entsteht das Programm von vorher (G3).
  - Mac-Modell: alle acht Zielclips mit und ohne RSX bitgenau (G4); 23 Sonderfälle bitgenau (G6: Ränder, ohne Speicher,
    große Frames).
  - DMA-Elemente im Mac-Modell: Wald −26,7 %, London −19,3 %, Elden −32,7 % (G5).
  - RPCS3, Test-App 4.09 (Baustein 0.4.7), 7 Ströme ohne RSX bitgenau, RUN END OK (G7).
- 18:45 Konsole: an TEE Vanced angekündigt, Test-App 4.09 auf den acht Zielclips mit und ohne RSX gestartet.
- 19:35 Konsole 4.09 (M9, erste Fassung; results/ps3-161-vp9-20261127-185142.log): RUN END OK, die acht Zielclips mit
  und ohne RSX bitgenau, aber langsamer als 4.08: Elden 73,8 → 73,5, Blizzard 102,8 → 96,6, Konfetti 100,2 → 93,5,
  Costa Rica 105,9 → 99,4, Wald 4K 44,3 → 41,1 Bilder/s; die Pixel-Zeit je Frame +6 bis +9 %.
  - SPU-Emulator (leaf-3.8/w, drei Inter-Aufträge, ohne DMA-Zeit): Die Rechnung ist mit M9 teurer, Elden 60 111,5 →
    132,5 Mio. Takte (+19 %), Wald 65 +22 %, London 43 +11 %. m9_form, g_sum und die Fensterhelfer zusammen etwa 29
    Mio. Takte statt plan_block mit 7,6 Mio.: Strukturfelder im Speicher, Aufrufe und Sprünge ohne Hinweis.
  - Auf der Konsole wuchs die Pixel-Zeit aber nur um 3,4 ms (Elden) bzw. 6,4 ms (Wald) je Frame, die Rechnung um 6,6
    bzw. 11,3 ms: Die eingesparte DMA bringt schon etwa 3–5 ms je Frame.
  - Zweite Fassung (4.10): eine DMA-Liste je Gruppe statt 10–40 GETL, die die MFC-Warteschlange (16) überliefen.
    Dritte Fassung: m9_form mit Vektoren für die Rechtecke und einer Schleife ohne Aufrufe je Block; beide auf dem Mac
    bitgenau (Fassung 2: alle Zielclips und Sonderfälle).
- Konsole 4.10 (Fassung 2, Lauf ab 19:35, results/ps3-161-vp9-20261127-193526.log): vier Ströme SPEs allein bitgenau, RUN END
  OK, aber nicht schneller als Fassung 1 (Elden 73,3, Blizzard 95,7, Wald 4K 40,4, London 4K 56,1 Bilder/s). Die
  Vermutung, die MFC-Warteschlange laufe über, ist damit widerlegt.
- 19:41 SPU-Emulator, Fassung 3 gegen 4.08 (Elden 60 / Wald 65 / London 43): 124,9 / 191,2 / 176,1 gegen 111,5 / 166,2 /
  163,9 Mio. Takte (+12 / +15 / +7,5 %). m9_form 19,2 + g_app 2,5 Mio. statt plan_block + plan 7,6 Mio. (Elden);
  tx_walk unverändert 1,4 Mio. Heiße Zeilen: die Summen über sechs Rechtecke je Block, Felder aus Bytes und Halbwörtern,
  Sprünge ohne Hinweis, die Sicherungskopie aller Rechtecke.
- 20:01 TEE Vanced: Konsole frei. RSX-Tests 17/18 mit 0.4.6: Der Flush-Weg trägt den Blackmagic-Block von 1.631.207 B
  (Bild steht etwa 4 s, kein Stopp); 4K mit RSX passt nur nach frischem Start (14 MB frei), danach „no memory for the
  RSX's prediction surfaces“; Norwegen 4K fällt mit RSX auf 1440p zurück. Fazit dort: RSX bleibt aus.
- 20:10 TEE (über TEE Vanced, wörtlich): „ja ich glaube mit der rsx kann man nichts raus holen ich glaube wir sollten
  uns inzukunft auf reine SPE Leistung konzentrieren“. M9 wirkt ohnehin nur ohne RSX.
- 20:05 Fassung 4 von m9_form (results/m9/main.c.m9d): erst der Durchlauf des Blocks, dann seine Vorhersagen in einer
  Schleife ohne Aufruf; Kosten nur für die Rechtecke, die der Block berührt (laufende Summen); Vorausschau und Blockdaten
  als ganze Quadwörter; Rechtecknummer im Wort 3 der Beschreibung (mc_block liest dort nur xo und yo); Test „außerhalb
  des Randes“ mit einem Vektorvergleich gegen (xlo, ylo, -xhi, -yhi). Mac: Wald 169/169 und Elden 480/480 Bilder gleich
  ffmpeg. Produktivfassung 896 Byte frei (G1 will 1024). Test-App 4.11 vorbereitet.
- 20:21 Konsole 4.11 (Fassung 4 mit gq_tried-Korrektur, Lauf 202131): vier Ströme bitgenau, RUN END OK; gleichauf mit
  4.08 (Elden 73,8, Blizzard 102,3, Wald 4K 44,6, London 58,6). Die eingesparte DMA wiegt die Planung genau auf.
- 20:25 TEE Vanced fragt, ob die RSX noch Potenzial hat (TEE: „wenn ihr dahinter kein potenzial seht dann entfern das
  einfach“). Antwort: kein Hebel mehr; der Baustein baut ohne -DTV9_RSX byte-gleich (tee_vp9.c aus 0.4.6 mit ppu-gcc
  -Wall ohne TV9_RSX geprüft, ohne Warnung, ohne RSX-Symbol). 20:40 TEE Vanced Test 19 (ohne TV9_RSX, nur SPEs): 5/5
  Läufe ok, 16 MB mehr frei.
- 20:35 Fassung 5 (results/m9/main.c.m9g): Luma und Chroma einer Referenz zusammen in den Spuren eines Vektors,
  Blöcke unter 8x8 außerhalb der Gruppen, Kosten ohne Sprung, Phase B mit einer Listenschleife; Arbeitsfelder im
  Streifen G_STOP..G_TOP der freien Arena-Hälfte (sonst nur 368 Byte lokaler Speicher frei). Produktivfassung 1.152
  Byte frei. Emulator (vor der Speicher-Änderung): Elden 60 113,6, Wald 65 172,9, London 43 167,7 Mio. Takte (+1,9 /
  +4,0 / +2,3 % gegen 4.08), Bild und Ausgaben gleich. Mac: 16/16 und 23/23 bitgenau, DMA 72,7 / 81,1 / 67,2 %.
- 20:52 Konsole 4.12 (Fassung 5, Lauf 205240): vier Ströme bitgenau, RUN END OK, erstmals schneller als 4.08: Wald 4K
  46,1 (+4,1 %), Blizzard 104,4 (+1,6 %), London 59,3 (+1,2 %), Elden 73,9 (Pixelzeit -2,3 %, Bilder/s gleich: dort
  warten die Pixel-SPEs auf Referenzzeilen und Hälften).
- 21:05 Fassung 6a im Emulator: Blöcke mit zwei Referenzen ohne Sprung (Elden 60 hat davon 82 % der Gruppenblöcke,
  die Profil-Clips 3,8 %), Kosten beider Rechtecke einer Referenz zugleich in Vektorspuren.
- 21:10 TEE (wörtlich): „so ihr habt zeit bis 18 uhr viel spaß entscheidet selber ich hab zu tun und gehe schlafen“.
  Also Zeit bis 2026-11-28 18:00, Entscheidungen selbst. TEE schläft: Bei einem Hänger der PS3 gibt es keinen Neustart,
  nur Debug-Dump und eine Notiz. Deshalb geht jede neue SPU-Fassung vor der Konsole durch den Emulator. An TEE Vanced
  weitergegeben; MacBook wach gehalten.
- 21:10 Fassung 6b (results/m9/main.c.m9i): die Listen der Transformblöcke mit eob > 0 einer Gruppe hintereinander in der
  Hälfte (104 Einträge, je Block bis NZ_MAX = 32). Vorher hatte jeder Block feste 12 Einträge, und die 4K-Blöcke mit mehr
  wurden in do_block ein zweites Mal durchlaufen (tx_walk +1,1 bis 1,3 Mio. Takte je 4K-Auftrag). Mac: Wald und Elden
  bitgenau.
- 21:20 Emulator: 6a Elden 113,33 / Wald 172,31 / London 167,74 Mio. Takte (4.12: 114,28 / 172,75 / 167,66), 6b praktisch
  gleich. Die doppelten Durchläufe in 4K (tx_walk +1,0 bis 1,3 Mio.) kommen also nicht von den 12 festen Listeneinträgen,
  sondern von Blöcken, die nicht mehr in die Gruppe passen und schon durchlaufen sind. 6c (Durchlauf erst nach der Annahme)
  und 6d (der Durchlauf wird für die nächste Gruppe aufgehoben) kosteten 472–760 bzw. 248 Byte lokalen Speicher und
  ließen unter 1.024 Byte frei. Entscheidung: 6a wird 0.4.7 (results/m9/main.c.m9h, 1.280 Byte frei); der Rest später.
- 21:25 Mac-Abnahme 6a: G1 1.280 Byte frei, G2 Testfassung cc03599ec08e209d, G3 Schalter aus = vorher, G4 16/16, G5 DMA
  72,7 / 81,1 / 67,2 %, G6 23/23. Test-App 4.13 im Klon gebaut (EBOOT e9354c24bbf51f8b, Pixelprogramm = das emulierte).
- 21:26 Konsole Lauf A, 4.13 (results/ps3-161-vp9-20261127-212636.log, SPEs allein, acht Zielclips): bitgenau, RUN END OK,
  500/650 vor und nach. Gegen 4.08: Konfetti 100,2 -> 106,6 (+6,4 %), Wald 4K 44,3 -> 46,2 (+4,3 %), Costa Rica 4K 49,7 ->
  51,2 (+3,0 %), Costa Rica 105,9 -> 109,0 (+2,9 %), Blizzard 102,8 -> 104,7 (+1,8 %), London 4K 58,6 -> 59,3 (+1,2 %),
  Elden 73,8 -> 73,9 (Pixelzeit -2,5 %), Feuerwerk 18,9 -> 18,9 (Entropy-gebunden, Pixelzeit +3,0 %).
- 21:33 RPCS3 4.13 (results/m9/rpcs3-4.13.log): sieben Ströme bitgenau, RUN END OK.
- 21:47 Konsole Lauf B, 4.13 (results/ps3-161-vp9-20261127-214656.log, große Frames, SPEs allein): bmpcstop4k 423/423,
  inter1440 45/45, wald1m4k 160/160, norway4k 201/201, je auch mit den Pools 6/12 und mit Flushes; kein Bild weicht ab.
  RUN END „CHECKS FAILED“ nur durch den bekannten Stopp von bmpc4k24 mit den kleinen Pools bei Frame 75 (wie 0.4.6, Lauf
  160822). Blackmagic-Stopp 62,8 -> 64,3, Wald ab 1:00 40,6 -> 41,8, Norwegen 41,0 -> 41,7, inter1440 19,8 -> 19,9.
- 22:00 Gates .unlazy/m9: G1–G10 erfüllt, G11 (Diff gelesen) mit Beleg, G9b (Elden +1 %) aufgegeben mit Begründung: Eldens
  Bilder/s hängen an den Wartezeiten der Pixel-SPEs aufeinander, nicht an ihrer Rechnung. Die erzwungene Wiederholung
  aller Gates lief zunächst in die 120-s-Grenze des Prüfers (G4, G6 bis dahin „ok“) und läuft jetzt mit 1.500 s.
- 22:00 Baustein 0.4.7 in baustein/tee_vp9 (aus dem Klon 4.13; 0.4.6 gesichert in results/m9/baustein-0.4.6): BAUSTEIN OK
  0.4.7 20 files, API OK; gegen 0.4.6 nur tee_vp9.h (Version), tv9_spu_images.c (Pixelprogramm; Entropy byte-gleich) und
  tee_vp9.sha256. TEE-VANCED-0.4.7.md, START-HIER.md und TEE-VP9-INTEGRATION.md mit dem 0.4.7-Abschnitt.
- 22:14 0.4.7 im Repo: Commit c524db1, Tag vp9-0.4.7, gepusht (Geheimnis-Scan: kein Passwort, keine Mail, keine
  Adresse, keine /Users-Pfade in 11.137 neuen Zeilen); der Baustein unter dem Tag 20/20 gegen tee_vp9.sha256. Gates
  .unlazy/m9 auf dem Endstand neu gelaufen (G4/G6 mit --timeout 1500): 11 erfüllt, G9b aufgegeben (Übergabe an TEE).
  Übergabe an TEE Vanced.
- 22:25 TEE Vanced Test 20 mit 0.4.7 (Build 215-38b9522, 0 Warnungen, 8/8 Segmente gleich, alle 25 Dateien byte-gleich):
  6/6 Läufe ok, SPEs allein, 8/4/10 mit Voraus-Kopie, keins zu spät. Pixelzeit je Frame im Player gegen Test 19: Wald 4K
  70,6 -> 68,9 ms (-2,4 %), Norwegen 76,9 -> 75,5 ms (-1,7 %), Blackmagic 48,0 -> 47,9, Elden 21,6 -> 21,7, nNBsYTzPxbc
  17,7 -> 17,8 (gleich); London 4K neu 62,3 ms. Speicher wie in Test 19.
- 22:30 Nächster Hebel, aus dem Emulator (0.4.7, Wald 65): Loop-Filter (lf_do_runs, lf_sb_*, mask_block, rows_final)
  etwa 35 % der Rechnung, MC-Kerne 25–30 % (reine Rechnung, kaum Strafe), m9_form 10 %. lf_do_runs hat 15 % Strafzyklen
  (Sprünge, die Filter auslassen; das Auslassen spart Arbeit, also nicht blind entfernt).
- 22:35 Mac-Modell mit Zählern: 19,5 % (Wald 4K) bzw. 20,9 % (London 4K) der in m9_form durchlaufenen Bytes gehören zu
  Blöcken, die danach keinen Platz mehr haben und für die nächste Gruppe noch einmal durchlaufen werden; 36–42 % der
  4K-Gruppen enden so. Fassung 7 hebt diesen Durchlauf auf (gq_kept, die Liste wird kopiert); bitgenau auf dem Mac. Mit
  v4i aus drei Shuffles (statt Promote + drei Inserts) bleiben 1.024 Byte frei. Emulator läuft.
- 22:55 Emulator Fassung 7 + v4i aus Shuffles (results/m9/main.c.m9k): tx_walk wieder auf dem Stand von 4.08; gegen
  0.4.7 Wald -0,53 %, London -0,46 %, Elden -0,05 %, Bild und Ausgaben gleich. Lokaler Speicher genau 1.024 Byte frei.
  Nicht ausgeliefert (im Rauschen der Konsole; TEE Vanced müsste neu bauen). Der Baum ist wieder genau 0.4.7.
- 23:00 Weitere Hebel geprüft: Loop-Filter etwa 35 % der 4K-Rechnung (Auslass-Sprünge lohnen sich, Läufe nicht
  umsortierbar), MC-Kerne 25–30 % (mc_h16 2,75 Takte je Ausgabe, Untergrenze 2,19), M9-Planung 10 %. Kein schneller Hebel
  mehr; die nächsten Schritte (Fortschrittsmeldungen für Elden, feinere MC-Planung) sind Entscheidungen für TEE.
- 23:00 Schalter der Test-App zurück auf DUMP RSX HARD_ONLY, PS3 im XMB (500 MHz, CPU 61 °C, RSX 68 °C).
