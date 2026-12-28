# RESOLVE ADD-ON VERSION

## These run INSIDE DaVinci Resolve as effects. This is NOT the stand-alone version.

> ### Want the stand-alone apps instead (no Resolve needed)?
> ### Go here: https://github.com/PopsKYA/Magic-Face-resolve-studio-AKA-MAGIC-FACE_STANDALONE

---

Free add-ons for DaVinci Resolve (free or Studio) on Windows. They show up in
Resolve's Effects panel under **Open FX > Companion Apps** and are used like
any other effect: drag onto a clip, set the controls in the Inspector.

| Effect | What it does inside Resolve |
|---|---|
| **Magic Face** | Put the target on a face or any subject. The effect follows it through the clip, then blurs it, cuts it out with a see-through background, or gives a black and white matte. |
| **Capt Captions** | Listens to the clip's file and draws bold captions that light up each word as it is spoken. English only. |

Voice Isolator has no effect version yet. Open FX effects in Resolve are
picture-only, so it needs a separate audio effect, which is being built.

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
`Magic Face` and `Capt Captions` folders as their engines (the AI runs from
there in the background). If you move them, run the install again.

A graphics card makes Magic Face faster. Without one it still works on the
processor, more slowly.

## The same tools as apps

The build also makes `Magic Face`, `Voice Isolator` and `Capt Captions`
folders that open as ordinary apps (`Start ... .bat`). If the apps are all you
want, use the stand-alone version linked at the top instead.

## How it is put together

- `ofx` is the Resolve effect library (C, OpenFX). It holds no AI code: it asks
  a background engine in the app folder (`fx_server.py`) over 127.0.0.1.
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
