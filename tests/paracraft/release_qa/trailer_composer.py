#!/usr/bin/env python3
"""Compose trailer-grade MP4s, looping animated WebPs, sliding-wipe comparisons,
and callout-annotated stills from real Paracraft in-engine captures.

Used by the unified Paracraft Weekly Showcase & Release QA report pipeline so
newly developed features are presented like concise product trailers when shared
with engineering and creator circles.
"""
from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
import shutil
import subprocess
from typing import Iterable, Sequence

from PIL import Image, ImageDraw, ImageFilter, ImageFont

from paracraft_driver import REPO_ROOT, ensure_mac_swift_tool, find_ffmpeg


ACCENTS: dict[str, tuple[int, int, int]] = {
    "cyan": (56, 189, 248),
    "emerald": (16, 185, 129),
    "amber": (245, 158, 11),
    "violet": (168, 85, 247),
    "rose": (244, 63, 94),
    "blue": (59, 130, 246),
}


@dataclass(frozen=True)
class CalloutBox:
    """Normalized (0..1) or pixel rectangle highlighting a key UI/scene region."""

    rect: tuple[float, float, float, float]
    label: str
    accent: str = "cyan"
    normalized: bool = True


@dataclass(frozen=True)
class TrailerBeat:
    """One chapter beat inside a feature trailer clip."""

    frames: Sequence[Path | Image.Image]
    badge: str
    title: str
    subtitle: str
    accent: str = "cyan"
    callout: CalloutBox | None = None
    hold_frames: int = 0


_FONT_CACHE: dict[tuple[int, bool], ImageFont.FreeTypeFont | ImageFont.ImageFont] = {}


def get_cjk_font(size: int, bold: bool = False) -> ImageFont.FreeTypeFont | ImageFont.ImageFont:
    key = (size, bold)
    if key in _FONT_CACHE:
        return _FONT_CACHE[key]
    candidates = [
        "/System/Library/Fonts/Hiragino Sans GB.ttc",
        "/System/Library/Fonts/STHeiti Medium.ttc",
        "/Library/Fonts/Arial Unicode.ttf",
        "C:/Windows/Fonts/msyhbd.ttc" if bold else "C:/Windows/Fonts/msyh.ttc",
        "C:/Windows/Fonts/simhei.ttf",
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
        str(REPO_ROOT.parent / "ParaEngine/paraworld/fonts/DroidSansFallback.ttf"),
    ]
    for cand in candidates:
        p = Path(cand)
        if p.is_file():
            try:
                index = 1 if (bold and cand.endswith("Hiragino Sans GB.ttc")) else 0
                font = ImageFont.truetype(str(p), size=size, index=index)
            except Exception:
                try:
                    font = ImageFont.truetype(str(p), size=size)
                except Exception:
                    continue
            _FONT_CACHE[key] = font
            return font
    fallback = ImageFont.load_default()
    _FONT_CACHE[key] = fallback
    return fallback


def _load_rgb(src: Path | Image.Image, target_size: tuple[int, int] | None = None) -> Image.Image:
    if isinstance(src, Image.Image):
        img = src.convert("RGB")
    else:
        with Image.open(src) as opened:
            img = opened.convert("RGB")
    if target_size and img.size != target_size:
        img = img.resize(target_size, Image.Resampling.LANCZOS)
    w, h = img.size
    ew, eh = w - (w % 2), h - (h % 2)
    if (ew, eh) != (w, h):
        img = img.crop((0, 0, ew, eh))
    return img


def _clean_cjk_text(text: str) -> str:
    """Strip emoji/symbol codepoints unsupported by system CJK TTFs so zero tofu boxes appear."""
    out: list[str] = []
    for ch in text:
        cp = ord(ch)
        if cp in (0xFE0F, 0xFE0E, 0x200D):
            continue
        if cp >= 0x1F000 or (0x2600 <= cp <= 0x27BF):
            continue
        out.append(ch)
    return " ".join("".join(out).split())


def _truncate_to_width(draw: ImageDraw.ImageDraw, text: str, font: ImageFont.ImageFont, max_w: int) -> str:
    text = _clean_cjk_text(text)
    if draw.textlength(text, font=font) <= max_w:
        return text
    ell = "…"
    lo, hi = 0, len(text)
    while lo < hi:
        mid = (lo + hi + 1) // 2
        if draw.textlength(text[:mid] + ell, font=font) <= max_w:
            lo = mid
        else:
            hi = mid - 1
    return text[:lo] + ell


def render_trailer_overlay(
    base_img: Image.Image,
    *,
    badge: str,
    title: str,
    subtitle: str,
    accent: str = "cyan",
    beat_index: int = 0,
    beat_total: int = 1,
    progress: float | None = None,
    callout: CalloutBox | None = None,
    corner: str = "bottom-left",
) -> Image.Image:
    """Apply clean, cinema-style lower-third badge, optional callout ring, and timeline bar."""
    w, h = base_img.size
    scale = h / 720.0
    rgb_accent = ACCENTS.get(accent, ACCENTS["cyan"])

    canvas = base_img.convert("RGBA")
    overlay = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    draw = ImageDraw.Draw(overlay)

    # 1. Optional focus callout ring (never fills the interior, keeping UI crisp)
    if callout is not None:
        c_rgb = ACCENTS.get(callout.accent, rgb_accent)
        x1, y1, x2, y2 = callout.rect
        if callout.normalized:
            px1, py1, px2, py2 = int(x1 * w), int(y1 * h), int(x2 * w), int(y2 * h)
        else:
            px1, py1, px2, py2 = int(x1), int(y1), int(x2), int(y2)
        px1, py1 = max(8, px1), max(8, py1)
        px2, py2 = min(w - 8, px2), min(h - 8, py2)
        if px2 > px1 + 16 and py2 > py1 + 16:
            glow = Image.new("RGBA", (w, h), (0, 0, 0, 0))
            gdraw = ImageDraw.Draw(glow)
            gdraw.rounded_rectangle(
                (px1 - 2, py1 - 2, px2 + 2, py2 + 2),
                radius=max(8, int(10 * scale)),
                outline=(*c_rgb, 190),
                width=max(3, int(4 * scale)),
            )
            glow = glow.filter(ImageFilter.GaussianBlur(radius=max(2, int(4 * scale))))
            overlay = Image.alpha_composite(overlay, glow)
            draw = ImageDraw.Draw(overlay)
            draw.rounded_rectangle(
                (px1, py1, px2, py2),
                radius=max(8, int(10 * scale)),
                outline=(*c_rgb, 245),
                width=max(2, int(2.5 * scale)),
            )
            if callout.label:
                clean_lbl = _clean_cjk_text(callout.label)
                c_font = get_cjk_font(max(13, int(16 * scale)), bold=True)
                tw = int(draw.textlength(clean_lbl, font=c_font))
                pad_x = int(10 * scale)
                tag_h = int(26 * scale)
                tag_w = tw + pad_x * 2
                tx = min(max(8, px1), w - tag_w - 8)
                ty = py1 - tag_h - int(6 * scale)
                if ty < 8:
                    ty = min(h - tag_h - 12, py2 + int(6 * scale))
                draw.rounded_rectangle(
                    (tx, ty, tx + tag_w, ty + tag_h),
                    radius=max(6, int(7 * scale)),
                    fill=(9, 15, 29, 236),
                    outline=(*c_rgb, 235),
                    width=max(1, int(1.5 * scale)),
                )
                draw.text((tx + tag_w // 2, ty + tag_h // 2), clean_lbl, font=c_font, anchor="mm", fill=(248, 250, 252, 255))

    # 2. Compact glassmorphic lower-third / top-left showcase card
    f_badge = get_cjk_font(max(11, int(13 * scale)), bold=True)
    f_title = get_cjk_font(max(16, int(22 * scale)), bold=True)
    f_sub = get_cjk_font(max(13, int(15 * scale)), bold=False)

    margin_x = int(22 * scale)
    margin_y = int(22 * scale)
    max_card_w = int(w * 0.58)
    inner_pad_x = int(16 * scale)
    accent_bar_w = max(4, int(5 * scale))

    title_str = _truncate_to_width(draw, title, f_title, max_card_w - inner_pad_x * 2 - accent_bar_w)
    sub_str = _truncate_to_width(draw, subtitle, f_sub, max_card_w - inner_pad_x * 2 - accent_bar_w)

    badge = _clean_cjk_text(badge)
    badge_tw = int(draw.textlength(badge, font=f_badge)) if badge else 0
    pill_w = badge_tw + int(16 * scale) if badge else 0
    pill_h = int(21 * scale) if badge else 0

    dots_w = beat_total * int(14 * scale) if beat_total > 1 else 0
    top_row_w = pill_w + (int(12 * scale) + dots_w if dots_w else 0)
    content_w = max(
        top_row_w,
        int(draw.textlength(title_str, font=f_title)),
        int(draw.textlength(sub_str, font=f_sub)) if sub_str else 0,
    )
    card_w = min(max_card_w, content_w + inner_pad_x * 2 + accent_bar_w + int(8 * scale))
    card_h = (
        int(12 * scale)
        + (pill_h + int(6 * scale) if badge else 0)
        + int(28 * scale)
        + (int(22 * scale) if sub_str else 0)
        + int(12 * scale)
    )

    if corner == "top-left":
        cx, cy = margin_x, margin_y
    elif corner == "bottom-right":
        cx, cy = w - card_w - margin_x, h - card_h - margin_y
    else:
        cx, cy = margin_x, h - card_h - margin_y

    radius = max(10, int(13 * scale))
    # Subtle drop shadow
    shadow = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    sdraw = ImageDraw.Draw(shadow)
    sdraw.rounded_rectangle((cx + 2, cy + 4, cx + card_w + 2, cy + card_h + 4), radius=radius, fill=(0, 0, 0, 115))
    shadow = shadow.filter(ImageFilter.GaussianBlur(radius=max(3, int(6 * scale))))
    overlay = Image.alpha_composite(overlay, shadow)
    draw = ImageDraw.Draw(overlay)

    # Card body + crisp border + left accent bar
    draw.rounded_rectangle(
        (cx, cy, cx + card_w, cy + card_h),
        radius=radius,
        fill=(10, 17, 32, 206),
        outline=(148, 163, 184, 78),
        width=1,
    )
    draw.rounded_rectangle(
        (cx + int(6 * scale), cy + int(10 * scale), cx + int(6 * scale) + accent_bar_w, cy + card_h - int(10 * scale)),
        radius=max(2, accent_bar_w // 2),
        fill=(*rgb_accent, 255),
    )

    tx = cx + int(6 * scale) + accent_bar_w + int(12 * scale)
    ty = cy + int(11 * scale)

    if badge:
        pill_bg = (
            max(12, int(rgb_accent[0] * 0.20)),
            max(18, int(rgb_accent[1] * 0.20)),
            max(28, int(rgb_accent[2] * 0.22)),
            238,
        )
        pill_fg = (
            min(255, rgb_accent[0] + 55),
            min(255, rgb_accent[1] + 45),
            min(255, rgb_accent[2] + 35),
            255,
        )
        draw.rounded_rectangle(
            (tx, ty, tx + pill_w, ty + pill_h),
            radius=max(5, pill_h // 2),
            fill=pill_bg,
            outline=(*rgb_accent, 215),
            width=1,
        )
        draw.text((tx + pill_w // 2, ty + pill_h // 2), badge, font=f_badge, anchor="mm", fill=pill_fg)
        if beat_total > 1:
            dx = tx + pill_w + int(12 * scale)
            dy = ty + pill_h // 2
            for bi in range(beat_total):
                r = int(4 * scale) if bi == beat_index else int(3 * scale)
                col = (*rgb_accent, 255) if bi == beat_index else (148, 163, 184, 120)
                draw.ellipse((dx - r, dy - r, dx + r, dy + r), fill=col)
                dx += int(12 * scale)
        ty += pill_h + int(6 * scale)

    draw.text((tx, ty), title_str, font=f_title, fill=(248, 250, 252, 255))
    ty += int(27 * scale)
    if sub_str:
        draw.text((tx, ty), sub_str, font=f_sub, fill=(203, 213, 225, 242))

    # 3. Bottom progress bar for animated clips
    if progress is not None:
        p = max(0.0, min(1.0, progress))
        bar_h = max(3, int(4 * scale))
        draw.rectangle((0, h - bar_h, w, h), fill=(15, 23, 42, 165))
        draw.rectangle((0, h - bar_h, int(w * p), h), fill=(*rgb_accent, 245))

    return Image.alpha_composite(canvas, overlay).convert("RGB")


def encode_frames_mp4(frames: Sequence[Image.Image], out_mp4: Path, fps: int = 12) -> Path:
    """Encode RGB PIL frames into a browser-ready H.264 MP4 via ffmpeg or macOS AVFoundation."""
    if not frames:
        raise ValueError("Cannot encode empty frame list")
    out_mp4.parent.mkdir(parents=True, exist_ok=True)
    w, h = frames[0].size
    ew, eh = w - (w % 2), h - (h % 2)
    norm_frames = [f if f.size == (ew, eh) else f.crop((0, 0, ew, eh)) for f in frames]

    ffmpeg = find_ffmpeg()
    if ffmpeg:
        with subprocess.Popen(
            [
                ffmpeg,
                "-loglevel",
                "error",
                "-y",
                "-f",
                "rawvideo",
                "-pix_fmt",
                "rgb24",
                "-s",
                f"{ew}x{eh}",
                "-r",
                str(fps),
                "-i",
                "-",
                "-c:v",
                "libx264",
                "-pix_fmt",
                "yuv420p",
                "-movflags",
                "+faststart",
                str(out_mp4),
            ],
            stdin=subprocess.PIPE,
        ) as proc:
            assert proc.stdin is not None
            for frm in norm_frames:
                proc.stdin.write(frm.tobytes())
            proc.stdin.close()
            if proc.wait() != 0:
                raise RuntimeError(f"ffmpeg failed encoding {out_mp4}")
        return out_mp4

    mac_encoder = ensure_mac_swift_tool(REPO_ROOT / "tests/paracraft/encode-mp4-mac.swift", "encode-mp4-mac")
    if not mac_encoder:
        raise RuntimeError("Neither ffmpeg nor macOS swiftc AVFoundation encoder is available")

    tmp_dir = out_mp4.parent / f".tmp_mp4_{out_mp4.stem}"
    if tmp_dir.exists():
        shutil.rmtree(tmp_dir, ignore_errors=True)
    tmp_dir.mkdir(parents=True, exist_ok=True)
    try:
        jpgs: list[str] = []
        for idx, frm in enumerate(norm_frames):
            jp = tmp_dir / f"f_{idx:04d}.jpg"
            frm.save(jp, "JPEG", quality=92)
            jpgs.append(str(jp))
        proc = subprocess.run(
            [str(mac_encoder), "encode", str(fps), str(out_mp4), *jpgs],
            capture_output=True,
            text=True,
            check=False,
        )
        if proc.returncode != 0 or not out_mp4.is_file():
            raise RuntimeError(f"encode-mp4-mac failed: {proc.stderr[-500:]}")
    finally:
        shutil.rmtree(tmp_dir, ignore_errors=True)
    return out_mp4


def encode_animated_webp(
    frames: Sequence[Image.Image],
    out_webp: Path,
    fps: int = 10,
    size: tuple[int, int] = (960, 540),
    quality: int = 80,
) -> Path:
    """Save a smooth, looping multi-frame animated WebP for instant inline preview."""
    if not frames:
        raise ValueError("Cannot encode empty animated WebP")
    out_webp.parent.mkdir(parents=True, exist_ok=True)
    resized = [f.resize(size, Image.Resampling.LANCZOS) if f.size != size else f for f in frames]
    duration_ms = max(40, int(round(1000.0 / fps)))
    resized[0].save(
        out_webp,
        "WEBP",
        save_all=True,
        append_images=resized[1:],
        duration=duration_ms,
        loop=0,
        quality=quality,
        method=4,
    )
    return out_webp


def compose_trailer_clip(
    beats: Sequence[TrailerBeat],
    *,
    out_mp4: Path | None = None,
    out_anim_webp: Path | None = None,
    mp4_size: tuple[int, int] = (1280, 720),
    webp_size: tuple[int, int] = (960, 540),
    fps: int = 12,
    repeat_each: int = 3,
    crossfade_frames: int = 4,
    webp_stride: int = 3,
    corner: str = "bottom-left",
) -> dict[str, Path]:
    """Build a polished trailer clip (MP4 + looping animated WebP) from structured story beats."""
    if not beats:
        raise ValueError("At least one TrailerBeat is required")

    rendered_beats: list[list[Image.Image]] = []
    beat_total = len(beats)
    rep = max(1, repeat_each)

    expanded_beats: list[tuple[TrailerBeat, list[Image.Image]]] = []
    for beat in beats:
        if not beat.frames:
            continue
        raw_seq = [_load_rgb(f, mp4_size) for f in beat.frames]
        seq: list[Image.Image] = []
        for idx_f, frm in enumerate(raw_seq):
            for sub in range(rep):
                if sub == rep - 1 and idx_f + 1 < len(raw_seq) and rep >= 3:
                    seq.append(Image.blend(frm, raw_seq[idx_f + 1], 0.38))
                else:
                    seq.append(frm)
        for _ in range(max(0, beat.hold_frames) * rep):
            seq.append(raw_seq[-1].copy())
        expanded_beats.append((beat, seq))

    total_raw = sum(len(seq) for _, seq in expanded_beats)
    cursor = 0

    for b_idx, (beat, seq) in enumerate(expanded_beats):
        decorated: list[Image.Image] = []
        for f in seq:
            prog = cursor / max(1, total_raw - 1)
            decorated.append(
                render_trailer_overlay(
                    f,
                    badge=beat.badge,
                    title=beat.title,
                    subtitle=beat.subtitle,
                    accent=beat.accent,
                    beat_index=b_idx,
                    beat_total=beat_total,
                    progress=prog,
                    callout=beat.callout,
                    corner=corner,
                )
            )
            cursor += 1
        rendered_beats.append(decorated)

    final_frames: list[Image.Image] = []
    for idx, seq in enumerate(rendered_beats):
        if idx == 0:
            final_frames.extend(seq)
            continue
        cf = min(crossfade_frames, len(final_frames) // 2, len(seq) // 2)
        if cf > 0:
            tail = final_frames[-cf:]
            final_frames = final_frames[:-cf]
            head = seq[:cf]
            for i in range(cf):
                alpha = (i + 1) / (cf + 1)
                final_frames.append(Image.blend(tail[i], head[i], alpha))
            final_frames.extend(seq[cf:])
        else:
            final_frames.extend(seq)

    outputs: dict[str, Path] = {}
    if out_mp4 is not None:
        outputs["mp4"] = encode_frames_mp4(final_frames, out_mp4, fps=fps)
    if out_anim_webp is not None:
        sampled = final_frames[:: max(1, webp_stride)]
        if final_frames[-1] is not sampled[-1]:
            sampled.append(final_frames[-1])
        outputs["anim_webp"] = encode_animated_webp(
            sampled,
            out_anim_webp,
            fps=max(4, fps // max(1, webp_stride)),
            size=webp_size,
        )
    return outputs


def compose_annotated_still(
    src: Path | Image.Image,
    out_webp: Path,
    *,
    badge: str,
    title: str,
    subtitle: str,
    accent: str = "cyan",
    callout: CalloutBox | None = None,
    corner: str = "bottom-left",
    size: tuple[int, int] = (1280, 720),
    quality: int = 88,
) -> Path:
    """Create a crisp trailer-annotated HD WebP still."""
    base = _load_rgb(src, size)
    annotated = render_trailer_overlay(
        base,
        badge=badge,
        title=title,
        subtitle=subtitle,
        accent=accent,
        beat_index=0,
        beat_total=1,
        progress=None,
        callout=callout,
        corner=corner,
    )
    out_webp.parent.mkdir(parents=True, exist_ok=True)
    annotated.save(out_webp, "WEBP", quality=quality, method=4)
    return out_webp


def compose_sliding_wipe(
    img_a: Path | Image.Image,
    img_b: Path | Image.Image,
    *,
    label_a: str,
    label_b: str,
    badge: str,
    title: str,
    subtitle: str,
    accent: str = "cyan",
    out_still_webp: Path | None = None,
    out_anim_webp: Path | None = None,
    out_mp4: Path | None = None,
    size: tuple[int, int] = (1280, 720),
    webp_size: tuple[int, int] = (960, 540),
) -> dict[str, Path]:
    """Generate a trailer-style Before/After or State-A/State-B split card and animated wipe."""
    a = _load_rgb(img_a, size)
    b = _load_rgb(img_b, size)
    w, h = size
    scale = h / 720.0
    rgb_accent = ACCENTS.get(accent, ACCENTS["cyan"])
    f_tag = get_cjk_font(max(13, int(16 * scale)), bold=True)

    def _make_split(split_ratio: float, prog: float | None) -> Image.Image:
        sx = max(24, min(w - 24, int(w * split_ratio)))
        comp = b.copy()
        comp.paste(a.crop((0, 0, sx, h)), (0, 0))
        rgba = comp.convert("RGBA")
        ov = Image.new("RGBA", (w, h), (0, 0, 0, 0))
        d = ImageDraw.Draw(ov)
        # Glowing vertical divider line + geometric chevron handle circle
        d.line([(sx, 0), (sx, h)], fill=(*rgb_accent, 245), width=max(2, int(3 * scale)))
        hy = int(h * 0.44)
        hr = max(14, int(19 * scale))
        d.ellipse((sx - hr, hy - hr, sx + hr, hy + hr), fill=(10, 17, 32, 235), outline=(*rgb_accent, 255), width=2)
        aw, ah = max(4, int(5 * scale)), max(5, int(6 * scale))
        gap = max(3, int(4 * scale))
        d.polygon([(sx - gap - aw, hy), (sx - gap, hy - ah), (sx - gap, hy + ah)], fill=(248, 250, 252, 255))
        d.polygon([(sx + gap + aw, hy), (sx + gap, hy - ah), (sx + gap, hy + ah)], fill=(248, 250, 252, 255))

        # Top-left and top-right comparison pills
        for raw_text, is_left in ((label_a, True), (label_b, False)):
            text = _clean_cjk_text(raw_text)
            tw = int(d.textlength(text, font=f_tag))
            pw, ph = tw + int(24 * scale), int(30 * scale)
            px = int(20 * scale) if is_left else (w - pw - int(20 * scale))
            py = int(18 * scale)
            d.rounded_rectangle(
                (px, py, px + pw, py + ph),
                radius=ph // 2,
                fill=(10, 17, 32, 232),
                outline=(*rgb_accent, 220) if not is_left else (148, 163, 184, 170),
                width=1,
            )
            d.text((px + pw // 2, py + ph // 2), text, font=f_tag, anchor="mm", fill=(248, 250, 252, 255))

        merged = Image.alpha_composite(rgba, ov).convert("RGB")
        return render_trailer_overlay(
            merged,
            badge=badge,
            title=title,
            subtitle=subtitle,
            accent=accent,
            progress=prog,
            corner="bottom-left",
        )

    outputs: dict[str, Path] = {}
    if out_still_webp is not None:
        out_still_webp.parent.mkdir(parents=True, exist_ok=True)
        _make_split(0.50, None).save(out_still_webp, "WEBP", quality=88, method=4)
        outputs["still_webp"] = out_still_webp

    if out_anim_webp is not None or out_mp4 is not None:
        # Smooth sweep: 0.82 -> 0.18 -> 0.50 -> 0.82 (seamless loop!)
        ratios = [
            0.82, 0.82, 0.74, 0.64, 0.52, 0.40, 0.28, 0.18, 0.18, 0.18,
            0.28, 0.40, 0.50, 0.50, 0.62, 0.74, 0.82,
        ]
        frames = [_make_split(r, i / max(1, len(ratios) - 1)) for i, r in enumerate(ratios)]
        if out_mp4 is not None:
            outputs["mp4"] = encode_frames_mp4(frames, out_mp4, fps=8)
        if out_anim_webp is not None:
            outputs["anim_webp"] = encode_animated_webp(frames, out_anim_webp, fps=8, size=webp_size)
    return outputs
