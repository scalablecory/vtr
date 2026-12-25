// Clock, sources and stability; each embedded asset fits one response buffer.
const $=i=>document.getElementById(i),
f=(v,d=3)=>v==null?'–':Math.abs(v)<1e-3&&v?v.toExponential(2):(+v).toFixed(d),
ms=v=>v==null?'–':f(v*1e3)+' ms';
async function get(p){const r=await fetch(p,{headers:{Accept:'application/json'}});
if(!r.ok)throw r.status;return r.json()}
function row(c,t){return '<tr>'+c.map(x=>`<${t}>${x}</${t}>`).join('')+'</tr>'}
const esc=v=>String(v??'–').replace(/[&<>"']/g,c=>'&#'+c.charCodeAt(0)+';');
function chart(el,pts,keys,unit){
const W=360,H=200,L=46,B=28,p=[];
for(const k of keys)for(const q of pts)if(q[k]>0)p.push([q.tau_s,q[k]]);
if(!p.length){el.innerHTML='<text x="46" y="100">Collecting phase samples…</text>';return}
const lx=p.map(v=>Math.log10(v[0])),ly=p.map(v=>Math.log10(v[1])),
x0=Math.min(...lx),x1=Math.max(...lx)+.01,y0=Math.floor(Math.min(...ly)),
y1=Math.ceil(Math.max(...ly))+(Math.min(...ly)==Math.max(...ly)),
X=v=>L+(Math.log10(v)-x0)/(x1-x0)*(W-L-8),Y=v=>H-B-(Math.log10(v)-y0)/(y1-y0)*(H-B-12);
let s='';for(let e=y0;e<=y1;e++)s+=`<path d="M${L} ${Y(10**e)}H352" style="stroke:var(--border)"/><text x="2" y="${Y(10**e)+3}">1e${e}</text>`;
s+=`<text x="${L}" y="${H-4}">τ ${f(10**x0,0)}–${f(10**x1,0)} s · ${unit}</text>`;
keys.forEach((k,i)=>{const c=['--accent','--second'][i],q=pts.filter(v=>v[k]>0);
s+=`<polyline fill="none" stroke-width="2" style="stroke:var(${c})" points="${q.map(v=>X(v.tau_s)+','+Y(v[k])).join(' ')}"/>`
+q.map(v=>`<circle r="3" style="fill:var(${c})" cx="${X(v.tau_s)}" cy="${Y(v[k])}"/>`).join('')
+`<text x="${W-65}" y="${14+14*i}" style="fill:var(${c})">${k}</text>`});
el.innerHTML=s}
async function ntp(){try{const n=await get('/ntp'),t=n.time||{},y=n.system||{};
$('c').textContent=t.time||'no time yet';
$('q').textContent=t.quality||'waiting for time';
$('v').innerHTML=row(['STRATUM','OFFSET','JITTER','FREQUENCY','POLL'],'th')+
row([y.stratum??'–',ms(y.offset_s),ms(y.jitter_s),f(y.frequency_ppm)+' ppm',y.poll_log2_s==null?'–':2**y.poll_log2_s+' s'],'td');
const src=n.sources||[],used=src.filter(r=>['selected','combined'].includes(r.state)).length;
$('n').textContent=`${used} contributing / ${src.length} discovered · ${y.synchronized?'synchronized':'acquiring'} · intersection, clustering & distance-weighted combination`;
$('s').innerHTML=row(['server / profile','state','reach','stratum','offset','delay','jitter'],'th')+
src.map(r=>row([esc(r.server),esc(r.state),r.reach.toString(8).padStart(3,'0'),r.stratum,ms(r.offset_s),
ms(r.delay_s),ms(r.jitter_s)],'td')+`<tr><td class="profile" colspan="7">${esc(r.accepted)} accepted / ${esc(r.sent)} sent · ${esc(r.kisses)} KoD · poll ${r.poll_log2_s==null?'–':2**r.poll_log2_s+' s'} · dispersion ${ms(r.dispersion_s)} · root delay ${ms(r.root_delay_s)} · root dispersion ${ms(r.root_dispersion_s)} · association age ${f(r.since_added_s,0)} s</td></tr>`).join('');$('clock').className=$('ntp').className=''}
catch(e){$('clock').className=$('ntp').className='stale'}}
async function stab(){try{const s=await get('/stability'),p=s.points||[];
$('t').textContent=`Series ${s.series} · ${s.samples} samples · ${s.tau0_s||'–'} s nominal interval`;
chart($('a'),p,['adev','mdev'],'fractional frequency');chart($('d'),p,['tdev_s'],'seconds');
$('stab').className=''}catch(e){$('stab').className='stale'}}
function tick(){ntp();stab()}tick();setInterval(tick,5000);
