"""Decode SIG Mesh traffic from an Android Bluetooth HCI snoop log (btsnoop format).

Uses the network/app keys of the phone's mesh (read from the Linklite app's
sig_mesh_storage.xml) to decrypt every proxy PDU the phone sent to or received
from the light, and prints the access messages, with Tuya DPs decoded.

    python decode_snoop.py btsnoop_hci.log NETKEY_HEX APPKEY_HEX [IV_INDEX]
"""
import struct
import sys
from datetime import datetime, timedelta

import mesh

BTSNOOP_EPOCH = datetime(2000, 1, 1) - timedelta(microseconds=0x00DCDDB30F2F8000)

OPCODES = {
    0x8201: "GenericOnOff Get", 0x8202: "GenericOnOff Set", 0x8203: "GenericOnOff Set Unack",
    0x8204: "GenericOnOff Status", 0x824B: "Lightness Get", 0x824C: "Lightness Set",
    0x824D: "Lightness Set Unack", 0x824E: "Lightness Status", 0x825D: "CTL Get",
    0x825E: "CTL Set", 0x825F: "CTL Set Unack", 0x8260: "CTL Status",
    0x8261: "CTL Temperature Get", 0x8264: "CTL Temperature Set",
    0x8265: "CTL Temperature Set Unack", 0x8266: "CTL Temperature Status",
    0xC9D007: "Tuya DP Set", 0xCAD007: "Tuya Write Unack", 0xCCD007: "Tuya DP Get",
    0xCDD007: "Tuya DP Report",
}
DP_NAMES = {1: "power", 2: "mode", 3: "brightness", 4: "temperature", 7: "countdown"}


def read_btsnoop(path):
    """Yield (timestamp, sent_by_phone, hci_packet) from a btsnoop file."""
    data = open(path, "rb").read()
    if data[:8] != b"btsnoop\x00":
        raise ValueError("not a btsnoop file")
    datalink = struct.unpack(">I", data[12:16])[0]
    pos = 16
    while pos + 24 <= len(data):
        _, incl_len, flags, _, ts = struct.unpack(">IIIIq", data[pos:pos + 24])
        pkt = data[pos + 24:pos + 24 + incl_len]
        pos += 24 + incl_len
        if datalink == 1002:  # H4: first byte is the HCI packet type
            ptype, pkt = pkt[:1], pkt[1:]
            if ptype != b"\x02":
                continue
        elif not flags & 2 == 0:  # datalink 1001: flags bit1 set = command/event, not ACL
            continue
        yield BTSNOOP_EPOCH + timedelta(microseconds=ts), not flags & 1, pkt


def att_payloads(path):
    """Reassemble ACL -> L2CAP and yield (time, sent, att_opcode, handle, value) for ATT writes/notifies."""
    partial = {}
    for ts, sent, acl in read_btsnoop(path):
        hdr, length = struct.unpack("<HH", acl[:4])
        handle, pb = hdr & 0x0FFF, (hdr >> 12) & 0x3
        body = acl[4:4 + length]
        key = (handle, sent)
        if pb in (0, 2):  # first fragment
            partial[key] = body
        elif key in partial:
            partial[key] += body
        else:
            continue
        frame = partial[key]
        if len(frame) < 4:
            continue
        l2_len, cid = struct.unpack("<HH", frame[:4])
        if len(frame) - 4 < l2_len:
            continue  # wait for continuation fragments
        del partial[key]
        if cid != 0x0004:  # ATT
            continue
        att = frame[4:4 + l2_len]
        if att[0] in (0x52, 0x12, 0x1B, 0x1D):  # write cmd / write req / notify / indicate
            yield ts, sent, att[0], struct.unpack("<H", att[1:3])[0], att[3:]


def parse_dps(data):
    out = []
    for dp, value in mesh.parse_dps(data).items():
        shown = value.hex() if isinstance(value, bytes) else value
        out.append(f"DP{dp}({DP_NAMES.get(dp, '?')})={shown}")
    return ", ".join(out)


def describe(opcode, params):
    name = OPCODES.get(opcode, f"opcode 0x{opcode:x}")
    if opcode in (0xC9D007, 0xCDD007) and params[:1] == b"\x01":
        return f"{name}: {parse_dps(params[1:])}  raw={params.hex()}"
    if opcode in (0x824C, 0x824D, 0x824E) and len(params) >= 2:
        return f"{name}: lightness={struct.unpack('<H', params[:2])[0]} params={params.hex()}"
    if opcode in (0x8264, 0x8265, 0x8266) and len(params) >= 2:
        return f"{name}: temperature={struct.unpack('<H', params[:2])[0]}K params={params.hex()}"
    if opcode in (0x825E, 0x825F, 0x8260) and len(params) >= 4:
        lightness, temp = struct.unpack("<HH", params[:4])
        return f"{name}: lightness={lightness} temperature={temp}K params={params.hex()}"
    return f"{name}: params={params.hex()}"


def main(path, net_key, app_key, iv_index=0):
    net = mesh.MeshNetwork({
        "net_key": net_key, "app_key": app_key, "dev_key": "00" * 16,
        "iv_index": iv_index, "src": 0, "seq": 0, "node": 0,
    })
    sar = {}
    segments = {}
    for ts, sent, att_op, handle, value in att_payloads(path):
        if not value:
            continue
        key = (sent, handle)
        sar_bits, typ = value[0] >> 6, value[0] & 0x3F
        if sar_bits == 0:
            pdu = value[1:]
        elif sar_bits == 1:
            sar[key] = value[1:]
            continue
        elif sar_bits == 2:
            sar[key] = sar.get(key, b"") + value[1:]
            continue
        else:
            pdu = sar.pop(key, b"") + value[1:]
        if typ != mesh.PDU_NETWORK:
            continue
        decoded = net._decode_net(pdu)
        if not decoded:
            continue
        ctl, seq, src, dst, transport = decoded
        if ctl:
            continue
        hdr = transport[0]
        akf = (hdr >> 6) & 1
        if hdr & 0x80:  # segmented
            szmic = int.from_bytes(transport[1:4], "big")
            seq_zero, seg_o, seg_n = (szmic >> 10) & 0x1FFF, (szmic >> 5) & 0x1F, szmic & 0x1F
            segs = segments.setdefault((src, seq_zero), {})
            segs[seg_o] = transport[4:]
            if len(segs) != seg_n + 1:
                continue
            del segments[(src, seq_zero)]
            upper = b"".join(segs[i] for i in range(seg_n + 1))
            seq = seq - ((seq - seq_zero) & 0x1FFF)
        else:
            upper = transport[1:]
        if not akf:
            print(f"{ts:%H:%M:%S.%f}"[:-3], f"{'phone->' if sent else 'light->'} 0x{src:04x}->0x{dst:04x}",
                  "(device-key config message, not decrypted)")
            continue
        try:
            access = mesh.ccm_decrypt(net.app_key, net._app_nonce(False, seq, src, dst), upper, 4)
        except Exception:
            continue
        opcode, params = mesh.opcode_split(access)
        print(f"{ts:%H:%M:%S.%f}"[:-3], f"{'phone->' if sent else 'light->'} 0x{src:04x}->0x{dst:04x}",
              describe(opcode, params))


if __name__ == "__main__":
    if len(sys.argv) not in (4, 5):
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4]) if len(sys.argv) == 5 else 0)
