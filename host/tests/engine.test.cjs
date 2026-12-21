const test=require('node:test');
const assert=require('node:assert/strict');
const engine=require('../studio/engine.js');
const read=body=>engine.readout(body,engine.amplitudes(body.n_qubits,body.uops),performance.now());
const input={n_qubits:9,uops:Array.from({length:9},(_,target)=>({target,op:4})),shots:1024,seed:42};
test('readouts preserve total, including states past 64',()=>{
  const r=read(input);
  assert.equal(r.states.reduce((sum,x)=>sum+x.shots,0)+r.other_shots,1024);
  assert.equal(engine.pick(r.distribution,0.9999),511);
  assert.equal(engine.pick([0,0,1],0),2);
  assert.equal(r.active_states,512);
});
test('controls and SWAP round trip in OpenQASM',()=>{
  const ops=[{op:1,target:11,swap:0,ctrl:0},{op:1,target:0,swap:0,ctrl:2048},{op:9,target:11,swap:2,ctrl:1}];
  assert.deepEqual(engine.parse(engine.qasm(12,ops)).uops,ops);
  assert.equal(engine.amplitudes(12,ops).r[5],1);
  assert.throws(()=>engine.parse('OPENQASM 3.0; qubit[1] q; x q[1];'));
  assert.throws(()=>engine.parse('OPENQASM 3.0; qubit[1] q; ctrl(0) @ x q[0];'));
  assert.throws(()=>engine.parse('OPENQASM 3.0; qubit[1] q; measure q[0];'));
});
test('readout noise leaves ideal states alone',()=>{
  const r=read({...input,n_qubits:2,uops:[],noise:.5});
  assert.deepEqual(r.distribution,[.25,.25,.25,.25]);
  assert.equal(r.bloch_all[0].purity,1);
});
test('optical model teleportation',()=>{
  for(const state of ['+','-','0','1','i+','T+'])
    assert.equal(engine.optical('teleport',{state}).fidelity,1);
});
