"""Put the Windows download together: the app, its manual, the pages people need offline, the examples and the licences.

    python tools/package_release.py <circuit-playground.exe> [--output dist]

Writes circuit-playground-windows-vX.Y.Z.zip and the same file as circuit-playground-windows.zip. The version is the one the
app reports. The updater in the app asks for the first name, and the link in the README for the second. CI calls this on a
version tag. A page that is not in the ZIP is linked on GitHub, at the tag.
"""
import argparse
import posixpath
import re
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
REPO = "https://github.com/jfalvarez1/circuit_toy"
FOLDER = "circuit-playground"
FILES = ["README.md", "guide.html", "LICENSE",
         "docs/EDITOR_AND_SCOPE.md", "docs/DEVICE_MODELS.md", "docs/NETLISTS.md", "docs/CIRCUITS.md",
         "docs/EE_DIRECT.md", "docs/EE_LABS.md", "docs/EE_EXAMPLES.md"]
FOLDERS = ["examples/ee-review", "examples/hard-cases"]
LINK = re.compile(r'(\]\(|src="|href=")([^)"#\s]+)')


def sdl_licence():
    found = sorted(ROOT.glob("subprojects/SDL2-*/LICENSE.txt"))
    if not found:
        raise SystemExit("no licence of SDL2 found: the app has SDL2 linked in and has to carry it")
    return found[-1]


def contents(exe):
    """{name in the ZIP: file}"""
    out = {"circuit-playground.exe": exe, "SDL2-LICENSE.txt": sdl_licence()}
    out.update({name: ROOT / name for name in FILES})
    for folder in FOLDERS:
        out.update({p.relative_to(ROOT).as_posix(): p for p in sorted((ROOT / folder).rglob("*")) if p.is_file()})
    return out


def relink(name, text, inside, tag):
    """Point what a page links to and the ZIP does not have at GitHub. A link to nothing at all is an error."""
    def one(m):
        target = m[2]
        if re.match(r"[a-z]+:", target):
            return m[0]
        path = posixpath.normpath(posixpath.join(posixpath.dirname(name), target))
        if path in inside:
            return m[0]
        if not (ROOT / path).exists():
            raise SystemExit(f"{name} links to {target}, which does not exist")
        kind = "raw" if m[1] == 'src="' or path.endswith((".png", ".gif", ".svg")) else "tree" if (ROOT / path).is_dir() else "blob"
        return f"{m[1]}{REPO}/{kind}/{tag}/{path}"
    return LINK.sub(one, text)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("exe", type=Path)
    ap.add_argument("--output", type=Path, default=ROOT / "dist")
    args = ap.parse_args()
    version = re.search(r'APP_VERSION "([^"]+)"', (ROOT / "include/version.h").read_text(encoding="utf-8"))[1]
    says = subprocess.run([str(args.exe.resolve()), "--version"], capture_output=True, text=True, timeout=60).stdout.strip()
    if says != version:
        raise SystemExit(f"include/version.h has {version} and the app says {says or 'nothing'}: build it again")
    if b"SDL2-8.dll" in args.exe.read_bytes():
        raise SystemExit("this app needs SDL2-8.dll beside it: package one built with -Ddefault_library=static")
    tag, inside = "v" + version, contents(args.exe)
    missing = [str(p) for p in inside.values() if not p.is_file()]
    if missing:
        raise SystemExit("missing: " + ", ".join(missing))
    args.output.mkdir(parents=True, exist_ok=True)
    target = args.output / f"circuit-playground-windows-{tag}.zip"
    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for name, path in inside.items():
            if name.endswith(".md"):
                z.writestr(zipfile.ZipInfo.from_file(path, f"{FOLDER}/{name}"), relink(name, path.read_text(encoding="utf-8"), inside, tag),
                           zipfile.ZIP_DEFLATED, 9)
            else:
                z.write(path, f"{FOLDER}/{name}")
    with zipfile.ZipFile(target) as z:
        bad = z.testzip()
        if bad or {n for n in z.namelist()} != {f"{FOLDER}/{n}" for n in inside}:
            raise SystemExit(f"the ZIP does not read back: {bad}")
    shutil.copyfile(target, args.output / "circuit-playground-windows.zip")
    print(f"{target}: {len(inside)} files, {target.stat().st_size:,} bytes")


if __name__ == "__main__":
    sys.exit(main())
