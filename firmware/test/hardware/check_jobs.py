"""Check management validation, async scan and optional configuration recovery.

Does not pair, reset or forget any band. --configure retries setup on an existing band.
"""
import argparse
import getpass
import time
import requests
from requests.auth import HTTPDigestAuth


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("url")
    parser.add_argument("--configure", type=int)
    args = parser.parse_args()
    base = args.url.rstrip("/")
    session = requests.Session()
    session.trust_env = False
    session.auth = HTTPDigestAuth("admin", getpass.getpass("Gateway password: "))

    def request(path, body=None, expected=200):
        response = session.request("GET" if body is None else "POST", base + path,
                                   json=body, headers={"X-Linklite": "1"}, timeout=35)
        assert response.status_code == expected, (path, response.status_code, response.text)
        return response.json()

    before = request("/api/lights")
    assert before["lights"], "An existing light is required for reset validation"
    number = before["lights"][0]["number"]
    request("/api/remove", {"light": number}, 400)
    request("/api/remove", {"light": number, "confirm": "true"}, 400)
    request("/api/remove", {"light": number, "confirm": False}, 400)
    request("/api/pair", {"address": "not-a-scanned-device"}, 400)
    request("/api/configure", {"light": -1}, 400)

    def wait_job(job):
        deadline = time.monotonic() + 180
        while time.monotonic() < deadline:
            start = time.monotonic()
            assert request("/api/info")["connected"]
            assert time.monotonic() - start < 3, "HTTP blocked by Bluetooth worker"
            current = request("/api/job")
            assert current["id"] == job["id"]
            if current["state"] == "done":
                assert current["ok"], current
                return current
            time.sleep(0.3)
        raise AssertionError("Bluetooth job did not finish")

    job = request("/api/scan", {}, 202)
    request("/api/scan", {}, 409)
    result = wait_job(job)
    assert isinstance(result["devices"], list)
    assert request("/api/lights") == before, "Scan changed the pairing records"
    if args.configure:
        wait_job(request("/api/configure", {"light": args.configure}, 202))
        assert request("/api/lights") == before
    print("PASS: explicit reset confirmation, scanned-device validation, single async job and responsive HTTP")


if __name__ == "__main__":
    main()
