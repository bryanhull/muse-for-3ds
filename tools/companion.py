#!/usr/bin/env python3
"""Transfer a new Muse gadget pairing or a manually supplied session to your own 3DS."""
import argparse
import contextlib
import getpass
import http.client
import ipaddress
import json
import os
from pathlib import Path
import re
import secrets
import sys
import tempfile
import time
import warnings

from cryptography.hazmat.primitives.ciphers.aead import AESGCM

PRIVATE = tuple(ipaddress.ip_network(n) for n in ("10.0.0.0/8","172.16.0.0/12","192.168.0.0/16"))


def hidden(prompt):
    # Refuse getpass's echoing fallback when no interactive terminal exists.
    with warnings.catch_warnings():
        warnings.simplefilter("error", getpass.GetPassWarning)
        return getpass.getpass(prompt).strip()


def parse_target(value, mode):
    parts = value.strip().split(":")
    if len(parts) != 4 or parts[:2] != ["M3", mode]:
        raise ValueError("Choose the same setup method on the console and helper.")
    ip = ipaddress.IPv4Address(parts[2])
    if not any(ip in network for network in PRIVATE):
        raise ValueError("Use a private IPv4 network.")
    if not re.fullmatch("[a-fA-F0-9]{32}", parts[3]):
        raise ValueError("Check both lines of the one-time key.")
    return str(ip), bytes.fromhex(parts[3])


def scan():
    import cv2
    camera = cv2.VideoCapture(0)
    try:
        detector = cv2.QRCodeDetector()
        deadline = time.monotonic() + 45
        print("Hold the console QR in front of the camera for up to 45 seconds.")
        while camera.isOpened() and time.monotonic() < deadline:
            ok, frame = camera.read()
            if ok:
                value, _, _ = detector.detectAndDecode(frame)
                if value:
                    return value
    finally:
        camera.release()
    raise ValueError("No code read. Retry without --camera for manual entry.")


def target(mode, camera):
    if camera:
        return parse_target(scan(),mode)
    value = hidden("Scan/paste QR text or type the console IP (hidden): ")
    if ":" not in value:
        key = hidden("Enter both key lines (32 characters, hidden): ").replace(" ","")
        value = f"M3:{mode}:{value}:{key}"
    return parse_target(value, mode)


@contextlib.contextmanager
def isolated_state():
    # Use a brand new identity. Never read or disturb a Linux gadget's state.
    with tempfile.TemporaryDirectory(prefix="muse3ds-") as folder:
        saved = os.environ.copy()
        try:
            os.environ["MUSEGADGET_STATE_DIR"] = folder
            os.environ.pop("MUSEGADGET_CUSTOM_SERVER_HOSTS", None)
            os.environ.pop("MUSEGADGET_SDK_TOKEN", None)
            yield Path(folder)
        finally:
            for name in ("MUSEGADGET_STATE_DIR","MUSEGADGET_CUSTOM_SERVER_HOSTS","MUSEGADGET_SDK_TOKEN"):
                if name in saved:
                    os.environ[name] = saved[name]
                else:
                    os.environ.pop(name, None)


def new_pairing():
    if sys.platform != "linux":
        raise ValueError("Pair needs Linux with BlueZ peripheral support. LAN works cross-platform.")
    with isolated_state() as directory:
        from musegadget import pair, config
        if config.state_dir().resolve() != directory.resolve():
            raise RuntimeError("SDK state isolation unavailable")
        sdk = hidden("Your personal Muse Gadget SDK token (hidden): ")
        if not re.fullmatch(r"mgst_[A-Za-z0-9_-]{42}[AEIMQUYcgkosw048]",sdk):
            raise ValueError("Check the personal token at gadgets.muse.ai/settings/sdk-tokens.")
        # The SDK reads this file during pairing. The directory is mode 0700.
        file = directory / "sdk_token"
        with os.fdopen(os.open(file,os.O_CREAT|os.O_EXCL|os.O_WRONLY,0o600),"w") as out:
            out.write(sdk)
        def opened(window):
            if not window.has_sdk_token:
                raise RuntimeError("SDK token unavailable")
            print(f"In Muse > Settings > Devices, add {window.ble_name}.")
            print("Approve only this name. Keep the helper running until you see a code.")
        result = pair.pair(on_open=opened)
        if result.outcome != pair.PairOutcome.PAIRED:
            raise ValueError("Pairing did not finish. Check Bluetooth and the Muse app.")
        record = json.loads((directory/"pairing.json").read_text(encoding="utf-8"))
        if record.get("token_type") != "device" or record.get("sdk_token_hint") != sdk[:12]:
            raise RuntimeError("Unexpected pairing format")
        data = {k: record[k] for k in ("node_id","access_token","refresh_token")}
        data["preferred_vm_id"] = record.get("preferred_vm_id","")
        data["sdk_token"] = sdk
        return data


def seal(key, mode, data):
    code = f"{secrets.randbelow(1000000):06d}"
    raw = json.dumps(dict(data,code=code),separators=(",",":")).encode("ascii")
    if len(raw)>6144 or any(c in raw[1:-1] for c in b'[]{}\\'):
        raise ValueError("Unsupported credential format.")
    nonce = secrets.token_bytes(12)
    blob = AESGCM(key).encrypt(nonce,raw,("M3:"+mode).encode("ascii"))
    return code, "packet="+(nonce+blob).hex()


def transfer(ip, key, mode, data):
    code, body = seal(key,mode,data)
    # Direct connection only. No system proxy, DNS or HTTP redirects.
    conn = http.client.HTTPConnection(ip,8080,timeout=8)
    try:
        conn.request("POST","/setup",body,{"Content-Type":"application/x-www-form-urlencoded"})
        if conn.getresponse().status != 204:
            raise ValueError("Transfer refused. Check the console and try a new code.")
    finally:
        conn.close()
    print(f"Confirm {code} on the 3DS only if it matches. B cancels.")
    print("The 3DS will show whether Muse accepts the sign-in.")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("method",choices=("pair","lan"))
    ap.add_argument("--camera",action="store_true",help="scan with OpenCV instead of typing")
    args = ap.parse_args()
    mode = "P" if args.method=="pair" else "L"
    data = new_pairing() if mode=="P" else None
    print("Now select", "Pair with Muse" if mode=="P" else "Connect over LAN", "on your 3DS.")
    while True:
        try:
            ip, key = target(mode,args.camera)
            if input(f"Send to your 3DS at {ip}? [y/N] ").strip().lower() != "y":
                return 1
            if data is None:
                session = hidden("Your own raw hatch_sess value (hidden): ")
                if not re.fullmatch(r"[A-Za-z0-9_.~%=+/-]{16,2047}",session):
                    raise ValueError("Check your raw session value.")
                data = {"session":session}
            transfer(ip,key,mode,data)
            break
        except (OSError,http.client.HTTPException,ValueError):
            print("No confirmation. Check Wi-Fi, method and key. Cancel any pending request on the console.")
            if input("Retry this transfer with a fresh QR? [y/N] ").lower() != "y":
                return 1
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (KeyboardInterrupt,EOFError):
        sys.exit("Cancelled.")
    except ImportError:
        sys.exit("Missing dependency. Check the helper installation steps in the README.")
    except Exception:
        # No tracebacks or exception text containing credentials.
        sys.exit("Setup failed. Check your terminal, personal SDK token, Bluetooth and system permissions.")
