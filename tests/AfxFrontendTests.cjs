// SPDX-License-Identifier: AGPL-3.0-only
// Exercise the real control code across asynchronous admission/audio receipts.
const assert=require('node:assert/strict'),fs=require('node:fs'),vm=require('node:vm');
const source=fs.readFileSync(require.resolve('../resources/native/afx.js'),'utf8');
class Element {
 constructor(){this.children=[];this.style={};this.dataset={};this.events=new Map();this.attributes=new Map();
  this.className='';this.id='';this.textContent='';this.hidden=false;this.disabled=false;}
 append(...nodes){for(const node of nodes){node.parent=this;this.children.push(node);}}
 add(node){this.append(node);}
 remove(){if(this.parent)this.parent.children=this.parent.children.filter(n=>n!==this);}
 setAttribute(name,value){this.attributes.set(name,String(value));}
 removeAttribute(name){this.attributes.delete(name);}
 closest(selector){
  const matches=node=>{
   if(selector.startsWith('.')&&node.className.split(/\s+/).includes(selector.slice(1)))return true;
   if(selector.startsWith('#')&&node.id===selector.slice(1))return true;
   return false;
  };
  for(let node=this;node;node=node.parent)if(matches(node))return node;
  return null;
 }
 addEventListener(type,listener){this.events.set(type,listener);}
 get options(){return this.children;}
 replaceChildren(){this.children=[];}
}
const walk=(node,out=[])=>{out.push(node);for(const child of node.children)walk(child,out);return out;};
// One isolated document/owner per scenario: the real module captures its
// container document at construction, so each lifecycle case needs its own.
const harness=(overrides={},sharedState=null,reply=null)=>{
 const root=new Element();
 const chain=new Element();chain.id='mod-chain';
 const bundle=new Element();bundle.className='preset-section fx-bundle-section';
 const button=new Element();button.className='std-btn';
 const inputEl=new Element();inputEl.id='loadFxFile';
 bundle.append(button,inputEl);chain.append(bundle);
 const find=(id,node=root)=>node.id===id?node:node.children.map(n=>find(id,n)).find(Boolean);
 const findIn=(node,id)=>node.id===id?node:node.children.map(n=>findIn(n,id)).find(Boolean);
 const document={getElementById:id=>id==='fx-controls-container'?root:id==='loadFxFile'?inputEl:find(id),
  querySelector:selector=>String(selector).includes('loadFxFile')?button:
   selector==='.fx-bundle-section'?bundle:selector==='#mod-chain'?chain:null,
  createElement:()=>new Element(),createTextNode:()=>new Element(),activeElement:null};
 const effect={id:'gain',name:'Gain',letter:'E',instance:1,color:'#fff',
  parameterList:[{name:'gain',label:'Gain',min:0,max:2,default:1,step:.01},
                 {name:'pan',label:'Pan',min:-1,max:1,default:0,step:.01}],
  tracks:Array.from({length:20},()=>({enabled:true,values:{gain:1,pan:0}})),...overrides};
 const state=sharedState||{generation:3,audioReady:true,frame:128,hostTransport:{callbackFrame:64},afx:[effect],
  afxPendingValue:false,afxLastValueRequest:0,afxValueStatus:''};
 const calls=[],errors=[],pagehide=[];
 const scope={window:{addEventListener:(type,listener)=>{if(type==='pagehide')pagehide.push(listener);}},
  document,setTimeout,clearTimeout,
  Option:class extends Element{constructor(text,value){super();this.text=text;this.value=value;}}};
 vm.runInNewContext(source,scope);
 const ui=scope.window.AionAfxUI({current:()=>state,generation:()=>state.generation,
  notify:message=>errors.push(message),
  rpc:async request=>{calls.push(request);state.afxPendingValue=true;
   return reply ? reply(request) : {ok:true,afxStatus:'queued',requestId:calls.length};}});
 const tick=()=>new Promise(resolve=>setImmediate(resolve));
 const gain=()=>find('native-afx-gain');
 const status=()=>find('native-afx-status').textContent;
 const importLine=()=>findIn(bundle,'native-afx-import');
 const edit=value=>{gain().value=value;gain().events.get('input')();};
 const selectTrack=value=>{const select=find('native-afx-track');select.value=String(value);
  select.events.get('change')();};
 const receipt=(id,result)=>{state.afxPendingValue=false;state.afxLastValueRequest=id;
  state.afxValueStatus=result;ui.update();};
 const feedback=value=>{for(const [key,entry] of Object.entries(value))
  state['afxImport'+key[0].toUpperCase()+key.slice(1)]=entry;};
   const decision=value=>{state.afxDecisionActive=false;
   for(const [key,entry] of Object.entries(value||{}))
    state['afxDecision'+key[0].toUpperCase()+key.slice(1)]=entry;
   if(value&&value.active&&value.token===undefined)state.afxDecisionToken=13;};
  const decisionBox=()=>findIn(bundle,'native-afx-decision');
  const decisionSelect=()=>findIn(bundle,'native-afx-letter');
  const decisionConfirm=()=>findIn(bundle,'native-afx-confirm-letter');
  const decisionCancel=()=>findIn(bundle,'native-afx-cancel-letter');
  const chooseDecision=value=>{const select=decisionSelect();select.value=String(value);
   select.events.get('change')();};
return {root,bundle,button,inputEl,find,walk,effect,state,document,calls,errors,pagehide,ui,tick,gain,status,importLine,edit,selectTrack,
  feedback,decision,decisionBox,decisionSelect,decisionConfirm,decisionCancel,chooseDecision,receipt,close:()=>pagehide.forEach(listener=>listener())};
};
module.exports=async()=>{
 // A checkbox gesture coalesced behind an admitted slider edit must preserve
 // both controls, and remain off after the exact audio acknowledgement.
 {
  const h=harness();h.ui.update();h.edit(1.3);await h.tick();
  h.find('native-afx-enabled').checked=false;h.find('native-afx-enabled').events.get('change')();
  assert.equal(h.calls.length,1,'enable change waits behind the outstanding slider edit');
  h.effect.tracks[0].values.gain=1.3;h.receipt(1,'ready');await h.tick();
  assert.equal(h.calls[1].enabled,false,'coalesced checkbox retains the requested off state');
  assert.equal(h.calls[1].values.gain,1.3,'coalesced checkbox retains the new slider value');
  h.effect.tracks[0].enabled=false;h.receipt(2,'ready');
  assert.equal(h.find('native-afx-enabled').checked,false,'off state follows its exact receipt');
 }
 // A successful reply retires controls even if polling still holds the old
 // active snapshot. It must not resurrect the gesture before telemetry catches up.
 for(const action of ['confirm','cancel']) {
  const h=harness();
  h.feedback({serial:40,stage:'needs_decision',generation:3});
  h.decision({active:true,serial:14,generation:3,token:20,effect:'A',requested:'E',suggested:'J',letters:'JL'});
  h.ui.update();
  const button=action==='confirm'?h.decisionConfirm():h.decisionCancel();
  button.events.get('click')();await h.tick();
  assert.equal(h.decisionBox().hidden,true,'accepted '+action+' retires rendered controls');
  h.ui.update(); // Deliberately replay the last active native snapshot.
  assert.equal(h.decisionBox().hidden,true,'old snapshot cannot revive accepted '+action);
  assert.equal(h.importLine().textContent,'','old snapshot cannot revive the accepted decision prompt');
  button.events.get('click')();await h.tick();
  assert.equal(h.calls.length,1,'accepted '+action+' cannot be sent again from stale controls');
  h.feedback({serial:41,stage:'needs_decision',generation:3});
  h.decision({active:true,serial:15,generation:3,token:21,effect:'B',requested:'E',suggested:'J',letters:'JL'});
  h.ui.update();
  assert.equal(h.decisionBox().hidden,false,'a fresh decision still renders after accepted '+action);
 }
 {
  const h=harness();
  h.feedback({serial:21,stage:'needs_decision',generation:3});
  h.decision({active:true,serial:13,generation:3,effect:'Conflict',requested:'E',suggested:'J',letters:'JL'});
  h.state.generation=4;h.ui.update();
  assert.equal(h.decisionBox().hidden,true,'old-generation decision is not interactive');
  assert.equal(h.decisionBox().style.display,'none','old-generation decision is removed from layout');
  assert.equal(h.importLine().textContent,'','old-generation decision caption is retired');
 }
 // Decision RPC failures may arrive after pagehide. Neither completion nor a
 // queued old-page click can revive notifications or native actions.
 for(const action of ['confirm','cancel']) {
  let finish;
  const h=harness({},null,()=>new Promise(resolve=>{finish=resolve;}));
  h.feedback({serial:20,stage:'needs_decision',generation:3});
  h.decision({active:true,serial:12,generation:3,effect:'Conflict',requested:'E',suggested:'J',letters:'JL'});
  h.ui.update();
  const button=action==='confirm'?h.decisionConfirm():h.decisionCancel();
  button.events.get('click')();h.close();finish({ok:false,error:'obsolete reply'});await h.tick();
  assert.equal(h.errors.length,0,'closed decision ignores late '+action+' failure');
  button.events.get('click')();await h.tick();
  assert.equal(h.calls.length,1,'closed decision sends no later '+action+' RPC');
 }
 // Changing the target while another loop owns a receipt must render the new
 // loop's enable flag before an immediate edit can capture the old checkbox.
 {
  const h=harness();
  h.effect.tracks[19].enabled=false;
  h.ui.update();h.edit(0.2);await h.tick();
  h.selectTrack(19);
  assert.equal(h.find('native-afx-enabled').checked,false,'target selection renders its own ON state immediately');
  h.edit(0.3);h.receipt(1,'ready');await h.tick();
  assert.equal(h.calls[1].track,19);
  assert.equal(h.calls[1].enabled,false,'a slider edit cannot copy another loop ON state');
 }
 // A coalesced gesture belongs to the same take as the admitted edit. DEL
 // must retire both instead of submitting the unsent value against a new take.
 {
  const h=harness();
  h.ui.update();h.edit(0.2);await h.tick();h.edit(0.3);
  h.receipt(1,'stale_track');await h.tick();
  assert.equal(h.calls.length,1,'stale take retires its coalesced edit too');
 }
 // Reconfiguration also retires unsent old-generation values before RPC.
 {
  const h=harness();
  h.ui.update();h.edit(0.2);await h.tick();h.edit(0.3);
  h.state.generation=4;h.state.afxPendingValue=false;h.ui.update();await h.tick();
  assert.equal(h.calls.length,1,'generation change retires coalesced old-generation work');
 }
 // Independent targets survive a stale take on another loop.
 {
  const h=harness();
  h.ui.update();h.edit(0.2);await h.tick();h.selectTrack(19);h.edit(0.3);
  h.receipt(1,'stale_track');await h.tick();
  assert.equal(h.calls.length,2,'stale take preserves another loop coalesced edit');
  assert.equal(h.calls[1].track,19);
 }
 // Registry replacement, global cancellation and a newer external same-target
 // result also retire coalesced work whose ownership is no longer valid.
 for(const result of ['stale_identity','cancelled','superseded']) {
  const h=harness();
  h.ui.update();h.edit(0.2);await h.tick();h.edit(0.3);
  if(result==='superseded') {
   h.state.afxPendingValue=false;h.state.afxLastValueRequest=2;h.ui.update();
  } else h.receipt(1,result);
  await h.tick();
  assert.equal(h.calls.length,1,result+' retires coalesced same-owner work');
  h.edit(0.4);await h.tick();
  assert.equal(h.calls.length,2,'fresh gesture recovers after '+result);
 }
 // Selecting a different effect while an edit is pending must display that
 // effect's committed values, not newly created backend defaults.
 {
  const h=harness();
  h.state.afx.push({...h.effect,id:'other',letter:'J',instance:2,
   tracks:Array.from({length:20},()=>({enabled:false,values:{gain:0.4,pan:0.25}}))});
  h.ui.update();h.edit(0.2);await h.tick();h.ui.select('other');h.ui.update();
  assert.equal(h.gain().value,0.4,'new panel renders its own value during another effect edit');
  assert.equal(h.find('native-afx-enabled').checked,false);
  h.edit(0.6);h.receipt(1,'ready');await h.tick();
  assert.equal(h.calls[1].id,'other');
  assert.equal(h.calls[1].values.pan,0.25,'untouched parameter retains selected effect state');
  assert.equal(h.calls[1].enabled,false);
 }
 // Admission is not completion: one exact outstanding edit, coalesced drags,
 // two callbacks of scheduling lead and a bounded retry budget.
 {
  const h=harness();
  h.ui.update();
  h.document.activeElement=h.gain();
  const edit=value=>{h.gain().value=value;h.gain().events.get('input')();};
  edit(1.2);await h.tick();
  assert.equal(h.calls.length,1);
  assert.equal(h.calls[0].offset,128,'UI leaves two callbacks of scheduling lead');
  h.ui.update();assert.equal(h.calls.length,1,'queued admission is not treated as an audio receipt');
  h.receipt(1,'past_deadline');await h.tick();
  assert.equal(h.calls.length,2,'a later explicit past-deadline receipt triggers a bounded retry');
  assert.equal(h.calls[1].values.gain,1.2);
  edit(1.6);edit(1.8);await h.tick();
  assert.equal(h.calls.length,2,'rapid edits coalesce while the exact prior receipt is outstanding');
  h.effect.tracks[0].values.gain=1.2;h.receipt(2,'ready');await h.tick();
  assert.equal(h.calls.length,3);assert.equal(h.calls[2].values.gain,1.8,'latest intended value follows acknowledgement');
  assert.equal(h.calls[2].track,0);
  h.effect.tracks[0].values.gain=1.8;h.receipt(3,'ready');await h.tick();
  for(let n=0;n<10;++n)h.ui.update();
  assert.equal(h.calls.length,3,'ready receipts do not resend an already applied edit');
  edit(.5);await h.tick();
  h.receipt(4,'past_deadline');await h.tick();h.receipt(5,'past_deadline');await h.tick();h.receipt(6,'past_deadline');await h.tick();
  assert.equal(h.calls.length,6,'retry budget is bounded, including asynchronous rejections');
  assert.equal(h.errors.length,1,'a terminal rejection remains visible instead of reporting success');
 }
 // An explicit asynchronous busy outcome retries exactly twice, then remains
 // visible without being reported as a terminal transport failure.
 {
  const h=harness();
  h.ui.update();
  h.edit(0.5);await h.tick();
  h.receipt(1,'transaction_pending');await h.tick();
  assert.equal(h.calls.length,2,'a busy owner retries the same edit');
  h.receipt(2,'transaction_pending');await h.tick();
  assert.equal(h.calls.length,3,'the busy retry budget is two retries');
  h.receipt(3,'transaction_pending');await h.tick();
  assert.equal(h.calls.length,3,'the busy retry budget is bounded');
  assert.equal(h.errors.length,0,'an explicit busy outcome is not a transport failure');
  assert.match(h.status(),/TRANSACTION_PENDING/);
 }
 // A host reconfigure retires the outstanding edit without an RPC; the old
 // generation is never revived and the next edit targets the new generation.
 {
  const h=harness();
  h.ui.update();
  h.edit(0.5);await h.tick();
  assert.equal(h.calls.length,1);
  h.state.generation=4;
  h.state.afxPendingValue=false; // The owner retires the old-generation edit.
  h.ui.update();
  assert.equal(h.calls.length,1,'a generation change retires the edit without an RPC');
  assert.match(h.status(),/AUDIO GENERATION CHANGED/);
  assert.equal(h.errors.length,1,'the generation change is surfaced once');
  for(let n=0;n<6;++n)h.ui.update();
  assert.equal(h.calls.length,1,'an old-generation edit is never revived');
  h.edit(0.6);await h.tick();
  assert.equal(h.calls.length,2);
  assert.equal(h.calls[1].generation,4,'the next edit targets the new generation');
 }
 // DEL/re-record retires a queued per-track value with stale_track; the control
 // never keeps a rejected value and no retry is attempted.
 {
  const h=harness();
  h.ui.update();
  h.edit(0.9);await h.tick();
  h.receipt(1,'stale_track');
  assert.equal(h.calls.length,1,'a stale take never triggers an RPC retry');
  assert.equal(h.errors.length,1);
  assert.match(h.errors[0],/stale_track/);
  assert.match(h.status(),/STALE_TRACK/);
  assert.equal(h.gain().value,1,'a rejected per-track value returns to the committed value');
 }
 // A later external receipt supersedes an unread pending id without replaying
 // the retired edit.
 {
  const h=harness();
  h.ui.update();
  h.edit(0.7);await h.tick();
  h.state.afxPendingValue=false;h.state.afxLastValueRequest=2;h.state.afxValueStatus='ready';
  h.ui.update();
  assert.equal(h.calls.length,1,'external supersession does not replay the retired edit');
  assert.equal(h.errors.length,1);
  assert.match(h.errors[0],/superseded/);
 }
 // Closing the editor (pagehide) stops any coalesced edit and ignores late
 // receipts instead of reporting them on a dead page.
 {
  const h=harness();
  h.ui.update();
  h.edit(0.7);await h.tick();
  h.edit(0.75); // coalesced behind the admitted edit
  h.close();
  h.state.afxPendingValue=false;h.state.afxLastValueRequest=1;h.state.afxValueStatus='ready';
  h.ui.update();
  assert.equal(h.calls.length,1,'a closed editor sends no coalesced edit');
  assert.equal(h.errors.length,0,'a closed editor reports no late failure');
 }
 // A reloaded editor renders the committed native value and never replays an
 // edit the abandoned page had already settled.
 {
  const h=harness();
  h.ui.update();
  h.edit(0.7);await h.tick();
  h.close();
  h.state.afxPendingValue=false;h.state.afxLastValueRequest=1;h.state.afxValueStatus='ready';
  h.effect.tracks[0].values.gain=0.7; // The audio owner applied it before the reload.
  const reloaded=harness({},h.state);
  reloaded.ui.update();
  assert.equal(reloaded.calls.length,0,'a reloaded editor sends no abandoned edit');
  assert.equal(reloaded.gain().value,0.7,'a reloaded editor renders the committed value');
 }
 // A focused/live control is never overwritten by a snapshot refresh; a blurred
 // one follows the committed value again.
 {
  const h=harness();
  h.ui.update();
  h.gain().value=0.66;h.document.activeElement=h.gain();
  h.ui.update();
  assert.equal(h.gain().value,0.66,'a focused control keeps the user value across refreshes');
  h.document.activeElement=null;
  h.ui.update();
  assert.equal(h.gain().value,1,'a blurred control follows the committed value');
 }
 // A coalesced edit keeps its own loop target when the user moves the selector
 // while an earlier target still owns the receipt.
 {
  const h=harness();
  h.ui.update();
  h.selectTrack(0);
  h.edit(0.2);await h.tick();
  h.selectTrack(19);h.edit(0.3);
  h.effect.tracks[0].values.gain=0.2;
  h.receipt(1,'ready');await h.tick();
  assert.equal(h.calls.length,2);
  assert.equal(h.calls[1].track,19,'a coalesced edit keeps its own loop target');
  assert.equal(h.calls[1].values.gain,0.3);
 }
 // A newer coalesced value is sent instead of retrying an older edit that the
 // audio owner already rejected; the rejection is still visible.
 {
  const h=harness();
  h.ui.update();
  h.edit(0.4);await h.tick();
  h.edit(0.45);
  h.receipt(1,'past_deadline');
  await h.tick();
  assert.equal(h.calls.length,2,'a newer coalesced value replaces the rejected retry');
  assert.equal(h.calls[1].values.gain,0.45);
  assert.equal(h.errors.length,1,'the superseded rejection is still surfaced');
 }
 // File text is presentation only: hostile names/labels/colors reach the DOM as
 // text and an unvalidated colour is never applied as CSS.
 {
  const name='<img src=x onerror=alert(1)>';
  const label='Ganho ▲ 音 </span><script>alert(2)</script>';
  const h=harness({name,color:'#12ab34; background:url(x)'});
  h.effect.parameterList[1].label=label;
  h.ui.update();
  assert.equal(h.find('native-afx-title').textContent,`${name} (E)`,
   'the file name is assigned as text, never HTML');
  assert.equal(h.find('native-afx-module').style.borderColor,'#4fd',
   'an unvalidated colour is never applied as CSS');
  const nodes=h.walk(h.root);
  assert.ok(nodes.some(node=>node.textContent===label),'a hostile file label is preserved as text');
  assert.ok(nodes.some(node=>typeof node.textContent==='string'&&node.textContent.includes(name)),
   'the legend shows the hostile name as text');
 }
 // D2.3: the import feedback line lives in the FX-bundle area and must show a
 // first-import refusal while no generated panel exists.
 {
  const h=harness();
  h.state.afx=[]; // No accepted registry yet: there is no generated module.
  h.feedback({serial:2,stage:'refused',generation:3,request:0,
   reason:'plan_rejected;capacity',effect:'',letter:''});
  h.ui.update();
  const line=h.importLine();
  assert.ok(line,'the import status line exists in the existing FX-bundle area');
  assert.equal(h.find('native-afx-module'),undefined,'a first-import failure needs no generated panel');
  assert.equal(line.textContent,'IMPORT REFUSED: plan_rejected;capacity');
  assert.equal(line.hidden,false);
 }
 // Queued admission is not success; the exact ready caption names its effect.
 {
  const h=harness();
  h.state.afx=[];
  h.feedback({serial:3,stage:'queued',generation:3,request:12,
   reason:'queued',effect:'Gain',letter:''});
  h.ui.update();
  assert.equal(h.importLine().textContent,'IMPORT QUEUED: Gain',
   'admission renders as pending, never as an applied import');
  h.state.afx=[h.effect];
  h.feedback({serial:4,stage:'ready',generation:3,request:12,
   reason:'ready',effect:'Gain',letter:'E'});
  h.ui.update();
  assert.equal(h.importLine().textContent,'IMPORTED Gain (E)');
  assert.ok(h.find('native-afx-module'),'the ready caption coexists with the generated panel');
 }
 // Choosing and cancelled are distinct, visible stages.
 {
  const h=harness();
  h.state.afx=[];
  h.feedback({serial:5,stage:'choosing',generation:3,request:0,reason:'',effect:'',letter:''});
  h.ui.update();
  assert.equal(h.importLine().textContent,'CHOOSING .AFX FILE...');
  h.feedback({serial:6,stage:'cancelled',generation:3,request:0,
   reason:'cancelled',effect:'',letter:''});
  h.ui.update();
  assert.equal(h.importLine().textContent,'IMPORT CANCELLED');
 }
 // A pending caption from another audio generation is never revived by the DOM.
 {
  const h=harness();
  h.state.afx=[];
  h.feedback({serial:7,stage:'queued',generation:3,request:9,
   reason:'queued',effect:'Gain',letter:''});
  h.state.generation=4;
  h.ui.update();
  assert.equal(h.importLine().textContent,'','an old-generation pending import is hidden');
  assert.equal(h.importLine().hidden,true);
 }
 // Hostile, Unicode and oversized error text stays bounded plain text: no
 // markup and no CSS interpolation, with control characters neutralised.
 {
  const h=harness();
  h.state.afx=[];
  const hostile='<img src=x onerror=alert(1)> ▲ 音 \u0000\u001f '+ 'A'.repeat(400);
  h.feedback({serial:8,stage:'refused',generation:3,request:0,
   reason:hostile,effect:'<script>alert(2)</script>',letter:'<b>'});
  h.ui.update();
  const line=h.importLine(),text=line.textContent;
  assert.ok(text.startsWith('IMPORT REFUSED: <img src=x onerror=alert(1)>'));
  assert.ok(text.includes('▲ 音'),'Unicode error text is preserved');
  assert.ok(!/[\u0000-\u001f]/.test(text),'control characters are neutralised');
  assert.ok(text.length<=('IMPORT REFUSED: '.length+160),'error text is bounded');
  assert.equal(line.children.length,0,'nothing is parsed into elements');
  assert.equal(text.includes('<script>alert(2)</script>'),false,
   'a hostile effect identity is not shown as markup');
  assert.ok(!String(line.style.cssText||'').includes('script'),
   'no file text is interpolated into CSS');
 }
 // A closed document never renders a late import result.
 {
  const h=harness();
  h.state.afx=[];
  h.feedback({serial:9,stage:'queued',generation:3,request:4,
   reason:'queued',effect:'Gain',letter:''});
  h.ui.update();
  assert.equal(h.importLine().textContent,'IMPORT QUEUED: Gain');
  h.close();
  h.feedback({serial:10,stage:'ready',generation:3,request:4,
   reason:'ready',effect:'Gain',letter:'E'});
  h.ui.update();
  assert.equal(h.importLine().textContent,'IMPORT QUEUED: Gain',
   'a late result cannot revive a closed document');
  h.feedback({serial:11,stage:'none',generation:0,request:0,reason:'',effect:'',letter:''});
  h.ui.update();
  assert.equal(h.importLine().textContent,'IMPORT QUEUED: Gain','a closed document ignores retirement too');
 }
 // D2.4: an occupied letter renders a free-letter decision in the existing
 // import area, before any generated panel, from the flat native wire fields.
 {
  const h=harness();
  h.state.afx=[];
  h.feedback({serial:12,stage:'needs_decision',generation:3,request:0,
   reason:'letter_in_use',effect:'Conflict',letter:''});
  h.decision({active:true,serial:4,generation:3,effect:'Conflict',
   requested:'E',suggested:'D',letters:'DFGH',reason:'letter_in_use'});
  h.ui.update();
  assert.equal(h.importLine().textContent,'LETTER IN USE: E - CHOOSE A FREE LETTER');
  const box=h.decisionBox();
  assert.ok(box&&!box.hidden,'the decision controls are visible without a panel');
  assert.equal(h.find('native-afx-module'),undefined,'a decision needs no generated panel');
  assert.equal(h.decisionSelect().children.length,4,'one option per free letter');
  assert.deepEqual(h.decisionSelect().children.map(o=>o.value),['D','F','G','H']);
  assert.equal(h.decisionSelect().value,'D','the planner suggestion is the default');
  assert.equal(h.decisionConfirm().disabled,false);
  assert.equal(h.decisionCancel().disabled,false);
  assert.ok(box.children[0].textContent.includes('FREE LETTER FOR Conflict'));
 }
 // Explicit confirm sends the fenced decision serial and the chosen free letter.
 {
  const h=harness();
  h.state.afx=[];
  h.feedback({serial:12,stage:'needs_decision',generation:3,request:0,
   reason:'letter_in_use',effect:'Conflict',letter:''});
  h.decision({active:true,serial:4,generation:3,effect:'Conflict',
   requested:'E',suggested:'D',letters:'DFGH',reason:'letter_in_use'});
  h.ui.update();
  h.chooseDecision('F');
  assert.equal(h.decisionConfirm().disabled,false);
  h.decisionConfirm().events.get('click')();
  await h.tick();
  const sent=h.calls[h.calls.length-1];
  assert.equal(sent.operation,'afx');assert.equal(sent.action,'confirmLetter');
  assert.equal(sent.letter,'F');assert.equal(sent.decision,4);assert.equal(sent.generation,3);
  // The native owner retires the decision and publishes the accepted import.
  h.state.afx=[h.effect];
  h.feedback({serial:13,stage:'queued',generation:3,request:21,reason:'queued',effect:'Conflict',letter:'F'});
  h.decision({active:false});
  h.state.afxPendingValue=false;
  h.ui.update();
  assert.equal(h.decisionBox().hidden,true,'the decision controls retire on confirmation');
  assert.equal(h.importLine().textContent,'IMPORT QUEUED: Conflict');
 }
 // Cancel retires the decision through the shared explicit cancel action.
 {
  const h=harness();
  h.state.afx=[];
  h.feedback({serial:14,stage:'needs_decision',generation:3,request:0,
   reason:'letter_in_use',effect:'Conflict',letter:''});
  h.decision({active:true,serial:5,generation:3,effect:'Conflict',
   requested:'E',suggested:'D',letters:'DFGH',reason:'letter_in_use'});
  h.ui.update();
  h.decisionCancel().events.get('click')();
  await h.tick();
  const sent=h.calls[h.calls.length-1];
  assert.equal(sent.action,'cancel');
  h.state.afxPendingValue=false;
  h.feedback({serial:15,stage:'cancelled',generation:3,request:0,reason:'cancelled',effect:'',letter:''});
  h.decision({active:false});
  h.ui.update();
  assert.equal(h.decisionBox().hidden,true,'cancel removes the decision controls');
  assert.equal(h.importLine().textContent,'IMPORT CANCELLED');
 }
 // A native availability refresh (another import took a letter) rebuilds the
 // options and fences the old decision serial.
 {
  const h=harness();
  h.state.afx=[];
  h.feedback({serial:16,stage:'needs_decision',generation:3,request:0,
   reason:'letter_in_use',effect:'Conflict',letter:''});
  h.decision({active:true,serial:6,generation:3,effect:'Conflict',
   requested:'E',suggested:'D',letters:'DFGH',reason:'letter_in_use'});
  h.ui.update();
  h.chooseDecision('F');
  h.decision({active:true,serial:7,generation:3,effect:'Conflict',
   requested:'E',suggested:'G',letters:'GHI',reason:'letter_unavailable'});
  h.ui.update();
  assert.deepEqual(h.decisionSelect().children.map(o=>o.value),['G','H','I']);
  assert.equal(h.decisionSelect().value,'G','the refreshed suggestion replaces the stale selection');
  assert.ok(h.decisionBox().children[0].textContent.includes('FREE LETTER FOR Conflict'));
 }
 // Hostile/Unicode identity and requested text stays bounded plain text; only
 // A-Z letters can become options.
 {
  const h=harness();
  h.state.afx=[];
  const hostile='<img src=x onerror=alert(1)> ▲ 音';
  h.feedback({serial:17,stage:'needs_decision',generation:3,request:0,
   reason:'letter_in_use',effect:hostile,letter:''});
  h.decision({active:true,serial:8,generation:3,effect:hostile,requested:'<b>',suggested:'d',
   letters:'dF<G>9H',reason:'letter_in_use'});
  h.ui.update();
  const box=h.decisionBox();
  assert.ok(box.children[0].textContent.includes(hostile),'the hostile identity is preserved as text');
  assert.ok(box.children[0].textContent.includes('(REQUESTED <b>)'),'the requested text is plain text');
  assert.equal(box.children.length,4,'no markup is parsed from decision text');
  assert.deepEqual(h.decisionSelect().children.map(o=>o.value),['D','F','G','H'],
   'only validated A-Z letters become options');
  assert.equal(h.decisionSelect().value,'D','a non-matching suggestion falls back to the first letter');
 }
 // A second confirmation gesture while one is in flight is ignored.
 {
  const h=harness();
  h.state.afx=[];
  h.feedback({serial:18,stage:'needs_decision',generation:3,request:0,
   reason:'letter_in_use',effect:'Conflict',letter:''});
  h.decision({active:true,serial:9,generation:3,effect:'Conflict',
   requested:'E',suggested:'D',letters:'DFGH',reason:'letter_in_use'});
  h.ui.update();
  const confirm=h.decisionConfirm();
  confirm.events.get('click')();
  confirm.events.get('click')();
  await h.tick();
  assert.equal(h.calls.filter(c=>c.action==='confirmLetter').length,1,
   'one explicit confirmation is sent per gesture');
 }
 // A closed document never renders a late decision.
 {
  const h=harness();
  h.state.afx=[];
  h.close();
  h.feedback({serial:19,stage:'needs_decision',generation:3,request:0,
   reason:'letter_in_use',effect:'Conflict',letter:''});
  h.decision({active:true,serial:10,generation:3,effect:'Conflict',
   requested:'E',suggested:'D',letters:'DFGH',reason:'letter_in_use'});
  h.ui.update();
  assert.equal(h.decisionBox().hidden,true,'a closed document ignores a late decision');
 }
 // D2.5: a decision gesture is bound to the controls actually rendered. A
 // newer snapshot appearing before the click must not be substituted.
 {
  const h=harness();
  h.state.afx=[];
  h.feedback({serial:30,stage:'needs_decision',generation:3});
  h.decision({active:true,serial:4,generation:3,token:11,effect:'A',requested:'E',suggested:'D',letters:'DFGH'});
  h.ui.update();
  // Decision B becomes current before the next poll; the DOM still renders A.
  h.decision({active:true,serial:9,generation:3,token:12,effect:'B',requested:'E',suggested:'D',letters:'DFGH'});
  h.decisionConfirm().events.get('click')();
  await h.tick();
  assert.equal(h.calls.length,1);
  assert.equal(h.calls[0].action,'confirmLetter');
  assert.equal(h.calls[0].decision,4,'confirm is bound to the rendered serial');
  assert.equal(h.calls[0].token,11,'confirm is bound to the rendered token');
  assert.notEqual(h.calls[0].decision,9,'a newer decision serial is not substituted');
 }
 // A decision cancel is scoped to the rendered decision, never a global cancel
 // that could retire a newer decision.
 {
  const h=harness();
  h.state.afx=[];
  h.feedback({serial:32,stage:'needs_decision',generation:3});
  h.decision({active:true,serial:4,generation:3,token:11,effect:'A',requested:'E',suggested:'D',letters:'DFGH'});
  h.ui.update();
  h.decision({active:true,serial:9,generation:3,token:12,effect:'B',requested:'E',suggested:'D',letters:'DFGH'});
  h.decisionCancel().events.get('click')();
  await h.tick();
  assert.equal(h.calls.length,1);
  assert.equal(h.calls[0].action,'cancel');
  assert.equal(h.calls[0].decision,4,'cancel is scoped to the rendered serial');
  assert.equal(h.calls[0].token,11,'cancel carries the rendered token');
 }
 // An in-flight A request cannot block, clear or mis-notify a newer B.
 {
  const resolvers=[];
  const h=harness({},null,request=>new Promise(resolve=>resolvers.push({request,resolve})));
  h.state.afx=[];
  h.feedback({serial:34,stage:'needs_decision',generation:3});
  h.decision({active:true,serial:4,generation:3,token:11,effect:'A',requested:'E',suggested:'D',letters:'DFGH'});
  h.ui.update();
  h.decisionConfirm().events.get('click')();
  await h.tick();
  assert.equal(resolvers.length,1,'A confirm is in flight');
  h.feedback({serial:35,stage:'needs_decision',generation:3});
  h.decision({active:true,serial:9,generation:3,token:12,effect:'B',requested:'E',suggested:'D',letters:'DFGH'});
  h.ui.update();
  assert.equal(h.decisionConfirm().disabled,false,'A pending does not block B');
  h.decisionConfirm().events.get('click')();
  await h.tick();
  assert.equal(resolvers.length,2,'B can confirm while A is still pending');
  assert.equal(resolvers[1].request.decision,9);
  resolvers[0].resolve({ok:false,error:'The letter decision is no longer current'});
  await h.tick();
  assert.equal(h.errors.length,0,'A late failure is not reported against B');
  assert.equal(h.decisionConfirm().disabled,true,'B remains busy for its own reply');
  assert.equal(h.calls.length,2,'A late failure replays nothing');
  resolvers[1].resolve({ok:true,afxStatus:'queued'});
  await h.tick();
  assert.equal(h.decisionBox().hidden,true,'B success retires its own controls');
 }
 // A late A success after B is rendered must not hide B or clear B's busy state.
 {
  const resolvers=[];
  const h=harness({},null,request=>new Promise(resolve=>resolvers.push({request,resolve})));
  h.state.afx=[];
  h.feedback({serial:36,stage:'needs_decision',generation:3});
  h.decision({active:true,serial:4,generation:3,token:11,effect:'A',requested:'E',suggested:'D',letters:'DFGH'});
  h.ui.update();
  h.decisionConfirm().events.get('click')();
  await h.tick();
  h.feedback({serial:37,stage:'needs_decision',generation:3});
  h.decision({active:true,serial:9,generation:3,token:12,effect:'B',requested:'E',suggested:'D',letters:'DFGH'});
  h.ui.update();
  h.decisionConfirm().events.get('click')();
  await h.tick();
  assert.equal(resolvers.length,2);
  resolvers[0].resolve({ok:true,afxStatus:'queued'});
  await h.tick();
  assert.equal(h.decisionBox().hidden,false,'A success does not hide B');
  assert.equal(h.decisionConfirm().disabled,true,'A success does not clear B pending busy');
  resolvers[1].resolve({ok:true,afxStatus:'queued'});
  await h.tick();
  assert.equal(h.decisionBox().hidden,true,'B success retires its own controls');
 }
 // A same-decision failure still permits one fresh explicit retry.
 {
  const resolvers=[];
  const h=harness({},null,request=>new Promise(resolve=>resolvers.push({request,resolve})));
  h.state.afx=[];
  h.feedback({serial:38,stage:'needs_decision',generation:3});
  h.decision({active:true,serial:4,generation:3,token:11,effect:'A',requested:'E',suggested:'D',letters:'DFGH'});
  h.ui.update();
  h.decisionConfirm().events.get('click')();
  await h.tick();
  resolvers[0].resolve({ok:false,error:'transaction_pending'});
  await h.tick();
  assert.equal(h.errors.length,1,'a same-decision failure is reported once');
  assert.equal(h.decisionConfirm().disabled,false,'a same-decision failure re-enables confirm');
  h.decisionConfirm().events.get('click')();
  await h.tick();
  assert.equal(resolvers.length,2,'a fresh gesture is one new request');
 }
 console.log('PASS imported control receipt ownership, coalescing, scheduling lead and bounded retries');
 console.log('PASS imported control lifecycle: generation, stale take, supersession, close, track and escaping');
 console.log('PASS native import feedback: first-import refusal, queued/ready, cancelled, hostile text and late-document suppression');
 console.log('PASS native letter decision: explicit confirm/cancel, availability refresh, hostile text and late-document suppression');
 console.log('PASS decision-action ownership: rendered serial/token binding, scoped cancel, per-decision busy and late-reply fencing');
};
