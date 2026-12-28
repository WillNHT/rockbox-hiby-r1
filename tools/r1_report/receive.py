#!/usr/bin/env python3
"""Take reports from the player over the local network (docs/mods/reports.md).

    python3 receive.py [port]        saves report-<time>.md in this folder
"""
import json
import sys
import time
from http.server import BaseHTTPRequestHandler, HTTPServer

LIMIT = 1 << 20


class Handler(BaseHTTPRequestHandler):
    def do_POST(self):
        size = int(self.headers.get("Content-Length") or 0)
        if not 0 < size <= LIMIT:
            self.send_error(413)
            return
        try:
            report = json.loads(self.rfile.read(size))
            text = "# %s\n\n%s\n" % (report["title"], report["body"])
        except (ValueError, KeyError, TypeError):
            self.send_error(400)
            return
        name = time.strftime("report-%Y%m%d-%H%M%S.md")
        with open(name, "w", encoding="utf-8") as f:
            f.write(text)
        print("saved", name, flush=True)
        self.send_response(201)
        self.end_headers()


port = int(sys.argv[1]) if len(sys.argv) > 1 else 8000
print("waiting on port %d" % port, flush=True)
HTTPServer(("", port), Handler).serve_forever()
