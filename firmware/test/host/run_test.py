"""Check the firmware's mesh code byte-for-byte against mac-tools/mesh.py (the Python
implementation that is proven to work with the lights).

    ../.venv/bin/python test/host/run_test.py

Builds src/mesh_crypto.cpp, mesh_core.cpp and mesh_prov.cpp for this computer
(needs mbedTLS 3: macOS `brew install mbedtls@3`, Debian/Ubuntu `libmbedtls-dev`) into test/host/harness.cpp and compares:
  - key derivation (k2/k3/k4)
  - outgoing access messages: app key and device key, unsegmented and segmented
  - proxy allowlist configuration and Network ID / Node Identity advertisements
  - decoding messages built by mesh.py, including segmented ones
  - provisioning confirmation, encrypted provisioning data and device key
  - P-256 ECDH shared secret
"""
import os
import random
import shutil
import struct
import subprocess
import sys
from pathlib import Path

from cryptography.hazmat.primitives.asymmetric import ec

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT.parent / "mac-tools"))
import mesh  # noqa: E402

BIN = ROOT / ".pio" / "host_harness"
rng = random.Random(1)


def build():
    # macOS: Homebrew's mbedtls@3; elsewhere: the system's mbedTLS 3 (e.g. Debian/Ubuntu: libmbedtls-dev)
    brew = subprocess.run(["brew", "--prefix", "mbedtls@3"], capture_output=True, text=True) if shutil.which("brew") else None
    prefix = brew.stdout.strip() if brew is not None and brew.returncode == 0 else "/usr"
    BIN.parent.mkdir(exist_ok=True)
    sources = [ROOT / "test/host/harness.cpp"] + [ROOT / "src" / f for f in ("mesh_crypto.cpp", "mesh_core.cpp", "mesh_prov.cpp")]
    subprocess.run(["c++", "-std=c++17", "-O1", "-Wall", f"-I{prefix}/include", f"-L{prefix}/lib",
                    *map(str, sources), "-lmbedcrypto", "-o", str(BIN)], check=True)


class Harness:
    def __init__(self):
        self.p = subprocess.Popen([str(BIN)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)

    def __call__(self, *args):
        self.p.stdin.write(" ".join(args) + "\n")
        self.p.stdin.flush()
        return self.p.stdout.readline().strip()


def py_net(net_key, app_key, iv, src, seq=0):
    return mesh.MeshNetwork({"net_key": net_key.hex(), "app_key": app_key.hex(), "iv_index": iv,
                             "src": src, "seq": seq, "lights": []})


def py_access_pdus(net, seq, dst, payload, dev_key, ttl):
    """Network PDUs mesh.py's send_access would produce (without sending)."""
    key = dev_key or net.app_key
    upper = mesh.ccm_encrypt(key, net._app_nonce(dev_key is not None, seq, net.src, dst), payload, 4)
    akf_aid = 0 if dev_key is not None else (0x40 | net.aid)
    if len(upper) <= 15:
        return [net._net_pdu(0, ttl, seq, dst, bytes([akf_aid]) + upper)]
    segs = [upper[i:i + 12] for i in range(0, len(upper), 12)]
    seg_n = len(segs) - 1
    return [net._net_pdu(0, ttl, seq + i, dst, bytes([0x80 | akf_aid])
                         + (((seq & 0x1FFF) << 10) | (i << 5) | seg_n).to_bytes(3, "big") + s)
            for i, s in enumerate(segs)]


def check(name, got, want, ctx=""):
    if got != want:
        print(f"MISMATCH in {name} {ctx}\n  firmware {got}\n  python   {want}")
        sys.exit(1)


def main():
    build()
    h = Harness()
    counts = {}

    for _ in range(100):
        net_key, app_key = os.urandom(16), os.urandom(16)
        iv = rng.choice([0, 1, rng.randrange(1 << 32)])
        src = rng.randrange(1, 0x8000)
        net = py_net(net_key, app_key, iv, src)
        nid, enc, priv = mesh.k2(net_key)
        check("keys", h("keys", net_key.hex(), app_key.hex(), f"{iv:x}"),
              f"{nid:02x} {mesh.k4(app_key):02x} {enc.hex()} {priv.hex()} {mesh.k3(net_key).hex()}")
        counts["keys"] = counts.get("keys", 0) + 1

        network_ad = b"\x00" + mesh.k3(net_key)
        check("network advertisement", h("advert", network_ad.hex()), "1")
        identity_key = mesh.k1(net_key, mesh.s1(b"nkik"), b"id128\x01")
        random_id = os.urandom(8)
        node = rng.randrange(1, 0x7FFF)
        node_hash = mesh.aes_ecb(identity_key, bytes(6) + random_id + node.to_bytes(2, "big"))[8:]
        node_ad = b"\x01" + node_hash + random_id
        check("node identity", h("advert", node_ad.hex(), f"{node:x}"), "1")
        check("unknown node", h("advert", node_ad.hex(), f"{node+1:x}"), "0")
        check("empty node list", h("advert", node_ad.hex()), "0")
        bad_hash = node_ad[:1] + bytes([node_ad[1] ^ 1]) + node_ad[2:]
        check("bad identity hash", h("advert", bad_hash.hex(), f"{node:x}"), "0")
        for ad in (network_ad, node_ad):
            for length in range(len(ad)):
                check("truncated advertisement", h("advert", ad[:length].hex() or "-", f"{node:x}"), "0")
        counts["advert"] = counts.get("advert", 0) + 1

        for _ in range(5):
            dst = rng.randrange(1, 0x10000)
            seq = rng.randrange(1 << 24 - 1)
            dev_key = os.urandom(16) if rng.random() < 0.4 else None
            payload = bytearray(os.urandom(rng.choice([2, 7, 11, 12, 20, 30])))
            payload[0] &= rng.choice([0x7F, 0xBF] if len(payload) == 2 else [0x7F, 0xBF, 0xFF])  # valid opcode length
            payload = bytes(payload)
            ttl = rng.choice([0, 3, 7])
            want = " ".join(p.hex() for p in py_access_pdus(net, seq, dst, payload, dev_key, ttl))
            got = h("build", f"{src:x}", f"{dst:x}", dev_key.hex() if dev_key else "-", f"{ttl:x}", f"{seq:x}", payload.hex())
            check("build", got, want, f"len={len(payload)} devkey={bool(dev_key)}")
            counts["build"] = counts.get("build", 0) + 1

            # Decode: a message mesh.py would send from a light (src) to us, possibly segmented
            light = py_net(net_key, app_key, iv, rng.randrange(1, 0x8000))
            pdus = py_access_pdus(light, rng.randrange(1 << 23), src, payload, dev_key, 7)
            out = None
            for pdu in pdus:
                out = h("recv", pdu.hex(), dev_key.hex() if dev_key else "-")
            opcode, params = mesh.opcode_split(payload)
            check("recv", out, f"{light.src:04x} {src:04x} {opcode:x} {params.hex()}".strip(), f"segments={len(pdus)}")
            counts["recv"] = counts.get("recv", 0) + 1

        seq = rng.randrange((1 << 24) - 1)
        check("filter", h("filter", f"{src:x}", f"{seq:x}"),
              net._net_pdu(1, 0, seq, 0x0000, b"\x00\x00", proxy=True).hex())
        check("filteradd", h("filteradd", f"{src:x}", f"{seq+1:x}"),
              net._net_pdu(1, 0, seq+1, 0x0000, b"\x01" + struct.pack(">HHHH", src, 0xFFFF, 0xD000, 0xC001), proxy=True).hex())
        counts["filter"] = counts.get("filter", 0) + 1
        counts["filteradd"] = counts.get("filteradd", 0) + 1

    # Provisioning math, mirroring mesh.provision()
    for _ in range(50):
        secret, inputs = os.urandom(32), os.urandom(145)
        rand_p, rand_d, net_key = os.urandom(16), os.urandom(16), os.urandom(16)
        iv, addr = rng.randrange(1 << 32), rng.randrange(1, 0x8000)
        auth = bytes(16)
        conf_salt = mesh.s1(inputs)
        conf_key = mesh.k1(secret, conf_salt, b"prck")
        conf_d = mesh.aes_cmac(conf_key, rand_d + auth)
        prov_salt = mesh.s1(conf_salt + rand_p + rand_d)
        session_key = mesh.k1(secret, prov_salt, b"prsk")
        session_nonce = mesh.k1(secret, prov_salt, b"prsn")[3:]
        dev_key = mesh.k1(secret, prov_salt, b"prdk")
        data = mesh.ccm_encrypt(session_key, session_nonce,
                                net_key + struct.pack(">HBIH", 0, 0, iv, addr), 8)
        h("rand", rand_p.hex())
        want = f"{rand_p.hex()} {mesh.aes_cmac(conf_key, rand_p + auth).hex()} 1 {data.hex()} {dev_key.hex()}"
        check("prov", h("prov", secret.hex(), inputs.hex(), rand_d.hex(), conf_d.hex(), net_key.hex(),
                        f"{iv:x}", f"{addr:x}"), want)
        counts["prov"] = counts.get("prov", 0) + 1

    # ECDH: our side computes the same secret as a P-256 peer (the light)
    for _ in range(20):
        dev = ec.generate_private_key(ec.SECP256R1())
        n = dev.public_key().public_numbers()
        ours, secret = h("ecdh", (n.x.to_bytes(32, "big") + n.y.to_bytes(32, "big")).hex()).split()
        ours = bytes.fromhex(ours)
        peer = ec.EllipticCurvePublicNumbers(int.from_bytes(ours[:32], "big"), int.from_bytes(ours[32:], "big"),
                                             ec.SECP256R1()).public_key()
        check("ecdh", secret, dev.exchange(ec.ECDH(), peer).hex())
        counts["ecdh"] = counts.get("ecdh", 0) + 1

    print("OK: firmware matches mesh.py --", ", ".join(f"{k} {v}" for k, v in counts.items()))


if __name__ == "__main__":
    main()
