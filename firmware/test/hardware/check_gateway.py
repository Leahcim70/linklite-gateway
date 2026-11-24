"""HTTP integration test: auth, validation, confirmed power/RGB, independent readback.

Run while connected to the gateway's setup Wi-Fi or home LAN. Restores the initial state.
"""
import argparse
import getpass
import json
import urllib.error
import urllib.request


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("url", help="e.g. http://linklite.local or http://192.168.4.1")
    parser.add_argument("--light", type=int, default=1)
    args = parser.parse_args()
    base = args.url.rstrip("/")
    credentials = urllib.request.HTTPPasswordMgrWithDefaultRealm()
    credentials.add_password(None, base, "admin", getpass.getpass("Gateway password: "))
    digest = urllib.request.HTTPDigestAuthHandler(credentials)
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}), digest)
    anonymous = urllib.request.build_opener(urllib.request.ProxyHandler({}))

    def request(path, body=None, expected=200, csrf=True, auth=True):
        # urllib retains the retry count after deliberate HTTP 4xx validation tests.
        digest.reset_retry_count()
        headers = {"Content-Type": "application/json"}
        if csrf:
            headers["X-Linklite"] = "1"
        req = urllib.request.Request(base + path, data=None if body is None else json.dumps(body).encode(), headers=headers)
        try:
            response = (opener if auth else anonymous).open(req, timeout=35)
        except urllib.error.HTTPError as exc:
            response = exc
        with response:
            assert response.code == expected, (path, response.code, expected, response.read())
            data = response.read()
        return json.loads(data) if expected == 200 else None

    request("/api/info", expected=401, auth=False)
    listing = request("/api/lights")
    assert args.light in [light["number"] for light in listing["lights"]]
    request("/api/power", {"light": args.light, "on": True}, expected=403, csrf=False)
    for body in ({}, {"light": 0, "on": True}, {"light": args.light, "on": "false"}, {"light": True, "on": True}):
        request("/api/power", body, expected=400)
    for body in ({"light": args.light, "r": 256, "g": 0, "b": 0},
                 {"light": args.light, "r": -1, "g": 0, "b": 0},
                 {"light": args.light, "r": 1.5, "g": 0, "b": 0},
                 {"light": args.light, "r": 1, "g": 0}):
        request("/api/rgb", body, expected=400)
    original = request(f"/api/state?light={args.light}")
    assert original["rgb"] is not None, "No color readback from light"
    try:
        for on in (False, True):
            assert request("/api/power", {"light": args.light, "on": on})["confirmed"]
            assert request(f"/api/state?light={args.light}")["on"] == on
        for rgb in ((255, 0, 0), (0, 255, 0), (0, 0, 255), (120, 30, 200)):
            color = dict(zip(("r", "g", "b"), rgb))
            assert request("/api/rgb", {"light": args.light, **color})["confirmed"]
            actual = request(f"/api/state?light={args.light}")["rgb"]
            assert all(abs(color[k] - actual[k]) <= 3 for k in color), (color, actual)
    finally:
        assert request("/api/rgb", {"light": args.light, **original["rgb"]})["confirmed"]
        assert request("/api/power", {"light": args.light, "on": original["on"]})["confirmed"]
    print("PASS: authentication, CSRF guard, input validation, power and RGB over HTTP; initial state restored")


if __name__ == "__main__":
    main()
