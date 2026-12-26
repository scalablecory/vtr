// The display's view (canvas::zoned_sink, decision 0244) of /log's lines: a lane per
// category, a bar per operation over 4 s (live: a bright head, on a free sub-row; ended:
// faint; a tick when acked), 3 sub-rows, "+N"; the Web, Network and Time zones, a row each.
// Bars keep their place when the times go from uptime to UTC. Uses log.js's feed and $.
const WL=['http','tls','dns','dhcp','mdns','net','ntp'],WZ=[0,0,1,1,1,1,2];
const ops={},bars=WL.map(()=>[]),zr=[[],[],[]];let tl=0,ta=0,dirty=1,tu;
function wfAt(s){s=s.replace('~','');if(s[0]=='+')return+s.slice(1);
const p=s.split(':');return p[0]*3600+p[1]*60+ +p[2]}
function wfNow(){return tl+performance.now()/1e3-ta}
function wfRow(l,t){for(let r=0;r<3;r++)
if(!bars[l].some(b=>b.row==r&&(b.e??1e9)>t-.06))return r;return 3}
function wfLine(raw){const m=/^(\S+) ([A-Z]) (\S+) +(?:([>~<x]) #(\d+) (?:\(([^)]*)\) )?)?(.*?)(?: \(in #\d+\))?$/
.exec(raw.replace(/\x1b\[\d+m/g,''));if(!m)return;const lane=WL.indexOf(m[3]);if(lane<0)return;
const at=wfAt(m[1]),u=m[1][0]=='+';if(tl&&u!=tu){const d=at-wfNow();
for(const L of bars)for(const b of L){b.s+=d;if(b.e!=null)b.e+=d}
for(const r of zr)for(const o of r)if(o.s)o.s+=d;tl=0}tu=u;
if(at>=tl){tl=at;ta=performance.now()/1e3}
const[,,,c,k,id,took,msg]=m,z=zr[WZ[lane]],T=()=>bars[lane].push({s:at,e:at,tick:1});dirty=1;
if(!k){T();z.push({st:'ev',c,label:msg,w:''})}
else if(k=='>'){const b={s:at,e:null,row:wfRow(lane,at)};bars[lane].push(b);
z.push(ops[id]={st:'live',c,label:msg,w:'…',s:at,b})}
else{const o=ops[id];if(!o){if(msg[0]=='a')T();return}
o.w=msg.startsWith(o.label)?msg.slice(o.label.length).trim():msg;if(k=='~')return;
o.st=k=='x'?'fail':'done';o.took=took;o.b.e=at;delete ops[id]}
for(const r of zr)while(r.length>9){const i=r.findIndex(o=>o.st!='live');
if(i<0)break;r.splice(i,1)}}
function wfVar(n){return getComputedStyle(document.body).getPropertyValue('--'+n).trim()}
function wfBars(){const cv=$('wc'),g=cv.getContext('2d'),w=cv.width,now=wfNow(),from=now-4,
x0=60,x1=w-70,px=t=>x0+(t-from)/4*(x1-x0);g.clearRect(0,0,w,cv.height);g.font='11px monospace';
let any=0;WL.forEach((n,i)=>{const y=6+i*22,ink=wfVar('lane-'+i);g.fillStyle=ink;
g.fillText(n.toUpperCase(),0,y+12);g.fillStyle=wfVar('track');g.fillRect(x0,y,x1-x0,16);
let more=0,live=0;bars[i]=bars[i].filter(b=>b.e==null||b.e>=from-1);
for(const b of bars[i]){const e=b.e==null?now:b.e;if(e<from)continue;any=1;
if(b.tick){g.fillStyle=ink;g.fillRect(px(b.s)-1,y,2,16);continue}
if(b.e==null)live++;if(b.row>2){more++;continue}
const l=Math.max(px(Math.max(b.s,from)),x0),r=Math.max(px(e),l+6);
g.globalAlpha=b.e==null?1:.3;g.fillStyle=ink;g.fillRect(l,y+1+b.row*5,r-l,4);g.globalAlpha=1;
if(b.e==null){g.fillStyle=wfVar('text');g.fillRect(r-3,y+1+b.row*5,2,4)}}
g.fillStyle=wfVar('text-soft');if(more)g.fillText('+'+more,x1-28,y+12);
if(live)g.fillText(live+' live',x1+8,y+12)});return any}
function wfZones(){const now=wfNow();
['Web','Network','Time'].forEach((n,z)=>{const r=zr[z],live=r.filter(o=>o.st=='live').length;
$('z'+z).textContent=n+'  '+(live?live+' in progress':'idle')+'\n'+r.map(o=>
({live:'◌',done:'✓',fail:'✗',ev:'•'}[o.st])+' '+o.c.toUpperCase().padEnd(5)+o.label.slice(0,44)
.padEnd(45)+o.w.slice(0,26).padEnd(27)+(o.st=='live'?(now-o.s).toFixed(1)+' s':o.took||''))
.join('\n')})}
function wfTick(){const moving=wfBars();if(dirty||Object.keys(ops).length){wfZones();dirty=0}
setTimeout(wfTick,moving?100:500)}
for(const n of['debug','info','notice','warning','err'])
feed.addEventListener(n,e=>wfLine(e.data));
wfTick();
