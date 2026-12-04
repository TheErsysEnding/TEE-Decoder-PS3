RPCS3 check of 1.0.2 (several streams per start, ps3/tools/rpcs3_stress.cfg); RPCS3's times say nothing about the console.

| stream | Mbit/s | pictures | refs | reorder |
|---|---|---|---|---|
| karts_20M.264 | 19.2 | 900 | 4 | 2 |
| mandel_8M.264 | 8.1 | 600 | 4 | 2 |

window = the slowest 60 consecutive pictures (decode order, pixel stage done), as pictures/s

| run | stream | SPEs | pace | pictures/s | window | late | dropped | stalls | check | CABAC busy % | pixel busy % (mean) | CABAC ms all / I max | pixel ms mean / max |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| k20-1+3-max | karts_20M.264 | 1+3 | max | 21.2 | 39.8 | - | - | - | 150 = / 0 differ | 99 | 28 | 46.69 / 2450.4 | 39.06 / 1707.0 |
| k20-2+3-max | karts_20M.264 | 2+3 | max | 119.4 | 113.4 | - | - | - | 150 = / 0 differ | 76 / 79 | 96 | 12.61 / 52.8 | 24.11 / 38.0 |
| m8-1+3-60 | mandel_8M.264 | 1+3 | 60 Hz | 64.2 | - | 0 | 0 | 0 | 150 = / 0 differ | 29 | 36 | 4.47 / 27.3 | 16.80 / 18.4 |

snapshot-m8-1+3-60-out100-pic97.ppm vs ffmpeg output picture 100: mean |diff| R 1.67 G 0.79 B 1.68, worst 90, PSNR 34.7 dB
