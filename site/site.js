const el=id=>document.getElementById(id);
const parts={
  cpu:['ESP32-S3 · Controller','Holds 4,096 amplitudes in a 16 KiB buffer, selects tiles and sends native gate instructions to the FPGA.'],
  fpga:['SLG47910 · Programmable logic','Runs gates at 20 MHz or switches to a 12.24 MHz polynomial transform engine. Select another chip to trace its role.'],
  flash:['8 MB flash · Image store','LittleFS keeps both 46,408-byte FPGA images on the microcontroller. The controller loads one at a time over SPI.']
};
for(const button of document.querySelectorAll('[data-chip]')){
  button.onclick=()=>{
    for(const b of document.querySelectorAll('[data-chip]')) b.setAttribute('aria-pressed',String(button===b));
    [el('part').textContent,el('detail').textContent]=parts[button.dataset.chip];
  };
}
document.querySelector('[data-chip=fpga]').click();
for(let i=0;i<12;i++) {
  const track=document.createElementNS('http://www.w3.org/2000/svg','path');
  track.setAttribute('d','M'+(67.5+i*15)+' 60v'+(7+i*2)+'l20 20v28 M'+(322.5+i*15)+' 255v-'+(8+i*2)+'l-15 -15v-29');
  el('tracks').append(track);
}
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
