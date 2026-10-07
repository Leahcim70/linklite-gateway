"""Check the firmware's packet builder byte-for-byte against linklite-mac/mesh.py.

    ../linklite-mac/.venv/bin/python test/host/run_test.py

Builds src/mesh_packet.cpp for this computer (needs `brew install mbedtls@3`),
then compares its network PDUs with the ones mesh.py produces for random keys,
sequence numbers, addresses and Tuya DP payloads.
"""
import os
import random
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT.parent / "linklite-mac"))
import mesh  # noqa: E402

BIN = ROOT / ".pio" / "host_packet_cli"


def build():
    prefix = subprocess.run(["brew", "--prefix", "mbedtls@3"], capture_output=True, text=True, check=True).stdout.strip()
    BIN.parent.mkdir(exist_ok=True)
    subprocess.run(["c++", "-std=c++17", "-O1", f"-I{prefix}/include", f"-L{prefix}/lib",
                    str(ROOT / "test/host/packet_cli.cpp"), str(ROOT / "src/mesh_packet.cpp"),
                    "-lmbedcrypto", "-o", str(BIN)], check=True)


def python_pdu(net_key, app_key, iv, seq, src, dst, ttl, payload):
    """What linklite-mac/mesh.py sends for the same message (see MeshNetwork.send_access)."""
    net = mesh.MeshNetwork({"net_key": net_key.hex(), "app_key": app_key.hex(), "iv_index": iv,
                            "src": src, "seq": seq, "lights": []})
    upper = mesh.ccm_encrypt(app_key, net._app_nonce(False, seq, src, dst), payload, 4)
    return net._net_pdu(0, ttl, seq, dst, bytes([0x40 | net.aid]) + upper)


def main():
    build()
    rng = random.Random(1)
    cases = 0
    for _ in range(200):
        net_key, app_key = os.urandom(16), os.urandom(16)
        iv = rng.choice([0, 1, rng.randrange(1 << 32)])
        seq, src, dst = rng.randrange(1 << 24), rng.randrange(1, 0x8000), rng.randrange(1, 0x10000)
        payload = rng.choice([
            mesh.TUYA_VENDOR_DP_SET + bytes([1, 1, 1, rng.randrange(2)]),          # power
            mesh.TUYA_VENDOR_DP_SET + bytes([1, 3, 2, 0, 0, 0, rng.randrange(101)]),  # brightness
            os.urandom(rng.randrange(1, 12)),
        ])
        nid, enc_key, privacy_key = mesh.k2(net_key)
        args = [enc_key.hex(), privacy_key.hex(), app_key.hex(), f"{nid:x}", f"{mesh.k4(app_key):x}",
                f"{iv:x}", f"{seq:x}", f"{src:x}", f"{dst:x}", "7", payload.hex()]
        got = subprocess.run([str(BIN), *args], capture_output=True, text=True, check=True).stdout.strip()
        want = python_pdu(net_key, app_key, iv, seq, src, dst, 7, payload).hex()
        if got != want:
            print(f"MISMATCH\n  args {args}\n  firmware {got}\n  mesh.py  {want}")
            sys.exit(1)
        cases += 1
    print(f"OK: firmware packets match mesh.py in all {cases} cases")


if __name__ == "__main__":
    main()
