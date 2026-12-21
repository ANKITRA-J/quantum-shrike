'use strict';
// Every action is initiated by the learner. Reuse Studio's checked board path.
const guideLabs = [
  ['Circuit lab', 'quantum', ['bell','ghz3','hzh','ht4h','dj4','bv4','grover4','qft3','qec5','ghz10']],
  ['Optical bench · software models', 'optical', ['mzi','pol','slit','teleport','bb84','chsh']],
  ['PQC lab · post-quantum cryptography', 'pqc', ['threat','kem','ntt','hybrid','slh']]
];
const guideOrder=guideLabs.flatMap(lab=>lab[2]);
// Keep the first pass short. Offer a different worked example or explanation in each lesson.
const questions={
  bell:['Why do I see 00 and 11?', 'Both wires start at 0. The first can become 0 or 1. The link flips the second only when the first is 1. Try reading 01 aloud. Those bits disagree, so that bar should be empty.'],
  ghz3:['What does GHZ mean?', 'Greenberger, Horne and Zeilinger are the scientists the state is named after. Here three simulated qubits share one choice. If the top wire reads 1, the other two must also read 1.'],
  hzh:['What cancels out?', 'Imagine two arrows of equal length. Put them end to end pointing opposite ways and you get back to the start. The simulator adds arrows like these before it works out each probability.'],
  ht4h:['Why is the last H important?', 'You cannot see a turn just by counting zeros and ones. The last H combines the two arrows so the angle between them affects how often each answer appears.'],
  dj4:['What does balanced mean?', 'Three input bits give eight possible questions. The rule here says yes four times and no four times. A constant rule would give the same answer all eight times.'],
  bv4:['How do I read 101?', 'Every 1 marks a wire that changes the answer when you flip it. Starting from the right, 101 says q0 and q2 matter. The 0 in the middle says q1 makes no difference.'],
  grover4:['How does it pick 1011?', 'The circuit designer puts a test for 1011 into the gates. That test turns one arrow around. The mixing step makes that answer more likely to appear when you take a shot.'],
  qft3:['How can −135° become 90°?', 'Two steps of −135° give −270°. On a clock face, going three quarters of a turn backwards lands in the same place as a quarter turn forwards. That is +90°.'],
  qec5:['What do the two check bits mean?', 'Each 1 says two neighbours disagree. A flip in the middle breaks both pairs, so the check reads 11. The circuit uses this clue to fix the middle wire. This example handles one bit flip.'],
  ghz10:['Why does one more wire matter?', 'Nine bits give 512 possible answers. A tenth bit can be 0 or 1 for each of those answers, doubling the list to 1,024. The board splits the calculation into pieces to fit its memory.'],
  mzi:['What are D0 and D1?', 'They are two places where the light can arrive. Add their counts after each turn. You always get 1,000 because the model sends each arrival to one detector.'],
  pol:['What is polarisation?', 'Light has a direction of vibration. The filter passes the part lined up with its own direction. Cross two filters at right angles and the second one blocks what came through the first.'],
  slit:['Why are some bands dark?', 'Two paths can bring opposite parts of a wave to the same place. A crest and a trough cancel there. That makes a dot much less likely at that spot.'],
  teleport:['Did anything move instantly?', 'Bob needs Alice’s ordinary message before he knows how to correct his qubit. Teleportation is the name for moving the state. The particles stay on their own sides.'],
  bb84:['What is the QBER number?', 'It is the share of kept bits that disagree. If 5 out of 100 kept bits differ, the error rate is 5%. The discarded positions do not count.'],
  chsh:['Why compare with 2?', 'If each side carries a fixed list of answers and cannot see the other setting, the long-run score is at most 2 in magnitude. A small sample can wander. Compare several sample sizes.'],
  threat:['Why add the first two times?', 'Imagine your upgrade takes three years. A record created just before it finishes still needs ten more years of privacy. The planning window reaches thirteen years from today.'],
  kem:['Which values travel?', 'The public key and ciphertext can cross the link. Each side computes the shared secret locally. The lab displays the demo values so you can compare them.'],
  ntt:['Why check the result twice?', 'The first check compares the forward result with a reference calculation. The second asks whether reversing the process restores all 256 starting numbers. A zero counts differences, so zero is good.'],
  hybrid:['What do the size bars count?', 'The short bar counts the 32 bytes the client sends for X25519. The longer one adds the ML-KEM public key. Both bars leave out the reply and other network overhead.'],
  slh:['What does a signature do?', 'The signer uses a private key to create a signature for one message. Anyone with the matching public key can check the message and signature together. The message itself remains readable.']
};
const change=(id,value)=>{
  const control=byId(id);
  control.value=value;
  control.dispatchEvent(new Event(control.tagName==='SELECT'?'change':'input'));
};
const step=(target,title,body,label='Finish',action=null,result=null)=>({target,title,body,label,action,result});
const currentShots=()=>lastResult.states.filter(s=>s.shots>0).sort((a,b)=>b.shots-a.shots)
  .slice(0,3).map(s=>s.label+' × '+s.shots).join('   ');
const sample=()=>byId('shotBox').textContent;
const readValues=id=>[...byId(id).querySelectorAll('.kv b')].map(b=>b.textContent);
function keptBits(){
  const [kept,errors]=readValues('bb84Res');
  return kept+' kept · error rate '+errors;
}
const score=()=>'Your score S = '+readValues('chshRes')[0];
const fidelity=()=>'Fidelity = '+readValues('tpRes')[2];
const checkCounts=()=>[...byId('nttMeta').querySelectorAll('b')].map(b=>b.textContent).join(' · ')+' mismatches';
const comparison=()=>byId('verifyBox').textContent.split(' · max')[0];

async function guideCircuit(name) {
  engine.value='fpga';
  change('noise',0);
  byId('noiseRate').textContent='0%';
  setOutView('shots',document.querySelector('#mode-quantum .subtabs button'));
  await loadPreset(name);
  if (!lastResult || byId('presetSel').value!==name)
    throw Error(byId('errBanner').textContent || 'Run this example again to continue.');
}
function circuit(id,name,question,wires,read,tryIt) {
  const phase=id==='qft3', prob=id==='grover4';
  return {name, steps:[
    step('presetSel',question,'Load this example on the FPGA with zero readout noise. Undo restores the previous circuit.','Run example',()=>guideCircuit(id)),
    step('circuitTbl','Read left to right',wires,phase?'See phases':prob?'See odds':'See results',()=>{
      if (phase || prob) setOutView(phase?'hex':'prob',document.querySelectorAll('#mode-quantum .subtabs button')[phase?2:1]);
      if (prob) {
        const row=Array.from(byId('outView').children).find(r=>r.textContent.includes('1011'));
        if (row) byId('outView').scrollTop=row.offsetTop-byId('outView').firstElementChild.offsetTop-50;
      }
    }),
    step('outView',phase?'Compare the angles':'Read your result',read,'Compare chips',verifyHardware,()=>{
      const states=lastResult.states;
      if (phase) return states.slice(0,3).map(s=>s.label+' '+s.phase_deg+'°').join('   ');
      if (prob) return 'Your probability for 1011 is '+(states.find(s=>s.idx===11).prob*100).toFixed(2)+'%.';
      return currentShots();
    }),
    step('verifyBox','Did both chips agree?','PASS means every stored number matched the ESP32 calculation, even for outcomes that never showed up in a shot.','Next',null,comparison),
    step('circuitTbl','Try one change',tryIt)
  ]};
}
const lessons={
  bell:{name:'Bell pair',steps:[
    step('presetSel','Start with two wires','A circuit is a list of instructions for the board. Try a Bell pair with no readout noise. Undo brings back your previous circuit.','Run Bell pair',()=>guideCircuit('bell')),
    step('circuitTbl','Follow the wires','Each row is one simulated quantum bit, or qubit. Read from left to right. H gives the first bit equal chances of 0 and 1. The dot joined to a circled plus makes the second bit follow the first.','See results'),
    step('outView','Read the bars','A shot is one sample drawn from the board result. Read the top wire as the rightmost digit. The bits should match. Look for 00 and 11, with about half the shots in each bar.','Take one shot',measureSingleShot,currentShots),
    step('shotBox','Look at one pair','Read the two digits between the brackets. Measure 1 Shot samples the same result again. Now compare the calculation on the board’s two chips.','Compare chips',verifyHardware,sample),
    step('verifyBox','Check the calculation','The FPGA is a chip we can reconfigure to run the gates. The ESP32 processor runs them again. PASS means both chips returned the same four numbers.','Next',null,comparison),
    step('circuitTbl','What if the link disappears?','After finishing, choose Erase and remove the controlled flip. Run again. Which wire stays at zero? Or try linking a third wire in the next experiment.')
  ]},
  ghz3:circuit('ghz3','GHZ · 3 wires','Will three bits always agree?',
    'H sets up two equally likely possibilities. The first link makes the second wire follow the first. The next link makes the third follow the second.',
    'Only two rows should have any shots, 000 and 111. The counts can differ because each shot is a new sample.',
    'Remove the last linked gate with Erase. Run again and look for 000 and 011. The wire at the bottom now stays at zero.'),
  hzh:circuit('hzh','Interference','Can two paths cancel?',
    'H splits the possibilities. Imagine each has a little arrow. Z reverses the arrow for 1. The final H brings the two paths back together.',
    'Look for 1 on every shot. The paths leading to 0 cancel, while those leading to 1 reinforce each other.',
    'Erase only the middle Z and run again. The two H gates undo each other, so all the shots should now give 0.'),
  ht4h:circuit('ht4h','Phase rotation','Can four small turns replace Z?',
    'Picture a clock hand for each outcome. Each T turns the hand for 1 by 45°. Four of them add up to 180°, the same half turn as Z.',
    'The last H converts that turn into a visible change. Compare this single bar at 1 with the previous interference experiment.',
    'Erase two of the T gates. That leaves a quarter turn. Run the circuit to see both outcomes return.'),
  dj4:circuit('dj4','Deutsch–Jozsa','Is the answer always the same?',
    'The first three bits feed a box that answers yes for an odd number of ones. Half its inputs give yes. The bottom wire helps record the rule.',
    'Read the last three digits. A constant rule gives 000. Here you should see 111, meaning the answers are evenly split across all possible inputs.',
    'Erase the three linked flips. The box now has a constant answer. Run again and check just the last three digits.'),
  bv4:circuit('bv4','Bernstein–Vazirani','Which input wires matter?',
    'The bottom wire helps us test a hidden rule. Each dot marks an input that affects the helper. The outer two inputs have dots and the middle one does not. Read that pattern as 101.',
    'Cover the leftmost bit. Both 0101 and 1101 spell 101 on the right. The helper bit can vary without changing the answer.',
    'Erase one controlled flip. Predict which 1 will disappear from the three answer bits, then run again.'),
  grover4:circuit('grover4','Grover search','Can one answer stand out among 16?',
    'H on four wires starts all 16 answers equally. Each of two rounds marks 1011 with a phase change, then mixes the possibilities to increase its weight.',
    'Before the search each answer had a 6.25% chance. Find 1011 and compare its bar with the remaining small bars.',
    'Switch between Probabilities and Shot Histogram. The first gives the calculated odds. The second shows a sample, which can differ slightly.'),
  qft3:circuit('qft3','Fourier transform','Can equal bars hide information?',
    'Each X flips a bit from 0 to 1. The two X gates prepare 101. The controlled turns and H gates turn that input into a pattern of directions, called phases.',
    'Read the Phase column. Every answer has about a one-in-eight chance, yet the angle changes by −135° each time. A full turn wraps around.',
    'Remove the first two X gates to start at 000. Run again. Compare the angles and then compare the probabilities.'),
  qec5:circuit('qec5','Error correction','Can the circuit repair one flip?',
    'Three wires hold a state that should agree. An X flips the middle bit. Two more wires check neighbouring pairs for differences and guide a correction.',
    'Split 11000 into 11 and 000. The first two bits record two disagreements. The final three agree again. The same applies to 11111.',
    'Erase the single X on the middle data wire in column 3. With no error, the two check bits should both be zero.'),
  ghz10:circuit('ghz10','GHZ · 10 wires','What changes when the state no longer fits?',
    'The first wire controls nine others. The 1,024 possible strings need twice the FPGA working space, so the ESP32 sends smaller pieces called tiles.',
    'Look for all zeroes or all ones. FPGA_TILED on the receipt means the chips shared the work. Verification checks every amplitude, including the other 1,022.',
    'Choose Profile ×5 to time five runs. Compare the elapsed time with the FPGA compute time. Moving data over the cable also takes time.'),
  mzi:{name:'Two light paths',steps:[
    step('phiSlider','Where does the light go?','A beam takes two paths that meet again. Phase describes how far one wave has turned relative to the other. Start with both in step.','Set 0°',()=>change('phiSlider',0)),
    step('mziCanvas','One detector gets everything','At zero the paths reinforce at D0 and cancel at D1. What would a quarter turn do?','Set 90°',()=>change('phiSlider',90),clicks),
    step('mziClicks','A 50/50 split','The same 1,000 simulated arrivals are now evenly split. Turn the wave another quarter.','Set 180°',()=>change('phiSlider',180),clicks),
    step('phiSlider','The other detector wins','Move the slider to 360°. A complete turn takes you back to the start, just like the phase gates in the circuit lab.','Finish',null,clicks)
  ]},
  pol:{name:'Polarisation',steps:[
    step('polIn','How much light passes?','Imagine turning one polarising filter in front of another. We’ll start with the light and the filter both horizontal.','Align filters',()=>{change('polIn',0);change('polSlider',0)}),
    step('polCanvas','The lines overlap','When the two directions agree, all the light passes. Turn the filter halfway to a right angle.','Turn to 45°',()=>change('polSlider',45),passed),
    step('polCanvas','Half the light gets through','At 45° the filter passes half. Now put the two directions at right angles.','Turn to 90°',()=>change('polSlider',90),passed),
    step('polSlider','Crossed filters','The horizontal light is blocked. Try circular input and move the angle yourself. The fraction stays at half.','Finish',null,passed)
  ]},
  slit:{name:'Double slit',steps:[
    step('slitN','Where will the next dot land?','In this model each dot represents one arrival after passing a pair of slits. Start with a small sample.','Show 50 dots',()=>{change('slitD',5);change('slitN',50)}),
    step('slitCanvas','Look for gaps','With just 50 dots it is hard to tell which areas are more likely. Keep the slits where they are and collect a bigger sample.','Show 2,000',()=>change('slitN',2000)),
    step('slitCanvas','Bands emerge','Waves reinforce in the bright bands and cancel in the gaps. Try increasing the distance between the slits.','Widen slits',()=>change('slitD',9)),
    step('slitD','Closer bands','Slide the separation back towards 2. The pattern spreads out. The picture is a model of the arrivals.')
  ]},
  teleport:{name:'Teleportation',steps:[
    step('tpState','Can two bits describe the correction?','Alice and Bob share an entangled pair. Choose an input state for Alice. A joint measurement gives her two bits to send to Bob.','Send state',()=>runProto('teleport')),
    step('tpRes','Read the two bits','Bob uses those bits to pick a correction. Compare the original and recovered numbers. Fidelity 1 means an exact match in this model.','Try input 1',()=>{change('tpState','1');return runProto('teleport')},fidelity),
    step('tpRes','What actually travelled?','Only the two ordinary bits travel after the shared pair is ready. Bob needs them to recover the state, and Alice loses the original.','Finish',null,fidelity)
  ]},
  bb84:{name:'BB84 · sharing bits',steps:[
    step('eveSlider','Which bits can Alice and Bob keep?','The sender and receiver choose between two ways of orienting and reading light. They keep the positions where their choices matched.','Send with Eve off',()=>sendBits(0)),
    step('bb84Res','Read the error rate','Roughly half of 256 positions survive. Without interception the model should show zero errors. Now let Eve measure every signal.','Intercept all',()=>sendBits(100),keptBits),
    step('bb84Res','Compare the kept bits','Eve sometimes chooses the wrong orientation. Expect roughly a quarter of the kept bits to disagree. Repeat with the slider at 50% to compare.','Finish',null,keptBits)
  ]},
  chsh:{name:'CHSH Bell test',steps:[
    step('chshShots','Do matching answers tell the whole story?','Two observers each choose from two settings. Combine the four pairs of settings into a score called S. Local prearranged answers have a limit of 2.','Try 512 shots',()=>bellScore(512)),
    step('chshRes','Look for S','This model samples quantum probabilities. With a small sample the score can vary noticeably. Try more shots for each setting.','Try 8,192',()=>bellScore(8192),score),
    step('chshRes','Compare with 2.83','The score tends towards 2.83 with many samples. This illustrates the prediction. A physical test would require particles and detectors.','Finish',null,score)
  ]},
  threat:{name:'Migration timeline',steps:[
    step('mxSlider','How long must a record stay private?','Imagine a ten-year record and a three-year upgrade. Suppose the risk becomes relevant in twelve years. These dates are assumptions.','Set example',()=>{change('mxSlider',10);change('mySlider',3);change('mzSlider',12)}),
    step('moscaBox','Add the first two times','The total is thirteen years. The example leaves only twelve. Shorten the upgrade to one year and compare the two totals.','Try one year',()=>change('mySlider',1)),
    step('mzSlider','Move the estimate','You now have one year of room in this example. Change the last slider to explore how the estimate affects planning.')
  ]},
  kem:{name:'ML-KEM · shared secret',steps:[
    step('kemParam','How can two sides agree?','One side sends a public key. The other sends back a package called a ciphertext. Both should end up with the same secret. Use disposable demo values only.','Run ML-KEM-768',()=>{change('kemParam',1);change('kemFault','clean');change('kemNoise',0);return runKem()}),
    step('kemOut','Read both columns','The ESP32 runs the same test with and without FPGA help. Look for a match on both sides. Compare total time, which includes transfers.','Try ML-KEM-512',()=>{change('kemParam',0);return runKem()}),
    step('kemOut','Compare sizes','Read the three sizes in bytes, in order from public key to private key to ciphertext. Choose the 1024 option and run again to compare how much data the two sides exchange.')
  ]},
  ntt:{name:'Seven-stage transform',steps:[
    step('kMul','Can we recover a list of 256 numbers?','The number theoretic transform (NTT) rewrites the list to make multiplication in ML-KEM easier. The board runs the transform and its inverse.','Run transform',async()=>{await runNtt();change('nttStage',0)}),
    step('nttCanvas','Start with the original list','The bars show numbers. Step through the stages with the slider. The computer models intermediate steps, while the board supplies the endpoints.','Go to stage 7',()=>change('nttStage',7)),
    step('nttMeta','Check both counts','Look for 0/256 twice. One check compares the output with a reference. The other compares the recovered list with the original.','Finish',null,checkCounts)
  ]},
  hybrid:{name:'Hybrid exchange',steps:[
    step('hybParam','Why combine two methods?','Your computer runs X25519 and the Shrike-Fi runs ML-KEM. This local demo combines the two results. It displays disposable values.','Run both',()=>{byId('hybEveQ').checked=false;byId('hybEveL').checked=false;return runHybrid()}),
    step('hybOut','Look for matching keys','The demo checks agreement between both sides. Compare the number of bytes for X25519 alone with the combined exchange.','Show key sizes'),
    step('hybSizes','Read the two size bars','The extra bytes come from ML-KEM. Change the parameter set and run again. The switches describe hypothetical scenarios only.')
  ]},
  slh:{name:'SLH-DSA · signatures',steps:[
    step('slhMsg','Can we trust this signature?','Use the sample message or enter a short, non-private one. The ESP32 signs it, verifies the signature, then flips one bit of the signature and checks again. This may take a few seconds.','Sign and check',runSlh),
    step('slhOut','Why are there two checks?','The original signature should pass. A second PASS means the board rejected the altered signature. The message stayed the same.','Compare sizes'),
    step('signatureSize','A small key and a long signature','This variant has a 32-byte public key and a 17,088-byte signature. The signature contains many hash values needed to check it. Compare signing and verification time.')
  ]}
};

function clicks(){return byId('mziClicks').textContent;}
function passed(){return Math.round(Number(byId('polP').textContent)*100)+'% transmitted';}
function sendBits(rate){change('eveSlider',rate);return runProto('bb84');}
function bellScore(shots){change('chshShots',shots);return runProto('chsh');}

let topic, tourVersion=0;
function toggleGuideMenu(open=byId('guideMenu').hidden){
  byId('guideMenu').hidden=!open;
  byId('guideStep').hidden=open;
  byId('guideIndex').textContent=open?'Back to lesson':'All '+guideOrder.length+' experiments';
  byId('guideIndex').setAttribute('aria-expanded',String(open));
  byId('tourCard').classList.toggle('catalog',open);
  byId('tourCard').scrollTop=0;
  if(open) byId('guideMenu').querySelector('[aria-current="true"]').focus({preventScroll:true});
}
function buildGuideMenu(){
  const menu=byId('guideMenu');
  for(const [label,,ids] of guideLabs){
    const head=document.createElement('h5');
    head.textContent=label;
    menu.append(head);
    for(const id of ids){
      const button=document.createElement('button');
      button.dataset.lesson=id;
      button.textContent=lessons[id].name;
      button.onclick=()=>startTour(id);
      menu.append(button);
    }
  }
}
function currentTopic(){
  const tab=document.querySelector('main > section:not(.hidden) [data-experiment].active');
  if(tab) return tab.dataset.experiment;
  const preset=byId('presetSel').value;
  return guideOrder.includes(preset)?preset:'bell';
}
function startTour(id=currentTopic()){
  if(!boardReady || !guideOrder.includes(id)) return;
  endTour();
  const [,mode]=guideLabs.find(lab=>lab[2].includes(id));
  document.querySelector('[data-lab="'+mode+'"]').click();
  if(mode!=='quantum') document.querySelector('[data-experiment="'+id+'"]').click();
  topic=id;
  const why=byId('guideWhy');
  why.open=false;
  why.querySelector('summary').textContent=questions[id][0];
  why.querySelector('p').textContent=questions[id][1];
  toggleUSBHelp(false);
  byId('traceDrawer').classList.add('hidden');
  for(const btn of byId('guideMenu').querySelectorAll('button'))
    btn.setAttribute('aria-current',String(id===btn.dataset.lesson));
  toggleGuideMenu(false);
  byId('tourOverlay').classList.remove('hidden');
  document.body.classList.add('guiding');
  showStep(0);
}
function endTour(){
  tourVersion++;
  tourIdx=-1;
  document.querySelector('.guide-target')?.classList.remove('guide-target');
  byId('tourOverlay').classList.add('hidden');
  document.body.classList.remove('guiding');
}
function showStep(i){
  const lesson=lessons[topic];
  if(i>=lesson.steps.length) return endTour();
  tourIdx=i;
  const {target,title,body,label,result}=lesson.steps[i];
  const elem=byId(target), card=byId('tourCard');
  document.querySelector('.guide-target')?.classList.remove('guide-target');
  byId('guideName').textContent=lesson.name+'  ·  '+(guideOrder.indexOf(topic)+1)+' of '+guideOrder.length;
  byId('tourCount').textContent=(i+1)+' / '+lesson.steps.length;
  byId('tourTitle').textContent=title;
  byId('tourText').textContent=body;
  byId('guideWhy').open=false;
  byId('guideResult').textContent=result?result():'';
  byId('guideResult').hidden=!result;
  byId('tourPrev').disabled=i===0;
  byId('tourNext').textContent=label;
  byId('tourNext').disabled=byId('guideIndex').disabled=false;
  const onward=byId('continueGuide');
  const nextId=guideOrder[guideOrder.indexOf(topic)+1];
  onward.hidden=i!==lesson.steps.length-1;
  onward.textContent=nextId?'Continue to '+lessons[nextId].name+' →':'Choose another experiment';
  onward.onclick=()=>nextId?startTour(nextId):toggleGuideMenu(true);
  card.scrollTop=0;
  elem.classList.add('guide-target');
  elem.scrollIntoView({block:'center',inline:'nearest'});
  byId('tourNext').focus({preventScroll:true});
}
async function moveTour(delta){
  if(tourIdx<0 || !boardReady || byId('tourNext').disabled) return;
  const i=tourIdx,version=tourVersion;
  const lesson=lessons[topic];
  if(i && guideLabs[0][2].includes(topic) &&
      (!lastResult || byId('presetSel').value!==topic || stepCursor!==null || lastResult.noise))
    return showStep(0);
  if(delta<0) {
    // Recreate earlier software-only controls when revisiting a model.
    if(i>1 && ['mzi','pol','slit','threat','teleport','chsh','bb84'].includes(topic)){
      await lesson.steps[i-2].action();
      if(version!==tourVersion) return;
    }
    return showStep(Math.max(0,i-1));
  }
  const {action,label}=lesson.steps[i];
  if(!action) return showStep(i+1);
  const next=byId('tourNext');
  next.disabled=byId('tourPrev').disabled=byId('guideIndex').disabled=true;
  next.textContent='Running…';
  try{
    showErr('');
    const success=await action();
    if(!boardReady || version!==tourVersion) return;
    if(action===verifyHardware && !success) throw Error(byId('verifyBox').textContent || 'Run the comparison again.');
    if(!byId('errBanner').classList.contains('hidden')) throw Error(byId('errBanner').textContent);
    showStep(i+1);
  }catch(err){
    if(version!==tourVersion) return;
    byId('guideResult').textContent=err.message;
    byId('guideResult').hidden=false;
    next.textContent=label;
    next.disabled=byId('guideIndex').disabled=false;
    byId('tourPrev').disabled=i===0;
  }
}
buildGuideMenu();
