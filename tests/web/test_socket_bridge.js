// node --test tests/web/test_socket_bridge.js
// Set NPL_SOCKET_BRIDGE_JS to check a different WebParaCraft src/emscripten.js.
const {test} = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const vm = require("node:vm");

const file = process.env.NPL_SOCKET_BRIDGE_JS || require.resolve("../../web/src/emscripten.js");
const source = fs.readFileSync(file, "utf8");
const start = source.indexOf("class EmscriptenWebSocket {");
const init = "EmscriptenWebSocket.Init();";
const end = source.indexOf(init, start);
assert(start >= 0 && end > start, "missing WebSocket bridge");
const script = new vm.Script(source.slice(start, end + init.length), {filename: file});
const flush = () => new Promise(resolve => setImmediate(resolve));

// The real bridge asynchronously loads Socket.IO. Hold that script or the
// handshake separately so a logout can occur at either boundary.
function fixture(loading = false) {
    const peers = [], messages = [], scripts = [];
    let receive;
    function io(url, options) {
        const handlers = new Map();
        const peer = {
            options, writes: [], closed: false,
            on(name, fn) { handlers.set(name, fn); return this; },
            off(name) { handlers.delete(name); return this; },
            removeAllListeners() { handlers.clear(); },
            emit(...args) { this.writes.push(args); },
            event(name, ...args) {
                if (name === "connect") this.connected = true;
                if (name === "disconnect") this.connected = false;
                handlers.get(name)?.(...args);
            },
            close() {
                assert(!this.closed, "duplicate close");
                this.closed = true;
                if (this.connected) this.event("disconnect", "io client disconnect");
            },
            disconnect() { this.close(); },
        };
        peers.push(peer);
        return peer;
    }
    const env = {
        io: loading ? undefined : io,
        location: {hostname: "local.invalid"},
        WEBPARACRAFT_ORIGIN: "https://local.invalid/",
        document: {createElement: () => ({remove() { scripts.splice(scripts.indexOf(this), 1); }}),
            body: {appendChild: el => scripts.push(el)}},
        EmscriptenInstance: {
            OnMsg(name, fn) { assert.equal(name, "WebSocket"); receive = fn; },
            SendMsg(name, msg) {
                assert.equal(name, "WebSocket");
                messages.push(JSON.parse(JSON.stringify(msg)));
            },
        },
    };
    env.window = env;
    script.runInNewContext(env);
    return {
        peers, messages,
        open(id, managed = true) {
            const data = {url: "https://local.invalid", token: "school-" + id, platform: "webparacraft"};
            if (managed) data.nplReconnect = true;
            receive({id, action: "open", data});
        },
        close(id) { receive({id, action: "close"}); },
        send(id) { receive({id, action: "send", data: ["app/leave", {rooms: ["class"]}]}); },
        loaded() { env.io = io; assert.equal(scripts.length, 1); scripts[0].onload(); },
        failLoad() { scripts[0].onerror(); },
    };
}

test("NPL owns reconnection and receives both room receipts", async () => {
    const s = fixture();
    s.open("1");
    await flush();
    const peer = s.peers[0];
    assert.equal(peer.options.reconnection, false);
    assert.equal(peer.options.forceNew, true);
    assert.equal(peer.options.query.token, "school-1");
    assert.equal(peer.options.query.platform, "webparacraft");
    assert(!("nplReconnect" in peer.options.query));
    peer.event("connect");
    const opened = s.messages.find(m => m.action === "open");
    assert.equal(opened.id, "1");
    assert.equal(opened.nplReconnect, true);
    s.send("1");
    assert.deepEqual(peer.writes, [["app/leave", {rooms: ["class"]}]]);
    peer.event("join/ack", "OK");
    peer.event("msg", {payload: {action: "edu_classroom_finish", classroomId: 7}});
    peer.event("leave/ack", "OK");
    assert.deepEqual(s.messages.filter(m => m.action === "message").map(m => m.data),
        [["join/ack", "OK"], ["msg", {payload: {action: "edu_classroom_finish", classroomId: 7}}],
            ["leave/ack", "OK"]]);
});

test("an older NPL client keeps Socket.IO reconnect and its original event set", async () => {
    const s = fixture();
    s.open("1", false);
    await flush();
    const peer = s.peers[0];
    assert.notEqual(peer.options.reconnection, false);
    peer.event("connect");
    peer.event("disconnect", "transport close");
    assert(!peer.closed);
    peer.event("connect");
    s.send("1");
    assert.equal(peer.writes.length, 1);
    peer.event("join/ack", "OK");
    peer.event("leave/ack", "OK");
    assert.deepEqual(s.messages.map(m => m.action === "message" ? m.data[0] : m.action),
        ["open", "close", "open", "join/ack"]);
    assert(!s.messages.some(m => m.nplReconnect));
});

test("logout while the Socket.IO script loads cancels the pending login", async () => {
    const s = fixture(true);
    s.open("1");
    assert.deepEqual(s.messages, [{action: "opening", id: "1", nplReconnect: true}]);
    s.close("1");
    s.loaded();
    await flush();
    assert.equal(s.peers.length, 0);
    s.open("2");
    await flush();
    assert.equal(s.peers.length, 1);
    assert.equal(s.peers[0].options.query.token, "school-2");
});

test("logout during handshake closes the socket and ignores a late connect", async () => {
    const s = fixture();
    s.open("1");
    await flush();
    const peer = s.peers[0];
    s.close("1");
    assert(peer.closed);
    peer.event("connect");
    s.send("1");
    assert.equal(peer.writes.length, 0);
    assert(!s.messages.some(m => m.action === "open"));
});

test("a failed library load is released and NPL can retry", async () => {
    const s = fixture(true);
    s.open("1");
    s.failLoad();
    await flush();
    assert.deepEqual(s.messages.map(m => m.action), ["opening", "close"]);
    s.open("2");
    s.loaded();
    await flush();
    assert.equal(s.peers.length, 1);
    assert.equal(s.peers[0].options.query.token, "school-2");
});

for (const failure of ["connect_error", "error", "disconnect"]) {
    test(failure + " closes once and the old school cannot reconnect", async () => {
        const s = fixture();
        s.open("1");
        await flush();
        const old = s.peers[0];
        if (failure !== "connect_error") old.event("connect");
        old.event(failure);
        assert.equal(s.messages.at(-1).action, "close");
        assert.equal(s.messages.at(-1).id, "1");
        s.send("1");
        assert.equal(old.writes.length, 0);
        old.event("disconnect");
        old.event("error");
        s.close("1");
        assert.equal(s.messages.filter(m => m.action === "close" && m.id === "1").length, 1);
        s.open("2");
        await flush();
        const current = s.peers[1];
        current.event("connect");
        const before = s.messages.length;
        old.event("connect");
        old.event("join/ack", "OK");
        old.event("disconnect");
        s.send("1");
        s.send("2");
        assert.equal(s.messages.length, before, "stale socket forwarded events");
        assert.equal(old.writes.length, 0);
        assert.equal(current.writes.length, 1);
        assert.equal(current.options.query.token, "school-2");
    });
}
