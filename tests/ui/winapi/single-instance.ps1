param([Parameter(Mandatory)][string]$Player)
$ErrorActionPreference = 'Stop'
$Player = (Resolve-Path -LiteralPath $Player).Path
if (Get-Process musikcube-winapi -ErrorAction SilentlyContinue) {
    throw "Close the WinAPI player before testing its default launch behavior."
}

Add-Type -ReferencedAssemblies System.Windows.Forms -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows.Forms;

public static class PlayerWindow {
    private delegate bool Visit(IntPtr window, IntPtr data);
    [DllImport("user32.dll")] private static extern bool EnumWindows(Visit callback, IntPtr data);
    [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr window, out int pid);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] private static extern int GetClassName(IntPtr window, StringBuilder name, int size);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr window, int control);
    [DllImport("user32.dll")] public static extern IntPtr GetLastActivePopup(IntPtr window);
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr window);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr window, int command);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr window, int message, int command, int data);

    [DllImport("user32.dll", CharSet=CharSet.Unicode)] private static extern IntPtr SendMessageW(IntPtr window, int message, int value, string text);
    [DllImport("user32.dll")] private static extern IntPtr SendMessageW(IntPtr window, int message, IntPtr value, IntPtr data);
    [DllImport("user32.dll")] private static extern bool IsWindowEnabled(IntPtr window);
    [DllImport("user32.dll")] private static extern bool GetGUIThreadInfo(uint thread, ref GuiThreadInfo info);
    [StructLayout(LayoutKind.Sequential)]
    private struct GuiThreadInfo {
        public int Size, Flags;
        public IntPtr Active, Focus, Capture, MenuOwner, MoveSize, Caret;
        public int Left, Top, Right, Bottom;
    }

    public static void CheckLibraryNameEdit(int pid, IntPtr dialog) {
        const int NewLibrary = 2311, Name = 2002, LibraryList = 2309;
        const int Click = 0xf5, SetText = 0xc, KeyDown = 0x100, Enter = 13;
        const int NextControl = 0x28, ItemCount = 0x1004, Apply = 1;
        var list = GetDlgItem(dialog, LibraryList);
        int rows = SendMessageW(list, ItemCount, 0, null).ToInt32();
        SendMessageW(GetDlgItem(dialog, NewLibrary), Click, 0, null);
        var edit = GetDlgItem(dialog, Name);
        int owner;
        var editThread = GetWindowThreadProcessId(edit, out owner);
        var info = new GuiThreadInfo { Size = Marshal.SizeOf(typeof(GuiThreadInfo)) };
        if (owner != pid || !GetGUIThreadInfo(editThread, ref info) || info.Focus != edit) {
            throw new Exception("New library did not focus the name field");
        }
        foreach (var blank in new[] { "", "   " }) {
            if (blank.Length != 0) {
                SendMessageW(edit, SetText, 0, blank);
            }
            SendMessageW(edit, KeyDown, Enter, 1);
            if (!GetGUIThreadInfo(editThread, ref info) || info.Focus != edit || !IsWindowVisible(dialog)) {
                throw new Exception("Enter left the blank library name field");
            }
            SendMessageW(dialog, NextControl, list, (IntPtr)1);
            if (SendMessageW(list, ItemCount, 0, null).ToInt32() != rows || !IsWindowEnabled(GetDlgItem(dialog, Apply))) {
                throw new Exception("Leaving the blank name kept an unnamed library");
            }
            SendMessageW(GetDlgItem(dialog, NewLibrary), Click, 0, null);
        }
        SendMessageW(edit, SetText, 0, "Test library");

        /* Enter should return focus to the list without applying the draft. */
        const uint Hide = 0x8003, Focus = 0x8005;
        bool done = false, accepted = false;
        WinEvent changed = delegate(IntPtr hook, uint kind, IntPtr window, int obj, int child, uint thread, uint time) {
            if (kind == Focus && window == list) {
                accepted = done = true;
            }
            if (kind == Hide && window == dialog) {
                done = true;
            }
        };
        var listener = SetWinEventHook(Hide, Focus, IntPtr.Zero, changed, pid, 0, 0);
        if (listener == IntPtr.Zero) {
            throw new Exception("Could not observe name edit");
        }
        try {
            using (var deadline = new Timer { Interval = 3000 }) {
                deadline.Tick += (sender, args) => done = true;
                deadline.Start();
                PostMessageW(edit, KeyDown, Enter, 1);
                while (!done && WaitMessage()) {
                    Application.DoEvents();
                }
            }
            if (!IsWindowVisible(dialog)) {
                throw new Exception("Enter in the library name closed the dialog");
            }
            if (!accepted) {
                throw new Exception("Enter did not return focus to the library list");
            }
        } finally {
            UnhookWinEvent(listener);
            GC.KeepAlive(changed);
        }
        SendMessageW(dialog, NextControl, edit, (IntPtr)1);
        SendMessageW(edit, SetText, 0, "");
        SendMessageW(dialog, NextControl, list, (IntPtr)1);
        if (SendMessageW(list, ItemCount, 0, null).ToInt32() != rows + 1 || !IsWindowEnabled(GetDlgItem(dialog, Apply))) {
            throw new Exception("Leaving a cleared rename did not preserve the named library");
        }
    }

    // wait for the requested window state, including the end of the close-to-tray fade.
    private delegate void WinEvent(IntPtr hook, uint kind, IntPtr window, int obj, int child, uint thread, uint time);
    [DllImport("user32.dll")] private static extern IntPtr SetWinEventHook(uint first, uint last, IntPtr module, WinEvent callback, int pid, uint thread, uint flags);
    [DllImport("user32.dll")] private static extern bool UnhookWinEvent(IntPtr hook);

    [DllImport("user32.dll")] private static extern bool WaitMessage();

    public static IntPtr WaitForFrame(int pid, bool visible, bool localLibraries = false) {
        bool done = false;
        using (var deadline = new Timer { Interval = 12000 }) {
            Func<IntPtr> ready = () => {
                var frame = Find(pid);
                if (localLibraries && frame != IntPtr.Zero) {
                    var dialog = GetLastActivePopup(frame);
                    const int OpenLibrary = 2804;
                    if (GetDlgItem(dialog, OpenLibrary) == IntPtr.Zero) return IntPtr.Zero;
                    frame = dialog;
                }
                return frame != IntPtr.Zero && IsWindowVisible(frame) == visible ? frame : IntPtr.Zero;
            };
            WinEvent changed = delegate(IntPtr hook, uint kind, IntPtr window, int obj, int child, uint thread, uint time) {
                if (obj == 0 && ready() != IntPtr.Zero) done = true;
            };
            const uint Show = 0x8002, Hide = 0x8003;
            var listener = SetWinEventHook(Show, Hide, IntPtr.Zero, changed, pid, 0, 0);
            if (listener == IntPtr.Zero) throw new Exception("Could not observe player windows");
            try {
                if (ready() == IntPtr.Zero) {
                    deadline.Tick += (sender, args) => done = true;
                    deadline.Start();
                    while (!done && WaitMessage()) Application.DoEvents();
                }
                return ready();
            } finally {
                UnhookWinEvent(listener);
                GC.KeepAlive(changed);
            }
        }
    }

    public static IntPtr Find(int process) {
        var frame = IntPtr.Zero;
        var name = new StringBuilder(256);
        EnumWindows(delegate(IntPtr window, IntPtr data) {
            int owner;
            GetWindowThreadProcessId(window, out owner);
            if (owner == process && GetClassName(window, name, name.Capacity) > 0 && name.ToString() == "MusikcubeWtl") {
                frame = window;
                return false;
            }
            return true;
        }, IntPtr.Zero);
        return frame;
    }
}
'@

$children = [System.Collections.Generic.List[System.Diagnostics.Process]]::new()
$root = Join-Path ([System.IO.Path]::GetTempPath()) ("musikcube-instance-" + [guid]::NewGuid())

function Start-TestPlayer([string]$Arguments = '') {
    $profileDir = Join-Path $root $children.Count.ToString()
    New-Item -ItemType Directory -Path $profileDir | Out-Null
    $info = [System.Diagnostics.ProcessStartInfo]::new($Player, $Arguments)
    $info.UseShellExecute = $false
    New-Item -ItemType Directory -Path (Join-Path $profileDir 'musikcube') | Out-Null
    [IO.File]::WriteAllText((Join-Path $profileDir 'musikcube/settings.json'), '{"WtlCloseToTray":true}')
    # a saved, closed remote keeps first-use setup from opening before the explicit --indexer launch.
    $libraries = '{"servers":[{"id":1,"name":"Test server","host":"127.0.0.1","metadata_port":1}],"tabs":[0],"selected":0}'
    [IO.File]::WriteAllText((Join-Path $profileDir 'musikcube/libraries.json'), $libraries)
    $info.WorkingDirectory = $profileDir
    $info.EnvironmentVariables['APPDATA'] = $profileDir
    $info.EnvironmentVariables['LOCALAPPDATA'] = $profileDir
    $child = [System.Diagnostics.Process]::Start($info)
    $children.Add($child)
    return $child
}

function Get-PlayerFrame($Child) {
    $frame = [PlayerWindow]::WaitForFrame($Child.Id, $true, $false)
    if (!$frame.ToInt64()) { throw "Player did not create a main window" }
    return $frame
}

function Assert-Redirected($Child) {
    if (!$Child.WaitForExit(5000) -or $Child.ExitCode -ne 0) { throw "Second launch did not exit successfully" }
}

function Stop-TestPlayer($Child) {
    if (!$Child.HasExited) {
        $frame = [PlayerWindow]::Find($Child.Id)
        if ($frame.ToInt64()) {
            # WM_COMMAND, IDM_EXIT
            [PlayerWindow]::PostMessageW($frame, 0x111, 2836, 0) | Out-Null
        }
        if (!$Child.WaitForExit(5000)) { $Child.Kill(); $Child.WaitForExit() }
    }
}

try {
    $first = Start-TestPlayer
    $frame = Get-PlayerFrame $first

    # WM_CLOSE should take the same path as clicking the close button.
    $sent = [PlayerWindow]::PostMessageW($frame, 0x10, 0, 0)
    $hidden = [PlayerWindow]::WaitForFrame($first.Id, $false, $false)
    if (!$sent -or $hidden -ne $frame) {
        throw "Closing the player did not hide it to the tray"
    }

    # Launch from an active window, just as when opening the player from Explorer.
    # Background processes cannot grant foreground permission on Windows.
    Add-Type -AssemblyName System.Windows.Forms
    $launcher = New-Object System.Windows.Forms.Form
    $launcher.Text = "musikcube launch test"
    $launcher.WindowState = 'Minimized'
    $launcher.Show()
    $launcher.WindowState = 'Normal'
    $launcher.Activate()
    [Windows.Forms.Application]::DoEvents()
    if ([PlayerWindow]::GetForegroundWindow() -ne $launcher.Handle) {
        throw "Run the launch test on an interactive desktop."
    }

    Assert-Redirected (Start-TestPlayer)
    if (![PlayerWindow]::IsWindowVisible($frame) -or [PlayerWindow]::GetForegroundWindow() -ne $frame) {
        throw "Relaunch did not bring the hidden player to the foreground"
    }

    $agent = Start-TestPlayer '--allow-multiple-instances --library'
    $other = Get-PlayerFrame $agent

    # Hide the independent window and minimize the original.
    [PlayerWindow]::ShowWindow($other, 0) | Out-Null
    [PlayerWindow]::ShowWindow($frame, 6) | Out-Null
    Assert-Redirected (Start-TestPlayer '--library')
    if ([PlayerWindow]::IsIconic($frame) -or [PlayerWindow]::IsWindowVisible($other)) {
        throw "Relaunch did not restore the original player"
    }

    # A dialog owned by the player should receive focus on a later launch.
    Assert-Redirected (Start-TestPlayer '--indexer')
    $dialog = [PlayerWindow]::WaitForFrame($first.Id, $true, $true)
    if ($dialog -eq [IntPtr]::Zero) { throw "Missing Local Libraries dialog" }
    $launcher.Activate()
    [Windows.Forms.Application]::DoEvents()
    Assert-Redirected (Start-TestPlayer)
    if ([PlayerWindow]::GetForegroundWindow() -ne $dialog) { throw "Dialog did not take foreground" }
    [PlayerWindow]::CheckLibraryNameEdit($first.Id, $dialog)
    # WM_COMMAND, IDCANCEL
    [PlayerWindow]::PostMessageW($dialog, 0x111, 2, 0) | Out-Null
    Stop-TestPlayer $first

    # Two launches with no primary must agree on a single replacement.
    $pair = @((Start-TestPlayer), (Start-TestPlayer))
    $handles = foreach ($process in $pair) {
        $signal = [Threading.ManualResetEvent]::new($false)
        $signal.SafeWaitHandle = [Microsoft.Win32.SafeHandles.SafeWaitHandle]::new($process.Handle, $false)
        $signal
    }
    $redirect = [Threading.WaitHandle]::WaitAny($handles, 15000)
    foreach ($handle in $handles) { $handle.Dispose() }
    if ($redirect -eq [Threading.WaitHandle]::WaitTimeout) { throw "Concurrent launches both stayed open" }
    Assert-Redirected $pair[$redirect]
    Get-PlayerFrame $pair[1 - $redirect] | Out-Null
    Write-Output 'Single-instance checks passed.'
}
finally {
    if ($launcher) { $launcher.Dispose() }
    foreach ($child in $children) {
        Stop-TestPlayer $child
        $child.Dispose()
    }
    $fixture = (Resolve-Path -LiteralPath $root).Path
    if ((Split-Path -Parent $fixture) -eq [System.IO.Path]::GetTempPath().TrimEnd('\') -and $fixture -eq $root) {
        Remove-Item -LiteralPath $fixture -Recurse -Force
    }
}
