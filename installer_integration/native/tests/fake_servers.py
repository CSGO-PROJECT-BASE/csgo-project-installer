# Pretend download servers for the tests: good, slow, broken off, wrong size
# and not there at all.

import hashlib, http.server, re, socketserver, sys, threading, time

DATA = {}
MODE = {"first": "fine"}


def add(size, seed):
    # Every 4 KB carries its own place, so a piece in the wrong spot shows.
    block = (hashlib.sha512(seed.encode()).digest() * 64)[:4088]
    data = b"".join(at.to_bytes(8, "big") + block for at in range(0, size, 4096))[:size]
    name = hashlib.sha256(data).hexdigest()
    key = f"files/{name[:2]}/{name[2:4]}/{name}.gz"
    DATA["/" + key] = data
    return key, size, name


class First(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    healthy = False

    def log_message(self, *args):
        pass

    def do_HEAD(self):
        self.answer(False)

    def do_GET(self):
        self.answer(True)

    def empty(self, status, extra=()):
        self.send_response(status)
        for name, value in extra:
            self.send_header(name, value)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def answer(self, body):
        data = DATA.get(self.path)
        if data is None:
            return self.empty(404)
        start, end = 0, len(data) - 1
        asked = re.match(r"bytes=(\d+)-(\d*)$", self.headers.get("Range", ""))
        if asked:
            start = int(asked[1])
            end = min(end, int(asked[2])) if asked[2] else end
            if start >= len(data):
                return self.empty(416, [("Content-Range", f"bytes */{len(data)}")])
        self.send_response(206 if asked else 200)
        if asked:
            self.send_header("Content-Range", f"bytes {start}-{end}/{len(data)}")
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Content-Length", str(end - start + 1))
        self.end_headers()
        if not body:
            return
        mode = "fine" if self.healthy or self.path.endswith("release_config.json") else MODE["first"]
        sent = 0
        try:
            while start + sent <= end:
                if mode == "freeze" and sent >= 16384:
                    time.sleep(120)  # the line stays open and nothing comes
                    return
                size = {"freeze": 4096, "slow": 2048}.get(mode, 65536)
                piece = data[start + sent:min(end + 1, start + sent + size)]
                self.wfile.write(piece)
                sent += len(piece)
                if mode == "slow":
                    time.sleep(0.5)
        except OSError:
            pass


class Healthy(First):
    healthy = True


class Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True

    def handle_error(self, request, client_address):
        if not isinstance(sys.exc_info()[1], OSError):  # a line that was cut is part of the checks
            super().handle_error(request, client_address)


def start(port, kind):
    server = Server(("127.0.0.1", port), kind)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server
