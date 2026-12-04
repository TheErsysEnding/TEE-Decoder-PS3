# TEE Decoder: results/decoder-20261106-191142.log

| run | SPEs | pace | pictures/s | shown | late | dropped | vblanks without picture | check |
|---|---|---|---|---|---|---|---|---|
| 1+3-60Hz | 1+3 | 60 Hz | 60.0 | 7393 | 0 | 0 | 0 | 7393 equal, 0 differ |
| 1+2-60Hz | 1+2 | 60 Hz | 59.7 | 5497 | 2484 | 1896 | 1910 | 7393 equal, 0 differ |
| 1+1-60Hz | 1+1 | 60 Hz | 30.8 | 1012 | 995 | 788 | 2472 | 1800 equal, 0 differ |
| 1+3-max | 1+3 | max | 87.2 | - | - | - | - | - |
| 1+2-max | 1+2 | max | 60.1 | - | - | - | - | - |
| 1+1-max | 1+1 | max | 30.8 | - | - | - | - | - |
| 1+4-max | 1+4 | max | 109.9 | - | - | - | - | 1800 equal, 0 differ |
| photo | 1+3 | 60 Hz | 60.4 | 568 | 20 | 32 | 8 | - |

## 1+3-60Hz (1 CABAC + 3 pixel SPEs, paced)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 7393 | 51.3 | 0.0 |
| 1 | pixel | 3400 | 90.3 | 0.0 |
| 2 | pixel | 2476 | 67.7 | 0.0 |
| 3 | pixel | 1517 | 41.9 | 0.0 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 3209 | 8.39 | 13.63 | 21.85 | 32.32 | 36.04 | 42.83 |
| B | 4154 | 8.46 | 11.71 | 13.26 | 34.03 | 37.81 | 39.53 |
| I | 30 | 39.97 | 64.57 | 64.57 | 46.26 | 48.53 | 48.53 |
| all | 7393 | 8.56 | 12.81 | 64.57 | 33.34 | 37.96 | 48.53 |

pixel parts, ms per picture: A 9.84, mc 6.15, dma 0.51, intra 0.45, resid 2.68, store 2.06, bs 2.46, dbk 2.12, border 0.20, rec 1.25, refwait 0.00, rowdma 2.51

CABAC done ahead of the pixel job start (ms): min 0.0, median 391.8
display: shown at the due vertical blank: 7393, later: 0

## 1+2-60Hz (1 CABAC + 2 pixel SPEs, paced)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 7393 | 51.1 | 0.0 |
| 1 | pixel | 3697 | 99.4 | 0.1 |
| 2 | pixel | 3696 | 99.4 | 0.1 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 3209 | 8.39 | 13.63 | 21.85 | 32.35 | 36.59 | 48.06 |
| B | 4154 | 8.46 | 11.71 | 13.26 | 33.93 | 37.34 | 39.55 |
| I | 30 | 39.97 | 64.57 | 64.57 | 45.96 | 48.05 | 48.05 |
| all | 7393 | 8.56 | 12.81 | 64.57 | 33.29 | 37.70 | 48.06 |

pixel parts, ms per picture: A 9.84, mc 6.15, dma 0.46, intra 0.45, resid 2.68, store 2.06, bs 2.46, dbk 2.12, border 0.19, rec 1.25, refwait 0.03, rowdma 2.49

CABAC done ahead of the pixel job start (ms): min 0.0, median 388.5
display: shown at the due vertical blank: 3013, later: 2484

## 1+1-60Hz (1 CABAC + 1 pixel SPEs, paced)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 1800 | 27.2 | 0.0 |
| 1 | pixel | 1800 | 99.8 | 0.0 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 838 | 8.53 | 15.05 | 21.73 | 31.74 | 36.04 | 39.83 |
| B | 954 | 8.86 | 11.80 | 12.15 | 32.89 | 34.68 | 35.54 |
| I | 8 | 39.63 | 60.42 | 60.42 | 45.72 | 47.64 | 47.64 |
| all | 1800 | 8.84 | 14.48 | 60.42 | 32.41 | 35.69 | 47.64 |

pixel parts, ms per picture: A 9.62, mc 6.13, dma 0.26, intra 0.44, resid 2.67, store 2.06, bs 2.46, dbk 2.15, border 0.18, rec 1.27, refwait 0.00, rowdma 2.07

CABAC done ahead of the pixel job start (ms): min 0.0, median 769.3
display: shown at the due vertical blank: 17, later: 995

## 1+3-max (1 CABAC + 3 pixel SPEs, full speed)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 7393 | 74.6 | 0.0 |
| 1 | pixel | 2466 | 99.8 | 0.1 |
| 2 | pixel | 2463 | 99.8 | 0.2 |
| 3 | pixel | 2464 | 99.8 | 0.2 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 3209 | 8.39 | 13.63 | 21.85 | 33.23 | 37.60 | 46.47 |
| B | 4154 | 8.46 | 11.71 | 13.26 | 35.12 | 39.28 | 41.90 |
| I | 30 | 39.97 | 64.57 | 64.57 | 46.47 | 48.67 | 48.67 |
| all | 7393 | 8.56 | 12.81 | 64.57 | 34.35 | 39.83 | 48.67 |

pixel parts, ms per picture: A 9.85, mc 6.15, dma 0.98, intra 0.45, resid 2.68, store 2.05, bs 2.46, dbk 2.12, border 0.22, rec 1.25, refwait 0.06, rowdma 2.96

CABAC done ahead of the pixel job start (ms): min 0.0, median 261.3

## 1+2-max (1 CABAC + 2 pixel SPEs, full speed)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 7393 | 51.4 | 0.0 |
| 1 | pixel | 3703 | 99.8 | 0.1 |
| 2 | pixel | 3690 | 99.8 | 0.2 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 3209 | 8.39 | 13.63 | 21.85 | 32.30 | 36.63 | 48.11 |
| B | 4154 | 8.46 | 11.71 | 13.26 | 33.86 | 37.06 | 39.16 |
| I | 30 | 39.97 | 64.57 | 64.57 | 45.93 | 48.07 | 48.07 |
| all | 7393 | 8.56 | 12.81 | 64.57 | 33.23 | 37.54 | 48.11 |

pixel parts, ms per picture: A 9.84, mc 6.15, dma 0.44, intra 0.45, resid 2.68, store 2.06, bs 2.46, dbk 2.12, border 0.19, rec 1.25, refwait 0.04, rowdma 2.45

CABAC done ahead of the pixel job start (ms): min 0.0, median 384.8

## 1+1-max (1 CABAC + 1 pixel SPEs, full speed)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 1800 | 27.2 | 0.0 |
| 1 | pixel | 1800 | 99.8 | 0.0 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 838 | 8.53 | 15.05 | 21.73 | 31.72 | 36.03 | 39.82 |
| B | 954 | 8.86 | 11.80 | 12.15 | 32.88 | 34.69 | 35.44 |
| I | 8 | 39.63 | 60.42 | 60.42 | 45.71 | 47.63 | 47.63 |
| all | 1800 | 8.84 | 14.48 | 60.42 | 32.40 | 35.67 | 47.63 |

pixel parts, ms per picture: A 9.62, mc 6.13, dma 0.27, intra 0.44, resid 2.67, store 2.06, bs 2.46, dbk 2.15, border 0.18, rec 1.27, refwait 0.00, rowdma 2.06

CABAC done ahead of the pixel job start (ms): min 0.0, median 768.9

## 1+4-max (1 CABAC + 4 pixel SPEs, full speed)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 1800 | 97.1 | 0.0 |
| 1 | pixel | 450 | 99.4 | 0.1 |
| 2 | pixel | 451 | 99.5 | 0.3 |
| 3 | pixel | 450 | 99.3 | 0.3 |
| 4 | pixel | 449 | 99.4 | 0.0 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 838 | 8.53 | 15.05 | 21.73 | 35.21 | 40.75 | 47.32 |
| B | 954 | 8.86 | 11.80 | 12.15 | 36.97 | 40.94 | 42.73 |
| I | 8 | 39.63 | 60.42 | 60.42 | 47.10 | 49.48 | 49.48 |
| all | 1800 | 8.84 | 14.48 | 60.42 | 36.19 | 41.87 | 49.48 |

pixel parts, ms per picture: A 9.65, mc 6.12, dma 2.21, intra 0.44, resid 2.67, store 2.05, bs 2.46, dbk 2.15, border 0.29, rec 1.27, refwait 0.07, rowdma 3.71

CABAC done ahead of the pixel job start (ms): min 0.0, median 179.7

## photo (1 CABAC + 3 pixel SPEs, paced)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 600 | 53.1 | 0.0 |
| 1 | pixel | 270 | 88.8 | 0.0 |
| 2 | pixel | 192 | 65.1 | 0.2 |
| 3 | pixel | 138 | 47.0 | 0.1 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 280 | 8.64 | 15.35 | 18.57 | 32.48 | 37.31 | 42.83 |
| B | 317 | 8.67 | 11.88 | 12.15 | 33.88 | 36.21 | 36.93 |
| I | 3 | 37.12 | 39.04 | 39.04 | 46.04 | 46.10 | 46.10 |
| all | 600 | 8.80 | 15.35 | 39.04 | 33.29 | 37.31 | 46.10 |

pixel parts, ms per picture: A 9.70, mc 6.13, dma 0.52, intra 0.46, resid 2.67, store 2.05, bs 2.46, dbk 2.14, border 0.21, rec 1.27, refwait 0.03, rowdma 2.54

CABAC done ahead of the pixel job start (ms): min 0.0, median 391.3
display: shown at the due vertical blank: 547, later: 20
