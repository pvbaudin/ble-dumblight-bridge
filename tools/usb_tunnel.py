#!/usr/bin/env python3
"""Make a bridge running the `usbtest` build reachable at http://127.0.0.1:8088 through its USB cable.

  cd firmware && pio run -e usbtest -t upload
  tools/usb_tunnel.py [--port P] [--listen 8088]      (any Python with pyserial)
"""
import argparse
import asyncio
import threading
import time

import serial

OPEN, DATA, CLOSE, ACK = 1, 2, 3, 4
CHANNELS = 10


class Tunnel:
    def __init__(self, port):
        self.port = port
        self.lock = threading.Lock()
        self.free = asyncio.Queue()
        for i in range(CHANNELS):
            self.free.put_nowait(i)
        self.conns = {}

    def send(self, kind, ch, data=b""):
        head = bytes([kind, ch, len(data) & 0xFF, len(data) >> 8])
        with self.lock:
            self.port.write(b"\xa5\x5a" + head + data + bytes([(sum(head) + sum(data)) & 0xFF]))

    def read_exact(self, n):
        out = b""
        while len(out) < n:
            out += self.port.read(n - len(out))
        return out

    def reader(self, loop):
        while True:
            if self.read_exact(1) != b"\xa5" or self.read_exact(1) != b"\x5a":
                continue
            head = self.read_exact(4)
            n = head[2] | head[3] << 8
            if n > 1024:
                continue
            body = self.read_exact(n + 1)
            if (sum(head) + sum(body[:-1])) & 0xFF != body[-1]:
                print("bad frame", flush=True)
                continue
            loop.call_soon_threadsafe(self.on_frame, head[0], head[1], body[:-1])

    def on_frame(self, kind, ch, data):
        seq, ch = ch >> 4, ch & 0x0F
        c = self.conns.get(ch)
        if not c:
            return
        if kind == ACK:
            if seq == c["seq"]:
                c["ack"].set()
        elif kind == DATA:
            c["writer"].write(data)
        elif kind == CLOSE:
            c["closed"].set()
            c["ack"].set()
            c["writer"].close()

    async def client(self, reader, writer):
        ch = await self.free.get()
        c = self.conns[ch] = {"writer": writer, "ack": asyncio.Event(), "closed": asyncio.Event(), "seq": 0}
        try:
            self.send(OPEN, ch)
            await asyncio.wait_for(c["ack"].wait(), 10)
            while not c["closed"].is_set():
                data = await reader.read(1024)
                if not data:
                    break
                c["ack"].clear()
                c["seq"] = c["seq"] % 15 + 1
                for attempt in range(20):
                    await asyncio.to_thread(self.send, DATA, ch | c["seq"] << 4, data)
                    try:
                        await asyncio.wait_for(c["ack"].wait(), 1.5)
                        break
                    except asyncio.TimeoutError:
                        print(f"channel {ch}: repeating a frame", flush=True)
                else:
                    raise asyncio.TimeoutError
        except (OSError, asyncio.TimeoutError) as e:
            print(f"channel {ch}: {type(e).__name__}", flush=True)
        if not c["closed"].is_set():
            self.send(CLOSE, ch)
            try:
                await asyncio.wait_for(c["closed"].wait(), 5)
            except asyncio.TimeoutError:
                pass
        writer.close()
        del self.conns[ch]
        self.free.put_nowait(ch)


def connect(name):
    p = serial.Serial()
    p.port, p.baudrate, p.timeout = name, 115200, 0.1
    p.dtr = p.rts = False
    p.open()
    p.rts = True
    time.sleep(0.1)
    p.rts = False
    end = time.time() + 8
    while time.time() < end and b"main: ready" not in p.readline():
        pass
    time.sleep(0.3)
    p.reset_input_buffer()
    p.write(b"\ntunnel\n")
    end = time.time() + 3
    while time.time() < end:
        if p.readline().strip() == b"OK":
            p.baudrate = 230400
            time.sleep(0.1)
            p.reset_input_buffer()
            return p
    raise SystemExit("The bridge did not start the tunnel. Is it running the usbtest build?")


async def main(a):
    t = Tunnel(connect(a.port))
    threading.Thread(target=t.reader, args=(asyncio.get_running_loop(),), daemon=True).start()
    server = await asyncio.start_server(t.client, "127.0.0.1", a.listen)
    print(f"bridge at http://127.0.0.1:{a.listen}", flush=True)
    async with server:
        await server.serve_forever()


ap = argparse.ArgumentParser()
ap.add_argument("--port", default="/dev/cu.usbserial-0001")
ap.add_argument("--listen", type=int, default=8088)
asyncio.run(main(ap.parse_args()))
