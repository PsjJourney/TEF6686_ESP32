// NODE_PATH must point to a Playwright install; all radio requests are mocked.
const {chromium}=require('playwright');
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');

(async()=>{
 const browser=await chromium.launch({executablePath:process.env.CHROME||'/Applications/Google Chrome.app/Contents/MacOS/Google Chrome',headless:true});
 try{
  const page=await browser.newPage({viewport:{width:1280,height:800}});
  const errors=[];page.on('pageerror',e=>errors.push(e.message));
  const receiver={band:'FM',freq_hz:101100000,freq_khz:101100,volume_db:0,volume_min:-10,volume_max:10,muted:false,
   demod:0,bw_am_choices:'',bw_am_label:'',signal:40,usn:10,bandwidth:0,fine_hz:0};
  const commands=[];let fail=false,slow=false,gate=null;
  await page.route('**/*',async route=>{
   const req=route.request(),u=new URL(req.url());
   if(u.pathname==='/remote')return route.fulfill({contentType:'text/html',body:fs.readFileSync(path.join(__dirname,'../../src/webremote_ui.html'),'utf8')});
   if(u.pathname==='/api/status')return route.fulfill({json:receiver});
   if(u.pathname==='/api/cmd'){
    commands.push(new URLSearchParams(req.postData()).get('cmd'));
    if(gate)await gate;
    if(slow)await new Promise(resolve=>setTimeout(resolve,3500));
    return route.fulfill({status:fail?503:200,json:{ok:!fail}});
   }
   return route.fulfill({json:[]});
  });
  const readouts=()=>page.evaluate(()=>({value:document.querySelector('#volume-value').textContent,
   top:document.querySelector('#vol-readout').textContent,aria:document.querySelector('#volume-control').getAttribute('aria-valuetext')}));
  const expectLevel=async n=>assert.deepEqual(await readouts(),{value:String(n),top:n+' dB',aria:n+' dB'});
  const refresh=async()=>{await page.evaluate(()=>poll())};
  await page.goto('http://radio.test/remote');
  await page.waitForFunction(()=>document.querySelector('#volume-value').textContent==='0');
  // Signed dB values, including the minimum, must agree in both readouts.
  for(const n of [-10,-4,-3,0,10]){receiver.volume_db=n;await refresh();await expectLevel(n)}
  receiver.volume_db=0;await refresh();
  const box=await page.locator('#volume-control').boundingBox();
  const drag=async()=>{await page.mouse.move(box.x+box.width-2,box.y+box.height/2);await page.mouse.down()};
  await drag();await expectLevel(7);assert.equal(commands.length,0);
  await refresh();await expectLevel(7); // Polling must not overwrite an active drag.
  await page.mouse.up();
  await page.waitForFunction(()=>!volumeSending);
  assert.equal(commands.at(-1),'Y110');
  await refresh();await expectLevel(7); // The queued command has not reached the receiver yet.
  receiver.volume_db=7;await refresh();await expectLevel(7);
  // When the physical knob changes later, both readouts follow the receiver again.
  receiver.volume_db=-5;await refresh();await expectLevel(-5);
  // A muted drag previews the new level; cancellation restores MUTE without a command.
  receiver.muted=true;receiver.volume_db=0;await refresh();
  const before=commands.length;
  await drag();await expectLevel(7);
  await page.dispatchEvent('#volume-control','pointercancel');await page.mouse.up();
  assert.deepEqual(await readouts(),{value:'MUTE',top:'MUTE',aria:'Muted'});
  assert.equal(commands.length,before);
  await drag();await expectLevel(7);await page.mouse.up();
  await page.waitForFunction(()=>!volumeSending);
  await refresh();await expectLevel(7);
  receiver.muted=false;receiver.volume_db=7;await refresh();
  // Rapid clicks accumulate from the visible target, with only one request in flight.
  receiver.volume_db=0;await refresh();let release;
  gate=new Promise(resolve=>{release=resolve});const start=commands.length;
  await page.evaluate(()=>{changeVolume(1);changeVolume(1);changeVolume(1)});
  await expectLevel(3);
  await page.waitForFunction(()=>volumeSending);
  gate=null;release();await page.waitForFunction(()=>!volumeSending);
  assert.deepEqual(commands.slice(start),['Y50','Y70']);
  receiver.volume_db=3;await refresh();await expectLevel(3);
  // Returning to the old level still needs a command when readback is lagging.
  await page.evaluate(()=>changeVolume(1));await page.waitForFunction(()=>!volumeSending);
  await page.evaluate(()=>changeVolume(-1));await page.waitForFunction(()=>!volumeSending);
  assert.equal(commands.at(-1),'Y70');await expectLevel(3);
  // Mute/unmute keep the previous selected level rather than the receiver's muted zero.
  await page.click('#mute');await page.waitForFunction(()=>!volumeSending);
  receiver.muted=true;receiver.volume_db=0;await refresh();
  assert.equal((await readouts()).value,'MUTE');
  await page.click('#mute');await page.waitForFunction(()=>!volumeSending);
  assert.equal(commands.at(-1),'Y70');await expectLevel(3);
  receiver.muted=false;receiver.volume_db=3;await refresh();
  // A rejected request reverts immediately; an accepted but unapplied one expires.
  fail=true;await page.click('[data-vol="1"]');await page.waitForFunction(()=>!volumeSending);
  await expectLevel(3);assert.match(await page.locator('#status-message').textContent(),/Command failed/);
  fail=false;slow=true;await page.click('[data-vol="1"]');
  await page.waitForFunction(()=>!volumeSending);await expectLevel(3);
  assert.match(await page.locator('#status-message').textContent(),/Command failed/);
  slow=false;await page.click('[data-vol="1"]');await page.waitForFunction(()=>!volumeSending);
  await expectLevel(4);
  await page.waitForFunction(()=>document.querySelector('#volume-value').textContent==='3');
  await expectLevel(3);assert.match(await page.locator('#status-message').textContent(),/not confirmed/);
  // Negative protocol values must avoid Y0, which means mute.
  for(const [n,command] of [[-10,'Y-100'],[-4,'Y-40'],[-3,'Y10']]){
   await page.evaluate(n=>setVolume(n),n);await page.waitForFunction(()=>!volumeSending);
   assert.equal(commands.at(-1),command);receiver.volume_db=n;await refresh();await expectLevel(n);
  }
  await page.screenshot({path:'/tmp/tef-volume-fixed-desktop.png'});
  await page.setViewportSize({width:390,height:844});
  await page.screenshot({path:'/tmp/tef-volume-fixed-mobile.png'});
  await expectLevel(-3);
  assert.deepEqual(errors,[]);
  console.log('PASS: volume readouts, drag/mute, stale status, rapid clicks, errors, timeout and negative dB');
 }finally{await browser.close()}
})().catch(error=>{console.error(error);process.exit(1)});
