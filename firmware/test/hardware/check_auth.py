"""Reproduce competing Digest challenges without changing any light.

uv run --with requests python test/hardware/check_auth.py http://192.168.1.50
"""
import argparse
import getpass
import requests
from requests.auth import HTTPDigestAuth


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("url")
    args = parser.parse_args()
    password = getpass.getpass("Gateway password: ")
    url = args.url.rstrip("/") + "/api/info"
    client = requests.Session()
    client.trust_env = False
    auth = HTTPDigestAuth("admin", password)
    assert client.get(url, auth=auth, timeout=30).status_code == 200
    for _ in range(10):
        # A second browser/HA starts authentication while the first keeps its nonce.
        assert client.get(url, timeout=30).status_code == 401
        header = auth.build_digest_header("GET", url)
        response = client.get(url, headers={"Authorization": header}, timeout=30)
        assert response.status_code == 200, "Another client's challenge invalidated the browser login"
    auth._thread_local.chal["nonce"] = "expired-test-nonce"
    response = client.get(url, headers={"Authorization": auth.build_digest_header("GET", url)}, timeout=30)
    assert response.status_code == 401
    assert "stale=true" in response.headers.get("WWW-Authenticate", ""), "Expired nonce must not prompt for a new password"
    assert client.get(url, auth=HTTPDigestAuth("admin", password + "wrong"), timeout=30).status_code == 401
    print("PASS: competing clients, expired nonce retry and wrong-password rejection")


if __name__ == "__main__":
    main()
