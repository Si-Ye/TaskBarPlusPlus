"""Win32-only isolated test utilities. Own desktop and process, synthetic content."""
import ctypes as c
from ctypes import wintypes as w
from contextlib import contextmanager
import subprocess
import time
import uuid

u = c.WinDLL("user32", use_last_error=True)
k = c.WinDLL("kernel32", use_last_error=True)
g = c.WinDLL("gdi32", use_last_error=True)
gp = c.WinDLL("gdiplus", use_last_error=True)
H = w.HANDLE
u.CreateDesktopW.restype = H
u.CreateDesktopW.argtypes = [w.LPCWSTR, c.c_void_p, c.c_void_p, w.DWORD, w.DWORD, c.c_void_p]
u.SetThreadDesktop.argtypes = [H]
u.GetThreadDesktop.restype = H
u.CloseDesktop.argtypes = [H]
u.FindWindowExW.restype = H
u.FindWindowExW.argtypes = [H, H, w.LPCWSTR, w.LPCWSTR]
u.GetDlgItem.argtypes = [H, c.c_int]
u.GetDlgItem.restype = H
u.GetWindowThreadProcessId.argtypes = [H, c.POINTER(w.DWORD)]
u.GetWindowDC.restype = H
u.GetWindowDC.argtypes = [H]
u.SendMessageTimeoutW.argtypes = [H, w.UINT, c.c_size_t, c.c_ssize_t, w.UINT, w.UINT, c.POINTER(c.c_size_t)]
k.WaitForSingleObject.argtypes = [H, w.DWORD]
k.TerminateProcess.argtypes = [H, w.UINT]
k.CloseHandle.argtypes = [H]
g.CreateCompatibleDC.restype = H
g.CreateCompatibleDC.argtypes = [H]
g.CreateCompatibleBitmap.restype = H
g.CreateCompatibleBitmap.argtypes = [H, c.c_int, c.c_int]
g.SelectObject.restype = H
g.SelectObject.argtypes = [H, H]
u.PrintWindow.argtypes = [H, H, w.UINT]
u.GetWindowRect.argtypes = [H, c.POINTER(w.RECT)]
u.SetThreadDpiAwarenessContext(H(-4))


class Startup(c.Structure):
    _fields_ = [
        ("cb", w.DWORD),
        ("reserved", w.LPWSTR),
        ("desktop", w.LPWSTR),
        ("title", w.LPWSTR),
        ("fields", w.DWORD * 8),
        ("show", w.WORD),
        ("reserved2", w.WORD),
        ("extra", c.c_void_p),
        ("stdin", H),
        ("stdout", H),
        ("stderr", H),
    ]


class Process(c.Structure):
    _fields_ = [("process", H), ("thread", H), ("pid", w.DWORD), ("tid", w.DWORD)]


class GuiInfo(c.Structure):
    _fields_ = [
        ("cb", w.DWORD),
        ("flags", w.DWORD),
        ("active", H),
        ("focus", H),
        ("more", H * 4),
        ("caret", w.RECT),
    ]


class GdiStartup(c.Structure):
    _fields_ = [
        ("version", w.UINT),
        ("callback", H),
        ("suppress_thread", w.BOOL),
        ("suppress_codecs", w.BOOL),
    ]


def focus_id(tid):
    gui = GuiInfo()
    gui.cb = c.sizeof(gui)
    if not u.GetGUIThreadInfo(tid, c.byref(gui)):
        raise c.WinError(c.get_last_error())
    return u.GetDlgCtrlID(H(gui.focus)) if gui.focus else -1


def send(hwnd, msg, param=0, data=0):
    result = c.c_size_t()
    if not u.SendMessageTimeoutW(hwnd, msg, param, data, 2, 4000, c.byref(result)):
        raise c.WinError(c.get_last_error())
    return result.value


def key(hwnd, vk):
    assert u.PostMessageW(H(hwnd), 0x0100, vk, 1)
    assert u.PostMessageW(H(hwnd), 0x0101, vk, 0xC0000001)
    time.sleep(0.1)


def set_text(window, control, value):
    text = c.create_unicode_buffer(value)
    hwnd = u.GetDlgItem(window, control)
    assert send(hwnd, 0x0C, 0, c.addressof(text))
    send(window, 0x111, (0x300 << 16) | control, hwnd)


def click(window, control):
    child = u.GetDlgItem(window, control)
    assert child and u.IsWindowVisible(H(child)) and u.IsWindowEnabled(H(child)), control
    send(child, 0xF5)
    time.sleep(0.1)


def require_visible_control(window, control, timeout=3):
    """Wait for dialog initialization including layout, without clicking early."""
    start = time.perf_counter()
    while time.perf_counter() - start < timeout:
        target = u.GetDlgItem(window, control)
        if target and u.IsWindowVisible(H(target)) and u.IsWindowEnabled(H(target)):
            return target
        if not u.IsWindow(H(window)):
            raise AssertionError(f"dialog was destroyed before showing control {control}")
        time.sleep(.01)
    raise AssertionError(f"control {control} did not become visible and enabled")


def snapshot(window, name, out):
    time.sleep(0.18)
    rect = w.RECT()
    assert u.GetWindowRect(window, c.byref(rect))
    dc = u.GetWindowDC(window)
    mem = g.CreateCompatibleDC(dc)
    bmp = g.CreateCompatibleBitmap(dc, rect.right - rect.left, rect.bottom - rect.top)
    prev = g.SelectObject(mem, bmp)
    try:
        assert u.PrintWindow(window, mem, 2)
        # PrintWindow sends drawing to another process. Synchronize with
        # the target's next dispatch before reading back the shared bitmap.
        send(window, 0)
        time.sleep(0.08)
        assert g.GdiFlush()
        g.SelectObject(mem, prev)
        image = H()
        encoder = (c.c_ubyte * 16).from_buffer_copy(
            uuid.UUID("557cf406-1a04-11d3-9a73-0000f81ef32e").bytes_le
        )
        assert gp.GdipCreateBitmapFromHBITMAP(H(bmp), None, c.byref(image)) == 0
        try:
            assert gp.GdipSaveImageToFile(image, str(out / (name + ".png")), c.byref(encoder), None) == 0
        finally:
            gp.GdipDisposeImage(image)
    finally:
        g.DeleteObject(H(bmp))
        g.DeleteDC(H(mem))
        u.ReleaseDC(H(window), H(dc))


@contextmanager
def private_desktop():
    name = "TBPP.Native." + uuid.uuid4().hex
    old = u.GetThreadDesktop(k.GetCurrentThreadId())
    desktop = u.CreateDesktopW(name, None, None, 0, 0x01FF, None)
    if not desktop or not u.SetThreadDesktop(desktop):
        raise c.WinError(c.get_last_error())
    token = H()
    assert gp.GdiplusStartup(c.byref(token), c.byref(GdiStartup(1)), None) == 0
    try:
        yield name
    finally:
        gp.GdiplusShutdown(token)
        u.SetThreadDesktop(old)
        u.CloseDesktop(desktop)


def window_for(pid, cls, control=None, wait=6):
    deadline = time.monotonic() + wait
    while time.monotonic() < deadline:
        cursor = None
        while True:
            cursor = u.FindWindowExW(None, cursor, cls, None)
            if not cursor:
                break
            owner = w.DWORD()
            if (
                u.GetWindowThreadProcessId(cursor, c.byref(owner))
                and owner.value == pid
                and (not control or u.GetDlgItem(cursor, control))
            ):
                return cursor
        time.sleep(0.06)
    return None


@contextmanager
def native_process(executable, desktop, cwd, params, window_class, control=None):
    info = Startup()
    info.cb = c.sizeof(info)
    info.desktop = desktop
    proc = Process()
    cmd = c.create_unicode_buffer(subprocess.list2cmdline([str(executable), *params]))
    if not k.CreateProcessW(
        str(executable), cmd, None, None, False, 0, None, str(cwd), c.byref(info), c.byref(proc)
    ):
        raise c.WinError(c.get_last_error())
    k.CloseHandle(proc.thread)
    wnd = None
    try:
        wnd = window_for(proc.pid, window_class, control)
        if not wnd:
            raise RuntimeError("Test window unavailable: " + window_class)
        time.sleep(0.38)
        yield wnd, proc
    finally:
        if k.WaitForSingleObject(proc.process, 0) != 0:
            pid = w.DWORD()
            if wnd and u.GetWindowThreadProcessId(wnd, c.byref(pid)) and pid.value == proc.pid:
                u.PostMessageW(H(wnd), 0x10, 0, 0)
            if k.WaitForSingleObject(proc.process, 6000) != 0:
                k.TerminateProcess(proc.process, 99)
                k.WaitForSingleObject(proc.process, 3000)
                k.CloseHandle(proc.process)
                raise RuntimeError("Controlled exit timed out")
        k.CloseHandle(proc.process)


def relaunch(executable, desktop, cwd, params):
    """A second instance hands off an operation and exits without its own panel."""
    info = Startup()
    info.cb = c.sizeof(info)
    info.desktop = desktop
    proc = Process()
    cmd = c.create_unicode_buffer(subprocess.list2cmdline([str(executable), *params]))
    if not k.CreateProcessW(str(executable), cmd, None, None, False, 0, None, str(cwd), c.byref(info), c.byref(proc)):
        raise c.WinError(c.get_last_error())
    k.CloseHandle(proc.thread)
    try:
        if k.WaitForSingleObject(proc.process, 6000) != 0:
            k.TerminateProcess(proc.process, 99)
            raise RuntimeError("Instance handoff timed out")
        code = w.DWORD()
        assert k.GetExitCodeProcess(H(proc.process), c.byref(code))
        assert code.value == 0, code.value
    finally:
        k.CloseHandle(proc.process)
