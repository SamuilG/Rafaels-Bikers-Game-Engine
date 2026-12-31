'use strict';

// Generate a portable, offline Sponza report next to captures.csv and passes.csv.
// Same RGB/RGBA PNG format and ROI conventions as the Path Tracing benchmark.

const fs = require('node:fs');
const path = require('node:path');
const zlib = require('node:zlib');
const { MAX_LENGTH } = require('node:buffer').constants;

const signature = Buffer.from('89504e470d0a1a0a', 'hex');

function paeth(a, b, c) {
  const p = a + b - c;
  const da = Math.abs(p - a), db = Math.abs(p - b), dc = Math.abs(p - c);
  return da <= db && da <= dc ? a : db <= dc ? b : c;
}

function decodePng(data) {
  if (!data.subarray(0, 8).equals(signature)) throw Error('Invalid PNG signature');
  let width, height, channels, ended = false;
  const parts = [];
  for (let pos = 8; pos < data.length;) {
    if (pos + 12 > data.length) throw Error('Truncated PNG chunk');
    const size = data.readUInt32BE(pos);
    const type = data.toString('latin1', pos + 4, pos + 8);
    const end = pos + 8 + size;
    if (end + 4 > data.length) throw Error(`Truncated ${type}`);
    if (zlib.crc32 && zlib.crc32(data.subarray(pos + 4, end)) !== data.readUInt32BE(end)) {
      throw Error(`Invalid ${type} CRC`);
    }
    const chunk = data.subarray(pos + 8, end);
    if (pos === 8 && type !== 'IHDR') throw Error('Missing IHDR');
    if (type === 'IHDR') {
      if (pos !== 8 || size !== 13) throw Error('Invalid IHDR');
      width = chunk.readUInt32BE(0);
      height = chunk.readUInt32BE(4);
      channels = chunk[9] === 2 ? 3 : chunk[9] === 6 ? 4 : 0;
      if (!width || !height || !channels || chunk[8] !== 8 || chunk[10] || chunk[11] || chunk[12]) {
        throw Error('Expected non-interlaced 8-bit RGB/RGBA PNG');
      }
    } else if (type === 'IDAT') {
      parts.push(chunk);
    } else if (type === 'IEND') {
      ended = size === 0;
      break;
    }
    pos = end + 4;
  }
  if (!ended || !parts.length) throw Error('Incomplete PNG');
  const stride = width * channels + 1; // Keep each filter byte in place.
  const length = stride * height;
  if (length > MAX_LENGTH) throw Error('PNG too large');
  const raw = zlib.inflateSync(Buffer.concat(parts), { maxOutputLength: length });
  if (raw.length !== length) throw Error('Incorrect PNG scanline length');
  for (let row = 0; row < length; row += stride) {
    const filter = raw[row];
    if (filter > 4) throw Error(`Unknown PNG filter ${filter}`);
    if (!filter) continue;
    for (let i = row + 1; i < row + stride; i++) {
      const left = i > row + channels ? raw[i - channels] : 0;
      const up = row ? raw[i - stride] : 0;
      const corner = row && i > row + channels ? raw[i - stride - channels] : 0;
      const prediction = filter === 1 ? left : filter === 2 ? up :
        filter === 3 ? (left + up) >> 1 : paeth(left, up, corner);
      raw[i] = (raw[i] + prediction) & 255;
    }
  }
  return { width, height, channels, stride, raw };
}

const assert = require('node:assert/strict');
const labels = {saved: '场景原始延迟渲染', reference: 'PT · Reference', match: 'PT · Scene Match'};
const regions = [
  ['whole', '全图', [0,0,1280,800]],
  ['shade', '背阴地面', [392,716,476,758]],
  ['sun', '日照地面', [683,728,730,764]],
  ['arch', '拱门深处', [362,475,477,558]],
  ['wall', '左侧石墙', [65,300,220,423]]
];
const passes = {frame:'整帧',pt:'PT',rtgi:'RTGI',ddgi:'DDGI',gi:'RTGI + DDGI',volume:'体积光'};

function readCsv(dir, file) {
  // The benchmark emits simple unquoted numbers and PNG basenames.
  const [head,...lines] = fs.readFileSync(path.join(dir,file),'utf8').replace(/^\uFEFF/,'').trim().split(/\r?\n/);
  const keys = head.split(',');
  return lines.map(line=>{
    const fields = line.split(',');
    assert.equal(fields.length,keys.length,file+' malformed row');
    return Object.fromEntries(keys.map((k,i)=>[k,fields[i]]));
  });
}
function writeCsv(dir, file, rows) {
  const cols = Object.keys(rows[0]);
  const show = value=>typeof value==='number'&&!Number.isInteger(value)?value.toFixed(6):value;
  const lines = rows.map(row=>cols.map(c=>show(row[c])).join(','));
  fs.writeFileSync(path.join(dir,file),[cols.join(','),...lines,''].join('\n'));
}
function timings(name,rows) {
  const n = rows.length;
  assert(n,'No timestamps for '+name);
  const t = {frames:n};
  for(const pass of Object.keys(passes)){
    const col = pass+'_ms';
    const values = rows.map(r=>{
      assert(r[col]?.trim() && Number.isFinite(+r[col]) && +r[col]>=0,'Invalid '+col+' for '+name);
      return +r[col];
    }).sort((a,b)=>a-b);
    t[col] = (values[(n-1)>>1]+values[n>>1])/2;
    t[pass+'_p95'] = values[Math.ceil(.95*n)-1];
  }
  assert(t.frame_ms>0 && (name==='saved'?t.gi_ms:t.pt_ms)>0,'Missing GPU pass for '+name);
  return t;
}
function measure(im,saved,final,roi) {
  const result = {};
  for(const [key,,[x0,y0,x1,y1]] of roi){
    const n = (x1-x0)*(y1-y0);
    let red=0,green=0,blue=0,near=0,mae=0,own=0;
    for(let y=y0;y<y1;y++){
      let i=1+y*im.stride+x0*im.channels;
      let j=1+y*saved.stride+x0*saved.channels;
      let k=1+y*final.stride+x0*final.channels;
      for(let x=x0;x<x1;x++,i+=im.channels,j+=saved.channels,k+=final.channels){
        const r=im.raw[i],g=im.raw[i+1],b=im.raw[i+2];
        red+=r;green+=g;blue+=b;
        if(Math.max(r,g,b)<=8)near++;
        mae+=Math.abs(r-saved.raw[j])+Math.abs(g-saved.raw[j+1])+Math.abs(b-saved.raw[j+2]);
        own+=Math.abs(r-final.raw[k])+Math.abs(g-final.raw[k+1])+Math.abs(b-final.raw[k+2]);
      }
    }
    result[key+'_mean']=(.2126*red+.7152*green+.0722*blue)/n;
    result[key+'_near_pct']=100*near/n;
    const prefix=key==='whole'?'':key+'_';
    result[prefix+'mae_saved']=mae/(3*n);
    result[prefix+'mae_final']=own/(3*n);
  }
  result.sun_minus_shade=result.sun_mean-result.shade_mean;
  return result;
}
function analyze(dir) {
  const captures=readCsv(dir,'captures.csv');
  const timing=readCsv(dir,'passes.csv');
  const groups=Object.entries(labels).map(([name,label])=>{
    const shots=captures.filter(c=>c.name===name).map(c=>{
      assert(/^[a-z0-9._-]+\.png$/i.test(c.image),'Expected a PNG basename');
      assert(Number.isInteger(+c.spp)&&(+c.spp>0||(name==='saved'&&+c.spp===0)),'Invalid SPP');
      return {name,image:c.image,spp:+c.spp,width:+c.width,height:+c.height};
    }).sort((a,b)=>a.spp-b.spp);
    assert(shots.length && new Set(shots.map(s=>s.spp)).size===shots.length,'Missing or duplicate shots for '+name);
    return {name,label,shots,t:timings(name,timing.filter(r=>r.name===name))};
  });
  const {width,height}=groups[0].shots.at(-1);
  const target=groups[2].shots.at(-1).spp;
  assert.equal(groups[1].shots.at(-1).spp,target,'Different PT sample targets');
  const roi=regions.map(([key,label,box])=>{
    const rect=box.map((v,i)=>Math.round(v*(i%2?height/800:width/1280)));
    assert(rect[2]>rect[0]&&rect[3]>rect[1],'Invalid crop '+key);
    return [key,label,rect];
  });
  const read=shot=>{
    const im=decodePng(fs.readFileSync(path.join(dir,shot.image)));
    assert(im.width===width&&im.height===height&&shot.width===width&&shot.height===height,
      'Capture dimensions do not match: '+shot.image);
    return im;
  };
  const saved=read(groups[0].shots.at(-1));
  const summary=[],convergence=[];
  for(const g of groups){
    const last=g.shots.at(-1);
    const pt=g.name!=='saved';
    const final=pt?read(last):saved;
    for(const p of g.shots){
      Object.assign(p,measure(p===last?final:read(p),saved,final,roi));
      p.estimated_seconds=pt?p.spp*g.t.frame_ms/1000:null;
      if(pt)convergence.push(p);
    }
    summary.push({...last,...g.t});
  }
  writeCsv(dir,'summary.csv',summary);
  writeCsv(dir,'convergence.csv',convergence);
  return {groups,width,height,target,roi,passes};
}

function browser({groups,width,height,target,roi,passes}) {
  const $=id=>document.getElementById(id);
  const fmt=(n,d=2)=>n.toFixed(d);
  const latest=g=>g.shots.at(-1);
  const [saved,ref,match]=groups;
  const options=groups.flatMap(g=>g.shots.map(p=>({g,p})));
  const title=({g,p})=>g===saved?g.label:g.label+' · '+p.spp+' SPP';
  const selected=id=>options[+$(id).value];
  const css=document.documentElement.style;
  css.setProperty('--aspect',width+'/'+height);
  $('device').textContent=width+' × '+height+'　/　PT 4 次续追　/　'+target+' SPP';
  for (const g of groups) {
    const shot=latest(g);
    const link=document.createElement('a');
    link.href=shot.image;
    link.target='_blank';
    link.rel='noopener';
    const heading=document.createElement('strong');
    heading.textContent=g===saved?'实时 · Variance Guided RTGI + DLAA':g===ref?'Reference PT':'Scene Match PT';
    const image=document.createElement('img');
    image.src=shot.image;
    image.alt=g.label;
    const detail=document.createElement('span');
    detail.textContent='GPU  '+fmt(g.t.frame_ms)+' ms   /   背阴地面  '+fmt(shot.shade_mean,1)+'   /   拱门  '+fmt(shot.arch_mean,1);
    link.append(heading,image,detail);
    $('triptych').append(link);
  }
  $('split').oninput=()=>css.setProperty('--split',$('split').value+'%');
  $('split').oninput();
  for(const id of ['a','b']){
    options.forEach((o,i)=>$(id).add(new Option(title(o),i)));
    $(id).onchange=render;
  }
  for(const [key,label] of roi.slice(1))$('area').add(new Option(label,key));
  $('area').value='arch';
  $('area').onchange=showCrop;
  $('outline').onchange=()=>$('box').hidden=!$('outline').checked;
  function showCrop(){
    const [key,label,[x,y,u,v]]=roi.find(r=>r[0]===$('area').value);
    const w=u-x,h=v-y;
    $('box').style.cssText='left:'+100*x/width+'%;top:'+100*y/height+'%;width:'+100*w/width+'%;height:'+100*h/height+'%';
    css.setProperty('--ratio',w+'/'+h);
    css.setProperty('--zoomW',100*width/w+'%');
    css.setProperty('--zoomX',-100*x/w+'%');
    css.setProperty('--zoomY',-100*y/h+'%');
    $('areaText').textContent=label+' · x '+x+'–'+(u-1)+'，y '+y+'–'+(v-1);
    for(const id of ['a','b']){
      const p=selected(id).p;
      $(id+'Area').textContent=id.toUpperCase()+'　'+fmt(p[key+'_mean']);
    }
  }
  function select(a,b){
    $('a').value=options.findIndex(o=>o.p===a);
    $('b').value=options.findIndex(o=>o.p===b);
    render();
  }
  $('swap').onclick=()=>select(selected('b').p,selected('a').p);
  for(const [a,b,label] of [[saved,match,'原场景与 Match'],[ref,match,'Reference 与 Match'],[saved,ref,'原场景与 Reference']]){
    const button=document.createElement('button');button.textContent=label;
    button.onclick=()=>select(latest(a),latest(b));
    $('quick').append(button);
  }
  function load(p){
    return new Promise((resolve,reject)=>{
      const image=new Image();
      image.onload=()=>resolve(image);
      image.onerror=()=>reject(Error('读取失败 '+p.image));
      image.src=p.image;
    });
  }
  let sequence=0;
  function render(){
    const n=++sequence,left=selected('a'),right=selected('b');
    $('busy').hidden=false;
    $('busy').textContent='正在读取…';
    Promise.all([load(left.p),load(right.p)]).then(imgs=>{
      if(sequence!==n)return;
      ['a','b'].forEach((id,i)=>{
        const label=title(i?right:left);
        $(id+'Link').href=$(id+'Zoom').src=$(id+'Img').src=imgs[i].src;
        $(id+'Zoom').alt=$(id+'Img').alt=label;
        $(id+'Link').textContent=label+' ↗';
      });
      $('busy').hidden=true;
      window.dispatchEvent(new Event('captureReady'));
    }).catch(e=>{if(sequence===n)$('busy').textContent=e.message;});
    showCrop();
    const items=[['相对原场景 MAE','mae_saved'],['全图亮度','whole_mean'],['拱门近黑 %','arch_near_pct'],
      ['背阴地面','shade_mean'],['日照地面','sun_mean'],['整帧中位 ms','frame_ms']];
    $('stats').innerHTML=items.map(([label,k])=>{
      const a=left.p[k]??left.g.t[k],b=right.p[k]??right.g.t[k];
      return '<section>'+label+'<strong><span class="a">'+fmt(a)+'</span> / <span class="b">'+fmt(b)+'</span></strong></section>';
    }).join('');
  }
  function row(id,name,cols){
    const tr=$(id).insertRow();
    tr.insertCell().textContent=name;
    for(const v of cols)tr.insertCell().textContent=v;
    return tr;
  }
  for(const g of groups){
    const p=latest(g);
    row('quality',g.label,[fmt(p.mae_saved),...roi.map(([k])=>fmt(p[k+'_mean'])),fmt(p.arch_near_pct,1)+'%',fmt(p.sun_minus_shade)]);
  }
  const difference=latest(ref).mae_saved-latest(match).mae_saved;
  $('qualityText').textContent=difference===0?'两种 PT 与原场景的全图 MAE 相同。':
    '相对原场景，Scene Match 的全图 MAE 比 Reference '+(difference>0?'低 ':'高 ')+fmt(Math.abs(difference),3)+'。';
  for(const [key,label] of Object.entries(passes)){
    row('gpu',label,groups.map(({t})=>fmt(t[key+'_ms'],3)+' / '+fmt(t[key+'_p95'],3)));
  }
  row('gpu','GPU 计时帧数',groups.map(g=>g.t.frames));
  row('gpu','累计估算 · 秒',groups.map(g=>g===saved?'—':fmt(latest(g).estimated_seconds)));
  const steps=[...new Set([...ref.shots,...match.shots].map(p=>p.spp))].sort((a,b)=>a-b);
  function jump(a,b){
    select(a,b);$('top').scrollIntoView({block:'start'});
  }
  for(const spp of steps){
    const a=ref.shots.find(p=>p.spp===spp),b=match.shots.find(p=>p.spp===spp);
    const tr=$('steps').insertRow(),first=tr.insertCell();
    const link=(cell,caption,fn)=>{
      const button=document.createElement('button');button.textContent=caption;button.onclick=fn;cell.append(button);
    };
    if(a&&b)link(first,spp+' SPP',()=>jump(a,b));else first.textContent=spp+' SPP';
    for(const [g,p] of [[ref,a],[match,b]]){
      const cell=tr.insertCell();
      if(p)link(cell,fmt(p.mae_final,3),()=>jump(p,latest(g)));else cell.textContent='—';
      tr.insertCell().textContent=p?fmt(p.mae_saved,3):'—';
    }
  }
  select(latest(saved),latest(match));
}

const markup=String.raw`<!doctype html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Sponza Main · 路径追踪场景匹配</title>
<style>
:root{color-scheme:dark;--bg:#101516;--card:#1a2224;--muted:#b5bfc2;--line:#344045;--a:#ffbd81;--b:#7ce2cc}
*{box-sizing:border-box}
body{margin:0 auto;max-width:1400px;padding:22px 3vw 40px;background:var(--bg);color:#edf4f5;font:14px/1.55 "Segoe UI","Microsoft YaHei",sans-serif;font-variant-numeric:tabular-nums}
h1,h2,p{margin:0}h1{font-size:clamp(21px,3vw,32px);font-weight:650;line-height:1.3}h2{font-size:19px;font-weight:600}
.note,footer,p,label,section{color:var(--muted);font-size:13px}p{margin:6px 0 11px}
a,.b{color:var(--b)}.a{color:var(--a)}a{text-decoration:none}a:hover{text-decoration:underline}
button,select{font:inherit;color:inherit;border-radius:6px;padding:6px 10px;background:var(--card);border:1px solid var(--line);cursor:pointer}
select{flex:1;min-width:0}button:hover,select:hover{border-color:var(--b)}input{accent-color:var(--b)}
label{display:flex;align-items:center;gap:6px;cursor:pointer}
.row,.line{display:flex;align-items:center;flex-wrap:wrap;gap:9px}.line{justify-content:space-between}
#top{margin:18px 0 10px;scroll-margin:10px}
.layout{display:grid;grid-template-columns:minmax(0,1fr) 29%;gap:16px;align-items:start;margin-top:12px}
#panel,.zoom{position:relative;overflow:hidden;background:#070a0b;border-radius:7px}
#panel{aspect-ratio:var(--aspect)}
#panel img,.zoom img{display:block;position:absolute;top:0;left:0;width:100%;pointer-events:none}
#aImg{clip-path:inset(0 calc(100% - var(--split)) 0 0)}
#divider{position:absolute;left:var(--split);inset-block:0;background:white;width:2px;transform:translateX(-50%);box-shadow:0 0 6px #111}
#divider:after{content:'↔';display:grid;place-items:center;position:absolute;top:50%;left:50%;width:32px;height:32px;transform:translate(-50%,-50%);background:white;color:#111;border-radius:50%;font-size:23px}
#box{position:absolute;border:1px dashed #fff;box-shadow:0 0 2px 1px #0008}
#split{position:absolute;inset:0;opacity:0;width:100%;height:100%;padding:0;margin:0;cursor:ew-resize;touch-action:pan-y}
#panel:focus-within #divider:after{outline:3px solid var(--b)}
#busy,.tag{position:absolute;top:10px;padding:3px 9px;background:#0b1111de;border-radius:4px;font-weight:600}
.tag.a{left:10px}.tag.b{right:10px}#busy{top:45%;left:50%;transform:translateX(-50%)}
#links{margin-top:8px}.zoom{aspect-ratio:var(--ratio)}
.zoom img{width:var(--zoomW);top:var(--zoomY);left:var(--zoomX);image-rendering:pixelated}
.crops{display:grid;gap:8px;margin-top:9px}#stats{display:grid;grid-template-columns:repeat(6,1fr);gap:1px;border-radius:7px;overflow:hidden;margin-top:14px;background:var(--line)}
section{padding:10px;background:var(--card)}strong{display:block;white-space:nowrap;font-size:clamp(14px,1.3vw,18px);font-weight:500}
.block{margin-top:25px;padding-top:17px;border-top:1px solid var(--line)}
.scroller{overflow-x:auto}table{width:100%;border-collapse:collapse;white-space:nowrap}th,td{text-align:right;border-bottom:1px solid var(--line);padding:8px}
th{background:var(--card);color:var(--muted);font-weight:500;font-size:13px}th:first-child,td:first-child{text-align:left}
td:first-child{position:sticky;left:0;background:var(--bg)}td button{background:none;color:var(--b);border:0;padding:4px 0}td button:hover{text-decoration:underline}
#quality tr:last-child td{background:#17342f}#gpu tr:last-child td{color:var(--b)}
#triptych{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:12px;margin:18px 0 25px}
#triptych a{display:block;background:#172730;border-radius:8px;overflow:hidden;color:#e5eff2;text-decoration:none}
#triptych strong,#triptych span{display:block;padding:10px 12px}
#triptych strong{font-size:17px}#triptych a:last-child strong{color:var(--b)}
#triptych img{display:block;width:100%;aspect-ratio:var(--aspect)}
#triptych span{color:#b4c6ca;white-space:pre-wrap;font-variant-numeric:tabular-nums}
@media(max-width:790px){#triptych{grid-template-columns:1fr}}
@media(max-width:1050px){#stats{grid-template-columns:repeat(3,1fr)}.layout{gap:10px}}
@media(max-width:790px){.layout{grid-template-columns:1fr}.crops{grid-template-columns:1fr 1fr}body{padding:14px 3vw}#stats{grid-template-columns:repeat(2,1fr)}.row{gap:6px}button,th,td{padding:5px;font-size:12px}#top{display:grid;grid-template-columns:auto 1fr}#swap{display:none}section{padding:8px}.tag{font-size:12px;top:5px}}
</style></head>
<body>
<header class="line"><h1>Sponza Main · 路径追踪场景匹配</h1><span class="note" id="device"></span></header>
<div id="triptych"></div>
<div id="top" class="row">
 <label for="a" class="a">A 左</label><select id="a" class="a"></select>
 <button id="swap" aria-label="交换左右画面">⇄</button>
 <label for="b" class="b">B 右</label><select id="b" class="b"></select>
</div>
<div class="line"><div id="quick" class="row"></div><label><input type="checkbox" id="outline">标出取样区</label></div>
<main class="layout">
 <div>
  <div id="panel">
   <img alt="右图" id="bImg"><img alt="左图" id="aImg">
   <div id="box" hidden></div><div id="divider"></div>
   <span class="tag a">A</span><span class="tag b">B</span>
   <input id="split" type="range" min="0" max="100" step=".1" value="43" aria-label="左侧画面所占比例">
   <div id="busy">正在读取…</div>
  </div>
  <div class="line" id="links"><a id="aLink" class="a" target="_blank" rel="noopener"></a><a id="bLink" class="b" target="_blank" rel="noopener"></a></div>
  <p>拖动分界线对比画面。点击名称可查看原始 PNG。</p>
 </div>
 <aside>
  <div class="row"><label for="area">局部亮度</label><select id="area"></select></div>
  <div class="crops">
   <div class="zoom"><img id="aZoom" alt="左图局部"><span id="aArea" class="tag a"></span></div>
   <div class="zoom"><img id="bZoom" alt="右图局部"><span id="bArea" class="tag b"></span></div>
  </div>
  <p id="areaText"></p>
 </aside>
</main>
<div id="stats"></div>
<div class="block">
 <h2>最终画面与原始场景的差异</h2>
 <p id="qualityText"></p>
 <div class="scroller"><table><thead><tr><th>方案</th><th>MAE 对原场景</th><th>全图</th><th>背阴地面</th><th>日照地面</th><th>拱门深处</th><th>左侧石墙</th><th>拱门近黑</th><th>地面明暗差</th></tr></thead><tbody id="quality"></tbody></table></div>
 <p>原场景保留灯光和体积光，采用半分辨率的方差引导 RTGI（每帧 4 SPP）和 DLAA。Scene Match 沿用场景的 GI 增益并合成体积光。Reference 跳过这两项。两种 PT 均独立计算光照和反射。</p>
 <p>MAE 为 RGB8 全图逐通道平均绝对差，越小表示显示效果越接近原场景。原场景是观感对照，无法据此判断物理光能误差。</p>
</div>
<div class="block">
 <h2>GPU 耗时</h2>
 <p>每格按中位数 / P95 显示，单位为毫秒。零值表示未记录到该类耗时。通道覆盖的工作不同，请优先对比整帧时间。RTGI 与 DDGI 的合计按逐帧数据统计。</p>
 <div class="scroller"><table><thead><tr><th>通道</th><th>原场景</th><th>Reference</th><th>Scene Match</th></tr></thead><tbody id="gpu"></tbody></table></div>
 <p>PT 每帧增加 1 SPP。累计估算采用整帧 GPU 时间中位数乘以最终样本数，不含载入、首次编译、截图或 CPU 等待，实际完成时间可能不同。</p>
</div>
<div class="block">
 <h2>渐进采样与收敛</h2>
 <p>点击 SPP 比较相同样本数的两种 PT。收敛差值是与同模式最终画面的 RGB8 MAE，点击可查看对照。最终结果包含先前样本，因此最终档与自身的差值必定为零。</p>
 <div class="scroller"><table><thead><tr><th>累计样本</th><th>Reference 收敛差值</th><th>对原场景 MAE</th><th>Match 收敛差值</th><th>对原场景 MAE</th></tr></thead><tbody id="steps"></tbody></table></div>
</div>
<footer class="block">
 <h2>统计口径</h2>
 <p>亮度按 0.2126 R + 0.7152 G + 0.0722 B 计算，范围 0–255。近黑指 RGB 三通道均不超过 8。地面明暗差为日照与背阴地面的平均亮度之差。局部仅放大原图，坐标从左上角起算。汇总表采用每组最后一张图，切换采样阶段只改变上方两侧画面与对应统计。</p>
 <div class="row"><a href="summary.csv">汇总数据</a><a href="convergence.csv">收敛数据</a><a href="captures.csv">截图清单</a><a href="passes.csv">逐帧计时</a></div>
</footer><script>/*INIT*/</script></body></html>`;

if(!process.argv[2])throw Error('Usage: node scene-match-report.cjs <capture-directory>');
const dir=path.resolve(process.argv[2]);
const data=analyze(dir);
const app='('+browser.toString()+')('+JSON.stringify(data)+');';
fs.writeFileSync(path.join(dir,'compare.html'),markup.replace('/*INIT*/',()=>app));
console.log('Scene Match · '+data.width+' × '+data.height+' · '+data.target+' SPP · '+dir);
