#!/usr/bin/env python3
"""Makes the Windows setup zip: DXX-Reality-<version>-Setup.zip.

    make_setup_zip.py --apk app.apk --version 1.0 --version-name 1.0.0 \
        --version-code 512345 [--licenses dir] --out dir

In --out: the zip, the same files unpacked (DXX-Reality-<version>-Setup/, for
the setup tests) and SHA256SUMS.txt (the zip's and the app's fingerprints,
for the release page). Inside the zip, with no top folder (Windows' Extract
All makes one, named after the zip):

    Setup.cmd
    Save logs for a bug report.cmd
    Copy screenshots from the headset.cmd
    README.txt                    (with the fingerprints of the files below)
    files/setup.ps1
    files/app.txt                 (the app's ID, version and file name)
    files/DXX-Reality-<version>.apk
    licenses/                     (the same licence texts as in the app)

Text files get Windows line endings; setup.ps1 must be plain ASCII.
"""

import argparse
import hashlib
import os
import shutil
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
PACKAGE = "io.github.spreadfirestudio.dxxreality"


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest().upper()


def crlf(text):
    return text.replace("\r\n", "\n").replace("\n", "\r\n")


def write_text(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(crlf(text).encode("ascii"))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--apk", required=True)
    ap.add_argument("--version", required=True)          # 1.0
    ap.add_argument("--version-name", required=True)     # 1.0.0
    ap.add_argument("--version-code", required=True)
    ap.add_argument("--licenses")
    ap.add_argument("--out", required=True)
    a = ap.parse_args()

    name = f"DXX-Reality-{a.version}-Setup"
    stage = os.path.join(a.out, name)
    if os.path.exists(stage):
        shutil.rmtree(stage)
    os.makedirs(os.path.join(stage, "files"))

    apk_name = f"DXX-Reality-{a.version}.apk"
    shutil.copyfile(a.apk, os.path.join(stage, "files", apk_name))

    setup = open(os.path.join(HERE, "files", "setup.ps1"), encoding="utf-8").read()
    try:
        setup.encode("ascii")
    except UnicodeEncodeError as e:
        sys.exit(f"setup.ps1 must be plain ASCII: {e}")
    write_text(os.path.join(stage, "files", "setup.ps1"), setup)
    write_text(os.path.join(stage, "files", "app.txt"),
               f"package={PACKAGE}\nversion={a.version_name}\nversionCode={a.version_code}\napk={apk_name}\n")
    for launcher in ("Setup.cmd", "Save logs for a bug report.cmd", "Copy screenshots from the headset.cmd"):
        write_text(os.path.join(stage, launcher), open(os.path.join(HERE, launcher), encoding="ascii").read())

    if a.licenses and os.path.isdir(a.licenses):
        shutil.copytree(a.licenses, os.path.join(stage, "licenses"))

    # The fingerprints of what runs or installs, for README.txt.
    listed = ["Setup.cmd", "Save logs for a bug report.cmd", "Copy screenshots from the headset.cmd", "files/setup.ps1", f"files/{apk_name}"]
    width = max(len(p) for p in listed)
    lines = ["SHA-256 fingerprints of the files in this release:"]
    for p in listed:
        lines.append(f"  {p.replace('/', chr(92)):<{width}}  {sha256(os.path.join(stage, p))}")
    readme = open(os.path.join(HERE, "README.txt"), encoding="ascii").read()
    readme = (readme.replace("@VERSION@", a.version)
                    .replace("@APK@", apk_name)
                    .replace("@FINGERPRINTS@", "\n".join(lines)))
    title = f"DXX-Reality {a.version} setup for Windows"
    readme = readme.replace(readme.splitlines()[0], title, 1)
    readme = readme.replace(readme.splitlines()[1], "=" * len(title), 1)
    write_text(os.path.join(stage, "README.txt"), readme)

    zip_path = os.path.join(a.out, name + ".zip")
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for root, dirs, files in os.walk(stage):
            dirs.sort()
            for f in sorted(files):
                full = os.path.join(root, f)
                rel = os.path.relpath(full, stage).replace(os.sep, "/")
                z.write(full, rel)

    with open(os.path.join(a.out, "SHA256SUMS.txt"), "w", newline="\n") as f:
        f.write(f"{sha256(zip_path)}  {name}.zip\n")
        f.write(f"{sha256(os.path.join(stage, 'files', apk_name))}  {apk_name}\n")
    print(open(os.path.join(a.out, "SHA256SUMS.txt")).read())
    print(f"{zip_path}: {os.path.getsize(zip_path)} bytes")


if __name__ == "__main__":
    main()
