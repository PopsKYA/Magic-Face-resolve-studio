"""Builds the three ready-to-run app folders.

Run through Build.bat. Everything is downloaded from its original publisher and
checked against a known fingerprint (SHA-256) before it is used.
Each finished folder carries its own Python, its own tools and its own models,
so it runs from any place, including a USB stick, with nothing to install.
"""
import hashlib, os, shutil, sys, tarfile, time, urllib.request, zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
CACHE = os.path.join(HERE, 'cache')
PY = os.path.join(CACHE, 'python')
OUT = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else os.path.join(REPO, 'dist')
PYPI = 'https://files.pythonhosted.org/packages/'
GH = 'https://github.com/'

FILES = {  # name: (address, sha256)
    'numpy.whl': (PYPI + 'd1/71/b1ce51834c21020d189332979d38ba7350eb6cd7ca8c8ec424a663b0ca6f/numpy-2.5.5-cp312-cp312-win_amd64.whl', '919eb420662b0b4ba34889df503f3d5329775b0c1d5f7e5f5af4fba8315b1e30'),
    'onnxruntime.whl': (PYPI + '88/ea/33814eb0ec96775eda4c1d30b0d86e91d7d2cd0d84c66d3915aef0e06fa3/onnxruntime_directml-1.24.4-cp312-cp312-win_amd64.whl', 'f2ecb68b7b7b259d2ef3112ae760149f9b5a1e7c0fbb73d539da6250a648a614'),
    'opencv.whl': (PYPI + '26/d1/a52c8d8e1cecf86725930170dfba1c7c1f59674ac8f131e96583aa41433d/opencv_python_headless-5.1.0.95-cp37-abi3-win_amd64.whl', '2fd11ce2e88feb28869ad5762a31546ce0062e7c55c130c425ccd3918a19e4fa'),
    'pillow.whl': (PYPI + 'ff/cd/73a79ecdc822076002eb24b5e1e4a530b0bb5310fcb6d239abbec877110b/pillow-13.0.0-cp312-cp312-win_amd64.whl', 'ff3fe9eb621fbb9db4c4be33ab946f6bac5f98ab50ca8d3260503653656c961b'),
    'sherpa.whl': (PYPI + '3a/a0/496e2d83b04c884fe992bcccce93fc586b11769de85df724111fac96cfec/sherpa_onnx-2.0.4-cp312-cp312-win_amd64.whl', 'ede4c032ce527c953138c226e91228ed987c790987b7ac8c11b37da37ef66779'),
    'sherpa_core.whl': (PYPI + '17/1c/c257f40d17c228c627961f7d65fbb2aa4397c7393cb6779b99eeb32f9947/sherpa_onnx_core-2.0.4-py3-none-win_amd64.whl', 'c4ae7a06bedc35b52f1278c2dbddd5d33758ae0573a11357bcf87577c8502574'),
    'ffmpeg.whl': (PYPI + 'd9/07/73b19acba7237928a8199c5526d9370b842bf51db457c4cbe835d7d2b9cd/imageio_ffmpeg-0.8.2-py3-none-win_amd64.whl', 'c5d528e1daa9c17c71d7a600c31e1a0983ca739a20dd014159b2b7431b0b1ea7'),
    'deep-filter.exe': (GH + 'Rikorose/DeepFilterNet/releases/download/v0.5.6/deep-filter-0.5.6-x86_64-pc-windows-msvc.exe', '75e11fa16445f560cb6b021521ddb89e89270d13b83089705d98776f58fd7915'),
    'sam2.1_hiera_tiny.encoder.onnx': (GH + 'CVHub520/X-AnyLabeling/releases/download/v2.5.0/sam2.1_hiera_tiny.encoder.onnx', '53c36abb631cc60876f3ebe856a8d65b0a52f0cf8ecd24ccd8ee189e0f51e6cc'),
    'sam2.1_hiera_tiny.decoder.onnx': (GH + 'CVHub520/X-AnyLabeling/releases/download/v2.5.0/sam2.1_hiera_tiny.decoder.onnx', '582ebdf008e5f27b788192322efdcd8c16dd87fa8e5739bba64d09a16b50d602'),
    'Kim_Vocal_2.onnx': (GH + 'TRvlvr/model_repo/releases/download/all_public_uvr_models/Kim_Vocal_2.onnx', 'ce74ef3b6a6024ce44211a07be9cf8bc6d87728cc852a68ab34eb8e58cde9c8b'),
    'parakeet.tar.bz2': (GH + 'k2-fsa/sherpa-onnx/releases/download/asr-models/sherpa-onnx-nemo-parakeet-tdt-0.6b-v2-int8.tar.bz2', '32138e576b4f074155bb3c51f3a7c242c741948b5fce2c6e670cfbf43ccd4775'),
    'Anton-Regular.ttf': (GH + 'google/fonts/raw/main/ofl/anton/Anton-Regular.ttf', 'a4ba3a92350ebb031da0cb47630ac49eb265082ca1bc0450442f4a83ab947cab'),
    'BebasNeue-Regular.ttf': (GH + 'google/fonts/raw/main/ofl/bebasneue/BebasNeue-Regular.ttf', '08e4623805102d819f58601e46e345648846075e363b2ceb23313c2d1c83ec73'),
    'Lato-Black.ttf': (GH + 'google/fonts/raw/main/ofl/lato/Lato-Black.ttf', '808c62839c62dbce7de689af7603666fc7f8b81e0df537d8a5212c87580d4337'),
    'Lato-BlackItalic.ttf': (GH + 'google/fonts/raw/main/ofl/lato/Lato-BlackItalic.ttf', '3214f75bf96783a571bd25338c867c669e7c5e7c08a227f18a7b63766d6e6cbe'),
    'Lato-Italic.ttf': (GH + 'google/fonts/raw/main/ofl/lato/Lato-Italic.ttf', 'e399c44efe1387100531d26c7e4800c5d12251b890d6654a3098c7c679cb1786'),
    'Lato-Regular.ttf': (GH + 'google/fonts/raw/main/ofl/lato/Lato-Regular.ttf', 'd636e4683231f931eda222d588e944d082bfd3bdba02f928bee461c0f185b251'),
    'Montserrat-ExtraBold.ttf': (GH + 'JulietaUla/Montserrat/raw/master/fonts/ttf/Montserrat-ExtraBold.ttf', 'd3ac6a843d3ba6d5cafd44cf39e437055c8aed7e261010f595f57d3c7b3e2c1b'),
    'Montserrat-ExtraBoldItalic.ttf': (GH + 'JulietaUla/Montserrat/raw/master/fonts/ttf/Montserrat-ExtraBoldItalic.ttf', '0984784ee9883389e76bf2c7ceeeda848af26535ec111109fa92e18d448a4759'),
    'Montserrat-Italic.ttf': (GH + 'JulietaUla/Montserrat/raw/master/fonts/ttf/Montserrat-Italic.ttf', 'b8fa0ea7f433669d94d27e66ea81cc627deb71861ed9d20f53d7afa1f33ba86a'),
    'Montserrat-Regular.ttf': (GH + 'JulietaUla/Montserrat/raw/master/fonts/ttf/Montserrat-Regular.ttf', '3e8abe50c44c82e2242e97d1ec8c0d385c4890cdc50447bcdb8605c81a38cfb2'),
    'OpenSans-ExtraBold.ttf': (GH + 'googlefonts/opensans/raw/main/fonts/ttf/OpenSans-ExtraBold.ttf', '22c3e66c8a0ae60bf10ee636bb8a54d61ff77c956f5c4ebe3058b793e56ee727'),
    'OpenSans-ExtraBoldItalic.ttf': (GH + 'googlefonts/opensans/raw/main/fonts/ttf/OpenSans-ExtraBoldItalic.ttf', '63f46cd436c572334203c297062acc012c117bf1413f0e40f6b5215637c05236'),
    'OpenSans-Italic.ttf': (GH + 'googlefonts/opensans/raw/main/fonts/ttf/OpenSans-Italic.ttf', '93bc1bb6abf4e6b7c75d7131714061d5b57cc478abcabe4cb3519bb38fb917aa'),
    'OpenSans-Regular.ttf': (GH + 'googlefonts/opensans/raw/main/fonts/ttf/OpenSans-Regular.ttf', 'c53aceea2dcf5b4098099c0c4d0a061d17e178a049317b42a422b1a9f7f8eb59'),
    'Oswald-Bold.ttf': (GH + 'googlefonts/OswaldFont/raw/main/fonts/ttf/Oswald-Bold.ttf', 'eb7d46f856dd57f18a8c03d033c57802692bf127f01dbd95ba8984338e6b5135'),
    'Oswald-Regular.ttf': (GH + 'googlefonts/OswaldFont/raw/main/fonts/ttf/Oswald-Regular.ttf', '0d9980da817ee71ad9c34bb46950fcf15dd53e928031f39d2e11ae19178ab826'),
    'Poppins-Black.ttf': (GH + 'google/fonts/raw/main/ofl/poppins/Poppins-Black.ttf', 'd82aaaf98a9283f9a8edd24e51173337d8eaf09e25cd3d98831f8ec8461748a1'),
    'Poppins-BlackItalic.ttf': (GH + 'google/fonts/raw/main/ofl/poppins/Poppins-BlackItalic.ttf', 'f4852ca89c29f69d800e14f097ed4d1f0a0cc454e9f77d73bfd6db1f71c287a0'),
    'Poppins-Italic.ttf': (GH + 'google/fonts/raw/main/ofl/poppins/Poppins-Italic.ttf', '4fa76ae75b40f926420514044722cb97f32186cafd3b38263cc34dad7174d46d'),
    'Poppins-Regular.ttf': (GH + 'google/fonts/raw/main/ofl/poppins/Poppins-Regular.ttf', '7e65201e9b79159e2300267cc885e16c8dcef2424cdfa09a29bfb0980a94a7ba'),
    'Roboto-Black.ttf': (GH + 'googlefonts/roboto-2/raw/main/src/hinted/Roboto-Black.ttf', '6ca9c892798579f5bf87a497bd9b9e087ecae16c75ee2209ae7bc86e27e8ff64'),
    'Roboto-BlackItalic.ttf': (GH + 'googlefonts/roboto-2/raw/main/src/hinted/Roboto-BlackItalic.ttf', '5ac072b1f16adecb9ab44891f756bd689b5760a02c0c1b14f9b7afe2f68ebbe9'),
    'Roboto-Italic.ttf': (GH + 'googlefonts/roboto-2/raw/main/src/hinted/Roboto-Italic.ttf', 'fa0b17bb4aaac4a1b2ee149dd4ca3b55e97d3077aa6ba9bb02541b316e7c46ce'),
    'Roboto-Regular.ttf': (GH + 'googlefonts/roboto-2/raw/main/src/hinted/Roboto-Regular.ttf', '56a45233d29f11b4dfb86d248e921939d115778f87325e7ae8cc108383d6664d'),
    'OFL-Poppins.txt': (GH + 'google/fonts/raw/main/ofl/poppins/OFL.txt', None),
    'OFL-Anton.txt': (GH + 'google/fonts/raw/main/ofl/anton/OFL.txt', None),
    'OFL-Lato.txt': (GH + 'google/fonts/raw/main/ofl/lato/OFL.txt', None),
    'OFL-BebasNeue.txt': (GH + 'google/fonts/raw/main/ofl/bebasneue/OFL.txt', None),
    'OFL-Montserrat.txt': (GH + 'JulietaUla/Montserrat/raw/master/OFL.txt', None),
    'OFL-OpenSans.txt': (GH + 'googlefonts/opensans/raw/main/OFL.txt', None),
    'OFL-Oswald.txt': (GH + 'googlefonts/OswaldFont/raw/main/OFL.txt', None),
    'LICENSE-Roboto.txt': (GH + 'googlefonts/roboto-2/raw/main/LICENSE', None),
}

FONT_FILES = ['Anton-Regular.ttf', 'BebasNeue-Regular.ttf', 'Lato-Black.ttf', 'Lato-BlackItalic.ttf', 'Lato-Italic.ttf', 'Lato-Regular.ttf', 'Montserrat-ExtraBold.ttf', 'Montserrat-ExtraBoldItalic.ttf', 'Montserrat-Italic.ttf', 'Montserrat-Regular.ttf', 'OpenSans-ExtraBold.ttf', 'OpenSans-ExtraBoldItalic.ttf', 'OpenSans-Italic.ttf', 'OpenSans-Regular.ttf', 'Oswald-Bold.ttf', 'Oswald-Regular.ttf', 'Poppins-Black.ttf', 'Poppins-BlackItalic.ttf', 'Poppins-Italic.ttf', 'Poppins-Regular.ttf', 'Roboto-Black.ttf', 'Roboto-BlackItalic.ttf', 'Roboto-Italic.ttf', 'Roboto-Regular.ttf', 'OFL-Poppins.txt', 'OFL-Anton.txt', 'OFL-Lato.txt', 'OFL-BebasNeue.txt', 'OFL-Montserrat.txt', 'OFL-OpenSans.txt', 'OFL-Oswald.txt', 'LICENSE-Roboto.txt']

APPS = {
    'Magic Face': dict(src='magic_face', wheels=['numpy', 'onnxruntime', 'opencv'], tools=['ffmpeg'],
                       models=['sam2.1_hiera_tiny.encoder.onnx', 'sam2.1_hiera_tiny.decoder.onnx']),
    'Voice Isolator': dict(src='voice_isolator', wheels=['numpy', 'onnxruntime'], tools=['ffmpeg', 'deep-filter'], models=['Kim_Vocal_2.onnx']),
    'Capt Captions': dict(src='capt_captions', wheels=['numpy', 'pillow', 'sherpa', 'sherpa_core'], tools=['ffmpeg'], models=['parakeet'], fonts=True),
}

BAT = '''@echo off
rem Starts {name}. Everything it needs is inside this folder.
if not defined COMPANION_MIN (set COMPANION_MIN=1& start "{name}" /min cmd /c ""%~f0" %*"& exit /b)
title {name} - keep this small window open while you use the app
cd /d "%~dp0"
if not exist "runtime\\python.exe" (echo This folder is missing its "runtime" part. Copy the whole "{name}" folder again.& pause& exit /b 1)
"runtime\\python.exe" -I -B "app\\main.py" %*
if errorlevel 1 pause
'''


def sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def get(name):
    url, want = FILES[name]
    p = os.path.join(CACHE, name)
    if not (os.path.isfile(p) and (want is None or sha(p) == want)):
        print('  downloading', name, flush=True)
        req = urllib.request.Request(url, headers={'User-Agent': 'companion-apps-build'})
        for attempt in range(5):
            try:
                with urllib.request.urlopen(req, timeout=60) as r, open(p + '.part', 'wb') as f:
                    shutil.copyfileobj(r, f, 1 << 20)
                break
            except OSError as e:          # a busy server: wait and try again
                if attempt == 4:
                    raise SystemExit('STOP: could not download %s (%s). Run Build.bat again in a minute.' % (name, e))
                time.sleep(5 * (attempt + 1))
        os.replace(p + '.part', p)
    if want is not None and sha(p) != want:
        raise SystemExit('STOP: %s does not match its known fingerprint. Got %s' % (name, sha(p)))
    return p


def unwheel(name, site):
    """A wheel is a zip. Copy in the package itself, skipping headers, link libraries and installer extras."""
    with zipfile.ZipFile(get(name + '.whl')) as z:
        for m in z.namelist():
            top = m.split('/')[0]
            if top.endswith('.data') or m.endswith(('.lib', '.h', '.pyi', '.hpp')) or '/include/' in m or '/tests/' in m or '/testing/' in m:
                continue
            z.extract(m, site)


def runtime(dst):
    """A trimmed private copy of Python, plus the Microsoft runtime files the model libraries need."""
    drop = shutil.ignore_patterns('__pycache__', 'test', 'tests', 'idlelib', 'ensurepip', 'venv', 'turtledemo', 'lib2to3', 'pip', 'pip-*', 'setuptools*',
                                  'include', 'libs', 'Scripts', 'share', 'demos', '*.lib', '*.pdb', '*.chm')
    shutil.copytree(PY, dst, ignore=drop)
    sysdir = os.path.join(os.environ.get('SystemRoot', r'C:\Windows'), 'System32')
    for dll in ('msvcp140.dll', 'msvcp140_1.dll', 'msvcp140_2.dll', 'vcruntime140.dll', 'vcruntime140_1.dll', 'concrt140.dll', 'vcomp140.dll'):
        if os.path.isfile(os.path.join(sysdir, dll)) and not os.path.isfile(os.path.join(dst, dll)):
            shutil.copy2(os.path.join(sysdir, dll), dst)


def build(name, spec):
    dst = os.path.join(OUT, name)
    print('Building', name, flush=True)
    if os.path.isdir(dst):
        shutil.rmtree(dst)
    os.makedirs(os.path.join(dst, 'tools'))
    os.makedirs(os.path.join(dst, 'models'))
    shutil.copytree(os.path.join(REPO, 'src', spec['src']), os.path.join(dst, 'app'), ignore=shutil.ignore_patterns('__pycache__', 'README.txt'))
    for f in os.listdir(os.path.join(REPO, 'src', 'common')):
        shutil.copy2(os.path.join(REPO, 'src', 'common', f), os.path.join(dst, 'app'))
    runtime(os.path.join(dst, 'runtime'))
    site = os.path.join(dst, 'runtime', 'Lib', 'site-packages')
    for w in spec['wheels']:
        unwheel(w, site)
    for t in spec['tools']:
        if t == 'ffmpeg':
            with zipfile.ZipFile(get('ffmpeg.whl')) as z:
                exe = [m for m in z.namelist() if m.endswith('.exe')][0]
                with z.open(exe) as a, open(os.path.join(dst, 'tools', 'ffmpeg.exe'), 'wb') as b:
                    shutil.copyfileobj(a, b, 1 << 20)
        else:
            shutil.copy2(get(t + '.exe'), os.path.join(dst, 'tools', t + '.exe'))
    for m in spec['models']:
        if m == 'parakeet':
            pk = os.path.join(dst, 'models', 'parakeet')
            os.makedirs(pk)
            with tarfile.open(get('parakeet.tar.bz2')) as t:
                for e in t.getmembers():
                    base = os.path.basename(e.name)
                    if e.isfile() and '/test_wavs/' not in e.name and base != 'README.md':
                        with t.extractfile(e) as a, open(os.path.join(pk, base), 'wb') as b:
                            shutil.copyfileobj(a, b, 1 << 20)
        else:
            shutil.copy2(get(m), os.path.join(dst, 'models', m))
    if spec.get('fonts'):
        os.makedirs(os.path.join(dst, 'fonts'))
        for f in FONT_FILES:
            shutil.copy2(get(f), os.path.join(dst, 'fonts', f))
    with open(os.path.join(dst, 'Start %s.bat' % name), 'w', newline='\r\n') as f:
        f.write(BAT.format(name=name))
    shutil.copy2(os.path.join(REPO, 'src', spec['src'], 'README.txt'), os.path.join(dst, 'README.txt'))
    shutil.copy2(os.path.join(REPO, 'THIRD_PARTY.md'), os.path.join(dst, 'LICENSES.txt'))
    size = sum(os.path.getsize(os.path.join(r, f)) for r, _, fs in os.walk(dst) for f in fs)
    print('  done: %s  (%.0f MB)' % (dst, size / 1e6), flush=True)


def resolve_effects():
    """The effects for DaVinci Resolve (Open FX picture effects and the VST3 sound effect) plus their installer."""
    dst = os.path.join(OUT, 'Resolve Effects')
    print('Building Resolve Effects', flush=True)
    if os.path.isdir(dst):
        shutil.rmtree(dst)
    shutil.copytree(os.path.join(REPO, 'src', 'resolve_effects'), dst)
    shutil.copy2(os.path.join(REPO, 'ofx', 'prebuilt', 'Companion.ofx'), os.path.join(dst, 'Companion.ofx'))
    shutil.copy2(os.path.join(REPO, 'vst3', 'prebuilt', 'Voice Isolator.vst3'), os.path.join(dst, 'Voice Isolator.vst3'))
    shutil.copy2(os.path.join(REPO, 'THIRD_PARTY.md'), os.path.join(dst, 'LICENSES.txt'))


if __name__ == '__main__':
    os.makedirs(CACHE, exist_ok=True)
    os.makedirs(OUT, exist_ok=True)
    only = [a for a in sys.argv[2:]]
    for name, spec in APPS.items():
        if not only or name in only:
            build(name, spec)
    if not only or 'Resolve Effects' in only:
        resolve_effects()
    print('All done. The finished folders are in', OUT)
