// Compile this file alongside ParacraftVM.cs only in the disposable VM tests.
// Exercise the same form callbacks as production without OS-wide input injection.
using System;
using System.IO;
using System.Linq;
using System.Threading.Tasks;
using System.Windows.Forms;
using System.Drawing;

sealed partial class ParacraftVM
{
    string checkFile;
    partial void CheckReply(string reply)
    {
        if (reply.Contains("\"error\"")) Record("QMP_FAIL " + reply);
    }
    partial void RunInputChecks(string[] args)
    {
        if (!args.Any(a=>a.Contains("snapshot=on")) || !args.Any(a=>a.Contains("restrict=on")))
            throw new InvalidOperationException("The input suite requires an isolated snapshot.");
        string log = args[Array.IndexOf(args,"-serial")+1].Substring(5);
        checkFile = Path.GetFileNameWithoutExtension(log) + "-checks.txt";
        File.WriteAllText(checkFile, "BOOT\n");
        CheckGuest(log);
    }
    void Record(string result)
    {
        File.AppendAllText(checkFile, DateTime.Now.ToString("HH:mm:ss.fff") + " " + result + "\n");
    }
    void Stroke(Keys key, bool down)
    {
        if (!Focused) throw new Exception("VM lost focus unexpectedly");
        int scan = (int)MapVirtualKey((uint)key, 0);
        if (key==Keys.PageUp || key==Keys.PageDown) scan |= 0x100;
        int bits = 1 | (scan << 16);
        if (!down) bits |= unchecked((int)0xc0000000);
        Message m = Message.Create(Handle,down?0x100:0x101,new IntPtr((int)key),new IntPtr(bits));
        if (!PreProcessMessage(ref m)) WndProc(ref m);
    }
    async Task Tap(int duration, params Keys[] combo)
    {
        Record("CASE " + string.Join("+",combo.Select(k=>k.ToString())));
        foreach(Keys k in combo) { Stroke(k,true); if(combo.Length>1) await Task.Delay(100); }
        await Task.Delay(duration);
        foreach(Keys k in combo.Reverse()) { Stroke(k,false); if(combo.Length>1) await Task.Delay(55); }
        await Task.Delay(650);
        if(held.Count!=0) throw new Exception("Keys still held after tap");
    }
    async Task SwitchWindow(bool withKeys)
    {
        if(withKeys) {
            Stroke(Keys.ControlKey,true); Stroke(Keys.ShiftKey,true); Stroke(Keys.Menu,true);
            await Task.Delay(350);
        }
        using(var other = new Form { Text="VM input test", ClientSize=new Size(200,60), ShowInTaskbar=false }) {
            other.Show(this); other.Activate(); other.Focus();
            await Task.Delay(520);
            if (Focused || !other.Focused || held.Count!=0 || buttons.Count!=0) throw new Exception("Failed to release on focus loss");
            other.Close();
        }
        Activate(); Focus();
        await Task.Delay(550);
        if(!Focused || held.Count!=0 || buttons.Count!=0) throw new Exception("Focus not restored");
        Record("SWITCH_OK held=0 buttons=0");
    }
    bool GuestReady(string log)
    {
        if (!ready || !File.Exists(log)) return false;
        using(var f=new FileStream(log,FileMode.Open,FileAccess.Read,FileShare.ReadWrite))
        using(var reader=new StreamReader(f)) return reader.ReadToEnd().Contains("CLIENT_READY");
    }
    async void CheckGuest(string log)
    {
        try {
            for (int n=0;n<340;n++) {
                if (GuestReady(log)) break;
                await Task.Delay(500);
            }
            if (!GuestReady(log)) throw new Exception("Boot timeout");
            Activate(); Focus();
            await Task.Delay(400);
            await SwitchWindow(true);
            OnMouseMove(new MouseEventArgs(MouseButtons.None,0,830,510,0));
            await Task.Delay(1600);
            foreach(Keys k in new []{Keys.W,Keys.A,Keys.S,Keys.D,Keys.Space}) await Tap(640,k);
            await SwitchWindow(false);
            await Tap(120,Keys.Escape);
            await Task.Delay(2200);
            await Tap(110,Keys.Escape);
            await SwitchWindow(true);
            await Tap(180,Keys.ControlKey,Keys.ShiftKey,Keys.P);
            await Tap(150,Keys.ControlKey,Keys.Menu,Keys.PageUp);
            await Tap(150,Keys.ControlKey,Keys.Menu,Keys.PageDown);
            await Tap(150,Keys.ControlKey,Keys.F);
            await Task.Delay(2200);
            await Tap(100,Keys.Escape);
            await SwitchWindow(false);
            await Tap(180,Keys.ControlKey,Keys.G);
            await Tap(180,Keys.ControlKey,Keys.G);
            await Tap(440,Keys.W);
            await Tap(440,Keys.S);
            OnMouseDown(new MouseEventArgs(MouseButtons.Right,1,830,510,0));
            for(int i=1;i<=10;i++) {
                OnMouseMove(new MouseEventArgs(MouseButtons.Right,0,830+8*i,510-3*i,0));
                await Task.Delay(70);
            }
            await SwitchWindow(false);
            await Task.Delay(900);
            if (Text.Contains("失败") || awaitingReply || commands.Count!=0) throw new Exception("QMP not drained");
            Record("HOST_CHECKS_OK");
        } catch(Exception e) { Record("FAILED "+e.Message); }
        ReleaseInputs();
        RequestPowerOff();
        await Task.Delay(18000);
        if(!guest.HasExited) {
            Record("POWER_TIMEOUT");
            // Only the isolated test build on a temporary disk may quit here.
            Send("{\"execute\":\"quit\"}");
        }
    }
}
