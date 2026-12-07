#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Generate built-in geometric icons, bilingual strings, and OFL-1.1 bitmap font subsets for UniXNU picker."""
import argparse
import hashlib
import math
from pathlib import Path
import sys
from PIL import Image, ImageDraw, ImageFont

REPO = Path(__file__).resolve().parents[1]
OUT_DIR = REPO / "firmware/boot-manager"

DEFAULT_FONT_REGULAR = Path("/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc")
DEFAULT_FONT_BOLD = Path("/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc")
CJK_TTC_INDEX = 2  # Simplified Chinese (SC) face in NotoSansCJK-*.ttc

OS_ICON_SIZE = 224
UTIL_ICON_SIZE = 44
SUPERSAMPLE = 4

LARGE_FONT_PX = 60
SMALL_FONT_PX = 40

# Bilingual UI strings: (EnumName, English, Simplified Chinese)
UI_STRINGS = [
    ("PICKER_STR_SELECT_OS", "Select an operating system", "选择要启动的系统"),
    ("PICKER_STR_BOOTING_PREFIX", "Booting ", ""),
    ("PICKER_STR_BOOTING_IN", " in ", " 秒后启动 "),
    ("PICKER_STR_BOOTING_UNIT", " s", ""),
    ("PICKER_STR_RECOVERY_PREFIX", "Entering recovery in ", ""),
    ("PICKER_STR_RECOVERY_SUFFIX", " s", " 秒后进入恢复模式"),
    (
        "PICKER_STR_HINT_COUNTDOWN",
        "Vol +/- : Select      Power : Confirm      Vol+ & Vol- : Pause Timer",
        "音量+/-：选择      电源键：确认      双音量键：暂停倒计时",
    ),
    (
        "PICKER_STR_HINT_PAUSED",
        "Vol +/- : Select      Power : Confirm",
        "音量+/-：选择      电源键：确认",
    ),
    (
        "PICKER_STR_HINT_NO_INPUT",
        "No input device: default entry boots when timer ends",
        "未检测到按键设备：倒计时结束后将启动默认系统",
    ),
    ("PICKER_STR_ACT_RESTART", "Restart", "重启"),
    ("PICKER_STR_ACT_SHUTDOWN", "Power off", "关机"),
    ("PICKER_STR_ACT_FASTBOOT", "Fastboot", "Fastboot"),
    ("PICKER_STR_ACT_TOOLS", "Tools", "工具"),
    ("PICKER_STR_ACT_EXIT", "Exit", "退出"),
    ("PICKER_STR_ACT_LANG_SWITCH", "中文", "English"),
    ("PICKER_STR_CONFIRM_CHOICES_HINT", "Vol +/- : Choose      Power : Confirm", "音量+/-：切换选项      电源键：确认"),
    ("PICKER_STR_CONFIRM_YESNO_HINT", "Power : Confirm      Vol +/- : Cancel", "电源键：确认      音量键：取消"),
    ("PICKER_STR_CANCEL", "Cancel", "取消"),
    ("PICKER_STR_NOTICE_CANCELLED_PRE", "'", "已取消启动「"),
    ("PICKER_STR_NOTICE_CANCELLED_POST", "' cancelled", "」"),
    ("PICKER_STR_NOTICE_RETURNED_PRE", "'", "「"),
    ("PICKER_STR_NOTICE_RETURNED_MID", "' returned: ", "」启动失败："),
    ("PICKER_STR_NOTICE_CONFIG_ERR", "Config error: ", "配置错误："),
]

# Exact BootHandoff.h English notices mapped to Simplified Chinese.
NOTICE_TRANSLATIONS = [
    (
        "macOS failed twice in a row; automatic boot paused",
        "macOS 连续启动失败两次，已暂停自动启动",
    ),
    (
        "Linux failed twice in a row; automatic boot paused",
        "Linux 连续启动失败两次，已暂停自动启动",
    ),
    (
        "Boot failed twice in a row; automatic boot paused",
        "连续启动失败两次，已暂停自动启动",
    ),
    (
        "BOOT.BIN failed twice; loading previous BOOT.BIN",
        "BOOT.BIN 连续失败两次，已回退至上一版本",
    ),
    (
        "One-shot request could not be cleared",
        "一次性启动请求未能清除，已暂停自动启动",
    ),
    (
        "Requested system is not installed",
        "请求启动的系统未安装，已暂停自动启动",
    ),
]


def rle_encode(raw: bytes) -> bytes:
    """Tag-byte RLE: <0x80 => literal run (tag+1 bytes), >=0x80 => repeat run (tag-0x80+2 copies)."""
    out = bytearray()
    n = len(raw)
    i = 0
    while i < n:
        # Look for a repeat run of length >= 2
        run = 1
        while i + run < n and run < 129 and raw[i + run] == raw[i]:
            run += 1
        if run >= 3 or (run == 2 and raw[i] == 0):
            out.append(0x80 + (run - 2))
            out.append(raw[i])
            i += run
            continue
        # Otherwise gather literals up to 128 bytes, stopping before a worthwhile repeat
        lit_start = i
        i += 1
        while i < n and (i - lit_start) < 128:
            if i + 2 < n and raw[i] == raw[i + 1] == raw[i + 2]:
                break
            if i + 1 < n and raw[i] == 0 and raw[i + 1] == 0:
                break
            i += 1
        lit_len = i - lit_start
        out.append(lit_len - 1)
        out.extend(raw[lit_start:i])
    return bytes(out)


def rle_decode(comp: bytes, expected_len: int) -> bytes:
    out = bytearray()
    i = 0
    n = len(comp)
    while i < n:
        tag = comp[i]
        i += 1
        if tag < 0x80:
            cnt = tag + 1
            out.extend(comp[i : i + cnt])
            i += cnt
        else:
            cnt = (tag - 0x80) + 2
            out.extend(bytes([comp[i]]) * cnt)
            i += 1
    if len(out) != expected_len:
        raise ValueError(f"RLE roundtrip mismatch: got {len(out)}, expected {expected_len}")
    return bytes(out)


def render_two_layer_icon(size: int, draw_fn) -> bytes:
    """Render an original geometric icon into two 4-bit supersampled alpha layers packed as (fg4<<4)|acc4."""
    hi = size * SUPERSAMPLE
    fg_img = Image.new("L", (hi, hi), 0)
    acc_img = Image.new("L", (hi, hi), 0)
    draw_fn(ImageDraw.Draw(fg_img), ImageDraw.Draw(acc_img), hi)
    fg_small = fg_img.resize((size, size), Image.Resampling.LANCZOS)
    acc_small = acc_img.resize((size, size), Image.Resampling.LANCZOS)
    fg_bytes = fg_small.tobytes()
    acc_bytes = acc_small.tobytes()
    packed = bytearray(size * size)
    for idx in range(size * size):
        fa = (fg_bytes[idx] * 15 + 127) // 255
        aa = (acc_bytes[idx] * 15 + 127) // 255
        # Keep primary layer dominant where strokes overlap so blended alpha never exceeds 15
        if fa + aa > 15:
            aa = 15 - fa
        packed[idx] = (fa << 4) | aa
    return bytes(packed)


def draw_icon_macos(fg: ImageDraw.ImageDraw, acc: ImageDraw.ImageDraw, s: int) -> None:
    """Original geometric desktop display with bottom dock bar (no trademarks)."""
    cx, cy = s // 2, s // 2
    bw, bh = int(s * 0.78), int(s * 0.54)
    x0, y0 = cx - bw // 2, cy - int(s * 0.34)
    x1, y1 = x0 + bw, y0 + bh
    stroke = max(4, int(round(s / 24)))
    fg.rounded_rectangle([x0, y0, x1, y1], radius=s // 11, outline=255, width=stroke)
    # Inner dock pill
    dw, dh = int(bw * 0.44), max(8, int(round(s / 19)))
    dx0, dy0 = cx - dw // 2, y1 - int(bh * 0.23)
    acc.rounded_rectangle([dx0, dy0, dx0 + dw, dy0 + dh], radius=dh // 2, fill=255)
    # Three small window dots top-left
    dot_r = max(4, int(round(s / 40)))
    for i in range(3):
        px = x0 + int(bw * 0.14) + i * (dot_r * 3 + stroke // 3)
        py = y0 + int(bh * 0.17)
        acc.ellipse([px - dot_r, py - dot_r, px + dot_r, py + dot_r], fill=255)
    # Display stand neck & base
    nw = max(8, int(round(s / 13)))
    ny1 = y1 + int(s * 0.14)
    fg.rectangle([cx - nw // 2, y1 - stroke // 2, cx + nw // 2, ny1], fill=255)
    base_w = int(s * 0.38)
    fg.rounded_rectangle([cx - base_w // 2, ny1 - stroke // 2, cx + base_w // 2, ny1 + stroke], radius=stroke // 2, fill=255)


def draw_icon_linux(fg: ImageDraw.ImageDraw, acc: ImageDraw.ImageDraw, s: int) -> None:
    """Original geometric terminal prompt window (>_) (no trademarks)."""
    cx, cy = s // 2, s // 2
    bw, bh = int(s * 0.78), int(s * 0.62)
    x0, y0 = cx - bw // 2, cy - bh // 2
    x1, y1 = x0 + bw, y0 + bh
    stroke = max(4, int(round(s / 24)))
    fg.rounded_rectangle([x0, y0, x1, y1], radius=s // 10, outline=255, width=stroke)
    bar_y = y0 + int(bh * 0.25)
    acc.line([(x0 + stroke, bar_y), (x1 - stroke, bar_y)], fill=255, width=max(4, stroke * 2 // 3))
    # Prompt chevron '>'
    px0 = x0 + int(bw * 0.22)
    py_mid = y0 + int(bh * 0.63)
    ch = int(bh * 0.16)
    cw = int(bw * 0.15)
    fg.line([(px0, py_mid - ch), (px0 + cw, py_mid), (px0, py_mid + ch)], fill=255, width=stroke + stroke // 4, joint="curve")
    # Underscore cursor '_'
    ux0 = px0 + cw + int(bw * 0.08)
    ux1 = ux0 + int(bw * 0.23)
    uy = py_mid + ch
    acc.line([(ux0, uy), (ux1, uy)], fill=255, width=stroke + stroke // 4)


def draw_icon_android(fg: ImageDraw.ImageDraw, acc: ImageDraw.ImageDraw, s: int) -> None:
    """Original geometric tablet slab with 2x2 rounded app grid (no trademarks)."""
    cx, cy = s // 2, s // 2
    bw, bh = int(s * 0.56), int(s * 0.74)
    x0, y0 = cx - bw // 2, cy - bh // 2
    x1, y1 = x0 + bw, y0 + bh
    stroke = max(4, int(round(s / 24)))
    fg.rounded_rectangle([x0, y0, x1, y1], radius=s // 10, outline=255, width=stroke)
    tile = int(bw * 0.24)
    gap = int(bw * 0.11)
    gx0 = cx - tile - gap // 2
    gy0 = y0 + int(bh * 0.18)
    for r in range(2):
        for c in range(2):
            tx = gx0 + c * (tile + gap)
            ty = gy0 + r * (tile + gap)
            target = fg if (r == 0 and c == 0) else acc
            target.rounded_rectangle([tx, ty, tx + tile, ty + tile], radius=tile // 4, fill=255)
    gw = int(bw * 0.34)
    gy = y1 - int(bh * 0.12)
    gh = max(6, stroke * 2 // 3)
    fg.rounded_rectangle([cx - gw // 2, gy - gh // 2, cx + gw // 2, gy + gh // 2], radius=gh // 2, fill=255)


def draw_icon_generic(fg: ImageDraw.ImageDraw, acc: ImageDraw.ImageDraw, s: int) -> None:
    """Original geometric chip / generic boot volume symbol."""
    cx, cy = s // 2, s // 2
    bw = int(s * 0.56)
    x0, y0 = cx - bw // 2, cy - bw // 2
    x1, y1 = x0 + bw, y0 + bw
    stroke = max(4, int(round(s / 24)))
    fg.rounded_rectangle([x0, y0, x1, y1], radius=s // 11, outline=255, width=stroke)
    iw = int(bw * 0.44)
    acc.rounded_rectangle([cx - iw // 2, cy - iw // 2, cx + iw // 2, cy + iw // 2], radius=s // 22, fill=255)
    pin_len = int(s * 0.10)
    pin_w = max(4, stroke * 3 // 4)
    for i in (-1, 0, 1):
        off = i * int(bw * 0.26)
        acc.line([(cx + off, y0 - pin_len), (cx + off, y0 - stroke // 3)], fill=255, width=pin_w)
        acc.line([(cx + off, y1 + stroke // 3), (cx + off, y1 + pin_len)], fill=255, width=pin_w)
        acc.line([(x0 - pin_len, cy + off), (x0 - stroke // 3, cy + off)], fill=255, width=pin_w)
        acc.line([(x1 + stroke // 3, cy + off), (x1 + pin_len, cy + off)], fill=255, width=pin_w)


def draw_util_restart(fg: ImageDraw.ImageDraw, _acc: ImageDraw.ImageDraw, s: int) -> None:
    cx, cy = s // 2, s // 2
    r = int(s * 0.36)
    w = max(4, int(round(s / 9.5)))
    fg.arc([cx - r, cy - r, cx + r, cy + r], start=35, end=315, fill=255, width=w)
    ang = math.radians(-45)
    ax = cx + int(r * math.cos(ang))
    ay = cy + int(r * math.sin(ang))
    d = int(s * 0.16)
    fg.polygon([(ax + d // 2, ay + d // 2), (ax + d // 2, ay - d), (ax - d, ay - d // 3)], fill=255)


def draw_util_power(fg: ImageDraw.ImageDraw, _acc: ImageDraw.ImageDraw, s: int) -> None:
    cx, cy = s // 2, s // 2
    r = int(s * 0.36)
    w = max(4, int(round(s / 9.5)))
    fg.arc([cx - r, cy - r, cx + r, cy + r], start=-55, end=235, fill=255, width=w)
    fg.line([(cx, cy - r - w // 2), (cx, cy)], fill=255, width=w)


def draw_util_fastboot(fg: ImageDraw.ImageDraw, _acc: ImageDraw.ImageDraw, s: int) -> None:
    cx, cy = s // 2, s // 2
    r = int(s * 0.40)
    pts = [
        (cx + s // 18, cy - r),
        (cx - int(r * 0.78), cy + s // 16),
        (cx, cy + s // 16),
        (cx - s // 18, cy + r),
        (cx + int(r * 0.78), cy - s // 16),
        (cx, cy - s // 16),
    ]
    fg.polygon(pts, fill=255)


def draw_util_lang(fg: ImageDraw.ImageDraw, _acc: ImageDraw.ImageDraw, s: int) -> None:
    cx, cy = s // 2, s // 2
    r = int(s * 0.38)
    w = max(3, int(round(s / 12.0)))
    fg.ellipse([cx - r, cy - r, cx + r, cy + r], outline=255, width=w)
    fg.ellipse([cx - r // 2, cy - r, cx + r // 2, cy + r], outline=255, width=w)
    fg.line([(cx - r, cy), (cx + r, cy)], fill=255, width=w)


def collect_required_codepoints() -> list[int]:
    cps = set(range(0x20, 0x7F))
    for _id, en, zh in UI_STRINGS:
        for ch in en + zh:
            cps.add(ord(ch))
    for en, zh in NOTICE_TRANSLATIONS:
        for ch in en + zh:
            cps.add(ord(ch))
    # Common CJK punctuation that might appear in dynamic formatting
    for ch in "：，。；！？（）「」…":
        cps.add(ord(ch))
    return sorted(cps)


def bake_font_face(font_path: Path, px: int, codepoints: list[int]):
    f = ImageFont.truetype(str(font_path), size=px, index=CJK_TTC_INDEX)
    family, style = f.getname()
    if "SC" not in family:
        raise ValueError(f"{font_path} index {CJK_TTC_INDEX} resolved to {family!r} ({style!r}), expected Simplified Chinese (SC)")
    ascent, descent = f.getmetrics()
    line_height = ascent + descent
    glyphs = []
    blob = bytearray()
    for cp in codepoints:
        ch = chr(cp)
        adv = int(round(f.getlength(ch)))
        if adv < 0:
            adv = 0
        if adv > 255:
            adv = 255
        mask = f.getmask(ch, mode="L")
        bbox = f.getbbox(ch)
        if bbox is None or mask.size[0] == 0 or mask.size[1] == 0:
            glyphs.append((cp, 0, 0, 0, 0, adv, 0, 0))
            continue
        mw, mh = mask.size
        left, top, right, bottom = bbox
        raw_px = bytes(mask)
        q4 = [(v * 15 + 127) // 255 for v in raw_px]
        # Pack two 4-bit alpha pixels per byte: high nibble = even pixel, low nibble = odd pixel.
        packed_len = (len(q4) + 1) // 2
        packed = bytearray(packed_len)
        for idx in range(0, len(q4), 2):
            hi = q4[idx]
            lo = q4[idx + 1] if (idx + 1) < len(q4) else 0
            packed[idx // 2] = (hi << 4) | lo
        comp = rle_encode(bytes(packed))
        assert rle_decode(comp, packed_len) == bytes(packed)
        off = len(blob)
        blob.extend(comp)
        # Clamp offsets to signed 8-bit
        ox = max(-128, min(127, int(left)))
        oy = max(-128, min(127, int(top)))
        if mw > 255 or mh > 255:
            raise ValueError(f"Glyph U+{cp:04X} exceeds 255 px ({mw}x{mh})")
        glyphs.append((cp, mw, mh, ox, oy, adv, off, len(comp)))
    return {
        "ascent": ascent,
        "descent": descent,
        "line_height": line_height,
        "glyphs": glyphs,
        "blob": bytes(blob),
    }


def fmt_byte_array(data: bytes, indent: str = "  ", per_line: int = 20) -> str:
    lines = []
    for i in range(0, len(data), per_line):
        chunk = data[i : i + per_line]
        lines.append(indent + ",".join(f"0x{b:02X}" for b in chunk) + ",")
    return "\n".join(lines)


def fmt_utf16_array(text: str) -> str:
    items = [f"0x{ord(c):04X}" for c in text] + ["0x0000"]
    return "{ " + ", ".join(items) + " }"


def generate_icons_h() -> str:
    os_specs = [
        ("PICKER_ICON_MACOS", "mIconMacos", OS_ICON_SIZE, draw_icon_macos),
        ("PICKER_ICON_LINUX", "mIconLinux", OS_ICON_SIZE, draw_icon_linux),
        ("PICKER_ICON_ANDROID", "mIconAndroid", OS_ICON_SIZE, draw_icon_android),
        ("PICKER_ICON_GENERIC", "mIconGeneric", OS_ICON_SIZE, draw_icon_generic),
    ]
    util_specs = [
        ("PICKER_UTIL_RESTART", "mUtilRestart", UTIL_ICON_SIZE, draw_util_restart),
        ("PICKER_UTIL_POWER", "mUtilPower", UTIL_ICON_SIZE, draw_util_power),
        ("PICKER_UTIL_FASTBOOT", "mUtilFastboot", UTIL_ICON_SIZE, draw_util_fastboot),
        ("PICKER_UTIL_LANG", "mUtilLang", UTIL_ICON_SIZE, draw_util_lang),
    ]
    lines = [
        "/* SPDX-License-Identifier: BSD-2-Clause-Patent */",
        "/*",
        " * Generated by tools/gen-picker-assets.py; do not edit by hand.",
        " * Original minimalist geometric boot picker icons (no third-party trademarks).",
        " * Each pixel is 1 byte: high nibble = primary alpha (0..15), low nibble = accent alpha (0..15),",
        " * compressed with tag-byte RLE (<0x80: literal tag+1 bytes; >=0x80: repeat tag-0x80+2 bytes).",
        " */",
        "#ifndef PICKER_ICONS_H",
        "#define PICKER_ICONS_H",
        "",
        f"#define PICKER_OS_ICON_SIZE    {OS_ICON_SIZE}U",
        f"#define PICKER_UTIL_ICON_SIZE  {UTIL_ICON_SIZE}U",
        "",
        "typedef enum {",
        "  PickerIconMacos = 0,",
        "  PickerIconLinux = 1,",
        "  PickerIconAndroid = 2,",
        "  PickerIconGeneric = 3,",
        "  PickerIconCount = 4",
        "} PICKER_OS_ICON_ID;",
        "",
        "typedef enum {",
        "  PickerUtilRestart = 0,",
        "  PickerUtilPower = 1,",
        "  PickerUtilFastboot = 2,",
        "  PickerUtilLang = 3,",
        "  PickerUtilCount = 4",
        "} PICKER_UTIL_ICON_ID;",
        "",
        "typedef struct {",
        "  UINT16        Width;",
        "  UINT16        Height;",
        "  UINT32        DataLen;",
        "  CONST UINT8  *Data;",
        "} PICKER_ICON;",
        "",
    ]

    all_specs = os_specs + util_specs
    encoded = []
    for enum_name, var_name, size, fn in all_specs:
        raw = render_two_layer_icon(size, fn)
        comp = rle_encode(raw)
        assert rle_decode(comp, size * size) == raw
        encoded.append((enum_name, var_name, size, comp))
        lines.append(f"STATIC CONST UINT8 {var_name}Data[{len(comp)}] = {{")
        lines.append(fmt_byte_array(comp))
        lines.append("};")
        lines.append("")

    lines.append("STATIC CONST PICKER_ICON gPickerOsIcons[PickerIconCount] = {")
    for _, var_name, size, comp in encoded[:4]:
        lines.append(f"  {{ {size}U, {size}U, {len(comp)}U, {var_name}Data }},")
    lines.append("};")
    lines.append("")
    lines.append("STATIC CONST PICKER_ICON gPickerUtilIcons[PickerUtilCount] = {")
    for _, var_name, size, comp in encoded[4:]:
        lines.append(f"  {{ {size}U, {size}U, {len(comp)}U, {var_name}Data }},")
    lines.append("};")
    lines.append("")
    lines.append("#endif /* PICKER_ICONS_H */")
    lines.append("")
    return "\n".join(lines)


def generate_font_h(regular_path: Path, bold_path: Path, codepoints: list[int]) -> str:
    reg_sha = hashlib.sha256(regular_path.read_bytes()).hexdigest()
    bold_sha = hashlib.sha256(bold_path.read_bytes()).hexdigest()
    large = bake_font_face(bold_path, LARGE_FONT_PX, codepoints)
    small = bake_font_face(regular_path, SMALL_FONT_PX, codepoints)

    lines = [
        "/* SPDX-License-Identifier: OFL-1.1 */",
        "/*",
        " * Generated by tools/gen-picker-assets.py; do not edit by hand.",
        " * Bitmap glyph subset derived from Noto Sans CJK SC (Regular and Bold),",
        " * Copyright 2014-2021 Adobe, Google Inc., licensed under SIL Open Font License 1.1.",
        " * See LICENSES/OFL-1.1.txt and NOTICE for full licence terms and provenance.",
        f" * Source Regular SHA-256: {reg_sha}",
        f" * Source Bold    SHA-256: {bold_sha}",
        " * Format: 2 pixels/byte (high nibble = even px, low nibble = odd px, 4-bit alpha 0..15),",
        " *         tag-byte RLE compressed (<0x80: literal tag+1 bytes; >=0x80: repeat tag-0x80+2 bytes).",
        " */",
        "#ifndef PICKER_FONT_H",
        "#define PICKER_FONT_H",
        "",
        "typedef struct {",
        "  UINT16  Codepoint;",
        "  UINT8   Width;",
        "  UINT8   Height;",
        "  INT8    OffsetX;",
        "  INT8    OffsetY;",
        "  UINT8   Advance;",
        "  UINT16  DataLen;",
        "  UINT32  DataOffset;",
        "} PICKER_GLYPH;",
        "",
        "typedef struct {",
        "  UINT16               Ascent;",
        "  UINT16               Descent;",
        "  UINT16               LineHeight;",
        "  UINT16               GlyphCount;",
        "  CONST PICKER_GLYPH  *Glyphs;",
        "  CONST UINT8         *Data;",
        "  UINT32               DataSize;",
        "} PICKER_FONT;",
        "",
    ]

    for prefix, face in (("Large", large), ("Small", small)):
        lines.append(f"STATIC CONST UINT8 mPickerFont{prefix}Data[{len(face['blob'])}] = {{")
        lines.append(fmt_byte_array(face["blob"]))
        lines.append("};")
        lines.append("")
        lines.append(f"STATIC CONST PICKER_GLYPH mPickerFont{prefix}Glyphs[{len(face['glyphs'])}] = {{")
        for cp, w, h, ox, oy, adv, off, dlen in face["glyphs"]:
            lines.append(f"  {{ 0x{cp:04X}U, {w}U, {h}U, {ox}, {oy}, {adv}U, {dlen}U, {off}U }},")
        lines.append("};")
        lines.append("")
        lines.append(f"STATIC CONST PICKER_FONT gPickerFont{prefix} = {{")
        lines.append(f"  {face['ascent']}U, {face['descent']}U, {face['line_height']}U,")
        lines.append(f"  {len(face['glyphs'])}U, mPickerFont{prefix}Glyphs,")
        lines.append(f"  mPickerFont{prefix}Data, {len(face['blob'])}U")
        lines.append("};")
        lines.append("")

    lines.append("#endif /* PICKER_FONT_H */")
    lines.append("")
    return "\n".join(lines)


def generate_i18n_h() -> str:
    lines = [
        "/* SPDX-License-Identifier: BSD-2-Clause-Patent */",
        "/*",
        " * Generated by tools/gen-picker-assets.py; do not edit by hand.",
        " * Pure-ASCII UTF-16 codepoint tables for English and Simplified Chinese UI strings.",
        " */",
        "#ifndef PICKER_I18N_H",
        "#define PICKER_I18N_H",
        "",
        "typedef enum {",
        "  PickerLangEn = 0,",
        "  PickerLangZh = 1",
        "} PICKER_LANG;",
        "",
        "typedef enum {",
    ]
    for idx, (enum_name, _, _) in enumerate(UI_STRINGS):
        lines.append(f"  {enum_name} = {idx},")
    lines.append(f"  PICKER_STR_COUNT = {len(UI_STRINGS)}")
    lines.append("} PICKER_STR_ID;")
    lines.append("")

    for idx, (enum_name, en, zh) in enumerate(UI_STRINGS):
        lines.append(f"STATIC CONST CHAR16 mPickerStrEn{idx}[] = {fmt_utf16_array(en)};")
        lines.append(f"STATIC CONST CHAR16 mPickerStrZh{idx}[] = {fmt_utf16_array(zh)};")
    lines.append("")

    lines.append("STATIC CONST CHAR16 *CONST gPickerStrings[2][PICKER_STR_COUNT] = {")
    lines.append("  {")
    for idx in range(len(UI_STRINGS)):
        lines.append(f"    mPickerStrEn{idx},")
    lines.append("  },")
    lines.append("  {")
    for idx in range(len(UI_STRINGS)):
        lines.append(f"    mPickerStrZh{idx},")
    lines.append("  }")
    lines.append("};")
    lines.append("")

    for idx, (_en, zh) in enumerate(NOTICE_TRANSLATIONS):
        lines.append(f"STATIC CONST CHAR16 mPickerNoticeZh{idx}[] = {fmt_utf16_array(zh)};")
    lines.append("")
    lines.append("typedef struct {")
    lines.append("  CONST CHAR8   *English;")
    lines.append("  CONST CHAR16  *Chinese;")
    lines.append("} PICKER_NOTICE_MAP;")
    lines.append("")
    lines.append(f"STATIC CONST PICKER_NOTICE_MAP gPickerNoticeMap[{len(NOTICE_TRANSLATIONS)}] = {{")
    for idx, (en, _zh) in enumerate(NOTICE_TRANSLATIONS):
        lines.append(f'  {{ "{en}", mPickerNoticeZh{idx} }},')
    lines.append("};")
    lines.append("")
    lines.append("static inline CONST CHAR16 *")
    lines.append("PickerStr (")
    lines.append("  IN PICKER_LANG    Lang,")
    lines.append("  IN PICKER_STR_ID  Id")
    lines.append("  )")
    lines.append("{")
    lines.append("  UINTN  LangIdx = (Lang == PickerLangZh) ? 1U : 0U;")
    lines.append("  if ((UINTN)Id >= (UINTN)PICKER_STR_COUNT) {")
    lines.append("    return mPickerStrEn0;")
    lines.append("  }")
    lines.append("  return gPickerStrings[LangIdx][Id];")
    lines.append("}")
    lines.append("")
    lines.append("#endif /* PICKER_I18N_H */")
    lines.append("")
    return "\n".join(lines)


def check_consistency(
    out_dir: Path,
    regular_font: Path = DEFAULT_FONT_REGULAR,
    bold_font: Path = DEFAULT_FONT_BOLD,
    require_fonts: bool = False,
) -> int:
    """Verify generated headers exist, are pure ASCII, match generator output, and cover all i18n codepoints."""
    required = collect_required_codepoints()
    for name in ("PickerIcons.h", "PickerFont.h", "PickerI18n.h"):
        path = out_dir / name
        if not path.is_file():
            print(f"FAIL: missing {path}", file=sys.stderr)
            return 1
        raw = path.read_bytes()
        try:
            raw.decode("ascii")
        except UnicodeDecodeError as exc:
            print(f"FAIL: {path} is not pure ASCII: {exc}", file=sys.stderr)
            return 1
    expected_icons = generate_icons_h()
    if (out_dir / "PickerIcons.h").read_text(encoding="ascii") != expected_icons:
        print("FAIL: PickerIcons.h differs from generate_icons_h() output", file=sys.stderr)
        return 1
    expected_i18n = generate_i18n_h()
    if (out_dir / "PickerI18n.h").read_text(encoding="ascii") != expected_i18n:
        print("FAIL: PickerI18n.h differs from generate_i18n_h() output", file=sys.stderr)
        return 1
    font_text = (out_dir / "PickerFont.h").read_text(encoding="ascii")
    if "SPDX-License-Identifier: OFL-1.1" not in font_text[:120]:
        print("FAIL: PickerFont.h must carry SPDX-License-Identifier: OFL-1.1", file=sys.stderr)
        return 1
    icons_text = (out_dir / "PickerIcons.h").read_text(encoding="ascii")
    if "SPDX-License-Identifier: BSD-2-Clause-Patent" not in icons_text[:120]:
        print("FAIL: PickerIcons.h must carry SPDX-License-Identifier: BSD-2-Clause-Patent", file=sys.stderr)
        return 1
    missing = [cp for cp in required if f"0x{cp:04X}U" not in font_text]
    if missing:
        print(f"FAIL: PickerFont.h missing {len(missing)} codepoints: {[hex(x) for x in missing[:10]]}", file=sys.stderr)
        return 1
    have_fonts = regular_font.is_file() and bold_font.is_file()
    if require_fonts and not have_fonts:
        print(f"FAIL: required font inputs missing: {regular_font}, {bold_font}", file=sys.stderr)
        return 1
    if have_fonts:
        expected_font = generate_font_h(regular_font, bold_font, required)
        if font_text != expected_font:
            print("FAIL: PickerFont.h differs from generate_font_h() output", file=sys.stderr)
            return 1
        font_status = "byte-exact"
    else:
        font_status = "metadata+codepoints only (host fonts absent; regeneration not checked)"
    print(f"OK: {len(required)} codepoints verified (PickerIcons.h/PickerI18n.h byte-exact, PickerFont.h {font_status})")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="verify generated headers match generator output")
    parser.add_argument("--require-fonts", action="store_true", help="fail --check if font inputs are absent")
    parser.add_argument("--regular-font", type=Path, default=None)
    parser.add_argument("--bold-font", type=Path, default=None)
    parser.add_argument("--out-dir", type=Path, default=OUT_DIR)
    args = parser.parse_args()

    explicit_fonts = (args.regular_font is not None) or (args.bold_font is not None)
    regular_font = args.regular_font if args.regular_font is not None else DEFAULT_FONT_REGULAR
    bold_font = args.bold_font if args.bold_font is not None else DEFAULT_FONT_BOLD

    if args.check:
        return check_consistency(
            args.out_dir,
            regular_font,
            bold_font,
            require_fonts=(args.require_fonts or explicit_fonts),
        )

    if not regular_font.is_file() or not bold_font.is_file():
        print(f"Missing Noto Sans CJK fonts: {regular_font}, {bold_font}", file=sys.stderr)
        return 1

    codepoints = collect_required_codepoints()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    icons_h = generate_icons_h()
    font_h = generate_font_h(regular_font, bold_font, codepoints)
    i18n_h = generate_i18n_h()

    (args.out_dir / "PickerIcons.h").write_text(icons_h, encoding="ascii")
    (args.out_dir / "PickerFont.h").write_text(font_h, encoding="ascii")
    (args.out_dir / "PickerI18n.h").write_text(i18n_h, encoding="ascii")

    print(
        f"Generated: PickerIcons.h ({len(icons_h)} B), PickerFont.h ({len(font_h)} B, "
        f"{len(codepoints)} glyphs x 2 faces), PickerI18n.h ({len(i18n_h)} B)"
    )
    return check_consistency(args.out_dir, regular_font, bold_font, require_fonts=True)


if __name__ == "__main__":
    raise SystemExit(main())
