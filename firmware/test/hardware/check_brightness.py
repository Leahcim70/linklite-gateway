"""Exercise browser brightness against the physical band, then restore its original state."""
import argparse
import getpass
import requests
from requests.auth import HTTPDigestAuth
from playwright.sync_api import sync_playwright, expect


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('url')
    parser.add_argument('--browser')
    parser.add_argument('--light', type=int, default=1)
    args = parser.parse_args()
    base = args.url.rstrip('/')
    password = getpass.getpass('Gateway password: ')
    session = requests.Session()
    session.trust_env = False
    session.auth = HTTPDigestAuth('admin', password)

    def api(path, body=None):
        response = session.request('GET' if body is None else 'POST', base + path, json=body,
                                   headers={'X-Linklite': '1'}, timeout=35)
        response.raise_for_status()
        return response.json()

    original = api(f'/api/state?light={args.light}')
    assert original['rgb'] is not None, 'Cannot restore an unknown color'
    try:
        api('/api/rgb', {'light': args.light, 'r': 255, 'g': 128, 'b': 0})
        api('/api/power', {'light': args.light, 'on': True})
        with sync_playwright() as p:
            browser = p.chromium.launch(executable_path=args.browser)
            page = browser.new_page(http_credentials={'username': 'admin', 'password': password},
                                    viewport={'width': 390, 'height': 844})
            page.goto(base + '/')
            expect(page.locator('#read')).to_be_enabled(timeout=35000)
            if page.locator('#light').input_value() != str(args.light):
                page.locator('#light').select_option(str(args.light))
                expect(page.locator('#read')).to_be_enabled(timeout=35000)
            previous = api(f'/api/state?light={args.light}')['rgb']
            for level in (25, 70, 1, 40):
                previous_peak = max(previous.values())
                expected = {key: round((value / previous_peak if previous_peak else 1) * level * 255 / 100)
                            for key, value in previous.items()}
                page.locator('#brightness').fill(str(level))
                page.locator('#apply').click()
                expect(page.locator('#result')).to_have_text('Farbe und Helligkeit bestätigt.', timeout=35000)
                actual = api(f'/api/state?light={args.light}')['rgb']
                peak = max(actual.values())
                assert abs(peak - level * 255 / 100) <= 3, (level, actual)
                assert all(abs(actual[key] - expected[key]) <= 3 for key in expected), (expected, actual)
                print(f'{level}%: expected {expected}, read {actual}', flush=True)
                previous = actual
            page.locator('#color').fill('#0000ff')
            page.locator('#apply').click()
            expect(page.locator('#result')).to_have_text('Farbe und Helligkeit bestätigt.', timeout=35000)
            actual = api(f'/api/state?light={args.light}')['rgb']
            assert actual['r'] <= 3 and actual['g'] <= 3 and abs(actual['b'] - 102) <= 3, actual
            page.screenshot(path='/tmp/linklite-brightness-live.png', full_page=True, animations='disabled')
            browser.close()
    finally:
        api('/api/rgb', {'light': args.light, **original['rgb']})
        api('/api/power', {'light': args.light, 'on': original['on']})
    print('PASS: browser dimming 25/70/1/40%, hue preserved, color change preserves brightness; initial state restored')


if __name__ == '__main__':
    main()
