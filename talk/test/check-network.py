#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Checks pinecam-talkd on a PC, with a file instead of the speaker."""
import base64, math, os, random, socket, struct, subprocess, sys, tempfile, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
PROGRAM = os.path.join(HERE, "..", "fake-talkd")
PORT, STREAM = 18570, 18554
LOGIN = "Authorization: Basic " + base64.b64encode(b"pine:secret").decode() + "\r\n"
tmp = tempfile.mkdtemp()
env = dict(os.environ, CAM264_AUTH="pine:secret", PORT=str(STREAM),
           FAKE_SPEAKER=tmp + "/played", FAKE_LOG=tmp + "/log")
failed = False


def check(name, ok, detail=""):
    global failed
    failed |= not ok
    print(("ok      " if ok else "FAILED  ") + name, detail)


def alaw(v):
    sign = 0x80 if v >= 0 else 0
    v = min(v if v >= 0 else -v - 1, 32767) >> 4
    seg = 0
    while v >> seg > 31:
        seg += 1
    if v > 15:
        v = (seg + 1) << 4 | (v >> seg & 15)
    return (v | sign) ^ 0x55


def unalaw(b):
    b ^= 0x55
    t, seg = (b & 15) << 4, b >> 4 & 7
    t += 0x108 if seg else 8
    if seg > 1:
        t <<= seg - 1
    return t if b & 0x80 else -t


class Talker:
    def __init__(self, login=LOGIN):
        self.s = socket.create_connection(("127.0.0.1", PORT))
        self.s.settimeout(5)
        self.login, self.seq, self.n = login, 0, 0

    def ask(self, method, headers=""):
        self.seq += 1
        self.s.sendall(f"{method} rtsp://127.0.0.1:{PORT}/trackID=0 RTSP/1.0\r\nCSeq: {self.seq}\r\n{self.login}{headers}\r\n".encode())
        return self.s.recv(4096).decode()

    def start(self):
        self.ask("SETUP", "Transport: RTP/AVP/TCP;unicast;interleaved=4-5\r\n")
        return self.ask("PLAY")

    def packet(self, data):
        self.n += 1
        rtp = struct.pack(">BBHII", 0x80, 8, self.n & 65535, self.n * 160, 1) + data
        self.s.sendall(b"$" + bytes([4]) + struct.pack(">H", len(rtp)) + rtp)


def tone(hz, amp, n, start=0):
    return bytes(alaw(int(amp * math.sin(2 * math.pi * hz * (start + i) / 8000))) for i in range(n))


def played():
    d = open(tmp + "/played", "rb").read()
    return struct.unpack(f"<{len(d) // 2}h", d)


def log():
    return [l.split(" ", 1) for l in open(tmp + "/log").read().splitlines()]


def rms(s):
    return math.sqrt(sum(x * x for x in s) / max(1, len(s)))


def check_tone(t, big):
    before = len(played())
    # 3 seconds of tone, on an uneven network
    size = 1024 if big else 160
    begin = time.time()
    for i in range(24000 // size):
        time.sleep(max(0, begin + i * size / 8000 + random.choice((0, 0, 0.03)) - time.time()))
        t.packet(tone(440, 8000, size, i * size))
    time.sleep(1)
    s = played()[before:]
    loud = [i for i, x in enumerate(s) if abs(x) > 2000]
    middle = s[loud[0]:loud[-1]]
    zeros = sum(1 for i in range(0, len(middle) - 80, 80) if rms(middle[i:i + 80]) < 1000)
    check(f"the tone arrives whole in packets of {size}", 2.7 < len(middle) / 8000 < 3.5 and zeros <= 12,
          f"{len(middle) / 8000:.2f} s, {zeros} blocks of 10 ms missing")


p = subprocess.Popen([PROGRAM, "-d", str(PORT)], env=env, stdout=open(tmp + "/out", "w"), stderr=subprocess.STDOUT)
time.sleep(0.5)
try:
    check("no password is refused", "401" in Talker("").ask("DESCRIBE"))
    check("wrong password is refused", "401" in Talker(LOGIN.replace("cGl", "cGm")).ask("SETUP"))
    t = Talker()
    sdp = t.ask("DESCRIBE")
    check("the description is a speaker", "a=sendonly" in sdp and "PCMA/8000" in sdp)
    check("UDP is refused", "461" in t.ask("SETUP", "Transport: RTP/AVP;unicast;client_port=5000-5001\r\n"))
    check("PLAY before SETUP is refused", "455" in Talker().ask("PLAY"))
    check("PLAY works", "200" in t.start())
    time.sleep(1)
    check_tone(t, False)
    check_tone(t, True)
    names = [e for _, e in log()]
    check("the microphone goes down, then up", names.count("microphone down") >= 1 and names[-1] == "microphone up")
    check("the speaker never ran empty", "ran empty" not in names)
    # Quiet noise doesn't get through
    before = len(played())
    for i in range(50):
        t.packet(bytes(alaw(random.randint(-60, 60)) for _ in range(160)))
        time.sleep(0.02)
    check("quiet noise stays out", max(map(abs, played()[before + 800:])) == 0)
    # Rubbish
    for data in (os.urandom(5000), b"$" + bytes([4, 0, 3]) + b"abc", b"$\x04\xff\xff" + b"x" * 9000,
                 b"PLAY\r\n\r\n", b"A" * 9000):
        q = Talker()
        q.start()
        try:
            q.s.sendall(data)
        except OSError:
            pass
    many = [Talker() for _ in range(3)]
    for q in many:
        q.s.close()
    time.sleep(0.5)
    check("survives rubbish", p.poll() is None)
    for i in range(20):
        t.packet(tone(440, 8000, 160))
    t.s.close()
    time.sleep(1.5)
    names = [e for _, e in log()]
    check("the speaker goes off afterwards", names.count("on") == names.count("off") and
          [n for n in names if n.startswith("micro")][-1] == "microphone up")
finally:
    p.terminate()
    p.wait(5)
check("ends cleanly", p.returncode == 0)


# The measurement, with a stand-in for the live stream that "hears" the speaker
def stream():
    srv = socket.socket()
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", STREAM))
    srv.listen(4)
    while True:
        c, _ = srv.accept()
        threading.Thread(target=viewer, args=(c,), daemon=True).start()


def viewer(c):
    for _ in range(2):
        r = c.recv(4096).decode()
        if LOGIN not in r:
            return c.sendall(b"RTSP/1.0 401 Unauthorized\r\nCSeq: 1\r\n\r\n")
        c.sendall(b"RTSP/1.0 200 OK\r\nCSeq: 1\r\nSession: 1234;timeout=60\r\n\r\n")
    pos = os.path.getsize(tmp + "/played") if os.path.exists(tmp + "/played") else 0
    start, n = time.time(), 0
    try:
        while True:
            time.sleep(max(0, start + n * 0.02 - time.time()))
            with open(tmp + "/played", "rb") as f:
                f.seek(pos)
                d = f.read(320)
            d = d if len(d) == 320 else b""
            pos += len(d)
            s = struct.unpack("<160h", d) if d else [0] * 160
            data = bytes(alaw(int(x * 0.05) + random.randint(-20, 20)) for x in s)
            c.sendall(b"$\0" + struct.pack(">HBBHII", 172, 0x80, 8, n & 65535, n * 160, 9) + data)
            n += 1
    except OSError:
        pass


open(tmp + "/played", "w").close()
threading.Thread(target=stream, daemon=True).start()
for wiring, want in (("0", "RESULT WIRING=0"), ("1", "RESULT WIRING=1"), ("7", "RESULT SILENT"), (None, "RESULT WIRING=0")):
    e = dict(env)
    if wiring:
        e["FAKE_WIRING"] = wiring
    r = subprocess.run([PROGRAM, "-m"], env=e, capture_output=True, text=True, timeout=60)
    check(f"measures a speaker with wiring {wiring}", want in r.stdout, "" if want in r.stdout else r.stdout + r.stderr)
print(r.stdout)
r = subprocess.run([PROGRAM, "-m"], env=dict(env, CAM264_AUTH="x:y"), capture_output=True, text=True, timeout=60)
check("says so when it can't listen", "RESULT UNKNOWN" in r.stdout)
sys.exit(failed)
