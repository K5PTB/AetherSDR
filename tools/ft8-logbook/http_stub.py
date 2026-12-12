#!/usr/bin/env python3
"""Local HTTP stub for the FT8 logbook end-to-end test (E2E-TEST-PLAN 6). Binds 127.0.0.1 only and never forwards
anything. It serves both as the Cloudlog server and as the HTTP proxy the WSJT-X eQSL oracle is pointed at: a proxy
request carries an absolute URL ("GET http://www.eqsl.cc/qslcard/importADIF.cfm?... HTTP/1.1"), recorded as such, and
answered 200 by the stub itself.

Usage: http_stub.py <port> <record.jsonl>      (port 0: pick one; the port is printed as "PORT <n>" on stdout)
Each request is appended to <record.jsonl> as one JSON line: method, abs (the absolute URL, or ""), path, query,
content_type, user_agent, body. GET /__count answers the number of recorded requests and GET /__quit stops the stub;
neither is recorded. Answers: POST .../api/qso -> {"status":"created"}; every X-E2E-Stub header is "1"."""
import http.server
import json
import sys
import threading
import urllib.parse

lock = threading.Lock()
count = 0
record = None


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def _answer(self, code, body, ctype="text/plain"):
        data = body if isinstance(body, bytes) else body.encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("X-E2E-Stub", "1")
        self.end_headers()
        self.wfile.write(data)

    def _handle(self):
        global count
        n = int(self.headers.get("Content-Length") or 0)
        body = self.rfile.read(n) if n else b""
        target = self.path
        absolute = ""
        if "://" in target.split("?", 1)[0]:
            absolute = target
            u = urllib.parse.urlsplit(target)
            path, query = u.path, u.query
        else:
            path, _, query = target.partition("?")
        if path == "/__count":
            with lock:
                return self._answer(200, str(count))
        if path == "/__quit":
            self._answer(200, "bye")
            threading.Thread(target=self.server.shutdown, daemon=True).start()
            return
        rec = {"method": self.command, "abs": absolute, "path": path, "query": query,
               "content_type": self.headers.get("Content-Type", ""), "user_agent": self.headers.get("User-Agent", ""),
               "body": body.decode("utf-8", "replace")}
        with lock:
            record.write(json.dumps(rec) + "\n")
            record.flush()
            count += 1
        if path.endswith("/api/qso"):
            self._answer(200, '{"status":"created"}', "application/json")
        else:
            self._answer(200, "OK")

    do_GET = do_POST = do_HEAD = _handle


def main():
    global record
    port = int(sys.argv[1])
    record = open(sys.argv[2], "w")
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", port), Handler)
    print("PORT %d" % srv.server_address[1], flush=True)
    srv.serve_forever()


if __name__ == "__main__":
    main()
