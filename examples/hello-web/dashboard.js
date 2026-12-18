// Clock, sources and stability; each embedded asset fits one response buffer.
const $=i=>document.getElementById(i),
f=(v,d=3)=>v==null?'–':Math.abs(v)<1e-3&&v?v.toExponential(2):(+v).toFixed(d),
ms=v=>v==null?'–':f(v*1e3)+' ms';
async function get(p){const r=await fetch(p,{headers:{Accept:'application/json'}});
if(!r.ok)throw r.status;return r.json()}
function row(c,t){return '<tr>'+c.map(x=>`<${t}>${x}</${t}>`).join('')+'</tr>'}
function chart(el,pts,keys,unit){
const W=360,H=200,L=46,B=28,p=[];
for(const k of keys)for(const q of pts)if(q[k]>0)p.push([q.tau_s,q[k]]);
if(!p.length){el.innerHTML='<text x="46" y="100">Collecting phase samples…</text>';return}
const lx=p.map(v=>Math.log10(v[0])),ly=p.map(v=>Math.log10(v[1])),
x0=Math.min(...lx),x1=Math.max(...lx)+.01,y0=Math.floor(Math.min(...ly)),
y1=Math.ceil(Math.max(...ly))+(Math.min(...ly)==Math.max(...ly)),
X=v=>L+(Math.log10(v)-x0)/(x1-x0)*(W-L-8),Y=v=>H-B-(Math.log10(v)-y0)/(y1-y0)*(H-B-12);
let s='';for(let e=y0;e<=y1;e++)s+=`<path d="M${L} ${Y(10**e)}H352" stroke="#e5ebe9"/><text x="2" y="${Y(10**e)+3}">1e${e}</text>`;
s+=`<text x="${L}" y="${H-4}">τ ${f(10**x0,0)}–${f(10**x1,0)} s · ${unit}</text>`;
keys.forEach((k,i)=>{const c=['#17816f','#ba7c45'][i],q=pts.filter(v=>v[k]>0);
s+=`<polyline fill="none" stroke-width="2" stroke="${c}" points="${q.map(v=>X(v.tau_s)+','+Y(v[k])).join(' ')}"/>`
+q.map(v=>`<circle r="3" fill="${c}" cx="${X(v.tau_s)}" cy="${Y(v[k])}"/>`).join('')
+`<text x="${W-65}" y="${14+14*i}" style="fill:${c}">${k}</text>`});
el.innerHTML=s}
async function ntp(){try{const n=await get('/ntp'),t=n.time||{},y=n.system||{};
$('c').textContent=t.time||'no time yet';
$('q').textContent=t.quality||'waiting for time';
$('v').innerHTML=row(['STRATUM','OFFSET','JITTER','FREQUENCY','POLL'],'th')+
row([y.stratum??'–',ms(y.offset_s),ms(y.jitter_s),f(y.frequency_ppm)+' ppm',y.poll_log2_s==null?'–':2**y.poll_log2_s+' s'],'td');
$('s').innerHTML=row(['server','state','reach','stratum','offset','delay','jitter'],'th')+
(n.sources||[]).map(r=>row([r.server,r.state,r.reach.toString(8),r.stratum,ms(r.offset_s),
ms(r.delay_s),ms(r.jitter_s)],'td')).join('');$('clock').className=$('ntp').className=''}
catch(e){$('clock').className=$('ntp').className='stale'}}
async function stab(){try{const s=await get('/stability'),p=s.points||[];
$('t').textContent=`Series ${s.series} · ${s.samples} samples · ${s.tau0_s||'–'} s interval`;
chart($('a'),p,['adev','mdev'],'fractional frequency');chart($('d'),p,['tdev_s'],'seconds');
$('stab').className=''}catch(e){$('stab').className='stale'}}
function tick(){ntp();stab()}tick();setInterval(tick,5000);
