const assert = require('node:assert/strict');
const test = require('node:test');
const {Link, packet, encode, decode, hex} = require('../studio/serial.js');

function fakePort(handle) {
  let stream;
  const port = {
    getInfo:()=>({usbVendorId:0x1a86, usbProductId:0x55d4}),
    async open({baudRate}) { assert.equal(baudRate, 115200); },
    readable:new ReadableStream({start(c){ stream=c; }}),
    writable:new WritableStream({write(frame){ handle(decode(frame.slice(1,-1)),stream); }}),
    async close() {
      assert.ok(!this.readable.locked && !this.writable.locked);
      this.released=true;
    }
  };
  return port;
}
const hello = [1,81,0,0x90,0x1e,4,0];

test('wire format matches the Python codec, including COBS runs over 254 bytes',()=>{
  assert.equal(hex(encode(packet(1,16,[]))),'000651530101100103ca8200');
  for (const n of [0,254,514,2054,4096]) {
    const raw=packet(250,33,new Uint8Array(n).fill(0xff));
    const framed=encode(raw);
    assert.deepEqual(decode(framed.slice(1,-1)),raw);
    raw[7]^=1;
    assert.equal(decode(encode(raw).slice(1,-1)),null);
  }
  assert.equal(decode(Uint8Array.of(255,2,1)),null);
});

test('ignore boot output, stale sequence, wrong opcode and corrupt CRC in fragmented USB reads',async()=>{
  const port=fakePort(([,,,seq,op],stream)=>{
    stream.enqueue(Uint8Array.of(47,89,23));
    stream.enqueue(encode(packet(seq+1,op,[])));
    stream.enqueue(encode(packet(seq,op+1,[])));
    const damaged=packet(seq,op,hello);
    damaged[9]^=1;
    stream.enqueue(encode(damaged));
    const good=encode(packet(seq,op,hello));
    stream.enqueue(good.slice(0,5));
    stream.enqueue(good.slice(5));
  });
  const link=new Link(port);
  assert.equal((await link.open()).free_sram,269968);
  assert.equal(link.trace.length,1);
  await link.close();
  assert.equal(port.released,true);
});

test('unplug during a job aborts queued operations and never repeats a circuit',async()=>{
  const sent=[];
  const port=fakePort(([,,,seq,op],stream)=>{
    sent.push(op);
    if(op===16) stream.enqueue(encode(packet(seq,op,hello)));
    else stream.close();
  });
  let lost=0;
  const link=new Link(port,()=>lost++);
  await link.open();
  const jobs=await Promise.allSettled([1,2].map(()=>link.exclusive(()=>link.send(35))));
  assert.ok(jobs.every(job=>job.status==='rejected'));
  assert.deepEqual(sent,[16,35]);
  assert.equal(lost,1);
  await new Promise(resolve=>setImmediate(resolve));
  assert.ok(port.released);
});

test('reject unsupported commands and close the connection on a missing data reply',async()=>{
  const sent=[];
  const port=fakePort(([,,,seq,op],stream)=>{
    sent.push(op);
    if(op===16) stream.enqueue(encode(packet(seq,op,hello)));
    if(op===35) stream.enqueue(encode(packet(seq,255,[6])));
  });
  const link=new Link(port);
  await link.open();
  await assert.rejects(link.send(35),/Q_RUN_V2/);
  await assert.rejects(link.send(34,[],10),/timed out/);
  assert.deepEqual(sent,[16,35,34]);
  assert.ok(link.closed);
});
