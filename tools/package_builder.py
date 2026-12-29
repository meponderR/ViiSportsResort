#!/usr/bin/env python3
"""Makes a release of the desktop builder: one archive that builds and starts the game without a clone of this
repository, Visual Studio, Python or the .NET SDK. Nothing is uploaded.

    python tools/package_builder.py

It makes the archive for the system it runs on, in build/release: ViiSportsBuilder-<version>-win-x64.zip,
-linux-x64.tar.gz and so on. In it:

    ViiSportsBuilder   the builder and launcher
    kit/               this repository's sources, with the translator, Dawn and the Quest app already built, the last
                       one without the game (tools/quest_kit.py)

The version comes from src/builder/Cargo.toml; the game, the Quest app and the translator must have the same one. Needs Rust, the .NET SDK, git and a build of Dawn for the
game that this system makes: tools/dawn-vulkan on Windows (tools/build_dawn_vulkan.ps1) and tools/dawn-linux-<arch> on
Linux (tools/build_dawn_linux.sh). macOS makes the Windows game: `--dawn-from <the Windows release zip>`. The Quest
part comes from tools/quest-kit, or with `--quest-kit-from` from a release for another system. Otherwise only files
git would track go in, so nothing ignored (disc images, translated code, fonts, tools) can end up in the archive.
"""
import argparse
import hashlib
import json
import os
import platform
import re
import shutil
import subprocess
import sys
import tarfile
import zipfile
from pathlib import Path, PurePosixPath

import quest_kit

ROOT = Path(__file__).resolve().parent.parent
RELEASE = ROOT / "build" / "release"
SOURCES = ["LICENSE", "THIRD-PARTY-NOTICES.md", "projects", "tools", "src/aurora-main", "src/builder", "src/runtime", "src/translator",
           ":!src/translator/tests"]
GAME_DATA = {".rvz", ".iso", ".wbfs", ".wad", ".dol", ".elf", ".arc", ".carc", ".brres", ".szs"}
DAWN_PARTS = ["abseil-cpp", "spirv-tools/src", "spirv-headers/src", "vulkan-headers/src", "vulkan-utility-libraries/src"]
WINDOWS = sys.platform == "win32"
LINUX = sys.platform == "linux"
# As in src/builder/core/src/native.rs.
DAWN = f"tools/dawn-linux-{platform.machine()}" if LINUX else "tools/dawn-vulkan"


def run(*command, env=None, cwd=ROOT):
    # Resolves .cmd files and the like on Windows.
    program = shutil.which(command[0]) or sys.exit(f"{command[0]} was not found")
    subprocess.run([program, *map(str, command[1:])], cwd=cwd, env=env, check=True)


def target():
    """This system as .NET names it."""
    system = {"win32": "win", "linux": "linux", "darwin": "osx"}.get(sys.platform) or sys.exit("Unsupported system")
    machine = {"amd64": "x64", "x86_64": "x64", "arm64": "arm64", "aarch64": "arm64"}[platform.machine().lower()]
    return f"{system}-{machine}"


def project_version():
    places = {
        "src/builder/Cargo.toml": r'^version = "([^"]+)"',
        "src/runtime/CMakeLists.txt": r'^set\(MKW_SETUP_VERSION "([^"]+)"\)',
        "src/android/app/build.gradle.kts": r'versionName = "([^"]+)"',
        "src/translator/src/Translator.Cli/Translator.Cli.csproj": r"<VersionPrefix>([^<]+)<",
    }
    found = {name: re.search(pattern, (ROOT / name).read_text("utf-8"), re.M)[1] for name, pattern in places.items()}
    if len(set(found.values())) != 1:
        sys.exit(f"Different versions: {found}")
    return found["src/builder/Cargo.toml"]


def copy_sources(kit):
    listed = subprocess.run(["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard", "--", *SOURCES],
                            cwd=ROOT, check=True, capture_output=True).stdout.decode()
    for name in filter(None, listed.split("\0")):
        if (ROOT / name).is_file():  # not one that is deleted but not committed
            (kit / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy(ROOT / name, kit / name)


def copy_dawn(out):
    source = ROOT / DAWN
    if LINUX:
        # Built without this computer's paths, and with the licences.
        if not (source / "aurora-dawn.json").is_file() or not (source / "licenses").is_dir():
            sys.exit("Build Dawn first (tools/build_dawn_linux.sh)")
        shutil.copytree(source, out)
        return
    if not (source / "aurora-dawn.json").is_file():
        sys.exit("Build Dawn first (tools/build_dawn_vulkan.ps1), or pass --dawn-from with the Windows release zip")
    shutil.copytree(source, out)
    # The DLL holds the full paths of its source files. Overwrite this folder's path with as many other characters.
    dll = out / "bin" / "webgpu_dawn.dll"
    data = dll.read_bytes()
    for path in {str(ROOT), ROOT.as_posix()}:
        data = re.sub(re.escape(path.encode()), b"ViiSports".ljust(len(path), b"_")[:len(path)], data, flags=re.IGNORECASE)
    dll.write_bytes(data)
    manifest = json.loads((out / "aurora-dawn.json").read_text("utf-8-sig"))
    manifest["DllSha256"] = hashlib.sha256(data).hexdigest()
    (out / "aurora-dawn.json").write_text(json.dumps(manifest, indent=2) + "\n", "utf-8")
    # Dawn and what is linked into it require their licences to go along.
    sources = ROOT / "build" / "dawn-vulkan-work" / f"dawn-{manifest['SourceRevision']}"
    (out / "licenses").mkdir()
    for name, folder in [("dawn", sources)] + [(p.split("/")[0], sources / "third_party" / p) for p in DAWN_PARTS]:
        found = sorted(folder.glob("LICENSE*")) or sys.exit(f"No licence found for {name} in Dawn's sources")
        shutil.copy(found[0], out / "licenses" / f"{name}.txt")


def unpack_from_release(archive, folder, out):
    inside = PurePosixPath("ViiSportsBuilder/kit") / folder
    with zipfile.ZipFile(archive) as release:
        for entry in release.infolist():
            name = PurePosixPath(entry.filename)
            if entry.is_dir() or not name.is_relative_to(inside) or ".." in name.parts:
                continue
            file = out / name.relative_to(inside)
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_bytes(release.read(entry))


def dawn_from_release(archive, out):
    unpack_from_release(archive, "tools/dawn-vulkan", out)
    manifest = out / "aurora-dawn.json"
    if not manifest.is_file() or not (out / "licenses").is_dir():
        sys.exit(f"{archive} is not a Windows release of the builder")
    if json.loads(manifest.read_text("utf-8-sig"))["DllSha256"] != hashlib.sha256((out / "bin/webgpu_dawn.dll").read_bytes()).hexdigest():
        sys.exit(f"The Dawn in {archive} is damaged")


def copy_quest_kit(archive, out):
    if archive:
        unpack_from_release(archive, "tools/quest-kit", out)
    elif quest_kit.KIT.is_dir():
        shutil.copytree(quest_kit.KIT, out)
    if not (out / "kit.json").is_file():
        sys.exit("Make the Quest kit first (tools/quest_kit.py), or pass --quest-kit-from with a Windows release zip")
    # The game compiled on the user's computer must fit what is already compiled in the kit.
    if json.loads((out / "kit.json").read_text("utf-8"))["sources"] != quest_kit.sources_hash():
        sys.exit("The Quest kit was made from other sources. Run tools/quest_kit.py again.")
    if WINDOWS:
        quest_kit.check(out)


def build_translator(kit, work, version, rid):
    # Published from the copied sources: they have no bin or obj folders, and the real paths are mapped away.
    run("dotnet", "publish", kit / "src/translator/src/Translator.Cli/Translator.Cli.csproj", "-c", "Release", "-r", rid,
        "--self-contained", "--artifacts-path", work / "artifacts", "-o", work / "translator", "-v", "q", "--nologo",
        f"-p:Version={version}", "-p:PublishSingleFile=true", "-p:EnableCompressionInSingleFile=true",
        "-p:IncludeNativeLibrariesForSelfExtract=true", "-p:DebugType=none", f"-p:PathMap={kit}=/ViiSports",
        "-p:SatelliteResourceLanguages=en")
    name = "Translator.Cli" + (".exe" if WINDOWS else "")
    out = kit / "src/translator/src/Translator.Cli/bin/Release/net8.0"
    out.mkdir(parents=True, exist_ok=True)
    shutil.copy(work / "translator" / name, out / name)


def build_builder(app):
    cargo_home = Path(os.environ.get("CARGO_HOME") or Path.home() / ".cargo")
    rust = subprocess.run(["rustc", "--print", "sysroot"], check=True, capture_output=True, text=True, cwd=ROOT / "src/builder").stdout.strip()
    remap = [f"--remap-path-prefix={ROOT}=/ViiSports", f"--remap-path-prefix={cargo_home}=/cargo", f"--remap-path-prefix={rust}=/rust"]
    # The variable replaces the flags of .cargo/config.toml, so the static C runtime is asked for again.
    if WINDOWS:
        remap += ["-C", "target-feature=+crt-static"]
    env = {**os.environ, "CARGO_ENCODED_RUSTFLAGS": "\x1f".join(remap)}
    # A folder of its own: other flags would rebuild everything in the normal one each time.
    out = ROOT / "build" / "release-cargo"
    run("cargo", "build", "--release", "--locked", "-p", "viisports-builder", "--target-dir", out, env=env, cwd=ROOT / "src/builder")
    name = "ViiSportsBuilder" + (".exe" if WINDOWS else "")
    shutil.copy(out / "release" / name, app / name)


def crate_licences(app):
    """The licence texts of the Rust libraries that are linked in."""
    meta = json.loads(subprocess.run(["cargo", "metadata", "--format-version", "1", "--locked", "--filter-platform", host_triple()],
                                     cwd=ROOT / "src/builder", check=True, capture_output=True).stdout)
    texts = {}
    for package in sorted(meta["packages"], key=lambda p: (p["name"], p["version"])):
        if package["source"] is None:
            continue
        name = f"{package['name']} {package['version']} ({package['license'] or 'see its licence file'})"
        folder = Path(package["manifest_path"]).parent
        for file in sorted(f for f in folder.iterdir() if f.is_file() and re.match(r"(?i)(licen[cs]e|copying|notice|copyright)", f.name)):
            texts.setdefault(file.read_text("utf-8", "replace").strip().replace("\r\n", "\n"), []).append(name)
        if not any(name in names for names in texts.values()):
            texts.setdefault("(No licence file in the package; the licence is the one named.)", []).append(name)
    parts = ["\n".join(dict.fromkeys(names)) + "\n\n" + text for text, names in texts.items()]
    (app / "THIRD-PARTY.txt").write_text(("\n\n" + "=" * 100 + "\n\n").join(parts) + "\n", "utf-8")


def host_triple():
    version = subprocess.run(["rustc", "-vV"], check=True, capture_output=True, text=True).stdout
    return re.search(r"^host: (.+)$", version, re.M)[1]


def readme(version, dev=None):
    name = "ViiSportsBuilder.exe" if WINDOWS else "ViiSportsBuilder"
    needs = """  - 64-bit Windows 10 or 11, a Vulkan graphics card, about 10 GB of free space and an internet connection
  - the Visual C++ runtime: https://aka.ms/vs/17/release/vc_redist.x64.exe""" if WINDOWS else """  - about 10 GB of free space and an internet connection
  - Ubuntu 24.04 or a system as new (glibc 2.39), and a Vulkan graphics card
  - WebKitGTK 4.1 (libwebkit2gtk-4.1) and OpenSSL 3
  - g++ and some development packages: the Build page names the ones that are missing""" if LINUX else """  - about 10 GB of free space and an internet connection
  - Wine to play: this makes the Windows version of the game"""
    title = f"{version}, dev build of commit {dev}. Not a release: it may not work." if dev else f"{version} (public beta)"
    return f"""ViiSports Builder {title}

This project is written entirely by AI: the code and documentation were written by AI and no human has reviewed the
code. Back up anything you care about.

Builds ViiSports Resort, an unofficial VR port of Wii Sports Resort, from your own disc, and starts it. Nothing of
the game is included. You need:

  - a disc image of Wii Sports Resort, PAL RZTP01, Rev 0 (.rvz, .iso or .wbfs)
  - your Wii's system fonts, font_western.bin and font_japanese.bin
{needs}

1. Unpack this folder anywhere you can write to.
2. Start {name}, choose your disc image, add the fonts and press Build. The first step downloads
   the compiler and other build tools (about 250 MB) and checks them.
3. Press Play on the Play page.

For a Quest without a computer: choose Quest at the top of the Build page. This also downloads a part of Google's
Android NDK and adb (about 20 MB), which are under the Android SDK licence:
https://developer.android.com/studio/terms. Turn on developer mode for the headset, connect it with USB and allow
USB debugging in it. The app is signed with a key in the .android folder of your user folder. Keep that key: without
it a newer version cannot replace the app, and removing the app removes its saves.

The game is in the ViiSportsResort folder and needs nothing else here: move it wherever you like. Do not share it or
ViiSportsQuest.apk. They contain Nintendo's game. The kit/build and kit/tools/portable-tools folders are only needed to build again.

Licence: GPL-3.0 (LICENSE.txt). The sources are in the kit folder. Parts keep their own licences:
kit/THIRD-PARTY-NOTICES.md, THIRD-PARTY.txt, kit/src/runtime/third_party, kit/src/aurora-main/LICENSE, kit/{DAWN}/licenses,
kit/tools/quest-kit/licenses. .NET and YamlDotNet, in
the translator, are under the MIT licence.

Help, controls and known problems: https://meponderr.github.io/ViiSportsResort/
Report a problem: https://github.com/meponderR/ViiSportsResort/issues

Not affiliated with or endorsed by Nintendo.
"""


def check(app, work):
    """Refuses game data and this computer's paths. The published translator is compressed, so its parts are read too."""
    files = [f for f in app.rglob("*") if f.is_file()]
    bad = [f for f in files if f.suffix.lower() in GAME_DATA or re.fullmatch(r"font_.*\.bin", f.name)]
    if bad:
        sys.exit(f"Game data in the release: {bad}")
    files += [f for f in (work / "artifacts" / "obj").rglob("Translator*.dll")]
    places = {p.lower() for path in (ROOT, Path.home()) for p in (str(path), path.as_posix())}
    needles = [n for p in places for n in (p.encode(), p.encode("utf-16-le"))]
    for file in files:
        data = file.read_bytes().lower()
        if any(n in data for n in needles):
            sys.exit(f"A path of this computer is in {file}")


def pack(app, name):
    if WINDOWS:
        archive = RELEASE / f"{name}.zip"
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as out:
            for file in sorted(f for f in app.rglob("*") if f.is_file()):
                out.write(file, Path(app.name) / file.relative_to(app))
    else:
        def anonymous(info):
            info.uid = info.gid = 0
            info.uname = info.gname = ""
            return info
        archive = RELEASE / f"{name}.tar.gz"
        with tarfile.open(archive, "w:gz") as out:
            out.add(app, app.name, filter=anonymous)
    return archive


def main():
    parser = argparse.ArgumentParser(description="Makes a release of the desktop builder for this system.")
    parser.add_argument("--dawn-from", type=Path, metavar="ZIP", help="take Dawn from a Windows release of the builder")
    parser.add_argument("--quest-kit-from", type=Path, metavar="ZIP", help="take the Quest part from a Windows release of the builder")
    parser.add_argument("--dev", metavar="COMMIT", help="mark it as a dev build of this commit, in the file name and README.txt")
    options = parser.parse_args()
    if options.dawn_from and LINUX:
        parser.error("--dawn-from has the Windows Dawn; the Linux game needs tools/build_dawn_linux.sh")
    if options.dev and not re.fullmatch(r"[0-9a-f]{7,40}", options.dev):
        parser.error("--dev needs a commit hash")
    version = project_version()
    rid = target()
    app, work = RELEASE / "ViiSportsBuilder", RELEASE / "work"
    for old in (app, work):
        if old.exists():
            shutil.rmtree(old)
    kit = app / "kit"
    kit.mkdir(parents=True)

    print("== sources", flush=True)
    copy_sources(kit)
    (kit / "builder-kit.txt").write_text(version + "\n")
    print("== Dawn", flush=True)
    dawn = kit / DAWN
    dawn_from_release(options.dawn_from, dawn) if options.dawn_from else copy_dawn(dawn)
    print("== Quest", flush=True)
    copy_quest_kit(options.quest_kit_from, kit / "tools/quest-kit")
    print("== translator", flush=True)
    build_translator(kit, work, version, rid)
    print("== builder", flush=True)
    build_builder(app)
    crate_licences(app)
    shutil.copy(ROOT / "LICENSE", app / "LICENSE.txt")
    (app / "README.txt").write_text(readme(version, options.dev), "utf-8")
    print("== check", flush=True)
    check(app, work)
    print("== archive", flush=True)
    label = f"{version}-dev.{options.dev}" if options.dev else version
    archive = pack(app, f"ViiSportsBuilder-{label}-{rid}")
    shutil.rmtree(work)
    print(f"{archive} ({archive.stat().st_size / 1e6:.0f} MB)")
    print("SHA-256", hashlib.sha256(archive.read_bytes()).hexdigest())


if __name__ == "__main__":
    main()
