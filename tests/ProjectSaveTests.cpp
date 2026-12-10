// SPDX-License-Identifier: AGPL-3.0-only
// D2b28 persistence S1: native save-only .aionp archive. This unit is embedded
// in an existing production-processor test target because the CMake source list
// is owner-protected. It exercises the shared GUI/CLI save admission, the S0
// coherent snapshot, the bounded archive writer and failure/overwrite policy.
#ifndef AION_PROJECT_SAVE_TESTS_EMBEDDED
#include "plugin/Processor.h"
#include "plugin/LocalCommandServer.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <vector>
#else
#include <algorithm>
#endif
#ifndef AION_CLI_PYTHON
#define AION_CLI_PYTHON "python"
#endif
namespace {
std::string projectAfxDocument(std::string_view name,std::string_view code,double gain,double pan){
    const auto number=[](double value){char buffer[32]{};std::snprintf(buffer,sizeof buffer,"%.6g",value);return std::string(buffer);};
    return "{\"name\":\""+std::string(name)+"\",\"code\":\""+std::string(code)
        +"\",\"nativeBackend\":\"aion.afx.stereo-gain.v1\",\"processorName\":\"AfxStereoGainProcessor\""
        +",\"parameters\":[{\"name\":\"gain\",\"defaultValue\":"+number(gain)+",\"min\":0,\"max\":2}"
        +",{\"name\":\"pan\",\"defaultValue\":"+number(pan)+",\"min\":-1,\"max\":1}]}";
}
std::vector<std::uint8_t> readArchiveEntry(juce::ZipFile& archive,const juce::String& path){
    const auto* entry=archive.getEntry(path);
    loadCheck(entry!=nullptr,("archive entry present: "+path).toRawUTF8());
    std::unique_ptr<juce::InputStream> stream(archive.createStreamForEntry(*entry));
    loadCheck(stream!=nullptr,("archive entry stream: "+path).toRawUTF8());
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(entry->uncompressedSize));
    const auto read=stream->read(bytes.data(),static_cast<int>(bytes.size()));
    loadCheck(read==static_cast<int>(bytes.size()),("archive entry read: "+path).toRawUTF8());
    return bytes;
}
std::uint32_t read32(const std::vector<std::uint8_t>& bytes,std::size_t offset){
    return static_cast<std::uint32_t>(bytes[offset])|(static_cast<std::uint32_t>(bytes[offset+1])<<8)
        |(static_cast<std::uint32_t>(bytes[offset+2])<<16)|(static_cast<std::uint32_t>(bytes[offset+3])<<24);
}
std::uint16_t read16(const std::vector<std::uint8_t>& bytes,std::size_t offset){
    return static_cast<std::uint16_t>(bytes[offset]|(bytes[offset+1]<<8));
}
// Independent test SHA-256 for rewritten fixture manifests. It deliberately does
// not call the product helper, so the inspect reader and this fixture builder
// still agree only through the written bytes.
struct ProjectTestSha256 {
    std::uint32_t state[8]{};std::uint64_t bitLength=0;std::uint8_t buffer[64]{};std::size_t used=0;
    ProjectTestSha256(){reset();}
    void reset(){
        static constexpr std::uint32_t initial[8]{0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
            0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u};
        for(unsigned i=0;i<8;++i)state[i]=initial[i];bitLength=0;used=0;
    }
    static std::uint32_t rotr(std::uint32_t value,unsigned bits){return (value>>bits)|(value<<(32-bits));}
    void transform(const std::uint8_t* block){
        static constexpr std::uint32_t k[64]{
            0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
            0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
            0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
            0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
            0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
            0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
            0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
            0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u};
        std::uint32_t w[64]{};
        for(unsigned i=0;i<16;++i)w[i]=(static_cast<std::uint32_t>(block[i*4])<<24)
            |(static_cast<std::uint32_t>(block[i*4+1])<<16)|(static_cast<std::uint32_t>(block[i*4+2])<<8)
            |block[i*4+3];
        for(unsigned i=16;i<64;++i){
            const auto s0=rotr(w[i-15],7)^rotr(w[i-15],18)^(w[i-15]>>3);
            const auto s1=rotr(w[i-2],17)^rotr(w[i-2],19)^(w[i-2]>>10);
            w[i]=w[i-16]+s0+w[i-7]+s1;
        }
        auto a=state[0],b=state[1],c=state[2],d=state[3],e=state[4],f=state[5],g=state[6],h=state[7];
        for(unsigned i=0;i<64;++i){
            const auto s1=rotr(e,6)^rotr(e,11)^rotr(e,25);
            const auto choose=(e&f)^(~e&g);
            const auto t1=h+s1+choose+k[i]+w[i];
            const auto s0=rotr(a,2)^rotr(a,13)^rotr(a,22);
            const auto majority=(a&b)^(a&c)^(b&c);
            const auto t2=s0+majority;
            h=g;g=f;f=e;e=d+t1;d=c;c=b;b=a;a=t1+t2;
        }
        const std::uint32_t sums[8]{a,b,c,d,e,f,g,h};
        for(unsigned i=0;i<8;++i)state[i]+=sums[i];
    }
    void update(const void* data,std::size_t size){
        const auto* bytes=static_cast<const std::uint8_t*>(data);bitLength+=static_cast<std::uint64_t>(size)*8u;
        while(size){
            const auto take=std::min(size,sizeof(buffer)-used);
            std::memcpy(buffer+used,bytes,take);bytes+=take;size-=take;used+=take;
            if(used==sizeof(buffer)){transform(buffer);used=0;}
        }
    }
    std::string hex(){
        const auto totalBits=bitLength;const std::uint8_t pad=0x80;update(&pad,1);
        const std::uint8_t zero=0;while(used!=56)update(&zero,1);
        std::uint8_t length[8]{};for(unsigned i=0;i<8;++i)length[7-i]=static_cast<std::uint8_t>(totalBits>>(i*8));
        std::memcpy(buffer+used,length,8);transform(buffer);used=0;
        static constexpr char digits[]="0123456789abcdef";std::string text;text.resize(64);
        for(unsigned i=0;i<8;++i)for(unsigned b=0;b<4;++b){
            const auto value=static_cast<std::uint8_t>(state[i]>>(24-b*8));
            text[(i*4+b)*2]=digits[value>>4];text[(i*4+b)*2+1]=digits[value&15];
        }
        return text;
    }
};
std::string projectTestSha256(std::span<const std::uint8_t> bytes){
    ProjectTestSha256 hash;hash.update(bytes.data(),bytes.size());return hash.hex();
}
std::string projectTestPcmSha256(std::span<const float> left,std::span<const float> right){
    ProjectTestSha256 hash;std::uint8_t bits[4]{};
    for(std::size_t frame=0;frame<left.size();++frame){
        const auto append=[&](float sample){
            const auto raw=std::bit_cast<std::uint32_t>(sample);
            bits[0]=static_cast<std::uint8_t>(raw);bits[1]=static_cast<std::uint8_t>(raw>>8);
            bits[2]=static_cast<std::uint8_t>(raw>>16);bits[3]=static_cast<std::uint8_t>(raw>>24);
            hash.update(bits,sizeof bits);
        };
        append(left[frame]);
        if(!right.empty())append(right[frame]);
    }
    return hash.hex();
}
struct ProjectFixtureEntry {
    juce::String path;
    std::vector<std::uint8_t> bytes;
};
std::vector<ProjectFixtureEntry> projectFixtureEntries(const juce::File& file){
    juce::ZipFile archive(file);std::vector<ProjectFixtureEntry> entries;
    for(int index=0;index<archive.getNumEntries();++index){
        const auto* item=archive.getEntry(index);loadCheck(item!=nullptr,"fixture ZIP entry");
        std::unique_ptr<juce::InputStream> stream(archive.createStreamForEntry(*item));
        loadCheck(stream!=nullptr,"fixture ZIP stream");
        ProjectFixtureEntry entry;entry.path=item->filename;
        entry.bytes.resize(static_cast<std::size_t>(item->uncompressedSize));
        loadCheck(stream->read(entry.bytes.data(),static_cast<int>(entry.bytes.size()))
            ==static_cast<int>(entry.bytes.size()),"fixture ZIP read");
        entries.push_back(std::move(entry));
    }
    return entries;
}
void writeProjectFixture(const juce::File& file,const std::vector<ProjectFixtureEntry>& entries){
    juce::ZipFile::Builder builder;
    for(const auto& entry:entries)
        builder.addEntry(std::make_unique<juce::MemoryInputStream>(entry.bytes.data(),entry.bytes.size(),false),
                         0,entry.path,juce::Time::getCurrentTime());
    juce::TemporaryFile temporary(file);
    {
        juce::FileOutputStream stream(temporary.getFile());
        loadCheck(stream.openedOk()&&builder.writeToStream(stream,nullptr),"fixture ZIP write");
        stream.flush();
    }
    loadCheck(temporary.overwriteTargetFileWithTemporary(),"fixture ZIP publish");
}
ProjectFixtureEntry& projectFixtureEntry(std::vector<ProjectFixtureEntry>& entries,const juce::String& path){
    for(auto& entry:entries)if(entry.path==path)return entry;
    loadCheck(false,("fixture entry present: "+path).toRawUTF8());return entries[0];
}
void inspectArchiveWithExternalPython(const juce::File& archive){
    auto script=juce::File(juce::String(__FILE__)).getSiblingFile("ProjectSaveCliTests.py");
    if(!script.existsAsFile())script=juce::File::getCurrentWorkingDirectory().getChildFile("tests/ProjectSaveCliTests.py");
    loadCheck(script.existsAsFile(),"ProjectSaveCliTests.py present");
    juce::ChildProcess child;
    loadCheck(child.start(juce::StringArray{AION_CLI_PYTHON,script.getFullPathName(),
        archive.getFullPathName()}),"external project archive inspector starts");
    const auto deadline=juce::Time::getMillisecondCounterHiRes()+30000;
    while(child.isRunning()&&juce::Time::getMillisecondCounterHiRes()<deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    if(child.isRunning())child.kill();
    const auto output=child.readAllProcessOutput();
    if(child.getExitCode()!=0)std::cerr<<output.toRawUTF8()<<'\n';
    loadCheck(child.getExitCode()==0,"independent archive/hash inspection");
}
} // namespace
int projectSaveProcessorTests(int block){
    loadCheck(block==64||block==128,"project save 64/128 only");
    const auto root=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-project-save-"+juce::Uuid().toString());
    loadCheck(root.createDirectory().wasOk(),"project fixture directory");
    auto p=std::make_unique<AionProcessor>();
    p->setPlayConfigDetails(2,2,48000,block);p->prepareToPlay(48000,block);
    juce::AudioBuffer<float> audio(2,block);juce::MidiBuffer midi;midi.ensureSize(2048);
    auto snapshot=[&]{return p->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    auto pump=[&]{
        audio.clear();const auto before=operations;watching=true;p->processBlock(audio,midi);watching=false;
        loadCheck(operations==before,"project save zero callback allocation/free");
        return snapshot();
    };
    auto send=[&](juce::var request){
        auto* value=request.getDynamicObject();loadCheck(value!=nullptr,"request object");
        if(!value->hasProperty("generation"))value->setProperty("generation",snapshot()["generation"]);
        if(!value->hasProperty("expiresAt"))
            value->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return p->request({request});
    };
    auto waitFor=[&](auto predicate,const char* why){
        for(unsigned n=0;n<8000;++n){auto state=pump();if(predicate(state))return state;std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        const auto last=snapshot();
        std::cerr<<why<<" projectSaveState='"<<last["projectSaveState"].toString().toRawUTF8()
            <<"' status='"<<last["projectSaveStatus"].toString().toRawUTF8()<<'\n';
        loadCheck(false,why);return last;
    };
    auto load=[&](unsigned track,const juce::File& file,const char* why){
        auto state=pump();
        auto reply=send(object({{"operation","loadLoop"},{"track",static_cast<int>(track)},
            {"path",file.getFullPathName()},{"clearEpoch",state["tracks"][track]["clearEpoch"]}}));
        loadCheck(reply["ok"]&&reply["queued"],why);
        return waitFor([&](const juce::var& value){
            return !static_cast<bool>(value["loadBusy"])&&static_cast<int>(value["tracks"][track]["length"])>0;
        },why);
    };
    auto waitSave=[&](const juce::var& reply,const char* why){
        const auto wanted=static_cast<int>(reply["requestId"]);
        return waitFor([&](const juce::var& value){
            return static_cast<int>(value["projectSaveRequest"])==wanted
                &&!static_cast<bool>(value["projectSaveBusy"]);
        },why);
    };
    auto saveTo=[&](const juce::File& target,bool overwrite,const juce::String& name){
        auto state=snapshot();
        return send(object({{"operation","project"},{"action","save"},{"path",target.getFullPathName()},
            {"overwrite",overwrite},{"projectName",name},{"generation",state["generation"]}}));
    };
    loadCheck(pump()["audioReady"],"project test audio prepared");
    const juce::File monoFile=root.getChildFile("mono.wav");
    const juce::File stereoFile=root.getChildFile("stereo.wav");
    const std::vector<std::int16_t> monoSamples{-32768,-1,0,1,32767};
    const std::vector<std::int16_t> stereoSamples{-32768,-32767,-12345,12345,-1,0,1,32767,
        1111,-2222,3333,-4444,5555,-6666,7777,-8888};
    writeFile(monoFile,wav(1,48000,monoSamples));
    writeFile(stereoFile,wav(2,48000,stereoSamples));
    load(0,monoFile,"mono fixture loads");
    load(1,stereoFile,"stereo fixture loads");
    const juce::String monoName=juce::String::fromUTF8("Bajo \xC3\x91" "and\xC3\xBA");
    const juce::String stereoName=juce::String::fromUTF8("Bater\xC3\xAD" "a \xF0\x9F\x8E\xB5");
    const juce::String projectName=juce::String::fromUTF8("Proyecto \xC3\x91" "and\xC3\xBA \xF0\x9F\x8E\xB5");
    loadCheck(send(object({{"operation","renameLoop"},{"track",0},{"name",monoName}}))["ok"],"mono rename");
    loadCheck(send(object({{"operation","renameLoop"},{"track",1},{"name",stereoName}}))["ok"],"stereo rename");
    loadCheck(send(object({{"operation","loop"},{"track",0},{"action","volume"},{"value",0.25}}))["ok"],"mono volume");
    loadCheck(send(object({{"operation","loop"},{"track",0},{"action","pan"},{"value",7}}))["ok"],"mono pan");
    loadCheck(send(object({{"operation","loop"},{"track",0},{"action","feedback"},{"value",0.4}}))["ok"],"mono feedback");
    loadCheck(send(object({{"operation","loop"},{"track",0},{"action","mute"},{"value",1}}))["ok"],"mono mute");
    loadCheck(send(object({{"operation","loop"},{"track",0},{"action","reverse"},{"value",1}}))["ok"],"mono reverse");
    loadCheck(send(object({{"operation","loop"},{"track",0},{"action","startDelay"},{"value",0.25}}))["ok"],"mono start metadata");
    loadCheck(send(object({{"operation","loop"},{"track",1},{"action","volume"},{"value",1.5}}))["ok"],"stereo volume");
    loadCheck(send(object({{"operation","loop"},{"track",1},{"action","pan"},{"value",2}}))["ok"],"stereo pan");
    loadCheck(send(object({{"operation","loop"},{"track",1},{"action","feedback"},{"value",0.9}}))["ok"],"stereo feedback");
    loadCheck(send(object({{"operation","equalizer"},{"track",0},{"action","set"},{"values",juce::JSON::parse(R"({"p1Gain":3})")}}))["ok"],"equalizer state");
    loadCheck(send(object({{"operation","equalizer"},{"track",1},{"action","enable"},{"enabled",true}}))["ok"],"rendered EQ enable");
    loadCheck(send(object({{"operation","equalizer"},{"track",1},{"action","set"},{"values",juce::JSON::parse(R"({"p1Gain":6})")}}))["ok"],"rendered EQ state");
    waitFor([](const juce::var& value){
        return static_cast<bool>(value["tracks"][1]["equalizer"]["enabled"])
            &&std::abs(static_cast<double>(value["tracks"][1]["equalizer"]["values"]["p1Gain"])-6.0)<1e-6;
    },"rendered EQ commits");
    const std::string customAfxName="Custom Project Gain With A Deliberately Long Name";
    auto afx=juce::JSON::parse(R"({"operation":"afx","action":"import"})");
    afx.getDynamicObject()->setProperty("document",juce::String(projectAfxDocument(customAfxName,"E",0.8,-0.3)));
    afx.getDynamicObject()->setProperty("letter",juce::String("E"));
    auto afxReply=send(afx);
    loadCheck(afxReply["ok"]&&afxReply["afxStatus"].toString()=="queued","AFX import queued");
    waitFor([](const juce::var& state){return static_cast<int>(state["afxCount"])==1;}, "AFX import commits");
    loadCheck(send(object({{"operation","midiConfig"},{"action","enable"},{"enabled",true}}))["ok"],"MIDI enabled state");
    loadCheck(send(object({{"operation","midiConfig"},{"action","clear"},{"target",0}}))["ok"],"MIDI learned mapping state");
    loadCheck(send(object({{"operation","midiConfig"},{"action","eqTrack"},{"track",3}}))["ok"],"MIDI control state");
    loadCheck(send(object({{"operation","setParameter"},{"id","masterGain"},{"value",1.25}}))["ok"],"global master state");
    loadCheck(send(object({{"operation","setParameter"},{"id","syncBpm"},{"value",97}}))["ok"],"global tempo state");
    auto state=waitFor([](const juce::var& value){
        return std::abs(static_cast<double>(value["tracks"][0]["equalizer"]["values"]["p1Gain"])-3.0)<1e-6;
    },"equalizer commits");

    const juce::File target=root.getChildFile("session.aionp");
    auto reply=saveTo(target,false,projectName);
    loadCheck(reply["ok"]&&reply["queued"],"project save admitted");
    state=waitSave(reply,"project save completes");
    loadCheck(state["projectSaveState"].toString()=="saved",("project save state "+state["projectSaveStatus"].toString()).toRawUTF8());
    loadCheck(target.existsAsFile()&&target.getSize()>0,"project archive exists");
    juce::ZipFile archive(target);
    loadCheck(archive.getNumEntries()>=4,"archive has manifest/state/two WAVs");
    const auto manifestBytes=readArchiveEntry(archive,"manifest.json");
    const auto manifest=juce::JSON::parse(juce::String::fromUTF8(
        reinterpret_cast<const char*>(manifestBytes.data()),static_cast<int>(manifestBytes.size())));
    loadCheck(manifest["format"].toString()=="aion-project","manifest format");
    loadCheck(static_cast<int>(manifest["formatVersion"])==1,"manifest version");
    loadCheck(static_cast<int>(manifest["sampleRate"])==48000,"manifest sample rate");
    loadCheck(manifest["projectName"].toString()==projectName,"manifest Unicode project name");
    loadCheck(manifest["tracks"].size()==static_cast<int>(aion::LoopBank::trackCount),"manifest exactly 20 tracks");
    for(int id=0;id<static_cast<int>(aion::LoopBank::trackCount);++id)
        loadCheck(static_cast<int>(manifest["tracks"][id]["id"])==id,"manifest ordered track IDs");
    loadCheck(manifest["tracks"][0]["name"].toString()==monoName,"manifest mono Unicode name");
    loadCheck(manifest["tracks"][1]["name"].toString()==stereoName,"manifest stereo Unicode name");
    loadCheck(std::abs(static_cast<double>(manifest["tracks"][0]["volume"])-0.25)<1e-6,"manifest mono volume");
    loadCheck(static_cast<bool>(manifest["tracks"][0]["muted"]),"manifest mono mute");
    loadCheck(static_cast<bool>(manifest["tracks"][0]["reverse"]),"manifest mono reverse");
    loadCheck(std::abs(static_cast<double>(manifest["tracks"][1]["feedback"])-0.9)<1e-6,"manifest stereo feedback");
    loadCheck(manifest["tracks"][0].getDynamicObject()->hasProperty("audio")
        &&manifest["tracks"][1].getDynamicObject()->hasProperty("audio"),"manifest audio entries");
    loadCheck(!manifest["tracks"][2].getDynamicObject()->hasProperty("audio"),"empty track has no audio entry");
    const auto stateBytes=readArchiveEntry(archive,"state.bin");
    loadCheck(stateBytes.size()>0&&stateBytes.size()<=1024u*1024u,"state block bounded");
    loadCheck(p->getXmlFromBinary(stateBytes.data(),static_cast<int>(stateBytes.size()))!=nullptr,"state block parses as native XML");
    const auto wav0=readArchiveEntry(archive,"audio/loop-00.wav");
    const auto wav1=readArchiveEntry(archive,"audio/loop-01.wav");
    loadCheck(std::string(reinterpret_cast<const char*>(wav0.data()),4)=="RIFF","mono WAV RIFF");
    loadCheck(read16(wav0,20)==3&&read16(wav0,22)==1&&read32(wav0,24)==48000&&read16(wav0,34)==32,
        "mono float32 channel/rate/bits");
    loadCheck(read32(wav0,52)==static_cast<std::uint32_t>(monoSamples.size()*4),"mono WAV exact data length");
    loadCheck(read16(wav1,20)==3&&read16(wav1,22)==2,"stereo WAV format/channels");
    loadCheck(read32(wav1,52)==static_cast<std::uint32_t>(stereoSamples.size()*4),"stereo WAV exact byte length");
    loadCheck(std::bit_cast<std::uint32_t>(static_cast<float>(monoSamples[0]/32768.0f))==read32(wav0,56),
        "mono WAV preserves stored float bits");
    loadCheck(std::bit_cast<std::uint32_t>(static_cast<float>(stereoSamples[1]/32768.0f))==read32(wav1,60),
        "stereo WAV preserves stored float bits");
    inspectArchiveWithExternalPython(target);
    // Actual external CLI: a real LocalCommandServer plus tools/aion.py project
    // save. The child process is the product CLI, not a direct request replay.
    {
        const auto cliRoot=root.getChildFile("cli");loadCheck(cliRoot.createDirectory().wasOk(),"project CLI root");
        auto cliScript=juce::File(juce::String(__FILE__)).getParentDirectory().getParentDirectory()
            .getChildFile("tools").getChildFile("aion.py");
        if(!cliScript.existsAsFile())
            cliScript=juce::File::getCurrentWorkingDirectory().getChildFile("tools/aion.py");
        loadCheck(cliScript.existsAsFile(),"tools/aion.py present");
        const auto cliTarget=root.getChildFile("cli-save.aionp");
        aion::LocalCommandServer server([&](const juce::var& value){return p->request({value});},cliRoot);
        loadCheck(server.ready(),"project CLI server");
        const auto openRoot=root.getChildFile("cli-open");loadCheck(openRoot.createDirectory().wasOk(),"project open CLI root");
        auto openP=std::make_unique<AionProcessor>();
        openP->setPlayConfigDetails(2,2,48000,block);openP->prepareToPlay(48000,block);
        juce::AudioBuffer<float> openAudio(2,block);juce::MidiBuffer openMidi;
        openAudio.clear();openP->processBlock(openAudio,openMidi);
        aion::LocalCommandServer openServer([&](const juce::var& value){return openP->request({value});},openRoot);
        loadCheck(openServer.ready(),"project open CLI server");
        juce::ChildProcess saveChild,inspectChild,missingChild,openChild;
        struct CliOutcome {int exitCode=0;juce::String output;bool timedOut=false;};
        CliOutcome saveResult,inspectResult,missingResult,openResult;
        const auto startCli=[&](juce::ChildProcess& process,const juce::StringArray& arguments){
            return process.start(arguments,juce::ChildProcess::wantStdOut|juce::ChildProcess::wantStdErr);
        };
        loadCheck(startCli(saveChild,juce::StringArray{AION_CLI_PYTHON,cliScript.getFullPathName(),
            "--root",cliRoot.getFullPathName(),"--instance",server.id(),
            "project","save","--path",cliTarget.getFullPathName(),"--name","CLI Project"}),
            "external project save CLI starts");
        const auto deadline=juce::Time::getMillisecondCounterHiRes()+60000;
        bool saveSeen=false,inspectSeen=false,missingSeen=false,openSeen=false;
        int stage=0;
        struct Pump final:juce::Timer{std::function<void()> tick;void timerCallback()override{tick();}} timer;
        timer.tick=[&]{
            pump();
            openAudio.clear();openMidi.clear();openP->processBlock(openAudio,openMidi);
            const auto expired=juce::Time::getMillisecondCounterHiRes()>deadline;
            if(stage==0){
                const bool running=saveChild.isRunning();
                if(running)saveSeen=true;
                if((saveSeen&&!running)||expired){
                    saveResult.timedOut=running;
                    if(running)saveChild.kill();
                    saveResult.output=saveChild.readAllProcessOutput();
                    saveResult.exitCode=static_cast<int>(saveChild.getExitCode());
                    if(saveResult.timedOut){juce::MessageManager::getInstance()->stopDispatchLoop();return;}
                    loadCheck(startCli(inspectChild,juce::StringArray{AION_CLI_PYTHON,cliScript.getFullPathName(),
                        "--root",cliRoot.getFullPathName(),"--instance",server.id(),
                        "project","inspect","--path",target.getFullPathName()}),
                        "external project inspect CLI starts");
                    stage=1;
                }
            }else if(stage==1){
                const bool running=inspectChild.isRunning();
                if(running)inspectSeen=true;
                if((inspectSeen&&!running)||expired){
                    inspectResult.timedOut=running;
                    if(running)inspectChild.kill();
                    inspectResult.output=inspectChild.readAllProcessOutput();
                    inspectResult.exitCode=static_cast<int>(inspectChild.getExitCode());
                    if(inspectResult.timedOut){juce::MessageManager::getInstance()->stopDispatchLoop();return;}
                    loadCheck(startCli(missingChild,juce::StringArray{AION_CLI_PYTHON,cliScript.getFullPathName(),
                        "--root",cliRoot.getFullPathName(),"--instance",server.id(),
                        "project","inspect","--path",root.getChildFile("missing.aionp").getFullPathName()}),
                        "external project inspect error CLI starts");
                    stage=2;
                }
            }else if(stage==2){
                const bool running=missingChild.isRunning();
                if(running)missingSeen=true;
                if((missingSeen&&!running)||expired){
                    missingResult.timedOut=running;
                    if(running)missingChild.kill();
                    missingResult.output=missingChild.readAllProcessOutput();
                    missingResult.exitCode=static_cast<int>(missingChild.getExitCode());
                    if(missingResult.timedOut){juce::MessageManager::getInstance()->stopDispatchLoop();return;}
                    loadCheck(startCli(openChild,juce::StringArray{AION_CLI_PYTHON,cliScript.getFullPathName(),
                        "--root",openRoot.getFullPathName(),"--instance",openServer.id(),
                        "project","open","--path",target.getFullPathName()}),
                        "external project open CLI starts");
                    stage=3;
                }
            }else{
                const bool running=openChild.isRunning();
                if(running)openSeen=true;
                if((openSeen&&!running)||expired){
                    openResult.timedOut=running;
                    if(running)openChild.kill();
                    openResult.output=openChild.readAllProcessOutput();
                    openResult.exitCode=static_cast<int>(openChild.getExitCode());
                    juce::MessageManager::getInstance()->stopDispatchLoop();
                }
            }
        };
        timer.startTimer(3);juce::MessageManager::getInstance()->runDispatchLoop();timer.stopTimer();
        loadCheck(!saveResult.timedOut,"external project save CLI completed");
        if(saveResult.exitCode!=0)std::cerr<<saveResult.output.toRawUTF8()<<'\n';
        loadCheck(saveResult.exitCode==0,"external project save CLI acceptance");
        loadCheck(cliTarget.existsAsFile(),"external CLI created the archive");
        inspectArchiveWithExternalPython(cliTarget);
        loadCheck(!inspectResult.timedOut,"external project inspect CLI completed");
        if(inspectResult.exitCode!=0)std::cerr<<inspectResult.output.toRawUTF8()<<'\n';
        loadCheck(inspectResult.exitCode==0,"external project inspect CLI acceptance");
        const auto inspectJson=juce::JSON::parse(inspectResult.output);
        loadCheck(static_cast<bool>(inspectJson["validated"])
            &&static_cast<int>(inspectJson["project"]["presentTracks"])==2,
            "external CLI inspect summary identity");
        loadCheck(!missingResult.timedOut,"external project inspect error CLI completed");
        loadCheck(missingResult.exitCode==1,"external CLI inspect error exit identity");
        const auto missingJson=juce::JSON::parse(missingResult.output);
        loadCheck(!static_cast<bool>(missingJson["ok"])
            &&missingJson["error"].toString().contains("does not exist"),
            "external CLI inspect error identity");
        loadCheck(!openResult.timedOut,"external project open CLI completed");
        if(openResult.exitCode!=0)std::cerr<<openResult.output.toRawUTF8()<<'\n';
        loadCheck(openResult.exitCode==0,"external project open CLI acceptance");
        const auto openJson=juce::JSON::parse(openResult.output);
        loadCheck(static_cast<bool>(openJson["applied"]),"external CLI open reports applied");
        const auto openedState=openP->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
        loadCheck(openedState["tracks"][0]["name"].toString()==monoName,"external CLI open restores names");
        loadCheck(static_cast<int>(openedState["tracks"][1]["length"])==static_cast<int>(stereoSamples.size()/2),
            "external CLI open restores stereo PCM");
    }

    // D2b29 S2a read-only inspect: validate the accepted S1 archive, prove the
    // live session is untouched on success/every failure, then exercise bounded
    // malformed fixtures, cancellation and out-of-memory recovery.
    {
        auto inspectArchive=[&](const juce::File& archive){
            return send(object({{"operation","project"},{"action","inspect"},
                {"path",archive.getFullPathName()}}));
        };
        auto waitInspect=[&](const juce::var& reply,const char* why){
            const auto wanted=static_cast<int>(reply["requestId"]);
            return waitFor([&](const juce::var& value){
                return static_cast<int>(value["projectInspectRequest"])==wanted
                    &&!static_cast<bool>(value["projectInspectBusy"]);
            },why);
        };
        auto inspectRejected=[&](const juce::File& archive,const char* why,const char* expected){
            auto reply=inspectArchive(archive);
            loadCheck(reply["ok"]&&reply["queued"],why);
            auto state=waitInspect(reply,why);
            loadCheck(state["projectInspectState"].toString()=="failed",
                (juce::String("inspect rejects: ")+why).toRawUTF8());
            loadCheck(!state["projectInspectSummary"].isObject(),"failed inspect publishes no summary");
            const auto status=state["projectInspectStatus"].toString();
            loadCheck(status.containsIgnoreCase(expected),
                (juce::String("inspect error identity for ")+why+": "+status).toRawUTF8());
            return state;
        };
        const auto liveBefore=pump();
        auto reply=inspectArchive(target);
        loadCheck(reply["ok"]&&reply["queued"],"project inspect admitted");
        auto inspected=waitInspect(reply,"project inspect validates the S1 archive");
        loadCheck(inspected["projectInspectState"].toString()=="validated",
            (juce::String("inspect state: ")+inspected["projectInspectStatus"].toString()).toRawUTF8());
        const auto summary=inspected["projectInspectSummary"];
        loadCheck(summary.isObject(),"inspect publishes a summary object");
        loadCheck(summary["format"].toString()=="aion-project","inspect format");
        loadCheck(static_cast<int>(summary["formatVersion"])==1,"inspect format version");
        loadCheck(summary["projectName"].toString()==projectName,"inspect Unicode project name");
        loadCheck(std::abs(static_cast<double>(summary["sampleRate"])-48000.0)<1e-9,"inspect sample rate");
        loadCheck(static_cast<int>(summary["trackCount"])==20,"inspect track count");
        loadCheck(static_cast<int>(summary["presentTracks"])==2,"inspect present track count");
        loadCheck(summary["stateSha256"].toString().length()==64,"inspect state hash identity");
        loadCheck(static_cast<int>(summary["tracks"][0]["length"])==static_cast<int>(monoSamples.size()),
            "inspect mono length");
        loadCheck(static_cast<int>(summary["tracks"][1]["length"])==static_cast<int>(stereoSamples.size()/2),
            "inspect stereo length");
        loadCheck(static_cast<int>(summary["tracks"][0]["sourceChannels"])==1,"inspect mono channels");
        loadCheck(static_cast<int>(summary["tracks"][1]["sourceChannels"])==2,"inspect stereo channels");
        loadCheck(summary["tracks"][0]["name"].toString()==monoName,"inspect mono Unicode name");
        loadCheck(summary["tracks"][1]["name"].toString()==stereoName,"inspect stereo Unicode name");
        std::vector<float> monoPcm;
        for(const auto sample:monoSamples)monoPcm.push_back(static_cast<float>(sample/32768.0f));
        std::vector<float> stereoLeft,stereoRight;
        for(std::size_t i=0;i<stereoSamples.size();i+=2){
            stereoLeft.push_back(static_cast<float>(stereoSamples[i]/32768.0f));
            stereoRight.push_back(static_cast<float>(stereoSamples[i+1]/32768.0f));
        }
        loadCheck(summary["tracks"][0]["pcmSha256"].toString()
            ==juce::String(projectTestPcmSha256(monoPcm,{})),"inspect mono PCM bits are exact");
        loadCheck(summary["tracks"][1]["pcmSha256"].toString()
            ==juce::String(projectTestPcmSha256(stereoLeft,stereoRight)),"inspect stereo PCM bits are exact");
        auto liveAfterInspect=pump();
        loadCheck(static_cast<int>(liveAfterInspect["generation"])==static_cast<int>(liveBefore["generation"]),
            "inspect leaves audio generation untouched");
        loadCheck(static_cast<int>(liveAfterInspect["tracks"][0]["waveformId"])
            ==static_cast<int>(liveBefore["tracks"][0]["waveformId"]),"inspect leaves mono clip identity untouched");
        loadCheck(static_cast<int>(liveAfterInspect["tracks"][1]["waveformId"])
            ==static_cast<int>(liveBefore["tracks"][1]["waveformId"]),"inspect leaves stereo clip identity untouched");
        loadCheck(liveAfterInspect["tracks"][0]["name"].toString()==monoName,"inspect leaves names untouched");
        loadCheck(std::abs(static_cast<double>(liveAfterInspect["masterGain"])
            -static_cast<double>(liveBefore["masterGain"]))<1e-9,"inspect leaves global settings untouched");
        loadCheck(static_cast<int>(liveAfterInspect["midi"]["eqTrack"])
            ==static_cast<int>(liveBefore["midi"]["eqTrack"]),"inspect leaves MIDI mappings untouched");
        loadCheck(static_cast<int>(liveAfterInspect["afxCount"])==static_cast<int>(liveBefore["afxCount"]),
            "inspect leaves AFX registry untouched");

        const auto baseEntries=projectFixtureEntries(target);
        auto manifestOf=[&](std::vector<ProjectFixtureEntry>& entries){
            auto& entry=projectFixtureEntry(entries,"manifest.json");
            return juce::JSON::parse(juce::String::fromUTF8(reinterpret_cast<const char*>(entry.bytes.data()),
                static_cast<int>(entry.bytes.size())));
        };
        auto setManifest=[&](std::vector<ProjectFixtureEntry>& entries,const juce::var& manifest){
            const auto text=juce::JSON::toString(manifest,false);
            const auto size=static_cast<std::size_t>(text.getNumBytesAsUTF8());
            const auto* raw=reinterpret_cast<const std::uint8_t*>(text.toRawUTF8());
            projectFixtureEntry(entries,"manifest.json").bytes.assign(raw,raw+size);
        };
        auto setTrack=[&](juce::var& manifest,int index,const char* property,juce::var value){
            auto tracks=manifest["tracks"];auto* list=tracks.getArray();
            (*list).getReference(index).getDynamicObject()->setProperty(property,value);
            manifest.getDynamicObject()->setProperty("tracks",tracks);
        };
        auto setAudioHash=[&](juce::var& manifest,int index,const std::vector<std::uint8_t>& bytes){
            setTrack(manifest,index,"audioSha256",
                juce::String(projectTestSha256(bytes)));
        };
        auto writeVariant=[&](const char* name,std::vector<ProjectFixtureEntry> entries){
            auto file=root.getChildFile(name);writeProjectFixture(file,entries);return file;
        };
        // Rewrite the state entry from the accepted S1 archive, then rebuild the
        // independent manifest hash so each malformed fixture is accepted by the
        // archive checks and rejected by the state validator itself.
        auto rewriteState=[&](std::vector<ProjectFixtureEntry>& entries,const auto& mutate){
            auto& stateEntry=projectFixtureEntry(entries,"state.bin");
            auto xml=p->getXmlFromBinary(stateEntry.bytes.data(),
                static_cast<int>(stateEntry.bytes.size()));
            loadCheck(xml!=nullptr,"fixture state XML");
            auto tree=juce::ValueTree::fromXml(*xml);
            loadCheck(tree.isValid(),"fixture state tree");
            mutate(tree);
            juce::MemoryBlock changedState;
            auto changedXml=tree.createXml();
            loadCheck(changedXml!=nullptr,"fixture state XML rewrite");
            p->copyXmlToBinary(*changedXml,changedState);
            const auto* begin=static_cast<const std::uint8_t*>(changedState.getData());
            stateEntry.bytes.assign(begin,begin+changedState.getSize());
        };
        auto rejectStateVariant=[&](const char* name,const auto& mutate,
                                    const char* why,const char* expected){
            auto entries=baseEntries;auto manifest=manifestOf(entries);
            rewriteState(entries,mutate);
            auto& changed=projectFixtureEntry(entries,"state.bin");
            manifest.getDynamicObject()->setProperty("stateSha256",
                juce::String(projectTestSha256(changed.bytes)));
            setManifest(entries,manifest);
            inspectRejected(writeVariant(name,entries),why,expected);
        };
        auto acceptStateVariant=[&](const char* name,const auto& mutate){
            auto entries=baseEntries;auto manifest=manifestOf(entries);
            rewriteState(entries,mutate);
            auto& changed=projectFixtureEntry(entries,"state.bin");
            manifest.getDynamicObject()->setProperty("stateSha256",
                juce::String(projectTestSha256(changed.bytes)));
            setManifest(entries,manifest);
            auto file=writeVariant(name,entries);
            auto accepted=inspectArchive(file);
            loadCheck(accepted["ok"]&&accepted["queued"],
                (juce::String(name)+" inspect admitted").toRawUTF8());
            auto acceptedState=waitInspect(accepted,(juce::String(name)+" validates").toRawUTF8());
            loadCheck(acceptedState["projectInspectState"].toString()=="validated",
                ((juce::String(name)+": ")+acceptedState["projectInspectStatus"].toString()).toRawUTF8());
        };
        auto setStateValue=[&](juce::ValueTree& tree,const char* id,const char* value){
            auto parameter=tree.getChildWithProperty("id",id);
            loadCheck(parameter.isValid(),(juce::String("fixture parameter ")+id).toRawUTF8());
            parameter.setProperty("value",value,nullptr);
        };
        // Declared-size mismatch: the WAV still has five mono frames.
        {
            auto entries=baseEntries;auto manifest=manifestOf(entries);
            setTrack(manifest,0,"length",6);setManifest(entries,manifest);
            inspectRejected(writeVariant("bad-size.aionp",entries),"size mismatch","length/channel/rate");
        }
        // Channel identity mismatch between manifest and canonical WAV header.
        {
            auto entries=baseEntries;auto manifest=manifestOf(entries);
            setTrack(manifest,0,"sourceChannels",2);setManifest(entries,manifest);
            inspectRejected(writeVariant("bad-channels.aionp",entries),"channel mismatch","length/channel/rate");
        }
        // Project rate mismatch: the reader retains the declared rate and must
        // reject instead of resampling.
        {
            auto entries=baseEntries;auto manifest=manifestOf(entries);
            manifest.getDynamicObject()->setProperty("sampleRate",44100);setManifest(entries,manifest);
            inspectRejected(writeVariant("bad-rate.aionp",entries),"rate mismatch","sample_rate_mismatch");
        }
        // State hash mismatch.
        {
            auto entries=baseEntries;auto manifest=manifestOf(entries);
            manifest.getDynamicObject()->setProperty("stateSha256",juce::String::repeatedString("0",64));
            setManifest(entries,manifest);
            inspectRejected(writeVariant("bad-state-hash.aionp",entries),"state hash","SHA-256");
        }
        // Schema/version/order/unknown-field identity.
        {
            auto entries=baseEntries;auto manifest=manifestOf(entries);
            manifest.getDynamicObject()->setProperty("formatVersion",2);setManifest(entries,manifest);
            inspectRejected(writeVariant("bad-version.aionp",entries),"future format version","format version");
        }
        {
            auto entries=baseEntries;auto manifest=manifestOf(entries);
            manifest.getDynamicObject()->setProperty("futureField",1);setManifest(entries,manifest);
            inspectRejected(writeVariant("bad-schema.aionp",entries),"unsupported manifest field","unsupported field");
        }
        {
            auto entries=baseEntries;auto manifest=manifestOf(entries);
            setTrack(manifest,0,"id",1);setManifest(entries,manifest);
            inspectRejected(writeVariant("bad-order.aionp",entries),"track order","ID/order");
        }
        // A valid XML/tree/hash cannot make an out-of-range native parameter
        // acceptable. NormalisableRange conversion clamps and is not validation.
        {
            auto entries=baseEntries;auto manifest=manifestOf(entries);
            auto& stateEntry=projectFixtureEntry(entries,"state.bin");
            auto xml=p->getXmlFromBinary(stateEntry.bytes.data(),static_cast<int>(stateEntry.bytes.size()));
            loadCheck(xml!=nullptr,"parameter rejection fixture XML");
            auto tree=juce::ValueTree::fromXml(*xml);
            auto parameter=tree.getChildWithProperty("id","masterGain");
            loadCheck(parameter.isValid(),"parameter rejection fixture gain");
            parameter.setProperty("value","999",nullptr);
            juce::MemoryBlock changedState;
            auto changedXml=tree.createXml();
            p->copyXmlToBinary(*changedXml,changedState);
            const auto* begin=static_cast<const std::uint8_t*>(changedState.getData());
            stateEntry.bytes.assign(begin,begin+changedState.getSize());
            manifest.getDynamicObject()->setProperty("stateSha256",juce::String(projectTestSha256(stateEntry.bytes)));
            setManifest(entries,manifest);
            inspectRejected(writeVariant("bad-parameter-range.aionp",entries),"out-of-range parameter","parameter");
        }
        // Strict denormalized/string/type fixtures. Each carries a recomputed
        // state hash so only the validator can reject it.
        rejectStateVariant("bad-parameter-low.aionp",[&](juce::ValueTree& tree){
            setStateValue(tree,"masterGain","-0.0001");
        },"low finite parameter","range");
        rejectStateVariant("bad-parameter-high.aionp",[&](juce::ValueTree& tree){
            setStateValue(tree,"masterGain","2.0001");
        },"high finite parameter","range");
        rejectStateVariant("bad-parameter-huge.aionp",[&](juce::ValueTree& tree){
            setStateValue(tree,"masterGain","1.0e300");
        },"huge finite parameter","range");
        rejectStateVariant("bad-parameter-empty.aionp",[&](juce::ValueTree& tree){
            setStateValue(tree,"masterGain","");
        },"empty parameter string","nonnumeric");
        rejectStateVariant("bad-parameter-junk.aionp",[&](juce::ValueTree& tree){
            setStateValue(tree,"masterGain","1.0x");
        },"trailing junk parameter string","nonnumeric");
        rejectStateVariant("bad-parameter-bool-fraction.aionp",[&](juce::ValueTree& tree){
            setStateValue(tree,"inputMonitor","0.5");
        },"fractional boolean parameter","discrete");
        rejectStateVariant("bad-parameter-enum-fraction.aionp",[&](juce::ValueTree& tree){
            setStateValue(tree,"syncMode","1.5");
        },"fractional choice parameter","discrete");
        rejectStateVariant("bad-parameter-properties.aionp",[&](juce::ValueTree& tree){
            auto parameter=tree.getChildWithProperty("id","masterGain");
            loadCheck(parameter.isValid(),"extra-property fixture gain");
            parameter.setProperty("future",1,nullptr);
        },"extra parameter property","properties");
        rejectStateVariant("missing-parameter.aionp",[&](juce::ValueTree& tree){
            tree.removeChild(tree.getChildWithProperty("id","masterGain"),nullptr);
        },"missing required parameter","parameter");
        rejectStateVariant("duplicate-parameter.aionp",[&](juce::ValueTree& tree){
            tree.appendChild(tree.getChildWithProperty("id","masterGain").createCopy(),nullptr);
        },"duplicate parameter","duplicate");
        rejectStateVariant("missing-bank.aionp",[&](juce::ValueTree& tree){
            tree.removeChild(tree.getChildWithName("LoopReverbs"),nullptr);
        },"missing required bank","LoopReverbs");
        rejectStateVariant("duplicate-bank.aionp",[&](juce::ValueTree& tree){
            tree.appendChild(tree.getChildWithName("LoopDelays").createCopy(),nullptr);
        },"duplicate required bank","Delay");
        // Range endpoints and the writer's integral discrete serialization stay
        // legal; strictness must not reject a valid native save.
        acceptStateVariant("legal-endpoints.aionp",[&](juce::ValueTree& tree){
            setStateValue(tree,"masterGain","0");
            setStateValue(tree,"inputMonitor","1.0");
            setStateValue(tree,"autoPlayAfterRecord","0.0");
            setStateValue(tree,"syncMode","2.0");
            setStateValue(tree,"syncBpm","10");
            setStateValue(tree,"syncBars","64");
            setStateValue(tree,"syncNum","1");
            setStateValue(tree,"syncDen","32");
            setStateValue(tree,"countInVisual","1");
            setStateValue(tree,"countInAudio","0");
            setStateValue(tree,"metronomeEnabled","1.0");
            setStateValue(tree,"metronomeVolume","2");
        });
        // Recursive JSON/XML parsing is depth bounded before it starts.
        {
            auto entries=baseEntries;auto manifest=manifestOf(entries);
            juce::var nested(juce::Array<juce::var>{});
            for(int depth=0;depth<100;++depth){
                juce::Array<juce::var> wrapper;wrapper.add(nested);nested=juce::var(wrapper);
            }
            manifest.getDynamicObject()->setProperty("format",nested);setManifest(entries,manifest);
            inspectRejected(writeVariant("bad-manifest-nesting.aionp",entries),
                "deeply nested manifest","nesting");
        }
        rejectStateVariant("bad-state-nesting.aionp",[&](juce::ValueTree& tree){
            juce::ValueTree nested("Nested");
            juce::ValueTree cursor=nested;
            for(int depth=0;depth<100;++depth){
                juce::ValueTree child("Nested");
                cursor.appendChild(child,nullptr);cursor=child;
            }
            tree.appendChild(nested,nullptr);
        },"deeply nested state","nesting");
        {
            auto entries=baseEntries;auto manifest=manifestOf(entries);
            auto& stateEntry=projectFixtureEntry(entries,"state.bin");
            const std::string marker="<AionState";
            const auto found=std::search(stateEntry.bytes.begin()+8,stateEntry.bytes.end(),
                marker.begin(),marker.end());
            loadCheck(found!=stateEntry.bytes.end(),"DTD fixture root marker");
            const std::string dtd="<!DOCTYPE AionState [<!ENTITY x \"y\">]>";
            const auto position=static_cast<std::size_t>(found-stateEntry.bytes.begin());
            stateEntry.bytes.insert(stateEntry.bytes.begin()+static_cast<std::ptrdiff_t>(position),
                dtd.begin(),dtd.end());
            const auto length=read32(stateEntry.bytes,4)+static_cast<std::uint32_t>(dtd.size());
            stateEntry.bytes[4]=static_cast<std::uint8_t>(length);
            stateEntry.bytes[5]=static_cast<std::uint8_t>(length>>8);
            stateEntry.bytes[6]=static_cast<std::uint8_t>(length>>16);
            stateEntry.bytes[7]=static_cast<std::uint8_t>(length>>24);
            manifest.getDynamicObject()->setProperty("stateSha256",
                juce::String(projectTestSha256(stateEntry.bytes)));
            setManifest(entries,manifest);
            inspectRejected(writeVariant("bad-dtd.aionp",entries),"XML DTD/entity","declaration");
        }
        // A rejection is not sticky: the original archive still inspects.
        {
            auto recovered=inspectArchive(target);
            loadCheck(recovered["ok"]&&recovered["queued"],"inspect after rejection admitted");
            auto recoveredState=waitInspect(recovered,"inspect after rejection validates");
            loadCheck(recoveredState["projectInspectState"].toString()=="validated",
                "fresh inspect after malformed state recovers");
        }
        // Corrupt state XML behind a valid new hash.
        {
            auto entries=baseEntries;auto manifest=manifestOf(entries);
            auto& stateEntry=projectFixtureEntry(entries,"state.bin");
            stateEntry.bytes.resize(8);
            manifest.getDynamicObject()->setProperty("stateSha256",
                juce::String(projectTestSha256(stateEntry.bytes)));
            setManifest(entries,manifest);
            inspectRejected(writeVariant("bad-state.aionp",entries),"state block","state block");
        }
        // Nonfinite audio behind a valid hash.
        {
            auto entries=baseEntries;auto manifest=manifestOf(entries);
            auto& audio=projectFixtureEntry(entries,"audio/loop-00.wav");
            audio.bytes[56]=0;audio.bytes[57]=0;audio.bytes[58]=0xc0;audio.bytes[59]=0x7f;
            setAudioHash(manifest,0,audio.bytes);setManifest(entries,manifest);
            inspectRejected(writeVariant("bad-nonfinite.aionp",entries),"nonfinite audio","float_out_of_range");
        }
        // A canonical WAV whose fact frame count disagrees with its data length
        // and manifest must be rejected before any PCM is adopted.
        {
            auto entries=baseEntries;auto manifest=manifestOf(entries);
            auto& audio=projectFixtureEntry(entries,"audio/loop-00.wav");
            audio.bytes[44]=6;audio.bytes[45]=0;audio.bytes[46]=0;audio.bytes[47]=0;
            setAudioHash(manifest,0,audio.bytes);setManifest(entries,manifest);
            inspectRejected(writeVariant("bad-fact.aionp",entries),"fact frame mismatch","WAV header");
        }
        // Unexpected, traversal and duplicate entry names.
        {
            auto entries=baseEntries;entries.push_back({"notes.txt",{1,2,3}});
            inspectRejected(writeVariant("bad-extra.aionp",entries),"unexpected entry","unexpected or missing");
        }
        {
            auto entries=baseEntries;entries.push_back({"../escape.txt",{1,2,3}});
            inspectRejected(writeVariant("bad-traversal.aionp",entries),"traversal entry","unsafe entry name");
        }
        {
            auto entries=baseEntries;
            const auto duplicateManifest=projectFixtureEntry(entries,"manifest.json");
            entries.push_back(duplicateManifest);
            inspectRejected(writeVariant("bad-duplicate.aionp",entries),"duplicate entry","duplicate entry");
        }
        // No arbitrary extraction: a missing expected entry is reported.
        {
            auto entries=baseEntries;
            entries.erase(std::remove_if(entries.begin(),entries.end(),[](const ProjectFixtureEntry& entry){
                return entry.path=="state.bin";}),entries.end());
            inspectRejected(writeVariant("missing-state.aionp",entries),"missing state","missing state.bin");
        }
        // >16 headroom, signed zero and subnormal bits are preserved exactly.
        {
            auto entries=baseEntries;auto manifest=manifestOf(entries);
            const std::vector<float> wide{20.5f,-30.25f,0.0f,-0.0f,
                std::bit_cast<float>(0x00000001u),1.0e-38f};
            auto wideWav=aion::encodeWav(wide,{},48000,1,aion::WavEncoding::float32);
            projectFixtureEntry(entries,"audio/loop-00.wav").bytes=wideWav;
            setTrack(manifest,0,"length",static_cast<int>(wide.size()));
            setTrack(manifest,0,"sourceChannels",1);
            setAudioHash(manifest,0,wideWav);setManifest(entries,manifest);
            auto wideFile=writeVariant("wide-headroom.aionp",entries);
            auto wideReply=inspectArchive(wideFile);
            loadCheck(wideReply["ok"]&&wideReply["queued"],">16 headroom inspect admitted");
            auto wideState=waitInspect(wideReply,">16 headroom inspect validates");
            loadCheck(wideState["projectInspectState"].toString()=="validated",
                (juce::String(">16 headroom: ")+wideState["projectInspectStatus"].toString()).toRawUTF8());
            const auto wideSummary=wideState["projectInspectSummary"];
            loadCheck(static_cast<int>(wideSummary["tracks"][0]["length"])==static_cast<int>(wide.size()),
                ">16 headroom length preserved");
            loadCheck(wideSummary["tracks"][0]["pcmSha256"].toString()
                ==juce::String(projectTestPcmSha256(wide,{})),">16 PCM bits preserved exactly");
        }
        // Every failure above must leave the live session untouched.
        const auto liveAfterFailures=pump();
        loadCheck(static_cast<int>(liveAfterFailures["generation"])
            ==static_cast<int>(liveBefore["generation"]),"failed inspects leave generation untouched");
        for(unsigned track=0;track<aion::LoopBank::trackCount;++track)
            loadCheck(static_cast<int>(liveAfterFailures["tracks"][track]["waveformId"])
                ==static_cast<int>(liveBefore["tracks"][track]["waveformId"]),
                "failed inspects leave every clip identity untouched");
        loadCheck(liveAfterFailures["tracks"][0]["name"].toString()==monoName,
            "failed inspects leave names untouched");
        loadCheck(std::abs(static_cast<double>(liveAfterFailures["masterGain"])
            -static_cast<double>(liveBefore["masterGain"]))<1e-9,
            "failed inspects leave global settings untouched");
        loadCheck(static_cast<int>(liveAfterFailures["midi"]["eqTrack"])
            ==static_cast<int>(liveBefore["midi"]["eqTrack"]),
            "failed inspects leave MIDI mappings untouched");
        loadCheck(static_cast<int>(liveAfterFailures["afxCount"])==static_cast<int>(liveBefore["afxCount"]),
            "failed inspects leave AFX registry untouched");

        // Worker OOM fails clearly and a fresh inspect recovers.
        p->injectProjectInspectFailureForTest(AionProcessor::ProjectInspectInjectedFailure::outOfMemory);
        auto oomReply=inspectArchive(target);
        loadCheck(oomReply["ok"]&&oomReply["queued"],"inspect OOM admitted");
        auto oomState=waitInspect(oomReply,"inspect OOM terminal");
        loadCheck(oomState["projectInspectState"].toString()=="failed","inspect OOM fails clearly");
        loadCheck(oomState["projectInspectStatus"].toString().containsIgnoreCase("out of memory"),
            "inspect OOM identity");
        // Cancellation while the worker is held, then fresh recovery.
        p->holdProjectInspectForTest(true);
        auto heldReply=inspectArchive(target);
        loadCheck(heldReply["ok"]&&heldReply["queued"],"held inspect admitted");
        for(unsigned n=0;n<4000&&!p->projectInspectHeldForTest();++n){
            pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loadCheck(p->projectInspectHeldForTest(),"inspect worker hold reached");
        p->cancelProjectInspect();
        p->holdProjectInspectForTest(false);
        auto cancelledState=waitInspect(heldReply,"cancelled inspect terminal");
        loadCheck(cancelledState["projectInspectState"].toString()=="cancelled",
            "cancelled inspect is terminal");
        loadCheck(!cancelledState["projectInspectSummary"].isObject(),
            "cancelled inspect publishes no summary");
        // A reconfigure retires an in-flight read and the next inspect recovers.
        p->holdProjectInspectForTest(true);
        auto reconfigureReply=inspectArchive(target);
        loadCheck(reconfigureReply["ok"]&&reconfigureReply["queued"],"reconfigure inspect admitted");
        for(unsigned n=0;n<4000&&!p->projectInspectHeldForTest();++n){
            pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loadCheck(p->projectInspectHeldForTest(),"inspect hold reached before reconfigure");
        p->prepareToPlay(48000,block);
        p->holdProjectInspectForTest(false);
        auto reconfiguredState=waitInspect(reconfigureReply,"reconfigured inspect terminal");
        loadCheck(reconfiguredState["projectInspectState"].toString()=="cancelled",
            "reconfigure retires an in-flight inspect safely");
        auto freshReply=inspectArchive(target);
        loadCheck(freshReply["ok"]&&freshReply["queued"],"fresh inspect after cancel admitted");
        auto freshState=waitInspect(freshReply,"fresh inspect after cancel validates");
        loadCheck(freshState["projectInspectState"].toString()=="validated",
            "fresh inspect after cancel recovers");
    }

    // Native state parser round-trip: the exact state block still restores the
    // global/MIDI/AFX values through the ordinary host-state entry.
    {
        AionProcessor restored;
        restored.setPlayConfigDetails(2,2,48000,block);restored.prepareToPlay(48000,block);
        restored.setStateInformation(stateBytes.data(),static_cast<int>(stateBytes.size()));
        juce::AudioBuffer<float> restoredAudio(2,block);juce::MidiBuffer restoredMidi;
        auto restoredState=juce::var{};
        for(unsigned n=0;n<4000;++n){
            restoredState=restored.request({juce::JSON::parse(R"({"operation":"snapshot"})")});
            if(static_cast<int>(restoredState["afxCount"])==1)break;
            restoredAudio.clear();restored.processBlock(restoredAudio,restoredMidi);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loadCheck(std::abs(static_cast<double>(restoredState["masterGain"])-1.25)<1e-6,"state round-trip master");
        loadCheck(static_cast<int>(restoredState["midi"]["eqTrack"])==3,"state round-trip MIDI config");
        loadCheck(static_cast<int>(restoredState["afxCount"])==1,"state round-trip AFX registry");
    }

    // In-flight FX intent is not adopted yet: a save must refuse rather than
    // combine the new message cache with the old audio state.
    loadCheck(send(object({{"operation","equalizer"},{"track",1},{"action","set"},
        {"values",juce::JSON::parse(R"({"p2Gain":1.5})")}}))["ok"],"pending EQ accepted");
    auto pendingSave=saveTo(root.getChildFile("pending.aionp"),false,"Pending");
    loadCheck(!pendingSave["ok"]&&pendingSave["error"].toString().contains("awaiting"),
        "save refuses an unconsumed FX edit");
    waitFor([](const juce::var& value){
        return std::abs(static_cast<double>(value["tracks"][1]["equalizer"]["values"]["p2Gain"])-1.5)<1e-6;
    },"pending EQ commits");

    // Overwrite policy and injected failures preserve the previous target.
    juce::MemoryBlock original;loadCheck(target.loadFileAsData(original),"read original archive bytes");
    // Cancel before the first audio capture: discarding its receipt must not
    // strand the save transaction in its capturing state.
    const auto cancelledCapture=root.getChildFile("cancel-before-capture.aionp");
    auto cancelledReply=saveTo(cancelledCapture,false,"Cancel before capture");
    loadCheck(cancelledReply["ok"],"capture cancellation save admitted");
    p->cancelProjectSave();
    bool captureCancelTerminal=false;
    for(unsigned n=0;n<200;++n){
        const auto cancelledState=pump();
        if(!static_cast<bool>(cancelledState["projectSaveBusy"])){captureCancelTerminal=true;break;}
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    loadCheck(captureCancelTerminal,"cancel before audio capture reaches terminal status");
    loadCheck(!cancelledCapture.exists(),"cancel before capture creates no archive");

    // A ready-but-unconsumed terminal snapshot is this transaction's receipt.
    // Cancellation must consume it and release S0, not discard it and strand the
    // state machine.
    const auto readyTarget=root.getChildFile("ready-cancel.aionp");
    auto readyReply=saveTo(readyTarget,false,"Ready cancel");
    loadCheck(readyReply["ok"],"ready-receipt cancellation save admitted");
    for(unsigned n=0;n<4000&&!p->projectSnapshotReadyForTest();++n){
        audio.clear();p->processBlock(audio,midi);std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    loadCheck(p->projectSnapshotReadyForTest(),"ready snapshot result reached");
    p->cancelProjectSave();
    state=waitSave(readyReply,"ready-receipt cancellation terminal");
    loadCheck(state["projectSaveState"].toString()=="cancelled","ready receipt cancellation is terminal");
    loadCheck(!readyTarget.exists(),"ready receipt cancellation creates no archive");

    // Cancellation while validation is paused must bypass the test pause and
    // settle, leaving S0 idle for a fresh save.
    const auto pauseCancelTarget=root.getChildFile("pause-cancel.aionp");
    p->pauseProjectSaveValidationForTest(true);
    reply=saveTo(pauseCancelTarget,false,"Paused cancel");
    loadCheck(reply["ok"],"paused cancellation save admitted");
    for(unsigned n=0;n<4000&&!p->projectSaveValidationPausedForTest();++n){pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    loadCheck(p->projectSaveValidationPausedForTest(),"validation pause reached before cancel");
    p->cancelProjectSave();
    state=waitSave(reply,"paused cancellation terminal");
    loadCheck(state["projectSaveState"].toString()=="cancelled","paused validation cancel is terminal");
    loadCheck(!pauseCancelTarget.exists(),"paused validation cancel creates no archive");
    p->pauseProjectSaveValidationForTest(false);

    auto refused=saveTo(target,false,"Refused");
    loadCheck(!refused["ok"],"existing target without overwrite is refused");
    juce::MemoryBlock unchanged;target.loadFileAsData(unchanged);
    loadCheck(unchanged==original,"refused overwrite leaves bytes untouched");
    p->injectProjectSaveFailureForTest(AionProcessor::ProjectSaveInjectedFailure::write);
    reply=saveTo(target,true,"Injected write");
    state=waitSave(reply,"injected write terminal");
    loadCheck(state["projectSaveState"].toString()=="failed","injected write fails clearly");
    unchanged.reset();target.loadFileAsData(unchanged);
    loadCheck(unchanged==original,"injected write leaves previous target identical");
    p->injectProjectSaveFailureForTest(AionProcessor::ProjectSaveInjectedFailure::encode);
    reply=saveTo(target,true,"Injected encode");
    state=waitSave(reply,"injected encode terminal");
    loadCheck(state["projectSaveState"].toString()=="failed","injected encode fails clearly");
    unchanged.reset();target.loadFileAsData(unchanged);
    loadCheck(unchanged==original,"injected encode leaves previous target identical");
    p->injectProjectSaveFailureForTest(AionProcessor::ProjectSaveInjectedFailure::outOfMemory);
    reply=saveTo(target,true,"Injected OOM");
    state=waitSave(reply,"injected OOM terminal");
    loadCheck(state["projectSaveState"].toString()=="failed","injected OOM fails clearly");
    unchanged.reset();target.loadFileAsData(unchanged);
    loadCheck(unchanged==original,"injected OOM leaves previous target identical");
    p->injectProjectSaveFailureForTest(AionProcessor::ProjectSaveInjectedFailure::rename);
    reply=saveTo(target,true,"Injected rename");
    state=waitSave(reply,"injected rename terminal");
    loadCheck(state["projectSaveState"].toString()=="failed","injected rename fails clearly");
    unchanged.reset();target.loadFileAsData(unchanged);
    loadCheck(unchanged==original,"injected rename leaves previous target identical");
    reply=saveTo(target,true,"Retry success");
    state=waitSave(reply,"retry after injected failure succeeds");
    loadCheck(state["projectSaveState"].toString()=="saved","retry writes the archive");
    unchanged.reset();target.loadFileAsData(unchanged);
    loadCheck(unchanged!=original,"retry replaced the target");
    const auto failedDirectoryEntries=root.findChildFiles(juce::File::findFiles,false,"*");
    for(const auto& file:failedDirectoryEntries)
        loadCheck(!file.getFileName().startsWith("session.aionp")||file==target,
            "failed save removed its sibling temporary");

    // No-replace TOCTOU: hold after the archive is written to its temporary but
    // before the commit point, create the destination externally, then release.
    // The newly created destination must survive byte-for-byte and the temporary
    // must be removed; an explicitly authorized save can then recover.
    const juce::File commitRace=root.getChildFile("commit-race.aionp");
    loadCheck(!commitRace.exists(),"commit-race destination starts absent");
    p->holdProjectSaveCommitForTest(true);
    reply=saveTo(commitRace,false,"Commit race");
    loadCheck(reply["ok"],"commit-race save admitted");
    for(unsigned n=0;n<4000&&!p->projectSaveCommitHeldForTest();++n){pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    loadCheck(p->projectSaveCommitHeldForTest(),"post-write pre-commit hold reached");
    juce::MemoryBlock sentinel;sentinel.append("external destination",20);
    loadCheck(commitRace.replaceWithData(sentinel.getData(),sentinel.getSize()),
        "external destination created during save");
    p->holdProjectSaveCommitForTest(false);
    state=waitSave(reply,"commit-race refusal terminal");
    loadCheck(state["projectSaveState"].toString()=="failed","no-replace commit refuses an external destination");
    juce::MemoryBlock onDisk;loadCheck(commitRace.loadFileAsData(onDisk),"external destination readable");
    loadCheck(onDisk==sentinel,"no-replace refusal keeps external destination bytes identical");
    for(const auto& file:root.findChildFiles(juce::File::findFiles,false,"commit-race_temp*"))
        loadCheck(false,("no-replace refusal left temporary "+file.getFileName()).toRawUTF8());
    reply=saveTo(commitRace,true,"Commit race recovered");
    state=waitSave(reply,"authorized recovery after refusal terminal");
    loadCheck(state["projectSaveState"].toString()=="saved","authorized overwrite recovers after refusal");
    juce::ZipFile recoveredArchive(commitRace);
    loadCheck(recoveredArchive.getNumEntries()>=4,"recovered archive is complete");

    // Cancellation before the commit point aborts and removes the temporary.
    const juce::File cancelCommit=root.getChildFile("cancel-commit.aionp");
    p->holdProjectSaveCommitForTest(true);
    reply=saveTo(cancelCommit,false,"Cancel commit");
    loadCheck(reply["ok"],"pre-commit cancellation save admitted");
    for(unsigned n=0;n<4000&&!p->projectSaveCommitHeldForTest();++n){pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    loadCheck(p->projectSaveCommitHeldForTest(),"pre-commit cancellation hold reached");
    p->cancelProjectSave();
    p->holdProjectSaveCommitForTest(false);
    state=waitSave(reply,"pre-commit cancellation terminal");
    loadCheck(state["projectSaveState"].toString()=="cancelled","pre-commit cancellation settles as cancelled");
    loadCheck(!cancelCommit.exists(),"pre-commit cancellation creates no archive");
    for(const auto& file:root.findChildFiles(juce::File::findFiles,false,"cancel-commit_temp*"))
        loadCheck(false,("pre-commit cancellation left temporary "+file.getFileName()).toRawUTF8());

    // Cancellation after the commit point cannot undo successful publication.
    const juce::File publishedCommit=root.getChildFile("published-commit.aionp");
    p->holdProjectSavePublicationForTest(true);
    reply=saveTo(publishedCommit,false,"Published commit");
    loadCheck(reply["ok"],"post-commit cancellation save admitted");
    for(unsigned n=0;n<4000&&!p->projectSavePublicationHeldForTest();++n){pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    loadCheck(p->projectSavePublicationHeldForTest(),"post-publication hold reached");
    p->cancelProjectSave();
    p->holdProjectSavePublicationForTest(false);
    state=waitSave(reply,"post-commit cancellation terminal");
    loadCheck(state["projectSaveState"].toString()=="saved","late cancellation cannot undo committed archive");
    juce::ZipFile publishedArchive(publishedCommit);
    loadCheck(publishedArchive.getNumEntries()>=4,"post-commit cancellation leaves a complete archive");

    // Chooser cancel then selected chooser write.
    const juce::File chooserTarget=root.getChildFile("chosen.aionp");
    p->setProjectSaveDestinationForTest([](const juce::String&,bool,std::function<void(juce::File)> choose){
        choose(juce::File{});
    });
    auto chooser=send(object({{"operation","project"},{"action","save"},{"projectName","Chooser"}}));
    loadCheck(chooser["ok"],"chooser save admitted");
    state=waitFor([](const juce::var& value){
        return !static_cast<bool>(value["projectSaveBusy"])
            &&value["projectSaveState"].toString()=="cancelled";
    },"chooser cancel terminal");
    loadCheck(state["projectSaveState"].toString()=="cancelled","chooser cancel is cancelled");
    loadCheck(!chooserTarget.existsAsFile(),"chooser cancel creates no file");
    // Closing the editor before a selection retires the token; a late completion
    // from that dialog must not create a file or touch a newer save.
    const juce::File lateTarget=root.getChildFile("late.aionp");
    auto lateCallback=std::make_shared<std::function<void(juce::File)>>();
    p->setProjectSaveDestinationForTest([lateCallback](const juce::String&,bool,std::function<void(juce::File)> choose){
        *lateCallback=std::move(choose);
    });
    auto lateReply=send(object({{"operation","project"},{"action","save"},{"projectName","Late"}}));
    loadCheck(lateReply["ok"]&&*lateCallback,"late chooser opened");
    p->cancelProjectSaveChooser();
    state=waitFor([](const juce::var& value){
        return !static_cast<bool>(value["projectSaveBusy"])
            &&value["projectSaveState"].toString()=="cancelled";
    },"editor-close chooser cancel terminal");
    (*lateCallback)(lateTarget);
    state=pump();
    loadCheck(!lateTarget.existsAsFile(),"late chooser completion creates no file");
    p->setProjectSaveDestinationForTest([chooserTarget](const juce::String&,bool,std::function<void(juce::File)> choose){
        choose(chooserTarget);
    });
    chooser=send(object({{"operation","project"},{"action","save"},{"projectName","Chooser selected"}}));
    loadCheck(chooser["ok"],"selected chooser save admitted");
    state=waitFor([](const juce::var& value){
        return !static_cast<bool>(value["projectSaveBusy"])
            &&value["projectSaveState"].toString()=="saved";
    },"selected chooser write terminal");
    loadCheck(state["projectSaveState"].toString()=="saved","selected chooser writes");
    loadCheck(chooserTarget.existsAsFile(),"selected chooser file exists");

    // Coherence fence: a rename after audio capture is rejected, never a hybrid.
    p->setProjectSaveDestinationForTest({});
    const juce::File raced=root.getChildFile("raced.aionp");
    p->pauseProjectSaveValidationForTest(true);
    reply=saveTo(raced,false,"Race");
    loadCheck(reply["ok"],"race save admitted");
    for(unsigned n=0;n<4000&&!p->projectSaveValidationPausedForTest();++n){pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    loadCheck(p->projectSaveValidationPausedForTest(),"race validation paused");
    loadCheck(send(object({{"operation","renameLoop"},{"track",0},{"name","Changed after capture"}}))["ok"],"race rename accepted");
    p->pauseProjectSaveValidationForTest(false);
    state=waitFor([&](const juce::var& value){
        return static_cast<int>(value["projectSaveRequest"])==static_cast<int>(reply["requestId"])
            &&!static_cast<bool>(value["projectSaveBusy"]);
    },"race save terminal");
    loadCheck(state["projectSaveState"].toString()=="failed","rename after capture rejects the save");
    loadCheck(!raced.existsAsFile(),"rejected hybrid creates no archive");

    // STOP ALL/DEL/re-prepare while the worker owns the already-copied snapshot:
    // the archive still completes from the immutable snapshot.
    p->holdProjectSaveWorkerForTest(true);
    const juce::File held=root.getChildFile("held.aionp");
    reply=saveTo(held,false,"Held");
    loadCheck(reply["ok"],"held save admitted");
    for(unsigned n=0;n<4000&&!p->projectSaveWorkerHeldForTest();++n){pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    loadCheck(p->projectSaveWorkerHeldForTest(),"worker hold reached");
    loadCheck(send(object({{"operation","loop"},{"track",0},{"action","stopAll"}}))["ok"],"STOP ALL during save");
    loadCheck(send(object({{"operation","loop"},{"track",1},{"action","clear"}}))["ok"],"DEL during save");
    p->prepareToPlay(44100,block);
    p->holdProjectSaveWorkerForTest(false);
    state=waitSave(reply,"held save completes after re-prepare");
    loadCheck(state["projectSaveState"].toString()=="saved","snapshot survives STOP ALL/DEL/re-prepare");
    loadCheck(held.existsAsFile(),"held archive exists");
    {
        juce::ZipFile heldArchive(held);
        loadCheck(heldArchive.getNumEntries()>=4,"held archive remains complete");
        const auto heldManifest=readArchiveEntry(heldArchive,"manifest.json");
        loadCheck(heldManifest.size()>0,"held archive manifest readable");
    }

    // A reconfigure during capture retires that generation's S0 request. The
    // save reaches one terminal failure with its own request identity, leaves no
    // archive, releases the ready receipt for the next save, and recovers.
    const juce::File reconfigured=root.getChildFile("reconfigured.aionp");
    reply=saveTo(reconfigured,false,"Reconfigure");
    loadCheck(reply["ok"],"reconfigure-during-capture save admitted");
    p->prepareToPlay(44100,block);
    state=waitSave(reply,"reconfigure-during-capture terminal");
    loadCheck(state["projectSaveState"].toString()=="failed","reconfigure fails the capture transaction clearly");
    loadCheck(!reconfigured.exists(),"reconfigured capture creates no archive");
    reply=saveTo(reconfigured,false,"After reconfigure");
    state=waitSave(reply,"fresh save after reconfigure succeeds");
    loadCheck(state["projectSaveState"].toString()=="saved","fresh save after reconfigure recovered");
    juce::ZipFile configuredArchive(reconfigured);
    loadCheck(configuredArchive.getNumEntries()>=2,"fresh archive after reconfigure is complete");
    loadCheck(readArchiveEntry(configuredArchive,"manifest.json").size()>0,
        "fresh archive after reconfigure has a manifest");

    // D2b31 S2c: product open into an entirely empty idle session. The archive
    // above carries mono/stereo PCM, Unicode names, distinct controls, EQ/AFX,
    // MIDI and global APVTS state. Reopen it in fresh production processors.
    {
        struct OpenHarness {
            std::unique_ptr<AionProcessor> processor=std::make_unique<AionProcessor>();
            juce::AudioBuffer<float> audio;
            juce::MidiBuffer midi;
            OpenHarness(int blockSize,double rate){
                audio.setSize(2,blockSize);
                processor->setPlayConfigDetails(2,2,rate,blockSize);
                processor->prepareToPlay(rate,blockSize);
                pump();
            }
            juce::var snapshot(){return processor->request({juce::JSON::parse(R"({"operation":"snapshot"})")});}
            juce::var pump(){
                audio.clear();midi.clear();
                const auto before=operations;watching=true;
                processor->processBlock(audio,midi);watching=false;
                loadCheck(operations==before,"project open zero callback allocation/free");
                return snapshot();
            }
        };
        const auto openReply=[&](OpenHarness& harness,const juce::File& archive){
            auto request=juce::JSON::parse(R"({"operation":"project","action":"open"})");
            request.getDynamicObject()->setProperty("path",archive.getFullPathName());
            return harness.processor->request({request});
        };
        const auto command=[&](OpenHarness& harness,juce::var request){
            auto* value=request.getDynamicObject();
            loadCheck(value!=nullptr,"open harness command object");
            if(!value->hasProperty("generation"))
                value->setProperty("generation",harness.snapshot()["generation"]);
            value->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            return harness.processor->request({request});
        };
        const auto waitOpen=[&](OpenHarness& harness,const juce::var& reply,const char* why){
            const auto wanted=static_cast<int>(reply["requestId"]);
            for(unsigned n=0;n<12000;++n){
                const auto state=harness.pump();
                if(static_cast<int>(state["projectOpenRequest"])==wanted
                    &&!static_cast<bool>(state["projectOpenBusy"]))return state;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(false,why);return harness.snapshot();
        };
        const auto waitPcm=[&](OpenHarness& harness,unsigned track,aion::WavExport& out,const char* why){
            loadCheck(harness.processor->exportClipFloatForTest(track),why);
            for(unsigned n=0;n<8000;++n){
                if(harness.processor->takeClipFloatForTest(track,out))return;
                harness.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(false,why);
        };

        OpenHarness reopened(block,48000);
        auto reply=openReply(reopened,target);
        loadCheck(reply["ok"]&&reply["queued"],"product project open admitted");
        auto state=waitOpen(reopened,reply,"product project open terminal");
        loadCheck(state["projectOpenState"].toString()=="opened",
            (juce::String("product project open: ")+state["projectOpenStatus"].toString()).toRawUTF8());
        loadCheck(static_cast<int>(state["tracks"][0]["length"])==static_cast<int>(monoSamples.size()),
            "open restores mono length");
        loadCheck(static_cast<int>(state["tracks"][1]["length"])==static_cast<int>(stereoSamples.size()/2),
            "open restores stereo length");
        loadCheck(static_cast<int>(state["tracks"][0]["sourceChannels"])==1,"open restores mono channels");
        loadCheck(static_cast<int>(state["tracks"][1]["sourceChannels"])==2,"open restores stereo channels");
        loadCheck(state["tracks"][0]["name"].toString()==monoName,"open restores mono Unicode name");
        loadCheck(state["tracks"][1]["name"].toString()==stereoName,"open restores stereo Unicode name");
        loadCheck(std::abs(static_cast<double>(state["tracks"][0]["volume"])-0.25)<1e-6,"open restores volume");
        loadCheck(std::abs(static_cast<double>(state["tracks"][0]["pan"])-7.0)<1e-6,"open restores pan");
        loadCheck(std::abs(static_cast<double>(state["tracks"][0]["feedback"])-0.4)<1e-6,"open restores feedback");
        loadCheck(static_cast<bool>(state["tracks"][0]["muted"]),"open restores mute");
        loadCheck(static_cast<bool>(state["tracks"][0]["reverse"]),"open restores reverse");
        loadCheck(std::abs(static_cast<double>(state["tracks"][0]["startDelay"])-0.25)<1e-6,
            "open restores saved Start metadata");
        loadCheck(std::abs(static_cast<double>(state["tracks"][1]["volume"])-1.5)<1e-6,"open restores stereo volume");
        loadCheck(state["tracks"][0]["state"].toString()=="stopped","open leaves clips stopped");
        loadCheck(std::abs(static_cast<double>(state["masterGain"])-1.25)<1e-6,"open restores master gain");
        loadCheck(static_cast<int>(state["midi"]["eqTrack"])==3,"open restores MIDI mapping");
        loadCheck(static_cast<bool>(state["midi"]["enabled"]),"open restores saved MIDI enable");
        loadCheck(static_cast<int>(state["midi"]["bindings"][0])==0,"open restores saved cleared binding");
        loadCheck(static_cast<int>(state["midi"]["held"])==0,"open leaves no stale held MIDI work");
        loadCheck(static_cast<int>(state["afxCount"])==1,"open restores AFX registry");
        loadCheck(state["afx"][0]["name"].toString()==juce::String(customAfxName),
            "open preserves the bounded custom AFX display string");
        for(unsigned n=0;n<8000;++n){
            if(std::abs(static_cast<double>(state["tracks"][0]["equalizer"]["values"]["p1Gain"])-3.0)<1e-6)break;
            state=reopened.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loadCheck(std::abs(static_cast<double>(state["tracks"][0]["equalizer"]["values"]["p1Gain"])-3.0)<1e-6,
            "open restores prepared EQ state");
        for(unsigned n=0;n<8000;++n){
            if(static_cast<bool>(state["tracks"][1]["equalizer"]["enabled"])
                &&std::abs(static_cast<double>(state["tracks"][1]["equalizer"]["values"]["p1Gain"])-6.0)<1e-6)break;
            state=reopened.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loadCheck(static_cast<bool>(state["tracks"][1]["equalizer"]["enabled"])
            &&std::abs(static_cast<double>(state["tracks"][1]["equalizer"]["values"]["p1Gain"])-6.0)<1e-6,
            "open restores enabled rendered EQ state");
        {
            juce::ZipFile targetArchive(target);
            const auto expectedOpenState=readArchiveEntry(targetArchive,"state.bin");
            juce::MemoryBlock afterOpenState;
            reopened.processor->getStateInformation(afterOpenState);
            loadCheck(afterOpenState.getSize()==expectedOpenState.size()
                &&std::memcmp(afterOpenState.getData(),expectedOpenState.data(),expectedOpenState.size())==0,
                "open restores the exact stored native state block");
        }
        aion::WavExport monoOut,stereoOut;
        waitPcm(reopened,0,monoOut,"open mono PCM available");
        loadCheck(monoOut.floatLeft.size()==monoSamples.size(),"open mono PCM length");
        for(std::size_t i=0;i<monoSamples.size();++i){
            const auto expected=static_cast<float>(monoSamples[i]/32768.0f);
            loadCheck(std::bit_cast<std::uint32_t>(monoOut.floatLeft[i])
                ==std::bit_cast<std::uint32_t>(expected),"open mono PCM bits exact");
        }
        waitPcm(reopened,1,stereoOut,"open stereo PCM available");
        loadCheck(stereoOut.floatLeft.size()==stereoSamples.size()/2,"open stereo PCM length");
        for(std::size_t i=0;i<stereoSamples.size();i+=2){
            loadCheck(std::bit_cast<std::uint32_t>(stereoOut.floatLeft[i/2])
                ==std::bit_cast<std::uint32_t>(static_cast<float>(stereoSamples[i]/32768.0f)),
                "open stereo left bits exact");
            loadCheck(std::bit_cast<std::uint32_t>(stereoOut.floatRight[i/2])
                ==std::bit_cast<std::uint32_t>(static_cast<float>(stereoSamples[i+1]/32768.0f)),
                "open stereo right bits exact");
        }
        // The restored clip and controls render through the normal graph after
        // open; this is not a sample-for-sample reference/DSP parity claim.
        loadCheck(reopened.processor->request({juce::JSON::parse(
            R"({"operation":"setParameter","id":"syncMode","value":0})")})["ok"],
            "open rendered check disables sync");
        reopened.pump();
        auto play=juce::JSON::parse(R"({"operation":"loop","track":1,"action":"play","value":0})");
        play.getDynamicObject()->setProperty("generation",state["generation"]);
        play.getDynamicObject()->setProperty("expiresAt",
            static_cast<double>(juce::Time::currentTimeMillis()+4000));
        loadCheck(reopened.processor->request({play})["ok"],"open restored loop play admitted");
        bool rendered=false;
        for(unsigned n=0;n<400;++n){
            const auto snapshotState=reopened.pump();
            float peak=0;
            for(int c=0;c<reopened.audio.getNumChannels();++c)
                peak=std::max(peak,reopened.audio.getMagnitude(c,0,reopened.audio.getNumSamples()));
            if(peak>1.0e-5f){rendered=true;break;}
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loadCheck(rendered,"open restored loop renders nonzero audio");
        // A second open into the now-nonempty session must refuse before mutation.
        const auto beforeSecond=reopened.pump();
        const auto second=openReply(reopened,target);
        loadCheck(!second["ok"]&&second["error"].toString().containsIgnoreCase("empty"),
            "open refuses a nonempty session before mutation");
        const auto afterSecond=reopened.pump();
        loadCheck(static_cast<int>(afterSecond["tracks"][0]["waveformId"])
            ==static_cast<int>(beforeSecond["tracks"][0]["waveformId"]),
            "nonempty refusal preserves clip identity");

        // D2b31-1: every preparation stage is detached. While the staged state
        // or the prepared effects bank is held before the one install boundary,
        // live APVTS/MIDI/FX/names/PCM must be exactly the admitted session.
        {
            OpenHarness held(block,48000);
            loadCheck(command(held,juce::JSON::parse(
                R"({"operation":"setParameter","id":"masterGain","value":0.75})"))["ok"],
                "held-session master set");
            loadCheck(command(held,juce::JSON::parse(
                R"({"operation":"equalizer","track":1,"action":"set","values":{"p2Gain":1.5}})") )["ok"],
                "held-session EQ command");
            loadCheck(command(held,juce::JSON::parse(
                R"({"operation":"renameLoop","track":5,"name":"held-session-name"})"))["ok"],
                "held-session rename");
            auto baseline=held.snapshot();
            for(unsigned n=0;n<8000;++n){
                baseline=held.pump();
                if(std::abs(static_cast<double>(
                    baseline["tracks"][1]["equalizer"]["values"]["p2Gain"])-1.5)<1e-6)break;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(std::abs(static_cast<double>(
                baseline["tracks"][1]["equalizer"]["values"]["p2Gain"])-1.5)<1e-6,
                "held-session EQ settles");
            held.processor->holdProjectOpenStageForTest(1);
            reply=openReply(held,target);
            loadCheck(reply["ok"]&&reply["queued"],"stage-one hold open admitted");
            for(unsigned n=0;n<8000&&!held.processor->projectOpenStageHeldForTest();++n){held.pump();}
            loadCheck(held.processor->projectOpenStageHeldForTest(),"stage-one hold reached");
            auto live=held.pump();
            loadCheck(std::abs(static_cast<double>(live["masterGain"])-0.75)<1e-6,
                "stage-one hold keeps APVTS global state");
            loadCheck(static_cast<int>(live["midi"]["eqTrack"])
                ==static_cast<int>(baseline["midi"]["eqTrack"]),
                "stage-one hold keeps MIDI mapping");
            loadCheck(live["tracks"][5]["name"].toString()=="held-session-name",
                "stage-one hold keeps names");
            loadCheck(static_cast<int>(live["afxCount"])==0,"stage-one hold imports no AFX state");
            loadCheck(static_cast<int>(live["tracks"][0]["length"])==0,
                "stage-one hold adopts no PCM");
            held.processor->cancelProjectOpen();held.processor->holdProjectOpenStageForTest(0);
            state=waitOpen(held,reply,"stage-one cancel terminal");
            loadCheck(state["projectOpenState"].toString()=="cancelled","stage-one hold cancels cleanly");
            loadCheck(state["tracks"][5]["name"].toString()=="held-session-name",
                "cancelled stage-one hold preserves names");
            loadCheck(std::abs(static_cast<double>(state["masterGain"])-0.75)<1e-6,
                "cancelled stage-one hold preserves global state");

            OpenHarness prepared(block,48000);
            loadCheck(command(prepared,juce::JSON::parse(
                R"({"operation":"setParameter","id":"masterGain","value":0.8})"))["ok"],
                "prepared-session master set");
            loadCheck(command(prepared,juce::JSON::parse(
                R"({"operation":"equalizer","track":1,"action":"set","values":{"p2Gain":1.5}})") )["ok"],
                "prepared-session EQ command");
            loadCheck(command(prepared,juce::JSON::parse(
                R"({"operation":"renameLoop","track":2,"name":"prepared-name"})"))["ok"],
                "prepared-session rename");
            auto preparedBaseline=prepared.snapshot();
            for(unsigned n=0;n<8000;++n){
                preparedBaseline=prepared.pump();
                if(std::abs(static_cast<double>(
                    preparedBaseline["tracks"][1]["equalizer"]["values"]["p2Gain"])-1.5)<1e-6)break;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(std::abs(static_cast<double>(
                preparedBaseline["tracks"][1]["equalizer"]["values"]["p2Gain"])-1.5)<1e-6,
                "prepared-session EQ settles");
            prepared.processor->injectProjectOpenFailureForTest(
                AionProcessor::ProjectOpenInjectedFailure::prepare);
            prepared.processor->holdProjectOpenStageForTest(2);
            reply=openReply(prepared,target);
            loadCheck(reply["ok"]&&reply["queued"],"stage-two hold open admitted");
            for(unsigned n=0;n<12000&&!prepared.processor->projectOpenStageHeldForTest();++n){
                prepared.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(prepared.processor->projectOpenStageHeldForTest(),"stage-two hold reached");
            live=prepared.pump();
            loadCheck(std::abs(static_cast<double>(live["masterGain"])-0.8)<1e-6,
                "prepared effects hold keeps APVTS global state");
            loadCheck(static_cast<int>(live["midi"]["eqTrack"])
                ==static_cast<int>(preparedBaseline["midi"]["eqTrack"]),
                "prepared effects hold keeps MIDI mapping");
            loadCheck(std::abs(static_cast<double>(
                live["tracks"][1]["equalizer"]["values"]["p2Gain"])-1.5)<1e-6,
                "prepared effects hold keeps live FX");
            loadCheck(static_cast<int>(live["afxCount"])==0,
                "prepared effects hold imports no AFX state");
            loadCheck(live["tracks"][2]["name"].toString()=="prepared-name",
                "prepared effects hold keeps names");
            loadCheck(static_cast<int>(live["tracks"][0]["length"])==0,
                "prepared effects hold adopts no PCM");
            prepared.processor->holdProjectOpenStageForTest(0);
            state=waitOpen(prepared,reply,"stage-two prepare-failure terminal");
            loadCheck(state["projectOpenState"].toString()=="failed","stage-two prepare failure is reported");
            loadCheck(std::abs(static_cast<double>(
                state["tracks"][1]["equalizer"]["values"]["p2Gain"])-1.5)<1e-6,
                "stage-two failure preserves live FX");
            loadCheck(static_cast<int>(state["midi"]["eqTrack"])
                ==static_cast<int>(preparedBaseline["midi"]["eqTrack"]),
                "stage-two failure preserves MIDI mapping");
            loadCheck(static_cast<int>(state["afxCount"])==0,
                "stage-two failure imports no AFX state");
            loadCheck(state["tracks"][2]["name"].toString()=="prepared-name",
                "stage-two failure preserves names");
            loadCheck(std::abs(static_cast<double>(state["masterGain"])-0.8)<1e-6,
                "stage-two failure preserves global state");
            loadCheck(static_cast<int>(state["tracks"][0]["length"])==0,
                "stage-two failure adopts no PCM");
        }

        // D2b31-2: after the successful audio commit, message adoption must be
        // allocation-free. Pause exactly between the accepted audio transaction
        // and adoption, then arm the deterministic allocator fault.
        {
            OpenHarness allocGuard(block,48000);
            allocGuard.processor->holdProjectOpenStageForTest(3);
            reply=openReply(allocGuard,target);
            loadCheck(reply["ok"]&&reply["queued"],"adoption-gate open admitted");
            for(unsigned n=0;n<12000&&!allocGuard.processor->projectOpenStageHeldForTest();++n){
                allocGuard.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(allocGuard.processor->projectOpenStageHeldForTest(),
                "post-commit adoption hold reached");
            loadCheck(allocGuard.snapshot()["projectOpenState"].toString()=="adopting",
                "adoption hold pauses after the audio commit");
            watching=true;operations=0;failAllocations=true;
            bool adopted=false;
            try{adopted=allocGuard.processor->adoptProjectOpenMessageStateForTest();}
            catch(const std::bad_alloc&){adopted=false;}
            failAllocations=false;watching=false;
            loadCheck(adopted,"post-commit message adoption is allocation-free");
            loadCheck(operations==0,"post-commit adoption performs no heap new/delete");
            allocGuard.processor->holdProjectOpenStageForTest(0);
            state=waitOpen(allocGuard,reply,"adoption-gate open terminal");
            loadCheck(state["projectOpenState"].toString()=="opened","adoption-gate open completes");
            loadCheck(static_cast<bool>(state["midi"]["enabled"])
                &&static_cast<int>(state["midi"]["eqTrack"])==3,
                "adoption-gate restores the saved MIDI intent");
            loadCheck(static_cast<int>(state["midi"]["held"])==0,
                "adoption-gate leaves no stale held MIDI work");
            loadCheck(static_cast<int>(state["afxCount"])==1,
                "adoption-gate restores AFX without a post-commit allocation");
            loadCheck(state["afx"][0]["name"].toString()==juce::String(customAfxName),
                "adoption-gate preserves the custom AFX string");
        }

        // D2b31-2: saved MIDI state must be committed by the audio boundary even
        // when the ordinary configuration queue is saturated while audio is
        // paused, and it must retire pre-existing held learn/SUS/mode/MUTE work.
        {
            OpenHarness heldMidi(block,48000);
            const auto midiCommand=[&](const juce::var& request){return command(heldMidi,request);};
            loadCheck(midiCommand(juce::JSON::parse(
                R"({"operation":"midiConfig","action":"enable","enabled":true})"))["ok"],
                "held-MIDI fixture enabled");
            loadCheck(midiCommand(juce::JSON::parse(
                R"({"operation":"midiConfig","action":"learn","target":90})"))["ok"],
                "held-MIDI MUTE learn armed");
            const auto sendMidi=[&](const juce::MidiMessage& message){
                heldMidi.midi.addEvent(message,0);
                heldMidi.audio.clear();
                const auto before=operations;watching=true;
                heldMidi.processor->processBlock(heldMidi.audio,heldMidi.midi);
                watching=false;
                loadCheck(operations==before,"held-MIDI callback performs no heap new/delete");
                heldMidi.midi.clear();
                return heldMidi.snapshot();
            };
            auto heldState=sendMidi(juce::MidiMessage::noteOn(1,60,juce::uint8{100}));
            for(unsigned n=0;n<8000&&static_cast<int>(heldState["midi"]["bindings"][90])==0;++n){
                heldMidi.pump();heldState=heldMidi.snapshot();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(static_cast<int>(heldState["midi"]["bindings"][90])
                ==static_cast<int>(aion::midiBinding(1,60)),"held-MIDI MUTE binding learned");
            heldState=sendMidi(juce::MidiMessage::noteOn(1,60,juce::uint8{100}));
            heldState=sendMidi(juce::MidiMessage::noteOn(1,48,juce::uint8{100}));
            heldState=sendMidi(juce::MidiMessage::noteOn(1,46,juce::uint8{100}));
            loadCheck(static_cast<bool>(heldState["tracks"][17]["muted"]),
                "held-MIDI MUTE changes the empty track before open");
            loadCheck(static_cast<int>(heldState["midi"]["held"])>0,
                "held-MIDI press is owned before open");
            loadCheck(static_cast<bool>(heldState["midi"]["sustain"]),
                "held-MIDI SUS is latched before open");
            loadCheck(static_cast<int>(heldState["midi"]["mode"])==1,
                "held-MIDI performance mode is latched before open");

            heldMidi.processor->holdProjectOpenStageForTest(2);
            reply=openReply(heldMidi,target);
            loadCheck(reply["ok"]&&reply["queued"],"held-MIDI open admitted");
            for(unsigned n=0;n<12000&&!heldMidi.processor->projectOpenStageHeldForTest();++n){
                heldMidi.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(heldMidi.processor->projectOpenStageHeldForTest(),
                "held-MIDI prepared-effects hold reached");
            // Pause audio, arm learn and fill all usable MIDI config entries.
            loadCheck(midiCommand(juce::JSON::parse(
                R"({"operation":"midiConfig","action":"learn","target":18})"))["ok"],
                "held-MIDI learn armed while paused");
            for(int i=0;i<30;++i){
                auto mode=juce::JSON::parse(R"({"operation":"midiConfig","action":"mode"})");
                mode.getDynamicObject()->setProperty("mode",i%3);
                (void)midiCommand(mode);
            }
            heldMidi.processor->holdProjectOpenStageForTest(0);
            state=waitOpen(heldMidi,reply,"held-MIDI saturated-queue open terminal");
            loadCheck(state["projectOpenState"].toString()=="opened",
                (juce::String("held-MIDI saturated-queue open: ")+state["projectOpenStatus"].toString()).toRawUTF8());
            loadCheck(static_cast<bool>(state["midi"]["enabled"])
                &&static_cast<int>(state["midi"]["eqTrack"])==3
                &&static_cast<int>(state["midi"]["bindings"][0])==0,
                "saturated-queue open adopts the saved MIDI configuration");
            loadCheck(static_cast<int>(state["midi"]["bindings"][90])==0,
                "saturated-queue open retires the pre-open learned MUTE mapping");
            loadCheck(static_cast<int>(state["midi"]["learnTarget"])==-1,
                "saturated-queue open retires the pre-open learn owner");
            loadCheck(static_cast<int>(state["midi"]["held"])==0,
                "saturated-queue open retires held MIDI presses");
            loadCheck(!static_cast<bool>(state["midi"]["sustain"])
                &&static_cast<int>(state["midi"]["mode"])==0,
                "saturated-queue open retires SUS/mode performance state");
            loadCheck(!static_cast<bool>(state["tracks"][17]["muted"]),
                "saturated-queue open installs the saved track mute state");
        }

        // D2b31-1 rendered acceptance: the detected project FX/AFX path must
        // render exactly like the existing direct host-state restore of the same
        // stored state and PCM. Both processors start fresh, play the same loop
        // after a stopped reset, and are compared at this block size.
        {
            const auto renderOpened=[&](OpenHarness& harness)->std::vector<float>{
                loadCheck(command(harness,juce::JSON::parse(
                    R"({"operation":"setParameter","id":"syncMode","value":0})"))["ok"],
                    "rendered comparison disables sync");
                loadCheck(command(harness,juce::JSON::parse(
                    R"({"operation":"loop","track":0,"action":"stopAll"})"))["ok"],
                    "rendered comparison stops");
                for(unsigned n=0;n<20;++n)harness.pump();
                auto play=juce::JSON::parse(R"({"operation":"loop","track":1,"action":"play","value":0})");
                loadCheck(command(harness,play)["ok"],"rendered comparison play admitted");
                std::vector<float> output;
                output.reserve(static_cast<std::size_t>(200*block));
                for(unsigned n=0;n<200;++n){
                    harness.pump();
                    for(int i=0;i<harness.audio.getNumSamples();++i)
                        output.push_back(harness.audio.getSample(0,i));
                }
                return output;
            };
            OpenHarness atomic(block,48000);
            reply=openReply(atomic,target);
            state=waitOpen(atomic,reply,"rendered atomic open terminal");
            loadCheck(state["projectOpenState"].toString()=="opened","rendered atomic open");
            const auto atomicPcm=renderOpened(atomic);
            OpenHarness direct(block,48000);
            reply=openReply(direct,target);
            state=waitOpen(direct,reply,"rendered direct open terminal");
            loadCheck(state["projectOpenState"].toString()=="opened","rendered direct open");
            juce::ZipFile directArchive(target);
            const auto directState=readArchiveEntry(directArchive,"state.bin");
            direct.processor->setStateInformation(directState.data(),static_cast<int>(directState.size()));
            for(unsigned n=0;n<400;++n){direct.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));}
            const auto directPcm=renderOpened(direct);
            loadCheck(atomicPcm.size()==directPcm.size(),"rendered comparison length");
            float maxDifference=0,peak=0;
            for(std::size_t i=0;i<atomicPcm.size();++i){
                maxDifference=std::max(maxDifference,std::abs(atomicPcm[i]-directPcm[i]));
                peak=std::max(peak,std::abs(atomicPcm[i]));
            }
            loadCheck(peak>1.0e-5f,"rendered comparison is musical/nonzero");
            loadCheck(maxDifference<=1.0e-6f,"restored FX/AFX render matches direct host restore");
        }

        // Cancellation during the bounded read then fresh recovery.
        OpenHarness cancelled(block,48000);
        cancelled.processor->holdProjectOpenForTest(true);
        reply=openReply(cancelled,target);
        loadCheck(reply["ok"]&&reply["queued"],"cancelled project open admitted");
        for(unsigned n=0;n<8000&&!cancelled.processor->projectOpenHeldForTest();++n){
            cancelled.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loadCheck(cancelled.processor->projectOpenHeldForTest(),"project open reader hold reached");
        cancelled.processor->cancelProjectOpen();
        cancelled.processor->holdProjectOpenForTest(false);
        state=waitOpen(cancelled,reply,"cancelled project open terminal");
        loadCheck(state["projectOpenState"].toString()=="cancelled","cancelled project open is terminal");
        loadCheck(static_cast<int>(state["tracks"][0]["length"])==0,"cancelled open adopts no PCM");
        reply=openReply(cancelled,target);
        state=waitOpen(cancelled,reply,"fresh project open after cancellation");
        loadCheck(state["projectOpenState"].toString()=="opened","fresh project open after cancellation recovers");

        // A prepare-stage failure restores the previous empty-session settings.
        OpenHarness failed(block,48000);
        failed.processor->request({juce::JSON::parse(R"({"operation":"setParameter","id":"masterGain","value":0.75})")});
        failed.processor->injectProjectOpenFailureForTest(AionProcessor::ProjectOpenInjectedFailure::prepare);
        reply=openReply(failed,target);
        state=waitOpen(failed,reply,"prepare-failure project open terminal");
        loadCheck(state["projectOpenState"].toString()=="failed","prepare failure is reported");
        loadCheck(std::abs(static_cast<double>(state["masterGain"])-0.75)<1e-6,
            "prepare failure restores previous settings");
        loadCheck(static_cast<int>(state["tracks"][0]["length"])==0,"prepare failure adopts no PCM");

        // A mismatched engine rate refuses before any state/PCM mutation.
        OpenHarness rate(block,44100);
        rate.processor->request({juce::JSON::parse(R"({"operation":"setParameter","id":"masterGain","value":0.5})")});
        reply=openReply(rate,target);
        state=waitOpen(rate,reply,"rate-mismatch project open terminal");
        loadCheck(state["projectOpenState"].toString()=="failed","rate mismatch fails clearly");
        loadCheck(state["projectOpenStatus"].toString().containsIgnoreCase("sample rate"),
            "rate mismatch names the sample rate");
        loadCheck(std::abs(static_cast<double>(state["masterGain"])-0.5)<1e-6,
            "rate mismatch preserves previous settings");
        loadCheck(static_cast<int>(state["tracks"][0]["length"])==0,"rate mismatch adopts no PCM");

        // The original GUI LOAD PROJ path uses the same native chooser completion.
        OpenHarness chooser(block,48000);
        chooser.processor->setProjectOpenDestinationForTest([target](const juce::String&,std::function<void(juce::File)> choose){
            choose(target);
        });
        auto chooserRequest=juce::JSON::parse(R"({"operation":"project","action":"open"})");
        reply=chooser.processor->request({chooserRequest});
        loadCheck(reply["ok"]&&reply["queued"],"chooser project open admitted");
        state=waitOpen(chooser,reply,"chooser project open terminal");
        loadCheck(state["projectOpenState"].toString()=="opened","chooser project open restores");
        loadCheck(state["tracks"][0]["name"].toString()==monoName,"chooser open restores names");

        // Finite >16 headroom, signed zero and subnormal bits survive the open
        // transaction exactly; no normalization or clipping is applied.
        OpenHarness wideOpen(block,48000);
        reply=openReply(wideOpen,root.getChildFile("wide-headroom.aionp"));
        loadCheck(reply["ok"]&&reply["queued"],"wide-headroom project open admitted");
        state=waitOpen(wideOpen,reply,"wide-headroom project open terminal");
        loadCheck(state["projectOpenState"].toString()=="opened","wide-headroom project opens");
        aion::WavExport wideOut;
        waitPcm(wideOpen,0,wideOut,"wide-headroom PCM available");
        const std::vector<float> wideExpected{20.5f,-30.25f,0.0f,-0.0f,
            std::bit_cast<float>(0x00000001u),1.0e-38f};
        loadCheck(wideOut.floatLeft.size()==wideExpected.size(),"wide-headroom length");
        for(std::size_t i=0;i<wideExpected.size();++i)
            loadCheck(std::bit_cast<std::uint32_t>(wideOut.floatLeft[i])
                ==std::bit_cast<std::uint32_t>(wideExpected[i]),"wide-headroom bits exact");

        // A rename or ordinary settings edit during the bounded read is a stale
        // admission: it must not be overwritten by the archive.
        OpenHarness raced(block,48000);
        raced.processor->holdProjectOpenForTest(true);
        reply=openReply(raced,target);
        loadCheck(reply["ok"]&&reply["queued"],"metadata-race project open admitted");
        for(unsigned n=0;n<8000&&!raced.processor->projectOpenHeldForTest();++n){
            raced.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loadCheck(raced.processor->projectOpenHeldForTest(),"metadata-race reader hold reached");
        auto rename=juce::JSON::parse(R"({"operation":"renameLoop","track":5,"name":"newer"})");
        rename.getDynamicObject()->setProperty("generation",raced.snapshot()["generation"]);
        rename.getDynamicObject()->setProperty("expiresAt",
            static_cast<double>(juce::Time::currentTimeMillis()+4000));
        loadCheck(raced.processor->request({rename})["ok"],"metadata-race rename accepted");
        if(reply["ok"]){
            const auto saveRequest=juce::JSON::parse(R"({"operation":"project","action":"save"})");
            saveRequest.getDynamicObject()->setProperty("path",root.getChildFile("race-save.aionp").getFullPathName());
            saveRequest.getDynamicObject()->setProperty("generation",raced.snapshot()["generation"]);
            saveRequest.getDynamicObject()->setProperty("expiresAt",
                static_cast<double>(juce::Time::currentTimeMillis()+4000));
            const auto saveReply=raced.processor->request({saveRequest});
            loadCheck(!saveReply["ok"]&&saveReply["error"].toString().containsIgnoreCase("open"),
                "save refuses while project open is active");
        }
        raced.processor->holdProjectOpenForTest(false);
        state=waitOpen(raced,reply,"metadata-race project open terminal");
        loadCheck(state["projectOpenState"].toString()=="failed","metadata race fails clearly");
        loadCheck(state["projectOpenStatus"].toString().containsIgnoreCase("changed"),
            "metadata race names the changed fence");
        loadCheck(static_cast<int>(state["tracks"][0]["length"])==0,"metadata race adopts no PCM");
        loadCheck(state["tracks"][5]["name"].toString()=="newer","metadata race preserves newer name");

        // Editor close/reload retires an unchosen picker; its late completion
        // cannot open a newer session.
        OpenHarness staleChooser(block,48000);
        auto lateChoose=std::make_shared<std::function<void(juce::File)>>();
        staleChooser.processor->setProjectOpenDestinationForTest(
            [lateChoose](const juce::String&,std::function<void(juce::File)> choose){*lateChoose=std::move(choose);});
        auto staleRequest=juce::JSON::parse(R"({"operation":"project","action":"open"})");
        reply=staleChooser.processor->request({staleRequest});
        loadCheck(reply["ok"]&&reply["queued"]&&*lateChoose,"stale chooser opened");
        staleChooser.processor->cancelProjectOpenChooser();
        state=waitOpen(staleChooser,reply,"stale chooser cancel terminal");
        loadCheck(state["projectOpenState"].toString()=="cancelled","stale chooser cancel is terminal");
        (*lateChoose)(target);
        state=staleChooser.pump();
        loadCheck(state["projectOpenState"].toString()=="cancelled","late chooser completion is ignored");
        loadCheck(static_cast<int>(state["tracks"][0]["length"])==0,"late chooser completion adopts no PCM");

        // Commit-stage failure also restores the previous empty-session settings.
        OpenHarness commitFailed(block,48000);
        commitFailed.processor->request({juce::JSON::parse(R"({"operation":"setParameter","id":"masterGain","value":0.6})")});
        commitFailed.processor->injectProjectOpenFailureForTest(AionProcessor::ProjectOpenInjectedFailure::commit);
        reply=openReply(commitFailed,target);
        state=waitOpen(commitFailed,reply,"commit-failure project open terminal");
        loadCheck(state["projectOpenState"].toString()=="failed","commit failure is reported");
        loadCheck(std::abs(static_cast<double>(state["masterGain"])-0.6)<1e-6,
            "commit failure restores previous settings");
        loadCheck(static_cast<int>(state["tracks"][0]["length"])==0,"commit failure adopts no PCM");

        // Core worker allocation failure is an installed-state rollback too,
        // followed by an ordinary fresh recovery.
        OpenHarness workerFailed(block,48000);
        workerFailed.processor->request({juce::JSON::parse(R"({"operation":"setParameter","id":"masterGain","value":0.55})")});
        workerFailed.processor->failNextProjectOpenAllocationForTest(1);
        reply=openReply(workerFailed,target);
        state=waitOpen(workerFailed,reply,"worker-failure project open terminal");
        loadCheck(state["projectOpenState"].toString()=="failed","worker failure is reported");
        loadCheck(std::abs(static_cast<double>(state["masterGain"])-0.55)<1e-6,
            "worker failure restores previous settings");
        loadCheck(static_cast<int>(state["tracks"][0]["length"])==0,"worker failure adopts no PCM");
        reply=openReply(workerFailed,target);
        loadCheck(reply["ok"]&&reply["queued"],
            (juce::String("worker-failure recovery open admitted: ")+reply["error"].toString()).toRawUTF8());
        state=waitOpen(workerFailed,reply,"worker-failure recovery project open");
        loadCheck(state["projectOpenState"].toString()=="opened",
            (juce::String("fresh open after worker failure recovers: ")
                +state["projectOpenState"].toString()+" "+state["projectOpenStatus"].toString()).toRawUTF8());
    }

    std::cout<<"PASS project save/inspect/open "<<block<<": coherent 20-track manifest/state/float32 WAVs, Unicode names, controls/FX/AFX/MIDI/global, exact bytes, overwrite/failure/cancel/chooser/race, STOP ALL/DEL/re-prepare, read-only inspect with malformed hash/size/entry/schema/state/WAV/nonfinite and >16-bit-exact PCM, OOM/cancel/reconfigure recovery, live state unchanged, empty-session same-rate open with exact PCM/names/controls/FX/AFX/MIDI/global, nonempty/rate/prepare/cancel/chooser refusal and fresh recovery, zero callback allocation\n";
    root.deleteRecursively();
    return 0;
}
