"""Opt-in hardware regression for the static Studio. Only the chooser and port streams are adapted."""
import argparse
from pathlib import Path
import serial
from playwright.sync_api import sync_playwright, expect

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--port', required=True, help="Shrike-Fi CH9102 port, with other serial clients closed")
args = parser.parse_args()
studio = Path(__file__).resolve().parents[1] / 'build/site/studio/index.html'
if not studio.exists():
    parser.error('Run make site first')

device = serial.Serial(baudrate=115200, timeout=0.05, write_timeout=2, exclusive=True)
device.port = args.port
device.dtr = device.rts = False


def exchange(data):
    device.write(bytes(data))


def read():
    if not device.is_open:
        return []
    return list(device.read(min(256, device.in_waiting or 1)))


with sync_playwright() as pw:
    browser = pw.chromium.launch()
    page = browser.new_page(viewport={"width": 1440, "height": 980})
    errors = []
    page.on("pageerror", lambda exc: errors.append(str(exc)))
    page.on("request", lambda r: errors.append(r.url) if not r.url.startswith('file:') else None)
    page.route('**/*', lambda route: route.continue_() if route.request.url.startswith('file:') else route.abort())
    page.goto(studio.as_uri())
    # Bind only after opening our own static files. No server or forwarded API requests.
    page.expose_function("testOpen", device.open)
    page.expose_function("testClose", device.close)
    page.expose_function("testWrite", exchange)
    page.expose_function("testRead", read)
    page.evaluate("""() => {
      const port={
        getInfo:()=>({usbVendorId:0x1a86,usbProductId:0x55d4}),
        async open(options) {
          if (options.baudRate!==115200) throw Error('Unexpected baud rate');
          await testOpen();
          this.writable=new WritableStream({write:b=>testWrite(Array.from(b))});
          let active=true;
          this.readable=new ReadableStream({
            async pull(ctrl) {
              while (active) {
                const bytes=await testRead();
                if (active && bytes.length) { ctrl.enqueue(Uint8Array.from(bytes)); return; }
              }
            },
            cancel() {active=false;}
          });
        },
        async setSignals(){},
        close:()=>testClose()
      };
      Object.defineProperty(navigator,'serial',{value:{requestPort:async()=>port}});
    }""")

    def click(label):
        page.get_by_role("button", name=label, exact=True).click(timeout=5000)

    def wait(selector, text):
        expect(page.locator(selector)).to_contain_text(text, timeout=20000)

    def verify(width):
        click('Verify FPGA vs ESP32')
        wait('#verifyBox', 'PASS')
        wait('#verifyBox', str(1 << width) + ' amplitudes')
        print(page.locator('#verifyBox').inner_text())

    try:
        expect(page.locator('#mode-quantum')).to_be_hidden()
        click('Connect USB')
        wait('#usbTitle', 'connected')
        wait('#originBadge', 'FPGA_RESIDENT')
        click('Guide mode')
        click('Run Bell pair')
        click('See results')
        click('Take one shot')
        wait('#shotBox', 'Sample')
        click('Compare chips')
        wait('#verifyBox', 'PASS')
        click('Next')
        click('Finish')
        expect(page.locator('#tourOverlay')).to_be_hidden()
        print("PASS guided Bell pair")
        verify(2)
        page.select_option('#presetSel', 'ghz10')
        wait('#originBadge', 'FPGA_TILED')
        verify(10)
        page.locator('#openFile').set_input_files(dict(name='test.qasm', mimeType='text/plain',
            buffer=b'OPENQASM 3.0; qubit[12] q; x q[11]; ctrl @ x q[11],q[0]; swap q[0],q[1];'))
        wait('#gateCount', '12q')
        click('▶ Run Circuit')
        wait('#outView', '100000000010')
        verify(12)
        page.select_option('#engineSel', 'esp32')
        wait('#originBadge', 'ESP32-S3 CPU')
        click('Wire trace')
        wait('#traceBody', 'READ_RESULTS')
        click('Wire trace')
        click('Pulse Board LED')
        wait('#pulseResult', 'FPGA cycles')
        click('PQC lab')
        click('7-Stage NTT')
        click('Run on SLG47910 FPGA')
        wait('#nttMeta', 'roundtrip mismatches')
        assert page.locator('#nttMeta b').all_text_contents() == ['0/256', '0/256']
        print("PASS NTT / INTT")
        click('ML-KEM (FIPS 203)')
        for pid in range(3):
            page.select_option('#kemParam', str(pid))
            click('Run FPGA vs ESP32 on Board')
            wait('#kemOut', 'Outputs agree')
            wait('#kemOut', 'EXACT MATCH')
            print('PASS ML-KEM', pid)
        click('SLH-DSA (FIPS 205)')
        click('KeyGen + Sign + Verify on ESP32 HW SHA-256')
        wait('#slhOut', 'Valid Signature Verify')
        assert page.locator('#slhOut').inner_text().count('PASS') == 2
        print('PASS SLH-DSA')
        click('Hybrid key exchange demo')
        click('Run key exchange')
        wait('#hybOut', 'Demo keys match')
        print('PASS hybrid')
        click('Circuit lab')
        page.select_option('#presetSel', 'bell')
        page.select_option('#engineSel', 'fpga')
        wait('#originBadge', 'FPGA_RESIDENT')
        click('Disconnect')
        wait('#connPill', 'disconnected')
        expect(page.locator('#usbConnect')).to_be_enabled()
        expect(page.locator('#mode-quantum')).to_be_hidden()
        assert not device.is_open
        click('Connect USB')
        wait('#usbTitle', 'connected')
        click('Guide mode')
        page.evaluate("usbLink.lost('Cable removed')")
        wait('#usbStatus', 'Cable removed')
        expect(page.locator('#mode-quantum')).to_be_hidden()
        expect(page.locator('#tourOverlay')).to_be_hidden()
        page.wait_for_timeout(300)
        assert not device.is_open
        assert not errors, errors
        print("PASS quantum image restored, USB released, no network traffic")
    except Exception:
        for selector in ['#usbStatus', '#errBanner', '#notice', '#originBadge']:
            print(selector, page.locator(selector).inner_text())
        print(errors)
        raise
    finally:
        browser.close()
        device.close()
