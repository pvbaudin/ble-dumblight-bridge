#!/usr/bin/env python3
"""Acts as an Echo towards a real bridge with a connected lamp: discover, pair, control, read back.

  .venv/bin/python tools/e2e_hue.py HOST

Switches Hue emulation on for about 20 seconds, then puts the setting and the lamp back as they were.
"""
import http.client
import json
import re
import socket
import sys
import time

failures = 0


def check(name, ok, detail=""):
    global failures
    failures += not ok
    print(f"{'ok  ' if ok else 'FAIL'} {name} {detail}", flush=True)


def call(host, method, path, body=None, content_type="application/x-www-form-urlencoded"):
    c = http.client.HTTPConnection(host, 80, timeout=8)
    c.request(method, path, json.dumps(body) if body is not None else None,
              {"Content-Type": content_type} if body is not None else {})
    r = c.getresponse()
    text = r.read().decode()
    c.close()
    return r.status, json.loads(text) if text.startswith(("{", "[")) else text


def search(ip, target, wait=2.0):
    """All answers from the bridge to one SSDP search."""
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 2)
    s.settimeout(0.3)
    query = ("M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\n"
             f"MX: 1\r\nST: {target}\r\n\r\n").encode()
    found, end = [], time.time() + wait
    s.sendto(query, ("239.255.255.250", 1900))
    while time.time() < end:
        try:
            data, (addr, _) = s.recvfrom(2048)
        except TimeoutError:
            continue
        if addr == ip:
            found.append(data.decode())
    s.close()
    return found


def main(host):
    ip = socket.gethostbyname(host)
    api = lambda m, p, b=None: call(ip, m, "/api" + p, b, "application/json")
    before = api("GET", "/info")[1]
    light = next(x for x in api("GET", "/lights")[1]["lights"] if x["connected"])
    was = light["state"]
    try:
        api("PATCH", "/info", {"hue_emulation": False})
        time.sleep(2)
        off = [call(ip, "GET", "/description.xml")[0], call(ip, "GET", "/api/x/lights")[0],
               call(ip, "POST", "/api", {"devicetype": "Echo"}, "application/json")[0],
               call(ip, "PUT", "/api/x/lights/1/state", {"on": True}, "application/json")[0]]
        check("off: nothing answers", off == [404] * 4 and not search(ip, "ssdp:all"), str(off))

        st, info = api("PATCH", "/info", {"hue_emulation": True})
        check("switch on", st == 200 and info["hue_emulation"] and info["name"] == before["name"],
              f"heap {before['free_heap']} -> {info['free_heap']}")
        time.sleep(2)
        # Multicast over Wi-Fi may get lost; an Echo repeats its searches too.
        for target in ("ssdp:all", "upnp:rootdevice", "urn:schemas-upnp-org:device:basic:1"):
            tries = next((i for i in range(1, 6) if (answers := search(ip, target, 1.0))), 0)
            check(f"discovery: {target}", tries > 0, f"after {tries} tries")
        url = re.search(r"LOCATION: http://([\d.]+):80(/\S+)", answers[0]).groups() if tries else (ip, "/description.xml")
        st, xml = call(url[0], "GET", url[1])
        check("description", st == 200 and "Philips hue bridge 2015" in xml and url[0] == ip)

        user = call(ip, "POST", "/api", {"devicetype": "Echo"})[1][0]["success"]["username"]
        lights = call(ip, "GET", f"/api/{user}/lights")[1]
        n = next(k for k, v in lights.items() if v["name"] == light["name"])
        check("lights", lights[n]["state"]["reachable"], f"{n}: {lights[n]['type']}")

        times = []
        for body in ({"on": True, "bri": 102}, {"on": True, "hue": 43690, "sat": 254}, {"hue": 7000, "sat": 140},
                     {"on": True, "sat": 0, "hue": 0}, {"on": False}, {"on": True}):
            t = time.time()
            st, answer = call(ip, "PUT", f"/api/{user}/lights/{n}/state", body)
            times.append(time.time() - t)
            now = call(ip, "GET", f"/api/{user}/lights/{n}")[1]["state"]
            same = all(now[k] == v for k, v in body.items())
            time.sleep(2)  # by now the lamp has been asked what it really shows
            later = call(ip, "GET", f"/api/{user}/lights/{n}")[1]["state"]
            check(f"set {body}", st == 200 and all("success" in a for a in answer) and same
                  and all(later[k] == v for k, v in body.items()), "" if same else str(now))
        print(f"     answers in {min(times) * 1000:.0f}-{max(times) * 1000:.0f} ms")
        check("bad value", "error" in call(ip, "PUT", f"/api/{user}/lights/{n}/state", {"bri": "x"})[1][0])
        check("unknown light", "error" in call(ip, "GET", f"/api/{user}/lights/3")[1][0])
        check("own API still there", api("GET", f"/lights/{light['id']}")[0] == 200 and api("GET", "/wifi")[0] == 200)
        c = http.client.HTTPConnection(ip, 80, timeout=8)
        c.request("PUT", f"/api/{user}/lights/{n}/state", '{"on":false}', {"Host": "evil.example"})
        check("foreign host refused", c.getresponse().status == 403)
    finally:
        api("PATCH", "/info", {"hue_emulation": before.get("hue_emulation", False)})
        mode = ({"effect": was["effect"], "effect_speed": was["effect_speed"]} if was["mode"] == "effect" else
                {"white": True} if was["mode"] in ("white", "color_temp") else {"rgb": was["rgb"]})
        path = f"/lights/{light['id']}"
        api("POST", path + "/state", {"on": True, "brightness": was["brightness"], **mode})
        time.sleep(2)
        if not was["on"]:
            api("POST", path + "/state", {"on": False})
        end = api("GET", path)[1]["state"]
        check("restored", all(end[k] == was[k] for k in ("on", "mode", "brightness", "rgb")), str(end))
    print("FAILED" if failures else "all passed")


main(sys.argv[1])
sys.exit(failures > 0)
