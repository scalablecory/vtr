// The display's view (canvas::zoned_sink) of /log: colors.cpp's lanes (WL, their
// categories WC), a bar per operation over 4 s in its category's colour (CK's index;
// live: a bright head; ended: faint; a tick when acked), 3 sub-rows, "+N"; the zones'
// lines (zr; CZ: a category's zone), which zones.js's wfZones draws, WN a zone, one more
// a lane the merge saves. Bars keep their place when times go from uptime to UTC. Waits:
// zones.js's zWaitOf.
const WL=['http','tls','net','other'],WC=['http','tls','net','dns dhcp mdns ntp boot'],
CK=['http','tls','dns','dhcp','mdns','net','ntp','boot'],CZ=[0,0,1,1,1,1,2,0],WN=9+CK.length-WL.length;
const ops={},bars=WL.map(()=>[]),zr=[[],[],[]];let tl=0,ta=0,dirty=1,tu;
$('wc').height=6+WL.length*22;
function wfAt(s){s=s.replace('~','');if(s[0]=='+')return+s.slice(1);
const p=s.split(':');return p[0]*3600+p[1]*60+ +p[2]}
function wfNow(){return tl+performance.now()/1e3-ta}
function wfRow(l,t){for(let r=0;r<3;r++)
if(!bars[l].some(b=>b.row==r&&(b.e??1e9)>t-.06))return r;return 3}
function wfLine(raw){const m=/^(\S+) ([A-Z]) (\S+) +(?:([>~<x=]) #(\d+) (?:\(([^)]*)\) )?)?(.*?)(?: \(in #(\d+)\))?$/
.exec(raw.replace(/\x1b\[\d+m/g,''));if(!m)return;const lane=WC.findIndex(c=>c.split(' ').includes(m[3]));if(lane<0)return;
const at=wfAt(m[1]),u=m[1][0]=='+';if(tl&&u!=tu){const d=at-wfNow();
for(const L of bars)for(const b of L){b.s+=d;if(b.e!=null)b.e+=d}
for(const r of zr)for(const o of r){if(o.s)o.s+=d;if(o.wu)o.wu+=d}tl=0}tu=u;
if(at>=tl){tl=at;ta=performance.now()/1e3}
const[,,,c,k,id,took,msg,p]=m,i=CK.indexOf(c),z=zr[CZ[i]],T=()=>bars[lane].push({s:at,e:at,tick:1,i});dirty=1;
if(!k){T();z.push({st:'ev',c,label:msg,w:'',l:i})}
else if(k=='>'){const b={s:at,e:null,row:wfRow(lane,at),i};bars[lane].push(b);
z.push(ops[id]={st:'live',c,label:msg,w:'…',s:at,b,id:+id,p:+p||0,l:i})}
else{const o=ops[id];if(!o){if(msg[0]=='a')T();return}
if(k=='=')return zWaitOf(o,msg,at);
o.wt='';o.w=msg.startsWith(o.label)?msg.slice(o.label.length).trim():msg;if(k=='~')return;
o.st=k=='x'?'fail':'done';o.took=took;o.b.e=at;delete ops[id]}
for(const r of zr)while(r.length>WN){const i=r.findIndex(o=>o.st!='live');
if(i<0)break;r.splice(i,1)}}
function wfVar(n){return getComputedStyle(document.body).getPropertyValue('--'+n).trim()}
function wfBars(){const cv=$('wc'),g=cv.getContext('2d'),w=cv.width,now=wfNow(),from=now-4,
x0=60,x1=w-70,px=t=>x0+(t-from)/4*(x1-x0);g.clearRect(0,0,w,cv.height);g.font='11px monospace';
let any=0;WL.forEach((n,i)=>{const y=6+i*22;
g.fillStyle=wfVar(WC[i].includes(' ')?'text-soft':'lane-'+CK.indexOf(n));
g.fillText(n.toUpperCase(),0,y+12);g.fillStyle=wfVar('track');g.fillRect(x0,y,x1-x0,16);
let more=0,live=0;bars[i]=bars[i].filter(b=>b.e==null||b.e>=from-1);
for(const b of bars[i]){const e=b.e==null?now:b.e,ink=wfVar('lane-'+b.i);if(e<from)continue;any=1;
if(b.tick){g.fillStyle=ink;g.fillRect(px(b.s)-1,y,2,16);continue}
if(b.e==null)live++;if(b.row>2){more++;continue}
const l=Math.max(px(Math.max(b.s,from)),x0),r=Math.max(px(e),l+6);
g.globalAlpha=b.e==null?1:.3;g.fillStyle=ink;g.fillRect(l,y+1+b.row*5,r-l,4);g.globalAlpha=1;
if(b.e==null){g.fillStyle=wfVar('text');g.fillRect(r-3,y+1+b.row*5,2,4)}}
g.fillStyle=wfVar('text-soft');if(more)g.fillText('+'+more,x1-28,y+12);
if(live)g.fillText(live+' live',x1+8,y+12)});return any}
function wfTick(){const moving=wfBars();if(dirty||Object.keys(ops).length){wfZones();dirty=0}
setTimeout(wfTick,moving?100:500)}
for(const n of['debug','info','notice','warning','err'])
feed.addEventListener(n,e=>wfLine(e.data));
wfTick();
