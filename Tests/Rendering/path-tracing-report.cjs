'use strict';

// Run after PathTracingTests. The generated page opens offline beside its inputs.
// Default timing and capture settings refer to the Sponza Main test harness.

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
const names = {
  single: 'ReSTIR GI · 单跳',
  hybrid25: 'ReSTIR GI · 混合 25%',
  neutral: 'ReSTIR GI · 单位增益',
  pt1: 'PT · 1 次续追',
  pt2: 'PT · 2 次续追',
  pt4: 'PT · 4 次续追',
  pt8: 'PT · 8 次续追'
};
const keys = Object.keys(names);
const number = x => {
  assert(String(x).trim() && Number.isFinite(+x), 'Missing or invalid number '+x);
  return +x;
};
function csv(folder,file) {
  const [first,...lines] = fs.readFileSync(path.join(folder,file),'utf8').replace(/^\uFEFF/,'').trim().split(/\r?\n/);
  const cols = first.split(',');
  return lines.map(line=>{
    const row = line.split(',');
    assert.equal(row.length,cols.length,file+' malformed CSV');
    return Object.fromEntries(cols.map((key,i)=>[key,row[i]]));
  });
}
function output(folder,file,rows) {
  const cols=Object.keys(rows[0]);
  const lines=rows.map(r=>cols.map(c=>typeof r[c]==='number'&&!Number.isInteger(r[c])?r[c].toFixed(5):r[c]).join(','));
  fs.writeFileSync(path.join(folder,file),[cols.join(','),...lines,''].join('\n'));
}
function timing(rows,key) {
  const subset=rows.filter(r=>r.name===key), values=col=>subset.map(r=>number(r[col])).sort((a,b)=>a-b);
  const N = subset.length;
  assert(N>0,'No GPU timings for '+key);
  const median=col=>{const a=values(col);return (a[(N-1)>>1]+a[N>>1])/2;};
  const hi=col=>values(col)[Math.ceil(.95*N)-1];
  const part=key.startsWith('pt')?'pt_ms':'gi_ms';
  assert(values('frame_ms')[0]>0 && values(part)[0]>0,'Missing pass timing on '+key);
  return {frames:N,frame_ms:median('frame_ms'),frame_p95:hi('frame_ms'),pass_ms:median(part),
    pass_p95:hi(part),pt_ms:median('pt_ms'),rtgi_ms:median('rtgi_ms'),ddgi_ms:median('ddgi_ms'),gi_ms:median('gi_ms')};
}
function measure(im,pt8,final,rect) {
  const [x0,y0,x1,y1]=rect;
  const {width:w,height:h,raw:p}=im;
  const n=w*h,k=(x1-x0)*(y1-y0);
  const local=new Float64Array(k);
  let luma=0,arch=0,idx=0,near=0,mae=0,archMae=0,own=0,own2=0,bright=0;
  for(let y=0;y<h;y++){
    let i=1+y*im.stride,j=1+y*pt8.stride,m=1+y*final.stride;
    for(let x=0;x<w;x++,i+=im.channels,j+=pt8.channels,m+=final.channels){
      const r=p[i],g=p[i+1],b=p[i+2],l=.2126*r+.7152*g+.0722*b;
      luma+=l;
      bright+=Number(Math.max(r,g,b)>=254);
      const ae=Math.abs(r-pt8.raw[j])+Math.abs(g-pt8.raw[j+1])+Math.abs(b-pt8.raw[j+2]);
      mae+=ae;
      const a=r-final.raw[m],c=g-final.raw[m+1],d=b-final.raw[m+2];
      own+=Math.abs(a)+Math.abs(c)+Math.abs(d);
      own2+=a*a+c*c+d*d;
      if(x>=x0&&x<x1&&y>=y0&&y<y1){
        arch+=l;local[idx++]=l;
        near+=Number(Math.max(r,g,b)<=8);
        archMae+=ae;
      }
    }
  }
  assert.equal(idx,k);
  local.sort();
  return {whole_mean:luma/n,arch_mean:arch/k,arch_median:(local[(k-1)>>1]+local[k>>1])/2,
    arch_p95:local[Math.ceil(k*.95)-1],arch_near_pct:near*100/k,whole_highlight_pct:bright*100/n,
    mae_pt8:mae/(3*n),arch_mae_pt8:archMae/(3*k),mae_final:own/(3*n),rmse_final:Math.sqrt(own2/(3*n))};
}
function analyze(folder) {
  const frames = csv(folder,'passes.csv');
  const photos = csv(folder,'captures.csv').filter(p=>keys.includes(p.name));
  assert(photos.length,'No benchmark captures');
  const w=number(photos[0].width),h=number(photos[0].height);
  const rect=[362,475,477,558].map((v,i)=>Math.round(v*(i%2?h/800:w/1280)));
  assert(rect[2]>rect[0]&&rect[3]>rect[1]);
  // The original six-lane run did not include the neutral-lighting control.
  const hasNeutral=frames.some(r=>r.name==='neutral')||photos.some(p=>p.name==='neutral');
  const groups=keys.filter(k=>k!=='neutral'||hasNeutral).map(key=>{
    const shots=photos.filter(p=>p.name===key).map(p=>{
      assert(/^[a-z0-9._-]+\.png$/i.test(p.image),'Expected a PNG basename');
      assert(+p.width===w&&+p.height===h,'Capture size mismatch');
      assert(Number.isInteger(+p.spp)&&+p.spp>0,'Invalid spp');
      return {name:key,spp:+p.spp,image:p.image};
    }).sort((a,b)=>a.spp-b.spp);
    assert(shots.length&&new Set(shots.map(p=>p.spp)).size===shots.length,key+' missing or duplicate captures');
    return {key,label:names[key],shots,t:timing(frames,key)};
  });
  const decode=p=>{
    const im=decodePng(fs.readFileSync(path.join(folder,p.image)));
    assert(im.width===w&&im.height===h,'Wrong viewport for '+p.image);
    return im;
  };
  const target=groups.at(-1).shots.at(-1).spp;
  const pt8=decode(groups.at(-1).shots.at(-1));
  const summary=[],convergence=[];
  for(const g of groups){
    const last=g.shots.at(-1);
    const pt=g.key.startsWith('pt');
    if(pt)assert.equal(last.spp,target,'Different PT targets');
    const final=g.key==='pt8'?pt8:decode(last);
    for(const p of g.shots){
      Object.assign(p,measure(p===last?final:decode(p),pt8,final,rect));
      if(pt)convergence.push(p);
    }
    summary.push({...last,...g.t});
  }
  output(folder,'summary.csv',summary);
  output(folder,'convergence.csv',convergence);
  const log=file=>fs.existsSync(path.join(folder,file)) ? fs.readFileSync(path.join(folder,file),'utf8') : '';
  const device=log('errors.txt').match(/Selected device: ([^\r\n<>&]+)/)?.[1] || 'Vulkan';
  const results=log('results.txt');
  const dlaa=groups.filter(g=>!g.key.startsWith('pt')).every(g=>results.includes(g.key+' DLAA=1'));
  return {groups,w,h,rect,target,device,dlaa};
}

function browser({groups,w,h,rect,target,device,dlaa}) {
  const $=id=>document.getElementById(id);
  const fmt=(n,d=2)=>n.toFixed(d);
  const final=g=>g.shots.at(-1);
  const pt=g=>g.key.startsWith('pt');
  const key=k=>groups.find(g=>g.key===k);
  const root=document.documentElement.style;
  const [x,y,x2,y2]=rect,W=x2-x,H=y2-y;
  root.setProperty('--aspect',w+'/'+h);
  root.setProperty('--ratio',W+'/'+H);
  root.setProperty('--ow',100*w/W+'%');
  root.setProperty('--ox',-100*x/W+'%');
  root.setProperty('--oy',-100*y/H+'%');
  $('arch').textContent='拱门内部 · '+W+' × '+H+' px';
  $('device').textContent=device+'　/　'+w+' × '+h+'　/　PT 累积 '+target+' SPP';
  $('aa').textContent=dlaa?'ReSTIR 各档均启用 DLAA。':'DLAA 启用情况见 results.txt。';
  $('box').style.cssText='left:'+100*x/w+'%;top:'+100*y/h+'%;width:'+100*W/w+'%;height:'+100*H/h+'%';
  $('boxCheck').onchange=()=>$('box').hidden=!$('boxCheck').checked;
  $('lift').onchange=()=>root.setProperty('--gain',$('lift').checked?'4':'1');
  $('split').oninput=()=>root.setProperty('--split',$('split').value+'%');
  $('split').oninput();
  const options=groups.flatMap(g=>g.shots.map(p=>({g,p})));
  const label=({g,p})=>g.label+(pt(g)?' · '+p.spp+' SPP':'');
  const get=id=>options[+$(id).value];
  for(const id of ['a','b']){
    for(const g of groups){
      const opt=document.createElement('optgroup');
      opt.label=g.label;
      options.forEach((item,i)=>{
        if(item.g===g)opt.append(new Option(label(item),i));
      });
      $(id).append(opt);
    }
    $(id).onchange=draw;
  }
  let version=0;
  function updateImage(p) {
    return new Promise((resolve,reject)=>{
      const img=new Image();
      img.onload=()=>resolve(img);
      img.onerror=()=>reject(Error('读取失败 '+p.image));
      img.src=p.image;
    });
  }
  function select(a,b){
    $('a').value=options.findIndex(o=>o.p===a);
    $('b').value=options.findIndex(o=>o.p===b);
    draw();
  }
  function compare(a,b){
    select(a,b);
    $('top').scrollIntoView({block:'start'});
  }
  function draw(){
    const left=get('a'),right=get('b');
    const run=++version;
    $('busy').textContent='正在读取…';$('busy').hidden=false;
    Promise.all([left,right].map(o=>updateImage(o.p))).then(imgs=>{
      if(run!==version)return;
      ['a','b'].forEach((prefix,i)=>{
        const l=label(i?right:left);
        $(prefix+'Link').href=$(prefix+'Zoom').src=$(prefix+'Image').src=imgs[i].src;
        $(prefix+'Image').alt=$(prefix+'Zoom').alt=l;
        $(prefix+'Link').textContent=l+' ↗';
      });
      $('busy').hidden=true;
      window.dispatchEvent(new Event('captureReady'));
    }).catch(e=>{if(run===version)$('busy').textContent=e.message;});
    $('stats').innerHTML=[
      ['全图亮度','whole_mean'],['拱门亮度','arch_mean'],['拱门近黑 %','arch_near_pct'],
      ['与 PT 8 的 MAE','mae_pt8'],['整帧中位 ms','frame_ms'],['整帧 P95 ms','frame_p95']
    ].map(([title,k])=>{
      const a=left.p[k]??left.g.t[k],b=right.p[k]??right.g.t[k];
      return '<section>'+title+'<strong><span class="warm">'+fmt(a)+'</span> / <span class="cool">'+fmt(b)+'</span></strong></section>';
    }).join('');
    for(const row of $('rows').rows){
      const a=row.dataset.name===left.g.key,b=row.dataset.name===right.g.key;
      row.className=a&&b?'both':a?'left':b?'right':'';
      row.querySelector('small').textContent=a&&b?'A+B':a?'A':b?'B':'';
    }
    const same=left.g===right.g;
    $('focal').textContent=same&&pt(left.g)?'与本档最终画面相比，左、右两组 RGB 平均绝对差分别为 '+fmt(left.p.mae_final)+' 和 '+fmt(right.p.mae_final)+'。':'采样阶段只改变所选原图及画质统计。整帧耗时按该档持续渲染时的 GPU 时间统计。';
  }
  $('swap').onclick=()=>select(get('b').p,get('a').p);
  const presets=[['混合与 PT 4','hybrid25','pt4'],['单跳与 PT 1','single','pt1'],['PT 1 与 8','pt1','pt8'],['PT 2 与 4','pt2','pt4'],['PT 4 与 8','pt4','pt8']];
  if(key('neutral')){
    presets.splice(1,0,['单位增益与 PT 4','neutral','pt4']);
    $('neutralInfo').textContent='单位增益对照沿用混合 25%，GI、天空、环境漫反射和镜面反射强度均为 1，关闭 SSAO 与体积光。';
  }
  for(const [title,a,b] of presets){
    const button=document.createElement('button');
    button.textContent=title;
    button.onclick=()=>select(final(key(a)),final(key(b)));
    $('presets').append(button);
  }
  const max=Math.max(...groups.map(g=>g.t.frame_p95));
  for(const g of groups){
    const tr=$('rows').insertRow(),p=final(g),t=g.t;
    tr.dataset.name=g.key;
    const td=tr.insertCell();
    td.innerHTML='<button>'+g.label+'</button> <small></small>';
    td.querySelector('button').onclick=()=>compare(p,final(key(g.key==='pt8'?'pt4':'pt8')));
    tr.insertCell().innerHTML='<div class="bar"><i style="width:'+100*t.frame_ms/max+'%"></i><b style="left:'+100*t.frame_p95/max+'%"></b></div>';
    for(const value of [fmt(t.frame_ms),fmt(t.frame_p95),fmt(t.pass_ms),fmt(t.pass_p95),
        fmt(p.whole_mean),fmt(p.arch_mean),fmt(p.arch_near_pct,1)+'%',fmt(p.mae_pt8)])
      tr.insertCell().textContent=value;
    if(!pt(g))continue;
    const lane=$('progress').insertRow();
    lane.insertCell().textContent=g.label;
    for(const shot of g.shots){
      const cell=lane.insertCell();
      cell.innerHTML='<button>'+shot.spp+' SPP</button><span>'+fmt(shot.mae_final,3)+'</span>';
      cell.querySelector('button').onclick=()=>compare(shot,p);
    }
  }
  const n=groups.map(g=>g.t.frames),lo=Math.min(...n),hi=Math.max(...n);
  $('conditions').textContent='固定视场角 75°、曝光 4.5。每档 '+(lo===hi?lo:lo+'–'+hi)+' 个 GPU 计时帧。截图取最终显示图像。';
  $('duration').textContent='表中 PT 耗时为每帧新增 1 SPP 的 GPU 时间。最终 '+target+' SPP 图像需要累积 '+target+' 帧，本次未单独计量完整累积所用的总时间。';
  $('area').textContent='拱门取样范围为 x = '+x+'–'+(x2-1)+'、y = '+y+'–'+(y2-1)+'，按原图左上角起算。';
  select(final(key('hybrid25')),final(key('pt4')));
}

const page=String.raw`<!doctype html>
<html lang="zh-CN"><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Sponza Main · 全场景路径追踪</title>
<style>
:root{color-scheme:dark;--warm:#ffbd81;--cool:#75e1c5;--bg:#101516;--panel:#1b2123;--muted:#b5c0c3;--line:#333c40;--gain:1;--split:45%}
*{box-sizing:border-box}
body{margin:0 auto;padding:24px 3vw 44px;max-width:1480px;background:var(--bg);color:#eef4f3;font:14px/1.55 "Segoe UI","Microsoft YaHei",sans-serif;font-variant-numeric:tabular-nums}
h1,h2,h3,p{margin:0}h1{font-size:clamp(22px,3vw,32px);font-weight:650;line-height:1.3}h2{font-size:19px;font-weight:600}
section,footer,p,label,.note{color:var(--muted)}p{margin:6px 0 12px}.note,footer{font-size:13px}
a,.cool,#b{color:var(--cool)}a{text-decoration:none}a:hover{text-decoration:underline}.warm,#a{color:var(--warm)}
button,select{font:inherit;background:var(--panel);border:1px solid var(--line);color:inherit;cursor:pointer;border-radius:6px;padding:6px 12px}select{min-width:0;font-weight:600;flex:1}button:hover,select:hover{border-color:var(--cool)}button:focus-visible,select:focus-visible{outline:2px solid var(--cool)}
[hidden]{display:none!important}input{accent-color:var(--cool)}label{display:flex;align-items:center;gap:5px;cursor:pointer}input[type=checkbox]{margin:0}
.line,.row{display:flex;align-items:center;gap:9px;flex-wrap:wrap}.line{justify-content:space-between}#top{margin:20px 0 10px;scroll-margin:10px}
.layout{display:grid;grid-template-columns:minmax(0,1fr) 29.5%;gap:16px;align-items:start;margin-top:12px}
#panel,.zoom{overflow:hidden;position:relative;background:#050706;border-radius:8px}
#panel{aspect-ratio:var(--aspect);isolation:isolate}
#panel img,.zoom img{position:absolute;top:0;left:0;width:100%;display:block;pointer-events:none}
#aImage{clip-path:inset(0 calc(100% - var(--split)) 0 0)}
.tag,#busy{position:absolute;padding:3px 9px;border-radius:4px;background:#0c1111de;top:12px;font-weight:600}
.tag.warm{left:12px}.tag.cool{right:12px}#busy{top:45%;left:50%;transform:translate(-50%,-50%)}
#split{position:absolute;inset:0;cursor:ew-resize;opacity:0;padding:0;margin:0;width:100%;height:100%;touch-action:pan-y}
#divider{position:absolute;left:var(--split);inset-block:0;background:#fff;width:2px;transform:translateX(-50%);box-shadow:0 0 7px #111}
#divider:after{content:'↔';display:grid;place-items:center;font:25px/1 sans-serif;position:absolute;top:50%;left:50%;transform:translate(-50%,-50%);color:#111;background:white;border-radius:50%;width:34px;height:34px}
#panel:focus-within #divider:after{outline:3px solid var(--cool)}
#box{position:absolute;border:1px dashed #fff;box-shadow:0 0 2px 1px #0006}
.zoom{aspect-ratio:var(--ratio)}.zoom img{width:var(--ow);left:var(--ox);top:var(--oy);image-rendering:pixelated;filter:brightness(var(--gain))}
#arch{font-weight:600}.crops{display:grid;gap:9px;margin-top:8px}.zoom .tag{top:8px}
#stats{display:grid;grid-template-columns:repeat(6,1fr);gap:1px;margin-top:16px;background:var(--line);border-radius:8px;overflow:hidden}
section{padding:11px;background:var(--panel);font-size:13px}strong{font-size:clamp(14px,1.25vw,18px);font-weight:500;color:var(--muted);display:block;white-space:nowrap}
.block{margin-top:26px;padding-top:18px;border-top:1px solid var(--line)}
.scroller{overflow-x:auto;margin:10px 0}table{border-collapse:collapse;width:100%;white-space:nowrap}
th,td{text-align:right;padding:9px 8px;border-bottom:1px solid var(--line)}
th{background:var(--panel);font-size:13px;color:var(--muted);font-weight:500}th:first-child,td:first-child{text-align:left}td:first-child{position:sticky;left:0;background:var(--bg);z-index:1}
td button{color:inherit;text-align:left;border:none;background:transparent;padding:3px 0}td button:hover{text-decoration:underline}
tr.left td{background:#2b231e}tr.right td{background:#15332d}tr.both td{background:#222b34}tr.left button,tr.left small{color:var(--warm)}tr.right button,tr.right small{color:var(--cool)}
.bar{position:relative;min-width:115px;max-width:200px;height:10px;background:#ffffff0d;border-radius:2px}
.bar i,.bar b{position:absolute;left:0;inset-block:0;background:#819caa;border-radius:2px}
.bar b{width:2px;top:-3px;bottom:-3px;background:#e7e9eb}
tr.left .bar i{background:var(--warm)}tr.right .bar i{background:var(--cool)}
#progress td{min-width:122px}#progress button{color:var(--cool);margin-right:16px}#progress span{display:inline-block;min-width:50px}footer a{margin-right:14px}
@media(max-width:1120px){#stats{grid-template-columns:repeat(3,1fr)}.layout{gap:10px}body{padding-inline:2vw}}
@media(max-width:820px){.layout{grid-template-columns:1fr}.crops{grid-template-columns:1fr 1fr}.row{gap:6px}button{padding-inline:8px}#stats{grid-template-columns:1fr 1fr}th,td{padding:5px;font-size:12px}body{padding:14px 3vw}.tag{font-size:12px;top:6px;padding:2px 6px}.tag.warm{left:6px}.tag.cool{right:6px}}
@media(max-width:600px){#top{display:grid;grid-template-columns:auto minmax(0,1fr)}#swap{display:none}.bar{min-width:80px}section{padding:7px}}
</style></head>
<body>
<header class="line"><h1>Sponza · Main　路径追踪对比</h1><span class="note" id="device"></span></header>
<div class="row" id="top">
 <label class="warm" for="a">A　左侧</label><select id="a"></select>
 <button id="swap" type="button" aria-label="交换两侧">⇄</button>
 <label class="cool" for="b">B　右侧</label><select id="b"></select>
</div>
<div class="line"><div class="row" id="presets"></div><label class="note"><input type="checkbox" id="boxCheck">标出拱门</label></div>
<main class="layout">
 <div>
  <div id="panel">
   <img id="bImage" alt="右侧"><img id="aImage" alt="左侧">
   <div id="box" hidden></div><div id="divider"></div>
   <div class="tag warm">A</div><div class="tag cool">B</div>
   <input id="split" type="range" min="0" max="100" step="0.1" value="43" aria-label="左侧画面所占比例">
   <div id="busy">正在读取…</div>
  </div>
  <p class="note">拖动竖线对照原图，点击下方名称可打开单张截图。</p>
  <div class="line"><a id="aLink" class="warm" target="_blank" rel="noopener"></a><a id="bLink" target="_blank" rel="noopener"></a></div>
 </div>
 <aside>
   <div class="line"><span id="arch"></span><label class="note"><input id="lift" type="checkbox">局部显示 ×4</label></div>
   <div class="crops">
    <div class="zoom"><img id="aZoom" alt="左图局部"><span class="tag warm">A</span></div>
    <div class="zoom"><img id="bZoom" alt="右图局部"><span class="tag cool">B</span></div>
   </div>
   <p class="note">显示提亮仅作用于局部图，测量始终使用原图。</p>
 </aside>
</main>
<div id="stats"></div>
<p id="focal" class="note"></p>
<div class="block">
 <h2>每帧开销和最终画面</h2>
 <p id="duration"></p>
 <p>点击方案与最深路径对照。横条为整帧中位数，竖标为 P95，各列时间均以毫秒计。光照分项中，ReSTIR GI 统计 RTGI 与 DDGI，PT 统计完整路径积分与累积。两者覆盖的工作量不同，请优先比较整帧时间。</p>
 <div class="scroller"><table>
  <thead><tr><th>方案</th><th>GPU 帧耗时</th><th>整帧</th><th>整帧 P95</th><th>光照</th><th>光照 P95</th><th>全图亮度</th><th>拱门亮度</th><th>拱门近黑</th><th>MAE 对 PT 8</th></tr></thead>
  <tbody id="rows"></tbody>
 </table></div>
 <p class="note">PT 的次数指首个可见表面之后允许的最大续追段数。路径可能提前终止。MAE 为全图 RGB 各通道相对 PT 8 次最终截图的平均绝对差，衡量画面差异。PT 8 自身仍含采样噪声与路径截断误差。</p>
</div>
<div class="block">
 <h2>渐进累积的收敛情况</h2>
 <p>各列为当前累计样本数与同一弹射深度最终画面间的 RGB 平均绝对差。点击 SPP 数量查看对照。最终结果含有此前样本，列末的零值仅代表同图比较。</p>
 <div class="scroller"><table aria-label="收敛差异"><tbody id="progress"></tbody></table></div>
</div>
<footer class="block">
 <h2>对比条件</h2>
 <p id="conditions"></p>
 <p>ReSTIR GI 以半宽半高 4 SPP 追踪。单跳和混合 25% 两档沿用场景的 GI 与天空强度 4、SSAO Power 7。25% 是二跳射线的预算上限。<span id="neutralInfo"></span><span id="aa"></span></p>
 <p>PT 在原生分辨率统一追踪可见性、直接光和间接光，按全局环境强度采样，关闭额外 SSAO、体积光和 DLAA。不同路径的亮度差还受美术增益和后处理影响。</p>
 <p><span id="area"></span>亮度按 RGB8 的 0.2126 R + 0.7152 G + 0.0722 B 计算。近黑占比指拱门内三个通道均不超过 8 的像素比例。显示域差异无法直接等同于物理能量误差。</p>
 <div class="row"><a href="summary.csv">汇总 CSV</a><a href="convergence.csv">收敛统计</a><a href="captures.csv">截图清单</a><a href="passes.csv">逐帧计时</a></div>
</footer>
<script>/*APP*/</script>
</body></html>`;

if(!process.argv[2])throw Error('Usage: node '+path.basename(process.argv[1])+' <capture-directory>');
const folder=path.resolve(process.argv[2]);
const data=analyze(folder);
const html=page.replace('/*APP*/',()=> '('+browser.toString()+')('+JSON.stringify(data)+');');
fs.writeFileSync(path.join(folder,'compare.html'),html);
console.log('Sponza Main '+data.w+'×'+data.h+' · '+data.target+' SPP · '+data.groups.length+' lanes · '+folder);
