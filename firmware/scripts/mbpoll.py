#!/usr/bin/env python3
"""Bench tool (BN-06, BN-07). Poll `modbus show` on the AquaLink TCP console and log AI1-AI4 to CSV.

usage: mbpoll.py <seconds> <interval_s> <out.csv>
Password: AQUALINK_CONSOLE_PASSWORD env, else read from firmware/src/secrets.h.
"""
import os, re, socket, sys, time

HOST, PORT = "192.168.2.162", 2323
SECRETS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "secrets.h")


def password():
    p = os.environ.get("AQUALINK_CONSOLE_PASSWORD")
    if p:
        return p
    m = re.search(r'AQUALINK_CONSOLE_PASSWORD\s+"([^"]*)"', open(SECRETS).read())
    return m.group(1)


class Con:
    def __init__(self):
        self.s = socket.create_connection((HOST, PORT), timeout=5)
        self.buf = b""

    def line(self, timeout=5):
        end = time.time() + timeout
        while b"\n" not in self.buf:
            if time.time() > end:
                raise TimeoutError
            self.s.settimeout(max(0.05, end - time.time()))
            chunk = self.s.recv(4096)
            if not chunk:
                raise EOFError
            self.buf += chunk
        l, self.buf = self.buf.split(b"\n", 1)
        return l.decode(errors="replace").strip()

    def send(self, t):
        self.s.sendall((t + "\n").encode())


def main():
    dur, iv, out = float(sys.argv[1]), float(sys.argv[2]), sys.argv[3]
    c = Con()
    while "Password" not in c.line():
        pass
    c.send(password())
    l = c.line()
    if not l.startswith("ok"):
        sys.exit("login: " + l)
    rx = re.compile(r"ai(\d) mv=(\d+) age_ms=(\d+) changes=(\d+)")
    with open(out, "w") as f:
        f.write("t,ai1,ai2,ai3,ai4,age1,age3,age4,ch1,ch3,ch4\n")
        t0 = time.time()
        n = 0
        while time.time() - t0 < dur:
            c.send("modbus show")
            got = {}
            end = time.time() + 3
            while len(got) < 8 and time.time() < end:
                m = rx.search(c.line())
                if m:
                    got[int(m.group(1))] = tuple(int(x) for x in m.groups()[1:])
            if len(got) >= 4:
                f.write("%.2f,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d\n" % (
                    time.time() - t0, got[1][0], got[2][0], got[3][0], got[4][0],
                    got[1][1], got[3][1], got[4][1], got[1][2], got[3][2], got[4][2]))
                n += 1
            time.sleep(max(0, iv - 0.0))
        f.flush()
    c.send("quit")
    print("samples", n)


if __name__ == "__main__":
    main()
