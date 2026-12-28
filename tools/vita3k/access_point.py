"""Log in to a local stand-in for Spotify's access point, inside Vita3K.

The app starts with the credentials a phone handed over. One access point sends
it to another, which is no refusal of the credentials. It must log in, keep
the reusable ones of the welcome packet instead, and log in with those after a
lost link. Run after tools/linux-build.sh dev. Nothing leaves this machine.
"""
import base64
import hashlib
import hmac
import json
import re
import secrets
import socket
import struct
import threading

from linux import DATA, ROOT, boot, command, shot, state, wait_for
from player import fresh_install

M32 = 0xFFFFFFFF
LOGIN, WELCOME, DECLINED = 0xAB, 0xAC, 0xAD
TRY_ANOTHER_AP = 2


def rotl(x, n):
    return ((x << n) | (x >> (32 - n))) & M32


def sbox(w, a, b, c, d):
    w ^= rotl(w, a) | rotl(w, b)
    return w ^ (rotl(w, c) | rotl(w, d))


class Shannon:
    """The access point's stream cipher, after cspot's Shannon.cpp."""
    KONST = 0x6996C53A

    def __init__(self, key):
        self.r = [1, 1]
        while len(self.r) < 16:
            self.r.append((self.r[-1] + self.r[-2]) & M32)
        self.konst = self.KONST
        self.load(key)
        self.saved = list(self.r)
        self.count = 0
        self.nonce()

    def nonce(self):
        self.r, self.konst = list(self.saved), self.KONST
        self.load(struct.pack(">I", self.count))
        self.konst = self.r[0]
        self.mbuf = self.nbuf = 0
        self.count += 1

    def cycle(self):
        r = self.r
        t = sbox(r[12] ^ r[13] ^ self.konst, 5, 7, 19, 22) ^ rotl(r[0], 1)
        r.append(t)
        del r[0]
        t = sbox(r[2] ^ r[15], 7, 22, 5, 19)
        r[0] ^= t
        self.sbuf = t ^ r[8] ^ r[12]

    def load(self, key):
        for (word,) in struct.iter_unpack("<I", key):
            self.r[13] ^= word
            self.cycle()
        self.r[13] ^= len(key)
        self.cycle()
        self.crc = list(self.r)
        for _ in range(16):
            self.cycle()
        self.r = [a ^ b for a, b in zip(self.r, self.crc)]

    def mac(self, word):
        self.crc.append(self.crc[0] ^ self.crc[2] ^ self.crc[15] ^ word)
        del self.crc[0]
        self.r[13] ^= word

    def crypt(self, data, decrypt):
        out = bytearray()
        for byte in data:
            if self.nbuf == 0:
                self.cycle()
                self.mbuf, self.nbuf = 0, 32
            shift = 32 - self.nbuf
            other = byte ^ ((self.sbuf >> shift) & 0xFF)
            self.mbuf ^= (other if decrypt else byte) << shift
            out.append(other)
            self.nbuf -= 8
            if self.nbuf == 0:
                self.mac(self.mbuf)
        return bytes(out)

    def finish(self):
        if self.nbuf:
            self.mac(self.mbuf)
        self.cycle()
        self.r[13] ^= self.KONST ^ (self.nbuf << 3)
        self.r = [a ^ b for a, b in zip(self.r, self.crc)]
        for _ in range(17):
            self.cycle()
        tag = struct.pack("<I", self.sbuf)
        self.nonce()
        return tag


def varint(n):
    out = bytearray()
    while n > 0x7F:
        out.append(n & 0x7F | 0x80)
        n >>= 7
    return bytes(out + bytes([n]))


def field(number, value):
    if isinstance(value, int):
        return varint(number << 3) + varint(value)
    return varint(number << 3 | 2) + varint(len(value)) + value


def parse(data):
    fields, at = {}, 0

    def number():
        nonlocal at
        n = shift = 0
        while True:
            byte = data[at]
            at += 1
            n |= (byte & 0x7F) << shift
            shift += 7
            if byte < 0x80:
                return n
    while at < len(data):
        key = number()
        value = number()
        if key & 7 == 2:
            value, at = data[at:at + value], at + value
        fields[key >> 3] = value
    return fields


def dh_prime():
    text = (ROOT / "cspot/cspot/bell/include/CryptoMbedTLS.h").read_text()
    body = re.search(r"DHPrime\[\] = \{(.*?)\};", text, re.S).group(1)
    return int.from_bytes(bytes(int(b, 16) for b in re.findall(r"0x([0-9a-f]{2})", body)), "big")


class AccessPoint(threading.Thread):
    """Accepts any login, notes it, and answers with reusable credentials."""

    def __init__(self):
        super().__init__(daemon=True)
        self.prime = dh_prime()   # here: run() would hide a missing cspot
        self.server = socket.create_server(("127.0.0.1", 0))
        self.port = self.server.getsockname()[1]
        self.logins, self.link, self.error = [], None, None
        self.busy = 1   # logins sent to another access point

    def run(self):
        while True:
            self.link, _ = self.server.accept()
            try:
                self.serve(self.link)
            except (ConnectionError, OSError):
                pass
            except Exception as e:  # noqa: BLE001 - shown by the test
                self.error = e

    def read(self, size):
        data = b""
        while len(data) < size:
            part = self.link.recv(size - len(data))
            if not part:
                raise ConnectionError
            data += part
        return data

    def serve(self, link):
        head = self.read(6)
        hello = head + self.read(struct.unpack(">I", head[2:])[0] - 6)
        client = parse(parse(parse(hello[6:])[50])[10])[10]
        prime, private = self.prime, secrets.randbits(700)
        body = field(10, field(10, field(10, field(10, pow(2, private, prime).to_bytes(96, "big")))))
        reply = struct.pack(">I", len(body) + 4) + body
        link.sendall(reply)
        shared = pow(int.from_bytes(client, "big"), private, prime).to_bytes(96, "big")
        keys = b"".join(hmac.new(shared, hello + reply + bytes([i]), hashlib.sha1).digest() for i in range(1, 6))
        answer = self.read(struct.unpack(">I", self.read(4))[0] - 4)
        proof = parse(parse(parse(answer)[10])[10])[10]
        if proof != hmac.new(keys[:20], hello + reply, hashlib.sha1).digest():
            raise AssertionError("Wrong handshake proof")
        receive, send = Shannon(keys[20:52]), Shannon(keys[52:84])
        while True:
            command_id, size = struct.unpack(">BH", receive.crypt(self.read(3), True))
            payload = receive.crypt(self.read(size), True)
            if self.read(4) != receive.finish():
                raise AssertionError("Wrong packet signature")
            if command_id != LOGIN:
                continue
            if self.busy:
                self.busy -= 1
                reason = field(10, TRY_ANOTHER_AP) + field(20, 5)
                link.sendall(send.crypt(struct.pack(">BH", DECLINED, len(reason)) + reason, False) + send.finish())
                raise ConnectionError
            asked = parse(parse(payload)[10])
            self.logins.append((asked[10].decode(), asked[20], asked[30]))
            # APWelcome: canonical username, reusable type and credentials.
            welcome = field(10, b"canonical-name") + field(30, 1) + field(40, b"reusable-secret")
            link.sendall(send.crypt(struct.pack(">BH", WELCOME, len(welcome)) + welcome, False) + send.finish())


def check():
    ap = AccessPoint()
    ap.start()
    phone = {"username": "phone-name", "authType": 1, "authData": base64.b64encode(b"phone-secret").decode()}
    with fresh_install():
        DATA.mkdir(parents=True)
        (DATA / "ap_override").write_text(f"127.0.0.1:{ap.port}\n")
        with boot(ROOT / "build/dev/spotivita.vpk", "access-point", saved_login=json.dumps(phone)):
            wait_for(lambda: ap.error or state()["cspot"], 20)
            if ap.error:
                raise ap.error
            saved = json.loads((DATA / "authBlob.json").read_text())
            if ap.logins != [("phone-name", 1, b"phone-secret")]:
                raise AssertionError(f"Unexpected first login: {ap.logins}")
            if ap.busy:
                raise AssertionError("The login was not sent to another access point")
            print("PASS another access point is asked when one sends the login on", flush=True)
            if (saved["username"], base64.b64decode(saved["authData"])) != ("canonical-name", b"reusable-secret"):
                raise AssertionError("The reusable credentials were not saved")
            print("PASS the reusable credentials replace the phone's", flush=True)
            wait_for(lambda: state()["view"]["web_api"] == "refused", 10)
            shot("library-refused")
            command("netdrop")
            wait_for(lambda: len(ap.logins) == 2, 20)
            if ap.logins[1] != ("canonical-name", 1, b"reusable-secret"):
                raise AssertionError(f"Unexpected login after the lost link: {ap.logins[1]}")
            wait_for(lambda: state()["screen"] == "playback", 5)
            print("PASS a lost link logs in again with them")


if __name__ == "__main__":
    check()
