"""Minimal Bluetooth SIG Mesh provisioner + proxy client for macOS (via bleak).

Just enough of the Mesh Profile spec to run one mesh network of Linklite (Tuya)
lights: pair lights over PB-GATT, configure them the way the Tuya app does, and
control each one through Tuya DPs over a single proxy connection.
"""
import asyncio
import json
import os
import struct
import time
from pathlib import Path

from bleak import BleakClient, BleakScanner
from cryptography.hazmat.primitives import cmac
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
from cryptography.hazmat.primitives.ciphers.aead import AESCCM


def uuid16(x):
    return f"0000{x:04x}-0000-1000-8000-00805f9b34fb"


PROV_SERVICE, PROV_IN, PROV_OUT = uuid16(0x1827), uuid16(0x2ADB), uuid16(0x2ADC)
PROXY_SERVICE, PROXY_IN, PROXY_OUT = uuid16(0x1828), uuid16(0x2ADD), uuid16(0x2ADE)

PDU_NETWORK, PDU_PROXY_CONFIG, PDU_PROVISIONING = 0x00, 0x02, 0x03

PROVISIONER_ADDR = 0x0001
# Lights paired by this Mac get addresses from here up, clear of the phone app's own range.
FIRST_NODE_ADDR = 0x0100

STATE_FILE = Path(__file__).with_name("mesh_state.json")
DEBUG = bool(os.environ.get("MESH_DEBUG"))

TUYA_VENDOR_WRITE = b"\xca\xd0\x07"  # Tuya vendor model opcodes (company 0x07D0)
TUYA_VENDOR_DP_SET = b"\xc9\xd0\x07"
TUYA_VENDOR_DP_GET = b"\xcc\xd0\x07"
TUYA_VENDOR_STATUS = 0xCDD007

# ---------------------------------------------------------------- crypto ----


def aes_cmac(key, msg):
    c = cmac.CMAC(algorithms.AES(key))
    c.update(msg)
    return c.finalize()


def aes_ecb(key, block):
    enc = Cipher(algorithms.AES(key), modes.ECB()).encryptor()
    return enc.update(block) + enc.finalize()


def s1(m):
    return aes_cmac(bytes(16), m)


def k1(n, salt, p):
    return aes_cmac(aes_cmac(salt, n), p)


def k2(n, p=b"\x00"):
    t = aes_cmac(s1(b"smk2"), n)
    t1 = aes_cmac(t, p + b"\x01")
    t2 = aes_cmac(t, t1 + p + b"\x02")
    t3 = aes_cmac(t, t2 + p + b"\x03")
    return t1[15] & 0x7F, t2, t3  # NID, EncryptionKey, PrivacyKey


def k3(n):
    return aes_cmac(aes_cmac(s1(b"smk3"), n), b"id64\x01")[8:]


def k4(n):
    return aes_cmac(aes_cmac(s1(b"smk4"), n), b"id6\x01")[15] & 0x3F


def ccm_encrypt(key, nonce, data, mic_len):
    return AESCCM(key, tag_length=mic_len).encrypt(nonce, data, None)


def ccm_decrypt(key, nonce, data, mic_len):
    return AESCCM(key, tag_length=mic_len).decrypt(nonce, data, None)


# ------------------------------------------------------- GATT transport ----


class ProxyLink:
    """Proxy PDUs (with SAR segmentation) over a mesh GATT data-in/data-out pair."""

    def __init__(self, client, char_in, char_out):
        self.client, self.char_in, self.char_out = client, char_in, char_out
        self.queue = asyncio.Queue()
        self._buf = b""

    async def start(self):
        await self.client.start_notify(self.char_out, self._on_notify)
        char = self.client.services.get_characteristic(self.char_in)
        self.chunk = max(char.max_write_without_response_size - 1, 19)

    def _on_notify(self, _, data):
        data = bytes(data)
        sar, typ = data[0] >> 6, data[0] & 0x3F
        if sar == 0:
            self.queue.put_nowait((typ, data[1:]))
        elif sar == 1:
            self._buf = data[1:]
        elif sar == 2:
            self._buf += data[1:]
        else:
            self.queue.put_nowait((typ, self._buf + data[1:]))

    async def send(self, typ, pdu):
        if len(pdu) <= self.chunk:
            frames = [bytes([typ]) + pdu]
        else:
            parts = [pdu[i:i + self.chunk] for i in range(0, len(pdu), self.chunk)]
            frames = [bytes([(0x40 if i == 0 else 0xC0 if i == len(parts) - 1 else 0x80) | typ]) + p
                      for i, p in enumerate(parts)]
        for f in frames:
            await self.client.write_gatt_char(self.char_in, f, response=False)

    async def recv(self, timeout=10.0):
        return await asyncio.wait_for(self.queue.get(), timeout)


# ---------------------------------------------------------- provisioning ----


async def scan_unprovisioned(timeout=8.0):
    """Lights in pairing mode nearby: [(BLEDevice, device_uuid_hex, rssi)], strongest first."""
    found = await BleakScanner.discover(timeout=timeout, return_adv=True)
    lights = [(dev, adv.service_data[PROV_SERVICE][:16].hex(), adv.rssi)
              for dev, adv in found.values() if PROV_SERVICE in adv.service_data]
    return sorted(lights, key=lambda x: -x[2])


async def find_unprovisioned(timeout=120.0):
    """Wait for the first light in pairing mode (used by the CLI)."""
    print("Scanning for a light in pairing mode...")
    loop = asyncio.get_running_loop()
    deadline = loop.time() + timeout
    while loop.time() < deadline:
        lights = await scan_unprovisioned(timeout=5.0)
        if lights:
            dev, dev_uuid, rssi = lights[0]
            print(f"Found unprovisioned device {dev.address} rssi={rssi} uuid={dev_uuid}")
            return dev
    raise RuntimeError("No unprovisioned mesh device found. Is the light in pairing mode?")


async def provision(client, net_key, iv_index, address):
    """Provision the connected device into our network at `address`. Returns (dev_key, num_elements)."""
    print("Connected, provisioning...")
    link = ProxyLink(client, PROV_IN, PROV_OUT)
    await link.start()

    async def send(pdu_type, params):
        await link.send(PDU_PROVISIONING, bytes([pdu_type]) + params)

    async def recv(expected):
        while True:
            typ, pdu = await link.recv(15.0)
            if typ == PDU_PROVISIONING:
                break
        if pdu[0] == 0x09:
            raise RuntimeError(f"Device reported Provisioning Failed, error code {pdu[1]}")
        if pdu[0] != expected:
            raise RuntimeError(f"Expected provisioning PDU {expected}, got {pdu.hex()}")
        return pdu[1:]

    invite = b"\x05"
    await send(0x00, invite)
    caps = await recv(0x01)
    num_elements, _, pubkey_type, static_oob, out_size, _, in_size, _ = struct.unpack(">BHBBBHBH", caps)
    print(f"  capabilities: elements={num_elements} static_oob={static_oob} "
          f"output_oob={out_size} input_oob={in_size} oob_pubkey={pubkey_type}")

    start = bytes([0, 0, 0, 0, 0])  # FIPS P-256, no OOB public key, no OOB auth
    await send(0x02, start)

    priv = ec.generate_private_key(ec.SECP256R1())
    nums = priv.public_key().public_numbers()
    pub = nums.x.to_bytes(32, "big") + nums.y.to_bytes(32, "big")
    await send(0x03, pub)
    dev_pub = await recv(0x03)
    dev_pub_key = ec.EllipticCurvePublicNumbers(
        int.from_bytes(dev_pub[:32], "big"), int.from_bytes(dev_pub[32:], "big"), ec.SECP256R1()
    ).public_key()
    secret = priv.exchange(ec.ECDH(), dev_pub_key)

    conf_salt = s1(invite + caps + start + pub + dev_pub)
    conf_key = k1(secret, conf_salt, b"prck")
    auth = bytes(16)
    rand_p = os.urandom(16)
    await send(0x05, aes_cmac(conf_key, rand_p + auth))
    dev_conf = await recv(0x05)
    await send(0x06, rand_p)
    rand_d = await recv(0x06)
    if aes_cmac(conf_key, rand_d + auth) != dev_conf:
        raise RuntimeError("Device confirmation mismatch (device probably requires OOB auth)")

    prov_salt = s1(conf_salt + rand_p + rand_d)
    session_key = k1(secret, prov_salt, b"prsk")
    session_nonce = k1(secret, prov_salt, b"prsn")[3:]
    dev_key = k1(secret, prov_salt, b"prdk")

    data = net_key + struct.pack(">HBIH", 0, 0, iv_index, address)
    await send(0x07, ccm_encrypt(session_key, session_nonce, data, 8))
    await recv(0x08)
    print(f"  provisioned as unicast 0x{address:04x}")
    return dev_key, num_elements


async def pair_light(state, device, name=None, keep_connected=False):
    """Provision + configure one light into the network in `state` and add it to state["lights"].

    `device` is a BLEDevice (or address) of a light in pairing mode. Configuration
    runs over the same connection: the firmware drops a new pairing if the
    provisioning link closes before setup is done.

    Returns (light, net). With keep_connected, `net` stays connected through the new
    light (it is now a mesh proxy) so the caller can keep using it without re-scanning;
    otherwise it is disconnected.
    """
    client = BleakClient(device, timeout=20.0)
    for attempt in range(3):  # the light may still be rebooting right after a reset
        try:
            await client.connect()
            break
        except Exception as e:
            print(f"  connect failed ({e}), retrying...")
            await asyncio.sleep(2)
    else:
        raise RuntimeError("Could not connect to the light")

    net = MeshNetwork(state)
    ok = False
    try:
        address = state["next_address"]
        dev_key, elements = await provision(client, bytes.fromhex(state["net_key"]), state["iv_index"], address)
        light = {
            "name": name or f"Light {len(state['lights']) + 1}",
            "address": address,
            "dev_key": dev_key.hex(),
            "elements": elements,
            "configured": False,
        }
        state["next_address"] = address + elements
        state["lights"].append(light)
        save_state(state)
        await net.connect(client)
        await net.configure(light)
        ok = True
    finally:
        if not (ok and keep_connected):
            try:
                await net.disconnect()  # also stops its receive task
            except Exception:
                pass
    return light, net


# -------------------------------------------------------------- network ----


def parse_composition(data, primary_addr):
    """Composition Data page 0 -> [(element_addr, model_id, is_vendor)]."""
    cid, pid, vid, crpl, features = struct.unpack("<HHHHH", data[:10])
    print(f"  company=0x{cid:04x} product=0x{pid:04x} version=0x{vid:04x} features=0x{features:04x}")
    models, pos, element = [], 10, primary_addr
    while pos < len(data):
        num_s, num_v = data[pos + 2], data[pos + 3]
        pos += 4
        for _ in range(num_s):
            models.append((element, struct.unpack("<H", data[pos:pos + 2])[0], False))
            pos += 2
        for _ in range(num_v):
            company, model = struct.unpack("<HH", data[pos:pos + 4])
            models.append((element, (company << 16) | model, True))
            pos += 4
        element += 1
    return models


def opcode_split(payload):
    n = 1 if payload[0] < 0x80 else 2 if payload[0] < 0xC0 else 3
    return int.from_bytes(payload[:n], "big"), payload[n:]


class MeshNetwork:
    """A connection (through any proxy light) to our mesh network; commands name the target light.

    Several MeshNetwork objects may share one `state` dict: sequence numbers are
    allocated from it, so they never repeat.
    """

    def __init__(self, state):
        self.state = state
        self.net_key = bytes.fromhex(state["net_key"])
        self.app_key = bytes.fromhex(state["app_key"])
        self.iv = state["iv_index"]
        self.src = state["src"]
        self.nid, self.enc_key, self.privacy_key = k2(self.net_key)
        self.aid = k4(self.app_key)
        self.network_id = k3(self.net_key)
        self.link = None
        self.client = None
        self._pump_task = None
        self.messages = asyncio.Queue()
        self._segments = {}

    # --- sequence numbers must never repeat, so persist them
    def next_seq(self):
        seq = self.state["seq"]
        self.state["seq"] = seq + 1
        save_state(self.state)
        return seq

    def _dev_key(self, address):
        for light in self.state["lights"]:
            if light["address"] <= address < light["address"] + light.get("elements", 1) and light.get("dev_key"):
                return bytes.fromhex(light["dev_key"])
        return None

    def _iv4(self):
        return self.iv.to_bytes(4, "big")

    def _net_pdu(self, ctl, ttl, seq, dst, transport, proxy=False):
        ctl_ttl = (ctl << 7) | ttl
        seq3, src2 = seq.to_bytes(3, "big"), self.src.to_bytes(2, "big")
        if proxy:
            nonce = b"\x03\x00" + seq3 + src2 + b"\x00\x00" + self._iv4()
        else:
            nonce = bytes([0x00, ctl_ttl]) + seq3 + src2 + b"\x00\x00" + self._iv4()
        enc = ccm_encrypt(self.enc_key, nonce, dst.to_bytes(2, "big") + transport, 8 if ctl else 4)
        pecb = aes_ecb(self.privacy_key, bytes(5) + self._iv4() + enc[:7])
        header = bytes([ctl_ttl]) + seq3 + src2
        obf = bytes(a ^ b for a, b in zip(header, pecb))
        return bytes([((self.iv & 1) << 7) | self.nid]) + obf + enc

    def _decode_net(self, pdu, proxy=False):
        if pdu[0] & 0x7F != self.nid:
            return None
        pecb = aes_ecb(self.privacy_key, bytes(5) + self._iv4() + pdu[7:14])
        hdr = bytes(a ^ b for a, b in zip(pdu[1:7], pecb))
        ctl, seq, src = hdr[0] >> 7, int.from_bytes(hdr[1:4], "big"), int.from_bytes(hdr[4:6], "big")
        if proxy:
            nonce = b"\x03\x00" + hdr[1:6] + b"\x00\x00" + self._iv4()
        else:
            nonce = bytes([0x00]) + hdr + b"\x00\x00" + self._iv4()
        try:
            plain = ccm_decrypt(self.enc_key, nonce, pdu[7:], 8 if ctl else 4)
        except Exception:
            return None
        return ctl, seq, src, int.from_bytes(plain[:2], "big"), plain[2:]

    def _app_nonce(self, dev, seq, src, dst):
        return (bytes([0x02 if dev else 0x01, 0x00]) + seq.to_bytes(3, "big")
                + src.to_bytes(2, "big") + dst.to_bytes(2, "big") + self._iv4())

    # --- receive path
    def _on_pdu(self, typ, pdu):
        decoded = self._decode_net(pdu, proxy=(typ == PDU_PROXY_CONFIG))
        if not decoded:
            return
        ctl, seq, src, dst, transport = decoded
        if DEBUG:
            print(f"    <- net ctl={ctl} src=0x{src:04x} dst=0x{dst:04x} transport={transport.hex()}", flush=True)
        if ctl or typ == PDU_PROXY_CONFIG:
            return  # segment acks / proxy filter status: not needed for the MVP
        hdr = transport[0]
        akf = (hdr >> 6) & 1
        if hdr & 0x80:  # segmented
            szmic_seqzero = int.from_bytes(transport[1:4], "big")
            seq_zero = (szmic_seqzero >> 10) & 0x1FFF
            seg_o, seg_n = (szmic_seqzero >> 5) & 0x1F, szmic_seqzero & 0x1F
            key = (src, seq_zero)
            segs = self._segments.setdefault(key, {})
            segs[seg_o] = transport[4:]
            if len(segs) != seg_n + 1:
                return
            del self._segments[key]
            upper = b"".join(segs[i] for i in range(seg_n + 1))
            seq_auth = seq - ((seq - seq_zero) & 0x1FFF)
        else:
            upper, seq_auth = transport[1:], seq
        key = self.app_key if akf else self._dev_key(src)
        if key is None:
            return
        try:
            access = ccm_decrypt(key, self._app_nonce(not akf, seq_auth, src, dst), upper, 4)
        except Exception:
            return
        opcode, params = opcode_split(access)
        if DEBUG:
            print(f"    <- access src=0x{src:04x} opcode=0x{opcode:x} params={params.hex()}", flush=True)
        if opcode == TUYA_VENDOR_STATUS and params[:1] == b"\x02":
            # Tuya firmware asks for the time right after pairing and un-pairs itself
            # (~30 s) if nobody answers, so reply like the Tuya app does.
            asyncio.get_running_loop().create_task(self._send_time(src, params[2] if len(params) > 2 else 0x07))
        self.messages.put_nowait((src, opcode, params))

    async def _pump(self):
        while True:
            typ, pdu = await self.link.recv(timeout=None)
            if typ in (PDU_NETWORK, PDU_PROXY_CONFIG):
                self._on_pdu(typ, pdu)

    async def _next_message(self, src, deadline):
        """Next access message from `src` (others are dropped), or TimeoutError at `deadline`."""
        loop = asyncio.get_running_loop()
        while True:
            msg = await asyncio.wait_for(self.messages.get(), max(deadline - loop.time(), 0.01))
            if msg[0] == src:
                return msg

    def drain(self):
        while not self.messages.empty():
            self.messages.get_nowait()

    # --- send path
    async def send_access(self, dst, payload, dev_key=None, ttl=7):
        """Send an access message; encrypted with `dev_key` (bytes) if given, else the app key."""
        seq = self.next_seq()
        key = dev_key or self.app_key
        upper = ccm_encrypt(key, self._app_nonce(dev_key is not None, seq, self.src, dst), payload, 4)
        akf_aid = 0 if dev_key is not None else (0x40 | self.aid)
        if len(upper) <= 15:
            transports = [bytes([akf_aid]) + upper]
        else:
            segs = [upper[i:i + 12] for i in range(0, len(upper), 12)]
            seg_n = len(segs) - 1
            transports = [bytes([0x80 | akf_aid]) + (((seq & 0x1FFF) << 10) | (i << 5) | seg_n).to_bytes(3, "big") + s
                          for i, s in enumerate(segs)]
        for i, t in enumerate(transports):
            s = seq if i == 0 else self.next_seq()
            await self.link.send(PDU_NETWORK, self._net_pdu(0, ttl, s, dst, t))
            await asyncio.sleep(0.05)

    async def request(self, dst, payload, status_opcode, dev_key=None, timeout=5.0, retries=3):
        loop = asyncio.get_running_loop()
        for attempt in range(retries):
            await self.send_access(dst, payload, dev_key=dev_key)
            deadline = loop.time() + timeout
            try:
                while True:
                    _, opcode, params = await self._next_message(dst, deadline)
                    if opcode == status_opcode:
                        return params
            except asyncio.TimeoutError:
                print(f"  no response (attempt {attempt + 1}/{retries})")
        raise RuntimeError(f"No status 0x{status_opcode:04x} from node 0x{dst:04x}")

    # --- connection
    async def _find_proxy(self, timeout=10.0):
        """Find any light of our network advertising the Mesh Proxy service; returns when first seen."""
        def match(dev, adv):
            data = adv.service_data.get(PROXY_SERVICE, b"")
            return data[:1] == b"\x00" and data[1:9] == self.network_id
        return await BleakScanner.find_device_by_filter(match, timeout=timeout)

    async def connect(self, client=None):
        """Connect to a proxy light of the network, or reuse a given connection (e.g. right after pairing).

        Lights relay for each other, so one connection reaches every light in the network.
        """
        if client is None:
            device = await self._find_proxy()
            if device is None:
                raise RuntimeError("No light of this network found within 10 s "
                                   "(are they powered, and is the phone app closed?)")
            client = BleakClient(device, timeout=10.0)
            await client.connect()
            if not client.services.get_service(PROXY_SERVICE):
                await client.disconnect()
                raise RuntimeError("Connected, but the light is not paired (it has no Mesh Proxy service)")
        self.client = client
        self.link = ProxyLink(self.client, PROXY_IN, PROXY_OUT)
        await self.link.start()
        self._pump_task = asyncio.create_task(self._pump())
        # Proxy filter: switch to an empty reject list so the proxy forwards everything to us
        await self.link.send(PDU_PROXY_CONFIG, self._net_pdu(1, 0, self.next_seq(), 0x0000, b"\x00\x01", proxy=True))
        await asyncio.sleep(0.2)

    @property
    def connected(self):
        return self.client is not None and self.client.is_connected

    async def disconnect(self):
        if self._pump_task:
            self._pump_task.cancel()
            self._pump_task = None
        if self.client:
            await self.client.disconnect()

    # --- high level
    async def configure(self, light):
        """Tuya's post-provisioning setup for `light` (needs its device key)."""
        node, dev_key = light["address"], bytes.fromhex(light["dev_key"])
        print("Adding AppKey...")
        status = await self.request(node, b"\x00" + b"\x00\x00\x00" + self.app_key, 0x8003, dev_key=dev_key)
        if status[0] not in (0x00, 0x06):  # success / key index already stored
            raise RuntimeError(f"AppKey Add failed, status 0x{status[0]:02x}")
        print("Reading composition data...")
        comp = await self.request(node, b"\x80\x08\xff", 0x02, dev_key=dev_key)
        models = parse_composition(comp[1:], node)
        # Bind every model (the Tuya app does the same); Telink firmware resets
        # the node if key binding does not look complete shortly after provisioning.
        for element, model_id, vendor in models:
            if not vendor and model_id in (0x0000, 0x0001):  # config server/client use the device key
                continue
            name = f"{model_id:08x}" if vendor else f"{model_id:04x}"
            print(f"  binding model {name} on element 0x{element:04x}")
            model_bytes = struct.pack("<HH", model_id >> 16, model_id & 0xFFFF) if vendor \
                else struct.pack("<H", model_id)
            bind = b"\x80\x3d" + struct.pack("<HH", element, 0) + model_bytes
            status = await self.request(node, bind, 0x803E, dev_key=dev_key)
            if status[0] != 0x00:
                print(f"    bind status 0x{status[0]:02x}")
        # Remaining steps of the Tuya app's setup sequence, with the same values it uses.
        print("Setting publication, network transmit and group subscription...")
        # Config Model Publication Set: OnOff -> group 0xD000, TTL 3, period 24 x 10 min
        pub = b"\x03" + struct.pack("<HHBBBBBH", node, 0xD000, 0x00, 0x00, 3, (3 << 6) | 24, (5 << 5) | 4, 0x1000)
        await self.request(node, pub, 0x8019, dev_key=dev_key)
        # Config Network Transmit Set: count 5, 2 steps
        await self.request(node, b"\x80\x24" + bytes([5 | (2 << 3)]), 0x8025, dev_key=dev_key)
        # Config Model Subscription Add: OnOff subscribes to group 0xC001
        await self.request(node, b"\x80\x1b" + struct.pack("<HHH", node, 0xC001, 0x1000), 0x801F, dev_key=dev_key)
        light["configured"] = True
        save_state(self.state)

    async def reset_node(self, light):
        """Config Node Reset: the light leaves the network and goes back to pairing mode."""
        await self.request(light["address"], b"\x80\x49", 0x804A, dev_key=bytes.fromhex(light["dev_key"]),
                           retries=2)

    async def _send_time(self, dst, flags):
        now = int(time.time())
        tz = round(-(time.altzone if time.localtime().tm_isdst else time.timezone) / 3600 * 100)
        payload = (TUYA_VENDOR_WRITE + bytes([0x02, 0x0B, flags]) + struct.pack(">I", now if flags & 4 else 0)
                   + struct.pack(">h", tz if flags & 2 else 0) + bytes(4))  # longitude, latitude = 0
        if DEBUG:
            print(f"    -> time sync to 0x{dst:04x}: {payload.hex()}", flush=True)
        await self.send_access(dst, payload)

    # --- Tuya DPs ("data points"): this firmware is controlled through the Tuya vendor
    # model, not the standard SIG light models. Set = opcode 0xC9D007 with payload
    # 0x01 + [dp id, type, value]; the light answers with 0xCDD007 reports.
    async def _wait_reports(self, node, deadline):
        """DPs reported by `node` in the next report (empty dict at `deadline`)."""
        try:
            while True:
                _, opcode, params = await self._next_message(node, deadline)
                if opcode == TUYA_VENDOR_STATUS and params[:1] == b"\x01":
                    return parse_dps(params[1:])
        except asyncio.TimeoutError:
            return {}

    async def set_dp(self, node, dp, value, typ=None):
        """Set a bool, value or enum DP on light `node`. Returns True when it reports the value back.

        Value DPs are one byte on this firmware (1000 is stored as 232), so the echo is
        compared on the low byte.
        """
        if isinstance(value, bool):
            item = bytes([dp, DP_BOOL, int(value)])
        elif typ == DP_ENUM:
            item = bytes([dp, DP_ENUM, value])
        else:
            item = bytes([dp, DP_VALUE]) + struct.pack(">I", value)
        await self.send_access(node, TUYA_VENDOR_DP_SET + b"\x01" + item)
        loop = asyncio.get_running_loop()
        deadline = loop.time() + 3
        while loop.time() < deadline:
            dps = await self._wait_reports(node, deadline)
            if dp in dps and (int(dps[dp]) & 0xFF) == (int(value) & 0xFF):
                return True
        return False

    async def get_dps(self, node, timeout=3.0):
        """Ask light `node` for its DPs (it always reports all of them). Returns {dp: value}."""
        ids = bytes(sorted(DP_NAMES))
        await self.send_access(node, TUYA_VENDOR_DP_GET + b"\x01" + bytes([len(ids)]) + ids)
        loop = asyncio.get_running_loop()
        deadline = loop.time() + timeout
        dps = {}
        while loop.time() < deadline and not set(DP_NAMES) <= set(dps):
            dps.update(await self._wait_reports(node, min(deadline, loop.time() + 0.5)))
        return dps

    async def set_onoff(self, node, on):
        return await self.set_dp(node, DP_POWER, bool(on))

    async def set_brightness(self, node, pct):
        """Brightness 1-100 % (DP3), as the Linklite app sends it."""
        return await self.set_dp(node, DP_BRIGHTNESS, pct)

    async def set_temperature(self, node, kelvin):
        """White temperature 2700-6500 K: DP4 = kelvin / 100, then DP101 = 3, as the Linklite app does."""
        ok = await self.set_dp(node, DP_TEMPERATURE, round(kelvin / 100))
        await self.set_dp(node, DP_TEMP_COMMIT, TEMP_COMMIT_VALUE, typ=DP_ENUM)
        return ok

    async def get_state(self, node):
        """{"power", "brightness" (%), "temperature" (K)} of light `node`; None for unknown values."""
        dps = await self.get_dps(node)
        temp = dps.get(DP_TEMPERATURE)
        return {
            "power": dps.get(DP_POWER),
            "brightness": dps.get(DP_BRIGHTNESS),
            "temperature": temp * 100 if temp is not None else None,
        }


DP_RAW, DP_BOOL, DP_VALUE, DP_STRING, DP_ENUM, DP_BITMAP = range(6)
DP_POWER, DP_MODE, DP_BRIGHTNESS, DP_TEMPERATURE = 1, 2, 3, 4
# The Linklite app always sends DP101 = 3 (enum) right after a temperature change
# (seen in the phone's Bluetooth log); we do the same.
DP_TEMP_COMMIT, TEMP_COMMIT_VALUE = 101, 3
TEMP_MIN_K, TEMP_MAX_K = 2700, 6500
# DPs this light (product hea3pfmm) reports; 7 and 113-115 are not implemented yet.
DP_NAMES = {1: "power", 2: "mode", 3: "brightness", 4: "temperature",
            7: "countdown", 113: "dp113", 114: "dp114", 115: "dp115"}


def parse_dps(data):
    """Parse a Tuya DP report body: repeated [dp id, type, value] (fixed size or length-prefixed)."""
    dps, i = {}, 0
    while i + 1 < len(data):
        dp, typ = data[i], data[i + 1]
        size = {DP_BOOL: 1, DP_VALUE: 4, DP_ENUM: 1}.get(typ)
        if size is None:
            size = data[i + 2]
            raw, i = data[i + 3:i + 3 + size], i + 3 + size
        else:
            raw, i = data[i + 2:i + 2 + size], i + 2 + size
        if typ == DP_BOOL:
            dps[dp] = bool(raw[0])
        elif typ in (DP_VALUE, DP_ENUM):
            dps[dp] = int.from_bytes(raw, "big")
        else:
            dps[dp] = raw
    return dps


# ---------------------------------------------------------------- state ----
#
# mesh_state.json holds one network and its lights:
#   {"version": 2, "net_key", "app_key", "iv_index", "src", "seq", "next_address",
#    "lights": [{"name", "address", "dev_key", "elements", "configured"}]}


def new_state():
    return {
        "version": 2,
        "net_key": os.urandom(16).hex(),
        "app_key": os.urandom(16).hex(),
        "iv_index": 0,
        "src": PROVISIONER_ADDR,
        "seq": 0,
        "next_address": FIRST_NODE_ADDR,
        "lights": [],
    }


def _migrate_v1(old):
    """Single-light state (one "node") -> network with a list of lights."""
    dev_key = old.get("dev_key")
    if dev_key and int(dev_key, 16) == 0:
        dev_key = None  # light was paired by the phone app; its device key is unknown
    node, elements = old["node"], old.get("elements", 1)
    return {
        "version": 2,
        "net_key": old["net_key"],
        "app_key": old["app_key"],
        "iv_index": old["iv_index"],
        "src": old["src"],
        "seq": old["seq"],
        "next_address": max(FIRST_NODE_ADDR, node + elements),
        "lights": [{"name": "Light 1", "address": node, "dev_key": dev_key,
                    "elements": elements, "configured": old.get("configured", True)}],
    }


def load_state(create=False):
    """Load the network state (migrating the old single-light format); optionally create a new network."""
    if not STATE_FILE.exists():
        if not create:
            return None
        state = new_state()
        save_state(state)
        return state
    state = json.loads(STATE_FILE.read_text())
    if state.get("version") != 2:
        state = _migrate_v1(state)
        save_state(state)
    return state


def save_state(state):
    tmp = STATE_FILE.with_suffix(".tmp")
    tmp.write_text(json.dumps(state, indent=2))
    tmp.replace(STATE_FILE)


def find_light(state, key):
    """Light by name (case-insensitive) or 1-based index in the list."""
    lights = state["lights"]
    if key is None:
        if not lights:
            raise KeyError("No lights paired yet")
        return lights[0]
    if str(key).isdigit() and 1 <= int(key) <= len(lights):
        return lights[int(key) - 1]
    for light in lights:
        if light["name"].lower() == str(key).lower():
            return light
    raise KeyError(f"No light named {key!r}")
