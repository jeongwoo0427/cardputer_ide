#!/usr/bin/env python3
"""Turn firmware/build/cpx_platform.bin into cpx_platform.js for flasher.html.

flasher.html is opened as a local file, where fetch() of a sibling file is
not allowed, so the firmware is shipped as a script that sets
window.CPX_FW = {version, built, size, b64}.

usage: mkfw.py <cpx_platform.bin> <out.js>
"""
import base64
import struct
import sys


def app_version(img: bytes) -> tuple[str, str]:
    # image header (24 B) + first segment header (8 B), then esp_app_desc_t
    desc = img[32:32 + 256]
    magic = struct.unpack_from("<I", desc, 0)[0]
    if magic != 0xABCD5432:
        return "?", "?"
    version = desc[16:48].split(b"\0")[0].decode()
    time = desc[80:96].split(b"\0")[0].decode()
    date = desc[96:112].split(b"\0")[0].decode()
    return version, f"{date} {time}"


def main():
    src, dst = sys.argv[1], sys.argv[2]
    img = open(src, "rb").read()
    if img[0] != 0xE9:
        sys.exit("not an ESP app image")
    version, built = app_version(img)
    b64 = base64.b64encode(img).decode()
    with open(dst, "w") as f:
        f.write(f'window.CPX_FW={{version:"{version}",built:"{built}",size:{len(img)},b64:"{b64}"}};\n')
    print(f"{dst}: v{version} ({len(img)} bytes, built {built})")


if __name__ == "__main__":
    main()
