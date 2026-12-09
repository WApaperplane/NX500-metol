/* SPDX-License-Identifier: AGPL-3.0-only
 * Read-only overview inspired by NXConnectForNX500 (Katsiy, AGPL).
 */
'use strict';
const rvfView=byId('view'),rvfContext=rvfView.getContext('2d');
const packetHeaderBytes=24,maxJPEGBytes=512*1024;
let token='',wanted=false,started=false,request=null,retryTimer=0,streamLostAt=0;
let newest=null,drawing=false,displayEpoch=0,lastReceived=0,lastFrequency=0;

function rvfHeaders(value=token){return value?{'X-NX-Session':value}:{};}
function rvfCommand(command,session=''){
 return fetch('/api/v1/rvf/'+command,{method:'POST',cache:'no-store',keepalive:true,
   headers:{'X-NX-Request':'rvf',...rvfHeaders(session)}});
}

function stopNative(message){
 wanted=false;
 endControls(message);
 newest=null;
 clearTimeout(retryTimer);
 if(request)request.abort();
 if(token){const session=token;token='';rvfCommand('stop',session).catch(()=>{});}
 if(message)say(message);
}

async function startNative(){
 if(started)return;
 started=true;wanted=true;
 document.body.classList.add('rvf-page');
 say('正在連接原廠即時圖傳…');
 try{
  const r=await rvfCommand('start');
  if(!r.ok)throw Error(r.status===429?'另一個瀏覽器已開啟圖傳。':'相機圖傳尚未就緒。');
  const job=await r.json();
  if(!/^[0-9a-f]{32}$/.test(job.session))throw Error('無法確認圖傳連線。');
  token=job.session;
  if(!wanted){stopNative();return;}
  if(!document.hidden){openPush();refreshControls();}
 }catch(e){wanted=false;say(e.message+' 請用相機上的 Wi-Fi 鍵重新開啟。');}
}

async function decodeJPEG(blob){
 if(typeof createImageBitmap==='function'){
  try{return await createImageBitmap(blob);}catch{}
 }
 const url=URL.createObjectURL(blob);
 try{return await new Promise((ok,fail)=>{
  const img=new Image();img.onload=()=>ok(img);img.onerror=fail;img.src=url;
 });}finally{URL.revokeObjectURL(url);}
}

async function drawNewest(){
 if(drawing)return;
 drawing=true;
 try{
  while(wanted&&newest){
   const frame=newest;newest=null;
   const image=await decodeJPEG(new Blob([frame.jpeg],{type:'image/jpeg'}));
   try{
    if(!wanted||document.hidden||frame.epoch!==displayEpoch)continue;
    if((image.width||image.naturalWidth)!==720||(image.height||image.naturalHeight)!==480)
     throw Error('原廠 JPEG 尺寸不符。');
    rvfContext.drawImage(image,0,0);
   }finally{if(image.close)image.close();}
  }
 }catch{
  if(performance.now()>=captureGraceUntil)stopNative('無法解碼原廠畫面，圖傳正在停止。');
 }finally{drawing=false;}
}

function queueFrame(frame){
 if(frame.id<=lastReceived)return;
 const liveAgain=!lastReceived||streamLostAt;
 lastReceived=frame.id;streamLostAt=0;
 if(liveAgain){say('即時圖傳中');drawControls();}
 if(frame.mhz&&frame.mhz!==lastFrequency){
  lastFrequency=frame.mhz;
  byId('metrics').textContent='720 × 480 · '+frame.mhz+' MHz';
 }
 newest={jpeg:frame.jpeg,epoch:displayEpoch};
 drawNewest();
}

async function readPackets(reader,session,signal,markProgress){
 const header=new Uint8Array(packetHeaderBytes),fields=new DataView(header.buffer);
 let headerUsed=0,frame=null,jpegUsed=0;
 while(wanted&&session===token&&!signal.aborted){
  const {value,done}=await reader.read();
  if(done){
   if(headerUsed||frame)throw Error('圖傳資料中斷。');
   return;
  }
  if(signal.aborted||session!==token)return;
  for(let offset=0;offset<value.length;){
   if(!frame){
    const count=Math.min(packetHeaderBytes-headerUsed,value.length-offset);
    header.set(value.subarray(offset,offset+count),headerUsed);
    headerUsed+=count;offset+=count;
    if(headerUsed!==packetHeaderBytes)continue;
    const size=fields.getUint32(4),id=fields.getUint32(8);
    if(fields.getUint32(0)!==0x4e584a31||size<16||size>maxJPEGBytes||!id)
     throw Error('原廠圖傳資料格式不符。');
    frame={id,age:fields.getUint32(12),mhz:fields.getUint32(16),
     fps:fields.getUint32(20)/1000,jpeg:new Uint8Array(size)};
    headerUsed=0;jpegUsed=0;
   }
   const count=Math.min(frame.jpeg.length-jpegUsed,value.length-offset);
   frame.jpeg.set(value.subarray(offset,offset+count),jpegUsed);
   jpegUsed+=count;offset+=count;
   if(jpegUsed===frame.jpeg.length){
    markProgress();
    queueFrame(frame);frame=null;
   }
  }
 }
}

function noteStreamLoss(){
 const now=performance.now();
 if(!streamLostAt){
  streamLostAt=now;
  say('正在恢復原廠畫面…');
  drawControls();
 }else if(now>captureGraceUntil&&now-streamLostAt>=20000){
  stopNative('圖傳連線中斷。請用相機 Wi-Fi 鍵重新開啟。');
 }
}

async function openPush(){
 if(!wanted||!token||document.hidden||request)return;
 clearTimeout(retryTimer);
 const session=token,ctrl=new AbortController();request=ctrl;
 let progress=performance.now();
 const timeout=setInterval(()=>{if(performance.now()>captureGraceUntil&&performance.now()-progress>6000)ctrl.abort();},1000);
 let reader=null;
 try{
  const r=await fetch('/api/v1/rvf/stream',{cache:'no-store',signal:ctrl.signal,headers:rvfHeaders(session)});
  if(!wanted||session!==token)return;
  if(r.status===403){stopNative('相機已停止圖傳。');return;}
  if(!r.ok)throw Error('圖傳連線暫時無法使用。');
  if(!r.body||typeof r.body.getReader!=='function'){
   stopNative('此瀏覽器無法接收即時圖傳。');return;
  }
  reader=r.body.getReader();
  await readPackets(reader,session,ctrl.signal,()=>{progress=performance.now();});
  if(wanted&&session===token&&!document.hidden)noteStreamLoss();
 }catch{
  if(wanted&&session===token&&!document.hidden)noteStreamLoss();
 }finally{
  clearInterval(timeout);
  ctrl.abort();
  if(reader)reader.releaseLock();
  request=null;
  if(wanted&&token&&!document.hidden)retryTimer=setTimeout(openPush,400);
 }
}
byId('pause').onclick=()=>stopNative('正在停止圖傳與相機熱點…');
window.addEventListener('pagehide',()=>stopNative());
document.addEventListener('visibilitychange',()=>{
 if(document.hidden){
  clearTimeout(retryTimer);newest=null;displayEpoch++;
  if(request)request.abort();
 }else if(wanted&&token){openPush();refreshControls();}
});

function infoRow(label,value){const tr=document.createElement('tr'),th=document.createElement('th'),td=document.createElement('td');th.textContent=label;td.textContent=value===null||value===undefined||value===''?'未知／未提供':String(value);tr.append(th,td);return tr;}
async function refreshOverview(){
 const start=Date.now();byId('infoRefresh').disabled=true;
 try{const r=await fetch('/api/v1/camera/info',{cache:'no-store'});if(!r.ok)throw Error();const i=await r.json();
  const number=n=>Number.isFinite(n)&&n>=0;
  const bytes=n=>number(n)?(n/1073741824).toFixed(2)+' GiB':null;
  const time=number(i.camera_epoch_seconds)?new Date(i.camera_epoch_seconds*1000).toISOString():null;
  const drift=time?((i.camera_epoch_seconds*1000-(start+Date.now())/2)/1000).toFixed(1)+' 秒（相機時間戳 − 此裝置）':null;
  const rows=[['機型',i.model],['原廠韌體',i.fw_ver],['模組版本',i.version],['電量',number(i.battery_percent)?i.battery_percent+'%':null],['連線頻率',i.frequency_mhz>0?i.frequency_mhz+' MHz':null],['相機 IP',i.ip],['MAC',i.mac],['本次核心運行時間',number(i.uptime_seconds)?Math.floor(i.uptime_seconds)+' 秒':null],['相機系統時間（UTC）',time],['時差估計',drift],['SD 可用／總量',i.sd_valid?bytes(i.sd_available_bytes)+' / '+bytes(i.sd_total_bytes):null],['圖傳模組',i.transport]];
  byId('infoRows').replaceChildren(...rows.map(r=>infoRow(...r)));byId('infoNote').textContent='時差估計包含網路延遲。';
 }catch(e){byId('infoNote').textContent='資訊讀取失敗，請確認相機仍連線。';}finally{byId('infoRefresh').disabled=false;}
}


const player = byId('live');
const fullscreenButton = byId('viewFullscreen');
const focusBox = byId('focusBox');
const captureStatus = byId('captureStatus');
const shootMode = byId('shootMode');
const sleepStatus = byId('sleepStatus');
const shutterButton = byId('shutter');
const focusButton = byId('focus');
const settings = Array.from(document.querySelectorAll('[data-setting]'));
let nativeFullscreen = false;
let reticle = null;
let remoteState = null;
let remoteBusy = false;
let remoteTimer = 0;
let remoteGeneration = 0;
let captureGraceUntil = 0;

function fullscreenElement() {
 return document.fullscreenElement || document.webkitFullscreenElement;
}

function expandedView(expanded) {
 player.classList.toggle('view-expanded', expanded);
 document.body.classList.toggle('view-fixed', expanded);
 fullscreenButton.textContent = expanded ? '退出全螢幕' : '全螢幕';
 fullscreenButton.setAttribute('aria-pressed', String(expanded));
 positionReticle();
}

fullscreenButton.addEventListener('click', () => {
 if (player.classList.contains('view-expanded')) {
  if (fullscreenElement() === player) {
   const exit = document.exitFullscreen || document.webkitExitFullscreen;
   try { Promise.resolve(exit.call(document)).catch(() => {}); } catch {}
  } else {
   expandedView(false);
  }
  return;
 }
 // Expand first. Some mobile browsers expose the system API without
 // entering fullscreen, and some reject it only after the gesture ends.
 expandedView(true);
 const enter = player.requestFullscreen || player.webkitRequestFullscreen;
 if (enter) {
  try { Promise.resolve(enter.call(player)).catch(() => {}); } catch {}
 }
});

function fullscreenChanged() {
 const entered = fullscreenElement() === player;
 if (entered && !player.classList.contains('view-expanded')) {
  const exit = document.exitFullscreen || document.webkitExitFullscreen;
  try { Promise.resolve(exit.call(document)).catch(() => {}); } catch {}
  return;
 }
 if (entered) {
  const orientation = window.screen.orientation;
  if (orientation && typeof orientation.lock === 'function') {
   try { Promise.resolve(orientation.lock('landscape')).catch(() => {}); } catch {}
  }
 } else if (nativeFullscreen) {
  expandedView(false);
 }
 nativeFullscreen = entered;
}

document.addEventListener('fullscreenchange', fullscreenChanged);
document.addEventListener('webkitfullscreenchange', fullscreenChanged);
document.addEventListener('keydown', event => {
 if (event.key === 'Escape' && !fullscreenElement() && player.classList.contains('view-expanded')) {
  expandedView(false);
 }
});

function pictureBounds() {
 const bounds = rvfView.getBoundingClientRect();
 const rotated = player.classList.contains('view-expanded') && matchMedia('(orientation: portrait)').matches;
 const canvasWidth = rotated ? bounds.height : bounds.width;
 const canvasHeight = rotated ? bounds.width : bounds.height;
 const scale = Math.min(canvasWidth / rvfView.width, canvasHeight / rvfView.height);
 const width = rvfView.width * scale;
 const height = rvfView.height * scale;
 return {
  left: (canvasWidth - width) / 2,
  top: (canvasHeight - height) / 2,
  width, height, rotated, bounds
 };
}

function focusBounds() {
 const picture = pictureBounds();
 const cropX = remoteState && remoteState.crop_x || 0;
 const cropY = remoteState && remoteState.crop_y || 0;
 const x = picture.width * cropX / rvfView.width;
 const y = picture.height * cropY / rvfView.height;
 return {...picture, left: picture.left + x, top: picture.top + y,
  width: picture.width - 2*x, height: picture.height - 2*y};
}

function positionReticle() {
 focusBox.hidden = !reticle;
 if (!reticle) return;
 const picture = focusBounds();
 focusBox.style.left = (picture.left + picture.width * reticle.x / 10000) + 'px';
 focusBox.style.top = (picture.top + picture.height * reticle.y / 10000) + 'px';
 focusBox.dataset.state = reticle.state;
}

window.addEventListener('resize', positionReticle);
if (typeof ResizeObserver === 'function') new ResizeObserver(positionReticle).observe(rvfView);

function drawControls() {
 const ready = !!(lastReceived && !streamLostAt && remoteState && remoteState.ready && wanted);
 const busy = remoteBusy || !!(remoteState && remoteState.pending);
 const mode = remoteState && remoteState.mode;
 const dial = remoteState && remoteState.dial_mode;
 const modeLabel = mode === 'Auto' ? '自動' : mode + ' 檔';
 shootMode.textContent = mode ? (dial && mode !== dial ? '機身 ' + dial + ' · 遙控 ' + modeLabel : modeLabel) :
  ready ? '檔位未回報' : '檔位讀取中';
 sleepStatus.hidden = !ready || remoteState.keep_awake !== false;
 for (const box of settings) {
  const key = box.dataset.setting;
  const setting = remoteState && remoteState.settings && remoteState.settings[key];
  const value = setting && setting.value;
  box.querySelector('output').textContent = value
   ? (key === 'aperture' && /^\d/.test(value) ? 'f/' + value : value) : '—';
  box.querySelector('[data-offset="-1"]').disabled = !ready || busy || !setting || !setting.minus;
  box.querySelector('[data-offset="1"]').disabled = !ready || busy || !setting || !setting.plus;
 }
 focusButton.disabled = !ready || busy || !!remoteState.manual_focus;
 shutterButton.disabled = !ready || busy;
 rvfView.classList.toggle('focus-ready', ready && !busy && remoteState.tap);
}

function applyCameraState(state) {
 if (remoteState && (state.mode !== remoteState.mode ||
     state.crop_x !== remoteState.crop_x || state.crop_y !== remoteState.crop_y)) {
  reticle = null;
  positionReticle();
 }
 remoteState = state;
 if (wanted && state.recovering) noteStreamLoss();
}

function endControls(message) {
 remoteGeneration++;
 clearTimeout(remoteTimer);
 remoteTimer = 0;
 remoteState = null;
 remoteBusy = false;
 captureGraceUntil = 0;
 reticle = null;
 positionReticle();
 drawControls();
 if (message) captureStatus.textContent = message;
}

async function readControls() {
 const abort = new AbortController();
 const timeout = setTimeout(() => abort.abort(), 2600);
 try {
  const response = await fetch('/api/v1/rvf/controls', {
   cache: 'no-store', headers: rvfHeaders(), signal: abort.signal
  });
  if (!response.ok) throw Error('讀不到相機的控制狀態。');
  return await response.json();
 } finally { clearTimeout(timeout); }
}

function refreshControls() {
 if (!wanted || !token || remoteTimer || document.hidden || remoteBusy) return;
 const generation = remoteGeneration;
 remoteTimer = setTimeout(async () => {
  try {
   const state = await readControls();
   if (generation !== remoteGeneration || remoteBusy) return;
   applyCameraState(state);
   drawControls();
  } catch {
   if (generation === remoteGeneration && !remoteBusy) {
    remoteState = null;
    drawControls();
   }
  } finally {
   if (generation === remoteGeneration) {
    remoteTimer = 0;
    refreshControls();
   }
  }
 }, remoteState ? (remoteState.pending ? 240 : 1200) : 480);
}

const commandStatus = {
 ok: '已更新設定',
 focused: '相機回報已對焦',
 focus_sent: '相機已處理對焦指令',
 captured: '相機回報拍攝完成',
 unavailable: '目前拍攝模式不支援這項設定',
 focus_failed: '相機未能確認對焦',
 changed: '相機設定已變動，請再選一檔',
 unconfirmed: '相機未確認設定，請查看畫面',
 capture_unknown: '相機未確認拍攝結果，請先查看相簿',
 rejected: '相機未接受指令'
};
const focusStatus = {
 state: '讀不到目前的對焦設定',
 touch_mode: '相機尚未切到觸控對焦',
 manual: '鏡頭目前設定為手動對焦',
 busy: '原廠對焦正忙，請再試一次',
 no_lock: '原廠回報未合焦',
 reply: '未收到原廠對焦結果',
 restore: '已對焦，原來的觸控模式尚未確認恢復'
};

async function operate(query, kind, point) {
 if (!wanted || !token || !lastReceived || streamLostAt || !remoteState || !remoteState.ready ||
     remoteBusy || remoteState.pending) return;
 const generation = remoteGeneration;
 const session = token;
 remoteBusy = true;
 if (kind === 'shoot') captureGraceUntil = performance.now() + 52000;
 if (point) {
  reticle = {...point, state: 'pending'};
  positionReticle();
 } else if (kind === 'focus') {
  reticle = null;
  positionReticle();
 }
 drawControls();
 captureStatus.textContent = kind === 'shoot' ? '對焦並拍攝…' :
  kind === 'focus' ? '對焦中…' : '更新曝光設定…';
 try {
  const ack = await rvfCommand('controls?' + query, session);
  if (!ack.ok) {
   if (ack.status === 503 && (await ack.text()).trim() === 'RVF_RECONNECTING') {
    noteStreamLoss();
    throw Error('圖傳正在恢復，這次指令未送出。');
   }
   throw Error(ack.status === 429 ? '相機正處理另一項指令。' : '相機未接受指令（HTTP ' + ack.status + '）。');
  }
  const {sequence} = await ack.json();
  if (!Number.isSafeInteger(sequence) || sequence <= 0) throw Error('無法確認指令狀態。');
  const deadline = performance.now() + (kind === 'shoot' ? 50000 : kind === 'focus' ? 23000 : 14000);
  while (generation === remoteGeneration && performance.now() < deadline) {
   await new Promise(resolve => setTimeout(resolve, 280));
   if (generation !== remoteGeneration) return;
   let state;
   try { state = await readControls(); } catch { continue; }
   if (generation !== remoteGeneration) return;
   applyCameraState(state);
   if (state.sequence !== sequence || state.pending) continue;
   captureStatus.textContent = commandStatus[state.result] || '相機未確認操作結果。';
   if (kind === 'focus' && focusStatus[state.focus_note]) captureStatus.textContent = focusStatus[state.focus_note];
   if (state.native_http >= 400) captureStatus.textContent += '（原廠 HTTP ' + state.native_http + '）';
   if (point && reticle) {
    reticle.state = state.result === 'focused' ? 'done' :
     state.result === 'focus_sent' ? 'pending' : 'failed';
    positionReticle();
   }
   return;
  }
  throw Error(kind === 'shoot' ? '尚未收到拍攝回覆，請先查看相簿。' : '尚未收到相機回覆。');
 } catch (error) {
  if (generation !== remoteGeneration) return;
  captureStatus.textContent = error.message;
  remoteState = null;
  if (point && reticle) {
   reticle.state = 'failed';
   positionReticle();
  }
 } finally {
  if (generation === remoteGeneration) {
   if (kind === 'shoot') captureGraceUntil = performance.now() + 8000;
   remoteBusy = false;
   drawControls();
   refreshControls();
  }
 }
}

rvfView.addEventListener('click', event => {
 if (!remoteState || !remoteState.tap || focusButton.disabled) return;
 const picture = focusBounds();
 if (!picture.width || !picture.height) return;
 const {bounds} = picture;
 const localX = picture.rotated ? event.clientY - bounds.top : event.clientX - bounds.left;
 const localY = picture.rotated ? bounds.right - event.clientX : event.clientY - bounds.top;
 const x = (localX - picture.left) / picture.width;
 const y = (localY - picture.top) / picture.height;
 if (x < 0 || x >= 1 || y < 0 || y >= 1) return;
 const point = {x: Math.floor(x * 10000), y: Math.floor(y * 10000)};
 operate('tap=' + point.x + ',' + point.y, 'focus', point);
});

focusButton.addEventListener('click', () => operate('focus', 'focus'));
shutterButton.addEventListener('click', () => operate('shoot', 'shoot'));
for (const box of settings) {
 for (const button of box.querySelectorAll('button')) {
  button.addEventListener('click', () => operate(box.dataset.setting + '=' + button.dataset.offset, 'exposure'));
 }
}

landingReady();
