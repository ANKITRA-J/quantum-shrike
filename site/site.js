const el=id=>document.getElementById(id);
const parts={
  uart:['UART · Connect here','This USB-C socket carries power and data through the CH9102 bridge. Look for UART on the back of the board.'],
  power:['Power · USB-C','This socket can power the board. Use the socket marked UART to run Studio.'],
  cpu:['ESP32-S3 · Controller','Receives the circuit over USB, sends instructions to the FPGA and returns the results. It can also run the same calculation for comparison.'],
  fpga:['FPGA pins · SLG47910','These two rows of pins connect to the programmable chip that runs the gates. Leave them free for the Studio experiments.'],
  reset:['Reset','Restarts the controller. If Studio gets no reply, press this once, wait a few seconds and reconnect.'],
  boot:['Boot','Used to put the board into programming mode. Leave it released when connecting to Studio.'],
  antenna:['Antenna','The zigzag track is the wireless antenna. Studio uses the cable.'],
  qwiic:['Qwiic · Sensor connector','This smaller connector is for I²C accessories. You can leave it empty for all the built-in examples.']
};
parts.headers=['Pin headers','These rows bring the chips’ signals out to pins. Read the labels on this side before connecting accessories.'];
parts.io=['I/O labels','IO labels identify the connections to the ESP32. The FPGA connections have their own labels on the opposite row.'];
// Label, horizontal anchor, component position and label row for each feature.
const faces={
  front:[
    ['power','Power',10,10,23,0],['fpga','FPGA pins',37,47,49,0],
    ['reset','Reset',61,60,16,0],['antenna','Antenna',87,90,46,0],
    ['uart','UART',10,10,78,1],['qwiic','Qwiic',32,22,91,1],
    ['boot','Boot',55,60,84,1],['cpu','ESP32-S3',82,74,57,1]
  ],
  back:[
    ['uart','UART',11,10,20,0],['io','I/O labels',53,54,14,0],
    ['antenna','Antenna',87,89,50,0],['power','Power',11,10,80,1],
    ['headers','Pin headers',52,48,95,1]
  ]
};
function boardView(face){
  const logic=face==='logic', back=face==='back';
  document.querySelectorAll('[data-view]').forEach(b=>b.setAttribute('aria-pressed',String(b.dataset.view===face)));
  el('pcb').hidden=logic;
  el('logicView').hidden=!logic;
  if(logic){
    el('socketTip').textContent='the port marked UART on the back of the board.';
    el('part').textContent='Follow the signal';
    el('detail').textContent='Select the diagram for a closer look at the USB link, the two chips and the return path.';
    return;
  }
  const img=document.querySelector('.front img');
  img.classList.toggle('reverse',back);
  el('socketTip').textContent=back?'the upper USB-C port in this back view.':'the lower USB-C port in this front view.';
  img.alt='Shrike-Fi '+face+' with the antenna to the right. UART is the '+(back?'upper':'lower')+' USB-C socket.';
  const svg=el('pcb').querySelector('svg'), labels=el('labels');
  labels.replaceChildren();
  svg.replaceChildren();
  for(const [id,label,x,dx,dy,bottom] of faces[face]){
    const button=document.createElement('button');
    button.dataset.chip=id;
    button.className=bottom?'lower':'';
    button.style.left=x+'%';
    button.textContent=label;
    const group=document.createElementNS(svg.namespaceURI,'g');
    const y=bottom?545:115, point=158+dy*3.44;
    const path=document.createElementNS(svg.namespaceURI,'path');
    path.setAttribute('d',['M',10*x,bottom?592:68,'V',y,'L',dx*10,bottom?519:141,'V',point].join(' '));
    const dot=document.createElementNS(svg.namespaceURI,'circle');
    dot.setAttribute('cx',dx*10);
    dot.setAttribute('cy',point);
    dot.setAttribute('r',8);
    group.append(path,dot);
    button.onclick=()=>{
      for(const item of labels.children) item.setAttribute('aria-pressed',String(item===button));
      for(const line of svg.children) line.classList.toggle('selected',line===group);
      [el('part').textContent,el('detail').textContent]=parts[id];
      if(id==='uart') el('detail').textContent=(back?'Upper':'Lower')+' USB-C socket in this view. The CH9102 bridge carries data between your browser and the board. Choose USB Single Serial.';
    };
    labels.append(button);
    svg.append(group);
  }
  labels.querySelector('[data-chip=uart]').click();
}
for(const b of document.querySelectorAll('[data-view]')) b.onclick=()=>boardView(b.dataset.view);
boardView('front');
function plot(){
  const timer=el('timer').value;
  const rows=measurements.filter(x=>x.workload===el('case').value);
  el('bars').replaceChildren();
  rows.forEach((r,i)=>{
    const label=document.createElement('div'),num=document.createElement('b');
    num.textContent=r[timer].toFixed(2)+' ms';
    label.append(i?'Grouped + bulk SPI':'Original firmware',num);
    const bar=document.createElement('span');
    bar.style.width=100*r[timer]/rows[0][timer]+'%';
    el('bars').append(label,bar);
  });
  el('caption').textContent=(rows[0][timer]/rows[1][timer]).toFixed(2)+'× faster · median of '+rows[0].runs+' runs each · '+rows[0].tiles+' → '+rows[1].tiles+' tile pairs';
}
el('case').onchange=el('timer').onchange=plot;
plot();
