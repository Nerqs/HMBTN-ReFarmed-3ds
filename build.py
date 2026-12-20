#!/usr/bin/env python3
"""Build the native port from YOUR OWN copy of Harvest Moon: Back to Nature (USA, SLUS-01115).

  1. reads the game executable and its code overlays from your disc image -> extract/
  2. statically recompiles the PlayStation (MIPS) code to C               -> generated/
  3. compiles the runtime + the generated code into a native program      -> build/
  4. puts a ready-to-play folder together                                  -> dist/

usage: python build.py [--disc PATH] [--lang pt|id|de|es|ja] [--pak] [--zip] [--into DIR] [--linux] [--3ds [--ui LANG] [--cia] [--sd DIR]] [--debug] [--jobs N] [--clean]

  --disc PATH  your disc image (.cue or .bin); default: the first .cue (or .bin) in disc/
  --lang pt    the game's text in Brazilian Portuguese: downloads a fan translation's patch, applies it to
               your disc image (the result goes into disc-pt/ beside the game) and builds from that
  --lang id    in Indonesian: downloads the text of a fan translation that comes as a whole disc and puts
               it onto a copy of your disc image, in disc-id/ (see TRANSLATIONS)
  --lang de    the dialogue in German, from your own European disc in the game folder: SLES-02781,
               Rev 1 (En,De), .bin + .cue; put onto a copy of your USA disc image, in disc-de/ (menus
               stay in English). Rev 0 and the French disc do not work
  --lang es    in Spanish: like id (a fan translation that comes as a whole disc), with its font, in
               disc-es/ (menus stay in English)
  --lang ja    in Japanese, from your own Japanese disc in the game folder: SLPS-02489, Rev 1, .bin + .cue
               (or a .zip with them); its dialogue, font and menus onto a copy of your USA disc, in disc-ja/
  --pak        also turn your disc image into the compact data pack HarvestMoonBTN.pak and put it
               in the dist folder, so the game runs without the disc image
  --zip        also create a .zip of the dist folder
  --into DIR   put the game into DIR (a folder you play from) instead of dist/; nothing there is
               deleted (the launcher's "Build from my disc" page uses it)
  --linux      on Windows: cross-build the Linux version (run "python tools/fetch_deps.py --linux")
  --3ds        the Nintendo 3DS version (needs devkitPro with the 3ds-dev packages) -> dist/3ds/; with --lang
               pt the game's text is in Portuguese: texto-pt.dat, beside it, has what that changes on the disc
  --ui LANG    with --3ds: the language of the bottom screen, from 3ds/lang/LANG.txt (en, pt, or one you add
               there); default: the --lang one when that file exists, otherwise English
  --cia        with --3ds: also hmbtn.cia, to install the game on the HOME menu (downloads makerom and
               bannertool into deps/). It has the game's code in it: only for yourself, never to share
  --sd DIR     with --3ds: also copy the game and your disc image to 3ds/hmbtn/ on the SD card at DIR
  --debug      unoptimised build with a console window, for development
  --clean      rebuild everything from scratch

Windows needs the toolchain in deps/ first:  python tools/fetch_deps.py
Linux needs a C compiler and the SDL2 development package (e.g. apt install build-essential libsdl2-dev).
macOS (experimental) needs the Xcode command line tools and SDL2 (xcode-select --install; brew install sdl2).
"""
import glob, hashlib, os, platform, shutil, struct, subprocess, sys

ROOT = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import compile as native            # noqa: E402
from iso import Disc, find_file, resolve_bin   # noqa: E402
from package import package         # noqa: E402

# the files the recompiled code is generated from, and their SHA-256 for the USA release
GAME_FILES = {
    'SLUS_011.15': '34e3b35dcd3fb1cd9a7d4813b8a9ef987915826e3d436f1908ecbe2d4fdf1444',
    'A_FILE.HDT': '0cae44d6bdb29e078a182d7cd9a780c21e35dc54f55eb94c2d9ea8deb20c82dd',
    'A_FILE.BIN': '612f9ac8279a364c2fdd19cb75e63df2e892a6f52b6f1d8081ea8560b18decd4',
}
# inputs of the recompiler; generated/ is redone when any of them changes
RECOMP_INPUTS = ['tools/recomp.py', 'tools/mips.py', 'tools/overlays.json', 'tools/extra_entries.json']

# --lang: fan translations made for the USA disc. They are not in this repository: the build downloads the
# patch from its author's release, applies it to your disc image (tools/vcdiff.py) and recompiles the game
# from the translated image, because a translation also changes some of the game's code. The translated
# image goes into disc-<lang>/ next to the game, which the game built this way reads.
TRANSLATIONS = {
    'pt': {
        'name': 'Brazilian Portuguese, fan translation by GabriPires (github.com/GabriPires/traducao-hm-btn-ptbr)',
        'url': 'https://github.com/GabriPires/traducao-hm-btn-ptbr/releases/download/v0.1.5/'
               'HarvestMoon-BTN-PTBR-v0.1.5.zip',
        'sha256': '90f158d65f53ff8cb5988faea307957d22e3e6b5b434bbb1ac0f068f7e6eab5b',
        'patch': 'HarvestMoon-BTN-PTBR-v0.1.5.xdelta',
        'image': 'HarvestMoon-BTN-PTBR',
        'image_sha256': '7f704d0810025fe2a8808cf26912c4dc0a1b7bf98e096d609ec8d91b7dfe7ee7',
        'files': {
            'SLUS_011.15': 'b75abdb32cb5699d8c4cae100a3078d11b6e9b15219a82f8606b12f9e86b8a24',
            'A_FILE.HDT': '0cae44d6bdb29e078a182d7cd9a780c21e35dc54f55eb94c2d9ea8deb20c82dd',
            'A_FILE.BIN': '968ba9d3849529c035563c654ffa613a7f6febeb8948fbbcbf7553cee06e00d1',
        },
    },
    # a translation that comes as a whole disc image (made for a mod with its own code): only its text goes
    # onto a copy of your USA disc (tools/transplant.py). The build downloads that text alone (text_url,
    # made with "tools/transplant.py --patch"); the translated disc itself (the .zip as it comes, or the
    # image in it) in the game folder or in build/translations/ also does, offline
    'id': {
        'name': 'Indonesian, fan translation (the Indonesian edition of the Kucing NPC Back to Nature mod, '
                'v0.1.1-patch1, kucingnpc.xyz)',
        'text_url': 'https://github.com/d4rksp4rt4n/HMBTN-ReFarmed/releases/download/translation-id-v1/'
                    'HarvestMoon-BTN-ID-text-v1.hmtxt',
        'text_sha256': '7f8f2d5d60d4351a0c71f24f980ef320cd24367082633064d25a4097bb127e84',
        'source': 'HM_BTN_IDN_v0.1.1-patch1.zip',
        'source_files': {
            'SLUS_011.15': 'fc2457df9fb2c33fc4b10f58aa11e954fb10b220029cebae5028d4bb965b7aea',
            'A_FILE.BIN': '783510b274be1e04fdfa98eaaea599cc18690ed22d7498c89698351cbaa82f14',
        },
        'image': 'HarvestMoon-BTN-ID',
        'files': {
            'SLUS_011.15': '510236bf538c36315e3ff90bf3d94a8243b4bbb74607c0763d01e45a7980a592',
            'A_FILE.HDT': '0cae44d6bdb29e078a182d7cd9a780c21e35dc54f55eb94c2d9ea8deb20c82dd',
            'A_FILE.BIN': '6c065d52ca0d5775c2bfee3399aca412a0aa1238ee8a2a0cfcf89288e21582ad',
        },
    },
    # Spanish: a whole disc too, made on the USA one with the same code; it draws its own letters (ñ á é í
    # ó ¿ ¡), so its font comes too (font: transplant.py --font). Its menus and items are the English ones
    'es': {
        'name': 'Spanish, fan translation (Harvest Moon - Back to Nature [PS1] Español, 17.01.26; '
                'menus stay in English)',
        'text_url': 'https://github.com/d4rksp4rt4n/HMBTN-ReFarmed/releases/download/translation-es-v1/'
                    'HarvestMoon-BTN-ES-text-v1.hmtxt',
        'text_sha256': 'c5fbd0144ae76650caeef7abcf42c6370cead9503bafe1b49aeb5096c23a8a1f',
        'source': 'Harvest Moon - Back to Nature [PS1] Español',
        'font': True,
        'source_files': {
            'SLUS_011.15': '34e3b35dcd3fb1cd9a7d4813b8a9ef987915826e3d436f1908ecbe2d4fdf1444',
            'A_FILE.BIN': 'b60aa0f20fb005fff04ac71be96415fdec878321cd7ad048589b289d5b447e27',
        },
        'image': 'HarvestMoon-BTN-ES',
        'files': {
            'SLUS_011.15': '34e3b35dcd3fb1cd9a7d4813b8a9ef987915826e3d436f1908ecbe2d4fdf1444',
            'A_FILE.HDT': '0cae44d6bdb29e078a182d7cd9a780c21e35dc54f55eb94c2d9ea8deb20c82dd',
            'A_FILE.BIN': 'f40a1618a9884cf7e74c3406d515975bae2dec1cea111f16b4bf09a1f69974ab',
        },
    },
    # the European disc has the dialogue in English and German: the German goes onto a copy of your USA disc
    # the same way (tools/transplant.py). Nothing to download: your own European disc image (.bin/.cue, or a
    # .zip with it) must be in the game folder or in build/translations/
    'de': {
        'name': 'German, the dialogue of the European release (SLES-02781 Rev 1; menus stay in English)',
        'source': 'Harvest Moon - Back to Nature (Europe) (En,De) (Rev 1)',
        # which disc, said in full when it is missing or the wrong one
        'need': 'the European PlayStation disc of Harvest Moon: Back to Nature, serial SLES-02781, second\n'
                'edition (Rev 1), English/German, as a .bin + .cue dump (Redump name "Harvest Moon - Back to\n'
                'Nature (Europe) (En,De) (Rev 1)"). The first edition (Rev 0), the USA disc and the French\n'
                'disc do not have this German text.',
        'wrong': {'SLES_027.81': 'a European disc (SLES-02781), but not the Rev 1 edition: this needs Rev 1'},
        'source_files': {
            'SLES_027.81': '19dd5459897ff68bc3fe01c8af5b24dc18ce345c7f67d5aee865c4f542943afb',
            'A_FILE.BIN': 'b2cf278285b9769470991b0abb870239e1bf872a2aa03fd45d7381426da0dde6',
        },
        'image': 'HarvestMoon-BTN-DE',
        'files': {
            'SLUS_011.15': '34e3b35dcd3fb1cd9a7d4813b8a9ef987915826e3d436f1908ecbe2d4fdf1444',
            'A_FILE.HDT': '0cae44d6bdb29e078a182d7cd9a780c21e35dc54f55eb94c2d9ea8deb20c82dd',
            'A_FILE.BIN': '42768cff0c43b9780f992d7702a40bbbc83032aeb7629d15f6a7a540acd08d7e',
        },
    },
    # the Japanese disc: its dialogue, its own font (12x12, kana and kanji, drawn by runtime/japanese.c) and
    # the texts of its executable, onto a copy of your USA disc (tools/transplant.py). Nothing to download
    'ja': {
        'name': 'Japanese, the text of the Japanese release (SLPS-02489 Rev 1)',
        'source': 'Bokujou Monogatari - Harvest Moon (Japan) (Rev 1)',
        'need': 'the Japanese PlayStation disc of the game (Bokujou Monogatari: Harvest Moon), serial\n'
                'SLPS-02489, second edition (Rev 1), as a .bin + .cue dump or a .zip with them (Redump name\n'
                '"Bokujou Monogatari - Harvest Moon (Japan) (Rev 1)").',
        'wrong': {'SLPS_024.89': 'a Japanese disc (SLPS-02489), but not the Rev 1 edition: this needs Rev 1'},
        'source_files': {
            'SLPS_024.89': 'eeccde9569420a224723c0e1460e6daaa94771364256bf88aa415f70bacba82f',
            'A_FILE.BIN': 'a0f3d6c60d047baf1bee252923dc80350ef4cc103b9932cc493e1c0aea116da1',
        },
        'image': 'HarvestMoon-BTN-JA',
        'files': {
            'SLUS_011.15': 'e802058c37e89b8e33f2ca38a4e07ab6c8b31109e3e3c4907b09fa313ec34788',
            'A_FILE.HDT': '0cae44d6bdb29e078a182d7cd9a780c21e35dc54f55eb94c2d9ea8deb20c82dd',
            'A_FILE.BIN': '0fd4eb38a5f7231c31d4f3f5f8a6320a7da8e11e01b4d1a0d11ffbc05eda3a5d',
        },
    },
}


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def extracted(out=os.path.join(ROOT, 'extract'), files=GAME_FILES):
    """the game files are in extract/ (or out) already, verified"""
    return all(os.path.exists(os.path.join(out, n)) and sha256_file(os.path.join(out, n)) == h
               for n, h in files.items())


def find_disc(arg, need=True):
    if arg:
        if not os.path.isfile(arg):
            sys.exit('disc image not found: ' + arg)
        return os.path.abspath(arg)
    for ext in ('*.cue', '*.bin'):
        hits = sorted(glob.glob(os.path.join(ROOT, 'disc', ext)))
        if hits:
            return hits[0]
    if not need:
        return None                 # a rebuild without the disc image, from extract/
    sys.exit('No disc image found.\n'
             'Put your own Harvest Moon: Back to Nature (USA) .cue + .bin into the "disc" folder,\n'
             'or pass it with:  python build.py --disc "path/to/Harvest Moon - Back to Nature.cue"')


def extract(disc_path):
    """copy the game files the recompiler needs out of the disc image and verify them"""
    out = os.path.join(ROOT, 'extract')
    os.makedirs(out, exist_ok=True)
    if extracted():
        return
    binpath = resolve_bin(disc_path)
    if not os.path.isfile(binpath):
        sys.exit('the .bin file named in the .cue sheet is missing: ' + binpath)
    if os.path.getsize(binpath) % 2352:
        sys.exit('%s is not a raw Mode2/2352 image (.bin from a .cue/.bin dump)' % binpath)
    disc = Disc(binpath)
    print('reading game files from', binpath)
    for name, want in GAME_FILES.items():
        e = find_file(disc, name)
        if not e:
            sys.exit('%s is not on this disc - this is not Harvest Moon: Back to Nature (USA)' % name)
        data = disc.read_extent(e['lba'], e['size'])
        if hashlib.sha256(data).hexdigest() != want:
            sys.exit('%s on this disc does not match the USA release (SLUS-01115).\n'
                     'Only the original USA version is supported; check that your dump is good.' % name)
        with open(os.path.join(out, name), 'wb') as f:
            f.write(data)


def translated_image(lang, out):
    """the translated disc image in out/disc-<lang>/ (.bin), or None when it is not there yet"""
    t = TRANSLATIONS[lang]
    img = os.path.join(out, 'disc-' + lang, t['image'] + '.bin')
    if not os.path.isfile(img):
        return None
    if 'image_sha256' in t:
        return img if sha256_file(img) == t['image_sha256'] else None
    disc = Disc(img)                    # made from your own dump: its game files are what is known
    for name, want in t['files'].items():
        e = find_file(disc, name)
        if not e or hashlib.sha256(disc.read_extent(e['lba'], e['size'])).hexdigest() != want:
            return None
    return img


def download(url, sha, what):
    """url, kept in build/translations/ and checked by its SHA-256 -> its path"""
    import urllib.request
    cache = os.path.join(ROOT, 'build', 'translations', os.path.basename(url))
    if os.path.isfile(cache) and sha256_file(cache) == sha:
        return cache
    print('downloading %s: %s' % (what, url))
    os.makedirs(os.path.dirname(cache), exist_ok=True)
    req = urllib.request.Request(url, headers={'User-Agent': 'HarvestMoonBTN-build'})
    with urllib.request.urlopen(req, timeout=120) as r:
        data = r.read()
    if hashlib.sha256(data).hexdigest() != sha:
        sys.exit('the %s download is damaged or was changed (checksum); try again later' % what)
    with open(cache, 'wb') as f:
        f.write(data)
    return cache


def find_translation_disc(lang, out):
    """the translated disc image (or the .zip it came in) somewhere in the game folder or build/translations/"""
    import transplant
    t = TRANSLATIONS[lang]
    seen, found = set(), []
    for top in (out, os.path.join(ROOT, 'build', 'translations')):
        for d, dirs, names in os.walk(top):
            if os.path.relpath(d, top).count(os.sep) >= 3:
                dirs[:] = []
            dirs[:] = [n for n in dirs if n != 'disc' and not n.startswith(('disc-', 'saves', 'languages'))]
            for n in names:
                p = os.path.join(d, n)
                if n.lower().endswith(('.zip', '.iso', '.bin')) and os.path.getsize(p) > 50 << 20 \
                        and os.path.realpath(p) not in seen:
                    seen.add(os.path.realpath(p))
                    # the .zip with the name it has on its page first, then the rest
                    found.insert(0, p) if n.replace(' ', '_').startswith(t['source'].replace(' ', '_')) \
                        else found.append(p)
    near = None
    for p in found:
        try:
            h = transplant.source_hashes(p, tuple(t['source_files']))
        except (SystemExit, Exception):
            continue
        if h == t['source_files']:
            return p
        for name, why in t.get('wrong', {}).items():   # the right game, the wrong edition of it
            if name in h and not near:
                near = '%s is %s.' % (os.path.basename(p), why)
    find_translation_disc.near = near
    return None


def make_translated_image(lang, disc_path, out):
    """download the translation's patch (kept in build/) and apply it to the disc image -> out/disc-<lang>/;
    or, for a translation that comes as a whole disc, take its text onto a copy of the disc image"""
    import zipfile, vcdiff
    t = TRANSLATIONS[lang]
    if 'source_files' in t:
        import transplant
        d = os.path.join(out, 'disc-' + lang)
        img = os.path.join(d, t['image'] + '.bin')
        try:
            if 'text_url' not in t:         # your own disc of that language: nothing to download
                raise FileNotFoundError('nothing to download')
            text = download(t['text_url'], t['text_sha256'], 'the translation\'s text')
        except OSError as e:                # offline: the translated disc, if it is in the game folder
            src = find_translation_disc(lang, out)
            if not src and 'text_url' not in t:
                near = getattr(find_translation_disc, 'near', None)
                sys.exit('%s%s needs your own disc of it: %s\nPut it (.bin + .cue, or a .zip with them) into '
                         'the game folder\n(%s) and build again.'
                         % (near + '\n' if near else '', lang, t.get('need', t['source']), out))
            if not src:
                sys.exit('Could not download the %s text (%s).\nConnect to the internet, or put %s (as it '
                         'comes, or the disc image in it)\ninto the game folder (%s) and build again.'
                         % (lang, e, t['source'], out))
            print('taking the text of', src)
            files = transplant.transplant(disc_path, src, img, font=t.get('font', False))
        else:
            print('applying the translation\'s text to a copy of', resolve_bin(disc_path))
            with open(text, 'rb') as f:
                files = transplant.patch_image(disc_path, f.read(), img)
        if files != t['files']:
            os.remove(img)
            sys.exit('the translated game files are not what they should be')
        with open(os.path.join(d, t['image'] + '.cue'), 'w') as f:
            f.write('FILE "%s.bin" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n' % t['image'])
        return img
    cache = download(t['url'], t['sha256'], 'the translation')
    with zipfile.ZipFile(cache) as z:
        patch = z.read(t['patch'])
    src = resolve_bin(disc_path)
    print('applying the translation to', src)
    with open(src, 'rb') as f:
        original = f.read()
    try:
        data = vcdiff.apply(original, patch)
    except ValueError:
        data = None
    if data is None or hashlib.sha256(data).hexdigest() != t['image_sha256']:
        sys.exit('The translation is made for one particular dump of the USA disc: a single-track .bin of\n'
                 '213,954,384 bytes (MD5 424f9fbda58e95f597e39b4bdde239b1). Yours is a different one,\n'
                 'so the patch does not fit it; build in English, or use that dump.')
    d = os.path.join(out, 'disc-' + lang)
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, t['image'] + '.bin'), 'wb') as f:
        f.write(data)
    with open(os.path.join(d, t['image'] + '.cue'), 'w') as f:
        f.write('FILE "%s.bin" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n' % t['image'])
    return os.path.join(d, t['image'] + '.bin')


def extract_translated(lang, img):
    """the translated disc's game files -> extract-<lang>/, verified"""
    files = TRANSLATIONS[lang]['files']
    out = os.path.join(ROOT, 'extract-' + lang)
    if extracted(out, files):
        return out
    os.makedirs(out, exist_ok=True)
    disc = Disc(img)
    for name, want in files.items():
        data = disc.read_extent(find_file(disc, name)['lba'], find_file(disc, name)['size'])
        if hashlib.sha256(data).hexdigest() != want:
            sys.exit('%s on the translated image is not what it should be' % name)
        with open(os.path.join(out, name), 'wb') as f:
            f.write(data)
    return out


def recompile(clean, lang=None, extract_dir=None):
    h = hashlib.sha256()
    files = TRANSLATIONS[lang]['files'] if lang else GAME_FILES
    for n in sorted(files):
        h.update(files[n].encode())
    if lang:
        h.update(lang.encode())
    for p in RECOMP_INPUTS:
        # as text: Windows line ends (a copy not checked out with git) must not change the key, which
        # goes into the co-op build id (tools/compile.py)
        h.update(open(os.path.join(ROOT, p), 'rb').read().replace(b'\r\n', b'\n'))
    key = h.hexdigest()
    stamp = os.path.join(ROOT, 'generated', '.stamp')
    if not clean and os.path.exists(stamp) and open(stamp).read() == key:
        return
    print('recompiling the game code (MIPS -> C) ...')
    os.makedirs(os.path.join(ROOT, 'generated'), exist_ok=True)
    os.makedirs(os.path.join(ROOT, 'build'), exist_ok=True)
    for old in glob.glob(os.path.join(ROOT, 'generated', '*')):
        os.remove(old)
    subprocess.check_call([sys.executable, os.path.join(ROOT, 'tools', 'recomp.py')] +
                          (['--extract', extract_dir, '--lang', lang] if lang else []))
    with open(stamp, 'w') as f:
        f.write(key)


def make_pak(disc_path):
    pak = os.path.join(ROOT, 'build', 'HarvestMoonBTN.pak')
    src = resolve_bin(disc_path)
    stamp = pak + '.src'
    key = '%s|%d|%d' % (os.path.abspath(src), os.path.getsize(src), int(os.path.getmtime(src)))
    if not (os.path.exists(pak) and os.path.exists(stamp) and open(stamp).read() == key):
        print('building the data pack from your disc image ...')
        subprocess.check_call([sys.executable, os.path.join(ROOT, 'tools', 'makepak.py'), disc_path, pak])
        with open(stamp, 'w') as f:
            f.write(key)
    return pak


def behind_main():
    """warn when this git checkout lacks commits of main on GitHub: online co-op only connects to a
    game built from the same sources, so a build of an older branch can't play with the others'"""
    git = lambda *a: subprocess.run(['git', '-C', ROOT, *a], capture_output=True, text=True, timeout=30,
                                    creationflags=native.NO_WINDOW)
    try:
        top = git('rev-parse', '--show-toplevel').stdout.strip()
        if not top or not os.path.samefile(top, ROOT):
            return                                  # not a checkout of this repository (e.g. the launcher's
                                                    # build-files sitting inside some other clone's folder)
        remotes = git('remote').stdout.split()
        remote = 'upstream' if 'upstream' in remotes else 'origin' if 'origin' in remotes else None
        if not remote or git('fetch', '--quiet', remote, 'main').returncode:
            return                                  # offline, or no main there: nothing to compare with
        missing = git('log', '--oneline', '--no-merges', 'HEAD..%s/main' % remote).stdout.splitlines()
    except (OSError, subprocess.SubprocessError):
        return                                      # no git
    if missing:
        print('\nWARNING: this checkout lacks %d commit(s) of %s/main:' % (len(missing), remote))
        for line in missing[:8]:
            print('   ', line)
        if len(missing) > 8:
            print('    ...')
        print('Online co-op only connects to a game built from the same sources: a friend who builds main\n'
              'gets another version. To have them: git merge %s/main\n' % remote)


def build_launcher():
    """(re)build dist-template/HarvestMoonBTN-Launcher.exe (-Linux on Linux) for the game folder when it is missing or older
    than what it carries (tools/build_launcher.py). Not in git: releases are built on GitHub"""
    if getattr(sys, 'frozen', False):
        return                          # the launcher's own Build page: that launcher is already there
    exe = os.path.join(ROOT, 'dist-template', 'HarvestMoonBTN-Launcher.exe' if os.name == 'nt'
                       else 'HarvestMoonBTN-Launcher-Linux')
    srcs = [os.path.join(ROOT, 'build.py')]
    for top in ('dist-template', 'runtime', 'tools'):
        for d, dirs, names in os.walk(os.path.join(ROOT, top)):
            dirs[:] = [n for n in dirs if n != '__pycache__']
            srcs += [os.path.join(d, n) for n in names if n != os.path.basename(exe)]
    if os.path.exists(exe) and os.path.getmtime(exe) >= max(map(os.path.getmtime, srcs)):
        return
    import importlib.util
    if not importlib.util.find_spec('PyInstaller'):
        print('\nNote: the game folder gets %s launcher exe (launcher.pyw, which runs with Python, is there).\n'
              'To build the exe too: pip install pyinstaller' % ('an older' if os.path.exists(exe) else 'no'))
        return
    print('building the launcher (PyInstaller) ...')
    r = subprocess.run([sys.executable, os.path.join(ROOT, 'tools', 'build_launcher.py')], capture_output=True,
                       text=True, creationflags=native.NO_WINDOW)
    if r.returncode:
        print('WARNING: the launcher exe could not be built:\n' + (r.stdout + r.stderr)[-1500:])


# --cia: what makes the installer, checked against these SHA-256
CIA_TOOLS = {
    'Windows': {
        'makerom': ('https://github.com/3DSGuy/Project_CTR/releases/download/makerom-v0.19.0/makerom-v0.19.0-win_x86_64.zip',
                    '88df4455e60556374e202d507f54ee03fac7493ec9554ab853157524b6d69db0'),
        'bannertool': ('https://github.com/carstene1ns/3ds-bannertool/releases/download/1.2.3/bannertool-1.2.3-windows.zip',
                       'd0f277bd875e2ad411844378155d27afe124780fcccbd81d9a594e886e2dd3c4')},
    'Linux': {
        'makerom': ('https://github.com/3DSGuy/Project_CTR/releases/download/makerom-v0.19.0/makerom-v0.19.0-ubuntu_x86_64.zip',
                    '287b809dec064e0ad597e3d272c49ecb7eed41693d5ee6fef9d8a8aa24c2497e'),
        'bannertool': ('https://github.com/carstene1ns/3ds-bannertool/releases/download/1.2.3/bannertool-1.2.3-linux.tar.gz',
                       '748519d200519db18e9fd00c332ac32f5411e41230258291e89953a76c1f7155')},
}


def cia_tool(name):
    """the path of makerom or bannertool, downloaded the first time"""
    if platform.system() not in CIA_TOOLS:
        sys.exit('--cia: only on Windows and Linux')
    url, sha256 = CIA_TOOLS[platform.system()][name]
    d = os.path.join(ROOT, 'deps', '%s-%s' % (name, sha256[:8]))
    if not os.path.isdir(d):
        import fetch_deps
        print('downloading', url)
        os.makedirs(os.path.dirname(d), exist_ok=True)
        archive = d + url[url.rindex('.'):]
        fetch_deps.download(url, archive)
        if fetch_deps.sha256(archive) != sha256:
            sys.exit('%s: the download is not the file expected' % name)
        fetch_deps.safe_extract(archive, d)
        os.remove(archive)
    for at, _, names in os.walk(d):
        for n in names:
            if n in (name, name + '.exe'):
                path = os.path.join(at, n)
                os.chmod(path, 0o755)
                return path
    sys.exit('%s not found in %s' % (name, d))


def make_cia(path):
    """the program build_3ds() made, as a title to install"""
    b = os.path.join(ROOT, 'build', '3ds')
    art = os.path.join(b, 'art')
    for cmd in ([cia_tool('bannertool'), 'makebanner', '-i', os.path.join(art, 'banner.png'),
                 '-a', os.path.join(art, 'banner.wav'), '-o', os.path.join(b, 'hmbtn.bnr')],
                [cia_tool('makerom'), '-f', 'cia', '-target', 't', '-exefslogo', '-o', path,
                 '-rsf', os.path.join(ROOT, '3ds', 'hmbtn.rsf'), '-elf', os.path.join(b, 'hmbtn.elf'),
                 '-icon', os.path.join(b, 'hmbtn.smdh'), '-banner', os.path.join(b, 'hmbtn.bnr')]):
        if subprocess.call(cmd):
            sys.exit('THE INSTALLER (.cia) COULD NOT BE MADE')


def ui_languages():
    """the bottom screen's languages: 3ds/lang/<code>.txt"""
    return sorted(n[:-4] for n in os.listdir(os.path.join(ROOT, '3ds', 'lang')) if n.endswith('.txt'))


def build_3ds(jobs, clean, ui):
    """compile with devkitARM, the bottom screen in ui (3ds/lang/<ui>.txt); returns the path of the .3dsx"""
    cmd = 'make -C 3ds -j%d' % (jobs or os.cpu_count() or 4)
    if clean:
        shutil.rmtree(os.path.join(ROOT, 'build', '3ds'), ignore_errors=True)
    print('bottom screen:', ui)
    if subprocess.call([sys.executable, os.path.join(ROOT, '3ds', 'lang', 'make_text.py'), ui,
                        os.path.join(ROOT, 'build', '3ds')]):
        sys.exit('3DS BUILD FAILED: 3ds/lang/%s.txt' % ui)
    if subprocess.call([sys.executable, os.path.join(ROOT, '3ds', 'make_art.py'), os.path.join(ROOT, 'extract'),
                        os.path.join(ROOT, 'build', '3ds', 'art')]):
        sys.exit('3DS BUILD FAILED')
    shell = ['sh', '-c', cmd]
    if platform.system() == 'Windows':
        bash = r'C:\devkitPro\msys2\usr\bin\bash.exe'
        if not os.path.exists(bash):
            sys.exit('devkitPro not found (%s) - install it from https://devkitpro.org' % bash)
        shell = [bash, '-lc', 'cd "$(cygpath -u "$HMBTN_ROOT")" && ' + cmd]
    if subprocess.call(shell, cwd=ROOT, env=dict(os.environ, HMBTN_ROOT=ROOT)):
        sys.exit('3DS BUILD FAILED')
    return os.path.join(ROOT, 'build', '3ds', 'hmbtn.3dsx')


def make_disc_patch(base, img, path):
    """the 2352-byte sectors of img that differ from the player's disc image (3ds/disc_patch.c): what
    the console needs besides that image, a few MB instead of a second disc"""
    numbers, sectors, at = [], [], 0
    with open(base, 'rb') as a, open(img, 'rb') as b:
        while True:
            x, y = a.read(2352 * 256), b.read(2352 * 256)
            if len(x) != len(y):
                sys.exit('the translated image is not as long as yours: %s' % base)
            if not x:
                break
            if x != y:
                for i in range(0, len(x), 2352):
                    if x[i:i + 2352] != y[i:i + 2352]:
                        numbers.append(at + i // 2352)
                        sectors.append(y[i:i + 2352])
            at += len(x) // 2352
    with open(path, 'wb') as f:
        f.write(b'HMBTNTX1' + struct.pack('<%dI' % (len(numbers) + 1), len(numbers), *numbers) + b''.join(sectors))


def copy_to_sd(sd, out_dir, names, bin_path):
    """the built files and the player's disc image to 3ds/hmbtn/ on the SD card; saves and options stay"""
    to = os.path.join(sd, '3ds', 'hmbtn')
    os.makedirs(to, exist_ok=True)
    files = [os.path.join(out_dir, n) for n in names]
    name = os.path.basename(bin_path)
    if not glob.glob(os.path.join(glob.escape(to), '*.cue')):       # (the card may have the image already)
        files.append(bin_path)
        with open(os.path.join(to, os.path.splitext(name)[0] + '.cue'), 'w', encoding='utf-8', newline='\r\n') as f:
            f.write('FILE "%s" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n' % name)
    for f in files:
        print('copying to the SD card:', os.path.basename(f))
        shutil.copyfile(f, os.path.join(to, os.path.basename(f)))


def main():
    args = sys.argv[1:]
    if '-h' in args or '--help' in args:
        print(__doc__)
        return
    opt = lambda n: n in args
    disc_arg = args[args.index('--disc') + 1] if '--disc' in args else None
    jobs = int(args[args.index('--jobs') + 1]) if '--jobs' in args else None
    linux = opt('--linux') or platform.system() != 'Windows'

    lang = args[args.index('--lang') + 1] if '--lang' in args else 'en'
    if lang != 'en' and lang not in TRANSLATIONS:
        sys.exit('--lang: en%s' % ''.join(', ' + k for k in TRANSLATIONS))
    lang = None if lang == 'en' else lang
    system, arch = 'Linux' if linux else 'Windows', 'x64'
    if platform.system() == 'Darwin':
        system, arch = 'macOS', 'arm64' if platform.machine() == 'arm64' else 'x64'
    name = 'HarvestMoonBTN-%s-%s%s' % (system, arch, '-debug' if opt('--debug') else '')
    into = args[args.index('--into') + 1] if '--into' in args else None
    sd = args[args.index('--sd') + 1] if '--sd' in args else None
    if sd and not (opt('--3ds') and os.path.isdir(sd)):
        sys.exit('--sd: needs --3ds, and the SD card\'s folder: ' + sd)
    if opt('--cia') and not opt('--3ds'):
        sys.exit('--cia: needs --3ds')
    if opt('--3ds'):
        name = '3ds'
        if lang == 'ja':
            sys.exit('--3ds: not in Japanese yet')
    ui = args[args.index('--ui') + 1] if '--ui' in args else lang if lang in ui_languages() else 'en'
    if ui not in ui_languages():
        sys.exit('--ui: %s (add 3ds/lang/%s.txt for another)' % (', '.join(ui_languages()), ui))
    out_dir = os.path.abspath(into) if into else os.path.join(ROOT, 'dist', name)   # where package() puts it

    behind_main()
    img = translated_image(lang, out_dir) if lang else None
    disc_path = find_disc(disc_arg, need=opt('--pak') or not extracted() or bool((lang or sd) and opt('--3ds')) or bool(lang and not img))
    print('disc image:', disc_path or 'none (the game files from it are in extract/)')
    extract(disc_path)
    extract_dir = None
    if lang:
        print('game text:', TRANSLATIONS[lang]['name'])
        img = img or make_translated_image(lang, disc_path, out_dir)
        extract_dir = extract_translated(lang, img)
    recompile(opt('--clean'), lang, extract_dir)
    if opt('--3ds'):
        os.makedirs(out_dir, exist_ok=True)
        shutil.copy2(build_3ds(jobs, opt('--clean'), ui), os.path.join(out_dir, 'hmbtn.3dsx'))
        also, names = '', ['hmbtn.3dsx']
        if lang:
            make_disc_patch(resolve_bin(disc_path), img, os.path.join(out_dir, 'texto-%s.dat' % lang))
            also = ' and texto-%s.dat' % lang
            names.append('texto-%s.dat' % lang)
        if opt('--cia'):
            make_cia(os.path.join(out_dir, 'hmbtn.cia'))
        if sd:
            copy_to_sd(sd, out_dir, names, resolve_bin(disc_path))
            if opt('--cia'):
                os.makedirs(os.path.join(sd, 'cias'), exist_ok=True)
                shutil.copyfile(os.path.join(out_dir, 'hmbtn.cia'), os.path.join(sd, 'cias', 'hmbtn.cia'))
            print('\nDone: the SD card is ready (%s)' % os.path.join(sd, '3ds', 'hmbtn'))
            return
        print('\nDone: %s\nCopy hmbtn.3dsx%s to /3ds/hmbtn/ on the SD card, together with your own .cue and .bin.' % (out_dir, also))
        if opt('--cia'):
            print('To have the game on the HOME menu, install hmbtn.cia with FBI; it reads the same folder, where the\n'
                  'disc%s must stay.' % also)
        return
    exe = native.build(release=not opt('--debug'), linux_cross=opt('--linux'), clean=opt('--clean'), jobs=jobs)
    pak = make_pak(img[:-4] + '.cue' if lang else disc_path) if opt('--pak') else None
    if not opt('--linux') and platform.system() != 'Darwin':   # (PyInstaller builds for the system it runs on)
        build_launcher()

    files = [(exe, os.path.basename(exe))]
    if exe.endswith('.exe'):
        files.append((os.path.join(os.path.dirname(exe), 'SDL2.dll'), 'SDL2.dll'))
    # remember the disc image location in hmbtn.ini, unless the build is for another machine (a translated
    # game reads its own image in disc-<lang>/ first)
    out = package(name, files, pak=pak, disc_path=None if opt('--linux') else disc_path, make_zip=opt('--zip'),
                  into=into)
    keep_language(out, exe, lang or 'en')
    print('\nDone. Play:  %s' % os.path.join(out, os.path.basename(exe)))


def source_key():
    """what the game is built from besides the disc: a game of each language made from these is the same version"""
    h = hashlib.sha256()
    paths = [os.path.join(ROOT, 'build.py')]
    for top in ('runtime', 'tools'):
        for d, dirs, names in os.walk(os.path.join(ROOT, top)):
            dirs[:] = sorted(n for n in dirs if n not in ('__pycache__', 'tests'))
            paths += [os.path.join(d, n) for n in sorted(names) if n.endswith(('.c', '.h', '.py', '.json', '.rc'))]
    for p in paths:
        h.update(os.path.relpath(p, ROOT).replace('\\', '/').encode())
        h.update(open(p, 'rb').read().replace(b'\r\n', b'\n'))
    return h.hexdigest()


def keep_language(out, exe, lang):
    """a copy of the game of each language in out/languages/, so the launcher switches between them at once;
    those built from other sources are removed (they would be another version)"""
    d = os.path.join(out, 'languages')
    os.makedirs(d, exist_ok=True)
    key = source_key()
    for n in ['en'] + sorted(TRANSLATIONS):
        stamp = os.path.join(d, n + '.key')
        if n != lang and os.path.exists(stamp) and open(stamp).read().strip() != key:
            for old in glob.glob(os.path.join(d, 'HarvestMoonBTN-%s*' % n)) + [stamp]:
                os.remove(old)
    name, ext = os.path.splitext(os.path.basename(exe))
    shutil.copy2(exe, os.path.join(d, '%s-%s%s' % (name, lang, ext)))
    with open(os.path.join(d, lang + '.key'), 'w') as f:
        f.write(key + '\n')


if __name__ == '__main__':
    main()
