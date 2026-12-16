"""Generate synthetic interop vectors for transfer.c on stdout."""
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch
import json
import os
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/"tools"))
import companion as helper

key = bytes.fromhex("00112233445566778899AABBCCDDEEFF")
qr = "M3:L:192.168.1.42:"+key.hex()
assert helper.parse_target(qr,"L")==("192.168.1.42",key)
for invalid in (qr.replace(":L:",":P:"),qr[:-1],qr.replace("192.168.1.42","example.com"),
                qr.replace("192.168.1.42","203.0.113.5")):
    try:
        helper.parse_target(invalid,"L")
        raise AssertionError("invalid target accepted")
    except ValueError:
        pass

# The mock cannot access Bluetooth. Only this ephemeral test state is touched.
sdk="mgst_"+"A"*43
locations=[]
def directory():
    return Path(os.environ["MUSEGADGET_STATE_DIR"])

def simulated_pair(on_open):
    folder=directory()
    locations.append(folder)
    assert (folder/"sdk_token").read_text()==sdk
    (folder/"pairing.json").write_text(json.dumps(dict(
        token_type="device",sdk_token_hint=sdk[:12],node_id="gadget-123456",
        access_token="test-access",refresh_token="test-refresh",username="excluded")))
    return SimpleNamespace(outcome="ok")

fake=SimpleNamespace(config=SimpleNamespace(state_dir=directory),
    pair=SimpleNamespace(pair=simulated_pair,PairOutcome=SimpleNamespace(PAIRED="ok")))
with patch.dict(sys.modules,{"musegadget":fake}), patch.object(sys,"platform","linux"), \
     patch.object(helper,"hidden",return_value=sdk):
    record=helper.new_pairing()
assert not locations[0].exists() and "username" not in record
print("PASS helper isolates new pairing, discards extra fields and removes temporary state",file=sys.stderr)
print("P",*helper.seal(key,"P",record))
print("L",*helper.seal(key,"L",{"session":"ABCDEFGHIJKLMNOP"}))
page=(Path(helper.__file__).with_suffix(".html")).read_text(encoding="utf8")
functions=page.split("<script>")[1].split("const el=")[0]
js=functions+r"""
for (const bad of ["M3:L:8.8.8.8:", "M3:P:192.168.1.42:", "M3:L:127.0.0.1:"]) {
    let refused=false;
    try { destination(bad+"00112233445566778899AABBCCDDEEFF"); } catch { refused=true; }
    if (!refused) throw Error("invalid destination");
}
encrypt("M3:L:192.168.1.42:00112233445566778899AABBCCDDEEFF","ABCDEFGHIJKLMNOP")
    .then(x=>console.log("L",x.code,"packet="+x.packet));
"""
print(subprocess.check_output(["node","-e",js],text=True).strip())
