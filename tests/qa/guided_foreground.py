"""Optional user-initiated foreground verification.
A nonactivating, time-limited test window. Nothing runs until its owner clicks
Start. No injected keystrokes, input capture, or access to a personal library.
"""
import argparse
import ctypes as c
from ctypes import wintypes as w
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import threading
import time

from native_windows import H,k,u,g,send,native_process,click,private_desktop,snapshot
from native_taskbar_events import PROC,WndClass
from live_taskbar_modes import controller,monitor,hidden_test,fullscreen_test,appbar
from live_soak import owner

k.GetModuleHandleW.restype=H
u.GetForegroundWindow.restype=H
u.GetDlgItem.restype=H
u.GetDlgItem.argtypes=[H,c.c_int]
u.SetFocus.restype=H
u.SetFocus.argtypes=[H]
u.GetFocus.restype=H
u.SetWindowTextW.argtypes=[H,w.LPCWSTR]
u.SetWindowPos.argtypes=[H,H,c.c_int,c.c_int,c.c_int,c.c_int,w.UINT]
u.UnregisterClassW.argtypes=[w.LPCWSTR,H]
u.GetClipboardSequenceNumber.restype=w.DWORD
g.CreateFontW.restype=H


def get_control_value(hwnd):
    # The caller is restricted to the fixture or a child launched with --db.
    text=c.create_unicode_buffer(512)
    send(H(hwnd),0xD,len(text),c.addressof(text))
    return text.value


def verify(ok, description):
    if not ok:raise RuntimeError(description)
    print("PASS",description,flush=True)


def test_panel(exe, folder, window, edit, tell, cancelled):
    test_db=folder/"portable.sqlite3"
    source=folder/"sample.json"
    sample="临时测试 A+B ✓"
    source.write_text(json.dumps({"format":"tbpp-prompt-library","version":1,
                      "prompts":[{"title":"本机临时测试","content":sample}]}),encoding="utf-8")
    subprocess.run([exe,"--db",test_db,"--import",source],cwd=folder,check=True,
                   timeout=8,capture_output=True,creationflags=subprocess.CREATE_NO_WINDOW)
    original=u.GetClipboardSequenceNumber()

    def select():
        if cancelled.is_set() or u.GetForegroundWindow()!=window:
            raise RuntimeError("test window no longer owns foreground")
        send(window,0x8021)
        verify(get_control_value(edit)=="Before SELECTED after","synthetic selection source")
        return ["--target",str(window),str(os.getpid())]

    tell("正在检查选区读取。请勿切换窗口。")
    route=select()
    with native_process(exe,"Default",folder,["--db",str(folder/"selection.db"),"--quick-capture",*route],
                        "TBPPPromptLibraryWnd",111) as (panel,p):
        verify(owner(panel)==p.pid,"capturing instance is the controlled child")
        verify(get_control_value(u.GetDlgItem(panel,111))=="SELECTED","capture returns selection only")
        if cancelled.is_set():raise RuntimeError("interrupted")
    time.sleep(.35)
    if u.GetForegroundWindow()!=window:raise RuntimeError("no foreground after closing capture")
    tell("正在检查返回原输入框并替换选区。")
    route=select()
    with native_process(exe,"Default",folder,["--db",str(test_db),*route],
                        "TBPPPromptLibraryWnd",111) as (panel,p):
        verify(owner(panel)==p.pid,"pasting instance is the controlled child")
        verify(u.GetForegroundWindow()==panel and not cancelled.is_set(),"panel owns foreground")
        click(panel,134)
        verify(k.WaitForSingleObject(p.process,2500)==0,"panel exits after paste")
        verify(u.GetForegroundWindow()==window,"original foreground restored")
        verify(get_control_value(edit)=="Before "+sample+" after","exact Edit replacement")
    verify(original!=0 and original==u.GetClipboardSequenceNumber(),"clipboard sequence unchanged")


def run(runtime, folder, timeout, preview=None):
    if preview is None:
        host=controller(runtime)
    print("host",hashlib.sha256((runtime/"TrafficMonitor.exe").read_bytes()).hexdigest(),flush=True)
    print("panel",hashlib.sha256((runtime/"PromptLibrary.exe").read_bytes()).hexdigest(),flush=True)
    module=k.GetModuleHandleW(None)
    bounds=monitor()
    started=threading.Event()
    cancelled=threading.Event()
    done=threading.Event()
    failed=[]
    controls={}
    active=False
    @PROC
    def procedure(hwnd,msg,wp,lp):
        if msg==0x111 and wp&0xffff==100 and not started.is_set():
            if u.GetForegroundWindow()==hwnd:started.set()
            return 0
        if msg==0x8021:
            if u.GetForegroundWindow()!=hwnd or cancelled.is_set():return 0
            u.SetFocus(controls[103])
            u.SendMessageW(H(controls[103]),0xB1,7,15)
            return 1
        if msg==7 and started.is_set() and 103 in controls:
            u.SetFocus(controls[103])
        if msg==0x10 or (msg==0x100 and wp==27) or (msg==0x111 and wp&0xffff==101):
            cancelled.set()
            return 0
        return u.DefWindowProcW(hwnd,msg,wp,lp)

    wc=WndClass(0,procedure,0,0,module,None,None,H(6),None,"TBPP.GestureVerification")
    if not u.RegisterClassW(c.byref(wc)):raise c.WinError(c.get_last_error())
    width,height=600,300
    x=(bounds.left+bounds.right-width)//2
    y=(bounds.top+bounds.bottom-height)//2
    window=u.CreateWindowExW(0x00000088,wc.name,"TaskBarPlusPlus · 本机交互检查",0x00c80000,
                             x,y,width,height,None,None,module,None)
    if not window:raise c.WinError(c.get_last_error())
    font=g.CreateFontW(-18,0,0,0,400,0,0,0,1,0,0,5,0,"Microsoft YaHei UI")
    def control(cls,identity,text,style,x,y,width,height):
        child=u.CreateWindowExW(0,cls,text,style|0x50000000,x,y,width,height,window,H(identity),module,None)
        if not child:raise c.WinError(c.get_last_error())
        controls[identity]=child
        send(child,0x30,font,1)
    control("STATIC",102,"单击开始后，将短暂全屏、收起再恢复任务栏，\n并在下方临时输入框验证选区粘贴。约需 12 秒。\n不读取个人提示词或剪贴板内容。",0,26,18,535,86)
    control("EDIT",103,"Before SELECTED after",0x00800004,26,110,530,45)
    control("BUTTON",100,"开始检查",0x10001,286,180,136,40)
    control("BUTTON",101,"关闭",0x10000,435,180,121,40)
    def tell(text):
        u.SetWindowTextW(controls[102],text)
    def worker():
        try:test_panel(runtime/"PromptLibrary.exe",folder,window,controls[103],tell,cancelled)
        except Exception as error:
            failed.append(type(error).__name__)
            print("NOT VERIFIED input transfer",type(error).__name__,flush=True)
        finally:done.set()

    u.ShowWindow(H(window),4)  # SW_SHOWNOACTIVATE
    begin=time.monotonic()
    msg=w.MSG()
    try:
        if preview is not None:
            snapshot(window,"instruction-window",preview)
            print("PASS private rendering only; no input or OS setting change")
            return 0
        print("Waiting for a human click. No synthetic input.",flush=True)
        while True:
            while u.PeekMessageW(c.byref(msg), None,0,0,1):
                u.TranslateMessage(c.byref(msg))
                u.DispatchMessageW(c.byref(msg))
            if cancelled.is_set() and not active:return 2
            if not active and time.monotonic()-begin>timeout:
                print("No click before timeout. No test actions.",flush=True)
                return 2
            if not active and started.is_set():
                active=True
                u.SetWindowPos(window,H(-2),0,0,0,0,0x13)
                u.EnableWindow(H(controls[100]),False)
                tell("正在检查全屏。Esc 可退出全屏。")
                try:
                    if u.GetForegroundWindow()!=window:raise RuntimeError("focus changed")
                    fullscreen_test(host)
                except Exception as error:
                    failed.append("fullscreen")
                    print("NOT VERIFIED fullscreen",type(error).__name__,flush=True)
                if cancelled.is_set() or u.GetForegroundWindow()!=window:
                    print("Stopped after losing test foreground",flush=True)
                    return 2
                tell("正在检查真实任务栏自动隐藏。")
                try:
                    if not appbar()&1:hidden_test(host)
                    else:raise RuntimeError("User has enabled auto-hide independently")
                except Exception as error:
                    failed.append("auto")
                    print("NOT VERIFIED auto-hide",type(error).__name__,flush=True)
                if cancelled.is_set():return 2
                threading.Thread(target=worker,daemon=True).start()
            if active and done.is_set():
                tell("检测结束，即将关闭。" if not failed else "检测结束，部分项目未能确认。即将关闭。")
                u.UpdateWindow(H(window))
                time.sleep(.85)
                print("Complete. Unverified groups",failed,flush=True)
                return 1 if failed else 0
            time.sleep(.02)
    finally:
        u.DestroyWindow(H(window))
        u.UnregisterClassW(wc.name,H(module))
        g.DeleteObject(H(font))


if __name__=="__main__":
    parser=argparse.ArgumentParser()
    parser.add_argument("runtime",type=Path)
    parser.add_argument("output",type=Path)
    parser.add_argument("--timeout",type=int,default=120)
    parser.add_argument("--preview",action="store_true",help="Render the instructions on an invisible desktop only")
    args=parser.parse_args()
    args.output.mkdir(parents=True,exist_ok=False)
    with tempfile.TemporaryDirectory(dir=args.output.resolve()) as tmp:
        if args.preview:
            with private_desktop():
                raise SystemExit(run(args.runtime.resolve(strict=True),Path(tmp),0,args.output))
        raise SystemExit(run(args.runtime.resolve(strict=True),Path(tmp),min(300,max(15,args.timeout))))
