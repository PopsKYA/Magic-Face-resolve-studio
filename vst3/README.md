# Voice Isolator sound effect for Resolve (VST3)

`voice_isolator_vst3.c` is a small VST3 audio effect written in C against Steinberg's VST3 C API
header. It holds no AI code. The Voice Isolator engine (`src/voice_isolator/fx_server.py`, port 47633
on 127.0.0.1) cleans the clip's whole file once and saves the result. The effect then plays that
cleaned sound in step with the clip.

`vi_core.h` is the part that keeps in step. It matches the sound coming in against the original file
(a coarse FFT match, then an exact-sample match), remembers the place, checks it is still right as
the sound plays, and looks again after a cut. It adds no delay.

Build for Windows from any computer with Python:

    pip install ziglang
    python -m ziglang cc -target x86_64-windows-gnu -O2 -shared -s -std=gnu11 -o "Voice Isolator.vst3" voice_isolator_vst3.c -lws2_32 -lcomctl32 -lcomdlg32 -luser32 -lgdi32

`prebuilt/Voice Isolator.vst3` is that build. `test_host.c` is a tiny stand-in host used to run the
effect outside Resolve (`-municode -luser32 -lgdi32`).

VST is a registered trademark of Steinberg Media Technologies GmbH.
