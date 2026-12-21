"""Optional browser regression checks. Pass --live for the local board-backed Studio."""
import argparse
from pathlib import Path
from playwright.sync_api import sync_playwright, expect

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--live", action="store_true")
parser.add_argument("--screenshots", type=Path)
args = parser.parse_args()
with sync_playwright() as pw:
    browser = pw.chromium.launch()
    page = browser.new_page(viewport={"width":1440, "height":970})
    page.set_default_timeout(20000)
    errors = []
    page.on("pageerror", lambda exc: errors.append(str(exc)))
    page.on("requestfailed", lambda req: errors.append(req.url))
    def snap(name):
        if args.screenshots:
            page.screenshot(path=str(args.screenshots / (name + ".png")))
    def tap(name):
        page.get_by_role("button", name=name, exact=True).click()
    page.goto((root / "host/studio/index.html").as_uri())
    snap("studio")
    expect(page.locator("#notice")).to_contain_text("BROWSER_F64")
    expect(page.locator("#entropy button").first).to_contain_text("1.000")
    tap("Pin result")
    tap("Profile ×5")
    expect(page.locator("#runs tr")).to_have_count(2)
    page.select_option("#presetSel", "grover4")
    expect(page.locator("#outView")).to_contain_text("1011")
    page.select_option("#presetSel", "ghz10")
    expect(page.locator("#gateCount")).to_contain_text("10q")
    page.locator(".tool.t-h").drag_to(page.locator('td[data-col="0"][data-q="2"]'))
    expect(page.locator("#gateCount")).to_contain_text("11/64")
    expect(page.locator("#presetSel")).to_have_value("custom")
    tap("↶ Undo")
    expect(page.locator("#gateCount")).to_contain_text("10/64")
    tap("↷ Redo")
    expect(page.locator("#gateCount")).to_contain_text("11/64")
    page.once("dialog", lambda dialog: dialog.accept("Saved example"))
    tap("Save")
    page.select_option("#presetSel", "bell")
    page.select_option("#saved", "0")
    expect(page.locator("#gateCount")).to_contain_text("11/64")
    page.locator("#openFile").set_input_files(dict(name="test.qasm",mimeType="text/plain",
        buffer=b'OPENQASM 2.0; include "qelib1.inc"; qreg q[2]; h q[0]; cx q[0],q[1];'))
    tap("▶ Run Circuit")
    expect(page.locator("#entropy button")).to_have_count(2)
    expect(page.locator("#presetSel")).to_have_value("custom")
    tap("Measure 1 Shot")
    expect(page.locator("#shotBox")).to_contain_text("Sample")
    with page.expect_download() as dl:
        tap("OpenQASM ↓")
    assert 'ctrl(1) @ x' in dl.value.path().read_text()
    tap("Optical bench")
    page.evaluate("runProto('teleport')")
    expect(page.locator("#tpRes")).to_contain_text("State Fidelity")
    page.set_viewport_size({"width":390,"height":844})
    tap("Circuit lab")
    snap("mobile")
    assert page.evaluate("document.documentElement.scrollWidth <= innerWidth")
    site = root / "build/site/index.html"
    if site.exists():
        page.goto(site.as_uri())
        snap("website-phone")
        assert page.evaluate("document.documentElement.scrollWidth <= innerWidth")
        page.set_viewport_size({"width":1440,"height":970})
        snap("website")
        page.locator("[data-chip=cpu]").click()
        expect(page.locator("#part")).to_contain_text("ESP32")
        page.select_option("#case", "cross10")
        expect(page.locator("#caption")).to_contain_text("9 → 9")
        page.get_by_text("Open Studio", exact=False).click()
        expect(page.locator("#notice")).to_contain_text("BROWSER_F64")
        # Test the hosted client without opening any real port or permission prompt.
        expect(page.locator("#usbConnect")).to_be_visible()
        page.evaluate("""() => {
          const choices=[
            () => {throw new DOMException('Cancelled','NotFoundError')},
            () => ({getInfo:()=>({usbVendorId:0x303a})}),
            () => ({getInfo:()=>({usbVendorId:0x1a86}),open(){throw Error('Busy')}})
          ];
          Object.defineProperty(navigator,'serial',{value:{requestPort:async()=>choices.shift()()}});
        }""")
        for message in ('No port selected', 'ESP32 debug socket', 'Cannot open USB'):
            tap('Connect USB')
            expect(page.locator('#usbStatus')).to_contain_text(message)
            expect(page.locator('#engineSel')).to_have_value('browser')
            expect(page.locator('#pulseBtn')).to_be_disabled()
        fallback = browser.new_page()
        fallback.add_init_script("Object.defineProperty(navigator,'serial',{value:undefined})")
        fallback.goto((site.parent / 'studio/index.html').as_uri())
        expect(fallback.locator('#usbStatus')).to_contain_text("desktop Chrome or Edge")
        expect(fallback.locator('#usbConnect')).to_be_disabled()
        expect(fallback.locator('#notice')).to_contain_text("BROWSER_F64")
        fallback.close()
    if args.live:
        page.set_viewport_size({"width":1440,"height":970})
        page.goto("http://127.0.0.1:8765/?offline&preset=grover4")
        expect(page.locator("#notice")).to_contain_text("BROWSER_F64")
        expect(page.locator("#outView")).to_contain_text("1011")
        page.goto("http://127.0.0.1:8765/")
        expect(page.locator("#originBadge")).to_contain_text("FPGA_RESIDENT", timeout=20000)
        for preset in ("bell", "ghz3", "hzh", "ht4h", "dj4", "bv4", "grover4", "qft3", "qec5", "ghz10"):
            page.select_option("#presetSel", preset)
            engine = "FPGA_TILED" if preset == "ghz10" else "FPGA_RESIDENT"
            expect(page.locator("#originBadge")).to_contain_text(engine)
            tap("Verify FPGA vs ESP32")
            expect(page.locator("#verifyBox")).to_contain_text("PASS", timeout=15000)
            print("Verified", preset, flush=True)
        expect(page.locator("#verifyBox")).to_contain_text("1024 amplitudes")
        tap("Check with Qiskit")
        expect(page.locator("#notice")).to_contain_text("Qiskit vs Python f64 · PASS", timeout=35000)
        snap("live")
        page.select_option("#presetSel", "bell")
        expect(page.locator("#originBadge")).to_contain_text("FPGA_RESIDENT", timeout=20000)
    assert not errors, errors
    print("Studio checks passed")
    browser.close()
