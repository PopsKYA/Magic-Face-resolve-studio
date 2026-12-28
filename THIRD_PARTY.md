# What these apps are built from

The app code in the `app` folder is original and released under the MIT License.
It relies on the free, open parts below. Each keeps its own license.

| Part | Used for | Made by | License |
|---|---|---|---|
| Segment Anything 2.1 (tiny), ONNX export | Magic Face: finding the subject | Meta AI; ONNX files hosted by the X-AnyLabeling project | Apache-2.0 |
| Kim Vocal 2 (MDX-Net) | Voice Isolator: voice from music and game sound | KimberleyJSN, shared through the Ultimate Vocal Remover model collection | MIT (UVR collection); please credit the author |
| DeepFilterNet 3 (`deep-filter`) | Voice Isolator: noise removal | Hendrik Schröter and contributors | MIT or Apache-2.0 |
| Parakeet TDT 0.6B v2 (int8 ONNX) | Capt Captions: speech to words | NVIDIA; ONNX conversion by the sherpa-onnx project | CC-BY-4.0 |
| sherpa-onnx | Capt Captions: runs the speech model | k2-fsa / Next-gen Kaldi | Apache-2.0 |
| ONNX Runtime (DirectML build) | Runs the picture and voice models | Microsoft | MIT |
| OpenCV | Reading video, picture work | OpenCV team | Apache-2.0 |
| NumPy | Number work | NumPy developers | BSD-3-Clause |
| Pillow | Drawing caption text | Jeffrey A. Clark and contributors | MIT-CMU |
| FFmpeg (binary from the imageio-ffmpeg package) | Reading and writing video and sound | FFmpeg developers | GPL-3.0 build; source at https://ffmpeg.org and https://github.com/imageio/imageio-binaries |
| Python 3.12 (python-build-standalone) | Runs the apps | Python Software Foundation; build by Astral | PSF-2.0 |
| Poppins, Anton, Montserrat, Bebas Neue, Oswald, Open Sans, Lato fonts | Capt Captions: caption text | Indian Type Foundry; Vernon Adams; Julieta Ulanovsky; Dharma Type; The Oswald Project Authors; The Open Sans Project Authors; Lukasz Dziedzic | SIL Open Font License 1.1 (copies in the `fonts` folder) |
| Roboto font | Capt Captions: caption text | Google | Apache License 2.0 (copy in the `fonts` folder) |
| Impact, Arial fonts | Capt Captions effect: caption text | Part of Windows; read from the Windows Fonts folder, not included here | Microsoft |
| Microsoft Visual C++ runtime files | Needed by the libraries above | Microsoft | Microsoft redistributable terms |
| OpenFX headers | The effect plugin interface used by `ofx/companion_ofx.c` (build time only) | Academy Software Foundation | BSD-3-Clause |
| stb_truetype | Draws caption letters inside the Resolve effect | Sean Barrett | Public domain / MIT |
| VST3 C API header (`vst3/vst3_c_api.h`) | The audio effect plugin interface used by the Voice Isolator effect | Steinberg Media Technologies | BSD-3-Clause style, see `vst3/VST3_C_API_LICENSE.txt` |

Segment Anything 2: https://github.com/facebookresearch/sam2
X-AnyLabeling: https://github.com/CVHub520/X-AnyLabeling
Ultimate Vocal Remover: https://github.com/Anjok07/ultimatevocalremovergui
DeepFilterNet: https://github.com/Rikorose/DeepFilterNet
Parakeet TDT 0.6B v2: https://huggingface.co/nvidia/parakeet-tdt-0.6b-v2
sherpa-onnx: https://github.com/k2-fsa/sherpa-onnx
ONNX Runtime: https://github.com/microsoft/onnxruntime
OpenFX: https://github.com/AcademySoftwareFoundation/openfx
stb: https://github.com/nothings/stb
VST3 C API: https://github.com/steinbergmedia/vst3_c_api

These apps are not made by, endorsed by, or connected to Blackmagic Design.
"DaVinci Resolve" is a trademark of Blackmagic Design Pty Ltd.
VST is a registered trademark of Steinberg Media Technologies GmbH.
