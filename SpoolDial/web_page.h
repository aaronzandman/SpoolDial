// The settings web page served by the Dial (PAGE). Included once, by web.cpp.
#pragma once
static const char PAGE[] PROGMEM = R"HTML(<!doctype html><html><head><meta charset=utf-8>
<meta name=viewport content="width=device-width,initial-scale=1"><title>SpoolDial</title><style>
body{font-family:system-ui,sans-serif;max-width:560px;margin:0 auto;padding:12px;color:#222}
h1{font-size:22px;margin:6px 0 10px}details{border:1px solid #ddd;border-radius:10px;margin:8px 0;padding:6px 12px}
summary{font-weight:600;cursor:pointer;padding:6px 0}label{display:block;margin:10px 0 3px;font-size:14px}
input[type=text],input[type=password],input[type=number],select,textarea{width:100%;padding:7px;font-size:15px;box-sizing:border-box}
input[type=range]{width:100%}button{padding:8px 14px;margin:8px 6px 0 0;font-size:15px;border-radius:8px;border:1px solid #888;background:#f4f4f4}
.row{display:flex;gap:8px;align-items:center}.row>*{flex:1}.note{font-size:13px;color:#555}.ok{color:#080}.bad{color:#b00}
.sw{display:inline-block;width:14px;height:14px;border-radius:7px;border:1px solid #999;vertical-align:middle;margin-right:4px}
#live{font-size:15px;line-height:1.6}.chk label{display:inline-block;margin:3px 10px 3px 0}</style></head><body>
<h1 id=title>SpoolDial</h1><div id=msg class=note></div>
<details open><summary>Live control</summary><div id=live>loading...</div>
<div class=row><div><label>Type</label><select id=lmat></select></div><div><label>Brand</label><select id=lbrand></select></div></div>
<div class=row><div><label>Colour</label><select id=lcol></select></div><div><label>Spool #</label><input type=number id=lspool></div></div>
<button onclick=setSel()>Apply</button><button onclick="act('read')">Read tag</button><button onclick="act('write')">Write tag</button>
<div id=smbtn><button onclick="act('reweigh')">Re-weigh to Spoolman</button><button onclick="if(confirm('Create a new spool in Spoolman from the current type, brand and colour?'))act('newspool')">New spool</button>
<button onclick="if(confirm('Archive this spool?'))act('archive')">Archive</button>
<div class=row><select id=lloc></select><button onclick="act('loc&v='+encodeURIComponent(lloc.value))">Set location</button></div></div></details>
<details><summary>Wi-Fi</summary><p id=wnote class=note></p><label>Network</label><select id=wssid></select>
<button onclick=scan()>Scan</button><span id=sc class=note></span><label>or type a network name</label><input type=text id=wssid2>
<label>Password (empty = keep current)</label><input type=password id=wpass><button onclick=wifiSave()>Switch network</button>
<p class=note>SpoolDial tries the new network for 20 s. If it connects, the old one is forgotten; if not, it goes back.
The page then moves to the new address (on the Dial's screen, or http://NAME.local).</p></details>
<div id=sections></div>
<details><summary>Lists</summary><p class=note>Use the arrows to change the order (it is the order on the Dial). Save when done.</p>
<b>Materials</b> <span class=note>name, min / max print temperature</span><div id=emats></div>
<button onclick="addRow('mats')">+ Material</button><button onclick="resetList('mats')">Default list</button>
<p><b>Brands</b> <span class=note>name, empty spool weight (g)</span></p><div id=ebrands></div>
<button onclick="addRow('brands')">+ Brand</button><button onclick="resetList('brands')">Default list</button>
<p><b>Colours</b> <span class=note>untick to hide</span></p><div id=ecols></div>
<div class=row><input type=color id=ncol value="#ff8800" style="flex:0 0 50px"><input type=text id=ncoln placeholder="name"><button onclick=addCol()>+ Colour</button></div>
<button onclick="resetList('cols')">Default order</button>
<p><b>Spool locations</b></p><div id=elocs></div><button onclick="addRow('locs')">+ Location</button>
<p><button onclick=saveLists()>Save lists</button></p></details>
<details><summary>Scale calibration</summary><p class=note>1. Empty the cradle and press Zero. 2. Put a known weight on it, enter it, press Calibrate.</p>
<div class=row><button onclick="act('zero')">Zero</button><input type=number id=known placeholder="known weight, g"><button onclick="act('cal&g='+known.value)">Calibrate</button></div></details>
<details id=logd ontoggle="if(this.open)logPoll()"><summary>Live log</summary><p class=note>What SpoolDial is doing, newest at the bottom. Updates every 2 seconds while open.</p>
<pre id=logp style="max-height:320px;overflow:auto;font-size:12px;background:#111;color:#ddd;padding:8px;border-radius:6px;white-space:pre-wrap"></pre>
<button onclick="location='/api/log?dl=1'">Download log</button> <button onclick="$('logp').textContent='';logSeq=0;logPoll()">Reload</button></details>
<details><summary>Updates &amp; maintenance</summary><p id=fw class=note></p>
<button onclick="act('update')">Check for update now</button>
<label>Install a firmware file (SpoolDial.bin)</label><input type=file id=fwf accept=.bin><button onclick=upFw()>Install</button><span id=fwp class=note></span>
<label>Settings backup (passwords are not included)</label><button onclick="location='/backup'">Download backup</button>
<input type=file id=rsf accept=.json><button onclick=restore()>Restore from file</button>
<p><button onclick="if(confirm('Restart SpoolDial?'))act('restart')">Restart</button>
<button onclick="if(confirm('Erase ALL settings, including Wi-Fi?'))act('factory')">Factory reset</button></p></details>
<script>
const $=id=>document.getElementById(id);let C={},S={};let logSeq=0,logT=0;
async function logPoll(){clearTimeout(logT);if(!$('logd').open)return;try{const r=await fetch('/api/log?since='+logSeq);const t=await r.text();
const q=+r.headers.get('X-Log-Seq');if(q<logSeq)$('logp').textContent='';logSeq=q||logSeq;if(t){const p=$('logp'),b=p.scrollTop+p.clientHeight>=p.scrollHeight-8;p.textContent+=t;if(b)p.scrollTop=p.scrollHeight}}catch(e){}
logT=setTimeout(logPoll,2000)}
const SEC=[["Screen",[["screen.bright","Brightness","range",5,255],["screen.dimAfter","Dim after (seconds, 0 = never)","num"],
["screen.dimLevel","Dimmed brightness","range",0,255],["screen.offAfter","Screen off after (seconds, 0 = never)","num"],["screen.rot180","Rotate the screen 180°","bool"]]],
["Sound",[["sound.on","Sound","bool"],["sound.vol","Volume","range",0,255],["sound.dial","Dial clicks","bool"],["sound.touch","Touch sounds","bool"],["sound.tag","Tag sounds","bool"]]],
["Device",[["name","Device name (also sets NAME.local and the phone-setup network)","text"]]],
["Defaults",[["defaults.useAtStart","Start with these (otherwise the last used)","bool"],["defaults.mat","Default type","list","mats"],
["defaults.brand","Default brand","list","brands"],["defaults.color","Default colour","list","colors"],["defaults.readReplaces","Reading a tag replaces the selection (off = only shows it)","bool"]]],
["Tags",[["tags.autoRead","Read tags automatically when placed","bool"],["tags.autoWeigh","Auto-weigh: once a read tag's weight is steady, update the tag and Spoolman","bool"],["tags.weight","Write remaining weight","bool"],["tags.spool","Write Spoolman spool #","bool"],
["tags.temps","Write print temperatures","bool"],["tags.protect","Protect written tags (press WRITE twice to overwrite)","bool"],["tags.batch","Batch mode","bool"]]],
["Scale",[["scale.unit","Units","sel",["grams","kg","% left"]],["scale.fullNet","Full spool net weight, g (for %)","num"],["scale.autoZero","Auto-zero: quietly correct small drift when the cradle is empty","bool"]]],
["Spoolman",[["spoolman.on","Spoolman on","bool"],["spoolman.url","Address, e.g. http://192.168.0.50:7912","text"],["spoolman.autoSend","Send the weight on every tag write","bool"],
["spoolman.location","Location for new spools","text"],["spoolman.archivedNew","Create new spools as archived","bool"],["spoolman.tagField","Store each tag's ID on its spool","bool"],["spoolman.labelFlag","Flag new spools as needing a printed label","bool"],
["spoolman.mismatch","Flag weight differences above (g)","num"],["spoolman.archiveBelow","Archive automatically below (g, 0 = off)","num"],
["spoolman.lists","Use Spoolman's brands and materials","bool"],["spoolman.tares","Use Spoolman's empty-spool weights","bool"]]],
["Security",[["webPass","Password for this page (user: admin; empty = none)","pass"],["apPass","Phone-setup Wi-Fi password (8+ characters)","pass"]]],
["Updates",[["autoUpdate","Update automatically (checks daily)","bool"],["beta","Beta updates (test versions; turning this on or off installs that channel's newest now)","bool"]]]];
const g=(o,k)=>k.split('.').reduce((a,b)=>a&&a[b],o);
function s(o,k,v){const p=k.split('.');let a=o;for(let i=0;i<p.length-1;i++)a=a[p[i]]=a[p[i]]||{};a[p[p.length-1]]=v}
function msg(t,ok){$('msg').innerHTML='<span class='+(ok?'ok':'bad')+'>'+t+'</span>';setTimeout(()=>$('msg').innerHTML='',6000)}
async function j(u,o){const r=await fetch(u,o);const t=await r.text();try{return JSON.parse(t)}catch(e){return{msg:t}}}
function listOpts(k){if(k=='mats')return C.materials.map(m=>[m.name,m.name]);if(k=='brands')return C.brands.map(b=>[b.name,b.name]);
let L=C.builtinColors.filter(c=>!C.hiddenColors.includes(c.hex)).concat(C.customColors);const o=C.colorOrder;
if(o.length)L.sort((a,b)=>(o.indexOf(a.hex)+1||999)-(o.indexOf(b.hex)+1||999));return L.map(c=>[c.hex,c.name])}
function build(){let h='';SEC.forEach((x,si)=>{h+='<details><summary>'+x[0]+'</summary>';x[1].forEach(f=>{const id='f_'+f[0];const v=g(C,f[0]);
if(f[2]=='bool')h+='<label><input type=checkbox id="'+id+'" '+(v?'checked':'')+'> '+f[1]+'</label>';
else if(f[2]=='range')h+='<label>'+f[1]+' <span id="'+id+'_v">'+v+'</span></label><input type=range min='+f[3]+' max='+f[4]+' id="'+id+'" value="'+v+'" oninput="'+id.replace(/\./g,'\\.')+'_v.textContent=this.value">';
else if(f[2]=='list'){const o=listOpts(f[3]);h+='<label>'+f[1]+'</label><select id="'+id+'">'+o.map(x=>'<option value="'+esc(x[0])+'"'+(String(x[0]).toUpperCase()==String(v).toUpperCase()?' selected':'')+'>'+x[1]+'</option>').join('')+'</select>'}
else if(f[2]=='sel')h+='<label>'+f[1]+'</label><select id="'+id+'">'+f[3].map((o,i)=>'<option value='+i+(v==i?' selected':'')+'>'+o+'</option>').join('')+'</select>';
else h+='<label>'+f[1]+'</label><input type='+(f[2]=='num'?'number':f[2]=='pass'?'password':'text')+' id="'+id+'" value="'+(f[2]=='pass'?'':(v??''))+'"'+(f[2]=='pass'?' placeholder="(unchanged)"':'')+'>'});
h+='<button onclick="saveSec('+si+')">Save</button></details>'});$('sections').innerHTML=h}
async function saveSec(si){const b=document.getElementById('f_beta');if(b&&SEC[si][1].some(f=>f[0]=='beta')&&b.checked&&!C.beta&&!confirm('Turn on beta updates?\n\nBetas are test versions and may have bugs. SpoolDial will download and install the newest beta now, then keep updating to new betas.\n\nYou can turn beta off at any time; it then goes back to the newest release.')){b.checked=false;return}if(b&&SEC[si][1].some(f=>f[0]=='beta')&&!b.checked&&C.beta&&!confirm('Turn off beta updates?\n\nSpoolDial will download and install the newest release now. Until 2.0 is ready that is a \'Please stand by\' screen; turn beta back on there (hold the dial > Settings) to return.')){b.checked=true;return}const o={};SEC[si][1].forEach(f=>{const e=document.getElementById('f_'+f[0]);let v=f[2]=='bool'?e.checked:e.value;
if(f[2]=='num'||f[2]=='range'||f[2]=='sel')v=Number(v);if(f[2]=='pass'&&!v)return;s(o,f[0],v)});
const r=await j('/api/cfg',{method:'POST',body:JSON.stringify(o)});msg(r.msg||'Saved',!r.err);load()}
let E={};
const esc=v=>String(v??'').replace(/"/g,'&quot;');
const FIELDS={mats:[['name','text',''],['tmin','number','60px'],['tmax','number','60px']],brands:[['name','text',''],['spool_g','number','70px']],locs:[['v','text','']]};
function draw(k){const L=E[k],d=$(k=='cols'?'ecols':'e'+k);d.innerHTML=L.map((r,i)=>'<div class=row style="margin:3px 0">'+
(k=='cols'?'<input type=checkbox style="flex:0 0 20px" '+(r.hidden?'':'checked')+' onchange="E.cols['+i+'].hidden=!this.checked"><span class=sw style="flex:0 0 14px;background:#'+r.hex+'"></span>'+
(r.custom?'<input type=text value="'+esc(r.name)+'" oninput="E.cols['+i+'].name=this.value">':'<span>'+r.name+'</span>'):
FIELDS[k].map(f=>'<input type='+f[1]+' value="'+esc(r[f[0]])+'" style="'+(f[2]?'flex:0 0 '+f[2]:'')+'" oninput="E.'+k+'['+i+'].'+f[0]+'=this.value">').join(''))+
'<button style="flex:0 0 34px;margin:0;padding:6px" onclick="mv(\''+k+'\','+i+',-1)">&#9650;</button><button style="flex:0 0 34px;margin:0;padding:6px" onclick="mv(\''+k+'\','+i+',1)">&#9660;</button>'+
((k!='cols'||r.custom)?'<button style="flex:0 0 34px;margin:0;padding:6px" onclick="E.'+k+'.splice('+i+',1);draw(\''+k+'\')">&#10005;</button>':'<span style="flex:0 0 34px"></span>')+'</div>').join('')}
function mv(k,i,d){const L=E[k],j=i+d;if(j<0||j>=L.length)return;[L[i],L[j]]=[L[j],L[i]];draw(k)}
function addRow(k){E[k].push(k=='mats'?{name:'',tmin:0,tmax:0}:k=='brands'?{name:'',spool_g:0}:{v:''});draw(k)}
function addCol(){const h=$('ncol').value.replace('#','').toUpperCase();E.cols.push({hex:h,name:$('ncoln').value||'#'+h,custom:1,hidden:0});draw('cols')}
function colsDefault(){return C.builtinColors.map(c=>({hex:c.hex,name:c.name,custom:0,hidden:C.hiddenColors.includes(c.hex)?1:0})).concat(C.customColors.map(c=>({hex:c.hex,name:c.name,custom:1,hidden:0})))}
function resetList(k){if(k=='mats')E.mats=C.defaultMaterials.map(x=>({...x}));if(k=='brands')E.brands=C.defaultBrands.map(x=>({...x}));
if(k=='cols'){const cur={};E.cols.forEach(c=>cur[c.hex]=c);E.cols=colsDefault().map(c=>cur[c.hex]||c).concat(E.cols.filter(c=>c.custom&&!C.customColors.some(x=>x.hex==c.hex)))}draw(k)}
function fillLists(){E.mats=C.materials.map(x=>({...x}));E.brands=C.brands.map(x=>({...x}));E.locs=C.locations.map(v=>({v}));
let cols=colsDefault();if(C.colorOrder.length){const o=[];C.colorOrder.forEach(h=>{const c=cols.find(x=>x.hex==h);if(c)o.push(c)});cols.forEach(c=>{if(!o.includes(c))o.push(c)});cols=o}
E.cols=cols;['mats','brands','locs','cols'].forEach(draw)}
async function saveLists(){const o={materials:E.mats.filter(m=>m.name.trim()).map(m=>({name:m.name.trim(),tmin:+m.tmin||0,tmax:+m.tmax||0})),
brands:E.brands.filter(b=>b.name.trim()).map(b=>({name:b.name.trim(),spool_g:+b.spool_g||0})),locations:E.locs.map(l=>l.v.trim()).filter(x=>x),
customColors:E.cols.filter(c=>c.custom).map(c=>({hex:c.hex,name:c.name})),hiddenColors:E.cols.filter(c=>c.hidden&&!c.custom).map(c=>c.hex),colorOrder:E.cols.map(c=>c.hex)};
const r=await j('/api/cfg',{method:'POST',body:JSON.stringify(o)});msg(r.msg||'Lists saved',!r.err);load()}
async function load(){C=await j('/api/cfg');$('title').textContent=C.name;document.title=C.name;build();fillLists();
$('fw').textContent='Firmware v'+C.fw+(parseInt(C.fw)<2||C.fw.includes('-')?' beta':'')+(C.beta?' (beta updates on)':'')+(C.updErr?' - last update error: '+C.updErr:'');const w=C.wifi;$('wnote').innerHTML=(w.note?w.note+'<br>':'')+'Connected to '+w.ssid+(w.ip?', '+w.ip:'');
$('wssid').innerHTML='<option value="'+w.ssid+'">'+w.ssid+' (current)</option>';
$('lloc').innerHTML=C.locations.map(l=>'<option>'+l+'</option>').join('');state()}
async function state(){S=await j('/api/state');const sel=(id,arr,cur)=>{const e=$(id);if(document.activeElement==e)return;e.innerHTML=arr.map(x=>'<option'+(x==cur?' selected':'')+'>'+x+'</option>').join('')};
sel('lmat',S.mats,S.mat);sel('lbrand',S.brands,S.brand);const lc=$('lcol');if(document.activeElement!=lc)lc.innerHTML=S.colors.map(c=>'<option value="'+c.hex+'"'+(c.hex==S.color?' selected':'')+'>'+c.name+'</option>').join('')+(S.colors.some(c=>c.hex==S.color)?'':'<option selected value="'+S.color+'">#'+S.color+'</option>');
if(document.activeElement!=$('lspool'))$('lspool').value=S.spool>=0?S.spool:'';$('smbtn').style.display=S.smOn?'':'none';
$('live').innerHTML='<span class=sw style="background:#'+S.color+'"></span><b>'+S.mat+'</b> · '+S.brand+' · '+S.colorName+(S.spool>=0?' · spool #'+S.spool:'')+
'<br>Tag: '+(S.tag?'<span class=ok>on reader ('+S.tag+')</span>':'none')+(S.scale?' &nbsp; Scale: <b>'+S.weight+'</b>':'')+
(S.smOn?' &nbsp; Spoolman: '+(S.smOk?'<span class=ok>OK</span>':'<span class=bad>offline</span>')+(S.queued?' ('+S.queued+' queued)':''):'')+(S.status?'<br><i>'+S.status+'</i>':'')}
async function setSel(){const r=await j('/api/do?a=sel&mat='+encodeURIComponent(lmat.value)+'&brand='+encodeURIComponent(lbrand.value)+'&color='+lcol.value+'&spool='+(lspool.value||-1),{method:'POST'});msg(r.msg,!r.err);state()}
async function act(a){const r=await j('/api/do?a='+a,{method:'POST'});msg(r.msg,!r.err);setTimeout(state,800)}
function scan(){$('sc').textContent=' scanning...';fetch('/scan').then(r=>r.json()).then(x=>{if(x.scanning){setTimeout(scan,1200);return}
const e=$('wssid');x.nets.forEach(n=>{const o=document.createElement('option');o.value=n.ssid;o.textContent=n.ssid+' ('+n.rssi+' dBm)';e.appendChild(o)});$('sc').textContent=' '+x.nets.length+' found'})}
async function wifiSave(){const ss=$('wssid2').value.trim()||$('wssid').value;const r=await j('/api/wifi',{method:'POST',body:JSON.stringify({ssid:ss,pass:$('wpass').value})});msg(r.msg,!r.err)}
async function upFw(){const f=$('fwf').files[0];if(!f)return;const d=new FormData();d.append('f',f);$('fwp').textContent=' uploading...';
const r=await j('/fw',{method:'POST',body:d});$('fwp').textContent=' '+(r.msg||'')}
async function restore(){const f=$('rsf').files[0];if(!f)return;const t=await f.text();const r=await j('/restore',{method:'POST',body:t});msg(r.msg,!r.err);load()}
load();setInterval(state,2000);
</script></body></html>)HTML";
