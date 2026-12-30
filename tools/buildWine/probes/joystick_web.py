"""Exercise the SDL3 browser backend, winebus and Wine using a local web build."""
import argparse
import functools
import http.server
import shutil
import tempfile
import threading
import time
import urllib.parse
import zipfile
from pathlib import Path

from playwright.sync_api import sync_playwright


class Handler(http.server.SimpleHTTPRequestHandler):
    def end_headers(self):
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        super().end_headers()

    def log_message(self, *args):
        pass


# Only the browser's device source is simulated. SDL must still enumerate,
# translate and poll the device. Leave navigator on pthread workers untouched.
GAMEPAD = """
(raw => {
    let connected = !raw;
    function sample() {
        const timestamp = performance.now();
        const pressed = Math.floor(timestamp / 550) % 2 === 1;
        return {
            connected, timestamp, index: 0, mapping: raw ? '' : 'standard',
            id: raw ? 'Boxedwine Test Stick' : 'Xbox 360 Controller (XInput STANDARD GAMEPAD)',
            axes: [pressed ? 0.8 : -0.8, 0, 0, 0],
            buttons: Array.from({length: raw ? 8 : 17}, (_, i) => {
                const down = pressed && (i === 0 || (!raw && (i === 6 || i === 15)));
                return {pressed: down, value: Number(down)};
            })
        };
    }
    Object.defineProperty(navigator, 'getGamepads', {value: () => [connected ? sample() : null]});
    window.connectStick = () => {
        connected = true;
        const event = new Event('gamepadconnected');
        event.gamepad = sample();
        window.dispatchEvent(event);
    };
})(RAW);
"""


def run(browser, url, directory, probes, raw):
    kind = "stick" if raw else "pad"
    programs = [("joy7.exe", "raw"), ("joy8.exe", "raw")] if raw else [
        ("joy8.exe", "pad"), ("panel.exe", "pad")]
    script = ["export WINEDEBUG=-all"]
    with zipfile.ZipFile(directory / (kind + ".zip"), "w") as overlay:
        for index, (program, mode) in enumerate(programs):
            overlay.write(probes / program, "home/username/.wine/drive_c/" + program)
            script.extend([f"/bin/wine c:/{program} c:/result{index}.txt {mode}",
                           f"/bin/cat /home/username/.wine/drive_c/result{index}.txt"])
        overlay.writestr("run.sh", "\n".join(script + ["echo PROBE_DONE", ""]))
    query = urllib.parse.urlencode(dict(root="wine.zip", overlay=kind + ".zip", linux="true",
                                        p="/bin/sh", args="/run.sh", auto="true",
                                        storage="memory", sound="false", resolution="640x480"))
    page = browser.new_page()
    page.add_init_script(GAMEPAD.replace("RAW", str(raw).lower()))
    messages, errors = [], []
    page.on("console", lambda message: messages.append(message.text.strip()))
    page.on("pageerror", lambda error: errors.append(str(error)))
    try:
        page.goto(url + "/boxedwine.html?" + query)
        deadline = time.monotonic() + 240
        connected = not raw
        while not errors and "PROBE_DONE" not in messages and time.monotonic() < deadline:
            if not connected and any(line.startswith("Launching ") for line in messages):
                page.evaluate("window.connectStick()")
                connected = True
            page.wait_for_timeout(250)
        passes = [line for line in messages if line.startswith("PASS ")]
        expected = ["PASS joystick"] * 2 if raw else ["PASS gamepad", "PASS joy.cpl"]
        if errors or "PROBE_DONE" not in messages or passes != expected:
            raise RuntimeError("\n".join(messages[-40:] + errors))
        print(kind, *passes, flush=True)
    finally:
        page.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("filesystem", type=Path)
    parser.add_argument("probes", type=Path)
    parser.add_argument("--channel", help="Playwright browser channel, for example chrome")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp, sync_playwright() as playwright:
        directory = Path(tmp)
        for source in args.build.iterdir():
            if source.suffix in (".js", ".css", ".html", ".wasm") and source.is_file():
                shutil.copyfile(source, directory / source.name)
        shutil.copyfile(args.filesystem, directory / "wine.zip")
        handler = functools.partial(Handler, directory=tmp)
        with http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler) as server:
            threading.Thread(target=server.serve_forever, daemon=True).start()
            browser = playwright.chromium.launch(channel=args.channel)
            try:
                for raw in (True, False):
                    run(browser, f"http://127.0.0.1:{server.server_port}", directory, args.probes, raw)
            finally:
                browser.close()
                server.shutdown()


if __name__ == "__main__":
    main()
