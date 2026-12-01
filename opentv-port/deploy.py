#!/usr/bin/env python3
"""deploy.py — push Open TV artifacts to the MB230 root shell.

The TV runs busybox telnetd on :23 (jailbreak v3.12) and its WiFi client
isolation blocks TV->PC connections, so files go over a *reverse* netcat:
the TV listens, we connect and write.

    ./deploy.py --ip 192.168.0.177                 # launcher + device.conf
    ./deploy.py --ip 192.168.0.177 --files probe_compr2 mb230-gateway/probe_compr2
    ./deploy.py --ip 192.168.0.177 --test          # run the offload probes
    ./deploy.py --ip 192.168.0.177 --run 'pidof otv-launcher'

Nothing here is destructive: no partitioning, no partition writes, no
reboot. It only writes under /buffer/opentv-port and /tmp.
"""
import argparse
import os
import socket
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
TARGET = "/buffer/opentv-port"
PORT = 9077


class Shell:
    """Busybox telnetd, no login: send a line, read until the prompt."""

    def __init__(self, ip, port=23, timeout=8.0):
        self.s = socket.create_connection((ip, port), timeout=timeout)
        self.s.settimeout(timeout)
        self._read(0.8)

    def _read(self, quiet=0.4):
        out = b""
        end = time.time() + quiet
        self.s.settimeout(0.15)
        while time.time() < end:
            try:
                b = self.s.recv(65536)
                if not b:
                    break
                out += b
                end = time.time() + quiet
            except socket.timeout:
                continue
            except OSError:
                break
        return out

    def run(self, cmd, quiet=0.6, timeout=60):
        self._read(0.15)
        self.s.sendall(cmd.encode() + b"\n")
        end = time.time() + timeout
        out = b""
        while time.time() < end:
            out += self._read(quiet)
            if b"# " in out:
                break
        text = out.decode("utf-8", "replace").replace("\r", "")
        # drop the echoed command line and the prompt
        lines = [l for l in text.split("\n")
                 if l.strip() and l.strip() != cmd.strip() and l.strip() != "#"]
        while lines and lines[-1].strip().endswith("#"):
            lines.pop()
        return "\n".join(lines)

    def close(self):
        try:
            self.s.close()
        except OSError:
            pass


def upload(sh, ip, local, remote):
    data = open(local, "rb").read()
    sh.run(f"rm -f {remote}.part; (busybox nc -l -p {PORT} < /dev/null > {remote}.part "
           f"2>/dev/null) & echo LISTENING", quiet=0.5)
    for _ in range(20):
        try:
            c = socket.create_connection((ip, PORT), timeout=3)
            break
        except OSError:
            time.sleep(0.2)
    else:
        raise SystemExit(f"TV never opened :{PORT} for {remote}")
    with c:
        c.settimeout(60)   # 444 KB over the reverse link needs more than the connect timeout
        c.sendall(data)
    time.sleep(0.4)
    got = sh.run(f"mv {remote}.part {remote} && chmod 755 {remote} && "
                 f"wc -c < {remote}", quiet=0.6)
    print(f"  {remote}: sent {len(data)} bytes, TV says {got.strip()}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ip", default=os.environ.get("OTV_TV", "192.168.0.177"))
    ap.add_argument("--files", nargs="*", default=[],
                    help="additional local files, deployed by basename")
    ap.add_argument("--run", default=None, help="command to run afterwards")
    ap.add_argument("--test", action="store_true",
                    help="run the DSP offload probes on the TV")
    ap.add_argument("--no-binary", action="store_true")
    a = ap.parse_args()

    print(f"TV {a.ip}")
    sh = Shell(a.ip)
    print("  shell:", sh.run("uname -a", quiet=0.6)[:70])

    launcher = os.path.join(HERE, "mb230-gateway", "otv-launcher")
    conf = os.path.join(HERE, "mb230-gateway", "device.conf")
    if not a.no_binary and os.path.exists(launcher):
        print("  stopping any running launcher")
        sh.run("kill -TERM $(pidof otv-launcher) 2>/dev/null; sleep 1; echo done",
               quiet=0.8)
        upload(sh, a.ip, launcher, f"{TARGET}/otv-launcher")
    if os.path.exists(conf):
        upload(sh, a.ip, conf, f"{TARGET}/device.conf")

    for f in a.files:
        if not os.path.exists(f):
            print(f"  skip {f} (missing)")
            continue
        upload(sh, a.ip, f, f"{TARGET}/{os.path.basename(f)}")

    if a.test:
        media = f"{TARGET}/media/Trei Dimineata.mp3"
        probe = f"{TARGET}/probe_compr2"
        sh.run(f"chmod 755 {probe}", quiet=0.4)
        print("\n== PCM (does the DSP route carry any audio?) ==")
        print(sh.run(f"{probe} '{media}' --codec pcm --secs 6", quiet=1.2,
                     timeout=30))
        print("\n== MP3 (does the decoder consume?) ==")
        print(sh.run(f"{probe} '{media}' --codec mp3 --secs 12", quiet=1.2,
                     timeout=40))

    if a.run:
        print(sh.run(a.run, quiet=1.0, timeout=30))

    print("\nstart the launcher with:")
    print(f"  cd {TARGET} && OTV_DEV=0 ./run-otv.sh > launcher.log 2>&1 &")
    print("  grep -E 'offload|audio' launcher.log")
    sh.close()


if __name__ == "__main__":
    main()
