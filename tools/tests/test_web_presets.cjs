// Run with NODE_PATH pointing to a Playwright install; uses local Chrome and mocked HTTP.
const {chromium}=require('playwright');
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
(async()=>{
const browser=await chromium.launch({executablePath:process.env.CHROME||'/Applications/Google Chrome.app/Contents/MacOS/Google Chrome',headless:true});
try{
 const page=await browser.newPage({viewport:{width:390,height:844},isMobile:true,hasTouch:true});
 const errors=[];page.on('pageerror',e=>errors.push(e.message));
 let slots=Array.from({length:99},(_,n)=>({n,occupied:false,revision:n+1,band:'FM',freq_hz:0,freq_khz:0,demod:255,fine:0,bw:0,stereo:true,pi:'',ps:'',name:''}));
 slots[0]={...slots[0],occupied:true,freq_hz:99800000,freq_khz:99800,ps:'RDS',name:'上海交通广播'};
 let failSave=false, conflict=false, loseResponse=false, failCatalog=false, posts=[];
 let failSlot=-1, conflictSlot=-1, loseSlot=-1, failRead=false, invalidReply=false, postGate=null;
 const catalog=JSON.parse(fs.readFileSync(path.join(__dirname,'../../data/stations/jiangzhehu.json'),'utf8'));
 const status={band:'FM',freq_hz:99800000,freq_khz:99800,ps:'RDS',volume_db:0,volume_min:-10,volume_max:10,
   memorypos:0,demod:0,bw_set:0,bw_am_choices:'',bw_am_label:'3',wifi_active:true,wifi_ip:'192.0.2.1',
   signal:40,usn:10,bandwidth:0,stereo:'stereo',fine_hz:0,decode_details:'',clock:'12:00',utc_offset:'+08:00'};
 const options={name_characters:16,bands:[{band:'FM',min_hz:65000000,max_hz:108000000},{band:'OIRT',min_hz:65000000,max_hz:74000000},
   {band:'LW',min_hz:5000,max_hz:513000},{band:'MW',min_hz:522000,max_hz:1791000},{band:'SW',min_hz:1700000,max_hz:32766000},{band:'AIR',min_hz:108000000,max_hz:327100000}]};
 await page.route('**/*',async route=>{
   const req=route.request(),u=new URL(req.url());
   const json=(data,status=200)=>route.fulfill({status,contentType:'application/json',body:JSON.stringify(data)});
   if(u.pathname==='/remote')return route.fulfill({contentType:'text/html',body:fs.readFileSync(path.join(__dirname,'../../src/webremote_ui.html'),'utf8')});
   if(u.pathname==='/api/status')return json(status);
   if(u.pathname==='/api/preset-options')return json(options);
   if(u.pathname==='/api/station-catalog')return failCatalog?json({error:'unavailable'},503):json(catalog);
   if(u.pathname==='/api/presets'&&req.method()==='GET')return failRead?json({ok:false,error:'读取失败'},503):json(slots);
   if(u.pathname==='/api/presets'&&req.method()==='POST'){
     const form=Object.fromEntries(new URLSearchParams(req.postData()));posts.push(form);
     if(postGate)await postGate;
     if(failSave||+form.n===failSlot)return json({ok:false,error:'未能保存，原台表保持不变'},507);
     if(conflict||+form.n===conflictSlot||+form.revision!==slots[form.n].revision)return json({ok:false,error:'此槽位已被修改，请刷新台表后重新编辑'},409);
     const n=+form.n;
     slots[n]=form.action==='delete'?{...slots[n],occupied:false,freq_hz:0,name:'',revision:slots[n].revision+1}:
       {...slots[n],occupied:true,name:form.name,band:form.band,freq_hz:+form.freq_hz,revision:slots[n].revision+1};
     if(loseResponse||n===loseSlot)return route.abort('failed');
     if(invalidReply)return json({ok:true});
     return json({ok:true,preset:slots[n]});
   }
   if(u.pathname==='/api/cmd'){posts.push(Object.fromEntries(new URLSearchParams(req.postData())));return json({ok:true})}
   return route.fulfill({status:404,body:''});
 });
 await page.goto('http://radio.test/remote#memory');
 await page.locator('#memory-list li').waitFor();
 assert.equal(await page.locator('#memory-count').textContent(),'1 / 99');
 // Add slot 99, save Unicode, and survive a page reload.
 await page.click('#memory-new');await page.locator('#memory-dialog[open]').waitFor();
 assert.equal(await page.locator('#memory-slot option').count(),99);
 await page.selectOption('#memory-slot','98');await page.fill('#memory-frequency','101.7');await page.fill('#memory-name','中央人民广播电台');
 await page.click('#memory-save');await page.locator('#memory-dialog').waitFor({state:'hidden'});
 assert.equal(slots[98].name,'中央人民广播电台');assert.equal(slots[98].freq_hz,101700000);
 assert(posts.every(p=>!p.cmd)); // Editing must not tune the radio.
 await page.reload();await page.locator('#memory-list li').nth(1).waitFor();
 assert((await page.locator('#memory-list').textContent()).includes('中央人民广播电台'));
 // A failed save keeps the dialog/draft and does not change the displayed record.
 await page.getByTitle('编辑第 99 台',{exact:true}).click();await page.fill('#memory-name','保存失败保留草稿');
 failSave=true;await page.click('#memory-save');await page.locator('#memory-error').filter({hasText:'未能保存'}).waitFor();
 assert.equal(await page.inputValue('#memory-name'),'保存失败保留草稿');assert.equal(slots[98].name,'中央人民广播电台');
 assert(await page.locator('#memory-dialog').isVisible());failSave=false;
 // A stale revision must be surfaced, not silently overwrite another page's changes.
 conflict=true;await page.click('#memory-save');await page.locator('#memory-error').filter({hasText:'已被修改'}).waitFor();
 assert.equal(await page.inputValue('#memory-name'),'保存失败保留草稿');conflict=false;
 await page.click('#memory-cancel');
 // Names are text, never HTML; frequency/name validation stays inside the editor.
 await page.getByTitle('编辑第 99 台',{exact:true}).click();await page.fill('#memory-name','<b>中文台</b>');await page.click('#memory-save');
 await page.locator('#memory-dialog').waitFor({state:'hidden'});
 assert.equal(await page.locator('#memory-list b').count(),0);
 assert((await page.locator('#memory-list').textContent()).includes('<b>中文台</b>'));
 await page.getByTitle('编辑第 99 台',{exact:true}).click();
 await page.fill('#memory-name','一二三四五六七八九十一二三四五六七');
 const count=posts.length;await page.click('#memory-save');await page.locator('#memory-error').filter({hasText:'最多16'}).waitFor();assert.equal(posts.length,count);
 await page.fill('#memory-name','广播');await page.fill('#memory-frequency','bad');await page.click('#memory-save');
 await page.locator('#memory-error').filter({hasText:'有效频率'}).waitFor();assert.equal(posts.length,count);
 await page.click('#memory-cancel');
 // Lost response: show ambiguity and retain draft, then a refresh recovers the committed record.
 await page.getByTitle('编辑第 99 台',{exact:true}).click();await page.fill('#memory-name','回应丢失');loseResponse=true;
 await page.click('#memory-save');await page.locator('#memory-error').filter({hasText:'无法确认'}).waitFor();
 assert.equal(await page.inputValue('#memory-name'),'回应丢失');loseResponse=false;await page.click('#memory-cancel');await page.click('#memory-refresh');
 await page.locator('.mem-name').filter({hasText:'回应丢失'}).waitFor();
 // Deletion uses an acknowledged write, and clears the name along with the occupied slot.
 page.once('dialog',d=>d.accept());await page.getByTitle('删除第 99 台',{exact:true}).click();
 await page.waitForFunction(()=>document.querySelector('#memory-count').textContent==='1 / 99');assert.equal(slots[98].name,'');
 // Replacing an occupied slot needs confirmation; MW input is interpreted in kHz.
 await page.click('#memory-new');await page.locator('#memory-dialog[open]').waitFor();
 await page.selectOption('#memory-slot','0');await page.fill('#memory-frequency','101.7');
 const beforeReplace=posts.length;page.once('dialog',d=>d.dismiss());await page.click('#memory-save');
 assert.equal(posts.length,beforeReplace);assert.equal(slots[0].name,'上海交通广播');
 await page.selectOption('#memory-slot','1');await page.selectOption('#memory-band','MW');
 assert.equal(await page.locator('#memory-unit').textContent(),'kHz');
 await page.fill('#memory-frequency','1008');await page.fill('#memory-name','中波电台');await page.click('#memory-save');
 await page.locator('#memory-dialog').waitFor({state:'hidden'});
 assert.equal(slots[1].freq_hz,1008000);assert.equal(slots[1].band,'MW');
 // Catalog is separate from slots; failed fetch can retry, filters are geographic,
 // selection only pre-fills the existing editor and uses its checked save transaction.
 failCatalog=true;await page.click('#catalog-open');
 await page.waitForFunction(()=>!document.querySelector('#catalog-open').disabled);
 assert(!(await page.locator('#catalog-dialog').isVisible()));
 failCatalog=false;await page.click('#catalog-open');await page.locator('#catalog-dialog[open]').waitFor();
 assert.equal(await page.locator('#catalog-list li').count(),40);
 const firstPage=await page.locator('#catalog-list li').first().textContent();
 await page.click('#catalog-next');assert.notEqual(await page.locator('#catalog-list li').first().textContent(),firstPage);
 await page.selectOption('#catalog-province','江苏');await page.selectOption('#catalog-city','苏州市');
 assert((await page.locator('#catalog-list').textContent()).includes('苏州市'));
 assert(!(await page.locator('#catalog-list').textContent()).includes('南京市'));
 await page.selectOption('#catalog-province','上海');await page.fill('#catalog-search','103.7');
 assert.equal(await page.locator('#catalog-list li').count(),1);
 assert((await page.locator('#catalog-list').textContent()).includes('Love Radio'));
 assert((await page.locator('#catalog-list').textContent()).includes('待核验'));
 const beforeCatalog=posts.length;
 await page.locator('#catalog-list button').click();await page.locator('#memory-dialog[open]').waitFor();
 assert.equal(posts.length,beforeCatalog);
 assert.equal(await page.inputValue('#memory-frequency'),'103.7');
 assert.equal(await page.inputValue('#memory-name'),'Love Radio');
 assert((await page.locator('#memory-source').textContent()).includes('待核验'));
 await page.selectOption('#memory-slot','98');
 failSave=true;await page.click('#memory-save');await page.locator('#memory-error').filter({hasText:'未能保存'}).waitFor();
 assert.equal(await page.inputValue('#memory-name'),'Love Radio');assert(!slots[98].occupied);
 failSave=false;await page.click('#memory-save');await page.locator('#memory-dialog').waitFor({state:'hidden'});
 assert.equal(slots[98].freq_hz,103700000);assert.equal(slots[98].name,'Love Radio');
 assert(posts.slice(beforeCatalog).every(p=>!p.cmd));assert.equal(slots[0].name,'上海交通广播');
 // Export only the selected region/query, with source and pending-verification status.
 const downloaded=page.waitForEvent('download');await page.click('#catalog-export');
 const download=await downloaded;const csv=fs.readFileSync(await download.path(),'utf8');
 assert(csv.startsWith('\ufeff'));assert(csv.includes('103.7'));assert(csv.includes('待核验'));assert(csv.includes('oldid=96080276'));
 assert.equal(csv.split('\r\n').length,2);
 await page.screenshot({path:'/tmp/tef-catalog-mobile.png'});
 const catalogBox=await page.locator('#catalog-dialog').boundingBox();assert(catalogBox.x>=0&&catalogBox.x+catalogBox.width<=390);
 await page.click('#catalog-close');status.local_name='Love Radio';
 await page.reload();await page.locator('.mem-name').filter({hasText:'Love Radio'}).waitFor();
 await page.waitForFunction(()=>document.querySelector('#station-name').textContent==='本地 · Love Radio');
 // Browser layout at phone and desktop sizes.
 await page.click('#memory-new');await page.locator('#memory-dialog[open]').waitFor();
 await page.fill('#memory-frequency','101.7');await page.fill('#memory-name','中央人民广播电台');
 const box=await page.locator('#memory-dialog').boundingBox();assert(box.x>=0&&box.x+box.width<=390);
 await page.screenshot({path:process.env.PRESET_SCREENSHOT||'/tmp/tef-preset-mobile.png'});
 await page.setViewportSize({width:1280,height:800});
 const desktop=await page.locator('#memory-dialog').boundingBox();assert(desktop.x>=0&&desktop.x+desktop.width<=1280);
 await page.click('#memory-cancel');
 // Batch selection survives pagination/filter changes and fills only free slots.
 await page.click('#catalog-open');await page.locator('#catalog-list li').first().waitFor();
 await page.locator('#catalog-list input').nth(0).check();
 await page.click('#catalog-next');await page.locator('#catalog-list input').nth(0).check();
 await page.selectOption('#catalog-province','上海');await page.fill('#catalog-search','103.7');
 await page.click('#catalog-select-filtered');
 assert.equal(await page.locator('#catalog-selected').textContent(),'已选 3 条（当前筛选 1 条）');
 await page.fill('#catalog-search','不存在的电台');
 assert.equal(await page.locator('#catalog-selected').textContent(),'已选 3 条（当前筛选 0 条）');
 assert(await page.locator('#catalog-select-filtered').isDisabled());
 const kept=JSON.stringify([slots[0],slots[1],slots[98]]),batchStart=posts.length;
 let release;postGate=new Promise(resolve=>{release=resolve});
 await page.click('#catalog-save-selected');
 await page.waitForFunction(()=>document.querySelector('#batch-progress').textContent.includes('正在保存'));
 // Guard duplicate submissions, single edits, auto-scan and Escape while writing.
 assert(await page.locator('#batch-close').isDisabled());assert(await page.locator('#autoscan').isDisabled());
 await page.keyboard.press('Escape');assert(await page.locator('#batch-dialog').isVisible());
 await page.evaluate(()=>{batchMemory('save');openMemory();autoScan()});
 assert(!(await page.locator('#memory-dialog').isVisible()));
 release();postGate=null;
 await page.locator('#batch-progress').filter({hasText:'已完成 3 / 3 条'}).waitFor();
 assert.deepEqual(posts.slice(batchStart).map(p=>+p.n),[2,3,4]);
 const selectedRecords=[catalog.stations[0],catalog.stations[40],catalog.stations.find(r=>r.province==='上海'&&r.freq_hz===103700000)];
 for(let i=0;i<3;i++){assert.equal(slots[i+2].name,selectedRecords[i].name);assert.equal(slots[i+2].freq_hz,selectedRecords[i].freq_hz)}
 assert.equal(JSON.stringify([slots[0],slots[1],slots[98]]),kept);
 assert.equal(await page.locator('#catalog-selected').textContent(),'已选 0 条（当前筛选 0 条）');
 await page.click('#batch-close');
 // Capacity/range checks reject the whole selection before writing anything.
 await page.selectOption('#catalog-province','');await page.fill('#catalog-search','');await page.click('#catalog-select-filtered');
 const fullCount=posts.length;await page.click('#catalog-save-selected');
 await page.locator('#batch-error').filter({hasText:'空间不足'}).waitFor();assert.equal(posts.length,fullCount);
 assert((await page.locator('#catalog-selected').textContent()).includes('已选 336 条'));
 await page.click('#batch-close');await page.click('#catalog-select-none');
 await page.selectOption('#catalog-province','上海');await page.fill('#catalog-search','103.7');await page.click('#catalog-select-filtered');
 options.bands[0].max_hz=100000000;
 await page.click('#catalog-save-selected');await page.locator('#batch-error').filter({hasText:'超出设备当前波段范围'}).waitFor();
 assert.equal(posts.length,fullCount);options.bands[0].max_hz=108000000;await page.click('#batch-close');
 await page.click('#catalog-select-none');await page.fill('#catalog-search','');
 for(let i=0;i<3;i++)await page.locator('#catalog-list input').nth(i).check();
 // Storage error on the second item stops the queue, preserving the first success.
 failSlot=6;const partialStart=posts.length;await page.click('#catalog-save-selected');
 await page.locator('#batch-progress').filter({hasText:'已完成 1 条，失败 1 条，未执行 1 条'}).waitFor();
 assert.deepEqual(posts.slice(partialStart).map(p=>+p.n),[5,6]);assert(slots[5].occupied);assert(!slots[6].occupied&&!slots[7].occupied);
 assert((await page.locator('#catalog-selected').textContent()).includes('已选 2 条'));
 await page.click('#batch-close');failSlot=-1;
 await page.click('#catalog-save-selected');await page.locator('#batch-progress').filter({hasText:'已完成 2 / 2 条'}).waitFor();
 await page.click('#batch-close');
 // Lost response: never blindly retry. Readback resolves the exact slot and removes
 // that item from selection without creating a duplicate in the next free slot.
 for(let i=3;i<5;i++)await page.locator('#catalog-list input').nth(i).check();
 loseSlot=8;const lostStart=posts.length;await page.click('#catalog-save-selected');
 await page.locator('#batch-progress').filter({hasText:'已完成 0 条，结果待核对 1 条，未执行 1 条'}).waitFor();
 assert(slots[8].occupied);assert(!slots[9].occupied);
 await page.click('#batch-close');await page.click('#catalog-save-selected');
 await page.locator('#batch-error').filter({hasText:'上次操作结果尚未确认'}).waitFor();assert.equal(posts.length,lostStart+1);
 failRead=true;await page.click('#batch-refresh');await page.locator('#batch-error').filter({hasText:'核对未完成'}).waitFor();
 assert(await page.locator('#batch-refresh').isVisible());failRead=false;loseSlot=-1;
 await page.click('#batch-refresh');await page.locator('#batch-results').filter({hasText:'刷新确认当前已保存'}).waitFor();
 assert((await page.locator('#catalog-selected').textContent()).includes('已选 1 条'));
 await page.click('#batch-close');await page.click('#catalog-save-selected');
 await page.locator('#batch-progress').filter({hasText:'已完成 1 / 1 条'}).waitFor();
 assert.deepEqual(posts.slice(lostStart).map(p=>+p.n),[8,9]);
 await page.click('#batch-close');await page.click('#catalog-close');
 // Discontiguous selection: cancelling does nothing, and deletion leaves gaps alone.
 await page.getByRole('checkbox',{name:'选择第 3 台',exact:true}).check();
 await page.getByRole('checkbox',{name:'选择第 5 台',exact:true}).check();
 const between=JSON.stringify(slots[3]),beforeDelete=posts.length;
 page.once('dialog',d=>d.dismiss());await page.click('#memory-delete-selected');assert.equal(posts.length,beforeDelete);
 page.once('dialog',d=>d.accept());await page.click('#memory-delete-selected');
 await page.locator('#batch-progress').filter({hasText:'已完成 2 / 2 条'}).waitFor();
 assert.deepEqual(posts.slice(beforeDelete).map(p=>+p.n),[2,4]);assert(!slots[2].occupied&&!slots[4].occupied);assert.equal(JSON.stringify(slots[3]),between);
 await page.click('#batch-close');
 // Refresh must not silently update the revision attached to a selected deletion.
 await page.getByRole('checkbox',{name:'选择第 1 台',exact:true}).check();
 slots[0]={...slots[0],name:'外部编辑',revision:slots[0].revision+1};
 await page.click('#memory-refresh');await page.locator('.mem-name').filter({hasText:'外部编辑'}).waitFor();
 const staleStart=posts.length;page.once('dialog',d=>d.accept());await page.click('#memory-delete-selected');
 await page.locator('#batch-error').filter({hasText:'第 1 槽已变更'}).waitFor();assert.equal(posts.length,staleStart);
 await page.click('#batch-close');await page.click('#memory-select-none');
 // A server-side conflict after preflight also stops after acknowledged successes.
 await page.getByRole('checkbox',{name:'选择第 6 台',exact:true}).check();
 await page.getByRole('checkbox',{name:'选择第 8 台',exact:true}).check();
 await page.getByRole('checkbox',{name:'选择第 10 台',exact:true}).check();
 conflictSlot=7;const conflictStart=posts.length;page.once('dialog',d=>d.accept());await page.click('#memory-delete-selected');
 await page.locator('#batch-progress').filter({hasText:'已完成 1 条，失败 1 条，未执行 1 条'}).waitFor();
 assert.deepEqual(posts.slice(conflictStart).map(p=>+p.n),[5,7]);assert(!slots[5].occupied&&slots[7].occupied&&slots[9].occupied);
 await page.click('#batch-close');conflictSlot=-1;await page.click('#memory-select-none');
 // Malformed success is uncertain too; changed readback must never auto-delete a
 // replacement station or silently promote its revision for the next operation.
 await page.getByRole('checkbox',{name:'选择第 8 台',exact:true}).check();invalidReply=true;
 page.once('dialog',d=>d.accept());await page.click('#memory-delete-selected');
 await page.locator('#batch-progress').filter({hasText:'结果待核对 1 条'}).waitFor();invalidReply=false;
 slots[7]={...slots[7],occupied:true,name:'新写入的台',freq_hz:99000000,revision:slots[7].revision+1};
 await page.click('#batch-close');await page.click('#memory-review-batch');await page.click('#batch-refresh');
 await page.locator('#batch-error').filter({hasText:'当前槽位与目标不同'}).waitFor();
 assert((await page.locator('#batch-results').textContent()).includes('新写入的台'));
 await page.click('#batch-close');const recheckStart=posts.length;
 page.once('dialog',d=>d.accept());await page.click('#memory-delete-selected');
 await page.locator('#batch-error').filter({hasText:'第 8 槽已变更'}).waitFor();assert.equal(posts.length,recheckStart);
 await page.click('#batch-close');await page.click('#memory-select-none');
 // A lost deletion response is resolved by reading the empty slot, not another POST.
 await page.getByRole('checkbox',{name:'选择第 9 台',exact:true}).check();loseSlot=8;
 page.once('dialog',d=>d.accept());await page.click('#memory-delete-selected');
 await page.locator('#batch-progress').filter({hasText:'结果待核对 1 条'}).waitFor();loseSlot=-1;
 await page.click('#batch-refresh');await page.locator('#batch-results').filter({hasText:'刷新确认当前已删除'}).waitFor();
 await page.click('#batch-close');assert.equal(await page.locator('#memory-selected').textContent(),'已选 0 台');
 // Full-table boundary: exactly one free slot uses 99; the next import does no write.
 slots=slots.map((p,n)=>({...p,occupied:n!==98,name:n===98?'':'已存 '+n,freq_hz:n===98?0:90000000,band:'FM',revision:p.revision+1}));
 await page.reload();await page.waitForFunction(()=>document.querySelector('#memory-count').textContent==='98 / 99');
 await page.click('#catalog-open');await page.locator('#catalog-list input').first().check();
 const lastSlotStart=posts.length;await page.click('#catalog-save-selected');await page.locator('#batch-progress').filter({hasText:'已完成 1 / 1 条'}).waitFor();
 assert.equal(+posts[lastSlotStart].n,98);assert.equal(await page.locator('#memory-count').textContent(),'99 / 99');
 await page.click('#batch-close');await page.locator('#catalog-list input').nth(1).check();await page.click('#catalog-save-selected');
 await page.locator('#batch-error').filter({hasText:'空槽只有 0 个'}).waitFor();assert.equal(posts.length,lastSlotStart+1);
 await page.click('#batch-close');await page.click('#catalog-close');
 // Clear all uses each selected revision, covers slot 99 and survives a reload.
 await page.click('#memory-select-all');assert.equal(await page.locator('#memory-selected').textContent(),'已选 99 台');
 page.once('dialog',d=>d.accept());await page.click('#memory-delete-selected');
 await page.locator('#batch-progress').filter({hasText:'已完成 99 / 99 条'}).waitFor();assert(slots.every(p=>!p.occupied&&p.name===''));
 await page.setViewportSize({width:390,height:844});
 await page.screenshot({path:'/tmp/tef-batch-mobile.png'});
 const batchBox=await page.locator('#batch-dialog').boundingBox();assert(batchBox.x>=0&&batchBox.x+batchBox.width<=390);
 const closeBox=await page.locator('#batch-close').boundingBox();assert(closeBox.y>=0&&closeBox.y+closeBox.height<=844);
 await page.click('#batch-close');await page.reload();await page.waitForFunction(()=>document.querySelector('#memory-count').textContent==='0 / 99');
 assert(posts.every(p=>!p.cmd));
 assert.deepEqual(errors,[]);
 console.log('Browser: presets + catalog + batch save/delete, capacity, stale revisions, partial failures, lost responses, readback, busy guards, 99 slots and mobile layout passed');
}finally{await browser.close()}
})().catch(e=>{console.error(e);process.exit(1)});
