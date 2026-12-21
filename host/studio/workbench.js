'use strict';
const byId = id => document.getElementById(id);
const simulationOnly = new URLSearchParams(location.search).has('offline');
const staticClient = simulationOnly || location.protocol === 'file:' || !!document.querySelector('meta[name="static-studio"]');
let usbLink = null;
const engine = byId('engineSel');
let historyIndex = -1, generation = 0, verification = 0, latestRun = null;
const snapshots = [], experiments = [];
const notice = msg => { byId('notice').textContent = msg; };

function invalidate() {
  generation++;
  verification++;
  latestRun = lastResult = null;
  byId('verifyBox').classList.add('hidden');
  byId('shotBox').classList.add('hidden');
  byId('pin').disabled = true;
  byId('outView').textContent = 'Run the circuit to update the results.';
  byId('originBadge').className = 'badge';
  byId('originBadge').textContent = 'Awaiting run';
  for (const id of ['rcCycles','rcFpgaUs','rcSpiUs','rcTotal','rcNorm','rcErr','rcTiles']) byId(id).textContent='—';
  for (const id of ['sbFpga','sbSpi','sbEsp']) byId(id).style.width='0';
  byId('entropy').replaceChildren();
  byId('qAnalysis').textContent = '';
  byId('blochCanvas').getContext('2d').clearRect(0,0,320,228);
  byId('blochMeta').textContent = '';
  notice('');
}
function trackCircuit() {
  const snapshot=JSON.stringify([nQubits,cols]);
  if (snapshots[historyIndex] !== snapshot) {
    byId('presetSel').value='custom';
    snapshots.splice(historyIndex+1);
    snapshots.push(snapshot);
    if (snapshots.length>100) snapshots.shift();
    historyIndex=snapshots.length-1;
    invalidate();
    stepCursor=null;
  }
  byId('undoBtn').disabled = historyIndex<=0;
  byId('redoBtn').disabled = historyIndex===snapshots.length-1;
  const count=cols.reduce((s,c)=>s+c.length,0);
  byId('gateCount').textContent=nQubits+'q · '+count+'/64 gates';
  byId('gateCount').style.color=count>64?'var(--bad)':'';
}
function historyStep(delta) {
  if(!snapshots[historyIndex+delta]) return;
  historyIndex+=delta;
  byId('presetSel').value='custom';
  [nQubits,cols]=JSON.parse(snapshots[historyIndex]);
  nCols=cols.length; pending=null;
  runAll();
}
window.addEventListener('keydown',e=>{
  if((e.ctrlKey||e.metaKey) && e.key.toLowerCase()==='z' && !e.target.matches('input,textarea')){
    e.preventDefault(); historyStep(e.shiftKey?1:-1);
  }
});

// A move is atomic, including control and SWAP endpoints. Never replace occupied wires.
let drag=null;
for(const button of document.querySelectorAll('.tool')) {
  button.draggable=true;
  button.ondragstart=e=>{drag={tool:button.dataset.tool}; e.dataTransfer.setData('text/plain',drag.tool);};
}
const grid=byId('circuitTbl');
grid.ondragstart=e=>{
  const cell=e.target.closest('td.cell');
  if(!cell) return;
  const c=+cell.dataset.col,q=+cell.dataset.q;
  drag={c,q,index:findGateAt(c,q)};
  e.dataTransfer.setData('text/plain','gate');
};
grid.ondragover=e=>{if(drag && e.target.closest('td.cell')) e.preventDefault();};
grid.ondrop=e=>{
  const cell=e.target.closest('td.cell');
  if(!drag || !cell) return;
  e.preventDefault();
  const c=+cell.dataset.col,q=+cell.dataset.q;
  if(drag.tool) {
    if(!['CTRL','ERASE'].includes(drag.tool) && findGateAt(c,q)>=0) return showErr('Drop on a free wire.');
    if(activeTool!==drag.tool) pickTool(drag.tool);
    cellClick(c,q,e);
  } else {
    const src=cols[drag.c][drag.index], delta=q-drag.q;
    const dest=[src.t,...src.c,...(src.s===undefined?[]:[src.s])].map(w=>w+delta);
    if(dest.some(w=>{
      const idx=findGateAt(c,w);
      return w<0 || w>=nQubits || (idx>=0 && !(c===drag.c && idx===drag.index));
    })) return showErr('Move the gate onto free wires within the circuit.');
    cols[drag.c].splice(drag.index,1);
    src.t+=delta; src.c=src.c.map(w=>w+delta);
    if(src.s!==undefined) src.s+=delta;
    cols[c].push(src);
    pending=null; showErr(''); renderCircuit();
  }
  drag=null;
};
document.addEventListener('dragend',()=>{drag=null;});

function requestFor(maxCol) {
  const body={backend:engine.value,n_qubits:nQubits,shots:+byId('shotsSel').value,
              seed:+byId('seed').value,noise:+byId('noise').value/100,uops:compileUops(maxCol)};
  Shrike.validate(nQubits,body.uops);
  if(!byId('seed').value || !Number.isInteger(body.seed) || body.seed<0 || body.seed>4294967295)
    throw Error('Choose a whole seed between 0 and 4294967295.');
  if(['fpga','tiled','esp32'].includes(body.backend) && nQubits>12)
    throw Error('Use the browser or Python simulator above 12 qubits.');
  return body;
}
async function studioRequest(path,body) {
  if (staticClient) {
    const link=usbLink;
    const result=await ShrikeBoard.request(link,path,body);
    if (link!==usbLink) throw Error('USB disconnected');
    refreshHello();
    if (!byId('traceDrawer').classList.contains('hidden')) refreshTrace();
    return result;
  }
  const response=await fetch('/api/'+path,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body)});
  const result=await response.json();
  if(!response.ok || result.error) throw Error(result.error || 'Execution failed');
  return result;
}
async function boardAction(path,body,output) {
  const el=byId(output);
  el.textContent='Waiting for the board…';
  try { return await studioRequest(path,body); }
  catch(err) {
    el.textContent=err.message;
    showErr(err.message);
    return null;
  }
}
function renderEntropy(data) {
  const el=byId('entropy');
  el.replaceChildren();
  data.forEach((b,q)=>{
    const p=(1+Math.sqrt(Math.max(0,Math.min(1,2*b.purity-1))))/2;
    const bits=p>=1?0:-p*Math.log2(p)-(1-p)*Math.log2(1-p);
    const btn=document.createElement('button');
    btn.style.setProperty('--bits',bits*100+'%');
    btn.textContent='q'+q+' · '+bits.toFixed(3);
    btn.onclick=()=>selectBlochQ(q);
    el.append(btn);
  });
}
function summarize(body,result,times) {
  const sorted=times.slice().sort((a,b)=>a-b);
  return {format:'sqc-run-v1',circuit:body,backend:result.backend,personality:result.personality,
          bitstream:result.personality===81?'sqc_quantum.bin / 0x51':null,
          metrics:result.metrics,max_error:result.max_err,norm:result.norm,
          wall_ms:times,median_ms:sorted[Math.floor(times.length/2)],p95_ms:sorted[Math.ceil(.95*times.length)-1],
          distribution:result.distribution};
}
async function executeCircuit(maxCol, repeats=1) {
  invalidate(); showErr('');
  const token=generation;
  renderCircuit();
  try {
    const body=requestFor(maxCol), times=[], receipts=[];
    let r;
    for(let i=0;i<repeats;i++) {
      notice(repeats===1?'Running…':'Profiling '+(i+1)+' / '+repeats);
      const start=performance.now();
      r=body.backend==='browser'?Shrike.simulate(body):await studioRequest('quantum/run',body);
      if(token!==generation) return;
      r.wall_ms=+(performance.now()-start).toFixed(3);
      times.push(r.wall_ms);
      receipts.push(r.metrics);
    }
    latestRun={...summarize(body,r,times),samples:receipts};
    lastResult=r;
    const bq=byId('blochQ'), prevQ=Math.min(+bq.value||0,r.bloch_all.length-1);
    bq.replaceChildren(...r.bloch_all.map((_,q)=>new Option('q'+q,q,false,q===prevQ)));
    byId('pin').disabled=false;
    renderCircuit(); renderOutputs(); drawBloch(); renderReceipt(r); renderEntropy(r.bloch_all);
    notice(r.total_shots+' shots · '+r.active_states+' populated states before noise · '+r.backend+
           (r.origin==='HOST_SIM'||r.origin==='BROWSER_SIM'?' · Q2.14 is a quantized preview':' · full state read back'));
    if(repeats>1) pinExperiment();
    if(!byId('traceDrawer').classList.contains('hidden')) refreshTrace();
  } catch(err) {
    if(token!==generation) return;
    notice(''); showErr(err.message);
    byId('originBadge').textContent='Run failed'; byId('originBadge').className='badge err';
  }
}
function startProfile(){executeCircuit(stepCursor,5);}
async function verifyHardware() {
  const token=++verification, box=byId('verifyBox');
  box.classList.remove('hidden');
  box.textContent='Reading the complete FPGA and CPU states…';
  try {
    if(nQubits>12) throw Error('Standard board verification supports 1–12 wires.');
    const r=await studioRequest('quantum/verify',requestFor(stepCursor));
    if(token!==verification) return;
    const diff=r.first_difference;
    box.textContent=(r.bit_exact_fpga_vs_esp32?'PASS · bit-exact':'FAIL · '+r.mismatches+' mismatches')+
      ' across '+r.checked+' amplitudes · '+r.n_qubits+'q · '+r.fpga_cycles+' cycles · max Δ vs f64 '+r.fpga_max_err_vs_f64+
      (diff?' · first difference '+diff.label+' FPGA '+diff.fpga+' / ESP32 '+diff.esp32:'');
  } catch(err) { if(token===verification) box.textContent=err.message; }
}
async function compareQiskit() {
  const token=generation;
  try {
    notice('Checking against Qiskit…');
    const r=await studioRequest('quantum/qiskit',requestFor(stepCursor));
    if(token===generation) notice('Qiskit vs Python f64 · '+(r.match?'PASS':'FAIL')+' · '+r.checked+' amplitudes · max Δ '+r.max_error.toExponential(3));
  } catch(err){ if(token===generation) notice(err.message); }
}
function download(name,data) {
  const url=URL.createObjectURL(new Blob([data],{type:'text/plain;charset=utf-8'}));
  const a=document.createElement('a');
  a.href=url; a.download=name; a.click();
  setTimeout(()=>URL.revokeObjectURL(url),1000);
}
function downloadCircuit(){
  try {
    const item=latestRun || {format:'sqc-run-v1',circuit:requestFor(stepCursor)};
    download('shrike-run.json',JSON.stringify(item,null,2));
  } catch(err){showErr(err.message);}
}
function downloadQasm(){
  try {download('shrike.qasm',Shrike.qasm(nQubits,compileUops(stepCursor)));}
  catch(err){showErr(err.message);}
}
function restore(body,layout) {
  const {n_qubits:n,uops}=body;
  Shrike.validate(n,uops);
  const next=uops.map(g=>[{type:Shrike.names[g.op].toUpperCase(),t:g.target,
        c:Shrike.wires(g.ctrl||0,n),...(g.op===9?{s:g.swap}:{})}]);
  let groups=next;
  if(Array.isArray(layout) && layout.length>0 && layout.length<=64 &&
     layout.every(x=>Number.isInteger(x)&&x>=0) && layout.reduce((a,b)=>a+b,0)===next.length) {
    groups=layout.map(count=>next.splice(0,count).flat());
  }
  nQubits=n; cols=groups.length?groups:emptyCols(6); nCols=cols.length; pending=null;
  byId('seed').value=Number.isInteger(body.seed)?body.seed:42;
  byId('noise').value=Number.isFinite(body.noise)?body.noise*100:0;
  byId('noiseRate').textContent=byId('noise').value+'%';
  byId('shotsSel').value=[256,1024,4096].includes(body.shots)?body.shots:1024;
  if(!staticClient && ['host','browser','fpga','esp32','tiled'].includes(body.backend)) engine.value=body.backend;
  if(staticClient && usbLink && ['fpga','esp32','tiled'].includes(body.backend)) engine.value=body.backend;
  if(staticClient && body.backend==='browser') engine.value='browser';
  byId('presetSel').value='custom';
  stepCursor=null;
  invalidate(); renderCircuit(); notice('Loaded '+n+' wires. Check your engine, then click Run Circuit.');
}
async function importFile(input){
  try {
    const f=input.files[0]; if(!f) return;
    if(f.size>2500000) throw Error('Maximum file size is 2.5 MB.');
    const src=await f.text();
    if(src.trim().startsWith('{')) {
      const obj=JSON.parse(src); restore(obj.circuit || obj,obj.layout);
    } else restore(Shrike.parse(src));
  } catch(err){showErr(err.message);}
  finally { input.value=''; }
}
function library() {
  try {return JSON.parse(localStorage.getItem('sqc-circuits')||'[]');} catch {return [];}
}
function refreshLibrary(){
  byId('saved').replaceChildren(new Option('Saved circuits',''),...library().map((x,i)=>new Option(x.name,i)));
}
function saveCircuit(){
  try {
    const body=requestFor(null);
    const name=prompt('Circuit name','Circuit '+(library().length+1));
    if(!name?.trim()) return;
    const rows=library();
    rows.push({name:name.slice(0,60),circuit:body,layout:cols.map(c=>c.length)});
    localStorage.setItem('sqc-circuits',JSON.stringify(rows));
    refreshLibrary(); notice('Saved to this browser.');
  } catch(err){showErr(err.message);}
}
function restoreCircuit(i){
  if(i==='') return;
  try {const row=library()[+i]; restore(row.circuit,row.layout);}
  catch(err){showErr(err.message);}
  byId('saved').value='';
}
function pinExperiment() {
  if(!latestRun) return;
  experiments.push(latestRun);
  const row=byId('runs').insertRow(), run=latestRun, b=run.circuit;
  const baseline=experiments[0];
  for(const value of [experiments.length+' · ×'+run.wall_ms.length,run.backend,b.n_qubits,b.uops.length,
      b.seed,b.noise*100+'%',run.metrics.total_us?(run.metrics.total_us/1000).toFixed(2)+' ms':'—',
      run.median_ms+' ms',run.p95_ms+' ms',run.metrics.tile_ops||'—',run.max_error??'—'])
    row.insertCell().textContent=value;
  const btn=document.createElement('button');
  btn.textContent='Replay'; btn.onclick=()=>{restore(b);runAll();};
  row.insertCell().append(btn);
  byId('experiments').classList.remove('hidden');
  if(run!==baseline && baseline.distribution.length===run.distribution.length) {
    const tvd=run.distribution.reduce((s,p,i)=>s+Math.abs(p-baseline.distribution[i]),0)/2;
    notice('Compared with run 1 · total variation distance '+tvd.toFixed(6)+' · wall time difference '+(run.median_ms-baseline.median_ms).toFixed(2)+' ms');
  }
}
function clearExperiments(){ experiments.length=0; byId('runs').replaceChildren(); byId('experiments').classList.add('hidden'); }
function exportReport(){download('shrike-experiments.json',JSON.stringify({format:'sqc-report-v1',experiments},null,2));}

function toggleUSBHelp(open) {
  byId('usbHelp').classList.toggle('hidden',!open);
  byId('usbHelpBtn').setAttribute('aria-expanded',String(open));
}
function usbControls(connected) {
  const button=byId('usbConnect');
  button.textContent=connected?'Disconnect':'Connect USB';
  button.classList.toggle('primary',!connected);
  byId('usbPanel').classList.toggle('connected',connected);
  byId('usbTitle').textContent=connected?'Shrike-Fi connected':'Vicharak Shrike-Fi';
  for(const opt of engine.options) {
    opt.disabled=opt.value==='host' || (!connected && opt.value!=='browser');
  }
  for(const btn of document.querySelectorAll('#pulseBtn,#traceBtn,[onclick="verifyHardware()"],[onclick="toggleTrace(true)"],#mode-pqc button.primary')){
    btn.disabled=!connected;
    btn.title=connected?'':'Connect the Shrike-Fi over USB';
  }
  if (connected) {
    engine.disabled=false;
    byId('usbStatus').textContent='USB to UART · 115200 baud · Board data stays in this browser.';
    refreshHello();
  } else {
    const pill=byId('connPill');
    pill.className='badge host';
    pill.textContent='USB disconnected';
    pill.title='';
    byId('rcMem').textContent='—';
    byId('traceDrawer').classList.add('hidden');
    byId('traceBody').replaceChildren();
    byId('tracePort').textContent='—';
    byId('pulseResult').textContent='';
    byId('usbStatus').textContent='Use the CH9102 USB-to-UART socket. Choose USB Single Serial when prompted.';
  }
}
function detachUSB(reason) {
  usbLink=null;
  usbControls(false);
  invalidate();
  renderCircuit();
  // Preserve the selected hardware engine. Never run a simulated replacement.
  if (reason) {
    byId('usbStatus').textContent=reason;
    showErr(reason);
  } else {
    showErr('');
    notice('Disconnected. Reconnect USB or select Browser · simulation.');
  }
}
async function connectUSB() {
  const btn=byId('usbConnect');
  btn.disabled=true;
  showErr('');
  let candidate;
  try {
    if (usbLink) {
      const old=usbLink;
      detachUSB();
      await old.close();
      return;
    }
    const port=await navigator.serial.requestPort({filters:[
      {usbVendorId:0x1a86,usbProductId:0x55d4}, {usbVendorId:0x303a,usbProductId:0x1001}
    ]});
    if (port.getInfo().usbVendorId===0x303a)
      throw Error('That is the ESP32 debug socket. Move the cable to the other USB-C socket and choose USB Single Serial (CH9102).');
    btn.textContent='Connecting…';
    byId('usbStatus').textContent='Waiting for the SQC-1 firmware. The board may restart…';
    candidate=new ShrikeSerial.Link(port,message=>{
      if (usbLink===candidate) detachUSB(message);
    });
    await candidate.open();
    if (candidate.closed) throw Error('Board unplugged while connecting.');
    usbLink=candidate;
    toggleUSBHelp(false);
    usbControls(true);
    invalidate();
    renderCircuit();
    if(nQubits<=12) {
      engine.value=nQubits>9?'tiled':'fpga';
      if (!byId('mode-quantum').classList.contains('hidden')) runAll();
    } else {
      notice('Connected. Choose a circuit of up to 12 qubits and select the FPGA or ESP32 engine.');
    }
  } catch(err) {
    if(candidate) await candidate.close();
    usbLink=null;
    usbControls(false);
    const message=err.name==='NotFoundError' ? 'No port selected. Check the USB-to-UART cable and choose USB Single Serial.' :
      err.name==='SecurityError' ? 'Serial permission blocked. Open Studio directly in desktop Chrome or Edge and allow serial access.' : err.message;
    byId('usbStatus').textContent=message;
    toggleUSBHelp(true);
  } finally { btn.disabled=false; }
}

if(staticClient) {
  engine.value='browser';
  byId('qiskit').disabled=true;
  byId('qiskit').title='Requires local Python Studio with Qiskit';
  const raw=byId('kemFault').querySelector('[value=raw]');
  raw.disabled=true;
  raw.textContent='Raw K-PKE · local Python Studio only';
  usbControls(false);
  byId('usbHelpBtn').onclick=()=>toggleUSBHelp(byId('usbHelp').classList.contains('hidden'));
  byId('usbPanel').classList.toggle('hidden',simulationOnly);
  const supported=window.isSecureContext && !!navigator.serial?.requestPort && !simulationOnly;
  byId('usbConnect').disabled=!supported;
  engine.disabled=true;
  if(simulationOnly) byId('connPill').textContent='Offline · browser only';
  else if(!supported) {
    byId('usbStatus').textContent='Web Serial is unavailable here. Open this page in desktop Chrome or Edge over HTTPS, or use local Studio.';
  } else {
    byId('usbConnect').onclick=connectUSB;
    navigator.serial.addEventListener?.('disconnect',event=>{
      if (usbLink?.port===event.target) usbLink.lost('USB disconnected. Reconnect the cable and select Connect USB.');
    });
    window.addEventListener('pagehide',()=>{
      if (!usbLink) return;
      const old=usbLink;
      detachUSB();
      old.close();
    });
  }
} else refreshHello();
refreshLibrary(); calcMosca();
const preset=new URLSearchParams(location.search).get('preset');
byId('presetSel').value=['bell','grover4','ghz10'].includes(preset)?preset:'bell';
loadPreset(byId('presetSel').value);
