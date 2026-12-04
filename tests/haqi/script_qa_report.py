"""Build the local round index from one Haqi browser check's evidence."""

from html import escape
from pathlib import Path


SCENES = (
    ("出生点", "spawn", "HAQI_TEST_SPAWN", "点击本地登录按钮进入哈奇镇。观察广场和附近陪测角色。"),
    ("火系训练", "fire", "HAQI_TEST_FIRE_COMPLETE hp=75", "点击训练按钮。截图显示施放过程，日志记录本地训练目标 HP。"),
    ("米歇尔商店", "merchant", "CHECK shop", "点击导航，再点击人物。观察 NPC 商店的商品列表。"),
    ("背包页签", "bag", "CHECK bag_open", "按 Esc 关闭商店，按 B 打开装备窗口，再点击背包页签。"),
)


def write_report(output, passed, sources):
    output = Path(output)
    log_file = output / "engine.log"
    log = log_file.read_text(encoding="utf-8", errors="replace") if log_file.exists() else ""
    parts = [
        '<!doctype html><html lang="zh-CN"><meta charset="utf-8">',
        '<title>魔法哈奇 NPL 脚本 QA</title><style>body{font:17px/1.65 system-ui;'
        'max-width:920px;margin:32px auto;padding:0 20px}img,video{width:100%}'
        'code{overflow-wrap:anywhere}</style><main>',
        '<h1>魔法哈奇 NPL 脚本 QA</h1>',
        f'<p>轮次 {escape(output.name)} · kids · Chrome 离线哈奇镇 · '
        f'{"回归通过" if passed else "回归未完成或失败"}</p>',
        '<h2>玩家步骤与实机证据</h2>',
    ]
    for title, stem, marker, instruction in SCENES:
        parts.append(f'<h3>{title}</h3><p>{instruction}</p>')
        parts.append(f'<p>观察标记 <code>{escape(marker)}</code> · '
                     f'{"已记录" if marker in log else "待验证"}</p>')
        if (output / (stem + ".png")).is_file():
            parts.append(f'<img loading="lazy" alt="{title}" src="{stem}.png">')
    if (output / "walkthrough.webm").is_file():
        parts.append('<h2>连续操作录像</h2><video controls preload="metadata" '
                     'src="walkthrough.webm"></video>')
    parts.append('<h2>任务状态与覆盖边界</h2><p>任务 63014 通过 NPL 观察器调用接受和放弃。'
                 '自动化另查刷新后恢复、新会话清空及持续在线。任务面板按钮、'
                 '真实账号、多人同步、交易与奖励结算仍需独立走查。</p>')
    for marker in ("CHECK quest3", "CHECK quest5", "CHECK stable"):
        parts.append(f'<p><code>{marker}</code> · {"已记录" if marker in log else "待验证"}</p>')
    parts.append('<h2>本地 NPL 脚本</h2><p>主循环取自本地并接入离线服务。'
                 '以下是浏览器请求的附加脚本，其他游戏脚本可来自包。文件哈希用于复核版本。</p>')
    for name, evidence in sources.items():
        status = "已供应" if evidence["served"] else "未请求"
        parts.append(f'<p>{escape(name)} · {status}<br><code>{evidence["sha256"]}</code></p>')
    parts.append('</main></html>')
    (output / "report.html").write_text("\n".join(parts), encoding="utf-8")
