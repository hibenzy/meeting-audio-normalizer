[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$GuiPath
)

$ErrorActionPreference = 'Stop'
$resolvedGuiPath = (Resolve-Path -LiteralPath $GuiPath).Path
$validationRoot = Join-Path ([System.IO.Path]::GetTempPath()) (
    'MeetingAudioNormalizerGuiValidation-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $validationRoot | Out-Null
$validationGuiPath = Join-Path $validationRoot (
    'meeting_normalizer_gui_validation_' + [guid]::NewGuid().ToString('N') + '.exe')
Copy-Item -LiteralPath $resolvedGuiPath -Destination $validationGuiPath
$guiName = [System.IO.Path]::GetFileNameWithoutExtension($validationGuiPath)

$existingInstance = Get-Process -Name $guiName -ErrorAction SilentlyContinue
if ($existingInstance) {
    throw "Close all Meeting Audio Normalizer GUI instances before running layout validation."
}

$nativeCode = @'
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

public static class GuiLayoutValidator
{
    private const uint WmCommand = 0x0111;
    private const uint WmGetMinMaxInfo = 0x0024;
    private const uint WmDpiChanged = 0x02E0;
    private const uint CbSetCurSel = 0x014E;
    private const uint CbGetCurSel = 0x0147;
    private const uint CbnSelChange = 1;
    private const uint SwpNoZOrder = 0x0004;
    private const uint SwpNoActivate = 0x0010;
    private const int SwMaximize = 3;
    private const int SwRestore = 9;

    [DllImport("user32.dll")]
    private static extern bool EnumWindows(EnumProc callback, IntPtr parameter);
    [DllImport("user32.dll")]
    private static extern bool EnumChildWindows(IntPtr parent, EnumProc callback, IntPtr parameter);
    [DllImport("user32.dll")]
    private static extern uint GetWindowThreadProcessId(IntPtr window, out uint processId);
    [DllImport("user32.dll")]
    private static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern int GetWindowTextW(IntPtr window, StringBuilder text, int maximumLength);
    [DllImport("user32.dll")]
    private static extern bool GetWindowRect(IntPtr window, out Rect rectangle);
    [DllImport("user32.dll")]
    private static extern bool GetClientRect(IntPtr window, out Rect rectangle);
    [DllImport("user32.dll")]
    private static extern IntPtr MonitorFromWindow(IntPtr window, uint flags);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern bool GetMonitorInfoW(IntPtr monitor, ref MonitorInfo info);
    [DllImport("user32.dll")]
    private static extern bool ClientToScreen(IntPtr window, ref Point point);
    [DllImport("user32.dll")]
    private static extern bool SetWindowPos(IntPtr window, IntPtr insertAfter,
        int x, int y, int width, int height, uint flags);
    [DllImport("user32.dll")]
    private static extern bool ShowWindow(IntPtr window, int command);
    [DllImport("user32.dll")]
    private static extern IntPtr SendMessage(IntPtr window, uint message,
        IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")]
    private static extern IntPtr GetDlgItem(IntPtr window, int controlId);
    [DllImport("user32.dll")]
    private static extern bool PostMessage(IntPtr window, uint message,
        IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")]
    private static extern uint GetDpiForWindow(IntPtr window);
    [DllImport("user32.dll")]
    private static extern IntPtr SetThreadDpiAwarenessContext(IntPtr dpiContext);
    [DllImport("kernel32.dll")]
    private static extern int MulDiv(int number, int numerator, int denominator);

    private delegate bool EnumProc(IntPtr window, IntPtr parameter);

    [StructLayout(LayoutKind.Sequential)]
    private struct Rect
    {
        public int Left;
        public int Top;
        public int Right;
        public int Bottom;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Point
    {
        public int X;
        public int Y;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct MinMaxInfo
    {
        public Point Reserved;
        public Point MaximumSize;
        public Point MaximumPosition;
        public Point MinimumTrackSize;
        public Point MaximumTrackSize;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct MonitorInfo
    {
        public int Size;
        public Rect Monitor;
        public Rect Work;
        public uint Flags;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)]
        public string Device;
    }

    private sealed class ChildWindow
    {
        public string Caption;
        public Rect Bounds;
    }

    public static string Run(string executablePath)
    {
        IntPtr previousDpiContext = SetThreadDpiAwarenessContext(new IntPtr(-4));
        if (previousDpiContext == IntPtr.Zero)
        {
            throw new InvalidOperationException("Unable to set the layout validator thread to Per-Monitor DPI Aware V2.");
        }

        var process = Process.Start(new ProcessStartInfo(executablePath)
        {
            UseShellExecute = false,
            WorkingDirectory = System.IO.Path.GetDirectoryName(executablePath)
        });

        try
        {
            process.WaitForInputIdle(5000);
            IntPtr window = FindVisibleWindow(process.Id, 5000);
            if (window == IntPtr.Zero)
            {
                throw new InvalidOperationException("The GUI did not create a visible main window.");
            }

            uint originalDpi = GetDpiForWindow(window);
            var results = new List<string>();
            ResizeForTest(window, 780, 660);
            Thread.Sleep(250);
            results.Add(Audit(window, "default"));

            if (!PostMessage(window, WmCommand, new IntPtr(1028), IntPtr.Zero))
            {
                throw new InvalidOperationException("Unable to open the APO device selector.");
            }
            IntPtr selector = FindVisibleWindowByTitle(process.Id,
                "APO \u8bbe\u5907\u9009\u62e9\u5668", 5000);
            if (selector == IntPtr.Zero)
            {
                throw new InvalidOperationException("The APO device selector did not open.");
            }
            IntPtr endpointList = GetDlgItem(selector, 206);
            IntPtr installButton = GetDlgItem(selector, 207);
            IntPtr restoreButton = GetDlgItem(selector, 208);
            IntPtr saveButton = GetDlgItem(selector, 1);
            IntPtr cancelButton = GetDlgItem(selector, 2);
            if (endpointList == IntPtr.Zero || installButton == IntPtr.Zero ||
                restoreButton == IntPtr.Zero || saveButton == IntPtr.Zero ||
                cancelButton == IntPtr.Zero ||
                WindowText(installButton) != "\u5b89\u88c5\u6240\u9009 APO" ||
                WindowText(restoreButton) != "\u6062\u590d\u6548\u679c\u94fe")
            {
                throw new InvalidOperationException(
                    "The APO selector is missing its endpoint list or restore/install/save/cancel controls.");
            }
            Rect selectorClient;
            GetClientRect(selector, out selectorClient);
            var selectorOrigin = new Point();
            ClientToScreen(selector, ref selectorOrigin);
            Rect endpointListBounds;
            Rect installButtonBounds;
            Rect restoreButtonBounds;
            Rect saveButtonBounds;
            Rect cancelButtonBounds;
            GetWindowRect(endpointList, out endpointListBounds);
            GetWindowRect(installButton, out installButtonBounds);
            GetWindowRect(restoreButton, out restoreButtonBounds);
            GetWindowRect(saveButton, out saveButtonBounds);
            GetWindowRect(cancelButton, out cancelButtonBounds);
            if (!InsideClient(endpointListBounds, selectorOrigin, selectorClient) ||
                !InsideClient(installButtonBounds, selectorOrigin, selectorClient) ||
                !InsideClient(restoreButtonBounds, selectorOrigin, selectorClient) ||
                !InsideClient(saveButtonBounds, selectorOrigin, selectorClient) ||
                !InsideClient(cancelButtonBounds, selectorOrigin, selectorClient) ||
                Intersects(endpointListBounds, installButtonBounds) ||
                Intersects(endpointListBounds, restoreButtonBounds) ||
                Intersects(restoreButtonBounds, installButtonBounds) ||
                Intersects(restoreButtonBounds, saveButtonBounds) ||
                Intersects(restoreButtonBounds, cancelButtonBounds) ||
                Intersects(installButtonBounds, saveButtonBounds) ||
                Intersects(saveButtonBounds, cancelButtonBounds) ||
                Intersects(installButtonBounds, cancelButtonBounds))
            {
                throw new InvalidOperationException(
                    "The APO selector's device list and action buttons overlap or leave the dialog.");
            }
            int endpointRowCount = SendMessage(endpointList, 0x1004,
                IntPtr.Zero, IntPtr.Zero).ToInt32();
            int checkedRowCount = CountCheckedRows(endpointList, endpointRowCount);
            if (checkedRowCount != 0)
            {
                throw new InvalidOperationException(String.Format(
                    "The isolated GUI copy unexpectedly started with {0} selected APO endpoints.",
                    checkedRowCount));
            }
            results.Add(String.Format(
                "APO selector: {0} rows; restore/install/save/cancel controls present; no overlap/overflow.",
                endpointRowCount));
            HashSet<int> managerProcessesBefore = ExistingManagerProcessIds();
            SendMessage(selector, WmCommand, new IntPtr(208), restoreButton);
            if (IsWindowVisible(selector))
            {
                throw new InvalidOperationException(
                    "The APO selector did not close after the empty restore request.");
            }
            Thread.Sleep(250);
            HashSet<int> managerProcessesAfterRestore = ExistingManagerProcessIds();
            foreach (int processId in managerProcessesAfterRestore)
            {
                if (!managerProcessesBefore.Contains(processId))
                {
                    throw new InvalidOperationException(
                        "The APO manager was launched despite the empty restore selection.");
                }
            }
            if (!PostMessage(window, WmCommand, new IntPtr(1028), IntPtr.Zero))
            {
                throw new InvalidOperationException("Unable to reopen the APO device selector.");
            }
            selector = FindVisibleWindowByTitle(process.Id,
                "APO \u8bbe\u5907\u9009\u62e9\u5668", 5000);
            if (selector == IntPtr.Zero)
            {
                throw new InvalidOperationException("The APO device selector did not reopen.");
            }
            endpointList = GetDlgItem(selector, 206);
            installButton = GetDlgItem(selector, 207);
            SendMessage(selector, WmCommand, new IntPtr(207), installButton);
            if (IsWindowVisible(selector))
            {
                throw new InvalidOperationException(
                    "The APO selector did not close after the empty install request.");
            }
            Thread.Sleep(250);
            HashSet<int> managerProcessesAfter = ExistingManagerProcessIds();
            foreach (int processId in managerProcessesAfter)
            {
                if (!managerProcessesBefore.Contains(processId))
                {
                    throw new InvalidOperationException(
                        "The APO manager was launched despite the empty install selection.");
                }
            }
            results.Add("APO restore gate: empty selection was rejected before launching the elevated manager.");
            results.Add("APO install gate: empty selection was rejected before launching the elevated manager.");

            var defaultNarrowSizes = new[]
            {
                new Point { X = 700, Y = 660 },
                new Point { X = 640, Y = 660 },
                new Point { X = 500, Y = 660 }
            };
            foreach (Point size in defaultNarrowSizes)
            {
                ResizeForTest(window, size.X, size.Y);
                Thread.Sleep(250);
                results.Add(Audit(window, String.Format(
                    "default at constrained {0}x{1}", size.X, size.Y)));
            }

            ResizeForTest(window, 780, 660);
            Thread.Sleep(250);

            SendMessage(window, WmCommand, new IntPtr(1020), IntPtr.Zero);
            Thread.Sleep(250);
            results.Add(Audit(window, "advanced"));

            SendMessage(window, WmCommand, new IntPtr(1021), IntPtr.Zero);
            Thread.Sleep(250);
            results.Add(Audit(window, "advanced + diagnostics"));

            IntPtr uiScaleCombo = GetDlgItem(window, 1023);
            for (int index = 0; index < 8; index++)
            {
                SendMessage(uiScaleCombo, CbSetCurSel, new IntPtr(index), IntPtr.Zero);
                IntPtr notification = new IntPtr((int)((CbnSelChange << 16) | 1023));
                SendMessage(window, WmCommand, notification, uiScaleCombo);
                Thread.Sleep(250);
                int appliedIndex = SendMessage(uiScaleCombo, CbGetCurSel,
                    IntPtr.Zero, IntPtr.Zero).ToInt32();
                results.Add(Audit(window, String.Format(
                    "advanced + diagnostics requested UI scale {0}%; applied {1}%",
                    80 + index * 10, 80 + appliedIndex * 10)));
            }
            SendMessage(uiScaleCombo, CbSetCurSel, new IntPtr(2), IntPtr.Zero);
            SendMessage(window, WmCommand,
                new IntPtr((int)((CbnSelChange << 16) | 1023)), uiScaleCombo);
            Thread.Sleep(250);

            ResizeForTest(window, 780, 680);
            Thread.Sleep(250);
            results.Add(Audit(window, "advanced + diagnostics at compact minimum"));

            var constrainedSizes = new[]
            {
                new Point { X = 780, Y = 600 },
                new Point { X = 780, Y = 520 },
                new Point { X = 780, Y = 440 },
                new Point { X = 700, Y = 680 },
                new Point { X = 640, Y = 600 },
                new Point { X = 640, Y = 440 },
                new Point { X = 600, Y = 600 },
                new Point { X = 500, Y = 440 }
            };
            foreach (Point size in constrainedSizes)
            {
                ResizeForTest(window, size.X, size.Y);
                Thread.Sleep(250);
                results.Add(Audit(window, String.Format(
                    "advanced + diagnostics at constrained {0}x{1}", size.X, size.Y)));
            }

            ResizeForTest(window, 1100, 900);
            Thread.Sleep(250);
            results.Add(Audit(window, "resized"));

            ShowWindow(window, SwMaximize);
            Thread.Sleep(250);
            results.Add(Audit(window, "maximized", false));

            ShowWindow(window, SwRestore);
            Thread.Sleep(250);
            results.Add(Audit(window, "restored"));

            IntPtr scaleNotification = new IntPtr((int)((CbnSelChange << 16) | 1023));
            SendMessage(uiScaleCombo, CbSetCurSel, new IntPtr(7), IntPtr.Zero);
            SendMessage(window, WmCommand, scaleNotification, uiScaleCombo);
            Thread.Sleep(250);
            ShowWindow(window, SwMaximize);
            Thread.Sleep(250);
            results.Add(Audit(window, "maximized at largest supported UI scale", false));
            ShowWindow(window, SwRestore);
            Thread.Sleep(250);
            results.Add(Audit(window, "restored at largest supported UI scale"));
            SendMessage(uiScaleCombo, CbSetCurSel, new IntPtr(2), IntPtr.Zero);
            SendMessage(window, WmCommand, scaleNotification, uiScaleCombo);
            Thread.Sleep(250);

            SimulateDpiChange(window, 120, 780, 680);
            Thread.Sleep(250);
            results.Add(AssertMinimumTrackSize(window, 120, 440, 688,
                "simulated WM_DPICHANGED at 125% (OS DPI unchanged)"));
            results.Add(Audit(window,
                "simulated WM_DPICHANGED layout at 125% (OS DPI unchanged)"));

            SimulateDpiChange(window, 144, 780, 680);
            Thread.Sleep(250);
            results.Add(AssertMinimumTrackSize(window, 144, 440, 688,
                "simulated WM_DPICHANGED at 150% (OS DPI unchanged)"));
            results.Add(Audit(window,
                "simulated WM_DPICHANGED layout at 150% (OS DPI unchanged)"));

            SimulateDpiChange(window, originalDpi, 1100, 900);
            Thread.Sleep(250);
            results.Add(Audit(window, String.Format(
                "simulated DPI restored to actual OS DPI {0}", originalDpi)));
            return String.Join(Environment.NewLine, results);
        }
        finally
        {
            // Keep the test isolated from the generated settings file by not saving
            // the temporary window placement on exit.
            if (!process.HasExited)
            {
                process.Kill();
                process.WaitForExit();
            }
            SetThreadDpiAwarenessContext(previousDpiContext);
        }
    }

    private static IntPtr FindVisibleWindow(int processId, int timeoutMilliseconds)
    {
        var deadline = DateTime.UtcNow.AddMilliseconds(timeoutMilliseconds);
        while (DateTime.UtcNow < deadline)
        {
            IntPtr found = IntPtr.Zero;
            EnumWindows((window, _) =>
            {
                uint ownerProcessId;
                GetWindowThreadProcessId(window, out ownerProcessId);
                if (ownerProcessId == (uint)processId && IsWindowVisible(window))
                {
                    found = window;
                    return false;
                }
                return true;
            }, IntPtr.Zero);

            if (found != IntPtr.Zero)
            {
                return found;
            }
            Thread.Sleep(100);
        }
        return IntPtr.Zero;
    }

    private static IntPtr FindVisibleWindowByTitle(
        int processId, string expectedTitle, int timeoutMilliseconds)
    {
        var deadline = DateTime.UtcNow.AddMilliseconds(timeoutMilliseconds);
        while (DateTime.UtcNow < deadline)
        {
            IntPtr found = IntPtr.Zero;
            EnumWindows((window, _) =>
            {
                uint ownerProcessId;
                GetWindowThreadProcessId(window, out ownerProcessId);
                if (ownerProcessId == (uint)processId && IsWindowVisible(window) &&
                    WindowText(window) == expectedTitle)
                {
                    found = window;
                    return false;
                }
                return true;
            }, IntPtr.Zero);
            if (found != IntPtr.Zero) return found;
            Thread.Sleep(100);
        }
        return IntPtr.Zero;
    }

    private static string WindowText(IntPtr window)
    {
        var text = new StringBuilder(256);
        GetWindowTextW(window, text, text.Capacity);
        return text.ToString();
    }

    private static int CountCheckedRows(IntPtr list, int rowCount)
    {
        const uint LvmGetItemState = 0x102C;
        const int LvIsStateImageMask = 0xF000;
        int checkedRows = 0;
        int checkboxRows = 0;
        for (int index = 0; index < rowCount; index++)
        {
            int state = SendMessage(list, LvmGetItemState, new IntPtr(index),
                new IntPtr(LvIsStateImageMask)).ToInt32();
            int image = (state & LvIsStateImageMask) >> 12;
            if (image == 2)
            {
                checkedRows++;
                checkboxRows++;
            }
            else if (image == 1)
            {
                checkboxRows++;
            }
            else if (image != 0)
            {
                throw new InvalidOperationException(String.Format(
                    "Unable to determine the APO checkbox state for row {0} (state image {1}).",
                    index, image));
            }
        }
        if (checkboxRows == 0)
        {
            throw new InvalidOperationException(
                "The APO selector contains no rows with readable playback checkboxes.");
        }
        return checkedRows;
    }

    private static HashSet<int> ExistingManagerProcessIds()
    {
        var processIds = new HashSet<int>();
        foreach (Process process in Process.GetProcessesByName(
            "meeting_normalizer_apo_manager"))
        {
            using (process) processIds.Add(process.Id);
        }
        return processIds;
    }

    private static bool InsideClient(Rect bounds, Point origin, Rect client)
    {
        return bounds.Left >= origin.X + client.Left &&
            bounds.Top >= origin.Y + client.Top &&
            bounds.Right <= origin.X + client.Right &&
            bounds.Bottom <= origin.Y + client.Bottom;
    }

    private static bool Intersects(Rect first, Rect second)
    {
        return first.Left < second.Right && second.Left < first.Right &&
            first.Top < second.Bottom && second.Top < first.Bottom;
    }

    private static string Audit(IntPtr window, string state, bool checkWorkArea = true)
    {
        var children = new List<ChildWindow>();
        EnumChildWindows(window, (child, _) =>
        {
            if (IsWindowVisible(child))
            {
                Rect bounds;
                GetWindowRect(child, out bounds);
                var caption = new StringBuilder(256);
                GetWindowTextW(child, caption, caption.Capacity);
                children.Add(new ChildWindow { Caption = caption.ToString(), Bounds = bounds });
            }
            return true;
        }, IntPtr.Zero);

        Rect client;
        GetClientRect(window, out client);
        var origin = new Point();
        ClientToScreen(window, ref origin);
        int clientLeft = origin.X + client.Left;
        int clientTop = origin.Y + client.Top;
        int clientRight = origin.X + client.Right;
        int clientBottom = origin.Y + client.Bottom;
        int outsideClient = 0;
        var outsideDetails = new List<string>();
        int overlaps = 0;
        var overlapDetails = new List<string>();
        Rect windowBounds;
        GetWindowRect(window, out windowBounds);
        var monitorInfo = new MonitorInfo { Size = Marshal.SizeOf(typeof(MonitorInfo)) };
        bool hasWorkArea = GetMonitorInfoW(MonitorFromWindow(window, 2), ref monitorInfo);
        bool outsideWorkArea = checkWorkArea && hasWorkArea &&
            (windowBounds.Left < monitorInfo.Work.Left ||
             windowBounds.Top < monitorInfo.Work.Top ||
             windowBounds.Right > monitorInfo.Work.Right ||
             windowBounds.Bottom > monitorInfo.Work.Bottom);

        foreach (ChildWindow child in children)
        {
            Rect bounds = child.Bounds;
            if (bounds.Left < clientLeft || bounds.Top < clientTop ||
                bounds.Right > clientRight || bounds.Bottom > clientBottom)
            {
                outsideClient++;
                outsideDetails.Add(String.Format("'{0}' ({1},{2},{3},{4})",
                    child.Caption, bounds.Left, bounds.Top, bounds.Right, bounds.Bottom));
            }
        }

        for (int first = 0; first < children.Count; first++)
        {
            Rect a = children[first].Bounds;
            for (int second = first + 1; second < children.Count; second++)
            {
                Rect b = children[second].Bounds;
                if (a.Left < b.Right && b.Left < a.Right &&
                    a.Top < b.Bottom && b.Top < a.Bottom)
                {
                    overlaps++;
                    overlapDetails.Add(String.Format(
                        "'{0}' ({1},{2},{3},{4}) intersects '{5}' ({6},{7},{8},{9})",
                        children[first].Caption, a.Left, a.Top, a.Right, a.Bottom,
                        children[second].Caption, b.Left, b.Top, b.Right, b.Bottom));
                }
            }
        }

        if (overlaps != 0 || outsideClient != 0 || outsideWorkArea)
        {
            throw new InvalidOperationException(String.Format(
                "{0}: {1} visible controls, {2} overlaps, {3} outside client area, " +
                "window outside work area={4}; window bounds=({5},{6},{7},{8}), " +
                "work area=({9},{10},{11},{12}), DPI={13}.",
                state, children.Count, overlaps, outsideClient, outsideWorkArea,
                windowBounds.Left, windowBounds.Top, windowBounds.Right, windowBounds.Bottom,
                monitorInfo.Work.Left, monitorInfo.Work.Top, monitorInfo.Work.Right,
                monitorInfo.Work.Bottom, GetDpiForWindow(window)) +
                (outsideDetails.Count == 0 ? String.Empty : " Outside: " +
                    String.Join("; ", outsideDetails)) +
                (overlapDetails.Count == 0 ? String.Empty : " Overlaps: " +
                    String.Join("; ", overlapDetails)));
        }

        return String.Format(
            "{0}: {1} visible controls; no overlap/overflow; window {2}x{3}, client {4}x{5}, DPI {6}.",
            state, children.Count, windowBounds.Right - windowBounds.Left,
            windowBounds.Bottom - windowBounds.Top, client.Right - client.Left,
            client.Bottom - client.Top, GetDpiForWindow(window));
    }

    private static void ResizeForTest(IntPtr window, int logicalWidth, int logicalHeight)
    {
        var monitorInfo = new MonitorInfo { Size = Marshal.SizeOf(typeof(MonitorInfo)) };
        if (!GetMonitorInfoW(MonitorFromWindow(window, 2), ref monitorInfo))
        {
            throw new InvalidOperationException("Unable to determine the test window's work area.");
        }

        uint dpi = GetDpiForWindow(window);
        int width = Math.Min(MulDiv(logicalWidth, (int)dpi, 96),
            monitorInfo.Work.Right - monitorInfo.Work.Left);
        int height = Math.Min(MulDiv(logicalHeight, (int)dpi, 96),
            monitorInfo.Work.Bottom - monitorInfo.Work.Top);
        int x = Math.Max(monitorInfo.Work.Left,
            Math.Min(80, monitorInfo.Work.Right - width));
        int y = Math.Max(monitorInfo.Work.Top,
            Math.Min(80, monitorInfo.Work.Bottom - height));
        SetWindowPos(window, IntPtr.Zero, x, y, width, height,
            SwpNoZOrder | SwpNoActivate);
    }

    private static void SimulateDpiChange(
        IntPtr window, uint dpi, int logicalWidth, int logicalHeight)
    {
        var monitorInfo = new MonitorInfo { Size = Marshal.SizeOf(typeof(MonitorInfo)) };
        if (!GetMonitorInfoW(MonitorFromWindow(window, 2), ref monitorInfo))
        {
            throw new InvalidOperationException("Unable to determine the test window's work area.");
        }

        int width = Math.Min(MulDiv(logicalWidth, (int)dpi, 96),
            monitorInfo.Work.Right - monitorInfo.Work.Left);
        int height = Math.Min(MulDiv(logicalHeight, (int)dpi, 96),
            monitorInfo.Work.Bottom - monitorInfo.Work.Top);
        int x = Math.Max(monitorInfo.Work.Left,
            Math.Min(monitorInfo.Work.Left + 40, monitorInfo.Work.Right - width));
        int y = Math.Max(monitorInfo.Work.Top,
            Math.Min(monitorInfo.Work.Top + 40, monitorInfo.Work.Bottom - height));
        var suggestedRect = new Rect
        {
            Left = x,
            Top = y,
            Right = x + width,
            Bottom = y + height
        };
        IntPtr rectPointer = Marshal.AllocHGlobal(Marshal.SizeOf(typeof(Rect)));
        try
        {
            Marshal.StructureToPtr(suggestedRect, rectPointer, false);
            int packedDpi = unchecked((int)((dpi << 16) | dpi));
            SendMessage(window, WmDpiChanged, new IntPtr(packedDpi), rectPointer);
        }
        finally
        {
            Marshal.FreeHGlobal(rectPointer);
        }
    }

    private static string AssertMinimumTrackSize(IntPtr window, int dpi,
        int expectedLogicalWidth, int expectedLogicalHeight, string state)
    {
        var info = new MinMaxInfo();
        IntPtr infoPointer = Marshal.AllocHGlobal(Marshal.SizeOf(typeof(MinMaxInfo)));
        try
        {
            Marshal.StructureToPtr(info, infoPointer, false);
            SendMessage(window, WmGetMinMaxInfo, IntPtr.Zero, infoPointer);
            info = (MinMaxInfo)Marshal.PtrToStructure(infoPointer, typeof(MinMaxInfo));
        }
        finally
        {
            Marshal.FreeHGlobal(infoPointer);
        }

        int expectedWidth = MulDiv(expectedLogicalWidth, dpi, 96);
        int expectedHeight = MulDiv(expectedLogicalHeight, dpi, 96);
        var monitorInfo = new MonitorInfo { Size = Marshal.SizeOf(typeof(MonitorInfo)) };
        if (GetMonitorInfoW(MonitorFromWindow(window, 2), ref monitorInfo))
        {
            int workWidth = monitorInfo.Work.Right - monitorInfo.Work.Left;
            int workHeight = monitorInfo.Work.Bottom - monitorInfo.Work.Top;
            expectedWidth = Math.Min(expectedWidth,
                workWidth);
            expectedHeight = Math.Min(expectedHeight,
                workHeight);
        }
        if (info.MinimumTrackSize.X != expectedWidth ||
            info.MinimumTrackSize.Y != expectedHeight)
        {
            throw new InvalidOperationException(String.Format(
                "{0}: minimum track size was {1}x{2}; expected {3}x{4}.",
                state, info.MinimumTrackSize.X, info.MinimumTrackSize.Y,
                expectedWidth, expectedHeight));
        }
        return String.Format("{0}: minimum track size scales to {1}x{2} pixels.",
            state, expectedWidth, expectedHeight);
    }
}
'@

Add-Type -TypeDefinition $nativeCode
[GuiLayoutValidator]::Run($validationGuiPath)
