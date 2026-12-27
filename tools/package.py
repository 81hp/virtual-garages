"""Builds dist/<name>-<version>.zip: only what a player drops into the game folder.

Usage (from the repo root, after a Release build):
    python tools/package.py
"""
import pathlib
import zipfile

NAME = "virtual-garages"
VERSION = "1.0.0"
ROOT = pathlib.Path(__file__).resolve().parent.parent
FILES = [  # (file in the repo, path in the ZIP)
    ("build/Release/virtual-garages.asi", "bin/plugins/virtual-garages.asi"),
    ("package/virtual-garages.ini", "bin/plugins/virtual-garages.ini"),
    ("app/garages/app.json", "bin/scripts/phone_kit/apps/garages/app.json"),
    ("app/garages/icon.png", "bin/scripts/phone_kit/apps/garages/icon.png"),
    ("app/garages/index.html", "bin/scripts/phone_kit/apps/garages/index.html"),
    ("README.md", "README.md"),
    ("LICENSE", "LICENSE.txt"),
    ("THIRD-PARTY-NOTICES.txt", "THIRD-PARTY-NOTICES.txt"),
]
STAMP = (2026, 1, 1, 0, 0, 0)  # fixed, so the same files give the same ZIP


def main() -> None:
    out = ROOT / "dist" / f"{NAME}-{VERSION}.zip"
    out.parent.mkdir(exist_ok=True)
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        for src, dst in FILES:
            data = (ROOT / src).read_bytes()
            info = zipfile.ZipInfo(dst, STAMP)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            z.writestr(info, data)
    print(out)


if __name__ == "__main__":
    main()
