#!/usr/bin/env python3
"""Talk to the KagigataDisk FIDO2 key (example/002, example/004) over Linux hidraw.

No Python dependencies: CTAPHID is spoken directly on /dev/hidrawN. The key is
found by USB VID:PID (KGFIDO_VID / KGFIDO_PID, default cafe:4004) and the FIDO
usage page.

  ./tools/kgfido.py list               # hidraw nodes of attached keys
  ./tools/kgfido.py info               # firmware line + CTAP2 getInfo
  ./tools/kgfido.py wink               # flash the LEDs
  ./tools/kgfido.py touch [--watch]    # touch sensor readings
  ./tools/kgfido.py bootsel            # erase credentials + PIN, then the UF2 bootloader
                                       # (hold the card contacts 3 s while all LEDs are lit)
example/004 (post-quantum credentials) only:
  ./tools/kgfido.py selftest           # every algorithm on the key with a public test
                                       # key, checked on the PC; no touch, no secrets
  ./tools/kgfido.py test               # getInfo, then per algorithm makeCredential (one
                                       # touch each) -> getAssertion -> signatures checked
                                       # on the PC; --alg es256,mldsa65 picks algorithms
  ./tools/kgfido.py bench              # benchmark: key generation, signing and
                                       # verification timed on the key, N times per
                                       # algorithm (-n 100, --csv FILE for every run)
  ./tools/kgfido.py --sim PATH test    # the same against the host simulator
                                       # (example/004/kagigatadisk_pqc_bench/test/host)

Signatures are checked with the openssl command (3.5 or later for ML-DSA), or
with liboqs-python (import oqs) if that is installed and openssl is older.

Access: systemd's fido_id tags FIDO hidraw nodes for the desktop user
(uaccess); tools/install.sh adds a plugdev rule for other sessions.
"""
import argparse
import glob
import hashlib
import os
import select
import shutil
import struct
import subprocess
import sys
import tempfile
import time

VID = int(os.environ.get("KGFIDO_VID", "cafe"), 16)
PID = int(os.environ.get("KGFIDO_PID", "4004"), 16)

BROADCAST = 0xFFFFFFFF
CMD_INIT, CMD_WINK, CMD_CBOR = 0x06, 0x08, 0x10
CMD_KEEPALIVE, CMD_ERROR = 0x3B, 0x3F
KG_BOOTSEL, KG_TOUCH, KG_INFO, KG_SELFTEST, KG_BENCH = 0x70, 0x71, 0x72, 0x73, 0x74
CMD_CANCEL = 0x11
KEEPALIVE_PROCESSING, KEEPALIVE_UPNEEDED = 1, 2

CTAP_STATUS = {
    0x01: "invalid command",
    0x02: "invalid parameter",
    0x03: "invalid length",
    0x11: "CBOR unexpected type",
    0x12: "invalid CBOR",
    0x14: "missing parameter",
    0x19: "credential excluded",
    0x26: "unsupported algorithm",
    0x28: "key store full",
    0x2B: "unsupported option",
    0x2C: "invalid option",
    0x2D: "cancelled",
    0x2E: "no credentials",
    0x2F: "no touch in time",
    0x30: "not allowed",
    0x35: "PIN not set",
    0x36: "PIN required (this tool does not do PINs: test on a key without one)",
    0x7F: "error",
}
HID_ERRORS = {1: "invalid command", 2: "invalid parameter", 3: "invalid length",
              4: "invalid sequence", 5: "timeout", 6: "channel busy",
              0x0B: "invalid channel", 0x7F: "other"}


class KeyFailure(Exception):
    pass


def find_devices():
    found = []
    for d in sorted(glob.glob("/sys/class/hidraw/hidraw*")):
        try:
            with open(d + "/device/uevent") as f:
                uevent = f.read()
            with open(d + "/device/report_descriptor", "rb") as f:
                desc = f.read()
        except OSError:
            continue
        ids = [l.split("=", 1)[1] for l in uevent.splitlines() if l.startswith("HID_ID=")]
        if not ids:
            continue
        _, vid, pid = (int(x, 16) for x in ids[0].split(":"))
        # Usage page 0xF1D0 (FIDO) as the first item.
        if (vid, pid) == (VID, PID) and desc.startswith(b"\x06\xd0\xf1"):
            found.append("/dev/" + os.path.basename(d))
    return found


class Ctaphid:
    def __init__(self, path):
        try:
            self.fd = os.open(path, os.O_RDWR)
        except PermissionError:
            raise KeyFailure(f"no access to {path}: run tools/install.sh, or use a desktop session")
        self.cid = BROADCAST
        nonce = os.urandom(8)
        data = self.call(CMD_INIT, nonce)
        if data[:8] != nonce:
            raise KeyFailure("INIT: nonce mismatch")
        self.cid = int.from_bytes(data[8:12], "big")

    def close(self):
        os.close(self.fd)

    def _write(self, pkt):
        os.write(self.fd, b"\0" + pkt.ljust(64, b"\0"))  # report ID 0 + 64 bytes

    def _read(self, timeout):
        r, _, _ = select.select([self.fd], [], [], timeout)
        if not r:
            raise KeyFailure("no answer from the key")
        return os.read(self.fd, 64)

    def send(self, cmd, data):
        if len(data) > 57 + 128 * 59:
            raise KeyFailure(f"message of {len(data)} bytes does not fit CTAPHID")
        cid = self.cid.to_bytes(4, "big")
        self._write(cid + bytes([0x80 | cmd]) + len(data).to_bytes(2, "big") + data[:57])
        rest, seq = data[57:], 0
        while rest:
            self._write(cid + bytes([seq]) + rest[:59])
            rest, seq = rest[59:], seq + 1

    def recv(self, timeout, on_keepalive=None):
        deadline = time.monotonic() + timeout
        while True:
            pkt = self._read(max(0.0, deadline - time.monotonic()))
            if int.from_bytes(pkt[:4], "big") != self.cid or not pkt[4] & 0x80:
                continue
            cmd, n = pkt[4] & 0x7F, int.from_bytes(pkt[5:7], "big")
            if cmd == CMD_KEEPALIVE:
                if on_keepalive:
                    on_keepalive(pkt[7])
                continue
            data, seq = pkt[7:7 + n], 0
            while len(data) < n:
                pkt = self._read(1.0)
                if int.from_bytes(pkt[:4], "big") != self.cid or pkt[4] != seq:
                    raise KeyFailure("broken response")
                data += pkt[5:5 + n - len(data)]
                seq += 1
            if cmd == CMD_ERROR:
                raise KeyFailure("CTAPHID error: " + HID_ERRORS.get(data[0], hex(data[0])))
            return data

    def call(self, cmd, data=b"", timeout=5.0, on_keepalive=None):
        self.send(cmd, data)
        return self.recv(timeout, on_keepalive)


class Simulator:
    """example/004's host simulator (test/host/sim.c) in place of a key: the
    same ctap2.c / credalg.c / pqc.c, with every touch given."""
    SIM_CANCEL, SIM_STATS = 0x7D, 0x7E

    def __init__(self, path):
        try:
            self.p = subprocess.Popen([path], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        except OSError as e:
            raise KeyFailure(f"cannot run the simulator {path}: {e}")

    def close(self):
        self.p.stdin.close()
        self.p.wait(5)

    def call(self, cmd, data=b"", timeout=5.0, on_keepalive=None):
        if cmd not in (CMD_CBOR, KG_INFO, KG_SELFTEST, KG_BENCH, self.SIM_CANCEL, self.SIM_STATS):
            raise KeyFailure(f"the simulator has no command 0x{cmd:02x}")
        before = self.stats()[1] if on_keepalive and cmd != self.SIM_STATS else None
        out = self._frame(cmd, data)
        if before is not None:
            for _ in range(self.stats()[1] - before):
                on_keepalive(KEEPALIVE_PROCESSING)
        return out

    def _frame(self, cmd, data):
        self.p.stdin.write(bytes([cmd]) + struct.pack(">I", len(data)) + data)
        self.p.stdin.flush()
        h = self.p.stdout.read(4)
        if len(h) != 4:
            raise KeyFailure("the simulator stopped")
        return self.p.stdout.read(struct.unpack(">I", h)[0])

    def stats(self):
        r = self._frame(self.SIM_STATS, b"")
        return struct.unpack(">II", r)  # touches, keepalives

    def cancel_after(self, n):
        self._frame(self.SIM_CANCEL, bytes([n]))


# --- minimal CBOR -------------------------------------------------------------
def cbor_decode(b, i=0):
    ib = b[i]
    major, ai = ib >> 5, ib & 31
    i += 1
    if ai < 24:
        v = ai
    elif ai <= 27:
        n = 1 << (ai - 24)
        v = int.from_bytes(b[i:i + n], "big")
        i += n
    else:
        raise ValueError("indefinite length")
    if major == 0:
        return v, i
    if major == 1:
        return -1 - v, i
    if major in (2, 3):
        s = b[i:i + v]
        if len(s) != v:
            raise ValueError("truncated string")
        return (bytes(s) if major == 2 else s.decode()), i + v
    if major == 4:
        out = []
        for _ in range(v):
            x, i = cbor_decode(b, i)
            out.append(x)
        return out, i
    if major == 5:
        out = {}
        for _ in range(v):
            k, i = cbor_decode(b, i)
            out[k], i = cbor_decode(b, i)
        return out, i
    if major == 6:
        return cbor_decode(b, i)
    return {20: False, 21: True, 22: None}.get(v, v), i


def _cbor_head(major, v):
    if v < 24:
        return bytes([major << 5 | v])
    for ai, n in ((24, 1), (25, 2), (26, 4), (27, 8)):
        if v < 1 << (8 * n):
            return bytes([major << 5 | ai]) + v.to_bytes(n, "big")
    raise ValueError("too large")


def cbor_encode(x):
    """CTAP2 canonical CBOR: map keys sorted by length, then bytewise."""
    if isinstance(x, bool):
        return b"\xf5" if x else b"\xf4"
    if isinstance(x, int):
        return _cbor_head(0, x) if x >= 0 else _cbor_head(1, -1 - x)
    if isinstance(x, bytes):
        return _cbor_head(2, len(x)) + x
    if isinstance(x, str):
        s = x.encode()
        return _cbor_head(3, len(s)) + s
    if isinstance(x, list):
        return _cbor_head(4, len(x)) + b"".join(cbor_encode(v) for v in x)
    if isinstance(x, dict):
        items = sorted((cbor_encode(k), cbor_encode(v)) for k, v in x.items())
        items.sort(key=lambda kv: (len(kv[0]), kv[0]))
        return _cbor_head(5, len(x)) + b"".join(k + v for k, v in items)
    raise TypeError(type(x))


def ctap2(key, cmd, params=None, timeout=5.0, on_keepalive=None):
    req = bytes([cmd]) + (cbor_encode(params) if params is not None else b"")
    resp = key.call(CMD_CBOR, req, timeout=timeout, on_keepalive=on_keepalive)
    if resp[0]:
        raise CtapError(resp[0])
    return cbor_decode(resp, 1)[0] if len(resp) > 1 else None, len(resp)


class CtapError(KeyFailure):
    def __init__(self, status):
        self.status = status
        super().__init__(f"status 0x{status:02x} ({CTAP_STATUS.get(status, '?')})")


# --- algorithms ------------------------------------------------------------------
# COSE value -> (name, ML-DSA level or None, composite?). The composite values
# are provisional (draft-ietf-jose-pq-composite-sigs): override like the
# firmware's KGFIDO_COSE_MLDSA44_ES256 / _65_ES256.
COSE_ES256, COSE_MLDSA44, COSE_MLDSA65 = -7, -48, -49
COSE_MLDSA44_ES256 = int(os.environ.get("KGFIDO_COSE_MLDSA44_ES256", "-54"))
COSE_MLDSA65_ES256 = int(os.environ.get("KGFIDO_COSE_MLDSA65_ES256", "-55"))
ALGS = {
    COSE_ES256: ("ES256", None, False),
    COSE_MLDSA44: ("ML-DSA-44", 44, False),
    COSE_MLDSA65: ("ML-DSA-65", 65, False),
    COSE_MLDSA44_ES256: ("ML-DSA-44-ES256", 44, True),
    COSE_MLDSA65_ES256: ("ML-DSA-65-ES256", 65, True),
}
# Credential key types of the firmware (credalg.h), for KG_SELFTEST.
SELFTEST_TYPES = {1: COSE_ES256, 2: COSE_MLDSA44, 3: COSE_MLDSA65,
                  4: COSE_MLDSA44_ES256, 5: COSE_MLDSA65_ES256}
ALG_ALIASES = {"es256": COSE_ES256, "mldsa44": COSE_MLDSA44, "mldsa65": COSE_MLDSA65,
               "mldsa44-es256": COSE_MLDSA44_ES256, "mldsa65-es256": COSE_MLDSA65_ES256}
MLDSA_PK = {44: 1312, 65: 1952}
MLDSA_SIG = {44: 2420, 65: 3309}
COMPOSITE_PREFIX = b"CompositeAlgorithmSignatures2025"
COMPOSITE_LABEL = {44: b"COMPSIG-MLDSA44-ECDSA-P256-SHA256",
                   65: b"COMPSIG-MLDSA65-ECDSA-P256-SHA512"}


def alg_name(alg):
    return ALGS.get(alg, (str(alg),))[0]


class Verifier:
    """ES256 and ML-DSA signature checks on the PC, with the openssl command
    (ML-DSA needs 3.5+) or liboqs-python."""
    MLDSA_OID = {44: bytes.fromhex("060960864801650304031" + "1"),
                 65: bytes.fromhex("060960864801650304031" + "2")}
    P256_SPKI = bytes.fromhex("3059301306072a8648ce3d020106082a8648ce3d030107034200")

    def __init__(self):
        self.openssl = shutil.which("openssl")
        self.oqs = None
        self.openssl_mldsa = False
        if self.openssl:
            r = subprocess.run([self.openssl, "list", "-signature-algorithms"],
                               capture_output=True, text=True)
            self.openssl_mldsa = "ML-DSA-65" in r.stdout
        if not self.openssl_mldsa:
            try:
                import oqs  # liboqs-python
                self.oqs = oqs
            except ImportError:
                pass
        if not self.openssl:
            raise KeyFailure("the openssl command is needed to check signatures")

    def backend(self):
        return ("openssl" if self.openssl_mldsa else "liboqs-python" if self.oqs else
                "openssl (no ML-DSA: install OpenSSL 3.5+ or liboqs-python)")

    def _openssl_verify(self, spki, msg, sig, extra):
        with tempfile.TemporaryDirectory() as d:
            for name, data in (("pk.der", spki), ("m", msg), ("s", sig)):
                with open(os.path.join(d, name), "wb") as f:
                    f.write(data)
            r = subprocess.run([self.openssl, "pkeyutl", "-verify", "-pubin", "-keyform", "DER",
                                "-inkey", os.path.join(d, "pk.der"), "-rawin",
                                "-in", os.path.join(d, "m"), "-sigfile", os.path.join(d, "s")]
                               + extra, capture_output=True, text=True)
            return r.returncode == 0 and "Verified Successfully" in r.stdout

    def es256(self, x, y, msg, sig):
        return self._openssl_verify(self.P256_SPKI + b"\x04" + x + y, msg, sig,
                                    ["-digest", "sha256"])

    @staticmethod
    def _der(tag, body):
        n = len(body)
        if n < 128:
            return bytes([tag, n]) + body
        nb = (n.bit_length() + 7) // 8
        return bytes([tag, 0x80 | nb]) + n.to_bytes(nb, "big") + body

    def mldsa(self, level, pk, msg, sig, ctx=b""):
        if len(pk) != MLDSA_PK[level] or len(sig) != MLDSA_SIG[level]:
            return False
        if self.openssl_mldsa:
            spki = self._der(0x30, self._der(0x30, self.MLDSA_OID[level]) +
                             self._der(0x03, b"\x00" + pk))
            extra = ["-pkeyopt", "hexcontext-string:" + ctx.hex()] if ctx else []
            return self._openssl_verify(spki, msg, sig, extra)
        if self.oqs:
            with self.oqs.Signature(f"ML-DSA-{level}") as v:
                if ctx:
                    return v.verify_with_ctx_str(msg, sig, ctx, pk)
                return v.verify(msg, sig, pk)
        raise KeyFailure("no ML-DSA verifier: install OpenSSL 3.5+ or liboqs-python")

    def verify(self, alg, pub, msg, sig):
        """pub: the raw public key as KG_SELFTEST gives it (04|x|y, the ML-DSA
        key, or their concatenation for composite)."""
        name, level, composite = ALGS[alg]
        if level is None:
            return len(pub) == 65 and self.es256(pub[1:33], pub[33:65], msg, sig)
        if not composite:
            return self.mldsa(level, pub, msg, sig)
        # RFC 10073 3.3 with an empty application context.
        mpk, ec = pub[:MLDSA_PK[level]], pub[MLDSA_PK[level]:]
        msig, esig = sig[:MLDSA_SIG[level]], sig[MLDSA_SIG[level]:]
        if len(ec) != 65 or ec[0] != 4 or not esig:
            return False
        ph = hashlib.sha256(msg).digest() if level == 44 else hashlib.sha512(msg).digest()
        label = COMPOSITE_LABEL[level]
        mp = COMPOSITE_PREFIX + label + b"\x00" + ph
        return self.mldsa(level, mpk, mp, msig, ctx=label) and self.es256(ec[1:33], ec[33:], mp, esig)


def cose_pub(cose):
    """(alg, raw public key) of a COSE_Key: EC2 P-256 -> 04|x|y, AKP -> pub."""
    alg, kty = cose.get(3), cose.get(1)
    if kty == 2 and cose.get(-1) == 1:
        x, y = cose.get(-2), cose.get(-3)
        if not (isinstance(x, bytes) and isinstance(y, bytes) and len(x) == len(y) == 32):
            raise KeyFailure("bad EC2 COSE_Key")
        return alg, b"\x04" + x + y
    if kty == 7 and isinstance(cose.get(-1), bytes):  # AKP (RFC 9964)
        return alg, cose[-1]
    raise KeyFailure(f"unexpected COSE_Key {sorted(cose)} (kty {kty})")


def parse_auth_data(ad):
    if len(ad) < 37:
        raise KeyFailure("authData too short")
    out = {"rp_id_hash": ad[:32], "flags": ad[32], "counter": int.from_bytes(ad[33:37], "big")}
    if ad[32] & 0x40:
        n = int.from_bytes(ad[53:55], "big")
        out["aaguid"], out["cred_id"] = ad[37:53], ad[55:55 + n]
        cose, end = cbor_decode(ad, 55 + n)
        if end != len(ad):
            raise KeyFailure(f"{len(ad) - end} bytes after the COSE_Key in authData")
        out["cose"] = cose
    elif len(ad) != 37:
        raise KeyFailure("authData has extra bytes")
    return out


# --- commands ------------------------------------------------------------------
def touch_hint(status):
    if status == KEEPALIVE_UPNEEDED and not touch_hint.shown:
        print("hold a finger on the gold contacts on the card edge for 3 s (all LEDs lit)...",
              flush=True)
        touch_hint.shown = True


touch_hint.shown = False


def get_info(key):
    info, _ = ctap2(key, 0x04)
    return info


def cmd_info(key, _args):
    print(key.call(KG_INFO).decode())
    info = get_info(key)
    names = {1: "versions", 2: "extensions", 3: "aaguid", 4: "options", 5: "maxMsgSize",
             6: "pinProtocols", 10: "algorithms"}
    for k, v in info.items():
        if isinstance(v, bytes):
            v = v.hex()
        if k == 10:
            v = ", ".join(f"{alg_name(a.get('alg'))} ({a.get('alg')})" for a in v)
        print(f"  {names.get(k, k)}: {v}")


def cmd_wink(key, _args):
    key.call(CMD_WINK)


def read_touch(key):
    r = key.call(KG_TOUCH)
    pins = []
    for i in range(r[1]):
        q = r[2 + 7 * i: 9 + 7 * i]
        pins.append((q[0], int.from_bytes(q[1:3], "little"), int.from_bytes(q[3:5], "little"),
                     int.from_bytes(q[5:7], "little")))
    return bool(r[0]), pins


def cmd_touch(key, args):
    while True:
        touched, pins = read_touch(key)
        line = "  ".join(f"gpio{g}: raw={raw:5d} base={base:5d} (+{thr})" for g, raw, base, thr in pins)
        print(("TOUCH " if touched else "      ") + line, flush=True)
        if not args.watch:
            return
        time.sleep(0.1)


def cmd_bootsel(key, args):
    print("every credential, the PIN and the master secret will be erased")
    # The byte selects "wipe" on firmware built before keep mode was dropped.
    st = key.call(KG_BOOTSEL, b"\x01", timeout=40.0, on_keepalive=touch_hint)[0]
    if st:
        raise KeyFailure("bootsel refused: " + CTAP_STATUS.get(st, hex(st)))
    print("credentials erased; rebooting into the UF2 bootloader")


def selected_algs(args, available):
    if not args.alg:
        return [a for a in ALGS if a in available]
    out = []
    for s in args.alg.split(","):
        s = s.strip().lower()
        a = ALG_ALIASES.get(s)
        if a is None:
            try:
                a = int(s)
            except ValueError:
                raise KeyFailure(f"unknown algorithm {s!r} ({', '.join(ALG_ALIASES)} or a COSE value)")
        out.append(a)
    return out


class Report:
    def __init__(self):
        self.failed = []

    def check(self, what, ok, detail=""):
        print(f"  {'ok  ' if ok else 'FAIL'} {what}" + (f": {detail}" if detail else ""), flush=True)
        if not ok:
            self.failed.append(what)
        return ok

    def done(self):
        if self.failed:
            print(f"{len(self.failed)} check(s) FAILED: " + "; ".join(self.failed))
            return False
        print("all checks passed")
        return True


def cmd_selftest(key, args):
    v = Verifier()
    rep = Report()
    msg = args.message.encode()
    print(f"KG_SELFTEST, message {len(msg)} bytes, verifier: {v.backend()}")
    wanted = None if not args.alg else set(selected_algs(args, ALGS))
    for t, alg in SELFTEST_TYPES.items():
        if wanted is not None and alg not in wanted:
            continue
        try:
            r = key.call(KG_SELFTEST, bytes([t]) + msg, timeout=20.0)
        except KeyFailure as e:
            if "invalid command" in str(e):
                raise KeyFailure("this firmware has no KG_SELFTEST (example/004 only)")
            raise
        if r[0] == 0x26:
            print(f"  --   {alg_name(alg)}: not in this build")
            continue
        if r[0] or len(r) < 36:
            rep.check(alg_name(alg), False, f"status 0x{r[0]:02x}")
            continue
        (verified, pub_us, sign_us, ver_us, stack_used, stack_size, arena_used, arena_size,
         pk_len, sig_len) = struct.unpack("<xxB x IIIIIII HH", r[:36])
        pk, sig = r[36:36 + pk_len], r[36 + pk_len:36 + pk_len + sig_len]
        ok_pc = v.verify(alg, pk, msg, sig)
        stack = f"stack {stack_used}/{stack_size}" if stack_size else "stack n/a"
        rep.check(f"{alg_name(alg):16s} pk {pk_len:4d} B, sig {sig_len:4d} B", verified and ok_pc,
                  f"key {pub_us / 1000:6.1f} ms, sign {sign_us / 1000:6.1f} ms, verify "
                  f"{ver_us / 1000:6.1f} ms; device {'ok' if verified else 'FAILED'}, "
                  f"PC {'ok' if ok_pc else 'FAILED'}; {stack}, arena {arena_used}/{arena_size}")
    if not rep.done():
        raise KeyFailure("selftest failed")


# KG_BENCH (bench.h)
BENCH_HDR, BENCH_REC, BENCH_ITERS_MAX, BENCH_CANCELLED = 24, 18, 400, 0x01
# Expected ML-DSA rejection-sampling attempts per signature (FIPS 204 Table 1).
MLDSA_EXPECTED_ATTEMPTS = {44: 4.25, 65: 5.1}


def bench_call(key, t, n, msg_len, first):
    """One KG_BENCH request; on Ctrl-C, CANCEL it and return what was done."""
    req = struct.pack("<BHHI", t, n, msg_len, first)
    interrupted = False
    try:
        r = key.call(KG_BENCH, req, timeout=10.0 + 5.0 * n)
    except KeyboardInterrupt:
        if isinstance(key, Simulator):
            raise
        interrupted = True
        key.send(CMD_CANCEL, b"")
        r = key.recv(30.0)
    if r[0] == 0x26:
        return None, interrupted
    if r[0] or len(r) < BENCH_HDR:
        raise KeyFailure(f"KG_BENCH: status 0x{r[0]:02x} ({CTAP_STATUS.get(r[0], '?')})")
    flags, clk, stack, arena, pk_len, sig_len = struct.unpack("<xxBxxxxxIIIHH", r[:BENCH_HDR])
    recs = [struct.unpack("<IIIIBB", r[i:i + BENCH_REC])
            for i in range(BENCH_HDR, len(r) - BENCH_REC + 1, BENCH_REC)]
    info = {"clk": clk, "stack": stack, "arena": arena, "pk": pk_len, "sig": sig_len}
    return (info, recs), interrupted or bool(flags & BENCH_CANCELLED)


def stats_us(values):
    v = sorted(values)
    n = len(v)
    mean = sum(v) / n
    sd = (sum((x - mean) ** 2 for x in v) / (n - 1)) ** 0.5 if n > 1 else 0.0
    pct = lambda q: v[min(n - 1, int(round(q * (n - 1))))]
    return {"min": v[0], "median": pct(0.5), "mean": mean, "p95": pct(0.95), "max": v[-1], "sd": sd}


def cmd_bench(key, args):
    wanted = None if not args.alg else set(selected_algs(args, ALGS))
    if args.n < 1:
        raise KeyFailure("-n must be at least 1")
    if not 0 <= args.msg_len <= 1024:
        raise KeyFailure("--msg-len must be 0-1024")
    chunk = max(1, min(args.chunk, BENCH_ITERS_MAX))
    target = "host simulator (PC timings)" if isinstance(key, Simulator) else "key"
    print(f"KG_BENCH on the {target}: {args.n} runs per algorithm, message {args.msg_len} bytes"
          f" (a new public test key and message every run; Ctrl-C stops early)")
    csv = open(args.csv, "w") if args.csv else None
    if csv:
        csv.write("alg,run,keygen_us,expand_us,sign_us,verify_us,attempts,verified\n")
    summary, stopped, clk = [], False, 0
    try:
        for t, alg in SELFTEST_TYPES.items():
            if stopped or (wanted is not None and alg not in wanted):
                continue
            name = alg_name(alg)
            recs, info, t0 = [], None, time.monotonic()
            while len(recs) < args.n and not stopped:
                n = min(chunk, args.n - len(recs))
                try:
                    res, stopped = bench_call(key, t, n, args.msg_len, len(recs))
                except KeyFailure as e:
                    if "invalid command" in str(e):
                        raise KeyFailure("this firmware has no KG_BENCH (example/004 only)")
                    raise
                if res is None:
                    break
                info, got = res
                recs += got
                if not got and not stopped:
                    raise KeyFailure("KG_BENCH returned no runs")
                if sys.stdout.isatty():
                    print(f"\r  {name:16s} {len(recs):5d}/{args.n}", end="", flush=True)
            if info is None:
                print(f"  --   {name}: not in this build")
                continue
            print(f"\r  {name:16s} {len(recs):5d} runs in {time.monotonic() - t0:6.1f} s"
                  + ("  (stopped)" if stopped else ""))
            if not recs:
                continue
            clk = info["clk"]
            if csv:
                for i, r in enumerate(recs):
                    csv.write(f"{name},{i}," + ",".join(str(x) for x in r) + "\n")
            summary.append((alg, info, recs))
    finally:
        if csv:
            csv.close()
    if not summary:
        raise KeyFailure("nothing was measured")

    mhz = clk / 1e6
    print()
    print(f"times in ms{f' (clk_sys {mhz:.0f} MHz)' if clk else ''}; "
          "sign includes rebuilding the ML-DSA secret key from its seed (expand)")
    head = f"  {'algorithm':16s} {'op':7s} {'median':>8s} {'mean':>8s} {'min':>8s} " \
           f"{'p95':>8s} {'max':>8s} {'sd':>7s} {'ops/s':>7s}"
    if clk:
        head += f" {'Mcycles':>8s}"
    print(head)
    bad = 0
    for alg, info, recs in summary:
        name = alg_name(alg)
        level = ALGS[alg][1]
        cols = [("keygen", 0), ("sign", 2), ("expand", 1), ("verify", 3)]
        for op, i in cols:
            if op == "expand" and not level:
                continue
            s = stats_us([r[i] for r in recs])
            line = (f"  {name if op == 'keygen' else '':16s} {op:7s} " +
                    " ".join(f"{s[k] / 1000:8.2f}" for k in ("median", "mean", "min", "p95", "max")) +
                    f" {s['sd'] / 1000:7.2f} {1e6 / s['mean'] if s['mean'] else 0:7.1f}")
            if clk:
                line += f" {s['mean'] * mhz / 1e6:8.2f}"
            print(line)
        notes = [f"pk {info['pk']} B, sig {info['sig']} B"]
        if level:
            att = [r[4] for r in recs]
            hist = {}
            for a in att:
                hist[a] = hist.get(a, 0) + 1
            notes.append(f"attempts mean {sum(att) / len(att):.2f} (expected "
                         f"{MLDSA_EXPECTED_ATTEMPTS[level]}), max {max(att)}")
            if args.hist:
                notes.append("histogram " + " ".join(f"{k}:{hist[k]}" for k in sorted(hist)))
        failed = sum(1 for r in recs if not r[5])
        bad += failed
        notes.append("verified all" if not failed else f"VERIFY FAILED {failed}/{len(recs)}")
        print(f"  {'':16s} {'':7s} " + "; ".join(notes))
    last = summary[-1][1]
    if last["stack"] or last["arena"]:
        stack = f"stack {last['stack']} B" if last["stack"] else "stack n/a"
        print(f"peak RAM: {stack}, ML-DSA arena {last['arena']} B")
    if args.csv:
        print(f"every run: {os.path.abspath(args.csv)}")
    if bad:
        raise KeyFailure(f"{bad} signatures failed verification on the key")


class Keepalives:
    """Counts KEEPALIVE(PROCESSING) and shows the touch hint on UPNEEDED."""

    def __init__(self):
        self.processing = 0
        self.hinted = False

    def __call__(self, status):
        if status == KEEPALIVE_PROCESSING:
            self.processing += 1
        elif status == KEEPALIVE_UPNEEDED and not self.hinted:
            print("    touch the gold contacts on the card edge (LED1 blinking)...", flush=True)
            self.hinted = True


def make_credential(key, rp, alg_list, rk=False, exclude=None, user=None):
    cdh = os.urandom(32)
    user = user or {"id": os.urandom(16), "name": "kgfido-test", "displayName": "kgfido test"}
    params = {1: cdh, 2: {"id": rp, "name": "kgfido test"}, 3: user,
              4: [{"alg": a, "type": "public-key"} for a in alg_list]}
    if exclude:
        params[5] = [{"id": c, "type": "public-key"} for c in exclude]
    if rk:
        params[7] = {"rk": True}
    ka = Keepalives()
    t0 = time.monotonic()
    resp, size = ctap2(key, 0x01, params, timeout=45.0, on_keepalive=ka)
    return cdh, resp, size, ka, time.monotonic() - t0


def get_assertion(key, rp, cred_ids=None, up=False):
    cdh = os.urandom(32)
    params = {1: rp, 2: cdh, 5: {"up": up}}
    if cred_ids:
        params[3] = [{"id": c, "type": "public-key"} for c in cred_ids]
    ka = Keepalives()
    t0 = time.monotonic()
    resp, size = ctap2(key, 0x02, params, timeout=45.0, on_keepalive=ka)
    return cdh, resp, size, ka, time.monotonic() - t0


def check_credential(rep, v, alg, rp, cdh, resp, size, ka, secs, attest_cert=None):
    name = alg_name(alg)
    fmt, ad_raw, att = resp.get(1), resp.get(2), resp.get(3)
    ad = parse_auth_data(ad_raw)
    rep.check(f"{name} makeCredential response", fmt == "packed",
              f"{size} B in {secs:.1f} s, fmt {fmt}, keepalive(processing) x{ka.processing}")
    rep.check(f"{name} rpIdHash and flags", ad["rp_id_hash"] == hashlib.sha256(rp.encode()).digest()
              and ad["flags"] & 0x41 == 0x41, f"flags 0x{ad['flags']:02x}")
    calg, pub = cose_pub(ad["cose"])
    rep.check(f"{name} credential public key", calg == alg,
              f"COSE alg {calg}, kty {ad['cose'].get(1)}, {len(pub)} B; credential ID {len(ad['cred_id'])} B")
    msg = ad_raw + cdh
    if "x5c" in att:
        ok = verify_batch_attestation(v, att, msg)
        rep.check(f"{name} packed batch attestation (ES256, x5c)", ok and att.get("alg") == COSE_ES256)
    else:
        rep.check(f"{name} packed self attestation", att.get("alg") == alg and v.verify(alg, pub, msg, att.get("sig", b"")),
                  f"alg {att.get('alg')}, sig {len(att.get('sig', b''))} B")
    return ad["cred_id"], pub, ad["counter"]


def verify_batch_attestation(v, att, msg):
    with tempfile.TemporaryDirectory() as d:
        cert = os.path.join(d, "c.der")
        with open(cert, "wb") as f:
            f.write(att["x5c"][0])
        r = subprocess.run([v.openssl, "x509", "-inform", "DER", "-in", cert, "-noout", "-pubkey"],
                           capture_output=True, text=True)
        if r.returncode:
            return False
        pem = os.path.join(d, "p.pem")
        with open(pem, "w") as f:
            f.write(r.stdout)
        for name, data in (("m", msg), ("s", att["sig"])):
            with open(os.path.join(d, name), "wb") as f:
                f.write(data)
        r = subprocess.run([v.openssl, "pkeyutl", "-verify", "-pubin", "-inkey", pem, "-rawin",
                            "-digest", "sha256", "-in", os.path.join(d, "m"),
                            "-sigfile", os.path.join(d, "s")], capture_output=True, text=True)
        return r.returncode == 0


def check_assertion(rep, v, alg, pub, cred_id, last_counter, cdh, resp, size, ka, secs, up, what):
    name = alg_name(alg)
    ad = parse_auth_data(resp[2])
    sig = resp[3]
    rep.check(f"{name} {what}", resp[1]["id"] == cred_id and ad["counter"] > last_counter
              and bool(ad["flags"] & 1) == up,
              f"{size} B in {secs:.1f} s, counter {ad['counter']}, flags 0x{ad['flags']:02x}, "
              f"keepalive(processing) x{ka.processing}")
    rep.check(f"{name} assertion signature", v.verify(alg, pub, resp[2] + cdh, sig), f"{len(sig)} B")
    return ad["counter"], resp


def expect_status(rep, what, status, fn):
    try:
        fn()
    except CtapError as e:
        return rep.check(what, e.status == status, f"0x{e.status:02x} {CTAP_STATUS.get(e.status, '')}")
    return rep.check(what, False, "succeeded")


def cmd_test(key, args):
    sim = isinstance(key, Simulator)
    v = Verifier()
    rep = Report()
    rp = args.rp
    print(f"verifier: {v.backend()}" + ("; host simulator: every touch is given" if sim else ""))

    print("getInfo")
    info = get_info(key)
    algs = [a.get("alg") for a in info.get(10, [])]
    rep.check("versions", "FIDO_2_0" in info.get(1, []), str(info.get(1)))
    rep.check("maxMsgSize", info.get(5, 0) >= 7609, str(info.get(5)))
    rep.check("algorithms", COSE_ES256 in algs and (COSE_MLDSA44 in algs or COSE_MLDSA65 in algs),
              ", ".join(f"{alg_name(a)} ({a})" for a in algs))
    if info.get(4, {}).get("clientPin"):
        raise KeyFailure("a PIN is set on this key: makeCredential would need it (not supported here)")

    print("unsupported algorithm (no touch)")
    expect_status(rep, "pubKeyCredParams [EdDSA] -> CTAP2_ERR_UNSUPPORTED_ALGORITHM", 0x26,
                  lambda: make_credential(key, rp, [-8]))

    rk = args.rk or sim
    batch = False
    for alg in selected_algs(args, algs):
        name = alg_name(alg)
        print(f"{name} ({alg})")
        if alg not in algs:
            rep.check(f"{name} offered in getInfo", False)
            continue
        cdh, resp, size, ka, secs = make_credential(key, rp, [alg], rk=rk)
        batch = "x5c" in resp.get(3, {})
        cred_id, pub, counter = check_credential(rep, v, alg, rp, cdh, resp, size, ka, secs)
        if alg != COSE_ES256 and not sim:
            rep.check(f"{name} KEEPALIVE(PROCESSING) while signing", ka.processing > 0)
        cdh, resp, size, ka, secs = get_assertion(key, rp, [cred_id], up=args.up)
        counter, _ = check_assertion(rep, v, alg, pub, cred_id, counter, cdh, resp, size, ka, secs,
                                     args.up, f"getAssertion (allowList, up={args.up})")
        if rk:
            cdh, resp, size, ka, secs = get_assertion(key, rp, None, up=args.up)
            counter, r = check_assertion(rep, v, alg, pub, cred_id, counter, cdh, resp, size, ka,
                                         secs, args.up, "getAssertion (resident, no allowList)")
            rep.check(f"{name} resident user entity", "id" in r.get(4, {}))

    if sim or args.full:
        print("RP preference order and excludeList" + ("" if sim else " (2 more touches)"))
        pref = [a for a in (COSE_MLDSA65, COSE_MLDSA44, COSE_ES256) if a in algs]
        cdh, resp, size, ka, secs = make_credential(key, rp, [-8] + pref)
        cred_id, _, _ = check_credential(rep, v, pref[0], rp, cdh, resp, size, ka, secs)
        expect_status(rep, "excludeList with that credential -> CTAP2_ERR_CREDENTIAL_EXCLUDED", 0x19,
                      lambda: make_credential(key, rp, [COSE_ES256], exclude=[cred_id]))
        expect_status(rep, "allowList for another RP -> CTAP2_ERR_NO_CREDENTIALS", 0x2E,
                      lambda: get_assertion(key, "other." + rp, [cred_id]))
    if sim:
        # After 0 keepalives: once the public key is made. After 1: inside
        # ML-DSA signing (self attestation signs with the credential's key;
        # batch attestation signs with ES256, so that one has no ML-DSA step).
        alg = COSE_MLDSA65 if COSE_MLDSA65 in algs else COSE_MLDSA44
        for after, where in ((0, "after the public key"), (1, "during ML-DSA signing")):
            if after and batch:
                continue
            print(f"CANCEL {where} (simulator)")
            rk_before = key.call(KG_INFO).decode().split("rk=")[1].split()[0]
            key.cancel_after(after)
            expect_status(rep, f"{alg_name(alg)} makeCredential (rk) cancelled -> CTAP2_ERR_KEEPALIVE_CANCEL",
                          0x2D, lambda: make_credential(key, rp, [alg], rk=True,
                                                        user={"id": b"cancelled", "name": "c"}))
            rk_after = key.call(KG_INFO).decode().split("rk=")[1].split()[0]
            rep.check("nothing stored by the cancelled makeCredential", rk_before == rk_after,
                      f"rk {rk_before} -> {rk_after}")
        print(key.call(KG_INFO).decode())
    if not rep.done():
        raise KeyFailure("test failed")


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--device", help="hidraw node (default: the first key found)")
    p.add_argument("--sim", metavar="PATH", help="talk to example/004's host simulator instead")
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("list")
    sub.add_parser("info")
    sub.add_parser("wink")
    t = sub.add_parser("touch")
    t.add_argument("--watch", action="store_true", help="keep printing (Ctrl-C to stop)")
    sub.add_parser("bootsel")
    s = sub.add_parser("selftest", help="KG_SELFTEST: every algorithm with a public test key")
    s.add_argument("--alg", help="comma-separated: " + ", ".join(ALG_ALIASES) + " or COSE values")
    s.add_argument("--message", default="KagigataDisk PQC self test", help="message to sign")
    b = sub.add_parser("bench", help="KG_BENCH: time key generation, signing and verification")
    b.add_argument("--alg", help="comma-separated: " + ", ".join(ALG_ALIASES) + " or COSE values")
    b.add_argument("-n", type=int, default=100, help="runs per algorithm (default 100)")
    b.add_argument("--msg-len", type=int, default=69,
                   help="bytes signed (default 69: authenticatorData 37 + clientDataHash 32)")
    b.add_argument("--chunk", type=int, default=25, help="runs per request (1-400, default 25)")
    b.add_argument("--hist", action="store_true", help="also the ML-DSA attempts histogram")
    b.add_argument("--csv", metavar="FILE", help="write every run to FILE")
    t = sub.add_parser("test", help="makeCredential -> getAssertion -> verify, per algorithm")
    t.add_argument("--alg", help="comma-separated: " + ", ".join(ALG_ALIASES) + " or COSE values")
    t.add_argument("--rp", default="kgfido.test", help="RP ID used for the test credentials")
    t.add_argument("--rk", action="store_true",
                   help="discoverable credentials: they stay on the key (one slot per algorithm)")
    t.add_argument("--up", action="store_true", help="getAssertion with a touch too")
    t.add_argument("--full", action="store_true",
                   help="also RP preference order and excludeList (2 more touches)")
    args = p.parse_args()

    if args.sim:
        devices, path = [], args.sim
    else:
        devices = find_devices()
        path = args.device or (devices[0] if devices else None)
    if args.cmd == "list":
        print("\n".join(devices) if devices else f"no {VID:04x}:{PID:04x} FIDO key found")
        return 0 if devices else 1
    if not path:
        print(f"no {VID:04x}:{PID:04x} FIDO key found (firmware not running?)", file=sys.stderr)
        return 1
    commands = {"info": cmd_info, "wink": cmd_wink, "touch": cmd_touch, "bootsel": cmd_bootsel,
                "selftest": cmd_selftest, "bench": cmd_bench, "test": cmd_test}
    try:
        key = Simulator(path) if args.sim else Ctaphid(path)
        try:
            commands[args.cmd](key, args)
        finally:
            key.close()
    except KeyFailure as e:
        print(f"{path}: {e}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        return 130
    return 0


if __name__ == "__main__":
    sys.exit(main())
