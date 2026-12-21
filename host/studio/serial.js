/* SQC-1 Web Serial transport. Framing matches common/sqc_protocol.h. */
'use strict';
const ShrikeSerial = (() => {
  const uart = Object.freeze({usbVendorId:0x1a86, usbProductId:0x55d4});
  const names = {
    16:'HELLO', 17:'LOAD_FPGA', 33:'READ_RESULTS', 34:'GET_METRICS', 35:'Q_RUN_V2',
    48:'NTT', 49:'INTT', 51:'ML_KEM', 52:'SLH_DSA', 255:'ERROR'
  };
  const status = ['OK', 'Packet checksum failed', 'Invalid circuit or parameters',
    'FPGA unavailable', 'Could not load the FPGA image from LittleFS',
    'Incorrect FPGA image', 'Unsupported command. Check that the board has the Q_RUN_V2 firmware.'];
  const view = a => new DataView(a.buffer, a.byteOffset, a.length);
  const hex = a => Array.from(a, b => b.toString(16).padStart(2, '0')).join('');
  function crc(a) {
    let c = 0xffff;
    for (const byte of a) {
      c ^= byte << 8;
      for (let i=0; i<8; i++) c = ((c << 1) ^ (c & 0x8000 ? 0x1021 : 0)) & 0xffff;
    }
    return c;
  }
  function packet(seq, op, payload) {
    if (payload.length > 4096) throw Error('Packet too large');
    const raw = new Uint8Array(payload.length + 9);
    raw.set([0x51, 0x53, 1, seq, op, payload.length, payload.length >> 8]);
    raw.set(payload, 7);
    view(raw).setUint16(raw.length-2, crc(raw.subarray(0,-2)), true);
    return raw;
  }
  function encode(raw) {
    // An initial delimiter clears any partial input left by a port reset.
    const out = [0,0];
    let start = 1;
    for (const b of raw) {
      if (b) out.push(b);
      if (!b || out.length-start === 255) {
        out[start] = out.length-start;
        start = out.length;
        out.push(0);
      }
    }
    out[start] = out.length-start;
    out.push(0);
    return Uint8Array.from(out);
  }
  function decode(frame) {
    const out = [];
    for (let i=0; i<frame.length;) {
      const code = frame[i++];
      if (!code || i+code-1 > frame.length) return null;
      for (let j=1; j<code; j++) out.push(frame[i++]);
      if (code !== 255 && i<frame.length) out.push(0);
    }
    const b = Uint8Array.from(out), v = view(b);
    if (b.length<9 || b.length>4105 || b[0]!==0x51 || b[1]!==0x53 || b[2]!==1 ||
        v.getUint16(5,true)!==b.length-9 || v.getUint16(b.length-2,true)!==crc(b.subarray(0,-2))) return null;
    return b;
  }

  class Link {
    constructor(port, onLoss) {
      this.port = port;
      this.onLoss = onLoss;
      this.trace = [];
      this.seq = 0;
      this.count = 0;
      this.closed = false;
      this.tail = Promise.resolve();
    }
    async open() {
      const info = this.port.getInfo();
      if (info.usbVendorId===0x303a)
        throw Error('That is the ESP32 debug socket. Move the cable to the port marked UART on the back.');
      if (info.usbVendorId!==uart.usbVendorId || info.usbProductId!==uart.usbProductId)
        throw Error('Wrong USB device. Select USB Single Serial (CH9102) on the Shrike-Fi.');
      try {
        await this.port.open({baudRate:115200, dataBits:8, stopBits:1, parity:'none', flowControl:'none', bufferSize:8192});
      } catch {
        throw Error('Cannot open USB. Close local Studio, serial monitors and other tabs using this port, then reconnect.');
      }
      try {
        this.opened = true;
        // The CH9102 bridge uses these lines for ESP32 reset and boot mode.
        if (this.port.setSignals) await this.port.setSignals({dataTerminalReady:false,requestToSend:false});
        this.writer = this.port.writable.getWriter();
        this.reader = this.port.readable.getReader();
        this.pump = this.readLoop();
        // Some USB bridges reset the MCU on open. Never replay a circuit.
        for (let i=0; i<4; i++) {
          try { return await this.hello(1300); }
          catch (err) {
            if (this.closed || err.name!=='TimeoutError') throw err;
          }
        }
        throw Error('No SQC-1 response. Use the USB-to-UART socket (CH9102), check the firmware and try again.');
      } catch (err) {
        await this.close();
        throw err;
      }
    }
    async readLoop() {
      const frame = new Uint8Array(4128);
      let size = 0;
      try {
        while (!this.closed) {
          const {value, done} = await this.reader.read();
          if (done) break;
          for (const b of value) {
            if (b) {
              if (size < frame.length) frame[size++] = b;
              continue;
            }
            const rx = size && size<frame.length && decode(frame.subarray(0,size));
            size = 0;
            const job = this.pending;
            if (rx && job && rx[3] === job.seq && (rx[4] === job.op || rx[4] === 255)) job.resolve(rx);
          }
        }
      } catch {
        // Removing a cable can either close or reject the reader.
      } finally {
        this.reader.releaseLock();
        if (!this.closed) this.lost('USB disconnected. Reconnect the cable and select Connect USB.');
      }
    }
    lost(message) {
      if (this.closed) return;
      this.close();
      this.onLoss?.(message);
    }
    async close() {
      if (this.closed) return;
      this.closed = true;
      this.pending?.reject(Error('USB disconnected'));
      try { await this.reader?.cancel(); } catch {}
      await this.pump;
      try { await this.writer?.abort(); } catch {}
      this.writer?.releaseLock();
      try { if (this.opened) await this.port.close(); } catch {}
    }
    // One job owns image selection, all state chunks and metrics together.
    exclusive(job) {
      const result = this.tail.then(() => {
        if (this.closed) throw Error('Connect USB to run this operation.');
        return job();
      });
      this.tail = result.catch(() => {});
      return result;
    }
    async send(op, payload=[], deadline=5000) {
      if (this.closed) throw Error('USB disconnected');
      if (this.pending) throw Error('USB request already in progress');
      const seq = this.seq = this.seq % 250 + 1;
      const tx = packet(seq, op, payload), start = performance.now();
      let timer;
      const reply = new Promise((resolve,reject) => {
        this.pending = {seq,op,resolve,reject};
        timer = setTimeout(() => {
          const e = Error('Board timed out during '+names[op]+'. Reconnect USB and retry.');
          e.name = 'TimeoutError';
          reject(e);
        }, deadline);
      });
      let rx;
      try {
        const writing = this.writer.write(encode(tx));
        [rx] = await Promise.all([reply, writing]);
      } catch (err) {
        if (op!==16 || err.name!=='TimeoutError') this.lost(err.message);
        throw err;
      } finally {
        clearTimeout(timer);
        this.pending = null;
      }
      const preview = b => hex(b.slice(0,20)).toUpperCase().match(/../g).join(' ');
      this.trace.unshift({
        id:++this.count, ts:new Date().toLocaleTimeString(), seq, op:names[op], rsp_op:names[rx[4]],
        tx_hex:preview(tx), rx_hex:preview(rx), crc_tx:hex(tx.slice(-2)), crc_rx:hex(rx.slice(-2)),
        rtt_ms:+(performance.now()-start).toFixed(2)
      });
      if (this.trace.length>60) this.trace.pop();
      const body = rx.slice(7,-2);
      if (rx[4]===255) throw Error((body[0] && status[body[0]]) || 'Board rejected '+names[op]);
      return body;
    }
    async hello(timeout) {
      const b = await this.send(16,[],timeout);
      if (b.length!==7 || b[0]!==1 || b[2]!==0 || !view(b).getUint32(3,true) || view(b).getUint32(3,true)>524288)
        throw Error('Unexpected board response. Choose the Shrike-Fi UART port.');
      if (![0x50,0x51].includes(b[1]))
        throw Error('No supported FPGA image. Install the full firmware kit, including both FPGA files.');
      this.info = {connected:true, port:'USB · 115200 baud', fpga:b[1],
        fpga_name:({80:'ML-KEM',81:'Quantum'})[b[1]], free_sram:view(b).getUint32(3,true)};
      return this.info;
    }
    async select(id) {
      if ((await this.hello()).fpga === id) return;
      const b = await this.send(17,[id],8000);
      if (b.length!==6 || b[0]!==0 || b[1]!==id || (await this.hello()).fpga!==id)
        throw Error('The FPGA did not load the requested image.');
    }
  }
  return {uart,Link,packet,encode,decode,view,hex};
})();
if (typeof module!=='undefined') module.exports = ShrikeSerial;
