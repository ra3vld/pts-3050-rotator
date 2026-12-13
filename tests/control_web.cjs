// Run only with the isolated simulator processes described in docs/control.md.
const path=require('node:path');
const {chromium}=require(process.env.PLAYWRIGHT_MODULE||path.resolve(__dirname,'../../../g5500-controller/node_modules/playwright'));
const assert=require('node:assert/strict');
(async()=>{
 const browser=await chromium.launch({headless:true,executablePath:'/usr/bin/chromium',args:['--no-sandbox','--no-proxy-server']});
 try{
  for(const usc of [true,false]){
   const page=await browser.newPage({viewport:{width:1270,height:950}});
   const errors=[];page.on('pageerror',e=>errors.push(e.message));
   page.setDefaultTimeout(5500);
   const base='http://127.0.0.1:'+(usc?19867:19868);
   const request=async (path,body,reject=false)=>{
    const r=await page.request.fetch(base+(usc?'/api/v1/':'/api/')+path,{method:body?'POST':'GET',...(body?usc?{headers:{'X-USC-Request':'1'},data:body}:{form:body}:{})});
    const data=await r.json();
    if(reject){assert(!r.ok());return data;}if(!r.ok())throw Error(path+' '+JSON.stringify(data));return data;
   };
   const snapshot=async()=>usc?(await request('state')).devices.find(x=>x.id==='rotor'):await request('orientation');
   const state=await request(usc?'state':'status');assert(usc?state.devices.every(d=>d.simulated):state.ip==='SIMULATOR');
   await page.goto(base);
   if(usc){
    await page.locator('#language').selectOption('en');
    await page.locator('[data-device="rotor"] [title="Device settings"]').first().click();
   }else{
    await page.getByRole('tab',{name:'Настройки',exact:true}).click();
    await page.locator('#hudPanel > details').evaluate(e=>e.open=true);
    await page.locator('#mountPanel').evaluate(e=>e.open=true);
    await page.waitForFunction(()=>document.getElementById('mountAz').value!=='');
   }
   for(const [name,g,val] of [['azOffset','Az',20],['elOffset','El',5],['mobile','Mobile',true],['externalWorld','External',true],['displayWorld','World',true]]){
    const input=page.locator(usc?'[name="orientation.'+name+'"]':'#mount'+g);
    if(typeof val==='boolean')await input.setChecked(val);else await input.fill(String(val));
   }
   for(const width of [390,320,1270]){
    await page.setViewportSize({width,height:950});
    const panel=page.locator(usc?'#stationDialog':'#mountPanel');
    assert(await panel.evaluate(el=>el.scrollWidth<=el.clientWidth+1),'Overflow at width '+width);
   }
   const response=page.waitForResponse(r=>r.request().method()==='POST'&&r.url().endsWith(usc?'device-settings':'orientation'));
   await (usc?page.getByRole('button',{name:'Save settings',exact:true}):page.locator('#mountSave')).click();
   assert((await response).ok());
   let d=await snapshot();
   assert(d.mobile&&d.displayWorld&&d.externalWorld&&d.azOffset===20&&d.elOffset===5);
   await request('orientation',usc?{device:'rotor',heading:60}:{selection:d.selection,heading:60});
   d=await snapshot();assert(d.orientationValid);
   const delta=(((d.mechanicalEl+5)%360)+360)%360;
   assert(Math.abs((d.mechanicalAz+80+(delta>90&&delta<270?180:0)+360)%360-d.worldAz)<.02);
   if(usc){
    const st=await request('state');
    const r=await request('command',{device:'rotor',epoch:d.epoch,request:'pd-test'+Date.now(),op:'target',a:100,b:25,expires:st.now+1200,frame:'world'});
    console.log(r);assert(['accepted','running','success'].includes(r.result));
   }else await request('target',{az:100,el:25,frame:'world'});
   await page.waitForTimeout(900);
   console.log('labels',await page.locator(usc?'.axis-secondary':'#pdWorld,#pdMechanics').allTextContents());
   const tm=usc?await snapshot():await request('status');
   console.log('target',tm.targetAz,tm.targetEl);
   assert.equal(tm.targetAz,20);assert.equal(tm.targetEl,20);
   await page.waitForTimeout(1400);
   d=await snapshot();assert(!d.orientationValid&&d.worldAz==null&&Number.isFinite(d.mechanicalAz));
   if(usc){
    const st=await request('state');
    const invalid=await request('command',{device:'rotor',epoch:d.epoch,request:'expired'+Date.now(),op:'target',a:150,b:25,expires:st.now+1200,frame:'world'},true);
    assert.equal(invalid.result,'invalid');
   }else {
    const stale=await page.request.post(base+'/api/target',{form:{az:150,el:25,frame:'world'}});
    assert(!stale.ok());
   }
   const unchanged=usc?await snapshot():await request('status');assert.equal(unchanged.targetAz,20);
   if(usc){
    const st=await request('state');
    const ok=await request('command',{device:'rotor',epoch:d.epoch,request:'mech'+Date.now(),op:'target',a:70,expires:st.now+1200,frame:'mechanical'});
    assert.equal(ok.result,'success');
   }else await request('target',{az:70,frame:'mechanical'});
   const moved=usc?await snapshot():await request('status');assert.equal(moved.targetAz,70);
   console.log('PASS',usc?'USC':'G5500','settings, heading, expiry, mechanical target',errors);assert(!errors.length);
   await page.close();
  }
 }finally{await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1});
