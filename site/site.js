const el=id=>document.getElementById(id);
const parts={
  uart:['UART · Connect here','This USB-C socket carries power and data through the CH9102 bridge. Look for UART on the back of the board.'],
  power:['Power · Left USB-C','This socket can power the board. Move the cable to UART on the right to run Studio.'],
  cpu:['ESP32-S3 · Controller','Receives the circuit over USB, sends instructions to the FPGA and returns the results. It can also run the same calculation for comparison.'],
  fpga:['FPGA pins · SLG47910','These two rows of pins connect to the programmable chip that runs the gates. Leave them free for the Studio experiments.'],
  reset:['Reset','Restarts the controller. If Studio gets no reply, press this once, wait a few seconds and reconnect.'],
  boot:['Boot','Used to put the board into programming mode. Leave it released when connecting to Studio.'],
  antenna:['Antenna','The zigzag track is the wireless antenna. Keep it at the top when identifying the two USB-C sockets. Studio uses the cable.'],
  qwiic:['Qwiic · Sensor connector','This smaller connector is for I²C accessories. You can leave it empty for all the built-in examples.']
};
for(const button of document.querySelectorAll('[data-chip]')){
  button.onclick=()=>{
    for(const b of document.querySelectorAll('[data-chip]')) b.setAttribute('aria-pressed',String(button===b));
    [el('part').textContent,el('detail').textContent]=parts[button.dataset.chip];
  };
}
document.querySelector('[data-chip=uart]').click();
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
