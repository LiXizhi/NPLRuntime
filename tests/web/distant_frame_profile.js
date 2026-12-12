// Opt-in, page-local diagnostics. All timestamps use the page's performance.now() origin.
// Install once after loading the world. See README.md for the capture and join conventions.
(() => {
    "use strict";
    let session;

    function start({durationMs = 60000, slowMs = 73, maxFrames = 20000, maxEvents = 4096,
                    nplMarker = false} = {}) {
        if (session?.running) throw new Error("A frame capture is already running");
        if (![durationMs, slowMs].every(x => Number.isFinite(x) && x > 0) ||
            ![maxFrames, maxEvents].every(x => Number.isSafeInteger(x) && x > 0))
            throw new RangeError("Expected positive durations and sample limits");
        const result = {
            startMs: performance.now(), slowMs, frames: [], events: [], visibility: [], gpu: [],
            unsupported: [], dropped: {frames: 0, events: 0, observer: 0, gpu: 0, npl: 0}
        };
        const cleanup = [], pending = [];
        let previous, raf, timer, gl, ext, nplToken;
        function listenForNPL() {
            const bridge = globalThis.EmscriptenInstance;
            result.nplFirstMs = null;
            if (typeof bridge?.OnMsg !== "function" || typeof bridge.OffMsg !== "function" ||
                typeof globalThis.crypto?.getRandomValues !== "function") {
                result.unsupported.push("NPL first-frame marker");
                return;
            }
            nplToken = crypto.getRandomValues(new Uint32Array(4)).join("-");
            const name = "DistantImpostorQA.FirstFrame";
            // The single-thread Web shell dispatches this message synchronously.
            function mark(token) {
                if (token === nplToken && result.nplFirstMs === null && session.result === result && session.running)
                    result.nplFirstMs = performance.now();
            }
            bridge.OnMsg(name, mark);
            cleanup.push(() => bridge.OffMsg(name, mark));
        }
        function visibility() {
            result.visibility.push({atMs: performance.now(), state: document.visibilityState});
        }
        function observe(type) {
            if (!globalThis.PerformanceObserver?.supportedEntryTypes?.includes(type)) {
                result.unsupported.push(type);
                return;
            }
            function collect(entries) {
                for (const e of entries) {
                    if (e.startTime + e.duration <= result.startMs) continue;
                    if (result.events.length >= maxEvents) { ++result.dropped.events; continue; }
                    const event = {type, startMs: e.startTime, durationMs: e.duration};
                    if (type === "long-animation-frame") {
                        event.renderStart = e.renderStart;
                        event.styleAndLayoutStart = e.styleAndLayoutStart;
                        event.blockingDuration = e.blockingDuration;
                        event.scriptMs = Array.from(e.scripts || []).reduce((sum, s) => sum + s.duration, 0);
                    }
                    result.events.push(event);
                }
            }
            const observer = new PerformanceObserver((list, _, options) => {
                result.dropped.observer += options?.droppedEntriesCount || 0;
                collect(list.getEntries());
            });
            try {
                observer.observe({type});
                cleanup.push(() => { collect(observer.takeRecords()); observer.disconnect(); });
            } catch {
                observer.disconnect();
                result.unsupported.push(type);
            }
        }
        // Poll only completed samples. Never issue a synchronous GPU wait at shutdown.
        function pollGPU(final) {
            if (!pending.length) return;
            const invalid = gl.isContextLost() || gl.getParameter(ext.GPU_DISJOINT_EXT);
            while (pending.length) {
                const {query, atMs} = pending[0];
                if (!invalid && gl.getQueryParameter(query, gl.QUERY_RESULT_AVAILABLE)) {
                    const gpuMs = gl.getQueryParameter(query, gl.QUERY_RESULT) / 1e6;
                    if (result.gpu.length < maxFrames) result.gpu.push({atMs, gpuMs});
                    else ++result.dropped.gpu;
                } else if (invalid || final) ++result.dropped.gpu;
                else break;
                gl.deleteQuery(query);
                pending.shift();
            }
        }
        function measureGPU(context, draw) {
            if (!gl) {
                gl = context;
                ext = gl?.getExtension("EXT_disjoint_timer_query_webgl2");
                if (!ext) result.unsupported.push("EXT_disjoint_timer_query_webgl2");
            }
            // Only bracket a caller-specified synchronous submission, never across rAFs.
            const query = ext && gl === context && !gl.isContextLost() && pending.length < 64 &&
                !gl.getQuery(ext.TIME_ELAPSED_EXT, gl.CURRENT_QUERY) && gl.createQuery();
            if (!query) { ++result.dropped.gpu; return draw(); }
            const atMs = performance.now();
            gl.beginQuery(ext.TIME_ELAPSED_EXT, query);
            try { return draw(); }
            finally {
                gl.endQuery(ext.TIME_ELAPSED_EXT);
                pending.push({query, atMs});
            }
        }
        function sample(stamp) {
            const now = performance.now();
            const changes = result.visibility.length;
            if (previous) {
                if (result.frames.length < maxFrames) {
                    result.frames.push({
                        startMs: previous.now, endMs: now, intervalMs: now - previous.now,
                        rafIntervalMs: stamp - previous.stamp, callbackLagMs: now - stamp,
                        foreground: previous.visible && previous.changes === changes && !document.hidden
                    });
                } else ++result.dropped.frames;
            }
            previous = {now, stamp, changes, visible: !document.hidden};
            pollGPU(false);
            raf = requestAnimationFrame(sample);
        }
        function finish() {
            if (!session.running) return;
            session.running = false;
            result.endMs = performance.now();
            cancelAnimationFrame(raf);
            clearTimeout(timer);
            document.removeEventListener("visibilitychange", visibility);
            for (const disconnect of cleanup) disconnect();
            pollGPU(true);
            gl = ext = null;
        }
        session = {result, finish, measureGPU, running: true};
        if (nplMarker) listenForNPL();
        visibility();
        document.addEventListener("visibilitychange", visibility);
        observe("longtask");
        observe("long-animation-frame");
        raf = requestAnimationFrame(sample);
        timer = setTimeout(finish, durationMs);
        return {startMs: result.startMs, unsupported: result.unsupported.slice(), nplToken};
    }

    // Find the interval containing t. A timestamp exactly at a boundary belongs to the next interval.
    function locate(frames, t) {
        let lo = 0, hi = frames.length;
        while (lo < hi) {
            const mid = (lo + hi) >>> 1;
            if (frames[mid].endMs <= t) lo = mid + 1;
            else hi = mid;
        }
        return lo;
    }

    function stop({npl, gpu = []} = {}) {
        if (!session) throw new Error("No frame capture");
        session.finish();
        const r = session.result;
        const frames = r.frames.map(f => ({...f, slow: f.intervalMs >= r.slowMs}));
        const out = {...r, frames, dropped: {...r.dropped}, outside: {gpu: 0, npl: 0}, gpu: [], npl: []};
        r.events.forEach((event, index) => {
            const end = event.startMs + event.durationMs;
            for (let i = locate(frames, event.startMs); i < frames.length && frames[i].startMs < end; ++i) {
                const f = frames[i];
                const overlapMs = Math.min(end, f.endMs) - Math.max(event.startMs, f.startMs);
                if (overlapMs > 0) (f.events ||= []).push({index, overlapMs});
            }
        });
        function join(key, atMs, row) {
            const i = locate(frames, atMs);
            if (!frames[i] || atMs < frames[i].startMs) ++out.outside[key];
            else (frames[i][key] ||= []).push(out[key].length);
            out[key].push(row);
        }
        for (const row of r.gpu.concat(gpu)) {
            if (Number.isFinite(row.atMs) && Number.isFinite(row.gpuMs) && row.gpuMs >= 0)
                join("gpu", row.atMs, row);
            else ++out.dropped.gpu;
        }
        if (npl) {
            const [header, ...rows] = npl.csv.trim().split(/\r?\n/);
            const names = header.split(",");
            const firstMs = npl.firstMs ?? r.nplFirstMs;
            if (!Number.isFinite(firstMs) || !names.includes("t") || !names.includes("frame_ms"))
                throw new TypeError("Supply a Measure CSV and the first NPL callback's firstMs");
            out.nplFirstMs = firstMs;
            let last;
            out.nplGaps = 0;
            for (const line of rows) {
                const values = line.split(",");
                if (values.length !== names.length || values.some(x => !x.trim() || !Number.isFinite(+x))) {
                    ++out.dropped.npl;
                    continue;
                }
                const row = Object.fromEntries(names.map((name, i) => [name, +values[i]]));
                if (last && Math.abs(row.t - last.t - row.frame_ms) > 1) ++out.nplGaps;
                // Match the interval midpoint, independently of the engine's order in the rAF queue.
                join("npl", firstMs + row.t - row.frame_ms / 2, row);
                last = row;
            }
        }
        return out;
    }

    globalThis.DistantFrameProfile = {
        start, stop, get running() { return !!session?.running; },
        measureGPU(gl, draw) { return session?.running ? session.measureGPU(gl, draw) : draw(); }
    };
})();
