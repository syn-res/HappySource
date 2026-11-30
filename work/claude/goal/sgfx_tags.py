"""Tag census of Scaleform .sgfx movies (SWF container with GFx extension tags). Read-only research.
Usage: python sgfx_tags.py FILE.sgfx [...]"""
import collections
import struct
import sys
import zlib
from pathlib import Path

NAMES = {0: "End", 1: "ShowFrame", 2: "DefineShape", 4: "PlaceObject", 5: "RemoveObject", 6: "DefineBits",
         9: "SetBackgroundColor", 10: "DefineFont", 11: "DefineText", 12: "DoAction", 13: "DefineFontInfo",
         20: "DefineBitsLossless", 21: "DefineBitsJPEG2", 22: "DefineShape2", 24: "Protect", 26: "PlaceObject2",
         28: "RemoveObject2", 32: "DefineShape3", 33: "DefineText2", 34: "DefineButton2", 35: "DefineBitsJPEG3",
         36: "DefineBitsLossless2", 37: "DefineEditText", 39: "DefineSprite", 43: "FrameLabel", 45: "SoundStreamHead2",
         46: "DefineMorphShape", 48: "DefineFont2", 56: "ExportAssets", 57: "ImportAssets", 58: "EnableDebugger",
         59: "DoInitAction", 62: "DefineFontInfo2", 64: "EnableDebugger2", 65: "ScriptLimits", 66: "SetTabIndex",
         69: "FileAttributes", 70: "PlaceObject3", 71: "ImportAssets2", 73: "DefineFontAlignZones", 74: "CSMTextSettings",
         75: "DefineFont3", 76: "SymbolClass", 77: "Metadata", 78: "DefineScalingGrid", 82: "DoABC", 83: "DefineShape4",
         84: "DefineMorphShape2", 86: "DefineSceneAndFrameLabelData", 87: "DefineBinaryData", 88: "DefineFontName",
         1000: "GFx_ExporterInfo", 1001: "GFx_DefineExternalImage", 1002: "GFx_FontTextureInfo",
         1003: "GFx_DefineExternalGradient", 1004: "GFx_DefineGradientMap", 1005: "GFx_DefineCompactedFont",
         1006: "GFx_DefineExternalSound", 1007: "GFx_DefineExternalStreamSound", 1008: "GFx_DefineSubImage",
         1009: "GFx_DefineExternalImage2"}


def movie(path):
    d = Path(path).read_bytes()
    if d[:3] in (b"CFX", b"CWS"):
        d = d[:8] + zlib.decompress(d[8:])
    return d


def tags(d, start, end, census, depth=0):
    pos = start
    while pos < end:
        code_len = struct.unpack_from("<H", d, pos)[0]
        code, length = code_len >> 6, code_len & 0x3F
        pos += 2
        if length == 0x3F:
            length = struct.unpack_from("<I", d, pos)[0]
            pos += 4
        census[(depth, NAMES.get(code, str(code)))] += 1
        if code == 39:  # DefineSprite: id, frame count, nested tags
            tags(d, pos + 4, pos + length, census, depth + 1)
        pos += length
        if code == 0 and depth > 0:
            break


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    for p in sys.argv[1:]:
        d = movie(p)
        nbits = d[8] >> 3
        rect_bytes = (5 + 4 * nbits + 7) // 8
        rate = d[8 + rect_bytes + 1] + d[8 + rect_bytes] / 256
        frames = struct.unpack_from("<H", d, 8 + rect_bytes + 2)[0]
        census = collections.Counter()
        tags(d, 8 + rect_bytes + 4, len(d), census)
        print(f"== {Path(p).name}: sig {d[:3].decode()} v{d[3]} {len(d)} bytes, {rate:g} fps, {frames} frames")
        for (depth, name), n in sorted(census.items()):
            print(f"   {'  ' * depth}{name}: {n}")


if __name__ == "__main__":
    main()
