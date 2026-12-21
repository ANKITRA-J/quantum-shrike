/* Browser equivalent of the board operations in studio_server.py. */
'use strict';
const ShrikeBoard = (() => {
  const {view, hex} = ShrikeSerial;
  const QUANTUM = 0x51, MLKEM = 0x50;
  const u16 = (b,p) => view(b).getUint16(p,true);
  const u32 = (b,p) => view(b).getUint32(p,true);
  const signed = (b,p) => view(b).getInt16(p,true);
  function check(bytes, size, ...header) {
    if (bytes.length!==size || !header.every((v,i)=>bytes[i]===v))
      throw Error('Unexpected SQC-1 reply. Check firmware and reconnect the board.');
  }

  function circuitBytes(n, ops, backend) {
    Shrike.validate(n,ops);
    if (n>12) throw Error('Standard Shrike-Fi firmware supports up to 12 qubits.');
    const bytes = new Uint8Array(3+4*ops.length);
    bytes.set([backend,n,ops.length]);
    ops.forEach(({op,target,swap=0,ctrl=0},i)=>{
      const word = (op<<20) | (target<<16) | (swap<<12) | ((ctrl&511)<<3) | ((ctrl>>9)<<24);
      view(bytes).setUint32(3+4*i,word,true);
    });
    return bytes;
  }

  async function run(link, body) {
    const start = performance.now();
    const {n_qubits:n,uops,backend} = body;
    if (!['fpga','tiled','esp32'].includes(backend)) throw Error('Choose a board engine.');
    const be = backend==='esp32' ? 2 : Number(n>9);
    const bytes = circuitBytes(n,uops,be);
    if (be!==2) await link.select(QUANTUM);
    const size = 1<<n;
    const reply = await link.send(0x23,bytes,5000+30*uops.length*Math.max(1,size/512));
    check(reply,n<=9 ? 2+4*size : 2,0,be);
    const raw = new Uint8Array(4*size);
    if (n<=9) raw.set(reply.subarray(2));
    else for (let offset=0; offset<size; offset+=512) {
      const cursor = [offset&255,offset>>8,0,2];
      const chunk = await link.send(0x21,cursor);
      check(chunk,2054,0,be,...cursor);
      raw.set(chunk.subarray(6),4*offset);
    }
    const m = await link.send(0x22);
    check(m,24,0,be,n,0);
    const metrics = {fpga_cycles:u32(m,4),fpga_us:u32(m,8),spi_us:u32(m,12),
                     total_us:u32(m,16),tile_ops:u32(m,20)};
    const ref = Shrike.amplitudes(n,uops);
    const amp = {r:new Float64Array(size),i:new Float64Array(size)};
    let delta = 0;
    for (let j=0; j<size; j++) {
      // The host link sends imaginary first, then real (both signed Q2.14).
      amp.i[j]=signed(raw,4*j)/16384;
      amp.r[j]=signed(raw,4*j+2)/16384;
      delta=Math.max(delta,Math.hypot(amp.r[j]-ref.r[j],amp.i[j]-ref.i[j]));
    }
    const data=Shrike.readout(body,amp,start);
    const name=['FPGA_RESIDENT','FPGA_TILED','ESP32_SW'][be];
    const result = {...data, metrics, backend:name, personality:be===2?null:QUANTUM,
      origin:be===2?'ESP32_CPU':'SLG47910_FPGA', max_err:+delta.toPrecision(5),
      analysis:'USB · '+name+' returned '+size.toLocaleString()+' amplitudes. '+
        data.active_states+' populated states before readout noise. Board time '+(metrics.total_us/1000).toFixed(3)+' ms.'};
    return {raw,result};
  }

  // A bridge ID alone is shared by many unrelated development boards.
  async function identify(link) {
    const {raw,result}=await run(link,{backend:'fpga',n_qubits:2,shots:1,seed:42,
      uops:[{op:4,target:0},{op:1,target:1,ctrl:1}]}).catch(err=>{
        throw Error('FPGA self-test failed. Check the SQC-1 firmware kit. '+err.message);
      });
    const bell=[0,11585,0,0,0,0,0,11585];
    if (!result.metrics.fpga_cycles || !bell.every((v,i)=>signed(raw,2*i)===v))
      throw Error('Shrike-Fi FPGA self-test failed. Check the board and install the complete SQC-1 firmware kit.');
    link.verified=true;
  }

  async function verify(link,body) {
    const fpga=await run(link,{...body,backend:'fpga'});
    const cpu=await run(link,{...body,backend:'esp32'});
    const n=body.n_qubits;
    let mismatches=0,first_difference=null;
    for(let j=0;j<1<<n;j++) {
      if(u32(fpga.raw,4*j)===u32(cpu.raw,4*j)) continue;
      mismatches++;
      const pair = b => [signed(b,4*j+2),signed(b,4*j)].join(',');
      first_difference ??= {label:'|'+j.toString(2).padStart(n,'0')+'⟩',fpga:pair(fpga.raw),esp32:pair(cpu.raw)};
    }
    return {n_qubits:n,checked:1<<n,bit_exact_fpga_vs_esp32:mismatches===0,mismatches,first_difference,
      fpga_cycles:fpga.result.metrics.fpga_cycles,fpga_max_err_vs_f64:fpga.result.max_err};
  }

  async function pulse(link) {
    const start=performance.now();
    const uops=Array.from({length:36},(_,i)=>({op:4,target:i%9}));
    let fpga_cycles=0;
    for(let i=0;i<4;i++){
      const {result}=await run(link,{backend:'fpga',n_qubits:9,uops,shots:1,seed:0});
      fpga_cycles+=result.metrics.fpga_cycles;
    }
    if(!fpga_cycles) throw Error('The FPGA reported no activity.');
    return {fpga_cycles,elapsed_ms:Math.round(performance.now()-start)};
  }

  async function ntt(link,{mul,add}) {
    if(!Number.isSafeInteger(mul*256) || !Number.isSafeInteger(add)) throw Error('Use integer coefficients.');
    const mod=x=>((x%3329)+3329)%3329;
    const a=Array.from({length:256},(_,i)=>mod(i*mod(mul)+mod(add)));
    const input=new Uint8Array(512);
    a.forEach((v,i)=>view(input).setUint16(2*i,v,true));
    // Intermediate layers are a reference visualization. Compare both hardware endpoints.
    const stages=[a.slice()];
    let k=1;
    for(let len=128;len>=2;len/=2) {
      for(let i=0;i<256;i+=2*len) {
        let z=1;
        for(let bit=0;bit<7;bit++) z=mod(z*z*((k>>bit)&1?17:1));
        k++;
        for(let j=i;j<i+len;j++){
          const t=z*a[j+len], u=a[j];
          a[j]=mod(u+t);
          a[j+len]=mod(u-t);
        }
      }
      stages.push(a.slice());
    }
    const start=performance.now();
    await link.select(MLKEM);
    const forward=await link.send(0x30,input);
    check(forward,514,0,MLKEM);
    const inverse=await link.send(0x31,forward.subarray(2));
    check(inverse,514,0,MLKEM);
    const mismatches=(b,expected)=>expected.filter((v,i)=>u16(b,2+2*i)!==v).length;
    return {stages,ntt_mismatches:mismatches(forward,a),roundtrip_mismatches:mismatches(inverse,stages[0]),
      elapsed_ms:Math.round(performance.now()-start)};
  }

  async function kem(link,{param_id:id,tamper=false,noise=0},hw,inputs=[]) {
    if (![0,1,2].includes(id) || !Number.isInteger(noise) || noise<0 || noise>1200)
      throw Error('Check ML-KEM parameters.');
    if (hw) await link.select(MLKEM);
    const payload=Uint8Array.of(id,Number(hw),Number(tamper),noise,noise>>8,...inputs);
    const b=await link.send(0x33,payload,10000);
    check(b,155,0,id,Number(hw));
    return {param_name:'ML-KEM-'+[512,768,1024][id],ss_match:!!b[3],fo_rejected:!!b[4],
      noise_margin:signed(b,5),ek_bytes:u16(b,7),dk_bytes:u16(b,9),ct_bytes:u16(b,11),
      ntt_calls:u32(b,13),intt_calls:u32(b,17),fpga_ntt_us:u32(b,21),spi_us:u32(b,25),total_us:u32(b,29),
      ss_enc:hex(b.slice(33,65)),ss_dec:hex(b.slice(65,97)),ss_tampered:hex(b.slice(97,129)),
      ek_preview:hex(b.slice(129,145)),ct_preview:hex(b.slice(145))};
  }

  async function compareKem(link,body) {
    if(body.raw_kpke) throw Error('Raw K-PKE requires local Python Studio.');
    const inputs=crypto.getRandomValues(new Uint8Array(96));
    const hw=await kem(link,body,true,inputs);
    const sw=await kem(link,body,false,inputs);
    const keys=['ss_enc','ss_dec','ss_tampered','ek_preview','ct_preview','noise_margin'];
    return {hw,sw,paired_match:keys.every(key=>hw[key]===sw[key])};
  }

  async function hybrid(link,body) {
    const start=performance.now(), subtle=crypto.subtle;
    const generate=()=>subtle.generateKey('X25519',false,['deriveBits']);
    const derive=(a,b)=>subtle.deriveBits({name:'X25519',public:b.publicKey},a.privateKey,256);
    let alice,bob;
    try { [alice,bob]=await Promise.all([generate(),generate()]); }
    catch { throw Error('This browser lacks X25519. Use current desktop Chrome or local Python Studio.'); }
    const [ab,ba,pa,pb]=await Promise.all([derive(alice,bob),derive(bob,alice),
      subtle.exportKey('raw',alice.publicKey),subtle.exportKey('raw',bob.publicKey)]);
    const x25519_ms=+(performance.now()-start).toFixed(2);
    const k=await kem(link,body,true);
    const combine=(x,ss)=>sha3_256.create().update(x).update(Uint8Array.from(ss.match(/../g),s=>parseInt(s,16)))
      .update(pa).update(pb).hex();
    const ss_hybrid=combine(ab,k.ss_enc);
    const x25519_match=hex(new Uint8Array(ab))===hex(new Uint8Array(ba));
    if(!k.ss_match || !x25519_match || ss_hybrid!==combine(ba,k.ss_dec)) throw Error('Demo key agreement failed.');
    return {scheme:'X25519 + '+k.param_name,x25519_ms,x25519_match,x25519_only_bytes:32,
      client_material_bytes:32+k.ek_bytes,server_material_bytes:32+k.ct_bytes,mlkem_ms:k.total_us/1000,
      ntt_calls:k.ntt_calls,intt_calls:k.intt_calls,ss_hybrid,ct_preview:k.ct_preview,
      ss_x25519:hex(new Uint8Array(ab).slice(0,16))+'…',ss_mlkem:k.ss_enc.slice(0,32)+'…',
      x25519_safe:!body.eve_quantum,mlkem_safe:!body.eve_breaks_lattice,
      hybrid_safe:!(body.eve_quantum && body.eve_breaks_lattice),
      analysis:'Demo keys match. X25519 ran in your browser and ML-KEM ran on the board. The switches only model hypothetical outcomes.'};
  }

  async function slh(link,{message}) {
    const msg=new TextEncoder().encode(message);
    if (!msg.length || msg.length>200) throw Error('Enter 1–200 UTF-8 bytes.');
    const b=await link.send(0x34,msg,15000);
    check(b,79,0);
    if (u32(b,3)!==17088 || u16(b,7)!==32 || u16(b,9)!==64) throw Error('Unexpected SLH-DSA parameters');
    return {verify_ok:!!b[1],tamper_rejected:!!b[2],keygen_ms:u32(b,11),sign_ms:u32(b,15),
      verify_ms:u32(b,19),sha_calls_sign:u32(b,23),sha_calls_verify:u32(b,27),
      pk_hex:hex(b.slice(31,63)),sig_preview:hex(b.slice(63))};
  }

  const jobs = {'quantum/run':async (link,b)=>(await run(link,b)).result,
    'quantum/verify':verify,'hw/pulse':pulse,'mlkem/run':ntt,'mlkem/kem':compareKem,
    'slhdsa/demo':slh,'pqc/hybrid':hybrid};
  function request(link,path,body) {
    if (!link?.verified || link.closed) throw Error('Connect the Shrike-Fi over USB first.');
    if (!Object.hasOwn(jobs,path)) throw Error('This operation requires local Python Studio.');
    return link.exclusive(()=>jobs[path](link,body));
  }
  return {identify,request,circuitBytes};
})();
