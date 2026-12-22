// Windows presentation host for the single-window ARM64 test VM.
// Input is local to this foreground form. There are no system hooks,
// background key polling, key logs, monitor sockets or shared folders.
using System;
using System.IO;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Linq;
using System.Runtime.InteropServices;
using System.Windows.Forms;

sealed partial class ParacraftVM : Form
{
    [DllImport("user32.dll")] static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] static extern IntPtr SetParent(IntPtr w, IntPtr parent);
    [DllImport("user32.dll")] static extern int GetWindowLong(IntPtr w, int index);
    [DllImport("user32.dll")] static extern int SetWindowLong(IntPtr w, int index, int style);
    [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr w, IntPtr refWindow, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] static extern bool IsWindow(IntPtr w);
    [DllImport("user32.dll")] static extern uint MapVirtualKey(uint code, uint type);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr w, out int pid);

    readonly Process guest = new Process();
    readonly Timer tick = new Timer { Interval = 16 };
    readonly HashSet<int> held = new HashSet<int>();
    readonly HashSet<string> buttons = new HashSet<string>();
    readonly Queue<string> commands = new Queue<string>();
    readonly string title;
    IntPtr screen;
    bool ready, pointerHidden, awaitingReply;
    Point? motion;
    int wheel;
    // No implementation or call in the normal interactive build.
    partial void RunInputChecks(string[] args);
    partial void CheckReply(string reply);

    [STAThread]
    static void Main(string[] argv)
    {
        SetProcessDPIAware();
        Application.EnableVisualStyles();
        try { Application.Run(new ParacraftVM(argv)); }
        catch (Exception e) { MessageBox.Show(e.Message, "Paracraft VM"); }
    }

    ParacraftVM(string[] args)
    {
        if (args.Length < 2 || args[0] != "-name" || args.Any(s => s.Contains("\"")))
            throw new ArgumentException("请使用麒麟虚拟机启动脚本。");
        title = args[1];
        Text = title + "  |  启动中";
        StartPosition = FormStartPosition.CenterScreen;
        AutoScaleMode = AutoScaleMode.None;
        FormBorderStyle = FormBorderStyle.FixedSingle;
        MaximizeBox = false;
        ClientSize = new Size(1280,800);
        BackColor = Color.Black;
        ImeMode = ImeMode.Disable;
        // SDL remains the VirGL renderer. QMP uses only the inherited stdin
        // and stdout of our own process, with no listening port.
        var command = string.Join(" ", args.Select(s => "\"" + s + "\"")) + " -qmp stdio";
        guest.StartInfo = new ProcessStartInfo(Path.GetFullPath(@"qemu\qemu-system-aarch64.exe"), command) {
            UseShellExecute = false, CreateNoWindow = true,
            RedirectStandardInput = true, RedirectStandardOutput = true, RedirectStandardError = true
        };
        guest.StartInfo.EnvironmentVariables["SDL_GRAB_KEYBOARD"] = "0";
        guest.OutputDataReceived += (s, e) => {
            if (e.Data == null || !IsHandleCreated) return;
            if (e.Data.Contains("\"event\"")) return;
            BeginInvoke((Action)(() => Reply(e.Data)));
        };
        // Drain QEMU diagnostics separately. Keep input data off disk.
        guest.ErrorDataReceived += (s, e) => {};
        Shown += (s, e) => {
            guest.Start();
            guest.BeginOutputReadLine();
            guest.BeginErrorReadLine();
            tick.Start();
            RunInputChecks(args);
        };
        tick.Tick += (s, e) => {
            if (guest.HasExited) {
                tick.Stop();
                ShowPointer();
                if (guest.ExitCode != 0) MessageBox.Show(this, "虚拟机未能启动或意外退出。请检查是否有其他实例占用同一数据盘。", title);
                Close();
                return;
            }
            if (screen == IntPtr.Zero || !IsWindow(screen)) AttachDisplay();
            if (!awaitingReply) FlushMotion();
        };
        Deactivate += (s,e) => { ReleaseInputs(); ShowPointer(); };
        LostFocus += (s,e) => { ReleaseInputs(); ShowPointer(); };
        GotFocus += (s,e) => { if (ClientRectangle.Contains(PointToClient(Cursor.Position))) HidePointer(); };
        MouseEnter += (s,e) => HidePointer();
        MouseLeave += (s,e) => ShowPointer();
        MouseCaptureChanged += (s,e) => { if (!Capture) ReleaseButtons(); };
    }

    void AttachDisplay()
    {
        guest.Refresh();
        IntPtr child = guest.MainWindowHandle;
        int pid;
        if (child == IntPtr.Zero || GetWindowThreadProcessId(child, out pid) == 0 || pid != guest.Id) return;
        // Disable the embedded SDL input surface. Only the parent handles
        // mouse and keyboard, so one physical event reaches the guest once.
        const int style = -16, frame = 0x00cf0000, childWindow = 0x40000000, disabled = 0x08000000;
        SetWindowLong(child, style, (GetWindowLong(child, style) & 0x7fffffff & ~frame) | childWindow | disabled);
        SetParent(child, Handle);
        SetWindowPos(child, IntPtr.Zero, 0, 0, ClientSize.Width, ClientSize.Height, 0x70);
        screen = child;
        Text = title + "  |  WASD 移动   空格跳跃   Esc 菜单";
        Activate();
        Focus();
    }

    void HidePointer()
    {
        if (!pointerHidden && Focused && screen != IntPtr.Zero) { Cursor.Hide(); pointerHidden = true; }
    }
    void ShowPointer()
    {
        if (pointerHidden) { Cursor.Show(); pointerHidden = false; }
    }
    void Reply(string reply)
    {
        CheckReply(reply);
        if (reply.Contains("\"QMP\"")) {
            Send("{\"execute\":\"qmp_capabilities\",\"id\":\"ready\"}");
            return;
        }
        if (!reply.Contains("\"return\"") && !reply.Contains("\"error\"")) return;
        awaitingReply = false;
        if (reply.Contains("\"error\""))
            Text = title + "  |  QEMU 输入请求失败";
        else if (reply.Contains("\"ready\"")) ready = true;
        SendNext();
    }
    void Send(string message)
    {
        commands.Enqueue(message);
        SendNext();
    }
    void SendNext()
    {
        // The Windows stdio backend can drop bytes from pipelined JSON.
        // Wait for each reply without blocking the UI. Motion is coalesced
        // before queueing, while presses and releases stay in FIFO order.
        if (awaitingReply || commands.Count == 0 || guest.HasExited) return;
        awaitingReply = true;
        string message = commands.Dequeue();
        try {
            // QMP uses UTF-8 without a BOM, independent of the Windows
            // console code page. The commands here are ASCII only.
            var data = System.Text.Encoding.ASCII.GetBytes(message + "\n");
            var pipe = guest.StandardInput.BaseStream;
            pipe.Write(data,0,data.Length);
            pipe.Flush();
        }
        catch (IOException) { ready = false; }
    }
    void Input(string events)
    {
        if (ready) Send("{\"execute\":\"input-send-event\",\"arguments\":{\"events\":[" + events + "]}}");
    }
    void KeyEvent(int scan, bool down)
    {
        if (!ready || !(down ? held.Add(scan) : held.Remove(scan))) return;
        Input("{\"type\":\"key\",\"data\":{\"down\":" + (down ? "true" : "false") +
              ",\"key\":{\"type\":\"number\",\"data\":" + scan + "}}}");
    }
    protected override void WndProc(ref Message m)
    {
        if (m.Msg == 0x100 || m.Msg == 0x101 || m.Msg == 0x104 || m.Msg == 0x105) {
            int vk = (int)m.WParam;
            bool down = m.Msg == 0x100 || m.Msg == 0x104;
            if (Focused && ready && !(vk == 0x73 && m.Msg == 0x104)) {
                int flags = (int)m.LParam.ToInt64();
                int scan = (flags >> 16) & 0x7f;
                if (scan == 0) scan = (int)MapVirtualKey((uint)vk,0) & 0x7f;
                // Ignore key auto-repeat from a press that started in
                // another window and never forward the host's power key.
                if (down && (flags & 0x40000000) != 0) return;
                if (scan != 0) {
                    int key = scan | ((flags & 0x1000000) != 0 ? 0x80 : 0);
                    if (key != 0xde) KeyEvent(key, down);
                }
                return;
            }
        }
        base.WndProc(ref m);
    }
    // Arrow, tab, escape and space are also input inside the VM.
    protected override bool IsInputKey(Keys key) { return true; }
    void ReleaseButtons()
    {
        foreach (string b in buttons.ToArray()) Button(b,false);
        Capture = false;
    }
    void ReleaseInputs()
    {
        foreach (int key in held.ToArray()) KeyEvent(key,false);
        ReleaseButtons();
        motion = null;
        wheel = 0;
    }
    static string Axis(string name, int pixel, int size)
    {
        int value = Math.Max(0, Math.Min(32767, (int)((pixel + 0.5) * 32767 / size)));
        return "{\"type\":\"abs\",\"data\":{\"axis\":\"" + name + "\",\"value\":" + value + "}}";
    }
    void FlushMotion()
    {
        if (!motion.HasValue || !ready) return;
        var p = motion.Value;
        motion = null;
        Input(Axis("x",p.X,ClientSize.Width) + "," + Axis("y",p.Y,ClientSize.Height));
    }
    protected override void OnMouseMove(MouseEventArgs e)
    {
        if (Focused && ready) { HidePointer(); motion = e.Location; }
    }
    static string NameOfButton(MouseButtons b)
    {
        return b == MouseButtons.Left ? "left" : b == MouseButtons.Right ? "right" :
               b == MouseButtons.Middle ? "middle" : null;
    }
    void Button(string name, bool down)
    {
        if (name == null || !(down ? buttons.Add(name) : buttons.Remove(name))) return;
        Input("{\"type\":\"btn\",\"data\":{\"button\":\"" + name + "\",\"down\":" + (down ? "true" : "false") + "}}");
    }
    protected override void OnMouseDown(MouseEventArgs e)
    {
        Focus(); HidePointer();
        motion = e.Location;
        FlushMotion();
        Capture = true;
        Button(NameOfButton(e.Button),true);
    }
    protected override void OnMouseUp(MouseEventArgs e)
    {
        motion = e.Location;
        FlushMotion();
        Button(NameOfButton(e.Button),false);
        if (buttons.Count == 0) Capture = false;
    }
    protected override void OnMouseWheel(MouseEventArgs e)
    {
        if (!Focused) return;
        wheel += e.Delta;
        while (Math.Abs(wheel) >= 120) {
            string b = wheel > 0 ? "wheel-up" : "wheel-down";
            Button(b,true); Button(b,false);
            wheel -= Math.Sign(wheel) * 120;
        }
    }
    protected override void OnFormClosing(FormClosingEventArgs e)
    {
        if (guest.HasExited) { ShowPointer(); return; }
        e.Cancel = true;
        if (!ready) return;
        ReleaseInputs(); ShowPointer();
        if (MessageBox.Show(this, "请先在游戏中保存作品。已保存并准备退出虚拟机吗？",
            title, MessageBoxButtons.YesNo, MessageBoxIcon.Question, MessageBoxDefaultButton.Button2) != DialogResult.Yes) return;
        Text = title + "  |  正在请求退出，请等待虚拟机完成写盘";
        RequestPowerOff();
    }
    void RequestPowerOff()
    {
        Send("{\"execute\":\"send-key\",\"arguments\":{\"keys\":[{\"type\":\"qcode\",\"data\":\"power\"}]}}");
    }
}
