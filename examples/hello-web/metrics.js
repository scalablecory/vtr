// The dashboard's server panel (decision 0116 amendments A1 and A3): /metrics every 5 s, one
// table row per object of the document (http, routes, requests, tls, h3, ip, tcp, dhcp,
// mdns, memory: whichever the host has), its name in one cell and its counters in the next,
// joined by " · " so that they wrap within the page's width (a nested object, as requests'
// per version, http3's beside http2's, flattened in place); memory's pools a row each
// (buffers leased of held, each buffer's size, the bytes held, refusals when any). The
// panel is marked stale when the route fails. Uses the page's $, get and row.
const flat=v=>typeof v=='object'?Object.entries(v).map(([n,c])=>`${n} ${c}`).join(' '):v,
cells=o=>Object.entries(o).map(([n,v])=>`${n.replace(/_/g,' ')} ${flat(v)}`).join(' · ');
async function metrics(){try{const m=await get('/metrics'),u=Math.floor(m.uptime_s),r=[];
$('u').textContent=`up ${Math.floor(u/86400)}d ${Math.floor(u%86400/3600)}h `+
`${Math.floor(u%3600/60)}m ${u%60}s`;
for(const k in m){const v=m[k];if(typeof v!='object')continue;
if(k!='memory'){r.push([k,cells(v)]);continue}const{pools,...rest}=v;r.push([k,cells(rest)]);
for(const p of pools)r.push([`pool ${p.name}`,`leased ${p.leased} of ${p.buffers} · `+
`${p.buffer_bytes} B each · ${Math.round(p.bytes/1024)} KiB`+
(p.failures?` · refused ${p.failures}`:'')])}
$('m').innerHTML=r.map(x=>row(x,'td')).join('');
$('srv').className=''}catch(e){$('srv').className='stale'}}
metrics();setInterval(metrics,5000);
