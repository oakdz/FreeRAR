#!/usr/bin/env python3
"""Independent reference implementation for cross-checking FreeRAR's encrypted ZIP support.

Uses only the Python standard library for ZIP/ZipCrypto and `cryptography` for AES
(WinZip AE-2 / AES-256-CTR).  Not part of the shipped program; used by the test suite.

Commands:
  verify-aes      <zip> <password>                  verify an AES-encrypted ZIP independently
  verify-zipcrypto <zip> <password>                 decrypt with Python's zipfile module
  make-aes        <out.zip> <password> name=text... write an AES-256 encrypted ZIP
  make-zipcrypto  <out.zip> <password> name=text... write a ZipCrypto encrypted ZIP
"""
import hashlib
import hmac
import os
import struct
import sys
import zipfile
import zlib

# ---- ZIP crypto primitives -------------------------------------------------

_CRC_TABLE = []
for _i in range(256):
    _c = _i
    for _ in range(8):
        _c = (0xEDB88320 ^ (_c >> 1)) if (_c & 1) else (_c >> 1)
    _CRC_TABLE.append(_c)


def _crc_byte(crc, b):
    return _CRC_TABLE[(crc ^ b) & 0xFF] ^ (crc >> 8)


class ZipCrypto:
    def __init__(self, password: bytes):
        self.k0, self.k1, self.k2 = 0x12345678, 0x23456789, 0x34567890
        for c in password:
            self.update(c)

    def update(self, c):
        self.k0 = _crc_byte(self.k0, c)
        self.k1 = ((self.k1 + (self.k0 & 0xFF)) * 134775813 + 1) & 0xFFFFFFFF
        self.k2 = _crc_byte(self.k2, (self.k1 >> 24) & 0xFF)

    def keystream(self):
        t = (self.k2 | 2) & 0xFFFF
        return ((t * (t ^ 1)) >> 8) & 0xFF

    def encrypt_byte(self, p):
        c = p ^ self.keystream()
        self.update(p)
        return c

    def decrypt_byte(self, c):
        p = c ^ self.keystream()
        self.update(p)
        return p


def _aes_ctr(data: bytes, key: bytes) -> bytes:
    """AES-CTR with 128-bit little-endian counter starting at 1 (WinZip AES)."""
    from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

    if not data:
        return b""
    nblocks = (len(data) + 15) // 16
    counters = b"".join((i + 1).to_bytes(16, "little") for i in range(nblocks))
    enc = Cipher(algorithms.AES(key), modes.ECB()).encryptor()
    stream = enc.update(counters) + enc.finalize()
    return bytes(a ^ b for a, b in zip(data, stream))


def _derive(password: bytes, salt: bytes, key_len: int):
    dk = hashlib.pbkdf2_hmac("sha1", password, salt, 1000, 2 * key_len + 2)
    return dk[:key_len], dk[key_len:2 * key_len], dk[2 * key_len:2 * key_len + 2]


def _deflate(data: bytes, level=6) -> bytes:
    c = zlib.compressobj(level, zlib.DEFLATED, -15)
    return c.compress(data) + c.flush()


def _inflate(data: bytes) -> bytes:
    return zlib.decompress(data, -15)


# ---- Readers ---------------------------------------------------------------


def iter_central(path):
    raw = open(path, "rb").read()
    idx = raw.rfind(b"PK\x05\x06")
    if idx < 0:
        raise ValueError("no EOCD")
    _, _, _, _, total, cd_size, cd_off, _ = struct.unpack_from("<IHHHHIIH", raw, idx)
    pos = cd_off
    out = []
    for _ in range(total):
        if raw[pos:pos + 4] != b"PK\x01\x02":
            raise ValueError("bad central directory")
        (vmade, vneed, flags, method, mtime, mdate, crc, comp, uncomp, nlen, elen, clen,
         dstart, iattr, eattr, loff) = struct.unpack_from("<HHHHHHIIIHHHHHII", raw, pos + 4)
        name = raw[pos + 46:pos + 46 + nlen].decode("utf-8" if flags & 0x800 else "cp437")
        extra = raw[pos + 46 + nlen:pos + 46 + nlen + elen]
        out.append(dict(name=name, flags=flags, method=method, crc=crc, comp=comp, uncomp=uncomp,
                        local=loff, extra=extra, eattr=eattr, vneed=vneed))
        pos += 46 + nlen + elen + clen
    return raw, out


def _aes_info(entry):
    extra = entry["extra"]
    i = 0
    while i + 4 <= len(extra):
        eid, sz = struct.unpack_from("<HH", extra, i)
        if eid == 0x9901:
            ver, vendor, strength, method = struct.unpack_from("<H2sBH", extra, i + 4)
            return ver, vendor, strength, method
        i += 4 + sz
    raise ValueError("no AES extra field")


def verify_aes(path, password):
    raw, entries = iter_central(path)
    pw = password.encode()
    checked = 0
    for e in entries:
        if not (e["flags"] & 1):
            continue
        if e["method"] != 99:
            raise ValueError("encrypted entry without AES method 99")
        ver, vendor, strength, method = _aes_info(e)
        if vendor != b"AE" or strength != 3:
            raise ValueError("unexpected AES parameters")
        key_len, salt_len = 32, 16
        data_off = e["local"] + 30 + struct.unpack_from("<H", raw, e["local"] + 26)[0] + \
            struct.unpack_from("<H", raw, e["local"] + 28)[0]
        payload = raw[data_off:data_off + e["comp"]]
        salt = payload[:salt_len]
        verifier = payload[salt_len:salt_len + 2]
        ct = payload[salt_len + 2:-10]
        tag = payload[-10:]
        key, mackey, expect_ver = _derive(pw, salt, key_len)
        if verifier != expect_ver:
            raise ValueError("password verification failed")
        expect_tag = hmac.new(mackey, ct, hashlib.sha1).digest()[:10]
        if not hmac.compare_digest(tag, expect_tag):
            raise ValueError("HMAC mismatch for %s" % e["name"])
        comp = _aes_ctr(ct, key)
        if method == 8:
            data = _inflate(comp)
        elif method == 0:
            data = comp
        else:
            raise ValueError("unsupported method %d" % method)
        if len(data) != e["uncomp"]:
            raise ValueError("size mismatch")
        if e["crc"] != 0 and (zlib.crc32(data) & 0xFFFFFFFF) != e["crc"]:
            raise ValueError("CRC mismatch")
        checked += 1
    if checked == 0:
        raise ValueError("no encrypted entries found")
    print("reference AES verification OK: %d encrypted entries" % checked)


def verify_zipcrypto(path, password):
    z = zipfile.ZipFile(path)
    count = 0
    for info in z.infolist():
        if info.is_dir():
            continue
        data = z.read(info.filename, pwd=password.encode())
        assert len(data) == info.file_size
        count += 1
    if count == 0:
        raise ValueError("no files found")
    print("python zipfile ZipCrypto verification OK: %d files" % count)


# ---- Writers ---------------------------------------------------------------


def _dos_now():
    return 0, 0x21  # 1980-01-01; deterministic


def _write_zip(path, records):
    out = bytearray()
    central = bytearray()
    for r in records:
        off = len(out)
        name_b = r["name"].encode("utf-8")
        out += struct.pack("<IHHHHHIIIHH", 0x04034B50, r["vneed"], r["flags"], r["method"],
                           r["time"], r["date"], r["crc"], r["comp"], r["uncomp"],
                           len(name_b), len(r["extra"]))
        out += name_b + r["extra"] + r["payload"]
        central += struct.pack("<IHHHHHHIIIHHHHHII", 0x02014B50, (3 << 8) | r["vneed"], r["vneed"],
                               r["flags"], r["method"], r["time"], r["date"], r["crc"], r["comp"],
                               r["uncomp"], len(name_b), len(r["extra"]), 0, 0, 0,
                               (0o100644 << 16), off)
        central += name_b + r["extra"]
    cd_off = len(out)
    out += central
    out += struct.pack("<IHHHHIIH", 0x06054B50, 0, 0, len(records), len(records), len(central),
                       cd_off, 0)
    with open(path, "wb") as f:
        f.write(out)


def make_aes(path, password, files):
    pw = password.encode()
    records = []
    for name, text in files:
        data = text.encode()
        comp = _deflate(data)
        crc = zlib.crc32(data) & 0xFFFFFFFF
        salt = os.urandom(16)
        key, mackey, ver = _derive(pw, salt, 32)
        ct = _aes_ctr(comp, key)
        tag = hmac.new(mackey, ct, hashlib.sha1).digest()[:10]
        payload = salt + ver + ct + tag
        extra = struct.pack("<HHH2sBH", 0x9901, 7, 2, b"AE", 3, 8)
        records.append(dict(name=name, vneed=51, flags=0x801, method=99, time=0, date=0x21,
                            crc=0, comp=len(payload), uncomp=len(data), extra=extra, payload=payload))
    _write_zip(path, records)
    print("wrote reference AES zip %s" % path)


def make_zipcrypto(path, password, files):
    pw = password.encode()
    records = []
    for name, text in files:
        data = text.encode()
        comp = _deflate(data)
        crc = zlib.crc32(data) & 0xFFFFFFFF
        cipher = ZipCrypto(pw)
        header = os.urandom(11) + bytes([(crc >> 24) & 0xFF])
        enc = bytearray(cipher.encrypt_byte(b) for b in header)
        enc += bytes(cipher.encrypt_byte(b) for b in comp)
        records.append(dict(name=name, vneed=20, flags=0x801, method=8, time=0, date=0x21,
                            crc=crc, comp=len(enc), uncomp=len(data), extra=b"", payload=bytes(enc)))
    _write_zip(path, records)
    print("wrote reference ZipCrypto zip %s" % path)


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    cmd = argv[1]
    if cmd == "verify-aes":
        verify_aes(argv[2], argv[3])
    elif cmd == "verify-zipcrypto":
        verify_zipcrypto(argv[2], argv[3])
    elif cmd == "make-aes":
        files = [tuple(a.split("=", 1)) for a in argv[4:]]
        make_aes(argv[2], argv[3], files)
    elif cmd == "make-zipcrypto":
        files = [tuple(a.split("=", 1)) for a in argv[4:]]
        make_zipcrypto(argv[2], argv[3], files)
    else:
        print("unknown command")
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
