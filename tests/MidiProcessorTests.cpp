#include "plugin/Processor.h"
#include "plugin/DeviceOutputLatency.h"
#include "core/DeviceCallbackScope.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include <cstdlib>
#include <iostream>
#include <new>
#include <limits>
#include <cmath>
#include <string_view>
#include <atomic>
#include <thread>
namespace {thread_local bool audioWatch=false;std::atomic<int> audioAllocations{0};void check(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}}
void* operator new(std::size_t n){if(audioWatch)++audioAllocations;if(auto* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void operator delete(void* p) noexcept {if(audioWatch)++audioAllocations;std::free(p);}
void* operator new[](std::size_t n){return ::operator new(n);}void operator delete[](void* p) noexcept {::operator delete(p);}
void operator delete(void* p,std::size_t) noexcept {::operator delete(p);}void operator delete[](void* p,std::size_t) noexcept {::operator delete(p);}
void deviceSplitTests(bool&,std::atomic<int>&);
void meterCleanupTimerTests(bool&,std::atomic<int>&,unsigned part=0);
class TestPlayHead final : public juce::AudioPlayHead {
public:
 juce::Optional<PositionInfo> position;
 mutable unsigned calls=0,outsideAudio=0;
 juce::Optional<PositionInfo> getPosition() const override {++calls;if(!audioWatch)++outsideAudio;return position;}
};
namespace {
double controlledClockSeconds=0;
unsigned clockInAudio=0,clockOutsideAudio=0;
double controlledProcessorClock() noexcept {
 if(audioWatch)++clockInAudio;else ++clockOutsideAudio;
 return controlledClockSeconds;
}
}
class StateHostListener final : public juce::AudioProcessorListener {
public:
 unsigned changes=0; bool rescan=false,dirty=false;
 void audioProcessorParameterChanged(juce::AudioProcessor*,int,float) override {}
 void audioProcessorChanged(juce::AudioProcessor*,const ChangeDetails& details) override {
  ++changes;rescan=details.parameterInfoChanged;dirty=details.nonParameterStateChanged;
 }
};
void tapTempoProcessorTests(int block){
 auto processor=std::make_unique<AionProcessor>();
 processor->setPlayConfigDetails(2,2,48000,block);
 processor->prepareToPlay(48000,block);
 const auto snapshot=[&]{return processor->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
 const auto tap=[&]{return processor->request({juce::JSON::parse(R"({"operation":"tapTempo"})")});};
 const auto initial=snapshot();
 const auto initialTempoIntent=initial["arpTempoIntent"].toString().getLargeIntValue();
 const auto first=tap();
 check(first.getProperty("ok",false)&&first["status"].toString()=="armed","First native tap arms");
 check(static_cast<double>(first["bpm"])==static_cast<double>(initial["syncBpm"])&&static_cast<double>(first["syncBpm"])==static_cast<double>(initial["syncBpm"]),"First tap never changes BPM");
 check(static_cast<int>(first["intervals"])==0,"Armed tap stores no interval");
 juce::Thread::sleep(450);
 const auto applied=tap();
 check(applied["status"].toString()=="applied","Second spaced tap applies native tempo");
 const auto appliedBpm=static_cast<double>(applied["bpm"]);
 check(appliedBpm>=70&&appliedBpm<=160,"Applied BPM matches the measured tap interval");
 const auto parameterBpm=static_cast<double>(processor->parameters.getRawParameterValue("syncBpm")->load());
 check(static_cast<double>(applied["syncBpm"])==appliedBpm&&parameterBpm==appliedBpm,"Accepted tap routes through the existing BPM parameter");
 check(static_cast<int>(applied["intervals"])==1,"Accepted interval is retained once");
 check(applied["arpTempoIntent"].toString().getLargeIntValue()>initialTempoIntent,"Accepted tap follows the existing timing/Arp ordering service");
 const auto after=snapshot();
 check(after["lastRequestId"]==initial["lastRequestId"]&&after["tracks"].size()==initial["tracks"].size(),"Tap tempo does not enqueue a loop/transport command");
 for(int i=0;i<after["tracks"].size();++i)check(after["tracks"][i]["state"].toString()==initial["tracks"][i]["state"].toString(),"Tap tempo leaves every loop state unchanged");
 check(processor->request({juce::JSON::parse(R"({"operation":"setParameter","id":"syncBpm","value":111})")}).getProperty("ok",false),"Manual BPM edit accepted");
 const auto afterManual=tap();
 check(afterManual["status"].toString()=="armed"&&static_cast<double>(afterManual["bpm"])==111,"Manual tempo edit starts a fresh tap sequence");
 juce::Thread::sleep(450);
 check(tap()["status"].toString()=="applied","Fresh tap sequence applies after a manual edit");
 processor->prepareToPlay(48000,block);
 const auto afterPrepare=tap();
 check(afterPrepare["status"].toString()=="armed","Reconfigure clears stale tap history");
 std::cout<<"PASS: native tap-tempo message routing, first-tap arm, applied BPM ownership and manual/reconfigure reset at "<<block<<"\n";
}
// Native INPUT mixer strip Learn/Clear/Cancel/Reload through the same mapping
// UI and message-owned command/state path as the loop controls.
void inputStripMidiTests(int block){
 auto p=std::make_unique<AionProcessor>();p->setPlayConfigDetails(2,2,8000,block);p->prepareToPlay(8000,block);
 const auto rpc=[&](const char* text){auto v=p->request({juce::JSON::parse(text)});check(v.getProperty("ok",false),text);return v;};
 const auto snapshot=[&]{return rpc(R"({"operation":"snapshot"})");};
 const auto input=[&](const juce::var& state){return state["mixer"]["inputs"][0];};
 rpc(R"({"operation":"midiConfig","action":"enable","enabled":true})");
 juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;
 const auto run=[&]{audio.clear();audioWatch=true;p->processBlock(audio,midi);audioWatch=false;midi.clear();return snapshot();};
 // One empty callback publishes the acknowledged mapping into the audio view.
 const auto settle=[&]{run();};
 // Continuous CC learn for INPUT trim.
 rpc(R"({"operation":"midiConfig","action":"learn","target":179})");
 midi.addEvent(juce::MidiMessage::controllerEvent(1,20,64),0);auto state=run();
 check(std::abs(static_cast<double>(input(state)["trim"])-1.0)<1e-9,"INPUT trim learn packet is consumed without moving the control");
 settle();state=snapshot();
 check(static_cast<int>(state["midi"]["bindings"][179])==aion::midiBinding(2,20),"INPUT trim learns one CC");
 midi.addEvent(juce::MidiMessage::controllerEvent(1,20,127),0);state=run();
 check(std::abs(static_cast<double>(input(state)["trim"])-2.0)<1e-6,"INPUT trim follows its learned CC");
 // Reload keeps the binding and the mixer value; an explicit clear stops it.
 juce::MemoryBlock saved;p->getStateInformation(saved);
 rpc(R"({"operation":"midiConfig","action":"clear","target":179})");settle();
 midi.addEvent(juce::MidiMessage::controllerEvent(1,20,0),0);state=run();
 check(static_cast<int>(state["midi"]["bindings"][179])==0&&std::abs(static_cast<double>(input(state)["trim"])-2.0)<1e-6,"cleared INPUT trim ignores later CC");
 p->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
 midi.addEvent(juce::MidiMessage::controllerEvent(1,20,10),0);state=run();
 check(static_cast<int>(state["midi"]["bindings"][179])==aion::midiBinding(2,20)&&std::abs(static_cast<double>(input(state)["trim"])-10.0*2.0/127.0)<1e-6,"INPUT trim binding survives save/reload");
 // Discrete INPUT mute/solo are latched buttons, never transport or SUS owners.
 const auto trackState=[&](const juce::var& s){juce::String text;for(int i=0;i<s["tracks"].size();++i)text+=s["tracks"][i]["state"].toString()+",";return text;};
 const auto beforeTracks=trackState(state);
 rpc(R"({"operation":"midiConfig","action":"learn","target":182})");
 midi.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8{100}),0);run();settle();
 midi.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8{100}),0);state=run();
 check(static_cast<bool>(input(state)["mute"])&&!static_cast<bool>(state["midi"]["sustain"]),"INPUT mute latches without SUS");
 midi.addEvent(juce::MidiMessage::noteOff(1,60),0);run();
 midi.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8{100}),0);state=run();
 check(!static_cast<bool>(input(state)["mute"]),"INPUT mute release does not restore a momentary action");
 check(trackState(state)==beforeTracks,"INPUT mute never touches loop transport or clips");
 rpc(R"({"operation":"midiConfig","action":"learn","target":183})");
 midi.addEvent(juce::MidiMessage::controllerEvent(1,21,127),0);run();settle();
 midi.addEvent(juce::MidiMessage::controllerEvent(1,21,0),0);run();
 midi.addEvent(juce::MidiMessage::controllerEvent(1,21,127),0);state=run();
 check(static_cast<bool>(input(state)["solo"]),"INPUT solo toggles on a rearmed CC edge");
 // Explicit learn cancellation leaves the control unassigned and inert.
 rpc(R"({"operation":"midiConfig","action":"learn","target":180})");
 rpc(R"({"operation":"midiConfig","action":"cancelLearn"})");
 midi.addEvent(juce::MidiMessage::controllerEvent(1,22,64),0);state=run();
 check(static_cast<int>(state["midi"]["bindings"][180])==0&&std::abs(static_cast<double>(input(state)["fader"])-1.0)<1e-9,"cancelled INPUT fader learn is inert");
 std::cout<<"PASS: INPUT trim/fader/pan/mute/solo share MIDI learn/clear/cancel/reload and never steal transport or SUS at "<<block<<"\n";
}
void trackerProcessorTests(int block){
 auto p=std::make_unique<AionProcessor>();
 p->setPlayConfigDetails(2,2,8000,block);p->prepareToPlay(8000,block);
 const auto rpc=[&](const char* text){auto v=p->request({juce::JSON::parse(text)});check(v.getProperty("ok",false),text);return v;};
 const auto attempt=[&](const char* text){return p->request({juce::JSON::parse(text)});};
 const auto snapshot=[&]{return rpc(R"({"operation":"snapshot"})");};
 rpc(R"({"operation":"setParameter","id":"syncMode","value":0})");
 rpc(R"({"operation":"setParameter","id":"syncBpm","value":999})");
 rpc(R"({"operation":"setParameter","id":"syncNum","value":1})");
 auto state=snapshot();
 auto song=rpc(R"({"operation":"tracker","action":"get"})");
 check(song["song"]["patterns"].size()==1&&song["song"]["playlist"].size()==1,"Default native tracker song");
 check(static_cast<int>(state["tracker"]["patternCount"])==1&&!static_cast<bool>(state["tracker"]["playing"]),"Tracker snapshot starts stopped");
 rpc(R"({"operation":"tracker","action":"setPattern","index":0,"rows":4,"data":{"0_0":"MUT","1_0":"UNM","2_0":"MUT","3_0":"UNM"}})");
 rpc(R"({"operation":"tracker","action":"setPlaylist","playlist":[0,99]})");
 rpc(R"({"operation":"tracker","action":"setMode","mode":"song"})");
 rpc(R"({"operation":"tracker","action":"selectPattern","index":0})");
 song=rpc(R"({"operation":"tracker","action":"get"})");
 check(static_cast<int>(song["song"]["patterns"][0]["rows"])==4&&song["song"]["patterns"][0]["data"]["0_0"].toString()=="MUT","Tracker pattern edit persists");
 check(song["song"]["playlist"].size()==1,"Tracker playlist normalization drops out-of-range entries");
 rpc(R"({"operation":"tracker","action":"play","row":0,"playlistIndex":0})");
 juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;
 const auto allocationBase=audioAllocations.load();
 int samples=0,muteFrame=-1,unmuteFrame=-1;
 while(samples<1500){
  audio.clear();audioWatch=true;p->processBlock(audio,midi);audioWatch=false;samples+=block;
  state=snapshot();
  const bool muted=static_cast<bool>(state["tracks"][0]["muted"]);
  if(muted&&muteFrame<0)muteFrame=samples;
  if(!muted&&muteFrame>=0&&unmuteFrame<0)unmuteFrame=samples;
 }
 const double rowSamples=std::max(0.1*8000.0,(60.0/999.0)*1.0*8000.0);
 check(muteFrame>0&&muteFrame<=400+block,"Tracker MUT row applied on the native clock");
 check(unmuteFrame>muteFrame&&unmuteFrame<=400+rowSamples+block,"Tracker UNM row applied on the next row");
 check(static_cast<bool>(state["tracker"]["playing"])&&static_cast<int>(state["tracker"]["row"])>=1,"Tracker playback publishes row progress");
 check(audioAllocations.load()==allocationBase,"Tracker callback performs zero new/delete");
 rpc(R"({"operation":"tracker","action":"pause"})");
 audio.clear();p->processBlock(audio,midi);state=snapshot();
 check(!static_cast<bool>(state["tracker"]["playing"])&&static_cast<int>(state["tracker"]["row"])==2,
   "Tracker pause stops scheduling at the next-row cursor");
 rpc(R"({"operation":"tracker","action":"stop"})");
 audio.clear();p->processBlock(audio,midi);state=snapshot();
 check(!static_cast<bool>(state["tracker"]["playing"])&&static_cast<int>(state["tracker"]["row"])==0
   &&static_cast<int>(state["tracker"]["playlistIndex"])==0,"Tracker STOP ends scheduling and resets position");
 // Versioned state roundtrip preserves the song and older states stay valid.
 juce::MemoryBlock saved;p->getStateInformation(saved);
 auto q=std::make_unique<AionProcessor>();q->setPlayConfigDetails(2,2,8000,block);q->prepareToPlay(8000,block);
 q->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
 auto restored=q->request({juce::JSON::parse(R"({"operation":"tracker","action":"get"})")});
 check(static_cast<int>(restored["song"]["patterns"][0]["rows"])==4&&restored["song"]["patterns"][0]["data"]["0_0"].toString()=="MUT"
   &&restored["song"]["patterns"][0]["data"]["1_0"].toString()=="UNM","Tracker song survives versioned state save/load");
 // Original .trk schema stays readable/writable through the shared operation.
 auto exported=rpc(R"({"operation":"tracker","action":"save"})");
 check(static_cast<int>(exported["song"]["loopColumns"])==20&&static_cast<int>(exported["song"]["droneColumns"])==0
   &&exported["song"]["patterns"][0]["data"]["0_0"].toString()=="MUT","Tracker exports the original .trk schema");
 rpc(R"({"operation":"tracker","action":"clonePattern","index":0})");
 rpc(R"({"operation":"tracker","action":"setCell","pattern":1,"row":0,"column":0,"command":"OFF"})");
 rpc(R"({"operation":"tracker","action":"clearCell","pattern":1,"row":0,"column":0})");
 rpc(R"({"operation":"tracker","action":"setPlaylist","playlist":[0,1]})");
 rpc(R"({"operation":"tracker","action":"deletePattern","index":0})");
 song=rpc(R"({"operation":"tracker","action":"get"})");
 check(static_cast<int>(song["tracker"]["patternCount"])==1&&song["song"]["playlist"].size()==2,"Tracker clone/clear/delete remaps the playlist");
 // Malformed edits reject without changing the accepted song.
 const auto revision=song["tracker"]["revision"];
 check(!attempt(R"({"operation":"tracker","action":"setPattern","index":5})").getProperty("ok",false),"Tracker rejects a pattern gap");
 check(!attempt(R"({"operation":"tracker","action":"setPattern","index":0,"rows":0})").getProperty("ok",false),"Tracker rejects zero rows");
 check(!attempt(R"({"operation":"tracker","action":"setPattern","index":0,"data":{"0_x":"ON"}})").getProperty("ok",false),"Tracker rejects a malformed cell key");
 check(!attempt(R"({"operation":"tracker","action":"setPattern","index":0,"data":"short"})").getProperty("ok",false),"Tracker rejects a malformed compact pattern");
 check(!attempt(R"({"operation":"tracker","action":"setCell","pattern":0,"row":0,"column":20,"command":"ON"})").getProperty("ok",false),"Tracker rejects a column outside the loop bank");
 check(!attempt(R"({"operation":"tracker","action":"setCell","pattern":0,"row":0,"column":0,"command":"XX"})").getProperty("ok",false),"Tracker rejects an unknown command");
 song=rpc(R"({"operation":"tracker","action":"get"})");
 check(song["tracker"]["revision"]==revision,"Rejected tracker edits leave the song revision unchanged");
 rpc(R"({"operation":"tracker","action":"setPattern","index":0,"rows":512})");
 check(!attempt(R"({"operation":"tracker","action":"addRow","index":0})").getProperty("ok",false),"Tracker rejects more than 512 rows");
 // State reload stops an active tracker; stale rows must not resurrect after restore.
 juce::MemoryBlock beforePlayback;p->getStateInformation(beforePlayback);
 rpc(R"({"operation":"tracker","action":"play","mode":"pattern","pattern":0,"row":0,"playlistIndex":0})");
 audio.clear();p->processBlock(audio,midi);state=snapshot();
 check(static_cast<bool>(state["tracker"]["playing"]),"Tracker active before state reload");
 p->setStateInformation(beforePlayback.getData(),static_cast<int>(beforePlayback.getSize()));
 for(int n=0;n<8;++n){audio.clear();p->processBlock(audio,midi);state=snapshot();}
 check(!static_cast<bool>(state["tracker"]["playing"])&&static_cast<int>(state["tracker"]["row"])==0
   &&static_cast<int>(state["tracker"]["playlistIndex"])==0,"State reload cancels tracker playback without stale resurrection");
 // Non-ASCII compact/state code units reject rather than truncating to ASCII.
 rpc(R"({"operation":"tracker","action":"setPattern","index":0,"rows":1,"data":"...................."})");
 {
  auto beforeAscii=rpc(R"({"operation":"tracker","action":"get"})");
  const auto beforeRevision=beforeAscii["tracker"]["revision"];
  for(const juce::juce_wchar code:{juce::juce_wchar(0x014e),juce::juce_wchar(0x012e),juce::juce_wchar(0x0146),
                                   juce::juce_wchar(0x014d),juce::juce_wchar(0x0155),juce::juce_wchar(0x014c)}){
   auto request=juce::JSON::parse(R"({"operation":"tracker","action":"setPattern","index":0,"rows":1})");
   request.getDynamicObject()->setProperty("data",
       juce::String::charToString(code)+juce::String::repeatedString(".",19));
   const auto reply=p->request({request});
   check(!reply.getProperty("ok",false),"Non-ASCII compact pattern code unit rejects");
  }
  auto afterAscii=rpc(R"({"operation":"tracker","action":"get"})");
  check(afterAscii["tracker"]["revision"]==beforeRevision
        &&juce::JSON::toString(afterAscii["song"])==juce::JSON::toString(beforeAscii["song"]),
        "Non-ASCII pattern rejection leaves the song unchanged");
  rpc(R"({"operation":"tracker","action":"setPattern","index":0,"rows":1,"data":"N..................."})");
  juce::MemoryBlock validState;p->getStateInformation(validState);
  auto xml=juce::AudioProcessor::getXmlFromBinary(validState.getData(),static_cast<int>(validState.getSize()));
  check(xml!=nullptr,"Tracker XML state present");
  auto* trackerState=xml->getChildByName("TrackerState");
  check(trackerState!=nullptr,"TrackerState node present");
  auto* patternNode=trackerState->getChildByName("Pattern");
  check(patternNode!=nullptr&&patternNode->getIntAttribute("rows")==1,"Tracker pattern state node present");
  patternNode->setAttribute("data",juce::String::charToString(juce::juce_wchar(0x014e))
      +juce::String::repeatedString(".",19));
  juce::MemoryBlock malformed;juce::AudioProcessor::copyXmlToBinary(*xml,malformed);
  p->setStateInformation(malformed.getData(),static_cast<int>(malformed.getSize()));
  auto preserved=rpc(R"({"operation":"tracker","action":"get"})");
  check(static_cast<int>(preserved["song"]["patterns"][0]["rows"])==1
        &&preserved["song"]["patterns"][0]["data"]["0_0"].toString()=="ON",
        "Malformed non-ASCII TrackerState rejects without rewriting the song");
 }
 // Play admission/publication atomicity on a full tracker start queue and
 // durable dirty tracking for persisted mode/selection changes.
 {
  auto queueP=std::make_unique<AionProcessor>();
  queueP->setPlayConfigDetails(2,2,8000,block);queueP->prepareToPlay(8000,block);
  const auto qrpc=[&](const char* text){
   auto v=queueP->request({juce::JSON::parse(text)});check(v.getProperty("ok",false),text);return v;};
  const auto qattempt=[&](const juce::var& request){return queueP->request({request});};
  qrpc(R"({"operation":"setParameter","id":"syncMode","value":0})");
  qrpc(R"({"operation":"setParameter","id":"syncBpm","value":999})");
  qrpc(R"({"operation":"tracker","action":"setPattern","index":0,"rows":1,"data":"M..................."})");
  qrpc(R"({"operation":"tracker","action":"addPattern"})");
  qrpc(R"({"operation":"tracker","action":"setPattern","index":1,"rows":1,"data":"U..................."})");
  qrpc(R"({"operation":"tracker","action":"setMode","mode":"pattern"})");
  qrpc(R"({"operation":"tracker","action":"selectPattern","index":0})");
  const auto beforeQueue=qrpc(R"({"operation":"tracker","action":"get"})");
  const auto queuedRevision=beforeQueue["tracker"]["revision"];
  for(int n=0;n<7;++n)qrpc(R"({"operation":"tracker","action":"play","mode":"pattern","pattern":0})");
  auto rejectedSelection=juce::JSON::parse(R"({"operation":"tracker","action":"play","mode":"pattern","pattern":1})");
  auto rejectedMode=juce::JSON::parse(R"({"operation":"tracker","action":"play","mode":"song"})");
  check(!qattempt(rejectedSelection).getProperty("ok",false),"Full tracker start queue rejects changed selection");
  check(!qattempt(rejectedMode).getProperty("ok",false),"Full tracker start queue rejects changed mode");
  const auto afterReject=queueP->request({juce::JSON::parse(R"({"operation":"tracker","action":"get"})")});
  check(afterReject["tracker"]["revision"]==queuedRevision
        &&static_cast<int>(afterReject["tracker"]["selectedPattern"])==0
        &&afterReject["tracker"]["mode"].toString()=="pattern"
        &&juce::JSON::toString(afterReject["song"])==juce::JSON::toString(beforeQueue["song"]),
        "Queue-full play rejection leaves persisted mode/selection and revision untouched");
  // Drain queued same-snapshot starts and verify the rejected selection never appears.
  juce::AudioBuffer<float> queueAudio(2,block);juce::MidiBuffer queueMidi;
  for(int n=0;n<3;++n){
   queueAudio.clear();queueP->processBlock(queueAudio,queueMidi);
   auto view=queueP->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
   check(static_cast<int>(view["tracker"]["selectedPattern"])==0&&view["tracker"]["mode"].toString()=="pattern",
         "Rejected play never publishes a transient mode/selection snapshot");
  }
  qrpc(R"({"operation":"tracker","action":"stop"})");
  queueAudio.clear();queueP->processBlock(queueAudio,queueMidi);
  // Omitted/empty tracker action is the read-only status projection, never a
  // durable edit for project revision or autosave dirtiness.
  const auto editBeforeReadOnly=queueP->projectOpenEditRevisionForTest();
  const auto omittedReadOnly=queueP->request({juce::JSON::parse(R"({"operation":"tracker"})")});
  const auto emptyReadOnly=queueP->request({juce::JSON::parse(R"({"operation":"tracker","action":""})")});
  check(omittedReadOnly.getProperty("ok",false)&&emptyReadOnly.getProperty("ok",false)
        &&omittedReadOnly["tracker"].getDynamicObject()!=nullptr
        &&emptyReadOnly["tracker"].getDynamicObject()!=nullptr,
        "Omitted and empty tracker action return the status projection");
  check(queueP->projectOpenEditRevisionForTest()==editBeforeReadOnly,
        "Omitted and empty tracker action do not mark project revision dirty");
  const auto editBeforeNoChange=queueP->projectOpenEditRevisionForTest();
  qrpc(R"({"operation":"tracker","action":"play","mode":"pattern","pattern":0})");
  check(queueP->projectOpenEditRevisionForTest()==editBeforeNoChange,
        "Play without persisted mode/selection change is not a durable edit");
  qrpc(R"({"operation":"tracker","action":"stop"})");
  queueAudio.clear();queueP->processBlock(queueAudio,queueMidi);
  qrpc(R"({"operation":"tracker","action":"play","mode":"song","pattern":0})");
  check(queueP->projectOpenEditRevisionForTest()==editBeforeNoChange+1,
        "Play changing persisted mode marks project revision dirty");
  qrpc(R"({"operation":"tracker","action":"stop"})");
  queueAudio.clear();queueP->processBlock(queueAudio,queueMidi);
  qrpc(R"({"operation":"tracker","action":"play","mode":"song","pattern":0})");
  check(queueP->projectOpenEditRevisionForTest()==editBeforeNoChange+1,
        "Repeated play with same persisted mode/selection is not durable");
  qrpc(R"({"operation":"tracker","action":"stop"})");
  queueAudio.clear();queueP->processBlock(queueAudio,queueMidi);
  qrpc(R"({"operation":"tracker","action":"play","mode":"pattern","pattern":1})");
  check(queueP->projectOpenEditRevisionForTest()==editBeforeNoChange+2,
        "Play changing persisted pattern selection marks project revision dirty");
 }
 // Canonical native .trk import: validation/pruning, stop/reset/select and
 // atomic rollback while playing.
 {
  auto loadP=std::make_unique<AionProcessor>();
  loadP->setPlayConfigDetails(2,2,8000,block);loadP->prepareToPlay(8000,block);
  const auto lrpc=[&](const char* text){
   auto v=loadP->request({juce::JSON::parse(text)});check(v.getProperty("ok",false),text);return v;};
  const auto lattempt=[&](const char* text){return loadP->request({juce::JSON::parse(text)});};
  lrpc(R"({"operation":"setParameter","id":"syncMode","value":0})");
  lrpc(R"({"operation":"setParameter","id":"syncBpm","value":999})");
  auto narrow=lrpc(R"({"operation":"tracker","action":"load","song":{"type":"ascii_tracker_song","loopColumns":4,"playlist":[0],"patterns":[{"rows":1,"data":{"0_0":"ON","0_3":"MUT","0_4":"UNM","0_19":"LOP","0_20":"OFF"}}]}})");
  auto narrowData=narrow["song"]["patterns"][0]["data"];
  check(static_cast<int>(narrow["song"]["loopColumns"])==20&&static_cast<int>(narrow["song"]["droneColumns"])==0
        &&narrowData.getDynamicObject()->getProperties().size()==2
        &&narrowData["0_0"].toString()=="ON"&&narrowData["0_3"].toString()=="MUT"
        &&!narrowData.hasProperty("0_4")&&!narrowData.hasProperty("0_19")&&!narrowData.hasProperty("0_20"),
        "Narrow .trk import prunes non-loop columns without shifting them onto loops");
  check(static_cast<int>(narrow["tracker"]["selectedPattern"])==0&&static_cast<int>(narrow["tracker"]["row"])==0
        &&static_cast<int>(narrow["tracker"]["playlistIndex"])==0&&!static_cast<bool>(narrow["tracker"]["playing"]),
        "Native .trk import selects pattern zero and resets cursor");
  auto wide=lrpc(R"({"operation":"tracker","action":"load","song":{"type":"ascii_tracker_song","loopColumns":20,"playlist":[1,0,9],"patterns":[{"rows":2,"data":{"0_0":"ON","1_19":"LOP","0_20":"MUT","1_25":"OFF"}},{"rows":1,"data":{"0_5":"UNM"}}]}})");
  auto widePatterns=wide["song"]["patterns"];
  auto wideFirst=widePatterns[0]["data"];
  check(widePatterns.size()==2&&wideFirst.getDynamicObject()->getProperties().size()==2
        &&wideFirst["0_0"].toString()=="ON"&&wideFirst["1_19"].toString()=="LOP"
        &&!wideFirst.hasProperty("0_20")&&!wideFirst.hasProperty("1_25"),
        "Wide .trk import keeps loop columns and drops columns >= 20");
  check(wide["song"]["playlist"].size()==2&&static_cast<int>(wide["song"]["playlist"][0])==1
        &&static_cast<int>(wide["song"]["playlist"][1])==0,
        "Native .trk playlist normalization drops out-of-range entries");
  // Load while playing stops playback, selects pattern zero and resets position.
  auto playSong=lrpc(R"({"operation":"tracker","action":"load","song":{"type":"ascii_tracker_song","loopColumns":20,"playlist":[0],"patterns":[{"rows":2,"data":{"0_0":"MUT","1_0":"UNM"}}]}})");
  check(playSong.getProperty("ok",false),"Playable .trk loads");
  lrpc(R"({"operation":"tracker","action":"play","mode":"pattern","pattern":0})");
  juce::AudioBuffer<float> loadAudio(2,block);juce::MidiBuffer loadMidi;
  for(int n=0;n<4;++n){loadAudio.clear();loadP->processBlock(loadAudio,loadMidi);}
  auto playingSnap=lrpc(R"({"operation":"snapshot"})");
  check(static_cast<bool>(playingSnap["tracker"]["playing"]),"Tracker active before native load");
  auto replaced=lrpc(R"({"operation":"tracker","action":"load","song":{"type":"ascii_tracker_song","loopColumns":20,"playlist":[0],"patterns":[{"rows":1,"data":{"0_1":"LOP"}}]}})");
  check(!static_cast<bool>(replaced["tracker"]["playing"])&&static_cast<int>(replaced["tracker"]["selectedPattern"])==0
        &&static_cast<int>(replaced["tracker"]["row"])==0&&static_cast<int>(replaced["tracker"]["playlistIndex"])==0,
        "Load while playing stops playback and resets/selects deterministically");
  loadAudio.clear();loadP->processBlock(loadAudio,loadMidi);
  auto afterLoadSnap=lrpc(R"({"operation":"snapshot"})");
  check(!static_cast<bool>(afterLoadSnap["tracker"]["playing"])
        &&static_cast<int>(afterLoadSnap["tracker"]["patternCount"])==1,
        "Native load stops active tracker without stale row execution");
  // Load then immediately play before the queued loop stopAll drains: the
  // internal stop preserves the newly admitted tracker playback.
  lrpc(R"({"operation":"tracker","action":"load","song":{"type":"ascii_tracker_song","loopColumns":20,"playlist":[0],"patterns":[{"rows":1,"data":{"0_0":"ON"}}]}})");
  lrpc(R"({"operation":"tracker","action":"play","mode":"pattern","pattern":0})");
  for(int n=0;n<3;++n){loadAudio.clear();loadP->processBlock(loadAudio,loadMidi);}
  auto immediatePlay=lrpc(R"({"operation":"snapshot"})");
  check(static_cast<bool>(immediatePlay["tracker"]["playing"]),
        "Play admitted immediately after native load is not cancelled by queued loop stopAll");
  lrpc(R"({"operation":"tracker","action":"stop"})");
  loadAudio.clear();loadP->processBlock(loadAudio,loadMidi);
  // Malformed mid-document load rejects before any live mutation or stop.
  lrpc(R"({"operation":"tracker","action":"load","song":{"type":"ascii_tracker_song","loopColumns":20,"playlist":[0],"patterns":[{"rows":1,"data":{"0_0":"MUT"}}]}})");
  lrpc(R"({"operation":"tracker","action":"play","mode":"pattern","pattern":0})");
  for(int n=0;n<4;++n){loadAudio.clear();loadP->processBlock(loadAudio,loadMidi);}
  auto beforeBad=lrpc(R"({"operation":"tracker","action":"get"})");
  check(!lattempt(R"({"operation":"tracker","action":"load","song":{"type":"ascii_tracker_song","loopColumns":20,"playlist":[0],"patterns":[{"rows":1,"data":{"0_0":"ON"}},{"rows":1,"data":{"0_0":"BOGUS"}}]}})").getProperty("ok",false),
        "Malformed later pattern rejects complete .trk import");

  check(!lattempt(R"({"operation":"tracker","action":"load","song":{"type":"ascii_tracker_song","bpm":9,"patterns":[{"rows":1,"data":{}}]}})").getProperty("ok",false),
        "Invalid .trk tempo rejects");
  check(!lattempt(R"({"operation":"tracker","action":"load","song":{"type":"ascii_tracker_song","timeSig":{"num":0,"den":4},"patterns":[{"rows":1,"data":{}}]}})").getProperty("ok",false),
        "Invalid .trk time signature rejects");
  check(!lattempt(R"({"operation":"tracker","action":"load","song":{"type":"ascii_tracker_song","patterns":[{"rows":1,"data":{"1_0":"ON"}}]}})").getProperty("ok",false),
        "Out-of-range .trk row rejects");
  auto afterBad=lrpc(R"({"operation":"tracker","action":"get"})");
  check(afterBad["tracker"]["revision"]==beforeBad["tracker"]["revision"]
        &&juce::JSON::toString(afterBad["song"])==juce::JSON::toString(beforeBad["song"]),
        "Malformed .trk load leaves song and revision unchanged");
  auto stillPlaying=lrpc(R"({"operation":"snapshot"})");
  check(static_cast<bool>(stillPlaying["tracker"]["playing"]),
        "Malformed .trk load leaves active playback untouched");
  lrpc(R"({"operation":"tracker","action":"stop"})");
 }
 // Native load must fence old tracker rows before the internal preserveTracker
 // stopAll barrier can execute: an interleaved callback between barrier
 // admission and the old stop must not run an old-song row after stopAll.
 {
  auto raceP=std::make_unique<AionProcessor>();
  raceP->setPlayConfigDetails(2,2,8000,block);raceP->prepareToPlay(8000,block);
  const auto raceRpc=[&](const char* text){
   auto v=raceP->request({juce::JSON::parse(text)});check(v.getProperty("ok",false),text);return v;};
  raceRpc(R"({"operation":"setParameter","id":"syncMode","value":0})");
  raceRpc(R"({"operation":"setParameter","id":"syncBpm","value":999})");
  raceRpc(R"({"operation":"tracker","action":"load","song":{"type":"ascii_tracker_song","loopColumns":20,"playlist":[0],"patterns":[{"rows":2,"data":{"0_0":"MUT","1_0":"UNM"}}]}})");
  raceRpc(R"({"operation":"tracker","action":"play","mode":"pattern","pattern":0,"row":0,"playlistIndex":0})");
  juce::AudioBuffer<float> raceAudio(2,block);juce::MidiBuffer raceMidi;
  for(int total=0;total<384;total+=block){raceAudio.clear();raceP->processBlock(raceAudio,raceMidi);}
  const auto beforeRace=raceRpc(R"({"operation":"snapshot"})");
  check(static_cast<bool>(beforeRace["tracker"]["playing"])
        &&!static_cast<bool>(beforeRace["tracks"][0]["muted"]),
        "Tracker race fixture is playing before the old row deadline");
  int raceCallbacks=0;
  raceP->setTrackerLoadDispatchHookForTest([&]{
   ++raceCallbacks;
   raceAudio.clear();raceP->processBlock(raceAudio,raceMidi);
  });
  const auto raceLoad=raceP->request({juce::JSON::parse(
      R"({"operation":"tracker","action":"load","song":{"type":"ascii_tracker_song","loopColumns":20,"playlist":[0],"patterns":[{"rows":1,"data":{"0_1":"LOP"}}]}})")});
  raceP->setTrackerLoadDispatchHookForTest({});
  check(raceLoad.getProperty("ok",false)&&raceCallbacks==1,
        "Tracker load interleaves one callback after internal stopAll admission");
  const auto afterRace=raceRpc(R"({"operation":"snapshot"})");
  check(!static_cast<bool>(afterRace["tracks"][0]["muted"])
        &&!static_cast<bool>(afterRace["tracker"]["playing"]),
        "Native tracker load cancels old rows before preserveTracker stopAll runs");
 }
 // Restore/content epoch: host restore with colliding revision/count/mode but
 // different cells advances a monotonic status epoch; concurrent host-thread
 // setStateInformation and message-thread play classification exercise the
 // trackerSession lock deterministically.
 {
  auto epochP=std::make_unique<AionProcessor>();
  epochP->setPlayConfigDetails(2,2,8000,block);epochP->prepareToPlay(8000,block);
  const auto erpc=[&](const char* text){
   auto v=epochP->request({juce::JSON::parse(text)});check(v.getProperty("ok",false),text);return v;};
  erpc(R"({"operation":"setParameter","id":"syncMode","value":0})");
  erpc(R"({"operation":"tracker","action":"setPattern","index":0,"rows":2,"data":{"0_0":"MUT","1_0":"UNM"}})");
  erpc(R"({"operation":"tracker","action":"addPattern"})");
  erpc(R"({"operation":"tracker","action":"setPlaylist","playlist":[0,1]})");
  erpc(R"({"operation":"tracker","action":"setMode","mode":"pattern"})");
  erpc(R"({"operation":"tracker","action":"selectPattern","index":0})");
  const auto songA=erpc(R"({"operation":"tracker","action":"get"})");
  const auto revisionA=songA["tracker"]["revision"];
  const auto epochA=static_cast<juce::int64>(songA["tracker"]["epoch"]);
  check(static_cast<int>(songA["tracker"]["patternCount"])==2
        &&static_cast<int>(songA["tracker"]["playlistLength"])==2
        &&static_cast<int>(songA["tracker"]["selectedPattern"])==0
        &&songA["tracker"]["mode"].toString()=="pattern","Tracker epoch fixture baseline");
  juce::MemoryBlock stateA;epochP->getStateInformation(stateA);
  auto xmlB=juce::AudioProcessor::getXmlFromBinary(stateA.getData(),static_cast<int>(stateA.getSize()));
  check(xmlB!=nullptr,"Tracker epoch state XML present");
  auto* trackerNode=xmlB->getChildByName("TrackerState");
  check(trackerNode!=nullptr,"Tracker epoch state node present");
  auto* firstPattern=trackerNode->getChildByName("Pattern");
  check(firstPattern!=nullptr&&firstPattern->getStringAttribute("data").length()==40,
        "Tracker epoch pattern node present");
  auto dataB=firstPattern->getStringAttribute("data");
  dataB=juce::String("F")+dataB.substring(1);
  firstPattern->setAttribute("data",dataB);
  juce::MemoryBlock stateB;juce::AudioProcessor::copyXmlToBinary(*xmlB,stateB);
  epochP->setStateInformation(stateB.getData(),static_cast<int>(stateB.getSize()));
  const auto afterB=erpc(R"({"operation":"tracker","action":"get"})");
  check(afterB["tracker"]["revision"]==revisionA
        &&static_cast<int>(afterB["tracker"]["patternCount"])==2
        &&static_cast<int>(afterB["tracker"]["playlistLength"])==2
        &&static_cast<int>(afterB["tracker"]["selectedPattern"])==0
        &&afterB["tracker"]["mode"].toString()=="pattern"
        &&static_cast<juce::int64>(afterB["tracker"]["epoch"])==epochA+1
        &&afterB["song"]["patterns"][0]["data"]["0_0"].toString()=="OFF"
        &&afterB["song"]["patterns"][0]["data"]["1_0"].toString()=="UNM",
        "Host restore with colliding revision/count/mode advances content epoch and replaces cells");
  epochP->setStateInformation(stateA.getData(),static_cast<int>(stateA.getSize()));
  const auto restoredA=erpc(R"({"operation":"tracker","action":"get"})");
  check(static_cast<juce::int64>(restoredA["tracker"]["epoch"])==epochA+2
        &&restoredA["tracker"]["revision"]==revisionA
        &&restoredA["song"]["patterns"][0]["data"]["0_0"].toString()=="MUT",
        "Restore/content epoch is monotonic across repeated restore and song content returns");
  const auto beforeLoadEpoch=static_cast<juce::int64>(restoredA["tracker"]["epoch"]);
  const auto loadedEpoch=erpc(R"({"operation":"tracker","action":"load","song":{"type":"ascii_tracker_song","loopColumns":20,"playlist":[0],"patterns":[{"rows":1,"data":{"0_0":"ON"}}]}})");
  check(static_cast<juce::int64>(loadedEpoch["tracker"]["epoch"])==beforeLoadEpoch+1,
        "Native .trk load advances content epoch");
  const auto clearedEpoch=erpc(R"({"operation":"tracker","action":"clear"})");
  check(static_cast<juce::int64>(clearedEpoch["tracker"]["epoch"])==beforeLoadEpoch+2,
        "Clear advances content epoch");
  for(unsigned round=0;round<2;++round){
   std::atomic<bool> go{false},hostDone{false};
   std::atomic<unsigned> hostRestores{0};
   std::thread host([&]{
    while(!go.load(std::memory_order_acquire))std::this_thread::yield();
    for(unsigned n=0;n<24;++n){
     epochP->setStateInformation((n%2)?stateA.getData():stateB.getData(),
         static_cast<int>((n%2)?stateA.getSize():stateB.getSize()));
     hostRestores.fetch_add(1,std::memory_order_release);
     std::this_thread::yield();
    }
    hostDone.store(true,std::memory_order_release);
   });
   go.store(true,std::memory_order_release);
   unsigned requests=0;
   while(!hostDone.load(std::memory_order_acquire)||requests<64){
    auto reply=epochP->request({juce::JSON::parse((requests%2)==0
      ? R"({"operation":"tracker","action":"play","mode":"song","pattern":0})"
      : R"({"operation":"tracker","action":"play","mode":"pattern","pattern":0})")});
    check(reply.getProperty("ok",false)||reply["error"].toString().contains("queue is full"),
          "Concurrent tracker play either accepted or rejected only for full queue");
    if(++requests>20000){check(false,"Concurrent tracker restore/request loop did not finish");}
   }
   host.join();
   check(hostRestores.load()==24&&requests>=64,
         "Concurrent host restores and tracker requests both ran");
  }
 }
 std::cout<<"PASS: native tracker transport, pause/stop position, sync rows, state reload, playlist normalization, bounded edits, ASCII validation, queue-full atomicity, durable play dirty tracking, canonical .trk import, restore/content epoch, host-thread concurrency and versioned state at "<<block<<"\n";
}
int main(int argc,char** argv){
 juce::ScopedJuceInitialiser_GUI gui;
 const bool cleanupOnly=argc==2&&std::string_view(argv[1])=="--cleanup-only";
 const bool sourcesOnly=argc==2&&std::string_view(argv[1])=="--cleanup-sources-only";
 const bool timersOnly=argc==2&&std::string_view(argv[1])=="--cleanup-timers-only";
 const bool midiOnly=argc==2&&std::string_view(argv[1])=="--midi-only";
 const bool tapOnly=argc==2&&std::string_view(argv[1])=="--tap-tempo-only";
 const bool cliOnly=argc==2&&std::string_view(argv[1])=="--cli-only";
 check(argc==1||cleanupOnly||sourcesOnly||timersOnly||midiOnly||tapOnly||cliOnly,"Expected MIDI or cleanup suite mode");
 if(tapOnly){tapTempoProcessorTests(64);tapTempoProcessorTests(128);return 0;}
 if(cliOnly){meterCleanupTimerTests(audioWatch,audioAllocations,2);return 0;}
 if(cleanupOnly||sourcesOnly||timersOnly){meterCleanupTimerTests(audioWatch,audioAllocations,timersOnly?2:sourcesOnly?1:0);check(audioAllocations.load()==0,"Cleanup callbacks must perform zero new/delete");return 0;}
 for(int block:{64,128}){
  inputStripMidiTests(block);
  trackerProcessorTests(block);
  AionProcessor* preparing=nullptr;unsigned prepareReads=0;
  const auto snapshot=[](AionProcessor& processor){return processor.request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
  auto p=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},[&]{
   ++prepareReads;
   if(preparing)check(!static_cast<bool>(snapshot(*preparing)["audioReady"]),"Reprepare must hide the previous ready generation before prepare-time IO");
   return aion::DeviceOutputLatency{};
  });
  preparing=p.get();
  juce::MemoryBlock saved;p->getStateInformation(saved);
  check(!static_cast<bool>(snapshot(*p)["audioReady"]),"Unprepared processor cannot advertise ready audio");
  p->setPlayConfigDetails(2,2,48000,block);p->prepareToPlay(48000,block);
  check(!static_cast<bool>(snapshot(*p)["audioReady"]),"Prepare alone cannot make an old or absent view ready");
  juce::AudioBuffer<float> buffer(2,block);juce::MidiBuffer midi;midi.ensureSize(256);
  const auto run=[&]{buffer.clear();audioWatch=true;p->processBlock(buffer,midi);audioWatch=false;return snapshot(*p);};
  auto state=run();check(static_cast<bool>(state["audioReady"]),"A prepared plugin without an owned device becomes ready on its current callback view");
  const auto generation=static_cast<int>(state["generation"]);
  p->releaseResources();state=snapshot(*p);
  check(static_cast<int>(state["generation"])==generation&&!static_cast<bool>(state["audioReady"]),"Released processor must reject its retained generation as ready");
  p->releaseResources();check(!static_cast<bool>(snapshot(*p)["audioReady"]),"Repeated release remains unready");
  p->prepareToPlay(48000,block);
  check(!static_cast<bool>(snapshot(*p)["audioReady"]),"Reprepare cannot revive the old callback view");
  state=run();check(static_cast<bool>(state["audioReady"])&&static_cast<int>(state["generation"])!=generation,"Fresh prepared callback recovers readiness");
  p->prepareToPlay(48000,block); // Reprepare directly from ready, without release.
  check(!static_cast<bool>(snapshot(*p)["audioReady"]),"Direct reprepare keeps old views unready");
  check(static_cast<bool>(run()["audioReady"])&&prepareReads==3,"Direct reprepare recovers only after its fresh callback");
  juce::MemoryBlock after;p->getStateInformation(after);check(saved==after,"Readiness lifecycle does not alter parameter/MIDI state");
 }
 std::cout<<"PASS: processor readiness rejects release, repeated release, prepare-time reentry and stale views; fresh plugin callbacks recover at 64/128 without device ownership or state changes\n";
 deviceSplitTests(audioWatch,audioAllocations);
 for(int block:{64,128}){
  aion::DeviceCallbackBinding owner,other;
  auto p=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},AionProcessor::OutputLatencyReader{},nullptr,&owner);
  p->setPlayConfigDetails(2,2,48000,block);p->prepareToPlay(48000,block);
  juce::MemoryBlock saved;p->getStateInformation(saved);
  juce::AudioBuffer<float> buffer(2,block);juce::MidiBuffer midi;midi.ensureSize(256);
  const auto run=[&]{buffer.clear();audioWatch=true;p->processBlock(buffer,midi);auto stamp=p->inspectCallbackClockAudioThread();audioWatch=false;return stamp;};
  check(!run().deviceEntry.available,"Processor without an enclosing IO callback has no device clock");
  for(unsigned n=0;n<12;++n){
   const auto now=juce::Time::getMillisecondCounterHiRes()*.001;
   aion::DeviceCallbackScope scope(&owner,block,owner.epoch(),now);
   const auto stamp=run();check(stamp.deviceEntry.available&&stamp.deviceEntry.seconds==now&&stamp.deviceEntry.frames==static_cast<unsigned>(block)&&stamp.deviceEntry.serial&&stamp.processorEntry.seconds>=now,"Production processor captures matching device entry before its own counter");
   check(!run().deviceEntry.available,"Second processor call cannot reuse one IO delivery timestamp");
  }
  {aion::DeviceCallbackScope scope(&other,block,other.epoch(),1);check(!run().deviceEntry.available,"Unrelated device owner cannot anchor this processor");}
  {aion::DeviceCallbackScope scope(&owner,block-1,owner.epoch(),1);check(!run().deviceEntry.available,"Mismatched device/processor frame counts reject instead of inventing a sub-block timestamp");}
  {aion::DeviceCallbackScope scope(&owner,block,owner.epoch(),std::numeric_limits<double>::quiet_NaN());check(!run().deviceEntry.available,"Invalid device counter clears prior observation");}
  {aion::DeviceCallbackScope scope(&owner,block,owner.epoch(),1);p->prepareToPlay(48000,block);check(!run().deviceEntry.available,"Reprepare inside waiting IO scope must reject old delivery");}
  p->releaseResources();{aion::DeviceCallbackScope scope(&owner,block,owner.epoch(),1);check(!run().deviceEntry.available,"Stopped device lifecycle cannot retain callback owner");}
  p->prepareToPlay(48000,block);check(!p->inspectCallbackClockAudioThread().deviceEntry.available,"Reprepare clears old delivery tuple");
  {aion::DeviceCallbackScope scope(&owner,block,owner.epoch(),1);check(run().deviceEntry.available,"Reprepare reinstalls current owned device context");}
  juce::MemoryBlock after;p->getStateInformation(after);check(saved==after,"Raw device clock leaves parameter/MIDI serialization unchanged");
 }
 std::cout<<"PASS: production scoped device-entry matching, single use, owner/frame/error/stop/reprepare and state preservation at 64/128\n";
 for(int block:{64,128}){
  clockInAudio=clockOutsideAudio=0;controlledClockSeconds=100;
  auto p=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},AionProcessor::OutputLatencyReader{},&controlledProcessorClock);
  check(clockInAudio==0&&clockOutsideAudio==0,"Clock not queried during construction");
  juce::MemoryBlock saved;p->getStateInformation(saved);
  p->setPlayConfigDetails(2,2,48000,block);p->prepareToPlay(48000,block);
  check(clockOutsideAudio==1&&clockInAudio==0&&!p->inspectCallbackClockAudioThread().processorEntry.available,"Prepare warms clock and clears old observation");
  juce::AudioBuffer<float> buffer(2,block);juce::MidiBuffer midi;midi.ensureSize(256);
  for(unsigned n=0;n<20;++n){
   controlledClockSeconds=n%5==0?std::numeric_limits<double>::quiet_NaN():n%5==1?-1:n%5==2?std::numeric_limits<double>::infinity():n%5==3?0:100+static_cast<double>(n)*.125;
   const int frames=n%4?block:0;buffer.setSize(2,frames,false,false,true);buffer.clear();p->setNonRealtime(n%3==0);
   audioWatch=true;p->processBlock(buffer,midi);const auto clock=p->inspectCallbackClockAudioThread();audioWatch=false;
   check(clock.processorEntry==aion::validatedProcessorClock({controlledClockSeconds,true})&&clockInAudio==n+1&&clockOutsideAudio==1,"Exactly one entry read per live/offline/zero callback; invalid readings clear atomically");
  }
  const auto reads=clockInAudio+clockOutsideAudio;
  p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});juce::MemoryBlock after;p->getStateInformation(after);
  check(saved==after&&clockInAudio+clockOutsideAudio==reads,"Snapshot/state do not sample clock or mutate saved parameters/MIDI");
  const auto generation=p->inspectCallbackClockAudioThread().generation;p->prepareToPlay(48000,block);
  check(clockOutsideAudio==2&&!p->inspectCallbackClockAudioThread().processorEntry.available&&p->inspectCallbackClockAudioThread().serial==0,"Reprepare clears processor entry and warms again");
  buffer.setSize(2,block,false,false,true);buffer.clear();controlledClockSeconds=250;audioWatch=true;p->processBlock(buffer,midi);audioWatch=false;
  check(p->inspectCallbackClockAudioThread().generation!=generation&&p->inspectCallbackClockAudioThread().processorEntry.seconds==250,"Fresh generation receives fresh clock");
 }
 std::cout<<"PASS: actual processor-entry acquisition at 64/128, warm/read counts, invalid/zero/offline/reset, no message/state queries\n";
 for(int block:{64,128}){
  struct Device {
   double rate=48000;int samples=256;unsigned rateCalls=0,latencyCalls=0;bool fail=false;
   double getCurrentSampleRate(){check(!audioWatch,"Device rate queried in processBlock");++rateCalls;return rate;}
   int getOutputLatencyInSamples(){check(!audioWatch,"Device latency queried in processBlock");++latencyCalls;if(fail)throw std::bad_alloc();return samples;}
  } device;
  unsigned reads=0;bool readerThrows=false;
  auto p=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},[&]{check(!audioWatch,"Latency reader reached processBlock");++reads;if(readerThrows)throw std::bad_alloc();return aion::readDeviceOutputLatency(&device);});
  juce::MemoryBlock saved;p->getStateInformation(saved);check(reads==0,"Construction does not query device latency");
  juce::AudioBuffer<float> buffer(2,block);buffer.clear();juce::MidiBuffer midi;midi.ensureSize(256);
  const auto prepare=[&](double rate){p->setPlayConfigDetails(2,2,rate,block);p->prepareToPlay(rate,block);check(p->inspectCallbackClockAudioThread().serial==0,"Prepare clears old callback latency stamp");};
  const auto run=[&]{buffer.clear();audioWatch=true;p->processBlock(buffer,midi);const auto clock=p->inspectCallbackClockAudioThread();audioWatch=false;return clock;};
  prepare(48000);auto clock=run();check(clock.hasOutputLatency&&clock.outputLatencySamples==256&&reads==1&&device.rateCalls==1&&device.latencyCalls==1,"Production prepare captures reported device output latency once");
  const auto generation=clock.generation;device.samples=512;for(unsigned n=0;n<16;++n){clock=run();check(clock.hasOutputLatency&&clock.outputLatencySamples==256&&reads==1,"Callbacks use coherent prepared latency without querying device");}
  prepare(48000);clock=run();check(clock.generation!=generation&&clock.hasOutputLatency&&clock.outputLatencySamples==512&&reads==2,"Reprepare refreshes latency and generation");
  device.rate=44100;prepare(48000);check(!run().hasOutputLatency,"Mismatched device rate is not reinterpreted as prepared output latency");
  device.rate=48000;device.samples=-1;prepare(48000);clock=run();check(!clock.hasOutputLatency&&clock.outputLatencySamples==0,"Negative device report remains missing, never known zero");
  device.fail=true;prepare(48000);check(!run().hasOutputLatency,"Throwing device getter clears old latency");device.fail=false;
  readerThrows=true;prepare(48000);check(!run().hasOutputLatency,"Throwing prepare-time IO provider clears old latency");readerThrows=false;
  device.samples=0;prepare(48000);clock=run();check(clock.hasOutputLatency&&clock.outputLatencySamples==0,"Reported zero remains known zero");
  device.rate=44100;device.samples=128;prepare(44100);clock=run();check(clock.sampleRate==44100&&clock.hasOutputLatency&&clock.outputLatencySamples==128,"Device change refreshes matching-rate report");
  juce::MemoryBlock after;p->getStateInformation(after);check(saved==after,"Device latency metadata does not alter saved parameter/MIDI state");
  auto plugin=std::make_unique<AionProcessor>();plugin->setPlayConfigDetails(2,2,48000,block);plugin->prepareToPlay(48000,block);buffer.clear();audioWatch=true;plugin->processBlock(buffer,midi);audioWatch=false;
  check(!plugin->inspectCallbackClockAudioThread().hasOutputLatency,"Processor without an owned Standalone device does not invent host output latency");
 }
 std::cout<<"PASS: production prepare-only device output latency at 64/128, known zero, missing/error/rate/reset guards, no audio driver queries and unchanged saved state\n";
 // Actual JUCE PositionInfo acquisition: raw callback time is not output time.
 for(int block:{64,128}){
  TestPlayHead head;auto p=std::make_unique<AionProcessor>();p->setPlayConfigDetails(2,2,48000,block);p->prepareToPlay(48000,block);p->setPlayHead(&head);
  juce::AudioBuffer<float> buffer(2,block);buffer.clear();juce::MidiBuffer midi;midi.ensureSize(256);std::uint64_t frame=0;
  for(unsigned n=0;n<32;++n){
   const int frames=n%7?block:0;buffer.setSize(2,frames,false,false,true);buffer.clear();
   juce::AudioPlayHead::PositionInfo position;const auto raw=n%4==1?std::uint64_t{0}:std::numeric_limits<std::uint64_t>::max()-n;
   if(n%4<2)position.setHostTimeNs(raw);
   position.setTimeInSamples(n%2?-48000:999999);position.setTimeInSeconds(n%2?-1:999);head.position=n%4==3?juce::Optional<juce::AudioPlayHead::PositionInfo>{}:juce::Optional<juce::AudioPlayHead::PositionInfo>{position};
   const auto before=juce::Time::getMillisecondCounterHiRes()*.001;
   p->setNonRealtime(n%5==0);audioWatch=true;p->processBlock(buffer,midi);const auto clock=p->inspectCallbackClockAudioThread();audioWatch=false;
   const auto after=juce::Time::getMillisecondCounterHiRes()*.001;
   check(clock.processorEntry.available&&clock.processorEntry.seconds>=before&&clock.processorEntry.seconds<=after,"Real native entry counter is bracketed by same-origin JUCE observations, independently of host time");
   check(aion::validCallbackClock(clock)&&clock.serial==n+1&&clock.beginFrame==frame&&clock.endFrame==frame+frames&&clock.sampleRate==48000,"Production callback captures local block interval, not DAW seek position");
   check(clock.hasHostTimeNs==(n%4<2)&&clock.hostTimeNs==(n%4<2?raw:0)&&clock.nonRealtime==(n%5==0),"Production optional uint64/zero/missing timestamp and offline mode exact");frame+=frames;
  }
  const auto calls=head.calls;p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});juce::MemoryBlock saved;p->getStateInformation(saved);
  check(head.calls==calls&&head.outsideAudio==0,"Timestamp queried once per callback, never from message/state owner");
  const auto generation=p->inspectCallbackClockAudioThread().generation;p->prepareToPlay(48000,block);
  check(p->inspectCallbackClockAudioThread().serial==0&&!p->inspectCallbackClockAudioThread().hasHostTimeNs,"Production prepare clears prior callback timestamp");
  p->setPlayHead(nullptr);buffer.setSize(2,block,false,false,true);buffer.clear();audioWatch=true;p->processBlock(buffer,midi);audioWatch=false;
  check(p->inspectCallbackClockAudioThread().generation!=generation&&!p->inspectCallbackClockAudioThread().hasHostTimeNs,"Detached playhead/reset cannot reuse old timestamp");
 }
 std::cout<<"PASS: production JUCE callback timestamp capture at 64/128, zero frames, optional loss, offline/reset and audio-only host queries\n";
 {
  auto p=std::make_unique<AionProcessor>();
  const auto routing=p->request({juce::JSON::parse(R"({"operation":"midiDevices"})")});
  check(routing.getProperty("ok",false)&&!static_cast<bool>(routing["standalone"])&&!static_cast<bool>(routing["deviceWatchRequested"])&&routing["devices"].size()==0,"Host-routed processor must not probe/watch OS MIDI devices");
  juce::MemoryBlock saved;p->getStateInformation(saved);
  auto* gain=p->parameters.getParameter("masterGain");check(gain!=nullptr,"Master parameter exists");
  const auto originalGain=gain->getValue();
  gain->setValueNotifyingHost(0.75f);
  StateHostListener listener;p->addListener(&listener);
  p->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
  check(listener.changes==1&&listener.rescan&&!listener.dirty,"Accepted state restore must request one host parameter rescan without marking a new edit");
  check(gain->getValue()==originalGain,"State restore recovers original master value");
  juce::MemoryBlock restored;p->getStateInformation(restored);check(saved==restored,"Host notification does not mutate saved state");
  listener.changes=0;
  const char invalid[]="invalid state";p->setStateInformation(invalid,sizeof(invalid));p->setStateInformation(nullptr,0);
  check(listener.changes==0,"Rejected state must not notify host");
  p->getStateInformation(restored);check(saved==restored,"Random/empty state rejection preserves all saved bytes");
  // Paused audio: accepted state updates fill the bounded MIDI settings queue.
  for(unsigned n=0;n<100;++n)p->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
  check(listener.changes>0&&listener.changes<100,"Only queued state restores notify the host");
  listener.changes=0;gain->setValueNotifyingHost(0.5f);
  p->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
  check(listener.changes==0&&gain->getValue()==0.5f,"Queue rejection must preserve current parameters without reporting a successful restore");
  p->removeListener(&listener);
  std::cout<<"PASS: accepted state host rescan, invalid/queue rejection, exact saved-state preservation\n";
 }
 // The production processor must forward host offline mode, including changes
 // after prepare, and commit within the same callback without UI polling sleeps.
 for(int block:{64,128}){
  auto p=std::make_unique<AionProcessor>();p->setPlayConfigDetails(2,2,8000,block);p->prepareToPlay(8000,block);p->setNonRealtime(true);
  const auto rpc=[&](const char* json){auto reply=p->request({juce::JSON::parse(json)});check(reply.getProperty("ok",false),json);return reply;};
  rpc(R"({"operation":"midiConfig","action":"enable","enabled":true})");rpc(R"({"operation":"setParameter","id":"syncMode","value":0})");rpc(R"({"operation":"setParameter","id":"masterGain","value":1})");
  juce::AudioBuffer<float> buffer(2,block);juce::MidiBuffer packets;packets.ensureSize(4096);unsigned frame=0;
  const auto process=[&]{for(int i=0;i<block;++i){buffer.setSample(0,i,static_cast<float>(std::sin((frame+i)*.071)*.3));buffer.setSample(1,i,static_cast<float>(std::cos((frame+i)*.053)*.2));}audioWatch=true;p->processBlock(buffer,packets);audioWatch=false;packets.clear();frame+=block;return rpc(R"({"operation":"snapshot"})");};
  packets.addEvent(juce::MidiMessage::noteOn(1,36,juce::uint8{100}),17);process();packets.addEvent(juce::MidiMessage::noteOff(1,36),0);process();for(int i=0;i<8;++i)process();
  const auto before=rpc(R"({"operation":"snapshot"})");const int length=static_cast<int>(before["tracks"][0]["length"])+17;
  packets.addEvent(juce::MidiMessage::noteOn(1,36,juce::uint8{100}),17);auto state=process();
  check(state["tracks"][0]["state"].toString()=="playing"&&static_cast<int>(state["tracks"][0]["length"])==length,"Host offline mode must finish exact-offset recording within the callback");
  check(static_cast<juce::int64>(state["tracks"][0]["waveformId"])>0,"Offline processor committed an immutable PCM clip");
  for(int i=0;i<4;++i)process();check(buffer.getMagnitude(0,block)>0.01f,"Offline production processor renders actual nonzero recorded PCM");
  p->setNonRealtime(false);process();p->setNonRealtime(true);process();check(static_cast<int>(rpc(R"({"operation":"snapshot"})")["tracks"][0]["length"])==length,"Live/offline switches preserve the committed clip");
 }
 // VST3 program overflow is an atomic block rejection, not synthetic MIDI.
 for(const int block:{64,128}){
  auto p=std::make_unique<AionProcessor>();p->setPlayConfigDetails(2,2,8000,block);p->prepareToPlay(8000,block);
  const auto rpc=[&](const juce::String& text){auto v=p->request({juce::JSON::parse(text)});check(v.getProperty("ok",false),text.toRawUTF8());return v;};
  rpc(R"({"operation":"midiConfig","action":"enable","enabled":true})");rpc(R"({"operation":"setParameter","id":"syncMode","value":0})");
  for(auto* raw:p->getParameters())if(auto* parameter=dynamic_cast<juce::AudioProcessorParameterWithID*>(raw))check(!aion::vst3::programId(juce::VST3ClientExtensions::convertJuceParameterId(parameter->paramID,true)),"Wrapper routing IDs must not collide with existing APVTS parameters");
  check(p->getNumPrograms()==1,"MIDI routing does not fabricate application presets");
  juce::MemoryBlock before,after;p->getStateInformation(before);p->setCurrentProgram(127);p->getStateInformation(after);check(before==after,"Program routing never invokes application preset state changes");
  juce::AudioBuffer<float> audio(2,block);audio.clear();juce::MidiBuffer midi;midi.ensureSize(4096);midi.addEvent(juce::MidiMessage::noteOn(1,36,juce::uint8{100}),17);
  audioWatch=true;p->programInputOverflow();p->processBlock(audio,midi);audioWatch=false;
  auto state=rpc(R"({"operation":"snapshot"})");check(static_cast<int>(state["midi"]["overflows"])==1&&state["tracks"][0]["state"].toString()=="empty"&&midi.getNumEvents()==1&&state["midi"]["recent"].size()==0&&static_cast<int>(state["midi"]["messages"])==0,"Wrapper overflow drops all actions without fabricating/altering raw MIDI");
  audioWatch=true;p->processBlock(audio,midi);audioWatch=false;state=rpc(R"({"operation":"snapshot"})");check(static_cast<int>(state["midi"]["overflows"])==1&&state["tracks"][0]["state"].toString()=="recording"&&static_cast<int>(state["tracks"][0]["length"])==block-17,"Fresh callback recovers after wrapper overflow with exact sample offset");
 }
 std::cout<<"PASS: wrapper routing IDs/APVTS/preset isolation, atomic overflow block rejection/recovery, unchanged raw MIDI and no callback allocations at 64/128\n";
 // Version 3 appends MUTE bindings; old versions retain every existing pedal/CC assignment.
 for(const int version:{1,2,3,4,5,6,7,8,9,10,11,12,13,14}){
  auto p=std::make_unique<AionProcessor>();p->setPlayConfigDetails(2,2,8000,64);p->prepareToPlay(8000,64);juce::MemoryBlock original;p->getStateInformation(original);
  auto xml=juce::AudioProcessor::getXmlFromBinary(original.getData(),static_cast<int>(original.getSize()));auto* stored=xml->getChildByName("MidiSettings");stored->setAttribute("version",version);stored->setAttribute("enabled",1);stored->setAttribute("binding19",static_cast<int>(aion::midiBinding(3,0)));
  const unsigned count=version==1?33u:version==2?73u:version==3?93u:version==4?117u:version==5?124u:version==6?133u:version==7?147u:version==8?153u:version==9?157u:version==10?159u:version==11?167u:version==12?170u:version==13?aion::MidiSettings::inputTrimBase:aion::MidiSettings::bindingCount;for(unsigned i=count;i<aion::MidiSettings::bindingCount;++i)stored->removeAttribute("binding"+juce::String(i));
  if(version>=2){stored->setAttribute("binding33",static_cast<int>(aion::midiBinding(2,11)));stored->setAttribute("binding72",static_cast<int>(aion::midiBinding(2,12,16)));}if(version>=3)stored->setAttribute("binding73",static_cast<int>(aion::midiBinding(1,60)));
  juce::MemoryBlock bytes;juce::AudioProcessor::copyXmlToBinary(*xml,bytes);p->setStateInformation(bytes.getData(),static_cast<int>(bytes.getSize()));juce::MemoryBlock saved;p->getStateInformation(saved);auto migrated=juce::AudioProcessor::getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));const auto* midiState=migrated->getChildByName("MidiSettings");
  check(midiState->getIntAttribute("version")==14&&midiState->getIntAttribute("binding19")==aion::midiBinding(3,0),"Appended INPUT-strip MIDI schema preserves legacy PC0 and writes version 14");check(midiState->getIntAttribute("binding33",-1)==(version>=2?aion::midiBinding(2,11):0)&&midiState->getIntAttribute("binding72",-1)==(version>=2?aion::midiBinding(2,12,16):0),"Native MUTE schema preserves both ends of legacy continuous targets");
  for(unsigned i=73;i<aion::MidiSettings::bindingCount;++i)check(midiState->getIntAttribute("binding"+juce::String(i),-1)==(version>=3&&i==73?aion::midiBinding(1,60):0),"Old states initialise MUTE mappings unassigned");
  juce::AudioBuffer<float> buffer(2,64);buffer.clear();juce::MidiBuffer midi;midi.ensureSize(4096);midi.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8{100}),17);midi.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8{127}),18);midi.addEvent(juce::MidiMessage::noteOff(1,60),19);audioWatch=true;p->processBlock(buffer,midi);audioWatch=false;
  const auto state=p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});check(state["midi"]["bindings"].size()==static_cast<int>(aion::MidiSettings::bindingCount)&&static_cast<bool>(state["tracks"][0]["muted"])==(version>=3)&&state["tracks"][0]["state"].toString()=="empty"&&midi.getNumEvents()==3,"Restored MUTE controls work without an editor, preserve repeats/release and raw MIDI pass-through");
  auto future=juce::AudioProcessor::getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));future->getChildByName("MidiSettings")->setAttribute("version",15);juce::MemoryBlock invalid;juce::AudioProcessor::copyXmlToBinary(*future,invalid);p->setStateInformation(invalid.getData(),static_cast<int>(invalid.getSize()));juce::MemoryBlock after;p->getStateInformation(after);check(after==saved,"Unknown future MIDI schema rejects the entire preset without clearing mappings");
 }
 std::cout<<"PASS: MIDI versions 1/2/3/4 preserve all legacy pedal/CC mappings; persisted MUTE works without editor, repeat/NoteOff isolation, future-schema rejection and no callback allocations\n";
 for(const int block:{64,128}){
  // Real MidiBuffer offsets: panic followed by fresh NoteOn in the same block.
  for(const int channel:{1,16}){
   auto p=std::make_unique<AionProcessor>();p->setPlayConfigDetails(2,2,8000,block);p->prepareToPlay(8000,block);
   const auto rpc=[&](const juce::String& json){auto state=p->request({juce::JSON::parse(json)});check(state.getProperty("ok",false),json.toRawUTF8());return state;};
   rpc(R"({"operation":"midiConfig","action":"enable","enabled":true})");rpc(R"({"operation":"setParameter","id":"syncMode","value":0})");rpc(R"({"operation":"setParameter","id":"inputMonitor","value":0})");rpc(R"({"operation":"setParameter","id":"masterGain","value":1})");
   juce::AudioBuffer<float> buffer(2,block);juce::MidiBuffer packets;packets.ensureSize(4096);unsigned sample=0;
   const auto run=[&]{for(int c=0;c<2;++c)for(int i=0;i<block;++i)buffer.setSample(c,i,static_cast<float>((c?0.3:0.4)*std::sin((sample+i)*(c?0.053:0.071))));sample+=block;const auto count=packets.getNumEvents();audioWatch=true;p->processBlock(buffer,packets);audioWatch=false;check(packets.getNumEvents()==count,"Panic recovery preserves raw MidiBuffer pass-through");packets.clear();return rpc(R"({"operation":"snapshot"})");};
   packets.addEvent(juce::MidiMessage::noteOn(1,48,juce::uint8{100}),0);packets.addEvent(juce::MidiMessage::noteOn(channel,36,juce::uint8{100}),17);run();run();run();packets.addEvent(juce::MidiMessage::noteOff(channel,36),17);auto state=run();
   for(unsigned n=0;n<10000&&state["tracks"][0]["state"].toString()=="finalizing";++n){std::this_thread::sleep_for(std::chrono::milliseconds(1));state=run();}
   check(state["tracks"][0]["state"].toString()=="playing","Recovery processor fixture records real input");const auto waveform=state["tracks"][0]["waveformId"];const auto length=state["tracks"][0]["length"];const auto history=state["tracks"][0]["undoCount"];
   packets.addEvent(juce::MidiMessage::noteOn(1,48,juce::uint8{100}),0);run(); // leave SUS
   for(const int panic:{252,120,123}){
    packets.addEvent(juce::MidiMessage::noteOff(channel,36),0);packets.addEvent(juce::MidiMessage::midiStop(),1);state=run();check(state["tracks"][0]["state"].toString()=="stopped","Recovery processor baseline stopped");
    packets.addEvent(juce::MidiMessage::noteOn(channel,36,juce::uint8{100}),17);state=run();check(state["tracks"][0]["state"].toString()=="playing","Held processor note starts playback");
    packets.addEvent(panic==252?juce::MidiMessage::midiStop():juce::MidiMessage::controllerEvent(16,panic,0),18);packets.addEvent(juce::MidiMessage::noteOn(channel,36,juce::uint8{100}),19);packets.addEvent(juce::MidiMessage::noteOn(channel,36,juce::uint8{127}),20);packets.addEvent(juce::MidiMessage::noteOff(channel,36),21);state=run();
    const auto expected=panic==252?"playing":"stopped";check(state["tracks"][0]["state"].toString()==expected,"Raw panic/fresh/repeated NoteOn offsets must act exactly once in same block");for(int n=0;n<4;++n)state=run();
    check(panic==252?buffer.getMagnitude(0,block)>0.01f:buffer.getMagnitude(0,block)==0,"Actual recovered processor playback renders nonzero/silent PCM");check(state["tracks"][0]["waveformId"]==waveform&&state["tracks"][0]["length"]==length&&state["tracks"][0]["undoCount"]==history,"Actual panic/fresh note preserves clip/history");
   }
   // The last case stops normally; a held SUS play is cancelled and immediately reowned.
   packets.addEvent(juce::MidiMessage::noteOn(1,48,juce::uint8{100}),0);run();packets.addEvent(juce::MidiMessage::noteOn(channel,36,juce::uint8{100}),17);state=run();check(state["tracks"][0]["state"].toString()=="playing","SUS processor starts owned play");packets.addEvent(juce::MidiMessage::controllerEvent(16,120,0),18);packets.addEvent(juce::MidiMessage::noteOn(channel,36,juce::uint8{100}),19);state=run();check(state["tracks"][0]["state"].toString()=="playing","Cancelled SUS play reowns immediately");packets.addEvent(juce::MidiMessage::noteOff(channel,36),17);state=run();check(state["tracks"][0]["state"].toString()=="stopped","Fresh SUS release stops its own resumed play");
   std::cout<<"PASS: actual panic/fresh NoteOn same-block offsets, active-repeat debounce, stereo PCM and SUS ownership on channel "<<channel<<" at "<<block<<" samples\n";
  }
  for(const int zeroChannels:{0,2}){
   auto p=std::make_unique<AionProcessor>();p->setPlayConfigDetails(2,2,8000,block);p->prepareToPlay(8000,block);
   const auto rpc=[&](const char* json){auto reply=p->request({juce::JSON::parse(json)});check(reply.getProperty("ok",false),json);return reply;};
   rpc(R"({"operation":"midiConfig","action":"enable","enabled":true})");rpc(R"({"operation":"setParameter","id":"syncMode","value":0})");
   juce::AudioBuffer<float> normal(2,block),zero(zeroChannels,0);juce::MidiBuffer midi;midi.ensureSize(4096);
   const auto run=[&](bool flush){auto& buffer=flush?zero:normal;if(!flush)for(int c=0;c<2;++c)for(int i=0;i<block;++i)buffer.setSample(c,i,c?-0.1f:0.2f);const auto count=midi.getNumEvents();audioWatch=true;p->processBlock(buffer,midi);audioWatch=false;check(midi.getNumEvents()==count,"Zero callback retains MIDI pass-through");midi.clear();return rpc(R"({"operation":"snapshot"})");};
   midi.addEvent(juce::MidiMessage::noteOn(1,48,juce::uint8{100}),0);midi.addEvent(juce::MidiMessage::noteOn(1,36,juce::uint8{100}),0);auto state=run(true);
   check(state["tracks"][0]["state"].toString()=="recording"&&static_cast<bool>(state["midi"]["sustain"])&&static_cast<juce::int64>(state["frame"])==0,"Actual zero-sample MIDI starts held recording at frame zero");
   run(false);run(false);state=run(false);const auto frame=static_cast<juce::int64>(state["frame"]);check(frame==block*3,"Only nonzero callbacks advance the frame clock");
   rpc(R"({"operation":"midiConfig","action":"learn","target":33})");run(true);midi.addEvent(juce::MidiMessage::noteOff(1,99),0);const juce::uint8 malformed[]={176,120,128};midi.addEvent(malformed,3,0);state=run(true);
   check(state["tracks"][0]["state"].toString()=="recording"&&static_cast<int>(state["midi"]["learnTarget"])==33&&static_cast<int>(state["midi"]["overflows"])==0&&static_cast<juce::int64>(state["frame"])==frame,"Actual harmless/malformed zero MIDI preserves held recording, learn and clock");
   midi.addEvent(juce::MidiMessage::controllerEvent(1,11,0),0);run(true);run(true);midi.addEvent(juce::MidiMessage::controllerEvent(1,11,127),0);state=run(true);
   check(static_cast<int>(state["midi"]["bindings"][33])==aion::midiBinding(2,11)&&static_cast<double>(state["tracks"][0]["volume"])==2&&static_cast<juce::int64>(state["frame"])==frame,"Zero-sample CC learn and continuous control apply without rendering");
   midi.addEvent(juce::MidiMessage::noteOff(1,36),0);state=run(true);
   for(unsigned n=0;n<10000&&state["tracks"][0]["state"].toString()=="finalizing";++n){std::this_thread::sleep_for(std::chrono::milliseconds(1));state=run(true);}
   const auto waveform=static_cast<juce::int64>(state["tracks"][0]["waveformId"]);check(waveform>0&&state["tracks"][0]["state"].toString()=="playing"&&static_cast<int>(state["tracks"][0]["length"])==frame&&static_cast<juce::int64>(state["frame"])==frame,"Zero NoteOff commits the full take without a phantom sample");
   midi.addEvent(juce::MidiMessage::midiStop(),0);state=run(true);check(state["tracks"][0]["state"].toString()=="stopped"&&static_cast<juce::int64>(state["tracks"][0]["waveformId"])==waveform&&static_cast<juce::int64>(state["frame"])==frame,"Zero-sample MIDI Stop takes effect and preserves PCM");
   rpc(R"({"operation":"midiConfig","action":"learn","target":19})");run(true);midi.addEvent(juce::MidiMessage::programChange(1,0),0);run(true);state=run(true);check(static_cast<int>(state["midi"]["bindings"][19])==aion::midiBinding(3,0)&&state["tracks"][19]["state"].toString()=="empty","Zero-sample PC0 learns and consumes its packet");
   midi.addEvent(juce::MidiMessage::programChange(1,0),0);state=run(true);check(state["tracks"][19]["state"].toString()=="recording","Zero-sample PC main task dispatches without requiring rendered samples");
   midi.addEvent(juce::MidiMessage::midiStop(),0);run(true);midi.addEvent(juce::MidiMessage::noteOn(1,48,juce::uint8{100}),1);state=run(true);check(static_cast<int>(state["midi"]["overflows"])==1,"Positive MIDI offset remains invalid in zero callback");
   midi.addEvent(juce::MidiMessage::noteOn(1,48,juce::uint8{100}),-1);state=run(true);check(static_cast<int>(state["midi"]["overflows"])==2&&static_cast<bool>(state["midi"]["sustain"]),"Negative zero-block offset is rejected before mode dispatch");
   for(int n=0;n<257;++n)midi.addEvent(juce::MidiMessage::noteOff(1,99),0);state=run(true);check(static_cast<int>(state["midi"]["overflows"])==3&&static_cast<juce::int64>(state["frame"])==frame,"Zero-sample event cap remains bounded without clock drift");
   midi.addEvent(juce::MidiMessage::noteOn(1,48,juce::uint8{100}),block);state=run(false);check(static_cast<int>(state["midi"]["overflows"])==4&&static_cast<bool>(state["midi"]["sustain"])&&static_cast<juce::int64>(state["frame"])==frame+block,"Ordinary nonzero callback retains exclusive end-offset validation and normal sample clock");
   std::cout<<"PASS: actual zero-sample MidiBuffer held capture/CC learn/PC0/Stop and frame stability with "<<zeroChannels<<" channels between "<<block<<"-sample blocks\n";
  }

  {
   auto p=std::make_unique<AionProcessor>();p->setPlayConfigDetails(2,2,8000,block);p->prepareToPlay(8000,block);
   const auto rpc=[&](const char* json){auto reply=p->request({juce::JSON::parse(json)});check(reply.getProperty("ok",false),json);return reply;};
   rpc(R"({"operation":"midiConfig","action":"enable","enabled":true})");rpc(R"({"operation":"setParameter","id":"syncMode","value":0})");
   juce::AudioBuffer<float> buffer(2,block);juce::MidiBuffer packets;packets.ensureSize(4096);
   const auto run=[&]{for(int c=0;c<2;++c)for(int i=0;i<block;++i)buffer.setSample(c,i,c?-0.1f:0.2f);const auto count=packets.getNumEvents();audioWatch=true;p->processBlock(buffer,packets);audioWatch=false;check(packets.getNumEvents()==count,"Malformed panic preserves incoming raw MIDI");packets.clear();return rpc(R"({"operation":"snapshot"})");};
   packets.addEvent(juce::MidiMessage::noteOn(1,48,juce::uint8{100}),1);packets.addEvent(juce::MidiMessage::noteOn(1,36,juce::uint8{100}),17);run();run();run();
   rpc(R"({"operation":"midiConfig","action":"learn","target":33})");run();
   for(unsigned channel=0;channel<16;++channel)for(unsigned cc:{120u,123u})for(unsigned bad:{128u,255u}){const juce::uint8 bytes[]={static_cast<juce::uint8>(176+channel),static_cast<juce::uint8>(cc),static_cast<juce::uint8>(bad)};packets.addEvent(bytes,3,17);}
   auto state=run();check(state["tracks"][0]["state"].toString()=="recording"&&static_cast<int>(state["midi"]["learnTarget"])==33,"Actual malformed MidiBuffer packets preserve SUS capture and slider learn on every channel");
   rpc(R"({"operation":"midiConfig","action":"cancelLearn"})");run();packets.addEvent(juce::MidiMessage::noteOff(1,36),17);state=run();
   for(unsigned n=0;n<10000&&state["tracks"][0]["state"].toString()=="finalizing";++n){std::this_thread::sleep_for(std::chrono::milliseconds(1));state=run();}
   check(state["tracks"][0]["state"].toString()=="playing"&&static_cast<int>(state["tracks"][0]["length"])>=128,"Real release still commits malformed-packet test audio");
   for(int cc:{120,123}){packets.addEvent(juce::MidiMessage::noteOn(1,36,juce::uint8{100}),17);state=run();check(static_cast<bool>(state["tracks"][0]["muted"]),"Valid panic control starts held mute");packets.addEvent(juce::MidiMessage::controllerEvent(16,cc,0),17);state=run();check(!static_cast<bool>(state["tracks"][0]["muted"]),"Actual valid panic retains cancellation");packets.addEvent(juce::MidiMessage::noteOff(1,36),17);run();}
   std::cout<<"PASS: actual malformed CC120/123 preserves SUS/learn; valid panic still releases at "<<block<<" samples\n";
  }

  {
   TestPlayHead head;auto p=std::make_unique<AionProcessor>();p->setPlayConfigDetails(2,2,48000,block);p->prepareToPlay(48000,block);p->setPlayHead(&head);
   juce::AudioBuffer<float> buffer(2,block);buffer.clear();juce::MidiBuffer midi;midi.ensureSize(256);
   const auto snapshot=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
   const auto run=[&]{audioWatch=true;p->processBlock(buffer,midi);audioWatch=false;return snapshot();};
   auto state=run(),host=state["hostTransport"];check(host.isObject(),"Host transport snapshot must be published");
   check(!static_cast<bool>(host["available"])&&host["bpm"].isVoid()&&host["samplePosition"].isVoid(),"Missing host does not invent timing");
   juce::AudioPlayHead::PositionInfo position;position.setBpm(137.3);position.setPpqPosition(-1.25);position.setTimeInSamples(-12000);position.setTimeInSeconds(-0.25);
   position.setTimeSignature(juce::AudioPlayHead::TimeSignature{7,8});position.setLoopPoints(juce::AudioPlayHead::LoopPoints{-8,6});position.setPpqPositionOfLastBarStart(-3.5);
   position.setIsPlaying(true);position.setIsRecording(true);position.setIsLooping(true);head.position=position;
   state=run();host=state["hostTransport"];
   check(static_cast<bool>(host["available"])&&static_cast<bool>(host["playing"])&&static_cast<bool>(host["recording"])&&static_cast<bool>(host["looping"]),"Host playback/record/cycle state");
   check(static_cast<double>(host["bpm"])==137.3&&static_cast<double>(host["ppq"])==-1.25&&static_cast<juce::int64>(host["samplePosition"])==-12000&&static_cast<double>(host["seconds"])==-0.25,"Fractional tempo and negative preroll remain exact");
   check(static_cast<int>(host["numerator"])==7&&static_cast<int>(host["denominator"])==8&&static_cast<double>(host["loopStartPpq"])==-8&&static_cast<double>(host["loopEndPpq"])==6&&static_cast<double>(host["barStartPpq"])==-3.5,"Host meter/bar/cycle markers");
   check(static_cast<juce::int64>(host["callbackFrame"])==static_cast<juce::int64>(state["frame"])-block,"Host position describes block start, not end");
   check(static_cast<double>(state["syncBpm"])==120,"Observing host tempo never overwrites internal sync settings");
   buffer.setSize(2,0);state=run();host=state["hostTransport"];check(static_cast<juce::int64>(host["callbackFrame"])==static_cast<juce::int64>(state["frame"])&&static_cast<double>(host["bpm"])==137.3,"Zero-sample host callbacks publish position without advancing local time");buffer.setSize(2,block);buffer.clear();
   const auto calls=head.calls;juce::MemoryBlock saved;p->getStateInformation(saved);snapshot();check(head.calls==calls&&head.outsideAudio==0,"Host is queried only once per audio callback, never IPC/state save");
   for(const double invalid:{std::numeric_limits<double>::quiet_NaN(),std::numeric_limits<double>::infinity(),-std::numeric_limits<double>::infinity()}){
    position.setBpm(invalid);position.setPpqPosition(invalid);position.setTimeInSeconds(invalid);position.setPpqPositionOfLastBarStart(invalid);position.setLoopPoints(juce::AudioPlayHead::LoopPoints{0,invalid});position.setTimeSignature(juce::AudioPlayHead::TimeSignature{0,0});head.position=position;
    state=run();host=state["hostTransport"];for(const auto* key:{"bpm","ppq","seconds","barStartPpq","loopStartPpq","loopEndPpq","numerator","denominator"})check(host[key].isVoid(),"Invalid optional host data clears previous valid field");
    check(!juce::JSON::toString(host).contains("nan")&&!juce::JSON::toString(host).contains("inf"),"IPC has no nonfinite host numbers");
   }
   for(const double bpm:{0.0,-1.0}){position.setBpm(bpm);head.position=position;check(run()["hostTransport"]["bpm"].isVoid(),"Nonpositive host tempo is unavailable");}
   for(const auto points:{juce::AudioPlayHead::LoopPoints{8,2},juce::AudioPlayHead::LoopPoints{4,4}}){position.setLoopPoints(points);head.position=position;check(run()["hostTransport"]["loopStartPpq"].isVoid(),"Reversed/empty host loop interval is unavailable");}
   position={};position.setTimeSignature(juce::AudioPlayHead::TimeSignature{3,4});position.setLoopPoints(juce::AudioPlayHead::LoopPoints{2,8});position.setPpqPosition(7.9);position.setTimeInSamples(24000);head.position=position;run();
   position.setPpqPosition(2);position.setTimeInSamples(0);head.position=position;host=run()["hostTransport"];check(static_cast<double>(host["ppq"])==2&&static_cast<juce::int64>(host["samplePosition"])==0&&!static_cast<bool>(host["playing"]),"Backward seek/cycle wrap and stopped host remain observable");
   head.position=juce::AudioPlayHead::PositionInfo{};host=run()["hostTransport"];check(static_cast<bool>(host["available"])&&host["ppq"].isVoid()&&host["numerator"].isVoid()&&host["loopStartPpq"].isVoid(),"Empty PositionInfo clears every optional field");
   head.position.reset();check(!static_cast<bool>(run()["hostTransport"]["available"]),"Missing PositionInfo clears availability");p->setPlayHead(nullptr);check(!static_cast<bool>(run()["hostTransport"]["available"]),"Detached host cannot leave old playing state");
   check(head.outsideAudio==0,"Every host read stayed on audio");
   auto reference=std::make_unique<AionProcessor>();reference->setPlayConfigDetails(2,2,48000,block);reference->prepareToPlay(48000,block);p->setPlayHead(&head);
   for(auto* processor:{p.get(),reference.get()})for(const auto* json:{R"({"operation":"setParameter","id":"masterGain","value":1})",R"({"operation":"setParameter","id":"inputMonitor","value":1})",R"({"operation":"setParameter","id":"syncMode","value":0})"})check(processor->request({juce::JSON::parse(json)}).getProperty("ok",false),"Configure monitored PCM control");
   // Engine::setTarget ramps from the current gain over 0.02*rate samples, so the
   // long-running processor (settled at the saved 0.5 default) and the freshly
   // prepared reference (gain 0) need the complete ramp at masterGain=1 before
   // their monitored PCM can be compared exactly.
   const int warmBlocks=(static_cast<int>(48000*0.02)+block-1)/block+1;
   juce::AudioBuffer<float> warm(2,block),warmReference(2,block);
   for(int n=0;n<warmBlocks;++n){warm.clear();warmReference.clear();audioWatch=true;p->processBlock(warm,midi);reference->processBlock(warmReference,midi);audioWatch=false;}
   juce::AudioBuffer<float> expected(2,block);bool heard=false;
   for(int n=0;n<40;++n){
    position={};position.setBpm(90.25+n);position.setPpqPosition(n%3==0?-4.0:double(n%8));position.setTimeInSamples(n%3==0?-24000:n*block);position.setIsPlaying(n%2==0);position.setIsLooping(n%3==0);position.setTimeSignature(juce::AudioPlayHead::TimeSignature{n%2?7:3,n%2?8:4});position.setLoopPoints(juce::AudioPlayHead::LoopPoints{-4,12});head.position=n%5?juce::Optional<juce::AudioPlayHead::PositionInfo>{position}:juce::Optional<juce::AudioPlayHead::PositionInfo>{};
    for(int c=0;c<2;++c)for(int i=0;i<block;++i){const auto sample=float((n*block+i)%101-50)/150*(c?0.7f:1.0f);buffer.setSample(c,i,sample);expected.setSample(c,i,sample);}
    audioWatch=true;p->processBlock(buffer,midi);reference->processBlock(expected,midi);audioWatch=false;
    for(int c=0;c<2;++c)for(int i=0;i<block;++i){check(buffer.getSample(c,i)==expected.getSample(c,i),"Host tempo/play/meter/loop/seek observation leaves actual PCM bit-identical");heard=heard||std::abs(buffer.getSample(c,i))>0.01f;}
    state=snapshot();check(static_cast<double>(state["syncBpm"])==120&&static_cast<int>(state["syncMode"])==0,"Host observation does not change internal user controls");
   }
   check(heard&&head.outsideAudio==0,"Host comparison checks nonzero PCM with audio-only reads");p->setPlayHead(nullptr);
   std::cout<<"PASS: production host optional/malformed/seek/meter/cycle snapshots and identical monitored PCM at "<<block<<" samples\n";

  }

  {
   auto retry=std::make_unique<AionProcessor>();retry->setPlayConfigDetails(2,2,8000,block);retry->prepareToPlay(8000,block);
   const auto request=[&](const juce::String& json){auto result=retry->request({juce::JSON::parse(json)});check(result.getProperty("ok",false),json.toRawUTF8());return result;};
   juce::AudioBuffer<float> buffer(2,block);buffer.clear();juce::MidiBuffer packets;packets.ensureSize(256);
   const auto run=[&]{const auto count=packets.getNumEvents();audioWatch=true;retry->processBlock(buffer,packets);audioWatch=false;check(packets.getNumEvents()==count,"Recovered note preserves host MIDI");packets.clear();};
   request(R"({"operation":"setParameter","id":"syncMode","value":0})");request(R"({"operation":"midiConfig","action":"enable","enabled":true})");packets.addEvent(juce::MidiMessage::noteOn(1,36,juce::uint8{100}),17);run();
   for(int offset=block;offset<80000;offset+=block)run();
   packets.addEvent(juce::MidiMessage::noteOn(1,36,juce::uint8{100}),17);packets.addEvent(juce::MidiMessage::noteOn(1,36,juce::uint8{100}),18);run();request(R"({"operation":"snapshot"})");run();
   const auto state=request(R"({"operation":"snapshot"})");check(state["tracks"][0]["state"].toString()!="recording"&&static_cast<int>(state["tracks"][0]["length"])==80001,"Production NoteOn recovers lost release strictly after ten seconds at its sample offset");
  }
  {
   auto modes=std::make_unique<AionProcessor>();modes->setPlayConfigDetails(2,2,8000,block);modes->prepareToPlay(8000,block);
   check(modes->request({juce::JSON::parse(R"({"operation":"midiConfig","action":"enable","enabled":true})")}).getProperty("ok",false),"Enable no-editor mode-note fixture");
   juce::AudioBuffer<float> buffer(2,block);buffer.clear();juce::MidiBuffer packets;packets.ensureSize(1024);
   const auto run=[&]{const auto count=packets.getNumEvents();audioWatch=true;modes->processBlock(buffer,packets);audioWatch=false;check(packets.getNumEvents()==count,"Mode toggles preserve host MIDI");packets.clear();return modes->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
   for(const int note:{46,47,48}){
    packets.addEvent(juce::MidiMessage::noteOn(1,note,juce::uint8{1}),17);auto state=run();check(note==48?static_cast<bool>(state["midi"]["sustain"]):static_cast<int>(state["midi"]["mode"])==note-45,"First mode NoteOn toggles on at offset 17");
    packets.addEvent(juce::MidiMessage::noteOn(1,note,juce::uint8{127}),18);state=run();check(static_cast<int>(state["midi"]["mode"])==0&&!static_cast<bool>(state["midi"]["sustain"]),"Second mode NoteOn toggles off without NoteOff");
    packets.addEvent(juce::MidiMessage::noteOff(1,note),19);packets.addEvent(juce::MidiMessage::noteOn(1,note,juce::uint8{0}),20);state=run();check(static_cast<int>(state["midi"]["mode"])==0&&!static_cast<bool>(state["midi"]["sustain"]),"Mode releases never toggle");
   }
   for(int i=0;i<80;++i)packets.addEvent(juce::MidiMessage::noteOn(1,48,juce::uint8{100}),i%2?18:17);
   const auto state=run();check(!static_cast<bool>(state["midi"]["sustain"])&&static_cast<int>(state["midi"]["overflows"])==0,"Repeated mode pulses never exhaust held-press storage");
   packets.addEvent(juce::MidiMessage::noteOn(1,36,juce::uint8{100}),17);run();
   const auto config=[&](const char* json){check(modes->request({juce::JSON::parse(json)}).getProperty("ok",false),"Reassigned mode configuration accepted");};
   config(R"({"operation":"midiConfig","action":"clear","target":0})");config(R"({"operation":"midiConfig","action":"learn","target":30})");run();
   packets.addEvent(juce::MidiMessage::noteOn(1,36,juce::uint8{127}),18);run();run();
   packets.addEvent(juce::MidiMessage::noteOn(1,36,juce::uint8{1}),19);auto reassigned=run();check(static_cast<int>(reassigned["midi"]["mode"])==1&&reassigned["tracks"][0]["state"].toString()=="recording","Learned global NoteOn bypasses its former held loop press without touching capture");
   packets.addEvent(juce::MidiMessage::noteOn(1,36,juce::uint8{127}),20);packets.addEvent(juce::MidiMessage::noteOff(1,36),21);reassigned=run();check(static_cast<int>(reassigned["midi"]["mode"])==0&&reassigned["tracks"][0]["state"].toString()=="recording","Reassigned mode repeat/release preserves former recording");
  }
  for(const int cancellation:{252,120,123,300})for(const bool staleViews:{false,true}){
   auto cancelled=std::make_unique<AionProcessor>();cancelled->setPlayConfigDetails(2,2,8000,block);cancelled->prepareToPlay(8000,block);
   const auto request=[&](const juce::String& json){auto result=cancelled->request({juce::JSON::parse(json)});check(result.getProperty("ok",false),json.toRawUTF8());return result;};
   juce::AudioBuffer<float> buffer(2,block);buffer.clear();juce::MidiBuffer packets;packets.ensureSize(8192);
   const auto run=[&]{audioWatch=true;cancelled->processBlock(buffer,packets);audioWatch=false;packets.clear();};
   request(R"({"operation":"midiConfig","action":"learn","target":19})");run();
   if(staleViews)for(int n=0;n<10;++n)run(); // Saturate telemetry before learn/panic.
   packets.addEvent(juce::MidiMessage::programChange(1,3),17);
   if(cancellation==252)packets.addEvent(juce::MidiMessage::midiStop(),18);
   else if(cancellation!=300)packets.addEvent(juce::MidiMessage::controllerEvent(1,cancellation,0),18);
   run();
   if(cancellation==300){for(int n=0;n<300;++n)packets.addEvent(juce::MidiMessage::noteOn(1,40,juce::uint8{100}),0);run();}
   auto state=request(R"({"operation":"snapshot"})");check(static_cast<int>(state["midi"]["bindings"][19])==0,"Panic/overflow after learn capture must invalidate unacknowledged binding");
   juce::MemoryBlock saved;cancelled->getStateInformation(saved);auto xml=juce::AudioProcessor::getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));
   check(xml->getChildByName("MidiSettings")->getIntAttribute("binding19")==0,"Cancelled learn must not persist a stale binding before audio acknowledges it");
   run();state=request(R"({"operation":"snapshot"})");check(static_cast<int>(state["midi"]["bindings"][19])==0,"Cancelled binding cannot revive on the next callback");
   request(R"({"operation":"midiConfig","action":"learn","target":19})");run();packets.addEvent(juce::MidiMessage::programChange(1,5),17);run();request(R"({"operation":"snapshot"})");run();
   state=request(R"({"operation":"snapshot"})");check(static_cast<int>(state["midi"]["bindings"][19])==aion::midiBinding(3,5)&&state["tracks"][19]["state"].toString()=="empty","Fresh learning recovers after panic invalidates previous capture");
  }
  {
   auto cc=std::make_unique<AionProcessor>();cc->setPlayConfigDetails(2,2,8000,block);cc->prepareToPlay(8000,block);
   const auto request=[&](const juce::String& json){auto result=cc->request({juce::JSON::parse(json)});check(result.getProperty("ok",false),json.toRawUTF8());return result;};
   juce::AudioBuffer<float> buffer(2,block);buffer.clear();juce::MidiBuffer packets;packets.ensureSize(8192);
   const auto run=[&]{audioWatch=true;cc->processBlock(buffer,packets);audioWatch=false;packets.clear();};
   request(R"({"operation":"setParameter","id":"syncMode","value":0})");request(R"({"operation":"midiConfig","action":"learn","target":0})");run();
   packets.addEvent(juce::MidiMessage::controllerEvent(1,20,127),17);run();request(R"({"operation":"snapshot"})");run();
   packets.addEvent(juce::MidiMessage::noteOn(1,48,juce::uint8{100}),0);packets.addEvent(juce::MidiMessage::noteOff(1,48),1);packets.addEvent(juce::MidiMessage::controllerEvent(1,20,127),17);run();
   check(request(R"({"operation":"snapshot"})")["tracks"][0]["state"].toString()=="recording","Production CC SUS recording fixture");
   request(R"({"operation":"midiConfig","action":"learn","target":34})");run();packets.addEvent(juce::MidiMessage::controllerEvent(1,20,0),17);run();
   auto state=request(R"({"operation":"snapshot"})");check(state["tracks"][0]["state"].toString()!="recording","Learn-consumed CC zero still finishes production SUS recording");
   check(static_cast<int>(state["midi"]["bindings"][0])==aion::midiBinding(2,20)&&static_cast<int>(state["midi"]["bindings"][34])==0&&state["midi"]["status"].toString().contains("already assigned"),"Conflicting release does not steal transport binding");
   for(int i=0;i<1000&&state["tracks"][0]["state"].toString()!="playing";++i){juce::Thread::sleep(1);run();state=request(R"({"operation":"snapshot"})");}
   check(state["tracks"][0]["state"].toString()=="playing","CC release commits playable PCM");packets.addEvent(juce::MidiMessage::controllerEvent(1,20,127),17);run();check(static_cast<bool>(request(R"({"operation":"snapshot"})")["tracks"][0]["muted"]),"CC rearmed after rejected learn");
   request(R"({"operation":"midiConfig","action":"learn","target":54})");run();packets.addEvent(juce::MidiMessage::controllerEvent(1,20,0),17);run();
   check(!static_cast<bool>(request(R"({"operation":"snapshot"})")["tracks"][0]["muted"]),"Learn-consumed CC zero restores production momentary mute");
  }
  {
   auto held=std::make_unique<AionProcessor>();held->setPlayConfigDetails(2,2,8000,block);held->prepareToPlay(8000,block);
   const auto request=[&](const juce::String& json){auto result=held->request({juce::JSON::parse(json)});check(result.getProperty("ok",false),json.toRawUTF8());return result;};
   juce::AudioBuffer<float> buffer(2,block);buffer.clear();juce::MidiBuffer packets;packets.ensureSize(8192);
   const auto run=[&]{audioWatch=true;held->processBlock(buffer,packets);audioWatch=false;packets.clear();};
   request(R"({"operation":"setParameter","id":"syncMode","value":0})");
   request(R"({"operation":"midiConfig","action":"enable","enabled":true})");
   packets.addEvent(juce::MidiMessage::noteOn(1,48,juce::uint8{100}),0);packets.addEvent(juce::MidiMessage::noteOff(1,48),1);packets.addEvent(juce::MidiMessage::noteOn(1,36,juce::uint8{100}),2);run();
   check(request(R"({"operation":"snapshot"})")["tracks"][0]["state"].toString()=="recording","Held SUS processor fixture records");
   request(R"({"operation":"midiConfig","action":"learn","target":34})");run();
   check(request(R"({"operation":"snapshot"})")["tracks"][0]["state"].toString()=="recording","Production slider learn preserves held recording");
   packets.addEvent(juce::MidiMessage::controllerEvent(1,13,0),17);run();request(R"({"operation":"snapshot"})");run();
   check(request(R"({"operation":"snapshot"})")["tracks"][0]["state"].toString()=="recording","Production learned binding acknowledgement preserves held recording");
   request(R"({"operation":"midiConfig","action":"learn","target":54})");
   for(int i=0;i<30;++i)request("{\"operation\":\"midiConfig\",\"action\":\"mode\",\"mode\":"+juce::String(i%3)+"}");
   request(R"({"operation":"midiConfig","action":"cancelLearn"})");run();
   auto state=request(R"({"operation":"snapshot"})");check(state["tracks"][0]["state"].toString()=="recording"&&static_cast<int>(state["midi"]["learnTarget"])==-1,"Full-queue learn cancellation preserves held SUS recording while clearing learn");
   packets.addEvent(juce::MidiMessage::noteOff(1,36),17);run();
   check(request(R"({"operation":"snapshot"})")["tracks"][0]["state"].toString()!="recording","Owned NoteOff still finishes SUS recording after full-queue cancellation");
  }
  {
   // Keyboard '*' and a MIDI NoteOn toggle one shared SUS owner; the queued
   // intent applies once and never disturbs a held take.
   auto sus=std::make_unique<AionProcessor>();sus->setPlayConfigDetails(2,2,8000,block);sus->prepareToPlay(8000,block);
   const auto request=[&](const juce::String& json){auto result=sus->request({juce::JSON::parse(json)});check(result.getProperty("ok",false),json.toRawUTF8());return result;};
   juce::AudioBuffer<float> buffer(2,block);buffer.clear();juce::MidiBuffer packets;packets.ensureSize(8192);
   const auto run=[&]{audioWatch=true;sus->processBlock(buffer,packets);audioWatch=false;packets.clear();};
   const auto sustain=[&]{return static_cast<bool>(request(R"({"operation":"snapshot"})")["midi"]["sustain"]);};
   const auto track=[&]{return request(R"({"operation":"snapshot"})")["tracks"][0]["state"].toString();};
   request(R"({"operation":"setParameter","id":"syncMode","value":0})");
   request(R"({"operation":"midiConfig","action":"enable","enabled":true})");run();check(!sustain(),"SUS starts off");
   request(R"({"operation":"midiConfig","action":"sus"})");run();check(sustain(),"Keyboard SUS action toggles on");
   request(R"({"operation":"midiConfig","action":"sus"})");run();check(!sustain(),"Second action toggles off");
   packets.addEvent(juce::MidiMessage::noteOn(1,48,juce::uint8{100}),0);run();check(sustain(),"MIDI NoteOn toggles the same owner on");
   request(R"({"operation":"midiConfig","action":"sus"})");run();check(!sustain(),"Keyboard action toggles the MIDI-owned owner off");
   packets.addEvent(juce::MidiMessage::noteOn(1,48,juce::uint8{100}),0);run();check(sustain(),"MIDI NoteOn re-toggles the shared owner");
   packets.addEvent(juce::MidiMessage::noteOn(1,36,juce::uint8{100}),0);run();check(track()=="recording","Held SUS take records");
   request(R"({"operation":"midiConfig","action":"sus"})");run();
   check(!sustain()&&track()=="recording","Unrelated toggle neither finishes nor deletes the held take");
   packets.addEvent(juce::MidiMessage::noteOff(1,36),0);run();check(track()!="recording","Owned NoteOff finishes the held take");
  }
  auto p=std::make_unique<AionProcessor>();p->setPlayConfigDetails(2,2,8000,block);p->prepareToPlay(8000,block);
  const auto rpc=[&](const juce::String& json){auto result=p->request({juce::JSON::parse(json)});check(result.getProperty("ok",false),json.toRawUTF8());return result;};
  for(const auto* operation:{"hello","not-supported"}){
   const auto request=juce::JSON::parse("{\"operation\":\""+juce::String(operation)+"\",\"_aionSession\":\"current-document\"}");const auto reply=p->request({request});check(reply["_aionSession"].toString()=="current-document","Native success/error replies echo document correlation token");
  }
  for(const auto* token:{"null","17","\"\"","[]","{}"}){const auto reply=p->request({juce::JSON::parse("{\"operation\":\"hello\",\"_aionSession\":"+juce::String(token)+"}")});
   // Void/null represents a legacy request with no correlation envelope.
   if(juce::String(token)!="null")check(!reply.getProperty("ok",false),"Invalid native bridge session rejected");}
  auto longSession=juce::JSON::parse(R"({"operation":"hello"})");longSession.getDynamicObject()->setProperty("_aionSession",juce::String::repeatedString("x",129));check(!p->request({longSession}).getProperty("ok",false),"Oversized bridge token rejected");
  juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;midi.ensureSize(8192);
  const auto process=[&]{const int events=midi.getNumEvents();for(int c=0;c<2;++c)for(int i=0;i<block;++i)audio.setSample(c,i,c?0.17f:0.25f);audioWatch=true;p->processBlock(audio,midi);audioWatch=false;check(midi.getNumEvents()==events,"Incoming host MIDI remains available for pass-through");midi.clear();};
  rpc(R"({"operation":"midiConfig","action":"enable","enabled":true})");process();
  const auto storedEnabled=[&]{juce::MemoryBlock bytes;p->getStateInformation(bytes);const auto xml=juce::AudioProcessor::getXmlFromBinary(bytes.getData(),static_cast<int>(bytes.getSize()));return xml->getChildByName("MidiSettings")->getBoolAttribute("enabled");};
  rpc(R"({"operation":"midiConfig","action":"toggle"})");check(!storedEnabled(),"First toggle updates desired state before next audio block");
  rpc(R"({"operation":"midiConfig","action":"toggle"})");check(storedEnabled(),"Second toggle uses latest accepted state, not stale telemetry");process();check(static_cast<bool>(rpc(R"({"operation":"snapshot"})")["midi"]["enabled"]),"Two queued MIDI toggles preserve final enabled state");

  midi.addEvent(juce::MidiMessage::noteOn(1,36,juce::uint8{100}),17);process();
  auto state=rpc(R"({"operation":"snapshot"})");check(state["tracks"][0]["state"].toString()=="recording"&&static_cast<int>(state["tracks"][0]["length"])==block-17,"Actual MidiBuffer sample offset reaches native recorder");
  // Learning consumes a two-byte program with data1==0; it must not finish the
  // recording through the old mapping or assume a nonexistent velocity byte.
  rpc(R"({"operation":"midiConfig","action":"learn","target":19})");process();midi.addEvent(juce::MidiMessage::programChange(16,0),0);process();rpc(R"({"operation":"snapshot"})");process();
  state=rpc(R"({"operation":"snapshot"})");check(static_cast<int>(state["midi"]["bindings"][19])==aion::midiBinding(3,0),"Processor MIDI learn bridge commits PC zero");
  rpc(R"({"operation":"midiConfig","action":"learn","target":33})");process();midi.addEvent(juce::MidiMessage::controllerEvent(1,11,0),17);process();rpc(R"({"operation":"snapshot"})");process();
  state=rpc(R"({"operation":"snapshot"})");check(static_cast<int>(state["midi"]["bindings"][33])==aion::midiBinding(2,11)&&static_cast<double>(state["tracks"][0]["volume"])==1,"CC zero learns volume without moving it");
  midi.addEvent(juce::MidiMessage::controllerEvent(16,11,127),17);process();state=rpc(R"({"operation":"snapshot"})");check(static_cast<double>(state["tracks"][0]["volume"])==2&&state["tracks"][0]["state"].toString()=="recording","Actual CC reaches volume, never finishes capture");
  rpc(R"({"operation":"midiConfig","action":"learn","target":53})");process();midi.addEvent(juce::MidiMessage::controllerEvent(1,12,0),17);midi.addEvent(juce::MidiMessage::controllerEvent(1,12,127),18);process();
  state=rpc(R"({"operation":"snapshot"})");check(static_cast<int>(state["tracks"][0]["pan"])==10,"Following expression in same MidiBuffer applies before message-thread learn acknowledgement");process();
  juce::MemoryBlock saved;p->getStateInformation(saved);
  auto restored=std::make_unique<AionProcessor>();restored->setPlayConfigDetails(2,2,8000,block);restored->prepareToPlay(8000,block);restored->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
  juce::MemoryBlock roundtrip;restored->getStateInformation(roundtrip);check(saved==roundtrip,"MIDI mappings persist immediately, including before resumed audio callbacks");
  juce::AudioBuffer<float> restoredAudio(2,block);restoredAudio.clear();juce::MidiBuffer restoredMidi;restoredMidi.ensureSize(256);restoredMidi.addEvent(juce::MidiMessage::programChange(1,0),0);
  audioWatch=true;restored->processBlock(restoredAudio,restoredMidi);audioWatch=false;
  const auto restoredView=restored->request({juce::JSON::parse(R"({"operation":"snapshot"})")});check(restoredView["tracks"][19]["state"].toString()=="recording","Saved learned mapping performs with no editor or WebView");
  restoredMidi.clear();restoredMidi.addEvent(juce::MidiMessage::controllerEvent(1,11,0),17);audioWatch=true;restored->processBlock(restoredAudio,restoredMidi);audioWatch=false;
  const auto expressionView=restored->request({juce::JSON::parse(R"({"operation":"snapshot"})")});check(static_cast<double>(expressionView["tracks"][0]["volume"])==0&&expressionView["tracks"][19]["state"].toString()=="recording","Persisted expression works with editor closed");
  auto legacyXml=juce::AudioProcessor::getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));auto* legacyMidi=legacyXml->getChildByName("MidiSettings");legacyMidi->removeAttribute("version");for(unsigned i=33;i<aion::MidiSettings::bindingCount;++i)legacyMidi->removeAttribute("binding"+juce::String(i));
  juce::MemoryBlock legacyBytes;juce::AudioProcessor::copyXmlToBinary(*legacyXml,legacyBytes);auto legacy=std::make_unique<AionProcessor>();legacy->setStateInformation(legacyBytes.getData(),static_cast<int>(legacyBytes.getSize()));juce::MemoryBlock migrated;legacy->getStateInformation(migrated);auto migratedXml=juce::AudioProcessor::getXmlFromBinary(migrated.getData(),static_cast<int>(migrated.getSize()));
  check(migratedXml->getChildByName("MidiSettings")->getIntAttribute("binding19")==aion::midiBinding(3,0)&&migratedXml->getChildByName("MidiSettings")->getIntAttribute("binding33",-1)==0,"Legacy 33-slot MIDI state migrates without losing pedal mappings");
  auto overflowingXml=juce::AudioProcessor::getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));overflowingXml->getChildByName("MidiSettings")->setAttribute("binding19","18446744073709551616");
  juce::MemoryBlock overflowingBytes;juce::AudioProcessor::copyXmlToBinary(*overflowingXml,overflowingBytes);restored->setStateInformation(overflowingBytes.getData(),static_cast<int>(overflowingBytes.getSize()));juce::MemoryBlock afterOverflow;restored->getStateInformation(afterOverflow);
  check(afterOverflow==roundtrip,"Overflowing MIDI binding decimal must reject entire state instead of wrapping and clearing pedal mapping");
  auto xml=juce::AudioProcessor::getXmlFromBinary(saved.getData(),static_cast<int>(saved.getSize()));check(xml!=nullptr,"Native state XML");auto* stored=xml->getChildByName("MidiSettings");check(stored!=nullptr,"MIDI state subtree");stored->setAttribute("binding19",static_cast<int>(aion::midiBinding(1,36)));juce::MemoryBlock invalid;juce::AudioProcessor::copyXmlToBinary(*xml,invalid);
  restored->setStateInformation(invalid.getData(),static_cast<int>(invalid.getSize()));juce::MemoryBlock preserved;restored->getStateInformation(preserved);check(preserved==roundtrip,"Invalid duplicate mapping preserves complete prior state");
  rpc(R"({"operation":"midiConfig","action":"learn","target":18})");process();p->cancelMidiLearn();process();midi.addEvent(juce::MidiMessage::programChange(1,3),0);process();state=rpc(R"({"operation":"snapshot"})");check(static_cast<int>(state["midi"]["bindings"][18])==0,"Editor cancellation leaves old binding intact");
  rpc(R"({"operation":"midiConfig","action":"learn","target":17})");process();state=rpc(R"({"operation":"snapshot"})");check(static_cast<int>(state["midi"]["learnTarget"])==17,"Learn indicator armed before pause");
  rpc(R"({"operation":"midiConfig","action":"cancelLearn"})");state=rpc(R"({"operation":"snapshot"})");check(static_cast<int>(state["midi"]["learnTarget"])==-1,"Cancelled learn indicator must clear before another audio callback");process();
  rpc(R"({"operation":"midiConfig","action":"learn","target":17})");
  rpc(R"({"operation":"midiConfig","action":"cancelLearn","target":16})");check(static_cast<int>(rpc(R"({"operation":"snapshot"})")["midi"]["learnTarget"])==17,"Blur of old mapping cannot cancel newer field learn before callbacks resume");
  rpc(R"({"operation":"midiConfig","action":"cancelLearn","target":17})");check(static_cast<int>(rpc(R"({"operation":"snapshot"})")["midi"]["learnTarget"])==-1,"Matching field blur cancels learn immediately");process();
  // Pause callbacks and fill all 31 usable MIDI configuration entries.
  for(const bool scoped:{false,true}){
  rpc(R"({"operation":"midiConfig","action":"learn","target":18})");
  for(int i=0;i<30;++i)rpc("{\"operation\":\"midiConfig\",\"action\":\"mode\",\"mode\":"+juce::String(i%3)+"}");
  const auto cancelled=p->request({juce::JSON::parse(scoped?R"({"operation":"midiConfig","action":"cancelLearn","target":18})":R"({"operation":"midiConfig","action":"cancelLearn"})")});check(cancelled.getProperty("ok",false),"Field/Escape cancellation must succeed when audio is paused and MIDI configuration queue is full");
  process();midi.addEvent(juce::MidiMessage::programChange(1,3),0);process();state=rpc(R"({"operation":"snapshot"})");check(static_cast<int>(state["midi"]["learnTarget"])==-1&&static_cast<int>(state["midi"]["bindings"][18])==0,"Cancelled full-queue learn cannot revive after callbacks resume");
  }
  rpc(R"({"operation":"midiConfig","action":"learn","target":18})");process();midi.addEvent(juce::MidiMessage::programChange(1,5),0);process();rpc(R"({"operation":"snapshot"})");process();state=rpc(R"({"operation":"snapshot"})");check(static_cast<int>(state["midi"]["bindings"][18])==aion::midiBinding(3,5)&&state["tracks"][18]["state"].toString()=="empty","Fresh learn works after full-queue cancellation and consumes its packet");
  midi.clear();for(int i=0;i<300;++i)midi.addEvent(juce::MidiMessage::noteOn(1,40,juce::uint8{100}),0);process();state=rpc(R"({"operation":"snapshot"})");check(static_cast<int>(state["midi"]["overflows"])>0,"Bounded MidiBuffer overflow reported and held actions cancelled");
  for(const auto* request:{R"({"operation":"midiConfig","action":"learn","target":20})",R"({"operation":"midiConfig","action":"mode","mode":7})",R"({"operation":"midiConfig","action":"enable","enabled":1})",R"({"operation":"midiConfig","action":"cancelLearn","target":20})",R"({"operation":"midiConfig","action":"cancelLearn","target":"17"})"})check(!p->request({juce::JSON::parse(request)}).getProperty("ok",false),"Invalid MIDI IPC rejected");
 }
 if(!midiOnly)meterCleanupTimerTests(audioWatch,audioAllocations);
 check(audioAllocations.load()==0,"Production processBlock MIDI path must perform zero new/delete");
 std::cout<<"PASS: actual juce::MidiBuffer offsets, PC0 learn/consume, state roundtrip/invalid rollback, cancellation/overflow/IPC and zero processBlock new/delete at 64/128\n";
}
