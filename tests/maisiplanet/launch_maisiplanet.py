"""Open Maisi Planet or smoke-test its public site and guest encyclopedia."""

import argparse
import os
from pathlib import Path
import subprocess
import sys
import webbrowser


REPO = Path(__file__).resolve().parents[2]
OUTPUT = REPO / "build" / "maisiplanet"
HOME = "https://xq.maseai.com/"
PROXY = "https://keepwork.com/public/resource/miniGameProxy.html?projectPath=maisi/maisi/webgames/data&gameName="
LOGIN = PROXY + "ms_games_login&orientation=landscape"
WIKI = PROXY + "wiki_dashboard"


def check_home(page):
    page.goto(HOME, wait_until="domcontentloaded")
    front = page.frame_locator("#proxy-iframe")
    front.get_by_role("heading", name="麦思星球", exact=True).first.wait_for()
    page.locator("#loading").wait_for(state="hidden")
    front.locator("button.download-btn").first.click()
    drawer = front.frame_locator("#downloadDrawer iframe")
    for name in ("iOS版本", "Android版本"):
        drawer.get_by_role("heading", name=name, exact=True).wait_for()


def check_wiki(page):
    page.goto(WIKI, wait_until="domcontentloaded")
    wiki = page.frame_locator("#gameIframe")
    # A fresh guest should see a question and be able to select it.
    card = wiki.locator("#unexplored-questions .question-card").first
    card.wait_for()
    wiki.locator("#start-learning").wait_for(state="hidden")
    card.click()
    wiki.locator("#start-learning").wait_for()
    title = wiki.locator("#modal-question").inner_text().strip()
    if not title or title not in card.inner_text():
        raise RuntimeError("Selected card and conversation topic differ")


def check_public():
    from playwright.sync_api import sync_playwright

    OUTPUT.mkdir(parents=True, exist_ok=True)
    failed = False
    with sync_playwright() as pw:
        browser = pw.chromium.launch(executable_path=os.getenv("CHROMIUM_PATH"))
        for name, check in (("homepage", check_home), ("wiki", check_wiki)):
            page = browser.new_page(locale="zh-CN", accept_downloads=False)
            try:
                check(page)
                print(f"PASS {name}")
            except Exception as exc:
                failed = True
                print(f"FAIL {name}: {exc}", file=sys.stderr)
            finally:
                page.screenshot(path=OUTPUT / f"{name}.png")
                page.close()
        browser.close()
    print(f"Screenshots: {OUTPUT}")
    return int(failed)


def check_local(root):
    cases = root.resolve() / "maisi/maisi/功能测试记录/麦思星球-抱抱龙百科/测试Case"
    scripts = [cases / name for name in ("wiki.py", "feedback.py")]
    for script in scripts:
        if not script.is_file():
            sys.exit(f"Missing {script}. Check --maisi-root or run --check for the public site.")
    OUTPUT.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, WIKI_SHOTS=str(OUTPUT), PYTHONUTF8="1")
    for script in scripts:
        result = subprocess.run([sys.executable, str(script)], cwd=cases.parent, env=env)
        if result.returncode:
            return result.returncode
    print(f"Screenshots: {OUTPUT}")
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--login", action="store_true", help="Open the App login page")
    mode.add_argument("--wiki", action="store_true", help="Open the guest encyclopedia")
    mode.add_argument("--check", action="store_true", help="Check the deployed site and encyclopedia")
    mode.add_argument("--check-local", action="store_true", help="Run the sibling Maisi browser tests")
    parser.add_argument("--maisi-root", type=Path, default=REPO.parent / "maisi",
                        help="Maisi repository checkout for --check-local")
    args = parser.parse_args()
    if args.check:
        return check_public()
    if args.check_local:
        return check_local(args.maisi_root)
    url = LOGIN if args.login else WIKI if args.wiki else HOME
    print(url)
    return 0 if webbrowser.open(url) else 1


if __name__ == "__main__":
    sys.exit(main())
