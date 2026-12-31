// Family PC player for a Jenkins build. The selected mode and launch URL
// come from this build's gallery, including local and versioned ZIP bases.
const config = /*@@ARCHIVES@@*/{};
(() => {
  const stage=document.querySelector('#player-stage');
  const loading=document.querySelector('#player-loading');
  const status=document.querySelector('#player-status');
  const detail=document.querySelector('#player-status-detail');
  const downloads=document.querySelector('#downloads');
  const rows={demo:document.querySelector('#demo-download'),system:document.querySelector('#system-download')};
  const output=document.querySelector('#player-console');
  const restart=document.querySelector('#restart-demo');
  const fullscreen=document.querySelector('#fullscreen-demo');
  const capture=document.querySelector('#capture-mouse');
  const captureStatus=document.querySelector('#capture-status');
  const settings=document.querySelector('#launch-settings');
  const controllerBar=document.querySelector('#controller-bar');
  const controllerStatus=document.querySelector('#controller-status');
  const controllerHint=document.querySelector('#controller-hint');
  const waitController=document.querySelector('#wait-controller');
  const skipController=document.querySelector('#skip-controller');
  const params=new URLSearchParams(location.search);
  const app=params.get('app')||params.get('overlay');
  const demo=config.apps[app];
  const root=config.roots[params.get('root')];
  const mode=location.pathname.split('/').at(-2);
  const runtime=new URL(stage.dataset.runtime,location.href);
  runtime.search=location.search;
  const buildLabel=config.branch+' #'+config.build+' · '+mode.toUpperCase()+(root?.version?' · FS '+root.version:'');
  let frame, started=false, failed=false, windowReady=false, slowTimer;
  const systemBytes=root?.bytes||0;
  let systemCached=false,transfer,rateTimer;
  const logLimit=100000;
  // Remember the choice for this game across builds and runner modes.
  const controllerKey='boxedwine.waitForController.'+app;
  let stopController, waiting=false;
  function watchController(playerFrame) {
    let timer, resume, launched=false, late=false, changed=false;
    const devices=new Map();
    function hintFor(pads,active) {
      if(!pads) return 'This browser cannot access controllers.';
      if(launched){
        if(changed&&waitController.checked) return 'Restart to wait for controller input.';
        if(!pads.length) return 'Press a controller button. Restart if needed.';
        if(late) return 'Restart if the controller has no effect.';
      }else{
        if(active) return 'Ready to play.';
        if(!pads.length||waitController.checked) return 'Press a controller button before launch.';
      }
      return '';
    }
    function update() {
      let pads;
      try {
        // Check the runner's view of the devices, just as SDL will.
        pads=Array.from(playerFrame.contentWindow.navigator.getGamepads()).filter(pad=>pad?.connected);
      } catch {
        pads=null;
      }
      const count=pads?.length||0;
      for(const index of devices.keys()){
        if(!pads?.some(pad=>pad.index===index)) devices.delete(index);
      }
      for(const pad of pads||[]){
        let previous=devices.get(pad.index);
        if(!previous||previous.id!==pad.id){
          // Standard sticks are centered. Raw axes can include a throttle
          // resting at either end, so use their first reading as the baseline.
          const axes=Array.from(pad.axes);
          if(pad.mapping==='standard') axes.fill(0,0,4);
          previous={id:pad.id,axes,active:false};
          devices.set(pad.index,previous);
          if(launched) late=true;
        }
        if(!launched && (pad.buttons.some(button=>button.pressed) ||
            pad.axes.some((axis,i)=>Math.abs(axis-previous.axes[i])>0.25))) previous.active=true;
      }
      const active=Array.from(devices.values()).some(device=>device.active);
      const label=!pads?'Controller unavailable':!count?'No controller detected':
        count===1?'Controller detected':count+' controllers detected';
      if(controllerStatus.textContent!==label){
        waitController.disabled=!pads;
        controllerStatus.textContent=label;
        controllerBar.classList.toggle('connected',count>0);
      }
      const instruction=hintFor(pads,active);
      const hint=instruction||pads.map(pad=>pad.id).join(', ');
      if(controllerHint.textContent!==hint){
        controllerHint.classList.toggle('device-name',!instruction);
        controllerHint.textContent=hint;
        controllerHint.title=hint;
      }
      if(resume && (!pads||!waitController.checked||active)) startNow();
    }
    function startNow() {
      if(!resume) return;
      const launch=resume;
      resume=null;
      launched=true;
      clearInterval(timer);
      timer=setInterval(update,750);
      if(waiting){
        waiting=false;
        skipController.hidden=true;
        loading.classList.remove('waiting-controller');
        status.textContent='Starting '+demo.title+'…';
        detail.textContent='Waiting for the first window to open.';
      }
      launch();
    }
    waitController.onchange=()=>{changed=launched;update();};
    skipController.onclick=startNow;
    playerFrame.boxedwineBeforeStart=launch=>{
      if(frame!==playerFrame||failed) return;
      resume=launch;
      update();
      if(!resume) return;
      stopRate();
      clearTimeout(slowTimer);
      waiting=true;
      downloads.hidden=true;
      loading.hidden=false;
      loading.classList.add('waiting-controller');
      status.textContent='Waiting for controller input';
      detail.textContent='Press a controller button or move the stick to start. Some games only check for controllers at startup.';
      skipController.hidden=false;
    };
    timer=setInterval(update,50);
    return ()=>{
      clearInterval(timer);
      resume=null;
      waiting=false;
      skipController.hidden=true;
      loading.classList.remove('waiting-controller');
      waitController.onchange=null;
      skipController.onclick=null;
    };
  }
  function size(bytes) {
    if(bytes<1000000)return Math.round(bytes/1000)+' KB';
    return (bytes/1000000).toFixed(1)+' MB';
  }
  function remaining(seconds) {
    const s=Math.ceil(seconds);
    if(s<60)return s+' sec';
    if(s<3600)return Math.floor(s/60)+' min'+(s%60?' '+s%60+' sec':'');
    return Math.floor(s/3600)+' hr '+Math.floor(s%3600/60)+' min';
  }
  function drawRow(kind,loaded,total,state) {
    const row=rows[kind],bar=row.querySelector('progress');
    row.dataset.state=state;
    const waiting=state==='waiting',done=state==='done';
    const percent=done?100:waiting?0:total?Math.min(99,Math.floor(100*loaded/total)):null;
    if(percent===null)bar.removeAttribute('value');
    else bar.value=percent;
    row.querySelector('.download-percent').textContent=percent===null?'…':percent+'%';
    const amount=row.querySelector('.download-size');
    if(waiting)amount.textContent=total?size(total):'Waiting';
    else if(done||!total)amount.textContent=size(loaded);
    else if(total<1000000)amount.textContent=Math.round(loaded/1000)+' / '+size(total);
    else amount.textContent=(loaded/1000000).toFixed(1)+' / '+size(total);
  }
  function stopRate() {
    clearInterval(rateTimer);
    transfer=null;
  }
  function updateRate() {
    if(!transfer)return;
    const now=performance.now(),{history,loaded,total,kind}=transfer;
    history.push({now,loaded});
    while(history.length>1&&now-history[1].now>=4000)history.shift();
    const elapsed=now-history[0].now;
    // Short cache reads finish before we publish a speed. Include idle
    // seconds in the rolling average so stalled downloads don't keep an ETA.
    if(elapsed<950)return;
    const rate=(loaded-history[0].loaded)*1000/elapsed;
    if(!rate){
      if(elapsed>=4000)detail.textContent='Waiting for more data…';
      return;
    }
    const pending=kind==='demo'&&!systemCached?systemBytes:0;
    const eta=total>loaded&&(kind==='system'||systemCached||pending)?(total-loaded+pending)/rate:0;
    detail.textContent=size(rate)+'/s'+(eta?' · About '+remaining(eta)+' left':'');
  }
  function trackDownload({kind,loaded,total,done,cached=false}) {
    if(started||failed||waiting||!(kind==='demo'||kind==='system'))return;
    if(kind==='system'&&!total)total=systemBytes;
    drawRow(kind,loaded,total,done?'done':'active');
    if(cached)rows[kind].querySelector('.download-size').textContent='Cached';
    if(kind==='system')systemCached=cached;
    if(systemCached&&kind==='system'){
      // The lookup can finish before, during or after the demo download.
      if(rows.demo.dataset.state!=='done')return;
    }
    clearTimeout(slowTimer);
    if(done){
      stopRate();
      if(kind==='demo'&&!systemCached)detail.textContent='Preparing system files…';
      else {
        status.textContent=`Starting ${demo.title}…`;
        detail.textContent='Downloads complete.';
      }
    }else if(transfer?.kind!==kind){
      stopRate();
      transfer={kind,loaded,total,history:[{now:performance.now(),loaded:0}]};
      detail.textContent=kind==='demo'?'Downloading demo files…':'Downloading system files…';
      rateTimer=setInterval(updateRate,500);
    }else transfer.loaded=loaded;
  }
  function syncMouseCapture() {
    const doc=frame?.contentDocument;
    const canvas=doc?.querySelector('#canvas');
    const locked=!!canvas&&doc.pointerLockElement===canvas;
    capture.checked=locked;
    const pointer=doc?.querySelector('#pointerLock');
    if(pointer) pointer.checked=locked;
    const supported=typeof canvas?.requestPointerLock==='function';
    capture.disabled=!started||!windowReady||failed||!supported;
    captureStatus.textContent=locked?'Mouse captured. Press Esc to release.':
      started&&windowReady&&!failed&&!supported?'Mouse capture is unavailable in this browser.':'';
  }
  function releaseMouseCapture() {
    const doc=frame?.contentDocument;
    const pointer=doc?.querySelector('#pointerLock');
    if(pointer) pointer.checked=false;
    capture.checked=false;
    capture.disabled=true;
    captureStatus.textContent='';
    if(doc?.pointerLockElement) doc.exitPointerLock();
  }
  function captureFailed(playerFrame) {
    if(playerFrame!==frame||!started||failed) return;
    syncMouseCapture();
    if(!capture.checked) captureStatus.textContent='Mouse capture was blocked. Click Capture mouse to try again.';
  }
  function watchMouseCapture(playerFrame) {
    const doc=playerFrame.contentDocument;
    doc.addEventListener('pointerlockchange',()=>{
      if(playerFrame===frame) syncMouseCapture();
    });
    doc.addEventListener('pointerlockerror',()=>captureFailed(playerFrame));
    syncMouseCapture();
  }
  function showError(message) {
    stopController?.();
    failed=true;
    stopRate();
    downloads.hidden=true;
    fullscreen.disabled=true;
    releaseMouseCapture();
    clearTimeout(slowTimer);
    loading.hidden=false;
    loading.classList.add('is-error');
    status.textContent=message;
    detail.textContent='Try restarting the demo. More details are available under Troubleshooting.';
  }
  function revealWindow() {
    windowReady=true;
    if(!started||failed)return;
    clearTimeout(slowTimer);
    loading.hidden=true;
    fullscreen.disabled=!document.fullscreenEnabled;
    syncMouseCapture();
  }
  function launch() {
    stopController?.();
    started=false;failed=false;windowReady=false;systemCached=false;
    stopRate();
    drawRow('demo',0,demo.bytes,'waiting');
    drawRow('system',0,systemBytes,'waiting');
    downloads.hidden=false;
    releaseMouseCapture();
    if(frame) frame.remove();
    output.value='';
    document.querySelector('#copy-status').textContent='';
    loading.hidden=false;loading.classList.remove('is-error');
    status.textContent=`Loading ${demo.title}…`;
    detail.textContent='Loading the emulator…';
    fullscreen.disabled=true;
    frame=document.createElement('iframe');
    frame.title=`${demo.title} — interactive demo`;
    frame.allow='autoplay; fullscreen; gamepad';
    if(!controllerBar.hidden) stopController=watchController(frame);
    frame.allowFullscreen=true;
    const playerFrame=frame;
    frame.addEventListener('load',()=>{
      if(playerFrame!==frame) return;
      if(!playerFrame.contentDocument?.getElementById('canvas')) {
        showError('The emulator could not be loaded.');
        return;
      }
      watchMouseCapture(playerFrame);
    });
    frame.boxedwineConfig=config;
    frame.src=runtime.href;
    stage.prepend(frame);
    restart.disabled=false;
    clearTimeout(slowTimer);
    slowTimer=setTimeout(()=>{if(!started&&!failed) detail.textContent='Still loading. Large demos can take longer. You can check Troubleshooting for details or try Restart.';},60000);
  }
  window.addEventListener('message',event=>{
    if(!frame||event.source!==frame.contentWindow||event.origin!==location.origin||event.data?.source!=='boxedwine-player') return;
    const {type,text}=event.data;
    if(type==='download')trackDownload(text);
    if(type==='manual'&&!failed) {
      stopRate();
      clearTimeout(slowTimer);
      loading.hidden=true;
    }
    if(type==='log'&&typeof text==='string') {
      output.value=(output.value+text).slice(-logLimit);
      if(document.querySelector('#player-troubleshooting').open) output.scrollTop=output.scrollHeight;
      // Boxedwine emits the same signal used by its desktop launcher when SDL
      // shows the first window. Emscripten postRun can be much earlier.
      if(!windowReady && /^Showing Window\r?$/m.test(text))revealWindow();
    }
    if(type==='error') showError(started?'The demo stopped unexpectedly.':'This demo could not start.');
    if(type==='status'&&!failed&&!started&&!waiting&&/^Extracting /.test(text)) {
      detail.textContent='Extracting demo files…';
    }
    if(type==='started'&&!failed) {
      started=true;
      stopRate();
      downloads.hidden=true;
      clearTimeout(slowTimer);
      if(windowReady)revealWindow();
      else {
        status.textContent=`Starting ${demo.title}…`;
        detail.textContent='Waiting for the first window to open.';
        // A build that omits the window log must never leave the screen covered.
        slowTimer=setTimeout(revealWindow,30000);
      }
    }
    if(type==='ended'&&!failed) {
      stopController?.();
      clearTimeout(slowTimer);
      stopRate();
      downloads.hidden=true;
      started=false;
      releaseMouseCapture();
      fullscreen.disabled=true;
      loading.hidden=false;
      loading.classList.add('is-error');
      status.textContent='The demo has closed.';
      detail.textContent='Choose Restart to run it again, or return to Demos.';
    }
  });
  restart.addEventListener('click',()=>{
    if(started&&!failed&&!window.confirm('Restart this demo? Any unsaved progress will be lost.')) return;
    launch();
  });
  fullscreen.addEventListener('click',async()=>{
    try {const target=frame.contentDocument.querySelector('#dropzone');await target.requestFullscreen();frame.contentDocument.querySelector('#canvas').focus();}
    catch {document.querySelector('#copy-status').textContent='Fullscreen is unavailable in this browser.';document.querySelector('#player-troubleshooting').open=true;}
  });
  capture.addEventListener('change',()=>{
    const playerFrame=frame;
    const doc=playerFrame?.contentDocument;
    const canvas=doc?.querySelector('#canvas');
    if(!started||!windowReady||failed||typeof canvas?.requestPointerLock!=='function') {syncMouseCapture();return;}
    const pointer=doc.querySelector('#pointerLock');
    if(pointer) pointer.checked=capture.checked;
    if(!capture.checked) {doc.exitPointerLock();return;}
    capture.checked=false;
    capture.disabled=true;
    captureStatus.textContent='Capturing mouse…';
    try {
      // Request synchronously during this click, before its user activation expires.
      canvas.focus();
      const request=canvas.requestPointerLock();
      request?.catch(()=>captureFailed(playerFrame));
    } catch {captureFailed(playerFrame);}
  });
  document.querySelector('#copy-console').addEventListener('click',async()=>{
    try {await navigator.clipboard.writeText(`${demo.title} · ${buildLabel}\n${output.value}`);document.querySelector('#copy-status').textContent='Log copied.';}
    catch {output.focus();output.select();document.querySelector('#copy-status').textContent='Select the log and copy it using your keyboard.';}
  });
  // A bare runner or an ad hoc archive still has the full file picker and
  // shell controls. Preserve the caller's exact query string in both paths.
  if(!demo?.title) {
    location.replace(runtime.href);
    return;
  }
  document.title=demo.title+' · '+buildLabel+' · Boxedwine';
  document.querySelector('#player-title').textContent=demo.title;
  document.querySelector('#build-label').textContent=buildLabel;
  document.querySelector('#player-category').textContent=
    [demo.year,demo.genre||demo.type,demo.api].filter(Boolean).join(' · ');
  document.querySelector('#player-description').textContent=demo.description;
  if(demo.type!=='Games') document.querySelector('.control-hint').firstChild.textContent='Click inside to use the keyboard. Press ';
  document.querySelector('#launch-config').textContent=JSON.stringify({
    branch:config.branch, build:config.build, mode, filesystem:root?.version,
    params:Object.fromEntries(params)
  },null,2);
  document.querySelector('#original-runner').href=runtime.href;
  if(demo.type==='Games'&&demo.supportsController===true){
    controllerBar.hidden=false;
    if(demo.controllerSetup){
      document.querySelector('#controller-instructions').textContent=demo.controllerSetup;
      document.querySelector('#controller-setup').hidden=false;
      document.querySelector('#controller-setup-link').hidden=false;
    }
    try { waitController.checked=localStorage.getItem(controllerKey)==='1'; } catch {}
    waitController.addEventListener('change',()=>{
      try { localStorage.setItem(controllerKey,waitController.checked?'1':'0'); } catch {}
    });
  }
  settings.hidden=false;
  document.querySelector('#player-troubleshooting').addEventListener('toggle',()=>{
    output.scrollTop=output.scrollHeight;
  });
  launch();
})();
