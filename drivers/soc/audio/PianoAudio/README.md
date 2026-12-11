# PianoAudio

The parts ErhaiAudio and ErhaiAudioOutput build from (`drivers/soc/audio/compile.py`, `drivers/soc/audio-output/compile.py`).

| File | What |
|---|---|
| `PianoAudioDevice.cpp`, `AudioPcm.h` | the Speaker and the Mic as IOAudio2Devices for the HAL, and the PCM transport they run on |
| `AudioControl.h`, `AudioControlNotification.h`, `AudioLevelDictionary.h`, `AudioCapture.h`, `AudioTiming.h` | the devices' controls, level maps, the Mic's gain map and the batching |
| `PianoGpr.{h,c}` | the GPR packet codec |
| `PianoAudioReach.{h,c}` | the APM/PRM packets: graphs, clocks, memory map, write/read, answers |
| `AudioSequence.{h,c}` | one DSP command at a time with its answer checked, the reverse unwind, the period pump |
| `BitI2c.h` | the software I2C master |
| `tests/` | host tests of the codecs, the sequencer, the controls and the timing |

Sources and licences: `UPSTREAM`, `LICENSE`.
