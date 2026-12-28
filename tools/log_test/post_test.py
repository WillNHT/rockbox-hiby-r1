"""log_test signs in and sends reports through curl to a stand-in for GitHub,
with the ways that can fail. The addresses and the certificate check are the
player's own: only where github.com is differs. Uses the curl in $RBCURL
(tools/rbcurl/build.sh host), or this machine's."""
import glob
import json
import os
import shutil
import ssl
import subprocess
import sys
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer
from urllib.parse import parse_qs

here = os.path.dirname(os.path.abspath(__file__))
work = tempfile.mkdtemp()
card = work + "/card/.rockbox"
curl = os.path.abspath(os.environ.get("RBCURL") or shutil.which("curl"))
env = {k: v for k, v in os.environ.items() if not k.lower().endswith("_proxy")}
failed = 0


def check(ok, what):
    global failed
    if not ok:
        failed += 1
        print("FAIL:", what)


def run(*args):
    done = subprocess.run([here + "/log_test", *args], cwd=work, env=env,
                          stdout=subprocess.PIPE, text=True, timeout=60)
    return done.returncode, done.stdout


def report(note):
    GitHub.got.clear()
    return run("report", note)[0]


def sign_in(*answers):
    GitHub.got.clear()
    GitHub.answers = list(answers)
    return run("sign-in")


def read(path):
    with open(path, errors="replace") as f:
        return f.read()


def waiting():
    return sorted(map(os.path.basename, glob.glob(card + "/reports/*")))


def certificate(name):
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2",
                    "-subj", "/CN=" + name, "-addext", "subjectAltName=DNS:github.com,DNS:api.github.com",
                    "-keyout", work + "/%s.key" % name, "-out", work + "/%s.pem" % name],
                   check=True, stderr=subprocess.DEVNULL)


class GitHub(BaseHTTPRequestHandler):
    got = []            # (host + path, key, body), as they came
    answers = []        # to a sign-in, one per time it is asked
    good = None         # the key it takes
    refresh = None      # what it says to the key for the next two
    refuse = None       # a status for every issue
    turn_down = []      # what it has against the next ones

    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"])).decode()
        key = self.headers.get("Authorization")
        GitHub.got.append((self.headers["Host"] + self.path, key, body))
        status, answer = 200, ""
        if self.path == "/login/device/code":
            answer = ("device_code=dev1ce&expires_in=899&interval=5&user_code=WDJB-MJHT"
                      "&verification_uri=https%3A%2F%2Fgithub.com%2Flogin%2Fdevice")
        elif "refresh_token=" in body:
            status, answer = GitHub.refresh
        elif self.path == "/login/oauth/access_token":
            answer = GitHub.answers.pop(0)
        elif GitHub.refuse:
            status, answer = GitHub.refuse, '{"message": "Resource not accessible"}\n'
        elif GitHub.turn_down:
            status, answer = 422, json.dumps(
                {"message": "Validation Failed", "errors": [
                    {"resource": "Issue", "code": "custom", "message": GitHub.turn_down.pop(0)}],
                 "status": "422"}, indent=2)
        elif key != "Bearer " + str(GitHub.good):
            status, answer = 401, '{"message": "Bad credentials"}\n'
        else:
            status, answer = 201, "{}"
        self.send_response(status)
        self.end_headers()
        self.wfile.write(answer.encode())

    def log_message(self, *args):
        pass


def keys(n):
    return ("access_token=ghu_KEY%d&expires_in=28800&refresh_token=ghr_NEXT%d"
            "&refresh_token_expires_in=15811200&scope=&token_type=bearer" % (n, n))


certificate("github")
certificate("somebody")


class Server(HTTPServer):
    def handle_error(self, *args):      # a certificate turned down
        pass


server = Server(("127.0.0.1", 0), GitHub)
tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
tls.load_cert_chain(work + "/github.pem", work + "/github.key")
server.socket = tls.wrap_socket(server.socket, server_side=True)
threading.Thread(target=server.serve_forever, daemon=True).start()

os.makedirs(card + "/lib")


def curl_to(port):
    with open(card + "/lib/curl", "w") as f:
        f.write('#!/bin/sh\necho "$@" >> %s/commands\n'
                'exec %s --connect-to ::127.0.0.1:%d "$@"\n' % (work, curl, port))


curl_to(server.server_port)
shutil.copy(work + "/github.pem", card + "/lib/cacert.pem")

# nobody signed in: it waits
check(report("first") == 1, "not sent")
check(waiting() == ["1.json"] and GitHub.got == [], "but kept, and nothing went out")

# signing in
check(sign_in("error=access_denied&error_description=The+user")[0] == 1, "the user said no")
check(not os.path.exists(card + "/report.key"), "so there is no key")
status, said = sign_in("error=authorization_pending", "error=slow_down&interval=10", keys(1))
check((status, said) == (0, "WDJB-MJHT\n"), "signed in with the code: %s" % said)
check(GitHub.got[0][0] == "github.com/login/device/code"
      and parse_qs(GitHub.got[0][2]) == {"client_id": ["Iv23test"]}, "asked for a code")
check(len(GitHub.got) == 4 and parse_qs(GitHub.got[3][2]) == {
      "client_id": ["Iv23test"], "device_code": ["dev1ce"],
      "grant_type": ["urn:ietf:params:oauth:grant-type:device_code"]}, "then for the key")
check(read(card + "/report.key") == "ghu_KEY1\nghr_NEXT1\n", "and has it")

# the one that waited goes with the next
GitHub.good = "ghu_KEY1"
check(report("second") == 0, "both sent")
check([g[0] for g in GitHub.got] == ["api.github.com/repos/WillNHT/rockbox-hiby-r1/issues"] * 2,
      "to the repo")
issues = [json.loads(g[2]) for g in GitHub.got]
check([i["title"] for i in issues] == ["v0.0.0-test: first", "v0.0.0-test: second"], "in order")
check("### Processes" in issues[1]["body"] and "### Log" in issues[1]["body"], "with their sections")
check(waiting() == [], "none left on the card")

# eight hours later
GitHub.good, GitHub.refresh = "ghu_KEY2", (502, "<html>")
check(report("third") == 1, "GitHub is down")
check(read(card + "/report.key") == "ghu_KEY1\nghr_NEXT1\n", "the key is kept")
GitHub.refresh = 200, keys(2)
check(report("fourth") == 0 and waiting() == [], "sent with a new key")
check(parse_qs(GitHub.got[1][2]) == {"client_id": ["Iv23test"], "grant_type": ["refresh_token"],
                                     "refresh_token": ["ghr_NEXT1"]}, "got with the old")
check(read(card + "/report.key") == "ghu_KEY2\nghr_NEXT2\n", "that is kept")

# not allowed to
GitHub.refuse = 403
check(report("refused") == 3 and waiting() == ["sending.json"], "refused and kept")
check("Resource not accessible" in read(work + "/card/rockbox-bt-debug.log"), "the log says why")
check(os.path.exists(card + "/report.key"), "still signed in")
GitHub.refuse = None

# said to a key a second old, and not to the same report later
check(report("the first") == 0 and waiting() == [], "allowed again")
GitHub.turn_down = ["was submitted too quickly"]
check(report("too soon") == 3 and waiting() == ["1.json"], "turned down: %s" % waiting())
check("was submitted too quickly" in read(work + "/card/rockbox-bt-debug.log"), "the log says why")
check(run("send")[0] == 0 and waiting() == [], "and goes the next time")

# one it never takes is in nobody's way
GitHub.turn_down = ["no"]
check(report("bad") == 3 and waiting() == ["1.json"], "turned down")
GitHub.turn_down = ["no"]
GitHub.got.clear()
check(report("good") == 3 and waiting() == ["1.json"], "one of the two: %s" % waiting())
check([json.loads(g[2])["title"] for g in GitHub.got] == ["v0.0.0-test: bad", "v0.0.0-test: good"],
      "each tried once")
check('"v0.0.0-test: bad"' in read(card + "/reports/1.json"), "the good one went")
check(run("send")[0] == 0 and waiting() == [], "none left on the card")

# somebody else says they are GitHub, then nobody does
shutil.copy(work + "/somebody.pem", card + "/lib/cacert.pem")
check(report("stranger") == 1 and GitHub.got == [], "nothing for a stranger")
shutil.copy(work + "/github.pem", card + "/lib/cacert.pem")
curl_to(9)
check(report("offline") == 1 and os.path.exists(card + "/report.key"), "offline")
curl_to(server.server_port)

# signed out on GitHub
GitHub.good, GitHub.refresh = None, (200, "error=bad_refresh_token&error_description=The+refresh")
check(report("revoked") == 1, "signed out")
check(not os.path.exists(card + "/report.key"), "the key is gone")
check(waiting() == ["1.json", "2.json", "sending.json"], "the reports are not: %s" % waiting())
check(sign_in(keys(3))[0] == 0, "signed in again")
GitHub.good = "ghu_KEY3"
check(report("last") == 0 and len(GitHub.got) == 4 and waiting() == [], "and all sent")

# nobody else gets to see a key
everything = read(work + "/commands") + read(work + "/card/rockbox-bt-debug.log")
everything += "".join(g[2] for g in GitHub.got)
check("rbreport.conf" in everything, "the commands are there")
check("ghu_KEY" not in everything and "ghr_NEXT" not in everything and "dev1ce" not in everything,
      "no key in a command, the log or a report")
check(not os.path.exists("/tmp/rbreport.conf"), "nor left behind")

shutil.rmtree(work)
print("post: %s" % ("%d failed" % failed if failed else "ok"))
sys.exit(failed != 0)
