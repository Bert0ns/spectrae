# Audio reactivity fixtures

`spectrae_react` generates five deterministic 48 kHz stereo PCM16 WAV fixtures from `core::wav` (`core/include/core/wav.hpp`) before each reactivity run:

- `silence.wav`: 5.0 s digital silence.
- `click_120bpm.wav`: 5.0 s 120 BPM 1 kHz clicks starting at `t = 0`.
- `bass_drop.wav`: 2.5 s silence followed by 2.5 s of 50 Hz sine.
- `pink_noise.wav`: 5.0 s Paul Kellet pink noise with fixed seed `0x5350454354524145`.
- `freq_sweep.wav`: 5.0 s exponential sweep from 20 Hz to 20 kHz.

During `./x react`, `spectrae_react` writes these files to `out/react/fixtures/` and loads them back through `ports::WavFileSource`. To materialize identical WAV files directly into this directory, run:

```bash
./build/linux-debug/tools/spectrae_react --write-fixtures fixtures/audio
```
