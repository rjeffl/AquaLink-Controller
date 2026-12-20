#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""BN-08: relays held through warm resets, run unattended against env:stamplc_bench.

  bn08.py prep        options B and A, then the cases that must turn the relays off, then
                      leaves option C set with the valve open. Nobody needed. About 1 h.
  bn08.py listen      option C: one software reset and one panic, to listen to. About 1 min.
  bn08.py hold        option C: the repeats, then an OTA and a rollback. About 1.5 h. Ends with
                      the valve still open, so a meter's min reading keeps.
  bn08.py powercycle  waits for a person to cycle the power, then checks the relays are off.

Since FW-26 the bench build no longer makes up DI 2, so something has to drive it as the Viqua
would: K4, switched from HA, or a person at the switch. `listen` and `hold` keep UV on, so it can
stay at ready. In `prep` it must follow UV: within 5 s of each reset that turns UV off, or
uv_sense_fault latches and the script stops. A reset that loses the record or the power drops K4
by itself.

Switch at ready, fuse in, nothing on the AC relay's L out, no valve. Results are appended to
--out as CSV. State (crash times, slots) is kept beside it, so phases can run apart.
"""
import argparse, csv, json, os, re, subprocess, sys, time
from pathlib import Path

import mbpoll

FW = Path(__file__).resolve().parent.parent
IMAGE = FW / ".pio/build/stamplc_bench/firmware.bin"
PIO = Path.home() / ".platformio"
CRASHES = {"panic", "iwdt", "twdt"}
BOOT = {"sw": "software", "panic": "panic", "iwdt": "watchdog", "twdt": "watchdog",
        "corrupt": "software", "usb": "other", "ota": "software", "rollback": "software",
        "power": "power_on"}
WINDOW_S = 640  # the guard's 600 s, plus what the controller's clock loses across boots


class Fail(Exception):
    pass


def talk(*cmds, timeout=90):
    """Sends commands in a fresh session and returns the reply lines. Retries while it boots."""
    end = time.time() + timeout
    while True:
        try:
            c = mbpoll.Con()
            try:
                while "Password" not in c.line():
                    pass
                c.send(mbpoll.password())
                l = c.line()
                if not l.startswith("ok"):
                    raise SystemExit("login: " + l)  # never retried: repeats lock the console
                out = []
                for cmd in cmds:
                    c.send(cmd)
                    try:
                        while True:
                            out.append(c.line(1.0))
                    except TimeoutError:
                        pass
                return out
            finally:
                c.s.close()
                time.sleep(0.5)
        except (OSError, EOFError):  # TimeoutError is an OSError
            if time.time() > end:
                raise Fail(f"no answer to {cmds} in {timeout} s")
            time.sleep(1)


def status():
    for _ in range(5):
        t = "\n".join(talk("status", "ota status"))
        try:
            def g(rx):
                return re.search(rx, t, re.M).groups()
            s = {}
            s["uv"], s["power"], s["uvl"] = g(r"^> uv .*state=(\S+) power=(\d).*latch=(\S+)")
            s["valve"], s["relay"], s["vl"] = g(r"^> valve .*state=(\S+) relay=(\d).*latch=(\S+)")
            s["starts"], = g(r"^> lamp .*starts=(\d+)")
            s["did_uv"], s["did_valve"], s["reason"] = g(
                r"last_boot uv=(\S+) valve=(\S+) reason=(\S*)$")
            s["boot"], di, up = g(r"^> control=\S+ boot=(\S+) di=0x(\w+) valid=\S+ uptime_s=(\d+)")
            s["di1"], s["up"] = int(di, 16) & 1, int(up)
            s["slot"], s["trial"] = g(r"running=(\S+) trial=(\d)")
            return s
        except AttributeError:
            time.sleep(1)
    raise Fail("status unreadable: " + t)


def wait(what, ok, timeout):
    end = time.time() + timeout
    while True:
        s = status()
        if ok(s):
            return s
        if "1" in s["uvl"] + s["vl"]:
            raise SystemExit(f"a safety fault latched ({s}): clear it at the panel, then rerun")
        if time.time() > end:
            raise Fail(f"timed out waiting for {what}: {s}")
        time.sleep(2)


class Run:
    def __init__(self, out):
        self.out, self.state = Path(out), Path(out).with_suffix(".state.json")
        self.crash = json.loads(self.state.read_text()) if self.state.exists() else []
        self.fails = 0

    def keep(self):
        self.state.write_text(json.dumps(self.crash))

    def record(self, phase, opt, kind, ok, s, note=""):
        new = not self.out.exists()
        with open(self.out, "a", newline="") as f:
            w = csv.writer(f)
            if new:
                w.writerow("time,phase,option,reset,result,boot,uv_did,valve_did,reason,power,"
                           "relay,di1,starts,slot,note".split(","))
            w.writerow([time.strftime("%FT%T"), phase, opt, kind, "pass" if ok else "FAIL"] +
                       [s.get(k, "") for k in ("boot", "did_uv", "did_valve", "reason", "power",
                                               "relay", "di1", "starts", "slot")] + [note])
        print(time.strftime("%T"), phase, opt, kind, "pass" if ok else "FAIL", note, flush=True)
        if not ok:
            self.fails += 1
            log = self.out.with_suffix(f".fail{int(time.time())}.txt")
            log.write_text(str(s) + "\n" + "\n".join(talk("log show 80", "events show 30")))

    def ready(self, uv, valve):
        """UV on and ready, the valve open past its minimum, then the option under test."""
        s = status()
        if s["power"] != "1" or s["uv"] != "ready":
            talk("uv on")
            wait("UV ready", lambda s: s["uv"] == "ready", 420)  # 5 min minimum off-time
        if status()["relay"] != "1":
            talk("valve open")
            wait("valve open", lambda s: s["relay"] == "1" and s["di1"] == 1, 90)
            time.sleep(65)  # FR-V10
        talk(f"reset uv {uv} confirm", f"reset valve {valve} confirm")
        time.sleep(1)
        s = status()
        if not (s["power"] == s["relay"] == "1" and s["di1"] == 1):
            raise Fail(f"not set up: {s}")
        return s

    def pace(self):
        while len([t for t in self.crash if time.time() - t < WINDOW_S]) >= 2:
            time.sleep(5)

    def reset(self, kind, paced=True):
        """Forces one reset and returns the status of the boot after it."""
        before = status()
        if kind in CRASHES:
            if paced:
                self.pace()
            self.crash = self.crash[-3:] + [time.time()]
            self.keep()
        t0 = time.time()
        if kind == "sw":
            talk("reboot")
        elif kind == "usb":
            port = next(Path("/dev").glob("cu.usbmodem*"), None)
            if port is None:
                raise Fail("no USB port")
            subprocess.run([PIO / "penv/bin/python", PIO / "packages/tool-esptoolpy/esptool.py",
                            "--chip", "esp32s3", "--port", port, "--after", "hard_reset",
                            "chip_id"], check=True, stdout=subprocess.DEVNULL)
            self.crash = []
            self.keep()
        elif kind == "ota":
            env = dict(os.environ, AQUALINK_CONSOLE_PASSWORD=mbpoll.password())
            subprocess.run([sys.executable, FW / "scripts/ota_upload.py", mbpoll.HOST, "--image",
                            IMAGE], check=True, env=env, stdout=subprocess.DEVNULL)
        elif kind != "power":
            talk(f"bench {kind} confirm")
        end = t0 + (900 if kind == "power" else 120)
        while True:
            try:
                s = status()
                # Booted since t0, and past the 10 s validation limit.
                if s["up"] < before["up"] + time.time() - t0 - 3 and s["up"] >= 12:
                    return before, s
            except Fail:
                pass
            if time.time() > end:
                raise Fail(f"no reboot seen after {kind}")
            time.sleep(1)

    def held(self, phase, opt, kind):
        before, s = self.reset(kind)
        want = "held" if opt == "C" else "reopened"
        if opt == "B":
            s = wait("reopen", lambda s: s["did_valve"] != "reopening" and s["di1"] == 1, 90)
        if kind == "ota":
            s = wait("the trial to end", lambda s: s["trial"] == "0", 120)
        ok = (s["boot"] == BOOT[kind] and s["did_uv"] == "held" and s["did_valve"] == want and
              s["reason"] == "" and s["power"] == s["relay"] == "1" and s["di1"] == 1 and
              s["starts"] == before["starts"])
        if kind in ("ota", "rollback"):
            ok = ok and s["slot"] != before["slot"]
        self.record(phase, opt, kind, ok, s)
        if opt == "B":
            time.sleep(65)  # FR-V10, before the next planned restart
        return ok

    def off(self, phase, opt, kind, reason, paced=True):
        _, s = self.reset(kind, paced)
        ok = (s["boot"] == BOOT[kind] and s["did_uv"] == "off" and s["did_valve"] == "closed" and
              s["reason"] == reason and s["power"] == s["relay"] == "0" and s["di1"] == 0)
        self.record(phase, opt, kind, ok, s, f"want reason={reason or 'none'}")


def prep(r):
    r.ready("hold", "reopen")
    for k in ("sw", "panic", "iwdt", "twdt"):
        r.ready("hold", "reopen")
        r.held("prep", "B", k)
    for k in ("sw", "panic", "iwdt", "twdt"):
        r.ready("off", "close")
        r.off("prep", "A", k, "")
    r.ready("hold", "hold")
    r.off("must-off", "C", "corrupt", "no_record")
    r.ready("hold", "hold")
    r.pace()
    while [t for t in r.crash if time.time() - t < WINDOW_S]:
        time.sleep(5)
    for _ in range(2):  # the first two hold, the third doesn't
        r.held("must-off", "C", "panic")
    r.off("must-off", "C", "panic", "crash_loop", paced=False)
    r.ready("hold", "hold")
    r.off("must-off", "C", "usb", "cold_boot")
    r.ready("hold", "hold")
    print("Option C set, UV on, valve open. Clip the meter on, then run `listen`.")


def listen(r):
    r.ready("hold", "hold")
    for k in ("sw", "panic"):
        print(f"\a{k} reset in 5 s: listen for clicks", flush=True)
        time.sleep(5)
        r.held("listen", "C", k)


def hold(r):
    crashes = [k for _ in range(6) for k in ("panic", "iwdt", "twdt")]
    soft = 20
    while crashes or soft:
        r.ready("hold", "hold")
        recent = len([t for t in r.crash if time.time() - t < WINDOW_S])
        if crashes and recent < 2:
            r.held("hold", "C", crashes.pop(0))
        elif soft:
            soft -= 1
            r.held("hold", "C", "sw")
        else:
            r.pace()
    for k in ("ota", "rollback"):
        r.ready("hold", "hold")
        r.held("hold", "C", k)
    print("Valve still open. Read the meter's min before anything else.")


def powercycle(r):
    r.ready("hold", "hold")
    print("\aUnplug USB, then switch the 120 V breaker off for 10 s and on again.", flush=True)
    r.off("must-off", "C", "power", "cold_boot")
    r.crash = []
    r.keep()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("phase", choices=["prep", "listen", "hold", "powercycle"])
    ap.add_argument("--out", default=str(FW.parent / "docs/bench/BN-08-resets.csv"))
    a = ap.parse_args()
    if not any("BENCH BUILD" in l for l in talk("bench")):
        raise SystemExit("not env:stamplc_bench")
    r = Run(a.out)
    try:
        {"prep": prep, "listen": listen, "hold": hold, "powercycle": powercycle}[a.phase](r)
    except Fail as e:
        raise SystemExit(f"STOPPED: {e}")
    print(f"{a.phase} done, {r.fails} failed")
    return 1 if r.fails else 0


if __name__ == "__main__":
    sys.exit(main())
