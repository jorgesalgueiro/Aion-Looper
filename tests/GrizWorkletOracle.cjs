// SPDX-License-Identifier: AGPL-3.0-only
// Original WebAudio only, in an isolated loopback page. Never a product context.
const fs=require('node:fs'),path=require('node:path'),http=require('node:http'),{spawn}=require('node:child_process'),assert=require('node:assert/strict');
const wait=ms=>new Promise(r=>setTimeout(r,ms)),root=path.resolve(__dirname,'..');let browser,socket,server,call;
(async()=>{
 const source=fs.readFileSync(path.join(root,'.reference/Ascii-Looper/Modules/effects.js'),'utf8'),start=source.indexOf('class GristleizerProcessor'),end=source.indexOf("registerProcessor('gristleizer-processor', GristleizerProcessor);");assert(start>=0&&end>start);
 const worklet='function getWorkletSampleRate(){return sampleRate;}\n'+source.slice(start,end)+"registerProcessor('gristleizer-processor', GristleizerProcessor);";
 server=http.createServer((request,response)=>{response.setHeader('Content-Type',request.url==='/worklet.js'?'text/javascript':'text/html');response.end(request.url==='/worklet.js'?worklet:'<!doctype html><title>Isolated original Griz oracle</title>');});
 await new Promise(r=>server.listen(0,'127.0.0.1',r));const origin='http://127.0.0.1:'+server.address().port;
 const executable=['C:/Program Files/Google/Chrome/Application/chrome.exe','C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe','C:/Program Files/Microsoft/Edge/Application/msedge.exe'].find(p=>fs.existsSync(p));assert(executable,'Owned Chromium executable available');
 const profile=fs.mkdtempSync(path.join(root,'build/griz-worklet-oracle-'));
 browser=spawn(executable,['--headless=new','--disable-gpu','--no-first-run','--remote-debugging-address=127.0.0.1','--remote-debugging-port=0','--user-data-dir='+profile,origin],{windowsHide:true,stdio:'ignore'});
 let port;for(let n=0;n<150;++n){try{port=Number(fs.readFileSync(path.join(profile,'DevToolsActivePort'),'utf8').split('\n')[0]);}catch{}if(port)break;await wait(100);}assert(port,'Owned browser debugging endpoint');
 let page;for(let n=0;n<80;++n){page=(await(await fetch('http://127.0.0.1:'+port+'/json')).json()).find(t=>t.url.startsWith(origin));if(page)break;await wait(100);}assert(page,'Isolated oracle page');
 socket=new WebSocket(page.webSocketDebuggerUrl);await new Promise((r,j)=>{socket.addEventListener('open',r,{once:true});socket.addEventListener('error',j,{once:true});});let serial=0;const pending=new Map();
 socket.addEventListener('message',e=>{const reply=JSON.parse(e.data);pending.get(reply.id)?.(reply);});
 call=(method,params={})=>new Promise((resolve,reject)=>{const id=++serial,timer=setTimeout(()=>{pending.delete(id);reject(Error(method+' timeout'));},20000);pending.set(id,r=>{clearTimeout(timer);pending.delete(id);r.error?reject(Error(JSON.stringify(r.error))):resolve(r.result);});socket.send(JSON.stringify({id,method,params}));});
 let ready=false;for(let n=0;n<100;++n){const state=await call('Runtime.evaluate',{returnByValue:true,expression:`location.origin===${JSON.stringify(origin)}&&document.readyState==='complete'`});if(state.result.value){ready=true;break;}await wait(50);}assert(ready,'Loopback document loaded: '+JSON.stringify(await call('Runtime.evaluate',{returnByValue:true,expression:'JSON.stringify({href:location.href,ready:document.readyState,origin:location.origin})'})));
 console.log('Oracle browser '+JSON.stringify(await call('Browser.getVersion')));
 const result=await call('Runtime.evaluate',{awaitPromise:true,returnByValue:true,expression:`(${async function(){
  async function render(slew){const ctx=new OfflineAudioContext(2,4096,48000);if(!ctx.audioWorklet)throw Error(JSON.stringify({href:location.href,secure:isSecureContext,userAgent:navigator.userAgent,worklet:typeof AudioWorkletNode}));await ctx.audioWorklet.addModule('/worklet.js');const input=ctx.createBuffer(2,4096,48000);input.getChannelData(0).fill(.1);input.getChannelData(1).fill(-.1);const player=ctx.createBufferSource();player.buffer=input;const node=new AudioWorkletNode(ctx,'gristleizer-processor',{parameterData:{slewLimit:slew,mode:0}});player.connect(node).connect(ctx.destination);player.start();return ctx.startRendering();}
  const a=await render(5),b=await render(1);let error=0,peak=0;for(let ch=0;ch<2;++ch)for(let i=0;i<a.length;++i){error=Math.max(error,Math.abs(a.getChannelData(ch)[i]-b.getChannelData(ch)[i]));peak=Math.max(peak,Math.abs(a.getChannelData(ch)[i]));}return {error,peak,secure:isSecureContext};
 }})()`});assert(!result.exceptionDetails,JSON.stringify(result.exceptionDetails));const clamp=result.result.value;assert(clamp.secure&&clamp.peak>.01&&clamp.error<=1e-7,'original worklet clamps stored slew=5 to effective 1: '+JSON.stringify(clamp));
 console.log('PASS isolated original Griz AudioWorklet slew clamp '+JSON.stringify(clamp));await call('Browser.close');
})().catch(e=>{console.error(e);process.exitCode=1;}).finally(()=>{socket?.close();server?.close();if(browser&&browser.exitCode===null)browser.kill();});
