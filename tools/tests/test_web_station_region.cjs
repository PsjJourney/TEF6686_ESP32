// Mock receiver only: no physical device writes. NODE_PATH points to Playwright.
const {chromium}=require('playwright');
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');

(async()=>{
 const browser=await chromium.launch({executablePath:process.env.CHROME||'/Applications/Google Chrome.app/Contents/MacOS/Google Chrome',headless:true});
 try{
  const page=await browser.newPage({viewport:{width:1280,height:900}});
  const errors=[],writes=[];page.on('pageerror',e=>errors.push(e.message));
  const catalog=JSON.parse(fs.readFileSync(path.join(__dirname,'../../data/stations/jiangzhehu.json'),'utf8'));
  const suzhou=JSON.stringify(['江苏','苏州市']),shanghai=JSON.stringify(['上海']);
  const receiver={band:'FM',freq_hz:102800000,freq_khz:102800,volume_db:0,volume_min:-10,volume_max:10,
   demod:0,bw_am_choices:'',bw_am_label:'3',signal:40,usn:10,bandwidth:0,fine_hz:0,
   station_region:suzhou,station_region_ready:true};
  let saveMode='ok',saveGate=null,statusGate=null,statusHeld=false;
  await page.addInitScript(()=>{
   const original=window.setTimeout;
   window.setTimeout=(fn,ms,...args)=>original(fn,ms===8000?(window.regionTimeoutMs||8000):ms,...args);
   localStorage.setItem('tef-scan-region',JSON.stringify(['上海']));
  });
  await page.route('**/*',async route=>{
   const req=route.request(),u=new URL(req.url());
   if(u.pathname==='/remote')return route.fulfill({contentType:'text/html',body:fs.readFileSync(path.join(__dirname,'../../src/webremote_ui.html'),'utf8')});
   if(u.pathname==='/api/status'){
    const snapshot={...receiver};
    if(statusGate){const gate=statusGate;statusGate=null;statusHeld=true;await gate}
    return route.fulfill({json:snapshot});
   }
   if(u.pathname==='/api/station-catalog')return route.fulfill({json:catalog});
   if(req.method()==='POST')writes.push(u.pathname);
   if(u.pathname==='/api/station-region'){
    const region=new URLSearchParams(req.postData()).get('region');
    if(saveGate)await saveGate;
    if(saveMode==='timeout'){await new Promise(r=>setTimeout(r,200));return route.abort()}
    if(saveMode==='fail')return route.fulfill({status:503,json:{ok:false,error:'写入失败'}});
    if(saveMode==='invalid')return route.fulfill({json:{ok:true,region:'wrong'}});
    receiver.station_region=region;
    if(saveMode==='lost')return route.abort();
    return route.fulfill({json:{ok:true,region}});
   }
   return route.fulfill({json:[]});
  });
  const refresh=async()=>page.evaluate(()=>poll());
  const waitSave=async()=>page.waitForFunction(()=>!stationRegionSaving);
  const select=async region=>page.selectOption('#tune-region',region);
  const save=async()=>{await page.click('#tune-region-save');await waitSave()};
  await page.goto('http://radio.test/remote');
  await page.waitForFunction(()=>online&&stationCatalog!==null);
  await page.click('[data-tab="tune"]');
  assert.equal(await page.inputValue('#tune-region'),suzhou); // Device wins over browser storage.
  assert.equal(await page.locator('#station-name').textContent(),'台库候选 · 苏州都市音乐广播');
  assert(await page.locator('#tune-region-save').isDisabled());
  assert.match(await page.locator('#tune-region-status').textContent(),/苏州市/);
  await select(shanghai);
  assert.equal(await page.inputValue('#scan-region'),shanghai);
  assert.match(await page.locator('#tune-region-status').textContent(),/未保存.*苏州市/);
  await refresh();
  assert.equal(await page.inputValue('#tune-region'),shanghai); // Polls preserve unsaved preview.
  assert.deepEqual(writes,[]);
  let releaseSave;
  saveGate=new Promise(r=>{releaseSave=r});
  await page.click('#tune-region-save');
  assert(await page.locator('#tune-region').isDisabled());
  assert(await page.locator('#scan-region-save').isDisabled());
  releaseSave();saveGate=null;await waitSave();
  assert.equal(receiver.station_region,shanghai);
  assert(await page.locator('#tune-region-save').isDisabled());
  assert.match(await page.locator('#scan-region-status').textContent(),/机身地区：上海/);

  await page.reload();await page.waitForFunction(()=>online&&stationCatalog!==null);
  await page.click('[data-tab="tune"]');
  assert.equal(await page.inputValue('#tune-region'),shanghai);
  await select(suzhou);
  for(const mode of ['fail','invalid','timeout']){
   await page.evaluate(mode=>{window.regionTimeoutMs=mode==='timeout'?80:8000},mode);
   saveMode=mode;await save();
   assert.match(await page.locator('#tune-region-status').textContent(),/保存未确认/);
   assert.equal(await page.inputValue('#tune-region'),suzhou);
   assert.equal(receiver.station_region,shanghai);
   assert(!(await page.locator('#tune-region-save').isDisabled()));
  }
  await page.evaluate(()=>{window.regionTimeoutMs=8000});
  saveMode='lost';await save();await refresh();
  await page.waitForFunction(()=>!stationRegionDirty);
  assert.equal(receiver.station_region,suzhou);
  assert.match(await page.locator('#tune-region-status').textContent(),/机身地区：江苏 · 苏州市/);

  // An old poll finishing after a successful save must not restore the former region.
  let releaseStatus;
  statusGate=new Promise(r=>{releaseStatus=r});
  await page.evaluate(()=>{window.stalePoll=poll()});
  for(let i=0;i<100&&!statusHeld;i++)await new Promise(r=>setTimeout(r,10));
  assert(statusHeld);
  await select(shanghai);saveMode='ok';await save();
  releaseStatus();await page.evaluate(()=>window.stalePoll);
  assert.equal(await page.inputValue('#tune-region'),shanghai);
  assert.equal(await page.evaluate(()=>deviceStationRegion),shanghai);

  // Another browser changing the saved setting is reflected when no preview is pending.
  receiver.station_region=suzhou;await refresh();
  assert.equal(await page.inputValue('#tune-region'),suzhou);
  assert.equal(await page.inputValue('#scan-region'),suzhou);
  await select(shanghai);receiver.station_region_ready=false;await refresh();
  assert(await page.locator('#tune-region-save').isDisabled());
  assert.match(await page.locator('#tune-region-status').textContent(),/存储不可用/);
  receiver.station_region_ready=true;await refresh();
  await select('');await save();assert.equal(receiver.station_region,'');
  await page.setViewportSize({width:390,height:844});
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await page.screenshot({path:'/tmp/tef-device-region-mobile.png'});
  assert(writes.length>0&&writes.every(p=>p==='/api/station-region'));
  assert.deepEqual(errors,[]);
  console.log('PASS: device region overrides, explicit saves, restart, failures, lost response, stale polls, unavailable storage and mobile layout');
 }finally{await browser.close()}
})().catch(error=>{console.error(error);process.exit(1)});
