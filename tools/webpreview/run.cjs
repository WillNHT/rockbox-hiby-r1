// Run a simctl script on the web build under Node, for simctl.sh.
//
//   node run.cjs build-dir script.txt outdir
//
// The clock is the script's own (web_boot(1)): seconds of sleep cost
// nothing, and the same script gives the same frames every time.
const fs = require("fs"), path = require("path");
const [dir, script, out] = process.argv.slice(2).map(p => path.resolve(p));

// The day golden.sh pretends it is.
const DAY = Date.UTC(2026, 0, 1, 12), LIMIT_MS = +(process.env.LIMIT || 60000);
const started = Date.now();
let off = false;

(async () => {
  const M = await require(path.join(dir, "rockbox.js"))({
    print(s) { console.log(s); }, printErr(s) { console.log(s); },
    preRun: [m => Object.assign(m.ENV,
      { RBSIM_CTL: "/ctl", RBSIM_CLOCK: "1", TZ: "UTC" })],
    onOff() { off = true; },
  });
  const load = (from, to) => {
    M.FS.mkdirTree(to);
    for (const e of fs.readdirSync(from, { withFileTypes: true })) {
      const a = path.join(from, e.name), b = to + "/" + e.name;
      if (e.isDirectory()) load(a, b);
      else M.FS.writeFile(b, fs.readFileSync(a));
    }
  };
  load(path.join(dir, "simdisk"), "/r1/simdisk");
  M.FS.chdir("/r1");
  // simctl.sh gives the boot screen as long, and the last dump
  M.FS.writeFile("/ctl", "sleep 2000\n" + fs.readFileSync(script, "utf8") +
    "\nsleep 500\nquit\n");

  M._web_boot(1);
  Date.now = () => DAY + M._web_now();
  while (!off && M._web_idle() < 1e17) {
    M._web_slice(100);
    if (performance.now() > LIMIT_MS) {
      console.log("run: gave up after a minute");
      process.exit(1);
    }
  }
  if (!off) console.log("run: it stopped without shutting down");
  let n = 0;
  for (const f of M.FS.readdir("/r1/simdisk").sort())
    if (/^dump.*\.bmp$/.test(f))
      fs.writeFileSync(path.join(out, "shot" + String(++n).padStart(2, "0") + ".bmp"),
        M.FS.readFile("/r1/simdisk/" + f));
  process.exit(n && off ? 0 : 1);
})();
