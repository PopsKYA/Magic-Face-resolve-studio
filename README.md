# Companion apps for video editing

Three small, free Windows apps that work next to DaVinci Resolve (or any editor).
Each one runs from its own folder with nothing to install, so a folder can be
copied to a USB stick and shared.

| App | What it does |
|---|---|
| **Magic Face** | Click a face or any subject. The app follows it through the clip and saves a cutout with a see-through background, a blurred copy, or a matte. |
| **Voice Isolator** | Keeps the voice and removes background noise, music and game sound. |
| **Capt Captions** | Listens to the speech and makes bold captions that light up each word as it is spoken. English only. |

Everything runs on your own computer. Nothing is uploaded.

## Get the apps

You need Windows 10 or 11 (64-bit) and an internet connection for the build.

1. Download this project (green **Code** button, then **Download ZIP**) and unzip it.
2. Double-click `Build.bat`.
3. Wait for it to finish. It downloads about 1.2 GB of free parts, checks each
   one against a known fingerprint, and puts the finished folders in `dist`.

After that the internet is no longer needed. To share an app, copy its whole
folder from `dist`. To free space, delete `build\cache`.

To build only one app: `Build.bat dist "Magic Face"`

## Use an app

Open its folder and double-click `Start ... .bat`. A small window opens (leave
it open) and then the app window. Each folder has a `README.txt` with the steps.

A graphics card makes Magic Face and Voice Isolator faster. Without one they
still work on the processor, more slowly.

## Use them as effects inside DaVinci Resolve

Magic Face and Capt Captions also come as Open FX effects for Resolve (free or
Studio). The build makes a fourth folder, `Resolve Effects`. Keep it next to
the app folders, double-click `Install Resolve effects.bat`, say Yes to
Windows, and restart Resolve. The effects appear under **Open FX > Companion
Apps**. `README.txt` in that folder has the steps.

Voice Isolator has no effect version: Open FX effects in Resolve are
picture-only. Capt Captions listens to the clip's file for the same reason.

## How it is put together

- `src/common` is a tiny shared base: a private page on your own computer
  (address 127.0.0.1, not reachable from other computers), one background job,
  and helpers for ffmpeg.
- `src/magic_face`, `src/voice_isolator`, `src/capt_captions` are the apps.
- `ofx` is the Resolve effect library (C, OpenFX). It holds no AI code: it asks
  a background engine in the app folder (`fx_server.py`) over 127.0.0.1.
- `build/build.py` assembles each folder with its own copy of Python, the
  libraries it needs, the tools and the models.

The app code here is original and under the MIT License. The models and tools
it downloads keep their own licenses. See `THIRD_PARTY.md` for the full list
and credits.

These apps are not made by or connected to Blackmagic Design.
