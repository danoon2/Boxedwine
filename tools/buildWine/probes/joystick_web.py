"""Exercise the SDL3 browser backend, winebus and Wine using a local web build."""
import argparse
import functools
import http.server
import shutil
import struct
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


def check_reports(browser, url, directory):
    # Read the same 96-byte snapshots as winebus. Reopening the device gives
    # current state without depending on the number of intermediate SDL events.
    script = """for stage in initial moved replaced; do
    echo "$stage"
    /bin/sleep 1
    /bin/dd if=/dev/input/boxedwine-v1 bs=96 count=4 2>/dev/null | /usr/bin/hexdump -v -e '96/1 "%02x" "\\n"'
done
echo PROBE_DONE
"""
    with zipfile.ZipFile(directory / "reports.zip", "w") as overlay:
        overlay.writestr("run.sh", script)
    query = urllib.parse.urlencode(dict(root="wine.zip", overlay="reports.zip", linux="true",
                                        p="/bin/sh", args="/run.sh", auto="true",
                                        storage="memory", sound="false", resolution="640x480"))
    page = browser.new_page()
    page.add_init_script("""
        // Use both browser trigger layouts, with a gap before the first pad.
        const pads = Array.from({length: 5}, (_, index) => ({
            connected: true, timestamp: 1, index: index + 1,
            mapping: index === 0 || index === 3 ? 'standard' : '',
            id: index ? 'Stick ' + index : 'Xbox 360 Controller (XInput STANDARD GAMEPAD)',
            axes: index === 3 ? [0, 0, 0.75, 0, -1, -1] : [index === 2 ? -1 : 0, 0, 0, 0],
            buttons: Array.from({length: index === 0 || index === 3 ? 17 : 8}, (_, i) => {
                const pressed = index ? i === index : [0, 6, 15].includes(i);
                return {pressed, value: Number(pressed)};
            })
        }));
        Object.defineProperty(navigator, 'getGamepads', {value: () => [null, ...pads]});
        window.moveStick = () => {
            pads[1].axes[0] = 0.8;
            pads[1].timestamp++;
            pads[2].axes[0] = 0;
            pads[2].timestamp++;
            pads[3].axes[2] = 0;
            pads[3].axes[5] = 1;
            pads[3].timestamp++;
            pads[0].buttons.forEach(b => { b.pressed = false; b.value = 0; });
            pads[0].timestamp++;
        };
        window.removePad = () => {
            const event = new Event('gamepaddisconnected');
            event.gamepad = pads[0];
            event.gamepad.connected = false;
            pads[0] = null;
            window.dispatchEvent(event);
        };
    """)
    messages = []
    page.on("console", lambda message: messages.append(message.text.strip()))
    try:
        page.goto(url + "/boxedwine.html?" + query)
        for stage, action in [("moved", "moveStick()"), ("replaced", "removePad()"), ("PROBE_DONE", None)]:
            deadline = time.monotonic() + 30
            while stage not in messages:
                if time.monotonic() > deadline:
                    raise RuntimeError("\n".join(messages[-30:]))
                page.wait_for_timeout(25)
            if action:
                page.evaluate(action)

        def reports(stage, end):
            result = {}
            for line in messages[messages.index(stage) + 1:messages.index(end)]:
                if len(line) == 192:
                    instance, buttons, *axes, hat, slot = struct.unpack_from("<II8hB3xB", bytes.fromhex(line))
                    result[slot] = (instance, buttons, axes, hat)
            assert set(result) == {0, 1, 2, 3}, (stage, result)
            return result

        initial = reports("initial", "moved")
        moved = reports("moved", "replaced")
        replaced = reports("replaced", "PROBE_DONE")
        assert initial[0][1:] == (1 | (1 << 11), [0, 0, 0, 0, 32767, 0, 0, 0], 2), initial
        assert initial[1][1] == 2 and initial[1][2][0] == 0, initial
        assert initial[2][2][0] == -32767, initial
        assert initial[3][2] == [0, 0, 24575, 0, 0, 0, 0, 0], initial
        assert moved[0][1:] == (0, [0] * 8, 0), moved
        assert moved[1][2][0] == 26213 and moved[2][2][0] == 0, moved
        assert moved[3][2] == [0, 0, 0, 0, 0, 32767, 0, 0], moved
        assert replaced[0][0] != initial[0][0] and replaced[0][1] == 16, replaced
        assert all(replaced[i] == moved[i] for i in range(1, 4)), replaced
        print("PASS initial controls, first motion, release and slot reuse", flush=True)
    finally:
        page.close()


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
                check_reports(browser, f"http://127.0.0.1:{server.server_port}", directory)
                for raw in (True, False):
                    run(browser, f"http://127.0.0.1:{server.server_port}", directory, args.probes, raw)
            finally:
                browser.close()
                server.shutdown()


if __name__ == "__main__":
    main()
