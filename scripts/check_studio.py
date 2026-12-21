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
    expect.set_options(timeout=15000)
    errors = []
    page.on("pageerror", lambda exc: errors.append(str(exc)))
    page.on("requestfailed", lambda req: errors.append(req.url))
    def snap(name):
        if args.screenshots:
            page.screenshot(path=str(args.screenshots / (name + ".png")))
    def tap(name):
        page.get_by_role("button", name=name, exact=True).click()
    def locked():
        expect(page.locator("#usbPanel")).to_be_visible()
        expect(page.locator("#guideMenu [data-lesson]")).to_have_count(21)
        expect(page.locator("#guideBtn")).to_be_hidden()
        expect(page.locator(".modes")).to_be_hidden()
        expect(page.locator("#pulseBtn")).to_be_disabled()
        expect(page.locator("#circuitTbl")).to_be_hidden()
        expect(page.locator("#engineSel option")).to_have_count(3)
        assert page.evaluate("!boardReady && !lastResult && !Shrike.simulate")
        # Each preset and non-circuit tab has a guide. Trying to start one while locked must do nothing.
        assert page.evaluate("""() => {
            const targets=[...document.querySelectorAll('#presetSel option, [data-experiment]')]
                .map(el=>el.dataset.experiment || el.value).filter(id=>!['empty','custom'].includes(id));
            return targets.length===21 && new Set(guideOrder).size===21 &&
              targets.every(id=>guideOrder.includes(id) && lessons[id].steps.length>=3 &&
                questions[id].every(Boolean) && (startTour(id),tourIdx===-1));
        }""")
        expect(page.locator("#tourOverlay")).to_be_hidden()
    page.goto((root / "host/studio/index.html").as_uri() + "?offline&preset=bell")
    locked()
    snap("studio")
    page.set_viewport_size({"width":390,"height":844})
    snap("mobile")
    assert page.evaluate("document.documentElement.scrollWidth <= innerWidth")
    site = root / "build/site/index.html"
    if site.exists():
        page.goto(site.as_uri())
        snap("website-phone")
        assert page.evaluate("document.documentElement.scrollWidth <= innerWidth")
        page.set_viewport_size({"width":1440,"height":970})
        snap("website")
        expect(page.locator("#part")).to_contain_text("UART")
        assert page.locator(".front img").evaluate("img => img.naturalWidth > 0")
        page.locator("[data-chip=power]").click()
        expect(page.locator("#part")).to_contain_text("Power")
        page.locator("[data-chip=cpu]").click()
        expect(page.locator("#part")).to_contain_text("ESP32")
        board = page.locator(".front").bounding_box()
        assert board["width"] > 2 * board["height"]
        tap("Back")
        expect(page.locator("#detail")).to_contain_text("Upper")
        snap("board-back")
        tap("Logical view")
        expect(page.locator("#logicView img")).to_be_visible()
        assert page.locator("#architecture img").evaluate("img => img.naturalWidth > 0")
        snap("board-logic")
        tap("Front")
        expect(page.locator("#detail")).to_contain_text("Lower")
        page.select_option("#case", "cross10")
        expect(page.locator("#caption")).to_contain_text("9 → 9")
        page.get_by_role("link", name="Open Studio →").click()
        locked()
        # Test the hosted client without opening any real port or permission prompt.
        expect(page.locator("#usbConnect")).to_be_visible()
        page.evaluate("""() => {
          const choices=[
            () => {throw new DOMException('Cancelled','NotFoundError')},
            () => ({getInfo:()=>({usbVendorId:0x303a})}),
            () => ({getInfo:()=>({usbVendorId:0x1a86,usbProductId:1})}),
            () => ({getInfo:()=>ShrikeSerial.uart,open(){throw Error('Busy')}}),
            () => {throw new DOMException('Denied','SecurityError')},
            () => {
              let rx;
              return {getInfo:()=>ShrikeSerial.uart, open:async()=>{}, close:async()=>{},
                readable:new ReadableStream({start(c){rx=c;}}),
                writable:new WritableStream({write(frame){
                  const [,,,seq,op]=ShrikeSerial.decode(frame.slice(1,-1));
                  const bad=op===16?[1,81,0,0x90,0x1e,4,0]:op===35?new Uint8Array(18):
                    [0,0,2,0,158,...new Uint8Array(19)];
                  rx.enqueue(ShrikeSerial.encode(ShrikeSerial.packet(seq,op,bad)));
                }})};
            }
          ];
          Object.defineProperty(navigator,'serial',{value:{requestPort:async({filters})=>{
            if (filters.length!==1 || filters[0].usbVendorId!==0x1a86 || filters[0].usbProductId!==0x55d4)
              throw Error('Unexpected filter');
            return choices.shift()();
          }}});
        }""")
        for message in ('No port selected', 'ESP32 debug socket', 'Wrong USB device', 'Cannot open USB',
                        'permission blocked', 'FPGA self-test failed'):
            tap('Connect USB')
            expect(page.locator('#usbStatus')).to_contain_text(message)
            locked()
            expect(page.locator('#pulseBtn')).to_be_disabled()
        fallback = browser.new_page()
        fallback.add_init_script("Object.defineProperty(navigator,'serial',{value:undefined})")
        fallback.goto((site.parent / 'studio/index.html').as_uri())
        expect(fallback.locator('#usbStatus')).to_contain_text("desktop Chrome or Edge")
        expect(fallback.locator('#usbConnect')).to_be_disabled()
        expect(fallback.locator("#mode-quantum")).to_be_hidden()
        fallback.close()
    if args.live:
        page.set_viewport_size({"width":1440,"height":970})
        page.goto("http://127.0.0.1:8765/?offline&preset=grover4")
        expect(page.locator("#originBadge")).to_contain_text("FPGA_RESIDENT")
        expect(page.locator("#outView")).to_contain_text("1011")
        page.goto("http://127.0.0.1:8765/")
        expect(page.locator("#originBadge")).to_contain_text("FPGA_RESIDENT")
        assert page.request.post("http://127.0.0.1:8765/api/quantum/run", data={"backend":"host"}).status == 400
        tap("Guide mode")
        page.locator("#guideWhy summary").click()
        expect(page.locator("#guideWhy p")).to_be_visible()
        tap("Run Bell pair")
        expect(page.locator("#tourTitle")).to_contain_text("Follow the wires")
        snap("guide")
        tap("All 21 experiments")
        expect(page.locator("#guideMenu [data-lesson]")).to_have_count(21)
        snap("guide-index")
        tap("Double slit")
        expect(page.locator("#opt-slit")).to_be_visible()
        tap("Show 50 dots")
        expect(page.locator("#slitNLbl")).to_have_text("50")
        tap("Show 2,000")
        expect(page.locator("#slitNLbl")).to_have_text("2000")
        tap("All 21 experiments")
        tap("Seven-stage transform")
        expect(page.locator("#pqc-ntt")).to_be_visible()
        tap("All 21 experiments")
        tap("Bell pair")
        tap("Exit")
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
        page.set_viewport_size({"width":1440,"height":970})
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
