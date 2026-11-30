#!/usr/bin/env python3
"""Exploratory mutation / diversity profile generator for Paracraft QA.

Simulates a thoughtful human QA engineer: keeps the core baseline invariant
while rotating locale, UI skin, block build pattern, vehicle recipe, weather
sequence, code script motion, emoji/CJK text probes, and negative boundary
cases across rounds so consecutive runs explore different states.
"""
from __future__ import annotations

from typing import Any


LOCALES = ("zh-CN", "en")

SKINS = ("dark", "light", "warm")

BLOCK_PATTERNS = (
    {"name": "quartz-pillar", "block_id": 10, "accent_id": 62, "shape": "pillar", "label_zh": "彩色方柱与台阶", "label_en": "Colored pillar & steps"},
    {"name": "brick-arch", "block_id": 62, "accent_id": 10, "shape": "arch", "label_zh": "红砖拱门结构", "label_en": "Brick archway"},
    {"name": "checker-platform", "block_id": 10, "accent_id": 51, "shape": "checker", "label_zh": "双色棋盘平台", "label_en": "Checkerboard platform"},
    {"name": "l-tower", "block_id": 51, "accent_id": 10, "shape": "tower", "label_zh": "L型瞭望塔", "label_en": "L-shaped watchtower"},
)

VEHICLE_RECIPES = (
    {"category": "cars", "name": "sports_car", "label_zh": "跑车 (cars)", "label_en": "Sports Car (cars)"},
    {"category": "bikes", "name": "motorbike", "label_zh": "摩托车 (bikes)", "label_en": "Motorbike (bikes)"},
    {"category": "aircraft", "name": "plane", "label_zh": "固定翼飞机 (aircraft)", "label_en": "Aircraft (aircraft)"},
    {"category": "ships", "name": "speedboat", "label_zh": "快艇 (ships)", "label_en": "Speedboat (ships)"},
)

WEATHER_CYCLES = (
    {"id": "clear-rain-sunset", "times": (0.25, 0.55, 0.85), "rain": (0.0, 0.85, 0.2), "label_zh": "晴天 → 大雨湿润 → 黄昏", "label_en": "Clear → Heavy Rain → Sunset"},
    {"id": "dawn-snow-night", "times": (0.15, 0.50, 0.95), "rain": (0.0, 0.6, 0.0), "label_zh": "黎明 → 降水 → 夜晚光照", "label_en": "Dawn → Precipitation → Night"},
    {"id": "noon-storm-clear", "times": (0.40, 0.65, 0.30), "rain": (0.0, 1.0, 0.0), "label_zh": "正午 → 暴雨 → 放晴", "label_en": "Noon → Storm → Clear"},
)

EMOJI_I18N_PROBES = (
    "🚀 Paracraft QA 创作测试 ✨ 中文/English 123 🎉",
    "🚗 载具物理 & 🌧️ 天气湿润测试 — Emoji 🎨🔥✅",
    "🎬 电影时间轴 Timeline & 💻 CodeBlock 回归 🧪🌟",
)

BMAX_RENDER_MODES = (
    {"mode": 0, "name": "default_voxel"},
    {"mode": 1, "name": "smooth_surface"},
    {"mode": 2, "name": "beveled_voxel"},
)

NEGATIVE_PROBES = (
    ("invalid_lua_syntax", "CodeBlock 语法错误拦截 (缺少右括号)"),
    ("unknown_slash_cmd", "未知斜杠命令错误反馈 (/qa_nonexistent_cmd_999)"),
    ("physics_min_y_drop", "PhysicsMinY 坠落刚体自动卸载边界"),
    ("untranslated_ui_scan", "MCML2 界面未翻译文案自动扫描"),
)


def build_diversity_profile(round_num: int, force_locale: str | None = None) -> dict[str, Any]:
    idx = max(0, round_num - 1)
    locale = force_locale if force_locale in LOCALES else LOCALES[idx % len(LOCALES)]
    primary_skin = SKINS[idx % len(SKINS)]
    skin_sequence = [SKINS[(idx + i) % len(SKINS)] for i in range(len(SKINS))]
    block_pattern = BLOCK_PATTERNS[idx % len(BLOCK_PATTERNS)]
    vehicle = VEHICLE_RECIPES[idx % len(VEHICLE_RECIPES)]
    weather = WEATHER_CYCLES[idx % len(WEATHER_CYCLES)]
    emoji_probe = EMOJI_I18N_PROBES[idx % len(EMOJI_I18N_PROBES)]
    bmax_mode = BMAX_RENDER_MODES[idx % len(BMAX_RENDER_MODES)]
    # Pick 3 negative probes rotating across rounds, always including untranslated scan
    rot_neg = [NEGATIVE_PROBES[(idx + i) % (len(NEGATIVE_PROBES) - 1)] for i in range(2)]
    neg_probes = [dict(id=k, desc=v) for k, v in (*rot_neg, NEGATIVE_PROBES[-1])]

    return {
        "round": round_num,
        "seed": f"qa-r{round_num:03d}-{locale}",
        "locale": locale,
        "primary_skin": primary_skin,
        "skin_sequence": skin_sequence,
        "block_pattern": block_pattern,
        "vehicle_recipe": vehicle["name"],
        "vehicle_detail": vehicle,
        "weather_cycle": weather["id"],
        "weather_detail": weather,
        "emoji_probe": emoji_probe,
        "bmax_render_mode": bmax_mode,
        "negative_probes": neg_probes,
    }


if __name__ == "__main__":
    import json
    for r in (1, 2, 3):
        print(f"--- Round {r} ---")
        print(json.dumps(build_diversity_profile(r), ensure_ascii=False, indent=2))
