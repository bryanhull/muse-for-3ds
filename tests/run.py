"""Build offline checks against a local Muse for 3DS checkout; no network or account needed."""
from pathlib import Path
import argparse, os, shutil, subprocess, sys, tempfile

HERE = Path(__file__).resolve().parent
BASELINE = "d8157fc3c79afcb3194a4b67ede80aa9f0a8950b"

def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("repository", type=Path)
    ap.add_argument("--zig", help="Path to Zig. Default uses python -m ziglang.")
    ap.add_argument("--only", choices=["link", "framing", "render", "ptt", "speech"])
    args = ap.parse_args()
    root = args.repository.resolve()
    if not (root/"source/muse_link.cpp").is_file():
        ap.error("Point to the root of the Muse for 3DS repository")
    print("Review baseline", BASELINE, flush=True)
    if shutil.which("git") and (root/".git").exists():
        print("Checkout", subprocess.check_output(["git","-C",str(root),"rev-parse","HEAD"],text=True).strip(), flush=True)
    zig = [str(Path(args.zig).resolve())] if args.zig else [sys.executable, "-m", "ziglang"]
    include = ["-I"+str(root/name) for name in (".","include","tools/ui_preview/stub_include","third_party/cjson",
        "third_party/qrcode/src","third_party/mbedtls/include","third_party/noise_core/include")]
    failed = []
    with tempfile.TemporaryDirectory(prefix="muse-check-") as temp:
        d = Path(temp)
        def build(lang, *argv):
            subprocess.run([*zig,lang,*map(str,argv)],cwd=d,check=True)
        for group in ["link","framing","render","ptt","speech"]:
            if args.only and group != args.only:
                continue
            exe = d/(group+".exe" if os.name=="nt" else group)
            print("\n==",group,"==",flush=True)
            if group=="link":
                build("cc","-std=gnu11","-O1","-c",root/"third_party/cjson/cJSON.c","-o","cjson.o")
                build("c++","-std=c++17","-O1","-fno-rtti","-fno-exceptions",*include,HERE/"link.cpp",
                      root/"third_party/noise_core/src/Status.cpp",root/"source/device.cpp",
                      '-DMUSE_DEVICE_FILE="device.json"', "cjson.o","-o",exe)
            else:
                extras = [root/"third_party/mbedtls/library"/(x+".c") for x in ("base64","constant_time","sha1","platform_util")] if group=="framing" else []
                if group in ("render","ptt"): extras.append(root/"third_party/qrcode/src/qrcode.c")
                build("cc","-std=gnu11","-O2",*include,HERE/(group+".c"),*extras,"-lm","-o",exe)
            for mode in ([[],["failure"],["normal"],["logout"],["fallback"],["setup"],["touch"]] if group=="ptt" else [[]]):
                test = subprocess.run([str(exe),*mode],cwd=d)
                if test.returncode:
                    failed.append(" ".join([group,*mode]))
    print("\nGroups with unmet expectations",failed,flush=True)
    return 1 if failed else 0

if __name__ == "__main__":
    sys.exit(main())
