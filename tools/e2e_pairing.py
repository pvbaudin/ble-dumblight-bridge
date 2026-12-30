#!/usr/bin/env python3
"""Remove the first light, find it again by scanning, blink it while it is not added, and add it back.

.venv/bin/python tools/e2e_pairing.py HOST
"""
import json
import sys
import time
import urllib.error
import urllib.request

BASE = f"http://{sys.argv[1]}/api"


def call(method, path, body=None):
    data = json.dumps(body).encode() if body is not None else (b"" if method != "GET" else None)
    req = urllib.request.Request(BASE + path, data, {"Content-Type": "application/json"}, method=method)
    try:
        with urllib.request.urlopen(req, timeout=15) as r:
            text = r.read()
            return r.status, json.loads(text) if text else None
    except urllib.error.HTTPError as e:
        return e.code, json.loads(e.read())


def wait(what, seconds, check):
    start = time.time()
    while time.time() - start < seconds:
        if value := check():
            print(f"ok   {what} ({time.time() - start:.1f} s)")
            return value
        time.sleep(0.3)
    sys.exit(f"FAIL {what}: nothing after {seconds} s")


def expect(what, got, want):
    print(f"{'ok  ' if got[0] == want else 'FAIL'} {what} -> {got[0]}")
    if got[0] != want:
        sys.exit(str(got))


light = call("GET", "/lights")[1]["lights"][0]
addr, name, path = light["address"], light["name"], f"/lights/{light['id']}"
state = light["state"]
expect("adding it twice is refused", call("POST", "/lights", {"address": addr}), 409)
expect("remove", call("DELETE", path), 204)
expect("removed light is gone", call("GET", path), 404)
time.sleep(1)  # the link closes and the lamp starts advertising again


def found():
    return next((d for d in call("GET", "/scan")[1]["devices"] if d["address"] == addr), None)


expect("scan", call("POST", "/scan", {"duration": 10}), 202)
device = wait("found by scanning", 12, lambda: (d := found()) and d["name"] and d["product_id"] and d)
print(f"     {device}")
assert device["supported"] and not device["added"]
expect("blink it during the scan, not added", call("POST", "/identify", {"address": addr}), 202)
expect("only one blink at a time", call("POST", "/identify", {"address": addr}), 409)
wait("blink finished", 25, lambda: call("POST", "/identify", {"address": "00:00:00:00:00:00"})[0] == 404)
assert call("GET", "/lights")[1]["lights"] == [], "blinking must not add it"
expect("add", call("POST", "/lights", {"address": addr, "name": name}), 201)
back = wait("connected", 25, lambda: (v := call("GET", path)[1])["connected"] and v)
# The bridge has forgotten what was asked for and only has the lamp's rounded values.
new = back["state"]
near = all(abs(a - b) <= 6 for a, b in zip([new["brightness"], *new["rgb"]], [state["brightness"], *state["rgb"]]))
same = near and (new["on"], new["mode"]) == (state["on"], state["mode"])
print(f"{'ok  ' if same else 'FAIL'} same state as before: {new}")
expect("rename", call("PATCH", path, {"name": "Désk ☀"}), 200)
assert call("GET", path)[1]["name"] == "Désk ☀"
expect("rename back", call("PATCH", path, {"name": name}), 200)
