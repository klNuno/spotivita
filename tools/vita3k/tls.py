"""Check TLS verification inside Vita3K with a local, ephemeral HTTPS server."""
import ssl
import subprocess
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path

from linux import DATA, ROOT, boot, command, state, wait_for


class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(204)
        self.end_headers()

    def log_message(self, *_):
        pass


def verify(cert, key, name, trusted):
    dns = name.endswith(".test")
    san = ("DNS:" if dns else "IP:") + name
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                    "-subj", "/CN=offline", "-addext", "subjectAltName=" + san,
                    "-keyout", key, "-out", cert], check=True, stderr=subprocess.PIPE)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(cert, key)
    with HTTPServer(("127.0.0.1", 14433), Handler) as server:
        server.socket = ctx.wrap_socket(server.socket, server_side=True)
        worker = threading.Thread(target=server.serve_forever, daemon=True)
        worker.start()
        try:
            label = "trusted" if trusted else "untrusted"
            with boot(ROOT / "build/probes/spotivita.vpk", "tls-" + label + "-" + name.replace(".", ""),
                      test_ca=cert if trusted else None):
                wait_for(lambda: state()["screen"] == "login")
                command("ui probe dns" if dns else "ui probe tls")
                stage = (DATA / "stage.txt").read_text()
                expected = 204 if trusted and name in ("127.0.0.1", "player.test") else 0
                assert f"network status {expected}\n" in stage, stage
        finally:
            server.shutdown()
            worker.join()
    print(f"PASS {label} certificate for {name}, status {expected}")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        for host, trusted in [("127.0.0.1", True), ("127.0.0.1", False), ("127.0.0.2", True),
                              ("player.test", True), ("other.test", True)]:
            verify(Path(folder) / "cert.pem", Path(folder) / "key.pem", host, trusted)
