/* Standalone statevector engine. q0 is the least-significant bit. */
const Shrike = (() => {
  const names = ['', 'x', 'y', 'z', 'h', 's', 'sdg', 't', 'tdg', 'swap'];
  const wires = (mask, n) => Array.from({length:n}, (_,i)=>i).filter(q => mask & 1<<q);
  const hex = x => '0x'+(x&65535).toString(16).padStart(4,'0').toUpperCase();
  function validate(n, ops) {
    if (!Number.isInteger(n) || n < 1 || n > 15 || !Array.isArray(ops) || ops.length > 64)
      throw Error('Choose 1–15 wires and at most 64 gates.');
    for (const {op, target:t, ctrl:c=0, swap:b=0} of ops) {
      if (![op,t,c,b].every(Number.isInteger) || !names[op] || t < 0 || t >= n ||
          b < 0 || b >= n || c < 0 || c >= 1<<n || c & (1<<t) ||
          (op===9 ? b===t || c & (1<<b) : b!==0)) throw Error('Invalid gate or overlapping wires.');
    }
  }
  function parse(source) {
    if (source.length > 65536) throw Error('File too large.');
    const lines=source.replace(/\/\/[^\n]*/g,'').trim().split(';').map(s=>s.trim());
    if (lines.pop()!=='') throw Error('Missing final semicolon.');
    const version=/^OPENQASM\s+([23])(?:\.0)?$/.exec(lines.shift())?.[1];
    if (!version) throw Error('Expected OpenQASM 2 or 3.');
    const lib=version==='2'?'qelib1.inc':'stdgates.inc';
    if (lines[0]?.startsWith('include') && lines.shift().replace(/\s+/g,'')!=='include"'+lib+'"')
      throw Error('Only the standard gate library is supported.');
    const decl=lines.shift();
    const reg=version==='2'? /^qreg\s+(\w+)\[(\d+)\]$/.exec(decl) : /^qubit\[(\d+)\]\s+(\w+)$/.exec(decl);
    if (!reg) throw Error('Declare one quantum register.');
    const n=Number(reg[version==='2'?2:1]), id=reg[version==='2'?1:2];
    const ops=[];
    for (const line of lines) {
      const m=/^(?:ctrl(?:\((\d+)\))?\s*@\s*)?([a-z]+)\s+(.+)$/.exec(line);
      if (!m) throw Error('Unsupported statement. Import unitary gates only.');
      let [,num,name,args]=m, k=line.startsWith('ctrl')?Number(num||1):0;
      if (num!==undefined && k<1) throw Error('A controlled gate needs at least one control.');
      if (k && version==='2') throw Error('Use OpenQASM 3 for ctrl modifiers.');
      if (!k && ['cx','cy','cz','ch','ccx','cswap'].includes(name)) {
        k=name==='ccx'?2:1;
        name=name.slice(k);
      }
      const op=names.indexOf(name);
      const qs=args.split(',').map(a=>{
        const q=/^(\w+)\[(\d+)\]$/.exec(a.trim());
        if (!q || q[1]!==id || +q[2]>=n) throw Error('Unknown qubit.');
        return +q[2];
      });
      if (op<1 || new Set(qs).size!==qs.length || qs.length!==k+(op===9?2:1))
        throw Error('Unsupported gate or invalid arguments for '+name);
      ops.push({op, target:qs[k], swap:qs[k+1]||0, ctrl:qs.slice(0,k).reduce((x,q)=>x | 1<<q,0)});
    }
    validate(n,ops);
    return {n_qubits:n,uops:ops};
  }
  function qasm(n,ops) {
    validate(n,ops);
    const out=['OPENQASM 3.0;', 'include "stdgates.inc";','qubit['+n+'] q;'];
    for (const g of ops) {
      const qs=wires(g.ctrl,n), prefix=qs.length?'ctrl('+qs.length+') @ ':'';
      qs.push(g.target);
      if(g.op===9) qs.push(g.swap);
      out.push(prefix+names[g.op]+' '+qs.map(q=>'q['+q+']').join(', ')+';');
    }
    return out.join('\n')+'\n';
  }
  function amplitudes(n,ops) {
    validate(n,ops);
    const size=1<<n, r=new Float64Array(size), i=new Float64Array(size), h=Math.SQRT1_2;
    r[0]=1;
    for (const {op, target, ctrl=0, swap=0} of ops) {
      const mask=1<<target;
      for(let a=0;a<size;a++) {
        if ((a&mask) || (a&ctrl)!==ctrl) continue;
        let b=a|mask;
        if(op===9) {
          if(!(a&1<<swap)) continue;
          b ^= 1<<swap;
        }
        const x=r[a],y=i[a],z=r[b],w=i[b];
        switch(op) {
          case 1: case 9: r[a]=z; i[a]=w; r[b]=x; i[b]=y; break;
          case 2: r[a]=w; i[a]=-z; r[b]=-y; i[b]=x; break;
          case 3: r[b]=-z; i[b]=-w; break;
          case 4: r[a]=(x+z)*h; i[a]=(y+w)*h; r[b]=(x-z)*h; i[b]=(y-w)*h; break;
          case 5: r[b]=-w; i[b]=z; break;
          case 6: r[b]=w; i[b]=-z; break;
          case 7: r[b]=(z-w)*h; i[b]=(z+w)*h; break;
          case 8: r[b]=(z+w)*h; i[b]=(w-z)*h; break;
        }
      }
    }
    return {r,i};
  }
  function bloch({r,i},q) {
    let x=0,y=0,z=0;
    for(let a=0;a<r.length;a++) {
      if(a&1<<q) continue;
      const b=a|1<<q;
      x+=2*(r[a]*r[b]+i[a]*i[b]);
      y+=2*(r[a]*i[b]-i[a]*r[b]);
      z+=r[a]**2+i[a]**2-r[b]**2-i[b]**2;
    }
    const purity=Math.min(1,(1+x*x+y*y+z*z)/2);
    return {qubit:q,x,y,z,p0:(1+z)/2,p1:(1-z)/2,purity,entangled:purity<0.99};
  }
  function pick(dist, v=Math.random()) {
    let last=0;
    for(let i=0;i<dist.length;i++) {
      if(dist[i]>0) last=i;
      if((v-=dist[i])<0) return i;
    }
    return last;
  }
  function simulate(body) {
    const start=performance.now();
    return readout(body,amplitudes(body.n_qubits,body.uops),start);
  }
  function readout({n_qubits:n,uops,shots,seed,noise=0},amp,start) {
    const {r,i}=amp;
    const probs=Array.from(r,(v,j)=>v*v+i[j]*i[j]), norm=probs.reduce((a,b)=>a+b,0);
    if (!(norm>0) || !Number.isFinite(norm)) throw Error('Invalid state norm.');
    const d=probs.map(x=>x/norm);
    if(noise) for(let q=0;q<n;q++) for(let j=0;j<d.length;j++) if(!(j&1<<q)) {
      const k=j|1<<q, delta=noise*(d[k]-d[j]);
      d[j]+=delta; d[k]-=delta;
    }
    let s=seed>>>0;
    const counts=new Uint32Array(d.length), cdf=[]; let acc=0;
    for (const p of d) cdf.push(acc+=p);
    for(let k=0;k<shots;k++) {
      s=(Math.imul(s,1664525)+1013904223)>>>0;
      let lo=0,hi=d.length-1;
      while(lo<hi) {
        const mid=(lo+hi)>>1;
        if(s/4294967296<cdf[mid]) hi=mid; else lo=mid+1;
      }
      counts[lo]++;
    }
    const ids=d.map((_,j)=>j).sort((a,b)=>d[b]-d[a]).slice(0,64).sort((a,b)=>a-b);
    const states=ids.map(idx=>{
      const re_raw=Math.round(r[idx]*16384), im_raw=Math.round(i[idx]*16384);
      return {idx,label:'|'+idx.toString(2).padStart(n,'0')+'⟩',prob:d[idx],ideal_prob:probs[idx],
              shots:counts[idx],re_raw,im_raw,re_hex:hex(re_raw),im_hex:hex(im_raw),
              phase_deg:+(Math.atan2(i[idx],r[idx])*180/Math.PI).toFixed(2)};
    });
    const active=probs.filter(p=>p>1e-15).length;
    const bloch_all=Array.from({length:n},(_,q)=>bloch(amp,q));
    return {origin:'BROWSER_SIM',backend:'BROWSER_F64',metrics:{},personality:null,
      n_qubits:n,n_gates:uops.length,seed,noise,states,total_states:d.length,total_shots:shots,
      other_shots:shots-ids.reduce((a,j)=>a+counts[j],0),
      other_prob:Math.max(0,1-ids.reduce((a,j)=>a+d[j],0)),distribution:d,
      truncated:d.length>64,bloch_all,norm:+norm.toFixed(8),max_err:null,active_states:active,
      elapsed_ms:+(performance.now()-start).toFixed(3),
      analysis:'Browser simulation · '+active+' populated basis states. '+bloch_all.filter(b=>b.entangled).length+
        ' wires show entanglement with the remaining system. Inspect their purity below.'};
  }
  function optical(kind,body) {
    if(kind==='chsh'){
      let sum=0;
      for(const sign of [1,1,1,-1]){
        let same=0;
        for(let j=0;j<body.shots;j++) if(Math.random()<(1+sign*Math.SQRT1_2)/2) same++;
        sum+=sign*(2*same/body.shots-1);
      }
      return {S:+Math.abs(sum).toFixed(4),tsirelson_bound:2.8284,violated:Math.abs(sum)>2};
    }
    if(kind==='bb84'){
      let sifted=0,errors=0;
      for(let k=0;k<256;k++) if(Math.random()<0.5){
        sifted++; if(Math.random()<body.eve_rate/4) errors++;
      }
      const qber_pct=+(100*errors/Math.max(1,sifted)).toFixed(2);
      return {sifted,bits:256,qber_pct,eve_detected:qber_pct>11};
    }
    const ops=({'0':[],'1':[1],'+':[4],'-':[1,4],'i+':[4,5],'T+':[4,7]})[body.state].map(op=>({op,target:0}));
    const orig=amplitudes(1,ops);
    const a=amplitudes(3,[...ops,{op:4,target:1},{op:1,target:2,ctrl:2},{op:1,target:1,ctrl:1},{op:4,target:0}]);
    const m=Math.floor(Math.random()*4), x=m>>1, z=m&1;
    const corrected=arr=>[2*arr[m|(x<<2)],2*(z?-1:1)*arr[m|((1-x)<<2)]];
    const bob={r:corrected(a.r),i:corrected(a.i)};
    let re=0,im=0;
    for(let k=0;k<2;k++){
      re+=orig.r[k]*bob.r[k]+orig.i[k]*bob.i[k];
      im+=orig.r[k]*bob.i[k]-orig.i[k]*bob.r[k];
    }
    return {alice_m0:z,alice_m1:x,bob_applied:(x?'X ':'')+(z?'Z':'')||'I',
      orig_bloch:bloch(orig,0),bob_bloch:bloch(bob,0),fidelity:+(re*re+im*im).toFixed(6)};
  }
  return {simulate,readout,pick,validate,amplitudes,wires,names,parse,qasm,optical};
})();
if(typeof module!=='undefined') module.exports=Shrike;
