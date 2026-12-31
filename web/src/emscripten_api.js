
const EmscriptenInstanceApi = window.EmscriptenInstanceApi;

EmscriptenInstanceApi.OnMsg("GetParentWindowURL", function (msgdata, msgid) {
    const win = window.parent || window;
    const url = win.location.href;
    EmscriptenInstanceApi.SendMsg("GetParentWindowURLReply", { url: url }, msgid);
})

EmscriptenInstanceApi.OnMsg("GetLaunchParams", function (msgdata, msgid) {
    EmscriptenInstanceApi.SendMsg("GetLaunchParamsReply", {
        params: window.getParacraftLaunchParams?.() || {},
        dpr: window.getEffectiveDevicePixelRatio?.() || window.devicePixelRatio || 1,
        rawDpr: window.devicePixelRatio || 1,
        touch: navigator.maxTouchPoints > 0,
    }, msgid);
});

EmscriptenInstanceApi.OnMsg("SetMaxDpr", function (msgdata, msgid) {
    const dpr = window.setParacraftMaxDpr?.(msgdata?.maxDpr) || window.devicePixelRatio || 1;
    EmscriptenInstanceApi.SendMsg("SetMaxDprReply", { dpr }, msgid);
});

async function copyGameText(text) {
    if (typeof text !== "string" || !text || navigator.userActivation?.isActive === false) return false;
    if (navigator.clipboard?.writeText) {
        try {
            await navigator.clipboard.writeText(text);
            return true;
        } catch (e) {
            // Some embedded browsers only support copying a selected text field.
        }
    }
    const previous = document.activeElement;
    const field = document.createElement("textarea");
    field.style.cssText = "position:fixed;left:0;top:0;opacity:0;pointer-events:none";
    field.readOnly = true;
    field.value = text;
    try {
        document.body.appendChild(field);
        field.select();
        return !!document.execCommand("copy");
    } finally {
        field.remove();
        previous?.focus({ preventScroll: true });
    }
}

EmscriptenInstanceApi.OnMsg("CopyTextToClipboard", async function (msgdata, msgid) {
    const ok = await copyGameText(msgdata?.text).catch(() => false);
    EmscriptenInstanceApi.SendMsg("CopyTextToClipboardReply", { ok }, msgid);
});

EmscriptenInstanceApi.OnMsg("OpenFileDialog", function (msgdata, msgid) {
    msgdata = msgdata || {};
    const input = document.createElement("input");
    input.type = "file";
    input.multiple = msgdata.multiple; // true or false
    input.accept = msgdata.accept; // MIME "image/*" or "image/*, audio/*"
    input.addEventListener("cancel", function () {
        EmscriptenInstanceApi.SendMsg("OpenFileDialogReply", { filepaths: [] }, msgid);
    }, { once: true });
    input.addEventListener("change", function () {
        let handle_count = input.files.length;
        let filepaths = [];
        let failed = false;
        function complete() {
            if (--handle_count === 0) {
                EmscriptenInstanceApi.SendMsg("OpenFileDialogReply", { filepaths, error: failed }, msgid);
            }
        }
        if (input.files.length > 0) {
            for (let i = 0; i < input.files.length; i++) {
                (function(file){
                    const reader = new FileReader();
                    reader.onload = function () {
                        const data = new Uint8Array(reader.result);
                        const filename = "emscripten_" + file.name;
                        const filepath = "/tmp/" + filename;  // FS.cwd() + "/" + filename;
                        try {
                            FS.writeFile(filepath, data, { encoding: "binary" });
                            console.log("文件已成功保存到 Emscripten VFS 中:", filepath);
                            filepaths.push(filepath);
    
                        } catch (e) {
                            failed = true;
                            console.error("保存文件到 Emscripten VFS 失败:", e);
                        }
                        complete();
                    }
                    reader.onerror = reader.onabort = function (event) {
                        failed = true;
                        console.error("读取文件失败:", event.target.error);
                        complete();
                    };
                    reader.readAsArrayBuffer(file);
                })(input.files[i]);
            }
        } else {
            console.log("用户没有选择文件");
            EmscriptenInstanceApi.SendMsg("OpenFileDialogReply", { filepaths: filepaths }, msgid);
        }
    });
    input.click();
})
