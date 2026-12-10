const fs=require('node:fs'), vm=require('node:vm'), assert=require('node:assert/strict');
const elements={};
let paints=0, downloaded=false, callbacks=[], serial=0;
for(const id of ['view','frame','seed','stick-probability','stop','time-limit-note','mass','radius','play','first','last','speed','palette','plus','minus','left','right','up','down','fit','save'])elements[id]={value:'1',textContent:''};
elements.speed.value='100';elements.palette.value='age';
let wallPaints=0;
elements.view.getContext=()=>({fillRect(){paints++},beginPath(){},arc(){},moveTo(){},lineTo(){},stroke(){wallPaints++},strokeRect(){wallPaints++}});
elements.view.getBoundingClientRect=()=>({left:0,top:0,width:960,height:540});
const listeners={};
elements.view.addEventListener=(type,handler,options)=>{listeners[type]={handler,options}};
elements.view.setPointerCapture=id=>{elements.view.captured=id};
elements.view.toBlob=fn=>fn({test:true});
const sandbox={document:{getElementById:id=>elements[id],createElement:()=>({click(){downloaded=true}})},
window:{addEventListener(){}}, requestAnimationFrame:fn=>{callbacks.push(fn);return ++serial},
cancelAnimationFrame:()=>{}, URL:{createObjectURL:()=> 'blob:test',revokeObjectURL:()=>{}},
setTimeout:fn=>fn(),console};
const [file='examples/classic/replay.html', expectedProbability, initial='1', final='1000', walls, timed]=process.argv.slice(2);
const html=fs.readFileSync(file,'utf8');
const script=html.match(/<script>([\s\S]*?)<\/script>/)[1];
vm.runInNewContext(script,sandbox);
if(expectedProbability!==undefined){
  assert(html.includes('id="stick-probability"'));
  assert.equal(String(elements['stick-probability'].textContent),expectedProbability);
}
assert.equal(Number(elements.frame.value),Number(final));
if(timed==='timed'){
  assert.equal(elements['time-limit-note'].hidden,false);
  assert(elements['time-limit-note'].textContent.includes(String(Number(final)-Number(initial))));
  if(Number(final)>0)assert(vm.runInNewContext('zoom>1',sandbox));
}
elements.first.onclick(); assert.equal(Number(elements.frame.value),Number(initial));
if(Number(initial)<Number(final)){
  elements.play.onclick();callbacks.shift()(1000);callbacks.shift()(1100);
  assert(Number(elements.frame.value)>Number(initial));
  if(Number(elements.frame.value)<Number(final))elements.play.onclick();
}else{
  assert.equal(elements.play.disabled,true);
  elements.play.onclick();assert.equal(callbacks.length,0);
}
if(walls==='walls')assert(wallPaints>0);
elements.last.onclick();assert.equal(Number(elements.frame.value),Number(final));
elements.palette.value='mono';elements.palette.onchange();elements.plus.onclick();
if(listeners.wheel){
  elements.fit.onclick();
  const atCursor=()=>vm.runInNewContext('cx+width/4/scale()',sandbox);
  const anchor=atCursor();let prevented=false;
  listeners.wheel.handler({clientX:720,clientY:270,deltaY:-100,deltaMode:0,preventDefault(){prevented=true}});
  assert(prevented);assert.equal(listeners.wheel.options.passive,false);
  assert(vm.runInNewContext('zoom>1',sandbox));assert(Math.abs(atCursor()-anchor)<1e-9);
  const start={pointerId:1,button:0,clientX:480,clientY:270};
  const before=vm.runInNewContext('cx',sandbox);
  elements.view.onpointerdown(start);assert.equal(elements.view.captured,1);
  elements.view.onpointermove({...start,clientX:520});
  const after=vm.runInNewContext('cx',sandbox);assert(after<before);
  elements.view.onpointerup({...start,clientX:520});assert.equal(vm.runInNewContext('cx',sandbox),after);
}else{
  elements.view.onclick({clientX:480,clientY:270});
}
elements.fit.onclick();elements.save.onclick();assert(downloaded);assert(paints>0);
console.log('PASS: viewer JavaScript with simulated DOM and canvas callbacks (not real browser)');
