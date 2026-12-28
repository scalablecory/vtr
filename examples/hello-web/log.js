// The dashboard's live log (decision 0116 amendments A2 and A4): an EventSource on /log, one
// line per event (named for its level, an error line "err"; "dropped" says how many lines
// this page missed), the last 200 lines kept, the panel marked stale while the stream is
// down (the browser reconnects). A line is coloured by its parts, as the console colours
// them (vtr/log/console.hpp), from /theme.css's properties: the time faint, the level's
// letter and a warning's or error's message in the level's colour, the category in its
// lane's (waterfall.js's order), an operation's mark in its end's (a cancelled end, a "<"
// as a done one is, told by the console's yellow for it, SGR 93). The stream is asked for
// with the page's tag (dashboard.html's `you`), as its other requests are, so the display
// and the zones know this page's lines; untag takes the tag out of what is shown, anybody's
// (zones.js's rows too), so a path reads as it was asked for. A text log, it leaves out the
// asides the console leaves out and /log sends for waterfall.js and the zones: a request's
// "acked at" (event_log.hpp's request_acked), the boot's steps, cat::boot (host_log.hpp),
// and the waits, "=" (decision 0244 amendment A4, vtr/log/console.hpp): mirrored there,
// change both. Uses the page's $ and you.
const logLane=['http','tls','dns','dhcp','mdns','net','ntp'],
logLevel={D:'text-faint',I:'text',N:'info-text',W:'warning-text',E:'danger-text'},
logMark={'>':'text','~':'text-soft','<':'success-text',x:'danger-text'},
untag=s=>s.replace(/([?&])(you=[^ &]*&?)+/g,(x,p)=>x.endsWith('&')?p:'');
function logLine(t){const d=document.createElement('div'),r=untag(t.replace(/\x1b\[\d+m/g,'')),
m=/^(\S+) ([A-Z]) (\S+)( +)(?:([>~<x=])( #\d+ (?:\([^)]*\) )?))?(.*)$/.exec(r);
if(m&&(m[3]=='boot'||m[5]=='='||m[3]=='http'&&m[5]=='~'&&m[7].startsWith('acked at ')))return;
const put=(s,v)=>{if(!s)return;const e=document.createElement('span');
if(v)e.style.color='var(--'+v+')';e.textContent=s;d.append(e)};
if(!m)put(r);else{const[,at,lv,c,gap,k,op,msg]=m,i=logLane.indexOf(c),
loud=lv=='W'||lv=='E';put(at,'text-faint');put(' ');put(lv,logLevel[lv]);put(' ');
put(c,i<0?'text-soft':'lane-'+i);put(gap);
put(k,t.includes('\x1b[93m<')?'warning-text':logMark[k]);put(op);put(msg,loud&&logLevel[lv])}
const l=$('l');l.append(d);while(l.childNodes.length>200)l.firstChild.remove();
l.scrollTop=l.scrollHeight}
const feed=new EventSource('/log?you='+you);
for(const n of['debug','info','notice','warning','err'])
feed.addEventListener(n,e=>logLine(e.data));
feed.addEventListener('dropped',e=>logLine(`… ${e.data} lines dropped`));
feed.onerror=()=>$('log').className='stale';feed.onopen=()=>$('log').className='';
