#!/usr/bin/env python3
"""Exploratory mutation & anthropomorphic diversity generator for Paracraft QA.

Models a smart human E2E developer-QA engineer across non-daily release cycles:
- White-box baseline (`CTest` + boot/save invariants) stays deterministic every round.
- E2E user simulation rotates **target platform × locale** orthogonally (e.g. today
  Simplified Chinese Android, tomorrow English WebParacraft WASM, the day after
  Chinese Windows / macOS Metal & OpenGL), cycles all 18 built-in MCML2 skins,
  varies scenic stages, camera framing, and creative user personas, and avoids
  repeating the previous round's visual setup so the daily "QA Moments" feed stays
  fresh while surfacing cross-platform and i18n bugs.
"""
from __future__ import annotations

from typing import Any


LOCALES = ("zh-CN", "en")

# Prime length (5) coprime with len(LOCALES) (2) -> traverses all 5 * 2 = 10
# (platform, locale) pairs across 10 rounds without parity lockstep.
PLATFORM_TARGETS = (
    {
        "id": "mobile-android",
        "label_zh": "Android 触控版 / 模拟器",
        "label_en": "Android Touch / Emulator",
        "host_fallbacks": ("web-wasm", "desktop-macos", "desktop-windows"),
    },
    {
        "id": "web-wasm",
        "label_zh": "WebParacraft 网页版 (WASM / WebGL2)",
        "label_en": "WebParacraft Browser (WASM / WebGL2)",
        "host_fallbacks": ("desktop-macos", "desktop-windows"),
    },
    {
        "id": "desktop-windows",
        "label_zh": "Windows 原生桌面版",
        "label_en": "Windows Native Desktop",
        "host_fallbacks": ("desktop-macos", "web-wasm"),
    },
    {
        "id": "desktop-macos",
        "label_zh": "macOS 原生桌面版 (Metal / OpenGL)",
        "label_en": "macOS Native Desktop (Metal / OpenGL)",
        "host_fallbacks": ("desktop-windows", "web-wasm"),
    },
    {
        "id": "mobile-ios",
        "label_zh": "iOS 模拟器版 (Metal 触控)",
        "label_en": "iOS Simulator (Metal Touch)",
        "host_fallbacks": ("web-wasm", "desktop-macos"),
    },
)

# All 18 built-in MCML v2 skins registered in UISkinManager.lua
SKINS = (
    "graphite",
    "dark",
    "light",
    "warm",
    "nordic",
    "tidepool",
    "afterglow",
    "moss",
    "mesa",
    "amethyst",
    "cyber",
    "arcade",
    "berrybeat",
    "rally",
    "matcha",
    "sakura",
    "cloud",
    "latte",
)

SCENIC_STAGES = (
    {
        "id": "lakeside-pavilion",
        "label_zh": "湖畔庭院与倒影水景",
        "label_en": "Lakeside Pavilion & Water Reflections",
    },
    {
        "id": "coastal-parkour-bay",
        "label_zh": "海湾高空跑酷机关赛道",
        "label_en": "Coastal Sky-Parkour Contraption Bay",
    },
    {
        "id": "alpine-ecopark",
        "label_zh": "高山自然群落与生态林",
        "label_en": "Alpine Nature V2 Eco-Park",
    },
    {
        "id": "neon-cyber-plaza",
        "label_zh": "霓虹创客工坊广场",
        "label_en": "Neon Creator Workshop Plaza",
    },
    {
        "id": "grand-lecture-hall",
        "label_zh": "时空智者讲堂与作品展馆",
        "label_en": "Digital Human Lecture Hall & Gallery",
    },
)

CAMERA_STYLES = (
    {
        "id": "aerial-establish-to-ui",
        "label_zh": "高空俯瞰推镜 + 界面特写",
        "label_en": "Aerial Establishing Push-In + UI Close-Up",
    },
    {
        "id": "third-person-tracking",
        "label_zh": "第三人称动态跟拍 + 滑窗对比",
        "label_en": "Third-Person Action Tracking + Sliding Wipe",
    },
    {
        "id": "low-angle-hero-orbit",
        "label_zh": "低机位仰拍环绕 + 循环动态 WebP",
        "label_en": "Low-Angle Hero Orbit + Looping WebP",
    },
    {
        "id": "workbench-macro-transition",
        "label_zh": "工作台微距分镜 + 前后态对比",
        "label_en": "Workbench Macro + Before/After Transition",
    },
)

USER_PERSONAS = (
    {
        "id": "curious-newcomer",
        "label_zh": "好奇新手玩家（爱点陌生入口、试空输入与撤销重做）",
        "label_en": "Curious Newcomer (clicks unfamiliar menus, tests blank inputs & undo/redo)",
    },
    {
        "id": "world-architect",
        "label_zh": "建筑与环境创作者（偏爱地形画笔、BMax 模型、光影天气与换肤）",
        "label_en": "World Architect (combines terrain brush, BMax props, lighting & skins)",
    },
    {
        "id": "stem-teacher",
        "label_zh": "玩学课程教师（串联代码方块、电影运镜与数字人导师做课堂演示）",
        "label_en": "STEM Course Teacher (chains CodeBlock, Movie timeline & AI mentors)",
    },
    {
        "id": "contraption-designer",
        "label_zh": "物理机关与载具极客（热衷改参数、搭车壳、摆连续机关测碰撞边界）",
        "label_en": "Physics & Vehicle Geek (tunes chassis/contraptions and stress-tests collisions)",
    },
    {
        "id": "bilingual-explorer",
        "label_zh": "跨端双语探索者（混输中英 Emoji、切窗口比例、保存重开验持久化）",
        "label_en": "Cross-Platform Bilingual Explorer (mixed CJK/EN/Emoji input, resize & persistence)",
    },
)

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
    ("invalid_lua_syntax", "CodeBlock NPL 语法错误拦截 (缺少右括号)"),
    ("unknown_slash_cmd", "未知斜杠命令错误反馈 (/qa_nonexistent_cmd_999)"),
    ("physics_min_y_drop", "PhysicsMinY 坠落刚体自动卸载边界"),
    ("untranslated_ui_scan", "MCML2 界面未翻译文案自动扫描"),
)


def _pick_avoiding_immediate_repeat(
    items: tuple[Any, ...],
    start_idx: int,
    key_fn: Any,
    avoid_value: Any,
) -> Any:
    chosen = items[start_idx % len(items)]
    if avoid_value is not None and len(items) > 1 and key_fn(chosen) == avoid_value:
        chosen = items[(start_idx + 1) % len(items)]
    return chosen


def build_diversity_profile(
    round_num: int,
    force_locale: str | None = None,
    force_platform: str | None = None,
    recent_history: list[dict[str, Any]] | None = None,
) -> dict[str, Any]:
    idx = max(0, round_num - 1)
    prev = recent_history[-1] if recent_history else {}

    # 1. Locale rotation (avoid repeating last round when not explicitly forced)
    if force_locale in LOCALES:
        locale = force_locale
    else:
        locale = _pick_avoiding_immediate_repeat(
            LOCALES, idx, lambda x: x, prev.get("locale")
        )

    # 2. Orthogonal target-platform rotation across non-daily release days
    valid_platforms = {p["id"]: p for p in PLATFORM_TARGETS}
    if force_platform in valid_platforms:
        platform_detail = valid_platforms[force_platform]
    else:
        platform_detail = _pick_avoiding_immediate_repeat(
            PLATFORM_TARGETS, idx, lambda p: p["id"], prev.get("platform_target")
        )

    # 3. 18-skin rotation: step by 3 + parity shift so each round gets 3 fresh skins
    skin_base = (idx * 3 + idx // 2) % len(SKINS)
    if prev.get("primary_skin") == SKINS[skin_base]:
        skin_base = (skin_base + 3) % len(SKINS)
    primary_skin = SKINS[skin_base]
    skin_sequence = [SKINS[(skin_base + i) % len(SKINS)] for i in range(3)]

    # 4. Parity-decoupled indices (`idx + idx // 2`) so length-4 tuples cross freely with 2 locales
    parity_free_idx = idx + (idx // 2)
    block_pattern = _pick_avoiding_immediate_repeat(
        BLOCK_PATTERNS,
        parity_free_idx,
        lambda b: b["name"],
        (prev.get("block_pattern") or {}).get("name") if isinstance(prev.get("block_pattern"), dict) else None,
    )
    vehicle = _pick_avoiding_immediate_repeat(
        VEHICLE_RECIPES,
        parity_free_idx + 1,
        lambda v: v["name"],
        prev.get("vehicle_recipe"),
    )
    weather = _pick_avoiding_immediate_repeat(
        WEATHER_CYCLES,
        idx,
        lambda w: w["id"],
        prev.get("weather_cycle"),
    )

    # 5. "QA Moments" visual freshness: scenic stage, camera style, and creative E2E persona
    scenic_stage = _pick_avoiding_immediate_repeat(
        SCENIC_STAGES,
        idx * 2,
        lambda s: s["id"],
        prev.get("scenic_stage"),
    )
    camera_style = _pick_avoiding_immediate_repeat(
        CAMERA_STYLES,
        parity_free_idx,
        lambda c: c["id"],
        prev.get("camera_style"),
    )
    persona = _pick_avoiding_immediate_repeat(
        USER_PERSONAS,
        idx * 2 + 1,
        lambda u: u["id"],
        prev.get("user_persona"),
    )

    emoji_probe = EMOJI_I18N_PROBES[idx % len(EMOJI_I18N_PROBES)]
    bmax_mode = BMAX_RENDER_MODES[idx % len(BMAX_RENDER_MODES)]
    # Pick 3 negative probes rotating across rounds, always including untranslated scan
    rot_neg = [NEGATIVE_PROBES[(idx + i) % (len(NEGATIVE_PROBES) - 1)] for i in range(2)]
    neg_probes = [dict(id=k, desc=v) for k, v in (*rot_neg, NEGATIVE_PROBES[-1])]

    return {
        "round": round_num,
        "seed": f"qa-r{round_num:03d}-{platform_detail['id']}-{locale}",
        "locale": locale,
        "platform_target": platform_detail["id"],
        "platform_detail": platform_detail,
        "primary_skin": primary_skin,
        "skin_sequence": skin_sequence,
        "scenic_stage": scenic_stage["id"],
        "scenic_stage_detail": scenic_stage,
        "camera_style": camera_style["id"],
        "camera_style_detail": camera_style,
        "user_persona": persona["id"],
        "user_persona_detail": persona,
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

    history: list[dict[str, Any]] = []
    for r in range(1, 7):
        prof = build_diversity_profile(r, recent_history=history)
        history.append(prof)
        print(f"--- Round {r} ({prof['platform_target']} × {prof['locale']}) ---")
        print(json.dumps(prof, ensure_ascii=False, indent=2))
