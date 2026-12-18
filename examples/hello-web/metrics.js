// The dashboard's server panel (decision 0116 amendment A1): /metrics every 5 s, one table
// row per object of the document (http, routes, tls, ip, tcp, dhcp, mdns: whichever the
// host has), the panel marked stale when the route fails. Uses the page's $, get and row.
async function metrics(){try{const m=await get('/metrics'),u=Math.floor(m.uptime_s);
$('u').textContent=`up ${Math.floor(u/86400)}d ${Math.floor(u%86400/3600)}h `+
`${Math.floor(u%3600/60)}m ${u%60}s`;
$('m').innerHTML=Object.keys(m).filter(k=>typeof m[k]=='object').map(k=>
row([k].concat(Object.entries(m[k]).map(([n,v])=>`${n.replace(/_/g,' ')} ${v}`)),'td')).join('');
$('srv').className=''}catch(e){$('srv').className='stale'}}
metrics();setInterval(metrics,5000);
