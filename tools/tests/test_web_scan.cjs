// NODE_PATH points to a Playwright install. All radio requests are mocked.
const {chromium}=require('playwright');
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');

(async()=>{
 const browser=await chromium.launch({executablePath:process.env.CHROME||'/Applications/Google Chrome.app/Contents/MacOS/Google Chrome',headless:true});
 try{
  const page=await browser.newPage({viewport:{width:1280,height:900}});
  const errors=[];page.on('pageerror',e=>errors.push(e.message));
  const catalog=JSON.parse(fs.readFileSync(path.join(__dirname,'../../data/stations/jiangzhehu.json'),'utf8'));
  // A station name must remain text even when it contains markup.
  catalog.stations.push({...catalog.stations[0],id:'test-markup',freq_hz:103700000,
   name:'<b>中文台</b>',province:'浙江',city:'杭州市',district:''});
  const receiver={band:'FM',freq_hz:101100000,freq_khz:101100,volume_db:0,volume_min:-10,volume_max:10,
   demod:0,bw_am_choices:'',bw_am_label:'3',signal:40,usn:10,bandwidth:0,fine_hz:0};
  let catalogRequests=0,catalogMode='ok',catalogGate=null,scan=null;
  const commands=[],writes=[];
  await page.route('**/*',async route=>{
   const req=route.request(),u=new URL(req.url());
   if(u.pathname==='/remote')return route.fulfill({contentType:'text/html',body:fs.readFileSync(path.join(__dirname,'../../src/webremote_ui.html'),'utf8')});
   if(u.pathname==='/api/status')return route.fulfill({json:receiver});
   if(u.pathname==='/api/station-catalog'){
    catalogRequests++;if(catalogGate)await catalogGate;
    if(catalogMode==='fail')return route.fulfill({status:503,json:{error:'unavailable'}});
    if(catalogMode==='invalid')return route.fulfill({json:{schema_version:1,sources:[],stations:[{}]}});
    return route.fulfill({json:catalog});
   }
   if(u.pathname==='/api/scan'){
    if(req.method()==='POST'){
     const form=Object.fromEntries(new URLSearchParams(req.postData()));
     if(!form.stop){
      const points=[];
      for(let f=+form.start;f<=+form.end;f+=+form.step)points.push([f,[101100,103700,105200,1000].includes(f)?600:100]);
      scan={active:false,done:points.length,total:points.length,points};
     }
     return route.fulfill({json:{ok:true}});
    }
    return route.fulfill({json:scan});
   }
   if(u.pathname==='/api/cmd'){
    commands.push(new URLSearchParams(req.postData()).get('cmd'));return route.fulfill({json:{ok:true}});
   }
   if(req.method()==='POST')writes.push(u.pathname);
   return route.fulfill({json:[]});
  });
  const card=f=>page.locator(`.found-item[data-freq="${f}"]`);
  const scanNow=async()=>{
   await page.click('#scan-start');
   await page.waitForFunction(()=>sweep&&sweep.rssi.length&&!sweepRun);
   assert(!(await page.locator('#status-message').textContent()).includes('Scan failed'));
  };
  const ready=async()=>page.waitForFunction(()=>online);
  // Scan completion does not wait for the catalog, and both readers share one request.
  let release;catalogGate=new Promise(resolve=>{release=resolve});
  await page.goto('http://radio.test/remote');await ready();
  await scanNow();
  assert.match(await card(103700).textContent(),/台库加载中/);
  await page.evaluate(()=>{window.catalogRead=loadStationCatalog()});
  assert.equal(catalogRequests,1);
  release();catalogGate=null;
  await page.waitForFunction(()=>stationCatalog!==null);
  await page.evaluate(()=>window.catalogRead);
  assert.match(await card(103700).textContent(),/泰州新闻综合广播/);
  assert.match(await card(103700).textContent(),/Love Radio/);
  assert.match(await card(103700).textContent(),/<b>中文台<\/b>/);
  assert.equal(await card(103700).locator('.found-stations b').count(),0);
  // Region changes affect labels, never hide signals or write presets.
  const count=await page.locator('.found-item').count();
  await page.selectOption('#scan-region',JSON.stringify(['江苏','泰州市']));
  assert.match(await card(103700).textContent(),/泰州新闻综合广播/);
  assert(!(await card(103700).textContent()).includes('Love Radio'));
  assert.equal(await page.locator('.found-item').count(),count);
  await page.selectOption('#scan-region',JSON.stringify(['江苏','苏州市']));
  assert.match(await card(101100).textContent(),/江苏交通广播网/);
  assert.match(await card(101100).textContent(),/1 种台名/); // Repeater records share one name.
  assert.match(await card(103700).textContent(),/当前地区台库无匹配/);
  assert.equal(await page.evaluate(()=>scanStationCandidates(101200).length),0); // No nearest-frequency guesses.
  await card(101100).locator('.found-stations').click();
  await page.waitForFunction(()=>!sweepRun);assert.equal(commands.at(-1),'T101100');
  assert.deepEqual(writes,[]);
  // Scan metadata survives tuning to another band; it is not relabeled as AM.
  receiver.band='MW';receiver.freq_khz=1000;receiver.freq_hz=1000000;
  await page.evaluate(()=>poll());
  assert.match(await card(101100).textContent(),/101\.10 MHz/);
  await scanNow();
  assert.match(await card(1000).textContent(),/1000 kHz/);
  assert.equal(await card(1000).locator('.found-stations').textContent(),'');
  assert.equal(catalogRequests,1);
  // A reload restores the region, and a failed/malformed catalog never fails the sweep.
  receiver.band='FM';receiver.freq_khz=101100;receiver.freq_hz=101100000;
  catalogMode='fail';await page.reload();await ready();
  await page.waitForFunction(()=>scanCatalogError);
  assert.equal(await page.evaluate(()=>sweep),null);
  assert.match(await page.locator('#tune-catalog-note').textContent(),/调谐仍可使用/);
  const failedRequests=catalogRequests;
  await page.evaluate(async()=>{await poll();await poll()});
  assert.equal(catalogRequests,failedRequests); // No request storm on regular status polling.
  assert.equal(await page.evaluate(()=>online),true);
  await scanNow();
  await page.waitForFunction(()=>scanCatalogError);
  assert.match(await card(101100).textContent(),/台库未加载/);
  assert.match(await page.locator('#scan-catalog-note').textContent(),/扫描结果仍可使用/);
  catalogMode='invalid';await page.click('#scan-catalog-load');
  await page.waitForFunction(()=>scanCatalogError&&!document.querySelector('#scan-catalog-load').disabled);
  assert.equal(await page.evaluate(()=>stationCatalog),null);
  catalogMode='ok';await page.click('#tune-catalog-load');
  await page.waitForFunction(()=>stationCatalog!==null);
  assert.equal(await page.inputValue('#scan-region'),JSON.stringify(['江苏','苏州市']));
  assert.match(await card(101100).textContent(),/江苏交通广播网/);
  // The Memory dialog reuses the loaded catalog and retains its own independent filter.
  const requests=catalogRequests;
  await page.click('#catalog-open');await page.locator('#catalog-dialog[open]').waitFor();
  assert.equal(catalogRequests,requests);
  assert.equal(await page.inputValue('#catalog-province'),'');
  await page.click('#catalog-close');
  // Ordinary tuning loads the catalog without a scan and restores both region selectors.
  await page.reload();await ready();
  await page.waitForFunction(()=>stationCatalog!==null);
  assert.equal(await page.evaluate(()=>sweep),null);
  const station=page.locator('#station-name');
  assert.equal(await station.textContent(),'台库候选 · 江苏交通广播网');
  assert.equal(await page.inputValue('#tune-region'),JSON.stringify(['江苏','苏州市']));
  const refresh=async changes=>{Object.assign(receiver,changes);await page.evaluate(()=>poll())};
  await refresh({freq_khz:102800,freq_hz:102800000});
  assert.equal(await station.textContent(),'台库候选 · 苏州都市音乐广播');
  await refresh({local_name:'我的中文台',ps:'RDS NAME'});
  assert.equal(await station.textContent(),'本地 · 我的中文台');
  await refresh({local_name:''});assert.equal(await station.textContent(),'RDS NAME');
  assert(!(await station.getAttribute('class')).includes('catalog-name'));
  await refresh({ps:'   ',rt:'节目文字'});
  assert.equal(await station.textContent(),'台库候选 · 苏州都市音乐广播');
  await refresh({freq_khz:101200,freq_hz:101200000});
  assert.equal(await station.textContent(),'节目文字'); // Clear a stale match immediately.
  await refresh({rt:''});assert.equal(await station.textContent(),'—');
  await refresh({freq_khz:101100,freq_hz:101100010}); // Fine tuning must not match by rounded kHz.
  assert.equal(await station.textContent(),'—');
  await refresh({freq_khz:103700,freq_hz:103700000});
  await page.selectOption('#tune-region','');
  assert.equal(await page.inputValue('#scan-region'),'');
  assert.match(await station.textContent(),/3 种台名/);
  for(const name of ['Love Radio','泰州新闻综合广播','<b>中文台</b>'])assert((await station.textContent()).includes(name));
  assert.equal(await station.locator('b').count(),0);
  await page.selectOption('#tune-region',JSON.stringify(['上海']));
  assert.equal(await station.textContent(),'台库候选 · Love Radio');
  await refresh({band:'AIR'});assert.equal(await station.textContent(),'—');
  await refresh({band:'MW'});assert.equal(await station.textContent(),'—');
  await refresh({band:'FM'});assert.equal(await station.textContent(),'台库候选 · Love Radio');
  // Phone Tune controls work without visiting Scope, including a long candidate list.
  await page.setViewportSize({width:390,height:844});
  await page.click('[data-tab="tune"]');
  await page.selectOption('#tune-region','');
  assert.match(await station.textContent(),/3 种台名/);
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await page.screenshot({path:'/tmp/tef-tune-catalog-mobile.png'});
  await page.selectOption('#tune-region',JSON.stringify(['江苏','苏州市']));
  await refresh({freq_khz:101100,freq_hz:101100000});
  await page.setViewportSize({width:1280,height:900});
  await scanNow();
  await page.screenshot({path:'/tmp/tef-scan-catalog-desktop.png'});
  await page.setViewportSize({width:390,height:844});
  await page.click('[data-tab="scope"]');
  await card(101100).scrollIntoViewIfNeeded();
  assert(await card(101100).isVisible());
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await page.screenshot({path:'/tmp/tef-scan-catalog-mobile.png'});
  assert.deepEqual(errors,[]);
  console.log('PASS: scan and ordinary tuning, name priority, Chinese candidates, regions, ambiguity, exact frequency, shared loading, retries, persistence, band changes and mobile layout');
 }finally{await browser.close()}
})().catch(error=>{console.error(error);process.exit(1)});
