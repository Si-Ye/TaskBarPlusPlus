"""Windows PnP power observations for the display class, without opening an adapter.
D3 is a reported power state, not a measurement of rail power or proof of D3cold.
This test makes no NVAPI, NVML, DXGI, WMI or GPU performance counter request.
"""
from ctypes import wintypes as w
import ctypes as c
import argparse
import csv
from pathlib import Path
import time
import uuid
import winreg

import psutil

k = c.WinDLL("kernel32", use_last_error=True)
u = c.WinDLL("user32", use_last_error=True)
shell = c.WinDLL("shell32")
setup = c.WinDLL("setupapi", use_last_error=True)
dpi = c.WinDLL("shcore")
u.SetThreadDpiAwarenessContext(w.HANDLE(-4))
GUID = c.c_byte * 16
DISPLAY = GUID.from_buffer_copy(uuid.UUID("4d36e968-e325-11ce-bfc1-08002be10318").bytes_le)
H = w.HANDLE


class Device(c.Structure):
    _fields_ = [("size", w.DWORD), ("guid", GUID), ("node", w.DWORD), ("reserved", c.c_size_t)]


class Battery(c.Structure):
    _fields_ = [("ac",w.BYTE),("flags",w.BYTE),("value",w.BYTE),("saving",w.BYTE),
                ("remaining",w.DWORD),("capacity",w.DWORD)]


class Appbar(c.Structure):
    _fields_ = [("cb",w.DWORD),("window",H),("message",w.UINT),("edge",w.UINT),("rect",w.RECT),("param",c.c_ssize_t)]


setup.SetupDiGetClassDevsW.argtypes = [c.POINTER(GUID),w.LPCWSTR,H,w.DWORD]
setup.SetupDiGetClassDevsW.restype = H
setup.SetupDiDestroyDeviceInfoList.argtypes = [H]
setup.SetupDiEnumDeviceInfo.argtypes = [H,w.DWORD,c.POINTER(Device)]
setup.SetupDiGetDeviceRegistryPropertyW.argtypes = [H,c.POINTER(Device),w.DWORD,c.c_void_p,c.c_void_p,w.DWORD,c.POINTER(w.DWORD)]
shell.SHAppBarMessage.argtypes = [w.DWORD, c.POINTER(Appbar)]
shell.SHAppBarMessage.restype = c.c_size_t


def appbar():
    data=Appbar()
    data.cb=c.sizeof(data)
    return shell.SHAppBarMessage(4,c.byref(data))


def display_info():
    monitors=[]
    @c.WINFUNCTYPE(w.BOOL,H,H,c.POINTER(w.RECT),c.c_ssize_t)
    def collect(mon,dc,bounds,unused):
        x,y=w.UINT(),w.UINT()
        ok=dpi.GetDpiForMonitor(H(mon),0,c.byref(x),c.byref(y))==0
        r=bounds.contents
        monitors.append((r.right-r.left,r.bottom-r.top,x.value if ok else None))
        return True
    assert u.EnumDisplayMonitors(None,None,collect,0)
    return monitors


def active_display_routes():
    """Match only active desktop paths, return vendor names, never record device IDs."""
    class Luid(c.Structure):
        _fields_=[("low",w.DWORD),("high",w.LONG)]
    class Source(c.Structure):
        _fields_=[("adapter",Luid),("id",w.DWORD),("mode",w.DWORD),("flags",w.DWORD)]
    class Target(c.Structure):
        _fields_=[("adapter",Luid),("id",w.DWORD),("mode",w.DWORD),("technology",w.DWORD),
                  ("rotation",w.DWORD),("scale",w.DWORD),("freq",w.DWORD*2),("scan",w.DWORD),
                  ("available",w.BOOL),("flags",w.DWORD)]
    class Route(c.Structure):
        _fields_=[("source",Source),("target",Target),("flags",w.DWORD)]
    class Adapter(c.Structure):
        _fields_=[("type",w.DWORD),("size",w.DWORD),("adapter",Luid),("id",w.DWORD),
                  ("name",w.WCHAR*128)]
    def vendor(device):
        info=Adapter(4,c.sizeof(Adapter),device.adapter,device.id)
        code=u.DisplayConfigGetDeviceInfo(c.byref(info))
        if code: return f"unknown({code})"
        for text,category in (("VEN_10DE","NVIDIA"),("VEN_8086","Intel"),("VEN_1002","AMD")):
            if text in info.name.upper():return category
        return "other"
    for _ in range(3):
        paths,modes=w.UINT(),w.UINT()
        rc=u.GetDisplayConfigBufferSizes(2,c.byref(paths),c.byref(modes))
        if rc: return f"unavailable({rc})"
        routes=(Route*paths.value)()
        storage=(c.c_uint64*(16*modes.value))()
        rc=u.QueryDisplayConfig(2,c.byref(paths),routes,c.byref(modes),storage,None)
        if rc==122: continue
        if rc: return f"unavailable({rc})"
        return [(vendor(r.source),vendor(r.target)) for r in routes[:paths.value]]
    return "topology changing"


def desktop_settings():
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER,r"Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced") as key:
        result={}
        for name in ("TaskbarAl","TaskbarDa","MMTaskbarEnabled"):
            try: result[name]=int(winreg.QueryValueEx(key,name)[0])
            except FileNotFoundError: result[name]="default"
    return result


def known_apps():
    roles = {"translucenttb.exe":"TranslucentTB","wallpaper32.exe":"Wallpaper Engine",
             "wallpaper64.exe":"Wallpaper Engine","hwinfo64.exe":"HWiNFO"}
    return sorted({roles[name] for p in psutil.process_iter(["name"]) if (name:=(p.info["name"] or "").lower()) in roles})


def power():
    status=Battery()
    assert k.GetSystemPowerStatus(c.byref(status))
    return {1:"AC",0:"battery"}.get(status.ac,"unknown")


class AdapterStatus:
    def __enter__(self):
        self.handle=setup.SetupDiGetClassDevsW(c.byref(DISPLAY),None,None,2)
        if self.handle in (None,H(-1).value):
            raise c.WinError(c.get_last_error())
        self.nodes={}
        index=0
        while True:
            dev=Device()
            dev.size=c.sizeof(dev)
            if not setup.SetupDiEnumDeviceInfo(self.handle,index,c.byref(dev)):
                if c.get_last_error()!=259: raise c.WinError(c.get_last_error())
                break
            index+=1
            desc=c.create_unicode_buffer(1024)
            actual=w.DWORD()
            if not setup.SetupDiGetDeviceRegistryPropertyW(self.handle,c.byref(dev),0,None,desc,c.sizeof(desc),c.byref(actual)):
                continue
            typ="NVIDIA" if "nvidia" in desc.value.lower() else ("Intel" if "intel" in desc.value.lower() else "other")
            self.nodes[typ+"-"+str(index)]=dev
        return self

    def __exit__(self,*unused):
        setup.SetupDiDestroyDeviceInfoList(self.handle)

    def sample(self):
        result={}
        for label,dev in self.nodes.items():
            data=(w.DWORD*256)()
            used=w.DWORD()
            ok=setup.SetupDiGetDeviceRegistryPropertyW(self.handle,c.byref(dev),0x1e,None,data,c.sizeof(data),c.byref(used))
            if ok and used.value>=8 and 8<=data[0]<=used.value and 1<=data[1]<=4:
                result[label]="D"+str(data[1]-1)
            else:
                result[label]="unavailable"
        return result


def group(runtime):
    names = {"trafficmonitor.exe":"host","trafficmonitorsensors.exe":"helper","promptlibrary.exe":"panel"}
    counts={name:0 for name in names.values()}
    for p in psutil.process_iter(["name"]):
        name=(p.info["name"] or "").lower()
        if name in names:
            try:
                if Path(p.exe()).parent==runtime:
                    counts[names[name]]+=1
            except (psutil.NoSuchProcess,psutil.AccessDenied):
                pass
    return counts


def record(args):
    print("display w/h/dpi",display_info(),"appbar",appbar(),"preferences",desktop_settings(),"companions",known_apps(),flush=True)
    print("Active source/target adapter vendors",active_display_routes(),flush=True)
    with AdapterStatus() as adapters:
        previous=None
        begin=time.monotonic()
        writer=None
        f=args.output.open("x",newline="",encoding="utf8") if args.output else None
        try:
            for tick in range(args.samples):
                if tick:time.sleep(args.interval)
                row=dict(seconds=round(time.monotonic()-begin,3),power=power(),**adapters.sample(),**group(args.runtime.resolve(strict=True)))
                if f:
                    if not writer:
                        writer=csv.DictWriter(f,fieldnames=row)
                        writer.writeheader()
                    writer.writerow(row)
                    f.flush()
                current=tuple(row.items())[1:]
                if previous!=current or tick+1==args.samples:
                    print(row,flush=True)
                previous=current
        finally:
            if f:f.close()


if __name__=="__main__":
    parser=argparse.ArgumentParser()
    parser.add_argument("--runtime",type=Path,required=True)
    parser.add_argument("--output",type=Path)
    parser.add_argument("--samples",type=int,default=1)
    parser.add_argument("--interval",type=float,default=5)
    record(parser.parse_args())
