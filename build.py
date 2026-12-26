#!/usr/bin/env python3
import os, plistlib, shutil, subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parent
DEV = Path(os.environ.get("KEXT_DEV_DIR", ROOT.parent))
SRC = ROOT / "AMDMicrophone"
SDK = DEV / "MacKernelSDK"
BUILD = ROOT / "Build"
OBJ = BUILD / "obj"
KEXT = BUILD / "AMDMicrophone.kext"

for d in (OBJ, KEXT / "Contents/MacOS"):
    d.mkdir(parents=True, exist_ok=True)

kmod_c = BUILD / "kmod_info.c"
kmod_c.write_text("""#include <mach/mach_types.h>
extern kern_return_t _start(kmod_info_t *ki, void *data);
extern kern_return_t _stop(kmod_info_t *ki, void *data);
__attribute__((visibility("default")))
KMOD_EXPLICIT_DECL(com.qhuyduong.AMDMicrophone, "1.0.1", _start, _stop)
__private_extern__ kmod_start_func_t *_realmain = 0;
__private_extern__ kmod_stop_func_t *_antimain = 0;
__private_extern__ int _kext_apple_cc = __APPLE_CC__;
""")

base_flags = [
    "-arch", "x86_64", "-mmacosx-version-min=10.15", "-mkernel", "-Os",
    "-fvisibility=hidden", "-fno-builtin", "-fno-stack-protector",
    "-fno-asynchronous-unwind-tables", "-mno-red-zone", "-nostdinc",
    "-Wno-deprecated-declarations", "-DKERNEL=1", "-DKERNEL_PRIVATE=1",
    "-I", str(SRC), "-I", str(SDK / "Headers"),
]

subprocess.run(["clang", "-std=gnu11", *base_flags, "-mno-sse", "-mno-sse2", "-mno-mmx",
                "-c", str(kmod_c), "-o", str(OBJ / "kmod_info.o")], check=True)
subprocess.run(["clang++", "-std=c++17", "-fno-exceptions", "-fno-rtti", *base_flags,
                "-mno-sse", "-mno-sse2", "-mno-mmx",
                "-c", str(SRC / "AMDMicrophoneDevice.cpp"), "-o", str(OBJ / "AMDMicrophoneDevice.o")], check=True)
subprocess.run(["clang++", "-std=c++17", "-fno-exceptions", "-fno-rtti", *base_flags,
                "-msse", "-msse2", "-mno-avx",
                "-c", str(SRC / "AMDMicrophoneEngine.cpp"), "-o", str(OBJ / "AMDMicrophoneEngine.o")], check=True)

bin_out = KEXT / "Contents/MacOS/AMDMicrophone"
subprocess.run([
    "clang++", "-arch", "x86_64", "-mmacosx-version-min=10.15",
    "-Xlinker", "-kext", "-nostdlib",
    "-L", str(SDK / "Library/universal"),
    "-Wl,-no_fixup_chains", "-Wl,-undefined,dynamic_lookup",
    str(OBJ / "kmod_info.o"), str(OBJ / "AMDMicrophoneDevice.o"), str(OBJ / "AMDMicrophoneEngine.o"),
    "-lkmodc++", "-lkmod", "-o", str(bin_out),
], check=True)

shutil.copy2(ROOT / "Prebuilt/AMDMicrophone.kext/Contents/Info.plist", KEXT / "Contents/Info.plist")
print("SUCCESS: Built", bin_out, f"({bin_out.stat().st_size} bytes)")
