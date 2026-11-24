"""Exercise the actual embedded page against controlled API responses in Chromium.

uv run --no-project --with playwright python test/host/gateway_ui_test.py [--browser PATH]
"""
import argparse
import json
from pathlib import Path
from urllib.parse import urlsplit, parse_qs
from playwright.sync_api import sync_playwright, expect


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--browser")
    args = parser.parse_args()
    source = (Path(__file__).resolve().parents[2] / "src/gateway_page.h").read_text()
    html = source.split('R"HTML(', 1)[1].split(')HTML"', 1)[0]
    lights = [{"number": 1, "configured": True}, {"number": 2, "configured": True}]
    states = {1: {"light": 1, "on": True, "rgb": {"r": 10, "g": 20, "b": 30}},
              2: {"light": 2, "on": False, "rgb": None}}
    calls = []
    job = {"id": 0, "state": "idle"}
    fail_state = False
    fail_pair = False
    fail_power = set()
    edit_during_read = False
    with sync_playwright() as p:
        browser = p.chromium.launch(executable_path=args.browser)
        page = browser.new_page(viewport={"width": 390, "height": 844})
        page.clock.install()
        errors = []
        page.on("pageerror", lambda error: errors.append(str(error)))

        def respond(route):
            nonlocal job, edit_during_read
            request = route.request
            path = urlsplit(request.url).path
            body = request.post_data_json if request.post_data else None
            calls.append((path, body))
            status = 200
            if path == "/":
                route.fulfill(content_type="text/html", body=html)
                return
            if path == "/api/info":
                result = {"connected": True, "ip": "192.168.1.50", "ssid": "HomeWLAN", "setup": False}
            elif path == "/api/lights":
                result = {"lights": lights}
            elif path == "/api/state":
                number = int(parse_qs(urlsplit(request.url).query)["light"][0])
                status = 502 if fail_state else 200
                result = {"error": "No answer"} if fail_state else states[number]
                if edit_during_read:
                    edit_during_read = False
                    page.locator("#color").fill("#ff8000")
            elif path in ("/api/power", "/api/rgb") and body["light"] in fail_power:
                status, result = 502, {"error": "Light did not confirm the command"}
            elif path in ("/api/power", "/api/rgb"):
                if path.endswith("power"):
                    states[body["light"]]["on"] = body["on"]
                else:
                    states[body["light"]]["rgb"] = {key: body[key] for key in ("r", "g", "b")}
                result = {"confirmed": True}
            elif path == "/api/job":
                result = job
            elif path in ("/api/scan", "/api/pair", "/api/remove", "/api/configure"):
                job = {"id": job["id"] + 1, "state": "done", "ok": True}
                if path.endswith("scan"):
                    job["devices"] = [{"address": "aa:bb:cc:dd:ee:ff", "rssi": -57}]
                elif path.endswith("pair"):
                    lights.append({"number": 3, "configured": not fail_pair})
                    states[3] = {"light": 3, "on": True, "rgb": {"r": 0, "g": 80, "b": 0}}
                    job["light"] = 3
                    job["ok"] = not fail_pair
                    if fail_pair:
                        job["error"] = "Keys saved; configuration incomplete"
                elif path.endswith("configure"):
                    next(light for light in lights if light["number"] == body["light"])["configured"] = True
                    job["light"] = body["light"]
                else:
                    assert body["confirm"] is True
                    lights[:] = [light for light in lights if light["number"] != body["light"]]
                    job["light"] = body["light"]
                status = 202
                result = {"id": job["id"], "state": "running"}
            else:
                raise AssertionError(path)
            route.fulfill(status=status, content_type="application/json", body=json.dumps(result))

        page.route("**/*", respond)
        page.goto("http://gateway.test/")
        expect(page.locator("#brightness")).to_have_value("12")
        expect(page.locator("#color")).to_have_value("#55aaff")
        # "Alle Bänder" comes first and is selected: power summarized, color from the first band reporting one.
        expect(page.locator("#light")).to_have_value("all")
        expect(page.locator("#power-state")).to_have_text("1 von 2 Bändern eingeschaltet.")
        expect(page.locator("#remove")).to_be_disabled()
        expect(page.locator("#network")).to_contain_text("HomeWLAN")
        # Idle polls must not collapse the controls, fade buttons or rebuild the selector.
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
        reads_before = sum(path == "/api/state" for path, _ in calls)
        page.clock.fast_forward(16000)
        page.wait_for_function("!busy && !refreshPromise")
        assert sum(path == "/api/state" for path, _ in calls) > reads_before
        assert page.evaluate("originalOption === document.querySelector('#light option')"), "Poll rebuilt band selection"
        assert page.evaluate("pollFlicker") == [], "Poll hid or disabled controls"
        edit_during_read = True
        page.clock.fast_forward(16000)
        page.wait_for_function("!refreshPromise")
        expect(page.locator("#color")).to_have_value("#ff8000")
        expect(page.locator("#apply")).to_be_enabled()
        page.locator("#light").select_option("2")
        expect(page.locator("#color-controls")).to_be_hidden()
        expect(page.locator("#power-state")).to_have_text("Band ist ausgeschaltet.")
        page.locator("#light").select_option("1")
        expect(page.locator("#color")).to_have_value("#55aaff")
        page.locator("#color").fill("#ff8000")
        reads = sum(path == "/api/state" for path, _ in calls)
        page.clock.fast_forward(16000)
        expect(page.locator("#color")).to_have_value("#ff8000")
        assert sum(path == "/api/state" for path, _ in calls) == reads, "Polling overwrote an unsent edit"
        page.locator("#apply").click()
        expect(page.locator("#rgb-value")).to_have_text("RGB 30, 15, 0")
        expect(page.locator("#brightness")).to_have_value("12")
        page.locator("#brightness").fill("50")
        page.clock.fast_forward(16000)
        expect(page.locator("#brightness-value")).to_have_text("50 %")
        page.locator("#apply").click()
        expect(page.locator("#rgb-value")).to_have_text("RGB 128, 64, 0")
        expect(page.locator("#brightness")).to_have_value("50")
        # A color change preserves brightness, rather than resetting it to full.
        page.locator("#color").fill("#00ff00")
        page.locator("#apply").click()
        expect(page.locator("#rgb-value")).to_have_text("RGB 0, 128, 0")
        # The MegaLight clamps zero RGB; use its separate power control to turn off.
        expect(page.locator("#brightness")).to_have_attribute("min", "1")
        page.locator("#brightness").fill("1")
        page.locator("#apply").click()
        expect(page.locator("#rgb-value")).to_have_text("RGB 0, 3, 0")
        # Other models may report black: do not invent a hue or trap the dimmer at zero.
        states[1]["rgb"] = {"r": 0, "g": 0, "b": 0}
        page.locator("#read").click()
        expect(page.locator("#brightness")).to_have_value("0")
        expect(page.locator("#color-state")).to_contain_text("Weiß")
        page.locator("#color").fill("#ff8000")
        page.locator("#brightness").fill("100")
        page.locator("#apply").click()
        expect(page.locator("#rgb-value")).to_have_text("RGB 255, 128, 0")
        page.locator("#off").click()
        expect(page.locator("#power-state")).to_have_text("Band ist ausgeschaltet.")

        fail_state = True
        page.locator("#read").click()
        expect(page.locator("#power-state")).to_have_text("Bandzustand nicht verfügbar.")
        expect(page.locator("#color-controls")).to_be_hidden()
        fail_state = False
        page.locator("#read").click()
        expect(page.locator("#color")).to_have_value("#ff8000")

        page.locator("#add").click()
        page.locator("#pair-close").click()
        assert not any(path == "/api/pair" for path, _ in calls)
        page.locator("#remove").click()
        page.locator("#remove-cancel").click()
        assert not any(path == "/api/remove" for path, _ in calls)

        # Partial pairing retains the record and offers configuration recovery.
        fail_pair = True
        page.locator("#add").click()
        page.locator("#scan").click()
        page.locator("#candidates button").click()
        expect(page.locator("#pair-status")).to_contain_text("Keys saved")
        page.locator("#pair-close").click()
        expect(page.locator("#configure")).to_be_visible()
        page.locator("#configure").click()
        expect(page.locator("#configure")).to_be_hidden()
        expect(page.locator("#color")).to_have_value("#00ff00")
        page.locator("#remove").click()
        expect(page.locator("#remove-description")).to_contain_text("Band 3")
        page.locator("#remove-confirm").click()
        expect(page.locator("#remove-dialog")).not_to_be_visible()
        assert next(body for path, body in reversed(calls) if path == "/api/remove") == {"light": 3, "confirm": True}

        # Normal pairing selects the new band and reads its state.
        fail_pair = False
        page.locator("#add").click()
        page.locator("#scan").click()
        page.locator("#candidates button").click()
        expect(page.locator("#pair-dialog")).not_to_be_visible()
        expect(page.locator("#light")).to_have_value("3")
        expect(page.locator("#color")).to_have_value("#00ff00")
        page.screenshot(path="/tmp/linklite-ui-mobile.png", full_page=True, animations="disabled")
        assert page.evaluate("document.documentElement.scrollWidth <= innerWidth"), "Mobile overflow"
        page.set_viewport_size({"width": 1280, "height": 900})
        page.screenshot(path="/tmp/linklite-ui-desktop.png", full_page=True, animations="disabled")
        assert page.evaluate("document.documentElement.scrollWidth <= innerWidth"), "Desktop overflow"

        # "Alle Bänder": every band is switched; a failing band does not stop the others.
        page.locator("#light").select_option("all")
        page.locator("#on").click()
        expect(page.locator("#power-state")).to_have_text("3 von 3 Bändern eingeschaltet.")
        page.locator("#off").click()
        expect(page.locator("#power-state")).to_have_text("Alle Bänder sind ausgeschaltet.")
        page.locator("#color").fill("#0000ff")
        page.locator("#apply").click()
        expect(page.locator("#result")).to_have_text("Farbe und Helligkeit bestätigt.")
        sent = [body for path, body in calls[-12:] if path == "/api/rgb"]
        assert sorted(body["light"] for body in sent) == [1, 2, 3], sent
        assert len({(body["r"], body["g"], body["b"]) for body in sent}) == 1, sent
        fail_power.add(2)
        page.locator("#on").click()
        expect(page.locator("#result")).to_have_text("Band 2 hat nicht bestätigt.")
        assert states[1]["on"] and states[3]["on"] and not states[2]["on"]
        expect(page.locator("#power-state")).to_have_text("2 von 3 Bändern eingeschaltet.")
        fail_power.clear()

        # No fake color or enabled light actions when no bands are registered.
        lights.clear()
        page.locator("#read").click()
        expect(page.locator("#power-state")).to_have_text("Kein Band gekoppelt.")
        expect(page.locator("#color-controls")).to_be_hidden()
        expect(page.locator("#on")).to_be_disabled()
        assert not errors, errors
        browser.close()
    print("PASS: 'all bands' selection (default, summary, power/color to every band, partial failure), stable idle polling, edits during in-flight reads, brightness, color/brightness independence, zero recovery, mobile/desktop layout, actual readback, selection, missing color/offline/empty states, pairing/recovery and confirmed removal dialogs")


if __name__ == "__main__":
    main()
