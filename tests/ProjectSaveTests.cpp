// SPDX-License-Identifier: AGPL-3.0-only
// D2b28 persistence S1: native save-only .aionp archive. This unit is embedded
// in an existing production-processor test target because the CMake source list
// is owner-protected. It exercises the shared GUI/CLI save admission, the S0
// coherent snapshot, the bounded archive writer and failure/overwrite policy.
#include "ProcessorTestSupport.h"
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
#include <functional>
#endif
#ifndef AION_CLI_PYTHON
#define AION_CLI_PYTHON "python"
#endif
#include "ReaperExportTests.cpp"
namespace {
#if defined(_MSC_VER)
#define AION_TEST_SECTION_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define AION_TEST_SECTION_NOINLINE __attribute__((noinline))
#else
#define AION_TEST_SECTION_NOINLINE
#endif
// The processor test target keeps a fixed 1 MiB stack reserve. A long sequential
// driver accumulates every temporary of its body in one frame, so self-contained
// sections run through this non-inlined helper and get their own bounded frame.
template <typename Section> AION_TEST_SECTION_NOINLINE void runTestSection(Section&& section){
    section();
}
#undef AION_TEST_SECTION_NOINLINE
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
// D2b35: every project-save/open fixture injects its own isolated recent-project
// metadata file at construction, so no test reads or writes owner preferences.
juce::File projectRecentTestFile(const juce::String& tag){
    return juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-project-recent-"+tag+"-"+juce::Uuid().toString()+".json");
}
// D2b37: the production recovery default is the owner's app-data archive. Every
// test processor injects a temporary recovery directory and proves the resolved
// path stayed there, so a test can never validate or replace owner data.
std::vector<juce::File>& projectTestRecoveryDirectories(){
    static std::vector<juce::File> directories;
    return directories;
}
juce::File projectRecoveryTestDirectory(const juce::String& tag){
    const auto directory=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-project-recovery-"+tag+"-"+juce::Uuid().toString());
    loadCheck(directory.createDirectory().wasOk(),"isolated project recovery directory");
    projectTestRecoveryDirectories().push_back(directory);
    return directory;
}
void deleteProjectTestRecoveryDirectories(){
    for(auto& directory:projectTestRecoveryDirectories())directory.deleteRecursively();
    projectTestRecoveryDirectories().clear();
}
juce::File projectOwnerRecoveryFile(){
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("Aion-Looper").getChildFile("Recovery").getChildFile("recovery.aionp");
}
void requireIsolatedProjectRecovery(const AionProcessor& processor,const juce::File& root,const char* why){
    const auto path=juce::File(processor.projectRecoveryPathForTest());
    loadCheck(path!=projectOwnerRecoveryFile(),why);
    loadCheck(path.isAChildOf(root),why);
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
// D2b36 focused bounded autosave / explicit recovery contract. Every processor
// uses an isolated recovery directory and settings file; the owner's real
// app-data recovery archive is never read or written.
int projectRecoveryProcessorTests(int block){
    loadCheck(block==64||block==128,"project recovery 64/128 only");
    const auto root=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-project-recovery-"+juce::Uuid().toString());
    loadCheck(root.createDirectory().wasOk(),"project recovery fixture directory");
    const auto recoveryDirectory=root.getChildFile("recovery");
    const auto corruptDirectory=root.getChildFile("recovery-corrupt");
    loadCheck(corruptDirectory.createDirectory().wasOk(),"corrupt recovery fixture directory");
    loadCheck(corruptDirectory.getChildFile("recovery.aionp").replaceWithText("not a project"),
        "corrupt recovery fixture written");
    const auto monoFile=root.getChildFile("mono.wav");
    const auto stereoFile=root.getChildFile("stereo.wav");
    const std::vector<std::int16_t> monoSamples{-32768,-1,0,1,32767};
    const std::vector<std::int16_t> stereoSamples{-32768,-32767,-12345,12345,-1,0,1,32767,
        1111,-2222,3333,-4444,5555,-6666,7777,-8888};
    writeFile(monoFile,wav(1,48000,monoSamples));
    writeFile(stereoFile,wav(2,48000,stereoSamples));
    const juce::String monoName=juce::String::fromUTF8("Bajo \xC3\x91" "and\xC3\xBA");
    const juce::String stereoName=juce::String::fromUTF8("Bater\xC3\xAD" "a \xF0\x9F\x8E\xB5");
    const juce::String projectName=juce::String::fromUTF8("Recuperaci\xC3\xB3n \xF0\x9F\x8E\xB5");
    struct RecoveryHarness {
        std::unique_ptr<AionProcessor> processor;
        juce::AudioBuffer<float> audio;
        juce::MidiBuffer midi;
        RecoveryHarness(const juce::File& metadata,const juce::File& recovery,int blockSize){
            processor=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
                AionProcessor::OutputLatencyReader{},nullptr,nullptr,metadata,recovery);
            requireIsolatedProjectRecovery(*processor,recovery,"recovery harness path is isolated");
            audio.setSize(2,blockSize);
            processor->setPlayConfigDetails(2,2,48000,blockSize);
            processor->prepareToPlay(48000,blockSize);
            pump();
        }
        juce::var snapshot(){return processor->request({juce::JSON::parse(R"({"operation":"snapshot"})")});}
        juce::var pump(){
            audio.clear();midi.clear();
            const auto before=operations;watching=true;
            processor->processBlock(audio,midi);watching=false;
            loadCheck(operations==before,"project recovery zero callback allocation/free");
            return snapshot();
        }
        juce::var send(juce::var request){
            auto* value=request.getDynamicObject();loadCheck(value!=nullptr,"recovery request object");
            if(!value->hasProperty("generation"))value->setProperty("generation",snapshot()["generation"]);
            return deliver(request);
        }
        juce::var deliver(juce::var request){
            auto* value=request.getDynamicObject();loadCheck(value!=nullptr,"recovery request object");
            if(!value->hasProperty("expiresAt"))
                value->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            return processor->request({request});
        }
        juce::var sendMidi(const juce::MidiMessage& message){
            midi.addEvent(message,0);
            audio.clear();
            const auto before=operations;watching=true;
            processor->processBlock(audio,midi);watching=false;
            loadCheck(operations==before,"recovery MIDI callback allocation");
            midi.clear();
            return snapshot();
        }
        juce::var pumpInput(double& phase,float amplitude=0.25f){
            audio.clear();
            for(int i=0;i<audio.getNumSamples();++i){
                phase+=0.031;
                const auto sample=amplitude*static_cast<float>(std::sin(phase));
                audio.setSample(0,i,sample);audio.setSample(1,i,-sample);
            }
            const auto before=operations;watching=true;processor->processBlock(audio,midi);watching=false;
            loadCheck(operations==before,"recovery input callback allocation");
            return snapshot();
        }
        juce::var waitFor(std::function<bool(const juce::var&)> predicate,const char* why){
            for(unsigned n=0;n<12000;++n){
                auto state=pump();
                if(predicate(state))return state;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            const auto state=snapshot();
            std::cerr<<"timeout: "<<why
                <<" save="<<state["projectSaveState"].toString().toRawUTF8()
                <<" inspect="<<state["projectInspectState"].toString().toRawUTF8()
                <<" open="<<state["projectOpenState"].toString().toRawUTF8()
                <<" autosave="<<state["projectAutosaveState"].toString().toRawUTF8()
                <<" attempts="<<static_cast<int>(state["projectAutosaveAttempts"])
                <<" deferred="<<static_cast<int>(state["projectAutosaveDeferred"])<<'\n';
            loadCheck(false,why);return snapshot();
        }
    };
    auto loadTake=[&](RecoveryHarness& harness,unsigned track,const juce::File& file,const char* why){
        const auto state=harness.snapshot();
        auto reply=harness.send(object({{"operation","loadLoop"},{"track",static_cast<int>(track)},
            {"path",file.getFullPathName()},{"clearEpoch",state["tracks"][track]["clearEpoch"]}}));
        loadCheck(reply["ok"]&&reply["queued"],why);
        harness.waitFor([&](const juce::var& value){
            return !static_cast<bool>(value["loadBusy"])
                &&static_cast<int>(value["tracks"][track]["length"])>0;
        },why);
    };
    auto recoveryFile=recoveryDirectory.getChildFile("recovery.aionp");
    {
        RecoveryHarness harness(root.getChildFile("recent-main.json"),recoveryDirectory,block);
        loadTake(harness,0,monoFile,"recovery fixture mono loads");
        loadTake(harness,1,stereoFile,"recovery fixture stereo loads");
        loadCheck(harness.send(object({{"operation","renameLoop"},{"track",0},{"name",monoName}}))["ok"],
            "recovery mono rename");
        loadCheck(harness.send(object({{"operation","renameLoop"},{"track",1},{"name",stereoName}}))["ok"],
            "recovery stereo rename");
        loadCheck(harness.send(object({{"operation","loop"},{"track",0},{"action","volume"},{"value",0.25}}))["ok"],
            "recovery mono volume");
        loadCheck(harness.send(object({{"operation","loop"},{"track",1},{"action","feedback"},{"value",0.9}}))["ok"],
            "recovery stereo feedback");
        loadCheck(harness.send(object({{"operation","project"},{"action","name"},{"projectName",projectName}}))["ok"],
            "recovery Unicode project name");
        auto before=harness.pump();
        loadCheck(!static_cast<bool>(before["projectRecoveryAvailable"]),
            "autosave recovery is unavailable before the first durable edit");
        harness.processor->setProjectAutosaveDebounceForTest(0);
        harness.processor->setProjectAutosaveRetryDelayForTest(0);
        harness.processor->triggerProjectAutosaveForTest();
        auto saved=harness.waitFor([](const juce::var& value){
            return !static_cast<bool>(value["projectAutosaveBusy"])
                &&value["projectAutosaveState"].toString()=="published";
        },"autosave recovery publishes");
        loadCheck(static_cast<bool>(saved["projectRecoveryAvailable"]),
            "published autosave is an available recovery");
        loadCheck(saved["projectRecoveryDisplayName"].toString()==projectName,
            "recovery display name is the bounded project name");
        loadCheck(saved["projectRecoveryCreatedUtc"].toString().isNotEmpty(),
            "recovery snapshot exposes the archive creation time");
        loadCheck(recoveryFile.existsAsFile()&&recoveryFile.getSize()>0,
            "fixed recovery archive exists");
        inspectArchiveWithExternalPython(recoveryFile);
        juce::MemoryBlock savedBytes;loadCheck(recoveryFile.loadFileAsData(savedBytes),
            "recovery archive read for hash");
        const auto baselineHash=projectTestSha256(std::span<const std::uint8_t>(
            static_cast<const std::uint8_t*>(savedBytes.getData()),savedBytes.getSize()));
        // Playback continues while the same archive job writes again.
        loadCheck(harness.send(object({{"operation","setParameter"},{"id","syncMode"},{"value",0}}))["ok"],
            "recovery playback sync off");
        loadCheck(harness.send(object({{"operation","loop"},{"track",0},{"action","play"},{"value",0}}))["ok"],
            "recovery playback starts");
        harness.waitFor([](const juce::var& value){
            return value["tracks"][0]["state"].toString()=="playing";
        },"recovery playback running");
        loadCheck(harness.send(object({{"operation","loop"},{"track",0},{"action","volume"},{"value",0.3}}))["ok"],
            "recovery playing edit");
        harness.processor->triggerProjectAutosaveForTest();
        auto playingSaved=harness.waitFor([](const juce::var& value){
            return !static_cast<bool>(value["projectAutosaveBusy"])
                &&value["projectAutosaveState"].toString()=="published";
        },"autosave while playing publishes");
        loadCheck(playingSaved["tracks"][0]["state"].toString()!="stopped",
            "autosave does not interrupt playback");
        loadCheck(static_cast<int>(playingSaved["tracks"][0]["waveformId"])>0,
            "autosave preserves the playing clip identity");
        juce::MemoryBlock playingBytes;loadCheck(recoveryFile.loadFileAsData(playingBytes),
            "playing recovery archive read");
        const auto playingHash=projectTestSha256(std::span<const std::uint8_t>(
            static_cast<const std::uint8_t*>(playingBytes.getData()),playingBytes.getSize()));
        loadCheck(playingHash!=baselineHash,"a durable edit rewrites the recovery archive");
        loadCheck(harness.send(object({{"operation","loop"},{"track",0},{"action","stop"},{"value",0}}))["ok"],
            "recovery playback stops before replacement");
        harness.waitFor([](const juce::var& value){
            return value["tracks"][0]["state"].toString()=="stopped";
        },"recovery playback stopped");
        harness.waitFor([](const juce::var& value){
            return !static_cast<bool>(value["projectAutosaveBusy"])
                &&value["projectAutosaveState"].toString()=="published";
        },"autosave after stop publishes before recovery admission");
        // A nonempty stopped recovery open must use the explicit replacement
        // confirmation; CANCEL keeps the live session and the archive.
        auto confirmation=harness.send(object({{"operation","project"},{"action","recover"},
            {"replace",true},{"gui",true}}));
        if(!confirmation["ok"])
            std::cerr<<"recovery admission error: "<<confirmation["error"].toString().toRawUTF8()
                <<" state="<<juce::JSON::toString(harness.pump())<<'\n';
        loadCheck(confirmation["ok"]&&confirmation["queued"],
            "GUI recovery replacement admission");
        harness.waitFor([](const juce::var& value){
            return value["projectOpenState"].toString()=="awaitingReplace";
        },"GUI recovery replacement confirmation is pending");
        const auto beforeCancel=harness.pump();
        loadCheck(harness.send(object({{"operation","project"},{"action","cancel"}}))["ok"],
            "recovery replacement cancellation admitted");
        harness.waitFor([](const juce::var& value){
            return !static_cast<bool>(value["projectOpenBusy"]);
        },"recovery replacement cancellation settles");
        const auto afterCancel=harness.pump();
        loadCheck(static_cast<int>(afterCancel["tracks"][0]["waveformId"])
            ==static_cast<int>(beforeCancel["tracks"][0]["waveformId"]),
            "recovery CANCEL preserves the live clip");
        loadCheck(afterCancel["projectName"].toString()==projectName,
            "recovery CANCEL preserves the live project name");
        loadCheck(recoveryFile.existsAsFile(),"recovery CANCEL preserves the archive");
        // Held explicit save: autosave defers instead of cancelling that work.
        harness.processor->holdProjectSaveWorkerForTest(true);
        const auto explicitTarget=root.getChildFile("explicit-busy.aionp");
        const auto explicitState=harness.pump();
        auto explicitReply=harness.send(object({{"operation","project"},{"action","save"},
            {"path",explicitTarget.getFullPathName()},{"overwrite",false},
            {"projectName",projectName},{"generation",explicitState["generation"]}}));
        if(!explicitReply["ok"]){
            const auto status=harness.snapshot();
            std::cerr<<"busy explicit save error: "<<explicitReply["error"].toString().toRawUTF8()
                <<" autosave="<<status["projectAutosaveState"].toString().toRawUTF8()
                <<" open="<<status["projectOpenState"].toString().toRawUTF8()
                <<" saveStatus="<<status["projectSaveStatus"].toString().toRawUTF8()<<'\n';
        }
        loadCheck(explicitReply["ok"]&&explicitReply["queued"],"busy explicit save admitted");
        for(unsigned n=0;n<12000&&!harness.processor->projectSaveWorkerHeldForTest();++n){
            harness.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loadCheck(harness.processor->projectSaveWorkerHeldForTest(),"busy explicit save worker held");
        loadCheck(harness.send(object({{"operation","loop"},{"track",1},{"action","volume"},{"value",1.1}}))["ok"],
            "busy autosave edit accepted");
        harness.processor->triggerProjectAutosaveForTest();
        harness.waitFor([](const juce::var& value){
            return value["projectAutosaveState"].toString()=="deferred";
        },"autosave defers while an explicit save is writing");
        loadCheck(recoveryFile.existsAsFile(),"deferred autosave keeps the recovery archive");
        harness.processor->holdProjectSaveWorkerForTest(false);
        harness.waitFor([&](const juce::var& value){
            return static_cast<int>(value["projectSaveRequest"])==static_cast<int>(explicitReply["requestId"])
                &&!static_cast<bool>(value["projectSaveBusy"]);
        },"busy explicit save completes");
        harness.waitFor([](const juce::var& value){
            return !static_cast<bool>(value["projectAutosaveBusy"])
                &&value["projectAutosaveState"].toString()=="published";
        },"deferred autosave retries and publishes");
        // Pre-commit cancellation and injected failures preserve the previous
        // valid archive byte-for-byte and clean their sibling temporary.
        juce::MemoryBlock previousBytes;loadCheck(recoveryFile.loadFileAsData(previousBytes),
            "pre-cancel recovery baseline read");
        const auto previousHash=projectTestSha256(std::span<const std::uint8_t>(
            static_cast<const std::uint8_t*>(previousBytes.getData()),previousBytes.getSize()));
        harness.processor->holdProjectSaveCommitForTest(true);
        loadCheck(harness.send(object({{"operation","loop"},{"track",0},{"action","volume"},{"value",0.4}}))["ok"],
            "cancel autosave edit accepted");
        harness.processor->triggerProjectAutosaveForTest();
        for(unsigned n=0;n<12000&&!harness.processor->projectSaveCommitHeldForTest();++n){
            harness.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loadCheck(harness.processor->projectSaveCommitHeldForTest(),"autosave pre-commit hold reached");
        juce::MemoryBlock heldBytes;loadCheck(recoveryFile.loadFileAsData(heldBytes),
            "held recovery archive read");
        loadCheck(projectTestSha256(std::span<const std::uint8_t>(
            static_cast<const std::uint8_t*>(heldBytes.getData()),heldBytes.getSize()))==previousHash,
            "held autosave has not replaced the previous archive");
        harness.processor->cancelProjectAutosave();
        harness.processor->holdProjectSaveCommitForTest(false);
        harness.waitFor([](const juce::var& value){
            return !static_cast<bool>(value["projectAutosaveBusy"]);
        },"cancelled autosave settles");
        juce::MemoryBlock cancelledBytes;loadCheck(recoveryFile.loadFileAsData(cancelledBytes),
            "cancelled recovery archive read");
        loadCheck(projectTestSha256(std::span<const std::uint8_t>(
            static_cast<const std::uint8_t*>(cancelledBytes.getData()),cancelledBytes.getSize()))==previousHash,
            "cancelled autosave leaves the previous archive byte-identical");
        for(auto failure:{AionProcessor::ProjectSaveInjectedFailure::write,
                          AionProcessor::ProjectSaveInjectedFailure::outOfMemory}){
            harness.processor->injectProjectSaveFailureForTest(failure);
            loadCheck(harness.send(object({{"operation","loop"},{"track",1},{"action","pan"},{"value",3}}))["ok"],
                "failed autosave edit accepted");
            harness.processor->triggerProjectAutosaveForTest();
            harness.waitFor([](const juce::var& value){
                return !static_cast<bool>(value["projectAutosaveBusy"])
                    &&value["projectAutosaveState"].toString()=="failed";
            },"injected autosave failure is terminal");
            juce::MemoryBlock failedBytes;loadCheck(recoveryFile.loadFileAsData(failedBytes),
                "failed recovery archive read");
            loadCheck(projectTestSha256(std::span<const std::uint8_t>(
                static_cast<const std::uint8_t*>(failedBytes.getData()),failedBytes.getSize()))==previousHash,
                "failed autosave leaves the previous archive byte-identical");
        }
        loadCheck(harness.send(object({{"operation","loop"},{"track",1},{"action","pan"},{"value",4}}))["ok"],
            "later autosave edit accepted");
        harness.processor->triggerProjectAutosaveForTest();
        harness.waitFor([](const juce::var& value){
            return !static_cast<bool>(value["projectAutosaveBusy"])
                &&value["projectAutosaveState"].toString()=="published";
        },"later edit publishes a fresh recovery archive");
        juce::MemoryBlock recoveredBytes;loadCheck(recoveryFile.loadFileAsData(recoveredBytes),
            "recovered archive read");
        loadCheck(projectTestSha256(std::span<const std::uint8_t>(
            static_cast<const std::uint8_t*>(recoveredBytes.getData()),recoveredBytes.getSize()))!=previousHash,
            "later edit replaces the recovery archive");
        // Read-only existing recovery archive is replaced transactionally with
        // the new archive and no staged temporary or backup file.
        loadCheck(recoveryFile.setReadOnly(true),"read-only recovery target marked read-only");
        loadCheck(harness.send(object({{"operation","loop"},{"track",0},{"action","volume"},{"value",0.45}}))["ok"],
            "read-only autosave edit accepted");
        harness.processor->setProjectAutosaveDebounceForTest(0);
        harness.processor->setProjectAutosaveRetryDelayForTest(0);
        harness.processor->triggerProjectAutosaveForTest();
        const auto readOnlySaved=harness.waitFor([](const juce::var& value){
            return !static_cast<bool>(value["projectAutosaveBusy"])
                &&value["projectAutosaveState"].toString()=="published";
        },"read-only autosave recovery publishes");
        loadCheck(readOnlySaved["projectAutosaveStatus"].toString()=="Autosave recovery saved",
            "read-only autosave recovery reports clean saved status");
        juce::MemoryBlock readOnlyRecoveredBytes;loadCheck(recoveryFile.loadFileAsData(readOnlyRecoveredBytes),
            "read-only autosave recovery archive read");
        loadCheck(readOnlyRecoveredBytes!=recoveredBytes,
            "read-only autosave overwrite replaces the prior recovery archive bytes");
        loadCheck(recoveryDirectory.findChildFiles(juce::File::findFiles,false,"*_temp*").isEmpty()
            &&recoveryDirectory.findChildFiles(juce::File::findFiles,false,"*aion-backup*").isEmpty(),
            "read-only autosave overwrite leaves only the recovery archive");
        // A post-publication backup cleanup failure keeps the new recovery
        // archive, reports explicit recovery and names the surviving backup.
        const auto beforeAutosaveCleanup=readOnlyRecoveredBytes;
        loadCheck(recoveryFile.setReadOnly(true),"autosave cleanup recovery target marked read-only");
        harness.processor->injectProjectSaveFailureForTest(
            AionProcessor::ProjectSaveInjectedFailure::backupCleanup);
        loadCheck(harness.send(object({{"operation","loop"},{"track",0},{"action","pan"},{"value",5}}))["ok"],
            "autosave cleanup recovery edit accepted");
        harness.processor->triggerProjectAutosaveForTest();
        const auto autosaveCleanupState=harness.waitFor([](const juce::var& value){
            return !static_cast<bool>(value["projectAutosaveBusy"])
                &&value["projectAutosaveState"].toString()=="published";
        },"autosave cleanup recovery publishes");
        const auto autosaveCleanupStatus=autosaveCleanupState["projectAutosaveStatus"].toString();
        const auto autosaveLeftovers=recoveryDirectory.findChildFiles(juce::File::findFiles,false,
            "recovery.aionp.aion-backup*");
        loadCheck(autosaveCleanupStatus.containsIgnoreCase("cleanup recovery")
            &&autosaveCleanupStatus.containsIgnoreCase("backup")
            &&autosaveCleanupStatus!="Autosave recovery saved",
            "autosave backup cleanup failure reports explicit recovery status");
        juce::MemoryBlock cleanupRecoveredBytes;loadCheck(recoveryFile.loadFileAsData(cleanupRecoveredBytes),
            "autosave cleanup recovery archive read");
        loadCheck(cleanupRecoveredBytes!=beforeAutosaveCleanup,
            "autosave cleanup recovery keeps the new archive bytes");
        loadCheck(autosaveLeftovers.size()==1
            &&autosaveCleanupStatus.contains(autosaveLeftovers[0].getFileName())
            &&recoveryDirectory.findChildFiles(juce::File::findFiles,false,"*_temp*").isEmpty(),
            "autosave cleanup failure names the surviving backup and leaves no temporary");
        if(autosaveLeftovers.size()==1){
            juce::MemoryBlock leftoverBytes;loadCheck(autosaveLeftovers[0].loadFileAsData(leftoverBytes),
                "autosave cleanup leftover readable");
            loadCheck(leftoverBytes==beforeAutosaveCleanup,
                "autosave cleanup failure leaves the staged previous archive");
            (void)autosaveLeftovers[0].setReadOnly(false);
            loadCheck(autosaveLeftovers[0].deleteFile(),"autosave cleanup failure fixture cleanup");
        }
        inspectArchiveWithExternalPython(recoveryFile);
    }
    // D2b36-R1: a foreground project transaction takes the boundary from an
    // autosave that is due, capturing or writing. The background job is cancelled
    // and settles through its ordinary service path; the explicit action is
    // admitted with a queued reply instead of a retry refusal.
    const auto arbitrationTarget=root.getChildFile("autosave-arbitration.aionp");
    loadCheck(recoveryFile.copyFileTo(arbitrationTarget),"immutable arbitration archive copied");
    const auto archiveHash=[](const juce::File& file){
        juce::MemoryBlock bytes;
        if(!file.existsAsFile())return std::string{};
        loadCheck(file.loadFileAsData(bytes),"archive bytes readable");
        return projectTestSha256(std::span<const std::uint8_t>(
            static_cast<const std::uint8_t*>(bytes.getData()),bytes.getSize()));
    };
    auto publishAutosave=[&](RecoveryHarness& harness,const char* why){
        harness.processor->setProjectAutosaveDebounceForTest(0);
        harness.processor->setProjectAutosaveRetryDelayForTest(0);
        harness.processor->triggerProjectAutosaveForTest();
        return harness.waitFor([](const juce::var& value){
            return !static_cast<bool>(value["projectAutosaveBusy"])
                &&value["projectAutosaveState"].toString()=="published";
        },why);
    };
    auto startCapturing=[&](RecoveryHarness& harness,const char* why){
        harness.processor->setProjectAutosaveDebounceForTest(0);
        harness.processor->setProjectAutosaveRetryDelayForTest(0);
        harness.processor->triggerProjectAutosaveForTest();
        harness.deliver(object({{"operation","snapshot"}}));
        loadCheck(harness.processor->projectAutosaveActiveForTest(),why);
    };
    auto startWriting=[&](RecoveryHarness& harness,const char* why){
        harness.processor->holdProjectSaveWorkerForTest(true);
        startCapturing(harness,why);
        for(unsigned n=0;n<12000&&!harness.processor->projectSaveWorkerHeldForTest();++n){
            harness.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loadCheck(harness.processor->projectSaveWorkerHeldForTest(),why);
        loadCheck(harness.deliver(object({{"operation","snapshot"}}))["projectAutosaveState"].toString()=="writing",why);
    };
    // Due: the request preamble must not start the background copy.
    {
        RecoveryHarness harness(root.getChildFile("recent-due.json"),root.getChildFile("recovery-due"),block);
        loadTake(harness,0,monoFile,"due autosave fixture");
        harness.processor->setProjectAutosaveDebounceForTest(0);
        const auto generation=harness.snapshot()["generation"];
        loadCheck(harness.send(object({{"operation","loop"},{"track",0},{"action","volume"},{"value",0.4}}))["ok"],
            "due autosave edit accepted");
        harness.processor->triggerProjectAutosaveForTest();
        const auto attempts=harness.processor->projectAutosaveAttemptsForTest();
        const auto target=root.getChildFile("foreground-due.aionp");
        auto reply=harness.deliver(object({{"operation","project"},{"action","save"},
            {"path",target.getFullPathName()},{"overwrite",true},{"projectName","Due"},
            {"generation",generation}}));
        loadCheck(reply["ok"]&&reply["queued"],"foreground SAVE during due autosave admitted");
        loadCheck(!harness.processor->projectAutosaveActiveForTest(),
            "request preamble did not start the due autosave");
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==attempts,
            "due autosave never started an attempt");
        harness.processor->setProjectAutosaveDebounceForTest(3600000);
        harness.processor->setProjectAutosaveRetryDelayForTest(3600000);
        harness.waitFor([&](const juce::var& value){
            return value["projectSaveState"].toString()=="saved";
        },"foreground SAVE during due autosave completes");
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==attempts,
            "foreground SAVE completed without a due autosave attempt");
        loadCheck(target.existsAsFile(),"foreground due SAVE archive exists");
    }
    // Capturing and writing: explicit SAVE cancels the background job, waits for
    // it to settle, then captures its own snapshot; the previous recovery bytes
    // and availability remain intact.
    {
        RecoveryHarness harness(root.getChildFile("recent-save-capture.json"),root.getChildFile("recovery-save-capture"),block);
        loadTake(harness,0,monoFile,"save-capture fixture");
        publishAutosave(harness,"save-capture baseline autosave publishes");
        const juce::File recovery(harness.processor->projectRecoveryPathForTest());
        const auto baseline=archiveHash(recovery);
        const auto generation=harness.snapshot()["generation"];
        harness.processor->setProjectAutosaveDebounceForTest(3600000);
        loadCheck(harness.send(object({{"operation","loop"},{"track",0},{"action","volume"},{"value",0.5}}))["ok"],
            "save-capture edit accepted");
        harness.pump();
        startCapturing(harness,"foreground SAVE runs while autosave is capturing");
        const auto attempts=harness.processor->projectAutosaveAttemptsForTest();
        const auto target=root.getChildFile("foreground-capture.aionp");
        auto reply=harness.deliver(object({{"operation","project"},{"action","save"},
            {"path",target.getFullPathName()},{"overwrite",true},{"projectName","Capture"},
            {"generation",generation}}));
        loadCheck(reply["ok"]&&reply["queued"],"foreground SAVE during autosave capture admitted");
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==attempts,
            "capturing autosave did not start a second attempt at admission");
        harness.processor->setProjectAutosaveDebounceForTest(3600000);
        harness.processor->setProjectAutosaveRetryDelayForTest(3600000);
        harness.waitFor([&](const juce::var& value){return value["projectSaveState"].toString()=="saved";},
            "foreground SAVE during autosave capture completes");
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==attempts,
            "capturing autosave did not start a second attempt");
        loadCheck(!harness.processor->projectAutosaveActiveForTest(),"capturing autosave settled");
        loadCheck(archiveHash(recovery)==baseline,"capturing autosave preserves previous recovery bytes");
        loadCheck(static_cast<bool>(harness.snapshot()["projectRecoveryAvailable"]),
            "recovery stays available after capture cancellation");
    }
    {
        RecoveryHarness harness(root.getChildFile("recent-save-writing.json"),root.getChildFile("recovery-save-writing"),block);
        loadTake(harness,0,monoFile,"save-writing fixture");
        publishAutosave(harness,"save-writing baseline autosave publishes");
        const juce::File recovery(harness.processor->projectRecoveryPathForTest());
        const auto baseline=archiveHash(recovery);
        const auto generation=harness.snapshot()["generation"];
        harness.processor->setProjectAutosaveDebounceForTest(3600000);
        loadCheck(harness.send(object({{"operation","loop"},{"track",0},{"action","volume"},{"value",0.55}}))["ok"],
            "save-writing edit accepted");
        harness.pump();
        startWriting(harness,"foreground SAVE runs while autosave is writing");
        const auto attempts=harness.processor->projectAutosaveAttemptsForTest();
        const auto target=root.getChildFile("foreground-writing.aionp");
        auto reply=harness.deliver(object({{"operation","project"},{"action","save"},
            {"path",target.getFullPathName()},{"overwrite",true},{"projectName","Writing"},
            {"generation",generation}}));
        loadCheck(reply["ok"]&&reply["queued"],"foreground SAVE during autosave write admitted");
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==attempts,
            "writing autosave did not start a second attempt at admission");
        harness.processor->setProjectAutosaveDebounceForTest(3600000);
        harness.processor->setProjectAutosaveRetryDelayForTest(3600000);
        harness.processor->holdProjectSaveWorkerForTest(false);
        harness.waitFor([&](const juce::var& value){return value["projectSaveState"].toString()=="saved";},
            "foreground SAVE during autosave write completes");
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==attempts,
            "writing autosave did not start a second attempt");
        loadCheck(!harness.processor->projectAutosaveActiveForTest(),"writing autosave settled");
        loadCheck(archiveHash(recovery)==baseline,"cancelled writing autosave preserves previous recovery bytes");
        loadCheck(static_cast<bool>(harness.snapshot()["projectRecoveryAvailable"]),
            "recovery stays available after write cancellation");
    }
    // INSPECT takes the same boundary in both states.
    for(int holdWrite=0;holdWrite<2;++holdWrite){
        RecoveryHarness harness(root.getChildFile("recent-inspect-"+juce::String(holdWrite)+".json"),
            root.getChildFile("recovery-inspect-"+juce::String(holdWrite)),block);
        loadTake(harness,0,monoFile,"inspect arbitration fixture");
        publishAutosave(harness,"inspect arbitration baseline publishes");
        const juce::File recovery(harness.processor->projectRecoveryPathForTest());
        const auto baseline=archiveHash(recovery);
        harness.processor->setProjectAutosaveDebounceForTest(3600000);
        loadCheck(harness.send(object({{"operation","loop"},{"track",0},{"action","volume"},{"value",0.6}}))["ok"],
            "inspect arbitration edit accepted");
        harness.pump();
        if(holdWrite)startWriting(harness,"autosave is writing before INSPECT");
        else startCapturing(harness,"autosave is capturing before INSPECT");
        const auto attempts=harness.processor->projectAutosaveAttemptsForTest();
        auto reply=harness.deliver(object({{"operation","project"},{"action","inspect"},
            {"path",arbitrationTarget.getFullPathName()}}));
        loadCheck(reply["ok"],holdWrite?"foreground INSPECT during autosave write admitted"
            :"foreground INSPECT during autosave capture admitted");
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==attempts,
            "INSPECT did not start a second autosave attempt at admission");
        harness.processor->setProjectAutosaveDebounceForTest(3600000);
        harness.processor->setProjectAutosaveRetryDelayForTest(3600000);
        harness.waitFor([](const juce::var& value){
            return value["projectInspectState"].toString()=="validated";
        },holdWrite?"foreground INSPECT during write completes":"foreground INSPECT during capture completes");
        if(holdWrite)harness.processor->holdProjectSaveWorkerForTest(false);
        harness.waitFor([](const juce::var& value){return !static_cast<bool>(value["projectAutosaveBusy"]);},
            "autosave settles after INSPECT");
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==attempts,
            "INSPECT did not start a second autosave attempt");
        loadCheck(archiveHash(recovery)==baseline,"INSPECT cancellation preserves previous recovery bytes");
    }
    // OPEN takes the boundary from an empty-session autosave in both states.
    for(int holdWrite=0;holdWrite<2;++holdWrite){
        RecoveryHarness harness(root.getChildFile("recent-open-"+juce::String(holdWrite)+".json"),
            root.getChildFile("recovery-open-"+juce::String(holdWrite)),block);
        loadCheck(harness.send(object({{"operation","project"},{"action","name"},{"projectName","Open Arbitration"}}))["ok"],
            "open arbitration name accepted");
        if(holdWrite)startWriting(harness,"autosave is writing before OPEN");
        else startCapturing(harness,"autosave is capturing before OPEN");
        const auto attempts=harness.processor->projectAutosaveAttemptsForTest();
        const auto generation=harness.snapshot()["generation"];
        auto reply=harness.deliver(object({{"operation","project"},{"action","open"},
            {"path",arbitrationTarget.getFullPathName()},{"replace",false},{"generation",generation}}));
        loadCheck(reply["ok"]&&reply["queued"],holdWrite?"foreground OPEN during autosave write admitted"
            :"foreground OPEN during autosave capture admitted");
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==attempts,
            "OPEN did not start a second autosave attempt at admission");
        harness.processor->setProjectAutosaveDebounceForTest(3600000);
        harness.processor->setProjectAutosaveRetryDelayForTest(3600000);
        if(holdWrite)harness.processor->holdProjectSaveWorkerForTest(false);
        auto opened=harness.waitFor([](const juce::var& value){
            return value["projectOpenState"].toString()=="opened"&&!static_cast<bool>(value["projectOpenBusy"]);
        },holdWrite?"foreground OPEN during write completes":"foreground OPEN during capture completes");
        loadCheck(static_cast<int>(opened["tracks"][0]["length"])==static_cast<int>(monoSamples.size()),
            "foreground OPEN installed the arbitration archive");
        harness.waitFor([](const juce::var& value){return !static_cast<bool>(value["projectAutosaveBusy"]);},
            "autosave settles after OPEN");
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==attempts,
            "OPEN did not start a second autosave attempt");
    }
    // A foreground INSPECT/OPEN in progress defers autosave without cancelling it.
    {
        RecoveryHarness harness(root.getChildFile("recent-inspect-deferred.json"),
            root.getChildFile("recovery-inspect-deferred"),block);
        loadTake(harness,0,monoFile,"inspect deferral fixture");
        harness.processor->holdProjectInspectForTest(true);
        auto reply=harness.deliver(object({{"operation","project"},{"action","inspect"},
            {"path",arbitrationTarget.getFullPathName()}}));
        loadCheck(reply["ok"],"held INSPECT admitted");
        for(unsigned n=0;n<12000&&!harness.processor->projectInspectHeldForTest();++n){
            harness.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loadCheck(harness.processor->projectInspectHeldForTest(),"held INSPECT reached its gate");
        harness.processor->triggerProjectAutosaveForTest();
        auto state=harness.deliver(object({{"operation","snapshot"}}));
        loadCheck(state["projectAutosaveState"].toString()=="deferred","autosave defers during INSPECT");
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==0,"deferred autosave did not start during INSPECT");
        harness.processor->holdProjectInspectForTest(false);
        harness.waitFor([](const juce::var& value){return value["projectInspectState"].toString()=="validated";},
            "held INSPECT completes");
        harness.waitFor([](const juce::var& value){return value["projectAutosaveState"].toString()=="published";},
            "deferred autosave publishes after INSPECT");
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==1,"one attempt after INSPECT deferral");
    }
    // A held INSPECT longer than the retry delay must still resume autosave one
    // delay after the transaction ends, instead of racing the pass that ends it.
    {
        RecoveryHarness harness(root.getChildFile("recent-inspect-long.json"),
            root.getChildFile("recovery-inspect-long"),block);
        loadTake(harness,0,monoFile,"long inspect deferral fixture");
        harness.processor->holdProjectInspectForTest(true);
        auto reply=harness.deliver(object({{"operation","project"},{"action","inspect"},
            {"path",arbitrationTarget.getFullPathName()}}));
        loadCheck(reply["ok"],"long held INSPECT admitted");
        for(unsigned n=0;n<12000&&!harness.processor->projectInspectHeldForTest();++n){
            harness.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loadCheck(harness.processor->projectInspectHeldForTest(),"long held INSPECT reached its gate");
        harness.processor->setProjectAutosaveRetryDelayForTest(1000);
        harness.processor->triggerProjectAutosaveForTest();
        auto state=harness.deliver(object({{"operation","snapshot"}}));
        loadCheck(state["projectAutosaveState"].toString()=="deferred","autosave defers for long INSPECT");
        const auto holdStart=juce::Time::getMillisecondCounterHiRes();
        while(juce::Time::getMillisecondCounterHiRes()-holdStart<1200){
            harness.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==0,
            "long INSPECT starts no autosave while held");
        harness.processor->holdProjectInspectForTest(false);
        harness.waitFor([](const juce::var& value){return value["projectInspectState"].toString()=="validated";},
            "long held INSPECT completes");
        // The pass that observes the completed INSPECT must not also start the
        // autosave: one retry delay is still owed, measured from the held end.
        const auto ended=harness.pump();
        loadCheck(ended["projectAutosaveState"].toString()=="deferred",
            "long INSPECT leaves autosave deferred after the transaction ends");
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==0,
            "autosave does not race the pass that ends a long INSPECT");
        harness.waitFor([](const juce::var& value){return value["projectAutosaveState"].toString()=="published";},
            "deferred autosave publishes after a long INSPECT");
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==1,
            "one attempt after a long INSPECT deferral");
    }
    {
        RecoveryHarness harness(root.getChildFile("recent-open-deferred.json"),
            root.getChildFile("recovery-open-deferred"),block);
        loadCheck(harness.send(object({{"operation","project"},{"action","name"},{"projectName","Deferred Open"}}))["ok"],
            "open deferral name accepted");
        harness.processor->holdProjectOpenStageForTest(1);
        auto reply=harness.deliver(object({{"operation","project"},{"action","open"},
            {"path",arbitrationTarget.getFullPathName()},{"replace",false}}));
        loadCheck(reply["ok"]&&reply["queued"],"held OPEN admitted");
        for(unsigned n=0;n<12000&&!harness.processor->projectOpenStageHeldForTest();++n){
            harness.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loadCheck(harness.processor->projectOpenStageHeldForTest(),"held OPEN reached its stage");
        harness.processor->triggerProjectAutosaveForTest();
        auto state=harness.deliver(object({{"operation","snapshot"}}));
        loadCheck(state["projectAutosaveState"].toString()=="deferred","autosave defers during OPEN");
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==0,"deferred autosave did not start during OPEN");
        harness.processor->holdProjectOpenStageForTest(0);
        harness.waitFor([](const juce::var& value){
            return value["projectOpenState"].toString()=="opened"&&!static_cast<bool>(value["projectOpenBusy"]);
        },"held OPEN completes");
        harness.waitFor([](const juce::var& value){return value["projectAutosaveState"].toString()=="published";},
            "deferred autosave publishes after OPEN");
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==1,"one attempt after OPEN deferral");
    }
    // An effect edit awaiting its audio acknowledgement also defers, then a
    // single attempt publishes.
    {
        RecoveryHarness harness(root.getChildFile("recent-effect-deferred.json"),
            root.getChildFile("recovery-effect-deferred"),block);
        loadTake(harness,0,monoFile,"effect deferral fixture");
        loadCheck(harness.send(object({{"operation","equalizer"},{"track",0},{"action","set"},
            {"values",juce::JSON::parse(R"({"p1Gain":3})")}}))["ok"],"effect deferral edit accepted");
        harness.processor->setProjectAutosaveDebounceForTest(0);
        harness.processor->setProjectAutosaveRetryDelayForTest(0);
        harness.processor->triggerProjectAutosaveForTest();
        auto state=harness.deliver(object({{"operation","snapshot"}}));
        loadCheck(state["projectAutosaveState"].toString()=="deferred","autosave defers on a pending effect");
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==0,"pending effect did not start autosave");
        harness.waitFor([](const juce::var& value){return value["projectAutosaveState"].toString()=="published";},
            "autosave publishes after the effect settles");
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==1,"one attempt after effect deferral");
    }
    // Rapid edits under a short debounce coalesce to one attempt.
    {
        RecoveryHarness harness(root.getChildFile("recent-rapid.json"),root.getChildFile("recovery-rapid"),block);
        loadTake(harness,0,monoFile,"rapid edit fixture");
        harness.processor->setProjectAutosaveDebounceForTest(2000);
        harness.processor->setProjectAutosaveRetryDelayForTest(0);
        for(unsigned n=0;n<6;++n)
            loadCheck(harness.send(object({{"operation","loop"},{"track",0},{"action","volume"},
                {"value",0.2+n*0.05}}))["ok"],"rapid edit accepted");
        harness.waitFor([](const juce::var& value){
            return !static_cast<bool>(value["projectAutosaveBusy"])
                &&value["projectAutosaveState"].toString()=="published";
        },"rapid edits publish once");
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==1,
            "rapid edits produce exactly one autosave attempt");
        loadCheck(harness.processor->projectAutosaveDeferredForTest()==0,
            "rapid edits need no transaction deferral");
    }
    // A repeated trigger while a job is capturing/writing never starts a second
    // in-flight job.
    {
        RecoveryHarness harness(root.getChildFile("recent-double.json"),root.getChildFile("recovery-double"),block);
        loadTake(harness,0,monoFile,"double trigger fixture");
        harness.processor->setProjectAutosaveDebounceForTest(0);
        harness.processor->setProjectAutosaveRetryDelayForTest(0);
        harness.processor->triggerProjectAutosaveForTest();
        harness.processor->triggerProjectAutosaveForTest();
        harness.deliver(object({{"operation","snapshot"}}));
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==1,
            "double trigger starts one autosave job");
        loadCheck(harness.processor->projectAutosaveActiveForTest(),"double trigger job is in flight");
        harness.processor->triggerProjectAutosaveForTest();
        harness.deliver(object({{"operation","snapshot"}}));
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==1,
            "second trigger while busy retains one in-flight job");
        loadCheck(harness.processor->projectAutosaveActiveForTest(),"second trigger keeps the job in flight");
    }
    // MIDI-owned capture/finalization is deliberately excluded from autosave
    // dirtiness. A prior message edit schedules the attempt; it defers through
    // recording/finalization and then publishes the exact recorded PCM. A later
    // MIDI-only take does not schedule another attempt, but an explicit SAVE
    // captures it exactly.
    {
        RecoveryHarness harness(root.getChildFile("recent-midi.json"),root.getChildFile("recovery-midi"),block);
        loadCheck(harness.send(object({{"operation","setParameter"},{"id","syncMode"},{"value",0}}))["ok"],
            "MIDI autosave fixture sync off");
        loadCheck(harness.send(object({{"operation","midiConfig"},{"action","enable"},{"enabled",true}}))["ok"],
            "MIDI autosave fixture enabled");
        harness.processor->setProjectAutosaveDebounceForTest(0);
        harness.processor->setProjectAutosaveRetryDelayForTest(0);
        harness.processor->triggerProjectAutosaveForTest();
        auto recording=harness.sendMidi(juce::MidiMessage::noteOn(1,36,juce::uint8{100}));
        loadCheck(recording["tracks"][0]["state"].toString()=="recording","MIDI autosave fixture records");
        loadCheck(recording["projectAutosaveState"].toString()=="deferred",
            "autosave defers while MIDI recording");
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==0,
            "deferral while recording is not an attempt");
        double phase=0;
        for(unsigned n=0;n<16;++n)harness.pumpInput(phase,0.2f);
        harness.sendMidi(juce::MidiMessage::noteOff(1,36));
        harness.sendMidi(juce::MidiMessage::noteOn(1,36,juce::uint8{100}));
        auto stopped=harness.waitFor([](const juce::var& value){
            const auto state=value["tracks"][0]["state"].toString();
            return (state=="stopped"||state=="playing"||state=="stopping")
                &&static_cast<int>(value["tracks"][0]["waveformId"])>0;
        },"MIDI fixture finalizes");
        loadCheck(static_cast<int>(stopped["tracks"][0]["length"])>0,"MIDI fixture stored PCM");
        auto exportFloat=[&](RecoveryHarness& targetHarness,unsigned track){
            loadCheck(targetHarness.processor->exportClipFloatForTest(track),"MIDI PCM export starts");
            aion::WavExport output;
            for(unsigned n=0;n<12000;++n){
                if(targetHarness.processor->takeClipFloatForTest(track,output))break;
                targetHarness.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(!output.floatLeft.empty(),"MIDI PCM export completed");
            return output;
        };
        const auto livePcm=exportFloat(harness,0);
        auto published=harness.waitFor([](const juce::var& value){
            return !static_cast<bool>(value["projectAutosaveBusy"])
                &&value["projectAutosaveState"].toString()=="published";
        },"autosave publishes after MIDI finalization");
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==1,
            "mid-recording deferral publishes exactly one attempt");
        loadCheck(harness.processor->projectAutosaveDeferredForTest()>0,
            "recording/finalization deferral is asserted");
        loadCheck(static_cast<bool>(published["projectRecoveryAvailable"]),
            "MIDI recording preserves recovery availability");
        const juce::File recordedRecovery(harness.processor->projectRecoveryPathForTest());
        RecoveryHarness restored(root.getChildFile("recent-midi-restored.json"),
            recordedRecovery.getParentDirectory(),block);
        restored.waitFor([](const juce::var& value){
            return static_cast<bool>(value["projectRecoveryAvailable"]);
        },"MIDI recording recovery archive validates after restart");
        auto recover=restored.send(object({{"operation","project"},{"action","recover"},{"replace",false}}));
        loadCheck(recover["ok"]&&recover["queued"],"MIDI recording recovery admission");
        restored.waitFor([](const juce::var& value){
            return value["projectOpenState"].toString()=="opened"&&!static_cast<bool>(value["projectOpenBusy"]);
        },"MIDI recording recovery opens");
        const auto restoredPcm=exportFloat(restored,0);
        loadCheck(restoredPcm.floatLeft.size()==livePcm.floatLeft.size()
            &&restoredPcm.floatRight.size()==livePcm.floatRight.size(),"MIDI recording recovery PCM length");
        for(std::size_t i=0;i<livePcm.floatLeft.size();++i)
            loadCheck(std::bit_cast<std::uint32_t>(restoredPcm.floatLeft[i])
                ==std::bit_cast<std::uint32_t>(livePcm.floatLeft[i]),"MIDI recording recovery left PCM bits exact");
        for(std::size_t i=0;i<livePcm.floatRight.size();++i)
            loadCheck(std::bit_cast<std::uint32_t>(restoredPcm.floatRight[i])
                ==std::bit_cast<std::uint32_t>(livePcm.floatRight[i]),"MIDI recording recovery right PCM bits exact");
        // Second MIDI-only take without any message-owned edit: autosave stays
        // published and does not attempt. An explicit SAVE captures it.
        const auto attempts=harness.processor->projectAutosaveAttemptsForTest();
        harness.sendMidi(juce::MidiMessage::noteOn(1,37,juce::uint8{100}));
        for(unsigned n=0;n<12;++n)harness.pumpInput(phase,0.15f);
        harness.sendMidi(juce::MidiMessage::noteOff(1,37));
        harness.sendMidi(juce::MidiMessage::noteOn(1,37,juce::uint8{100}));
        harness.waitFor([](const juce::var& value){
            const auto state=value["tracks"][1]["state"].toString();
            return (state=="stopped"||state=="playing"||state=="stopping")
                &&static_cast<int>(value["tracks"][1]["waveformId"])>0;
        },"second MIDI-only take finalizes");
        for(unsigned n=0;n<20;++n)harness.pump();
        loadCheck(harness.processor->projectAutosaveAttemptsForTest()==attempts,
            "MIDI-only take is excluded from autosave dirtiness");
        const auto secondLivePcm=exportFloat(harness,1);
        const auto explicitTarget=root.getChildFile("midi-explicit.aionp");
        auto save=harness.send(object({{"operation","project"},{"action","save"},
            {"path",explicitTarget.getFullPathName()},{"overwrite",true},
            {"projectName","MIDI Exclusion"}}));
        loadCheck(save["ok"]&&save["queued"],"explicit SAVE after MIDI-only take admitted");
        harness.waitFor([&](const juce::var& value){return value["projectSaveState"].toString()=="saved";},
            "explicit SAVE after MIDI-only take completes");
        RecoveryHarness reopened(root.getChildFile("recent-midi-explicit.json"),
            root.getChildFile("recovery-midi-explicit"),block);
        auto open=reopened.deliver(object({{"operation","project"},{"action","open"},
            {"path",explicitTarget.getFullPathName()},{"replace",false}}));
        loadCheck(open["ok"]&&open["queued"],"MIDI-only explicit archive open admitted");
        reopened.waitFor([](const juce::var& value){
            return value["projectOpenState"].toString()=="opened"&&!static_cast<bool>(value["projectOpenBusy"]);
        },"MIDI-only explicit archive opens");
        const auto explicitPcm=exportFloat(reopened,1);
        loadCheck(explicitPcm.floatLeft.size()==secondLivePcm.floatLeft.size()
            &&explicitPcm.floatRight.size()==secondLivePcm.floatRight.size(),
            "MIDI-only explicit archive carries the second take");
        for(std::size_t n=0;n<secondLivePcm.floatLeft.size();++n)
            loadCheck(std::bit_cast<std::uint32_t>(explicitPcm.floatLeft[n])
                ==std::bit_cast<std::uint32_t>(secondLivePcm.floatLeft[n]),
                "MIDI-only explicit left PCM bits exact");
        for(std::size_t n=0;n<secondLivePcm.floatRight.size();++n)
            loadCheck(std::bit_cast<std::uint32_t>(explicitPcm.floatRight[n])
                ==std::bit_cast<std::uint32_t>(secondLivePcm.floatRight[n]),
                "MIDI-only explicit right PCM bits exact");
    }
    // A fresh restart validates the existing archive, does not auto-load it, and
    // recreates exact stored PCM/names/settings through explicit recovery.
    RecoveryHarness restarted(root.getChildFile("recent-restart.json"),recoveryDirectory,block);
    auto restartedState=restarted.waitFor([](const juce::var& value){
        return static_cast<bool>(value["projectRecoveryAvailable"]);
    },"restart validates the existing recovery archive");
    loadCheck(restartedState["tracks"][0]["length"].isVoid()
        ||static_cast<int>(restartedState["tracks"][0]["length"])==0,
        "restart never auto-loads the recovery archive");
    loadCheck(!static_cast<bool>(restartedState["projectReopenAvailable"]),
        "recovery archive is not a recent-project choice");
    auto recoverReply=restarted.send(object({{"operation","project"},{"action","recover"},
        {"replace",false},{"generation",restartedState["generation"]}}));
    loadCheck(recoverReply["ok"]&&recoverReply["queued"],"explicit recovery admission");
    auto opened=restarted.waitFor([](const juce::var& value){
        return value["projectOpenState"].toString()=="opened"
            &&!static_cast<bool>(value["projectOpenBusy"]);
    },"explicit recovery opens the archive");
    loadCheck(static_cast<int>(opened["tracks"][0]["length"])==static_cast<int>(monoSamples.size()),
        "recovery restores the mono length");
    loadCheck(static_cast<int>(opened["tracks"][1]["length"])==static_cast<int>(stereoSamples.size()/2),
        "recovery restores the stereo length");
    loadCheck(static_cast<int>(opened["tracks"][0]["sourceChannels"])==1
        &&static_cast<int>(opened["tracks"][1]["sourceChannels"])==2,
        "recovery restores mono/stereo identity");
    loadCheck(opened["tracks"][0]["name"].toString()==monoName
        &&opened["tracks"][1]["name"].toString()==stereoName,
        "recovery restores the stored names");
    loadCheck(opened["projectName"].toString()==projectName,
        "recovery restores the stored project name");
    loadCheck(!static_cast<bool>(opened["projectReopenAvailable"]),
        "recovery open never populates the recent pointer");
    auto exportExact=[&](unsigned track){
        loadCheck(restarted.processor->exportClipFloatForTest(track),"recovery PCM export starts");
        aion::WavExport output;
        for(unsigned n=0;n<12000;++n){
            if(restarted.processor->takeClipFloatForTest(track,output))break;
            restarted.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return output;
    };
    const auto monoOut=exportExact(0);
    loadCheck(monoOut.floatLeft.size()==monoSamples.size(),"recovery mono PCM length");
    for(std::size_t i=0;i<monoSamples.size();++i)
        loadCheck(std::bit_cast<std::uint32_t>(monoOut.floatLeft[i])
            ==std::bit_cast<std::uint32_t>(static_cast<float>(monoSamples[i]/32768.0f)),
            "recovery mono PCM bits exact");
    const auto stereoOut=exportExact(1);
    loadCheck(stereoOut.floatLeft.size()==stereoSamples.size()/2
        &&stereoOut.floatRight.size()==stereoSamples.size()/2,"recovery stereo PCM length");
    for(std::size_t i=0;i<stereoSamples.size()/2;++i){
        loadCheck(std::bit_cast<std::uint32_t>(stereoOut.floatLeft[i])
            ==std::bit_cast<std::uint32_t>(static_cast<float>(stereoSamples[i*2]/32768.0f)),
            "recovery stereo left PCM bits exact");
        loadCheck(std::bit_cast<std::uint32_t>(stereoOut.floatRight[i])
            ==std::bit_cast<std::uint32_t>(static_cast<float>(stereoSamples[i*2+1]/32768.0f)),
            "recovery stereo right PCM bits exact");
    }
    // Corrupt/foreign archives are a safe no-recovery state with a bounded error.
    RecoveryHarness corrupt(root.getChildFile("recent-corrupt.json"),corruptDirectory,block);
    auto corruptState=corrupt.waitFor([](const juce::var& value){
        return value["projectRecoveryStatus"].toString().containsIgnoreCase("No valid");
    },"corrupt recovery is rejected");
    loadCheck(!static_cast<bool>(corruptState["projectRecoveryAvailable"]),
        "corrupt recovery is not available");
    auto corruptRecover=corrupt.send(object({{"operation","project"},{"action","recover"}}));
    loadCheck(!corruptRecover["ok"]&&corruptRecover["error"].toString().isNotEmpty()
        &&corruptRecover["error"].toString().length()<=240,
        "missing/corrupt recovery reports a bounded explicit error");
    loadCheck(static_cast<int>(corrupt.pump()["tracks"][0]["length"])==0,
        "corrupt recovery never mutates the live session");
    root.deleteRecursively();
    std::cout<<"PASS project autosave/recovery "<<block
        <<": fixed validated sibling-replace recovery, debounce coalescing and single in-flight trigger, recording/finalization deferral with exact recovered PCM, foreground SAVE/INSPECT/OPEN precedence over due/capturing/writing autosave with preserved previous recovery bytes/availability and no refusal, open/inspect/effect deferral, MIDI-owned recording excluded from autosave dirtiness with exact explicit-save PCM, playback writes off callback, restart availability without autoload, exact PCM/names/settings recovery, nonempty confirmation cancel, recent-pointer isolation and bounded corrupt/missing refusal, zero callback allocation\n";
    return 0;
}
// D2b35 focused recent-project metadata / REOPEN LAST contract. Every processor
// here is constructed with its own settings file, so the owner's real
// preferences are never read or written. The archive format is untouched.
int projectRecentProcessorTests(int block){
    loadCheck(block==64||block==128,"recent project 64/128 only");
    const auto root=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-project-recent-"+juce::Uuid().toString());
    loadCheck(root.createDirectory().wasOk(),"recent project fixture directory");
    const auto metadata=root.getChildFile("recent.json");
    const auto take=root.getChildFile("take.wav");
    writeFile(take,wav(1,48000,{-32768,-1,0,1,32767}));
    struct RecentHarness {
        juce::File recoveryDirectory=projectRecoveryTestDirectory("recent");
        std::unique_ptr<AionProcessor> processor;
        juce::AudioBuffer<float> audio;
        juce::MidiBuffer midi;
        RecentHarness(const juce::File& metadataFile,int blockSize,double rate=48000){
            processor=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
                AionProcessor::OutputLatencyReader{},nullptr,nullptr,metadataFile,recoveryDirectory);
            requireIsolatedProjectRecovery(*processor,recoveryDirectory,"recent project path is isolated");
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
            loadCheck(operations==before,"recent project zero callback allocation/free");
            return snapshot();
        }
        juce::var send(juce::var request){
            auto* value=request.getDynamicObject();loadCheck(value!=nullptr,"recent request object");
            if(!value->hasProperty("generation"))value->setProperty("generation",snapshot()["generation"]);
            if(!value->hasProperty("expiresAt"))
                value->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            return processor->request({request});
        }
        juce::var waitFor(const std::function<bool(const juce::var&)>& predicate,const char* why){
            for(unsigned n=0;n<12000;++n){
                auto state=pump();
                if(predicate(state))return state;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(false,why);return juce::var{};
        }
        juce::var loadTake(const juce::File& file){
            auto state=pump();
            auto reply=send(object({{"operation","loadLoop"},{"track",0},
                {"path",file.getFullPathName()},{"clearEpoch",state["tracks"][0]["clearEpoch"]}}));
            loadCheck(reply["ok"]&&reply["queued"],"recent fixture take load admitted");
            return waitFor([](const juce::var& value){
                return !static_cast<bool>(value["loadBusy"])
                    &&static_cast<int>(value["tracks"][0]["length"])>0;
            },"recent fixture take loads");
        }
    };
    const auto waitSave=[&](RecentHarness& harness,const juce::var& reply,const char* why){
        const auto wanted=static_cast<int>(reply["requestId"]);
        return harness.waitFor([&](const juce::var& value){
            return static_cast<int>(value["projectSaveRequest"])==wanted
                &&!static_cast<bool>(value["projectSaveBusy"]);
        },why);
    };
    const auto waitOpen=[&](RecentHarness& harness,const juce::var& reply,const char* why){
        const auto wanted=static_cast<int>(reply["requestId"]);
        return harness.waitFor([&](const juce::var& value){
            return static_cast<int>(value["projectOpenRequest"])==wanted
                &&!static_cast<bool>(value["projectOpenBusy"]);
        },why);
    };

    // No metadata: the control is unavailable and the command gives a clear
    // refusal instead of silently opening a picker.
    {
        RecentHarness fresh(metadata,block);
        loadCheck(!static_cast<bool>(fresh.pump()["projectReopenAvailable"]),
            "missing metadata means no recent project");
        auto refused=fresh.send(object({{"operation","project"},{"action","reopen"}}));
        loadCheck(!refused["ok"]&&refused["error"].toString().containsIgnoreCase("recent"),
            "reopen without a remembered path is refused clearly");
    }

    const auto archive=root.getChildFile("recent-save.aionp");
    {
        RecentHarness writer(metadata,block);
        const auto loaded=writer.loadTake(take);
        loadCheck(!static_cast<bool>(loaded["projectReopenAvailable"]),"loading audio is not a project choice");
        auto admitted=writer.send(object({{"operation","project"},{"action","save"},
            {"path",archive.getFullPathName()},{"overwrite",false},{"projectName","Recent Project"}}));
        loadCheck(admitted["ok"]&&admitted["queued"],"recent save admitted");
        auto saved=waitSave(writer,admitted,"recent save completes");
        loadCheck(saved["projectSaveState"].toString()=="saved","recent save completes");
        loadCheck(static_cast<bool>(saved["projectReopenAvailable"]),"successful save publishes reopen");
        loadCheck(saved["projectReopenFilename"].toString()==archive.getFileName(),
            "reopen reports the saved archive name");
        loadCheck(metadata.existsAsFile()&&metadata.getSize()>0
            &&metadata.getSize()<=aion::ProjectRecentStore::maxMetadataBytes,
            "recent metadata is a bounded file");
        const auto document=juce::JSON::parse(metadata.loadFileAsString());
        loadCheck(document["format"].toString()=="aion-project-recent","recent metadata format");
        loadCheck(static_cast<int>(document["version"])==1,"recent metadata version");
        loadCheck(document["path"].toString()==archive.getFullPathName(),"recent metadata path");
        auto failed=writer.send(object({{"operation","project"},{"action","save"},
            {"path",root.getChildFile("missing-dir/nope.aionp").getFullPathName()},{"overwrite",false}}));
        loadCheck(!failed["ok"],"failed save admission is refused");
        loadCheck(writer.snapshot()["projectReopenFilename"].toString()==archive.getFileName(),
            "failed save preserves the remembered choice");
    }

    // A fresh processor reads the persisted pointer; nothing loads at startup.
    {
        RecentHarness restarted(metadata,block);
        auto state=restarted.pump();
        loadCheck(static_cast<bool>(state["projectReopenAvailable"]),"restart reads the remembered path");
        loadCheck(static_cast<int>(state["tracks"][0]["length"])==0,
            "restart never auto-loads a project");
        auto reply=restarted.send(object({{"operation","project"},{"action","reopen"}}));
        loadCheck(reply["ok"]&&reply["queued"],"empty-session reopen admitted");
        state=waitOpen(restarted,reply,"empty-session reopen completes");
        loadCheck(state["projectOpenState"].toString()=="opened","reopen opens the saved archive");
        loadCheck(static_cast<int>(state["tracks"][0]["length"])==5,"reopen restores the stored take");
        loadCheck(state["projectName"].toString()=="Recent Project","reopen adopts the project name");
    }

    // GUI reuses the existing explicit filename confirmation for a nonempty
    // stopped session.
    {
        RecentHarness gui(metadata,block);
        gui.loadTake(take);
        auto reply=gui.send(object({{"operation","project"},{"action","reopen"},
            {"replace",true},{"gui",true}}));
        loadCheck(reply["ok"]&&reply["queued"],"GUI reopen admitted");
        auto awaiting=gui.waitFor([](const juce::var& value){
            return value["projectOpenState"].toString()=="awaitingReplace";
        },"GUI reopen waits for explicit confirmation");
        loadCheck(awaiting["projectOpenFilename"].toString()==archive.getFileName(),
            "GUI confirmation names the remembered archive");
        auto confirm=gui.send(object({{"operation","project"},{"action","confirmOpen"},
            {"requestId",awaiting["projectOpenRequest"]}}));
        loadCheck(confirm["ok"],"GUI reopen confirmation accepted");
        auto opened=waitOpen(gui,reply,"GUI reopen completes");
        loadCheck(opened["projectOpenState"].toString()=="opened","confirmed GUI reopen opens");
        loadCheck(static_cast<int>(opened["tracks"][0]["length"])==5,
            "confirmed GUI reopen restores the stored take");
    }

    // CLI replacement stays opt-in and does not borrow the GUI confirmation.
    {
        RecentHarness cli(metadata,block);
        cli.loadTake(take);
        auto refused=cli.send(object({{"operation","project"},{"action","reopen"}}));
        loadCheck(!refused["ok"]&&refused["error"].toString().containsIgnoreCase("replace"),
            "nonempty CLI reopen requires explicit opt-in");
        auto reply=cli.send(object({{"operation","project"},{"action","reopen"},{"replace",true}}));
        loadCheck(reply["ok"]&&reply["queued"],"CLI reopen --replace admitted");
        auto terminal=waitOpen(cli,reply,"CLI reopen completes");
        loadCheck(terminal["projectOpenState"].toString()=="opened",
            "CLI reopen --replace opens without a confirmation stage");
        loadCheck(static_cast<int>(terminal["tracks"][0]["length"])==5,"CLI reopen restores the take");
    }

    // A missing/moved archive fails clearly and preserves the live session.
    {
        auto gone=root.getChildFile("gone.aionp");
        loadCheck(archive.copyFileTo(gone),"moved-archive fixture copy");
        RecentHarness harness(metadata,block);
        loadCheck(harness.processor->rememberProjectRecentForTest(gone,10000),
            "moved archive becomes the remembered choice");
        loadCheck(harness.snapshot()["projectReopenFilename"].toString()==gone.getFileName(),
            "moved archive is published");
        harness.loadTake(take);
        const auto before=harness.pump();
        loadCheck(gone.deleteFile(),"moved archive fixture removal");
        auto reply=harness.send(object({{"operation","project"},{"action","reopen"},
            {"replace",true},{"gui",true}}));
        loadCheck(!reply["ok"]&&reply["error"].toString().containsIgnoreCase("exist"),
            "missing remembered archive fails clearly");
        const auto after=harness.pump();
        loadCheck(static_cast<int>(after["tracks"][0]["waveformId"])
            ==static_cast<int>(before["tracks"][0]["waveformId"]),
            "missing archive preserves the live clip identity");
        loadCheck(after["projectName"].toString()==before["projectName"].toString(),
            "missing archive preserves the project name");
        loadCheck(static_cast<bool>(after["projectReopenAvailable"]),
            "missing archive remains remembered for retry after recovery");
    }

    // D2b35 explicit forget: a moved/deleted archive can be cleared, the live
    // session/archive are untouched, a restart stays cleared, and only a later
    // successful save/open may repopulate the one recent pointer.
    {
        const auto gone=root.getChildFile("gone.aionp");
        loadCheck(!gone.existsAsFile(),"forgotten archive is genuinely missing");
        RecentHarness forgotten(metadata,block);
        auto available=forgotten.pump();
        loadCheck(static_cast<bool>(available["projectReopenAvailable"]),
            "missing archive is available before forget");
        loadCheck(available["projectReopenFilename"].toString()==gone.getFileName(),
            "missing archive is named before forget");
        loadCheck(!available.getDynamicObject()->hasProperty("projectReopenForgetOk"),
            "no forget outcome is published before a forget");
        forgotten.loadTake(take);
        auto multiplied=forgotten.send(object({{"operation","loop"},{"track",0},
            {"action","multiply"},{"value",0}}));
        loadCheck(multiplied["ok"],"forget fixture history multiply admitted");
        const auto before=forgotten.waitFor([](const juce::var& value){
            return static_cast<int>(value["tracks"][0]["undoCount"])==1
                &&value["tracks"][0]["state"].toString()=="stopped";
        },"forget fixture history multiply completes");
        juce::MemoryBlock archiveBytes;
        loadCheck(archive.loadFileAsData(archiveBytes),"forget archive fixture readable");
        const auto archiveHash=projectTestSha256(std::span<const std::uint8_t>(
            static_cast<const std::uint8_t*>(archiveBytes.getData()),archiveBytes.getSize()));
        auto reply=forgotten.send(object({{"operation","project"},{"action","forget"}}));
        loadCheck(reply["ok"]&&static_cast<bool>(reply["forgotten"]),
            "missing archive can be forgotten");
        loadCheck(static_cast<bool>(forgotten.pump()["projectReopenForgetOk"]),
            "forget reply carries the published success");
        const auto cleared=forgotten.pump();
        loadCheck(!static_cast<bool>(cleared["projectReopenAvailable"]),
            "forget removes reopen availability");
        loadCheck(static_cast<bool>(cleared["projectReopenForgetOk"]),
            "snapshot reports successful forget");
        loadCheck(cleared["projectReopenForgetStatus"].toString().containsIgnoreCase("forgot"),
            "snapshot reports the forget outcome");
        loadCheck(static_cast<int>(cleared["generation"])==static_cast<int>(before["generation"])
            &&cleared["projectName"].toString()==before["projectName"].toString()
            &&static_cast<int>(cleared["tracks"][0]["length"])==static_cast<int>(before["tracks"][0]["length"])
            &&static_cast<int>(cleared["tracks"][0]["waveformId"])==static_cast<int>(before["tracks"][0]["waveformId"])
            &&cleared["tracks"][0]["name"].toString()==before["tracks"][0]["name"].toString()
            &&static_cast<int>(cleared["tracks"][0]["undoCount"])==static_cast<int>(before["tracks"][0]["undoCount"])
            &&static_cast<int>(cleared["tracks"][0]["redoCount"])==static_cast<int>(before["tracks"][0]["redoCount"]),
            "forget leaves the live session, PCM and history unchanged");
        loadCheck(metadata.existsAsFile()&&metadata.getSize()>0
            &&metadata.getSize()<=aion::ProjectRecentStore::maxMetadataBytes,
            "forget keeps bounded metadata");
        const auto document=juce::JSON::parse(metadata.loadFileAsString());
        loadCheck(document["format"].toString()=="aion-project-recent"
            &&static_cast<int>(document["version"])==1
            &&document["path"].toString().isEmpty(),
            "forget writes an empty versioned choice");
        juce::MemoryBlock afterArchiveBytes;
        loadCheck(archive.loadFileAsData(afterArchiveBytes),"forgotten archive remains readable");
        loadCheck(projectTestSha256(std::span<const std::uint8_t>(
            static_cast<const std::uint8_t*>(afterArchiveBytes.getData()),afterArchiveBytes.getSize()))
            ==archiveHash,"forget never mutates the archive");
        auto refused=forgotten.send(object({{"operation","project"},{"action","reopen"}}));
        loadCheck(!refused["ok"]&&refused["error"].toString().containsIgnoreCase("recent"),
            "reopen is refused after forget");
        RecentHarness restarted(metadata,block);
        auto restartedState=restarted.pump();
        loadCheck(!static_cast<bool>(restartedState["projectReopenAvailable"]),
            "restart stays cleared after forget");
        loadCheck(static_cast<int>(restartedState["tracks"][0]["length"])==0,
            "restart still never auto-loads a project");
        loadCheck(static_cast<int>(restartedState["tracks"][0]["undoCount"])==0,
            "restart after forget starts with no history");
        restarted.loadTake(take);
        const auto afterForgetArchive=root.getChildFile("after-forget.aionp");
        auto admitted=restarted.send(object({{"operation","project"},{"action","save"},
            {"path",afterForgetArchive.getFullPathName()},{"overwrite",false},
            {"projectName","After Forget"}}));
        loadCheck(admitted["ok"]&&admitted["queued"],"save after forget admitted");
        auto saved=waitSave(restarted,admitted,"save after forget completes");
        loadCheck(saved["projectSaveState"].toString()=="saved","save after forget completes");
        loadCheck(static_cast<bool>(saved["projectReopenAvailable"]),
            "successful save repopulates reopen after forget");
        loadCheck(saved["projectReopenFilename"].toString()==afterForgetArchive.getFileName(),
            "repopulated reopen names the new archive");
        RecentHarness reopened(metadata,block);
        auto reopenedState=reopened.pump();
        loadCheck(static_cast<bool>(reopenedState["projectReopenAvailable"]),
            "restart reads the repopulated choice");
        auto reopenReply=reopened.send(object({{"operation","project"},{"action","reopen"}}));
        loadCheck(reopenReply["ok"]&&reopenReply["queued"],"fresh reopen after forget admitted");
        auto opened=waitOpen(reopened,reopenReply,"fresh reopen after forget completes");
        loadCheck(opened["projectOpenState"].toString()=="opened",
            "fresh reopen after forget opens the new archive");
        loadCheck(static_cast<int>(opened["tracks"][0]["length"])==5,
            "fresh reopen after forget restores the take");
    }

    // Corrupt metadata is a safe "unknown"; a later successful save repairs it.
    {
        const auto corrupt=root.getChildFile("corrupt-recent.json");
        loadCheck(corrupt.replaceWithText("{not valid json"),"corrupt metadata fixture");
        RecentHarness harness(corrupt,block);
        loadCheck(!static_cast<bool>(harness.pump()["projectReopenAvailable"]),"corrupt metadata is ignored");
        const auto repaired=root.getChildFile("repaired.aionp");
        auto admitted=harness.send(object({{"operation","project"},{"action","save"},
            {"path",repaired.getFullPathName()},{"overwrite",false}}));
        loadCheck(admitted["ok"]&&admitted["queued"],"save after corrupt metadata admitted");
        auto saved=waitSave(harness,admitted,"save after corrupt metadata completes");
        loadCheck(saved["projectSaveState"].toString()=="saved","corrupt metadata never blocks a save");
        loadCheck(static_cast<bool>(harness.pump()["projectReopenAvailable"]),"repaired save publishes reopen");
        loadCheck(corrupt.loadFileAsString().contains("aion-project-recent"),
            "successful save replaces corrupt metadata atomically");
        // Forget must also repair an unreadable document into the safe empty form.
        loadCheck(corrupt.replaceWithText("{not valid json"),"corrupt metadata forget fixture");
        RecentHarness corruptAgain(corrupt,block);
        loadCheck(!static_cast<bool>(corruptAgain.pump()["projectReopenAvailable"]),
            "corrupt metadata stays no-recent before forget");
        auto corruptForget=corruptAgain.send(object({{"operation","project"},{"action","forget"}}));
        loadCheck(corruptForget["ok"]&&static_cast<bool>(corruptForget["forgotten"]),
            "forget repairs corrupt metadata safely");
        auto corruptCleared=corruptAgain.pump();
        loadCheck(!static_cast<bool>(corruptCleared["projectReopenAvailable"])
            &&static_cast<bool>(corruptCleared["projectReopenForgetOk"]),
            "corrupt forget reports a safe no-recent snapshot");
        loadCheck(corrupt.loadFileAsString().contains("aion-project-recent"),
            "corrupt forget writes the bounded versioned document");
        RecentHarness corruptRestarted(corrupt,block);
        loadCheck(!static_cast<bool>(corruptRestarted.pump()["projectReopenAvailable"]),
            "corrupt forget stays cleared across restart");
    }

    // Unwritable metadata must not fail the archive or the current session.
    {
        const auto blocker=root.getChildFile("metadata-blocker");
        loadCheck(blocker.replaceWithText("not a directory"),"metadata blocker fixture");
        const auto unwritable=blocker.getChildFile("recent.json");
        RecentHarness harness(unwritable,block);
        const auto target=root.getChildFile("unwritable-metadata.aionp");
        auto admitted=harness.send(object({{"operation","project"},{"action","save"},
            {"path",target.getFullPathName()},{"overwrite",false}}));
        loadCheck(admitted["ok"]&&admitted["queued"],"save with unwritable metadata admitted");
        auto saved=waitSave(harness,admitted,"save with unwritable metadata completes");
        loadCheck(saved["projectSaveState"].toString()=="saved","unwritable metadata never blocks a save");
        loadCheck(target.existsAsFile()&&target.getSize()>0,"archive is complete despite metadata failure");
        loadCheck(static_cast<bool>(harness.pump()["projectReopenAvailable"]),
            "current session keeps the successful choice in memory");
        RecentHarness restarted(unwritable,block);
        loadCheck(!static_cast<bool>(restarted.pump()["projectReopenAvailable"]),
            "unwritable metadata restarts as unknown, not corrupt");
        // An unwritable document cannot be cleared on disk, but the request must
        // report that honestly and still retire the in-memory choice safely.
        auto forgetReply=harness.send(object({{"operation","project"},{"action","forget"}}));
        loadCheck(!forgetReply["ok"],"unwritable metadata reports forget failure");
        auto failedForget=harness.pump();
        loadCheck(!static_cast<bool>(failedForget["projectReopenAvailable"]),
            "failed forget still clears the current session choice");
        loadCheck(!static_cast<bool>(failedForget["projectReopenForgetOk"]),
            "snapshot reports failed forget");
        loadCheck(failedForget["projectReopenForgetStatus"].toString().containsIgnoreCase("could not"),
            "failed forget reports a bounded status");
        loadCheck(target.existsAsFile()&&target.getSize()>0,
            "failed forget preserves the archive");
        RecentHarness afterFailedForget(unwritable,block);
        loadCheck(!static_cast<bool>(afterFailedForget.pump()["projectReopenAvailable"]),
            "unwritable metadata restarts safely after failed forget");
    }

    // Read-only existing recent-project metadata is replaced transactionally with
    // exact valid updated JSON; write/publication failures restore the previous
    // read-only file, and cleanup recovery names any surviving backup.
    {
        const auto readonlyDir=root.getChildFile("recent-readonly-settings");
        loadCheck(readonlyDir.createDirectory().wasOk(),"readonly recent fixture directory");
        const auto readonlyMeta=readonlyDir.getChildFile("recent.json");
        const auto oldArchive=root.getChildFile("readonly-old.aionp");
        const auto newArchive=root.getChildFile("readonly-new.aionp");
        const auto expectedRecent=[&](const juce::String& chosen){
            auto* document=new juce::DynamicObject();
            document->setProperty("format","aion-project-recent");
            document->setProperty("version",1);
            document->setProperty("path",chosen);
            return juce::JSON::toString(juce::var(document),false);
        };
        const auto noSettingsLeftovers=[&]{
            return readonlyDir.findChildFiles(juce::File::findFiles,false,"*_temp*").isEmpty()
                &&readonlyDir.findChildFiles(juce::File::findFiles,false,"*aion-backup*").isEmpty()
                &&readonlyDir.getNumberOfChildFiles(juce::File::findFiles)==1;
        };
        RecentHarness readonlyHarness(readonlyMeta,block);
        loadCheck(readonlyHarness.processor->rememberProjectRecentForTest(oldArchive,2000),
            "readonly recent initial remember");
        loadCheck(readonlyMeta.loadFileAsString()==expectedRecent(oldArchive.getFullPathName()),
            "recent metadata initial exact JSON");
        loadCheck(readonlyMeta.setReadOnly(true),"readonly recent metadata marked read-only");
        // Read-only overwrite publishes exact new JSON and cleans up.
        loadCheck(readonlyHarness.processor->rememberProjectRecentForTest(newArchive,2001),
            "readonly recent update admitted");
        loadCheck(readonlyMeta.loadFileAsString()==expectedRecent(newArchive.getFullPathName())
            &&readonlyMeta.hasWriteAccess()&&noSettingsLeftovers(),
            "read-only recent metadata overwrite writes exact valid updated JSON and cleans up");
        // A write failure restores/preserves the read-only previous file and
        // reports failure through the existing forget error path.
        loadCheck(readonlyMeta.setReadOnly(true),"recent write failure target read-only");
        const auto writeFailureBefore=readonlyMeta.loadFileAsString();
        readonlyHarness.processor->injectProjectRecentFailureForTest(
            aion::ProjectRecentStore::InjectedFailure::write);
        auto writeFailedForget=readonlyHarness.send(object({{"operation","project"},{"action","forget"}}));
        loadCheck(!writeFailedForget["ok"]
            &&writeFailedForget["error"].toString().containsIgnoreCase("could not")
            &&readonlyMeta.loadFileAsString()==writeFailureBefore
            &&!readonlyMeta.hasWriteAccess()&&noSettingsLeftovers(),
            "recent metadata write failure preserves previous read-only file and reports failure");
        loadCheck(readonlyHarness.processor->rememberProjectRecentForTest(oldArchive,2002)
            &&readonlyMeta.loadFileAsString()==expectedRecent(oldArchive.getFullPathName()),
            "recent metadata recovers by overwriting the read-only target");
        // A publication failure after staging restores the previous read-only
        // metadata and leaves no temporary or backup; forget reports the error.
        loadCheck(readonlyMeta.setReadOnly(true),"recent publication failure target read-only");
        const auto publicationBefore=readonlyMeta.loadFileAsString();
        readonlyHarness.processor->injectProjectRecentFailureForTest(
            aion::ProjectRecentStore::InjectedFailure::publication);
        loadCheck(readonlyHarness.processor->rememberProjectRecentForTest(newArchive,2003)
            &&readonlyMeta.loadFileAsString()==publicationBefore
            &&!readonlyMeta.hasWriteAccess()&&noSettingsLeftovers(),
            "recent metadata publication failure restores previous read-only file");
        readonlyHarness.processor->injectProjectRecentFailureForTest(
            aion::ProjectRecentStore::InjectedFailure::publication);
        auto publicationFailedForget=readonlyHarness.send(object({{"operation","project"},{"action","forget"}}));
        loadCheck(!publicationFailedForget["ok"]
            &&publicationFailedForget["error"].toString().containsIgnoreCase("could not")
            &&readonlyMeta.loadFileAsString()==publicationBefore
            &&!readonlyMeta.hasWriteAccess()&&noSettingsLeftovers(),
            "recent metadata publication failure via forget reports failure and preserves previous file");
        // A post-publication backup cleanup failure keeps the exact new JSON and
        // reports explicit recovery naming the surviving read-only backup.
        loadCheck(readonlyHarness.processor->rememberProjectRecentForTest(newArchive,2004)
            &&readonlyMeta.loadFileAsString()==expectedRecent(newArchive.getFullPathName())
            &&readonlyMeta.setReadOnly(true),"recent cleanup failure target read-only");
        const auto cleanupPrevious=readonlyMeta.loadFileAsString();
        readonlyHarness.processor->injectProjectRecentFailureForTest(
            aion::ProjectRecentStore::InjectedFailure::backupCleanup);
        auto cleanupForget=readonlyHarness.send(object({{"operation","project"},{"action","forget"}}));
        const auto cleanupStatus=readonlyHarness.pump();
        const auto recentBackups=readonlyDir.findChildFiles(juce::File::findFiles,false,
            "recent.json.aion-backup*");
        loadCheck(cleanupForget["ok"]&&static_cast<bool>(cleanupForget["forgotten"])
            &&cleanupForget["warning"].toString().containsIgnoreCase("backup cleanup recovery")
            &&cleanupForget["warning"].toString().containsIgnoreCase("backup")
            &&cleanupStatus["projectReopenForgetStatus"].toString().containsIgnoreCase("backup cleanup recovery")
            &&!static_cast<bool>(cleanupStatus["projectReopenAvailable"]),
            "recent metadata backup cleanup failure reports explicit recovery status");
        loadCheck(readonlyMeta.loadFileAsString()==expectedRecent(juce::String{})
            &&readonlyDir.findChildFiles(juce::File::findFiles,false,"*_temp*").isEmpty()
            &&recentBackups.size()==1
            &&cleanupStatus["projectReopenForgetStatus"].toString().contains(recentBackups[0].getFileName())
            &&recentBackups[0].loadFileAsString()==cleanupPrevious,
            "recent metadata cleanup failure keeps exact published JSON and names surviving backup");
        if(recentBackups.size()==1){
            (void)recentBackups[0].setReadOnly(false);
            loadCheck(recentBackups[0].deleteFile()&&noSettingsLeftovers(),
                "recent metadata cleanup failure fixture cleanup");
        }
        // Remember path also reports cleanup recovery by name and leaves only
        // the exact updated metadata after fixture cleanup.
        loadCheck(readonlyHarness.processor->rememberProjectRecentForTest(oldArchive,2005)
            &&readonlyMeta.setReadOnly(true),"recent remember cleanup fixture");
        const auto rememberCleanupPrevious=readonlyMeta.loadFileAsString();
        readonlyHarness.processor->injectProjectRecentFailureForTest(
            aion::ProjectRecentStore::InjectedFailure::backupCleanup);
        loadCheck(readonlyHarness.processor->rememberProjectRecentForTest(newArchive,2006),
            "recent remember cleanup update admitted");
        const auto rememberBackups=readonlyDir.findChildFiles(juce::File::findFiles,false,
            "recent.json.aion-backup*");
        const auto rememberWarning=readonlyHarness.processor->projectRecentWarningForTest();
        loadCheck(readonlyMeta.loadFileAsString()==expectedRecent(newArchive.getFullPathName())
            &&rememberBackups.size()==1
            &&rememberWarning.containsIgnoreCase("backup cleanup recovery")
            &&rememberWarning.contains(rememberBackups[0].getFileName())
            &&readonlyDir.findChildFiles(juce::File::findFiles,false,"*_temp*").isEmpty(),
            "recent remember cleanup failure keeps exact JSON and names surviving backup");
        if(rememberBackups.size()==1){
            loadCheck(rememberBackups[0].loadFileAsString()==rememberCleanupPrevious,
                "recent remember cleanup failure leaves staged previous metadata");
            (void)rememberBackups[0].setReadOnly(false);
            loadCheck(rememberBackups[0].deleteFile()&&noSettingsLeftovers(),
                "recent remember cleanup failure fixture cleanup");
        }
    }

    // Admission identity orders completions: a late older result is refused.
    {
        RecentHarness harness(projectRecentTestFile("ordering"),block);
        const auto older=root.getChildFile("order-older.aionp");
        const auto newer=root.getChildFile("order-newer.aionp");
        loadCheck(harness.processor->rememberProjectRecentForTest(older,10),
            "first admitted completion is accepted");
        loadCheck(harness.processor->rememberProjectRecentForTest(newer,11),
            "newer admitted completion is accepted");
        loadCheck(!harness.processor->rememberProjectRecentForTest(older,10),
            "late older completion cannot replace a newer choice");
        loadCheck(harness.processor->projectRecentPathForTest()==newer.getFullPathName(),
            "newer successful choice is preserved");
        loadCheck(harness.processor->rememberProjectRecentForTest(older,12),
            "a genuinely newer completion is accepted");
        loadCheck(harness.processor->projectRecentPathForTest()==older.getFullPathName(),
            "newest admitted intent wins");
    }

    root.deleteRecursively();
    deleteProjectTestRecoveryDirectories();
    std::cout<<"PASS project recent/reopen "<<block
        <<": isolated bounded atomic metadata, successful save/open only, restart read, no startup autoload, failed/cancelled work ignored, corrupt/unwritable recovery, stale completion ordering, missing-archive preservation, explicit forget with empty versioned metadata/restart clear/later-save repopulation and shared GUI confirmation/CLI opt-in guards, zero callback allocation\n";
    return 0;
}
void legacyImportProcessorTests(int block){
    const auto importRoot=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-legacy-import-"+juce::Uuid().toString());
    loadCheck(importRoot.createDirectory().wasOk(),"legacy import fixture directory");
    const auto recentMetadata=importRoot.getChildFile("recent-legacy.json");
    const auto recoveryDirectory=importRoot.getChildFile("recovery-legacy");
    auto processor=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
        AionProcessor::OutputLatencyReader{},nullptr,nullptr,recentMetadata,recoveryDirectory);
    requireIsolatedProjectRecovery(*processor,importRoot,"legacy import recovery path is isolated");
    processor->setPlayConfigDetails(2,2,44100,block);
    processor->prepareToPlay(44100,block);
    juce::AudioBuffer<float> audio(2,block);
    juce::MidiBuffer midi;midi.ensureSize(2048);
    auto snapshot=[&]{return processor->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
    auto pump=[&]{audio.clear();midi.clear();processor->processBlock(audio,midi);return snapshot();};
    auto post=[&](juce::var request){
        auto* value=request.getDynamicObject();loadCheck(value!=nullptr,"legacy import request object");
        if(!value->hasProperty("generation"))value->setProperty("generation",snapshot()["generation"]);
        if(!value->hasProperty("expiresAt"))
            value->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return processor->request({request});
    };
    const auto fileBytes=[](const juce::File& file){
        juce::MemoryBlock data;if(file.existsAsFile())file.loadFileAsData(data);return data;
    };
    const auto recoveryArchive=juce::File(processor->projectRecoveryPathForTest());
    loadCheck(pump()["audioReady"],"legacy import audio prepared");

    // One bar of 4/4 at 120 BPM is exactly 88200 frames at 44100 Hz (2 s), so
    // the imported stereo clip has the same duration as the dynamic sync grid
    // and a project-tempo change has an exact expected playback ratio. The mono
    // clip keeps a positive legacy originalBpm and dynamicRecorded to prove
    // those per-loop values survive the import unchanged.
    constexpr std::uint32_t frames=88200;
    std::vector<std::int16_t> monoSamples,stereoSamples;
    monoSamples.reserve(frames);stereoSamples.reserve(frames*2);
    for(std::uint32_t frame=0;frame<frames;++frame){
        const auto value=static_cast<std::int16_t>(
            static_cast<int>((frame*977u)%20000u)-10000);
        monoSamples.push_back(value);
        stereoSamples.push_back(value);
        stereoSamples.push_back(static_cast<std::int16_t>(-value));
    }
    const auto monoWav=wav(1,44100,monoSamples);
    const auto stereoWav=wav(2,44100,stereoSamples);
    const auto monoBase64=juce::Base64::toBase64(monoWav.data(),monoWav.size());
    const auto stereoBase64=juce::Base64::toBase64(stereoWav.data(),stereoWav.size());
    const auto legacyDocument=juce::String(R"JSON({
 "projectName":"Legacy Native Import","bpm":120,
 "timeSig":{"num":4,"den":4},"bars":1,"syncEnabled":true,"syncMode":"dynamic",
 "countIn":{"visual":true,"audio":false},"metronomeVolume":0.25,
 "masterMixVolume":1.25,"autoPlayAfterRecord":false,
 "loops":[
  {"id":0,"name":"Mono","state":"stopped","duration":2.0,"volume":0.25,
   "muted":true,"pan":7,"playbackRate":0.5,"feedback":0.4,"startDelay":0.25,
   "originalBpm":98.5,"dynamicRecorded":true,"audioWavBase64":"@MONO@"},
  {"id":19,"name":"Stereo","state":"stopped","duration":2.0,"volume":1.5,
   "muted":false,"pan":2,"playbackRate":1.0,"feedback":0.9,"startDelay":0,
   "originalBpm":0,"dynamicRecorded":false,"audioWavBase64":"@STEREO@"}
 ]})JSON").replace("@MONO@",monoBase64).replace("@STEREO@",stereoBase64);
    const auto legacyFile=importRoot.getChildFile("legacy.alp");
    loadCheck(legacyFile.replaceWithText(legacyDocument),"legacy .alp fixture write");
    juce::File cliScript(juce::String(__FILE__));
    cliScript=cliScript.getParentDirectory().getParentDirectory().getChildFile("tools/aion.py");
    if(!cliScript.existsAsFile())
        cliScript=juce::File::getCurrentWorkingDirectory().getChildFile("tools/aion.py");
    loadCheck(cliScript.existsAsFile(),"tools/aion.py present for legacy import");
    auto runImport=[&](const juce::File& source,const juce::File& destination,bool overwrite,int& exitCode){
        juce::ChildProcess child;
        juce::StringArray arguments{AION_CLI_PYTHON,cliScript.getFullPathName(),
            "project","import-legacy","--path",source.getFullPathName(),
            "--output",destination.getFullPathName()};
        if(overwrite)arguments.add("--overwrite");
        loadCheck(child.start(arguments),"legacy import CLI starts");
        loadCheck(child.waitForProcessToFinish(120000),"legacy import CLI finishes");
        const auto output=child.readAllProcessOutput();
        exitCode=static_cast<int>(child.getExitCode());
        return output;
    };
    const auto archive=importRoot.getChildFile("legacy.aionp");
    auto recentBefore=fileBytes(recentMetadata);
    auto recoveryBefore=fileBytes(recoveryArchive);
    int exitCode=0;
    auto output=runImport(legacyFile,archive,false,exitCode);
    if(exitCode!=0)std::cerr<<output.toRawUTF8()<<'\n';
    loadCheck(exitCode==0,"legacy import CLI acceptance");
    loadCheck(fileBytes(recentMetadata)==recentBefore&&fileBytes(recoveryArchive)==recoveryBefore,
        "successful legacy import leaves recent/recovery untouched");
    const auto importReply=juce::JSON::parse(output);
    loadCheck(static_cast<bool>(importReply["ok"])
        &&importReply["command"].toString()=="project import-legacy","legacy import identity");
    loadCheck(importReply["projectName"].toString()=="Legacy Native Import","legacy import project name");
    loadCheck(static_cast<int>(importReply["sampleRate"])==44100,"legacy import sample rate");
    loadCheck(importReply["loops"].getArray()!=nullptr
        &&importReply["loops"].getArray()->size()==2,"legacy import reports both loops");

    // The actual native reader validates the generated archive before any open.
    auto inspectReply=post(object({{"operation","project"},{"action","inspect"},
        {"path",archive.getFullPathName()}}));
    loadCheck(inspectReply["ok"]&&inspectReply["queued"],"legacy archive inspect admitted");
    const auto inspectRequest=static_cast<int>(inspectReply["requestId"]);
    juce::var state;
    for(unsigned n=0;n<12000;++n){
        state=pump();
        if(static_cast<int>(state["projectInspectRequest"])==inspectRequest
            &&!static_cast<bool>(state["projectInspectBusy"]))break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    loadCheck(state["projectInspectState"].toString()=="validated",
        (juce::String("legacy archive inspect: ")+state["projectInspectStatus"].toString()).toRawUTF8());
    const auto summary=state["projectInspectSummary"];
    loadCheck(summary.isObject(),"legacy inspect summary object");
    loadCheck(summary["projectName"].toString()=="Legacy Native Import","legacy inspect project name");
    loadCheck(std::abs(static_cast<double>(summary["sampleRate"])-44100.0)<1e-9,
        "legacy inspect sample rate");
    loadCheck(static_cast<int>(summary["trackCount"])==20,"legacy inspect 20 tracks");
    loadCheck(static_cast<int>(summary["presentTracks"])==2,"legacy inspect two present tracks");
    loadCheck(static_cast<int>(summary["tracks"][0]["id"])==0
        &&static_cast<int>(summary["tracks"][19]["id"])==19,
        "legacy inspect stable ordered native track IDs");
    loadCheck(!static_cast<bool>(summary["tracks"][1]["present"]),
        "legacy inspect leaves unlisted native tracks empty");
    loadCheck(static_cast<int>(summary["tracks"][0]["length"])==static_cast<int>(frames),
        "legacy inspect mono frame count");
    loadCheck(static_cast<int>(summary["tracks"][0]["sourceChannels"])==1,
        "legacy inspect mono channels");
    loadCheck(static_cast<int>(summary["tracks"][19]["length"])==static_cast<int>(frames),
        "legacy inspect stereo frame count");
    loadCheck(static_cast<int>(summary["tracks"][19]["sourceChannels"])==2,
        "legacy inspect stereo channels");
    std::vector<float> monoPcm,stereoLeft,stereoRight;
    monoPcm.reserve(monoSamples.size());
    stereoLeft.reserve(frames);stereoRight.reserve(frames);
    for(const auto value:monoSamples)monoPcm.push_back(static_cast<float>(value/32768.0));
    for(std::size_t frame=0;frame<frames;++frame){
        stereoLeft.push_back(static_cast<float>(stereoSamples[frame*2]/32768.0));
        stereoRight.push_back(static_cast<float>(stereoSamples[frame*2+1]/32768.0));
    }
    loadCheck(summary["tracks"][0]["pcmSha256"].toString()
        ==juce::String(projectTestPcmSha256(monoPcm,{})),"legacy inspect mono PCM bits are exact");
    loadCheck(summary["tracks"][19]["pcmSha256"].toString()
        ==juce::String(projectTestPcmSha256(stereoLeft,stereoRight)),
        "legacy inspect stereo PCM bits are exact");

    // Open into an isolated idle processor at the archive's exact sample rate.
    auto openReply=post(object({{"operation","project"},{"action","open"},
        {"path",archive.getFullPathName()}}));
    loadCheck(openReply["ok"]&&openReply["queued"],"legacy archive open admitted");
    const auto openRequest=static_cast<int>(openReply["requestId"]);
    for(unsigned n=0;n<20000;++n){
        state=pump();
        if(static_cast<int>(state["projectOpenRequest"])==openRequest
            &&!static_cast<bool>(state["projectOpenBusy"]))break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    loadCheck(state["projectOpenState"].toString()=="opened",
        (juce::String("legacy archive open: ")+state["projectOpenStatus"].toString()).toRawUTF8());
    loadCheck(std::abs(static_cast<double>(state["sampleRate"])-44100.0)<1e-9,
        "legacy open sample rate");
    loadCheck(std::abs(static_cast<double>(state["masterGain"])-1.25)<1e-6,
        "legacy open master gain");
    loadCheck(static_cast<int>(state["syncMode"])==2,"legacy open dynamic sync mode");
    loadCheck(std::abs(static_cast<double>(state["syncBpm"])-120.0)<1e-9,"legacy open tempo");
    loadCheck(static_cast<int>(state["syncBars"])==1,"legacy open bars");
    loadCheck(static_cast<int>(state["syncNum"])==4&&static_cast<int>(state["syncDen"])==4,
        "legacy open time signature");
    loadCheck(static_cast<bool>(state["countInVisual"])&&!static_cast<bool>(state["countInAudio"]),
        "legacy open count-in flags");
    loadCheck(std::abs(static_cast<double>(state["metronomeVolume"])-0.25)<1e-6,
        "legacy open metronome volume");
    loadCheck(!static_cast<bool>(state["metronomeEnabled"]),"legacy open metronome disabled");
    loadCheck(!static_cast<bool>(state["autoPlayAfterRecord"]),"legacy open auto-play off");
    loadCheck(!static_cast<bool>(state["inputMonitor"]),"legacy open input monitor off");
    const auto monoView=state["tracks"][0];
    loadCheck(monoView["name"].toString()=="Mono","legacy open mono name");
    loadCheck(static_cast<int>(monoView["length"])==static_cast<int>(frames),"legacy open mono length");
    loadCheck(static_cast<int>(monoView["sourceChannels"])==1,"legacy open mono channels");
    loadCheck(std::abs(static_cast<double>(monoView["volume"])-0.25)<1e-6,"legacy open mono volume");
    loadCheck(std::abs(static_cast<double>(monoView["pan"])-7.0)<1e-6,"legacy open mono pan");
    loadCheck(static_cast<bool>(monoView["muted"]),"legacy open mono muted");
    loadCheck(std::abs(static_cast<double>(monoView["feedback"])-0.4)<1e-6,"legacy open mono feedback");
    loadCheck(std::abs(static_cast<double>(monoView["playbackRate"])-0.5)<1e-6,
        "legacy open mono playback rate");
    loadCheck(std::abs(static_cast<double>(monoView["startDelay"])-0.25)<1e-9,
        "legacy open mono start delay");
    loadCheck(static_cast<bool>(monoView["dynamicRecorded"]),"legacy open mono dynamic flag");
    const auto stereoView=state["tracks"][19];
    loadCheck(stereoView["name"].toString()=="Stereo","legacy open stereo name");
    loadCheck(static_cast<int>(stereoView["length"])==static_cast<int>(frames),
        "legacy open stereo length");
    loadCheck(static_cast<int>(stereoView["sourceChannels"])==2,"legacy open stereo channels");
    loadCheck(std::abs(static_cast<double>(stereoView["volume"])-1.5)<1e-6,"legacy open stereo volume");
    loadCheck(std::abs(static_cast<double>(stereoView["pan"])-2.0)<1e-6,"legacy open stereo pan");
    loadCheck(!static_cast<bool>(stereoView["muted"]),"legacy open stereo unmuted");
    loadCheck(std::abs(static_cast<double>(stereoView["feedback"])-0.9)<1e-6,
        "legacy open stereo feedback");
    loadCheck(std::abs(static_cast<double>(stereoView["playbackRate"])-1.0)<1e-6,
        "legacy open stereo playback rate");
    loadCheck(std::abs(static_cast<double>(stereoView["startDelay"]))<1e-9,
        "legacy open stereo start delay");
    loadCheck(!static_cast<bool>(stereoView["dynamicRecorded"]),
        "legacy open stereo dynamic flag");

    // A native save round trip proves the open adopted the exact per-loop
    // originalBpm values (the live snapshot does not publish that field).
    const auto roundtrip=importRoot.getChildFile("roundtrip.aionp");
    auto saveReply=post(object({{"operation","project"},{"action","save"},
        {"path",roundtrip.getFullPathName()},{"overwrite",false},
        {"projectName","Legacy Native Import"}}));
    loadCheck(saveReply["ok"]&&saveReply["queued"],"legacy roundtrip save admitted");
    const auto saveRequest=static_cast<int>(saveReply["requestId"]);
    for(unsigned n=0;n<12000;++n){
        state=pump();
        if(static_cast<int>(state["projectSaveRequest"])==saveRequest
            &&!static_cast<bool>(state["projectSaveBusy"]))break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    loadCheck(state["projectSaveState"].toString()=="saved",
        (juce::String("legacy roundtrip save: ")+state["projectSaveStatus"].toString()).toRawUTF8());
    {
        juce::ZipFile roundtripArchive(roundtrip);
        const auto manifestBytes=readArchiveEntry(roundtripArchive,"manifest.json");
        const auto manifest=juce::JSON::parse(juce::String::fromUTF8(
            reinterpret_cast<const char*>(manifestBytes.data()),
            static_cast<int>(manifestBytes.size())));
        loadCheck(std::abs(static_cast<double>(manifest["tracks"][0]["originalBpm"])-98.5)<1e-9,
            "legacy open preserves a positive per-loop originalBpm");
        loadCheck(std::abs(static_cast<double>(manifest["tracks"][19]["originalBpm"])-120.0)<1e-9,
            "missing/zero per-loop originalBpm falls back to the project tempo");
        loadCheck(manifest["tracks"][1]["originalBpm"].isVoid(),
            "an unlisted empty track keeps the default originalBpm");
    }

    // A later native BPM change proves the imported clip tempo-follows like the
    // reference restore instead of staying at its recorded rate.
    auto setTempo=[&](double bpm){
        auto reply=post(object({{"operation","setParameter"},{"id","syncBpm"},{"value",bpm}}));
        loadCheck(reply["ok"],"legacy tempo change admitted");
        juce::var current;
        for(unsigned n=0;n<4000;++n){
            current=pump();
            if(std::abs(static_cast<double>(current["syncBpm"])-bpm)<1e-9)break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loadCheck(std::abs(static_cast<double>(current["syncBpm"])-bpm)<1e-9,
            "legacy tempo change applied");
        return current;
    };
    const auto slow=setTempo(60.0);
    loadCheck(std::abs(static_cast<double>(slow["tracks"][19]["effectiveRate"])-0.5)<1e-6,
        "imported loop tempo-follows the project at 60 BPM");
    const auto fast=setTempo(240.0);
    loadCheck(std::abs(static_cast<double>(fast["tracks"][19]["effectiveRate"])-2.0)<1e-6,
        "imported loop tempo-follows the project at 240 BPM");

    // The native reader accepts only integer 8000..384000 Hz. Prove the low
    // boundary crosses the Python importer, native inspect and native open in
    // an isolated processor running at that exact rate. The CLI self-test
    // covers 384000 too: a second full native 384 kHz fixture would be heavy
    // and would not exercise a different boundary branch here.
    constexpr std::uint32_t boundaryFrames=40;
    std::vector<std::int16_t> boundarySamples;
    boundarySamples.reserve(boundaryFrames);
    for(std::uint32_t frame=0;frame<boundaryFrames;++frame)
        boundarySamples.push_back(static_cast<std::int16_t>(
            static_cast<int>((frame*977u)%20000u)-10000));
    const auto boundaryWav=wav(1,8000,boundarySamples);
    const auto boundaryBase64=juce::Base64::toBase64(boundaryWav.data(),boundaryWav.size());
    const auto boundaryDocument=juce::String(R"JSON({
 "projectName":"Legacy Boundary Import","bpm":120,
 "loops":[{"id":0,"name":"Boundary","state":"stopped","duration":0.005,
  "audioWavBase64":"@WAV@"}]})JSON").replace("@WAV@",boundaryBase64);
    const auto boundaryFile=importRoot.getChildFile("boundary-8000.alp");
    loadCheck(boundaryFile.replaceWithText(boundaryDocument),"8000 Hz legacy fixture write");
    const auto boundaryArchive=importRoot.getChildFile("boundary-8000.aionp");
    output=runImport(boundaryFile,boundaryArchive,false,exitCode);
    if(exitCode!=0)std::cerr<<output.toRawUTF8()<<'\n';
    loadCheck(exitCode==0,"8000 Hz boundary import acceptance");
    const auto boundaryReply=juce::JSON::parse(output);
    loadCheck(static_cast<int>(boundaryReply["sampleRate"])==8000,
        "8000 Hz boundary import sample rate");
    inspectReply=post(object({{"operation","project"},{"action","inspect"},
        {"path",boundaryArchive.getFullPathName()}}));
    loadCheck(inspectReply["ok"]&&inspectReply["queued"],
        "8000 Hz boundary archive inspect admitted");
    const auto boundaryInspectRequest=static_cast<int>(inspectReply["requestId"]);
    for(unsigned n=0;n<12000;++n){
        state=pump();
        if(static_cast<int>(state["projectInspectRequest"])==boundaryInspectRequest
            &&!static_cast<bool>(state["projectInspectBusy"]))break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    loadCheck(state["projectInspectState"].toString()=="validated",
        (juce::String("8000 Hz boundary inspect: ")
            +state["projectInspectStatus"].toString()).toRawUTF8());
    const auto boundarySummary=state["projectInspectSummary"];
    loadCheck(std::abs(static_cast<double>(boundarySummary["sampleRate"])-8000.0)<1e-9,
        "8000 Hz boundary inspect sample rate");
    loadCheck(static_cast<int>(boundarySummary["tracks"][0]["length"])
        ==static_cast<int>(boundaryFrames),"8000 Hz boundary inspect frame count");
    std::vector<float> boundaryPcm;
    boundaryPcm.reserve(boundarySamples.size());
    for(const auto value:boundarySamples)
        boundaryPcm.push_back(static_cast<float>(value/32768.0));
    loadCheck(boundarySummary["tracks"][0]["pcmSha256"].toString()
        ==juce::String(projectTestPcmSha256(boundaryPcm,{})),
        "8000 Hz boundary inspect PCM bits are exact");

    auto boundaryProcessor=std::make_unique<AionProcessor>(
        AionProcessor::ExportDestination{},AionProcessor::OutputLatencyReader{},
        nullptr,nullptr,importRoot.getChildFile("recent-boundary.json"),
        importRoot.getChildFile("recovery-boundary"));
    requireIsolatedProjectRecovery(*boundaryProcessor,importRoot,
        "8000 Hz boundary recovery path is isolated");
    boundaryProcessor->setPlayConfigDetails(2,2,8000,block);
    boundaryProcessor->prepareToPlay(8000,block);
    juce::AudioBuffer<float> boundaryAudio(2,block);
    juce::MidiBuffer boundaryMidi;boundaryMidi.ensureSize(2048);
    auto boundarySnapshot=[&]{return boundaryProcessor->request(
        {juce::JSON::parse(R"({"operation":"snapshot"})")});};
    auto boundaryPump=[&]{boundaryAudio.clear();boundaryMidi.clear();
        boundaryProcessor->processBlock(boundaryAudio,boundaryMidi);
        return boundarySnapshot();};
    auto boundaryPost=[&](juce::var request){
        auto* value=request.getDynamicObject();
        loadCheck(value!=nullptr,"8000 Hz boundary request object");
        if(!value->hasProperty("generation"))
            value->setProperty("generation",boundarySnapshot()["generation"]);
        if(!value->hasProperty("expiresAt"))
            value->setProperty("expiresAt",
                static_cast<double>(juce::Time::currentTimeMillis()+4000));
        return boundaryProcessor->request({request});
    };
    loadCheck(boundaryPump()["audioReady"],"8000 Hz boundary audio prepared");
    auto boundaryOpen=boundaryPost(object({{"operation","project"},{"action","open"},
        {"path",boundaryArchive.getFullPathName()}}));
    loadCheck(boundaryOpen["ok"]&&boundaryOpen["queued"],
        "8000 Hz boundary archive open admitted");
    const auto boundaryOpenRequest=static_cast<int>(boundaryOpen["requestId"]);
    juce::var boundaryState;
    for(unsigned n=0;n<20000;++n){
        boundaryState=boundaryPump();
        if(static_cast<int>(boundaryState["projectOpenRequest"])==boundaryOpenRequest
            &&!static_cast<bool>(boundaryState["projectOpenBusy"]))break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    loadCheck(boundaryState["projectOpenState"].toString()=="opened",
        (juce::String("8000 Hz boundary open: ")
            +boundaryState["projectOpenStatus"].toString()).toRawUTF8());
    loadCheck(std::abs(static_cast<double>(boundaryState["sampleRate"])-8000.0)<1e-9,
        "8000 Hz boundary open sample rate");
    loadCheck(boundaryState["tracks"][0]["name"].toString()=="Boundary",
        "8000 Hz boundary open name");
    loadCheck(static_cast<int>(boundaryState["tracks"][0]["length"])
        ==static_cast<int>(boundaryFrames),"8000 Hz boundary open frame count");
    boundaryProcessor.reset();

    // Refusals are atomic: the destination, the live session, the recent pointer
    // and the recovery archive are byte/identity unchanged.
    const auto liveBefore=pump();
    const auto refusedFile=importRoot.getChildFile("refused.alp");
    const auto refusedDocument=juce::String(R"JSON({
 "projectName":"Legacy Native Import","bpm":120,
 "timeSig":{"num":4,"den":4},"bars":1,"syncEnabled":true,"syncMode":"dynamic",
 "loops":[{"id":0,"name":"Mono","state":"stopped","volume":3,
  "audioWavBase64":"@MONO@"}]})JSON").replace("@MONO@",monoBase64);
    loadCheck(refusedFile.replaceWithText(refusedDocument),"refused legacy fixture write");
    const auto refusedDestination=importRoot.getChildFile("refused.aionp");
    recentBefore=fileBytes(recentMetadata);
    recoveryBefore=fileBytes(recoveryArchive);
    output=runImport(refusedFile,refusedDestination,false,exitCode);
    loadCheck(exitCode==2,"legacy import refusal is deterministic");
    loadCheck(!refusedDestination.exists(),"refused legacy import created no archive");
    const auto refusalReply=juce::JSON::parse(output);
    loadCheck(!static_cast<bool>(refusalReply["ok"])
        &&refusalReply["error"].toString().contains("volume is outside"),
        "legacy import refusal names the invalid field");
    loadCheck(fileBytes(recentMetadata)==recentBefore&&fileBytes(recoveryArchive)==recoveryBefore,
        "refused legacy import leaves recent/recovery untouched");
    loadCheck(importRoot.findChildFiles(juce::File::findFiles,false,".aionp-import-*.tmp").isEmpty(),
        "refused legacy import leaves no temporary archive");
    const auto liveAfterRefusal=pump();
    loadCheck(static_cast<int>(liveAfterRefusal["generation"])
        ==static_cast<int>(liveBefore["generation"]),
        "refused legacy import leaves the live audio generation untouched");
    for(const auto track:{0,19}){
        loadCheck(static_cast<juce::int64>(liveAfterRefusal["tracks"][track]["waveformId"])
            ==static_cast<juce::int64>(liveBefore["tracks"][track]["waveformId"]),
            "refused legacy import leaves the live clip identity untouched");
        loadCheck(liveAfterRefusal["tracks"][track]["name"].toString()
            ==liveBefore["tracks"][track]["name"].toString(),
            "refused legacy import leaves the live clip name untouched");
    }

    // Just below the native lower bound the CLI refuses before creating the
    // destination or a temporary archive; the live session stays untouched.
    const auto rateRefusedWav=wav(1,7999,boundarySamples);
    const auto rateRefusedBase64=juce::Base64::toBase64(rateRefusedWav.data(),
        rateRefusedWav.size());
    const auto rateRefusedDocument=juce::String(R"JSON({
 "projectName":"Legacy Unsupported Rate","bpm":120,
 "loops":[{"id":0,"name":"Refused","state":"stopped",
  "audioWavBase64":"@WAV@"}]})JSON").replace("@WAV@",rateRefusedBase64);
    const auto rateRefusedFile=importRoot.getChildFile("rate-7999.alp");
    loadCheck(rateRefusedFile.replaceWithText(rateRefusedDocument),
        "7999 Hz refused fixture write");
    const auto rateRefusedDestination=importRoot.getChildFile("rate-7999.aionp");
    const auto rateLiveBefore=pump();
    recentBefore=fileBytes(recentMetadata);
    recoveryBefore=fileBytes(recoveryArchive);
    output=runImport(rateRefusedFile,rateRefusedDestination,false,exitCode);
    loadCheck(exitCode==2,"unsupported sample-rate import refusal is deterministic");
    loadCheck(!rateRefusedDestination.exists(),
        "unsupported sample-rate import created no archive");
    const auto rateRefusalReply=juce::JSON::parse(output);
    loadCheck(!static_cast<bool>(rateRefusalReply["ok"])
        &&rateRefusalReply["error"].toString().contains(
            "sampleRate is outside 8000..384000"),
        "unsupported sample-rate refusal names the native bound");
    loadCheck(fileBytes(recentMetadata)==recentBefore
        &&fileBytes(recoveryArchive)==recoveryBefore,
        "unsupported sample-rate refusal leaves recent/recovery untouched");
    loadCheck(importRoot.findChildFiles(juce::File::findFiles,false,
        ".aionp-import-*.tmp").isEmpty(),
        "unsupported sample-rate refusal leaves no temporary archive");
    const auto rateLiveAfter=pump();
    loadCheck(static_cast<int>(rateLiveAfter["generation"])
        ==static_cast<int>(rateLiveBefore["generation"]),
        "unsupported sample-rate refusal leaves the live generation untouched");
    for(const auto track:{0,19}){
        loadCheck(static_cast<juce::int64>(rateLiveAfter["tracks"][track]["waveformId"])
            ==static_cast<juce::int64>(rateLiveBefore["tracks"][track]["waveformId"]),
            "unsupported sample-rate refusal leaves the live clip identity untouched");
        loadCheck(rateLiveAfter["tracks"][track]["name"].toString()
            ==rateLiveBefore["tracks"][track]["name"].toString(),
            "unsupported sample-rate refusal leaves the live clip name untouched");
    }

    // A pre-existing destination is never replaced without --overwrite, and an
    // authorized overwrite publishes a complete valid archive.
    const auto protectedDestination=importRoot.getChildFile("protected.aionp");
    loadCheck(protectedDestination.replaceWithText("previous archive"),
        "protected destination fixture write");
    const auto protectedBefore=fileBytes(protectedDestination);
    recentBefore=fileBytes(recentMetadata);
    recoveryBefore=fileBytes(recoveryArchive);
    output=runImport(legacyFile,protectedDestination,false,exitCode);
    loadCheck(exitCode==2&&output.contains("destination exists"),
        "existing legacy import destination refuses without --overwrite");
    loadCheck(fileBytes(protectedDestination)==protectedBefore,
        "refused overwrite preserves the existing destination byte-for-byte");
    loadCheck(fileBytes(recentMetadata)==recentBefore&&fileBytes(recoveryArchive)==recoveryBefore,
        "destination refusal leaves recent/recovery untouched");
    output=runImport(legacyFile,protectedDestination,true,exitCode);
    loadCheck(exitCode==0,"authorized legacy import overwrite acceptance");
    loadCheck(juce::ZipFile(protectedDestination).getNumEntries()>=3,
        "authorized overwrite publishes a complete project archive");
    loadCheck(fileBytes(recentMetadata)==recentBefore&&fileBytes(recoveryArchive)==recoveryBefore,
        "authorized overwrite leaves recent/recovery untouched");

    processor.reset();
    loadCheck(importRoot.deleteRecursively(),"remove only the owned legacy import fixture");
    std::cout<<"PASS legacy .alp import/native open "<<block
        <<": CLI-mapped 44100 archive read by the native inspector, opened into an "
        <<"isolated idle processor with 20 ordered tracks, exact mono/stereo float "
        <<"PCM bits, project/loop controls and global sync/count-in/metronome/master "
        <<"parameters, preserved/fallback originalBpm, exact 60/240 BPM tempo-follow, "
        <<"the 8000 Hz boundary read by native inspect/open, and atomic refusals "
        <<"for an out-of-range sample rate that preserve the destination/live "
        <<"session/recent/recovery state\n";
}
int projectSaveProcessorTests(int block){
    loadCheck(block==64||block==128,"project save 64/128 only");
    const auto root=juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("aion-project-save-"+juce::Uuid().toString());
    loadCheck(root.createDirectory().wasOk(),"project fixture directory");
    const auto recentMetadata=root.getChildFile("recent-main.json");
    const auto mainRecovery=root.getChildFile("recovery-main");
    auto p=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
        AionProcessor::OutputLatencyReader{},nullptr,nullptr,recentMetadata,mainRecovery);
    requireIsolatedProjectRecovery(*p,root,"project save fixture recovery path is isolated");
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
    auto saveWithoutName=[&](const juce::File& target,bool overwrite){
        auto state=snapshot();
        return send(object({{"operation","project"},{"action","save"},{"path",target.getFullPathName()},
            {"overwrite",overwrite},{"generation",state["generation"]}}));
    };
    auto setProjectName=[&](const juce::String& name){
        return send(object({{"operation","project"},{"action","name"},{"projectName",name}}));
    };
    auto manifestProjectName=[&](const juce::File& file){
        juce::ZipFile archive(file);
        const auto bytes=readArchiveEntry(archive,"manifest.json");
        return juce::JSON::parse(juce::String::fromUTF8(
            reinterpret_cast<const char*>(bytes.data()),static_cast<int>(bytes.size())))
            .getProperty("projectName",{}).toString();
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
    loadCheck(send(object({{"operation","mixer"},{"action","set"},{"inputId",0},
        {"sourceMode","mono-right"},{"trim",0.75},{"fader",1.25},{"pan",3.0},
        {"mute",true},{"solo",false},{"loopCaptureTap","dry"}}))["ok"],"project mixer strip state");
    loadCheck(send(object({{"operation","mixer"},{"action","monitor"},{"monitorLevel",0.5}}))["ok"],
        "project mixer monitor state");
    // v3 Input FX preset library seeded before the production project save:
    // UTF-8 names, a multi-slot chain, a retired ID gap and a monotonic anchor.
    // Clear the fresh 11-letter default chain so this fixture's explicit preset
    // chain remains a single slot independent of the default-state regression.
    loadCheck(send(object({{"operation","mixer"},{"action","chain"},{"inputId",0},{"order",""}}))["ok"],
        "project input FX explicit empty chain before preset fixture");
    loadCheck(send(object({{"operation","mixer"},{"action","fx"},{"inputId",0},{"slot",0},
        {"backend","native:eq"},{"enabled",true},
        {"parameters",juce::JSON::parse(R"({"p1Freq":1200,"p1Gain":9})")}}))["ok"],
        "project input FX slot0 state");
    const auto savePreset=[&](const juce::String& name){
        return send(object({{"operation","mixer"},{"action","savePreset"},{"inputId",0},{"name",name}}));
    };
    const auto deletePreset=[&](juce::int64 id){
        return send(object({{"operation","mixer"},{"action","deletePreset"},{"inputId",0},
            {"presetId",id}}));
    };
    const auto presetLeadName=juce::String::fromUTF8("Lead \xC3\x91");
    const auto presetLeadRenamedName=juce::String::fromUTF8("Lead rename \xC3\x9C");
    auto savedPreset=savePreset(presetLeadName);
    loadCheck(savedPreset["ok"]
        &&static_cast<juce::int64>(savedPreset.getProperty("preset",{}).getProperty("id",{}))==1,
        "project input FX preset Lead saved");
    loadCheck(send(object({{"operation","mixer"},{"action","fx"},{"inputId",0},{"slot",0},
        {"backend","native:eq"},{"enabled",true},
        {"parameters",juce::JSON::parse(R"({"p1Freq":3000,"p1Gain":-4})")}}))["ok"]
        &&send(object({{"operation","mixer"},{"action","fx"},{"inputId",0},{"slot",2},
        {"backend","native:eq"},{"enabled",false},
        {"parameters",juce::JSON::parse(R"({"p1Freq":800,"p1Gain":-3})")}}))["ok"],
        "project input FX multi-slot chain state");
    savedPreset=savePreset("Bass");
    loadCheck(savedPreset["ok"]
        &&static_cast<juce::int64>(savedPreset.getProperty("preset",{}).getProperty("id",{}))==2,
        "project input FX preset Bass saved");
    savedPreset=savePreset("Guitar DI");
    loadCheck(savedPreset["ok"]
        &&static_cast<juce::int64>(savedPreset.getProperty("preset",{}).getProperty("id",{}))==3,
        "project input FX preset Guitar DI saved");
    loadCheck(deletePreset(2)["ok"],"project input FX preset ID retired");
    const auto renamePreset=[&](juce::int64 id,const juce::String& name){
        return send(object({{"operation","mixer"},{"action","renamePreset"},{"inputId",0},
            {"presetId",id},{"name",name}}));
    };
    const auto beforeRenameSlots=juce::JSON::toString(snapshot()["mixer"]["inputs"][0]["fxSlots"],false);
    const auto beforeDuplicateSlots=beforeRenameSlots;
    auto renameReply=renamePreset(1,"Guitar DI");
    loadCheck(!renameReply["ok"]&&renameReply["error"].toString().containsIgnoreCase("already exists"),
        "project input FX rename rejects duplicate name");
    renameReply=renamePreset(1,"   ");
    loadCheck(!renameReply["ok"],"project input FX rename rejects textless name");
    renameReply=renamePreset(1,juce::String::repeatedString("x",65));
    loadCheck(!renameReply["ok"],"project input FX rename rejects overlong name");
    renameReply=renamePreset(99,"Unknown");
    loadCheck(!renameReply["ok"],"project input FX rename rejects unknown ID");
    const auto rejectedRenameState=snapshot();
    loadCheck(rejectedRenameState["mixer"]["presets"].size()==2
        &&rejectedRenameState["mixer"]["presets"][0]["id"].toString()=="1"
        &&rejectedRenameState["mixer"]["presets"][0]["name"].toString()==presetLeadName
        &&rejectedRenameState["mixer"]["presets"][1]["name"].toString()=="Guitar DI"
        &&juce::JSON::toString(rejectedRenameState["mixer"]["inputs"][0]["fxSlots"],false)==beforeRenameSlots,
        "project input FX rejected renames leave presets and FX chain untouched");
    renameReply=renamePreset(1,presetLeadRenamedName);
    loadCheck(renameReply["ok"]
        &&static_cast<juce::int64>(renameReply["preset"]["id"])==1
        &&renameReply["preset"]["name"].toString()==presetLeadRenamedName
        &&renameReply["mixer"]["presets"].size()==2
        &&renameReply["mixer"]["presets"][0]["id"].toString()=="1"
        &&renameReply["mixer"]["presets"][0]["name"].toString()==presetLeadRenamedName
        &&renameReply["mixer"]["presets"][1]["id"].toString()=="3"
        &&renameReply["mixer"]["presets"][1]["name"].toString()=="Guitar DI"
        &&juce::JSON::toString(renameReply["mixer"]["inputs"][0]["fxSlots"],false)==beforeRenameSlots,
        "project input FX rename preserves stable ID, UTF-8 name and FX chain");
    const auto duplicatePreset=[&](juce::int64 id,const juce::String& name){
        return send(object({{"operation","mixer"},{"action","duplicatePreset"},{"inputId",0},
            {"presetId",id},{"name",name}}));
    };
    const auto presetLeadCopyName=juce::String::fromUTF8("Lead copy \xC3\x9C");
    auto duplicateReply=duplicatePreset(1,presetLeadRenamedName);
    loadCheck(!duplicateReply["ok"]&&duplicateReply["error"].toString().containsIgnoreCase("already exists"),
        "project input FX duplicate rejects duplicate name");
    duplicateReply=duplicatePreset(1,"   ");
    loadCheck(!duplicateReply["ok"],"project input FX duplicate rejects textless name");
    duplicateReply=duplicatePreset(99,presetLeadCopyName);
    loadCheck(!duplicateReply["ok"],"project input FX duplicate rejects unknown ID");
    const auto rejectedDuplicateState=snapshot();
    loadCheck(rejectedDuplicateState["mixer"]["presets"].size()==2
        &&rejectedDuplicateState["mixer"]["presets"][0]["id"].toString()=="1"
        &&rejectedDuplicateState["mixer"]["presets"][0]["name"].toString()==presetLeadRenamedName
        &&rejectedDuplicateState["mixer"]["presets"][1]["name"].toString()=="Guitar DI"
        &&juce::JSON::toString(rejectedDuplicateState["mixer"]["inputs"][0]["fxSlots"],false)==beforeDuplicateSlots,
        "project input FX rejected duplicates leave presets and FX chain untouched");
    duplicateReply=duplicatePreset(1,presetLeadCopyName);
    loadCheck(duplicateReply["ok"]
        &&static_cast<juce::int64>(duplicateReply["preset"]["id"])==4
        &&duplicateReply["preset"]["name"].toString()==presetLeadCopyName
        &&duplicateReply["preset"]["fxSlots"].size()==1
        &&std::abs(static_cast<double>(duplicateReply["preset"]["fxSlots"][0]["parameters"]["p1Gain"])-9)<1e-6
        &&duplicateReply["mixer"]["presets"].size()==3
        &&duplicateReply["mixer"]["presets"][0]["id"].toString()=="1"
        &&duplicateReply["mixer"]["presets"][0]["name"].toString()==presetLeadRenamedName
        &&duplicateReply["mixer"]["presets"][1]["id"].toString()=="3"
        &&duplicateReply["mixer"]["presets"][1]["name"].toString()=="Guitar DI"
        &&duplicateReply["mixer"]["presets"][2]["id"].toString()=="4"
        &&duplicateReply["mixer"]["presets"][2]["name"].toString()==presetLeadCopyName
        &&juce::JSON::toString(duplicateReply["mixer"]["inputs"][0]["fxSlots"],false)==beforeDuplicateSlots,
        "project input FX duplicate preserves stable IDs, UTF-8 name, copied chain and current FX");
    const auto movePreset=[&](juce::int64 id,const juce::String& direction){
        return send(object({{"operation","mixer"},{"action","movePreset"},{"inputId",0},
            {"presetId",id},{"direction",direction}}));
    };
    auto moveReply=movePreset(1,"up");
    loadCheck(!moveReply["ok"]&&moveReply["error"].toString().containsIgnoreCase("first"),
        "project input FX move rejects first preset upward");
    moveReply=movePreset(4,"down");
    loadCheck(!moveReply["ok"]&&moveReply["error"].toString().containsIgnoreCase("last"),
        "project input FX move rejects last preset downward");
    moveReply=movePreset(4,"left");
    loadCheck(!moveReply["ok"],"project input FX move rejects unsupported direction");
    moveReply=movePreset(99,"up");
    loadCheck(!moveReply["ok"],"project input FX move rejects unknown ID");
    const auto rejectedMoveState=snapshot();
    loadCheck(rejectedMoveState["mixer"]["presets"].size()==3
        &&rejectedMoveState["mixer"]["presets"][0]["id"].toString()=="1"
        &&rejectedMoveState["mixer"]["presets"][0]["name"].toString()==presetLeadRenamedName
        &&rejectedMoveState["mixer"]["presets"][1]["id"].toString()=="3"
        &&rejectedMoveState["mixer"]["presets"][1]["name"].toString()=="Guitar DI"
        &&rejectedMoveState["mixer"]["presets"][2]["id"].toString()=="4"
        &&rejectedMoveState["mixer"]["presets"][2]["name"].toString()==presetLeadCopyName
        &&juce::JSON::toString(rejectedMoveState["mixer"]["inputs"][0]["fxSlots"],false)==beforeDuplicateSlots,
        "project input FX rejected moves leave order, presets and FX chain untouched");
    moveReply=movePreset(4,"up");
    loadCheck(moveReply["ok"]
        &&static_cast<juce::int64>(moveReply["preset"]["id"])==4
        &&moveReply["preset"]["name"].toString()==presetLeadCopyName
        &&moveReply["preset"]["fxSlots"].size()==1
        &&moveReply["mixer"]["presets"].size()==3
        &&moveReply["mixer"]["presets"][0]["id"].toString()=="1"
        &&moveReply["mixer"]["presets"][0]["name"].toString()==presetLeadRenamedName
        &&moveReply["mixer"]["presets"][1]["id"].toString()=="4"
        &&moveReply["mixer"]["presets"][1]["name"].toString()==presetLeadCopyName
        &&moveReply["mixer"]["presets"][2]["id"].toString()=="3"
        &&moveReply["mixer"]["presets"][2]["name"].toString()=="Guitar DI"
        &&juce::JSON::toString(moveReply["mixer"]["inputs"][0]["fxSlots"],false)==beforeDuplicateSlots,
        "project input FX move swaps order while preserving stable IDs, UTF-8 names and current FX");
    loadCheck(send(object({{"operation","mixer"},{"action","fx"},{"inputId",0},{"slot",3},
        {"backend","native:drive"},{"enabled",true},{"preset","tube-warmth"}}))["ok"],
        "project input Drive slot state");
    loadCheck(send(object({{"operation","mixer"},{"action","fx"},{"inputId",0},{"slot",2},
        {"backend","native:reverb"},{"enabled",true},{"preset","hall"}}))["ok"],
        "project input Reverb slot state");
    loadCheck(send(object({{"operation","mixer"},{"action","fx"},{"inputId",0},{"slot",1},
        {"backend","native:dusk"},{"enabled",true},{"preset","ghost-choir"}}))["ok"],
        "project input Dusk slot state");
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
    loadCheck(state["projectName"].toString()==projectName,"explicit save adopts the native project name");
    loadCheck(static_cast<juce::int64>(state["projectNameRevision"])>0,"project name revision advances");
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
    // Omitted-name versus explicit-empty-name semantics share the same owner.
    const auto omittedTarget=root.getChildFile("omitted-name.aionp");
    auto omittedReply=saveWithoutName(omittedTarget,false);
    loadCheck(omittedReply["ok"]&&omittedReply["queued"],"omitted-name save admitted");
    state=waitSave(omittedReply,"omitted-name save completes");
    loadCheck(manifestProjectName(omittedTarget)==projectName,"omitted name saves the native owner");
    loadCheck(state["projectName"].toString()==projectName,"omitted save keeps the native name");
    const auto emptyTarget=root.getChildFile("empty-name.aionp");
    auto emptyReply=saveTo(emptyTarget,false,juce::String{});
    loadCheck(emptyReply["ok"]&&emptyReply["queued"],"explicit empty-name save admitted");
    state=waitSave(emptyReply,"explicit empty-name save completes");
    loadCheck(manifestProjectName(emptyTarget).isEmpty(),"explicit empty name is stored");
    loadCheck(state["projectName"].toString().isEmpty(),"explicit empty name clears the native owner");
    const auto emptyRevision=static_cast<juce::int64>(state["projectNameRevision"]);
    auto named=setProjectName(projectName);
    loadCheck(named["ok"]&&named["projectName"].toString()==projectName,
        "shared name update accepts Unicode");
    state=pump();
    loadCheck(state["projectName"].toString()==projectName
        &&static_cast<juce::int64>(state["projectNameRevision"])>emptyRevision,
        "shared name update is published with a newer revision");
    auto tooLong=send(object({{"operation","project"},{"action","name"},
        {"projectName",juce::String::repeatedString("x",4097)}}));
    loadCheck(!tooLong["ok"]&&tooLong["error"].toString().containsIgnoreCase("bytes"),
        "oversized project name is rejected");
    auto wrongType=send(object({{"operation","project"},{"action","name"},{"projectName",7}}));
    loadCheck(!wrongType["ok"],"non-string project name is rejected");
    const auto stateBytes=readArchiveEntry(archive,"state.bin");
    loadCheck(stateBytes.size()>0&&stateBytes.size()<=1024u*1024u,"state block bounded");
    loadCheck(p->getXmlFromBinary(stateBytes.data(),static_cast<int>(stateBytes.size()))!=nullptr,"state block parses as native XML");
    {
        auto stateXml=p->getXmlFromBinary(stateBytes.data(),static_cast<int>(stateBytes.size()));
        auto* mixerXml=stateXml?stateXml->getChildByName("MixerState"):nullptr;
        loadCheck(mixerXml!=nullptr&&mixerXml->getIntAttribute("version")==3,
            "project archive state carries MixerState v3");
        auto* savedFxSlots=mixerXml?mixerXml->getChildByName("InputStrip")->getChildByName("FxSlots"):nullptr;
        juce::XmlElement* savedDusk=nullptr;
        if(savedFxSlots)for(int n=0;n<savedFxSlots->getNumChildElements();++n){
            auto* child=savedFxSlots->getChildElement(n);
            if(child&&child->getStringAttribute("slot")=="1")savedDusk=child;
        }
        loadCheck(savedDusk!=nullptr&&savedDusk->getStringAttribute("backend")=="native:dusk"
            &&savedDusk->getStringAttribute("enabled")=="1"
            &&savedDusk->getStringAttribute("preset")=="3"
            &&savedDusk->getChildByName("Parameters")!=nullptr,
            "project archive state carries strict native:dusk FxSlot XML");
        auto* libraryXml=mixerXml?mixerXml->getChildByName("InputFxLibrary"):nullptr;
        loadCheck(libraryXml!=nullptr&&libraryXml->getIntAttribute("version")==3
            &&libraryXml->getStringAttribute("nextPresetId")=="5"
            &&libraryXml->getStringAttribute("nextChainPresetId")=="1"
            &&libraryXml->getNumChildElements()==3,
            "project archive state carries the v2 Input FX preset library and ID anchors");
        if(libraryXml&&libraryXml->getNumChildElements()==3){
            auto* first=libraryXml->getChildElement(0);
            auto* second=libraryXml->getChildElement(1);
            auto* third=libraryXml->getChildElement(2);
            loadCheck(first->getStringAttribute("id")=="1"
                &&first->getStringAttribute("name")==presetLeadRenamedName
                &&second->getStringAttribute("id")=="4"
                &&second->getStringAttribute("name")==presetLeadCopyName
                &&third->getStringAttribute("id")=="3"
                &&third->getStringAttribute("name")=="Guitar DI",
                "project archive state preserves reordered UTF-8 preset names, duplicate and retired-ID gap");
        }
    }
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
        auto openP=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
            AionProcessor::OutputLatencyReader{},nullptr,nullptr,
            root.getChildFile("recent-cli-open.json"),root.getChildFile("recovery-cli-open"));
        requireIsolatedProjectRecovery(*openP,root,"CLI open fixture recovery path is isolated");
        openP->setPlayConfigDetails(2,2,48000,block);openP->prepareToPlay(48000,block);
        juce::AudioBuffer<float> openAudio(2,block);juce::MidiBuffer openMidi;
        openAudio.clear();openP->processBlock(openAudio,openMidi);
        aion::LocalCommandServer openServer([&](const juce::var& value){return openP->request({value});},openRoot);
        loadCheck(openServer.ready(),"project open CLI server");
        // D2b35 real-CLI forget fixtures: one empty session and one stopped take,
        // each with its own injected recent metadata file and CLI mailbox.
        const auto emptyForgetRoot=root.getChildFile("cli-forget-empty");
        loadCheck(emptyForgetRoot.createDirectory().wasOk(),"empty forget CLI root");
        const auto nonemptyForgetRoot=root.getChildFile("cli-forget-nonempty");
        loadCheck(nonemptyForgetRoot.createDirectory().wasOk(),"nonempty forget CLI root");
        auto emptyP=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
            AionProcessor::OutputLatencyReader{},nullptr,nullptr,
            root.getChildFile("recent-cli-empty-forget.json"),root.getChildFile("recovery-cli-empty"));
        requireIsolatedProjectRecovery(*emptyP,root,"empty forget fixture recovery path is isolated");
        emptyP->setPlayConfigDetails(2,2,48000,block);emptyP->prepareToPlay(48000,block);
        auto nonemptyP=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
            AionProcessor::OutputLatencyReader{},nullptr,nullptr,
            root.getChildFile("recent-cli-nonempty-forget.json"),root.getChildFile("recovery-cli-nonempty"));
        requireIsolatedProjectRecovery(*nonemptyP,root,"nonempty forget fixture recovery path is isolated");
        nonemptyP->setPlayConfigDetails(2,2,48000,block);nonemptyP->prepareToPlay(48000,block);
        juce::AudioBuffer<float> emptyAudio(2,block),nonemptyAudio(2,block);
        juce::MidiBuffer emptyMidi,nonemptyMidi;
        auto pumpEmpty=[&]{emptyAudio.clear();emptyMidi.clear();emptyP->processBlock(emptyAudio,emptyMidi);};
        auto pumpNonempty=[&]{nonemptyAudio.clear();nonemptyMidi.clear();nonemptyP->processBlock(nonemptyAudio,nonemptyMidi);};
        pumpEmpty();pumpNonempty();
        auto emptySnap=[&]{return emptyP->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
        auto nonemptySnap=[&]{return nonemptyP->request({juce::JSON::parse(R"({"operation":"snapshot"})")});};
        auto emptySend=[&](juce::var request){
            auto* value=request.getDynamicObject();loadCheck(value!=nullptr,"forget CLI request object");
            if(!value->hasProperty("generation"))value->setProperty("generation",emptySnap()["generation"]);
            if(!value->hasProperty("expiresAt"))
                value->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            return emptyP->request({request});
        };
        auto nonemptySend=[&](juce::var request){
            auto* value=request.getDynamicObject();loadCheck(value!=nullptr,"forget CLI request object");
            if(!value->hasProperty("generation"))value->setProperty("generation",nonemptySnap()["generation"]);
            if(!value->hasProperty("expiresAt"))
                value->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            return nonemptyP->request({request});
        };
        const auto waitCliForgetSave=[&](bool emptySession,const juce::var& reply,const char* why){
            const auto wanted=static_cast<int>(reply["requestId"]);
            for(unsigned n=0;n<8000;++n){
                if(emptySession)pumpEmpty();else pumpNonempty();
                const auto state=emptySession?emptySnap():nonemptySnap();
                if(static_cast<int>(state["projectSaveRequest"])==wanted
                    &&!static_cast<bool>(state["projectSaveBusy"]))return state;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(false,why);return juce::var{};
        };
        const auto emptyForgetArchive=root.getChildFile("cli-empty-before-forget.aionp");
        auto emptySaveReply=emptySend(object({{"operation","project"},{"action","save"},
            {"path",emptyForgetArchive.getFullPathName()},{"overwrite",false},
            {"projectName","Empty Before Forget"}}));
        loadCheck(emptySaveReply["ok"]&&emptySaveReply["queued"],
            "empty CLI forget fixture save admitted");
        const auto emptySaved=waitCliForgetSave(true,emptySaveReply,
            "empty CLI forget fixture save completes");
        loadCheck(emptySaved["projectSaveState"].toString()=="saved"
            &&static_cast<bool>(emptySnap()["projectReopenAvailable"]),
            "empty CLI session remembers a real save before forget");
        auto nonemptyLoadState=nonemptySnap();
        auto nonemptyLoadReply=nonemptySend(object({{"operation","loadLoop"},{"track",0},
            {"path",monoFile.getFullPathName()},{"clearEpoch",nonemptyLoadState["tracks"][0]["clearEpoch"]}}));
        loadCheck(nonemptyLoadReply["ok"]&&nonemptyLoadReply["queued"],
            "nonempty CLI forget fixture take admitted");
        for(unsigned n=0;n<8000;++n){
            pumpNonempty();const auto loaded=nonemptySnap();
            if(!static_cast<bool>(loaded["loadBusy"])
                &&static_cast<int>(loaded["tracks"][0]["length"])>0)break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto loadedState=nonemptySnap();
        loadCheck(static_cast<int>(loadedState["tracks"][0]["length"])>0,
            "nonempty CLI forget fixture take loaded");
        const auto nonemptyForgetArchive=root.getChildFile("cli-nonempty-before-forget.aionp");
        auto nonemptySaveReply=nonemptySend(object({{"operation","project"},{"action","save"},
            {"path",nonemptyForgetArchive.getFullPathName()},{"overwrite",false},
            {"projectName","Nonempty Before Forget"}}));
        loadCheck(nonemptySaveReply["ok"]&&nonemptySaveReply["queued"],
            "nonempty CLI forget fixture save admitted");
        const auto nonemptySaved=waitCliForgetSave(false,nonemptySaveReply,
            "nonempty CLI forget fixture save completes");
        loadCheck(nonemptySaved["projectSaveState"].toString()=="saved"
            &&static_cast<bool>(nonemptySnap()["projectReopenAvailable"]),
            "nonempty CLI session remembers a real save before forget");
        const auto nonemptyBefore=nonemptySnap();
        juce::MemoryBlock cliForgetArchiveBefore;
        loadCheck(nonemptyForgetArchive.loadFileAsData(cliForgetArchiveBefore),
            "CLI forget archive fixture readable");
        const auto cliForgetArchiveHash=projectTestSha256(std::span<const std::uint8_t>(
            static_cast<const std::uint8_t*>(cliForgetArchiveBefore.getData()),
            cliForgetArchiveBefore.getSize()));
        aion::LocalCommandServer emptyForgetServer([&](const juce::var& value){return emptyP->request({value});},emptyForgetRoot);
        aion::LocalCommandServer nonemptyForgetServer([&](const juce::var& value){return nonemptyP->request({value});},nonemptyForgetRoot);
        loadCheck(emptyForgetServer.ready()&&nonemptyForgetServer.ready(),"project forget CLI servers ready");
        juce::ChildProcess saveChild,inspectChild,missingChild,openChild,refusedChild,replaceChild;
        juce::ChildProcess omittedSaveChild,nameChild,unicodeSaveChild,emptyNameChild,emptySaveChild;
        juce::ChildProcess reopenRefusedChild,reopenReplaceChild;
        juce::ChildProcess emptyForgetChild,emptyReopenChild,nonemptyForgetChild,nonemptyReopenChild;
        juce::ChildProcess afterForgetSaveChild,afterForgetReopenChild;
        juce::ChildProcess recoveryCliChild;
        struct CliOutcome {int exitCode=0;juce::String output;bool timedOut=false;};
        CliOutcome saveResult,inspectResult,missingResult,openResult,refusedResult,replaceResult;
        CliOutcome omittedSaveResult,nameResult,unicodeSaveResult,emptyNameResult,emptySaveResult;
        CliOutcome reopenRefusedResult,reopenReplaceResult;
        CliOutcome emptyForgetResult,emptyReopenResult,nonemptyForgetResult,nonemptyReopenResult;
        CliOutcome afterForgetSaveResult,afterForgetReopenResult,recoveryCliResult;
        juce::var emptyAfterForgetState,nonemptyAfterForgetState;
        const auto cliUnicode=juce::String::fromUTF8("CLI \xC3\x91" "and\xC3\xBA \xF0\x9F\x8E\xB5");
        const auto omittedCliTarget=root.getChildFile("cli-omitted-name.aionp");
        const auto unicodeCliTarget=root.getChildFile("cli-unicode-name.aionp");
        const auto emptyCliTarget=root.getChildFile("cli-empty-name.aionp");
        const auto startCli=[&](juce::ChildProcess& process,const juce::StringArray& arguments){
            return process.start(arguments,juce::ChildProcess::wantStdOut|juce::ChildProcess::wantStdErr);
        };
        // External CLI recovery fixture: a fixed recovery archive validated from
        // disk by the same product processor and opened through tools/aion.py.
        const auto recoveryCliRoot=root.getChildFile("cli-recovery");
        loadCheck(recoveryCliRoot.createDirectory().wasOk(),"recovery CLI mailbox root");
        const auto recoveryArchiveRoot=recoveryCliRoot.getChildFile("archive");
        loadCheck(recoveryArchiveRoot.createDirectory().wasOk(),"recovery CLI archive root");
        const auto recoveryCliArchive=recoveryArchiveRoot.getChildFile("recovery.aionp");
        loadCheck(target.copyFileTo(recoveryCliArchive),"recovery CLI archive fixture");
        auto recoverP=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},
            AionProcessor::OutputLatencyReader{},nullptr,nullptr,
            root.getChildFile("recent-cli-recovery.json"),recoveryArchiveRoot);
        requireIsolatedProjectRecovery(*recoverP,root,"recovery CLI fixture recovery path is isolated");
        recoverP->setPlayConfigDetails(2,2,48000,block);recoverP->prepareToPlay(48000,block);
        // The recovery fixture lives at the processor's own autosave path. Keep
        // autosave from replacing it while the external CLI opens it; this is a
        // deterministic fixture isolation, not a relaxed CLI assertion.
        recoverP->cancelProjectAutosave();
        recoverP->setProjectAutosaveDebounceForTest(600000);
        juce::AudioBuffer<float> recoverAudio(2,block);juce::MidiBuffer recoverMidi;
        auto pumpRecover=[&]{recoverAudio.clear();recoverMidi.clear();recoverP->processBlock(recoverAudio,recoverMidi);};
        pumpRecover();
        aion::LocalCommandServer recoveryServer([&](const juce::var& value){
            return recoverP->request({value});
        },recoveryCliRoot);
        loadCheck(recoveryServer.ready(),"recovery CLI server ready");
        loadCheck(startCli(saveChild,juce::StringArray{AION_CLI_PYTHON,cliScript.getFullPathName(),
            "--root",cliRoot.getFullPathName(),"--instance",server.id(),
            "project","save","--path",cliTarget.getFullPathName(),"--name","CLI Project"}),
            "external project save CLI starts");
        const auto deadline=juce::Time::getMillisecondCounterHiRes()+120000;
        bool saveSeen=false,inspectSeen=false,missingSeen=false,openSeen=false;
        bool refusedSeen=false,replaceSeen=false;
        bool omittedSaveSeen=false,nameSeen=false,unicodeSaveSeen=false;
        bool emptyNameSeen=false,emptySaveSeen=false;
        bool reopenRefusedSeen=false,reopenReplaceSeen=false;
        bool emptyForgetSeen=false,emptyReopenSeen=false,nonemptyForgetSeen=false;
        bool nonemptyReopenSeen=false,afterForgetSaveSeen=false,afterForgetReopenSeen=false;
        bool recoveryCliStarted=false,recoveryCliSeen=false,recoveryCliDone=false;
        int stage=0;
        struct Pump final:juce::Timer{std::function<void()> tick;void timerCallback()override{tick();}} timer;
        timer.tick=[&]{
            pump();
            openAudio.clear();openMidi.clear();openP->processBlock(openAudio,openMidi);
            pumpEmpty();pumpNonempty();pumpRecover();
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
            }else if(stage==3){
                const bool running=openChild.isRunning();
                if(running)openSeen=true;
                if((openSeen&&!running)||expired){
                    openResult.timedOut=running;
                    if(running)openChild.kill();
                    openResult.output=openChild.readAllProcessOutput();
                    openResult.exitCode=static_cast<int>(openChild.getExitCode());
                    if(openResult.timedOut){juce::MessageManager::getInstance()->stopDispatchLoop();return;}
                    loadCheck(startCli(refusedChild,juce::StringArray{AION_CLI_PYTHON,cliScript.getFullPathName(),
                        "--root",openRoot.getFullPathName(),"--instance",openServer.id(),
                        "project","open","--path",target.getFullPathName()}),
                        "external project open default-refusal CLI starts");
                    stage=4;
                }
            }else if(stage==4){
                const bool running=refusedChild.isRunning();
                if(running)refusedSeen=true;
                if((refusedSeen&&!running)||expired){
                    refusedResult.timedOut=running;
                    if(running)refusedChild.kill();
                    refusedResult.output=refusedChild.readAllProcessOutput();
                    refusedResult.exitCode=static_cast<int>(refusedChild.getExitCode());
                    if(refusedResult.timedOut){juce::MessageManager::getInstance()->stopDispatchLoop();return;}
                    loadCheck(startCli(replaceChild,juce::StringArray{AION_CLI_PYTHON,cliScript.getFullPathName(),
                        "--root",openRoot.getFullPathName(),"--instance",openServer.id(),
                        "project","open","--path",target.getFullPathName(),"--replace"}),
                        "external project replace CLI starts");
                    stage=5;
                }
            }else if(stage==5){
                const bool running=replaceChild.isRunning();
                if(running)replaceSeen=true;
                if((replaceSeen&&!running)||expired){
                    replaceResult.timedOut=running;
                    if(running)replaceChild.kill();
                    replaceResult.output=replaceChild.readAllProcessOutput();
                    replaceResult.exitCode=static_cast<int>(replaceChild.getExitCode());
                    if(replaceResult.timedOut){juce::MessageManager::getInstance()->stopDispatchLoop();return;}
                    loadCheck(startCli(omittedSaveChild,juce::StringArray{AION_CLI_PYTHON,cliScript.getFullPathName(),
                        "--root",cliRoot.getFullPathName(),"--instance",server.id(),
                        "project","save","--path",omittedCliTarget.getFullPathName()}),
                        "external project omitted-name save CLI starts");
                    stage=6;
                }
            }else if(stage==6){
                const bool running=omittedSaveChild.isRunning();
                if(omittedSaveSeen=(omittedSaveSeen||running);(omittedSaveSeen&&!running)||expired){
                    omittedSaveResult.timedOut=running;
                    if(running)omittedSaveChild.kill();
                    omittedSaveResult.output=omittedSaveChild.readAllProcessOutput();
                    omittedSaveResult.exitCode=static_cast<int>(omittedSaveChild.getExitCode());
                    if(omittedSaveResult.timedOut){juce::MessageManager::getInstance()->stopDispatchLoop();return;}
                    loadCheck(startCli(nameChild,juce::StringArray{AION_CLI_PYTHON,cliScript.getFullPathName(),
                        "--root",cliRoot.getFullPathName(),"--instance",server.id(),
                        "project","name","--name",cliUnicode}),
                        "external project name CLI starts");
                    stage=7;
                }
            }else if(stage==7){
                const bool running=nameChild.isRunning();
                if(nameSeen=(nameSeen||running);(nameSeen&&!running)||expired){
                    nameResult.timedOut=running;
                    if(running)nameChild.kill();
                    nameResult.output=nameChild.readAllProcessOutput();
                    nameResult.exitCode=static_cast<int>(nameChild.getExitCode());
                    if(nameResult.timedOut){juce::MessageManager::getInstance()->stopDispatchLoop();return;}
                    loadCheck(startCli(unicodeSaveChild,juce::StringArray{AION_CLI_PYTHON,cliScript.getFullPathName(),
                        "--root",cliRoot.getFullPathName(),"--instance",server.id(),
                        "project","save","--path",unicodeCliTarget.getFullPathName()}),
                        "external project Unicode-name save CLI starts");
                    stage=8;
                }
            }else if(stage==8){
                const bool running=unicodeSaveChild.isRunning();
                if(unicodeSaveSeen=(unicodeSaveSeen||running);(unicodeSaveSeen&&!running)||expired){
                    unicodeSaveResult.timedOut=running;
                    if(running)unicodeSaveChild.kill();
                    unicodeSaveResult.output=unicodeSaveChild.readAllProcessOutput();
                    unicodeSaveResult.exitCode=static_cast<int>(unicodeSaveChild.getExitCode());
                    if(unicodeSaveResult.timedOut){juce::MessageManager::getInstance()->stopDispatchLoop();return;}
                    loadCheck(startCli(emptyNameChild,juce::StringArray{AION_CLI_PYTHON,cliScript.getFullPathName(),
                        "--root",cliRoot.getFullPathName(),"--instance",server.id(),
                        "project","name","--name="}),
                        "external project empty-name CLI starts");
                    stage=9;
                }
            }else if(stage==9){
                const bool running=emptyNameChild.isRunning();
                if(emptyNameSeen=(emptyNameSeen||running);(emptyNameSeen&&!running)||expired){
                    emptyNameResult.timedOut=running;
                    if(running)emptyNameChild.kill();
                    emptyNameResult.output=emptyNameChild.readAllProcessOutput();
                    emptyNameResult.exitCode=static_cast<int>(emptyNameChild.getExitCode());
                    if(emptyNameResult.timedOut){juce::MessageManager::getInstance()->stopDispatchLoop();return;}
                    loadCheck(startCli(emptySaveChild,juce::StringArray{AION_CLI_PYTHON,cliScript.getFullPathName(),
                        "--root",cliRoot.getFullPathName(),"--instance",server.id(),
                        "project","save","--path",emptyCliTarget.getFullPathName()}),
                        "external project empty-name save CLI starts");
                    stage=10;
                }
            }else if(stage==10){
                const bool running=emptySaveChild.isRunning();
                if(emptySaveSeen=(emptySaveSeen||running);(emptySaveSeen&&!running)||expired){
                    emptySaveResult.timedOut=running;
                    if(running)emptySaveChild.kill();
                    emptySaveResult.output=emptySaveChild.readAllProcessOutput();
                    emptySaveResult.exitCode=static_cast<int>(emptySaveChild.getExitCode());
                    if(emptySaveResult.timedOut){juce::MessageManager::getInstance()->stopDispatchLoop();return;}
                    // D2b35 real CLI reopen: the shared admission refuses a
                    // nonempty session without --replace and opens with it.
                    loadCheck(startCli(reopenRefusedChild,juce::StringArray{AION_CLI_PYTHON,cliScript.getFullPathName(),
                        "--root",openRoot.getFullPathName(),"--instance",openServer.id(),"project","reopen"}),
                        "external project reopen refusal CLI starts");
                    stage=11;
                }
            }else if(stage==11){
                const bool running=reopenRefusedChild.isRunning();
                if(reopenRefusedSeen=(reopenRefusedSeen||running);(reopenRefusedSeen&&!running)||expired){
                    reopenRefusedResult.timedOut=running;
                    if(running)reopenRefusedChild.kill();
                    reopenRefusedResult.output=reopenRefusedChild.readAllProcessOutput();
                    reopenRefusedResult.exitCode=static_cast<int>(reopenRefusedChild.getExitCode());
                    if(reopenRefusedResult.timedOut){juce::MessageManager::getInstance()->stopDispatchLoop();return;}
                    loadCheck(startCli(reopenReplaceChild,juce::StringArray{AION_CLI_PYTHON,cliScript.getFullPathName(),
                        "--root",openRoot.getFullPathName(),"--instance",openServer.id(),
                        "project","reopen","--replace"}),
                        "external project reopen --replace CLI starts");
                    stage=12;
                }
            }else if(stage==12){
                const bool running=reopenReplaceChild.isRunning();
                if(reopenReplaceSeen=(reopenReplaceSeen||running);(reopenReplaceSeen&&!running)||expired){
                    reopenReplaceResult.timedOut=running;
                    if(running)reopenReplaceChild.kill();
                    reopenReplaceResult.output=reopenReplaceChild.readAllProcessOutput();
                    reopenReplaceResult.exitCode=static_cast<int>(reopenReplaceChild.getExitCode());
                    if(reopenReplaceResult.timedOut){juce::MessageManager::getInstance()->stopDispatchLoop();return;}
                    loadCheck(startCli(emptyForgetChild,juce::StringArray{AION_CLI_PYTHON,cliScript.getFullPathName(),
                        "--root",emptyForgetRoot.getFullPathName(),"--instance",emptyForgetServer.id(),
                        "project","forget"}),
                        "external project forget (empty) CLI starts");
                    stage=13;
                }
            }else if(stage==13){
                const bool running=emptyForgetChild.isRunning();
                if(emptyForgetSeen=(emptyForgetSeen||running);(emptyForgetSeen&&!running)||expired){
                    emptyForgetResult.timedOut=running;
                    if(running)emptyForgetChild.kill();
                    emptyForgetResult.output=emptyForgetChild.readAllProcessOutput();
                    emptyForgetResult.exitCode=static_cast<int>(emptyForgetChild.getExitCode());
                    if(emptyForgetResult.timedOut){juce::MessageManager::getInstance()->stopDispatchLoop();return;}
                    emptyAfterForgetState=emptySnap();
                    loadCheck(startCli(emptyReopenChild,juce::StringArray{AION_CLI_PYTHON,cliScript.getFullPathName(),
                        "--root",emptyForgetRoot.getFullPathName(),"--instance",emptyForgetServer.id(),
                        "project","reopen"}),
                        "external project reopen after empty forget CLI starts");
                    stage=14;
                }
            }else if(stage==14){
                const bool running=emptyReopenChild.isRunning();
                if(emptyReopenSeen=(emptyReopenSeen||running);(emptyReopenSeen&&!running)||expired){
                    emptyReopenResult.timedOut=running;
                    if(running)emptyReopenChild.kill();
                    emptyReopenResult.output=emptyReopenChild.readAllProcessOutput();
                    emptyReopenResult.exitCode=static_cast<int>(emptyReopenChild.getExitCode());
                    if(emptyReopenResult.timedOut){juce::MessageManager::getInstance()->stopDispatchLoop();return;}
                    loadCheck(startCli(nonemptyForgetChild,juce::StringArray{AION_CLI_PYTHON,cliScript.getFullPathName(),
                        "--root",nonemptyForgetRoot.getFullPathName(),"--instance",nonemptyForgetServer.id(),
                        "project","forget"}),
                        "external project forget (nonempty) CLI starts");
                    stage=15;
                }
            }else if(stage==15){
                const bool running=nonemptyForgetChild.isRunning();
                if(nonemptyForgetSeen=(nonemptyForgetSeen||running);(nonemptyForgetSeen&&!running)||expired){
                    nonemptyForgetResult.timedOut=running;
                    if(running)nonemptyForgetChild.kill();
                    nonemptyForgetResult.output=nonemptyForgetChild.readAllProcessOutput();
                    nonemptyForgetResult.exitCode=static_cast<int>(nonemptyForgetChild.getExitCode());
                    if(nonemptyForgetResult.timedOut){juce::MessageManager::getInstance()->stopDispatchLoop();return;}
                    nonemptyAfterForgetState=nonemptySnap();
                    loadCheck(startCli(nonemptyReopenChild,juce::StringArray{AION_CLI_PYTHON,cliScript.getFullPathName(),
                        "--root",nonemptyForgetRoot.getFullPathName(),"--instance",nonemptyForgetServer.id(),
                        "project","reopen"}),
                        "external project reopen after nonempty forget CLI starts");
                    stage=16;
                }
            }else if(stage==16){
                const bool running=nonemptyReopenChild.isRunning();
                if(nonemptyReopenSeen=(nonemptyReopenSeen||running);(nonemptyReopenSeen&&!running)||expired){
                    nonemptyReopenResult.timedOut=running;
                    if(running)nonemptyReopenChild.kill();
                    nonemptyReopenResult.output=nonemptyReopenChild.readAllProcessOutput();
                    nonemptyReopenResult.exitCode=static_cast<int>(nonemptyReopenChild.getExitCode());
                    if(nonemptyReopenResult.timedOut){juce::MessageManager::getInstance()->stopDispatchLoop();return;}
                    const auto afterForgetTarget=root.getChildFile("cli-after-forget.aionp");
                    loadCheck(startCli(afterForgetSaveChild,juce::StringArray{AION_CLI_PYTHON,cliScript.getFullPathName(),
                        "--root",nonemptyForgetRoot.getFullPathName(),"--instance",nonemptyForgetServer.id(),
                        "project","save","--path",afterForgetTarget.getFullPathName(),
                        "--name","After Forget CLI"}),
                        "external project save after forget CLI starts");
                    stage=17;
                }
            }else if(stage==17){
                const bool running=afterForgetSaveChild.isRunning();
                if(afterForgetSaveSeen=(afterForgetSaveSeen||running);(afterForgetSaveSeen&&!running)||expired){
                    afterForgetSaveResult.timedOut=running;
                    if(running)afterForgetSaveChild.kill();
                    afterForgetSaveResult.output=afterForgetSaveChild.readAllProcessOutput();
                    afterForgetSaveResult.exitCode=static_cast<int>(afterForgetSaveChild.getExitCode());
                    if(afterForgetSaveResult.timedOut){juce::MessageManager::getInstance()->stopDispatchLoop();return;}
                    loadCheck(startCli(afterForgetReopenChild,juce::StringArray{AION_CLI_PYTHON,cliScript.getFullPathName(),
                        "--root",nonemptyForgetRoot.getFullPathName(),"--instance",nonemptyForgetServer.id(),
                        "project","reopen","--replace"}),
                        "external project fresh reopen after forget CLI starts");
                    stage=18;
                }
            }else if(stage==18){
                const bool running=afterForgetReopenChild.isRunning();
                if(afterForgetReopenSeen=(afterForgetReopenSeen||running);(afterForgetReopenSeen&&!running)||expired){
                    afterForgetReopenResult.timedOut=running;
                    if(running)afterForgetReopenChild.kill();
                    afterForgetReopenResult.output=afterForgetReopenChild.readAllProcessOutput();
                    afterForgetReopenResult.exitCode=static_cast<int>(afterForgetReopenChild.getExitCode());
                    stage=19;
                }
            }else if(!recoveryCliDone){
                if(!recoveryCliStarted){
                    const auto recoveryState=recoverP->request(
                        {juce::JSON::parse(R"({"operation":"snapshot"})")});
                    if(static_cast<bool>(recoveryState["projectRecoveryAvailable"])){
                        // Refresh the intended fixture after any earlier autosave;
                        // autosave is disabled above so it cannot race this open.
                        loadCheck(target.copyFileTo(recoveryCliArchive),
                            "recovery CLI archive fixture refreshed");
                        recoveryCliStarted=true;
                        loadCheck(startCli(recoveryCliChild,juce::StringArray{AION_CLI_PYTHON,
                            cliScript.getFullPathName(),"--root",recoveryCliRoot.getFullPathName(),
                            "--instance",recoveryServer.id(),
                            "project","recover","--replace"}),
                            "external project recover CLI starts");
                    }else if(expired){
                        juce::MessageManager::getInstance()->stopDispatchLoop();return;
                    }
                }else{
                    const bool running=recoveryCliChild.isRunning();
                    if(running)recoveryCliSeen=true;
                    if((recoveryCliSeen&&!running)||expired){
                        recoveryCliResult.timedOut=running;
                        if(running)recoveryCliChild.kill();
                        recoveryCliResult.output=recoveryCliChild.readAllProcessOutput();
                        recoveryCliResult.exitCode=static_cast<int>(recoveryCliChild.getExitCode());
                        // One-shot: a timer tick already queued before the dispatch
                        // loop observes the quit must not drain the pipe a second
                        // time and overwrite the captured output with empty bytes.
                        recoveryCliDone=true;
                        juce::MessageManager::getInstance()->stopDispatchLoop();
                    }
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
        loadCheck(openedState["projectName"].toString()==manifestProjectName(target),
            "external CLI open adopts the manifest project name");
        loadCheck(openedState["tracks"][0]["name"].toString()==monoName,"external CLI open restores names");
        loadCheck(static_cast<int>(openedState["tracks"][1]["length"])==static_cast<int>(stereoSamples.size()/2),
            "external CLI open restores stereo PCM");
        loadCheck(!refusedResult.timedOut,"external project default-refusal CLI completed");
        loadCheck(refusedResult.exitCode==1,"external project default open refuses the stopped session");
        const auto refusedJson=juce::JSON::parse(refusedResult.output);
        loadCheck(!static_cast<bool>(refusedJson["ok"])
            &&refusedJson["error"].toString().containsIgnoreCase("empty"),
            "external CLI default refusal names the empty-session rule");
        loadCheck(!replaceResult.timedOut,"external project replace CLI completed");
        if(replaceResult.exitCode!=0)std::cerr<<replaceResult.output.toRawUTF8()<<'\n';
        loadCheck(replaceResult.exitCode==0,"external CLI --replace acceptance");
        const auto replaceJson=juce::JSON::parse(replaceResult.output);
        loadCheck(static_cast<bool>(replaceJson["applied"]),"external CLI --replace reports applied");
        const auto replacedState=openP->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
        loadCheck(replacedState["projectName"].toString()==manifestProjectName(target),
            "external CLI --replace adopts the manifest project name");
        loadCheck(replacedState["tracks"][0]["name"].toString()==monoName,
            "external CLI --replace restores names");
        loadCheck(static_cast<int>(replacedState["tracks"][1]["length"])
            ==static_cast<int>(stereoSamples.size()/2),
            "external CLI --replace restores stereo PCM");

        // Name semantics through the real CLI: an omitted --name saves the native
        // owner, an explicit empty name is distinct, and `project name` is the
        // shared validated update command.
        const auto checkCliOutcome=[&](const CliOutcome& outcome,const char* why){
            if(outcome.exitCode!=0)std::cerr<<outcome.output.toRawUTF8()<<'\n';
            loadCheck(!outcome.timedOut&&outcome.exitCode==0,why);
        };
        checkCliOutcome(omittedSaveResult,"CLI omitted-name save acceptance");
        loadCheck(manifestProjectName(omittedCliTarget)==juce::String("CLI Project"),
            "CLI omitted --name saves the native owner");
        checkCliOutcome(nameResult,"CLI project name acceptance");
        loadCheck(juce::JSON::parse(nameResult.output).getProperty("projectName",{}).toString()==cliUnicode,
            "CLI project name returns the accepted Unicode value");
        checkCliOutcome(unicodeSaveResult,"CLI omitted-name save after a Unicode name");
        loadCheck(manifestProjectName(unicodeCliTarget)==cliUnicode,
            "CLI omitted --name stores the Unicode native owner");
        checkCliOutcome(emptyNameResult,"CLI explicit empty name acceptance");
        loadCheck(juce::JSON::parse(emptyNameResult.output).getProperty("projectName",{}).toString().isEmpty(),
            "CLI explicit empty name clears the native owner");
        checkCliOutcome(emptySaveResult,"CLI omitted-name save after an empty name");
        loadCheck(manifestProjectName(emptyCliTarget).isEmpty(),
            "CLI omitted --name stores the explicit empty owner");
        // D2b35 real CLI reopen reuses the same admission: a nonempty stopped
        // session stays opt-in, and --replace opens the remembered archive.
        loadCheck(!reopenRefusedResult.timedOut,"external project reopen refusal CLI completed");
        loadCheck(reopenRefusedResult.exitCode==1,
            "external CLI reopen without --replace refuses a nonempty session");
        const auto reopenRefusedJson=juce::JSON::parse(reopenRefusedResult.output);
        loadCheck(!static_cast<bool>(reopenRefusedJson["ok"])
            &&reopenRefusedJson["error"].toString().containsIgnoreCase("replace"),
            "external CLI reopen refusal names --replace");
        loadCheck(!reopenReplaceResult.timedOut,"external project reopen --replace CLI completed");
        if(reopenReplaceResult.exitCode!=0)std::cerr<<reopenReplaceResult.output.toRawUTF8()<<'\n';
        loadCheck(reopenReplaceResult.exitCode==0,"external CLI reopen --replace acceptance");
        const auto reopenJson=juce::JSON::parse(reopenReplaceResult.output);
        loadCheck(static_cast<bool>(reopenJson["ok"])&&static_cast<bool>(reopenJson["applied"]),
            "external CLI reopen --replace reports applied");
        loadCheck(reopenJson["state"].toString()=="opened","external CLI reopen reports opened");
        const auto reopenState=openP->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
        loadCheck(reopenState["projectOpenState"].toString()=="opened",
            "external CLI reopen leaves the opened session");
        loadCheck(reopenState["tracks"][0]["name"].toString()==monoName,
            "external CLI reopen restores the archive names");
        // D2b35 real CLI forget: empty and nonempty sessions clear the pointer
        // without touching the archive/live take, reopen is refused, and a later
        // save repopulates the pointer so a fresh reopen succeeds.
        loadCheck(!emptyForgetResult.timedOut,"external project forget (empty) CLI completed");
        if(emptyForgetResult.exitCode!=0)std::cerr<<emptyForgetResult.output.toRawUTF8()<<'\n';
        loadCheck(emptyForgetResult.exitCode==0,"external CLI forget accepts an empty session");
        const auto emptyForgetJson=juce::JSON::parse(emptyForgetResult.output);
        loadCheck(static_cast<bool>(emptyForgetJson["ok"])
            &&static_cast<bool>(emptyForgetJson["forgotten"])
            &&!static_cast<bool>(emptyForgetJson["projectReopenAvailable"]),
            "external CLI empty forget clears and reports availability");
        loadCheck(!static_cast<bool>(emptyAfterForgetState["projectReopenAvailable"]),
            "external CLI empty forget clears native availability");
        loadCheck(!emptyReopenResult.timedOut,"external project reopen after empty forget CLI completed");
        if(emptyReopenResult.exitCode==0)std::cerr<<emptyReopenResult.output.toRawUTF8()<<'\n';
        loadCheck(emptyReopenResult.exitCode==1,"external CLI reopen after empty forget is refused");
        const auto emptyReopenJson=juce::JSON::parse(emptyReopenResult.output);
        loadCheck(!static_cast<bool>(emptyReopenJson["ok"])
            &&emptyReopenJson["error"].toString().containsIgnoreCase("recent"),
            "external CLI empty reopen after forget names the missing recent project");
        loadCheck(!nonemptyForgetResult.timedOut,"external project forget (nonempty) CLI completed");
        if(nonemptyForgetResult.exitCode!=0)std::cerr<<nonemptyForgetResult.output.toRawUTF8()<<'\n';
        loadCheck(nonemptyForgetResult.exitCode==0,"external CLI forget accepts a nonempty session");
        const auto nonemptyForgetJson=juce::JSON::parse(nonemptyForgetResult.output);
        loadCheck(static_cast<bool>(nonemptyForgetJson["ok"])
            &&static_cast<bool>(nonemptyForgetJson["forgotten"]),
            "external CLI nonempty forget replies success");
        const auto nonemptyAfterForget=nonemptyAfterForgetState;
        loadCheck(!static_cast<bool>(nonemptyAfterForget["projectReopenAvailable"])
            &&static_cast<bool>(nonemptyAfterForget["projectReopenForgetOk"]),
            "external CLI nonempty forget publishes the cleared snapshot");
        loadCheck(static_cast<int>(nonemptyAfterForget["tracks"][0]["length"])
            ==static_cast<int>(nonemptyBefore["tracks"][0]["length"])
            &&static_cast<int>(nonemptyAfterForget["tracks"][0]["waveformId"])
            ==static_cast<int>(nonemptyBefore["tracks"][0]["waveformId"]),
            "external CLI forget preserves the live take PCM identity");
        juce::MemoryBlock cliForgetArchiveAfter;
        loadCheck(nonemptyForgetArchive.loadFileAsData(cliForgetArchiveAfter),
            "CLI forget archive still readable");
        loadCheck(projectTestSha256(std::span<const std::uint8_t>(
            static_cast<const std::uint8_t*>(cliForgetArchiveAfter.getData()),cliForgetArchiveAfter.getSize()))
            ==cliForgetArchiveHash,"external CLI forget never mutates the archive");
        loadCheck(!nonemptyReopenResult.timedOut,"external project reopen after nonempty forget CLI completed");
        if(nonemptyReopenResult.exitCode==0)std::cerr<<nonemptyReopenResult.output.toRawUTF8()<<'\n';
        loadCheck(nonemptyReopenResult.exitCode==1,"external CLI reopen after nonempty forget is refused");
        const auto nonemptyReopenJson=juce::JSON::parse(nonemptyReopenResult.output);
        loadCheck(!static_cast<bool>(nonemptyReopenJson["ok"])
            &&nonemptyReopenJson["error"].toString().containsIgnoreCase("recent"),
            "external CLI nonempty reopen after forget names the missing recent project");
        loadCheck(!afterForgetSaveResult.timedOut,"external project save after forget CLI completed");
        if(afterForgetSaveResult.exitCode!=0)std::cerr<<afterForgetSaveResult.output.toRawUTF8()<<'\n';
        loadCheck(afterForgetSaveResult.exitCode==0,"external CLI save after forget accepted");
        const auto afterForgetSaveJson=juce::JSON::parse(afterForgetSaveResult.output);
        loadCheck(static_cast<bool>(afterForgetSaveJson["applied"]),
            "external CLI save after forget repopulates the recent pointer");
        loadCheck(static_cast<bool>(nonemptySnap()["projectReopenAvailable"]),
            "external CLI save repopulates native reopen availability");
        loadCheck(!afterForgetReopenResult.timedOut,"external project fresh reopen after forget CLI completed");
        if(afterForgetReopenResult.exitCode!=0)std::cerr<<afterForgetReopenResult.output.toRawUTF8()<<'\n';
        loadCheck(afterForgetReopenResult.exitCode==0,"external CLI fresh reopen after forget accepted");
        const auto afterForgetReopenJson=juce::JSON::parse(afterForgetReopenResult.output);
        loadCheck(static_cast<bool>(afterForgetReopenJson["applied"])
            &&afterForgetReopenJson["state"].toString()=="opened",
            "external CLI fresh reopen after forget opens the new archive");
        loadCheck(static_cast<int>(nonemptySnap()["tracks"][0]["length"])==5,
            "external CLI fresh reopen after forget restores the take");
        loadCheck(recoveryCliStarted&&recoveryCliSeen,
            "external project recover CLI ran");
        loadCheck(!recoveryCliResult.timedOut,"external project recover CLI completed");
        if(recoveryCliResult.exitCode!=0)std::cerr<<recoveryCliResult.output.toRawUTF8()<<'\n';
        loadCheck(recoveryCliResult.exitCode==0,"external project recover CLI acceptance");
        const auto recoveryCliJson=juce::JSON::parse(recoveryCliResult.output);
        if(!(static_cast<bool>(recoveryCliJson["ok"])
            &&static_cast<bool>(recoveryCliJson["applied"])
            &&recoveryCliJson["state"].toString()=="opened"))
            std::cerr<<"recovery CLI output: "<<recoveryCliResult.output.toRawUTF8()<<'\n';
        loadCheck(static_cast<bool>(recoveryCliJson["ok"])
            &&static_cast<bool>(recoveryCliJson["applied"])
            &&recoveryCliJson["state"].toString()=="opened",
            "external CLI recover reports the opened recovery archive");
        const auto recoveredCliState=recoverP->request(
            {juce::JSON::parse(R"({"operation":"snapshot"})")});
        loadCheck(recoveredCliState["tracks"][0]["name"].toString()==monoName,
            "external CLI recover restores the stored names");
        loadCheck(static_cast<int>(recoveredCliState["tracks"][1]["length"])
            ==static_cast<int>(stereoSamples.size()/2),
            "external CLI recover restores the stored stereo PCM");
        loadCheck(!static_cast<bool>(recoveredCliState["projectReopenAvailable"]),
            "external CLI recover never adds the recovery archive to recent projects");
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
        rejectStateVariant("bad-input-fx-library-version.aionp",[&](juce::ValueTree& tree){
            auto library=tree.getChildWithName("MixerState").getChild(1);
            loadCheck(library.hasType("InputFxLibrary"),"fixture input FX library node");
            library.setProperty("version","4",nullptr);
        },"unknown input FX library version","preset library");
        rejectStateVariant("duplicate-input-fx-preset-name.aionp",[&](juce::ValueTree& tree){
            auto library=tree.getChildWithName("MixerState").getChild(1);
            loadCheck(library.hasType("InputFxLibrary")&&library.getNumChildren()==3,
                "fixture input FX library entries");
            loadCheck(library.getChild(0).getProperty("name").toString()==presetLeadRenamedName,
                "fixture duplicate targets the renamed UTF-8 preset");
            library.getChild(1).setProperty("name",library.getChild(0).getProperty("name"),nullptr);
        },"duplicate input FX preset name","duplicate");
        rejectStateVariant("blank-input-fx-preset-name.aionp",[&](juce::ValueTree& tree){
            auto library=tree.getChildWithName("MixerState").getChild(1);
            loadCheck(library.hasType("InputFxLibrary")&&library.getNumChildren()==3,
                "fixture blank input FX library entries");
            library.getChild(0).setProperty("name","   ",nullptr);
        },"blank input FX preset name","preset name");
        rejectStateVariant("overlong-input-fx-preset-name.aionp",[&](juce::ValueTree& tree){
            auto library=tree.getChildWithName("MixerState").getChild(1);
            loadCheck(library.hasType("InputFxLibrary")&&library.getNumChildren()==3,
                "fixture overlong input FX library entries");
            library.getChild(0).setProperty("name",juce::String::repeatedString("x",65),nullptr);
        },"overlong input FX preset name","preset name");
        rejectStateVariant("bad-input-fx-preset-chain.aionp",[&](juce::ValueTree& tree){
            auto library=tree.getChildWithName("MixerState").getChild(1);
            loadCheck(library.hasType("InputFxLibrary")&&library.getNumChildren()==3,
                "fixture input FX library chain");
            auto values=library.getChild(0).getChildWithName("FxSlots")
                .getChild(0).getChildWithName("Parameters");
            loadCheck(values.isValid(),"fixture input FX preset parameters");
            values.setProperty("p1Gain","25",nullptr);
        },"out-of-range input FX preset EQ","outside range");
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
        // Preset library order is part of saved state and any valid permutation
        // with unique stable IDs/names must inspect successfully.
        acceptStateVariant("reordered-input-fx-presets.aionp",[&](juce::ValueTree& tree){
            auto library=tree.getChildWithName("MixerState").getChild(1);
            loadCheck(library.hasType("InputFxLibrary")&&library.getNumChildren()==3,
                "fixture reordered input FX library entries");
            auto moved=library.getChild(0).createCopy();
            library.removeChild(0,nullptr);
            library.appendChild(moved,nullptr);
            loadCheck(library.getChild(2).getProperty("id").toString()=="1"
                &&library.getChild(0).getProperty("id").toString()=="4",
                "fixture reordered input FX preset IDs");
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
        // Large processor state belongs on the heap; the Windows main-thread
        // stack cannot hold another complete instance beside this test's locals.
        auto restored=std::make_unique<AionProcessor>(AionProcessor::ExportDestination{},AionProcessor::OutputLatencyReader{},
            nullptr,nullptr,root.getChildFile("recent-restored.json"),root.getChildFile("recovery-restored"));
        requireIsolatedProjectRecovery(*restored,root,"state round-trip recovery path is isolated");
        restored->setPlayConfigDetails(2,2,48000,block);restored->prepareToPlay(48000,block);
        restored->setStateInformation(stateBytes.data(),static_cast<int>(stateBytes.size()));
        juce::AudioBuffer<float> restoredAudio(2,block);juce::MidiBuffer restoredMidi;
        auto restoredState=juce::var{};
        for(unsigned n=0;n<4000;++n){
            restoredState=restored->request({juce::JSON::parse(R"({"operation":"snapshot"})")});
            if(static_cast<int>(restoredState["afxCount"])==1)break;
            restoredAudio.clear();restored->processBlock(restoredAudio,restoredMidi);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loadCheck(std::abs(static_cast<double>(restoredState["masterGain"])-1.25)<1e-6,"state round-trip master");
        loadCheck(static_cast<int>(restoredState["midi"]["eqTrack"])==3,"state round-trip MIDI config");
        loadCheck(static_cast<int>(restoredState["afxCount"])==1,"state round-trip AFX registry");
        const auto restoredMixer=restoredState.getProperty("mixer",{});
        auto* restoredPresets=restoredMixer.getProperty("presets",{}).getArray();
        loadCheck(static_cast<int>(restoredMixer.getProperty("version",{}))==3
            &&restoredPresets!=nullptr&&restoredPresets->size()==3
            &&static_cast<juce::int64>((*restoredPresets)[0].getProperty("id",{}))==1
            &&(*restoredPresets)[0].getProperty("name",{}).toString()==presetLeadRenamedName
            &&static_cast<juce::int64>((*restoredPresets)[1].getProperty("id",{}))==4
            &&(*restoredPresets)[1].getProperty("name",{}).toString()==presetLeadCopyName
            &&static_cast<juce::int64>((*restoredPresets)[2].getProperty("id",{}))==3
            &&(*restoredPresets)[2].getProperty("name",{}).toString()=="Guitar DI",
            "state round-trip restores the reordered v3 Input FX preset library");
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
    // Authorized overwrite replaces a read-only existing archive with a new
    // complete archive and leaves no staged temporary or backup file.
    const auto readOnlyTarget=root.getChildFile("readonly-overwrite.aionp");
    loadCheck(readOnlyTarget.replaceWithText("old-readonly-archive"),"read-only project fixture");
    loadCheck(readOnlyTarget.setReadOnly(true),"read-only project fixture marks target read-only");
    const auto readOnlyReply=saveTo(readOnlyTarget,true,"Read-only overwrite");
    loadCheck(readOnlyReply["ok"]&&readOnlyReply["queued"],"read-only explicit overwrite admitted");
    const auto readOnlyState=waitSave(readOnlyReply,"read-only explicit overwrite terminal");
    loadCheck(readOnlyState["projectSaveState"].toString()=="saved","read-only explicit overwrite saved");
    loadCheck(readOnlyState["projectSaveStatus"].toString()=="Project saved: readonly-overwrite.aionp",
        "read-only explicit overwrite reports clean saved status");
    loadCheck(manifestProjectName(readOnlyTarget)=="Read-only overwrite",
        "read-only explicit overwrite publishes the new archive");
    loadCheck(readOnlyTarget.getSize()>0&&juce::ZipFile(readOnlyTarget).getNumEntries()>=4,
        "read-only explicit overwrite publishes a complete archive");
    loadCheck(readOnlyTarget.loadFileAsString()!="old-readonly-archive",
        "read-only explicit overwrite replaces the prior bytes");
    loadCheck(root.findChildFiles(juce::File::findFiles,false,"readonly-overwrite.aionp_temp*").isEmpty()
        &&root.findChildFiles(juce::File::findFiles,false,"readonly-overwrite.aionp.aion-backup*").isEmpty(),
        "read-only explicit overwrite leaves no temporary or backup files");
    inspectArchiveWithExternalPython(readOnlyTarget);
    juce::MemoryBlock readOnlyBaseline;loadCheck(readOnlyTarget.loadFileAsData(readOnlyBaseline),
        "read-only explicit overwrite baseline archive read");
    // A publication failure after staging a read-only previous archive restores
    // it unchanged and leaves no temporary or backup file.
    loadCheck(readOnlyTarget.setReadOnly(true),"publication failure target marked read-only");
    p->injectProjectSaveFailureForTest(AionProcessor::ProjectSaveInjectedFailure::publication);
    auto publicationReply=saveTo(readOnlyTarget,true,"Publication failure");
    loadCheck(publicationReply["ok"]&&publicationReply["queued"],"publication failure save admitted");
    auto publicationState=waitSave(publicationReply,"publication failure terminal");
    loadCheck(publicationState["projectSaveState"].toString()=="failed"
        &&publicationState["projectSaveStatus"].toString().contains("injected publication failure"),
        "publication failure fails clearly");
    juce::MemoryBlock afterPublicationFailure;loadCheck(readOnlyTarget.loadFileAsData(afterPublicationFailure),
        "publication failure target read");
    loadCheck(afterPublicationFailure==readOnlyBaseline&&!readOnlyTarget.hasWriteAccess(),
        "publication failure restores the read-only previous archive unchanged");
    loadCheck(root.findChildFiles(juce::File::findFiles,false,"readonly-overwrite.aionp_temp*").isEmpty()
        &&root.findChildFiles(juce::File::findFiles,false,"readonly-overwrite.aionp.aion-backup*").isEmpty(),
        "publication failure leaves no temporary or backup files");
    loadCheck(readOnlyTarget.setReadOnly(false),"publication restoration fixture clears read-only");
    // A post-publication backup cleanup failure keeps the complete new archive,
    // reports explicit recovery and names the surviving backup.
    const auto cleanupTarget=root.getChildFile("cleanup-recovery.aionp");
    loadCheck(cleanupTarget.replaceWithText("old-cleanup-archive"),"cleanup recovery fixture");
    loadCheck(cleanupTarget.setReadOnly(true),"cleanup recovery target marked read-only");
    p->injectProjectSaveFailureForTest(AionProcessor::ProjectSaveInjectedFailure::backupCleanup);
    auto cleanupReply=saveTo(cleanupTarget,true,"Cleanup recovery");
    loadCheck(cleanupReply["ok"]&&cleanupReply["queued"],"backup cleanup save admitted");
    auto cleanupState=waitSave(cleanupReply,"backup cleanup terminal");
    const auto cleanupStatus=cleanupState["projectSaveStatus"].toString();
    const auto cleanupLeftovers=root.findChildFiles(juce::File::findFiles,false,
        "cleanup-recovery.aionp.aion-backup*");
    loadCheck(cleanupState["projectSaveState"].toString()=="saved"
        &&cleanupStatus.containsIgnoreCase("cleanup recovery")
        &&cleanupStatus.containsIgnoreCase("backup")
        &&cleanupStatus!="Project saved: cleanup-recovery.aionp",
        "backup cleanup failure reports explicit recovery status");
    loadCheck(manifestProjectName(cleanupTarget)=="Cleanup recovery"
        &&cleanupTarget.getSize()>0&&juce::ZipFile(cleanupTarget).getNumEntries()>=4,
        "backup cleanup failure keeps the complete new archive");
    loadCheck(cleanupLeftovers.size()==1
        &&cleanupStatus.contains(cleanupLeftovers[0].getFileName())
        &&root.findChildFiles(juce::File::findFiles,false,"cleanup-recovery.aionp_temp*").isEmpty(),
        "backup cleanup failure names the surviving backup and leaves no temporary");
    if(cleanupLeftovers.size()==1){
        loadCheck(cleanupLeftovers[0].loadFileAsString()=="old-cleanup-archive",
            "backup cleanup failure leaves the staged previous archive");
        (void)cleanupLeftovers[0].setReadOnly(false);
        loadCheck(cleanupLeftovers[0].deleteFile(),"backup cleanup failure fixture cleanup");
    }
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
    // Audit: a chooser pins the save intent before later accepted name edits.
    // Selecting its destination must not move that admission fence forward.
    const auto chooserRaceTarget=root.getChildFile("chooser-name-race.aionp");
    *lateCallback={};
    auto chooserRace=send(object({{"operation","project"},{"action","save"},
        {"projectName","older chooser name"}}));
    loadCheck(chooserRace["ok"]&&*lateCallback,"name-race chooser opened");
    loadCheck(setProjectName("newer edit while chooser open")["ok"],
        "new project name accepted while chooser is open");
    (*lateCallback)(chooserRaceTarget);
    state=waitFor([](const juce::var& value){
        return !static_cast<bool>(value["projectSaveBusy"])
            &&value["projectSaveState"].toString()=="saved";
    },"name-race chooser save terminal");
    loadCheck(state["projectName"].toString()=="newer edit while chooser open",
        "older chooser save completion preserves a newer accepted project-name edit");
    loadCheck(manifestProjectName(chooserRaceTarget)==juce::String("older chooser name"),
        "older chooser archive keeps its admitted explicit name");
    // The same admission fence applies when the request omitted a name: the save
    // keeps the owner value admitted with the chooser, while the newer accepted
    // edit remains the current owner.
    const auto chooserOmittedTarget=root.getChildFile("chooser-name-omitted.aionp");
    loadCheck(setProjectName("omitted chooser admitted")["ok"],
        "omitted-name chooser fixture name accepted");
    *lateCallback={};
    auto omittedChooser=send(object({{"operation","project"},{"action","save"}}));
    loadCheck(omittedChooser["ok"]&&*lateCallback,"omitted-name chooser opened");
    loadCheck(setProjectName("newer omitted edit")["ok"],
        "new project name accepted while omitted-name chooser is open");
    (*lateCallback)(chooserOmittedTarget);
    state=waitFor([](const juce::var& value){
        return !static_cast<bool>(value["projectSaveBusy"])
            &&value["projectSaveState"].toString()=="saved";
    },"omitted-name chooser save terminal");
    loadCheck(state["projectName"].toString()=="newer omitted edit",
        "omitted chooser completion preserves a newer accepted project-name edit");
    loadCheck(manifestProjectName(chooserOmittedTarget)==juce::String("omitted chooser admitted"),
        "omitted chooser archive keeps the admitted owner name");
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

    // A newer accepted name edit must survive an older save completion. The
    // admitted archive still holds the name captured at save admission.
    const juce::File staleNameTarget=root.getChildFile("stale-name.aionp");
    const auto olderName=juce::String::fromUTF8("Nombre antiguo \xC3\x91");
    const auto newerName=juce::String::fromUTF8("Nombre nuevo \xC3\xA9");
    p->pauseProjectSaveValidationForTest(true);
    reply=saveTo(staleNameTarget,false,olderName);
    loadCheck(reply["ok"],"stale-name save admitted");
    for(unsigned n=0;n<4000&&!p->projectSaveValidationPausedForTest();++n){
        pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    loadCheck(p->projectSaveValidationPausedForTest(),"stale-name validation paused");
    loadCheck(setProjectName(newerName)["ok"],"newer name accepted during save");
    p->pauseProjectSaveValidationForTest(false);
    state=waitSave(reply,"stale-name save terminal");
    loadCheck(state["projectSaveState"].toString()=="saved","name edit does not invalidate the audio snapshot");
    loadCheck(state["projectName"].toString()==newerName,"stale save completion keeps the newer name");
    loadCheck(manifestProjectName(staleNameTarget)==olderName,"archive keeps the admitted save name");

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
    // The reconfigure republishes every effect/preset owner. Let that bounded
    // restore settle before admitting the next save, so the admission check is
    // deterministic instead of depending on how many blocks the held save took.
    for(unsigned n=0;n<4000&&!p->effectsAndPresetSettledForTest();++n){
        pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    loadCheck(p->effectsAndPresetSettledForTest(),"reconfigured effects and preset settle");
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
    if(!reply["ok"])std::cerr<<"reconfigure save refused: "<<juce::JSON::toString(reply,true)<<'\n';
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
    runTestSection([&]{
        struct OpenHarness {
            juce::File recoveryDirectory=projectRecoveryTestDirectory("open");
            std::unique_ptr<AionProcessor> processor=std::make_unique<AionProcessor>(
                AionProcessor::ExportDestination{},AionProcessor::OutputLatencyReader{},
                nullptr,nullptr,projectRecentTestFile("open"),recoveryDirectory);
            juce::AudioBuffer<float> audio;
            juce::MidiBuffer midi;
            OpenHarness(int blockSize,double rate){
                requireIsolatedProjectRecovery(*processor,recoveryDirectory,"open harness path is isolated");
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
        const auto targetProjectName=manifestProjectName(target);
        auto reply=openReply(reopened,target);
        loadCheck(reply["ok"]&&reply["queued"],"product project open admitted");
        auto state=waitOpen(reopened,reply,"product project open terminal");
        loadCheck(state["projectOpenState"].toString()=="opened",
            (juce::String("product project open: ")+state["projectOpenStatus"].toString()).toRawUTF8());
        loadCheck(state["projectName"].toString()==targetProjectName,"open adopts the manifest project name");
        loadCheck(static_cast<juce::int64>(state["projectNameRevision"])>0,
            "open metadata carries a native revision");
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
        {
            const auto restoredMixer=state.getProperty("mixer",{});
            loadCheck(std::abs(static_cast<double>(restoredMixer.getProperty("monitorLevel",{}))-0.5)<1e-9,
                "open restores saved mixer monitor level");
            auto* restoredInputs=restoredMixer.getProperty("inputs",{}).getArray();
            loadCheck(restoredInputs!=nullptr&&restoredInputs->size()==1,
                "open restores one mixer strip");
            const auto restoredStrip=(*restoredInputs)[0];
            loadCheck(restoredStrip.getProperty("sourceMode",{}).toString()=="mono-right"
                &&std::abs(static_cast<double>(restoredStrip.getProperty("trim",{}))-0.75)<1e-9
                &&std::abs(static_cast<double>(restoredStrip.getProperty("fader",{}))-1.25)<1e-9
                &&std::abs(static_cast<double>(restoredStrip.getProperty("pan",{}))-3.0)<1e-9
                &&static_cast<bool>(restoredStrip.getProperty("mute",{}))
                &&!static_cast<bool>(restoredStrip.getProperty("solo",{}))
                &&restoredStrip.getProperty("loopCaptureTap",{}).toString()=="dry",
                "open restores saved mixer strip values");
            const auto adoptedMixer=reopened.processor->inspectAudioThread().inputStrip;
            loadCheck(adoptedMixer.inputId==0
                &&adoptedMixer.sourceMode==aion::InputSourceMode::monoRight
                &&adoptedMixer.trim==0.75f&&adoptedMixer.fader==1.25f
                &&adoptedMixer.pan==3.0f&&adoptedMixer.mute&&!adoptedMixer.solo
                &&adoptedMixer.loopCaptureTap==aion::LoopCaptureTap::dry,
                "open adopts the saved mixer strip on the audio owner");
            auto* restoredFxSlots=restoredStrip.getProperty("fxSlots",{}).getArray();
            juce::var driveSlot;
            if(restoredFxSlots)for(const auto& slot: *restoredFxSlots)
                if(static_cast<int>(slot.getProperty("slot",{}))==3)driveSlot=slot;
            loadCheck(driveSlot.isObject()
                &&driveSlot.getProperty("backend",{}).toString()=="native:drive"
                &&static_cast<bool>(driveSlot.getProperty("enabled",{}))
                &&driveSlot.getProperty("preset",{}).toString()=="tube-warmth"
                &&std::abs(static_cast<double>(driveSlot.getProperty("parameters",{})
                    .getProperty("amount",{}))-20)<1e-9
                &&std::abs(static_cast<double>(driveSlot.getProperty("parameters",{})
                    .getProperty("mix",{}))-.8)<1e-9,
                "open restores saved Drive slot state");
            juce::var reverbSlot;
            if(restoredFxSlots)for(const auto& slot: *restoredFxSlots)
                if(static_cast<int>(slot.getProperty("slot",{}))==2)reverbSlot=slot;
            loadCheck(reverbSlot.isObject()
                &&reverbSlot.getProperty("backend",{}).toString()=="native:reverb"
                &&static_cast<bool>(reverbSlot.getProperty("enabled",{}))
                &&reverbSlot.getProperty("preset",{}).toString()=="hall"
                &&std::abs(static_cast<double>(reverbSlot.getProperty("parameters",{})
                    .getProperty("mix",{}))-.5)<1e-9
                &&std::abs(static_cast<double>(reverbSlot.getProperty("parameters",{})
                    .getProperty("duration",{}))-2.5)<1e-9
                &&std::abs(static_cast<double>(reverbSlot.getProperty("parameters",{})
                    .getProperty("damp",{}))-5500)<1e-9,
                "open restores saved Reverb slot state");
            juce::var duskSlot;
            if(restoredFxSlots)for(const auto& slot: *restoredFxSlots)
                if(static_cast<int>(slot.getProperty("slot",{}))==1)duskSlot=slot;
            loadCheck(duskSlot.isObject()
                &&duskSlot.getProperty("backend",{}).toString()=="native:dusk"
                &&static_cast<bool>(duskSlot.getProperty("enabled",{}))
                &&duskSlot.getProperty("preset",{}).toString()=="ghost-choir"
                &&std::abs(static_cast<double>(duskSlot.getProperty("parameters",{})
                    .getProperty("time",{}))-980)<1e-9
                &&std::abs(static_cast<double>(duskSlot.getProperty("parameters",{})
                    .getProperty("haunt",{}))-413)<1e-9
                &&std::abs(static_cast<double>(duskSlot.getProperty("parameters",{})
                    .getProperty("grainSize",{}))-.8)<1e-9,
                "open restores saved Dusk slot state");
        }
        {
            const auto restoredMixer=state.getProperty("mixer",{});
            loadCheck(static_cast<int>(restoredMixer.getProperty("version",{}))==3,
                "open restores MixerState v3");
            auto* restoredPresets=restoredMixer.getProperty("presets",{}).getArray();
            loadCheck(restoredPresets!=nullptr&&restoredPresets->size()==3
                &&static_cast<juce::int64>((*restoredPresets)[0].getProperty("id",{}))==1
                &&(*restoredPresets)[0].getProperty("name",{}).toString()==presetLeadRenamedName
                &&static_cast<juce::int64>((*restoredPresets)[1].getProperty("id",{}))==4
                &&(*restoredPresets)[1].getProperty("name",{}).toString()==presetLeadCopyName
                &&static_cast<juce::int64>((*restoredPresets)[2].getProperty("id",{}))==3
                &&(*restoredPresets)[2].getProperty("name",{}).toString()=="Guitar DI",
                "open restores the reordered v3 Input FX preset library IDs and UTF-8 names");
            const auto fullPresets=command(reopened,juce::JSON::parse(
                R"({"operation":"mixer","action":"presets"})"));
            auto* stored=fullPresets.getProperty("presets",{}).getArray();
            loadCheck(fullPresets["ok"]&&stored!=nullptr&&stored->size()==3,
                "open read-only presets action lists the restored library");
            auto* leadFx=stored?(*stored)[0].getProperty("fxSlots",{}).getArray():nullptr;
            auto* copyFx=stored?(*stored)[1].getProperty("fxSlots",{}).getArray():nullptr;
            auto* guitarFx=stored?(*stored)[2].getProperty("fxSlots",{}).getArray():nullptr;
            loadCheck(leadFx!=nullptr&&leadFx->size()==1
                &&static_cast<int>((*leadFx)[0].getProperty("slot",{}))==0
                &&std::abs(static_cast<double>((*leadFx)[0].getProperty("parameters",{})
                    .getProperty("p1Gain",{}))-9)<1e-6,
                "open preserves the saved Lead preset FX chain");
            loadCheck(guitarFx!=nullptr&&guitarFx->size()==2
                &&static_cast<int>((*guitarFx)[1].getProperty("slot",{}))==2
                &&std::abs(static_cast<double>((*guitarFx)[1].getProperty("parameters",{})
                    .getProperty("p1Gain",{}))+3)<1e-6,
                "open preserves the saved multi-slot preset FX chain");
            loadCheck(copyFx!=nullptr&&copyFx->size()==1
                &&static_cast<int>((*copyFx)[0].getProperty("slot",{}))==0
                &&std::abs(static_cast<double>((*copyFx)[0].getProperty("parameters",{})
                    .getProperty("p1Gain",{}))-9)<1e-6,
                "open preserves the saved duplicated UTF-8 preset FX chain");
        }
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
        {
            const auto beforeApply=reopened.snapshot();
            const auto beforeStrip=(*beforeApply.getProperty("mixer",{})
                .getProperty("inputs",{}).getArray())[0];
            loadCheck(std::abs(static_cast<double>(beforeStrip.getProperty("trim",{}))-0.75)<1e-9,
                "open restored mixer strip precondition");
            const auto applied=command(reopened,juce::JSON::parse(
                R"({"operation":"mixer","action":"applyPreset","inputId":0,"presetId":1})"));
            loadCheck(applied["ok"],"open restored Lead preset applies");
            const auto appliedState=reopened.snapshot();
            const auto appliedStrip=(*appliedState.getProperty("mixer",{}).getProperty("inputs",{})
                .getArray())[0];
            auto* appliedFx=appliedStrip.getProperty("fxSlots",{}).getArray();
            loadCheck(appliedFx!=nullptr&&appliedFx->size()==1
                &&static_cast<int>((*appliedFx)[0].getProperty("slot",{}))==0
                &&std::abs(static_cast<double>((*appliedFx)[0].getProperty("parameters",{})
                    .getProperty("p1Gain",{}))-9)<1e-6,
                "applying a restored preset restores its stored FX chain");
            loadCheck(std::abs(static_cast<double>(appliedStrip.getProperty("trim",{}))-0.75)<1e-9
                &&std::abs(static_cast<double>(appliedStrip.getProperty("fader",{}))-1.25)<1e-9
                &&std::abs(static_cast<double>(appliedStrip.getProperty("pan",{}))-3.0)<1e-9
                &&static_cast<bool>(appliedStrip.getProperty("mute",{}))
                &&!static_cast<bool>(appliedStrip.getProperty("solo",{}))
                &&appliedStrip.getProperty("loopCaptureTap",{}).toString()=="dry"
                &&std::abs(static_cast<double>(appliedState.getProperty("mixer",{})
                    .getProperty("monitorLevel",{}))-0.5)<1e-9,
                "applying a restored preset preserves strip and monitor fields");
            const auto afterOpenSaved=command(reopened,juce::JSON::parse(
                R"({"operation":"mixer","action":"savePreset","inputId":0,"name":"After Open"})"));
            loadCheck(afterOpenSaved["ok"]
                &&static_cast<juce::int64>(afterOpenSaved.getProperty("preset",{})
                    .getProperty("id",{}))==5,
                "open preserves the monotonic v3 preset ID anchor");
            const auto afterSaveState=reopened.pump();
            auto* afterPresets=afterSaveState.getProperty("mixer",{})
                .getProperty("presets",{}).getArray();
            loadCheck(afterPresets!=nullptr&&afterPresets->size()==4
                &&static_cast<juce::int64>((*afterPresets)[3].getProperty("id",{}))==5
                &&(*afterPresets)[3].getProperty("name",{}).toString()=="After Open",
                "post-open preset save publishes the continued ID");
            const auto cleanupPreset=command(reopened,juce::JSON::parse(
                R"({"operation":"mixer","action":"deletePreset","inputId":0,"presetId":5})"));
            loadCheck(cleanupPreset["ok"],"post-open preset cleanup succeeds");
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
        const auto cancelledProjectName=juce::String::fromUTF8("Cancelado \xC3\x91");
        loadCheck(command(cancelled,object({{"operation","project"},{"action","name"},
            {"projectName",cancelledProjectName}}))["ok"],"cancelled-open fixture name");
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
        loadCheck(state["projectName"].toString()==cancelledProjectName,
            "cancelled open preserves the current project name");
        loadCheck(static_cast<int>(state["tracks"][0]["length"])==0,"cancelled open adopts no PCM");
        reply=openReply(cancelled,target);
        state=waitOpen(cancelled,reply,"fresh project open after cancellation");
        loadCheck(state["projectOpenState"].toString()=="opened","fresh project open after cancellation recovers");
        loadCheck(state["projectName"].toString()==manifestProjectName(target),
            "fresh open adopts the manifest name after cancellation");

        // A prepare-stage failure restores the previous empty-session settings.
        OpenHarness failed(block,48000);
        const auto failedProjectName=juce::String::fromUTF8("Fallido \xC3\xBA");
        loadCheck(command(failed,object({{"operation","project"},{"action","name"},
            {"projectName",failedProjectName}}))["ok"],"failed-open fixture name");
        failed.processor->request({juce::JSON::parse(R"({"operation":"setParameter","id":"masterGain","value":0.75})")});
        failed.processor->injectProjectOpenFailureForTest(AionProcessor::ProjectOpenInjectedFailure::prepare);
        reply=openReply(failed,target);
        state=waitOpen(failed,reply,"prepare-failure project open terminal");
        loadCheck(state["projectOpenState"].toString()=="failed","prepare failure is reported");
        loadCheck(std::abs(static_cast<double>(state["masterGain"])-0.75)<1e-6,
            "prepare failure restores previous settings");
        loadCheck(state["projectName"].toString()==failedProjectName,
            "prepare failure preserves the current project name");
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
        const auto racedProjectName=juce::String::fromUTF8("Proyecto nuevo \xC3\x91");
        loadCheck(command(raced,object({{"operation","project"},{"action","name"},
            {"projectName",racedProjectName}}))["ok"],"metadata-race project name accepted");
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
        loadCheck(state["projectName"].toString()==racedProjectName,
            "metadata race preserves the newer project name");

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
    });

    // D2b33 S3b: confirmed replacement of an entirely idle stopped session through
    // the shared processor path. The archive above carries exact mono/stereo PCM,
    // Unicode names, controls, EQ/AFX, MIDI and global APVTS state.
    runTestSection([&]{
        struct ReplaceHarness {
            juce::File recoveryDirectory=projectRecoveryTestDirectory("replace");
            std::unique_ptr<AionProcessor> processor=std::make_unique<AionProcessor>(
                AionProcessor::ExportDestination{},AionProcessor::OutputLatencyReader{},
                nullptr,nullptr,projectRecentTestFile("replace"),recoveryDirectory);
            juce::AudioBuffer<float> audio;
            juce::MidiBuffer midi;
            ReplaceHarness(int blockSize,double rate){
                requireIsolatedProjectRecovery(*processor,recoveryDirectory,"replace harness path is isolated");
                audio.setSize(2,blockSize);
                // No native input: MULT value 0 exercises the stored-double edit
                // (and its history lease) instead of starting a capture.
                processor->setPlayConfigDetails(0,2,rate,blockSize);
                processor->prepareToPlay(rate,blockSize);
                pump();
            }
            juce::var snapshot(){return processor->request({juce::JSON::parse(R"({"operation":"snapshot"})")});}
            juce::var pump(){
                audio.clear();midi.clear();
                const auto before=operations;watching=true;
                processor->processBlock(audio,midi);watching=false;
                loadCheck(operations==before,"project replacement zero callback allocation/free");
                return snapshot();
            }
        };
        const auto post=[&](ReplaceHarness& harness,juce::var request){
            auto* value=request.getDynamicObject();loadCheck(value!=nullptr,"replacement command object");
            if(!value->hasProperty("generation"))
                value->setProperty("generation",harness.snapshot()["generation"]);
            if(!value->hasProperty("expiresAt"))
                value->setProperty("expiresAt",static_cast<double>(juce::Time::currentTimeMillis()+4000));
            return harness.processor->request({request});
        };
        const auto openPath=[&](ReplaceHarness& harness,const juce::File& archive,bool replace){
            auto request=juce::JSON::parse(R"({"operation":"project","action":"open"})");
            request.getDynamicObject()->setProperty("path",archive.getFullPathName());
            if(replace)request.getDynamicObject()->setProperty("replace",true);
            return post(harness,std::move(request));
        };
        const auto openChooser=[&](ReplaceHarness& harness){
            auto request=juce::JSON::parse(R"({"operation":"project","action":"open","replace":true})");
            return post(harness,std::move(request));
        };
        const auto waitOpen=[&](ReplaceHarness& harness,const juce::var& reply,const char* why){
            const auto wanted=static_cast<int>(reply["requestId"]);
            for(unsigned n=0;n<12000;++n){
                const auto state=harness.pump();
                if(static_cast<int>(state["projectOpenRequest"])==wanted
                    &&!static_cast<bool>(state["projectOpenBusy"]))return state;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(false,why);return harness.snapshot();
        };
        const auto waitAwaitingReplace=[&](ReplaceHarness& harness,const juce::var& reply){
            const auto wanted=static_cast<int>(reply["requestId"]);
            juce::var state;
            for(unsigned n=0;n<12000;++n){
                state=harness.pump();
                if(state["projectOpenState"].toString()=="awaitingReplace"
                    &&static_cast<int>(state["projectOpenRequest"])==wanted)return state;
                if(static_cast<int>(state["projectOpenRequest"])==wanted
                    &&!static_cast<bool>(state["projectOpenBusy"]))
                    loadCheck(false,(juce::String("replacement never requested confirmation: ")
                        +state["projectOpenState"].toString()+" "+state["projectOpenStatus"].toString()).toRawUTF8());
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(false,(juce::String("replacement confirmation stage timeout: ")
                +state["projectOpenState"].toString()+" "+state["projectOpenStatus"].toString()).toRawUTF8());
            return state;
        };
        const auto confirmOpen=[&](ReplaceHarness& harness,const juce::var& current,unsigned requestId){
            auto request=juce::JSON::parse(R"({"operation":"project","action":"confirmOpen"})");
            request.getDynamicObject()->setProperty("requestId",static_cast<juce::int64>(requestId));
            request.getDynamicObject()->setProperty("generation",current["generation"]);
            return harness.processor->request({request});
        };
        const auto waitPcm=[&](ReplaceHarness& harness,unsigned track,aion::WavExport& out,const char* why){
            loadCheck(harness.processor->exportClipFloatForTest(track),why);
            for(unsigned n=0;n<8000;++n){
                if(harness.processor->takeClipFloatForTest(track,out))return;
                harness.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(false,why);
        };
        const auto loadWav=[&](ReplaceHarness& harness,unsigned track,const juce::File& file,const char* why){
            auto request=juce::JSON::parse(R"({"operation":"loadLoop"})");
            request.getDynamicObject()->setProperty("track",static_cast<int>(track));
            request.getDynamicObject()->setProperty("path",file.getFullPathName());
            request.getDynamicObject()->setProperty("clearEpoch",harness.snapshot()["tracks"][track]["clearEpoch"]);
            const auto loadReply=post(harness,std::move(request));
            loadCheck(loadReply["ok"],(juce::String(why)+": "+loadReply["error"].toString()).toRawUTF8());
            for(unsigned n=0;n<8000;++n){
                const auto state=harness.pump();
                if(!static_cast<bool>(state["loadBusy"])
                    &&static_cast<int>(state["tracks"][track]["length"])>0)return;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(false,why);
        };
        const auto waitTrackEmpty=[&](ReplaceHarness& harness,unsigned track,const char* why){
            for(unsigned n=0;n<8000;++n){
                const auto state=harness.pump();
                if(static_cast<int>(state["tracks"][track]["length"])==0)return state;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(false,why);return harness.snapshot();
        };

        ReplaceHarness replaced(block,48000);
        auto reply=openPath(replaced,target,false);
        auto state=waitOpen(replaced,reply,"replacement fixture initial open terminal");
        loadCheck(state["projectOpenState"].toString()=="opened","replacement fixture initial open");
        loadWav(replaced,2,monoFile,"replacement fixture loads an extra stopped take");
        loadCheck(post(replaced,juce::JSON::parse(
            R"({"operation":"renameLoop","track":2,"name":"discarded take"})"))["ok"],
            "replacement fixture names the extra take");
        loadCheck(post(replaced,juce::JSON::parse(
            R"({"operation":"loop","track":0,"action":"multiply","value":0})"))["ok"],
            "replacement fixture multiplies for history");
        for(unsigned n=0;n<8000;++n){
            state=replaced.pump();
            if(static_cast<int>(state["tracks"][0]["undoCount"])==1
                &&state["tracks"][0]["state"].toString()=="stopped")break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loadCheck(static_cast<int>(state["tracks"][0]["undoCount"])==1,
            "replacement fixture creates admitted history");
        loadCheck(post(replaced,juce::JSON::parse(
            R"({"operation":"equalizer","track":0,"action":"set","values":{"p1Gain":2.5}})") )["ok"],
            "replacement fixture sets old EQ");
        for(unsigned n=0;n<8000;++n){
            state=replaced.pump();
            if(std::abs(static_cast<double>(state["tracks"][0]["equalizer"]["values"]["p1Gain"])-2.5)<1e-6)break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto refused=openPath(replaced,target,false);
        loadCheck(!refused["ok"]&&refused["error"].toString().containsIgnoreCase("empty"),
            "default path open still refuses a stopped nonempty session");
        const auto unchanged=replaced.pump();
        loadCheck(static_cast<int>(unchanged["tracks"][2]["waveformId"])
            ==static_cast<int>(state["tracks"][2]["waveformId"]),
            "default refusal preserves the stopped take identity");

        reply=openPath(replaced,target,true);
        loadCheck(reply["ok"]&&reply["queued"],"explicit stopped-session replacement admitted");
        state=waitOpen(replaced,reply,"explicit stopped-session replacement terminal");
        loadCheck(state["projectOpenState"].toString()=="opened",
            (juce::String("explicit replacement: ")+state["projectOpenState"].toString()
                +" "+state["projectOpenStatus"].toString()).toRawUTF8());
        loadCheck(static_cast<int>(state["tracks"][0]["length"])==static_cast<int>(monoSamples.size()),
            "replacement restores the archive mono take");
        loadCheck(static_cast<int>(state["tracks"][1]["length"])==static_cast<int>(stereoSamples.size()/2),
            "replacement restores the archive stereo take");
        loadCheck(static_cast<int>(state["tracks"][2]["length"])==0,
            "incoming empty ID clears the old stored take");
        loadCheck(state["tracks"][2]["name"].toString().isEmpty(),
            "incoming empty ID clears the old name");
        loadCheck(state["tracks"][0]["name"].toString()==monoName&&state["tracks"][1]["name"].toString()==stereoName,
            "replacement restores archived names");
        loadCheck(static_cast<int>(state["tracks"][0]["undoCount"])==0
            &&static_cast<int>(state["tracks"][0]["redoCount"])==0,
            "replacement retires old undo/redo history");
        loadCheck(state["tracks"][0]["state"].toString()=="stopped"
            &&static_cast<int>(state["tracks"][0]["position"])==0,
            "replacement starts stopped at zero");
        loadCheck(std::abs(static_cast<double>(state["masterGain"])-1.25)<1e-6,
            "replacement restores archived global APVTS state");
        loadCheck(static_cast<int>(state["midi"]["eqTrack"])==3,
            "replacement restores archived MIDI state");
        loadCheck(static_cast<int>(state["afxCount"])==1,"replacement restores the archived AFX registry");
        for(unsigned n=0;n<8000;++n){
            state=replaced.pump();
            if(std::abs(static_cast<double>(state["tracks"][0]["equalizer"]["values"]["p1Gain"])-3.0)<1e-6)break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loadCheck(std::abs(static_cast<double>(state["tracks"][0]["equalizer"]["values"]["p1Gain"])-3.0)<1e-6,
            "replacement installs archived FX over the old session");
        aion::WavExport replacedPcm;
        waitPcm(replaced,0,replacedPcm,"replacement mono PCM available");
        loadCheck(replacedPcm.floatLeft.size()==monoSamples.size(),"replacement mono PCM length");
        for(std::size_t i=0;i<monoSamples.size();++i)
            loadCheck(std::bit_cast<std::uint32_t>(replacedPcm.floatLeft[i])
                ==std::bit_cast<std::uint32_t>(static_cast<float>(monoSamples[i]/32768.0f)),
                "replacement mono PCM bits exact (old doubled take retired)");
        {
            juce::ZipFile replacedArchive(target);
            const auto expected=readArchiveEntry(replacedArchive,"state.bin");
            juce::MemoryBlock after;replaced.processor->getStateInformation(after);
            loadCheck(after.getSize()==expected.size()
                &&std::memcmp(after.getData(),expected.data(),expected.size())==0,
                "replacement restores the exact stored native state block");
        }
        const auto replacementName=juce::String::fromUTF8("Reemplazo \xC3\x91");
        loadCheck(post(replaced,object({{"operation","project"},{"action","name"},
            {"projectName",replacementName}}))["ok"],"replacement fixture sets its project name");
        const auto replacedBaseline=replaced.pump();
        replaced.processor->failNextProjectOpenAllocationForTest(1);
        reply=openPath(replaced,target,true);
        state=waitOpen(replaced,reply,"failed replacement terminal");
        loadCheck(state["projectOpenState"].toString()=="failed","injected replacement OOM reports failure");
        loadCheck(static_cast<int>(state["tracks"][0]["waveformId"])
            ==static_cast<int>(replacedBaseline["tracks"][0]["waveformId"])
            &&state["tracks"][0]["name"].toString()==monoName,
            "failed replacement preserves the old PCM/name");
        loadCheck(state["projectName"].toString()==replacementName,
            "failed replacement preserves the current project name");
        reply=openPath(replaced,root.getChildFile("bad-state.aionp"),true);
        state=waitOpen(replaced,reply,"corrupt replacement terminal");
        loadCheck(state["projectOpenState"].toString()=="failed","corrupt replacement fails before mutation");
        loadCheck(static_cast<int>(state["tracks"][0]["waveformId"])
            ==static_cast<int>(replacedBaseline["tracks"][0]["waveformId"]),
            "corrupt replacement preserves the old clip identity");
        loadCheck(state["projectName"].toString()==replacementName,
            "corrupt replacement preserves the current project name");
        reply=openPath(replaced,target,true);
        state=waitOpen(replaced,reply,"fresh replacement after failures");
        loadCheck(state["projectOpenState"].toString()=="opened","fresh replacement after failures recovers");
        loadCheck(state["projectName"].toString()==manifestProjectName(target),
            "fresh replacement adopts the archive project name");

        // GUI chooser path: the archive read pauses in awaitingReplace until a
        // real confirmation request that names the pinned session; Cancel,
        // edits, STOP ALL/DEL and late/wrong request ids never commit.
        // Audit regression: confirmation/admission must not authorize erasing
        // a newer message-owner edit made while the detached bank is prepared.
        {
            ReplaceHarness preparing(block,48000);
            auto preparedReply=openPath(preparing,target,false);
            auto preparedState=waitOpen(preparing,preparedReply,"late-edit fixture initial open");
            loadCheck(preparedState["projectOpenState"].toString()=="opened",
                "late-edit fixture initial open succeeds");
            const auto oldWaveform=preparedState["tracks"][0]["waveformId"];
            preparing.processor->holdProjectOpenStageForTest(2);
            preparedReply=openPath(preparing,target,true);
            loadCheck(preparedReply["ok"],"late-edit replacement admitted");
            for(unsigned n=0;n<8000&&!preparing.processor->projectOpenStageHeldForTest();++n){
                preparing.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(preparing.processor->projectOpenStageHeldForTest(),
                "replacement held after detached bank preparation");
            loadCheck(post(preparing,juce::JSON::parse(
                R"({"operation":"renameLoop","track":0,"name":"newer during preparation"})"))["ok"],
                "rename during replacement preparation accepted");
            loadCheck(post(preparing,juce::JSON::parse(
                R"({"operation":"setParameter","id":"masterGain","value":0.55})"))["ok"],
                "global parameter edit during replacement preparation accepted");
            loadCheck(post(preparing,juce::JSON::parse(
                R"({"operation":"midiConfig","action":"eqTrack","track":4})"))["ok"],
                "MIDI edit during replacement preparation accepted");
            preparing.processor->holdProjectOpenStageForTest(0);
            preparedState=waitOpen(preparing,preparedReply,"late-edit replacement terminal");
            loadCheck(preparedState["projectOpenState"].toString()!="opened",
                "newer rename during preparation must prevent replacement commit");
            loadCheck(preparedState["tracks"][0]["name"].toString()=="newer during preparation"
                &&preparedState["tracks"][0]["waveformId"]==oldWaveform,
                "late preparation edit preserves the newer name and old PCM identity");
            loadCheck(std::abs(static_cast<double>(preparedState["masterGain"])-0.55)<1e-6
                &&static_cast<int>(preparedState["midi"]["eqTrack"])==4,
                "late preparation edit preserves global APVTS and MIDI state");
            // A fresh replacement after the rejected one is a new admitted
            // session and succeeds normally (no stale cancel/revision fence).
            preparedReply=openPath(preparing,target,true);
            preparedState=waitOpen(preparing,preparedReply,"late-edit fresh replacement");
            loadCheck(preparedState["projectOpenState"].toString()=="opened",
                "fresh replacement after a late edit recovers");
            loadCheck(preparedState["tracks"][0]["name"].toString()==monoName,
                "fresh replacement restores the archived name");
        }

        // Stage 1 sits before the detached effects bank is submitted. A global
        // edit accepted there must still abort the install and survive untouched.
        {
            ReplaceHarness stageOne(block,48000);
            auto stageReply=openPath(stageOne,target,false);
            auto stageState=waitOpen(stageOne,stageReply,"stage-one fixture initial open");
            loadCheck(stageState["projectOpenState"].toString()=="opened",
                "stage-one fixture initial open succeeds");
            const auto oldWaveform=stageState["tracks"][0]["waveformId"];
            stageOne.processor->holdProjectOpenStageForTest(1);
            stageReply=openPath(stageOne,target,true);
            for(unsigned n=0;n<8000&&!stageOne.processor->projectOpenStageHeldForTest();++n){
                stageOne.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(stageOne.processor->projectOpenStageHeldForTest(),
                "replacement held before effects preparation");
            loadCheck(post(stageOne,juce::JSON::parse(
                R"({"operation":"setParameter","id":"syncBpm","value":151})"))["ok"],
                "stage-one global edit accepted");
            stageOne.processor->holdProjectOpenStageForTest(0);
            stageState=waitOpen(stageOne,stageReply,"stage-one late-edit terminal");
            loadCheck(stageState["projectOpenState"].toString()!="opened"
                &&std::abs(static_cast<double>(stageState["syncBpm"])-151)<1e-6
                &&static_cast<int>(stageState["tracks"][0]["waveformId"])
                    ==static_cast<int>(oldWaveform),
                "stage-one edit prevents commit and preserves the session");
        }

        // D2b33-6: the revision fence must see a durable edit even when the
        // caller bolts an ignored status/get/list field onto a mutating request.
        {
            ReplaceHarness disguisedPrepare(block,48000);
            auto reply=openPath(disguisedPrepare,target,false);
            auto state=waitOpen(disguisedPrepare,reply,"disguised-edit initial open");
            loadCheck(state["projectOpenState"].toString()=="opened",
                "disguised-edit initial open succeeds");
            const auto oldWaveform=state["tracks"][0]["waveformId"];
            disguisedPrepare.processor->holdProjectOpenStageForTest(2);
            reply=openPath(disguisedPrepare,target,true);
            for(unsigned n=0;n<12000&&!disguisedPrepare.processor->projectOpenStageHeldForTest();++n){
                disguisedPrepare.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(disguisedPrepare.processor->projectOpenStageHeldForTest(),
                "disguised-edit replacement held during preparation");
            for(const auto* action:{"status","get","list"}){
                auto disguised=juce::JSON::parse(
                    R"({"operation":"renameLoop","track":0,"name":"disguised preparation edit"})");
                disguised.getDynamicObject()->setProperty("action",action);
                loadCheck(post(disguisedPrepare,disguised)["ok"],
                    "a mutating operation with an ignored action field is an edit");
            }
            disguisedPrepare.processor->holdProjectOpenStageForTest(0);
            state=waitOpen(disguisedPrepare,reply,"disguised-edit replacement terminal");
            loadCheck(state["projectOpenState"].toString()!="opened"
                &&state["tracks"][0]["name"].toString()=="disguised preparation edit"
                &&static_cast<int>(state["tracks"][0]["waveformId"])==static_cast<int>(oldWaveform),
                "a disguised edit aborts preparation and survives the refusal");
        }

        // D2b33-2: a priority DEL admitted while the archive is still being read
        // retires that read and executes on the unchanged old session.
        {
            ReplaceHarness readBarrier(block,48000);
            auto barrierReply=openPath(readBarrier,target,false);
            auto barrierState=waitOpen(readBarrier,barrierReply,"read barrier initial open");
            loadCheck(barrierState["projectOpenState"].toString()=="opened",
                "read barrier initial open succeeds");
            const auto oldWaveform=barrierState["tracks"][0]["waveformId"];
            const auto keptLength=barrierState["tracks"][0]["length"];
            readBarrier.processor->holdProjectOpenForTest(true);
            barrierReply=openPath(readBarrier,target,true);
            for(unsigned n=0;n<8000&&!readBarrier.processor->projectOpenHeldForTest();++n){
                readBarrier.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(readBarrier.processor->projectOpenHeldForTest(),
                "read barrier hold reached in the archive reader");
            const auto delReply=post(readBarrier,juce::JSON::parse(
                R"({"operation":"loop","track":1,"action":"clear","value":0})"));
            loadCheck(delReply["ok"],"DEL is admitted while the archive is read");
            readBarrier.processor->holdProjectOpenForTest(false);
            barrierState=waitOpen(readBarrier,barrierReply,"read barrier terminal");
            loadCheck(barrierState["projectOpenState"].toString()=="cancelled",
                "DEL cancels the pending archive read");
            barrierState=waitTrackEmpty(readBarrier,1,"read barrier DEL clears the old target");
            loadCheck(static_cast<int>(barrierState["tracks"][0]["waveformId"])
                    ==static_cast<int>(oldWaveform)
                &&static_cast<int>(barrierState["tracks"][0]["length"])
                    ==static_cast<int>(keptLength),
                "read barrier DEL preserves the unrelated old take");
            barrierReply=openPath(readBarrier,target,true);
            barrierState=waitOpen(readBarrier,barrierReply,"read barrier fresh recovery");
            loadCheck(barrierState["projectOpenState"].toString()=="opened",
                "fresh replacement recovers after a read-stage DEL");
        }

        // D2b33-2: a priority DEL admitted while the prepared effects bank is
        // still waiting for submission cancels that pending open and then runs on
        // the old session. It must not be reported ok and silently dropped.
        {
            ReplaceHarness stageTwoBarrier(block,48000);
            auto barrierReply=openPath(stageTwoBarrier,target,false);
            auto barrierState=waitOpen(stageTwoBarrier,barrierReply,"stage-two barrier initial open");
            loadCheck(barrierState["projectOpenState"].toString()=="opened",
                "stage-two barrier initial open succeeds");
            const auto oldWaveform=barrierState["tracks"][0]["waveformId"];
            const auto keptWaveform=barrierState["tracks"][1]["waveformId"];
            const auto keptLength=barrierState["tracks"][1]["length"];
            stageTwoBarrier.processor->holdProjectOpenStageForTest(2);
            barrierReply=openPath(stageTwoBarrier,target,true);
            for(unsigned n=0;n<12000&&!stageTwoBarrier.processor->projectOpenStageHeldForTest();++n){
                stageTwoBarrier.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(stageTwoBarrier.processor->projectOpenStageHeldForTest(),
                "stage-two barrier hold reached before install submission");
            const auto delReply=post(stageTwoBarrier,juce::JSON::parse(
                R"({"operation":"loop","track":0,"action":"clear","value":0})"));
            loadCheck(delReply["ok"],"DEL is admitted during prepared effects");
            stageTwoBarrier.processor->holdProjectOpenStageForTest(0);
            barrierState=waitOpen(stageTwoBarrier,barrierReply,"stage-two barrier terminal");
            loadCheck(barrierState["projectOpenState"].toString()=="cancelled",
                "DEL cancels the prepared replacement");
            barrierState=waitTrackEmpty(stageTwoBarrier,0,"stage-two DEL clears the old target");
            loadCheck(static_cast<int>(barrierState["tracks"][0]["waveformId"])==0,
                "stage-two DEL clears target PCM identity");
            loadCheck(static_cast<int>(barrierState["tracks"][1]["waveformId"])
                    ==static_cast<int>(keptWaveform)
                &&static_cast<int>(barrierState["tracks"][1]["length"])
                    ==static_cast<int>(keptLength),
                "stage-two DEL preserves an unrelated stored take");
            loadCheck(std::abs(static_cast<double>(barrierState["masterGain"])-1.25)<1e-6,
                "stage-two DEL preserves old global state");
            barrierReply=openPath(stageTwoBarrier,target,true);
            barrierState=waitOpen(stageTwoBarrier,barrierReply,"stage-two barrier fresh recovery");
            loadCheck(barrierState["projectOpenState"].toString()=="opened",
                "fresh replacement recovers after a stage-two DEL");
            loadCheck(barrierState["tracks"][0]["name"].toString()==monoName,
                "stage-two fresh replacement restores the archived name");
        }

        // D2b33-2: after the install request is submitted but before audio accepts
        // it, a DEL cancels that exact request and executes after the cancellation
        // result. The old session loses only the requested track.
        {
            ReplaceHarness committingBarrier(block,48000);
            auto barrierReply=openPath(committingBarrier,target,false);
            auto barrierState=waitOpen(committingBarrier,barrierReply,"submitted barrier initial open");
            loadCheck(barrierState["projectOpenState"].toString()=="opened",
                "submitted barrier initial open succeeds");
            const auto oldWaveform=barrierState["tracks"][0]["waveformId"];
            const auto keptWaveform=barrierState["tracks"][1]["waveformId"];
            committingBarrier.processor->holdProjectOpenStageForTest(4);
            barrierReply=openPath(committingBarrier,target,true);
            for(unsigned n=0;n<12000&&!committingBarrier.processor->projectOpenStageHeldForTest();++n){
                committingBarrier.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(committingBarrier.processor->projectOpenStageHeldForTest(),
                "submitted-install barrier hold reached");
            // Observe only: another audio callback would accept the submitted
            // install before the barrier can cancel it.
            barrierState=committingBarrier.snapshot();
            loadCheck(barrierState["projectOpenState"].toString()=="committing",
                "submitted-install barrier is paused in committing");
            const auto delReply=post(committingBarrier,juce::JSON::parse(
                R"({"operation":"loop","track":1,"action":"clear","value":0})"));
            loadCheck(delReply["ok"],"DEL is admitted after install submission");
            committingBarrier.processor->holdProjectOpenStageForTest(0);
            barrierState=waitOpen(committingBarrier,barrierReply,"submitted barrier terminal");
            loadCheck(barrierState["projectOpenState"].toString()=="cancelled",
                "submitted-install DEL cancels the pending install");
            barrierState=waitTrackEmpty(committingBarrier,1,"submitted-install DEL clears the old track");
            loadCheck(static_cast<int>(barrierState["tracks"][0]["waveformId"])
                    ==static_cast<int>(oldWaveform),
                "submitted-install DEL preserves the unrelated target PCM");
            loadCheck(static_cast<int>(barrierState["tracks"][1]["waveformId"])==0,
                "submitted-install DEL clears the requested track PCM");
            barrierReply=openPath(committingBarrier,target,true);
            barrierState=waitOpen(committingBarrier,barrierReply,"submitted barrier fresh recovery");
            loadCheck(barrierState["projectOpenState"].toString()=="opened",
                "fresh replacement recovers after a submitted-install DEL");
        }

        // D2b33-2: after audio acceptance but before message adoption, DEL waits
        // for the archived names/settings to be adopted and then clears the
        // installed session. Adoption must not revive the cleared track.
        {
            ReplaceHarness acceptedDel(block,48000);
            auto barrierReply=openPath(acceptedDel,target,false);
            auto barrierState=waitOpen(acceptedDel,barrierReply,"accepted DEL initial open");
            loadCheck(barrierState["projectOpenState"].toString()=="opened",
                "accepted DEL initial open succeeds");
            acceptedDel.processor->holdProjectOpenStageForTest(3);
            barrierReply=openPath(acceptedDel,target,true);
            for(unsigned n=0;n<12000&&!acceptedDel.processor->projectOpenStageHeldForTest();++n){
                acceptedDel.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(acceptedDel.processor->projectOpenStageHeldForTest(),
                "accepted DEL hold reached after audio commit");
            const auto delReply=post(acceptedDel,juce::JSON::parse(
                R"({"operation":"loop","track":0,"action":"clear","value":0})"));
            loadCheck(delReply["ok"],"DEL is admitted after audio acceptance");
            // Audit regression: a barrier already acknowledged as queued must
            // survive downstream command backpressure at message adoption.
            unsigned saturated=0;
            for(unsigned n=0;n<1024;++n){
                const auto panic=post(acceptedDel,juce::JSON::parse(
                    R"({"operation":"loop","track":0,"action":"stopAll","value":0})"));
                if(!static_cast<bool>(panic["ok"]))break;
                ++saturated;
            }
            loadCheck(saturated>0&&saturated<1024,"paused audio command queue saturated");
            acceptedDel.processor->holdProjectOpenStageForTest(0);
            // Message service adopts and tries the deferred DEL while audio
            // remains paused and the downstream queue is still full.
            acceptedDel.snapshot();
            const auto renameWhilePending=post(acceptedDel,juce::JSON::parse(
                R"({"operation":"renameLoop","track":1,"name":"must not overtake"})"));
            loadCheck(!static_cast<bool>(renameWhilePending["ok"])
                    &&renameWhilePending["error"].toString().containsIgnoreCase("pending"),
                "ordinary rename cannot overtake a pending accepted clear");
            const auto openWhilePending=openPath(acceptedDel,target,true);
            loadCheck(!static_cast<bool>(openWhilePending["ok"])
                    &&openWhilePending["error"].toString().containsIgnoreCase("pending"),
                "a new project open cannot overtake a pending accepted clear");
            // Audit: make FIFO room without message service, then let message
            // service enqueue the retained clear while audio is paused again.
            // The acknowledged clear still owns the edit fence until audio has
            // executed it and the resulting view has been reconciled.
            acceptedDel.audio.clear();acceptedDel.midi.clear();
            const auto beforeRaw=operations;
            watching=true;
            acceptedDel.processor->processBlock(acceptedDel.audio,acceptedDel.midi);
            watching=false;
            loadCheck(operations==beforeRaw,"raw barrier handoff callback performs no heap new/delete");
            acceptedDel.snapshot();
            const auto renameAfterHandoff=post(acceptedDel,juce::JSON::parse(
                R"({"operation":"renameLoop","track":0,"name":"typed after barrier handoff"})"));
            loadCheck(!static_cast<bool>(renameAfterHandoff["ok"])
                    &&renameAfterHandoff["error"].toString().containsIgnoreCase("pending"),
                "an edit after FIFO admission waits for actual clear execution");
            barrierState=waitOpen(acceptedDel,barrierReply,"accepted DEL terminal");
            loadCheck(barrierState["projectOpenState"].toString()=="opened",
                "accepted DEL does not abort the committed open");
            barrierState=waitTrackEmpty(acceptedDel,0,"accepted DEL clears the installed track");
            loadCheck(static_cast<int>(barrierState["tracks"][1]["length"])
                    ==static_cast<int>(stereoSamples.size()/2)
                &&static_cast<int>(barrierState["tracks"][1]["waveformId"])!=0
                &&barrierState["tracks"][1]["name"].toString()==stereoName,
                "accepted DEL keeps the other installed archive track");
            for(unsigned n=0;n<8000&&!barrierState["tracks"][0]["name"].toString().isEmpty();++n){
                barrierState=acceptedDel.pump();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(barrierState["tracks"][0]["name"].toString().isEmpty(),
                "post-adoption DEL does not revive the archived name");
            loadCheck(static_cast<int>(barrierState["lastRequestId"])
                    ==static_cast<int>(delReply["requestId"]),
                "accepted DEL completes with its own request identity");
            const auto renameAfterAck=post(acceptedDel,juce::JSON::parse(
                R"({"operation":"renameLoop","track":0,"name":"typed after actual clear acknowledgement"})"));
            loadCheck(renameAfterAck["ok"],
                "new edit is admitted after actual barrier acknowledgement");
            barrierState=acceptedDel.pump();
            loadCheck(barrierState["tracks"][0]["name"].toString()
                    =="typed after actual clear acknowledgement",
                "new edit survives after actual barrier acknowledgement");
            const auto reopenAfterAck=openPath(acceptedDel,target,true);
            loadCheck(reopenAfterAck["ok"],
                "new project open is admitted after actual barrier acknowledgement");
            barrierState=waitOpen(acceptedDel,reopenAfterAck,"post-ack project open terminal");
            loadCheck(barrierState["projectOpenState"].toString()=="opened",
                "new project open recovers after actual barrier acknowledgement");
        }

        // Audit: the first clear's epoch must not acknowledge a second clear
        // pinned from the same view but still waiting in the audio FIFO.
        {
            ReplaceHarness interleave(block,48000);
            auto pending=openPath(interleave,target,false);
            auto live=waitOpen(interleave,pending,"interleaved clear fixture initial open");
            loadCheck(live["projectOpenState"].toString()=="opened","interleaved clear fixture opened");
            interleave.processor->holdProjectOpenStageForTest(3);
            pending=openPath(interleave,target,true);
            for(unsigned n=0;n<12000&&!interleave.processor->projectOpenStageHeldForTest();++n){
                interleave.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(interleave.processor->projectOpenStageHeldForTest(),"interleaved clear adoption held");
            for(unsigned n=0;n<2;++n)
                loadCheck(post(interleave,juce::JSON::parse(
                    R"({"operation":"loop","track":0,"action":"clear","value":0})"))["ok"],
                    "two deferred clears accepted");
            unsigned dispatches=0;
            interleave.processor->setProjectOpenBarrierDispatchHookForTest([&]{
                if(++dispatches!=2)return;
                interleave.audio.clear();interleave.midi.clear();
                const auto before=operations;watching=true;
                interleave.processor->processBlock(interleave.audio,interleave.midi);
                watching=false;
                loadCheck(operations==before,"interleaved clear callback has zero new/delete");
            });
            interleave.processor->holdProjectOpenStageForTest(0);
            interleave.snapshot();
            interleave.processor->setProjectOpenBarrierDispatchHookForTest({});
            loadCheck(dispatches==2,"first clear executes before second FIFO admission");
            const auto renamed=post(interleave,juce::JSON::parse(
                R"({"operation":"renameLoop","track":0,"name":"after first clear only"})"));
            loadCheck(!static_cast<bool>(renamed["ok"]),
                "the first clear cannot acknowledge the still-unexecuted second clear");
            for(const auto* action:{"status","get","list"}){
                auto disguised=juce::JSON::parse(
                    R"({"operation":"renameLoop","track":0,"name":"must remain refused"})");
                disguised.getDynamicObject()->setProperty("action",action);
                loadCheck(!static_cast<bool>(post(interleave,disguised)["ok"]),
                    "an ignored action field cannot disguise a durable edit as read-only");
            }
            // D2b33-5: only the second command's own audio receipt, after its
            // view is reconciled, may release the retained guard.
            const auto afterSecond=interleave.pump();
            loadCheck(static_cast<int>(afterSecond["tracks"][0]["length"])==0,
                "the second admitted clear executes");
            const auto renamedAfterSecond=post(interleave,juce::JSON::parse(
                R"({"operation":"renameLoop","track":0,"name":"after both clears"})"));
            loadCheck(renamedAfterSecond["ok"],
                "the exact second clear receipt releases the retained guard");
            const auto afterRename=interleave.pump();
            loadCheck(afterRename["tracks"][0]["name"].toString()=="after both clears",
                "reconciled clear state accepts the later rename");
        }

        // D2b33-4: a clear dispatched directly after message adoption (rather
        // than retained through the barrier queue) must own the same guard.
        {
            ReplaceHarness directAdopted(block,48000);
            auto barrierReply=openPath(directAdopted,target,false);
            auto barrierState=waitOpen(directAdopted,barrierReply,"direct-adopted initial open");
            loadCheck(barrierState["projectOpenState"].toString()=="opened",
                "direct-adopted initial open succeeds");
            directAdopted.processor->holdProjectOpenStageForTest(3);
            barrierReply=openPath(directAdopted,target,true);
            for(unsigned n=0;n<12000&&!directAdopted.processor->projectOpenStageHeldForTest();++n){
                directAdopted.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(directAdopted.processor->projectOpenStageHeldForTest(),
                "direct-adopted hold reached after audio commit");
            loadCheck(directAdopted.processor->adoptProjectOpenMessageStateForTest(),
                "direct-adopted message state is adopted before the clear");
            const auto delReply=post(directAdopted,juce::JSON::parse(
                R"({"operation":"loop","track":0,"action":"clear","value":0})"));
            loadCheck(delReply["ok"],"direct-adopted clear is admitted");
            const auto renameWhileDirect=post(directAdopted,juce::JSON::parse(
                R"({"operation":"renameLoop","track":0,"name":"must wait for direct clear"})"));
            loadCheck(!static_cast<bool>(renameWhileDirect["ok"])
                    &&renameWhileDirect["error"].toString().containsIgnoreCase("pending"),
                "direct clear retains the post-admission edit guard");
            directAdopted.processor->holdProjectOpenStageForTest(0);
            directAdopted.audio.clear();directAdopted.midi.clear();
            const auto beforeDirectRaw=operations;
            watching=true;
            directAdopted.processor->processBlock(directAdopted.audio,directAdopted.midi);
            watching=false;
            loadCheck(operations==beforeDirectRaw,"direct barrier callback performs no heap new/delete");
            barrierState=waitTrackEmpty(directAdopted,0,"direct clear executes after acknowledgement");
            const auto renameAfterDirect=post(directAdopted,juce::JSON::parse(
                R"({"operation":"renameLoop","track":0,"name":"after direct clear acknowledgement"})"));
            loadCheck(renameAfterDirect["ok"],
                "new edit is admitted after direct clear acknowledgement");
            barrierState=directAdopted.pump();
            loadCheck(barrierState["tracks"][0]["name"].toString()
                    =="after direct clear acknowledgement",
                "new edit survives after direct clear acknowledgement");
        }

        // D2b33-2: DEL ALL after audio acceptance waits for adoption and then
        // clears every installed track/name; the terminal open must not replay
        // the archived identity over it.
        {
            ReplaceHarness acceptedClearAll(block,48000);
            auto barrierReply=openPath(acceptedClearAll,target,false);
            auto barrierState=waitOpen(acceptedClearAll,barrierReply,"accepted DEL ALL initial open");
            loadCheck(barrierState["projectOpenState"].toString()=="opened",
                "accepted DEL ALL initial open succeeds");
            acceptedClearAll.processor->holdProjectOpenStageForTest(3);
            barrierReply=openPath(acceptedClearAll,target,true);
            for(unsigned n=0;n<12000&&!acceptedClearAll.processor->projectOpenStageHeldForTest();++n){
                acceptedClearAll.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(acceptedClearAll.processor->projectOpenStageHeldForTest(),
                "accepted DEL ALL hold reached after audio commit");
            loadCheck(post(acceptedClearAll,juce::JSON::parse(
                R"({"operation":"loop","track":0,"action":"clearAll","value":0})"))["ok"],
                "DEL ALL is admitted after audio acceptance");
            acceptedClearAll.processor->holdProjectOpenStageForTest(0);
            barrierState=waitOpen(acceptedClearAll,barrierReply,"accepted DEL ALL terminal");
            loadCheck(barrierState["projectOpenState"].toString()=="opened",
                "accepted DEL ALL keeps the committed open terminal");
            barrierState=waitTrackEmpty(acceptedClearAll,0,"accepted DEL ALL clears track zero");
            barrierState=waitTrackEmpty(acceptedClearAll,1,"accepted DEL ALL clears track one");
            for(unsigned n=0;n<8000&&(!barrierState["tracks"][0]["name"].toString().isEmpty()
                ||!barrierState["tracks"][1]["name"].toString().isEmpty());++n){
                barrierState=acceptedClearAll.pump();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(barrierState["tracks"][0]["name"].toString().isEmpty()
                &&barrierState["tracks"][1]["name"].toString().isEmpty(),
                "post-adoption DEL ALL does not revive archived names");
            const auto renameAfterClearAllAck=post(acceptedClearAll,juce::JSON::parse(
                R"({"operation":"renameLoop","track":0,"name":"typed after clear all acknowledgement"})"));
            loadCheck(renameAfterClearAllAck["ok"],
                "new edit is admitted after DEL ALL actual acknowledgement");
            barrierState=acceptedClearAll.pump();
            loadCheck(barrierState["tracks"][0]["name"].toString()
                    =="typed after clear all acknowledgement",
                "new edit survives after DEL ALL actual acknowledgement");
        }

        // D2b33-3: the fixed barrier owner refuses visibly at capacity instead of
        // acknowledging a clear it cannot retain or execute later.
        {
            ReplaceHarness capacity(block,48000);
            auto reply=openPath(capacity,target,false);
            auto state=waitOpen(capacity,reply,"barrier capacity initial open");
            loadCheck(state["projectOpenState"].toString()=="opened",
                "barrier capacity initial open succeeds");
            capacity.processor->holdProjectOpenStageForTest(3);
            reply=openPath(capacity,target,true);
            for(unsigned n=0;n<12000&&!capacity.processor->projectOpenStageHeldForTest();++n){
                capacity.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(capacity.processor->projectOpenStageHeldForTest(),
                "barrier capacity hold reached after audio commit");
            unsigned accepted=0;
            juce::var lastAccepted;
            juce::var refused;
            for(unsigned n=0;n<128;++n){
                const auto admitted=post(capacity,juce::JSON::parse(
                    R"({"operation":"loop","track":0,"action":"clear","value":0})"));
                if(!static_cast<bool>(admitted["ok"])){refused=admitted;break;}
                lastAccepted=admitted;
                ++accepted;
            }
            loadCheck(accepted==64,
                "bounded barrier capacity retains exactly sixty-four accepted clears");
            loadCheck(!static_cast<bool>(refused["ok"])
                    &&refused["error"].toString().containsIgnoreCase("capacity"),
                "bounded barrier capacity refuses before acknowledgement");
            capacity.processor->holdProjectOpenStageForTest(0);
            state=waitOpen(capacity,reply,"barrier capacity terminal");
            loadCheck(state["projectOpenState"].toString()=="opened",
                "capacity-barrier open remains committed");
            state=waitTrackEmpty(capacity,0,"accepted capacity clears execute after backpressure");
            loadCheck(static_cast<int>(state["tracks"][1]["length"])
                    ==static_cast<int>(stereoSamples.size()/2)
                &&state["tracks"][1]["name"].toString()==stereoName,
                "accepted capacity clears preserve the unrelated track");
            loadCheck(static_cast<int>(state["lastRequestId"])
                    ==static_cast<int>(lastAccepted["requestId"]),
                "the last accepted capacity clear owns the completion identity");
            loadCheck(post(capacity,juce::JSON::parse(
                R"({"operation":"renameLoop","track":0,"name":"after capacity acknowledgement"})"))["ok"],
                "ordinary edits resume after all retained capacity clears acknowledge");
        }

        // D2b33-3: an accepted clear that was not admitted before the audio
        // generation changed is retired, never retargeted at the new session.
        {
            ReplaceHarness stale(block,48000);
            auto reply=openPath(stale,target,false);
            auto state=waitOpen(stale,reply,"stale barrier initial open");
            loadCheck(state["projectOpenState"].toString()=="opened",
                "stale barrier initial open succeeds");
            stale.processor->holdProjectOpenStageForTest(3);
            reply=openPath(stale,target,true);
            for(unsigned n=0;n<12000&&!stale.processor->projectOpenStageHeldForTest();++n){
                stale.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(stale.processor->projectOpenStageHeldForTest(),
                "stale barrier hold reached after audio commit");
            loadCheck(post(stale,juce::JSON::parse(
                R"({"operation":"loop","track":0,"action":"clear","value":0})"))["ok"],
                "stale barrier DEL is acknowledged before adoption");
            unsigned saturated=0;
            for(unsigned n=0;n<1024;++n){
                const auto panic=post(stale,juce::JSON::parse(
                    R"({"operation":"loop","track":0,"action":"stopAll","value":0})"));
                if(!static_cast<bool>(panic["ok"]))break;
                ++saturated;
            }
            loadCheck(saturated>0&&saturated<1024,"stale barrier queue saturated");
            stale.processor->holdProjectOpenStageForTest(0);
            state=stale.snapshot();
            loadCheck(static_cast<int>(state["tracks"][0]["length"])>0,
                "unadmitted stale barrier has not cleared the installed take");
            // A stopped reconfigure retires the old generation and its command
            // queue. The retained clear must not fire at, or block, the recovered
            // session: the installed take survives and ordinary edits resume.
            stale.processor->prepareToPlay(48000,block);
            stale.pump();
            for(unsigned n=0;n<400;++n){
                state=stale.pump();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(static_cast<int>(state["tracks"][0]["length"])>0
                    &&static_cast<int>(state["tracks"][0]["waveformId"])!=0,
                "stale-generation clear never retargets the recovered session");
            loadCheck(post(stale,juce::JSON::parse(
                R"({"operation":"renameLoop","track":0,"name":"recovered after stale"})"))["ok"],
                "ordinary edits resume after stale barrier retirement");
            reply=openPath(stale,target,true);
            loadCheck(reply["ok"],"fresh replacement is admitted after stale retirement");
            state=waitOpen(stale,reply,"fresh replacement after stale barrier terminal");
            loadCheck(state["projectOpenState"].toString()=="opened",
                "fresh replacement recovers after stale barrier retirement");
        }

        // D2b33-3: STOP ALL is a priority panic while the open owner is still
        // preparing; it must not wait for the archive/effect preparation.
        {
            ReplaceHarness stopPrompt(block,48000);
            auto reply=openPath(stopPrompt,target,false);
            auto state=waitOpen(stopPrompt,reply,"preparing STOP ALL initial open");
            loadCheck(state["projectOpenState"].toString()=="opened",
                "preparing STOP ALL initial open succeeds");
            stopPrompt.processor->holdProjectOpenStageForTest(2);
            reply=openPath(stopPrompt,target,true);
            for(unsigned n=0;n<12000&&!stopPrompt.processor->projectOpenStageHeldForTest();++n){
                stopPrompt.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(stopPrompt.processor->projectOpenStageHeldForTest(),
                "STOP ALL hold reached while preparation is paused");
            const auto started=juce::Time::getMillisecondCounterHiRes();
            const auto panic=post(stopPrompt,juce::JSON::parse(
                R"({"operation":"loop","track":0,"action":"stopAll","value":0})"));
            const auto elapsed=juce::Time::getMillisecondCounterHiRes()-started;
            loadCheck(panic["ok"],"submitted STOP ALL is admitted during preparation");
            loadCheck(elapsed<2000.0,"submitted STOP ALL does not wait for the held preparation");
            state=waitOpen(stopPrompt,reply,"preparing STOP ALL terminal");
            loadCheck(state["projectOpenState"].toString()=="cancelled"
                    &&!static_cast<bool>(state["projectOpenBusy"]),
                "preparing STOP ALL promptly cancels the open");
            stopPrompt.processor->holdProjectOpenStageForTest(0);
        }

        // After the audio boundary, ordinary GUI/CLI mutation is explicitly
        // refused at the commit fence; a host APVTS change is instead preserved
        // by adoption because the installed session already owns the audio.
        {
            ReplaceHarness committing(block,48000);
            auto commitReply=openPath(committing,target,false);
            auto commitState=waitOpen(committing,commitReply,"commit-fence fixture initial open");
            loadCheck(commitState["projectOpenState"].toString()=="opened",
                "commit-fence fixture initial open succeeds");
            const auto oldWaveform=commitState["tracks"][0]["waveformId"];
            committing.processor->holdProjectOpenStageForTest(3);
            commitReply=openPath(committing,target,true);
            for(unsigned n=0;n<12000&&!committing.processor->projectOpenStageHeldForTest();++n){
                committing.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(committing.processor->projectOpenStageHeldForTest(),
                "commit-fence hold reached after audio commit");
            loadCheck(committing.snapshot()["projectOpenState"].toString()=="adopting",
                "commit-fence pause is after the audio boundary");
            const auto refusedEdit=post(committing,juce::JSON::parse(
                R"({"operation":"renameLoop","track":0,"name":"newer after submission"})"));
            loadCheck(!refusedEdit["ok"]
                &&refusedEdit["error"].toString().containsIgnoreCase("committing"),
                "post-submission GUI edit is clearly refused");
            for(const auto* action:{"status","get","list"}){
                auto disguised=juce::JSON::parse(
                    R"({"operation":"renameLoop","track":0,"name":"disguised after submission"})");
                disguised.getDynamicObject()->setProperty("action",action);
                const auto disguisedReply=post(committing,disguised);
                loadCheck(!disguisedReply["ok"]
                    &&disguisedReply["error"].toString().containsIgnoreCase("committing"),
                    "an ignored action field cannot bypass the project commit fence");
            }
            // The edit fence must never refuse the owner's panic barrier.
            // This hold is after audio commit, before message adoption.
            const auto panicReply=post(committing,juce::JSON::parse(
                R"({"operation":"loop","track":0,"action":"stopAll","value":0})"));
            loadCheck(panicReply["ok"],"STOP ALL bypasses the project commit edit fence");
            // App-level Config changes are not durable project edits, but live
            // device/folder mutations still obey the commit fence; state queries stay readable.
            const auto pluginPaths=post(committing,juce::JSON::parse(
                R"({"operation":"pluginLibrary","action":"getPaths"})"));
            loadCheck(pluginPaths["ok"],"read-only plugin config query passes the project commit fence");
            const auto audioQuery=post(committing,juce::JSON::parse(
                R"({"operation":"audioConfig","action":"get"})"));
            loadCheck(!audioQuery["error"].toString().containsIgnoreCase("committing"),
                "read-only audio config query passes the project commit fence");
            for(const char* fencedConfig:{
                    R"({"operation":"audioConfig","action":"set"})",
                    R"({"operation":"audioConfig","action":"restart"})",
                    R"({"operation":"pluginLibrary","action":"addPath","path":"C:/nonexistent"})"}){
                const auto refusedConfig=post(committing,juce::JSON::parse(fencedConfig));
                loadCheck(!static_cast<bool>(refusedConfig["ok"])
                    &&refusedConfig["error"].toString().containsIgnoreCase("committing"),
                    "app-level Config mutation respects the project commit fence");
            }
            auto* masterParameter=committing.processor->parameters.getParameter("masterGain");
            loadCheck(masterParameter!=nullptr,"commit-fence master parameter exists");
            masterParameter->beginChangeGesture();
            masterParameter->setValueNotifyingHost(masterParameter->convertTo0to1(0.65f));
            masterParameter->endChangeGesture();
            committing.processor->holdProjectOpenStageForTest(0);
            commitState=waitOpen(committing,commitReply,"commit-fence terminal");
            loadCheck(commitState["projectOpenState"].toString()=="opened",
                "commit-fence replacement still opens");
            loadCheck(commitState["tracks"][0]["name"].toString()==monoName
                &&static_cast<int>(commitState["tracks"][0]["waveformId"])
                    !=static_cast<int>(oldWaveform),
                "post-commit adoption installs archived identity");
            loadCheck(std::abs(static_cast<double>(commitState["masterGain"])-0.65)<1e-6,
                "newer host APVTS edit after submission survives adoption");
            loadCheck(post(committing,juce::JSON::parse(
                R"({"operation":"renameLoop","track":0,"name":"after opened"})"))["ok"],
                "post-terminal edit is accepted again");
            loadCheck(committing.pump()["tracks"][0]["name"].toString()=="after opened",
                "post-terminal edit applies to the installed session");
        }

        // A replacement chooser must fail closed if its session witness cannot be
        // captured: no picker, no state change, and a fresh chooser still works.
        {
            ReplaceHarness witnessFail(block,48000);
            auto witnessReply=openPath(witnessFail,target,false);
            auto witnessState=waitOpen(witnessFail,witnessReply,"witness-failure fixture initial open");
            loadCheck(witnessState["projectOpenState"].toString()=="opened",
                "witness-failure fixture initial open succeeds");
            const auto oldWaveform=witnessState["tracks"][0]["waveformId"];
            const auto oldName=witnessState["tracks"][0]["name"].toString();
            witnessFail.processor->injectProjectOpenWitnessFailureForTest(true);
            const auto refusedChooser=openChooser(witnessFail);
            loadCheck(!refusedChooser["ok"]
                &&refusedChooser["error"].toString().containsIgnoreCase("pinned"),
                "replacement chooser refuses an uncapturable session witness");
            witnessState=witnessFail.pump();
            loadCheck(witnessState["projectOpenState"].toString()!="choosing"
                &&witnessState["tracks"][0]["name"].toString()==oldName
                &&static_cast<int>(witnessState["tracks"][0]["waveformId"])
                    ==static_cast<int>(oldWaveform),
                "failed witness capture preserves the session and opens no chooser");
            witnessFail.processor->setProjectOpenDestinationForTest(
                [target](const juce::String&,std::function<void(juce::File)> choose){choose(target);});
            witnessReply=openChooser(witnessFail);
            witnessState=waitAwaitingReplace(witnessFail,witnessReply);
            witnessFail.processor->cancelProjectOpen();
            witnessState=waitOpen(witnessFail,witnessReply,"witness-failure recovery cancel");
            loadCheck(witnessState["projectOpenState"].toString()=="cancelled",
                "fresh replacement chooser recovers after witness failure");
        }

        ReplaceHarness gui(block,48000);
        gui.processor->setProjectOpenDestinationForTest([target](const juce::String&,std::function<void(juce::File)> choose){
            choose(target);
        });
        reply=openPath(gui,target,false);
        state=waitOpen(gui,reply,"GUI replacement fixture initial open");
        loadCheck(state["projectOpenState"].toString()=="opened","GUI replacement fixture initial open");
        const auto guiBaseline=gui.pump();
        reply=openChooser(gui);
        loadCheck(reply["ok"]&&reply["queued"],"GUI replacement chooser admitted");
        state=waitAwaitingReplace(gui,reply);
        loadCheck(static_cast<bool>(state["projectOpenBusy"]),"replacement confirmation reports busy");
        loadCheck(state["projectOpenFilename"].toString()==target.getFileName(),
            "replacement confirmation names the chosen archive");
        loadCheck(static_cast<int>(state["tracks"][0]["waveformId"])
            ==static_cast<int>(guiBaseline["tracks"][0]["waveformId"]),
            "replacement confirmation has not mutated the old session");
        auto late=confirmOpen(gui,state,static_cast<unsigned>(static_cast<int>(state["projectOpenRequest"])+1));
        loadCheck(!late["ok"],"wrong request id cannot confirm replacement");
        loadCheck(gui.pump()["projectOpenState"].toString()=="awaitingReplace",
            "wrong request id leaves the pending confirmation intact");
        auto confirmed=confirmOpen(gui,state,static_cast<unsigned>(static_cast<int>(state["projectOpenRequest"])));
        loadCheck(confirmed["ok"],"identity-matched replacement confirmation accepted");
        state=waitOpen(gui,reply,"GUI replacement confirmed terminal");
        loadCheck(state["projectOpenState"].toString()=="opened","GUI confirmed replacement opens");
        loadCheck(state["tracks"][0]["name"].toString()==monoName,"GUI replacement restores names");
        loadCheck(state["projectName"].toString()==manifestProjectName(target),
            "GUI confirmed replacement adopts the archive project name");

        const auto guiPreservedName=juce::String::fromUTF8("Conservado \xC3\x91");
        loadCheck(post(gui,object({{"operation","project"},{"action","name"},
            {"projectName",guiPreservedName}}))["ok"],"GUI replacement fixture sets a newer name");
        reply=openChooser(gui);
        state=waitAwaitingReplace(gui,reply);
        const auto beforeCancel=gui.pump();
        gui.processor->cancelProjectOpen();
        state=waitOpen(gui,reply,"GUI replacement cancel terminal");
        loadCheck(state["projectOpenState"].toString()=="cancelled","GUI replacement cancel is terminal");
        loadCheck(state["projectName"].toString()==guiPreservedName,
            "GUI replacement cancel preserves the current project name");
        loadCheck(static_cast<int>(state["tracks"][0]["waveformId"])
            ==static_cast<int>(beforeCancel["tracks"][0]["waveformId"]),
            "GUI replacement cancel preserves PCM");
        late=confirmOpen(gui,state,static_cast<unsigned>(static_cast<int>(beforeCancel["projectOpenRequest"])));
        loadCheck(!late["ok"],"late confirmation after Cancel is rejected");
        loadCheck(gui.pump()["projectOpenState"].toString()=="cancelled",
            "late confirmation does not revive a cancelled open");

        reply=openChooser(gui);
        state=waitAwaitingReplace(gui,reply);
        loadCheck(post(gui,juce::JSON::parse(
            R"({"operation":"renameLoop","track":1,"name":"newer while confirming"})"))["ok"],
            "edit during replacement confirmation accepted");
        confirmed=confirmOpen(gui,state,static_cast<unsigned>(static_cast<int>(state["projectOpenRequest"])));
        loadCheck(!confirmed["ok"],"session edit rejects the pending confirmation");
        state=waitOpen(gui,reply,"edited confirmation terminal");
        loadCheck(state["projectOpenState"].toString()=="cancelled","edited confirmation cancels the open");
        loadCheck(state["tracks"][1]["name"].toString()=="newer while confirming",
            "edited confirmation preserves the newer name");
        loadCheck(static_cast<int>(state["tracks"][1]["waveformId"])
            ==static_cast<int>(beforeCancel["tracks"][1]["waveformId"]),
            "edited confirmation preserves PCM");

        reply=openChooser(gui);
        state=waitAwaitingReplace(gui,reply);
        const auto beforeStopAll=gui.pump();
        loadCheck(post(gui,juce::JSON::parse(
            R"({"operation":"loop","track":0,"action":"stopAll","value":0})"))["ok"],
            "STOP ALL during confirmation admitted");
        state=waitOpen(gui,reply,"STOP ALL confirmation terminal");
        loadCheck(state["projectOpenState"].toString()=="cancelled","STOP ALL cancels the pending confirmation");
        loadCheck(static_cast<int>(state["tracks"][0]["waveformId"])
            ==static_cast<int>(beforeStopAll["tracks"][0]["waveformId"]),
            "STOP ALL preserves committed PCM");

        reply=openChooser(gui);
        state=waitAwaitingReplace(gui,reply);
        const auto beforeDel=gui.pump();
        loadCheck(post(gui,juce::JSON::parse(
            R"({"operation":"loop","track":0,"action":"clear","value":0})"))["ok"],
            "DEL during confirmation admitted");
        state=waitOpen(gui,reply,"DEL confirmation terminal");
        loadCheck(state["projectOpenState"].toString()=="cancelled","DEL cancels the pending confirmation");
        loadCheck(static_cast<int>(state["tracks"][1]["waveformId"])
            ==static_cast<int>(beforeDel["tracks"][1]["waveformId"]),
            "DEL does not let the pending open replace other tracks");
        late=confirmOpen(gui,state,static_cast<unsigned>(static_cast<int>(beforeDel["projectOpenRequest"])));
        loadCheck(!late["ok"],"late confirmation after DEL is rejected");

        // Editor/navigation teardown retires a GUI-owned pending confirmation;
        // a CLI-owned path open is covered by its own terminal test above.
        reply=openChooser(gui);
        state=waitAwaitingReplace(gui,reply);
        const auto beforeClose=gui.pump();
        gui.processor->cancelProjectOpenChooser();
        state=waitOpen(gui,reply,"editor-close confirmation terminal");
        loadCheck(state["projectOpenState"].toString()=="cancelled",
            "editor close cancels the pending replacement confirmation");
        loadCheck(static_cast<int>(state["tracks"][1]["waveformId"])
            ==static_cast<int>(beforeClose["tracks"][1]["waveformId"]),
            "editor close preserves committed PCM");
        late=confirmOpen(gui,state,static_cast<unsigned>(static_cast<int>(beforeClose["projectOpenRequest"])));
        loadCheck(!late["ok"],"confirmation after editor close is rejected");

        // Playing transport and a cross-rate archive remain refused before any
        // replacement mutation even from the explicit processor path.
        const auto beforePlaying=replaced.pump();
        loadCheck(post(replaced,juce::JSON::parse(
            R"({"operation":"loop","track":0,"action":"play","value":0})"))["ok"],
            "replacement playing fixture play admitted");
        for(unsigned n=0;n<2000;++n){
            state=replaced.pump();
            const auto transport=state["tracks"][0]["state"].toString();
            if(transport!="stopped"&&transport!="empty")break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loadCheck(state["tracks"][0]["state"].toString()!="stopped",
            "replacement playing fixture is no longer idle");
        reply=openPath(replaced,target,true);
        loadCheck(!reply["ok"]&&reply["error"].toString().containsIgnoreCase("stopped"),
            "playing transport refuses replacement before the read");
        loadCheck(static_cast<int>(replaced.pump()["tracks"][0]["waveformId"])
            ==static_cast<int>(beforePlaying["tracks"][0]["waveformId"]),
            "playing refusal preserves the stored take");

        ReplaceHarness crossRate(block,44100);
        loadWav(crossRate,0,monoFile,"cross-rate replacement fixture load");
        const auto crossBaseline=crossRate.pump();
        reply=openPath(crossRate,target,true);
        state=waitOpen(crossRate,reply,"cross-rate replacement terminal");
        loadCheck(state["projectOpenState"].toString()=="failed","cross-rate replacement fails clearly");
        loadCheck(state["projectOpenStatus"].toString().containsIgnoreCase("sample rate"),
            "cross-rate replacement names the sample rate");
        loadCheck(static_cast<int>(state["tracks"][0]["waveformId"])
            ==static_cast<int>(crossBaseline["tracks"][0]["waveformId"]),
            "cross-rate replacement preserves the stopped take");

        // Native tracker song/mode/selection survives the complete project-open
        // archive roundtrip and restored rows still drive the restored loop.
        {
            ReplaceHarness trackerHarness(block,48000);
            loadWav(trackerHarness,0,monoFile,"tracker project fixture loop load");
            auto trackerSong=juce::JSON::parse(
                R"({"operation":"tracker","action":"load","song":{"type":"ascii_tracker_song","loopColumns":20,"playlist":[0],"patterns":[{"rows":2,"data":{"0_0":"ON","1_0":"OFF"}}]}})");
            loadCheck(post(trackerHarness,trackerSong)["ok"],"tracker project fixture song load");
            loadCheck(trackerHarness.processor->request({juce::JSON::parse(
                R"({"operation":"tracker","action":"setMode","mode":"pattern"})")})["ok"],
                "tracker project fixture pattern mode");
            loadCheck(trackerHarness.processor->request({juce::JSON::parse(
                R"({"operation":"tracker","action":"play","mode":"pattern","pattern":0})")})["ok"],
                "tracker project fixture play admitted");
            bool fixturePlaying=false;
            for(unsigned n=0;n<300;++n){
                trackerHarness.pump();
                if(static_cast<bool>(trackerHarness.snapshot()["tracker"]["playing"])){fixturePlaying=true;break;}
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(fixturePlaying,"tracker project fixture playing");
            const juce::File trackerArchive=root.getChildFile("tracker-roundtrip.aionp");
            auto trackerSave=juce::JSON::parse(R"({"operation":"project","action":"save"})");
            trackerSave.getDynamicObject()->setProperty("path",trackerArchive.getFullPathName());
            trackerSave.getDynamicObject()->setProperty("overwrite",false);
            trackerSave.getDynamicObject()->setProperty("projectName","Tracker Roundtrip");
            const auto trackerSaveReply=post(trackerHarness,trackerSave);
            loadCheck(trackerSaveReply["ok"],"tracker project save admitted");
            const auto trackerSaveRequest=static_cast<int>(trackerSaveReply["requestId"]);
            bool trackerSaveDone=false;
            for(unsigned n=0;n<12000;++n){
                const auto state=trackerHarness.pump();
                if(static_cast<int>(state["projectSaveRequest"])==trackerSaveRequest
                   &&!static_cast<bool>(state["projectSaveBusy"])){
                    loadCheck(state["projectSaveState"].toString()=="saved",
                              "tracker project save completed");
                    trackerSaveDone=true;break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(trackerSaveDone,"tracker project save timeout");
            ReplaceHarness trackerOpen(block,48000);
            const auto trackerOpenReply=openPath(trackerOpen,trackerArchive,false);
            const auto trackerOpened=waitOpen(trackerOpen,trackerOpenReply,"tracker project open terminal");
            loadCheck(trackerOpened["projectOpenState"].toString()=="opened","tracker project archive opens");
            const auto restoredSong=trackerOpen.processor->request({juce::JSON::parse(
                R"({"operation":"tracker","action":"get"})")});
            loadCheck(restoredSong["ok"]
                &&static_cast<int>(restoredSong["song"]["patterns"][0]["rows"])==2
                &&restoredSong["song"]["patterns"][0]["data"]["0_0"].toString()=="ON"
                &&restoredSong["song"]["patterns"][0]["data"]["1_0"].toString()=="OFF"
                &&static_cast<int>(restoredSong["tracker"]["selectedPattern"])==0
                &&restoredSong["tracker"]["mode"].toString()=="pattern"
                &&!static_cast<bool>(restoredSong["tracker"]["playing"])
                &&static_cast<juce::int64>(restoredSong["tracker"]["epoch"])>=1,
                "project open restores persisted tracker song/mode/selection stopped with restore epoch");
            auto openPlay=juce::JSON::parse(R"({"operation":"tracker","action":"play","mode":"pattern","pattern":0,"row":0})");
            loadCheck(trackerOpen.processor->request({openPlay})["ok"],"reopened tracker play admitted");
            bool reopenedPlaying=false;
            for(unsigned n=0;n<300;++n){
                const auto state=trackerOpen.pump();
                if(static_cast<bool>(state["tracker"]["playing"])){reopenedPlaying=true;break;}
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(reopenedPlaying,"reopened tracker plays the restored session");
        }
        // Project open/replace fences an active tracker before the audio install
        // boundary. A tracker play admitted during preparation with unchanged
        // persisted mode/selection is non-durable, and its old row due between
        // the accepted install and message adoption must never start or mutate
        // the newly installed project clips. The adopted project stays stopped.
        {
            ReplaceHarness trackerFence(block,48000);
            loadWav(trackerFence,0,monoFile,"tracker project-open fence fixture load");
            bool fenceStopped=false;
            for(unsigned n=0;n<8000;++n){
                const auto loaded=trackerFence.pump();
                if(static_cast<int>(loaded["tracks"][0]["length"])==static_cast<int>(monoSamples.size())
                    &&loaded["tracks"][0]["state"].toString()=="stopped"){
                    fenceStopped=true;break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(fenceStopped,"tracker project-open fence fixture settles stopped");
            loadCheck(post(trackerFence,juce::JSON::parse(
                R"({"operation":"setParameter","id":"syncMode","value":0})"))["ok"],
                "tracker project-open fence unsync mode");
            loadCheck(post(trackerFence,juce::JSON::parse(
                R"({"operation":"setParameter","id":"syncBpm","value":999})"))["ok"],
                "tracker project-open fence fast tempo");
            loadCheck(post(trackerFence,juce::JSON::parse(
                R"({"operation":"setParameter","id":"syncNum","value":1})"))["ok"],
                "tracker project-open fence single beat");
            for(const auto* command:{
                R"({"operation":"tracker","action":"setPattern","index":0,"rows":2,"data":{"1_0":"ON"}})",
                R"({"operation":"tracker","action":"setPlaylist","playlist":[0]})",
                R"({"operation":"tracker","action":"setMode","mode":"pattern"})",
                R"({"operation":"tracker","action":"selectPattern","index":0})"}){
                loadCheck(post(trackerFence,juce::JSON::parse(command))["ok"],
                    "tracker project-open fence song setup");
            }
            trackerFence.pump();
            trackerFence.processor->holdProjectOpenStageForTest(2);
            auto fenceReply=openPath(trackerFence,target,true);
            loadCheck(fenceReply["ok"],"tracker project-open fence replacement admitted");
            for(unsigned n=0;n<12000&&!trackerFence.processor->projectOpenStageHeldForTest();++n){
                trackerFence.pump();std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(trackerFence.processor->projectOpenStageHeldForTest(),
                "tracker project-open fence preparation held");
            loadCheck(post(trackerFence,juce::JSON::parse(
                R"({"operation":"tracker","action":"play","mode":"pattern","pattern":0})"))["ok"],
                "tracker project-open fence play admitted during preparation");
            bool fencePlaying=false;
            for(unsigned n=0;n<300;++n){
                const auto playing=trackerFence.pump();
                if(static_cast<bool>(playing["tracker"]["playing"])){fencePlaying=true;break;}
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(fencePlaying,"tracker project-open fence fixture is playing during preparation");
            trackerFence.processor->holdProjectOpenStageForTest(0);
            trackerFence.processor->holdProjectOpenStageForTest(3);
            bool adoptionHeld=false;
            for(unsigned n=0;n<12000;++n){
                const auto state=trackerFence.pump();
                if(trackerFence.processor->projectOpenStageHeldForTest()){adoptionHeld=true;break;}
                if(state["projectOpenState"].toString()=="failed"
                    ||state["projectOpenState"].toString()=="cancelled"){
                    loadCheck(false,"tracker project-open fence replacement failed before install");
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            loadCheck(adoptionHeld,"tracker project-open fence reaches post-install adoption hold");
            // The accepted install has replaced track 0 with the archive clip.
            // Pump past the old song's next row due sample before adoption.
            bool fenceStayedStopped=true;
            for(unsigned n=0;n<200;++n){
                const auto installed=trackerFence.pump();
                if(installed["tracks"][0]["state"].toString()!="stopped"
                    ||static_cast<double>(installed["tracks"][0]["position"])!=0.0){
                    fenceStayedStopped=false;break;
                }
            }
            loadCheck(fenceStayedStopped,
                "old tracker rows never start or mutate newly installed project clips before adoption");
            const auto heldState=trackerFence.pump();
            loadCheck(!static_cast<bool>(heldState["tracker"]["playing"]),
                "project-open stop fence cancels tracker playback before adoption");
            trackerFence.processor->holdProjectOpenStageForTest(0);
            const auto fenceState=waitOpen(trackerFence,fenceReply,"tracker project-open fence terminal");
            loadCheck(fenceState["projectOpenState"].toString()=="opened",
                "tracker project-open fence replacement adopts project");
            loadCheck(fenceState["tracks"][0]["state"].toString()=="stopped"
                &&static_cast<int>(fenceState["tracks"][0]["length"])==static_cast<int>(monoSamples.size())
                &&static_cast<int>(fenceState["tracks"][0]["waveformId"])!=0
                &&static_cast<double>(fenceState["tracks"][0]["position"])==0.0
                &&!static_cast<bool>(fenceState["tracker"]["playing"]),
                "adopted project stays stopped at zero with tracker cancelled");
        }
    });

    projectRecoveryProcessorTests(block);
    projectRecentProcessorTests(block);
    legacyImportProcessorTests(block);
    reaperExportProcessorTests(block);
    std::cout<<"PASS project save/inspect/open "<<block<<": coherent 20-track manifest/state/float32 WAVs, Unicode names, controls/FX/AFX/MIDI/global, exact bytes, overwrite/failure/cancel/chooser/race, chooser-name admission revisions, STOP ALL/DEL/re-prepare, read-only inspect with malformed hash/size/entry/schema/state/WAV/nonfinite and >16-bit-exact PCM, OOM/cancel/reconfigure recovery, live state unchanged, empty-session same-rate open with exact PCM/names/controls/FX/AFX/MIDI/global, nonempty/rate/prepare/cancel/chooser refusal and fresh recovery, confirmed stopped-session replacement with exact PCM/state/name/FX/MIDI/history retirement, default refusal, OOM/corrupt preservation, GUI confirm/cancel/edit/STOP ALL/DEL/late-callback rejection, preparation-stage name/APVTS/MIDI edit fencing, post-submission refusal/APVTS preservation, chooser witness fail-closed recovery, explicit CLI forget on empty/nonempty sessions and fresh save/reopen recovery, zero callback allocation\n";
    root.deleteRecursively();
    deleteProjectTestRecoveryDirectories();
    return 0;
}
