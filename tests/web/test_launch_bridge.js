// With playwright-core and Chromium installed: node --test tests/web/test_launch_bridge.js
const {test, before, after} = require("node:test");
const assert = require("node:assert/strict");
const {chromium} = require("playwright-core");

let browser;
before(async () => { browser = await chromium.launch(); });
after(async () => { await browser?.close(); });

// Run the browser side of the NPL bridge without starting the WebAssembly client.
async function shell(t, query) {
    const page = await browser.newPage({viewport: {width: 801, height: 603}, deviceScaleFactor: 3});
    const errors = [];
    page.on("pageerror", error => errors.push(error.message));
    t.after(async () => {
        await page.close();
        assert.deepEqual(errors, []);
    });
    await page.route("**/*", route => route.fulfill({
        contentType: "text/html",
        body: '<!doctype html><canvas id="canvas"></canvas><input id="input"><button id="fullScreenBtn"></button>'
    }));
    await page.goto("https://paracraft.test/keepwork/local.html?" + query);
    await page.evaluate(() => {
        const handlers = new Map();
        window.isLoading = () => ({});
        window.EmscriptenInstanceApi = {
            OnMsg(name, fn) { handlers.set(name, fn); }
        };
        window.request = (name, data) => new Promise((resolve, reject) => {
            const timer = setTimeout(() => reject(Error("No reply to " + name)), 2000);
            window.EmscriptenInstanceApi.SendMsg = (reply, result, id) => {
                clearTimeout(timer);
                if (reply !== name + "Reply" || id !== 37) reject(Error("Unexpected reply " + reply + " " + id));
                else resolve(result);
            };
            handlers.get(name)(data, 37);
        });
    });
    for (const file of ["index.js", "emscripten_api.js"]) {
        await page.addScriptTag({path: require.resolve("../../web/src/" + file)});
    }
    return page;
}

test("launch parameters exclude private query values and preserve decoded game options", async t => {
    const params = {pid: "530", mode: "race", level: "1", track: "赛道 A", seed: "0",
        phys: "1", zone: "2", maxDpr: "1.5", ai: "0", group: "a+b"};
    const page = await shell(t, new URLSearchParams({...params, token: "private", searchroot: "local",
        cmdline: "debug", extra: "unused"}));
    assert.deepEqual(await page.evaluate(() => window.request("GetLaunchParams", {})),
        {params, dpr: 1.5, rawDpr: 3, touch: false});
});

test("runtime DPR resizes the canvas without changing layout or overriding the URL cap", async t => {
    const page = await shell(t, "maxdpr=1.5");
    for (const [maxDpr, expected] of [[undefined, 1.5], [0.5, 0.5], [4, 1.5], [1, 1], [null, 1.5], [0.1, 1.5]]) {
        const state = await page.evaluate(async limit => {
            const reply = limit === undefined ? null : await window.request("SetMaxDpr", {maxDpr: limit});
            const {dpr, rawDpr} = await window.request("GetLaunchParams", {});
            if (reply && reply.dpr !== dpr) throw Error("Inconsistent DPR reply");
            const c = document.getElementById("canvas");
            return [dpr, rawDpr, c.width, c.height, c.clientWidth, c.clientHeight];
        }, maxDpr);
        assert.deepEqual(state, [expected, 3, Math.ceil(801 * expected), Math.ceil(603 * expected), 801, 603]);
    }
});

test("a positioned WebView follows canvas scaling without a second position message", async t => {
    const page = await shell(t, "maxDpr=1.5");
    await page.addScriptTag({path: require.resolve("../../web/src/webview.js")});
    const positions = await page.evaluate(async () => {
        WebViewInstance.OnMsg({cmd: "Show", visible: true, x: 30, y: 60, width: 300, height: 150});
        const style = document.getElementById("webview").style;
        const rect = () => [style.left, style.top, style.width, style.height];
        const before = rect();
        await window.request("SetMaxDpr", {maxDpr: 1});
        return [before, rect()];
    });
    assert.deepEqual(positions, [["20px", "40px", "200px", "100px"], ["30px", "60px", "300px", "150px"]]);
});

test("a DPR change preserves text input and leaves an active XR framebuffer alone", async t => {
    const page = await shell(t, "maxDpr=1.5");
    const state = await page.evaluate(async () => {
        Module.StartTextInput(120);
        await window.request("SetMaxDpr", {maxDpr: 1.25});
        await new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)));
        const editing = Module.IsInputing();
        Module.StopTextInput();
        Module.webxr_session = {};
        Module.canvas.width = 2400;
        Module.canvas.height = 1200;
        await window.request("SetMaxDpr", {maxDpr: 1});
        return [editing, Module.canvas.width, Module.canvas.height];
    });
    assert.deepEqual(state, [1, 2400, 1200]);
});

test("copy rejects empty or inactive requests and restores focus after fallback failure", async t => {
    const page = await shell(t, "pid=530");
    const result = await page.evaluate(async () => {
        const input = document.getElementById("input");
        input.focus();
        const calls = [];
        const activation = {isActive: false};
        Object.defineProperty(navigator, "userActivation", {value: activation});
        Object.defineProperty(navigator, "clipboard", {value: {
            async writeText(text) {
                calls.push(text);
                if (text === "denied") throw new DOMException("Denied", "NotAllowedError");
            }
        }});
        document.execCommand = command => {
            calls.push([command, document.activeElement.value]);
            throw Error("Copy unavailable");
        };
        const copy = async text => (await window.request("CopyTextToClipboard", {text})).ok;
        const inactive = await copy("sample");
        activation.isActive = true;
        const empty = await copy("");
        const success = await copy("allowed");
        const failed = await copy("denied");
        return {inactive, empty, success, failed, calls, focused: document.activeElement === input,
            leftover: document.querySelectorAll("textarea").length};
    });
    assert.deepEqual(result, {inactive: false, empty: false, success: true, failed: false,
        calls: ["allowed", "denied", ["copy", "denied"]], focused: true, leftover: 0});
});
