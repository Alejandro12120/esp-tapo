#!/usr/bin/env python3
"""Mock TP-Link Tapo device implementing the server side of the KLAP v2 protocol.

Used for host-side tests of the ESPHome `tapo` component without real hardware.

Usage:
    python3 mock/tapo_mock_server.py --port 8130 --username test@example.com --password testpass

Endpoints (KLAP v2, plain HTTP):
    POST /app/handshake1       16-byte body (local_seed)
                               -> remote_seed(16) + sha256(ls+rs+auth_hash) + Set-Cookie TP_SESSIONID
    POST /app/handshake2       32-byte body -> 200 / 400
    POST /app/request?seq=N    sig(32)+ciphertext -> encrypted {"error_code":0,...}
    GET  /status               plaintext JSON of the current device state (test helper)

Run with --type plug to emulate a smart plug (state without light fields).

Requires the `cryptography` package:  pip install cryptography
"""
import argparse
import hashlib
import json
import os
import struct
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from cryptography.hazmat.primitives import padding
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes


def sha1(b):
    return hashlib.sha1(b).digest()


def sha256(b):
    return hashlib.sha256(b).digest()


class KlapSession:
    def __init__(self, local_seed, remote_seed, auth_hash):
        self.local_seed = local_seed
        self.remote_seed = remote_seed
        self.auth_hash = auth_hash
        combined = local_seed + remote_seed + auth_hash
        self.key = sha256(b"lsk" + combined)[:16]
        full_iv = sha256(b"iv" + combined)
        self.iv = full_iv[:12]
        self.seq = int.from_bytes(full_iv[28:32], "big")
        self.sig_key = sha256(b"ldk" + combined)[:28]

    def _iv_for(self, seq):
        return self.iv + struct.pack(">I", seq)

    def encrypt(self, plaintext):
        self.seq += 1
        padder = padding.PKCS7(128).padder()
        padded = padder.update(plaintext) + padder.finalize()
        encryptor = Cipher(algorithms.AES(self.key), modes.CBC(self._iv_for(self.seq))).encryptor()
        ciphertext = encryptor.update(padded) + encryptor.finalize()
        signature = sha256(self.sig_key + struct.pack(">I", self.seq) + ciphertext)
        return signature + ciphertext

    def decrypt(self, seq, data):
        ciphertext = data[32:]
        decryptor = Cipher(algorithms.AES(self.key), modes.CBC(self._iv_for(seq))).decryptor()
        padded = decryptor.update(ciphertext) + decryptor.finalize()
        unpadder = padding.PKCS7(128).unpadder()
        return (unpadder.update(padded) + unpadder.finalize()).decode()


class TapoDevice:
    def __init__(self, username, password, device_type="light"):
        self.username = username
        self.password = password
        self.auth_hash = sha256(sha1(username.encode()) + sha1(password.encode()))
        self.sessions = {}
        self.cookie_counter = 0
        if device_type == "plug":
            # Plug: on/off only, no light fields.
            self.state = {
                "device_id": "00-00-00-00-00-01",
                "model": "P110",
                "fw_ver": "1.4.4 Build 260521 Rel.100818",
                "device_on": False,
            }
        else:
            self.state = {
                "device_id": "00-00-00-00-00-00",
                "model": "L530(E)",
                "fw_ver": "1.1.7 Build 260101 Rel.000000",
                "device_on": False,
                "brightness": 100,
                "hue": 0,
                "saturation": 0,
                "color_temp": 4000,
            }

    def new_session(self, local_seed):
        remote_seed = os.urandom(16)
        self.cookie_counter += 1
        cookie = "mock-%d-%s" % (self.cookie_counter, os.urandom(8).hex())
        # The L530 binds the session to the same TCP connection as the handshake:
        # record the client port so handshake2/request must arrive on the same
        # connection (the client must reuse it, not reconnect).
        self.sessions[cookie] = {"local_seed": local_seed, "remote_seed": remote_seed}
        return cookie, remote_seed

    def get_session(self, cookie):
        return self.sessions.get(cookie)

    def handle(self, method, params):
        if method == "get_device_info":
            return dict(self.state)
        if method == "set_device_info":
            self.state.update(params)
            return {}
        return {"result": {}}


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    @property
    def device(self):
        return self.server.device

    def _send(self, code, body, extra_headers=None):
        self.send_response(code)
        self.send_header("Content-Length", str(len(body)))
        for item in extra_headers or ():
            k, v = item
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(body)

    def _session_cookie(self):
        for part in self.headers.get("Cookie", "").split(";"):
            part = part.strip()
            if part.startswith("TP_SESSIONID="):
                return part[len("TP_SESSIONID="):]
        return None

    def do_GET(self):
        if self.path == "/status":
            body = json.dumps(self.device.state, separators=(",", ":")).encode()
            self._send(200, body, [("Content-Type", "application/json")])
            return
        self._send(404, b"")

    def do_POST(self):
        length = int(self.headers.get("Content-Length", 0))
        body = self.rfile.read(length) if length else b""
        device = self.device
        parsed = urllib.parse.urlparse(self.path)

        if parsed.path == "/app/handshake1":
            if len(body) != 16:
                return self._send(400, b"")
            cookie, remote_seed = device.new_session(body)
            device.sessions[cookie]["port"] = self.client_address[1]
            resp = remote_seed + sha256(body + remote_seed + device.auth_hash)
            # The real device emits several Set-Cookie headers (TP_SESSIONID and TIMEOUT).
            self._send(
                200,
                resp,
                [
                    ("Set-Cookie", "TP_SESSIONID=%s; Path=/" % cookie),
                    ("Set-Cookie", "TIMEOUT=86400; Path=/"),
                ],
            )
            return

        session = device.get_session(self._session_cookie() or "")
        if session is None:
            return self._send(400, b"no session")

        # Same TCP connection as handshake1 (like the L530).
        if session.get("port") is not None and session["port"] != self.client_address[1]:
            return self._send(400, b"connection changed")

        if parsed.path == "/app/handshake2":
            expected = sha256(session["remote_seed"] + session["local_seed"] + device.auth_hash)
            if body != expected:
                return self._send(400, b"bad handshake2")
            return self._send(200, b"")

        if parsed.path == "/app/request":
            query = urllib.parse.parse_qs(parsed.query)
            seq = int(query.get("seq", ["0"])[0])
            klap = KlapSession(session["local_seed"], session["remote_seed"], device.auth_hash)
            try:
                plain = klap.decrypt(seq, body)
            except Exception:
                return self._send(400, b"decrypt failed")
            req = json.loads(plain)
            result = device.handle(req.get("method"), req.get("params") or {})
            resp = {"error_code": 0, "result": result}
            self._send(200, klap.encrypt(json.dumps(resp, separators=(",", ":")).encode()))
            return

        self._send(404, b"")

    def log_message(self, fmt, *args):  # keep the console clean
        pass


def main():
    parser = argparse.ArgumentParser(description="Mock Tapo device (KLAP v2) server")
    parser.add_argument("--port", type=int, default=8130)
    parser.add_argument("--username", default="test@example.com")
    parser.add_argument("--password", default="testpass")
    parser.add_argument("--type", default="light", choices=["light", "plug"])
    parser.add_argument("--bind", default="127.0.0.1")
    args = parser.parse_args()

    server = ThreadingHTTPServer((args.bind, args.port), Handler)
    server.device = TapoDevice(args.username, args.password, args.type)
    print("Mock Tapo %s listening on %s:%d (user=%s)" % (args.type, args.bind, args.port, args.username))
    server.serve_forever()


if __name__ == "__main__":
    main()
