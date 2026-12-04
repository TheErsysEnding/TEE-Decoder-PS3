# TEE Decoder stress test: results/cabac/decoder-20261106-220231.log

| stream | Mbit/s | pictures | refs | reorder |
|---|---|---|---|---|
| karts_8M.264 | 7.7 | 900 | ? | ? |
| synth_8M.264 | 8.0 | 600 | ? | ? |
| mandel_8M.264 | 8.1 | 600 | ? | ? |
| karts_12M.264 | 11.6 | 900 | ? | ? |
| synth_12M.264 | 11.9 | 600 | ? | ? |
| mandel_12M.264 | 12.2 | 600 | ? | ? |
| verify_allparts.264 | 14.7 | 900 | ? | ? |
| verify_lowqp.264 | 7.4 | 900 | ? | ? |
| karts_20M.264 | 19.2 | 900 | 4 | 2 |
| synth_20M.264 | 20.0 | 600 | 4 | 2 |
| mandel_20M.264 | 20.0 | 600 | 4 | 2 |

window = the slowest 60 consecutive pictures (decode order, pixel stage done), as pictures/s

| run | stream | SPEs | pace | pictures/s | window | late | dropped | stalls | check | CABAC busy % | pixel busy % (mean) | CABAC ms all / I max | pixel ms mean / max |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| k20-1+3-60 | karts_20M.264 | 1+3 | 60 Hz | 58.2 | - | 343 | 241 | 252 | 900 = / 0 differ | 84 | 86 | 14.35 / 93.6 | 44.36 / 55.8 |
| k20-1+3-max | karts_20M.264 | 1+3 | max | 58.4 | 38.6 | - | - | - | 900 = / 0 differ | 84 | 86 | 14.35 / 93.6 | 44.18 / 55.3 |
| s20-1+3-60 | synth_20M.264 | 1+3 | 60 Hz | 59.5 | - | 0 | 0 | 0 | 600 = / 0 differ | 97 | 84 | 16.18 / 81.1 | 42.26 / 57.1 |
| s20-1+3-max | synth_20M.264 | 1+3 | max | 61.3 | 53.1 | - | - | - | 600 = / 0 differ | 99 | 86 | 16.18 / 81.1 | 42.07 / 57.1 |
| m20-1+3-60 | mandel_20M.264 | 1+3 | 60 Hz | 60.3 | - | 0 | 0 | 0 | 600 = / 0 differ | 76 | 86 | 12.56 / 40.4 | 42.64 / 45.7 |
| m20-1+3-max | mandel_20M.264 | 1+3 | max | 70.4 | 68.8 | - | - | - | 600 = / 0 differ | 88 | 99 | 12.56 / 40.4 | 42.30 / 45.2 |
