# Resolve effects (OpenFX)

`companion_ofx.c` is one small OpenFX library with two effects, Magic Face and Capt Captions.
It holds no AI code. Each effect talks to a background engine from its app folder over
127.0.0.1 (`src/magic_face/fx_server.py` on port 47631, `src/capt_captions/fx_server.py` on 47634)
and starts that engine when needed. `engines.txt` beside the installed library names the two app folders.

Build for Windows from any computer with Python:

    pip install ziglang
    git clone --depth 1 https://github.com/AcademySoftwareFoundation/openfx
    python -m ziglang cc -target x86_64-windows-gnu -O2 -shared -s -std=gnu11 -Iopenfx/include -o Companion.ofx companion_ofx.c -lws2_32

`prebuilt/Companion.ofx` is that build. `test_host.c` is a tiny stand-in host used to run the
effects outside Resolve. `hintfont.h` is a generated 8x12 bitmap font for on-picture hints;
`stb_truetype.h` is Sean Barrett's public-domain font renderer.
