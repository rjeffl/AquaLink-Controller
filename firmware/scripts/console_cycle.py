#!/usr/bin/env python3
"""Bench tool (FW-34). Opens and closes many console sessions, then counts how often MQTT dropped meanwhile.

usage: console_cycle.py <host> [<sessions>] [--quit]

Each session logs in and hangs up, the way a script or `nc` does. With --quit it sends `quit` and waits
for the controller to close instead. The count comes from the controller's own event ring (`link_down`),
so nothing on the broker is needed. It sends no command that changes anything. docs/bench/FW-34.md has
the traffic to run beside it. Password: as mbpoll.py.
"""
import re, sys, time

import mbpoll


def login():
    """A logged-in session. Tries again for 20 s: the last session can still be closing (`busy`), and an
    MQTT reconnect can hold up the controller's comms task for seconds."""
    end, why = time.time() + 20, ""
    while time.time() < end:
        c = None
        try:
            c = mbpoll.Con()
            why = c.line()
            if "Password" in why:
                c.send(mbpoll.password())
                why = c.line()
                if why.startswith("ok"):
                    return c
                sys.exit("login: " + why)
            if not why.startswith("busy"):
                sys.exit("console: " + why)
        except (OSError, EOFError) as e:
            why = repr(e)
        if c:
            c.s.close()
        time.sleep(0.1)
    sys.exit("no session in 20 s: " + why)


def close(c, polite):
    """Hangs up, or with `polite` sends `quit` and lets the controller close."""
    if polite:
        try:
            c.send("quit")
            while True:
                c.line()
        except (OSError, EOFError):
            pass
    c.s.close()


def until(c, cmd, pattern):
    """Sends `cmd` and gives every line up to the first that matches, and the match."""
    c.send(cmd)
    lines = []
    while True:
        lines.append(c.line(10))
        m = re.search(pattern, lines[-1])
        if m:
            return lines, m


def last_event(c):
    _, m = until(c, "storage status", r"> events seq=\d+-(\d+) dropped=\d+ queue_dropped=(\d+)")
    return int(m[1]), int(m[2])


def main():
    args = [a for a in sys.argv[1:] if a != "--quit"]
    polite = "--quit" in sys.argv
    if not 1 <= len(args) <= 2:
        sys.exit(__doc__)
    mbpoll.HOST = args[0]
    sessions = int(args[1]) if len(args) == 2 else 150

    c = login()
    first, lost = last_event(c)
    close(c, polite)  # it's inside the count too
    t0 = time.time()
    for i in range(sessions):
        time.sleep(0.15)  # three passes of the controller's comms task: it sees each close
        close(login(), polite)
        if (i + 1) % 25 == 0:
            print(f"  {i + 1}/{sessions}", flush=True)
    took = time.time() - t0
    time.sleep(5)  # a drop at the last close reaches the ring

    c = login()
    last, lost_now = last_event(c)
    drops = []
    if last > first:
        # A few more than needed, in case others arrive while asking.
        lines, _ = until(c, f"events show {last - first + 10}", rf"^#{last} ")
        seen = [(int(m[1]), l) for l in lines if (m := re.match(r"#(\d+) ", l))]
        drops = [l for seq, l in seen if seq > first and " link_down " in l]
    c.s.close()
    for line in drops:
        print(line)
    print(f"sessions={sessions} close={'quit' if polite else 'hang-up'} seconds={took:.0f} "
          f"new_events={last - first} mqtt_drops={len(drops)}")
    if lost_now != lost:
        sys.exit("events were lost: the count can be low")


if __name__ == "__main__":
    main()
