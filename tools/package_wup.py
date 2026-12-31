#!/usr/bin/env python3
"""Pack HL2U, or portal:U, as an installable Wii U title (a "WUP" package).

    python3 tools/package_wup.py [--game portal] [--version v1.1] [--rpx FILE] [--if-key]

Output:
    dist/HL2U-<version>-wup/install/HL2U/   title.tmd, title.tik, *.app, *.h3
    dist/HL2U-<version>-wup.zip             the same, to extract to the SD root
    (portalU-<version>-wup and install/portalU with --game portal)

A package is not one file: WUP Installer GX2 installs the folder.

Needs Java, and the Wii U common key. The key is Nintendo's, so it is not in
this repository and must not be added to it. Give it as 32 hex digits in the
WIIU_COMMON_KEY environment variable or in wiiu_common_key.txt at the root of
the repository (gitignored). With --if-key, a missing key skips the package
instead of failing.

The packing is done by NUSPacker (github.com/Maschell/nuspacker, GPL-3.0),
downloaded once to build_tools/nuspacker and checked against a fixed hash.
"""
import argparse
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import urllib.request
import zipfile
import zlib
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
KEY_FILE = REPO / "wiiu_common_key.txt"
# Published by many tools to recognise the right key; not the key itself.
KEY_SHA1 = "6a0b87fc98b306ae3366f0e0a88d0b06a2813313"
JAR = REPO / "build_tools" / "nuspacker" / "NUSPacker.jar"
JAR_URL = ("https://raw.githubusercontent.com/Maschell/nuspacker/"
           "91ae790dfcc5636fad2b0e1a2330c4f16cbd3228/NUSPacker.jar")
JAR_SHA256 = "58f9fb745d5ff5df96d79a665393fe4c35fedfddc4bc82828c857059aa052553"


# assets/wup holds Half-Life 2's title; the other game's differs in these. A
# title ID of its own keeps one from replacing the other on the console.
GAMES = {
    "hl2": dict(name="HL2U", rpx="hl2u.rpx", build="build_hw", art="assets/meta",
                title_id="0005000010484C00", product="WUP-N-HL2U",
                longname="Half-Life 2 (HL2U)", shortname="HL2U",
                game="Half-Life 2", port="HL2U", sd="wiiu/hl2u",
                folders='"hl2" and "platform"', steam="Half-Life 2"),
    "portal": dict(name="portalU", rpx="portalu.rpx", build="build_portal",
                   art="assets/meta/portal",
                   title_id="0005000010505400", product="WUP-N-PRTU",
                   longname="portal:U", shortname="portal:U",
                   game="Portal", port="portal:U", sd="wiiu/portalu",
                   folders='"portal", "hl2" and "platform"', steam="Portal"),
}


def die(msg):
    sys.exit(f"package_wup: error: {msg}")


def load_key():
    """The common key as 32 hex digits, or None if none was given."""
    key = os.environ.get("WIIU_COMMON_KEY", "")
    if not key.strip() and KEY_FILE.is_file():
        key = KEY_FILE.read_text(encoding="utf-8-sig", errors="replace")
    key = re.sub(r"\s", "", key)
    if not key:
        return None
    if not re.fullmatch(r"[0-9A-Fa-f]{32}", key):
        die("the common key must be 32 hex digits")
    if hashlib.sha1(bytes.fromhex(key)).hexdigest() != KEY_SHA1:
        die("that is not the Wii U common key (its SHA-1 does not match); "
            "a package made with it would not install")
    return key


def find_java():
    home = os.environ.get("JAVA_HOME")
    if home:
        java = shutil.which("java", path=str(Path(home) / "bin"))
        if java:
            return java
    return shutil.which("java") or die("Java not found; install it or set JAVA_HOME")


def get_jar():
    if JAR.is_file() and hashlib.sha256(JAR.read_bytes()).hexdigest() == JAR_SHA256:
        return
    print("package_wup: downloading NUSPacker")
    with urllib.request.urlopen(JAR_URL, timeout=60) as r:
        data = r.read()
    if hashlib.sha256(data).hexdigest() != JAR_SHA256:
        die("the downloaded NUSPacker.jar does not match its expected hash")
    JAR.parent.mkdir(parents=True, exist_ok=True)
    JAR.write_bytes(data)


def read_png(path):
    """(width, height, RGBA rows) of an 8-bit RGB or RGBA, non-interlaced PNG."""
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        die(f"{path} is not a PNG")
    pos, idat = 8, b""
    while pos < len(data):
        size, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + size]
        if kind == b"IHDR":
            w, h, depth, color, _, _, interlace = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            idat += body
        pos += size + 12
    if depth != 8 or color not in (2, 6) or interlace:
        die(f"{path} must be an 8-bit RGB or RGBA PNG without interlacing")
    bpp = 4 if color == 6 else 3
    raw, stride = zlib.decompress(idat), w * bpp
    prev, rows = bytearray(stride), []
    for y in range(h):
        start = y * (stride + 1)
        filt, row = raw[start], bytearray(raw[start + 1:start + 1 + stride])
        for i in range(stride if filt else 0):
            a = row[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if filt == 1:
                pred = a
            elif filt == 2:
                pred = b
            elif filt == 3:
                pred = (a + b) >> 1
            else:
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                pred = a if pa <= pb and pa <= pc else b if pb <= pc else c
            row[i] = (row[i] + pred) & 0xFF
        prev = row
        rgba = bytearray(b"\xff" * (w * 4))
        for ch in range(bpp):
            rgba[ch::4] = row[ch::bpp]
        rows.append(rgba)
    return w, h, rows


def write_tga(path, w, h, rows, bits):
    """The form the Wii U Menu reads: uncompressed, bottom row first, with footer."""
    bpp = bits // 8
    out = bytearray(struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0, 0, 0, w, h,
                                bits, 8 if bits == 32 else 0))
    for rgba in reversed(rows):
        line = bytearray(w * bpp)
        for dst, src in enumerate((2, 1, 0, 3)[:bpp]):
            line[dst::bpp] = rgba[src::4]
        out += line
    path.write_bytes(out + bytes(8) + b"TRUEVISION-XFILE.\0")


def make_image(png, tga, w, h, bits):
    pw, ph, rows = read_png(png)
    if (pw, ph) != (w, h):
        die(f"{png} is {pw}x{ph}; it must be {w}x{h}")
    write_tga(tga, w, h, rows, bits)


def set_tags(xml, values):
    """Replace the text of XML elements; a key ending in _ matches every language."""
    for tag, value in values.items():
        name = tag + r"\w+" if tag.endswith("_") else tag
        xml, n = re.subn(rf"(<{name} [^>]*>)[^<]*(<)",
                         lambda m: m[1] + value + m[2], xml)
        if not n:
            die(f"no <{tag}> in the title's settings")
    return xml


def set_game(title, g):
    ids = {"title_id": g["title_id"], "group_id": "0000" + g["title_id"][10:14]}
    for name, values in (
            ("code/app.xml", ids),
            ("code/cos.xml", {"argstr": g["rpx"]}),
            ("meta/meta.xml", {**ids, "product_code": g["product"],
                               "longname_": g["longname"], "shortname_": g["shortname"]})):
        f = title / name
        f.write_text(set_tags(f.read_text(encoding="utf-8"), values),
                     encoding="utf-8", newline="\n")


def check_ids(title_dir, g):
    app = (title_dir / "code/app.xml").read_text(encoding="utf-8")
    meta = (title_dir / "meta/meta.xml").read_text(encoding="utf-8")
    ids = [[int(re.search(rf"<{tag}[^>]*>([0-9A-Fa-f]+)<", xml)[1], 16)
            for tag in ("title_id", "group_id")] for xml in (app, meta)]
    title, group = ids[0]
    if title != int(g["title_id"], 16):
        die("the title ID is not this game's")
    if ids[0] != ids[1] or group != (title >> 8) & 0xFFFF:
        die("the title and group IDs in assets/wup do not agree")
    # NUSPacker sign-extends the group ID: 84C3 becomes FFFF84C3 in the FST,
    # which no longer matches the title.
    if group >= 0x8000:
        die(f"group ID {group:04X} is over 7FFF, which NUSPacker writes wrongly; "
            "choose another title ID")


def stage_title(title, rpx, g):
    shutil.copytree(REPO / "assets" / "wup", title)
    if g is not GAMES["hl2"]:
        set_game(title, g)
    check_ids(title, g)
    shutil.copyfile(rpx, title / "code" / g["rpx"])
    if (REPO / g["art"] / "bootMovie.h264").is_file():
        shutil.copyfile(REPO / g["art"] / "bootMovie.h264", title / "meta" / "bootMovie.h264")
    # Without this clip the title installs but fails to start (157-1101).
    movie = title / "meta" / "bootMovie.h264"
    if not movie.is_file() or not 0 < movie.stat().st_size <= 80696:
        die("meta/bootMovie.h264 is missing or over 80,696 bytes")
    # NUSPacker refuses an empty content folder; the game reads its data from SD.
    (title / "content").mkdir()
    (title / "content" / "readme.txt").write_text(
        f"{g['port']} reads {g['game']} from sd:/{g['sd']}/.\n", newline="\n")
    art, meta = REPO / g["art"], title / "meta"
    make_image(art / "icon.png", meta / "iconTex.tga", 128, 128, 32)
    make_image(art / "tv_splash.png", meta / "bootTvTex.tga", 1280, 720, 24)
    make_image(art / "drc_splash.png", meta / "bootDrcTex.tga", 854, 480, 24)
    write_tga(meta / "bootLogoTex.tga", 170, 42, [bytearray(170 * 4)] * 42, 32)


def check_package(out):
    """NUSPacker exits 0 even when it fails, so check what it wrote."""
    for name in ("title.tmd", "title.tik", "title.cert"):
        if not (out / name).is_file():
            return f"{name} is missing"
    tmd = (out / "title.tmd").read_bytes()
    count = struct.unpack_from(">H", tmd, 0x1DE)[0]
    if len(tmd) != 0xB04 + count * 0x30 or count < 6:
        return "title.tmd is malformed"
    if (out / "title.tik").read_bytes()[0x1DC:0x1E4] != tmd[0x18C:0x194]:
        return "the ticket is for another title"
    for i in range(count):
        cid, _, kind, size = struct.unpack_from(">IHHQ", tmd, 0xB04 + i * 0x30)
        app = out / f"{cid:08X}.app"
        if not app.is_file() or app.stat().st_size != size:
            return f"{app.name} is missing or has the wrong size"
        if kind & 2 and not (out / f"{cid:08X}.h3").is_file():
            return f"{cid:08X}.h3 is missing"
    return None


def pack(title, out, key, java, work):
    # The key goes in a file, not on the command line, where other processes
    # could read it. NUSPacker also prints it, so its output is never shown raw.
    (work / "encryptKeyWith").write_text(key)
    out.mkdir(parents=True)
    run = subprocess.run([java, "-jar", str(JAR), "-in", str(title), "-out", str(out)],
                         cwd=work, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         text=True, errors="replace")
    problem = f"exit code {run.returncode}" if run.returncode else check_package(out)
    if problem:
        log = re.sub(re.escape(key), "<common key>", run.stdout, flags=re.IGNORECASE)
        print(log, file=sys.stderr)
        die(f"NUSPacker failed: {problem}")


NOTE = """{port} - {game} for Wii U, installable package ({version})

Most players should use {bundle} from the -wiiu.zip instead: it is the same
game and needs no signature patches. This package is unsigned, so the console
only accepts it with signature patches (01_sigpatches.rpx) in
sd:/wiiu/environments/aroma/modules/setup/. Those turn off the console's
signature check for every title while Aroma runs: install only what you trust.

1. Extract this zip to the root of the SD card.
2. Put the {folders} folders of Steam's {steam}
   in sd:/{sd}/ (see RELEASE_NOTES.md). They are not included.
3. Start Aroma, open WUP Installer GX2 and install "{name}".
4. Start {longname} from the Wii U Menu. Aroma must be running each time,
   and the SD card must stay in the console.

You can delete sd:/install/{name} after installing. You do not need {bundle}
as well; both use the same saves and settings.
"""


def main():
    ap = argparse.ArgumentParser(description="Pack HL2U as an installable Wii U title.")
    ap.add_argument("--version", default=os.environ.get("HL2U_VERSION") or "dev")
    ap.add_argument("--game", choices=GAMES, default="hl2")
    ap.add_argument("--rpx", type=Path, help="default: the game's hardware build")
    ap.add_argument("--if-key", action="store_true", help="skip if there is no common key")
    args = ap.parse_args()
    g = GAMES[args.game]
    rpx = args.rpx or REPO / g["build"] / "engine_port" / g["rpx"]
    if not re.fullmatch(r"[A-Za-z0-9._-]+", args.version):
        die("--version may only contain letters, digits, '.', '_' and '-'")

    key = load_key()
    if key is None:
        msg = ("no Wii U common key (WIIU_COMMON_KEY or wiiu_common_key.txt); "
               "see docs/BUILD.md, \"Installable package\"")
        if not args.if_key:
            die(msg)
        print(f"package_wup: skipped the installable package: {msg}")
        return
    if not rpx.is_file():
        die(f"{rpx} not found; build it first (docs/BUILD.md)")
    java = find_java()
    get_jar()

    stage = REPO / "dist" / f"{g['name']}-{args.version}-wup"
    zip_path = stage.with_name(stage.name + ".zip")
    if stage.exists():
        shutil.rmtree(stage)
    zip_path.unlink(missing_ok=True)
    with tempfile.TemporaryDirectory(prefix="hl2u_wup_") as tmp:
        work = Path(tmp)
        stage_title(work / "title", rpx, g)
        pack(work / "title", stage / "install" / g["name"], key, java, work)
    for doc in ("README.md", "RELEASE_NOTES.md", "LICENSE", "thirdpartylegalnotices.txt"):
        shutil.copyfile(REPO / doc, stage / doc)
    (stage / "INSTALL.txt").write_text(NOTE.format(version=args.version, bundle=g["rpx"].replace(".rpx", ".wuhb"), **g), newline="\n")

    # Encrypted data does not compress, so only store it.
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_STORED) as zf:
        for f in sorted(p for p in stage.rglob("*") if p.is_file()):
            zf.write(f, f.relative_to(stage).as_posix())
    print(f"package_wup: {zip_path} ({zip_path.stat().st_size / 2**20:.2f} MiB)")


if __name__ == "__main__":
    main()
