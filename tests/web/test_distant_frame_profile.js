// node --test tests/web/test_distant_frame_profile.js
const {test} = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const vm = require("node:vm");
const source = fs.readFileSync(require.resolve("./distant_frame_profile.js"), "utf8");

function page(types = ["longtask", "long-animation-frame"], bridge) {
    let now = 0, raf, timeout, visibility;
    const observers = new Map();
    class PerformanceObserver {
        static supportedEntryTypes = types;
        constructor(callback) { this.callback = callback; this.queue = []; }
        observe({type}) { observers.set(this.type = type, this); }
        takeRecords() { return this.queue.splice(0); }
        disconnect() { observers.delete(this.type); }
    }
    const document = {
        hidden: false, visibilityState: "visible",
        addEventListener(type, fn) { visibility = fn; },
        removeEventListener(type, fn) { assert.equal(fn, visibility); visibility = null; }
    };
    const env = {
        document, PerformanceObserver, performance: {now: () => now},
        EmscriptenInstance: bridge, crypto: require("node:crypto").webcrypto,
        requestAnimationFrame(fn) { return raf = fn; },
        cancelAnimationFrame(fn) { assert.equal(fn, raf); raf = null; },
        setTimeout(fn) { return timeout = fn; },
        clearTimeout(fn) { assert.equal(fn, timeout); timeout = null; }
    };
    vm.runInNewContext(source, env);
    return {
        p: env.DistantFrameProfile, observers,
        frame(time, stamp = time) { now = time; raf(stamp); },
        busy(duration) { const startTime = now; now += duration; return {startTime, duration}; },
        hide(hidden) {
            document.hidden = hidden;
            document.visibilityState = hidden ? "hidden" : "visible";
            visibility();
        },
        timeout() { timeout(); },
        clean() { assert.ok(!raf && !timeout && !visibility && !observers.size); }
    };
}

function nplBridge() {
    let listener;
    return {
        OnMsg(name, fn) {
            assert.equal(name, "DistantImpostorQA.FirstFrame");
            assert.equal(listener, undefined);
            listener = fn;
        },
        OffMsg(name, fn) {
            assert.equal(name, "DistantImpostorQA.FirstFrame");
            assert.equal(fn, listener);
            listener = undefined;
        },
        get listener() { return listener; }
    };
}

test("one Web marker anchors the NPL callback, ignores duplicates and survives automatic stop", () => {
    const bridge = nplBridge();
    const {p, frame, busy, timeout, clean} = page([], bridge);
    const {nplToken} = p.start({nplMarker: true});
    assert.match(nplToken, /^\d+(-\d+){3}$/);
    frame(200);
    bridge.listener("other");
    busy(2);
    bridge.listener(nplToken);
    frame(216);
    bridge.listener(nplToken);
    frame(301);
    timeout();
    assert.equal(bridge.listener, undefined);
    clean();
    assert.equal(p.stop().nplFirstMs, 202);
    const csv = "t,frame_ms\n0,0\n16,16\n101,85";
    const r = p.stop({npl: {csv}});
    assert.equal(r.nplFirstMs, 202);
    assert.deepEqual(Array.from(r.frames[1].npl), [2]);
    assert.equal(p.stop({npl: {csv, firstMs: 207}}).nplFirstMs, 207);
});

test("a missing, stale or disabled Web marker cannot silently align a capture", () => {
    const bridge = nplBridge();
    const {p, frame, timeout, clean} = page([], bridge);
    const csv = "t,frame_ms\n0,0";
    assert.equal(p.start().nplToken, undefined);
    assert.equal(bridge.listener, undefined);
    p.stop();
    const first = p.start({nplMarker: true});
    const stale = bridge.listener;
    timeout();
    stale(first.nplToken);
    assert.equal(bridge.listener, undefined);
    assert.equal(p.stop().nplFirstMs, null);
    const second = p.start({nplMarker: true});
    assert.notEqual(first.nplToken, second.nplToken);
    frame(10);
    bridge.listener(first.nplToken);
    frame(26);
    assert.throws(() => p.stop({npl: {csv}}), /firstMs/);
    assert.equal(bridge.listener, undefined);
    assert.equal(p.stop().nplFirstMs, null);
    clean();
    const unsupported = page().p;
    assert.ok(unsupported.start({nplMarker: true}).unsupported.includes("NPL first-frame marker"));
    assert.equal(unsupported.stop().nplFirstMs, null);
});

test("an 85 ms stall overlaps its own window and a longer animation entry spans three windows", () => {
    const {p, observers, frame, busy, clean} = page();
    p.start();
    frame(0);
    frame(16);
    const task = busy(85);
    observers.get("longtask").callback({getEntries: () => [task]});
    frame(101, 96);
    frame(117, 112);
    // The last observer delivery may still be pending on manual stop.
    observers.get("long-animation-frame").queue.push({startTime: 13, duration: 97,
        scripts: [{duration: 15}, {duration: 60}], renderStart: 95, styleAndLayoutStart: 100});
    const {events, frames} = p.stop();
    clean();
    assert.deepEqual(Array.from(frames, f => f.slow), [false, true, false]);
    assert.equal(frames[1].intervalMs, 85);
    assert.equal(frames[1].rafIntervalMs, 80);
    assert.equal(frames[1].callbackLagMs, 5);
    assert.deepEqual(Array.from(frames, f => Array.from(f.events, e => [e.index, e.overlapMs])),
        [[[1, 3]], [[0, 85], [1, 85]], [[1, 9]]]);
    assert.equal(events[1].scriptMs, 75);
});

test("hidden interval, missing API, buffer limits and auto stop remain explicit", () => {
    const {p, observers, frame, hide, timeout, clean} = page(["longtask"]);
    p.start({maxFrames: 2, maxEvents: 1});
    assert.throws(() => p.start(), /already running/);
    frame(0); hide(true); hide(false); frame(2100); frame(2116); frame(2132);
    observers.get("longtask").callback({getEntries: () => [{startTime: 5, duration: 70},
        {startTime: 100, duration: 70}]}, null, {droppedEntriesCount: 3});
    timeout();
    clean();
    assert.equal(p.running, false);
    const r = p.stop();
    assert.deepEqual(Array.from(r.frames, f => f.foreground), [false, true]);
    assert.equal(r.unsupported[0], "long-animation-frame");
    assert.deepEqual({...r.dropped}, {frames: 1, events: 1, observer: 3, gpu: 0, npl: 0});
    p.start(); frame(3000); assert.equal(p.stop().frames.length, 0);
    clean();
});

test("NPL rows and delayed GPU results use timestamps, with missing and out-of-range samples counted", () => {
    const {p, frame} = page([]);
    p.start(); frame(200); frame(216); frame(301); frame(317);
    const csv = "t,frame_ms,visible,cpuMs\r\n0,0,10000,0.40\r\n16,16,9800,0.5\r\n101,85,5000,0.35\r\n117,,bad\r\n133,16,10000,0.35";
    const r = p.stop({npl: {csv, firstMs: 202}, gpu: [{atMs: 216, gpuMs: 1.5}, {atMs: 199, gpuMs: 2}]});
    assert.equal(r.npl[r.frames[1].npl[0]].frame_ms, 85);
    assert.equal(r.gpu[r.frames[1].gpu[0]].gpuMs, 1.5);
    assert.equal(r.nplGaps, 1);
    assert.equal(r.dropped.npl, 1);
    assert.deepEqual({...r.outside}, {gpu: 1, npl: 1});
    assert.throws(() => p.stop({npl: {csv}}), /firstMs/);
});

test("GPU timing leaves draws intact and deletes completed, disjoint and pending queries", () => {
    const {p, frame} = page([]);
    let disjoint = false, ready = false, deleted = 0, draws = 0, active = false;
    const gl = {
        getExtension: () => ({TIME_ELAPSED_EXT: 1, GPU_DISJOINT_EXT: 2}),
        isContextLost: () => false, getParameter: () => disjoint,
        getQuery: () => active, createQuery: () => ({}),
        beginQuery() { active = true; }, endQuery() { active = false; },
        QUERY_RESULT_AVAILABLE: 3, QUERY_RESULT: 4,
        getQueryParameter(query, key) {
            if (key === 3) return ready;
            assert.ok(ready && !disjoint);
            return 1750000;
        },
        deleteQuery() { ++deleted; }
    };
    const draw = () => ++draws;
    p.start(); frame(0);
    assert.equal(p.measureGPU(gl, draw), 1);
    frame(16); ready = true; frame(32);
    p.measureGPU(gl, draw); disjoint = true; frame(48);
    disjoint = ready = false;
    assert.throws(() => p.measureGPU(gl, () => { throw Error("draw failed"); }), /draw failed/);
    const r = p.stop();
    assert.ok(!active && deleted === 3 && r.dropped.gpu === 2);
    assert.equal(r.gpu[r.frames[0].gpu[0]].gpuMs, 1.75);
    p.start();
    assert.equal(p.measureGPU({getExtension: () => null}, draw), 3);
    assert.ok(p.stop().unsupported.includes("EXT_disjoint_timer_query_webgl2"));
});
