#!/usr/bin/env python3
"""Imitates a proxy that intercepts requests, for `make e2e`.

Every request except /warning is redirected (302) to /warning, which returns
an HTML page with status 200, like a proxy asking the user to confirm access
to a site. Neither response carries the net-clipboard marker header.

Usage: python3 intercept_server.py PORT
"""
import http.server
import sys


class Handler(http.server.BaseHTTPRequestHandler):
    def reply(self):
        if self.path == "/warning":
            body = b"<html><body>Please confirm access. <button>Agree</button></body></html>"
            self.send_response(200)
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        else:
            length = int(self.headers.get("Content-Length") or 0)
            self.rfile.read(length)
            self.send_response(302)
            self.send_header("Location", "/warning")
            self.send_header("Content-Length", "0")
            self.end_headers()

    do_GET = reply
    do_PUT = reply

    def log_message(self, fmt, *args):
        sys.stderr.write("intercept: " + (fmt % args) + "\n")


if __name__ == "__main__":
    http.server.HTTPServer(("127.0.0.1", int(sys.argv[1])), Handler).serve_forever()
