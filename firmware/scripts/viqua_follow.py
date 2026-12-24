#!/usr/bin/env python3
"""Bench tool (FW-30). K4 as the Viqua's contact: turns K4 off about 1 s after UV power goes off, and
logs every change of `status`. It never turns K4 on: do that from HA once UV power is on.

usage: viqua_follow.py <host> <log file>                follow until Ctrl-C (6 h at most)
       viqua_follow.py <host> --run '<command>' ...     run console commands, print the replies

The console takes one session at a time. While it follows, append commands to <log file>.cmd; the
replies go to the log. The lines `hold` and `follow` stop and restart the follower, `stop` ends it.
Password: as mbpoll.py. BENCH ONLY: never with a valve or Viqua connected.
"""
import os, re, sys, time

import mbpoll

KEEP = re.compile(r"> (health|system|uv|valve|spares|reset|control)")
CLOCKS = re.compile(r"(phase_s|pending_s|dwell_s|uptime_s)=\S+ ?")


def login():
    c = mbpoll.Con()
    while "Password" not in c.line():
        pass
    c.send(mbpoll.password())
    l = c.line()
    if not l.startswith("ok"):
        sys.exit("login: " + l)
    return c


def ask(c, cmd, idle=0.35):
    c.send(cmd)
    out = []
    try:
        while True:
            out.append(c.line(idle))
    except TimeoutError:
        return out


def follow(path):
    cmds = path + ".cmd"
    open(cmds, "a").close()
    pos = os.path.getsize(cmds)
    log_file = open(path, "a", buffering=1)

    def log(*a):
        log_file.write(time.strftime("%H:%M:%S ", time.gmtime()) + " ".join(map(str, a)) + "\n")

    on, last, end = True, None, time.time() + 6 * 3600
    c = None
    while time.time() < end:
        try:
            c = login()
            log("login")
            while time.time() < end:
                lines = ask(c, "status")
                text = "\n".join(lines)
                power = re.search(r"> uv .*power=(\d)", text)
                spares = re.search(r"> spares on=0x(\w+)", text)
                if not power or not spares:
                    raise EOFError("no status")
                now = " | ".join(CLOCKS.sub("", l[2:]) for l in lines if KEEP.match(l))
                if now != last:
                    log(now)
                    last = now
                if on and power[1] == "0" and int(spares[1], 16) & 0x08:  # K4
                    time.sleep(0.6)
                    ask(c, "spare relay4 disable confirm")  # the console has no plain off
                    ask(c, "spare relay4 enable confirm")
                    log("K4 off (follower)")
                with open(cmds) as f:
                    f.seek(pos)
                    new = f.read()
                    pos = f.tell()
                for cmd in filter(None, map(str.strip, new.splitlines())):
                    if cmd in ("hold", "follow"):
                        on = cmd == "follow"
                        log("follower", "on" if on else "off")
                    elif cmd == "stop":
                        c.send("quit")
                        log("stop")
                        return
                    else:
                        log("$", cmd)
                        for l in ask(c, cmd, 1):
                            log("  ", l)
        except (OSError, EOFError) as e:
            log("console lost", repr(e))
            if c:  # the console takes one session: an open one would lock out the next login
                c.s.close()
                c = None
            last = None
            time.sleep(3)


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    mbpoll.HOST = sys.argv[1]
    if sys.argv[2] != "--run":
        return follow(sys.argv[2])
    c = login()
    for cmd in sys.argv[3:]:
        print("$", cmd)
        print("\n".join(ask(c, cmd, 1.5)))
    c.send("quit")


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
