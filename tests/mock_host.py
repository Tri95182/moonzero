#!/usr/bin/env python3
"""A pretend GameStream host, for testing moonzero-gs on a PC.

It answers /serverinfo, pairs as Sunshine does (the same PIN check and
signatures), lists apps, and accepts /launch and /cancel. It streams
nothing: a stream gets as far as the RTSP handshake and fails there.

    python3 tests/mock_host.py --pin 1234 [--port 47989] [--new-cert]

Needs Python's `cryptography` package. Keep it outside the app folder:
it is a test, not part of the app.
"""
import argparse
import hashlib
import http.server
import os
import ssl
import sys
import tempfile
import threading
import time
import urllib.parse
from datetime import datetime, timedelta, timezone

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import padding, rsa
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
from cryptography.x509.oid import NameOID

APPS = [(881448767, "Desktop"), (1093255277, "Steam Big Picture"), (42, "Hollow Knight &amp; Co")]


def make_cert(cn):
    key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, cn)])
    now = datetime.now(timezone.utc)
    cert = (x509.CertificateBuilder().subject_name(name).issuer_name(name).public_key(key.public_key())
            .serial_number(x509.random_serial_number()).not_valid_before(now - timedelta(days=1))
            .not_valid_after(now + timedelta(days=3650)).sign(key, hashes.SHA256()))
    return key, cert


class State:
    def __init__(self, pin, state_dir, new_cert):
        self.pin = pin
        self.dir = state_dir
        os.makedirs(state_dir, exist_ok=True)
        kp, cp = os.path.join(state_dir, "server.key"), os.path.join(state_dir, "server.pem")
        if new_cert or not os.path.exists(cp):
            key, cert = make_cert("Sunshine Gamestream Host")
            open(kp, "wb").write(key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                                   serialization.NoEncryption()))
            open(cp, "wb").write(cert.public_bytes(serialization.Encoding.PEM))
        self.key_path, self.cert_path = kp, cp
        self.key = serialization.load_pem_private_key(open(kp, "rb").read(), None)
        self.cert_pem = open(cp, "rb").read()
        self.cert = x509.load_pem_x509_certificate(self.cert_pem)
        self.paired_path = os.path.join(state_dir, "paired.pem")
        self.pending = {}
        self.current_game = 0
        self.lock = threading.Lock()

    def paired_pems(self):
        if not os.path.exists(self.paired_path):
            return b""
        return open(self.paired_path, "rb").read()


def aes(key, data, decrypt=False):
    c = Cipher(algorithms.AES(key), modes.ECB())
    op = c.decryptor() if decrypt else c.encryptor()
    return op.update(data) + op.finalize()


def xml(body, code=200, msg="OK"):
    return ('<?xml version="1.0" encoding="utf-8"?>\n<root status_code="%d" status_message="%s">%s</root>'
            % (code, msg, body)).encode()


def make_handler(st, https):
    class H(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, fmt, *args):
            sys.stderr.write("mock %s %s\n" % ("https" if https else "http", fmt % args))

        def peer_paired(self):
            if not https:
                return False
            der = self.connection.getpeercert(binary_form=True)
            if not der:
                return False
            peer = x509.load_der_x509_certificate(der)
            for block in st.paired_pems().split(b"-----END CERTIFICATE-----"):
                if b"BEGIN" in block:
                    c = x509.load_pem_x509_certificate(block + b"-----END CERTIFICATE-----\n")
                    if c == peer:
                        return True
            return False

        def send(self, body, status=200):
            self.send_response(status)
            self.send_header("Content-Type", "application/xml")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            u = urllib.parse.urlparse(self.path)
            q = {k: v[0] for k, v in urllib.parse.parse_qs(u.query).items()}
            if u.path == "/serverinfo":
                paired = 1 if self.peer_paired() else 0
                state = "SUNSHINE_SERVER_BUSY" if st.current_game else "SUNSHINE_SERVER_FREE"
                return self.send(xml(
                    "<hostname>MockPC</hostname><appversion>7.1.431.-1</appversion><GfeVersion></GfeVersion>"
                    "<uniqueid>MOCK</uniqueid><HttpsPort>%d</HttpsPort><ExternalPort>%d</ExternalPort>"
                    "<ServerCodecModeSupport>1</ServerCodecModeSupport><PairStatus>%d</PairStatus>"
                    "<currentgame>%d</currentgame><state>%s</state>"
                    % (self.server.https_port, self.server.http_port, paired, st.current_game, state)))
            if u.path == "/pair":
                return self.pair(q)
            if u.path == "/unpair":
                return self.send(xml(""))
            if not https or not self.peer_paired():
                return self.send(xml("", 401, "The client is not authorized. Certificate verification failed."), 401)
            if u.path == "/applist":
                apps = "".join("<App><IsHdrSupported>0</IsHdrSupported><AppTitle>%s</AppTitle><ID>%d</ID></App>"
                               % (t, i) for i, t in APPS)
                return self.send(xml(apps))
            if u.path in ("/launch", "/resume"):
                st.current_game = int(q.get("appid", "0"))
                sys.stderr.write("mock launch mode=%s rikeyid=%s corever=%s\n"
                                 % (q.get("mode"), q.get("rikeyid"), q.get("corever")))
                tag = "gamesession" if u.path == "/launch" else "resume"
                return self.send(xml("<%s>1</%s><sessionUrl0>rtsp://127.0.0.1:%d</sessionUrl0>"
                                     % (tag, tag, self.server.http_port + 21)))
            if u.path == "/cancel":
                st.current_game = 0
                return self.send(xml("<cancel>1</cancel>"))
            self.send(xml("", 404, "Not Found"), 404)

        def pair(self, q):
            with st.lock:
                if q.get("phrase") == "getservercert":
                    time.sleep(st.wait)  # the user typing the PIN on the PC
                    salt = bytes.fromhex(q["salt"])
                    client_pem = bytes.fromhex(q["clientcert"])
                    key = hashlib.sha256(salt + st.pin.encode()).digest()[:16]
                    st.pending = {"key": key, "client": x509.load_pem_x509_certificate(client_pem),
                                  "client_pem": client_pem}
                    return self.send(xml("<paired>1</paired><plaincert>%s</plaincert>" % st.cert_pem.hex()))
                p = st.pending
                if "clientchallenge" in q:
                    challenge = aes(p["key"], bytes.fromhex(q["clientchallenge"]), decrypt=True)
                    p["server_secret"] = os.urandom(16)
                    p["server_challenge"] = os.urandom(16)
                    h = hashlib.sha256(challenge + st.cert.signature + p["server_secret"]).digest()
                    return self.send(xml("<paired>1</paired><challengeresponse>%s</challengeresponse>"
                                         % aes(p["key"], h + p["server_challenge"]).hex()))
                if "serverchallengeresp" in q:
                    p["client_hash"] = aes(p["key"], bytes.fromhex(q["serverchallengeresp"]), decrypt=True)
                    sig = st.key.sign(p["server_secret"], padding.PKCS1v15(), hashes.SHA256())
                    return self.send(xml("<paired>1</paired><pairingsecret>%s</pairingsecret>"
                                         % (p["server_secret"] + sig).hex()))
                if "clientpairingsecret" in q:
                    data = bytes.fromhex(q["clientpairingsecret"])
                    secret, sig = data[:16], data[16:]
                    want = hashlib.sha256(p["server_challenge"] + p["client"].signature + secret).digest()
                    ok = want == p["client_hash"][:32]
                    try:
                        p["client"].public_key().verify(sig, secret, padding.PKCS1v15(), hashes.SHA256())
                    except Exception:
                        ok = False
                    if ok:
                        with open(st.paired_path, "ab") as f:
                            f.write(p["client_pem"])
                        self.server.trust(p["client_pem"])
                    sys.stderr.write("mock pairing %s\n" % ("ok" if ok else "FAILED (wrong PIN?)"))
                    return self.send(xml("<paired>%d</paired>" % (1 if ok else 0)))
                if q.get("phrase") == "pairchallenge":
                    return self.send(xml("<paired>%d</paired>" % (1 if self.peer_paired() else 0)))
            self.send(xml("<paired>0</paired>"))

    return H


class Server(http.server.ThreadingHTTPServer):
    daemon_threads = True


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pin", default="1234")
    ap.add_argument("--port", type=int, default=47989)
    ap.add_argument("--state", default=os.path.join(tempfile.gettempdir(), "mz-mock-host"))
    ap.add_argument("--wait", type=float, default=0, help="seconds the pretend user takes to type the PIN")
    ap.add_argument("--new-cert", action="store_true", help="a new server certificate, as after a reinstall")
    a = ap.parse_args()
    st = State(a.pin, a.state, a.new_cert)
    st.wait = a.wait

    plain = Server(("127.0.0.1", a.port), make_handler(st, False))
    secure = Server(("127.0.0.1", a.port - 5), make_handler(st, True))
    for s in (plain, secure):
        s.http_port, s.https_port = a.port, a.port - 5

    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(st.cert_path, st.key_path)
    ctx.verify_mode = ssl.CERT_OPTIONAL

    def trust(pem):
        ctx.load_verify_locations(cadata=pem.decode())

    if st.paired_pems():
        trust(st.paired_pems())
    else:
        # CERT_OPTIONAL still checks a certificate that is sent; with no
        # paired client yet, trust our own so the context isn't empty.
        trust(st.cert_pem)
    secure.trust = plain.trust = trust
    secure.socket = ctx.wrap_socket(secure.socket, server_side=True)
    for s in (plain, secure):
        threading.Thread(target=s.serve_forever, daemon=True).start()
    sys.stderr.write("mock host on http %d, https %d, PIN %s\n" % (a.port, a.port - 5, a.pin))
    threading.Event().wait()


if __name__ == "__main__":
    main()
