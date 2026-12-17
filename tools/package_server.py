"""Build the standalone Windows relay archive from an explicit file list."""

import argparse
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile

ROOT = Path(__file__).resolve().parents[1]
SERVER_FILES = ("app.py", "ota.py", "run.py", "requirements.txt", "DEPLOY.md")
WEB_FILES = ("index.html", "app.css", "theme.css", "app.js", "landscapes.js", "studio.js")


def package(output):
    files = {name: ROOT / "server" / name for name in SERVER_FILES}
    files.update({f"web/{name}": ROOT / "main" / "web" / name for name in WEB_FILES})
    files.update({name: ROOT / name for name in ("LICENSE", "NOTICE.md")})
    payloads = {name: path.read_bytes() for name, path in files.items()}
    output.parent.mkdir(parents=True, exist_ok=True)
    with ZipFile(output, "x", ZIP_DEFLATED, compresslevel=9) as archive:
        for name, data in payloads.items():
            archive.writestr(name, data)
    print(f"Packaged {len(files)} files in {output}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="New .zip file")
    package(parser.parse_args().output)
