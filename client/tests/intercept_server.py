#!/usr/bin/env python3
"""Imitates a proxy that intercepts requests, for `make e2e`.

The /netclip/ prefix acts like a reverse proxy to the test server.
The /partial/ prefix simulates a short read from a marked server.
Other requests redirect (302) to /warning, which returns
an HTML page with status 200, like a proxy asking the user to confirm access
to a site. Neither response carries the net-clipboard marker header.

Usage: python3 intercept_server.py PORT BACKEND_PORT
"""
import http.client
import http.server
import sys


class Handler(http.server.BaseHTTPRequestHandler):
    def forward(self):
        # Match ProxyPass "/netclip/" "http://127.0.0.1:PORT/".
        conn = http.client.HTTPConnection("127.0.0.1", int(sys.argv[2]), timeout=10)
        try:
            length = int(self.headers.get("Content-Length") or 0)
            conn.request(self.command, self.path[len("/netclip"):], self.rfile.read(length))
            resp = conn.getresponse()
            self.send_response(resp.status)
            for name in ("Content-Type", "Content-Length", "Cache-Control",
                         "X-Net-Clipboard", "X-Net-Clipboard-Expires"):
                if resp.getheader(name) is not None:
                    self.send_header(name, resp.getheader(name))
            self.end_headers()
            self.wfile.write(resp.read())
        finally:
            conn.close()

    def reply(self):
        if self.path.startswith("/netclip/"):
            return self.forward()
        if self.path.startswith("/partial/"):
            self.send_response(200)
            self.send_header("X-Net-Clipboard", "1")
            self.send_header("Content-Length", "100")
            self.end_headers()
            self.wfile.write(b"NCB2")
            self.close_connection = True
        elif self.path.split("?", 1)[0] == "/warning":
            body = b"<html><body>Please confirm access. <button>Agree</button></body></html>"
            self.send_response(200)
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        else:
            length = int(self.headers.get("Content-Length") or 0)
            self.rfile.read(length)
            location = "/warning?token=private-test-token"
            body = f'<a href="{location}">Continue</a>'.encode()
            self.send_response(302)
            self.send_header("Location", location)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    do_GET = reply
    do_PUT = reply

    def log_message(self, fmt, *args):
        pass  # Request paths can contain a full clip ID.


if __name__ == "__main__":
    http.server.HTTPServer(("127.0.0.1", int(sys.argv[1])), Handler).serve_forever()
