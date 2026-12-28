"""A report from log_test through curl to receive.py, and the ways it can
fail. Uses the curl in $RBCURL (tools/rbcurl/build.sh host), or this
machine's."""
import glob
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer

here = os.path.dirname(os.path.abspath(__file__))
work = tempfile.mkdtemp()
curl = os.environ.get("RBCURL") or shutil.which("curl")
env = {k: v for k, v in os.environ.items() if not k.lower().endswith("_proxy")}
failed = 0


def check(ok, what):
    global failed
    if not ok:
        failed += 1
        print("FAIL:", what)


def run(note, conf):
    """conf None: whatever is there already"""
    if conf is not None:
        with open(work + "/card/.rockbox/report.conf", "wb") as f:
            f.write(conf)
    return subprocess.run([here + "/log_test", note], cwd=work, env=env,
                          stdout=subprocess.DEVNULL, timeout=60).returncode


def waiting():
    return sorted(map(os.path.basename, glob.glob(work + "/card/.rockbox/reports/*")))


def log():
    with open(work + "/card/rockbox-bt-debug.log", errors="replace") as f:
        return f.read()


os.makedirs(work + "/card/.rockbox/lib")
shutil.copy(curl, work + "/card/.rockbox/lib/curl")
ca = os.path.join(os.path.dirname(curl), "cacert.pem")
shutil.copy(ca if os.path.exists(ca) else "/etc/ssl/certs/ca-certificates.crt",
            work + "/card/.rockbox/lib/cacert.pem")

with socket.socket() as s:
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
laptop = subprocess.Popen([sys.executable, here + "/../r1_report/receive.py", str(port)],
                          cwd=work, stdout=subprocess.PIPE, text=True)
laptop.stdout.readline()

# to the laptop; the file as Notepad would save it
check(run("dropped", b'url = "http://127.0.0.1:%d/"\r\n' % port) == 0, "sent to the laptop")
saved = glob.glob(work + "/report-*.md")
check(len(saved) == 1, "one report there")
with open(saved[0], encoding="utf-8") as f:
    text = f.read()
check(text.startswith("# v0.0.0-test: dropped\n"), "with its title")
check("### Processes" in text and "### Log" in text, "and its sections")
check(waiting() == [], "none left on the card")
laptop.terminate()
laptop.wait()

# laptop gone: kept, then sent with the next one
check(run("first", None) == 1, "not sent")
check(waiting() == ["sending.json"], "but kept: %s" % waiting())


class GitHub(BaseHTTPRequestHandler):
    got = []
    status = 201

    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"]))
        GitHub.got.append((self.path, dict(self.headers), body))
        self.send_response(GitHub.status)
        self.end_headers()
        self.wfile.write(b'{"message": "Bad credentials"}\n' if self.status != 201 else b"{}")

    def log_message(self, *args):
        pass


server = HTTPServer(("127.0.0.1", port), GitHub)
threading.Thread(target=server.serve_forever, daemon=True).start()
check(run("second", None) == 0, "both sent")
titles = [json.loads(b)["title"] for _, _, b in GitHub.got]
check(titles == ["v0.0.0-test: first", "v0.0.0-test: second"], "in order: %s" % titles)

GitHub.status = 401
check(run("refused", None) == 1, "refused")
check(waiting() == ["sending.json"], "and kept")
check("report: 401" in log() and "Bad credentials" in log(), "with the reason in the log")

# a token never goes out in the clear
GitHub.got.clear()
token = b"github_pat_TESTTOKEN"
check(run("plain", b'url = "http://127.0.0.1:%d/repos/a/b/issues"\n'
          b'header = "Authorization: Bearer %s"\n' % (port, token)) == 1, "http with a token")
check(GitHub.got == [], "nothing went out")
everything = log().encode()
for path in glob.glob(work + "/card/.rockbox/reports/*"):
    with open(path, "rb") as f:
        everything += f.read()
check(token not in everything, "and it is in no log or report")

shutil.rmtree(work)
print("post: %s" % ("%d failed" % failed if failed else "ok"))
sys.exit(failed != 0)
