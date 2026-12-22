#!/usr/bin/env python3
"""Watch one atomically replaced session. Forward this loopback port over SSH for remote use."""
import argparse
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path

from trace_report import read, render


class Snapshot:
    def __init__(self, path):
        self.path = path
        self.revision = ""
        self.page = b""

    def version(self):
        st = self.path.stat()
        return f"{st.st_ino}-{st.st_mtime_ns}-{st.st_size}"

    def refresh(self):
        try:
            version = self.version()
            if version != self.revision:
                doc = read(self.path)
                if doc["mode"] != "trace" or self.version() != version:
                    return
                page = render(doc, live=version)
                self.page = page.encode()
                self.revision = version
        except (OSError, ValueError, KeyError, IndexError, TypeError):
            # Continue serving the last complete capture while a writer updates.
            return


def server(path, port):
    snapshot = Snapshot(path)

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            if self.headers.get("Host", "").split(":")[0] not in ("localhost", "127.0.0.1"):
                return self.send_error(403)
            if self.path not in ("/", "/revision"):
                return self.send_error(404)
            snapshot.refresh()
            if not snapshot.page:
                return self.send_error(503, "Waiting for a valid session")
            html = self.path == "/"
            content = snapshot.page if html else snapshot.revision.encode()
            self.send_response(200)
            self.send_header("Content-Type", ("text/html" if html else "text/plain")+"; charset=utf-8")
            self.send_header("Cache-Control", "no-store")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.send_header("Content-Security-Policy", "default-src 'none'; script-src 'unsafe-inline'; "
                             "style-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'")
            self.send_header("Content-Length", str(len(content)))
            self.end_headers()
            self.wfile.write(content)

        def log_message(self, *args):
            pass

    return HTTPServer(("127.0.0.1", port), Handler)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("file", type=Path)
    parser.add_argument("--port", type=int, default=8765)
    args = parser.parse_args()
    with server(args.file, args.port) as srv:
        print(f"Watching {args.file} at http://127.0.0.1:{srv.server_port}/")
        try:
            srv.serve_forever()
        except KeyboardInterrupt:
            pass
