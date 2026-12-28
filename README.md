# RESOLVE ADD-ON VERSION

## These run INSIDE DaVinci Resolve as effects. This is NOT the stand-alone version.

> ### Want the stand-alone apps instead (no Resolve needed)?
> ### Go here: https://github.com/PopsKYA/Magic-Face-resolve-studio-AKA-MAGIC-FACE_STANDALONE

---

**Version 1.1** (December 28, 2026): Capt Captions finds the clip's file by itself and adds custom colors, ten fonts, bold and italic.

Free add-ons for DaVinci Resolve (free or Studio) on Windows. They show up in
Resolve's Effects panel and are used like any other effect: drag onto a clip
and set the controls.

| Effect | Where in the Effects panel | What it does inside Resolve |
|---|---|---|
| **Magic Face** | Open FX > Companion Apps | Put the target on a face or any subject. The effect follows it through the clip, then blurs it, cuts it out with a see-through background, or gives a black and white matte. |
| **Capt Captions** | Open FX > Companion Apps | Finds the clip's file by itself, listens to it and draws captions that light up each word as it is spoken. Pick your own colors for the spoken word and the other words, ten fonts (Poppins, Anton, Montserrat, Bebas Neue, Oswald, Roboto, Open Sans, Lato, Impact, Arial), bold and italic. English only. |
| **Voice Isolator** | Audio FX > VST Effects | Cleans the clip's file once (removes music, game sound and noise) and plays the cleaned voice in step with the clip. |

Everything runs on your own computer. Nothing is uploaded.

## Install

You need Windows 10 or 11 (64-bit), DaVinci Resolve, and an internet
connection for the build.

1. Download this project (green **Code** button, then **Download ZIP**) and unzip it.
2. Double-click `Build.bat` and wait. It downloads about 1.2 GB of free parts,
   checks each one against a known fingerprint, and puts the finished folders in `dist`.
3. Open `dist\Resolve Effects` and double-click `Install Resolve effects.bat`.
   Click Yes when Windows asks.
4. Close DaVinci Resolve if it is open, then start it again.

`README.txt` in `Resolve Effects` has the steps for each effect.

Keep the `dist` folders where they are after installing. The effects use the
`Magic Face`, `Voice Isolator` and `Capt Captions` folders as their engines
(the AI runs from there in the background). If you move them, run the install
again.

A graphics card makes Magic Face and Voice Isolator faster. Without one they
still work on the processor, more slowly.

## The same tools as apps

The build also makes `Magic Face`, `Voice Isolator` and `Capt Captions`
folders that open as ordinary apps (`Start ... .bat`). If the apps are all you
want, use the stand-alone version linked at the top instead.

## How it is put together

- `ofx` is the picture effect library (C, OpenFX) for Magic Face and Capt Captions.
- `vst3` is the Voice Isolator sound effect (C, VST3).
  Neither holds AI code: each asks a background engine in its app folder
  (`fx_server.py`) over 127.0.0.1.
- `src/resolve_effects` is the installer and its README.
- `src/magic_face`, `src/voice_isolator`, `src/capt_captions` are the apps and
  the engines the effects use.
- `src/common` is a tiny shared base: a private page on your own computer
  (address 127.0.0.1, not reachable from other computers), one background job,
  and helpers for ffmpeg.
- `build/build.py` assembles each folder with its own copy of Python, the
  libraries it needs, the tools and the models.

The code here is original and under the MIT License. The models and tools
it downloads keep their own licenses. See `THIRD_PARTY.md` for the full list
and credits.

These add-ons are not made by or connected to Blackmagic Design.
VST is a registered trademark of Steinberg Media Technologies GmbH.
