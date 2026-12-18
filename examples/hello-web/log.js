// The dashboard's live log (decision 0116 amendment A2): an EventSource on /log, one line
// per event (named for its level; "dropped" says how many lines this page missed), the
// console's ANSI SGR colours as spans, the last 200 lines kept, the panel marked stale
// while the stream is down (the browser reconnects). An error line is an event named
// "error", which also runs onerror: only a stream that is not open marks the panel. Uses
// the page's $.
const sgr={30:'#000',31:'#c00',32:'#080',33:'#a60',34:'#00c',35:'#a0a',36:'#088',
37:'#444',90:'#888',91:'#e33',92:'#2a2',93:'#c80',94:'#44e',95:'#c4c',96:'#0aa',97:'#222'};
function logLine(t){const d=document.createElement('div');let c=null;
for(const p of t.split('\x1b[')){const m=/^(\d+)m/.exec(p);let s=p;
if(m){c=sgr[m[1]]||null;s=p.slice(m[0].length)}if(!s)continue;
const e=document.createElement('span');if(c)e.style.color=c;e.textContent=s;d.append(e)}
const l=$('l');l.append(d);while(l.childNodes.length>200)l.firstChild.remove();
l.scrollTop=l.scrollHeight}
const feed=new EventSource('/log');
for(const n of['debug','info','notice','warning','error'])
feed.addEventListener(n,e=>{if(typeof e.data=='string')logLine(e.data)});
feed.addEventListener('dropped',e=>logLine(`… ${e.data} lines dropped`));
feed.onerror=()=>{if(feed.readyState!=1)$('log').className='stale'};feed.onopen=()=>$('log').className='';
