#include "core/Engine.h"
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
extern thread_local bool watch;
extern std::atomic<int> allocations;
extern std::atomic<bool> failWorkerAllocation;
namespace {
void check(bool ok,const char* why){if(!ok){std::cerr<<why<<'\n';std::exit(1);}}
void wait(aion::LoopBank& bank){for(unsigned n=0;bank.finalizationPending()&&n<10000;++n){watch=true;bank.beginBlock();watch=false;std::this_thread::sleep_for(std::chrono::milliseconds(1));}check(!bank.finalizationPending(),"export fixture finalization timeout");}
aion::WavExport take(aion::LoopBank& bank){aion::WavExport out;for(unsigned n=0;n<10000;++n){if(bank.popExport(out))return out;std::this_thread::sleep_for(std::chrono::milliseconds(1));}check(false,"export worker timeout");return out;}
void seed(aion::LoopBank& bank,unsigned length){watch=true;check(bank.apply(aion::LoopAction::record,0),"seed export");for(unsigned i=0;i<length;++i)bank.tick({0.2f*std::sin(i*0.11f),0.3f*std::cos(i*0.09f)});bank.apply(aion::LoopAction::finish,0);watch=false;wait(bank);}
// Independent expected-byte fixture for the optional format-3 encoder.
std::vector<std::uint8_t> expectedFloatWav(unsigned channels,std::uint32_t rate,const std::vector<std::uint32_t>& bits){
    std::vector<std::uint8_t> bytes;
    const auto put16=[&](std::uint32_t value){bytes.push_back(static_cast<std::uint8_t>(value));bytes.push_back(static_cast<std::uint8_t>(value>>8));};
    const auto put32=[&](std::uint32_t value){for(unsigned i=0;i<4;++i)bytes.push_back(static_cast<std::uint8_t>(value>>(i*8)));};
    const auto tag=[&](const char* value){for(unsigned i=0;i<4;++i)bytes.push_back(static_cast<std::uint8_t>(value[i]));};
    const auto dataLength=static_cast<std::uint32_t>(bits.size()*4),frames=static_cast<std::uint32_t>(bits.size()/channels);
    tag("RIFF");put32(48+dataLength);tag("WAVE");
    tag("fmt ");put32(16);put16(3);put16(channels);put32(rate);put32(rate*channels*4);put16(channels*4);put16(32);
    tag("fact");put32(4);put32(frames);
    tag("data");put32(dataLength);
    for(const auto value:bits)put32(value);
    return bytes;
}
}
void exportTests(){
 using namespace aion;using A=LoopAction;
 {
  const std::vector<std::uint32_t> stereoBits{
      0x00000000u,0x80000000u,0x3F800000u,0xBF800000u,
      0x40800000u,0xC0800000u,0x00000001u,0x80000001u,
      0x00800000u,0x80800000u,0x3DCCCCCDu,0x40200000u,
      0x7F7FFFFFu,0xFF7FFFFFu,0x00000002u,0x80000002u};
  std::vector<float> left,right;
  for(std::size_t i=0;i<stereoBits.size();i+=2){left.push_back(std::bit_cast<float>(stereoBits[i]));right.push_back(std::bit_cast<float>(stereoBits[i+1]));}
  const auto floatBytes=encodeWav(left,right,48000,2,WavEncoding::float32);
  check(floatBytes==expectedFloatWav(2,48000,stereoBits),"float32 canonical bytes, fact/data sizes and exact finite bits");
  const std::vector<std::uint32_t> monoBits{0x80000000u,0x40800000u,0x00000001u};
  std::vector<float> monoLeft,monoRight;
  for(const auto bits:monoBits)monoLeft.push_back(std::bit_cast<float>(bits));
  const auto monoBytes=encodeWav(monoLeft,monoRight,44100,1,WavEncoding::float32);
  check(monoBytes==expectedFloatWav(1,44100,monoBits),"float32 mono channels/data/fact and bits");
  check(monoBytes.size()==56+monoBits.size()*4,"float32 mono RIFF extent");
  for(const float bad:{std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity(),-std::numeric_limits<float>::infinity()}){
   bool rejected=false;
   try{(void)encodeWav(std::span<const float>(&bad,1),{},48000,1,WavEncoding::float32);}catch(const std::domain_error&){rejected=true;}
   check(rejected,"float32 encoder rejects nonfinite whole");
  }
  const float good=1.0f,badRight=std::numeric_limits<float>::quiet_NaN();
  bool rejectedRight=false;
  try{(void)encodeWav(std::span<const float>(&good,1),std::span<const float>(&badRight,1),48000,2,WavEncoding::float32);}catch(const std::domain_error&){rejectedRight=true;}
  check(rejectedRight,"float32 encoder rejects nonfinite right channel whole");
 }
 auto bank=std::make_unique<LoopBank>();bank->prepare(4096,0,48000);
 watch=true;check(bank->requestExport(0,0),"empty export produces a result");watch=false;check(take(*bank).bytes.empty(),"empty export cannot fabricate PCM");
 seed(*bank,4096);auto before=bank->view()[0];
 watch=true;check(bank->available()==0&&bank->requestExport(0,before.waveformId),"full pool export");check(!bank->requestExport(0,before.waveformId),"one outstanding export bound");bank->apply(A::clear,0);watch=false;
 auto original=take(*bank);check(original.bytes.size()==44+4096*4,"pinned export survives DEL without scanning on callback");
 seed(*bank,4096);before=bank->view()[0];
 // Test-only exact float reference through the same pinned-worker ownership.
 watch=true;check(bank->requestExport(0,before.waveformId),"float fixture WAV reference");watch=false;
 const auto floatWav=take(*bank);
 watch=true;check(bank->requestExport(0,before.waveformId,true),"exact float clip export admitted");watch=false;
 const auto floatRef=take(*bank);
 check(floatRef.floatLeft.size()==4096&&floatRef.floatRight.size()==4096,"float export exact stereo length");
 check(floatRef.sampleRate==48000&&floatRef.waveformId==before.waveformId,"float export identity/rate");
 for(unsigned i=0;i<4096;++i)for(unsigned c=0;c<2;++c){
  const float value=c?floatRef.floatRight[i]:floatRef.floatLeft[i];
  check(std::isfinite(value),"float export finite PCM");
  const auto code=static_cast<std::int16_t>(floatWav.bytes[44+(i*2+c)*2]|(floatWav.bytes[45+(i*2+c)*2]<<8));
  const auto expectedCode=static_cast<std::int16_t>(static_cast<double>(value)*(value<0?32768.0:32767.0));
  check(expectedCode==code,"float export carries the same conditioned clip as WAV");
 }
 watch=true;check(bank->requestExport(0,before.waveformId,true),"consecutive float export admitted");watch=false;
 const auto floatAgain=take(*bank);
 check(floatAgain.floatLeft==floatRef.floatLeft&&floatAgain.floatRight==floatRef.floatRight,"consecutive float exports are identical");
 watch=true;check(bank->requestExport(0,before.waveformId+1,true),"stale float identity gives error");watch=false;
 check(take(*bank).floatLeft.empty(),"stale float identity cannot export replacement PCM");
 watch=true;check(bank->requestExport(0,before.waveformId+1),"stale identity gives error");watch=false;check(take(*bank).bytes.empty(),"stale click cannot export replacement PCM");
 watch=true;bank->requestExport(0,before.waveformId);watch=false;bank->prepare(8192,0,96000);auto reset=take(*bank);check(reset.bytes==original.bytes,"prepare joins worker and preserves pinned old-rate bytes until consumed");
 seed(*bank,512);before=bank->view()[0];failWorkerAllocation.store(true);
 watch=true;bank->requestExport(0,before.waveformId);watch=false;check(take(*bank).bytes.empty(),"export allocation failure reported");check(!failWorkerAllocation.load(),"allocation failure exercised worker");
 check(bank->view()[0].waveformId==before.waveformId&&bank->view()[0].length==512,"OOM keeps current PCM/history");
 watch=true;bank->requestExport(0,before.waveformId);watch=false;check(take(*bank).bytes.size()==44+512*4,"export recovers after OOM");
 // Independent request FIFO: a future performance command must not block export.
 std::vector<std::uint8_t> reference,floatReference;
 for(const int block:{64,128}){
  auto engine=std::make_unique<Engine>();engine->prepare(48000,8192);engine->setMonitoring(false);
  engine->enqueueLoop({A::record,0,1,engine->generation(),0,0});
  float l[128]{},r[128]{};float* input[]={l,r};
  watch=true;for(int frame=0;frame<512;frame+=block){for(int i=0;i<block;++i){l[i]=0.2f*std::sin((frame+i)*0.11f);r[i]=0.3f*std::cos((frame+i)*0.09f);}engine->process(input,2,block);}watch=false;
  engine->enqueueLoop({A::finish,0,2,engine->generation(),0,0});engine->process(input,2,1);
  EngineView view{},latest{};for(unsigned n=0;n<10000;++n){watch=true;engine->process(nullptr,0,0);watch=false;while(engine->popView(view))latest=view;if(latest.tracks[0].state==LoopState::playing)break;std::this_thread::sleep_for(std::chrono::milliseconds(1));}
  check(latest.tracks[0].state==LoopState::playing,"Engine export committed");
  engine->enqueueLoop({A::volume,0,3,engine->generation(),engine->clock()+100000,0});
  check(engine->enqueueExport({0,engine->generation(),latest.tracks[0].waveformId}),"Engine export accepted");check(!engine->enqueueExport({0,engine->generation(),latest.tracks[0].waveformId}),"bounded Engine export");
  watch=true;engine->process(nullptr,0,0);watch=false;WavExport exported;bool ready=false;for(unsigned n=0;n<10000&&!ready;++n){ready=engine->popExport(exported);if(!ready)std::this_thread::sleep_for(std::chrono::milliseconds(1));}
  check(ready&&exported.bytes.size()==44+512*4,"export independent of future-command FIFO and zero-block processing");
  if(reference.empty())reference=exported.bytes;else check(reference==exported.bytes,"WAV exact 64/128 connected capture bytes");
  const auto wavBytes=exported.bytes;
  check(engine->enqueueExport({0,engine->generation(),latest.tracks[0].waveformId,true}),"Engine float export accepted");
  watch=true;engine->process(nullptr,0,0);watch=false;
  WavExport floatOut;ready=false;for(unsigned n=0;n<10000&&!ready;++n){ready=engine->popExport(floatOut);if(!ready)std::this_thread::sleep_for(std::chrono::milliseconds(1));}
  check(ready&&floatOut.floatLeft.size()==512&&floatOut.floatRight.size()==512,"Engine exact float PCM length");
  check(floatOut.waveformId==latest.tracks[0].waveformId&&floatOut.sampleRate==48000,"Engine float identity/rate");
  for(unsigned i=0;i<512;++i)for(unsigned c=0;c<2;++c){
   const float value=c?floatOut.floatRight[i]:floatOut.floatLeft[i];
   const auto code=static_cast<std::int16_t>(wavBytes[44+(i*2+c)*2]|(wavBytes[45+(i*2+c)*2]<<8));
   const auto expectedCode=static_cast<std::int16_t>(static_cast<double>(value)*(value<0?32768.0:32767.0));
   check(expectedCode==code,"Engine float export is the same conditioned clip");
  }
  check(engine->enqueueExport({0,engine->generation(),latest.tracks[0].waveformId,false,WavEncoding::float32}),"Engine float32 WAV export accepted");
  watch=true;engine->process(nullptr,0,0);watch=false;
  WavExport floatWavOut;ready=false;for(unsigned n=0;n<10000&&!ready;++n){ready=engine->popExport(floatWavOut);if(!ready)std::this_thread::sleep_for(std::chrono::milliseconds(1));}
  check(ready&&floatWavOut.bytes.size()==56+512*8,"Engine float32 WAV extent/header");
  check(floatWavOut.bytes[20]==3&&floatWavOut.bytes[34]==32&&floatWavOut.bytes[36]=='f'&&floatWavOut.bytes[37]=='a'&&floatWavOut.bytes[38]=='c'&&floatWavOut.bytes[39]=='t',"Engine float32 format/fact");
  for(unsigned i=0;i<512;++i)for(unsigned c=0;c<2;++c){
   const auto offset=56+(i*2+c)*4,value=static_cast<std::uint32_t>(floatWavOut.bytes[offset])
       |(static_cast<std::uint32_t>(floatWavOut.bytes[offset+1])<<8)
       |(static_cast<std::uint32_t>(floatWavOut.bytes[offset+2])<<16)
       |(static_cast<std::uint32_t>(floatWavOut.bytes[offset+3])<<24);
   check(value==std::bit_cast<std::uint32_t>(c?floatOut.floatRight[i]:floatOut.floatLeft[i]),"Engine float32 export carries exact stored bits");
  }
  if(floatReference.empty())floatReference=floatWavOut.bytes;else check(floatReference==floatWavOut.bytes,"float32 exact 64/128 connected capture bytes");
  check(engine->enqueueExport({0,engine->generation(),latest.tracks[0].waveformId}),"request before prepare");engine->prepare(48000,8192);watch=true;engine->process(nullptr,0,0);watch=false;
  ready=false;for(unsigned n=0;n<10000&&!ready;++n){ready=engine->popExport(exported);if(!ready)std::this_thread::sleep_for(std::chrono::milliseconds(1));}check(ready&&exported.bytes.empty(),"generation reset rejects queued old export");
 }
 // Streaming float32 writer: canonical bytes, exact finite bits and safe
 // invalid-destination failure. Message-thread only; no audio allocation.
 {
  const std::vector<std::uint32_t> bits{0x00000000u,0x80000000u,0x3F800000u,0xBF800000u,0x40800000u,0xC0800000u,0x00000001u,0x80000001u};
  std::vector<float> left,right;for(std::size_t i=0;i<bits.size();i+=2){left.push_back(std::bit_cast<float>(bits[i]));right.push_back(std::bit_cast<float>(bits[i+1]));}
  const auto path=(std::filesystem::temp_directory_path()/("aion-master-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".wav")).string();
  aion::WavFloat32StreamWriter writer;check(writer.open(path,48000),"master stream opens");check(writer.append(left.data(),right.data(),4),"master stream appends");check(writer.finalize(),"master stream finalizes");
  std::ifstream input(path,std::ios::binary);std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(input)),{});
  check(bytes==expectedFloatWav(2,48000,bits),"master stream canonical float32 header/data");input.close();std::filesystem::remove(path);
  aion::WavFloat32StreamWriter invalid;check(!invalid.open((std::filesystem::temp_directory_path()/"aion-missing-dir"/"x.wav").string(),48000),"master stream rejects missing destination");check(invalid.failed(),"master stream failure is terminal");
 }
 // Explicit RECORD MASTER: exact start/stop frames, stereo performed input,
 // master gain/mute, click exclusion and bounded overflow/limit. The same
 // production Engine callback is used; only the tap is observed.
 for(const int block:{64,128}){
  auto engine=std::make_unique<Engine>();engine->prepare(48000,8192);engine->setMonitoring(true);engine->setTarget(1.0f);engine->setMetronome(true,1.0f);
  engine->prepareMasterRecorderForTest(48000,65536,100000);
  std::vector<float> l(128),r(128);float* channels[]={l.data(),r.data()};
  for(int n=0;n<2048;n+=block){for(int i=0;i<block;++i){l[i]=0.0f;r[i]=0.0f;}engine->process(channels,2,block);}
  constexpr int captureFrames=48000;
  std::vector<float> expectedLeft(captureFrames),expectedRight(captureFrames);
  bool clickObserved=false;
  const auto startFrame=engine->clock();
  check(engine->startMasterRecord(1),"master record start admitted");
  for(int n=0;n<captureFrames;n+=block){
   for(int i=0;i<block;++i){
    const auto index=static_cast<float>(n+i);
    expectedLeft[static_cast<std::size_t>(n+i)]=0.1f*std::sin(0.01f*index);
    expectedRight[static_cast<std::size_t>(n+i)]=-0.2f*std::cos(0.01f*index);
    l[i]=expectedLeft[static_cast<std::size_t>(n+i)];r[i]=expectedRight[static_cast<std::size_t>(n+i)];
   }
   watch=true;engine->process(channels,2,block);watch=false;
   for(int i=0;i<block;++i)if(l[i]!=expectedLeft[static_cast<std::size_t>(n+i)]||r[i]!=expectedRight[static_cast<std::size_t>(n+i)])clickObserved=true;
  }
  check(clickObserved,"master fixture actually renders a monitor-only click");
  check(engine->stopMasterRecord(1),"master record stop admitted");
  aion::MasterRecordEvent event{};bool gotStart=false,gotStop=false;std::uint64_t stopFrame=0;
  for(unsigned n=0;n<10000&&!gotStop;++n){engine->process(nullptr,0,0);while(engine->popMasterRecordEvent(event)){if(event.kind==aion::MasterRecordEventKind::started){gotStart=true;check(event.frame==startFrame,"master record exact start frame");}if(event.kind==aion::MasterRecordEventKind::stopped){gotStop=true;stopFrame=event.frame;check(event.frames==captureFrames,"master record exact written frame count");}}if(!gotStop)std::this_thread::sleep_for(std::chrono::milliseconds(1));}
  check(gotStart&&gotStop,"master record start/stop receipts");check(stopFrame-startFrame==captureFrames,"master record stop boundary is exclusive");
  std::vector<float> recordedLeft(captureFrames),recordedRight(captureFrames);unsigned drained=0,total=0;
  while(engine->availableMasterRecord()&&drained<recordedLeft.size()){
   check(engine->drainMasterRecord(recordedLeft.data()+total,recordedRight.data()+total,static_cast<unsigned>(recordedLeft.size()-total),drained),"master record drains");total+=drained;
  }
  check(total==captureFrames,"master record preserves every frame");
  for(int i=0;i<captureFrames;++i){
   check(recordedLeft[static_cast<std::size_t>(i)]==expectedLeft[static_cast<std::size_t>(i)]&&recordedRight[static_cast<std::size_t>(i)]==expectedRight[static_cast<std::size_t>(i)],"master record exact stereo performed input, click excluded");}
  // Master mute still writes the exact performed frame count as silence; it
  // never stops or skips ownership.
  engine->setTarget(0.0f);for(int n=0;n<2048;n+=block){engine->process(channels,2,block);}
  check(engine->startMasterRecord(2),"master mute record start");for(int i=0;i<block;++i){l[i]=0.5f;r[i]=-0.5f;}watch=true;engine->process(channels,2,block);watch=false;check(engine->stopMasterRecord(2),"master mute record stop");
  bool mutedStop=false;for(unsigned n=0;n<10000&&!mutedStop;++n){engine->process(nullptr,0,0);while(engine->popMasterRecordEvent(event)){if(event.kind==aion::MasterRecordEventKind::stopped){mutedStop=true;check(event.frames==block,"master mute keeps frame ownership");}}if(!mutedStop)std::this_thread::sleep_for(std::chrono::milliseconds(1));}
  total=0;while(engine->availableMasterRecord()&&total<block){check(engine->drainMasterRecord(recordedLeft.data()+total,recordedRight.data()+total,static_cast<unsigned>(block-total),drained),"master mute drain");total+=drained;}
  check(total==block,"master mute drains all frames");for(unsigned i=0;i<block;++i)check(recordedLeft[i]==0.0f&&recordedRight[i]==0.0f,"master mute captures silence");
  // Bound: unread storage overflow is explicit, never silent loss.
  engine->prepareMasterRecorderForTest(48000,64,100000);engine->setTarget(1.0f);for(int n=0;n<2048;n+=block)engine->process(channels,2,block);
  check(engine->startMasterRecord(3),"master overflow start");bool overflow=false;
  for(int n=0;n<2;++n){for(int i=0;i<block;++i){l[i]=0.25f;r[i]=0.25f;}watch=true;engine->process(channels,2,block);watch=false;while(engine->popMasterRecordEvent(event))if(event.kind==aion::MasterRecordEventKind::overflow)overflow=true;}
  check(overflow,"master unread overflow is reported");
  engine->prepareMasterRecorderForTest(48000,4096,32);engine->discardMasterRecord();
  check(engine->startMasterRecord(4),"master limit start");for(int i=0;i<block;++i){l[i]=0.25f;r[i]=0.25f;}watch=true;engine->process(channels,2,block);watch=false;
  bool limited=false;for(unsigned n=0;n<10000&&!limited;++n){while(engine->popMasterRecordEvent(event))if(event.kind==aion::MasterRecordEventKind::limitReached){limited=true;check(event.frames==32,"master take limit is exact");}if(!limited)std::this_thread::sleep_for(std::chrono::milliseconds(1));}
  check(limited,"master take limit is reported, never unlimited");
 }
 check(allocations.load()==0,"export zero callback new/delete");
 std::cout<<"PASS: WAV pin/DEL/reset/OOM/identity, bounded independent requests, zero-block/64/128, streamed master writer and exact RECORD MASTER frames/no callback new/delete\n";
}
