#!/usr/bin/env python3
"""End-to-end check against a real bridge and a real lamp, over the network. Takes about a minute.

  .venv/bin/python tools/e2e.py ble-dumblight-bridge-a1b2c3.local [--ota firmware/.pio/build/esp32dev/firmware.bin]

Uses the first added light, changes its colour repeatedly, and puts back what it found. What it asserts about
the light comes from the lamp's own reports: after each fade the bridge re-reads the lamp, and a state the
lamp does not confirm would be replaced.
"""
import argparse
import asyncio
import json
import statistics
import sys
import time

import aiohttp

JSON = {"Content-Type": "application/json"}
failures = 0


def check(name, ok, detail=""):
    global failures
    failures += not ok
    print(f"{'ok  ' if ok else 'FAIL'} {name} {detail}", flush=True)


async def main(host, ota):
    base = f"http://{host}/api"
    async with aiohttp.ClientSession(timeout=aiohttp.ClientTimeout(total=30)) as s:

        async def call(method, path, body=None, headers=JSON, raw=None):
            data = raw if raw is not None else (json.dumps(body) if body is not None else None)
            async with s.request(method, base + path, data=data, headers=headers) as r:
                text = await r.text()
                return r.status, (json.loads(text) if text else None)

        st, info = await call("GET", "/info")
        check("info", st == 200 and info["api"] == 1, f"{info['version']} heap {info['free_heap']}")
        async with s.get(f"http://{host}/") as r:
            page = await r.text()
            check("web page", r.status == 200 and "</html>" in page, f"{len(page)} bytes")

        # --- guards
        for name, method, path, body, headers, raw, want in [
            ("no content type", "POST", "/reboot", None, {}, b"", 415),
            ("form content type", "POST", "/reboot", None, {"Content-Type": "text/plain"}, b"{}", 415),
            ("foreign host", "GET", "/info", None, {"Host": "evil.example"}, None, 403),
            ("malformed json", "POST", "/scan", None, JSON, b"{", 400),
            ("deep nesting", "POST", "/scan", None, JSON, b"[" * 1000, 400),
            ("oversized body", "POST", "/scan", None, JSON, b" " * 5000, 413),
            ("unknown path", "GET", "/nope", None, JSON, None, 404),
            ("unknown light", "GET", "/lights/000000000000", None, JSON, None, 404),
            ("unconfirmed reset", "POST", "/factory_reset", {}, JSON, None, 400),
            ("garbage firmware", "POST", "/ota", None, {"Content-Type": "application/octet-stream"},
             b"\xe9" + b"x" * 8000, 400),
        ]:
            try:
                st, _ = await call(method, path, body, headers, raw)
            except aiohttp.ClientError as e:  # closed while we were still sending
                st = type(e).__name__
            check(f"guard: {name}", st == want, f"-> {st}")
        try:
            async with s.ws_connect(f"ws://{host}/api/ws", headers={"Origin": "http://evil.example"}):
                check("guard: foreign origin", False)
        except aiohttp.WSServerHandshakeError as e:
            check("guard: foreign origin", e.status == 403, f"-> {e.status}")

        # --- live events
        seen, last = [], {}

        async def listen():
            async with s.ws_connect(f"ws://{host}/api/ws") as ws:
                async for m in ws:
                    d = json.loads(m.data)
                    seen.append(d["type"])
                    last[d["type"]] = d

        listener = asyncio.create_task(listen())
        await asyncio.sleep(1)
        check("websocket snapshot", {"info", "lights"} <= set(seen), str(seen))

        lights = (await call("GET", "/lights"))[1]["lights"]
        light = next((x for x in lights if x["connected"]), None)
        check("a connected light", light is not None)
        if not light:
            return
        path, before = f"/lights/{light['id']}", light["state"]

        async def settle(name, body, wait, **want):
            st, _ = await call("POST", path + "/state", body)
            await asyncio.sleep(wait)
            got = (await call("GET", path))[1]["state"]
            pushed = next(x for x in last["lights"]["lights"] if x["id"] == light["id"])["state"]
            check(name, st == 202 and all(got[k] == v for k, v in want.items()) and pushed == got, f"{want}")

        await settle("red", {"rgb": [255, 0, 0], "brightness": 255}, 1.5, on=True, mode="rgb", rgb=[255, 0, 0])
        await settle("2 s fade to blue", {"rgb": [0, 0, 255], "transition": 2}, 3.5, rgb=[0, 0, 255])
        await settle("dim", {"brightness": 60}, 1.5, brightness=60, rgb=[0, 0, 255])
        await settle("white", {"white": True}, 1.5, mode="white", brightness=60)
        await settle("effect", {"effect": 37, "effect_speed": 80}, 1.5, mode="effect", effect=37)
        await settle("off", {"on": False}, 1.8, on=False)
        await settle("on with colour", {"rgb": [255, 80, 0], "brightness": 200}, 1.5, on=True, rgb=[255, 80, 0])
        for bad in ({}, {"brightness": 0}, {"rgb": [1, 2]}, {"white": True, "effect": 37}):
            check(f"rejects {bad}", (await call("POST", path + "/state", bad))[0] == 400)

        # --- a slider being dragged: 40 requests, the last one must win
        times = []
        for i in range(40):
            t = time.perf_counter()
            await call("POST", path + "/state", {"brightness": 60 + i * 4})
            times.append((time.perf_counter() - t) * 1000)
        await asyncio.sleep(1.5)
        got = (await call("GET", path))[1]["state"]["brightness"]
        check("burst of 40", got == 216, f"final {got}, median {statistics.median(times):.0f} ms, max {max(times):.0f} ms")

        # --- blink
        want = (await call("GET", path))[1]["state"]
        check("identify", (await call("POST", "/identify", {"address": light["address"]}))[0] == 202)
        check("identify busy", (await call("POST", "/identify", {"address": light["address"]}))[0] == 409)
        await asyncio.sleep(6)
        check("identify done", last.get("identify", {}).get("status") == "done")
        check("identify restores", (await call("GET", path))[1]["state"] == want)

        # --- scan while connected
        await call("POST", "/scan", {"duration": 3})
        await asyncio.sleep(4.5)
        check("scan ends", last.get("scan", {}).get("scanning") is False)
        check("light survives scan", (await call("GET", path))[1]["connected"])

        restore = {"brightness": before["brightness"], "transition": 0}
        if before["mode"] == "rgb":
            restore["rgb"] = before["rgb"]
        elif before["mode"] == "white":
            restore["white"] = True
        else:
            restore["effect"] = before["effect"]
        await call("POST", path + "/state", restore)
        await asyncio.sleep(1)
        if not before["on"]:
            await call("POST", path + "/state", {"on": False})
        info = (await call("GET", "/info"))[1]
        check("heap", info["min_free_heap"] > 25000, f"free {info['free_heap']}, lowest {info['min_free_heap']}")

        if ota:
            image = open(ota, "rb").read()
            t = time.time()
            st, _ = await call("POST", "/ota", headers={"Content-Type": "application/octet-stream"}, raw=image)
            check("update accepted", st == 200, f"{len(image)} bytes in {time.time() - t:.0f} s")
            back = None
            for _ in range(30):
                await asyncio.sleep(1)
                try:
                    back = (await call("GET", "/info"))[1]
                    if back["uptime"] < 30:
                        break
                except (aiohttp.ClientError, asyncio.TimeoutError):
                    pass
            check("back after update", bool(back) and back["uptime"] < 30 and back["reset_reason"] == "software")
        listener.cancel()


ap = argparse.ArgumentParser()
ap.add_argument("host")
ap.add_argument("--ota", metavar="FIRMWARE_BIN")
a = ap.parse_args()
asyncio.run(main(a.host, a.ota))
print(f"\n{failures} failure(s)")
sys.exit(bool(failures))
