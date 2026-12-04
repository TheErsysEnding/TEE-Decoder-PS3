# TEE Decoder: results/stress/decoder-20261106-204011.log

| run | SPEs | pace | pictures/s | shown | late | dropped | vblanks without picture | check |
|---|---|---|---|---|---|---|---|---|
| k8-1+3-60 | 1+3 | 60 Hz | 60.0 | 900 | 0 | 0 | 0 | 900 equal, 0 differ |
| k8-1+3-max | 1+3 | max | 73.7 | - | - | - | - | 900 equal, 0 differ |
| s8-1+3-60 | 1+3 | 60 Hz | 60.3 | 600 | 0 | 0 | 0 | 600 equal, 0 differ |
| s8-1+3-max | 1+3 | max | 81.3 | - | - | - | - | 600 equal, 0 differ |
| m8-1+3-60 | 1+3 | 60 Hz | 60.3 | 600 | 0 | 0 | 0 | 600 equal, 0 differ |
| m8-1+3-max | 1+3 | max | 72.3 | - | - | - | - | 600 equal, 0 differ |
| k12-1+3-60 | 1+3 | 60 Hz | 59.9 | 900 | 0 | 0 | 0 | 900 equal, 0 differ |
| k12-1+3-max | 1+3 | max | 67.6 | - | - | - | - | 900 equal, 0 differ |
| k12-2+3-max | 2+3 | max | 71.3 | - | - | - | - | 900 equal, 0 differ |
| s12-1+3-60 | 1+3 | 60 Hz | 59.9 | 600 | 0 | 0 | 0 | 600 equal, 0 differ |
| s12-1+3-max | 1+3 | max | 77.4 | - | - | - | - | 600 equal, 0 differ |
| s12-2+3-max | 2+3 | max | 78.0 | - | - | - | - | 600 equal, 0 differ |
| m12-1+3-60 | 1+3 | 60 Hz | 60.3 | 600 | 0 | 0 | 0 | 600 equal, 0 differ |
| m12-1+3-max | 1+3 | max | 71.5 | - | - | - | - | 600 equal, 0 differ |
| m12-2+3-max | 2+3 | max | 71.5 | - | - | - | - | 600 equal, 0 differ |
| k20-1+3-60 | 1+3 | 60 Hz | 53.0 | 589 | 490 | 311 | 412 | 900 equal, 0 differ |
| k20-2+3-60 | 2+3 | 60 Hz | 59.6 | 900 | 0 | 0 | 0 | 900 equal, 0 differ |
| k20-1+3-max | 1+3 | max | 53.1 | - | - | - | - | 900 equal, 0 differ |
| k20-2+3-max | 2+3 | max | 66.9 | - | - | - | - | 900 equal, 0 differ |
| k20-2+4-max | 2+4 | max | 81.8 | - | - | - | - | 900 equal, 0 differ |
| s20-1+3-60 | 1+3 | 60 Hz | 53.4 | 474 | 432 | 126 | 181 | 600 equal, 0 differ |
| s20-2+3-60 | 2+3 | 60 Hz | 59.7 | 600 | 0 | 0 | 0 | 600 equal, 0 differ |
| s20-1+3-max | 1+3 | max | 53.4 | - | - | - | - | 600 equal, 0 differ |
| s20-2+3-max | 2+3 | max | 69.9 | - | - | - | - | 600 equal, 0 differ |
| s20-2+4-max | 2+4 | max | 85.2 | - | - | - | - | 600 equal, 0 differ |
| m20-1+3-60 | 1+3 | 60 Hz | 60.3 | 600 | 0 | 0 | 0 | 600 equal, 0 differ |
| m20-2+3-60 | 2+3 | 60 Hz | 60.3 | 600 | 0 | 0 | 0 | 600 equal, 0 differ |
| m20-1+3-max | 1+3 | max | 66.2 | - | - | - | - | 600 equal, 0 differ |
| m20-2+3-max | 2+3 | max | 70.4 | - | - | - | - | 600 equal, 0 differ |
| m20-2+4-max | 2+4 | max | 86.7 | - | - | - | - | 600 equal, 0 differ |

## k8-1+3-60 (1 CABAC + 3 pixel SPEs, paced)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 900 | 56.2 | 0.0 |
| 1 | pixel | 320 | 84.3 | 0.0 |
| 2 | pixel | 314 | 83.1 | 0.0 |
| 3 | pixel | 266 | 73.1 | 0.0 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 316 | 10.63 | 22.46 | 23.91 | 37.54 | 47.85 | 48.20 |
| B | 574 | 7.90 | 15.16 | 15.92 | 41.42 | 46.54 | 47.55 |
| I | 10 | 53.81 | 74.36 | 74.36 | 43.24 | 45.27 | 45.27 |
| all | 900 | 9.37 | 38.67 | 74.36 | 40.08 | 47.46 | 48.20 |

pixel parts, ms per picture: A 11.58, mc 8.11, dma 1.67, intra 0.57, resid 2.93, store 2.05, bs 2.44, dbk 3.17, border 0.29, rec 1.17, refwait 0.00, rowdma 3.01

CABAC done ahead of the pixel job start (ms): min 0.0, median 390.1
display: shown at the due vertical blank: 900, later: 0

## k8-1+3-max (1 CABAC + 3 pixel SPEs, full speed)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 900 | 69.1 | 0.0 |
| 1 | pixel | 300 | 99.3 | 0.2 |
| 2 | pixel | 300 | 99.3 | 0.3 |
| 3 | pixel | 300 | 99.3 | 0.3 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 316 | 10.63 | 22.46 | 23.91 | 38.22 | 47.62 | 48.20 |
| B | 574 | 7.90 | 15.16 | 15.92 | 41.57 | 46.26 | 46.86 |
| I | 10 | 53.81 | 74.36 | 74.36 | 43.24 | 45.38 | 45.38 |
| all | 900 | 9.37 | 38.67 | 74.36 | 40.41 | 47.20 | 48.20 |

pixel parts, ms per picture: A 11.58, mc 8.11, dma 1.74, intra 0.57, resid 2.93, store 2.05, bs 2.44, dbk 3.17, border 0.30, rec 1.17, refwait 0.10, rowdma 3.15

CABAC done ahead of the pixel job start (ms): min 0.0, median 301.0

## s8-1+3-60 (1 CABAC + 3 pixel SPEs, paced)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 600 | 45.7 | 0.0 |
| 1 | pixel | 249 | 87.6 | 0.0 |
| 2 | pixel | 243 | 85.6 | 0.0 |
| 3 | pixel | 108 | 41.8 | 0.0 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 392 | 7.70 | 10.18 | 10.51 | 32.71 | 35.52 | 36.00 |
| B | 201 | 6.75 | 8.52 | 8.77 | 41.37 | 43.94 | 44.87 |
| I | 7 | 24.25 | 28.06 | 28.06 | 36.29 | 36.83 | 36.83 |
| all | 600 | 7.58 | 23.66 | 28.06 | 35.66 | 43.47 | 44.87 |

pixel parts, ms per picture: A 9.99, mc 7.19, dma 1.56, intra 0.24, resid 2.89, store 2.05, bs 2.48, dbk 1.85, border 0.38, rec 1.03, refwait 0.00, rowdma 2.90

CABAC done ahead of the pixel job start (ms): min 0.0, median 393.0
display: shown at the due vertical blank: 600, later: 0

## s8-1+3-max (1 CABAC + 3 pixel SPEs, full speed)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 600 | 61.6 | 0.0 |
| 1 | pixel | 200 | 99.0 | 0.0 |
| 2 | pixel | 200 | 99.3 | 0.0 |
| 3 | pixel | 200 | 98.9 | 0.0 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 392 | 7.70 | 10.18 | 10.51 | 33.96 | 35.43 | 35.86 |
| B | 201 | 6.76 | 8.53 | 8.77 | 41.62 | 44.35 | 45.16 |
| I | 7 | 24.25 | 28.06 | 28.06 | 36.76 | 37.10 | 37.10 |
| all | 600 | 7.58 | 23.66 | 28.06 | 36.56 | 43.82 | 45.16 |

pixel parts, ms per picture: A 9.99, mc 7.19, dma 2.00, intra 0.24, resid 2.89, store 2.05, bs 2.48, dbk 1.85, border 0.42, rec 1.03, refwait 0.00, rowdma 3.31

CABAC done ahead of the pixel job start (ms): min 0.0, median 268.0

## m8-1+3-60 (1 CABAC + 3 pixel SPEs, paced)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 600 | 50.3 | 0.0 |
| 1 | pixel | 200 | 83.2 | 0.0 |
| 2 | pixel | 200 | 83.1 | 0.0 |
| 3 | pixel | 200 | 83.2 | 0.0 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 150 | 13.04 | 16.34 | 16.54 | 38.21 | 39.88 | 40.10 |
| B | 445 | 6.50 | 8.74 | 8.80 | 42.44 | 44.97 | 45.26 |
| I | 5 | 30.67 | 35.22 | 35.22 | 39.61 | 41.74 | 41.74 |
| all | 600 | 8.33 | 16.54 | 35.22 | 41.36 | 44.95 | 45.26 |

pixel parts, ms per picture: A 11.96, mc 9.50, dma 2.02, intra 0.23, resid 2.98, store 2.05, bs 2.48, dbk 2.53, border 0.27, rec 1.07, refwait 0.00, rowdma 3.16

CABAC done ahead of the pixel job start (ms): min 0.0, median 393.1
display: shown at the due vertical blank: 600, later: 0

## m8-1+3-max (1 CABAC + 3 pixel SPEs, full speed)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 600 | 60.3 | 0.0 |
| 1 | pixel | 200 | 99.0 | 0.0 |
| 2 | pixel | 200 | 99.5 | 0.3 |
| 3 | pixel | 200 | 99.5 | 0.1 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 150 | 13.04 | 16.34 | 16.54 | 38.02 | 39.62 | 39.99 |
| B | 445 | 6.50 | 8.74 | 8.80 | 42.29 | 44.25 | 45.35 |
| I | 5 | 30.67 | 35.21 | 35.21 | 39.63 | 41.67 | 41.67 |
| all | 600 | 8.33 | 16.54 | 35.21 | 41.20 | 44.19 | 45.35 |

pixel parts, ms per picture: A 11.96, mc 9.50, dma 1.78, intra 0.23, resid 2.98, store 2.05, bs 2.48, dbk 2.53, border 0.27, rec 1.07, refwait 0.06, rowdma 3.19

CABAC done ahead of the pixel job start (ms): min 0.0, median 318.8

## k12-1+3-60 (1 CABAC + 3 pixel SPEs, paced)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 900 | 71.4 | 0.0 |
| 1 | pixel | 321 | 87.4 | 0.0 |
| 2 | pixel | 313 | 85.8 | 0.0 |
| 3 | pixel | 266 | 75.8 | 0.0 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 316 | 13.91 | 29.00 | 34.22 | 39.33 | 51.35 | 51.73 |
| B | 574 | 9.87 | 20.20 | 21.93 | 42.75 | 49.43 | 49.84 |
| I | 10 | 67.24 | 91.56 | 91.56 | 43.82 | 45.24 | 45.24 |
| all | 900 | 11.92 | 48.20 | 91.56 | 41.56 | 50.97 | 51.73 |

pixel parts, ms per picture: A 12.11, mc 8.48, dma 1.65, intra 0.65, resid 3.14, store 2.05, bs 2.44, dbk 3.43, border 0.29, rec 1.22, refwait 0.00, rowdma 3.01

CABAC done ahead of the pixel job start (ms): min 0.0, median 318.7
display: shown at the due vertical blank: 900, later: 0

## k12-1+3-max (1 CABAC + 3 pixel SPEs, full speed)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 900 | 80.6 | 0.0 |
| 1 | pixel | 305 | 95.8 | 0.3 |
| 2 | pixel | 302 | 94.9 | 0.1 |
| 3 | pixel | 293 | 90.9 | 0.1 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 316 | 13.91 | 29.00 | 34.22 | 39.79 | 50.65 | 51.06 |
| B | 574 | 9.87 | 20.20 | 21.93 | 42.63 | 48.88 | 49.84 |
| I | 10 | 67.24 | 91.56 | 91.56 | 43.77 | 45.27 | 45.27 |
| all | 900 | 11.92 | 48.20 | 91.56 | 41.64 | 50.19 | 51.06 |

pixel parts, ms per picture: A 12.11, mc 8.48, dma 1.59, intra 0.65, resid 3.14, store 2.05, bs 2.44, dbk 3.43, border 0.29, rec 1.22, refwait 0.08, rowdma 3.06

CABAC done ahead of the pixel job start (ms): min 0.0, median 119.1

## k12-2+3-max (2 CABAC + 3 pixel SPEs, full speed)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 535 | 49.3 | 0.0 |
| 1 | CABAC | 370 | 38.5 | 0.0 |
| 2 | pixel | 300 | 99.3 | 0.1 |
| 3 | pixel | 300 | 99.4 | 0.2 |
| 4 | pixel | 300 | 99.3 | 0.4 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 316 | 13.91 | 29.00 | 34.22 | 39.86 | 51.04 | 51.58 |
| B | 574 | 9.87 | 20.20 | 21.93 | 42.79 | 49.29 | 49.89 |
| I | 10 | 67.24 | 91.56 | 91.56 | 43.98 | 45.29 | 45.29 |
| all | 900 | 11.92 | 48.20 | 91.56 | 41.77 | 50.65 | 51.58 |

pixel parts, ms per picture: A 12.11, mc 8.48, dma 1.65, intra 0.65, resid 3.14, store 2.05, bs 2.44, dbk 3.43, border 0.30, rec 1.22, refwait 0.10, rowdma 3.11

CABAC done ahead of the pixel job start (ms): min 0.0, median 308.2

## s12-1+3-60 (1 CABAC + 3 pixel SPEs, paced)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 600 | 68.3 | 0.0 |
| 1 | pixel | 202 | 75.7 | 0.0 |
| 2 | pixel | 201 | 75.4 | 0.0 |
| 3 | pixel | 197 | 74.1 | 0.0 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 392 | 11.48 | 17.26 | 18.93 | 35.89 | 43.80 | 47.90 |
| B | 201 | 10.09 | 14.60 | 14.80 | 40.93 | 42.93 | 43.09 |
| I | 7 | 45.02 | 65.69 | 65.69 | 38.96 | 39.97 | 39.97 |
| all | 600 | 11.41 | 39.72 | 65.69 | 37.61 | 43.09 | 47.90 |

pixel parts, ms per picture: A 10.08, mc 7.57, dma 1.38, intra 0.31, resid 3.12, store 2.05, bs 2.48, dbk 3.02, border 0.39, rec 1.18, refwait 0.00, rowdma 2.94

CABAC done ahead of the pixel job start (ms): min 0.0, median 389.4
display: shown at the due vertical blank: 600, later: 0

## s12-1+3-max (1 CABAC + 3 pixel SPEs, full speed)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 600 | 88.3 | 0.0 |
| 1 | pixel | 200 | 98.1 | 0.1 |
| 2 | pixel | 200 | 98.0 | 0.0 |
| 3 | pixel | 200 | 98.0 | 0.0 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 392 | 11.48 | 17.26 | 18.93 | 36.52 | 43.39 | 47.91 |
| B | 201 | 10.09 | 14.60 | 14.80 | 40.83 | 43.06 | 43.82 |
| I | 7 | 45.02 | 65.69 | 65.69 | 39.21 | 39.96 | 39.96 |
| all | 600 | 11.41 | 39.72 | 65.69 | 38.00 | 43.09 | 47.91 |

pixel parts, ms per picture: A 10.08, mc 7.57, dma 1.48, intra 0.31, resid 3.12, store 2.05, bs 2.48, dbk 3.02, border 0.41, rec 1.18, refwait 0.02, rowdma 3.18

CABAC done ahead of the pixel job start (ms): min 0.0, median 268.7

## s12-2+3-max (2 CABAC + 3 pixel SPEs, full speed)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 374 | 56.2 | 0.0 |
| 1 | CABAC | 228 | 33.8 | 0.0 |
| 2 | pixel | 200 | 98.7 | 0.0 |
| 3 | pixel | 200 | 98.8 | 0.1 |
| 4 | pixel | 200 | 98.9 | 0.1 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 392 | 11.48 | 17.26 | 18.93 | 36.47 | 43.94 | 48.13 |
| B | 201 | 10.09 | 14.60 | 14.80 | 40.90 | 43.61 | 45.43 |
| I | 7 | 45.02 | 65.69 | 65.69 | 39.27 | 40.37 | 40.37 |
| all | 600 | 11.41 | 39.72 | 65.69 | 37.99 | 43.94 | 48.13 |

pixel parts, ms per picture: A 10.08, mc 7.57, dma 1.47, intra 0.31, resid 3.12, store 2.05, bs 2.48, dbk 3.02, border 0.41, rec 1.18, refwait 0.03, rowdma 3.17

CABAC done ahead of the pixel job start (ms): min 0.0, median 283.8

## m12-1+3-60 (1 CABAC + 3 pixel SPEs, paced)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 600 | 64.4 | 0.0 |
| 1 | pixel | 200 | 84.2 | 0.0 |
| 2 | pixel | 200 | 84.4 | 0.0 |
| 3 | pixel | 200 | 84.1 | 0.0 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 150 | 15.56 | 18.75 | 18.79 | 39.01 | 40.70 | 40.88 |
| B | 445 | 8.76 | 11.57 | 11.83 | 42.90 | 45.13 | 45.84 |
| I | 5 | 34.49 | 39.72 | 39.72 | 39.94 | 42.39 | 42.39 |
| all | 600 | 10.68 | 18.79 | 39.72 | 41.90 | 45.10 | 45.84 |

pixel parts, ms per picture: A 12.02, mc 9.56, dma 1.95, intra 0.22, resid 3.17, store 2.05, bs 2.48, dbk 2.81, border 0.27, rec 1.11, refwait 0.00, rowdma 3.14

CABAC done ahead of the pixel job start (ms): min 0.0, median 390.5
display: shown at the due vertical blank: 600, later: 0

## m12-1+3-max (1 CABAC + 3 pixel SPEs, full speed)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 600 | 76.4 | 0.0 |
| 1 | pixel | 200 | 99.1 | 0.0 |
| 2 | pixel | 200 | 99.5 | 0.0 |
| 3 | pixel | 200 | 99.3 | 0.3 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 150 | 15.56 | 18.75 | 18.79 | 38.81 | 40.55 | 40.75 |
| B | 445 | 8.76 | 11.57 | 11.83 | 42.64 | 44.71 | 45.02 |
| I | 5 | 34.49 | 39.72 | 39.72 | 39.95 | 42.51 | 42.51 |
| all | 600 | 10.68 | 18.79 | 39.72 | 41.66 | 44.68 | 45.02 |

pixel parts, ms per picture: A 12.02, mc 9.56, dma 1.65, intra 0.22, resid 3.17, store 2.05, bs 2.48, dbk 2.81, border 0.27, rec 1.11, refwait 0.04, rowdma 3.16

CABAC done ahead of the pixel job start (ms): min 0.0, median 318.6

## m12-2+3-max (2 CABAC + 3 pixel SPEs, full speed)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 370 | 48.8 | 0.0 |
| 1 | CABAC | 230 | 27.6 | 0.0 |
| 2 | pixel | 200 | 99.1 | 0.0 |
| 3 | pixel | 200 | 99.5 | 0.1 |
| 4 | pixel | 200 | 99.5 | 0.4 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 150 | 15.56 | 18.75 | 18.79 | 38.84 | 40.64 | 40.67 |
| B | 445 | 8.76 | 11.57 | 11.83 | 42.67 | 44.53 | 45.45 |
| I | 5 | 34.49 | 39.72 | 39.72 | 40.00 | 42.52 | 42.52 |
| all | 600 | 10.68 | 18.79 | 39.72 | 41.69 | 44.48 | 45.45 |

pixel parts, ms per picture: A 12.02, mc 9.56, dma 1.65, intra 0.22, resid 3.17, store 2.05, bs 2.48, dbk 2.81, border 0.27, rec 1.11, refwait 0.07, rowdma 3.16

CABAC done ahead of the pixel job start (ms): min 0.0, median 323.7

## k20-1+3-60 (1 CABAC + 3 pixel SPEs, paced)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 900 | 87.4 | 0.0 |
| 1 | pixel | 320 | 84.2 | 0.3 |
| 2 | pixel | 314 | 82.5 | 0.1 |
| 3 | pixel | 266 | 67.4 | 0.2 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 316 | 19.62 | 43.47 | 50.90 | 42.12 | 54.55 | 55.11 |
| B | 574 | 13.54 | 30.16 | 32.62 | 45.29 | 53.72 | 54.93 |
| I | 10 | 87.64 | 114.66 | 114.66 | 43.83 | 47.57 | 47.57 |
| all | 900 | 16.50 | 64.40 | 114.66 | 44.16 | 54.34 | 55.11 |

pixel parts, ms per picture: A 13.25, mc 9.18, dma 1.49, intra 0.76, resid 3.56, store 2.05, bs 2.43, dbk 3.76, border 0.29, rec 1.27, refwait 0.09, rowdma 2.94

CABAC done ahead of the pixel job start (ms): min 0.0, median 4.2
display: shown at the due vertical blank: 99, later: 490

## k20-2+3-60 (2 CABAC + 3 pixel SPEs, paced)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 576 | 58.5 | 0.0 |
| 1 | CABAC | 333 | 44.2 | 0.0 |
| 2 | pixel | 319 | 91.7 | 0.0 |
| 3 | pixel | 313 | 90.9 | 0.1 |
| 4 | pixel | 268 | 81.4 | 0.1 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 316 | 19.62 | 43.47 | 50.90 | 41.80 | 55.47 | 56.04 |
| B | 574 | 13.54 | 30.16 | 32.62 | 45.68 | 54.95 | 57.09 |
| I | 10 | 87.64 | 114.66 | 114.66 | 44.30 | 47.80 | 47.80 |
| all | 900 | 16.50 | 64.40 | 114.66 | 44.30 | 55.37 | 57.09 |

pixel parts, ms per picture: A 13.26, mc 9.18, dma 1.60, intra 0.76, resid 3.56, store 2.05, bs 2.43, dbk 3.76, border 0.29, rec 1.27, refwait 0.02, rowdma 3.03

CABAC done ahead of the pixel job start (ms): min 0.0, median 359.8
display: shown at the due vertical blank: 900, later: 0

## k20-1+3-max (1 CABAC + 3 pixel SPEs, full speed)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 900 | 87.6 | 0.0 |
| 1 | pixel | 321 | 84.5 | 0.0 |
| 2 | pixel | 313 | 82.1 | 0.1 |
| 3 | pixel | 266 | 67.2 | 0.4 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 316 | 19.62 | 43.47 | 50.90 | 41.95 | 54.62 | 55.06 |
| B | 574 | 13.54 | 30.16 | 32.62 | 45.22 | 53.54 | 54.83 |
| I | 10 | 87.64 | 114.66 | 114.66 | 43.80 | 47.52 | 47.52 |
| all | 900 | 16.50 | 64.40 | 114.66 | 44.06 | 54.29 | 55.06 |

pixel parts, ms per picture: A 13.25, mc 9.18, dma 1.44, intra 0.76, resid 3.56, store 2.05, bs 2.43, dbk 3.76, border 0.28, rec 1.27, refwait 0.07, rowdma 2.91

CABAC done ahead of the pixel job start (ms): min 0.0, median 3.9

## k20-2+3-max (2 CABAC + 3 pixel SPEs, full speed)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 510 | 62.8 | 0.0 |
| 1 | CABAC | 402 | 53.9 | 0.0 |
| 2 | pixel | 301 | 99.1 | 0.3 |
| 3 | pixel | 300 | 99.2 | 0.3 |
| 4 | pixel | 299 | 99.1 | 0.3 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 316 | 19.62 | 43.47 | 50.90 | 42.27 | 55.16 | 55.68 |
| B | 574 | 13.54 | 30.16 | 32.62 | 45.68 | 54.47 | 55.40 |
| I | 10 | 87.64 | 114.66 | 114.66 | 44.21 | 47.82 | 47.82 |
| all | 900 | 16.50 | 64.40 | 114.66 | 44.46 | 54.98 | 55.68 |

pixel parts, ms per picture: A 13.26, mc 9.18, dma 1.61, intra 0.76, resid 3.56, store 2.05, bs 2.43, dbk 3.76, border 0.30, rec 1.27, refwait 0.13, rowdma 3.08

CABAC done ahead of the pixel job start (ms): min 0.0, median 297.7

## k20-2+4-max (2 CABAC + 4 pixel SPEs, full speed)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 477 | 70.5 | 0.0 |
| 1 | CABAC | 428 | 68.3 | 0.0 |
| 2 | pixel | 226 | 98.6 | 2.6 |
| 3 | pixel | 227 | 98.7 | 1.9 |
| 4 | pixel | 225 | 98.5 | 3.9 |
| 5 | pixel | 222 | 96.2 | 0.4 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 316 | 19.62 | 43.47 | 50.90 | 44.59 | 55.94 | 56.36 |
| B | 574 | 13.54 | 30.16 | 32.62 | 49.84 | 57.65 | 59.39 |
| I | 10 | 87.64 | 114.66 | 114.66 | 45.13 | 48.18 | 48.18 |
| all | 900 | 16.50 | 64.40 | 114.66 | 47.94 | 57.19 | 59.39 |

pixel parts, ms per picture: A 13.30, mc 9.20, dma 3.41, intra 0.76, resid 3.56, store 2.06, bs 2.44, dbk 3.77, border 0.34, rec 1.27, refwait 1.04, rowdma 3.69

CABAC done ahead of the pixel job start (ms): min 0.0, median 223.9

## s20-1+3-60 (1 CABAC + 3 pixel SPEs, paced)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 600 | 99.4 | 0.0 |
| 1 | pixel | 208 | 77.4 | 0.0 |
| 2 | pixel | 207 | 77.0 | 0.0 |
| 3 | pixel | 185 | 68.2 | 0.0 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 392 | 18.55 | 26.05 | 28.05 | 42.03 | 54.38 | 56.98 |
| B | 201 | 16.01 | 19.60 | 20.83 | 40.94 | 44.92 | 45.35 |
| I | 7 | 96.02 | 102.83 | 102.83 | 41.07 | 41.23 | 41.23 |
| all | 600 | 18.60 | 93.54 | 102.83 | 41.66 | 53.85 | 56.98 |

pixel parts, ms per picture: A 10.86, mc 8.94, dma 0.55, intra 0.60, resid 3.85, store 2.05, bs 2.44, dbk 4.79, border 0.36, rec 1.43, refwait 0.00, rowdma 2.70

CABAC done ahead of the pixel job start (ms): min 0.0, median 0.0
display: shown at the due vertical blank: 42, later: 432

## s20-2+3-60 (2 CABAC + 3 pixel SPEs, paced)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 302 | 59.8 | 0.0 |
| 1 | CABAC | 304 | 57.0 | 0.0 |
| 2 | pixel | 200 | 84.2 | 0.0 |
| 3 | pixel | 200 | 84.3 | 0.0 |
| 4 | pixel | 200 | 84.4 | 0.1 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 392 | 18.55 | 26.06 | 28.05 | 42.61 | 55.11 | 57.47 |
| B | 201 | 16.01 | 19.60 | 20.83 | 41.83 | 45.58 | 55.23 |
| I | 7 | 96.02 | 102.83 | 102.83 | 41.77 | 42.02 | 42.02 |
| all | 600 | 18.60 | 93.54 | 102.83 | 42.34 | 54.84 | 57.47 |

pixel parts, ms per picture: A 10.87, mc 8.93, dma 0.94, intra 0.60, resid 3.85, store 2.05, bs 2.44, dbk 4.79, border 0.39, rec 1.43, refwait 0.02, rowdma 2.95

CABAC done ahead of the pixel job start (ms): min 0.0, median 373.4
display: shown at the due vertical blank: 600, later: 0

## s20-1+3-max (1 CABAC + 3 pixel SPEs, full speed)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 600 | 99.4 | 0.0 |
| 1 | pixel | 208 | 77.6 | 0.0 |
| 2 | pixel | 207 | 77.3 | 0.0 |
| 3 | pixel | 185 | 68.2 | 0.0 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 392 | 18.55 | 26.05 | 28.05 | 42.16 | 54.46 | 57.02 |
| B | 201 | 16.01 | 19.60 | 20.83 | 41.01 | 44.89 | 45.41 |
| I | 7 | 96.02 | 102.83 | 102.83 | 41.07 | 41.24 | 41.24 |
| all | 600 | 18.60 | 93.54 | 102.83 | 41.76 | 53.70 | 57.02 |

pixel parts, ms per picture: A 10.87, mc 8.94, dma 0.63, intra 0.60, resid 3.85, store 2.05, bs 2.44, dbk 4.79, border 0.37, rec 1.43, refwait 0.00, rowdma 2.73

CABAC done ahead of the pixel job start (ms): min 0.0, median 0.0

## s20-2+3-max (2 CABAC + 3 pixel SPEs, full speed)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 302 | 70.3 | 0.0 |
| 1 | CABAC | 304 | 66.4 | 0.0 |
| 2 | pixel | 200 | 98.4 | 0.0 |
| 3 | pixel | 200 | 98.6 | 0.1 |
| 4 | pixel | 200 | 98.6 | 0.1 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 392 | 18.55 | 26.06 | 28.05 | 42.69 | 54.87 | 57.45 |
| B | 201 | 16.01 | 19.60 | 20.83 | 41.54 | 45.41 | 55.31 |
| I | 7 | 96.02 | 102.83 | 102.83 | 41.89 | 42.12 | 42.12 |
| all | 600 | 18.60 | 93.54 | 102.83 | 42.29 | 54.64 | 57.45 |

pixel parts, ms per picture: A 10.87, mc 8.93, dma 0.83, intra 0.60, resid 3.85, store 2.05, bs 2.44, dbk 4.79, border 0.39, rec 1.43, refwait 0.03, rowdma 3.00

CABAC done ahead of the pixel job start (ms): min 0.1, median 293.5

## s20-2+4-max (2 CABAC + 4 pixel SPEs, full speed)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 305 | 82.2 | 0.0 |
| 1 | CABAC | 301 | 84.6 | 0.0 |
| 2 | pixel | 151 | 98.3 | 4.6 |
| 3 | pixel | 150 | 97.6 | 3.6 |
| 4 | pixel | 150 | 97.5 | 6.4 |
| 5 | pixel | 149 | 95.4 | 2.4 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 392 | 18.55 | 26.06 | 28.05 | 44.40 | 55.89 | 57.79 |
| B | 201 | 16.01 | 19.60 | 20.83 | 48.05 | 58.02 | 58.16 |
| I | 7 | 96.02 | 102.83 | 102.83 | 42.52 | 42.99 | 42.99 |
| all | 600 | 18.60 | 93.54 | 102.83 | 45.60 | 56.72 | 58.16 |

pixel parts, ms per picture: A 10.91, mc 8.96, dma 1.62, intra 0.60, resid 3.86, store 2.06, bs 2.45, dbk 4.80, border 0.44, rec 1.43, refwait 1.95, rowdma 3.43

CABAC done ahead of the pixel job start (ms): min 0.0, median 206.4

## m20-1+3-60 (1 CABAC + 3 pixel SPEs, paced)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 600 | 90.2 | 0.0 |
| 1 | pixel | 200 | 85.7 | 0.0 |
| 2 | pixel | 200 | 85.6 | 0.0 |
| 3 | pixel | 200 | 85.8 | 0.0 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 150 | 20.08 | 24.33 | 24.37 | 40.39 | 42.23 | 42.36 |
| B | 445 | 12.95 | 16.73 | 16.80 | 43.47 | 45.50 | 45.83 |
| I | 5 | 41.90 | 48.40 | 48.40 | 38.71 | 41.70 | 41.70 |
| all | 600 | 14.97 | 24.37 | 48.40 | 42.66 | 45.46 | 45.83 |

pixel parts, ms per picture: A 12.14, mc 9.71, dma 1.75, intra 0.22, resid 3.46, store 2.05, bs 2.49, dbk 3.19, border 0.27, rec 1.17, refwait 0.00, rowdma 3.11

CABAC done ahead of the pixel job start (ms): min 0.0, median 375.5
display: shown at the due vertical blank: 600, later: 0

## m20-2+3-60 (2 CABAC + 3 pixel SPEs, paced)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 359 | 53.1 | 0.0 |
| 1 | CABAC | 241 | 37.1 | 0.0 |
| 2 | pixel | 200 | 85.5 | 0.0 |
| 3 | pixel | 200 | 85.5 | 0.0 |
| 4 | pixel | 200 | 85.7 | 0.0 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 150 | 20.08 | 24.33 | 24.37 | 40.38 | 42.24 | 42.29 |
| B | 445 | 12.95 | 16.73 | 16.80 | 43.36 | 45.66 | 45.78 |
| I | 5 | 41.90 | 48.40 | 48.40 | 38.79 | 41.68 | 41.68 |
| all | 600 | 14.97 | 24.37 | 48.40 | 42.58 | 45.63 | 45.78 |

pixel parts, ms per picture: A 12.14, mc 9.71, dma 1.66, intra 0.22, resid 3.46, store 2.05, bs 2.49, dbk 3.19, border 0.27, rec 1.17, refwait 0.01, rowdma 3.10

CABAC done ahead of the pixel job start (ms): min 0.0, median 385.7
display: shown at the due vertical blank: 600, later: 0

## m20-1+3-max (1 CABAC + 3 pixel SPEs, full speed)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 600 | 99.1 | 0.0 |
| 1 | pixel | 200 | 92.9 | 0.0 |
| 2 | pixel | 200 | 93.0 | 0.0 |
| 3 | pixel | 200 | 93.0 | 0.0 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 150 | 20.08 | 24.33 | 24.37 | 40.06 | 42.00 | 42.10 |
| B | 445 | 12.95 | 16.73 | 16.80 | 42.90 | 45.00 | 45.24 |
| I | 5 | 41.90 | 48.40 | 48.40 | 38.33 | 41.07 | 41.07 |
| all | 600 | 14.97 | 24.37 | 48.40 | 42.15 | 44.99 | 45.24 |

pixel parts, ms per picture: A 12.14, mc 9.71, dma 1.33, intra 0.22, resid 3.46, store 2.05, bs 2.49, dbk 3.19, border 0.26, rec 1.17, refwait 0.00, rowdma 3.03

CABAC done ahead of the pixel job start (ms): min 0.0, median 14.6

## m20-2+3-max (2 CABAC + 3 pixel SPEs, full speed)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 339 | 60.9 | 0.0 |
| 1 | CABAC | 261 | 44.4 | 0.0 |
| 2 | pixel | 200 | 99.0 | 0.1 |
| 3 | pixel | 200 | 99.4 | 0.3 |
| 4 | pixel | 200 | 99.5 | 0.1 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 150 | 20.08 | 24.33 | 24.37 | 40.16 | 42.07 | 42.15 |
| B | 445 | 12.95 | 16.73 | 16.80 | 43.11 | 45.11 | 45.51 |
| I | 5 | 41.90 | 48.40 | 48.40 | 38.73 | 41.63 | 41.63 |
| all | 600 | 14.97 | 24.37 | 48.40 | 42.33 | 45.10 | 45.51 |

pixel parts, ms per picture: A 12.14, mc 9.71, dma 1.39, intra 0.22, resid 3.46, store 2.05, bs 2.49, dbk 3.19, border 0.27, rec 1.17, refwait 0.06, rowdma 3.09

CABAC done ahead of the pixel job start (ms): min 0.0, median 323.2

## m20-2+4-max (2 CABAC + 4 pixel SPEs, full speed)

| SPE | kind | jobs | busy % of the run | of that waiting % |
|---|---|---|---|---|
| 0 | CABAC | 296 | 70.4 | 0.0 |
| 1 | CABAC | 304 | 59.5 | 0.0 |
| 2 | pixel | 151 | 98.8 | 1.1 |
| 3 | pixel | 150 | 98.0 | 1.6 |
| 4 | pixel | 149 | 98.1 | 1.1 |
| 5 | pixel | 150 | 96.1 | 1.1 |

| pictures | n | CABAC ms mean | p99 | max | pixel ms mean | p99 | max |
|---|---|---|---|---|---|---|---|
| P | 150 | 20.08 | 24.33 | 24.37 | 43.05 | 45.11 | 45.19 |
| B | 445 | 12.95 | 16.73 | 16.80 | 45.83 | 48.68 | 49.12 |
| I | 5 | 41.90 | 48.40 | 48.40 | 39.27 | 42.08 | 42.08 |
| all | 600 | 14.97 | 24.37 | 48.40 | 45.08 | 48.65 | 49.12 |

pixel parts, ms per picture: A 12.18, mc 9.74, dma 2.88, intra 0.22, resid 3.47, store 2.06, bs 2.49, dbk 3.20, border 0.31, rec 1.18, refwait 0.56, rowdma 3.70

CABAC done ahead of the pixel job start (ms): min 0.0, median 253.3
