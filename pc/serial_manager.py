"""UART 작업 스레드. 화면 갱신은 main.py의 after 콜백에서만 한다."""
from datetime import datetime
from queue import Queue, Empty
from threading import Thread, Event
from time import monotonic

import serial
from serial.tools import list_ports


def ports():
    return [p.device for p in sorted(list_ports.comports())]


class Decoder:
    """줄바꿈 없는 패킷과 일반 영문 로그를 같은 바이트 흐름에서 분리한다."""
    def __init__(self):
        self.buf = ""

    def feed(self, data):
        for ch in data.decode("ascii", errors="replace"):
            if ch == "<" or ch in "\r\n":
                if self.buf:
                    yield self.buf
                self.buf = "<" if ch == "<" else ""
            else:
                self.buf += ch
                if (ch == ">" and self.buf.startswith("<")) or len(self.buf) >= 256:
                    yield self.buf
                    self.buf = ""


class SerialManager:
    def __init__(self):
        self.events = Queue()
        self.out = Queue(8)
        self.stop = Event()
        self.worker = None
        self.ready = False

    def post(self, kind, value):
        self.events.put((datetime.now().strftime("%H:%M:%S.%f")[:-3], kind, value))

    def connect(self, port):
        if not port or self.worker is not None:
            return False
        self.stop.clear()
        self.out = Queue(8)
        self.worker = Thread(target=self.run, args=(port,), daemon=True)
        self.worker.start()
        return True

    def send(self, cmd):
        if not self.ready or cmd not in ("START", "STATUS", "RESET") or self.out.full():
            return False
        self.out.put_nowait(cmd)
        return True

    def disconnect(self):
        self.ready = False
        self.stop.set()

    def run(self, port):
        error = ""
        try:
            with serial.Serial(port, 9600, bytesize=8, parity="N", stopbits=1,
                               timeout=0.04, write_timeout=0.4) as link:
                decoder = Decoder()
                # UNO 자동 리셋 중에도 수신은 계속한다. 연결 후 STATUS만 한 번 보낸다.
                boot_end = monotonic() + 2.3
                synced = False
                while not self.stop.is_set():
                    data = link.read(min(512, link.in_waiting or 1))
                    for line in decoder.feed(data):
                        self.post("rx", line)
                    if self.stop.is_set() or monotonic() < boot_end:
                        continue
                    if not synced:
                        cmd = "STATUS"
                    else:
                        try:
                            cmd = self.out.get_nowait()
                        except Empty:
                            continue
                    frame = f"<{cmd}>"
                    if link.write(frame.encode("ascii")) != len(frame):
                        raise serial.SerialException("Incomplete write")
                    self.post("tx", frame)
                    if not synced:
                        synced = True
                        self.ready = True
                        self.post("ready", port)
        except (OSError, ValueError) as exc:
            if not self.stop.is_set():
                error = str(exc)
        finally:
            self.ready = False
            self.post("closed", error)
