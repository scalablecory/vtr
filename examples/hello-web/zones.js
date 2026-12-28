// The display's zones (canvas::zoned_sink's rows) of waterfall.js's lines: the Web, Network
// and Time zones, a row each, and a row's chain: pointing at a row, or clicking it to keep
// it, marks it, the operations it runs under and those under it (by the parent ids /log
// prints, "(in #N)") with a strip of its lane's colour. A row of this page's own requests
// (their target's `you=` tag, dashboard.html's) says "you" at its label's end; no row shows
// a tag (log.js's untag). Uses waterfall.js's zr, wfNow and dirty, log.js's untag, and the
// page's $ and you. A wait's line ("= #N timer, 180 ms left", decision 0244 amendment A4:
// vtr/log/console.hpp writes it, change both) gives a live row what it waits on (wt) and its
// deadline (wu, 0 for none), which "= #N resumed", the next progress and the end take away
// (zWaitOf, from waterfall.js's wfLine). A waiting row's state is its state and its wait
// with the time left now, or the wait alone when both do not fit, no time under a
// millisecond (canvas's zoned_draw.cpp, waiting_words: change both).
let zHover=0,zPin=0;
function zWaitOf(o,msg,at){const w=/^(.*?)(?:, (?:([\d.]+) (us|ms|s) left|due))?$/.exec(msg);
if(msg=='resumed')o.wt='';else{o.wt=w[1];o.wu=w[2]?at+w[2]/{us:1e6,ms:1e3,s:1}[w[3]]:0}}
function zLeft(v){v+=1e-9;return v<1e-3?'':', '+(v<1?(v<.01?(Math.floor(v*1e4)/10).toFixed(1):
Math.floor(v*1e3))+' ms':(Math.floor(v*10)/10).toFixed(1)+' s')+' left'}
function zState(o,now){const s=untag(o.w);if(!o.wt||o.st!='live')return s;
const w=o.wt+(o.wu?zLeft(o.wu-now):''),b=s+' · '+w;return b.length<=26?b:w}
function zChain(id){const on=new Set,by={},all=zr.flat();if(!id)return on;
for(const o of all)by[o.id]=o;for(let p=id,n=0;p&&n<9;p=by[p]?.p,n++)on.add(p);
const down=new Set([id]);for(let g=1;g;){g=0;for(const o of all)
if(o.id&&!down.has(o.id)&&down.has(o.p)){down.add(o.id);g=1}}
for(const d of down)on.add(d);return on}
function wfZones(){const now=wfNow(),on=zChain(zHover||zPin);
['Web','Network','Time'].forEach((n,z)=>{const r=zr[z],live=r.filter(o=>o.st=='live').length,
e=$('z'+z);e.textContent=n+'  '+(live?live+' in progress':'idle');
for(const o of r){const s=document.createElement('span');s.dataset.id=o.id||0;
if(on.has(o.id))s.style.cssText='background:var(--track);box-shadow:inset 3px 0 var(--lane-'+o.l+')';
const y=o.label.includes('you='+you+' ')||o.label.endsWith('you='+you),t=untag(o.label);
s.textContent=({live:'◌',done:'✓',fail:'✗',ev:'•'}[o.st])+' '+o.c.toUpperCase().padEnd(5)+
(y?t.slice(0,40).padEnd(41)+'you ':t.slice(0,44).padEnd(45))+zState(o,now).slice(0,26).padEnd(27)+
(o.st=='live'?(now-o.s).toFixed(1)+' s':o.took||'');e.append('\n',s)}})}
for(let z=0;z<3;z++){const e=$('z'+z),id=v=>+v.target.dataset?.id||0;
e.onmouseover=v=>{zHover=id(v);dirty=1};e.onmouseleave=()=>{zHover=0;dirty=1};
e.onclick=v=>{const i=id(v);zPin=zPin==i?0:i;dirty=1}}
