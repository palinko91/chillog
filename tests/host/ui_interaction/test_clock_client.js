/* Execute the exact firmware-served clock page JS with DOM/fetch fixtures.
 * Source is the canonical embedded file main/web/clock.html (served at
 * /clock); the test fails if the page cannot be parsed, never silently. */
const fs=require('node:fs'),assert=require('node:assert/strict'),vm=require('node:vm');
const lib=fs.readFileSync(process.argv[2]+'/main/web/app.js','utf8');
const html=fs.readFileSync(process.argv[2]+'/main/web/clock.html','utf8');
const blocks=[...html.matchAll(/<script>([\s\S]*?)<\/script>/g)].map(m=>m[1]);
assert.ok(blocks.length>0,'no inline clock script found');
const client=blocks[blocks.length-1];
assert.match(lib+'\n'+client,/\/api\/time/);
const handlers={};
const button={disabled:false,addEventListener:(ev,fn)=>{handlers[ev]=fn;}};
const result={textContent:''};
const themeBtn={textContent:'',addEventListener:()=>{}};
let calls=0,fail=false;
const context={
 document:{getElementById:id=>id==='syncBtn'?button:id==='result'?result:themeBtn,
  createElement:()=>{throw Error('unexpected DOM creation');},
  documentElement:{setAttribute:()=>{},getAttribute:()=>null}},
 localStorage:{_s:{},getItem(k){return this._s[k]||null;},setItem(k,v){this._s[k]=v;}},
 JSON,Date,AbortController,setTimeout,clearTimeout,
 fetch:async(url,options)=>{calls++;assert.equal(url,'/api/time');assert.equal(options.method,'POST');
  const epoch=JSON.parse(options.body).epoch;assert.equal(typeof epoch,'string');assert.match(epoch,/^\d+$/);
  if(fail)throw Error('offline');return {ok:true,json:async()=>({success:true})};}};
vm.runInNewContext(lib+'\n'+client,context);assert.equal(calls,0);
assert.equal(typeof handlers.click,'function','clock button wires a click handler');
(async()=>{
 await handlers.click();assert.equal(calls,1);assert.match(result.textContent,/Time set/);assert.equal(button.disabled,false);
 fail=true;await handlers.click();assert.match(result.textContent,/Could not set time/);assert.equal(button.disabled,false);
 console.log('PASS: exact embedded clock JS; explicit click only, existing string-epoch API, success/error recovery. No network calls.');
})().catch(error=>{console.error(error);process.exitCode=1;});
