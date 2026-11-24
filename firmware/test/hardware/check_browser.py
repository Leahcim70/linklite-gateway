"""Read-only live browser check: actual band state and authentication across clients."""
import argparse
import getpass
import requests
from requests.auth import HTTPDigestAuth
from playwright.sync_api import sync_playwright, expect


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("url")
    parser.add_argument("--browser")
    args = parser.parse_args()
    base = args.url.rstrip("/")
    password = getpass.getpass("Gateway password: ")
    api = requests.Session()
    api.trust_env = False
    auth = HTTPDigestAuth("admin", password)
    before = api.get(base + "/api/lights", auth=auth, timeout=30).json()
    with sync_playwright() as p:
        browser = p.chromium.launch(executable_path=args.browser)
        context = browser.new_context(http_credentials={"username": "admin", "password": password},
                                      viewport={"width": 390, "height": 844})
        page = context.new_page()
        failures = []
        page.on("pageerror", lambda error: failures.append(str(error)))
        page.goto(base + "/")
        expect(page.locator("#read")).to_be_enabled(timeout=30000)
        number = int(page.locator("#light").input_value())
        state = api.get(base + f"/api/state?light={number}", auth=auth, timeout=30).json()
        if state["rgb"] is not None:
            peak = max(state['rgb'].values())
            color = "#" + "".join(f"{round(state['rgb'][key] * 255 / peak) if peak else 255:02x}" for key in ("r", "g", "b"))
            expect(page.locator("#brightness")).to_have_value(str(max(1, int(peak * 100 / 255 + .5)) if peak else 0))
            expect(page.locator("#color")).to_have_value(color)
        expected_power = "Band ist eingeschaltet." if state["on"] else "Band ist ausgeschaltet."
        expect(page.locator("#power-state")).to_have_text(expected_power)
        challenges = []
        page.on("response", lambda response: challenges.append(response.url) if response.status == 401 else None)
        for _ in range(3):
            assert api.get(base + "/api/info", timeout=30).status_code == 401
            page.locator("#read").click()
            expect(page.locator("#result")).to_have_text("Zustand aktualisiert.", timeout=30000)
        assert not challenges, "Browser login was challenged again: " + str(challenges)
        # Observe a real automatic refresh without interacting with the page.
        polls = []
        page.on("response", lambda response: polls.append(response.url) if '/api/state?' in response.url else None)
        page.evaluate("""() => {
            window.originalOption = document.querySelector('#light option');
            window.pollFlicker = [];
            new MutationObserver(records => {
                for (const r of records) {
                    if (r.oldValue !== r.target.getAttribute(r.attributeName))
                        window.pollFlicker.push(r.target.id + ':' + r.attributeName);
                }
            }).observe(document.querySelector('main'), {
                subtree: true, attributes: true, attributeOldValue: true,
                attributeFilter: ['hidden', 'disabled']
            });
        }""")
        page.wait_for_timeout(16000)
        page.wait_for_function("!refreshPromise", timeout=35000)
        assert polls, 'No automatic state refresh observed'
        assert page.evaluate("originalOption === document.querySelector('#light option')")
        assert page.evaluate("pollFlicker") == [], page.evaluate("pollFlicker")
        page.locator("#add").click()
        expect(page.locator("#pair-dialog")).to_be_visible()
        page.locator("#pair-close").click()
        page.locator("#remove").click()
        expect(page.locator("#remove-description")).to_contain_text(f"Band {number}")
        page.locator("#remove-cancel").click()
        page.screenshot(path="/tmp/linklite-live.png", full_page=True)
        assert not failures, failures
        context.close()
        browser.close()
    assert api.get(base + "/api/lights", auth=auth, timeout=30).json() == before
    print("PASS: automatic refresh without flicker, actual state displayed, no repeat browser authentication, dialogs open/cancel without changing pairings")


if __name__ == "__main__":
    main()
