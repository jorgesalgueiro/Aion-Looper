#ifndef NOMINMAX
#define NOMINMAX
#endif
#define JUCE_PLUGINHOST_VST3 1
#define JUCE_PLUGINHOST_LV2 1
#include "plugin/Processor.h"
#include "plugin/LocalCommandServer.h"
#include "core/DroneFactoryPresets.h"
#include "core/FullPresetCatalog.h"
#include "core/MusicalPresetCatalog.h"
#include "core/DeviceCallbackScope.h"
#include "core/ReaperProject.h"
#include "core/Wav.h"
#include "plugin/DeviceOutputLatency.h"
#include "ui/WebEditor.h"
#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <vector>
#include <juce_audio_utils/juce_audio_utils.h>
#include "plugin/HostedPluginFormats.h"
#include "plugin/HostedInstrumentHost.h"
#include "plugin/ProcessorHostedEffects.h"
using namespace aion::hosted_detail;
static bool droneFxFromFactoryFullPreset(std::string_view name,aion::DroneFxSettings& out);
#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <unistd.h>
#endif
#if JucePlugin_Build_Standalone
#include "plugin/StandaloneHolder.h"
#endif
namespace aion {
std::unique_ptr<juce::AudioPluginFormat> HostedInstrumentHost::makeFormat(const std::string& format){
    if(format=="VST3")return std::make_unique<juce::VST3PluginFormatHeadless>();
    if(format=="LV2")return std::make_unique<juce::LV2PluginFormatHeadless>();
    return {};
}
}
namespace {
double processorClockSeconds() noexcept {return juce::Time::getMillisecondCounterHiRes()*0.001;}
aion::DeviceOutputLatency standaloneOutputLatency(const juce::AudioProcessor& processor){
#if JucePlugin_Build_Standalone
    if(auto* holder=juce::StandalonePluginHolder::getInstance())
        if(holder->processor.get()==&processor)return aion::readDeviceOutputLatency(holder->deviceManager.getCurrentAudioDevice());
#else
    juce::ignoreUnused(processor);
#endif
    return {};
}
bool inputAvailable(const juce::AudioProcessor& processor){
#if JucePlugin_Build_Standalone
    if(auto* holder=juce::StandalonePluginHolder::getInstance()){
        auto* device=holder->deviceManager.getCurrentAudioDevice();
        return device&&!holder->muteInput.load()&&device->getActiveInputChannels().countNumberOfSetBits()>0;
    }
#endif
    return processor.getTotalNumInputChannels()>0;
}
constexpr juce::int64 maxLoadBytes=64ll*1024*1024;
const char* loadDecodeMessage(aion::WavDecodeStatus status) noexcept {
    switch(status){
        case aion::WavDecodeStatus::sampleRateMismatch:return "WAV load rejected: sample rate must match the current audio rate; conversion is supported only between 44.1/48 kHz";
        case aion::WavDecodeStatus::unsupportedFormat:return "WAV load rejected: only RIFF/WAVE PCM or IEEE float is supported";
        case aion::WavDecodeStatus::unsupportedBitDepth:return "WAV load rejected: only 16- or 24-bit PCM or 32-bit IEEE float is supported";
        case aion::WavDecodeStatus::floatOutOfRange:return "WAV load rejected: 32-bit float samples must be finite and within +/-16.0";
        case aion::WavDecodeStatus::unsupportedChannels:return "WAV load rejected: only mono or stereo is supported";
        case aion::WavDecodeStatus::tooManyFrames:return "WAV load rejected: longer than the session audio pool";
        case aion::WavDecodeStatus::emptyData:return "WAV load rejected: no audio frames";
        case aion::WavDecodeStatus::cancelled:return "WAV load cancelled";
        default:return nullptr;
    }
}
// Loaded WAV filenames become loop labels only through this rule. The message
// owner validates the label with the same UTF-8 byte bound as renameLoop; an
// unsuitable basename simply leaves the existing label alone.
juce::String loadLoopLabel(const juce::String& fileName){
    // The admission path keeps the original filename string; deriving the label
    // here must not construct a File from a bare relative name. Take the leaf
    // from either separator and remove only one final, case-insensitive WAV
    // suffix, so other dots/suffixes remain part of the label.
    auto label=fileName.fromLastOccurrenceOf("/",false,false);
    label=label.fromLastOccurrenceOf("\\",false,false);
    if(label.endsWithIgnoreCase(".wav"))label=label.dropLastCharacters(4);
    if(label.isEmpty()||label.getNumBytesAsUTF8()>4096
        ||!juce::CharPointer_UTF8::isValidString(label.toRawUTF8(),label.getNumBytesAsUTF8()))return {};
    return label;
}
// Message-worker only. Shared by every REAPER media/project write so the exact
// open/write/flush/status contract is identical for one file or a full project.
bool writeReaperFile(const juce::File& file,const void* data,std::size_t size,juce::String& error){
    juce::FileOutputStream stream(file);
    if(!stream.openedOk()){
        error="open failed: "+stream.getStatus().getErrorMessage();
        return false;
    }
    if(size&&!stream.write(data,static_cast<int>(size))){
        error="write failed";
        return false;
    }
    stream.flush();
    if(stream.getStatus().failed()){
        error=stream.getStatus().getErrorMessage();
        return false;
    }
    return true;
}
}
namespace {
// Bounded native project archive helpers. All work here is off the audio
// callback; the project worker owns the snapshot PCM and encoded bytes.
struct Sha256 {
    Sha256(){reset();}
    void reset() noexcept {
        static constexpr std::uint32_t initial[8]{0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
            0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u};
        std::copy(std::begin(initial),std::end(initial),state);bitLength=0;used=0;
    }
    void update(const void* data,std::size_t size) noexcept {
        const auto* bytes=static_cast<const std::uint8_t*>(data);
        bitLength+=static_cast<std::uint64_t>(size)*8u;
        while(size){
            const auto take=std::min(size,sizeof(buffer)-used);
            std::memcpy(buffer+used,bytes,take);bytes+=take;size-=take;used+=take;
            if(used==sizeof(buffer)){transform(buffer);used=0;}
        }
    }
    std::string hex() noexcept {
        const auto totalBits=bitLength;
        const std::uint8_t pad=0x80;update(&pad,1);
        const std::uint8_t zero=0;while(used!=56)update(&zero,1);
        std::uint8_t length[8]{};for(unsigned i=0;i<8;++i)length[7-i]=static_cast<std::uint8_t>(totalBits>>(i*8));
        std::memcpy(buffer+used,length,8);transform(buffer);used=0;
        static constexpr char digits[]="0123456789abcdef";
        std::string text;text.resize(64);
        for(unsigned i=0;i<8;++i)for(unsigned b=0;b<4;++b){
            const auto value=static_cast<std::uint8_t>(state[i]>>(24-b*8));
            text[(i*4+b)*2]=digits[value>>4];text[(i*4+b)*2+1]=digits[value&15];
        }
        return text;
    }
private:
    static std::uint32_t rotr(std::uint32_t value,unsigned bits) noexcept {return (value>>bits)|(value<<(32-bits));}
    void transform(const std::uint8_t* block) noexcept {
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
            |(static_cast<std::uint32_t>(block[i*4+1])<<16)
            |(static_cast<std::uint32_t>(block[i*4+2])<<8)|block[i*4+3];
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
        state[0]+=a;state[1]+=b;state[2]+=c;state[3]+=d;state[4]+=e;state[5]+=f;state[6]+=g;state[7]+=h;
    }
    std::uint32_t state[8]{};std::uint64_t bitLength=0;std::uint8_t buffer[64]{};std::size_t used=0;
};
std::string sha256Hex(const void* data,std::size_t size){
    Sha256 hash;hash.update(data,size);return hash.hex();
}
std::string sha256Hex(const std::vector<std::uint8_t>& bytes){return sha256Hex(bytes.data(),bytes.size());}
juce::String hexString(const std::string& hex){return juce::String::fromUTF8(hex.c_str());}
juce::String projectAppVersion(){
   #ifdef JucePlugin_VersionString
    return juce::String(JucePlugin_VersionString);
   #else
    return "0.76.16";
   #endif
}
juce::String projectSuggestedFilename(const juce::String& projectName){
    auto stem=juce::File::createLegalFileName(projectName.trim());
    if(stem.isEmpty())stem="project";
    if(stem.getNumBytesAsUTF8()>180)stem=stem.substring(0,180);
    return stem+".aionp";
}
struct ProjectArchiveEntry {
    juce::String path;
    std::vector<std::uint8_t> bytes;
    juce::String sha256;
};
juce::var projectManifest(const AionProcessor::ProjectSaveJob& job,
                          const std::vector<ProjectArchiveEntry>& audio,
                          const juce::String& stateHash){
    auto* root=new juce::DynamicObject();juce::var value(root);
    root->setProperty("format","aion-project");
    root->setProperty("formatVersion",1);
    root->setProperty("appVersion",projectAppVersion());
    root->setProperty("createdUtc",job.createdUtc.isNotEmpty()
        ?job.createdUtc:juce::Time::getCurrentTime().toISO8601(true));
    root->setProperty("projectName",job.projectName);
    root->setProperty("sampleRate",job.snapshot.sampleRate);
    root->setProperty("snapshotFrame",static_cast<juce::int64>(job.snapshot.frame));
    root->setProperty("state","state.bin");
    root->setProperty("stateSha256",stateHash);
    juce::Array<juce::var> tracks;
    for(unsigned id=0;id<aion::LoopBank::trackCount;++id){
        const auto& track=job.snapshot.tracks[id];
        auto* entry=new juce::DynamicObject();juce::var trackValue(entry);
        entry->setProperty("id",static_cast<int>(id));
        entry->setProperty("name",job.names[id]);
        entry->setProperty("sourceChannels",static_cast<int>(track.present?track.sourceChannels:2));
        entry->setProperty("length",static_cast<int>(track.present?track.length:0));
        entry->setProperty("volume",track.volume);
        entry->setProperty("pan",track.pan);
        entry->setProperty("muted",track.muted);
        entry->setProperty("feedback",track.feedback);
        entry->setProperty("playbackRate",track.playbackRate);
        entry->setProperty("startDelay",track.startDelay);
        entry->setProperty("reverse",track.reverse);
        if(track.originalBpm>0)entry->setProperty("originalBpm",track.originalBpm);
        entry->setProperty("dynamicRecorded",track.dynamicRecorded);
        if(track.present){
            const auto path=juce::String("audio/loop-")+juce::String(id).paddedLeft('0',2)+".wav";
            entry->setProperty("audio",path);
            const auto found=std::find_if(audio.begin(),audio.end(),[&](const ProjectArchiveEntry& item){return item.path==path;});
            entry->setProperty("audioSha256",found!=audio.end()?found->sha256:juce::String{});
        }
        tracks.add(trackValue);
    }
    root->setProperty("tracks",juce::var(tracks));
    juce::Array<juce::var> samplers;
    for(unsigned id=0;id<aion::samplerCapacity;++id){
        const auto& clip=job.samplerClips[id];
        if(!clip.present)continue;
        auto* entry=new juce::DynamicObject();juce::var samplerValue(entry);
        const auto path=juce::String("audio/sampler-")+juce::String(id).paddedLeft('0',2)+".wav";
        entry->setProperty("id",static_cast<int>(id));
        entry->setProperty("sourceChannels",clip.mono?1:2);
        entry->setProperty("length",static_cast<int>(clip.left.size()));
        entry->setProperty("sampleRate",clip.sampleRate);
        entry->setProperty("audio",path);
        const auto found=std::find_if(audio.begin(),audio.end(),[&](const ProjectArchiveEntry& item){return item.path==path;});
        entry->setProperty("audioSha256",found!=audio.end()?found->sha256:juce::String{});
        samplers.add(samplerValue);
    }
    root->setProperty("samplers",juce::var(samplers));
    return value;
}
void projectWaveform(AionProcessor::ProjectSaveJob& job,unsigned id,ProjectArchiveEntry& entry){
    const auto& track=job.snapshot.tracks[id];
    const auto& left=job.snapshot.left[id];
    const auto& right=job.snapshot.right[id];
    if(!track.present||left.empty())throw std::runtime_error("empty project audio entry");
    entry.path=juce::String("audio/loop-")+juce::String(id).paddedLeft('0',2)+".wav";
    entry.bytes=aion::encodeWav(left,right,job.snapshot.sampleRate,track.sourceChannels,aion::WavEncoding::float32);
    entry.sha256=sha256Hex(entry.bytes);
}
void projectSamplerWaveform(AionProcessor::ProjectSaveJob& job,unsigned id,ProjectArchiveEntry& entry){
    const auto& clip=job.samplerClips[id];
    if(!clip.present||clip.left.empty())throw std::runtime_error("empty sampler project audio entry");
    entry.path=juce::String("audio/sampler-")+juce::String(id).paddedLeft('0',2)+".wav";
    // A mono source is written as a one-channel WAV and declared as such in the
    // manifest; duplicating it to stereo would lose the pan law on reload.
    entry.bytes=aion::encodeWav(clip.left,clip.right,clip.sampleRate,clip.mono?1u:2u,
        aion::WavEncoding::float32);
    entry.sha256=sha256Hex(entry.bytes);
}
// Atomic no-replace publication for an unauthorized overwrite. The temporary
// file is created in the destination directory, so linking or moving it is a
// same-volume operation: either the new name appears with the complete archive
// or it fails, but a destination created after our last existence check is
// never replaced. Where the filesystem cannot provide this primitive the save
// fails clearly rather than falling back to a deleting rename.
bool publishProjectArchiveWithoutReplace(const juce::TemporaryFile& temporary,
                                         const juce::File& target,juce::String& error){
    const auto source=temporary.getFile();
   #if JUCE_WINDOWS
    if(MoveFileExW(source.getFullPathName().toWideCharPointer(),
                   target.getFullPathName().toWideCharPointer(),0))return true;
    const auto code=GetLastError();
    if(code==ERROR_FILE_EXISTS||code==ERROR_ALREADY_EXISTS){
        error="project save refused: destination already exists; authorize overwrite";return false;
    }
   #else
    if(::link(source.getFullPathName().toRawUTF8(),target.getFullPathName().toRawUTF8())==0){
        // The destination already names the complete archive; removing the
        // temporary name cannot affect publication.
        (void)temporary.deleteTemporaryFile();
        return true;
    }
    const auto code=errno;
    if(code==EEXIST){
        error="project save refused: destination already exists; authorize overwrite";return false;
    }
   #endif
    error="project save failed: destination cannot be published atomically without replacing a file";
    return false;
}
bool cleanupStagedBackups(std::span<juce::File> backups,std::span<char> backedUp,
                          bool injectFailure,juce::String& failures);
// Transactional single-file replacement shared by WAV export and project
// archive publication. An existing destination is staged as a unique sibling
// backup before the completed temporary is published; this lets an authorized
// overwrite replace a read-only destination on Windows (ReplaceFile refuses
// it) and restores the previous file unchanged when publication fails. Any
// backup surviving post-publication cleanup is reported by file name.
bool publishSingleFileWithBackup(juce::TemporaryFile& temporary,const juce::File& target,
                                 bool injectBackupCleanupFailure,bool injectPublishFailure,
                                 juce::String& cleanupFailures){
    cleanupFailures.clear();
    if(target.getFileName().isEmpty()||target.isDirectory())return false;
    if(!temporary.getFile().existsAsFile())return false;
    juce::File backup;
    bool backedUp=false,published=false;
    const auto restore=[&]{
        if(published){
            (void)target.setReadOnly(false);
            (void)target.deleteFile();
            published=false;
        }
        if(backedUp&&backup.moveFileTo(target))backedUp=false;
    };
    try {
        if(target.existsAsFile()){
            backup=target.getSiblingFile(target.getFileName()+".aion-backup-"+juce::Uuid().toString());
            if(!target.moveFileTo(backup))return false;
            backedUp=true;
        }else if(target.exists()){
            return false;
        }
        if(injectPublishFailure||!temporary.overwriteTargetFileWithTemporary()){
            restore();
            return false;
        }
        published=true;
    }catch(...){
        restore();
        throw;
    }
    if(!backedUp)return true;
    juce::File backupList[1]{backup};
    char backedUpFlags[1]{1};
    try {
        if(!cleanupStagedBackups(std::span<juce::File>(backupList,1),
                std::span<char>(backedUpFlags,1),injectBackupCleanupFailure,cleanupFailures)
            &&cleanupFailures.isEmpty())
            cleanupFailures="backup cleanup state is inconsistent";
    }catch(...){
        cleanupFailures=backup.getFileName();
    }
    return true;
}
// Returns false with a bounded message on every I/O, encode, rename or
// cancellation failure. The caller additionally checks the injected failure
// seam before opening any destination-visible temporary.
bool writeProjectArchive(AionProcessor::ProjectSaveJob& job,
                         std::vector<ProjectArchiveEntry>& allEntries,
                         const std::function<bool(const juce::File&,juce::String&)>& validateRecovery,
                         juce::String& error){
    job.writeWarning.clear();
    const auto injected=job.injectedFailure.load(std::memory_order_acquire);
    if(injected==static_cast<int>(AionProcessor::ProjectSaveInjectedFailure::outOfMemory))
        throw std::bad_alloc();
    if(injected==static_cast<int>(AionProcessor::ProjectSaveInjectedFailure::encode)){
        error="project save failed: injected encode failure";return false;
    }
    if(!job.overwriteAuthorized&&job.target.exists()){
        error="project save refused: destination already exists; authorize overwrite";return false;
    }
    if(job.cancel.load(std::memory_order_acquire)){
        error="project save cancelled";return false;
    }
    juce::TemporaryFile temporary(job.target);
    try {
        juce::ZipFile::Builder builder;
        for(auto& entry:allEntries){
            builder.addEntry(std::make_unique<juce::MemoryInputStream>(entry.bytes.data(),entry.bytes.size(),false),
                             0,entry.path,juce::Time::getCurrentTime());
        }
        juce::FileOutputStream stream(temporary.getFile());
        if(!stream.openedOk()){error="project save failed: could not open the temporary file";return false;}
        if(!builder.writeToStream(stream,nullptr)){error="project save failed: could not build the archive";return false;}
        stream.flush();
        if(stream.getStatus().failed()){error="project save failed: could not write the archive";return false;}
    } catch(const std::bad_alloc&) {
        throw;
    } catch(const std::exception& failure) {
        error=juce::String("project save failed: ")+failure.what();return false;
    } catch(...) {
        error="project save failed: archive encoding error";return false;
    }
    if(job.cancel.load(std::memory_order_acquire)){
        temporary.deleteTemporaryFile();error="project save cancelled";return false;
    }
    if(injected==static_cast<int>(AionProcessor::ProjectSaveInjectedFailure::write)){
        temporary.deleteTemporaryFile();error="project save failed: injected write failure";return false;
    }
    if(injected==static_cast<int>(AionProcessor::ProjectSaveInjectedFailure::rename)){
        temporary.deleteTemporaryFile();error="project save failed: injected rename failure";return false;
    }
    // D2b36: a recovery archive is published only after the same bounded reader
    // proves the completed sibling temporary is a complete version-1 project.
    // Failure deletes only that temporary; the previous recovery stays intact.
    if(job.recovery){
        if(!validateRecovery){
            temporary.deleteTemporaryFile();
            error="project autosave failed: recovery validation is unavailable";return false;
        }
        juce::String validationError;
        if(!validateRecovery(temporary.getFile(),validationError)){
            temporary.deleteTemporaryFile();
            error=validationError.isNotEmpty()
                ?"project autosave failed validation: "+validationError
                :juce::String("project autosave failed validation");return false;
        }
        if(job.cancel.load(std::memory_order_acquire)){
            temporary.deleteTemporaryFile();error="Project autosave cancelled";return false;
        }
    }
    // Deterministic post-write/pre-commit hold. A destination created by another
    // owner in this window must make the no-replace publication fail.
    if(job.commitHoldForTest.load(std::memory_order_acquire)){
        job.commitReached.store(true,std::memory_order_release);
        while(job.commitHoldForTest.load(std::memory_order_acquire)
              &&!job.cancel.load(std::memory_order_acquire))
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if(job.cancel.load(std::memory_order_acquire)){
        temporary.deleteTemporaryFile();error="project save cancelled";return false;
    }
    // COMMIT POINT. Cancellation observed before this line leaves the
    // destination and any previous archive untouched. After it, publication is
    // atomic: a later cancellation cannot undo or partially replace the archive.
    if(job.overwriteAuthorized){
        const bool injectPublishFailure=injected==static_cast<int>(
            AionProcessor::ProjectSaveInjectedFailure::publication);
        const bool injectBackupCleanup=injected==static_cast<int>(
            AionProcessor::ProjectSaveInjectedFailure::backupCleanup);
        if(!publishSingleFileWithBackup(temporary,job.target,injectBackupCleanup,
                injectPublishFailure,job.writeWarning)){
            temporary.deleteTemporaryFile();
            job.writeWarning.clear();
            error=injectPublishFailure
                ?"project save failed: injected publication failure"
                :"project save failed: could not replace the destination";
            return false;
        }
    } else if(!publishProjectArchiveWithoutReplace(temporary,job.target,error)){
        temporary.deleteTemporaryFile();return false;
    }
    // Deterministic post-publication hold: cancellation here is too late and
    // must settle as a successful save of the already committed archive.
    if(job.publicationHoldForTest.load(std::memory_order_acquire)){
        job.publicationReached.store(true,std::memory_order_release);
        while(job.publicationHoldForTest.load(std::memory_order_acquire))
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

// D2b29 read-only project archive reader. Every size is checked against the
// version-1 writer's exact bounds before an entry is read; only the central
// directory tells us where bytes live, so no arbitrary archive path is ever
// extracted. Stored entries are required: the S1 writer never compresses, and
// rejecting other methods/encryption/data descriptors is explicit. All helpers
// run on the owned background reader, never on the audio callback.
constexpr std::uint64_t projectStateLimit=1024ull*1024ull;
constexpr std::uint64_t projectManifestLimit=256ull*1024ull;
constexpr std::uint64_t projectAudioLimit=static_cast<std::uint64_t>(aion::LoopBank::defaultFrames)*2ull*4ull+4096ull;
constexpr std::uint64_t projectSamplerAudioLimit=static_cast<std::uint64_t>(aion::samplerMaxFrames)*2ull*4ull+4096ull;
constexpr std::uint64_t projectUncompressedLimit=static_cast<std::uint64_t>(aion::LoopBank::trackCount)
    *projectAudioLimit+static_cast<std::uint64_t>(aion::samplerCapacity)*projectSamplerAudioLimit
    +projectStateLimit+projectManifestLimit;
constexpr std::uint64_t projectArchiveLimit=projectUncompressedLimit+2ull*1024ull*1024ull;
constexpr unsigned projectEntryLimit=aion::LoopBank::trackCount+aion::samplerCapacity+2u;

bool projectNumber(const juce::var& value,double& out){
    if(value.isInt()){out=static_cast<double>(static_cast<int>(value));return true;}
    if(value.isInt64()){out=static_cast<double>(static_cast<juce::int64>(value));return true;}
    if(value.isDouble()){out=static_cast<double>(value);return std::isfinite(out);}
    return false;
}
// Strict native project state helpers. A project archive is not a host session:
// it must be complete and it may not use the legacy readers' tolerant defaults.
constexpr unsigned projectNestingLimit=64;
bool projectJsonNestingBounded(const char* text,int size){
    unsigned depth=0;bool inString=false,escaped=false;
    for(int i=0;i<size;++i){
        const auto c=text[i];
        if(inString){
            if(escaped)escaped=false;
            else if(c=='\\')escaped=true;
            else if(c=='"')inString=false;
            continue;
        }
        if(c=='"'){inString=true;continue;}
        if(c=='{'||c=='['){if(++depth>projectNestingLimit)return false;}
        else if((c=='}'||c==']')&&depth>0)--depth;
    }
    return true;
}
bool projectXmlNestingBounded(const char* text,int size){
    unsigned depth=0;int i=0;
    const auto skipUntil=[&](int from,const char* terminator){
        const auto length=static_cast<int>(std::strlen(terminator));
        for(int j=from;j+length<=size;++j)
            if(std::memcmp(text+j,terminator,static_cast<std::size_t>(length))==0)return j+length;
        return -1;
    };
    while(i<size){
        if(text[i]!='<'){++i;continue;}
        if(i+4<=size&&text[i+1]=='!'&&text[i+2]=='-'&&text[i+3]=='-'){
            i=skipUntil(i+4,"-->");if(i<0)return false;continue;
        }
        if(i+9<=size&&std::memcmp(text+i,"<![CDATA[",9)==0){
            i=skipUntil(i+9,"]]>");if(i<0)return false;continue;
        }
        if(i+2<=size&&text[i+1]=='?'){
            i=skipUntil(i+2,"?>");if(i<0)return false;continue;
        }
        // DOCTYPE, ENTITY and every other declaration are outside the native
        // AionState format; refusing them also prevents entity expansion.
        if(i+2<=size&&text[i+1]=='!')return false;
        if(i+1<size&&text[i+1]=='/'){
            int j=i+2;while(j<size&&text[j]!='>')++j;
            if(j>=size||depth==0)return false;
            --depth;i=j+1;continue;
        }
        int j=i+1;char quote=0;
        for(;j<size;++j){
            const auto c=text[j];
            if(quote){if(c==quote)quote=0;}
            else if(c=='"'||c=='\'')quote=c;
            else if(c=='>')break;
        }
        if(j>=size)return false;
        const auto selfClosing=j>i+1&&text[j-1]=='/';
        if(!selfClosing&&++depth>projectNestingLimit)return false;
        i=j+1;
    }
    return depth==0;
}
// APVTS serializes denormalized values as strings. Require a complete numeric
// conversion; strtod accepting "" or a valid prefix is not enough.
bool projectStrictNumber(const juce::var& value,double& out){
    if(!value.isString())return false;
    const auto text=value.toString();
    if(text.isEmpty())return false;
    const auto* begin=text.toRawUTF8();
    char* end=nullptr;
    out=std::strtod(begin,&end);
    return end!=begin&&end==begin+std::strlen(begin)&&std::isfinite(out);
}
bool projectInteger(const juce::var& value,juce::int64& out){
    if(value.isInt()){out=static_cast<juce::int64>(static_cast<int>(value));return true;}
    if(value.isInt64()){out=static_cast<juce::int64>(value);return true;}
    return false;
}
bool projectTextValid(const juce::String& text,int maxBytes){
    if(text.getNumBytesAsUTF8()>maxBytes)return false;
    return text.isEmpty()||juce::CharPointer_UTF8::isValidString(text.toRawUTF8(),text.getNumBytesAsUTF8());
}
bool projectShaValid(const juce::String& text){
    if(text.length()!=64)return false;
    for(const auto c:text)if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;
    return true;
}
bool projectOnlyProperties(const juce::DynamicObject& object,std::initializer_list<const char*> allowed,juce::String& extra){
    const auto& properties=object.getProperties();
    for(int i=0;i<properties.size();++i){
        const auto name=properties.getName(i).toString();
        bool known=false;
        for(const auto* candidate:allowed)if(name==candidate){known=true;break;}
        if(!known){extra=name;return false;}
    }
    return true;
}
bool projectSafeEntryName(const std::uint8_t* bytes,std::size_t size){
    if(size==0||size>256)return false;
    if(!juce::CharPointer_UTF8::isValidString(reinterpret_cast<const char*>(bytes),static_cast<int>(size)))
        return false;
    std::size_t segment=0;
    for(std::size_t i=0;i<size;++i){
        const auto c=bytes[i];
        if(c<=0x1f||c==0x7f||c=='\\'||c==':')return false;
        if(c=='/'){
            if(i==segment||(i==segment+1&&bytes[segment]=='.'))return false;
            if(i==segment+2&&bytes[segment]=='.'&&bytes[segment+1]=='.')return false;
            segment=i+1;
        }
    }
    if(segment==size)return false;
    if(size==segment+1&&bytes[segment]=='.')return false;
    if(size==segment+2&&bytes[segment]=='.'&&bytes[segment+1]=='.')return false;
    return bytes[0]!='/';
}
std::uint32_t projectCrc32(const std::uint8_t* bytes,std::size_t size) noexcept {
    std::uint32_t crc=0xffffffffu;
    for(std::size_t i=0;i<size;++i){
        crc^=bytes[i];
        for(unsigned bit=0;bit<8;++bit)crc=(crc>>1)^(0xedb88320u&(0u-static_cast<std::uint32_t>(crc&1u)));
    }
    return ~crc;
}
std::uint16_t projectRead16(const std::uint8_t* bytes) noexcept {
    return static_cast<std::uint16_t>(bytes[0]|(static_cast<std::uint16_t>(bytes[1])<<8));
}
std::uint32_t projectRead32(const std::uint8_t* bytes) noexcept {
    return static_cast<std::uint32_t>(bytes[0])|(static_cast<std::uint32_t>(bytes[1])<<8)
        |(static_cast<std::uint32_t>(bytes[2])<<16)|(static_cast<std::uint32_t>(bytes[3])<<24);
}
bool projectReadAt(juce::FileInputStream& stream,std::uint64_t offset,void* destination,std::size_t size,
                   const std::atomic<bool>& cancel){
    if(offset>static_cast<std::uint64_t>(std::numeric_limits<juce::int64>::max()))return false;
    if(!stream.setPosition(static_cast<juce::int64>(offset)))return false;
    auto* bytes=static_cast<std::uint8_t*>(destination);
    while(size){
        if(cancel.load(std::memory_order_acquire))return false;
        const auto chunk=static_cast<int>(std::min<std::size_t>(size,64u*1024u));
        const auto read=stream.read(bytes,chunk);
        if(read!=chunk)return false;
        bytes+=read;size-=static_cast<std::size_t>(read);
    }
    return true;
}
struct ProjectZipEntry {
    std::string name;
    std::uint16_t flags=0,method=0;
    std::uint32_t crc=0;
    std::uint64_t compressed=0,uncompressed=0,localOffset=0,dataOffset=0;
};
bool projectReadCentralDirectory(juce::FileInputStream& stream,std::uint64_t fileSize,
                                 std::vector<ProjectZipEntry>& entries,juce::String& error){
    if(fileSize<22||fileSize>projectArchiveLimit){error="Project archive size is outside the supported bound";return false;}
    const auto tailSize=static_cast<std::size_t>(std::min<std::uint64_t>(fileSize,65557u));
    std::vector<std::uint8_t> tail(tailSize);
    std::atomic<bool> neverCancelled{false};
    if(!projectReadAt(stream,fileSize-tailSize,tail.data(),tail.size(),neverCancelled)){
        error="Project archive could not be read";return false;
    }
    std::size_t eocd=std::string::npos;
    for(std::size_t i=tailSize>=22?tailSize-22:0;;--i){
        if(projectRead32(tail.data()+i)==0x06054b50u){
            const auto comment=projectRead16(tail.data()+i+20);
            if(i+22+comment==tailSize){eocd=i;break;}
        }
        if(i==0)break;
    }
    if(eocd==std::string::npos){error="Project archive is not a readable ZIP";return false;}
    const auto disk=projectRead16(tail.data()+eocd+4),centralDisk=projectRead16(tail.data()+eocd+6);
    const auto entriesOnDisk=projectRead16(tail.data()+eocd+8),entryCount=projectRead16(tail.data()+eocd+10);
    const auto centralSize=projectRead32(tail.data()+eocd+12),centralOffset=projectRead32(tail.data()+eocd+16);
    if(disk!=0||centralDisk!=0||entriesOnDisk!=entryCount){
        error="Multi-disk project archives are unsupported";return false;
    }
    if(entryCount==0xffffu||centralSize==0xffffffffu||centralOffset==0xffffffffu){
        error="ZIP64 project archives are unsupported";return false;
    }
    if(entryCount<2||entryCount>projectEntryLimit){
        error="Project archive entry count is outside the version-1 bound";return false;
    }
    const auto eocdOffset=fileSize-tailSize+eocd;
    if(static_cast<std::uint64_t>(centralOffset)+centralSize>eocdOffset||centralSize>1024u*1024u){
        error="Project archive central directory is outside the supported bound";return false;
    }
    std::vector<std::uint8_t> central(centralSize);
    std::atomic<bool> neverCentral{false};
    if(!projectReadAt(stream,centralOffset,central.data(),central.size(),neverCentral)){
        error="Project archive central directory could not be read";return false;
    }
    entries.clear();entries.reserve(entryCount);
    std::size_t position=0;
    std::uint64_t totalUncompressed=0;
    for(unsigned index=0;index<entryCount;++index){
        if(position+46>central.size()||projectRead32(central.data()+position)!=0x02014b50u){
            error="Project archive central directory is malformed";return false;
        }
        const auto* record=central.data()+position;
        ProjectZipEntry entry;
        entry.flags=projectRead16(record+8);entry.method=projectRead16(record+10);
        entry.crc=projectRead32(record+16);
        entry.compressed=projectRead32(record+20);entry.uncompressed=projectRead32(record+24);
        const auto nameLength=projectRead16(record+28),extraLength=projectRead16(record+30);
        const auto commentLength=projectRead16(record+32),diskStart=projectRead16(record+34);
        entry.localOffset=projectRead32(record+42);
        const auto recordSize=static_cast<std::size_t>(46)+nameLength+extraLength+commentLength;
        if(position+recordSize>central.size()||diskStart!=0){
            error="Project archive central directory is malformed";return false;
        }
        if(!projectSafeEntryName(record+46,nameLength)){
            error="Project archive contains an unsafe entry name";return false;
        }
        entry.name.assign(reinterpret_cast<const char*>(record+46),nameLength);
        for(const auto& existing:entries)if(existing.name==entry.name){
            error=juce::String("Project archive contains duplicate entry '")+juce::String(entry.name)
                +"'";return false;
        }
        if(entry.flags&0x0001u){error="Encrypted project archive entries are unsupported";return false;}
        if(entry.flags&0x0008u){error="ZIP data descriptors are unsupported in project archives";return false;}
        if((entry.flags&~0x0800u)!=0u){error="Project archive uses unsupported ZIP flags";return false;}
        if(entry.method!=0){error="Compressed project archive entries are unsupported";return false;}
        if(entry.compressed!=entry.uncompressed){
            error="Project archive entry sizes are inconsistent";return false;
        }
        if(entry.uncompressed>projectAudioLimit){
            error=juce::String("Project archive entry '")+juce::String(entry.name)
                +"' exceeds its size bound";return false;
        }
        if(entry.uncompressed>projectUncompressedLimit-totalUncompressed){
            error="Project archive total uncompressed size exceeds the supported bound";return false;
        }
        totalUncompressed+=entry.uncompressed;
        if(entry.localOffset+30u>centralOffset){
            error="Project archive entry header lies outside the data region";return false;
        }
        std::uint8_t local[30]{};
        std::atomic<bool> never{false};
        if(!projectReadAt(stream,entry.localOffset,local,sizeof local,never)
            ||projectRead32(local)!=0x04034b50u){
            error="Project archive local header is malformed";return false;
        }
        const auto localFlags=projectRead16(local+6),localMethod=projectRead16(local+8);
        const auto localCrc=projectRead32(local+14),localCompressed=projectRead32(local+18);
        const auto localUncompressed=projectRead32(local+22);
        const auto localNameLength=projectRead16(local+26),localExtraLength=projectRead16(local+28);
        if(localFlags!=entry.flags||localMethod!=entry.method||localCrc!=entry.crc
            ||localCompressed!=entry.compressed||localUncompressed!=entry.uncompressed
            ||localNameLength!=nameLength){
            error="Project archive local header does not match its directory record";return false;
        }
        std::vector<std::uint8_t> localName(localNameLength);
        if(localNameLength){
            std::atomic<bool> neverName{false};
            if(!projectReadAt(stream,entry.localOffset+30,localName.data(),localName.size(),neverName)){
                error="Project archive local entry name could not be read";return false;
            }
            if(std::memcmp(localName.data(),entry.name.data(),localName.size())!=0){
                error="Project archive local entry name does not match its directory record";return false;
            }
        }
        entry.dataOffset=entry.localOffset+30u+localNameLength+localExtraLength;
        if(entry.dataOffset+entry.uncompressed>centralOffset){
            error="Project archive entry data overlaps the central directory";return false;
        }
        entries.push_back(std::move(entry));
        position+=recordSize;
    }
    if(position!=central.size()){error="Project archive central directory has trailing data";return false;}
    return true;
}
bool projectReadEntry(juce::FileInputStream& stream,const ProjectZipEntry& entry,std::uint64_t limit,
                      std::vector<std::uint8_t>& bytes,const std::atomic<bool>& cancel,juce::String& error){
    if(entry.uncompressed>limit||entry.uncompressed>projectAudioLimit){
        error=juce::String("Project archive entry '")+juce::String(entry.name)+"' exceeds its size bound";
        return false;
    }
    bytes.resize(static_cast<std::size_t>(entry.uncompressed));
    if(!bytes.empty()&&!projectReadAt(stream,entry.dataOffset,bytes.data(),bytes.size(),cancel)){
        if(cancel.load(std::memory_order_acquire))return false;
        error=juce::String("Project archive entry '")+juce::String(entry.name)+"' could not be read";
        return false;
    }
    if(projectCrc32(bytes.data(),bytes.size())!=entry.crc){
        error=juce::String("Project archive entry '")+juce::String(entry.name)+"' failed its ZIP checksum";
        return false;
    }
    return true;
}
bool projectEntryNamed(const std::vector<ProjectZipEntry>& entries,const std::string& name,const ProjectZipEntry*& found){
    found=nullptr;
    for(const auto& entry:entries)if(entry.name==name){found=&entry;return true;}
    return false;
}
// Worker-internal control flow only: a bounded validation failure or an
// observed cancellation, never an object that crosses a thread boundary.
struct ProjectInspectError { juce::String message; };
struct ProjectInspectCancelled {};
juce::var projectInspectSummaryValue(const AionProcessor::ProjectInspectJob& job){
    auto* root=new juce::DynamicObject();juce::var value(root);
    root->setProperty("format","aion-project");
    root->setProperty("formatVersion",job.formatVersion);
    root->setProperty("appVersion",job.appVersion);
    root->setProperty("createdUtc",job.createdUtc);
    root->setProperty("projectName",job.projectName);
    root->setProperty("sampleRate",job.sampleRate);
    root->setProperty("snapshotFrame",static_cast<juce::int64>(job.snapshotFrame));
    root->setProperty("trackCount",static_cast<int>(job.trackCount));
    root->setProperty("presentTracks",static_cast<int>(job.presentTracks));
    root->setProperty("archiveBytes",static_cast<juce::int64>(job.archiveBytes));
    root->setProperty("stateBytes",static_cast<juce::int64>(job.stateBytes));
    root->setProperty("audioBytes",static_cast<juce::int64>(job.audioBytes));
    root->setProperty("stateSha256",job.stateSha256);
    juce::Array<juce::var> tracks;
    for(const auto& track:job.tracks){
        auto* entry=new juce::DynamicObject();juce::var trackValue(entry);
        entry->setProperty("id",static_cast<int>(track.id));
        entry->setProperty("present",track.present);
        entry->setProperty("length",static_cast<int>(track.length));
        entry->setProperty("sourceChannels",static_cast<int>(track.channels));
        entry->setProperty("sampleRate",track.sampleRate);
        entry->setProperty("name",track.name);
        if(track.present)entry->setProperty("pcmSha256",track.pcmSha256);
        tracks.add(trackValue);
    }
    root->setProperty("tracks",juce::var(tracks));
    return value;
}
// Reusable staged MIDI/APVTS state validation shared by setStateInformation and
// the read-only project reader. It never mutates the processor or APVTS.
bool parseMidiSettingsState(const juce::ValueTree& state,aion::MidiSettings& next,bool requireComplete,
                            juce::String& reason){
    unsigned settingsCount=0;
    for(const auto& child:state)if(child.hasType("MidiSettings"))++settingsCount;
    if(settingsCount==0){
        if(requireComplete){reason="Project state has no MIDI settings";return false;}
        return true;
    }
    if(settingsCount>1){reason="Project state has duplicate MIDI settings";return false;}
    const auto stored=state.getChildWithName("MidiSettings");
    const auto enabled=stored.getProperty("enabled").toString();
    if(enabled!="0"&&enabled!="1"){reason="Project MIDI settings have an invalid enabled flag";return false;}
    next.enabled=enabled=="1";
    const auto version=stored.getProperty("version",1).toString();
    const auto knownVersion=[&](const juce::String& text){
        for(int candidate=1;candidate<=14;++candidate)if(text==juce::String(candidate))return true;
        return false;
    };
    if(!knownVersion(version)){reason="Project MIDI settings use an unsupported version";return false;}
    const unsigned count=version=="14"?aion::MidiSettings::bindingCount:version=="13"?aion::MidiSettings::inputTrimBase:version=="12"?aion::MidiSettings::grizBase:version=="11"?aion::MidiSettings::zigZBase:version=="10"?aion::MidiSettings::duskBase:version=="9"?aion::MidiSettings::reverbBase+4:version=="8"?aion::MidiSettings::reverbBase:version=="7"?aion::MidiSettings::delayBase:version=="6"?aion::MidiSettings::driveBase:version=="5"?aion::MidiSettings::arpBase:version=="4"?aion::MidiSettings::compressorBase:version=="3"?aion::MidiSettings::eqBase:version=="2"?aion::MidiSettings::muteBase:aion::MidiSettings::volumeBase;
    for(unsigned i=0;i<count;++i){
        const auto value=stored.getProperty("binding"+juce::String(i)).toString();
        if(value.isEmpty()||!value.containsOnly("0123456789")||value.getLargeIntValue()>65535){
            reason="Project MIDI settings have an invalid binding";return false;
        }
        next.bindings[i]=static_cast<std::uint16_t>(value.getIntValue());
    }
    if(version=="4"||version=="5"||version=="6"||version=="7"||version=="8"||version=="9"
        ||version=="10"||version=="11"||version=="12"||version=="13"||version=="14"){
        const auto value=stored.getProperty("eqTrack").toString();
        if(value.isEmpty()||value.length()>2||!value.containsOnly("0123456789")
            ||value.getIntValue()>=static_cast<int>(aion::LoopBank::trackCount)){
            reason="Project MIDI settings have an invalid EQ track";return false;
        }
        next.eqTrack=static_cast<unsigned>(value.getIntValue());
    }
    return true;
}
bool mixerNumber(const juce::var& value,double& out){
    if(value.isDouble()||value.isInt()||value.isInt64()){
        out=static_cast<double>(value);
        return std::isfinite(out);
    }
    return projectStrictNumber(value,out);
}
juce::String mixerExact(float value){
    char buffer[64];
    const auto result=std::to_chars(buffer,buffer+sizeof(buffer),static_cast<double>(value),
        std::chars_format::general,std::numeric_limits<double>::max_digits10);
    return juce::String::fromUTF8(buffer,static_cast<int>(result.ptr-buffer));
}
juce::String mixerExactDouble(double value){
    char buffer[64];
    const auto result=std::to_chars(buffer,buffer+sizeof(buffer),value,
        std::chars_format::general,std::numeric_limits<double>::max_digits10);
    return juce::String::fromUTF8(buffer,static_cast<int>(result.ptr-buffer));
}
const char* inputFxBackendName(aion::InputFxBackend backend) noexcept {
    switch(backend){
    case aion::InputFxBackend::equalizer:return "native:eq";
    case aion::InputFxBackend::compressor:return "native:compressor";
    case aion::InputFxBackend::delay:return "native:delay";
    case aion::InputFxBackend::drive:return "native:drive";
    case aion::InputFxBackend::reverb:return "native:reverb";
    case aion::InputFxBackend::dusk:return "native:dusk";
    case aion::InputFxBackend::zigZ:return "native:zigZ";
    case aion::InputFxBackend::fuzz:return "native:fuzz";
    case aion::InputFxBackend::griz:return "native:griz";
    case aion::InputFxBackend::arpDelay:return "native:arpDelay";
    case aion::InputFxBackend::overdrive:return "native:overdrive";
    case aion::InputFxBackend::empty:return "empty";
    }
    return "empty";
}
juce::String inputFxPresetName(aion::InputFxBackend backend,std::uint8_t preset){
    if(backend==aion::InputFxBackend::equalizer&&preset&&preset<=aion::eqPresetNames.size()){
        const auto name=aion::eqPresetNames[preset-1];
        return juce::String::fromUTF8(name.data(),static_cast<int>(name.size()));
    }
    if(backend==aion::InputFxBackend::compressor&&preset&&preset<=aion::compressorPresetNames.size()){
        const auto name=aion::compressorPresetNames[preset-1];
        return juce::String::fromUTF8(name.data(),static_cast<int>(name.size()));
    }
    if(backend==aion::InputFxBackend::delay&&preset&&preset<=aion::delayPresetNames.size()){
        const auto name=aion::delayPresetNames[preset-1];
        return juce::String::fromUTF8(name.data(),static_cast<int>(name.size()));
    }
    if(backend==aion::InputFxBackend::drive){
        const auto presets=aion::drivePresets(aion::inputDriveKind);
        if(preset&&preset<=presets.size()){
            const auto name=presets[preset-1].name;
            return juce::String::fromUTF8(name.data(),static_cast<int>(name.size()));
        }
    }
    if(backend==aion::InputFxBackend::fuzz){
        const auto presets=aion::drivePresets(aion::inputFuzzKind);
        if(preset&&preset<=presets.size()){
            const auto name=presets[preset-1].name;
            return juce::String::fromUTF8(name.data(),static_cast<int>(name.size()));
        }
    }
    if(backend==aion::InputFxBackend::reverb&&preset&&preset<=aion::reverbPresetNames.size()){
        const auto name=aion::reverbPresetNames[preset-1];
        return juce::String::fromUTF8(name.data(),static_cast<int>(name.size()));
    }
    if(backend==aion::InputFxBackend::dusk&&preset&&preset<=aion::duskPresetNames.size()){
        const auto name=aion::duskPresetNames[preset-1];
        return juce::String::fromUTF8(name.data(),static_cast<int>(name.size()));
    }
    if(backend==aion::InputFxBackend::zigZ&&preset&&preset<=aion::zigZPresetNames.size()){
        const auto name=aion::zigZPresetNames[preset-1];
        return juce::String::fromUTF8(name.data(),static_cast<int>(name.size()));
    }
    if(backend==aion::InputFxBackend::griz&&preset&&preset<=aion::grizPresetNames.size()){
        const auto name=aion::grizPresetNames[preset-1];
        return juce::String::fromUTF8(name.data(),static_cast<int>(name.size()));
    }
    if(backend==aion::InputFxBackend::arpDelay&&preset&&preset<=aion::arpPresetNames.size()){
        const auto name=aion::arpPresetNames[preset-1];
        return juce::String::fromUTF8(name.data(),static_cast<int>(name.size()));
    }
    if(backend==aion::InputFxBackend::overdrive){
        const auto presets=aion::drivePresets(aion::inputOverdriveKind);
        if(preset&&preset<=presets.size()){
            const auto name=presets[preset-1].name;
            return juce::String::fromUTF8(name.data(),static_cast<int>(name.size()));
        }
    }
    return {};
}
juce::ValueTree makeInputFxSlotsTree(const aion::InputFxChain& chain){
    juce::ValueTree fxSlots("FxSlots");
    for(std::size_t slot=0;slot<aion::inputFxCapacity;++slot){
        const auto& effect=chain[slot];
        if(effect.backend==aion::InputFxBackend::empty)continue;
        juce::ValueTree fx("FxSlot"),values("Parameters");
        fx.setProperty("slot",juce::String(static_cast<int>(slot)),nullptr);
        fx.setProperty("backend",inputFxBackendName(effect.backend),nullptr);
        fx.setProperty("enabled",effect.enabled?"1":"0",nullptr);
        if(effect.backend==aion::InputFxBackend::equalizer){
            fx.setProperty("preset",juce::String(static_cast<int>(effect.equalizerPreset)),nullptr);
            for(std::size_t n=0;n<aion::eqParameters.size();++n)
                values.setProperty(juce::Identifier(juce::String(aion::eqParameters[n].name.data(),aion::eqParameters[n].name.size())),mixerExact(effect.parameters[n]),nullptr);
        }else if(effect.backend==aion::InputFxBackend::compressor){
            fx.setProperty("preset",juce::String(static_cast<int>(effect.compressorPreset)),nullptr);
            for(std::size_t n=0;n<aion::compressorParameters.size();++n){
                const auto& spec=aion::compressorParameters[n];
                values.setProperty(juce::Identifier(juce::String(spec.name.data(),spec.name.size())),
                    mixerExact(effect.compressor[n]),nullptr);
            }
        }else if(effect.backend==aion::InputFxBackend::delay){
            fx.setProperty("preset",juce::String(static_cast<int>(effect.delayPreset)),nullptr);
            for(std::size_t n=0;n<aion::delayControls.size();++n){
                const auto& spec=aion::delayControls[n];
                values.setProperty(juce::Identifier(juce::String(spec.name.data(),spec.name.size())),
                    mixerExactDouble(effect.delay[n]),nullptr);
            }
        }else if(effect.backend==aion::InputFxBackend::drive){
            fx.setProperty("preset",juce::String(static_cast<int>(effect.drivePreset)),nullptr);
            const auto controls=aion::driveControls(aion::inputDriveKind);
            for(std::size_t n=0;n<controls.size();++n){
                const auto& spec=controls[n];
                values.setProperty(juce::Identifier(juce::String(spec.name.data(),spec.name.size())),
                    mixerExactDouble(effect.drive[n]),nullptr);
            }
        }else if(effect.backend==aion::InputFxBackend::fuzz){
            fx.setProperty("preset",juce::String(static_cast<int>(effect.fuzzPreset)),nullptr);
            const auto controls=aion::driveControls(aion::inputFuzzKind);
            for(std::size_t n=0;n<controls.size();++n){
                const auto& spec=controls[n];
                values.setProperty(juce::Identifier(juce::String(spec.name.data(),spec.name.size())),
                    mixerExactDouble(effect.fuzz[n]),nullptr);
            }
        }else if(effect.backend==aion::InputFxBackend::reverb){
            fx.setProperty("preset",juce::String(static_cast<int>(effect.reverbPreset)),nullptr);
            for(std::size_t n=0;n<aion::reverbControls.size();++n){
                const auto& spec=aion::reverbControls[n];
                values.setProperty(juce::Identifier(juce::String(spec.name.data(),spec.name.size())),
                    mixerExactDouble(effect.reverb[n]),nullptr);
            }
        }else if(effect.backend==aion::InputFxBackend::dusk){
            fx.setProperty("preset",juce::String(static_cast<int>(effect.duskPreset)),nullptr);
            for(std::size_t n=0;n<aion::duskControls.size();++n){
                const auto& spec=aion::duskControls[n];
                values.setProperty(juce::Identifier(juce::String(spec.name.data(),spec.name.size())),
                    mixerExactDouble(effect.dusk[n]),nullptr);
            }
        }else if(effect.backend==aion::InputFxBackend::zigZ){
            fx.setProperty("preset",juce::String(static_cast<int>(effect.zigZPreset)),nullptr);
            for(std::size_t n=0;n<aion::zigZControls.size();++n){
                const auto& spec=aion::zigZControls[n];
                values.setProperty(juce::Identifier(juce::String(spec.name.data(),spec.name.size())),
                    mixerExactDouble(effect.zigZ[n]),nullptr);
            }
        }else if(effect.backend==aion::InputFxBackend::griz){
            fx.setProperty("preset",juce::String(static_cast<int>(effect.grizPreset)),nullptr);
            for(std::size_t n=0;n<aion::grizControls.size();++n){
                const auto& spec=aion::grizControls[n];
                values.setProperty(juce::Identifier(juce::String(spec.name.data(),spec.name.size())),
                    mixerExactDouble(effect.griz[n]),nullptr);
            }
        }else if(effect.backend==aion::InputFxBackend::arpDelay){
            fx.setProperty("preset",juce::String(static_cast<int>(effect.arp.preset)),nullptr);
            fx.setProperty("voicing",effect.arp.voicing==aion::ArpVoicing::loose?"loose":"original",nullptr);
            for(std::size_t n=0;n<aion::arpControls.size();++n){
                const auto& spec=aion::arpControls[n];
                values.setProperty(juce::Identifier(juce::String(spec.name.data(),spec.name.size())),
                    mixerExactDouble(effect.arp.values[n]),nullptr);
            }
        }else if(effect.backend==aion::InputFxBackend::overdrive){
            fx.setProperty("preset",juce::String(static_cast<int>(effect.overdrivePreset)),nullptr);
            const auto controls=aion::driveControls(aion::inputOverdriveKind);
            for(std::size_t n=0;n<controls.size();++n){
                const auto& spec=controls[n];
                if(spec.name.empty())continue;
                values.setProperty(juce::Identifier(juce::String(spec.name.data(),spec.name.size())),
                    mixerExactDouble(effect.overdrive[n]),nullptr);
            }
        }
        fx.appendChild(values,nullptr);fxSlots.appendChild(fx,nullptr);
    }
    return fxSlots;
}
bool parseInputFxSlotsTree(const juce::ValueTree& fxSlots,aion::InputFxChain& chain,juce::String& reason){
    chain={};
    if(!fxSlots.hasType("FxSlots")||fxSlots.getNumProperties()!=0
        ||fxSlots.getNumChildren()>static_cast<int>(aion::inputFxCapacity)){
        reason="Project mixer FX slot container is invalid";return false;
    }
    std::array<bool,aion::inputFxCapacity> seenFx{};
    for(int child=0;child<fxSlots.getNumChildren();++child){
        const auto fx=fxSlots.getChild(child);std::uint64_t slot=0;bool enabled=false;
        if(!fx.hasType("FxSlot")||fx.getNumProperties()<3||!fx.hasProperty("slot")
            ||!fx.hasProperty("backend")||!fx.hasProperty("enabled")
            ||!mixerUnsigned(fx.getProperty("slot"),aion::inputFxCapacity-1,slot)
            ||seenFx[slot]||!mixerBoolean(fx.getProperty("enabled"),enabled)||fx.getNumChildren()!=1){
            reason="Project input FX slot is invalid or unsupported";return false;
        }
        const auto backend=fx.getProperty("backend").toString();
        if(backend!="native:eq"&&backend!="native:compressor"&&backend!="native:delay"
            &&backend!="native:drive"&&backend!="native:reverb"&&backend!="native:dusk"
            &&backend!="native:zigZ"&&backend!="native:fuzz"&&backend!="native:griz"
            &&backend!="native:arpDelay"&&backend!="native:overdrive"){
            reason="Project input FX slot is invalid or unsupported";return false;
        }
        const auto values=fx.getChild(0);
        auto& nextFx=chain[slot];seenFx[slot]=true;
        nextFx.enabled=enabled;
        if(backend=="native:eq"){
            if((fx.getNumProperties()!=3&&fx.getNumProperties()!=4)
                ||(fx.getNumProperties()==4&&!fx.hasProperty("preset"))
                ||!values.hasType("Parameters")||values.getNumChildren()!=0
                ||values.getNumProperties()!=static_cast<int>(aion::eqParameters.size())){
                reason="Project input EQ parameters are invalid";return false;
            }
            nextFx.backend=aion::InputFxBackend::equalizer;
            if(fx.hasProperty("preset")){
                std::uint64_t preset=0;
                if(!mixerUnsigned(fx.getProperty("preset"),aion::eqPresetNames.size(),preset)){
                    reason="Project input EQ preset is invalid";return false;
                }
                nextFx.equalizerPreset=static_cast<std::uint8_t>(preset);
            }
            for(std::size_t n=0;n<aion::eqParameters.size();++n){
                const auto& spec=aion::eqParameters[n];double number=0;
                const juce::Identifier name(juce::String(spec.name.data(),spec.name.size()));
                if(!values.hasProperty(name)||!mixerNumber(values.getProperty(name),number)
                    ||number<spec.minimum||number>spec.maximum){
                    reason="Project input EQ parameter outside range";return false;
                }
                nextFx.parameters[n]=static_cast<float>(number);
            }
        }else if(backend=="native:compressor"){
            std::uint64_t preset=0;
            if(fx.getNumProperties()!=4||!fx.hasProperty("preset")
                ||!mixerUnsigned(fx.getProperty("preset"),aion::compressorPresetNames.size(),preset)
                ||!values.hasType("Parameters")||values.getNumChildren()!=0
                ||values.getNumProperties()!=static_cast<int>(aion::compressorParameters.size())){
                reason="Project input Compressor parameters are invalid";return false;
            }
            nextFx.backend=aion::InputFxBackend::compressor;
            nextFx.compressorPreset=static_cast<std::uint8_t>(preset);
            for(std::size_t n=0;n<aion::compressorParameters.size();++n){
                const auto& spec=aion::compressorParameters[n];double number=0;
                const juce::Identifier name(juce::String(spec.name.data(),spec.name.size()));
                if(!values.hasProperty(name)||!mixerNumber(values.getProperty(name),number)
                    ||number<static_cast<double>(spec.minimum)||number>static_cast<double>(spec.maximum)){
                    reason="Project input Compressor parameter outside range";return false;
                }
                nextFx.compressor[n]=static_cast<float>(number);
            }
        }else if(backend=="native:delay"){
            std::uint64_t preset=0;
            if(fx.getNumProperties()!=4||!fx.hasProperty("preset")
                ||!mixerUnsigned(fx.getProperty("preset"),aion::delayPresetNames.size(),preset)
                ||!values.hasType("Parameters")||values.getNumChildren()!=0
                ||values.getNumProperties()!=static_cast<int>(aion::delayControls.size())){
                reason="Project input Delay parameters are invalid";return false;
            }
            nextFx.backend=aion::InputFxBackend::delay;
            nextFx.delayPreset=static_cast<std::uint8_t>(preset);
            for(std::size_t n=0;n<aion::delayControls.size();++n){
                const auto& spec=aion::delayControls[n];double number=0;
                const juce::Identifier name(juce::String(spec.name.data(),spec.name.size()));
                if(!values.hasProperty(name)||!mixerNumber(values.getProperty(name),number)
                    ||number<spec.minimum||number>spec.maximum
                    ||(n==6&&number!=0.0&&number!=1.0)){
                    reason="Project input Delay parameter outside range";return false;
                }
                nextFx.delay[n]=number;
            }
        }else if(backend=="native:drive"){
            const auto controls=aion::driveControls(aion::inputDriveKind);
            const auto presets=aion::drivePresets(aion::inputDriveKind);
            std::uint64_t preset=0;
            if(fx.getNumProperties()!=4||!fx.hasProperty("preset")
                ||!mixerUnsigned(fx.getProperty("preset"),presets.size(),preset)
                ||!values.hasType("Parameters")||values.getNumChildren()!=0
                ||values.getNumProperties()!=static_cast<int>(controls.size())){
                reason="Project input Drive parameters are invalid";return false;
            }
            nextFx.backend=aion::InputFxBackend::drive;
            nextFx.drivePreset=static_cast<std::uint8_t>(preset);
            for(std::size_t n=0;n<controls.size();++n){
                const auto& spec=controls[n];double number=0;
                const juce::Identifier name(juce::String(spec.name.data(),spec.name.size()));
                if(!values.hasProperty(name)||!mixerNumber(values.getProperty(name),number)
                    ||number<spec.minimum||number>spec.maximum){
                    reason="Project input Drive parameter outside range";return false;
                }
                nextFx.drive[n]=number;
            }
        }else if(backend=="native:reverb"){
            std::uint64_t preset=0;
            if(fx.getNumProperties()!=4||!fx.hasProperty("preset")
                ||!mixerUnsigned(fx.getProperty("preset"),aion::reverbPresetNames.size(),preset)
                ||!values.hasType("Parameters")||values.getNumChildren()!=0
                ||values.getNumProperties()!=static_cast<int>(aion::reverbControls.size())){
                reason="Project input Reverb parameters are invalid";return false;
            }
            nextFx.backend=aion::InputFxBackend::reverb;
            nextFx.reverbPreset=static_cast<std::uint8_t>(preset);
            for(std::size_t n=0;n<aion::reverbControls.size();++n){
                const auto& spec=aion::reverbControls[n];double number=0;
                const juce::Identifier name(juce::String(spec.name.data(),spec.name.size()));
                if(!values.hasProperty(name)||!mixerNumber(values.getProperty(name),number)
                    ||number<spec.minimum||number>spec.maximum){
                    reason="Project input Reverb parameter outside range";return false;
                }
                nextFx.reverb[n]=number;
            }
        }else if(backend=="native:dusk"){
            std::uint64_t preset=0;
            if(fx.getNumProperties()!=4||!fx.hasProperty("preset")
                ||!mixerUnsigned(fx.getProperty("preset"),aion::duskPresetNames.size(),preset)
                ||!values.hasType("Parameters")||values.getNumChildren()!=0
                ||values.getNumProperties()!=static_cast<int>(aion::duskControls.size())){
                reason="Project input Dusk parameters are invalid";return false;
            }
            nextFx.backend=aion::InputFxBackend::dusk;
            nextFx.duskPreset=static_cast<std::uint8_t>(preset);
            for(std::size_t n=0;n<aion::duskControls.size();++n){
                const auto& spec=aion::duskControls[n];double number=0;
                const juce::Identifier name(juce::String(spec.name.data(),spec.name.size()));
                if(!values.hasProperty(name)||!mixerNumber(values.getProperty(name),number)
                    ||number<spec.minimum||number>spec.maximum){
                    reason="Project input Dusk parameter outside range";return false;
                }
                nextFx.dusk[n]=number;
            }
        }else if(backend=="native:zigZ"){
            std::uint64_t preset=0;
            if(fx.getNumProperties()!=4||!fx.hasProperty("preset")
                ||!mixerUnsigned(fx.getProperty("preset"),aion::zigZPresetNames.size(),preset)
                ||!values.hasType("Parameters")||values.getNumChildren()!=0
                ||values.getNumProperties()!=static_cast<int>(aion::zigZControls.size())){
                reason="Project input ZigZ parameters are invalid";return false;
            }
            nextFx.backend=aion::InputFxBackend::zigZ;
            nextFx.zigZPreset=static_cast<std::uint8_t>(preset);
            for(std::size_t n=0;n<aion::zigZControls.size();++n){
                const auto& spec=aion::zigZControls[n];double number=0;
                const juce::Identifier name(juce::String(spec.name.data(),spec.name.size()));
                if(!values.hasProperty(name)||!mixerNumber(values.getProperty(name),number)
                    ||number<spec.minimum||number>spec.maximum){
                    reason="Project input ZigZ parameter outside range";return false;
                }
                nextFx.zigZ[n]=number;
            }
        }else if(backend=="native:fuzz"){
            const auto controls=aion::driveControls(aion::inputFuzzKind);
            const auto presets=aion::drivePresets(aion::inputFuzzKind);
            std::uint64_t preset=0;
            if(fx.getNumProperties()!=4||!fx.hasProperty("preset")
                ||!mixerUnsigned(fx.getProperty("preset"),presets.size(),preset)
                ||!values.hasType("Parameters")||values.getNumChildren()!=0
                ||values.getNumProperties()!=static_cast<int>(controls.size())){
                reason="Project input Fuzz parameters are invalid";return false;
            }
            nextFx.backend=aion::InputFxBackend::fuzz;
            nextFx.fuzzPreset=static_cast<std::uint8_t>(preset);
            for(std::size_t n=0;n<controls.size();++n){
                const auto& spec=controls[n];double number=0;
                const juce::Identifier name(juce::String(spec.name.data(),spec.name.size()));
                if(!values.hasProperty(name)||!mixerNumber(values.getProperty(name),number)
                    ||number<spec.minimum||number>spec.maximum){
                    reason="Project input Fuzz parameter outside range";return false;
                }
                nextFx.fuzz[n]=number;
            }
        }else if(backend=="native:griz"){
            std::uint64_t preset=0;
            if(fx.getNumProperties()!=4||!fx.hasProperty("preset")
                ||!mixerUnsigned(fx.getProperty("preset"),aion::grizPresetNames.size(),preset)
                ||!values.hasType("Parameters")||values.getNumChildren()!=0
                ||values.getNumProperties()!=static_cast<int>(aion::grizControls.size())){
                reason="Project input Griz parameters are invalid";return false;
            }
            nextFx.backend=aion::InputFxBackend::griz;
            nextFx.grizPreset=static_cast<std::uint8_t>(preset);
            for(std::size_t n=0;n<aion::grizControls.size();++n){
                const auto& spec=aion::grizControls[n];double number=0;
                const juce::Identifier name(juce::String(spec.name.data(),spec.name.size()));
                if(!values.hasProperty(name)||!mixerNumber(values.getProperty(name),number)
                    ||number<spec.minimum||number>(n==7?5.0:spec.maximum)){
                    reason="Project input Griz parameter outside range";return false;
                }
                nextFx.griz[n]=number;
            }
        }else if(backend=="native:arpDelay"){
            std::uint64_t preset=0;
            if((fx.getNumProperties()!=4&&fx.getNumProperties()!=5)||!fx.hasProperty("preset")
                ||(fx.getNumProperties()==5&&!fx.hasProperty("voicing"))
                ||!mixerUnsigned(fx.getProperty("preset"),aion::arpPresetNames.size(),preset)
                ||!values.hasType("Parameters")||values.getNumChildren()!=0
                ||values.getNumProperties()!=static_cast<int>(aion::arpControls.size())){
                reason="Project input Arp Delay parameters are invalid";return false;
            }
            nextFx.backend=aion::InputFxBackend::arpDelay;
            nextFx.arp.preset=static_cast<std::uint8_t>(preset);
            nextFx.arp.enabled=enabled;
            if(fx.hasProperty("voicing")){
                const auto voicing=fx.getProperty("voicing").toString();
                if(voicing=="loose")nextFx.arp.voicing=aion::ArpVoicing::loose;
                else if(voicing=="original")nextFx.arp.voicing=aion::ArpVoicing::original;
                else{reason="Project input Arp Delay voicing is invalid";return false;}
            }
            for(std::size_t n=0;n<aion::arpControls.size();++n){
                const auto& spec=aion::arpControls[n];double number=0;
                const juce::Identifier name(juce::String(spec.name.data(),spec.name.size()));
                if(!values.hasProperty(name)||!mixerNumber(values.getProperty(name),number)
                    ||number<spec.minimum||number>spec.maximum){
                    reason="Project input Arp Delay parameter outside range";return false;
                }
                nextFx.arp.values[n]=number;
            }
            if(!aion::validArpSettings(nextFx.arp)){reason="Project input Arp Delay preset is inconsistent";return false;}
        }else if(backend=="native:overdrive"){
            const auto controls=aion::driveControls(aion::inputOverdriveKind);
            const auto presets=aion::drivePresets(aion::inputOverdriveKind);
            std::uint64_t preset=0;
            if(fx.getNumProperties()!=4||!fx.hasProperty("preset")
                ||!mixerUnsigned(fx.getProperty("preset"),presets.size(),preset)
                ||!values.hasType("Parameters")||values.getNumChildren()!=0){
                reason="Project input Overdrive parameters are invalid";return false;
            }
            int namedControls=0;
            for(const auto& spec:controls)if(!spec.name.empty())++namedControls;
            if(values.getNumProperties()!=namedControls){
                reason="Project input Overdrive parameters are invalid";return false;
            }
            nextFx.backend=aion::InputFxBackend::overdrive;
            nextFx.overdrivePreset=static_cast<std::uint8_t>(preset);
            for(std::size_t n=0;n<controls.size();++n){
                const auto& spec=controls[n];double number=0;
                if(spec.name.empty())continue;
                const juce::Identifier name(juce::String(spec.name.data(),spec.name.size()));
                if(!values.hasProperty(name)||!mixerNumber(values.getProperty(name),number)
                    ||number<spec.minimum||number>spec.maximum){
                    reason="Project input Overdrive parameter outside range";return false;
                }
                nextFx.overdrive[n]=number;
            }
        }else{
            reason="Project input FX slot is invalid or unsupported";return false;
        }
        aion::normalizeInputFxEnabled(nextFx);
    }
    if(!aion::validInputFxChain(chain)){reason="Project mixer FX slot container is invalid";return false;}
    return true;
}
juce::ValueTree makeInputFxLibraryTree(const aion::InputFxLibrary& library){
    juce::ValueTree tree("InputFxLibrary");
    // Version 2 adds shared order-only chain preset slots; version 3 adds hosted
    // chain state on full presets and placement bindings on chain presets. Older
    // versions remain readable with those additions empty.
    tree.setProperty("version","3",nullptr);
    tree.setProperty("nextPresetId",juce::String(static_cast<juce::int64>(library.nextPresetId)),nullptr);
    tree.setProperty("nextChainPresetId",juce::String(static_cast<juce::int64>(library.nextChainPresetId)),nullptr);
    for(std::size_t i=0;i<library.count;++i){
        const auto& preset=library.presets[i];
        juce::ValueTree node("Preset");
        node.setProperty("id",juce::String(static_cast<juce::int64>(preset.id)),nullptr);
        node.setProperty("name",juce::String::fromUTF8(preset.name.data(),static_cast<int>(preset.name.size())),nullptr);
        node.appendChild(makeInputFxSlotsTree(preset.chain),nullptr);
        if(!preset.hosted.placements.empty())
            node.appendChild(makeHostedEffectChainTree("HostedEffectChain",preset.hosted),nullptr);
        tree.appendChild(node,nullptr);
    }
    for(std::size_t i=0;i<library.chainPresetCount;++i){
        const auto& preset=library.chainPresets[i];
        juce::ValueTree node("ChainPreset");
        node.setProperty("id",juce::String(static_cast<juce::int64>(preset.id)),nullptr);
        node.setProperty("name",juce::String::fromUTF8(preset.name.data(),static_cast<int>(preset.name.size())),nullptr);
        node.setProperty("order",juce::String::fromUTF8(preset.order.data(),static_cast<int>(preset.order.size())),nullptr);
        if(!preset.bindings.empty())
            node.appendChild(makeInputChainBindingsTree(preset.bindings),nullptr);
        tree.appendChild(node,nullptr);
    }
    return tree;
}
bool parseInputFxLibraryTree(const juce::ValueTree& stored,aion::InputFxLibrary& library,juce::String& reason){
    library={};
    if(!stored.hasType("InputFxLibrary")||!stored.hasProperty("version")||!stored.hasProperty("nextPresetId")){
        reason="Project input FX preset library is invalid";return false;
    }
    const auto version=stored.getProperty("version").toString();
    if(version!="1"&&version!="2"&&version!="3"){
        reason="Project input FX preset library uses an unsupported version";return false;
    }
    const bool current=version=="2"||version=="3";
    const bool hostedVersion=version=="3";
    if(stored.getNumProperties()!=(current?3:2)||(current&&!stored.hasProperty("nextChainPresetId"))){
        reason="Project input FX preset library has unsupported properties";return false;
    }
    std::uint64_t nextPresetId=0;
    if(!mixerUnsigned(stored.getProperty("nextPresetId"),0xffffffffull,nextPresetId)||nextPresetId<1){
        reason="Project input FX preset library has an invalid ID anchor";return false;
    }
    std::uint64_t nextChainPresetId=1;
    if(current&&(!mixerUnsigned(stored.getProperty("nextChainPresetId"),0xffffffffull,nextChainPresetId)||nextChainPresetId<1)){
        reason="Project input FX preset library has an invalid chain ID anchor";return false;
    }
    // Canonical order: complete FX presets first, then order-only chain presets.
    int fullCount=0,chainCount=0;
    for(int child=0;child<stored.getNumChildren();++child){
        const auto node=stored.getChild(child);
        if(node.hasType("Preset")&&chainCount==0)++fullCount;
        else if(node.hasType("ChainPreset")&&current)++chainCount;
        else {reason="Project input FX preset library contains an unknown entry";return false;}
    }
    if(fullCount>static_cast<int>(aion::inputFxPresetCapacity)
        ||chainCount>static_cast<int>(aion::userChainPresetCapacity)){
        reason="Project input FX preset library exceeds its capacity";return false;
    }
    library.nextPresetId=static_cast<std::uint32_t>(nextPresetId);
    library.nextChainPresetId=static_cast<std::uint32_t>(nextChainPresetId);
    for(int child=0;child<fullCount;++child){
        const auto node=stored.getChild(child);
        const bool withHosted=hostedVersion&&node.getNumChildren()==2
            &&node.getChild(1).hasType("HostedEffectChain");
        if(node.getNumProperties()!=2||!node.hasProperty("id")
            ||!node.hasProperty("name")
            ||(node.getNumChildren()!=1&&!withHosted)
            ||!node.getChild(0).hasType("FxSlots")){
            reason="Project input FX preset entry is invalid";return false;
        }
        std::uint64_t id=0;
        if(!mixerUnsigned(node.getProperty("id"),0xfffffffeull,id)||id<1||id>=nextPresetId){
            reason="Project input FX preset ID is invalid";return false;
        }
        const auto nameValue=node.getProperty("name");
        if(!nameValue.isString()){
            reason="Project input FX preset name is invalid";return false;
        }
        const auto utf8=nameValue.toString().toStdString();
        if(!aion::validInputFxPresetName(utf8)){
            reason="Project input FX preset name is invalid";return false;
        }
        auto& preset=library.presets[library.count];
        preset.id=static_cast<std::uint32_t>(id);
        preset.name=utf8;
        if(!parseInputFxSlotsTree(node.getChild(0),preset.chain,reason))return false;
        if(withHosted&&!parseHostedEffectChainNode(node.getChild(1),preset.hosted,reason))return false;
        ++library.count;
    }
    for(int child=fullCount;child<fullCount+chainCount;++child){
        const auto node=stored.getChild(child);
        const bool withBindings=hostedVersion&&node.getNumChildren()==1
            &&node.getChild(0).hasType("HostedBindings");
        if(node.getNumProperties()!=3||!node.hasProperty("id")
            ||!node.hasProperty("name")||!node.hasProperty("order")
            ||(node.getNumChildren()!=0&&!withBindings)){
            reason="Project chain preset entry is invalid";return false;
        }
        std::uint64_t id=0;
        if(!mixerUnsigned(node.getProperty("id"),0xfffffffeull,id)||id<1||id>=nextChainPresetId){
            reason="Project chain preset ID is invalid";return false;
        }
        const auto nameValue=node.getProperty("name");
        const auto orderValue=node.getProperty("order");
        if(!nameValue.isString()||!orderValue.isString()){
            reason="Project chain preset text is invalid";return false;
        }
        const auto name=nameValue.toString().toStdString();
        const auto order=orderValue.toString().toStdString();
        if(!aion::validInputFxPresetName(name)||!aion::validUserChainOrder(order)){
            reason="Project chain preset name or order is invalid";return false;
        }
        auto& preset=library.chainPresets[library.chainPresetCount];
        preset.id=static_cast<std::uint32_t>(id);
        preset.name=name;
        preset.order=order;
        if(withBindings){
            if(!parseInputChainBindingsTree(node.getChild(0),preset.bindings,reason))return false;
        }
        ++library.chainPresetCount;
    }
    if(!aion::validInputFxLibrary(library)){
        reason="Project input FX preset library contains duplicate or invalid entries";return false;
    }
    return true;
}
juce::Array<juce::var> inputFxSlotsValue(const aion::InputFxChain& chain){
    juce::Array<juce::var> effects;
    for(std::size_t slot=0;slot<aion::inputFxCapacity;++slot){
        const auto& effect=chain[slot];if(effect.backend==aion::InputFxBackend::empty)continue;
        auto* fx=new juce::DynamicObject();auto* values=new juce::DynamicObject();
        fx->setProperty("slot",static_cast<int>(slot));
        fx->setProperty("backend",inputFxBackendName(effect.backend));
        fx->setProperty("enabled",effect.enabled);
        if(effect.backend==aion::InputFxBackend::compressor){
            fx->setProperty("preset",inputFxPresetName(effect.backend,effect.compressorPreset));
            for(std::size_t n=0;n<aion::compressorParameters.size();++n){
                const auto& spec=aion::compressorParameters[n];
                values->setProperty(juce::Identifier(juce::String(spec.name.data(),spec.name.size())),
                    static_cast<double>(effect.compressor[n]));
            }
        }else if(effect.backend==aion::InputFxBackend::delay){
            fx->setProperty("preset",inputFxPresetName(effect.backend,effect.delayPreset));
            for(std::size_t n=0;n<aion::delayControls.size();++n){
                const auto& spec=aion::delayControls[n];
                values->setProperty(juce::Identifier(juce::String(spec.name.data(),spec.name.size())),
                    effect.delay[n]);
            }
        }else if(effect.backend==aion::InputFxBackend::drive){
            fx->setProperty("preset",inputFxPresetName(effect.backend,effect.drivePreset));
            const auto controls=aion::driveControls(aion::inputDriveKind);
            for(std::size_t n=0;n<controls.size();++n){
                const auto& spec=controls[n];
                values->setProperty(juce::Identifier(juce::String(spec.name.data(),spec.name.size())),
                    effect.drive[n]);
            }
        }else if(effect.backend==aion::InputFxBackend::fuzz){
            fx->setProperty("preset",inputFxPresetName(effect.backend,effect.fuzzPreset));
            const auto controls=aion::driveControls(aion::inputFuzzKind);
            for(std::size_t n=0;n<controls.size();++n){
                const auto& spec=controls[n];
                values->setProperty(juce::Identifier(juce::String(spec.name.data(),spec.name.size())),
                    effect.fuzz[n]);
            }
        }else if(effect.backend==aion::InputFxBackend::reverb){
            fx->setProperty("preset",inputFxPresetName(effect.backend,effect.reverbPreset));
            for(std::size_t n=0;n<aion::reverbControls.size();++n){
                const auto& spec=aion::reverbControls[n];
                values->setProperty(juce::Identifier(juce::String(spec.name.data(),spec.name.size())),
                    effect.reverb[n]);
            }
        }else if(effect.backend==aion::InputFxBackend::dusk){
            fx->setProperty("preset",inputFxPresetName(effect.backend,effect.duskPreset));
            for(std::size_t n=0;n<aion::duskControls.size();++n){
                const auto& spec=aion::duskControls[n];
                values->setProperty(juce::Identifier(juce::String(spec.name.data(),spec.name.size())),
                    effect.dusk[n]);
            }
        }else if(effect.backend==aion::InputFxBackend::zigZ){
            fx->setProperty("preset",inputFxPresetName(effect.backend,effect.zigZPreset));
            for(std::size_t n=0;n<aion::zigZControls.size();++n){
                const auto& spec=aion::zigZControls[n];
                values->setProperty(juce::Identifier(juce::String(spec.name.data(),spec.name.size())),
                    effect.zigZ[n]);
            }
        }else if(effect.backend==aion::InputFxBackend::griz){
            fx->setProperty("preset",inputFxPresetName(effect.backend,effect.grizPreset));
            for(std::size_t n=0;n<aion::grizControls.size();++n){
                const auto& spec=aion::grizControls[n];
                values->setProperty(juce::Identifier(juce::String(spec.name.data(),spec.name.size())),
                    effect.griz[n]);
            }
        }else if(effect.backend==aion::InputFxBackend::arpDelay){
            fx->setProperty("preset",inputFxPresetName(effect.backend,effect.arp.preset));
            fx->setProperty("voicing",effect.arp.voicing==aion::ArpVoicing::loose?"loose":"original");
            for(std::size_t n=0;n<aion::arpControls.size();++n){
                const auto& spec=aion::arpControls[n];
                values->setProperty(juce::Identifier(juce::String(spec.name.data(),spec.name.size())),
                    effect.arp.values[n]);
            }
        }else if(effect.backend==aion::InputFxBackend::overdrive){
            fx->setProperty("preset",inputFxPresetName(effect.backend,effect.overdrivePreset));
            const auto controls=aion::driveControls(aion::inputOverdriveKind);
            for(std::size_t n=0;n<controls.size();++n){
                const auto& spec=controls[n];
                if(spec.name.empty())continue;
                values->setProperty(juce::Identifier(juce::String(spec.name.data(),spec.name.size())),
                    effect.overdrive[n]);
            }
        }else{
            fx->setProperty("preset",inputFxPresetName(effect.backend,effect.equalizerPreset));
            for(std::size_t n=0;n<aion::eqParameters.size();++n)
                values->setProperty(juce::Identifier(juce::String(aion::eqParameters[n].name.data(),aion::eqParameters[n].name.size())),static_cast<double>(effect.parameters[n]));
        }
        fx->setProperty("parameters",juce::var(values));effects.add(juce::var(fx));
    }
    return effects;
}
juce::var inputFxPresetValue(const aion::InputFxPreset& preset){
    auto* object=new juce::DynamicObject();
    object->setProperty("id",static_cast<juce::int64>(preset.id));
    object->setProperty("name",juce::String::fromUTF8(preset.name.data(),static_cast<int>(preset.name.size())));
    object->setProperty("fxSlots",inputFxSlotsValue(preset.chain));
    object->setProperty("hosted",!preset.hosted.placements.empty());
    object->setProperty("hostedCount",static_cast<int>(preset.hosted.placements.size()));
    return juce::var(object);
}
juce::var userChainPresetValue(const aion::UserChainPreset& preset){
    auto* object=new juce::DynamicObject();
    object->setProperty("id",static_cast<juce::int64>(preset.id));
    object->setProperty("name",juce::String::fromUTF8(preset.name.data(),static_cast<int>(preset.name.size())));
    object->setProperty("order",juce::String::fromUTF8(preset.order.data(),static_cast<int>(preset.order.size())));
    object->setProperty("hosted",!preset.bindings.empty());
    juce::Array<juce::var> bindings;
    for(const auto& binding:preset.bindings){
        auto* item=new juce::DynamicObject();
        item->setProperty("libraryKey",juce::String(std::to_string(binding.libraryKey)));
        item->setProperty("reference",juce::String(binding.reference.text().data(),
            static_cast<int>(binding.reference.text().size())));
        bindings.add(juce::var(item));
    }
    object->setProperty("bindings",bindings);
    return juce::var(object);
}
const char* mixerSourceModeName(aion::InputSourceMode mode) noexcept {
    switch(mode){
    case aion::InputSourceMode::monoLeft:return "mono-left";
    case aion::InputSourceMode::monoRight:return "mono-right";
    case aion::InputSourceMode::hostedInstrument:return "hosted-instrument";
    case aion::InputSourceMode::stereo:break;
    }
    return "stereo";
}
const char* mixerLoopCaptureTapName(aion::LoopCaptureTap tap) noexcept {
    return tap==aion::LoopCaptureTap::dry?"dry":"wet";
}
// Versioned MixerState: v1 (empty FX container), v2 (native:eq FX chain) and v3
// (adds the FX-only preset library). Legacy host/project states without this
// section load the exact existing single-input defaults. Validation stages
// everything before any live parameter/MIDI/mixer mutation.
bool parseMixerSettingsState(const juce::ValueTree& state,aion::MixerSettings& next,
                             aion::InputFxLibrary& library,juce::String& reason){
    next={};library={};
    next.input.fx=aion::defaultInputFxChain();
    unsigned count=0;
    for(const auto& child:state)if(child.hasType("MixerState"))++count;
    if(count==0)return true;
    if(count>1){reason="Project mixer state appears more than once";return false;}
    const auto stored=state.getChildWithName("MixerState");
    const auto mixerVersion=stored.getProperty("version").toString();
    if(mixerVersion!="1"&&mixerVersion!="2"&&mixerVersion!="3"){
        reason="Project mixer state uses an unsupported version";return false;
    }
    if(stored.getNumProperties()!=3||!stored.hasProperty("version")
        ||!stored.hasProperty("nextInputId")||!stored.hasProperty("monitorLevel")){
        reason="Project mixer state has unsupported properties";return false;
    }
    std::uint64_t nextInputId=0;
    double monitorLevel=0;
    if(!mixerUnsigned(stored.getProperty("nextInputId"),0xffffffffull,nextInputId)||nextInputId<1){
        reason="Project mixer state has an invalid next input ID";return false;
    }
    if(!mixerNumber(stored.getProperty("monitorLevel"),monitorLevel)){
        reason="Project mixer state has an invalid monitor level";return false;
    }
    const int expectedChildren=mixerVersion=="3"?2:1;
    if(stored.getNumChildren()!=expectedChildren
        ||(mixerVersion=="3"&&!stored.getChild(1).hasType("InputFxLibrary"))){
        reason=mixerVersion=="3"?"Project mixer state requires one input strip and one FX preset library"
            :"Project mixer state requires one input strip";return false;
    }
    const auto strip=stored.getChild(0);
    if(!strip.hasType("InputStrip")||strip.getNumProperties()!=8
        ||!strip.hasProperty("inputId")||!strip.hasProperty("sourceMode")
        ||!strip.hasProperty("trim")||!strip.hasProperty("fader")
        ||!strip.hasProperty("pan")||!strip.hasProperty("mute")
        ||!strip.hasProperty("solo")||!strip.hasProperty("loopCaptureTap")){
        reason="Project mixer input strip has unsupported properties";return false;
    }
    if(strip.getNumChildren()!=1){
        reason="Project mixer input strip requires one FX slot container";return false;
    }
    aion::InputFxChain restoredFx{};
    if(!parseInputFxSlotsTree(strip.getChild(0),restoredFx,reason))return false;
    if(mixerVersion=="1"&&strip.getChild(0).getNumChildren()!=0){
        reason="Project mixer FX slot container is invalid";return false;
    }
    if(mixerVersion=="3"&&!parseInputFxLibraryTree(stored.getChild(1),library,reason))return false;
    std::uint64_t inputId=0;
    if(!mixerUnsigned(strip.getProperty("inputId"),0xffffffffull,inputId)||inputId!=0){
        reason="Project mixer input ID is unsupported";return false;
    }
    aion::InputStripSettings input{};
    input.inputId=0;
    const auto sourceMode=strip.getProperty("sourceMode").toString();
    if(sourceMode=="stereo")input.sourceMode=aion::InputSourceMode::stereo;
    else if(sourceMode=="mono-left")input.sourceMode=aion::InputSourceMode::monoLeft;
    else if(sourceMode=="mono-right")input.sourceMode=aion::InputSourceMode::monoRight;
    else if(sourceMode=="hosted-instrument")input.sourceMode=aion::InputSourceMode::hostedInstrument;
    else {reason="Project mixer source mode is invalid";return false;}
    double trim=0,fader=0,pan=0;
    if(!mixerNumber(strip.getProperty("trim"),trim)
        ||!mixerNumber(strip.getProperty("fader"),fader)
        ||!mixerNumber(strip.getProperty("pan"),pan)){
        reason="Project mixer input gain is invalid";return false;
    }
    bool mute=false,solo=false;
    if(!mixerBoolean(strip.getProperty("mute"),mute)
        ||!mixerBoolean(strip.getProperty("solo"),solo)){
        reason="Project mixer mute/solo flag is invalid";return false;
    }
    const auto tap=strip.getProperty("loopCaptureTap").toString();
    if(tap=="dry")input.loopCaptureTap=aion::LoopCaptureTap::dry;
    else if(tap=="wet")input.loopCaptureTap=aion::LoopCaptureTap::wet;
    else {reason="Project mixer loop capture tap is invalid";return false;}
    input.trim=static_cast<float>(trim);
    input.fader=static_cast<float>(fader);
    input.pan=static_cast<float>(pan);
    input.mute=mute;
    input.solo=solo;
    input.fx=restoredFx;
    next.nextInputId=static_cast<std::uint32_t>(nextInputId);
    next.monitorLevel=static_cast<float>(monitorLevel);
    next.input=input;
    if(!aion::validMixerSettings(next)){
        reason="Project mixer state has out-of-range values";return false;
    }
    return true;
}
juce::ValueTree makeMixerStateTree(const aion::MixerSettings& settings,const aion::InputFxLibrary& library){
    juce::ValueTree mixer("MixerState");
    mixer.setProperty("version",juce::String(aion::MixerSettings::version),nullptr);
    mixer.setProperty("nextInputId",juce::String(static_cast<juce::int64>(settings.nextInputId)),nullptr);
    mixer.setProperty("monitorLevel",mixerExact(settings.monitorLevel),nullptr);
    juce::ValueTree strip("InputStrip");
    const auto& s=settings.input;
    strip.setProperty("inputId",juce::String(static_cast<juce::int64>(s.inputId)),nullptr);
    strip.setProperty("sourceMode",mixerSourceModeName(s.sourceMode),nullptr);
    strip.setProperty("trim",mixerExact(s.trim),nullptr);
    strip.setProperty("fader",mixerExact(s.fader),nullptr);
    strip.setProperty("pan",mixerExact(s.pan),nullptr);
    strip.setProperty("mute",s.mute?"1":"0",nullptr);
    strip.setProperty("solo",s.solo?"1":"0",nullptr);
    strip.setProperty("loopCaptureTap",mixerLoopCaptureTapName(s.loopCaptureTap),nullptr);
    strip.appendChild(makeInputFxSlotsTree(s.fx),nullptr);
    mixer.appendChild(strip,nullptr);
    mixer.appendChild(makeInputFxLibraryTree(library),nullptr);
    return mixer;
}
juce::var mixerStateValue(const aion::MixerSettings& settings,const aion::InputFxLibrary& library,bool available,
                          const juce::String& chainOrder={},const juce::Array<juce::var>& hostedEffects={}){
    auto* root=new juce::DynamicObject();
    juce::var value(root);
    root->setProperty("version",static_cast<int>(aion::MixerSettings::version));
    root->setProperty("nextInputId",static_cast<int>(settings.nextInputId));
    root->setProperty("monitorLevel",static_cast<double>(settings.monitorLevel));
    juce::Array<juce::var> presets;
    for(std::size_t i=0;i<library.count;++i){
        const auto& preset=library.presets[i];
        auto* entry=new juce::DynamicObject();
        entry->setProperty("id",static_cast<juce::int64>(preset.id));
        entry->setProperty("name",juce::String::fromUTF8(preset.name.data(),static_cast<int>(preset.name.size())));
        entry->setProperty("hosted",!preset.hosted.placements.empty());
        presets.add(juce::var(entry));
    }
    root->setProperty("presets",presets);
    juce::Array<juce::var> chainPresets;
    for(std::size_t i=0;i<library.chainPresetCount;++i){
        auto item=userChainPresetValue(library.chainPresets[i]);
        if(auto* object=item.getDynamicObject())
            object->setProperty("hosted",!library.chainPresets[i].bindings.empty());
        chainPresets.add(item);
    }
    root->setProperty("chainPresets",chainPresets);
    juce::Array<juce::var> inputs;
    auto* strip=new juce::DynamicObject();
    const auto& s=settings.input;
    strip->setProperty("inputId",static_cast<int>(s.inputId));
    strip->setProperty("sourceMode",mixerSourceModeName(s.sourceMode));
    strip->setProperty("trim",static_cast<double>(s.trim));
    strip->setProperty("fader",static_cast<double>(s.fader));
    strip->setProperty("pan",static_cast<double>(s.pan));
    strip->setProperty("mute",s.mute);
    strip->setProperty("solo",s.solo);
    strip->setProperty("loopCaptureTap",mixerLoopCaptureTapName(s.loopCaptureTap));
    strip->setProperty("fxSlot",inputFxBackendName(s.fx[0].backend));
    strip->setProperty("fxSlots",inputFxSlotsValue(s.fx));
    strip->setProperty("chainOrder",chainOrder);
    strip->setProperty("hostedEffects",hostedEffects);
    strip->setProperty("available",available);
    inputs.add(juce::var(strip));
    root->setProperty("inputs",inputs);
    return value;
}
static bool buildInputFxFromFactoryFullPreset(std::string_view name,double bpm,aion::InputFxChain& out,juce::String& error){
    using namespace aion;
    error={};
    out=InputFxChain{};
    if(isMusicalPreset(name)){
        out=musicalPresetInputChain(name);
        if(!validInputFxChain(out)){error="Curated input preset is invalid";return false;}
        return true;
    }
    const FullPresetCompileInput input{std::isfinite(bpm)&&bpm>=30.0&&bpm<=300.0?bpm:120.0,1u,ArpVoicing::original};
    const auto compiled=compileFullPreset(name,input);
    if(compiled.status!=FullPresetStatus::ready){
        error=juce::String::fromUTF8(compiled.reason.data(),static_cast<int>(compiled.reason.size()));
        return false;
    }
    if(compiled.settings.reverb.enabled&&compiled.settings.reverb.engine!=ReverbEngine::convolution){
        error="Machine Reverb is not supported on inputs";return false;
    }
    std::string order;
    for(const char letter:compiled.settings.chain.text())
        if(std::string_view("QCATFODBKZG").find(letter)!=std::string_view::npos)order+=letter;
    std::size_t slot=0;
    for(const char letter:order){
        if(slot>=inputFxCapacity){error="Input preset chain exceeds capacity";return false;}
        auto& fx=out[slot++];
        switch(letter){
            case 'Q':fx.backend=InputFxBackend::equalizer;fx.enabled=compiled.settings.eq.enabled;
                fx.parameters=compiled.settings.eq.values;fx.equalizerPreset=compiled.settings.eq.preset;break;
            case 'C':fx.backend=InputFxBackend::compressor;fx.enabled=compiled.settings.compressor.enabled;
                fx.compressor=compiled.settings.compressor.values;fx.compressorPreset=compiled.settings.compressor.preset;break;
            case 'A':fx.backend=InputFxBackend::arpDelay;fx.arp=compiled.arp;fx.enabled=compiled.arp.enabled;break;
            case 'T':fx.backend=InputFxBackend::drive;fx.enabled=compiled.settings.drives[0].enabled;
                fx.drive=compiled.settings.drives[0].values;fx.drivePreset=compiled.settings.drives[0].preset;break;
            case 'F':fx.backend=InputFxBackend::fuzz;fx.enabled=compiled.settings.drives[2].enabled;
                fx.fuzz=compiled.settings.drives[2].values;fx.fuzzPreset=compiled.settings.drives[2].preset;break;
            case 'O':fx.backend=InputFxBackend::overdrive;fx.enabled=compiled.settings.drives[1].enabled;
                fx.overdrive=compiled.settings.drives[1].values;fx.overdrivePreset=compiled.settings.drives[1].preset;break;
            case 'D':fx.backend=InputFxBackend::delay;fx.enabled=compiled.settings.delay.enabled;
                fx.delay=compiled.settings.delay.values;fx.delayPreset=compiled.settings.delay.preset;break;
            case 'B':fx.backend=InputFxBackend::reverb;fx.enabled=compiled.settings.reverb.enabled;
                fx.reverb=compiled.settings.reverb.values;fx.reverbPreset=compiled.settings.reverb.convolutionPreset;break;
            case 'K':fx.backend=InputFxBackend::dusk;fx.enabled=compiled.settings.dusk.enabled;
                fx.dusk=compiled.settings.dusk.values;fx.duskPreset=compiled.settings.dusk.preset;break;
            case 'Z':fx.backend=InputFxBackend::zigZ;fx.enabled=compiled.settings.zigZ.enabled;
                fx.zigZ=compiled.settings.zigZ.values;fx.zigZPreset=compiled.settings.zigZ.preset;break;
            case 'G':fx.backend=InputFxBackend::griz;fx.enabled=compiled.settings.griz.enabled;
                fx.griz=compiled.settings.griz.values;fx.grizPreset=compiled.settings.griz.preset;break;
            default:break;
        }
        normalizeInputFxEnabled(fx);
    }
    if(!validInputFxChain(out)){
        error="Factory full preset cannot be represented on Input 0";return false;
    }
    return true;
}
static juce::String inputFxChainOrderText(const aion::InputFxChain& chain){
    std::string order;
    for(const auto& fx:chain)if(const char letter=aion::inputFxLetter(fx.backend))order+=letter;
    return juce::String::fromUTF8(order.data(),static_cast<int>(order.size()));
}
juce::var meterReadingValue(const aion::LoopMeter::Reading& reading){
    auto* object=new juce::DynamicObject();
    juce::var value(object);
    object->setProperty("rmsLeft",static_cast<double>(reading.rmsLeft));
    object->setProperty("rmsRight",static_cast<double>(reading.rmsRight));
    object->setProperty("peakLeft",static_cast<double>(reading.peakLeft));
    object->setProperty("peakRight",static_cast<double>(reading.peakRight));
    object->setProperty("peak",static_cast<double>(std::max(reading.peakLeft,reading.peakRight)));
    object->setProperty("clipped",reading.clipped);
    return value;
}
juce::File masterRecordStemTarget(const juce::File& master,const char* tap){
    return master.getParentDirectory().getChildFile(master.getFileNameWithoutExtension()
        +".input"+juce::String(static_cast<int>(aion::primaryInputId))+"-"+tap+".wav");
}
juce::File masterRecordLoopStemTarget(const juce::File& master,unsigned trackId,const char* tap){
    return master.getParentDirectory().getChildFile(master.getFileNameWithoutExtension()
        +".loop"+juce::String(static_cast<int>(trackId))+"-"+tap+".wav");
}
juce::File masterRecordDroneStemTarget(const juce::File& master,unsigned droneId,const char* tap){
    return master.getParentDirectory().getChildFile(master.getFileNameWithoutExtension()
        +".drone"+juce::String(static_cast<int>(droneId))+"-"+tap+".wav");
}
juce::File masterRecordSamplerStemTarget(const juce::File& master,unsigned samplerId,const char* tap){
    return master.getParentDirectory().getChildFile(master.getFileNameWithoutExtension()
        +".sampler"+juce::String(static_cast<int>(samplerId))+"-"+tap+".wav");
}
bool audibleCommittedLoopForMasterStem(const aion::LoopView& loop){
    if(!loop.length||!loop.waveformId)return false;
    switch(loop.state){
        case aion::LoopState::playing:
        case aion::LoopState::stopping:
        case aion::LoopState::overdubbing:
        case aion::LoopState::substituting:
        case aion::LoopState::multiplying:
            return true;
        default:
            return false;
    }
}
bool activeDroneForMasterStem(const aion::DroneRenderSettings& drone){
    // Native drone tracks have no committed-clip state: active transport
    // intent (`playing`) is the admission identity. Armed starts retain that
    // intent until their grid boundary; a stop request clears it immediately,
    // so stopping/stopped drones are excluded like stopped loops.
    return drone.playing;
}
bool activeSamplerForMasterStem(bool playing,bool hasCommittedClip){
    // The message-owned sampler model publishes the latest transport intent and
    // the immutable committed clip identity. A stopped/empty Sampler is
    // excluded; an armed start is the native sampler's immediate play intent.
    return playing&&hasCommittedClip;
}
std::uint32_t reaperReadLe32(const std::uint8_t* bytes){
    return static_cast<std::uint32_t>(bytes[0])
        |(static_cast<std::uint32_t>(bytes[1])<<8)
        |(static_cast<std::uint32_t>(bytes[2])<<16)
        |(static_cast<std::uint32_t>(bytes[3])<<24);
}
bool reaperTagEquals(const std::uint8_t* bytes,const char* tag){
    return bytes[0]==static_cast<std::uint8_t>(tag[0])
        &&bytes[1]==static_cast<std::uint8_t>(tag[1])
        &&bytes[2]==static_cast<std::uint8_t>(tag[2])
        &&bytes[3]==static_cast<std::uint8_t>(tag[3]);
}
// Validate the canonical format-3 stereo float32 WAV emitted by the master
// recorder before it is reused as a REAPER media file. This reads the fixed
// header only; the bounded worker copies the saved PCM unchanged afterwards.
bool validateReaperMasterSource(const juce::File& file,double expectedRate,
        std::uint64_t expectedFrames,juce::String& reason){
    if(file==juce::File{}||!file.existsAsFile()){reason="file is missing";return false;}
    if(!(expectedRate>0)||!std::isfinite(expectedRate)
        ||expectedRate>static_cast<double>(std::numeric_limits<std::uint32_t>::max())){
        reason="captured sample rate is invalid";return false;
    }
    const auto rate=static_cast<std::uint32_t>(expectedRate);
    if(static_cast<double>(rate)!=expectedRate){reason="captured sample rate is invalid";return false;}
    if(!expectedFrames||expectedFrames>aion::wavFloat32MaxFrames){
        reason="captured frame count is invalid";return false;
    }
    const auto dataBytes=expectedFrames*8u;
    if(dataBytes>std::numeric_limits<std::uint32_t>::max()
        ||static_cast<std::uint64_t>(rate)*8u>std::numeric_limits<std::uint32_t>::max()){
        reason="captured WAV header is unrepresentable";return false;
    }
    const std::uint64_t expectedSize=56u+dataBytes;
    const auto size=file.getSize();
    if(size<0||static_cast<std::uint64_t>(size)!=expectedSize){
        reason="file size does not match the saved frame count";return false;
    }
    std::uint8_t header[56]{};
    {
        juce::FileInputStream input(file);
        if(!input.openedOk()){reason="file cannot be opened";return false;}
        if(input.read(header,sizeof header)!=static_cast<int>(sizeof header)){
            reason="file header is truncated";return false;
        }
    }
    const auto riffSize=48u+static_cast<std::uint32_t>(dataBytes);
    if(!reaperTagEquals(header,"RIFF")||reaperReadLe32(header+4)!=riffSize
        ||!reaperTagEquals(header+8,"WAVE")
        ||!reaperTagEquals(header+12,"fmt ")||reaperReadLe32(header+16)!=16u
        ||header[20]!=3||header[21]!=0||header[22]!=2||header[23]!=0
        ||reaperReadLe32(header+24)!=rate||reaperReadLe32(header+28)!=rate*8u
        ||header[32]!=8||header[33]!=0||header[34]!=32||header[35]!=0
        ||!reaperTagEquals(header+36,"fact")||reaperReadLe32(header+40)!=4u
        ||reaperReadLe32(header+44)!=static_cast<std::uint32_t>(expectedFrames)
        ||!reaperTagEquals(header+48,"data")
        ||reaperReadLe32(header+52)!=static_cast<std::uint32_t>(dataBytes)){
        reason="file is not the expected canonical stereo float32 WAV";return false;
    }
    return true;
}
} // namespace
const char* AionProcessor::hostedInstrumentRecaptureStateName(HostedInstrumentRecaptureState state) noexcept {
    switch(state){
        case HostedInstrumentRecaptureState::none:return "none";
        case HostedInstrumentRecaptureState::idle:return "idle";
        case HostedInstrumentRecaptureState::captured:return "captured";
        case HostedInstrumentRecaptureState::failed:return "failed";
        case HostedInstrumentRecaptureState::timeout:return "timeout";
        case HostedInstrumentRecaptureState::busy:return "busy";
        case HostedInstrumentRecaptureState::stale:return "stale";
    }
    return "none";
}
void AionProcessor::setHostedInstrumentRecaptureState(HostedInstrumentRecaptureState state,
        const juce::String& error){
    hostedInstrumentRecaptureStatus=state;
    hostedInstrumentRecaptureErrorText[0]='\0';
    if(error.isNotEmpty()){
        error.copyToUTF8(hostedInstrumentRecaptureErrorText.data(),hostedInstrumentRecaptureErrorText.size());
        hostedInstrumentRecaptureErrorText.back()='\0';
    }
}
juce::var AionProcessor::hostedInstrumentSnapshot(bool includeState){
    std::lock_guard guard(midiSettingsMutex);
    auto* root=new juce::DynamicObject();
    juce::var value(root);
    const auto& state=hostedInstrumentState;
    const bool selected=!state.plugin.identifier.empty();
    const bool failed=selected&&hostedInstrument&&hostedInstrument->activeFailed();
    const bool runtime=selected&&hostedInstrument&&hostedInstrument->hasRuntime();
    root->setProperty("version",static_cast<int>(aion::hostedInstrumentStateVersion));
    root->setProperty("selected",selected);
    root->setProperty("format",hostedString(state.plugin.format));
    root->setProperty("identifier",hostedString(state.plugin.identifier));
    root->setProperty("name",hostedString(state.plugin.name));
    root->setProperty("manufacturer",hostedString(state.plugin.manufacturer));
    root->setProperty("pluginVersion",hostedString(state.plugin.pluginVersion));
    root->setProperty("uniqueId",static_cast<juce::int64>(state.plugin.uniqueId));
    root->setProperty("stateBytes",static_cast<int>(state.state.size()));
    root->setProperty("sourceMode",mixerSourceModeName(mixerSettings.input.sourceMode));
    root->setProperty("sourceActive",mixerSettings.input.sourceMode==aion::InputSourceMode::hostedInstrument);
    const bool available=selected&&runtime&&!failed;
    const int reportedLatency=available&&hostedInstrument
        ?std::max(0,hostedInstrument->reportedLatencySamples()):0;
    root->setProperty("available",available);
    root->setProperty("status",!selected?"empty":failed?"failed":available?"ready":"unavailable");
    root->setProperty("latencySamples",reportedLatency);
    root->setProperty("latencyCompensated",available
        &&mixerSettings.input.sourceMode==aion::InputSourceMode::hostedInstrument
        &&reportedLatency<=aion::hostedInputMaxLatencySamples);
    root->setProperty("error",hostedInstrumentError);
    root->setProperty("recaptureStatus",hostedInstrumentRecaptureStateName(hostedInstrumentRecaptureStatus));
    root->setProperty("recaptureError",juce::String(hostedInstrumentRecaptureErrorText.data()));
    if(includeState)root->setProperty("state",hostedString(aion::encodeHostedStateBase64(state.state)));
    return value;
}
void AionProcessor::setHostedInstrumentTestFactoryForTest(
        std::function<std::unique_ptr<juce::AudioPluginInstance>(const aion::HostedPluginIdentity&,juce::String&)> factory,
        std::vector<aion::HostedPluginIdentity> identities){
    if(hostedInstrument)hostedInstrument->setTestFactory(std::move(factory),std::move(identities));
}
bool AionProcessor::effectiveInputAvailable(){
    const bool hardware=inputAvailable(*this);
    std::lock_guard guard(midiSettingsMutex);
    if(mixerSettings.input.sourceMode!=aion::InputSourceMode::hostedInstrument)return hardware;
    return !hostedInstrumentState.plugin.identifier.empty()&&hostedInstrument
        &&hostedInstrument->hasRuntime()&&!hostedInstrument->activeFailed();
}
void AionProcessor::serviceHostedInstrument() noexcept {
    if(hostedInstrument){hostedInstrument->serviceStateCapture();hostedInstrument->servicePanicReset();hostedInstrument->drainRetired();}
    if(hostedEffect){hostedEffect->servicePanicReset();hostedEffect->drainRetired();}
}
bool AionProcessor::applyHostedInstrumentState(const aion::HostedInstrumentState& next,
        aion::MixerSettings nextMixer,bool updateMixer,std::unique_ptr<aion::HostedRuntime> runtime,
        juce::String& error){
    if(!aion::validHostedInstrumentState(next)){error="Hosted instrument state is invalid";return false;}
    if(!aion::validMixerSettings(nextMixer)){error="Invalid mixer settings";return false;}
    if(nextMixer.input.sourceMode==aion::InputSourceMode::hostedInstrument
        &&next.plugin.identifier.empty()){error="No hosted instrument loaded";return false;}
    if(!hostedInstrument){error="Hosted instrument owner is unavailable";return false;}
    if(runtime){
        const int latency=std::max(0,runtime->latencySamples.load(std::memory_order_relaxed));
        if(!hostedCombinedLatencyWithinBoundLocked(latency)){
            error=latency>aion::hostedInputMaxLatencySamples
                ?"Hosted instrument latency exceeds the supported bound"
                :"Combined hosted input latency exceeds the supported bound";
            return false;
        }
    }
    if(updateMixer&&!engine.configureMixer(nextMixer)){
        error="Mixer queue is full or audio is unavailable";return false;
    }
    if(updateMixer){mixerSettings=nextMixer;midiMixerRetry=false;}
    hostedInstrument->publish(std::move(runtime));
    hostedInstrumentState=next;
    hostedInstrumentError={};
    setHostedInstrumentRecaptureState(next.plugin.identifier.empty()
        ?HostedInstrumentRecaptureState::none:HostedInstrumentRecaptureState::idle,{});
    return true;
}
bool AionProcessor::readHostedInstrument(const juce::ValueTree& state,
        aion::HostedInstrumentState& next,juce::String& reason){
    return parseHostedInstrumentStateTree(state,next,reason);
}
void AionProcessor::saveHostedInstrument(juce::ValueTree& state){
    state.appendChild(makeHostedInstrumentStateTree(hostedInstrumentState),nullptr);
}
void AionProcessor::recaptureHostedInstrumentForSave(){
    std::lock_guard guard(midiSettingsMutex);
    if(!hostedInstrument||hostedInstrumentState.plugin.identifier.empty())return;
    const auto generation=engine.generation();
    auto result=hostedInstrument->recaptureState();
    auto fail=[&](HostedInstrumentRecaptureState status,const juce::String& message){
        const auto text=message.isNotEmpty()
            ?message:juce::String("Hosted instrument state recapture failed; previous saved state retained");
        setHostedInstrumentRecaptureState(status,text);
        hostedInstrumentError=text;
    };
    if(engine.generation()!=generation){
        fail(HostedInstrumentRecaptureState::stale,"Audio generation changed during hosted instrument state recapture; previous saved state retained");
        return;
    }
    if(result.stale){
        fail(HostedInstrumentRecaptureState::stale,result.error);
        return;
    }
    if(result.timedOut){
        fail(HostedInstrumentRecaptureState::timeout,result.error);
        return;
    }
    if(result.busy){
        fail(HostedInstrumentRecaptureState::busy,result.error);
        return;
    }
    if(!result.recaptured){
        fail(HostedInstrumentRecaptureState::failed,result.error);
        return;
    }
    if(result.state.empty()&&!hostedInstrumentState.state.empty()){
        fail(HostedInstrumentRecaptureState::failed,"Hosted instrument state capture returned an empty state; previous saved state retained");
        return;
    }
    if(result.state.size()>aion::hostedInstrumentStateMaxBytes){
        fail(HostedInstrumentRecaptureState::failed,"Hosted instrument state capture exceeds the supported bound; previous saved state retained");
        return;
    }
    hostedInstrumentState.state=std::move(result.state);
    setHostedInstrumentRecaptureState(HostedInstrumentRecaptureState::captured,{});
    hostedInstrumentError={};
}
bool AionProcessor::hostedInstrumentRequest(const juce::var& request,juce::DynamicObject& result){
    const auto fail=[&](const juce::String& message){result.setProperty("error",message);return false;};
    const auto action=request.getProperty("action",{}).toString();
    std::lock_guard guard(midiSettingsMutex);
    const auto envelope=[&]() -> bool {
        const auto expiration=request.getProperty("expiresAt",{});
        if(!(expiration.isInt()||expiration.isInt64()||expiration.isDouble()))
            return fail("Missing command expiration");
        const double expiresAt=static_cast<double>(expiration);
        const double now=static_cast<double>(juce::Time::currentTimeMillis());
        if(!std::isfinite(expiresAt)||expiresAt<now||expiresAt>now+5000.0)
            return fail("Command expired; refresh state before retrying");
        const auto generation=request.getProperty("generation",{});
        if(!generation.isInt()||static_cast<int>(generation)<=0
            ||static_cast<int>(generation)!=static_cast<int>(engine.generation()))
            return fail("Audio generation changed");
        return true;
    };
    if(action=="formats"){
        juce::Array<juce::var> formats;
        formats.add("VST3");formats.add("LV2");
        result.setProperty("formats",formats);
        result.setProperty("vst3",true);result.setProperty("lv2",true);
        return true;
    }
    if(!hostedInstrument)return fail("Hosted instrument owner is unavailable");
    if(action=="discover"){
        juce::StringArray paths;
        const auto value=request.getProperty("paths",{});
        if(!value.isVoid()){
            if(!value.isArray())return fail("Expected hosted discovery paths");
            const auto* array=value.getArray();
            if(!array||array->size()>8)return fail("Expected at most eight hosted discovery paths");
            for(const auto& item:*array){
                if(!item.isString()||item.toString().isEmpty()
                    ||item.toString().getNumBytesAsUTF8()>1024)
                    return fail("Invalid hosted discovery path");
                paths.add(item.toString());
            }
        }
        juce::Array<juce::var> plugins;
        bool truncated=false;
        juce::String error;
        if(!hostedInstrument->discover(paths,plugins,truncated,error))
            return fail(error.isNotEmpty()?error:"Hosted plugin discovery failed");
        result.setProperty("plugins",plugins);
        result.setProperty("truncated",truncated);
        return true;
    }
    if(action=="get"){
        result.setProperty("hostedInstrument",hostedInstrumentSnapshot(true));
        return true;
    }
    if(action=="load"){
        if(!envelope())return false;
        const auto formatValue=request.getProperty("format",{});
        if(!formatValue.isString())return fail("Expected hosted plugin format");
        const auto identifierValue=request.getProperty("identifier",{});
        if(!identifierValue.isString())return fail("Expected hosted plugin identifier");
        std::int32_t uniqueId=0;
        if(!parseHostedSignedId(request.getProperty("uniqueId",{}),uniqueId))
            return fail("Invalid hosted plugin ID");
        const auto format=formatValue.toString().toStdString();
        const auto identifier=identifierValue.toString().toStdString();
        if(!aion::validHostedPluginFormat(format)
            ||!aion::validHostedUtf8Text(identifier,1,aion::hostedIdentifierBytes))
            return fail("Invalid hosted plugin identity");
        aion::HostedPluginIdentity identity;
        juce::String reason;
        if(!hostedInstrument->describe(format,identifier,uniqueId,identity,reason))
            return fail(reason.isNotEmpty()?reason:"Hosted instrument unavailable");
        std::vector<std::uint8_t> stateBytes;
        bool applyState=false;
        if(const auto* fields=request.getDynamicObject()){
            if(fields->hasProperty("state")){
                const auto value=request.getProperty("state",{});
                if(!value.isString())return fail("Expected hosted plugin state");
                const auto encoded=value.toString().toStdString();
                if(!aion::decodeHostedStateBase64(encoded,stateBytes))
                    return fail("Hosted instrument state is invalid");
                applyState=!stateBytes.empty();
            }
        }
        std::vector<std::uint8_t> captured;
        auto runtime=hostedInstrument->createRuntime(identity,stateBytes,applyState,
            engine.sampleRate(),&captured,reason);
        if(!runtime)return fail(reason.isNotEmpty()?reason:"Hosted instrument unavailable");
        aion::HostedInstrumentState nextState;
        nextState.plugin=identity;
        nextState.state=std::move(captured);
        auto nextMixer=mixerSettings;
        nextMixer.input.sourceMode=aion::InputSourceMode::hostedInstrument;
        if(!applyHostedInstrumentState(nextState,nextMixer,true,std::move(runtime),reason))
            return fail(reason.isNotEmpty()?reason:"Hosted instrument commit failed");
        result.setProperty("hostedInstrument",hostedInstrumentSnapshot(false));
        return true;
    }
    if(action=="setState"){
        if(!envelope())return false;
        if(hostedInstrumentState.plugin.identifier.empty())
            return fail("No hosted instrument loaded");
        const auto value=request.getProperty("state",{});
        if(!value.isString())return fail("Expected hosted plugin state");
        std::vector<std::uint8_t> stateBytes;
        if(!aion::decodeHostedStateBase64(value.toString().toStdString(),stateBytes))
            return fail("Hosted instrument state is invalid");
        std::vector<std::uint8_t> captured;
        juce::String reason;
        auto runtime=hostedInstrument->createRuntime(hostedInstrumentState.plugin,stateBytes,
            !stateBytes.empty(),engine.sampleRate(),&captured,reason);
        if(!runtime)return fail(reason.isNotEmpty()?reason:"Hosted instrument state rejected");
        aion::HostedInstrumentState nextState;
        nextState.plugin=hostedInstrumentState.plugin;
        nextState.state=std::move(captured);
        if(!applyHostedInstrumentState(nextState,mixerSettings,false,std::move(runtime),reason))
            return fail(reason.isNotEmpty()?reason:"Hosted instrument commit failed");
        result.setProperty("hostedInstrument",hostedInstrumentSnapshot(false));
        return true;
    }
    if(action=="unload"){
        if(!envelope())return false;
        aion::HostedInstrumentState nextState;
        auto nextMixer=mixerSettings;
        bool updateMixer=false;
        if(nextMixer.input.sourceMode==aion::InputSourceMode::hostedInstrument){
            nextMixer.input.sourceMode=aion::InputSourceMode::stereo;
            updateMixer=true;
        }
        juce::String reason;
        if(!applyHostedInstrumentState(nextState,nextMixer,updateMixer,{},reason))
            return fail(reason.isNotEmpty()?reason:"Hosted instrument unload failed");
        result.setProperty("hostedInstrument",hostedInstrumentSnapshot(false));
        return true;
    }
    return fail("Unsupported hosted instrument action");
}
AionProcessor::HostedPlacementRecord* AionProcessor::findHostedPlacementLocked(std::uint64_t placementId) noexcept {
    for(auto& record:hostedPlacements)if(record.state.placementId==placementId)return &record;
    return nullptr;
}
const AionProcessor::HostedPlacementRecord* AionProcessor::findHostedPlacementLocked(std::uint64_t placementId) const noexcept {
    for(const auto& record:hostedPlacements)if(record.state.placementId==placementId)return &record;
    return nullptr;
}
AionProcessor::HostedPlacementRecord* AionProcessor::hostedLegacyPlacementLocked() noexcept {
    if(auto* exact=findHostedPlacementLocked(hostedLegacyViewId))return exact;
    if(hostedPlacements.size()==1)return &hostedPlacements[0];
    return nullptr;
}
std::uint64_t AionProcessor::nextHostedChainEpochLocked() noexcept {
    if(++hostedChainEpochCounter==0)++hostedChainEpochCounter;
    return hostedChainEpochCounter;
}
juce::String AionProcessor::inputChainOrderTextLocked() const {
    std::string out;
    const auto appendHosted=[&](const HostedPlacementRecord& record){
        auto reference=record.state.reference;
        if(const auto* entry=aion::findPluginLibraryEntry(pluginLibrary,record.state.libraryKey)){
            if(aion::validPluginLibraryReference(entry->reference))reference=entry->reference;
        }
        out+='[';
        if(reference.size)out.append(reference.text());
        else out+='?';
        out+=']';
    };
    if(mixerSettings.input.order.size>0){
        for(std::size_t i=0;i<mixerSettings.input.order.size;++i){
            const auto& step=mixerSettings.input.order.steps[i];
            if(step.hosted){
                for(const auto& record:hostedPlacements)
                    if(record.slot==static_cast<int>(step.hostSlot)){appendHosted(record);break;}
            }else if(step.nativeSlot<aion::inputFxCapacity){
                if(const char letter=aion::inputFxLetter(mixerSettings.input.fx[step.nativeSlot].backend))
                    out+=letter;
            }
        }
    }else{
        for(std::size_t i=0;i<aion::inputFxCapacity;++i)
            if(const char letter=aion::inputFxLetter(mixerSettings.input.fx[i].backend))out+=letter;
    }
    return juce::String::fromUTF8(out.data(),static_cast<int>(out.size()));
}
juce::Array<juce::var> AionProcessor::hostedEffectsArrayLocked(bool includeState){
    juce::Array<juce::var> result;
    const auto valueFor=[&](const HostedPlacementRecord& record){
        auto* item=new juce::DynamicObject();
        juce::var value(item);
        const bool runtime=hostedEffect&&record.slot>=0&&hostedEffect->slotHasRuntime(static_cast<std::size_t>(record.slot));
        const bool failed=hostedEffect&&record.slot>=0&&hostedEffect->slotActiveFailed(static_cast<std::size_t>(record.slot));
        const bool available=!record.missing&&runtime&&!failed;
        juce::String status;
        if(record.missing)status="missing";
        else if(failed)status="failed";
        else if(runtime)status="ready";
        else status="unavailable";
        item->setProperty("placementId",static_cast<juce::int64>(record.state.placementId));
        item->setProperty("libraryKey",static_cast<juce::int64>(record.state.libraryKey));
        item->setProperty("reference",juce::String(record.state.reference.text().data(),
            static_cast<int>(record.state.reference.text().size())));
        item->setProperty("format",hostedString(record.state.plugin.format));
        item->setProperty("identifier",hostedString(record.state.plugin.identifier));
        item->setProperty("name",hostedString(record.state.plugin.name));
        item->setProperty("manufacturer",hostedString(record.state.plugin.manufacturer));
        item->setProperty("pluginVersion",hostedString(record.state.plugin.pluginVersion));
        item->setProperty("uniqueId",static_cast<juce::int64>(record.state.plugin.uniqueId));
        item->setProperty("stateBytes",static_cast<int>(record.state.state.size()));
        item->setProperty("bypass",record.state.bypass);
        const int reportedLatency=runtime&&hostedEffect
            ?std::max(0,hostedEffect->slotReportedLatency(static_cast<std::size_t>(record.slot))):0;
        item->setProperty("latencySamples",reportedLatency);
        item->setProperty("latencyCompensated",available&&reportedLatency<=aion::hostedInputMaxLatencySamples);
        item->setProperty("available",available);
        item->setProperty("status",status);
        item->setProperty("error",record.error);
        if(includeState)item->setProperty("state",hostedString(aion::encodeHostedStateBase64(record.state.state)));
        return value;
    };
    std::vector<std::uint64_t> emitted;
    if(mixerSettings.input.order.size>0){
        for(std::size_t i=0;i<mixerSettings.input.order.size;++i){
            const auto& step=mixerSettings.input.order.steps[i];
            if(!step.hosted)continue;
            for(const auto& record:hostedPlacements)
                if(record.slot==static_cast<int>(step.hostSlot)
                    &&std::find(emitted.begin(),emitted.end(),record.state.placementId)==emitted.end()){
                    result.add(valueFor(record));
                    emitted.push_back(record.state.placementId);
                    break;
                }
        }
    }
    for(const auto& record:hostedPlacements)
        if(std::find(emitted.begin(),emitted.end(),record.state.placementId)==emitted.end())
            result.add(valueFor(record));
    return result;
}
juce::var AionProcessor::hostedEffectChainSnapshotLocked(bool includeState){
    auto* root=new juce::DynamicObject();
    juce::var value(root);
    root->setProperty("version",static_cast<int>(aion::hostedEffectChainStateVersion));
    root->setProperty("count",static_cast<int>(hostedPlacements.size()));
    root->setProperty("nextPlacementId",pluginLibraryKeyString(hostedNextPlacementId));
    root->setProperty("order",inputChainOrderTextLocked());
    const auto placementValues=hostedEffectsArrayLocked(includeState);
    root->setProperty("placements",placementValues);
    std::int64_t totalLatency=0;
    bool allCompensated=true;
    for(const auto& placement:placementValues){
        const bool compensated=static_cast<bool>(placement.getProperty("latencyCompensated",false));
        if(!compensated){allCompensated=false;continue;}
        totalLatency+=std::max(0,static_cast<int>(placement.getProperty("latencySamples",0)));
        if(totalLatency>aion::hostedInputMaxLatencySamples){
            totalLatency=aion::hostedInputMaxLatencySamples+1;
            allCompensated=false;
            break;
        }
    }
    root->setProperty("latencySamples",static_cast<int>(totalLatency));
    root->setProperty("latencyCompensated",allCompensated);
    return value;
}
juce::var AionProcessor::hostedEffectChainSnapshot(bool includeState){
    std::lock_guard guard(midiSettingsMutex);
    return hostedEffectChainSnapshotLocked(includeState);
}
juce::var AionProcessor::hostedEffectSnapshot(bool includeState){
    std::lock_guard guard(midiSettingsMutex);
    auto* root=new juce::DynamicObject();
    juce::var value(root);
    const HostedPlacementRecord* target=nullptr;
    if(auto* exact=findHostedPlacementLocked(hostedLegacyViewId))target=exact;
    else if(hostedPlacements.size()==1)target=&hostedPlacements[0];
    const aion::HostedEffectPlacementState* state=target?&target->state:nullptr;
    const bool selected=state!=nullptr;
    const bool runtime=selected&&hostedEffect&&target->slot>=0
        &&hostedEffect->slotHasRuntime(static_cast<std::size_t>(target->slot));
    const bool failed=selected&&hostedEffect&&target->slot>=0
        &&hostedEffect->slotActiveFailed(static_cast<std::size_t>(target->slot));
    const bool available=selected&&runtime&&!failed&&!target->missing;
    root->setProperty("version",static_cast<int>(aion::hostedEffectStateVersion));
    root->setProperty("selected",selected);
    root->setProperty("placementId",selected?static_cast<juce::int64>(state->placementId):0);
    root->setProperty("format",selected?hostedString(state->plugin.format):juce::String{});
    root->setProperty("identifier",selected?hostedString(state->plugin.identifier):juce::String{});
    root->setProperty("name",selected?hostedString(state->plugin.name):juce::String{});
    root->setProperty("manufacturer",selected?hostedString(state->plugin.manufacturer):juce::String{});
    root->setProperty("pluginVersion",selected?hostedString(state->plugin.pluginVersion):juce::String{});
    root->setProperty("uniqueId",selected?static_cast<juce::int64>(state->plugin.uniqueId):0);
    root->setProperty("stateBytes",selected?static_cast<int>(state->state.size()):0);
    root->setProperty("bypass",selected&&state->bypass);
    const int reportedLatency=selected&&runtime&&hostedEffect
        ?std::max(0,hostedEffect->slotReportedLatency(static_cast<std::size_t>(target->slot))):0;
    root->setProperty("latencySamples",reportedLatency);
    root->setProperty("latencyCompensated",available&&reportedLatency<=aion::hostedInputMaxLatencySamples);
    root->setProperty("available",available);
    juce::String status="empty",error;
    if(selected){
        if(target->error.isNotEmpty())error=target->error;
        if(target->missing)status="missing";
        else if(failed)status="failed";
        else if(runtime)status="ready";
        else status="unavailable";
    }
    root->setProperty("status",status);
    root->setProperty("error",error);
    if(includeState)root->setProperty("state",selected
        ?hostedString(aion::encodeHostedStateBase64(state->state)):juce::String{});
    return value;
}
juce::var AionProcessor::mixerSnapshotValueLocked(bool available){
    return mixerStateValue(mixerSettings,inputFxLibrary,available,
        inputChainOrderTextLocked(),hostedEffectsArrayLocked(false));
}
bool AionProcessor::validProjectName(const juce::String& name,juce::String& error){
    if(name.getNumBytesAsUTF8()>4096){error="Project name exceeds 4096 UTF-8 bytes";return false;}
    if(!name.isEmpty()&&!juce::CharPointer_UTF8::isValidString(name.toRawUTF8(),
        name.getNumBytesAsUTF8())){error="Project name is not valid UTF-8";return false;}
    error={};return true;
}
enum class LoadReadStatus : std::uint8_t {pending,ok,notFound,empty,tooLarge,readFailed,outOfMemory,cancelled};
struct LoadPreparation {
    std::uint32_t requestId=0,generation=0,track=0,capacityFrames=0;
    std::uint64_t clearEpoch=0;
    std::uint64_t cancellation=0; // Barrier revision pinned at admission, never recaptured.
    double sampleRate=0;
    juce::File file;
    juce::String name;
    std::vector<std::uint8_t> bytes;
    aion::WavData decoded;
    aion::WavDecodeStatus decodeStatus=aion::WavDecodeStatus::empty;
    LoadReadStatus readStatus=LoadReadStatus::pending;
};
AionProcessor::AionProcessor(ExportDestination destination,OutputLatencyReader latencyReader,ProcessorClockReader clockReader,
                             aion::DeviceCallbackBinding* controlledOwner,juce::File projectRecentMetadataFile,
                             juce::File projectRecoveryDirectory)
    : AudioProcessor(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                                       .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      parameters(*this, nullptr, "AionState", {std::make_unique<juce::AudioParameterFloat>(
          // A fresh session starts audible at half master gain: zero silenced the
          // whole performed mix and made the first drone gesture appear broken.
          // Saved host state still restores any explicit value, including zero.
          juce::ParameterID{"masterGain", 1}, "Master gain", juce::NormalisableRange<float>{0.0f, 2.0f}, 0.5f),
          std::make_unique<juce::AudioParameterBool>(juce::ParameterID{"inputMonitor", 1}, "Input monitor", false),
          std::make_unique<juce::AudioParameterBool>(juce::ParameterID{"autoPlayAfterRecord", 1}, "Auto-play after Rec", true),
          std::make_unique<juce::AudioParameterChoice>(juce::ParameterID{"syncMode",1},"Sync mode",juce::StringArray{"Off","Static","Dynamic"},2),
          std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{"syncBpm",1},"Tempo",juce::NormalisableRange<float>{10,999},120),
          std::make_unique<juce::AudioParameterInt>(juce::ParameterID{"syncBars",1},"Bars",1,64,2),
          std::make_unique<juce::AudioParameterInt>(juce::ParameterID{"syncNum",1},"Beats per bar",1,32,4),
          std::make_unique<juce::AudioParameterInt>(juce::ParameterID{"syncDen",1},"Time signature denominator",1,32,4),
          std::make_unique<juce::AudioParameterBool>(juce::ParameterID{"countInVisual",1},"Visual count-in",true),
          std::make_unique<juce::AudioParameterBool>(juce::ParameterID{"countInAudio",1},"Sound count-in",false),
          std::make_unique<juce::AudioParameterBool>(juce::ParameterID{"metronomeEnabled",1},"Metronome",false),
          std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{"metronomeVolume",1},"Metronome volume",juce::NormalisableRange<float>{0,2},0.5f)}),
      projectRecent(std::move(projectRecentMetadataFile)) {
    // One fixed native recovery archive under app data; it is never a
    // recent-project choice and never auto-loads. The optional directory is a
    // construction/test seam only.
    const auto recoveryRoot=projectRecoveryDirectory==juce::File{}
        ? juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
              .getChildFile("Aion-Looper").getChildFile("Recovery")
        : projectRecoveryDirectory;
    projectRecoveryFile=recoveryRoot.getChildFile("recovery.aionp");
    projectRecoveryStatus="No autosave recovery is available";
    projectAutosaveStatus="Autosave recovery is not running";
    loadPluginScanFolders();
    exportDestination=std::move(destination);
    outputLatencyReader=std::move(latencyReader);
    processorClockReader=clockReader?clockReader:&processorClockSeconds;
    controlledDeviceClockOwner=controlledOwner;
    meterOwners=std::make_unique<MeterOwners>();
    for(unsigned id=0;id<meterOwners->size();++id)(*meterOwners)[id].emplace(engine,id);
    meterTimers=std::make_unique<MeterTimers>(); // Empty slots; no host-thread JUCE timer construction.
    hostedInstrument=std::make_unique<aion::HostedInstrumentHost>();
    engine.setHostedInstrumentSource(hostedInstrument.get());
    hostedEffect=std::make_unique<aion::HostedEffectChainHost>();
    engine.setHostedEffectSource(hostedEffect.get());
    // Plugin hosts own hardware MIDI routing. Only our Standalone device manager
    // needs OS hotplug notifications; probing here otherwise requires ALSA on WSL.
   #if JucePlugin_Build_Standalone
    if(juce::StandalonePluginHolder::getInstance()!=nullptr){
        midiDeviceChanges=juce::MidiDeviceListConnection::make([this]{engine.cancelMidi();});
        midiDeviceWatchRequested=true;
    }
   #endif
    metroEnabled=parameters.getRawParameterValue("metronomeEnabled");metroVolume=parameters.getRawParameterValue("metronomeVolume");
    master = parameters.getRawParameterValue("masterGain");
    monitor = parameters.getRawParameterValue("inputMonitor");
    autoPlay = parameters.getRawParameterValue("autoPlayAfterRecord");
    syncMode=parameters.getRawParameterValue("syncMode");syncBpm=parameters.getRawParameterValue("syncBpm");
    syncBars=parameters.getRawParameterValue("syncBars");syncNum=parameters.getRawParameterValue("syncNum");
    syncDen=parameters.getRawParameterValue("syncDen");countIn=parameters.getRawParameterValue("countInVisual");countInAudio=parameters.getRawParameterValue("countInAudio");
    arpTiming=readArpTiming();
    // Fresh/missing MixerState falls back to the approved real input chain:
    // QCATFODBKZG (no V/Reverse), every effect bypassed for a neutral start.
    mixerSettings.input.fx=aion::defaultInputFxChain();
    publishDroneSettings(); // Default ten-drone inventory is immediately coherent.
    trackerSession.song.ensureDefaults(); // One empty 16-row pattern and playlist [0].
}
AionProcessor::~AionProcessor(){
    // Quiesce message callbacks before touching the chooser or its lifetime
    // flag, including destruction requested by a host thread.
    retainMessageOwnershipForDestruction();
    // A late picker callback must observe a dead owner and touch nothing.
    afxPickerAlive->store(false,std::memory_order_release);
    cancelAfxChooser(); // Retire the token/path and close any native dialog.
    afxChooser.reset();
    preparedGeneration.store(0,std::memory_order_release);
    droneFreezeWorkerStopping.store(true,std::memory_order_release);
    droneFreezeWorker.removeAllJobs(true,-1);
    droneFreezeWorkerQueued.store(false,std::memory_order_release);
    droneFreezePending.reset();
    engine.cancelDelayEdit();
    cancelProjectSaveChooser();
    if(projectSaveJob)projectSaveJob->cancel.store(true,std::memory_order_release);
    if(projectAutosaveJob)projectAutosaveJob->cancel.store(true,std::memory_order_release);
    projectWriter.removeAllJobs(true,-1);
    projectSaveJob.reset();projectAutosaveJob.reset();
    projectSaveChooser.reset();projectSaveLifetime.reset();
    if(projectRecoveryCheck)projectRecoveryCheck->cancel.store(true,std::memory_order_release);
    projectRecoveryCheck.reset();projectRecoveryCheckReading=false;
    cancelProjectInspect();
    if(projectInspectJob)projectInspectJob->cancel.store(true,std::memory_order_release);
    projectInspectJob.reset();
    if(projectOpenJob)projectOpenJob->cancel.store(true,std::memory_order_release);
    projectOpenJob.reset();
    projectOpenChooser.reset();projectOpenLifetime.reset();
    projectReader.removeAllJobs(true,-1);
    // An unchosen master destination is retired with the editor/owner. An
    // active take cannot be published partially: its temp file is discarded.
    // A completed local take is never deleted; only a pending save's
    // destination temporaries are removed.
    cancelMasterRecordChooser();
    cancelMasterRecordSave();
    abortMasterRecord("RECORD MASTER cancelled: processor closed");
    masterRecordChooser.reset();masterRecordLifetime.reset();
    if(droneExportCancel)droneExportCancel->store(true,std::memory_order_release);
    droneExportWriter.removeAllJobs(true,-1);droneExportCancel.reset();droneExportJob.reset();
    midiDeviceChanges.reset();stopTimer();exportLifetime.reset();
    if(reaperExportMode==ReaperExportMode::masterPerformance&&reaperExportWrite)
        reaperExportWrite->cancel.store(true,std::memory_order_release);
    exportWriter.removeAllJobs(true,-1);exportChooser.reset();
    cancelReaperExportChooser();
    reaperExportChooser.reset();reaperExportLifetime.reset();reaperExportChooserOpen=false;
    clearReaperMasterState();
    cancelLoadChooser();
    loadWorkerCancel.store(true,std::memory_order_release);
    joinLoadWorker();
    loadPreparation.reset();loadWorkerState.store(0,std::memory_order_release);
    loadLifetime.reset();loadChooser.reset();
    // A late picker callback must observe a dead owner and touch nothing.
    cancelSamplerChooser();
    samplerChooser.reset();samplerChooserLifetime.reset();
    pluginScanChooserAlive->store(false,std::memory_order_release);
    pluginScanChooser.reset();
    stopPluginScanThread();
    engine.setHostedInstrumentSource(nullptr);
    hostedInstrument.reset();
    engine.setHostedEffectSource(nullptr);
    hostedEffect.reset();
}
bool AionProcessor::updateMidi(aion::MidiSettings next,const aion::MixerSettings* mixer){
    std::lock_guard guard(midiSettingsMutex);
    next.revision=midiSettings.revision+1;if(!next.revision)++next.revision;
    if(mixer? !engine.configureMidiAndMixer(next,*mixer) : !engine.configureMidi(next))return false;
    bool replacedShapeBinding=false;
    for(unsigned id=aion::MidiSettings::reverbBase;id<aion::MidiSettings::duskBase;++id)
        replacedShapeBinding|=midiSettings.bindings[id]&&midiSettings.bindings[id]!=next.bindings[id];
    if(!next.enabled||replacedShapeBinding||next.eqTrack!=midiSettings.eqTrack)engine.cancelReverbMidiShapes();
    midiSettings=next;midiSettings.modeOverride=-1;midiSettings.susToggle=false;startTimer(25);return true;
}
void AionProcessor::cancelMidiLearn(){
    std::lock_guard guard(midiSettingsMutex);
    if(midiSettings.learnTarget>=0){auto next=midiSettings;next.learnTarget=-1;++next.learnToken;
        if(!updateMidi(next)){midiSettings.learnTarget=-1;++midiSettings.learnToken;engine.cancelMidiLearn();}
        midiStatus="MIDI learn cancelled";midiLearnDeadline=0;
    }
}
void AionProcessor::serviceMidi(){
    midiInputReady.store(inputAvailable(*this),std::memory_order_release);
    std::lock_guard guard(midiSettingsMutex);
    if(aion::MidiSettings::continuous(midiSettings.learnTarget)&&midiLearnDeadline>0&&juce::Time::getMillisecondCounterHiRes()>=midiLearnDeadline){cancelMidiLearn();midiStatus="MIDI Learn timed out";}
    aion::MidiLearnResult result;
    while(engine.popMidiLearn(result))if(result.token==midiSettings.learnToken&&result.generation==engine.generation()&&result.target==midiSettings.learnTarget){
        if(engine.midiLearnCurrent(result))pendingMidiLearn=result;
        else cancelMidiLearn(); // Panic may invalidate capture before message-thread acknowledgement.
    }
    if(pendingMidiLearn){const auto learned=*pendingMidiLearn;
        if(learned.token!=midiSettings.learnToken||learned.generation!=engine.generation()){pendingMidiLearn.reset();}
        else if(!engine.midiLearnCurrent(learned)){pendingMidiLearn.reset();cancelMidiLearn();}
        else {auto next=midiSettings;next.bindings[static_cast<unsigned>(learned.target)]=learned.binding;next.learnTarget=-1;++next.learnToken;
            const bool valid=aion::MidiController::valid(next);if(!valid)next.bindings=midiSettings.bindings;
            if(updateMidi(next)){
                midiStatus=valid?"MIDI binding learned":"MIDI binding already assigned; previous mapping kept";
                pendingMidiLearn.reset();
                if(valid)noteProjectAutosaveDirty();
            }
        }
    }
    // INPUT strip MIDI intents produced on the audio thread. Continuous controls
    // carry the raw CC value; mute/solo are toggles resolved here against the
    // message-owned authoritative strip, never a stale audio snapshot.
    aion::MidiInputIntent intent;
    auto midiMixer=mixerSettings;
    bool freshIntent=false;
    for(unsigned n=0;n<64&&engine.popInputMidi(intent);++n){
        if(intent.generation!=engine.generation())continue;
        auto& strip=midiMixer.input;
        switch(intent.control){
        case 0: strip.trim=static_cast<float>(intent.value)*(2.0f/127.0f);break;
        case 1: strip.fader=static_cast<float>(intent.value)*(2.0f/127.0f);break;
        case 2: strip.pan=static_cast<float>(intent.value)*(10.0f/127.0f);break;
        case 3: strip.mute=!strip.mute;break;
        case 4: strip.solo=!strip.solo;break;
        default: continue;
        }
        freshIntent=true;
    }
    if(freshIntent&&aion::validMixerSettings(midiMixer)){mixerSettings=midiMixer;midiMixerRetry=true;noteProjectAutosaveDirty();}
    // A full audio mixer queue keeps the accepted intent and retries on the next
    // service tick instead of dropping a latched mute/solo edge.
    if(midiMixerRetry&&engine.configureMixer(mixerSettings))midiMixerRetry=false;
    if(midiSettings.learnTarget>=0&&!pendingMidiLearn&&latest.midi.revision==midiSettings.revision&&latest.midi.learnTarget<0){midiSettings.learnTarget=-1;++midiSettings.learnToken;midiStatus="MIDI learn cancelled";}
    if(midiSettings.learnTarget>=0&&midiSettings.learnGeneration!=engine.generation()){
        auto next=midiSettings;next.learnTarget=-1;++next.learnToken;if(updateMidi(next))midiStatus="MIDI learn cancelled after audio reset";
    }
   #if JucePlugin_Build_Standalone
    if(midiSettings.enabled&&juce::Time::getMillisecondCounterHiRes()>=nextMidiDeviceCheck){
        nextMidiDeviceCheck=juce::Time::getMillisecondCounterHiRes()+1000;
        if(auto* holder=juce::StandalonePluginHolder::getInstance()){
            juce::StringArray enabled;
            for(const auto& device:juce::MidiInput::getAvailableDevices())if(holder->deviceManager.isMidiInputDeviceEnabled(device.identifier))enabled.add(device.identifier);
            for(const auto& old:previousMidiDevices)if(!enabled.contains(old)){engine.cancelMidi();break;}
            previousMidiDevices=std::move(enabled);
        }
    }
   #endif
}
bool AionProcessor::exportClipFloatForTest(unsigned track){
    // The audio-only inspection API reads mutable clip storage. Use the same
    // coherent message-owner snapshot as the GUI; audio validates its identity.
    std::lock_guard guard(midiSettingsMutex);
    if(track>=aion::LoopBank::trackCount||clipFloatBusy||exportBusy)return false;
    for(unsigned n=0;n<8&&engine.popView(latest);++n){}
    const auto& view=latest.tracks[track];
    const auto generation=engine.generation();
    if(!view.waveformId||!view.length||!generation||latest.generation!=generation)return false;
    if(!engine.enqueueExport({track,generation,view.waveformId,true}))return false;
    clipFloatBusy=true;clipFloatTrack=track;clipFloatWaveform=view.waveformId;clipFloatGeneration=generation;
    return true;
}
bool AionProcessor::takeClipFloatForTest(unsigned track,aion::WavExport& out){
    std::lock_guard guard(midiSettingsMutex);
    if(!clipFloatBusy||track!=clipFloatTrack)return false;
    // Even stale/failed work must be consumed to release the single export
    // owner. true means terminal (possibly empty), never success-only polling.
    if(!engine.popExport(out))return false;
    clipFloatBusy=false;
    if(engine.generation()!=clipFloatGeneration||out.generation!=clipFloatGeneration||
       out.waveformId!=clipFloatWaveform||out.floatLeft.empty()||
       out.floatLeft.size()!=out.floatRight.size()||!(out.sampleRate>0))out={};
    return true;
}
namespace {
constexpr std::uint64_t maxDroneExportFrames=8ull*1024ull*1024ull;
// Shared post-publication cleanup for overwrite backups. A replaced read-only
// destination inherits its read-only attribute when staged as a backup, so it
// is cleared only after publication commits (rollback restores the previous
// file unchanged). Any still-undeletable backup is named for the caller.
bool cleanupStagedBackups(std::span<juce::File> backups,std::span<char> backedUp,
                          bool injectFailure,juce::String& failures){
    if(backups.size()!=backedUp.size())return false;
    bool all=true,injected=false;
    for(std::size_t i=0;i<backups.size();++i){
        if(!backedUp[i])continue;
        bool removed=false;
        if(injectFailure&&!injected){
            injected=true;
        }else if(!backups[i].exists()){
            removed=true;
        }else{
            (void)backups[i].setReadOnly(false);
            removed=backups[i].deleteFile()||!backups[i].exists();
        }
        if(removed){
            backedUp[i]=0;
        }else{
            all=false;
            if(failures.isNotEmpty())failures+=", ";
            failures+=backups[i].getFileName();
        }
    }
    return all;
}
bool writeDroneWavPair(const juce::File& wet,const juce::File& dry,
                       const std::shared_ptr<std::vector<std::uint8_t>>& wetBytes,
                       const std::shared_ptr<std::vector<std::uint8_t>>& dryBytes,
                       bool injectBackupCleanupFailure,juce::String& cleanupFailures){
    const juce::File targets[2]{wet,dry};
    const std::shared_ptr<std::vector<std::uint8_t>> data[2]{wetBytes,dryBytes};
    std::unique_ptr<juce::TemporaryFile> temps[2];
    std::array<juce::File,2> backups;
    std::array<char,2> backedUp{0,0};
    std::array<bool,2> published{false,false};
    const auto rollback=[&]{
        for(unsigned i=0;i<2;++i)if(published[i]){
            (void)targets[i].deleteFile();published[i]=false;
        }
        for(unsigned i=0;i<2;++i)if(backedUp[i]){
            (void)backups[i].moveFileTo(targets[i]);backedUp[i]=false;
        }
    };
    try {
        for(unsigned i=0;i<2;++i){
            if(targets[i].isDirectory()||!targets[i].getParentDirectory().isDirectory())return false;
            temps[i]=std::make_unique<juce::TemporaryFile>(targets[i]);
            if(temps[i]->getFile()==juce::File{})return false;
            {
                juce::FileOutputStream stream(temps[i]->getFile());
                if(!stream.openedOk()||!stream.write(data[i]->data(),data[i]->size()))return false;
                stream.flush();
                if(!stream.getStatus().wasOk())return false;
            }
        }
        for(unsigned i=0;i<2;++i){
            if(targets[i].existsAsFile()){
                backups[i]=targets[i].getSiblingFile(targets[i].getFileName()+".aion-backup-"+juce::Uuid().toString());
                if(!targets[i].moveFileTo(backups[i])){rollback();return false;}
                backedUp[i]=true;
            }else if(targets[i].exists()){rollback();return false;}
        }
        for(unsigned i=0;i<2;++i){
            if(!temps[i]->overwriteTargetFileWithTemporary()){rollback();return false;}
            published[i]=true;temps[i].reset();
        }
        cleanupFailures.clear();
        if(!cleanupStagedBackups(std::span<juce::File>(backups),std::span<char>(backedUp),
                injectBackupCleanupFailure,cleanupFailures)&&cleanupFailures.isEmpty())
            cleanupFailures="backup cleanup state is inconsistent";
        return true;
    }catch(...) {
        rollback();
        return false;
    }
}
bool writeLoopClipWav(const juce::File& target,
                      const std::shared_ptr<std::vector<std::uint8_t>>& data,
                      bool injectBackupCleanupFailure,bool injectPublishFailure,
                      juce::String& cleanupFailures){
    cleanupFailures.clear();
    try {
        juce::TemporaryFile temporary(target);
        bool ok=false;
        {
            juce::FileOutputStream stream(temporary.getFile());
            ok=stream.openedOk()&&stream.write(data->data(),data->size());
            stream.flush();
            ok=ok&&stream.getStatus().wasOk();
        }
        if(!ok){
            temporary.deleteTemporaryFile();
            return false;
        }
        if(!publishSingleFileWithBackup(temporary,target,injectBackupCleanupFailure,
                injectPublishFailure,cleanupFailures)){
            temporary.deleteTemporaryFile();
            cleanupFailures.clear();
            return false;
        }
        return true;
    }catch(...) {
        cleanupFailures.clear();
        return false;
    }
}
}
void AionProcessor::runDroneExportJob(std::shared_ptr<DroneExportJob> job,
                                     aion::DroneRenderSettings source,unsigned track,
                                     double rate,double bpm,std::shared_ptr<std::atomic<bool>> cancel){
    try {
        std::vector<float> dryLeft(static_cast<std::size_t>(job->frames)),dryRight(static_cast<std::size_t>(job->frames)),
            wetLeft(static_cast<std::size_t>(job->frames)),wetRight(static_cast<std::size_t>(job->frames));
        auto bank=std::make_unique<aion::DroneBank>();
        aion::DroneBank::Settings isolated{};
        source.playing=true;source.stopEpoch=0;source.editEpoch=0;
        isolated[track]=source;
        aion::DroneSpectralFreeze::SourceIdentity exportFreezeIdentity{};
        if(track==0&&job->freeze){
            exportFreezeIdentity.source=aion::DroneSpectralFreeze::SourceKind::loop;
            exportFreezeIdentity.track=0;
            exportFreezeIdentity.revision=1;
            exportFreezeIdentity.clearEpoch=0;
            exportFreezeIdentity.projectEpoch=1;
            exportFreezeIdentity.sampleRate=rate;
            isolated.freeze.valid=true;
            isolated.freeze.serial=1;
            isolated.freeze.source=exportFreezeIdentity;
        }
        auto& pending=bank->messageSettings();
        pending=isolated;
        bank->publishMessageSettings();
        bank->prepare(rate);
        if(source.fx.chain.contains('D')&&source.fx.delay.enabled&&!bank->delayStorageReady(track)){
            job->error="drone delay storage is unavailable";
            job->state.store(2,std::memory_order_release);return;
        }
        bank->setClock(bpm,0,false,0);
        bank->beginBlock(0); // apply the isolated source fence before any pin
        if(track==0&&job->freeze&&isolated.freeze.valid){
            std::span<const float> left(job->freezeLeft.data(),job->freezeLeft.size());
            std::span<const float> right;
            if(!job->freezeRight.empty())
                right=std::span<const float>(job->freezeRight.data(),job->freezeRight.size());
            if(!bank->pinSpectralFreeze(exportFreezeIdentity,0,left,right,job->freezeControl)){
                job->error="drone freeze capture could not be queued";
                job->state.store(2,std::memory_order_release);return;
            }
            bank->beginBlock(0); // poll the pin into a queued worker slot
            for(unsigned n=0;n<16;++n)
                if(!bank->serviceSpectralFreezeWorkerOnce())break;
            bank->beginBlock(0); // adopt the prepared capture
            if(!bank->spectralFreezeActive()){
                job->error="drone freeze capture could not be prepared";
                job->state.store(2,std::memory_order_release);return;
            }
        }
        for(std::uint64_t frame=0;frame<job->frames;++frame){
            if(cancel&&(frame&1023u)==0&&cancel->load(std::memory_order_acquire)){
                job->state.store(3,std::memory_order_release);return;
            }
            aion::DroneBank::Sample dry{};
            const auto wet=bank->renderWithDry(frame,track,dry);
            const auto index=static_cast<std::size_t>(frame);
            dryLeft[index]=dry.left;dryRight[index]=dry.right;
            wetLeft[index]=wet.left;wetRight[index]=wet.right;
        }
        if(cancel&&cancel->load(std::memory_order_acquire)){
            job->state.store(3,std::memory_order_release);return;
        }
        job->dryBytes=aion::encodeWav(dryLeft,dryRight,rate,2,aion::WavEncoding::pcm16);
        std::vector<float>().swap(dryLeft);std::vector<float>().swap(dryRight);
        if(cancel&&cancel->load(std::memory_order_acquire)){
            job->state.store(3,std::memory_order_release);return;
        }
        job->wetBytes=aion::encodeWav(wetLeft,wetRight,rate,2,aion::WavEncoding::pcm16);
        job->sampleRate=rate;
        job->state.store(1,std::memory_order_release);
    }catch(...) {
        job->error="not enough memory to render drone WAV";
        job->state.store(2,std::memory_order_release);
    }
}
void AionProcessor::cancelExport(){
    if(!exportBusy||exportWriteResult->load()!=0)return;
    ++exportSequence;exportAbandoned=true;
    if(exportOwner==WavExportOwner::drone){
        if(droneExportCancel)droneExportCancel->store(true,std::memory_order_release);
        droneExportCancel.reset();droneExportJob.reset();droneExportPreparing=false;
        exportEncoding=false;exportBusy=false;exportOwner=WavExportOwner::none;
        exportChooser.reset();exportDryPath.clear();exportWetPath.clear();
        exportStatus="WAV export cancelled";
        return;
    }
    exportChooser.reset();exportStatus="WAV export cancelled";
    if(!exportEncoding){exportBusy=false;exportOwner=WavExportOwner::none;}
}
void AionProcessor::cancelReaperExportChooser(){
    // Only an unchosen destination is cancellable here. A preparing/writing
    // loop performance owns pinned immutable media and must finish or fail as a
    // unit. A writing master/stem copy is cancellable between bounded chunks;
    // its worker rolls back staged destinations and removes temporaries.
    if(reaperExportChooserOpen){
        ++reaperExportChooserToken;
        reaperExportChooserOpen=false;
        reaperExportChooser.reset();
        reaperExportBusy=false;
        reaperExportState="cancelled";
        reaperExportStatus="REAPER export cancelled";
        return;
    }
    if(reaperExportMode==ReaperExportMode::masterPerformance&&reaperExportBusy
        &&reaperExportState=="writing"&&reaperExportWrite)
        reaperExportWrite->cancel.store(true,std::memory_order_release);
}
void AionProcessor::cancelMasterRecordChooser(){
    if(masterRecordState!=MasterRecordState::choosing)return;
    const bool forSave=masterRecordChooserForSave;
    masterRecordChooserToken.fetch_add(1,std::memory_order_acq_rel);
    masterRecordChooserOpen=false;
    masterRecordChooser.reset();
    masterRecordChooserForSave=false;
    if(forSave){
        masterRecordSaveOutcome=4;
        masterRecordExportPath.clear();masterRecordExportStems.clear();
        if(masterRecordCompletedLocalTake.valid){
            masterRecordState=MasterRecordState::saved;
            masterRecordLocalTake=true;masterRecordLocalFinalized=true;
            masterRecordStatus="RECORD MASTER save cancelled; completed take kept in local storage";
        }else{
            masterRecordState=MasterRecordState::failed;
            masterRecordStatus="RECORD MASTER save cancelled";
        }
        return;
    }
    if(masterRecordCompletedLocalTake.valid){
        restoreCompletedLocalTake("RECORD MASTER cancelled; completed take kept in local storage");
        return;
    }
    clearMasterRecordOutputMetadata();
    masterRecordLocalTake=false;masterRecordLocalFinalized=false;
    masterRecordLocalDirectory=juce::File();
    masterRecordExportPath.clear();masterRecordExportStems.clear();masterRecordSaveOutcome=0;
    masterRecordFrames=0;masterRecordStartFrame=0;masterRecordCaptureRate=0;
    masterRecordLimitReached=false;
    masterRecordLoopMask=0;masterRecordLoopTrackCount=0;masterRecordLoopTracks={};
    masterRecordDroneMask=0;masterRecordDroneTrackCount=0;masterRecordDroneTracks={};
    masterRecordSamplerMask=0;masterRecordSamplerTrackCount=0;masterRecordSamplerTracks={};
    masterRecordState=MasterRecordState::cancelled;
    masterRecordStatus="RECORD MASTER cancelled";
}
void AionProcessor::appendMasterRecordStem(juce::Array<juce::var>& stems,
        const MasterRecordOutput& output,std::size_t index,const juce::String& path) const{
    auto* object=new juce::DynamicObject();
    if(output.loopStem)object->setProperty("trackId",static_cast<int>(output.trackId));
    else if(output.droneStem)object->setProperty("droneId",static_cast<int>(output.trackId));
    else if(output.samplerStem)object->setProperty("samplerId",static_cast<int>(output.trackId));
    else object->setProperty("inputId",static_cast<int>(aion::primaryInputId));
    const bool dry=output.loopStem||output.droneStem||output.samplerStem?output.dryTap:index==inputDryOutput;
    object->setProperty("tap",dry?"dry":"wet");
    object->setProperty("path",path);
    stems.add(juce::var(object));
}
juce::Array<juce::var> AionProcessor::masterRecordStemSnapshot() const{
    juce::Array<juce::var> stems;
    for(std::size_t i=1;i<masterRecordOutputs.size();++i)
        if(masterRecordOutputs[i].path.isNotEmpty())
            appendMasterRecordStem(stems,masterRecordOutputs[i],i,masterRecordOutputs[i].path);
    return stems;
}
juce::File AionProcessor::masterRecordLocalStorageRoot() const{
    if(masterRecordLocalStorageOverride!=juce::File{})return masterRecordLocalStorageOverride;
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("Aion-Looper").getChildFile("MasterTakes");
}
void AionProcessor::discardMasterRecordOutputs() noexcept{
    for(auto& output:masterRecordOutputs){
        if(output.writer){output.writer->close();output.writer.reset();}
        output.temp.reset();
    }
    for(auto& chunk:masterRecordChunkLeft)chunk.clear();
    for(auto& chunk:masterRecordChunkRight)chunk.clear();
}
void AionProcessor::clearMasterRecordOutputMetadata() noexcept{
    discardMasterRecordOutputs();
    masterRecordOutputs.resize(3);
    for(auto& output:masterRecordOutputs){
        output.target=juce::File{};
        output.path.clear();
        output.loopStem=output.droneStem=output.samplerStem=false;
        output.dryTap=true;output.trackId=0;
    }
    masterRecordChunkLeft.clear();masterRecordChunkLeft.resize(3);
    masterRecordChunkRight.clear();masterRecordChunkRight.resize(3);
}
void AionProcessor::storeCompletedLocalTake(){
    auto& saved=masterRecordCompletedLocalTake;
    saved=MasterRecordCompletedTake{};
    saved.valid=true;
    saved.outputs.reserve(masterRecordOutputs.size());
    for(const auto& output:masterRecordOutputs){
        MasterRecordOutputInfo info;
        info.target=output.target;info.path=output.path;
        info.loopStem=output.loopStem;info.droneStem=output.droneStem;
        info.samplerStem=output.samplerStem;info.dryTap=output.dryTap;
        info.trackId=output.trackId;
        saved.outputs.push_back(std::move(info));
    }
    saved.localDirectory=masterRecordLocalDirectory;
    saved.limitReached=masterRecordLimitReached;
    saved.generation=masterRecordGeneration;
    saved.captureRate=masterRecordCaptureRate;
    saved.frames=masterRecordFrames;
    saved.startFrame=masterRecordStartFrame;
    saved.loopMask=masterRecordLoopMask;
    saved.loopTracks=masterRecordLoopTracks;
    saved.loopTrackCount=masterRecordLoopTrackCount;
    saved.droneMask=masterRecordDroneMask;
    saved.droneTracks=masterRecordDroneTracks;
    saved.droneTrackCount=masterRecordDroneTrackCount;
    saved.samplerMask=masterRecordSamplerMask;
    saved.samplerTracks=masterRecordSamplerTracks;
    saved.samplerTrackCount=masterRecordSamplerTrackCount;
    saved.status=masterRecordStatus;
}
void AionProcessor::restoreCompletedLocalTake(const juce::String& status){
    const auto& saved=masterRecordCompletedLocalTake;
    if(!saved.valid)return;
    clearMasterRecordOutputMetadata();
    masterRecordOutputs.resize(saved.outputs.size());
    for(std::size_t i=0;i<saved.outputs.size();++i){
        const auto& source=saved.outputs[i];
        auto& output=masterRecordOutputs[i];
        output.target=source.target;output.path=source.path;
        output.loopStem=source.loopStem;output.droneStem=source.droneStem;
        output.samplerStem=source.samplerStem;output.dryTap=source.dryTap;
        output.trackId=source.trackId;
    }
    masterRecordChunkLeft.resize(masterRecordOutputs.size());
    masterRecordChunkRight.resize(masterRecordOutputs.size());
    masterRecordLocalDirectory=saved.localDirectory;
    masterRecordLocalTake=true;masterRecordLocalFinalized=true;
    masterRecordLimitReached=saved.limitReached;
    masterRecordGeneration=saved.generation;
    masterRecordCaptureRate=saved.captureRate;
    masterRecordFrames=saved.frames;
    masterRecordStartFrame=saved.startFrame;
    masterRecordLoopMask=saved.loopMask;
    masterRecordLoopTracks=saved.loopTracks;
    masterRecordLoopTrackCount=saved.loopTrackCount;
    masterRecordDroneMask=saved.droneMask;
    masterRecordDroneTracks=saved.droneTracks;
    masterRecordDroneTrackCount=saved.droneTrackCount;
    masterRecordSamplerMask=saved.samplerMask;
    masterRecordSamplerTracks=saved.samplerTracks;
    masterRecordSamplerTrackCount=saved.samplerTrackCount;
    masterRecordExportPath.clear();masterRecordExportStems.clear();
    masterRecordSaveOutcome=0;
    masterRecordOverwrite=false;masterRecordStemOverwrite=false;
    masterRecordAudioStopped=true;masterRecordCancelRequested=false;
    masterRecordState=MasterRecordState::saved;
    masterRecordStatus=status;
}
void AionProcessor::rejectMasterRecordAdmission(const juce::String& error){
    const auto state=masterRecordState;
    if(masterRecordSaving||state==MasterRecordState::choosing||state==MasterRecordState::starting
        ||state==MasterRecordState::recording||state==MasterRecordState::stopping)return;
    if(masterRecordCompletedLocalTake.valid){
        restoreCompletedLocalTake((error.isNotEmpty()?error:juce::String("RECORD MASTER unavailable"))
            +"; completed take kept in local storage");
        return;
    }
    clearMasterRecordOutputMetadata();
    masterRecordLocalTake=false;masterRecordLocalFinalized=false;
    masterRecordLocalDirectory=juce::File();
    masterRecordExportPath.clear();masterRecordExportStems.clear();
    masterRecordSaveOutcome=0;
    masterRecordFrames=0;masterRecordStartFrame=0;masterRecordCaptureRate=0;
    masterRecordLimitReached=false;
    masterRecordLoopMask=0;masterRecordLoopTrackCount=0;masterRecordLoopTracks={};
    masterRecordDroneMask=0;masterRecordDroneTrackCount=0;masterRecordDroneTracks={};
    masterRecordSamplerMask=0;masterRecordSamplerTrackCount=0;masterRecordSamplerTracks={};
    masterRecordOverwrite=false;masterRecordStemOverwrite=false;
    masterRecordState=MasterRecordState::failed;
    masterRecordStatus=error.isNotEmpty()?error:juce::String("RECORD MASTER failed");
}
void AionProcessor::failMasterRecordSaveAdmission(const juce::String& error){
    if(masterRecordSaving)return;
    masterRecordSaveOutcome=3;
    masterRecordExportPath.clear();masterRecordExportStems.clear();
    const auto message=error.isNotEmpty()?error:juce::String("RECORD MASTER save failed");
    if(masterRecordCompletedLocalTake.valid){
        masterRecordState=MasterRecordState::saved;
        masterRecordLocalTake=true;masterRecordLocalFinalized=true;
        masterRecordStatus=message+"; completed take kept in local storage";
    }else{
        masterRecordStatus=message;
    }
}
bool AionProcessor::ensureCompletedLocalTakeActive(){
    const auto& saved=masterRecordCompletedLocalTake;
    if(!saved.valid)return false;
    bool matches=masterRecordState==MasterRecordState::saved&&masterRecordLocalTake
        &&masterRecordLocalFinalized&&masterRecordOutputs.size()==saved.outputs.size()
        &&masterRecordLocalDirectory==saved.localDirectory;
    if(matches){
        for(std::size_t i=0;i<saved.outputs.size();++i){
            if(masterRecordOutputs[i].path!=saved.outputs[i].path
                ||masterRecordOutputs[i].target!=saved.outputs[i].target){matches=false;break;}
        }
    }
    if(!matches)restoreCompletedLocalTake(saved.status);
    return true;
}
bool AionProcessor::beginMasterRecordChooser(std::uint32_t generation,juce::String& error){
    const auto fail=[&](const char* why){error=why;return false;};
    if(masterRecordSaving)return fail("A RECORD MASTER save is in progress");
    if(masterRecordState==MasterRecordState::choosing||masterRecordState==MasterRecordState::starting
        ||masterRecordState==MasterRecordState::recording||masterRecordState==MasterRecordState::stopping)
        return fail("A RECORD MASTER take is already in progress");
    if(!generation||generation!=engine.generation()
        ||preparedGeneration.load(std::memory_order_acquire)==0)
        return fail("RECORD MASTER unavailable: audio configuration changed");
    if(!(engine.masterRecordRate()>0))
        return fail("RECORD MASTER unavailable: audio is not ready");
    masterRecordGeneration=generation;
    masterRecordLoopMask=0;masterRecordLoopTrackCount=0;
    masterRecordDroneMask=0;masterRecordDroneTrackCount=0;
    masterRecordSamplerMask=0;masterRecordSamplerTrackCount=0;
    masterRecordOutputs.resize(3);
    masterRecordChunkLeft.resize(3);masterRecordChunkRight.resize(3);
    for(auto& output:masterRecordOutputs)output=MasterRecordOutput{};
    masterRecordChooserForSave=false;
    masterRecordChooserOpen=true;
    masterRecordChooserToken.fetch_add(1,std::memory_order_acq_rel);
    masterRecordState=MasterRecordState::choosing;
    masterRecordStatus="Choose an unmastered master-recording destination";
    launchMasterRecordChooser(generation);
    return true;
}
bool AionProcessor::beginMasterRecordLocal(std::uint32_t generation,juce::String& error){
    const auto fail=[&](const juce::String& why){
        error=why;
        rejectMasterRecordAdmission(why);
        return false;
    };
    if(masterRecordSaving)return fail("A RECORD MASTER save is in progress");
    if(masterRecordState==MasterRecordState::choosing||masterRecordState==MasterRecordState::starting
        ||masterRecordState==MasterRecordState::recording||masterRecordState==MasterRecordState::stopping)
        return fail("A RECORD MASTER take is already in progress");
    if(!generation||generation!=engine.generation()
        ||preparedGeneration.load(std::memory_order_acquire)==0)
        return fail("RECORD MASTER unavailable: audio configuration changed");
    if(!(engine.masterRecordRate()>0))
        return fail("RECORD MASTER unavailable: audio is not ready");
    const auto root=masterRecordLocalStorageRoot();
    if(root==juce::File{}||!juce::File::isAbsolutePath(root.getFullPathName()))
        return fail("RECORD MASTER failed: local take storage is unavailable");
    if(root.exists()&&!root.isDirectory())
        return fail("RECORD MASTER failed: local take storage is not a directory");
    if(!root.isDirectory()&&!root.createDirectory().wasOk())
        return fail("RECORD MASTER failed: could not create local take storage");
    juce::File takeDirectory;
    const auto stamp=juce::Time::getCurrentTime().formatted("%Y%m%d-%H%M%S");
    for(unsigned attempt=0;attempt<8&&takeDirectory==juce::File{};++attempt){
        const auto candidate=root.getChildFile(juce::String("master-")+stamp+"-"
            +juce::Uuid().toString().substring(0,12));
        if(candidate.exists())continue;
        if(candidate.createDirectory().wasOk())takeDirectory=candidate;
    }
    if(takeDirectory==juce::File{})
        return fail("RECORD MASTER failed: could not create a unique local take directory");
    const auto target=takeDirectory.getChildFile("master.wav");
    if(!beginMasterRecord(target,false,false,generation,error)){
        takeDirectory.deleteRecursively();
        return false;
    }
    masterRecordLocalTake=true;
    masterRecordLocalFinalized=false;
    masterRecordLocalDirectory=takeDirectory;
    return true;
}
bool AionProcessor::beginMasterRecordSaveChooser(juce::String& error){
    const auto fail=[&](const juce::String& why){error=why;return false;};
    if(masterRecordSaving)return fail("A RECORD MASTER save is already in progress");
    if(masterRecordState==MasterRecordState::choosing||masterRecordState==MasterRecordState::starting
        ||masterRecordState==MasterRecordState::recording||masterRecordState==MasterRecordState::stopping)
        return fail("A RECORD MASTER take is already in progress");
    if(!masterRecordCompletedLocalTake.valid){
        failMasterRecordSaveAdmission("No completed local RECORD MASTER take is available to save");
        return fail("No completed local RECORD MASTER take is available to save");
    }
    if(!ensureCompletedLocalTakeActive()){
        failMasterRecordSaveAdmission("No completed local RECORD MASTER take is available to save");
        return fail("No completed local RECORD MASTER take is available to save");
    }
    if(masterRecordOutputs.size()<3){
        failMasterRecordSaveAdmission("No completed local RECORD MASTER take is available to save");
        return fail("No completed local RECORD MASTER take is available to save");
    }
    for(const auto& output:masterRecordOutputs)
        if(output.target==juce::File{}||!output.target.existsAsFile()){
            failMasterRecordSaveAdmission("RECORD MASTER save unavailable: completed local take files are missing");
            return fail("RECORD MASTER save unavailable: completed local take files are missing");
        }
    masterRecordChooserForSave=true;
    masterRecordChooserOpen=true;
    masterRecordChooserToken.fetch_add(1,std::memory_order_acq_rel);
    masterRecordState=MasterRecordState::choosing;
    masterRecordStatus="Choose a destination to save the completed RECORD MASTER take";
    launchMasterRecordChooser(masterRecordGeneration);
    return true;
}
void AionProcessor::launchMasterRecordChooser(std::uint32_t generation){
    const auto suggested=juce::Time::getCurrentTime().formatted("master-%Y%m%d-%H%M%S.wav");
    const auto token=masterRecordChooserToken.load(std::memory_order_acquire);
    const std::weak_ptr<int> lifetime=masterRecordLifetime;
    const bool forSave=masterRecordChooserForSave;
    const auto completed=[this,lifetime,token,generation,forSave](juce::File file){
        if(lifetime.expired()||!masterRecordChooserOpen
            ||token!=masterRecordChooserToken.load(std::memory_order_acquire)
            ||masterRecordState!=MasterRecordState::choosing
            ||masterRecordChooserForSave!=forSave)return;
        if(forSave){
            completeMasterRecordSaveChooser(token,file);
            return;
        }
        if(generation!=engine.generation()){
            masterRecordChooserOpen=false;masterRecordChooser.reset();masterRecordChooserForSave=false;
            if(masterRecordCompletedLocalTake.valid)
                restoreCompletedLocalTake("RECORD MASTER cancelled: audio configuration changed; completed take kept in local storage");
            else{
                masterRecordState=MasterRecordState::failed;
                masterRecordStatus="RECORD MASTER cancelled: audio configuration changed";
            }
            return;
        }
        completeMasterRecordChooser(token,file);
    };
    try {
        if(masterRecordDestination){
            masterRecordDestination(suggested,completed);
            return;
        }
        masterRecordChooser=std::make_unique<juce::FileChooser>(
            forSave
                ?"Save completed RECORD MASTER take (confirmed destination and derived stems replace as one set)"
                :"Record performed master (unmastered WAV)",
            juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile(suggested),
            "*.wav");
        masterRecordChooser->launchAsync(
            juce::FileBrowserComponent::saveMode|juce::FileBrowserComponent::canSelectFiles
                |juce::FileBrowserComponent::warnAboutOverwriting,
            [completed](const juce::FileChooser& chooser){completed(chooser.getResult());});
    } catch(...) {
        masterRecordChooser.reset();
        masterRecordChooserOpen=false;
        masterRecordChooserForSave=false;
        if(forSave){
            masterRecordSaveOutcome=3;
            masterRecordExportPath.clear();masterRecordExportStems.clear();
            if(masterRecordCompletedLocalTake.valid){
                masterRecordState=MasterRecordState::saved;
                masterRecordLocalTake=true;masterRecordLocalFinalized=true;
                masterRecordStatus="RECORD MASTER save failed: could not open the save dialog; completed take kept in local storage";
            }else{
                masterRecordState=MasterRecordState::failed;
                masterRecordStatus="RECORD MASTER save failed: could not open the save dialog";
            }
        }else{
            masterRecordState=MasterRecordState::idle;
            rejectMasterRecordAdmission("RECORD MASTER failed: could not open the save dialog");
        }
    }
}
void AionProcessor::completeMasterRecordChooser(std::uint32_t chooserToken,const juce::File& selected){
    if(!masterRecordChooserOpen
        ||chooserToken!=masterRecordChooserToken.load(std::memory_order_acquire)
        ||masterRecordState!=MasterRecordState::choosing
        ||masterRecordChooserForSave)return;
    masterRecordChooserOpen=false;
    masterRecordChooser.reset();
    masterRecordChooserForSave=false;
    if(selected==juce::File{}||selected.getFullPathName().isEmpty()){
        if(masterRecordCompletedLocalTake.valid)
            restoreCompletedLocalTake("RECORD MASTER cancelled; completed take kept in local storage");
        else{
            clearMasterRecordOutputMetadata();
            masterRecordLocalTake=false;masterRecordLocalFinalized=false;
            masterRecordLocalDirectory=juce::File();
            masterRecordExportPath.clear();masterRecordExportStems.clear();masterRecordSaveOutcome=0;
            masterRecordFrames=0;masterRecordStartFrame=0;masterRecordCaptureRate=0;
            masterRecordLimitReached=false;
            masterRecordLoopMask=0;masterRecordLoopTrackCount=0;masterRecordLoopTracks={};
            masterRecordDroneMask=0;masterRecordDroneTrackCount=0;masterRecordDroneTracks={};
            masterRecordSamplerMask=0;masterRecordSamplerTrackCount=0;masterRecordSamplerTracks={};
            masterRecordState=MasterRecordState::cancelled;
            masterRecordStatus="RECORD MASTER cancelled";
        }
        return;
    }
    auto target=selected;
    if(!target.hasFileExtension("wav"))target=target.withFileExtension("wav");
    const auto generation=masterRecordGeneration;
    masterRecordState=MasterRecordState::idle;
    juce::String error;
    if(!beginMasterRecord(target,true,false,generation,error)){
        // beginMasterRecord owns the rejected admission state/status.
    }
}
void AionProcessor::completeMasterRecordSaveChooser(std::uint32_t chooserToken,const juce::File& selected){
    if(!masterRecordChooserOpen
        ||chooserToken!=masterRecordChooserToken.load(std::memory_order_acquire)
        ||masterRecordState!=MasterRecordState::choosing
        ||!masterRecordChooserForSave)return;
    masterRecordChooserOpen=false;
    masterRecordChooser.reset();
    masterRecordChooserForSave=false;
    masterRecordState=MasterRecordState::saved;
    if(selected==juce::File{}||selected.getFullPathName().isEmpty()){
        masterRecordSaveOutcome=4;
        masterRecordExportPath.clear();masterRecordExportStems.clear();
        if(masterRecordCompletedLocalTake.valid){
            masterRecordLocalTake=true;masterRecordLocalFinalized=true;
            masterRecordStatus="RECORD MASTER save cancelled; completed take kept in local storage";
        }else{
            masterRecordState=MasterRecordState::failed;
            masterRecordStatus="RECORD MASTER save cancelled";
        }
        return;
    }
    auto target=selected;
    if(!target.hasFileExtension("wav"))target=target.withFileExtension("wav");
    juce::String error;
    if(!beginMasterRecordSave(target,true,true,error)){
        // beginMasterRecordSave owns the rejected save state/status/outcome.
    }
}
bool AionProcessor::beginMasterRecordSave(const juce::File& destination,bool overwriteMasterAuthorized,
        bool overwriteStemsAuthorized,juce::String& error){
    const auto fail=[&](const juce::String& why){
        error=why;
        failMasterRecordSaveAdmission(why);
        return false;
    };
    if(masterRecordSaving){
        error="A RECORD MASTER save is already in progress";
        return false;
    }
    if(masterRecordState==MasterRecordState::choosing||masterRecordState==MasterRecordState::starting
        ||masterRecordState==MasterRecordState::recording||masterRecordState==MasterRecordState::stopping){
        error="A RECORD MASTER take is already in progress";
        return false;
    }
    if(!ensureCompletedLocalTakeActive())
        return fail("No completed local RECORD MASTER take is available to save");
    if(destination==juce::File{}||destination.getFileName().isEmpty()
        ||!juce::File::isAbsolutePath(destination.getFullPathName()))
        return fail("RECORD MASTER save destination must be an absolute .wav path");
    if(destination.isDirectory()||!destination.getParentDirectory().isDirectory())
        return fail("RECORD MASTER save destination folder does not exist");
    if(destination.existsAsFile()&&!overwriteMasterAuthorized)
        return fail("RECORD MASTER save destination exists; authorize overwrite");
    std::vector<MasterRecordSaveOutput> outputs;
    try {
        outputs.resize(masterRecordOutputs.size());
        for(std::size_t i=0;i<masterRecordOutputs.size();++i){
            const auto& source=masterRecordOutputs[i];
            if(source.target==juce::File{}||!source.target.existsAsFile())
                return fail("RECORD MASTER save unavailable: completed local take file is missing");
            const bool isMaster=i==masterOutput;
            juce::File target=destination;
            const char* kind="master";
            if(!isMaster){
                if(source.loopStem){kind="loop";target=masterRecordLoopStemTarget(destination,source.trackId,source.dryTap?"dry":"wet");}
                else if(source.droneStem){kind="drone";target=masterRecordDroneStemTarget(destination,source.trackId,source.dryTap?"dry":"wet");}
                else if(source.samplerStem){kind="sampler";target=masterRecordSamplerStemTarget(destination,source.trackId,source.dryTap?"dry":"wet");}
                else {kind="input";target=masterRecordStemTarget(destination,source.dryTap?"dry":"wet");}
            }
            if(target.isDirectory()||!target.getParentDirectory().isDirectory()){
                const juce::String message=isMaster?"RECORD MASTER save destination folder does not exist":
                    juce::String("RECORD MASTER save ")+kind+" stem destination folder does not exist";
                return fail(message);
            }
            if(target.exists()&&!(isMaster?overwriteMasterAuthorized:overwriteStemsAuthorized)){
                const juce::String message=isMaster?"RECORD MASTER save destination exists; authorize overwrite":
                    juce::String("RECORD MASTER save ")+kind+" stem destination exists; authorize overwrite";
                return fail(message);
            }
            auto& out=outputs[i];
            out.source=source.target;
            out.target=target;
            out.path=target.getFullPathName();
            out.label=isMaster?"master":juce::String(kind)+" stem";
            out.totalBytes=static_cast<std::uint64_t>(std::max<juce::int64>(0,source.target.getSize()));
            if(out.totalBytes==0)
                return fail("RECORD MASTER save failed: completed local take file is empty");
            out.temp=std::make_unique<juce::TemporaryFile>(target);
            if(out.temp->getFile()==juce::File{})
                return fail(isMaster?"RECORD MASTER save failed: destination is not writable":
                    juce::String("RECORD MASTER save failed: ")+kind+" stem destination is not writable");
            {
                juce::FileOutputStream probe(out.temp->getFile());
                if(!probe.openedOk())
                    return fail(isMaster?"RECORD MASTER save failed: could not open the destination":
                        juce::String("RECORD MASTER save failed: could not open the ")+kind+" stem destination");
            }
        }
        masterRecordSaveBuffer.assign(65536,0);
    } catch(...) {
        outputs.clear();
        return fail("RECORD MASTER save failed: not enough memory to prepare the save");
    }
    masterRecordSaveOutputs=std::move(outputs);
    masterRecordSaveIndex=0;
    masterRecordSaveOverwrite=overwriteMasterAuthorized;
    masterRecordSaveStemOverwrite=overwriteStemsAuthorized;
    masterRecordExportPath.clear();masterRecordExportStems.clear();
    auto saveId=++masterRecordSaveId;
    if(!saveId)saveId=++masterRecordSaveId;
    masterRecordSaveId=saveId;
    masterRecordSaveOutcome=1;
    masterRecordSaving=true;
    masterRecordState=MasterRecordState::saved;
    masterRecordStatus="Saving RECORD MASTER take to "+destination.getFileName();
    startTimer(25);
    return true;
}
void AionProcessor::failMasterRecordSave(const juce::String& status){
    for(auto& out:masterRecordSaveOutputs){
        out.output.reset();out.input.reset();out.temp.reset();
    }
    masterRecordSaveOutputs.clear();
    masterRecordSaveIndex=0;
    masterRecordSaveBuffer.clear();
    masterRecordSaving=false;
    masterRecordSaveOutcome=3;
    masterRecordExportPath.clear();masterRecordExportStems.clear();
    masterRecordState=masterRecordCompletedLocalTake.valid?
        MasterRecordState::saved:MasterRecordState::failed;
    masterRecordStatus=status;
}
void AionProcessor::cancelMasterRecordSave(){
    if(!masterRecordSaving)return;
    for(auto& out:masterRecordSaveOutputs){
        out.output.reset();out.input.reset();out.temp.reset();
    }
    masterRecordSaveOutputs.clear();
    masterRecordSaveIndex=0;
    masterRecordSaveBuffer.clear();
    masterRecordSaving=false;
    masterRecordSaveOutcome=4;
    masterRecordExportPath.clear();masterRecordExportStems.clear();
    masterRecordState=masterRecordCompletedLocalTake.valid?
        MasterRecordState::saved:MasterRecordState::failed;
    masterRecordStatus=masterRecordCompletedLocalTake.valid
        ?"RECORD MASTER save cancelled; completed take kept in local storage"
        :"RECORD MASTER save cancelled";
}
void AionProcessor::serviceMasterRecordSave(){
    if(!masterRecordSaving)return;
    if(masterRecordSaveBuffer.empty())masterRecordSaveBuffer.assign(65536,0);
    std::size_t budget=1024*1024;
    while(masterRecordSaving&&masterRecordSaveIndex<masterRecordSaveOutputs.size()&&budget>0){
        auto& out=masterRecordSaveOutputs[masterRecordSaveIndex];
        if(!out.input){
            out.input=std::make_unique<juce::FileInputStream>(out.source);
            if(!out.input->openedOk()){
                failMasterRecordSave("RECORD MASTER save failed: could not read the completed "+out.label+"; completed take kept in local storage");
                return;
            }
            const auto length=out.source.getSize();
            if(length<0){
                failMasterRecordSave("RECORD MASTER save failed: could not read the completed "+out.label+"; completed take kept in local storage");
                return;
            }
            out.totalBytes=static_cast<std::uint64_t>(length);
            out.copiedBytes=0;
        }
        if(!out.output){
            if(masterRecordSaveFailureInjection.load(std::memory_order_acquire)==1){
                masterRecordSaveFailureInjection.store(0,std::memory_order_release);
                failMasterRecordSave("RECORD MASTER save failed: could not write the "+out.label+" WAV file; completed take kept in local storage");
                return;
            }
            out.output=std::make_unique<juce::FileOutputStream>(out.temp->getFile());
            if(!out.output->openedOk()){
                failMasterRecordSave("RECORD MASTER save failed: could not open the "+out.label+" destination; completed take kept in local storage");
                return;
            }
        }
        std::size_t chunk=std::min<std::size_t>(masterRecordSaveBuffer.size(),budget);
        if(out.totalBytes>out.copiedBytes)
            chunk=static_cast<std::size_t>(std::min<std::uint64_t>(chunk,out.totalBytes-out.copiedBytes));
        if(!chunk||out.copiedBytes>=out.totalBytes){
            out.output->flush();
            if(!out.output->getStatus().wasOk()){
                failMasterRecordSave("RECORD MASTER save failed: could not write the "+out.label+" WAV file; completed take kept in local storage");
                return;
            }
            out.output.reset();out.input.reset();++masterRecordSaveIndex;continue;
        }
        const auto read=out.input->read(masterRecordSaveBuffer.data(),static_cast<int>(chunk));
        if(read<0){
            failMasterRecordSave("RECORD MASTER save failed: could not read the completed "+out.label+"; completed take kept in local storage");
            return;
        }
        if(read==0){
            if(out.copiedBytes!=out.totalBytes){
                failMasterRecordSave("RECORD MASTER save failed: completed local take changed during save; completed take kept in local storage");
                return;
            }
            out.output->flush();
            if(!out.output->getStatus().wasOk()){
                failMasterRecordSave("RECORD MASTER save failed: could not write the "+out.label+" WAV file; completed take kept in local storage");
                return;
            }
            out.output.reset();out.input.reset();++masterRecordSaveIndex;continue;
        }
        if(!out.output->write(masterRecordSaveBuffer.data(),static_cast<std::size_t>(read))){
            failMasterRecordSave("RECORD MASTER save failed: could not write the "+out.label+" WAV file; completed take kept in local storage");
            return;
        }
        out.copiedBytes+=static_cast<std::uint64_t>(read);
        budget=budget>static_cast<std::size_t>(read)?budget-static_cast<std::size_t>(read):0;
    }
    if(masterRecordSaving&&masterRecordSaveIndex>=masterRecordSaveOutputs.size())
        publishMasterRecordSave();
}
void AionProcessor::publishMasterRecordSave(){
    if(!masterRecordSaving)return;
    if(masterRecordSaveOutputs.empty()){
        failMasterRecordSave("RECORD MASTER save failed: recording storage is unavailable; completed take kept in local storage");
        return;
    }
    const auto count=masterRecordSaveOutputs.size();
    const auto overwriteAllowed=[&](std::size_t i){return i==masterOutput?masterRecordSaveOverwrite:masterRecordSaveStemOverwrite;};
    for(std::size_t i=0;i<count;++i){
        const auto& out=masterRecordSaveOutputs[i];
        if(out.temp==nullptr||out.temp->getFile()==juce::File{}){
            failMasterRecordSave("RECORD MASTER save failed: temporary destination is unavailable; completed take kept in local storage");
            return;
        }
        if(out.target.isDirectory()||(out.target.exists()&&!overwriteAllowed(i))){
            failMasterRecordSave(i==masterOutput?
                "RECORD MASTER save failed: destination appeared during save; completed take kept in local storage":
                "RECORD MASTER save failed: "+out.label+" destination appeared during save; completed take kept in local storage");
            return;
        }
    }
    std::vector<juce::File> backups(count);
    std::vector<char> backedUp(count,0),published(count,0);
    const auto rollback=[&]{
        for(std::size_t i=0;i<count;++i)if(published[i]){
            (void)masterRecordSaveOutputs[i].target.deleteFile();published[i]=0;
        }
        for(std::size_t i=0;i<count;++i)if(backedUp[i]){
            (void)backups[i].moveFileTo(masterRecordSaveOutputs[i].target);backedUp[i]=0;
        }
    };
    for(std::size_t i=0;i<count;++i){
        auto& target=masterRecordSaveOutputs[i].target;
        if(!target.existsAsFile())continue;
        if(!overwriteAllowed(i)){
            rollback();
            failMasterRecordSave(i==masterOutput?
                "RECORD MASTER save failed: destination appeared during save; completed take kept in local storage":
                "RECORD MASTER save failed: "+masterRecordSaveOutputs[i].label+" destination appeared during save; completed take kept in local storage");
            return;
        }
        backups[i]=target.getSiblingFile(target.getFileName()+".aion-backup-"+juce::Uuid().toString());
        if(!target.moveFileTo(backups[i])){
            rollback();
            failMasterRecordSave("RECORD MASTER save failed: could not publish the WAV file; completed take kept in local storage");
            return;
        }
        backedUp[i]=1;
    }
    for(std::size_t i=0;i<count;++i){
        auto& out=masterRecordSaveOutputs[i];
        if(masterRecordSaveFailureInjection.load(std::memory_order_acquire)==2&&i==masterOutput){
            masterRecordSaveFailureInjection.store(0,std::memory_order_release);
            rollback();
            failMasterRecordSave("RECORD MASTER save failed: could not publish the master WAV file; completed take kept in local storage");
            return;
        }
        if(!out.temp->overwriteTargetFileWithTemporary()){
            rollback();
            failMasterRecordSave("RECORD MASTER save failed: could not publish the "+out.label+" WAV file; completed take kept in local storage");
            return;
        }
        published[i]=1;
        out.temp.reset();
    }
    juce::String cleanupFailures;
    const bool injectBackupCleanup=masterRecordSaveFailureInjection.load(
        std::memory_order_acquire)==3;
    if(injectBackupCleanup)masterRecordSaveFailureInjection.store(0,std::memory_order_release);
    if(!cleanupStagedBackups(std::span<juce::File>(backups),std::span<char>(backedUp),
            injectBackupCleanup,cleanupFailures)&&cleanupFailures.isEmpty())
        cleanupFailures="backup cleanup state is inconsistent";
    masterRecordExportPath=masterRecordSaveOutputs[0].target.getFullPathName();
    masterRecordExportStems.clear();
    for(std::size_t i=1;i<masterRecordOutputs.size()&&i<masterRecordSaveOutputs.size();++i)
        appendMasterRecordStem(masterRecordExportStems,masterRecordOutputs[i],i,masterRecordSaveOutputs[i].path);
    const auto destinationName=masterRecordSaveOutputs[0].target.getFileName();
    juce::String status=juce::String("RECORD MASTER saved to ")+destinationName
        +" (unmastered master + input 0 DRY/WET stems";
    if(masterRecordLoopTrackCount)status+=juce::String(" + ")+juce::String(static_cast<int>(masterRecordLoopTrackCount))
        +" loop track DRY/WET stem pairs";
    if(masterRecordDroneTrackCount)status+=juce::String(" + ")+juce::String(static_cast<int>(masterRecordDroneTrackCount))
        +" drone DRY/WET stem pairs";
    if(masterRecordSamplerTrackCount)status+=juce::String(" + ")+juce::String(static_cast<int>(masterRecordSamplerTrackCount))
        +" sampler DRY/WET stem pairs";
    status+="; completed take kept in local storage)";
    if(cleanupFailures.isNotEmpty())
        status+="; backup cleanup recovery required: could not remove staged backup file(s): "
            +cleanupFailures;
    masterRecordSaveOutputs.clear();
    masterRecordSaveIndex=0;
    masterRecordSaveBuffer.clear();
    masterRecordSaving=false;
    masterRecordSaveOutcome=2;
    masterRecordState=MasterRecordState::saved;
    masterRecordStatus=status;
}
bool AionProcessor::beginMasterRecord(const juce::File& target,bool overwriteAuthorized,
        bool overwriteStemsAuthorized,std::uint32_t generation,juce::String& error){
    bool enginePrepared=false;
    const auto discardPrepared=[this]{
        engine.discardPreparedMasterRecordLoopStems();
        engine.discardPreparedMasterRecordDroneStems();
        engine.discardPreparedMasterRecordSamplerStems();
    };
    const auto fail=[&](const juce::String& why){
        if(enginePrepared){
            discardPrepared();
            enginePrepared=false;
        }
        error=why;
        rejectMasterRecordAdmission(why);
        return false;
    };
    if(masterRecordSaving)return fail("A RECORD MASTER save is in progress");
    if(masterRecordState==MasterRecordState::choosing||masterRecordState==MasterRecordState::starting
        ||masterRecordState==MasterRecordState::recording||masterRecordState==MasterRecordState::stopping)
        return fail("A RECORD MASTER take is already in progress");
    if(!generation||generation!=engine.generation()
        ||preparedGeneration.load(std::memory_order_acquire)==0)
        return fail("RECORD MASTER unavailable: audio configuration changed");
    if(target==juce::File{}||target.getFileName().isEmpty()
        ||!juce::File::isAbsolutePath(target.getFullPathName()))
        return fail("RECORD MASTER destination must be an absolute .wav path");
    if(target.isDirectory()||!target.getParentDirectory().isDirectory())
        return fail("RECORD MASTER destination folder does not exist");
    if(target.existsAsFile()&&!overwriteAuthorized)
        return fail("RECORD MASTER destination exists; authorize overwrite");
    // EXP ALL loop/drone/sampler slices: capture only committed loop tracks,
    // active committed drone tracks and active committed native sampler tracks
    // at admission. Loop dry/wet taps ignore loop fader/pan/mute/solo; drone
    // dry/wet reuse the existing native per-drone pre-FX/post-FX bus taps (their
    // existing pre-FX volume/pan/mute controls remain part of that bus); sampler
    // dry/wet reuse the existing native sampler voice pass with its documented
    // pre-gain/pan/mute/solo source-bus tap policy.
    aion::LoopTrackMask loopMask=0;
    std::array<unsigned,aion::loopTrackMaskCount> loopTracks{};
    unsigned loopTrackCount=0;
    aion::DroneStemMask droneMask=0;
    std::array<unsigned,aion::droneCapacity> droneTracks{};
    unsigned droneTrackCount=0;
    aion::SamplerStemMask samplerMask=0;
    std::array<unsigned,aion::samplerCapacity> samplerTracks{};
    unsigned samplerTrackCount=0;
    {
        std::lock_guard guard(midiSettingsMutex);
        aion::EngineView view{};
        for(unsigned n=0;n<8&&engine.popView(view);++n)latest=view;
        if(latest.generation==engine.generation()){
            for(unsigned track=0;track<aion::LoopBank::trackCount;++track){
                const auto& loop=latest.tracks[track];
                if(!audibleCommittedLoopForMasterStem(loop))continue;
                loopMask|=aion::singleLoopTrack(track);
                loopTracks[loopTrackCount++]=track;
            }
        }
        for(unsigned id=0;id<droneSession.count&&id<aion::droneCapacity;++id){
            if(!activeDroneForMasterStem(droneSession.drones[id].render))continue;
            droneMask|=(aion::DroneStemMask{1}<<id);
            droneTracks[droneTrackCount++]=id;
        }
        for(unsigned id=0;id<aion::samplerCapacity;++id){
            if(!activeSamplerForMasterStem(samplerSession.samplers[id].playing,
                    engine.samplerBank().hasAdoptedClip(id)))continue;
            samplerMask|=(aion::SamplerStemMask{1}<<id);
            samplerTracks[samplerTrackCount++]=id;
        }
    }
    const std::size_t loopStart=3;
    const std::size_t droneStart=loopStart+static_cast<std::size_t>(loopTrackCount)*2;
    const std::size_t samplerStart=droneStart+static_cast<std::size_t>(droneTrackCount)*2;
    std::vector<juce::File> targets;
    targets.reserve(samplerStart+static_cast<std::size_t>(samplerTrackCount)*2);
    targets.push_back(target);
    targets.push_back(masterRecordStemTarget(target,"dry"));
    targets.push_back(masterRecordStemTarget(target,"wet"));
    for(unsigned n=0;n<loopTrackCount;++n){
        targets.push_back(masterRecordLoopStemTarget(target,loopTracks[n],"dry"));
        targets.push_back(masterRecordLoopStemTarget(target,loopTracks[n],"wet"));
    }
    for(unsigned n=0;n<droneTrackCount;++n){
        targets.push_back(masterRecordDroneStemTarget(target,droneTracks[n],"dry"));
        targets.push_back(masterRecordDroneStemTarget(target,droneTracks[n],"wet"));
    }
    for(unsigned n=0;n<samplerTrackCount;++n){
        targets.push_back(masterRecordSamplerStemTarget(target,samplerTracks[n],"dry"));
        targets.push_back(masterRecordSamplerStemTarget(target,samplerTracks[n],"wet"));
    }
    for(std::size_t i=1;i<targets.size();++i){
        const bool loopStem=i>=loopStart&&i<droneStart;
        const bool droneStem=i>=droneStart&&i<samplerStart;
        const bool samplerStem=i>=samplerStart;
        const char* kind=samplerStem?"sampler":(droneStem?"drone":(loopStem?"loop":"input"));
        if(targets[i].isDirectory()||!targets[i].getParentDirectory().isDirectory()){
            const juce::String message=juce::String("RECORD MASTER ")+kind+" stem destination folder does not exist";
            return fail(message);
        }
        if(targets[i].exists()&&!overwriteStemsAuthorized){
            const juce::String message=juce::String("RECORD MASTER ")+kind+" stem destination exists; authorize overwrite";
            return fail(message);
        }
    }
    const auto rate=engine.masterRecordRate();
    if(!(rate>0)||!std::isfinite(rate))
        return fail("RECORD MASTER unavailable: audio is not ready");
    masterRecordLocalTake=false;
    masterRecordLocalFinalized=false;
    masterRecordLocalDirectory=juce::File();
    masterRecordExportPath.clear();
    masterRecordExportStems.clear();
    masterRecordSaveOutcome=0;
    try {
        enginePrepared=true;
        if(loopMask&&!engine.prepareMasterRecordLoopStems(loopMask))
            return fail("RECORD MASTER unavailable: previous loop stem audio is still stopping");
        if(droneMask&&!engine.prepareMasterRecordDroneStems(droneMask))
            return fail("RECORD MASTER unavailable: previous drone stem audio is still stopping");
        if(samplerMask&&!engine.prepareMasterRecordSamplerStems(samplerMask))
            return fail("RECORD MASTER unavailable: previous sampler stem audio is still stopping");
        masterRecordOutputs.resize(targets.size());
        masterRecordChunkLeft.resize(targets.size());
        masterRecordChunkRight.resize(targets.size());
        for(std::size_t i=0;i<masterRecordOutputs.size();++i){
            auto& output=masterRecordOutputs[i];
            const bool loopStem=i>=loopStart&&i<droneStart;
            const bool droneStem=i>=droneStart&&i<samplerStart;
            const bool samplerStem=i>=samplerStart;
            const std::size_t stemIndex=loopStem?i-loopStart:(droneStem?i-droneStart:(samplerStem?i-samplerStart:0));
            output.writer.reset();output.temp.reset();
            output.target=juce::File{};output.path.clear();
            output.loopStem=loopStem;
            output.droneStem=droneStem;
            output.samplerStem=samplerStem;
            output.dryTap=(loopStem||droneStem||samplerStem)?(stemIndex%2==0):(i==inputDryOutput);
            output.trackId=loopStem?loopTracks[stemIndex/2]:(droneStem?droneTracks[stemIndex/2]:
                (samplerStem?samplerTracks[stemIndex/2]:0));
            output.target=targets[i];
            output.path=targets[i].getFullPathName();
            output.temp=std::make_unique<juce::TemporaryFile>(targets[i]);
            if(output.temp->getFile()==juce::File{}){
                const char* kind=samplerStem?"sampler":(droneStem?"drone":(loopStem?"loop":"input"));
                const juce::String message=i==masterOutput?"RECORD MASTER failed: destination is not writable":
                    juce::String("RECORD MASTER failed: ")+kind+" stem destination is not writable";
                return fail(message);
            }
            output.writer=std::make_unique<aion::WavFloat32StreamWriter>();
            if(!output.writer->open(output.temp->getFile().getFullPathName().toStdString(),rate)){
                const char* kind=samplerStem?"sampler":(droneStem?"drone":(loopStem?"loop":"input"));
                const juce::String message=i==masterOutput?"RECORD MASTER failed: could not open the destination":
                    juce::String("RECORD MASTER failed: could not open the ")+kind+" stem destination";
                return fail(message);
            }
            masterRecordChunkLeft[i].assign(16384,0.0f);
            masterRecordChunkRight[i].assign(16384,0.0f);
        }
        auto token=++masterRecordToken;
        if(!token)token=++masterRecordToken;
        engine.discardMasterRecord();
        if(!engine.startMasterRecord(token,loopMask,droneMask,samplerMask))
            return fail("RECORD MASTER unavailable: audio start queue is full");
        masterRecordToken=token;
        masterRecordGeneration=generation;
        masterRecordOverwrite=overwriteAuthorized;
        masterRecordStemOverwrite=overwriteStemsAuthorized;
        masterRecordLoopMask=loopMask;
        masterRecordLoopTracks=loopTracks;
        masterRecordLoopTrackCount=loopTrackCount;
        masterRecordDroneMask=droneMask;
        masterRecordDroneTracks=droneTracks;
        masterRecordDroneTrackCount=droneTrackCount;
        masterRecordSamplerMask=samplerMask;
        masterRecordSamplerTracks=samplerTracks;
        masterRecordSamplerTrackCount=samplerTrackCount;
        masterRecordFrames=0;
        masterRecordStartFrame=0;
        masterRecordCaptureRate=rate;
        masterRecordAudioStopped=false;
        masterRecordLimitReached=false;
        masterRecordCancelRequested=false;
        masterRecordState=MasterRecordState::starting;
        masterRecordStatus="Starting RECORD MASTER: "+target.getFileName()
            +(loopTrackCount?juce::String(" + ")+juce::String(static_cast<int>(loopTrackCount))
                +" loop track DRY/WET stem pairs":"")
            +(droneTrackCount?juce::String(" + ")+juce::String(static_cast<int>(droneTrackCount))
                +" drone DRY/WET stem pairs":"")
            +(samplerTrackCount?juce::String(" + ")+juce::String(static_cast<int>(samplerTrackCount))
                +" sampler DRY/WET stem pairs":"");
        startTimer(25);
        return true;
    } catch(...) {
        return fail("RECORD MASTER failed: not enough memory to prepare the recording");
    }
}
bool AionProcessor::stopMasterRecord(juce::String& error){
    if(masterRecordState==MasterRecordState::recording||masterRecordState==MasterRecordState::starting){
        if(!engine.stopMasterRecord(masterRecordToken)){
            error="RECORD MASTER stop was refused: audio stop queue is full";
            return false;
        }
        masterRecordState=MasterRecordState::stopping;
        masterRecordStatus="Stopping RECORD MASTER";
        startTimer(25);
        return true;
    }
    if(masterRecordState==MasterRecordState::stopping)return true;
    error="No RECORD MASTER take is active";
    return false;
}
void AionProcessor::abortMasterRecord(const juce::String& status,bool userCancel){
    if(masterRecordToken)engine.cancelMasterRecord(masterRecordToken);
    masterRecordCancelRequested=true;
    engine.discardPreparedMasterRecordLoopStems();
    engine.discardPreparedMasterRecordDroneStems();
    engine.discardPreparedMasterRecordSamplerStems();
    engine.retireMasterRecordStems(masterRecordToken);
    discardMasterRecordOutputs();
    const bool cleanupLocal=masterRecordLocalTake&&!masterRecordLocalFinalized;
    if(cleanupLocal&&masterRecordLocalDirectory!=juce::File{})
        masterRecordLocalDirectory.deleteRecursively();
    masterRecordLocalTake=false;
    masterRecordLocalFinalized=false;
    masterRecordLocalDirectory=juce::File();
    masterRecordChooserOpen=false;
    masterRecordChooserForSave=false;
    masterRecordAudioStopped=true;
    if(masterRecordCompletedLocalTake.valid){
        restoreCompletedLocalTake(status+"; completed take kept in local storage");
        return;
    }
    clearMasterRecordOutputMetadata();
    masterRecordExportPath.clear();masterRecordExportStems.clear();
    masterRecordSaveOutcome=0;
    masterRecordFrames=0;masterRecordStartFrame=0;masterRecordCaptureRate=0;
    masterRecordLimitReached=false;
    masterRecordLoopMask=0;masterRecordLoopTrackCount=0;masterRecordLoopTracks={};
    masterRecordDroneMask=0;masterRecordDroneTrackCount=0;masterRecordDroneTracks={};
    masterRecordSamplerMask=0;masterRecordSamplerTrackCount=0;masterRecordSamplerTracks={};
    masterRecordOverwrite=false;masterRecordStemOverwrite=false;
    masterRecordState=userCancel?MasterRecordState::cancelled:MasterRecordState::failed;
    masterRecordStatus=status;
}
void AionProcessor::cancelMasterRecord(bool userCancel){
    if(masterRecordSaving){cancelMasterRecordSave();return;}
    if(masterRecordState==MasterRecordState::choosing){cancelMasterRecordChooser();return;}
    if(masterRecordState!=MasterRecordState::starting&&masterRecordState!=MasterRecordState::recording
        &&masterRecordState!=MasterRecordState::stopping)return;
    abortMasterRecord(userCancel?"RECORD MASTER cancelled":"RECORD MASTER failed: stopped",userCancel);
}
bool AionProcessor::drainMasterRecordWriter(){
    if(!masterRecordOutputs[masterOutput].writer||masterRecordChunkLeft[masterOutput].empty())return false;
    if(masterRecordFailureInjection.load(std::memory_order_acquire)==1){
        masterRecordFailureInjection.store(0,std::memory_order_release);
        return false;
    }
    if(masterRecordFailureInjection.load(std::memory_order_acquire)==4){
        masterRecordFailureInjection.store(0,std::memory_order_release);
        return false;
    }
    std::array<float*,aion::loopTrackMaskCount> loopDryLeft{},loopDryRight{},
        loopWetLeft{},loopWetRight{};
    const auto loopSlots=masterRecordLoopTrackCount;
    const auto droneStart=3+static_cast<std::size_t>(loopSlots)*2;
    if(loopSlots&&masterRecordOutputs.size()<droneStart)return false;
    for(unsigned slot=0;slot<loopSlots;++slot){
        const auto dryIndex=3+static_cast<std::size_t>(slot)*2,wetIndex=dryIndex+1;
        loopDryLeft[slot]=masterRecordChunkLeft[dryIndex].data();
        loopDryRight[slot]=masterRecordChunkRight[dryIndex].data();
        loopWetLeft[slot]=masterRecordChunkLeft[wetIndex].data();
        loopWetRight[slot]=masterRecordChunkRight[wetIndex].data();
    }
    std::array<float*,aion::droneStemTrackCapacity> droneDryLeft{},droneDryRight{},
        droneWetLeft{},droneWetRight{};
    const auto droneSlots=masterRecordDroneTrackCount;
    if(droneSlots&&masterRecordOutputs.size()<droneStart+static_cast<std::size_t>(droneSlots)*2)return false;
    for(unsigned slot=0;slot<droneSlots;++slot){
        const auto dryIndex=droneStart+static_cast<std::size_t>(slot)*2,wetIndex=dryIndex+1;
        droneDryLeft[slot]=masterRecordChunkLeft[dryIndex].data();
        droneDryRight[slot]=masterRecordChunkRight[dryIndex].data();
        droneWetLeft[slot]=masterRecordChunkLeft[wetIndex].data();
        droneWetRight[slot]=masterRecordChunkRight[wetIndex].data();
    }
    const auto samplerStart=droneStart+static_cast<std::size_t>(droneSlots)*2;
    if(masterRecordOutputs.size()<samplerStart)return false;
    std::array<float*,aion::samplerStemTrackCapacity> samplerDryLeft{},samplerDryRight{},
        samplerWetLeft{},samplerWetRight{};
    const auto samplerSlots=masterRecordSamplerTrackCount;
    if(samplerSlots&&masterRecordOutputs.size()<samplerStart+static_cast<std::size_t>(samplerSlots)*2)return false;
    for(unsigned slot=0;slot<samplerSlots;++slot){
        const auto dryIndex=samplerStart+static_cast<std::size_t>(slot)*2,wetIndex=dryIndex+1;
        samplerDryLeft[slot]=masterRecordChunkLeft[dryIndex].data();
        samplerDryRight[slot]=masterRecordChunkRight[dryIndex].data();
        samplerWetLeft[slot]=masterRecordChunkLeft[wetIndex].data();
        samplerWetRight[slot]=masterRecordChunkRight[wetIndex].data();
    }
    for(;;){
        auto available=engine.availableMasterRecord();
        if(!available)return true;
        unsigned frames=0;
        if(!engine.drainMasterRecordWithAllStems(
                masterRecordChunkLeft[masterOutput].data(),masterRecordChunkRight[masterOutput].data(),
                masterRecordChunkLeft[inputDryOutput].data(),masterRecordChunkRight[inputDryOutput].data(),
                masterRecordChunkLeft[inputWetOutput].data(),masterRecordChunkRight[inputWetOutput].data(),
                loopDryLeft.data(),loopDryRight.data(),loopWetLeft.data(),loopWetRight.data(),
                loopSlots,
                droneDryLeft.data(),droneDryRight.data(),droneWetLeft.data(),droneWetRight.data(),
                droneSlots,
                samplerDryLeft.data(),samplerDryRight.data(),samplerWetLeft.data(),samplerWetRight.data(),
                samplerSlots,
                static_cast<unsigned>(masterRecordChunkLeft[masterOutput].size()),frames)||!frames)return true;
        for(std::size_t i=0;i<masterRecordOutputs.size();++i){
            if(!masterRecordOutputs[i].writer->append(masterRecordChunkLeft[i].data(),
                    masterRecordChunkRight[i].data(),frames))return false;
        }
        masterRecordFrames=masterRecordOutputs[masterOutput].writer->framesWritten();
    }
}
void AionProcessor::finishMasterRecordWriter(){
    for(const auto& output:masterRecordOutputs)
        if(!output.writer||!output.temp){abortMasterRecord("RECORD MASTER failed: recording storage is unavailable");return;}
    if(masterRecordFrames==0){abortMasterRecord("RECORD MASTER failed: no audio was captured");return;}
    for(std::size_t i=0;i<masterRecordOutputs.size();++i){
        if(masterRecordOutputs[i].writer->framesWritten()!=masterRecordFrames){
            const auto& output=masterRecordOutputs[i];
            abortMasterRecord(output.loopStem
                ?"RECORD MASTER failed: loop stem frame count mismatch":
                output.droneStem?"RECORD MASTER failed: drone stem frame count mismatch":
                output.samplerStem?"RECORD MASTER failed: sampler stem frame count mismatch":
                "RECORD MASTER failed: input stem frame count mismatch");
            return;
        }
    }
    if(masterRecordFailureInjection.load(std::memory_order_acquire)==2){
        masterRecordFailureInjection.store(0,std::memory_order_release);
        abortMasterRecord("RECORD MASTER failed: could not finalize the WAV header");
        return;
    }
    if(masterRecordFailureInjection.load(std::memory_order_acquire)==3){
        masterRecordFailureInjection.store(0,std::memory_order_release);
        (void)masterRecordOutputs[masterOutput].target.create();
    }
    if(masterRecordFailureInjection.load(std::memory_order_acquire)==5){
        masterRecordFailureInjection.store(0,std::memory_order_release);
        abortMasterRecord("RECORD MASTER failed: could not finalize the input stem WAV header");
        return;
    }
    if(masterRecordFailureInjection.load(std::memory_order_acquire)==7){
        masterRecordFailureInjection.store(0,std::memory_order_release);
        abortMasterRecord("RECORD MASTER failed: could not finalize the loop stem WAV header");
        return;
    }
    if(masterRecordFailureInjection.load(std::memory_order_acquire)==9){
        masterRecordFailureInjection.store(0,std::memory_order_release);
        abortMasterRecord("RECORD MASTER failed: could not finalize the drone stem WAV header");
        return;
    }
    if(masterRecordFailureInjection.load(std::memory_order_acquire)==11){
        masterRecordFailureInjection.store(0,std::memory_order_release);
        abortMasterRecord("RECORD MASTER failed: could not finalize the sampler stem WAV header");
        return;
    }
    const auto overwriteAllowed=[&](std::size_t i){
        return i==masterOutput?masterRecordOverwrite:masterRecordStemOverwrite;
    };
    for(std::size_t i=0;i<masterRecordOutputs.size();++i){
        const auto& target=masterRecordOutputs[i].target;
        if(target.isDirectory()||(target.exists()&&!overwriteAllowed(i))){
            const auto& output=masterRecordOutputs[i];
            abortMasterRecord(i==masterOutput?"RECORD MASTER failed: destination appeared during recording":
                output.loopStem?"RECORD MASTER failed: loop stem destination appeared during recording":
                output.droneStem?"RECORD MASTER failed: drone stem destination appeared during recording":
                output.samplerStem?"RECORD MASTER failed: sampler stem destination appeared during recording":
                "RECORD MASTER failed: input stem destination appeared during recording");
            return;
        }
    }
    for(std::size_t i=0;i<masterRecordOutputs.size();++i){
        if(!masterRecordOutputs[i].writer->finalize()){
            const auto& output=masterRecordOutputs[i];
            abortMasterRecord(i==masterOutput?"RECORD MASTER failed: could not write the WAV file":
                output.loopStem?"RECORD MASTER failed: could not write the loop stem WAV file":
                output.droneStem?"RECORD MASTER failed: could not write the drone stem WAV file":
                output.samplerStem?"RECORD MASTER failed: could not write the sampler stem WAV file":
                "RECORD MASTER failed: could not write the input stem WAV file");
            return;
        }
        masterRecordOutputs[i].writer->close();
    }
    // Publish the complete master + input 0 + loop/drone stem set. Existing
    // authorized destinations are moved aside first so a failure restores the
    // previous set and removes this take instead of leaving partial destinations.
    std::vector<juce::File> backups(masterRecordOutputs.size());
    std::vector<char> backedUp(masterRecordOutputs.size(),0),published(masterRecordOutputs.size(),0);
    const auto rollback=[&]{
        for(std::size_t i=0;i<masterRecordOutputs.size();++i){
            if(published[i])(void)masterRecordOutputs[i].target.deleteFile();
            if(backedUp[i])(void)backups[i].moveFileTo(masterRecordOutputs[i].target);
        }
    };
    for(std::size_t i=0;i<masterRecordOutputs.size();++i){
        auto& target=masterRecordOutputs[i].target;
        if(!target.existsAsFile())continue;
        if(!overwriteAllowed(i)){
            rollback();
            const auto& output=masterRecordOutputs[i];
            abortMasterRecord(i==masterOutput?"RECORD MASTER failed: destination appeared during recording":
                output.loopStem?"RECORD MASTER failed: loop stem destination appeared during recording":
                output.droneStem?"RECORD MASTER failed: drone stem destination appeared during recording":
                output.samplerStem?"RECORD MASTER failed: sampler stem destination appeared during recording":
                "RECORD MASTER failed: input stem destination appeared during recording");
            return;
        }
        backups[i]=target.getSiblingFile(target.getFileName()+".aion-backup-"+juce::Uuid().toString());
        if(!target.moveFileTo(backups[i])){
            rollback();
            abortMasterRecord("RECORD MASTER failed: could not publish the WAV file");
            return;
        }
        backedUp[i]=1;
    }
    for(std::size_t i=0;i<masterRecordOutputs.size();++i){
        auto& output=masterRecordOutputs[i];
        if(masterRecordFailureInjection.load(std::memory_order_acquire)==6&&i==inputDryOutput){
            masterRecordFailureInjection.store(0,std::memory_order_release);
            rollback();
            abortMasterRecord("RECORD MASTER failed: could not publish the input stem WAV file");
            return;
        }
        if(masterRecordFailureInjection.load(std::memory_order_acquire)==8&&i==3
            &&output.loopStem){
            masterRecordFailureInjection.store(0,std::memory_order_release);
            rollback();
            abortMasterRecord("RECORD MASTER failed: could not publish the loop stem WAV file");
            return;
        }
        if(masterRecordFailureInjection.load(std::memory_order_acquire)==10&&output.droneStem
            &&output.dryTap){
            masterRecordFailureInjection.store(0,std::memory_order_release);
            rollback();
            abortMasterRecord("RECORD MASTER failed: could not publish the drone stem WAV file");
            return;
        }
        if(masterRecordFailureInjection.load(std::memory_order_acquire)==12&&output.samplerStem
            &&output.dryTap){
            masterRecordFailureInjection.store(0,std::memory_order_release);
            rollback();
            abortMasterRecord("RECORD MASTER failed: could not publish the sampler stem WAV file");
            return;
        }
        if(!output.temp->overwriteTargetFileWithTemporary()){
            rollback();
            abortMasterRecord(i==masterOutput?"RECORD MASTER failed: could not publish the WAV file":
                output.loopStem?"RECORD MASTER failed: could not publish the loop stem WAV file":
                output.droneStem?"RECORD MASTER failed: could not publish the drone stem WAV file":
                output.samplerStem?"RECORD MASTER failed: could not publish the sampler stem WAV file":
                "RECORD MASTER failed: could not publish the input stem WAV file");
            return;
        }
        published[i]=1;
        output.temp.reset();
    }
    juce::String cleanupFailures;
    const bool injectBackupCleanup=masterRecordFailureInjection.load(
        std::memory_order_acquire)==13;
    if(injectBackupCleanup)masterRecordFailureInjection.store(0,std::memory_order_release);
    if(!cleanupStagedBackups(std::span<juce::File>(backups),std::span<char>(backedUp),
            injectBackupCleanup,cleanupFailures)&&cleanupFailures.isEmpty())
        cleanupFailures="backup cleanup state is inconsistent";
    if(masterRecordLocalTake)masterRecordLocalFinalized=true;
    discardMasterRecordOutputs();
    engine.retireMasterRecordStems(masterRecordToken);
    masterRecordState=MasterRecordState::saved;
    const juce::String stemSummary=juce::String(" + input 0 DRY/WET stems")
        +(masterRecordLoopTrackCount?juce::String(" + ")+juce::String(static_cast<int>(masterRecordLoopTrackCount))
            +" loop track DRY/WET stem pairs":"")
        +(masterRecordDroneTrackCount?juce::String(" + ")+juce::String(static_cast<int>(masterRecordDroneTrackCount))
            +" drone DRY/WET stem pairs":"")
        +(masterRecordSamplerTrackCount?juce::String(" + ")+juce::String(static_cast<int>(masterRecordSamplerTrackCount))
            +" sampler DRY/WET stem pairs":"");
    const juce::String cleanupWarning=cleanupFailures.isNotEmpty()
        ?"; backup cleanup recovery required: could not remove staged backup file(s): "
            +cleanupFailures
        :juce::String();
    if(masterRecordLocalTake){
        masterRecordStatus=(masterRecordLimitReached?
            "RECORD MASTER saved locally (unmastered, take length limit reached): ":
            "RECORD MASTER saved locally (unmastered): ")
            +masterRecordOutputs[masterOutput].path+stemSummary
            +"; completed take kept in local storage (save/export to choose a destination)"
            +cleanupWarning;
    }else{
        masterRecordStatus=(masterRecordLimitReached?"RECORD MASTER saved (unmastered, take length limit reached): ":
            "RECORD MASTER saved (unmastered): ")+masterRecordOutputs[masterOutput].target.getFileName()
            +stemSummary+cleanupWarning;
    }
    if(masterRecordLocalTake)storeCompletedLocalTake();
    masterRecordCancelRequested=false;
}
void AionProcessor::serviceMasterRecord(){
    // Prepare/release may run on a host/device thread. They publish only
    // lock-free terminal requests; this message owner performs all chooser,
    // take and save cleanup so message-owned storage is never mutated there.
    if(masterRecordPrepareRequested.exchange(false,std::memory_order_acq_rel)){
        if(masterRecordSaving){
            cancelMasterRecordSave();
            masterRecordStatus="RECORD MASTER save cancelled: audio configuration changed; completed take kept in local storage";
        }
        if(masterRecordState==MasterRecordState::choosing)cancelMasterRecordChooser();
        if(masterRecordState==MasterRecordState::starting||masterRecordState==MasterRecordState::recording
            ||masterRecordState==MasterRecordState::stopping)
            abortMasterRecord("RECORD MASTER cancelled: audio configuration changed",true);
    }
    // A device release is a terminal request owned by this message timer. It
    // retires an unchosen dialog without starting a replacement take and aborts
    // an active take by discarding its un-finalized temporary file.
    if(masterRecordReleaseRequested.exchange(false,std::memory_order_acq_rel)){
        if(masterRecordSaving){
            cancelMasterRecordSave();
            masterRecordStatus="RECORD MASTER save cancelled: audio device released; completed take kept in local storage";
        }
        if(masterRecordState==MasterRecordState::choosing)cancelMasterRecordChooser();
        if(masterRecordState==MasterRecordState::starting||masterRecordState==MasterRecordState::recording
            ||masterRecordState==MasterRecordState::stopping)
            abortMasterRecord("RECORD MASTER cancelled: audio device released",true);
    }
    aion::MasterRecordEvent event{};
    while(engine.popMasterRecordEvent(event)){
        engine.noteMasterRecordEvent(event);
        if(event.token!=masterRecordToken){
            if(event.token)engine.cancelMasterRecord(event.token);
            continue;
        }
        switch(event.kind){
            case aion::MasterRecordEventKind::started:
                if(masterRecordState==MasterRecordState::starting){
                    masterRecordState=MasterRecordState::recording;
                    masterRecordStartFrame=event.frame;
                    masterRecordStatus="RECORD MASTER recording (unmastered master + input 0 DRY/WET stems"
                        +(masterRecordLoopTrackCount?juce::String(" + ")+juce::String(static_cast<int>(masterRecordLoopTrackCount))
                            +" loop track DRY/WET stem pairs":"")
                        +(masterRecordDroneTrackCount?juce::String(" + ")+juce::String(static_cast<int>(masterRecordDroneTrackCount))
                            +" drone DRY/WET stem pairs":"")
                        +(masterRecordSamplerTrackCount?juce::String(" + ")+juce::String(static_cast<int>(masterRecordSamplerTrackCount))
                            +" sampler DRY/WET stem pairs":"")
                        +"): "+masterRecordOutputs[masterOutput].target.getFileName();
                }
                break;
            case aion::MasterRecordEventKind::stopped:
                masterRecordAudioStopped=true;
                masterRecordFrames=event.frames;
                if(masterRecordState!=MasterRecordState::failed&&masterRecordState!=MasterRecordState::cancelled){
                    masterRecordState=MasterRecordState::stopping;
                    masterRecordStatus="Finishing RECORD MASTER";
                }
                break;
            case aion::MasterRecordEventKind::limitReached:
                masterRecordAudioStopped=true;
                masterRecordFrames=event.frames;
                if(masterRecordState==MasterRecordState::starting||masterRecordState==MasterRecordState::recording
                    ||masterRecordState==MasterRecordState::stopping){
                    masterRecordLimitReached=true;
                    masterRecordState=MasterRecordState::stopping;
                    masterRecordStatus="RECORD MASTER reached the take length limit; finishing";
                }
                break;
            case aion::MasterRecordEventKind::overflow:
                masterRecordAudioStopped=true;
                if(masterRecordState==MasterRecordState::starting||masterRecordState==MasterRecordState::recording
                    ||masterRecordState==MasterRecordState::stopping)
                    abortMasterRecord("RECORD MASTER failed: prepared recording storage overflowed");
                break;
            case aion::MasterRecordEventKind::cancelled:
                // A terminal failure/stop already owns the status. Only an
                // explicit cancel while the take is still live may become the
                // cancelled outcome; overflow/disk failure must never be
                // relabelled as a clean user cancellation.
                if(masterRecordCancelRequested
                    &&(masterRecordState==MasterRecordState::starting||masterRecordState==MasterRecordState::recording
                       ||masterRecordState==MasterRecordState::stopping))
                    abortMasterRecord("RECORD MASTER cancelled",true);
                break;
            case aion::MasterRecordEventKind::rejected:
                if(masterRecordState==MasterRecordState::starting||masterRecordState==MasterRecordState::recording)
                    abortMasterRecord("RECORD MASTER failed: audio rejected the recording");
                break;
        }
    }
    if(masterRecordState==MasterRecordState::recording||masterRecordState==MasterRecordState::stopping){
        if(!drainMasterRecordWriter()){
            abortMasterRecord("RECORD MASTER failed: could not write the WAV file");
            return;
        }
        if(masterRecordState==MasterRecordState::stopping&&masterRecordAudioStopped
            &&engine.availableMasterRecord()==0)
            finishMasterRecordWriter();
    }
    if(masterRecordSaving)serviceMasterRecordSave();
}
bool AionProcessor::reaperPerformancePreflight(std::uint32_t generation,
        std::array<juce::String,aion::LoopBank::trackCount>& names,
        std::array<aion::LoopView,aion::LoopBank::trackCount>& loops,
        std::vector<unsigned>& included,double& bpm,double& rate,juce::String& error){
    const auto fail=[&](const char* why){error=why;return false;};
    if(reaperExportBusy||reaperExportChooserOpen)
        return fail("A REAPER export is already in progress");
    if(exportBusy)return fail("A WAV export is already in progress");
    if(projectSaveAvailable(projectSaveState)||projectInspectAvailable(projectInspectState)
        ||projectOpenAvailable(projectOpenState)||projectOpenState==ProjectOpenState::choosing)
        return fail("A project transaction is in progress; wait and retry");
    if(loadBusy||loadWorkerState.load(std::memory_order_acquire)!=0)
        return fail("A WAV load is in progress; wait and retry");
    aion::EngineView view{};
    {
        std::lock_guard guard(midiSettingsMutex);
        for(unsigned n=0;n<8&&engine.popView(view);++n)latest=view;
        if(latest.generation!=engine.generation())
            return fail("REAPER export unavailable: audio snapshot is not ready");
        bpm=latest.sync.settings.bpm;rate=latest.sampleRate;
        for(unsigned track=0;track<aion::LoopBank::trackCount;++track){
            names[track]=trackNames[track];
            loops[track]=latest.tracks[track];
        }
    }
    if(!std::isfinite(rate)||rate<=0)
        return fail("REAPER export unavailable: session sample rate is invalid");
    if(!std::isfinite(bpm)||bpm<=0)
        return fail("REAPER export unavailable: session tempo is invalid");
    included.clear();
    for(unsigned track=0;track<aion::LoopBank::trackCount;++track){
        const auto& loop=loops[track];
        std::string refusal;
        bool include=false;
        if(!aion::reaper::performanceLoopExportable(static_cast<int>(loop.state),loop.length,
                loop.waveformId,loop.stopPending,loop.stuttering,loop.finalizationFailed,
                loop.startDelay,include,refusal)){
            error=juce::String("REAPER export refused: loop ")
                +juce::String(static_cast<int>(track)+1)+": "+juce::String(refusal);
            return false;
        }
        if(include)included.push_back(track);
    }
    if(included.empty())
        return fail("REAPER export refused: session has no committed stopped loops");
    // The exact engine generation is still part of admission even though the
    // snapshot above is coherent.
    if(!generation||generation!=engine.generation())return fail("Audio generation changed");
    return true;
}
bool AionProcessor::beginReaperPerformanceChooser(const juce::var& generation,
        juce::String& error,juce::DynamicObject& result){
    if(!generation.isInt()||static_cast<int>(generation)!=static_cast<int>(engine.generation())){
        error="Audio generation changed";return false;
    }
    const auto selectedGeneration=static_cast<std::uint32_t>(static_cast<int>(generation));
    std::array<juce::String,aion::LoopBank::trackCount> names{};
    std::array<aion::LoopView,aion::LoopBank::trackCount> loops{};
    std::vector<unsigned> included;double bpm=0,rate=0;
    if(!reaperPerformancePreflight(selectedGeneration,names,loops,included,bpm,rate,error))
        return false;
    const auto token=++reaperExportChooserToken;
    reaperExportChooserGeneration=selectedGeneration;
    reaperExportChooserMode=ReaperExportMode::performance;
    reaperExportChooserOverwrite=false;
    reaperExportChooserOpen=true;
    reaperExportBusy=true;
    reaperExportState="choosing";
    reaperExportStatus="Choose a REAPER project destination";
    reaperExportProjectPath={};reaperExportMediaPath={};reaperExportMediaPaths.clear();
    startTimer(25);
    if(!launchReaperPerformanceChooser(token,"performance.rpp",error)){
        cancelReaperExportChooser();
        reaperExportState="failed";reaperExportStatus=error;
        return false;
    }
    if(reaperExportChooserOpen){
        result.setProperty("choosing",true);
        result.setProperty("state","choosing");
        result.setProperty("status",reaperExportStatus);
    }else{
        result.setProperty("state",reaperExportState);
        result.setProperty("status",reaperExportStatus);
    }
    return true;
}
bool AionProcessor::launchReaperPerformanceChooser(std::uint64_t token,
        const juce::String& suggestedName,juce::String& error){
    try {
        const std::weak_ptr<int> lifetime=reaperExportLifetime;
        if(reaperExportDestination){
            reaperExportDestination(suggestedName,[this,lifetime,token](juce::File file){
                if(lifetime.expired())return;
                completeReaperPerformanceChooser(token,file);
            });
            return true;
        }
        reaperExportChooser=std::make_unique<juce::FileChooser>(
            reaperExportChooserMode==ReaperExportMode::masterPerformance
                ?"Export REAPER master performance project and stems"
                :"Export REAPER performance project",
            juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                .getChildFile(suggestedName),
            "*.rpp");
        reaperExportChooser->launchAsync(
            juce::FileBrowserComponent::saveMode|juce::FileBrowserComponent::canSelectFiles
                |juce::FileBrowserComponent::warnAboutOverwriting,
            [this,lifetime,token](const juce::FileChooser& chooser){
                if(lifetime.expired())return;
                completeReaperPerformanceChooser(token,chooser.getResult());
            });
        return true;
    } catch(...) {
        reaperExportChooser.reset();
        error="REAPER export failed: could not open the save dialog";
        return false;
    }
}
void AionProcessor::completeReaperPerformanceChooser(std::uint64_t token,
        const juce::File& selected){
    if(!reaperExportChooserOpen||token!=reaperExportChooserToken)return;
    reaperExportChooserOpen=false;
    reaperExportChooser.reset();
    reaperExportBusy=false;
    if(selected==juce::File{}){
        reaperExportState="cancelled";
        reaperExportStatus="REAPER export cancelled";
        return;
    }
    // A save dialog can return a path without the typed wildcard extension.
    const juce::File destination=selected.getFileExtension().isEmpty()
        ?selected.withFileExtension(".rpp") :selected;
    // Reuse the exact path-taking admission, including its fresh snapshot,
    // destination checks, formatter, writer and completion receipts. The
    // chooser generation is the one pinned when the dialog opened.
    juce::String error;
    auto* data=new juce::DynamicObject();
    juce::var result(data); // Owns the temporary receipt; never published.
    const bool admitted=reaperExportChooserMode==ReaperExportMode::masterPerformance
        ?admitReaperMasterExport(destination,reaperExportChooserGeneration,
            reaperExportChooserOverwrite,error,*data)
        :admitReaperPerformanceExport(destination,reaperExportChooserGeneration,error,*data);
    if(!admitted){
        reaperExportState="failed";
        reaperExportStatus=error.isNotEmpty()?error:juce::String("REAPER export failed");
        reaperExportBusy=false;
    }
}
bool AionProcessor::admitReaperPerformanceExport(const juce::File& requested,
        std::uint32_t generation,juce::String& error,juce::DynamicObject& result){
    std::array<juce::String,aion::LoopBank::trackCount> names{};
    std::array<aion::LoopView,aion::LoopBank::trackCount> loops{};
    std::vector<unsigned> included;double bpm=0,rate=0;
    if(!reaperPerformancePreflight(generation,names,loops,included,bpm,rate,error))
        return false;
    juce::File projectFile;
    if(requested.isDirectory()){
        projectFile=requested.getChildFile("performance.rpp");
    }else if(requested.getFileExtension().equalsIgnoreCase(".rpp")
        &&requested.getParentDirectory().isDirectory()){
        projectFile=requested;
    }else{
        error="REAPER output must be an existing directory or a .rpp path in an existing directory";
        return false;
    }
    if(projectFile.getFileName().isEmpty()){
        error="REAPER output .rpp path has no file name";return false;
    }
    struct PerformanceBuild {
        unsigned track=0;
        juce::String name;
        std::uint64_t waveformId=0,lengthFrames=0,offsetFrames=0;
        float volume=1,pan=5;
        bool muted=false,solo=false;
        juce::File mediaFile,tempFile;
    };
    std::vector<PerformanceBuild> builds;
    builds.reserve(included.size());
    for(const unsigned track:included){
        const auto& loop=loops[track];
        PerformanceBuild build;
        build.track=track;
        build.name=names[track];
        build.waveformId=loop.waveformId;
        build.lengthFrames=loop.length;
        build.offsetFrames=std::min<std::uint64_t>(static_cast<std::uint64_t>(std::llround(
            std::clamp(loop.startDelay,0.0,1.0)*static_cast<double>(loop.length))),loop.length);
        build.volume=loop.volume;
        build.pan=loop.pan;
        build.muted=loop.muted;
        build.solo=loop.solo;
        const auto stem=juce::String(aion::reaper::mediaStem(track,build.name.toStdString()));
        build.mediaFile=projectFile.getParentDirectory().getChildFile(stem+".wav");
        build.tempFile=build.mediaFile.getSiblingFile(build.mediaFile.getFileName()
            +"_temp_"+juce::Uuid().toString());
        builds.push_back(std::move(build));
    }
    std::vector<juce::File> mediaFiles;
    mediaFiles.reserve(builds.size());
    for(const auto& build:builds)mediaFiles.push_back(build.mediaFile);
    juce::String destinationError;
    if(!reaperDestinationsAvailable(projectFile,mediaFiles,destinationError)){
        error=destinationError;return false;
    }
    aion::reaper::PerformanceProject formatted;
    formatted.bpm=bpm;formatted.sampleRate=rate;
    formatted.tracks.reserve(builds.size());
    for(const auto& build:builds)
        formatted.tracks.push_back({build.name.toStdString(),build.lengthFrames,
            build.offsetFrames,build.mediaFile.getFileName().toStdString(),
            build.volume,build.pan,build.muted,build.solo});
    std::string text,formatError;
    if(!aion::reaper::buildPerformanceProject(formatted,text,formatError)){
        error="REAPER export refused: "+juce::String(formatError);return false;
    }
    reaperExportMode=ReaperExportMode::performance;
    clearReaperPerformanceState();
    clearReaperMasterState();
    reaperPerformanceProjectText=std::move(text);
    reaperExportBpm=bpm;reaperExportRate=rate;
    reaperExportGeneration=generation;
    reaperExportTrack=builds.front().track;
    reaperExportWaveform=builds.front().waveformId;
    reaperExportProject=projectFile;
    reaperExportProjectPath=projectFile.getFullPathName();
    reaperExportMediaPaths.clear();
    for(auto& build:builds){
        reaperExportMediaPaths.add(build.mediaFile.getFullPathName());
        reaperPerformanceTracks.push_back({build.track,build.name,build.waveformId,
            build.lengthFrames,build.offsetFrames,build.volume,build.pan,build.muted,
            build.solo,build.mediaFile,build.tempFile});
    }
    reaperExportMediaPath=builds.size()==1
        ?builds.front().mediaFile.getFullPathName():juce::String();
    reaperPerformanceFailureInjection=reaperExportFailureInjection.exchange(0,std::memory_order_acq_rel);
    ++reaperExportRequest;
    reaperExportState="preparing";
    reaperExportStatus="Preparing REAPER performance project";
    reaperExportBusy=true;startTimer(25);
    result.setProperty("queued",true);
    result.setProperty("requestId",static_cast<juce::int64>(reaperExportRequest));
    result.setProperty("state","preparing");result.setProperty("status",reaperExportStatus);
    result.setProperty("projectPath",reaperExportProjectPath);
    juce::Array<juce::var> mediaPathArray;
    for(const auto& path:reaperExportMediaPaths)mediaPathArray.add(path);
    result.setProperty("mediaPaths",mediaPathArray);
    return true;
}
void AionProcessor::serviceLoadResult(){
    serviceLoadPreparation();
    std::lock_guard guard(midiSettingsMutex);
    aion::LoopBank::LoadResult result{};
    while(engine.popLoadResult(result)){
        if(result.requestId!=loadRequest||result.generation!=loadGeneration||result.track!=loadTrack)continue;
        loadBusy=false;
        switch(result.status){
            case aion::LoopBank::LoadStatus::accepted:{
                loadWaveformId=result.waveformId;loadLength=result.length;loadSourceChannels=result.sourceChannels;
                // Latch the name intent but do not apply it from this receipt: the
                // matching view proves the source is still the one audio accepted.
                // A newer rename is caught by the pinned serial at apply time.
                pendingLoadName={};
                if(result.waveformId&&result.length){
                    pendingLoadName.active=true;
                    pendingLoadName.request=result.requestId;
                    pendingLoadName.generation=result.generation;
                    pendingLoadName.track=result.track;
                    pendingLoadName.length=result.length;
                    pendingLoadName.clearEpoch=result.clearEpoch;
                    pendingLoadName.waveformId=result.waveformId;
                    pendingLoadName.nameSerial=loadNameSerial;
                    pendingLoadName.name=loadName;
                }
                const auto seconds=loadRate>0?static_cast<double>(result.length)/loadRate:0;
                loadStatus="Loaded WAV: "+loadName+" ("+juce::String(seconds,2)+"s, "+
                    juce::String(result.sourceChannels==1?"mono":"stereo")+")";
                break;}
            case aion::LoopBank::LoadStatus::cancelled:loadStatus="WAV load cancelled";break;
            case aion::LoopBank::LoadStatus::stale:loadStatus="WAV load rejected: loop changed before completion";break;
            case aion::LoopBank::LoadStatus::busy:loadStatus="WAV load unavailable: another operation owns the target";break;
            case aion::LoopBank::LoadStatus::nonempty:loadStatus="WAV load rejected: loop is not empty";break;
            case aion::LoopBank::LoadStatus::outOfMemory:loadStatus="WAV load failed: not enough session audio memory";break;
            case aion::LoopBank::LoadStatus::invalid:loadStatus="WAV load failed: invalid prepared audio";break;
            case aion::LoopBank::LoadStatus::failed:loadStatus="WAV load failed";break;
        }
        if(result.status!=aion::LoopBank::LoadStatus::accepted
            &&pendingLoadName.active&&pendingLoadName.request==result.requestId)pendingLoadName={};
    }
}
void AionProcessor::reconcileLoopNamesLocked(){
    if(latest.generation!=nameGeneration){
        if(latest.audioReset)trackNames.fill({});
        nameGeneration=latest.generation;
    }
    for(std::size_t i=0;i<trackNames.size();++i){
        if(nameClearEpochs[i]!=latest.tracks[i].clearEpoch){trackNames[i].clear();++nameSerials[i];}
        nameClearEpochs[i]=latest.tracks[i].clearEpoch;
    }
}
void AionProcessor::serviceLoadNameLocked(){
    auto& pending=pendingLoadName;
    if(!pending.active)return;
    const auto track=static_cast<std::size_t>(pending.track);
    if(track>=trackNames.size()||!pending.waveformId||!pending.length){pending={};return;}
    const auto currentGeneration=engine.generation();
    // A reconfigure or a clear after admission retires the intent. The clear
    // epoch is the exact target identity pinned by the accepted receipt.
    if(!currentGeneration||currentGeneration!=pending.generation||latest.generation!=pending.generation
        ||latest.tracks[track].clearEpoch!=pending.clearEpoch){pending={};return;}
    const auto& current=latest.tracks[track];
    if(current.waveformId!=pending.waveformId||current.length!=pending.length
        ||current.state==aion::LoopState::empty){
        // A different committed source proves this intent cannot describe the
        // current loop. An empty target may simply be waiting for the adopted
        // source view, so retain the bounded intent until that view arrives.
        if(current.waveformId||current.length||current.state!=aion::LoopState::empty)pending={};
        return;
    }
    // Re-check the pinned authority only against the exact current source.
    if(pending.nameSerial!=nameSerials[track]
        ||!aion::shouldReplaceLoopName(trackNames[track].toStdString())){pending={};return;}
    const auto label=loadLoopLabel(pending.name);
    if(label.isNotEmpty()){trackNames[track]=label;++nameSerials[track];}
    pending={};
}
void AionProcessor::serviceLoadNaming(){
    std::lock_guard guard(midiSettingsMutex);
    aion::EngineView view{};
    for(unsigned n=0;n<8&&engine.popView(view);++n)latest=view;
    reconcileLoopNamesLocked();
    serviceLoadNameLocked();
}
bool AionProcessor::collectReaperMasterTake(std::vector<ReaperMasterSourceOutput>& outputs,
        double& rate,std::uint64_t& frames,juce::String& error){
    outputs.clear();rate=0;frames=0;
    const auto append=[&](bool loopStem,bool droneStem,bool samplerStem,bool dryTap,
            unsigned trackId,const juce::File& target,const juce::String& path){
        ReaperMasterSourceOutput out;
        out.source=target!=juce::File{}?target:juce::File(path);
        out.loopStem=loopStem;out.droneStem=droneStem;out.samplerStem=samplerStem;
        out.dryTap=dryTap;out.trackId=trackId;
        outputs.push_back(out);
    };
    const bool directTake=masterRecordState==MasterRecordState::saved&&!masterRecordLocalTake
        &&!masterRecordOutputs.empty()&&masterRecordOutputs[masterOutput].path.isNotEmpty();
    if(directTake){
        frames=masterRecordFrames;rate=masterRecordCaptureRate;
        for(const auto& output:masterRecordOutputs)
            append(output.loopStem,output.droneStem,output.samplerStem,output.dryTap,
                output.trackId,output.target,output.path);
    }else if(masterRecordCompletedLocalTake.valid){
        const auto& saved=masterRecordCompletedLocalTake;
        frames=saved.frames;rate=saved.captureRate;
        for(const auto& output:saved.outputs)
            append(output.loopStem,output.droneStem,output.samplerStem,output.dryTap,
                output.trackId,output.target,output.path);
    }else if(masterRecordState==MasterRecordState::saved&&!masterRecordOutputs.empty()
        &&masterRecordOutputs[masterOutput].path.isNotEmpty()){
        frames=masterRecordFrames;rate=masterRecordCaptureRate;
        for(const auto& output:masterRecordOutputs)
            append(output.loopStem,output.droneStem,output.samplerStem,output.dryTap,
                output.trackId,output.target,output.path);
    }else{
        error="REAPER export refused: no completed saved RECORD MASTER take is available";
        return false;
    }
    if(frames==0||!(rate>0)||!std::isfinite(rate)){
        error="REAPER export refused: saved RECORD MASTER take has no valid audio range";
        return false;
    }
    if(outputs.size()<3){
        error="REAPER export refused: saved RECORD MASTER input stem set is incomplete";
        return false;
    }
    for(std::size_t i=0;i<outputs.size();++i){
        juce::String reason;
        if(!validateReaperMasterSource(outputs[i].source,rate,frames,reason)){
            error=juce::String("REAPER export refused: saved RECORD MASTER ")
                +(i==0?"master":(outputs[i].loopStem?"loop stem":(outputs[i].droneStem?"drone stem":
                    (outputs[i].samplerStem?"sampler stem":"input stem"))))
                +" is unavailable ("+reason+")";
            return false;
        }
    }
    error.clear();
    return true;
}
bool AionProcessor::reaperMasterPreflight(std::uint32_t generation,double& bpm,double& rate,
        std::uint64_t& frames,std::vector<ReaperMasterSourceOutput>& outputs,
        juce::String& error){
    const auto fail=[&](const char* why){error=why;return false;};
    if(reaperExportBusy||reaperExportChooserOpen)
        return fail("A REAPER export is already in progress");
    if(exportBusy)return fail("A WAV export is already in progress");
    if(projectSaveAvailable(projectSaveState)||projectInspectAvailable(projectInspectState)
        ||projectOpenAvailable(projectOpenState)||projectOpenState==ProjectOpenState::choosing)
        return fail("A project transaction is in progress; wait and retry");
    if(loadBusy||loadWorkerState.load(std::memory_order_acquire)!=0)
        return fail("A WAV load is in progress; wait and retry");
    if(masterRecordSaving||masterRecordState==MasterRecordState::choosing
        ||masterRecordState==MasterRecordState::starting
        ||masterRecordState==MasterRecordState::recording
        ||masterRecordState==MasterRecordState::stopping)
        return fail("REAPER export unavailable: a RECORD MASTER take or save is in progress");
    if(!generation||generation!=engine.generation())
        return fail("Audio generation changed");
    {
        std::lock_guard guard(midiSettingsMutex);
        aion::EngineView view{};
        for(unsigned n=0;n<8&&engine.popView(view);++n)latest=view;
        if(latest.generation!=engine.generation()||!engine.generation())
            return fail("REAPER export unavailable: audio snapshot is not ready");
        bpm=latest.sync.settings.bpm;
    }
    if(!std::isfinite(bpm)||bpm<=0)
        return fail("REAPER export unavailable: session tempo is invalid");
    if(!collectReaperMasterTake(outputs,rate,frames,error))return false;
    // Recheck the exact generation after collecting the message-owned take.
    if(!generation||generation!=engine.generation())
        return fail("Audio generation changed");
    error.clear();
    return true;
}
bool AionProcessor::beginReaperMasterChooser(const juce::var& generation,bool overwrite,
        juce::String& error,juce::DynamicObject& result){
    if(!generation.isInt()||static_cast<int>(generation)!=static_cast<int>(engine.generation())){
        error="Audio generation changed";return false;
    }
    const auto selectedGeneration=static_cast<std::uint32_t>(static_cast<int>(generation));
    double bpm=0,rate=0;std::uint64_t frames=0;
    std::vector<ReaperMasterSourceOutput> outputs;
    if(!reaperMasterPreflight(selectedGeneration,bpm,rate,frames,outputs,error))
        return false;
    const auto token=++reaperExportChooserToken;
    reaperExportChooserGeneration=selectedGeneration;
    reaperExportChooserMode=ReaperExportMode::masterPerformance;
    reaperExportChooserOverwrite=overwrite;
    reaperExportChooserOpen=true;
    reaperExportBusy=true;
    reaperExportState="choosing";
    reaperExportStatus="Choose a REAPER project destination";
    reaperExportProjectPath={};reaperExportMediaPath={};reaperExportMediaPaths.clear();
    startTimer(25);
    if(!launchReaperPerformanceChooser(token,"master-performance.rpp",error)){
        cancelReaperExportChooser();
        reaperExportState="failed";reaperExportStatus=error;
        return false;
    }
    if(reaperExportChooserOpen){
        result.setProperty("choosing",true);
        result.setProperty("state","choosing");
        result.setProperty("status",reaperExportStatus);
    }else{
        result.setProperty("state",reaperExportState);
        result.setProperty("status",reaperExportStatus);
    }
    return true;
}
void AionProcessor::clearReaperMasterState(){
    for(auto& track:reaperMasterTracks)
        if(track.temp!=juce::File{})track.temp.deleteFile();
    reaperMasterTracks.clear();
    reaperMasterOverwrite=false;
    reaperMasterProjectText.clear();
    reaperMasterFailureInjection=0;
    reaperMasterSampleRate=0;
    reaperMasterFrames=0;
}
bool AionProcessor::admitReaperMasterExport(const juce::File& requested,
        std::uint32_t generation,bool overwrite,juce::String& error,
        juce::DynamicObject& result){
    double bpm=0,rate=0;std::uint64_t frames=0;
    std::vector<ReaperMasterSourceOutput> outputs;
    if(!reaperMasterPreflight(generation,bpm,rate,frames,outputs,error))return false;
    juce::File projectFile;
    if(requested.isDirectory()){
        projectFile=requested.getChildFile("master-performance.rpp");
    }else if(requested.getFileExtension().equalsIgnoreCase(".rpp")
        &&requested.getParentDirectory().isDirectory()){
        projectFile=requested;
    }else{
        error="REAPER output must be an existing directory or a .rpp path in an existing directory";
        return false;
    }
    if(projectFile.getFileName().isEmpty()
        ||!juce::File::isAbsolutePath(projectFile.getFullPathName())){
        error="REAPER output .rpp path has no file name";return false;
    }
    const auto base=projectFile.getFileNameWithoutExtension();
    if(base.isEmpty()){error="REAPER output .rpp path has no file name";return false;}
    const auto masterMedia=projectFile.getParentDirectory().getChildFile(base+".wav");
    if(!aion::reaper::safeMediaFilename(masterMedia.getFileName().toStdString())){
        error="REAPER export could not derive a safe media filename";return false;
    }
    if(projectFile==masterMedia){
        error="REAPER export could not derive distinct project and media paths";return false;
    }
    std::vector<ReaperMasterTrack> tracks;
    std::vector<juce::File> mediaFiles;
    tracks.reserve(outputs.size());
    mediaFiles.reserve(outputs.size());
    aion::reaper::MasterPerformanceProject formatted;
    formatted.bpm=bpm;formatted.sampleRate=rate;
    formatted.tracks.reserve(outputs.size());
    for(std::size_t i=0;i<outputs.size();++i){
        const auto& output=outputs[i];
        const bool dry=output.loopStem||output.droneStem||output.samplerStem
            ?output.dryTap:(i==static_cast<std::size_t>(inputDryOutput));
        const char* tap=dry?"dry":"wet";
        juce::File media;
        juce::String trackName;
        if(i==0){
            media=masterMedia;trackName="Master";
        }else if(output.loopStem){
            media=masterRecordLoopStemTarget(masterMedia,output.trackId,tap);
            trackName="Loop "+juce::String(static_cast<int>(output.trackId))+(dry?" DRY":" WET");
        }else if(output.droneStem){
            media=masterRecordDroneStemTarget(masterMedia,output.trackId,tap);
            trackName="Drone "+juce::String(static_cast<int>(output.trackId))+(dry?" DRY":" WET");
        }else if(output.samplerStem){
            media=masterRecordSamplerStemTarget(masterMedia,output.trackId,tap);
            trackName="Sampler "+juce::String(static_cast<int>(output.trackId))+(dry?" DRY":" WET");
        }else{
            media=masterRecordStemTarget(masterMedia,tap);
            trackName="Input "+juce::String(static_cast<int>(aion::primaryInputId))
                +(dry?" DRY":" WET");
        }
        if(media==projectFile||!aion::reaper::safeMediaFilename(media.getFileName().toStdString())){
            error="REAPER export could not derive a safe distinct media filename";return false;
        }
        for(const auto& earlier:mediaFiles){
            if(earlier==media){
                error="REAPER export could not derive distinct media file names";return false;
            }
        }
        for(const auto& source:outputs){
            if(media==source.source){
                error="REAPER export refused: destination overlaps the saved RECORD MASTER take; choose another destination";
                return false;
            }
        }
        ReaperMasterTrack track;
        track.source=output.source;
        track.media=media;
        track.temp=media.getSiblingFile(media.getFileName()+"_temp_"+juce::Uuid().toString());
        track.label=trackName;
        track.expectedBytes=56u+frames*8u;
        mediaFiles.push_back(media);
        formatted.tracks.push_back({trackName.toStdString(),frames,
            media.getFileName().toStdString()});
        tracks.push_back(std::move(track));
    }
    if(!overwrite){
        if(projectFile.exists()||projectFile.isDirectory()){
            error="REAPER export refused: destination already exists";return false;
        }
        for(const auto& media:mediaFiles)
            if(media.exists()||media.isDirectory()){
                error="REAPER export refused: destination already exists";return false;
            }
    }else{
        if(projectFile.isDirectory()){
            error="REAPER export refused: destination already exists";return false;
        }
        for(const auto& media:mediaFiles)
            if(media.isDirectory()){
                error="REAPER export refused: destination already exists";return false;
            }
    }
    std::string text,formatError;
    if(!aion::reaper::buildMasterPerformanceProject(formatted,text,formatError)){
        error="REAPER export refused: "+juce::String(formatError);return false;
    }
    clearReaperMasterState();
    reaperExportMode=ReaperExportMode::masterPerformance;
    reaperMasterTracks=std::move(tracks);
    reaperMasterOverwrite=overwrite;
    reaperMasterProjectText=std::move(text);
    reaperMasterFailureInjection=reaperExportFailureInjection.exchange(0,std::memory_order_acq_rel);
    reaperMasterSampleRate=rate;reaperMasterFrames=frames;
    reaperExportProject=projectFile;
    reaperExportProjectPath=projectFile.getFullPathName();
    reaperExportMediaPaths.clear();
    for(const auto& media:mediaFiles)reaperExportMediaPaths.add(media.getFullPathName());
    reaperExportMediaPath={};
    reaperExportBpm=bpm;reaperExportRate=rate;
    reaperExportGeneration=generation;
    reaperExportTrack=0;reaperExportWaveform=0;
    reaperExportLengthFrames=frames;reaperExportOffsetFrames=0;
    reaperExportName={};
    ++reaperExportRequest;
    reaperExportState="writing";
    reaperExportStatus="Writing REAPER master project";
    reaperExportBusy=true;startTimer(25);
    auto write=std::make_shared<ReaperExportWriteResult>();
    struct JobTrack {juce::File source,media,temp;juce::String label;std::uint64_t expectedBytes=0;};
    std::vector<JobTrack> jobTracks;
    jobTracks.reserve(reaperMasterTracks.size());
    for(const auto& track:reaperMasterTracks)
        jobTracks.push_back({track.source,track.media,track.temp,track.label,track.expectedBytes});
    const auto projectFileLocal=reaperExportProject;
    const auto projectTemp=projectFileLocal.getSiblingFile(
        projectFileLocal.getFileName()+"_temp_"+juce::Uuid().toString());
    const auto injected=static_cast<ReaperExportInjectedFailure>(reaperMasterFailureInjection);
    const auto overwriteLocal=reaperMasterOverwrite;
    const auto rateLocal=reaperMasterSampleRate;
    const auto framesLocal=reaperMasterFrames;
    std::string projectText=reaperMasterProjectText;
    try {
        exportWriter.addJob([write,jobTracks=std::move(jobTracks),projectFileLocal,projectTemp,
                injected,projectText=std::move(projectText),overwriteLocal,rateLocal,
                framesLocal,writePauseForTest=&reaperMasterWritePauseForTest,
                writeReachedForTest=&reaperMasterWriteReachedForTest]() mutable {
            const auto fail=[&](const juce::String& why){
                write->error=why;write->status.store(2,std::memory_order_release);
            };
            const auto cancelled=[&]()->bool{
                return write->cancel.load(std::memory_order_acquire);
            };
            const auto cleanupTemps=[&](){
                for(auto& track:jobTracks)
                    if(track.temp!=juce::File{})track.temp.deleteFile();
                if(projectTemp!=juce::File{})projectTemp.deleteFile();
            };
            struct PublishTransaction {
                std::vector<juce::File> targets,backups;
                std::vector<char> backedUp,published;
                bool committed=false;
                bool cleanupPublished(){
                    bool all=true;
                    if(published.size()!=targets.size())return true;
                    for(std::size_t i=targets.size();i-->0;){
                        if(!published[i])continue;
                        if(targets[i].existsAsFile()&&!targets[i].deleteFile())all=false;
                        published[i]=0;
                    }
                    return all;
                }
                // A replaced read-only destination keeps its read-only attribute
                // when staged as a backup. Clear it only after publication succeeds
                // (rollback must restore the previous file unchanged), then remove
                // the backup; report any still-undeletable backup to the owner.
                bool cleanupBackups(bool injectFailure,juce::String& failures){
                    if(backedUp.size()!=targets.size()||backups.size()!=targets.size())
                        return false;
                    return cleanupStagedBackups(std::span<juce::File>(backups),
                        std::span<char>(backedUp),injectFailure,failures);
                }
                void restoreBackups(){
                    if(backedUp.size()!=targets.size()||backups.size()!=targets.size())return;
                    for(std::size_t i=0;i<targets.size();++i)if(backedUp[i]){
                        if(targets[i].existsAsFile())(void)targets[i].deleteFile();
                        if(backups[i].moveFileTo(targets[i]))backedUp[i]=0;
                    }
                }
                bool rollback(){
                    const bool cleaned=cleanupPublished();
                    restoreBackups();
                    return cleaned;
                }
                ~PublishTransaction(){
                    if(!committed)(void)rollback();
                }
            };
            try {
                for(auto& track:jobTracks){
                    if(cancelled()){cleanupTemps();write->status.store(3,std::memory_order_release);return;}
                    juce::String reason;
                    if(!validateReaperMasterSource(track.source,rateLocal,framesLocal,reason)){
                        cleanupTemps();
                        return fail("REAPER export failed: saved "+track.label
                            +" changed during export ("+reason+")");
                    }
                }
                if(!overwriteLocal){
                    if(projectFileLocal.exists()||projectFileLocal.isDirectory()){
                        cleanupTemps();
                        return fail("REAPER export refused: destination appeared during export");
                    }
                    for(const auto& track:jobTracks)
                        if(track.media.exists()||track.media.isDirectory()){
                            cleanupTemps();
                            return fail("REAPER export refused: destination appeared during export");
                        }
                }else{
                    if(projectFileLocal.isDirectory()){
                        cleanupTemps();
                        return fail("REAPER export refused: destination appeared as a directory");
                    }
                    for(const auto& track:jobTracks)
                        if(track.media.isDirectory()){
                            cleanupTemps();
                            return fail("REAPER export refused: destination appeared as a directory");
                        }
                }
                std::vector<char> buffer(65536);
                for(std::size_t index=0;index<jobTracks.size();++index){
                    auto& track=jobTracks[index];
                    if(cancelled()){cleanupTemps();write->status.store(3,std::memory_order_release);return;}
                    const bool injectedFailure=
                        (injected==ReaperExportInjectedFailure::mediaWrite&&index==0)
                        ||(injected==ReaperExportInjectedFailure::mediaWriteLater&&index==1);
                    if(injectedFailure){
                        cleanupTemps();
                        return fail("REAPER export failed: could not write the media file: injected write failure");
                    }
                    if(track.temp.exists()){
                        cleanupTemps();
                        return fail("REAPER export failed: media temporary path already exists");
                    }
                    bool copied=false,cancelledDuringCopy=false;
                    juce::String ioError;
                    {
                        juce::FileInputStream input(track.source);
                        if(!input.openedOk()){
                            cleanupTemps();
                            return fail("REAPER export failed: could not read the saved "+track.label+" WAV file");
                        }
                        juce::FileOutputStream output(track.temp);
                        if(!output.openedOk()){
                            cleanupTemps();
                            return fail("REAPER export failed: could not open the media temporary file");
                        }
                        std::uint64_t remaining=track.expectedBytes;
                        copied=true;
                        while(remaining>0){
                            if(cancelled()){
                                copied=false;cancelledDuringCopy=true;break;
                            }
                            const auto chunk=static_cast<int>(std::min<std::uint64_t>(
                                remaining,buffer.size()));
                            const auto read=input.read(buffer.data(),chunk);
                            if(read<=0){
                                copied=false;ioError="saved take changed during export";break;
                            }
                            if(!output.write(buffer.data(),static_cast<std::size_t>(read))){
                                copied=false;ioError="could not write the media file";break;
                            }
                            remaining-=static_cast<std::uint64_t>(read);
                        }
                        if(copied){
                            output.flush();
                            if(output.getStatus().failed()){
                                copied=false;ioError="could not flush the media file";
                            }
                        }
                    }
                    if(cancelledDuringCopy){
                        cleanupTemps();
                        write->status.store(3,std::memory_order_release);return;
                    }
                    if(!copied){
                        cleanupTemps();
                        return fail("REAPER export failed: "+ioError);
                    }
                    if(track.temp.getSize()!=static_cast<juce::int64>(track.expectedBytes)){
                        cleanupTemps();
                        return fail("REAPER export failed: media temporary size mismatch");
                    }
                    juce::String reason;
                    if(!validateReaperMasterSource(track.source,rateLocal,framesLocal,reason)){
                        cleanupTemps();
                        return fail("REAPER export failed: saved "+track.label
                            +" changed during export ("+reason+")");
                    }
                }
                if(cancelled()){cleanupTemps();write->status.store(3,std::memory_order_release);return;}
                if(injected==ReaperExportInjectedFailure::projectWrite){
                    cleanupTemps();
                    return fail("REAPER export failed: could not write the project file: injected write failure");
                }
                juce::String writeError;
                if(!writeReaperFile(projectTemp,projectText.data(),projectText.size(),writeError)){
                    cleanupTemps();
                    return fail("REAPER export failed: could not write the project file: "+writeError);
                }
                if(injected==ReaperExportInjectedFailure::destinationAppears
                    &&!overwriteLocal&&!jobTracks.empty())
                    jobTracks.front().media.replaceWithText("competing export destination");
                if(cancelled()){cleanupTemps();write->status.store(3,std::memory_order_release);return;}
                PublishTransaction tx;
                tx.targets.reserve(jobTracks.size()+1);
                for(const auto& track:jobTracks)tx.targets.push_back(track.media);
                tx.targets.push_back(projectFileLocal);
                const auto mediaCount=jobTracks.size();
                const auto projectIndex=tx.targets.size()-1;
                tx.backups.resize(tx.targets.size());
                tx.backedUp.assign(tx.targets.size(),0);
                tx.published.assign(tx.targets.size(),0);
                if(!overwriteLocal){
                    for(const auto& target:tx.targets)
                        if(target.exists()||target.isDirectory()){
                            cleanupTemps();
                            return fail("REAPER export refused: destination appeared during export");
                        }
                }else{
                    for(const auto& target:tx.targets)
                        if(target.isDirectory()){
                            cleanupTemps();
                            return fail("REAPER export refused: destination appeared as a directory");
                        }
                }
                const auto rollback=[&]()->bool{
                    const bool cleaned=tx.rollback();
                    cleanupTemps();
                    return cleaned;
                };
                const auto cleanupMessage=[&](const char* baseText)->juce::String{
                    const auto cleanedText=juce::String(baseText);
                    return overwriteLocal
                        ?cleanedText+" or restore the previous set"
                        :cleanedText+" or remove the media files";
                };
                if(overwriteLocal){
                    for(std::size_t i=0;i<tx.targets.size();++i){
                        if(!tx.targets[i].existsAsFile())continue;
                        tx.backups[i]=tx.targets[i].getSiblingFile(tx.targets[i].getFileName()
                            +".aion-backup-"+juce::Uuid().toString());
                        if(!tx.targets[i].moveFileTo(tx.backups[i])){
                            tx.restoreBackups();cleanupTemps();
                            return fail("REAPER export failed: could not stage the existing destination for replacement");
                        }
                        tx.backedUp[i]=1;
                    }
                }
                if(writePauseForTest->load(std::memory_order_acquire)){
                    writeReachedForTest->store(true,std::memory_order_release);
                    while(writePauseForTest->load(std::memory_order_acquire)&&!cancelled())
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                for(std::size_t i=0;i<mediaCount;++i){
                    if(cancelled()){
                        const bool cleaned=rollback();
                        cleanupTemps();
                        if(!cleaned)return fail(cleanupMessage("REAPER export cancelled"));
                        write->status.store(3,std::memory_order_release);return;
                    }
                    auto& track=jobTracks[i];
                    if(!overwriteLocal&&(track.media.exists()||track.media.isDirectory())){
                        const bool cleaned=rollback();
                        return fail(cleaned
                            ?"REAPER export refused: destination appeared during export"
                            :cleanupMessage("REAPER export refused: destination appeared during export"));
                    }
                    if(!track.temp.moveFileTo(track.media)){
                        const bool cleaned=rollback();
                        return fail(cleaned
                            ?"REAPER export failed: could not publish a media file"
                            :cleanupMessage("REAPER export failed: could not publish a media file"));
                    }
                    tx.published[i]=1;
                }
                if(cancelled()){
                    const bool cleaned=rollback();
                    cleanupTemps();
                    if(!cleaned)return fail(cleanupMessage("REAPER export cancelled"));
                    write->status.store(3,std::memory_order_release);return;
                }
                bool publishedProject=false;
                if(injected==ReaperExportInjectedFailure::projectPublish
                    ||injected==ReaperExportInjectedFailure::mediaCleanup){
                    if(injected==ReaperExportInjectedFailure::mediaCleanup&&mediaCount>0
                        &&tx.published[0])jobTracks[0].media.setReadOnly(true);
                }else{
                    if(!overwriteLocal&&(projectFileLocal.exists()
                        ||projectFileLocal.isDirectory())){
                        const bool cleaned=rollback();
                        return fail(cleaned
                            ?"REAPER export refused: destination appeared during export"
                            :cleanupMessage("REAPER export refused: destination appeared during export"));
                    }
                    publishedProject=projectTemp.moveFileTo(projectFileLocal);
                    if(publishedProject)tx.published[projectIndex]=1;
                }
                if(!publishedProject){
                    const bool cleaned=rollback();
                    return fail(cleaned
                        ?"REAPER export failed: could not publish the project file"
                        :cleanupMessage("REAPER export failed: could not publish the project file"));
                }
                tx.committed=true;
                juce::String cleanupFailures;
                if(!tx.cleanupBackups(
                        injected==ReaperExportInjectedFailure::backupCleanup,cleanupFailures))
                    write->cleanupWarning="could not remove staged backup file(s): "
                        +(cleanupFailures.isNotEmpty()?cleanupFailures
                            :juce::String("backup cleanup state is inconsistent"));
                write->status.store(1,std::memory_order_release);
            }catch(...){
                cleanupTemps();
                fail("REAPER export failed: unexpected file error");
            }
        });
    }catch(...){
        clearReaperMasterState();
        reaperExportState="failed";reaperExportStatus="REAPER export failed: could not start the writer";
        reaperExportBusy=false;reaperExportWrite.reset();error=reaperExportStatus;
        return false;
    }
    reaperExportWrite=write;
    result.setProperty("queued",true);
    result.setProperty("requestId",static_cast<juce::int64>(reaperExportRequest));
    result.setProperty("state",reaperExportState);
    result.setProperty("status",reaperExportStatus);
    result.setProperty("projectPath",reaperExportProjectPath);
    juce::Array<juce::var> mediaPathArray;
    for(const auto& path:reaperExportMediaPaths)mediaPathArray.add(path);
    result.setProperty("mediaPaths",mediaPathArray);
    return true;
}
void AionProcessor::serviceReaperMasterExport(){
    if(reaperExportState!="writing")return;
    const auto written=reaperExportWrite?reaperExportWrite->status.load(std::memory_order_acquire):2;
    if(written==0)return;
    const auto error=reaperExportWrite&&reaperExportWrite->error.isNotEmpty()
        ?reaperExportWrite->error:juce::String("REAPER export failed");
    const auto cleanupWarning=reaperExportWrite&&reaperExportWrite->cleanupWarning.isNotEmpty()
        ?reaperExportWrite->cleanupWarning:juce::String();
    reaperExportWrite.reset();
    clearReaperMasterState();
    reaperExportBusy=false;
    if(written==1){
        reaperExportState="saved";
        reaperExportStatus="REAPER master performance project saved: "
            +reaperExportProject.getFileName();
        if(cleanupWarning.isNotEmpty())
            reaperExportStatus+="; backup cleanup recovery required: "+cleanupWarning;
    }else if(written==3){
        reaperExportState="cancelled";
        reaperExportStatus="REAPER export cancelled";
    }else{
        reaperExportState="failed";
        reaperExportStatus=error;
    }
}
void AionProcessor::serviceReaperExport(){
    if(!reaperExportBusy)return;
    if(reaperExportMode==ReaperExportMode::performance){serviceReaperPerformanceExport();return;}
    if(reaperExportMode==ReaperExportMode::masterPerformance){serviceReaperMasterExport();return;}
    if(reaperExportState=="writing"){
        const auto written=reaperExportWrite?reaperExportWrite->status.load(std::memory_order_acquire):2;
        if(written==0)return;
        reaperExportBusy=false;
        if(written==1){
            reaperExportState="saved";
            reaperExportStatus="REAPER project saved: "+reaperExportProject.getFileName();
        }else{
            reaperExportState="failed";
            reaperExportStatus=reaperExportWrite&&reaperExportWrite->error.isNotEmpty()
                ?reaperExportWrite->error:"REAPER export failed";
        }
        reaperExportWrite.reset();
        return;
    }
    if(reaperExportState!="preparing")return;
    if(reaperExportPauseForTest.load(std::memory_order_acquire)){
        if(!reaperExportOutputPending){
            if(!engine.popExport(reaperExportOutput))return;
            reaperExportOutputPending=true;
        }
        reaperExportCompletionReached.store(true,std::memory_order_release);
        return;
    }
    aion::WavExport output;
    if(reaperExportOutputPending){
        output=std::move(reaperExportOutput);reaperExportOutputPending=false;
    }else if(!engine.popExport(output))return;
    const auto fail=[&](const juce::String& why){
        reaperExportState="failed";reaperExportStatus=why;reaperExportBusy=false;reaperExportWrite.reset();
        reaperExportOutputPending=false;
    };
    if(engine.generation()!=reaperExportGeneration||output.generation!=reaperExportGeneration)
        return fail("REAPER export cancelled: audio configuration changed");
    if(output.bytes.empty()||output.waveformId!=reaperExportWaveform)
        return fail("REAPER export cancelled: loop changed during export; retry");
    if(!std::isfinite(output.sampleRate)||output.sampleRate!=reaperExportRate)
        return fail("REAPER export cancelled: session sample rate changed; retry");
    {
        std::lock_guard guard(midiSettingsMutex);
        for(unsigned n=0;n<8&&engine.popView(latest);++n){}
        std::string refusal;
        const auto& track=latest.tracks[reaperExportTrack];
        if(latest.generation!=reaperExportGeneration
            ||!aion::reaper::loopExportable(static_cast<int>(track.state),track.length,track.waveformId,
                track.stopPending,track.stuttering,track.finalizationFailed,track.startDelay,refusal))
            return fail("REAPER export cancelled: "+juce::String(refusal.empty()
                ?"loop is no longer available":refusal));
        if(track.waveformId!=reaperExportWaveform)
            return fail("REAPER export cancelled: loop changed during export; retry");
        if(!std::isfinite(latest.sampleRate)||latest.sampleRate!=reaperExportRate)
            return fail("REAPER export cancelled: session sample rate changed; retry");
        if(!std::isfinite(latest.sync.settings.bpm)||std::abs(latest.sync.settings.bpm-reaperExportBpm)>1e-9)
            return fail("REAPER export cancelled: session tempo changed; retry");
        if(trackNames[reaperExportTrack]!=reaperExportName)
            return fail("REAPER export cancelled: loop name changed; retry");
    }
    aion::reaper::SingleLoopProject project;
    project.trackName=reaperExportName.toStdString();
    project.bpm=reaperExportBpm;project.sampleRate=reaperExportRate;
    project.lengthFrames=reaperExportLengthFrames;project.startOffsetFrames=reaperExportOffsetFrames;
    project.mediaFilename=reaperExportMedia.getFileName().toStdString();
    std::string text,error;
    if(!aion::reaper::buildProject(project,text,error))
        return fail("REAPER export cancelled: "+juce::String(error));
    auto write=std::make_shared<ReaperExportWriteResult>();
    const auto projectFile=reaperExportProject,mediaFile=reaperExportMedia;
    const auto injected=static_cast<ReaperExportInjectedFailure>(
        reaperExportFailureInjection.exchange(0,std::memory_order_acq_rel));
    std::vector<std::uint8_t> wav(std::move(output.bytes));
    try {
        exportWriter.addJob([write,projectFile,mediaFile,injected,wav=std::move(wav),text=std::move(text)]() mutable {
            const auto fail=[&](const juce::String& why){
                write->error=why;write->status.store(2,std::memory_order_release);
            };
            try {
                if(projectFile.exists()||mediaFile.exists())
                    return fail("REAPER export refused: destination already exists");
                juce::TemporaryFile projectTemp(projectFile),mediaTemp(mediaFile);
                juce::String writeError;
                const auto writeAll=[&](const juce::File& file,const void* data,std::size_t size){
                    juce::FileOutputStream stream(file);
                    if(!stream.openedOk()){
                        writeError="open failed: "+stream.getStatus().getErrorMessage();
                        return false;
                    }
                    if(size&&!stream.write(data,static_cast<int>(size))){
                        writeError="write failed";
                        return false;
                    }
                    stream.flush();
                    if(stream.getStatus().failed()){
                        writeError=stream.getStatus().getErrorMessage();
                        return false;
                    }
                    return true;
                };
                if(injected==ReaperExportInjectedFailure::mediaWrite){
                    writeError="injected write failure";
                    return fail("REAPER export failed: could not write the media file: "+writeError);
                }
                if(!writeAll(mediaTemp.getFile(),wav.data(),wav.size()))
                    return fail("REAPER export failed: could not write the media file: "+writeError);
                if(injected==ReaperExportInjectedFailure::projectWrite){
                    writeError="injected write failure";
                    return fail("REAPER export failed: could not write the project file: "+writeError);
                }
                if(!writeAll(projectTemp.getFile(),text.data(),text.size()))
                    return fail("REAPER export failed: could not write the project file: "+writeError);
                if(injected==ReaperExportInjectedFailure::destinationAppears)
                    mediaFile.replaceWithText("competing export destination");
                if(projectFile.exists()||mediaFile.exists())
                    return fail("REAPER export refused: destination appeared during export");
                if(!mediaTemp.overwriteTargetFileWithTemporary())
                    return fail("REAPER export failed: could not publish the media file");
                bool publishedProject=false;
                if(injected==ReaperExportInjectedFailure::projectPublish
                    ||injected==ReaperExportInjectedFailure::mediaCleanup){
                    // Simulate a failed project rename after the media has already
                    // been published. The cleanup-failure case also makes the
                    // published media undeletable on platforms where the read-only
                    // attribute blocks deletion.
                    if(injected==ReaperExportInjectedFailure::mediaCleanup)
                        mediaFile.setReadOnly(true);
                }else{
                    publishedProject=projectTemp.overwriteTargetFileWithTemporary();
                }
                if(!publishedProject){
                    const bool cleaned=mediaFile.deleteFile();
                    return fail(cleaned?"REAPER export failed: could not publish the project file"
                        :"REAPER export failed: could not publish the project file or remove the media file");
                }
                write->status.store(1,std::memory_order_release);
            }catch(...){
                fail("REAPER export failed: unexpected file error");
            }
        });
    }catch(...){
        return fail("REAPER export failed: could not start the writer");
    }
    reaperExportWrite=write;
    reaperExportState="writing";
    reaperExportStatus="Writing REAPER project";
}
void AionProcessor::clearReaperPerformanceState(){
    for(auto& track:reaperPerformanceTracks)
        if(track.tempFile!=juce::File{})track.tempFile.deleteFile();
    reaperPerformanceTracks.clear();
    reaperPerformanceNext=0;
    reaperPerformanceAwaitingWrite=false;
    reaperPerformancePendingExport=false;
    reaperPerformanceProjectText.clear();
    reaperPerformanceFailureInjection=0;
}
void AionProcessor::failReaperExport(const juce::String& why){
    reaperExportState="failed";
    reaperExportStatus=why;
    reaperExportBusy=false;
    reaperExportWrite.reset();
    reaperExportOutputPending=false;
    clearReaperPerformanceState();
    clearReaperMasterState();
}
bool AionProcessor::reaperDestinationsAvailable(const juce::File& project,
    const std::vector<juce::File>& media, juce::String& error){
    if(project==juce::File{}||project.getFileName().isEmpty()){
        error="REAPER export could not derive a project file name";return false;
    }
    if(project.exists()||project.isDirectory()){
        error="REAPER export refused: destination already exists";return false;
    }
    if(media.empty()){
        error="REAPER export refused: session has no committed stopped loops";return false;
    }
    std::vector<juce::File> seen;
    for(const auto& file:media){
        if(file==juce::File{}||file.getFileName().isEmpty()){
            error="REAPER export could not derive a media file name";return false;
        }
        if(file==project){
            error="REAPER export could not derive distinct project and media paths";return false;
        }
        for(const auto& earlier:seen)
            if(earlier==file){
                error="REAPER export could not derive distinct media file names";return false;
            }
        if(file.exists()||file.isDirectory()){
            error="REAPER export refused: destination already exists";return false;
        }
        seen.push_back(file);
    }
    error.clear();
    return true;
}
bool AionProcessor::validateReaperPerformanceCompletion(juce::String& error){
    aion::EngineView view{};
    {
        std::lock_guard guard(midiSettingsMutex);
        for(unsigned n=0;n<8&&engine.popView(view);++n)latest=view;
        if(engine.generation()!=reaperExportGeneration||latest.generation!=reaperExportGeneration){
            error="audio configuration changed";return false;
        }
        if(!std::isfinite(latest.sampleRate)||latest.sampleRate!=reaperExportRate){
            error="session sample rate changed; retry";return false;
        }
        if(!std::isfinite(latest.sync.settings.bpm)
            ||std::abs(latest.sync.settings.bpm-reaperExportBpm)>1e-9){
            error="session tempo changed; retry";return false;
        }
        std::array<bool,aion::LoopBank::trackCount> captured{};
        for(const auto& track:reaperPerformanceTracks){
            captured[track.track]=true;
            const auto& loop=latest.tracks[track.track];
            std::string refusal;
            bool include=false;
            if(!aion::reaper::performanceLoopExportable(static_cast<int>(loop.state),
                    loop.length,loop.waveformId,loop.stopPending,loop.stuttering,
                    loop.finalizationFailed,loop.startDelay,include,refusal)||!include){
                error=juce::String("loop ")+juce::String(static_cast<int>(track.track)+1)
                    +": "+(refusal.empty()?"loop is no longer available":refusal);
                return false;
            }
            if(loop.waveformId!=track.waveformId){
                error="loop changed during export; retry";return false;
            }
            if(loop.length!=track.lengthFrames){
                error="loop length changed during export; retry";return false;
            }
            const auto offset=std::min<std::uint64_t>(static_cast<std::uint64_t>(std::llround(
                std::clamp(loop.startDelay,0.0,1.0)*static_cast<double>(loop.length))),loop.length);
            if(offset!=track.offsetFrames){
                error="loop start offset changed during export; retry";return false;
            }
            if(loop.volume!=track.volume){
                error="loop volume changed during export; retry";return false;
            }
            if(loop.pan!=track.pan){
                error="loop pan changed during export; retry";return false;
            }
            if(loop.muted!=track.muted){
                error="loop mute changed during export; retry";return false;
            }
            if(loop.solo!=track.solo){
                error="loop solo changed during export; retry";return false;
            }
            if(trackNames[track.track]!=track.name){
                error="loop name changed; retry";return false;
            }
        }
        for(unsigned track=0;track<aion::LoopBank::trackCount;++track){
            if(captured[track])continue;
            const auto& loop=latest.tracks[track];
            if(loop.state!=aion::LoopState::empty||loop.length||loop.waveformId){
                error="session loops changed during export; retry";return false;
            }
        }
    }
    error.clear();
    return true;
}
void AionProcessor::scheduleReaperPerformanceProjectWrite(){
    struct PendingMedia {juce::File media,temp;};
    std::vector<PendingMedia> tracks;
    tracks.reserve(reaperPerformanceTracks.size());
    for(const auto& track:reaperPerformanceTracks)
        tracks.push_back({track.mediaFile,track.tempFile});
    auto write=std::make_shared<ReaperExportWriteResult>();
    const auto projectFile=reaperExportProject;
    const auto injected=static_cast<ReaperExportInjectedFailure>(reaperPerformanceFailureInjection);
    std::string text=reaperPerformanceProjectText;
    try {
        exportWriter.addJob([write,projectFile,tracks=std::move(tracks),injected,
                text=std::move(text)]() mutable {
            const auto fail=[&](const juce::String& why){
                write->error=why;write->status.store(2,std::memory_order_release);
            };
            std::vector<juce::File> published;
            juce::File projectTemp;
            const auto cleanupTemps=[&](){
                for(auto& track:tracks)track.temp.deleteFile();
                if(projectTemp!=juce::File{})projectTemp.deleteFile();
            };
            const auto cleanupPublished=[&](){
                bool all=true;
                for(auto& file:published)
                    if(file.existsAsFile())all=file.deleteFile()&&all;
                published.clear();
                return all;
            };
            try {
                if(projectFile.exists()||projectFile.isDirectory()){
                    cleanupTemps();
                    return fail("REAPER export refused: destination appeared during export");
                }
                for(const auto& track:tracks)
                    if(track.media.exists()||track.media.isDirectory()){
                        cleanupTemps();
                        return fail("REAPER export refused: destination appeared during export");
                    }
                projectTemp=projectFile.getParentDirectory().getChildFile(
                    projectFile.getFileName()+"_temp_"+juce::Uuid().toString());
                juce::String writeError;
                if(injected==ReaperExportInjectedFailure::projectWrite){
                    cleanupTemps();
                    return fail("REAPER export failed: could not write the project file: injected write failure");
                }
                if(!writeReaperFile(projectTemp,text.data(),text.size(),writeError)){
                    cleanupTemps();
                    return fail("REAPER export failed: could not write the project file: "+writeError);
                }
                if(injected==ReaperExportInjectedFailure::destinationAppears&&!tracks.empty())
                    tracks.front().media.replaceWithText("competing export destination");
                for(auto& track:tracks){
                    if(track.media.exists()||track.media.isDirectory()){
                        cleanupTemps();
                        const bool cleaned=cleanupPublished();
                        return fail(cleaned?"REAPER export refused: destination appeared during export"
                            :"REAPER export refused: destination appeared and its media could not be removed");
                    }
                    if(!track.temp.moveFileTo(track.media)){
                        cleanupTemps();
                        const bool cleaned=cleanupPublished();
                        return fail(cleaned?"REAPER export failed: could not publish a media file"
                            :"REAPER export failed: could not publish a media file or remove the published media");
                    }
                    published.push_back(track.media);
                }
                bool publishedProject=false;
                if(injected==ReaperExportInjectedFailure::projectPublish
                    ||injected==ReaperExportInjectedFailure::mediaCleanup){
                    // Simulate a failed project rename after every media file has
                    // been published. The cleanup case makes the first published
                    // media undeletable where the read-only attribute blocks it.
                    if(injected==ReaperExportInjectedFailure::mediaCleanup&&!published.empty())
                        published.front().setReadOnly(true);
                }else{
                    if(projectFile.exists()||projectFile.isDirectory()){
                        cleanupTemps();
                        const bool cleaned=cleanupPublished();
                        return fail(cleaned?"REAPER export refused: destination appeared during export"
                            :"REAPER export refused: destination appeared and its media could not be removed");
                    }
                    publishedProject=projectTemp.moveFileTo(projectFile);
                }
                if(!publishedProject){
                    cleanupTemps();
                    const bool cleaned=cleanupPublished();
                    return fail(cleaned?"REAPER export failed: could not publish the project file"
                        :"REAPER export failed: could not publish the project file or remove the media files");
                }
                write->status.store(1,std::memory_order_release);
            }catch(...){
                cleanupTemps();
                const bool cleaned=cleanupPublished();
                fail(cleaned?"REAPER export failed: unexpected file error"
                    :"REAPER export failed: unexpected file error or could not remove the media files");
            }
        });
    }catch(...){
        failReaperExport("REAPER export failed: could not start the writer");
        return;
    }
    reaperExportWrite=write;
    reaperExportState="writing";
    reaperExportStatus="Writing REAPER project or media";
}
void AionProcessor::serviceReaperPerformanceExport(){
    if(reaperExportState=="writing"){
        const auto written=reaperExportWrite?reaperExportWrite->status.load(std::memory_order_acquire):2;
        if(written==0)return;
        const auto error=reaperExportWrite&&reaperExportWrite->error.isNotEmpty()
            ?reaperExportWrite->error:juce::String("REAPER export failed");
        reaperExportWrite.reset();
        clearReaperPerformanceState();
        reaperExportBusy=false;
        if(written==1){
            reaperExportState="saved";
            reaperExportStatus="REAPER performance project saved: "+reaperExportProject.getFileName();
        }else{
            reaperExportState="failed";
            reaperExportStatus=error;
        }
        return;
    }
    if(reaperExportState!="preparing")return;
    if(reaperPerformanceAwaitingWrite){
        const auto written=reaperExportWrite?reaperExportWrite->status.load(std::memory_order_acquire):2;
        if(written==0)return;
        const auto error=reaperExportWrite&&reaperExportWrite->error.isNotEmpty()
            ?reaperExportWrite->error:juce::String("REAPER export failed: could not write a media file");
        reaperExportWrite.reset();
        reaperPerformanceAwaitingWrite=false;
        if(written!=1){failReaperExport(error);return;}
    }
    if(reaperPerformanceNext>=reaperPerformanceTracks.size()){
        juce::String error;
        if(!validateReaperPerformanceCompletion(error)){
            failReaperExport("REAPER export cancelled: "+error);
            return;
        }
        scheduleReaperPerformanceProjectWrite();
        return;
    }
    if(!reaperPerformancePendingExport){
        const auto& track=reaperPerformanceTracks[reaperPerformanceNext];
        if(!engine.enqueueExport({track.track,reaperExportGeneration,track.waveformId,
                false,aion::WavEncoding::pcm16})){
            failReaperExport("REAPER export unavailable: audio is not ready");
            return;
        }
        reaperPerformancePendingExport=true;
    }
    if(reaperExportPauseForTest.load(std::memory_order_acquire)){
        if(!reaperExportOutputPending){
            if(!engine.popExport(reaperExportOutput))return;
            reaperExportOutputPending=true;
        }
        reaperExportCompletionReached.store(true,std::memory_order_release);
        return;
    }
    aion::WavExport output;
    if(reaperExportOutputPending){
        output=std::move(reaperExportOutput);reaperExportOutputPending=false;
    }else if(!engine.popExport(output))return;
    reaperPerformancePendingExport=false;
    const auto index=reaperPerformanceNext;
    const auto& track=reaperPerformanceTracks[index];
    if(output.bytes.empty()||output.waveformId!=track.waveformId
        ||engine.generation()!=reaperExportGeneration||output.generation!=reaperExportGeneration){
        failReaperExport("REAPER export cancelled: loop changed during export; retry");
        return;
    }
    if(!std::isfinite(output.sampleRate)||output.sampleRate!=reaperExportRate){
        failReaperExport("REAPER export cancelled: session sample rate changed; retry");
        return;
    }
    auto write=std::make_shared<ReaperExportWriteResult>();
    const auto mediaFile=track.mediaFile,tempFile=track.tempFile;
    const auto injected=static_cast<ReaperExportInjectedFailure>(reaperPerformanceFailureInjection);
    std::vector<std::uint8_t> wav(std::move(output.bytes));
    try {
        exportWriter.addJob([write,mediaFile,tempFile,injected,
                order=static_cast<unsigned>(index),wav=std::move(wav)]() mutable {
            const auto fail=[&](const juce::String& why){
                write->error=why;write->status.store(2,std::memory_order_release);
            };
            try {
                if(mediaFile.exists()||mediaFile.isDirectory())
                    return fail("REAPER export refused: destination already exists");
                if(injected==ReaperExportInjectedFailure::mediaWrite
                    ||(injected==ReaperExportInjectedFailure::mediaWriteLater&&order==1))
                    return fail("REAPER export failed: could not write the media file: injected write failure");
                juce::String writeError;
                if(!writeReaperFile(tempFile,wav.data(),wav.size(),writeError)){
                    tempFile.deleteFile();
                    return fail("REAPER export failed: could not write the media file: "+writeError);
                }
                if(mediaFile.exists()||mediaFile.isDirectory()){
                    tempFile.deleteFile();
                    return fail("REAPER export refused: destination appeared during export");
                }
                write->status.store(1,std::memory_order_release);
            }catch(...){
                tempFile.deleteFile();
                fail("REAPER export failed: unexpected file error");
            }
        });
    }catch(...){
        failReaperExport("REAPER export failed: could not start the writer");
        return;
    }
    reaperExportWrite=write;
    reaperPerformanceAwaitingWrite=true;
    ++reaperPerformanceNext;
    reaperExportStatus="Writing REAPER media";
}
juce::String AionProcessor::loadedLoopNameForTest(const juce::String& fileName){return loadLoopLabel(fileName);}
bool AionProcessor::beginLoadFile(unsigned track,std::uint64_t clearEpoch,std::uint32_t generation,const juce::String& path,std::optional<std::uint64_t> pinnedBarrier,std::optional<std::uint64_t> pinnedNameSerial){
    // Resolve any prior accepted-name intent from the available view, then make
    // this admission the single owner of the pending slot.
    serviceLoadNaming();
    pendingLoadName={};
    loadWaveformId=0;loadLength=0;loadRequest=0;
    if(track>=aion::LoopBank::trackCount){loadBusy=false;loadStatus="WAV load failed: invalid loop";return false;}
    const auto intentNameSerial=pinnedNameSerial.value_or(nameSerials[track]);
    if(generation==0||generation!=engine.generation()||engine.generation()==0){
        loadBusy=false;loadStatus="WAV load failed: audio configuration changed";return false;
    }
    if(path.isEmpty()||path.getNumBytesAsUTF8()>4096){
        loadBusy=false;loadStatus="WAV load failed: invalid file path";return false;
    }
    const juce::File file=juce::File::isAbsolutePath(path)?juce::File(path)
        :juce::File::getCurrentWorkingDirectory().getChildFile(path);
    // Existence, size and the capped read belong to the owned worker. Do not
    // probe a (possibly slow or growing) file from the message owner.
    double admittedRate=0;
    std::uint32_t admittedCapacity=0;
    {
        std::lock_guard guard(midiSettingsMutex);
        for(unsigned n=0;n<8&&engine.popView(latest);++n){}
        const auto current=engine.generation();
        const bool currentTarget=current&&current==generation&&latest.generation==current
            &&latest.tracks[track].clearEpoch==clearEpoch
            &&latest.tracks[track].state==aion::LoopState::empty
            &&!latest.tracks[track].length;
        if(!currentTarget){loadBusy=false;loadStatus="WAV load rejected: loop changed or is not empty";return false;}
        if(eqRestorePending||compressorRestorePending||chainRestorePending||arpRestorePending||driveRestorePending){
            loadBusy=false;loadStatus="WAV load unavailable: wait for the effect state restore";return false;
        }
        // Pin the authority now. Preparation, submission and audio adoption all
        // compare against these values instead of asking for the current rate
        // or generation again after a possible reconfigure.
        admittedRate=engine.sampleRate();
        admittedCapacity=engine.loadCapacityFrames();
        if(!(admittedRate>0)||!admittedCapacity){
            loadBusy=false;loadStatus="WAV load failed: audio configuration changed";return false;
        }
    }
    // The slot stays owned by a cancelling/completing preparation until its
    // worker publishes a terminal state and the message timer reaps it. Never
    // join a live read here: a new request is rejected promptly as busy.
    if(loadWorkerState.load(std::memory_order_acquire)!=0){
        loadWorkerCancel.store(true,std::memory_order_release);
        loadBusy=false;
        loadStatus="WAV load unavailable: previous preparation is still finishing";
        return false;
    }
    // Pin the cancellation barrier at admission. A picker completion carries the
    // revision captured when its intent opened; a direct CLI/GUI path pins now.
    const auto cancellation=pinnedBarrier.value_or(engine.loadCancellation());
    if(pinnedBarrier&&cancellation!=engine.loadCancellation()){
        loadBusy=false;loadStatus="WAV load cancelled";
        return false;
    }
    try {
        loadPreparation=std::make_unique<LoadPreparation>();
    } catch(...) {
        loadBusy=false;loadStatus="WAV load failed: not enough memory to prepare the file";return false;
    }
    auto& preparation=*loadPreparation;
    preparation.requestId=++loadRequestCounter;
    preparation.generation=generation;
    preparation.cancellation=cancellation;
    preparation.sampleRate=admittedRate;
    preparation.capacityFrames=admittedCapacity;
    preparation.track=track;preparation.clearEpoch=clearEpoch;
    preparation.file=file;preparation.name=file.getFileName();
    preparation.bytes.clear();preparation.decoded={};preparation.decodeStatus=aion::WavDecodeStatus::empty;
    preparation.readStatus=LoadReadStatus::pending;
    loadPauseReached.store(false,std::memory_order_release);
    loadHoldReached.store(false,std::memory_order_release);
    loadWorkerCancel.store(false,std::memory_order_release);
    loadWorkerStale.store(false,std::memory_order_release);
    loadWorkerState.store(1,std::memory_order_release);
    try {
        loadWorker=std::thread([this]{runLoadPreparation();});
    } catch(...) {
        loadWorkerState.store(0,std::memory_order_release);
        loadPreparation.reset();
        loadBusy=false;loadStatus="WAV load failed: could not start preparation";return false;
    }
    {
        std::lock_guard guard(midiSettingsMutex);
        loadBusy=true;loadRequest=preparation.requestId;loadGeneration=generation;loadTrack=track;
        loadNameSerial=intentNameSerial;
        loadRate=admittedRate;loadWaveformId=0;loadLength=0;loadSourceChannels=2;
        loadName=preparation.name;
        loadStatus="Loading WAV: "+loadName;
    }
    startTimer(25); // Keep completion service moving even without another RPC.
    return true;
}
void AionProcessor::joinLoadWorker() noexcept {
    if(loadWorker.joinable())loadWorker.join();
}
void AionProcessor::readLoadPreparation(LoadPreparation& preparation){
    preparation.readStatus=LoadReadStatus::readFailed;
    juce::FileInputStream stream(preparation.file);
    if(!stream.openedOk()){
        preparation.readStatus=preparation.file.exists()?LoadReadStatus::readFailed:LoadReadStatus::notFound;
        return;
    }
    const auto reported=stream.getTotalLength();
    if(reported<=0){preparation.readStatus=LoadReadStatus::empty;return;}
    if(reported>maxLoadBytes){preparation.readStatus=LoadReadStatus::tooLarge;return;}
    constexpr std::size_t chunk=1u<<20;
    auto& bytes=preparation.bytes;bytes.clear();
    // Start with the observed size, then keep reading only while the file grows,
    // never beyond the admitted cap. Cancellation is checked between chunks.
    bytes.resize(static_cast<std::size_t>(reported));
    std::size_t total=0;
    for(;;){
        if(loadWorkerCancel.load(std::memory_order_acquire)
            ||preparation.cancellation!=engine.loadCancellation()){
            preparation.readStatus=LoadReadStatus::cancelled;bytes.clear();return;
        }
        if(total==bytes.size()){
            if(static_cast<std::size_t>(maxLoadBytes)+1u<=total)break;
            const auto grow=std::min<std::size_t>(chunk,static_cast<std::size_t>(maxLoadBytes)+1u-total);
            bytes.resize(total+grow);
        }
        const auto want=std::min<std::size_t>(chunk,bytes.size()-total);
        const auto got=stream.read(bytes.data()+total,static_cast<int>(want));
        if(got<=0)break;
        total+=static_cast<std::size_t>(got);
        if(stream.isExhausted())break;
    }
    bytes.resize(total);
    if(total>static_cast<std::size_t>(maxLoadBytes)){
        bytes.clear();preparation.readStatus=LoadReadStatus::tooLarge;return;
    }
    if(!total){preparation.readStatus=LoadReadStatus::empty;return;}
    if(stream.getStatus().failed()){
        bytes.clear();preparation.readStatus=LoadReadStatus::readFailed;return;
    }
    preparation.readStatus=LoadReadStatus::ok;
}
void AionProcessor::runLoadPreparation() noexcept {
    auto* preparation=loadPreparation.get();
    if(!preparation){loadWorkerState.store(2,std::memory_order_release);return;}
    // Deterministic test gate: admission must never join while this is held.
    if(loadHoldForTest.load(std::memory_order_acquire)){
        loadHoldReached.store(true,std::memory_order_release);
        while(loadHoldForTest.load(std::memory_order_acquire))
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    try {
        if(loadFailAllocationForTest.exchange(false,std::memory_order_acq_rel))throw std::bad_alloc();
        const auto cancelled=[&]{
            return loadWorkerCancel.load(std::memory_order_acquire)
                ||preparation->cancellation!=engine.loadCancellation();
        };
        readLoadPreparation(*preparation);
        if(preparation->readStatus==LoadReadStatus::ok){
            if(loadPauseForTest.load(std::memory_order_acquire)){
                loadPauseReached.store(true,std::memory_order_release);
                while(loadPauseForTest.load(std::memory_order_acquire)&&!cancelled())
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            if(!cancelled())
                preparation->decodeStatus=aion::decodeWavPcmForRate(
                    std::span<const std::uint8_t>(preparation->bytes.data(),preparation->bytes.size()),
                    preparation->sampleRate,preparation->capacityFrames,preparation->decoded,
                    &loadWorkerCancel);
            else preparation->readStatus=LoadReadStatus::cancelled;
        }
    } catch(const std::bad_alloc&) {
        preparation->readStatus=LoadReadStatus::outOfMemory;
    } catch(...) {
        preparation->readStatus=LoadReadStatus::readFailed;
    }
    loadWorkerState.store(2,std::memory_order_release);
}
void AionProcessor::serviceLoadPreparation(){
    if(loadWorkerState.load(std::memory_order_acquire)==1&&loadPreparation
        &&loadPreparation->cancellation!=engine.loadCancellation())
        loadWorkerCancel.store(true,std::memory_order_release);
    if(loadWorkerState.load(std::memory_order_acquire)!=2)return;
    joinLoadWorker();
    auto preparation=std::move(loadPreparation);
    loadWorkerState.store(0,std::memory_order_release);
    if(!preparation)return;
    // prepareToPlay updates the message-visible load state under this same
    // mutex, so the terminal reconciliation cannot interleave with it.
    std::lock_guard guard(midiSettingsMutex);
    const bool stale=loadWorkerStale.exchange(false,std::memory_order_acq_rel);
    const bool cancelled=loadWorkerCancel.exchange(false,std::memory_order_acq_rel)
        ||preparation->cancellation!=engine.loadCancellation();
    if(stale||preparation->generation!=engine.generation()||preparation->sampleRate!=engine.sampleRate()){
        loadBusy=false;loadRequest=0;loadWaveformId=0;loadLength=0;
        loadStatus="WAV load cancelled: audio configuration changed";return;
    }
    if(cancelled){
        loadBusy=false;loadRequest=0;loadWaveformId=0;loadLength=0;
        loadStatus="WAV load cancelled";return;
    }
    if(preparation->readStatus!=LoadReadStatus::ok){
        loadBusy=false;
        switch(preparation->readStatus){
            case LoadReadStatus::notFound:loadStatus="WAV load failed: file not found";break;
            case LoadReadStatus::empty:loadStatus="WAV load failed: empty file";break;
            case LoadReadStatus::tooLarge:loadStatus="WAV load failed: file is too large";break;
            case LoadReadStatus::outOfMemory:loadStatus="WAV load failed: not enough memory to prepare the file";break;
            case LoadReadStatus::cancelled:loadStatus="WAV load cancelled";break;
            default:loadStatus="WAV load failed: could not read the file";break;
        }
        return;
    }
    if(preparation->decodeStatus!=aion::WavDecodeStatus::ok){
        loadBusy=false;
        if(const auto* message=loadDecodeMessage(preparation->decodeStatus))loadStatus=message;
        else loadStatus=juce::String("WAV load rejected: ")+aion::wavDecodeStatusName(preparation->decodeStatus);
        return;
    }
    {
        for(unsigned n=0;n<8&&engine.popView(latest);++n){}
        const auto current=engine.generation();
        const auto& target=latest.tracks[preparation->track];
        const bool currentTarget=current&&current==preparation->generation
            &&preparation->sampleRate==engine.sampleRate()&&latest.generation==current
            &&target.clearEpoch==preparation->clearEpoch
            &&target.state==aion::LoopState::empty&&!target.length;
        if(!currentTarget){
            loadBusy=false;loadStatus="WAV load rejected: loop changed or is not empty";return;
        }
        if(eqRestorePending||compressorRestorePending||chainRestorePending||arpRestorePending||driveRestorePending){
            loadBusy=false;loadStatus="WAV load unavailable: wait for the effect state restore";return;
        }
        if(preparation->cancellation!=engine.loadCancellation()){
            loadBusy=false;loadRequest=0;loadWaveformId=0;loadLength=0;
            loadStatus="WAV load cancelled";return;
        }
        const auto channels=preparation->decoded.channels;
        const auto requestId=preparation->requestId;
        if(!engine.enqueueLoad(preparation->track,preparation->clearEpoch,preparation->generation,
                preparation->sampleRate,channels,std::move(preparation->decoded.left),
                std::move(preparation->decoded.right),requestId,preparation->cancellation)){
            loadBusy=false;loadStatus="WAV load failed: audio admission unavailable";return;
        }
        loadSourceChannels=static_cast<std::uint8_t>(channels);
        loadRate=preparation->sampleRate;
        loadStatus="Loading WAV: "+loadName;
    }
}
unsigned AionProcessor::beginLoadChooserInternal(unsigned track,std::uint64_t clearEpoch,std::uint32_t generation,bool launch){
    if(track>=aion::LoopBank::trackCount||loadBusy||loadChooserOpen||loadWorkerState.load(std::memory_order_acquire)!=0)return 0;
    if(generation==0||generation!=engine.generation()||engine.generation()==0)return 0;
    {
        std::lock_guard guard(midiSettingsMutex);
        for(unsigned n=0;n<8&&engine.popView(latest);++n){}
        reconcileLoopNamesLocked();
        serviceLoadNameLocked();
        const auto current=engine.generation();
        if(!current||current!=generation||latest.generation!=current
            ||latest.tracks[track].clearEpoch!=clearEpoch
            ||latest.tracks[track].state!=aion::LoopState::empty
            ||latest.tracks[track].length)return 0;
    }
    loadChooser.reset();
    loadBusy=true;loadChooserOpen=true;
    loadChooserTrack=track;loadChooserEpoch=clearEpoch;loadChooserGeneration=generation;
    loadChooserCancellation=engine.loadCancellation();
    pendingLoadName={}; // This picker intent replaces any older completed-name slot.
    loadNameSerial=nameSerials[track]; // Picker intent owns this name authority.
    loadRequest=0;loadWaveformId=0;loadLength=0;loadName.clear();
    loadStatus="Choose a 16-/24-bit PCM or 32-bit float WAV file";
    if(!++loadChooserToken)++loadChooserToken;
    ++loadSequence;
    if(launch)launchLoadChooser(loadChooserToken);
    return loadChooserToken;
}
void AionProcessor::launchLoadChooser(unsigned token){
    const std::weak_ptr<int> lifetime=loadLifetime;
    const auto sequence=loadSequence;
    if(loadPickerPathForTest.isNotEmpty()){
        // Test-host injection: deliver an explicit destination through the same
        // chooser completion/admission after the pending RPC reply.
        const auto path=loadPickerPathForTest;
        juce::MessageManager::callAsync([this,lifetime,sequence,token,path]{
            if(lifetime.expired()||sequence!=loadSequence)return;
            completeLoadChooser(token,juce::File(path));
        });
        return;
    }
    loadChooser=std::make_unique<juce::FileChooser>(
        "Load WAV into Loop "+juce::String(loadChooserTrack+1),
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),"*.wav");
    loadChooser->launchAsync(juce::FileBrowserComponent::openMode|juce::FileBrowserComponent::canSelectFiles,
        [this,lifetime,sequence,token](const juce::FileChooser& chooser){
            if(lifetime.expired()||sequence!=loadSequence)return;
            completeLoadChooser(token,chooser.getResult());
        });
}
void AionProcessor::completeLoadChooser(unsigned token,const juce::File& selected){
    if(!token||token!=loadChooserToken||!loadChooserOpen)return;
    loadChooserOpen=false;
    if(selected==juce::File{}||selected.getFullPathName().isEmpty()){
        loadBusy=false;loadStatus="WAV load cancelled";return;
    }
    if(loadChooserCancellation!=engine.loadCancellation()){
        // A STOP ALL barrier after this picker opened owns its intent. The old
        // completion must not start a fresh load from the current state.
        loadBusy=false;loadRequest=0;loadWaveformId=0;loadLength=0;
        loadStatus="WAV load cancelled";return;
    }
    const auto track=loadChooserTrack;
    const auto epoch=loadChooserEpoch;
    const auto generation=loadChooserGeneration;
    (void)beginLoadFile(track,epoch,generation,selected.getFullPathName(),loadChooserCancellation,loadNameSerial);
}
void AionProcessor::cancelLoadChooser(){
    if(loadChooserOpen){
        loadChooserOpen=false;++loadSequence;++loadChooserToken;
        loadChooser.reset();
        pendingLoadName={};
        loadBusy=false;loadStatus="WAV load cancelled";
        return;
    }
    if(loadWorkerState.load(std::memory_order_acquire)!=0){
        // Abandon preparation but let the owned worker finish its bounded read
        // or decode check; service/join owns the terminal cleanup.
        loadWorkerCancel.store(true,std::memory_order_release);
        pendingLoadName={};
        loadBusy=false;loadRequest=0;loadWaveformId=0;loadLength=0;
        loadStatus="WAV load cancelled";
    }
}
unsigned AionProcessor::beginLoadChooserForTest(unsigned track,std::uint64_t clearEpoch,std::uint32_t generation){
    return beginLoadChooserInternal(track,clearEpoch,generation,false);
}
void AionProcessor::completeLoadChooserForTest(unsigned token,const juce::String& path){
    completeLoadChooser(token,juce::File(path));
}
bool AionProcessor::loadChooserOpenForTest(){
    return loadChooserOpen;
}
void AionProcessor::cancelProjectSaveChooser(){
    if(projectSaveState!=ProjectSaveState::choosing)return;
    ++projectSaveChooserToken;projectSaveChooserOpen=false;projectSaveChooser.reset();
    finishProjectSave(ProjectSaveState::cancelled,"Project save cancelled");
}
void AionProcessor::cancelProjectSave(){
    if(projectSaveState==ProjectSaveState::choosing){cancelProjectSaveChooser();return;}
    if(!projectSaveJob)return;
    projectSaveCancelRequested=true;projectSaveJob->cancel.store(true,std::memory_order_release);
    // Never discard a ready S0 receipt here: serviceProjectSave pops the exact
    // request and settles cancellation. In-flight work observes the flag and
    // publishes a terminal cancelled result with the same identity.
    if(projectSaveState==ProjectSaveState::capturing)engine.requestProjectSnapshotCancellation();
    if(projectSaveState==ProjectSaveState::capturing||projectSaveState==ProjectSaveState::writing)
        projectSaveStatus="Cancelling project save";
}
bool AionProcessor::projectSavePendingReason(juce::String& reason){
    std::lock_guard guard(midiSettingsMutex);
    if(loadBusy||loadWorkerState.load(std::memory_order_acquire)!=0){
        reason="Project save refused: a WAV load is still in progress";return true;
    }
    if(reaperExportBusy){
        reason="Project save refused: a REAPER export is still in progress";return true;
    }
    if(fullPreset.active||fullPresetOwnerRestoring()){
        reason="Project save refused: a full-preset change is still being applied";return true;
    }
    if(effectsRestore.active||arpRestorePending||delayRestorePending||reverbRestorePending
        ||duskRestorePending||zigZRestorePending||grizRestorePending||eqRestorePending
        ||compressorRestorePending||chainRestorePending||driveRestorePending||afxRestorePending
        ||afxPending()||afxValuesPending()||arpOwner.restoring()||delayOwner.restoring()
        ||reverbOwner.restoring()){
        reason="Project save refused: an effect change is still being applied; retry when settled";return true;
    }
    if(midiSettings.learnTarget>=0||pendingMidiLearn){
        reason="Project save refused: MIDI learn is active; cancel it before saving";return true;
    }
    for(unsigned i=0;i<aion::LoopBank::trackCount;++i){
        if(eqPending[i]||compressorPending[i]||chainPending[i]||drivePending[i]
            ||duskPending[i].request||duskPending[i].clearing
            ||zigZPending[i].request||zigZPending[i].clearing
            ||grizPending[i].request||grizPending[i].clearing
            ||pendingDelayClears[i].request||pendingReverbClears[i].request
            ||pendingReverbShapes[i][0].active||pendingReverbShapes[i][1].active){
            reason="Project save refused: an effect edit is still awaiting audio acknowledgement; retry";return true;
        }
    }
    if(arpTempo.active){reason="Project save refused: a tempo edit is still awaiting audio acknowledgement; retry";return true;}
    reason={};return false;
}
bool AionProcessor::captureProjectMessageState(
        juce::MemoryBlock& state,std::array<juce::String,aion::LoopBank::trackCount>& names,
        std::array<std::uint64_t,aion::LoopBank::trackCount>& serials){
    getStateInformation(state);
    if(state.getSize()==0||state.getSize()>1024u*1024u)return false;
    std::lock_guard guard(midiSettingsMutex);
    names=trackNames;serials=nameSerials;
    return true;
}
void AionProcessor::finishProjectSave(ProjectSaveState state,const juce::String& status){
    projectSaveState=state;projectSaveStatus=status;projectSaveCancelRequested=false;
    projectSaveChooserOpen=false;
    if(state!=ProjectSaveState::choosing)projectSaveChooser.reset();
    if(state==ProjectSaveState::saved||state==ProjectSaveState::cancelled||state==ProjectSaveState::failed)
        projectSaveJob.reset();
}
unsigned AionProcessor::beginProjectSaveChooser(const juce::String& suggestedName,
                                                 bool projectNameExplicit){
    const auto token=++projectSaveChooserToken;
    projectSaveChooserGeneration=engine.generation();
    projectSaveChooserName=suggestedName;
    projectSaveChooserNameExplicit=projectNameExplicit;
    projectSaveChooserNameRevision=projectNameRevision;
    projectSaveChooserOpen=true;projectSaveState=ProjectSaveState::choosing;
    projectSaveStatus="Choose a project destination";
    return token;
}
void AionProcessor::launchProjectSaveChooser(unsigned token,const juce::String& suggestedName){
    const auto suggested=projectSuggestedFilename(suggestedName);
    try {
        if(projectSaveDestination){
            const std::weak_ptr<int> lifetime=projectSaveLifetime;
            projectSaveDestination(suggested,true,[this,lifetime,token,generation=projectSaveChooserGeneration](juce::File file){
                if(lifetime.expired()||projectSaveState!=ProjectSaveState::choosing||token!=projectSaveChooserToken)return;
                if(generation!=engine.generation()){
                    finishProjectSave(ProjectSaveState::failed,
                        "Project save cancelled: audio configuration changed while choosing");return;
                }
                completeProjectSaveChooser(token,file);
            });
            return;
        }
        projectSaveChooser=std::make_unique<juce::FileChooser>(
            "Save Aion project",juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile(suggested),
            "*.aionp");
        const std::weak_ptr<int> lifetime=projectSaveLifetime;
        projectSaveChooser->launchAsync(
            juce::FileBrowserComponent::saveMode|juce::FileBrowserComponent::canSelectFiles
                |juce::FileBrowserComponent::warnAboutOverwriting,
            [this,lifetime,token,generation=projectSaveChooserGeneration](const juce::FileChooser& chooser){
                if(lifetime.expired()||projectSaveState!=ProjectSaveState::choosing||token!=projectSaveChooserToken)return;
                if(generation!=engine.generation()){
                    finishProjectSave(ProjectSaveState::failed,
                        "Project save cancelled: audio configuration changed while choosing");return;
                }
                completeProjectSaveChooser(token,chooser.getResult());
            });
    } catch(...) {
        projectSaveChooser.reset();finishProjectSave(ProjectSaveState::failed,
            "Project save failed: could not open the save dialog");
    }
}
void AionProcessor::completeProjectSaveChooser(unsigned token,const juce::File& selected){
    if(projectSaveState!=ProjectSaveState::choosing||token!=projectSaveChooserToken)return;
    projectSaveChooserOpen=false;projectSaveChooser.reset();
    if(selected==juce::File{}){finishProjectSave(ProjectSaveState::cancelled,"Project save cancelled");return;}
    projectSaveState=ProjectSaveState::idle;projectSaveStatus={};
    auto result=juce::DynamicObject{};
    if(!admitProjectSave(selected,true,projectSaveChooserName,projectSaveChooserNameExplicit,
                         projectSaveChooserNameRevision,result)){
        finishProjectSave(ProjectSaveState::failed,result.getProperty("error").toString());
    }
}
bool AionProcessor::admitProjectSave(const juce::File& target,bool overwriteAuthorized,
                                     const juce::String& name,bool projectNameExplicit,
                                     std::uint64_t nameRevision,juce::DynamicObject& result){
    const auto fail=[&](const char* reason){result.setProperty("error",reason);return false;};
    if(projectSaveState==ProjectSaveState::capturing||projectSaveState==ProjectSaveState::writing
        ||projectSaveState==ProjectSaveState::choosing)return fail("A project save is already in progress");
    if(projectInspectAvailable(projectInspectState))
        return fail("A project inspect is already in progress");
    if(projectOpenAvailable(projectOpenState)||projectOpenState==ProjectOpenState::choosing)
        return fail("A project open is already in progress");
    juce::String refusal;
    if(projectSavePendingReason(refusal))return fail(refusal.toRawUTF8());
    if(!juce::File::isAbsolutePath(target.getFullPathName())||target.getFileName().isEmpty())
        return fail("Project path must be absolute and name a file");
    const auto parent=target.getParentDirectory();
    if(!parent.isDirectory())return fail("Project destination folder does not exist");
    if(target.isDirectory())return fail("Project destination is a directory");
    if(target.existsAsFile()&&!overwriteAuthorized)
        return fail("Project destination exists; authorize overwrite");
    juce::String nameError;
    if(!validProjectName(name,nameError))return fail(nameError.toRawUTF8());
    // A valid foreground save owns the boundary. Cancel the background recovery;
    // the admitted save waits for its exact cancellation to settle before it
    // requests the single S0 snapshot, so this never reports a user-visible
    // refusal and never races the autosave's in-flight request.
    const bool autosaveBusy=projectAutosaveState==ProjectAutosaveState::capturing
        ||projectAutosaveState==ProjectAutosaveState::writing;
    if(autosaveBusy)yieldProjectAutosaveForForeground();
    // Refresh the accepted view first; getStateInformation does another bounded
    // refresh and serializes the accepted caches without mutating audio.
    for(unsigned n=0;n<8&&engine.popView(latest);++n){}
    auto job=std::make_shared<ProjectSaveJob>();
    try {
        if(!captureProjectMessageState(job->state,job->names,job->nameSerials))
            return fail("Project state is unavailable or exceeds the 1 MiB limit");
        captureSamplerArchive(job->samplerClips);
        for(unsigned n=0;n<8&&engine.popView(latest);++n){}
    } catch(...) {return fail("Project save failed: out of memory while capturing state");}
    if(!latest.generation||latest.generation!=engine.generation())
        return fail("Project save unavailable: audio snapshot is not ready");
    if(!std::isfinite(latest.sampleRate)||latest.sampleRate<=0)
        return fail("Project save unavailable: invalid audio sample rate");
    job->target=target;job->overwriteAuthorized=overwriteAuthorized;job->projectName=name;
    job->projectNameExplicit=projectNameExplicit;job->projectNameRevision=nameRevision;
    job->expectedView=latest;job->generation=engine.generation();
    job->request=++projectSaveRequest;
    job->sequence=++projectSaveSequence;
    job->recentIntent=++projectRecentIntent;
    job->waitingForAutosave=autosaveBusy;
    job->injectedFailure.store(projectSaveFailureInjection.exchange(0,std::memory_order_acq_rel),
                               std::memory_order_release);
    job->holdForTest.store(projectSaveHoldForTest.load(std::memory_order_acquire),std::memory_order_release);
    job->commitHoldForTest.store(projectSaveCommitHold.load(std::memory_order_acquire),std::memory_order_release);
    job->publicationHoldForTest.store(projectSavePublicationHold.load(std::memory_order_acquire),std::memory_order_release);
    if(!job->waitingForAutosave){
        std::array<aion::LoopBank::ProjectSnapshotPin,aion::LoopBank::trackCount> pins{};
        for(unsigned id=0;id<aion::LoopBank::trackCount;++id){
            pins[id].clearEpoch=latest.tracks[id].clearEpoch;
            pins[id].waveformId=latest.tracks[id].waveformId;
        }
        if(!engine.requestProjectSnapshot(job->request,pins))
            return fail("Project save unavailable: snapshot request was refused; retry when settled");
    }
    projectSaveJob=std::move(job);
    projectSaveGeneration=projectSaveJob->generation;
    projectSaveChooserName=name;
    projectSaveChooserNameExplicit=projectNameExplicit;
    projectSaveState=ProjectSaveState::capturing;
    projectSaveStatus=autosaveBusy?"Waiting for autosave recovery to yield":"Capturing project snapshot";
    startTimer(25);
    result.setProperty("queued",true);
    result.setProperty("requestId",static_cast<juce::int64>(projectSaveRequest));
    return true;
}
bool AionProcessor::validateProjectSnapshot(const ProjectSaveJob& job,juce::String& reason){
    if(job.snapshot.status!=aion::LoopBank::ProjectSnapshotStatus::accepted){
        switch(job.snapshot.status){
            case aion::LoopBank::ProjectSnapshotStatus::busy:reason="Project save refused: capture or finalization is active";break;
            case aion::LoopBank::ProjectSnapshotStatus::stale:reason="Project save refused: the session changed; retry";break;
            case aion::LoopBank::ProjectSnapshotStatus::cancelled:reason="Project save cancelled";break;
            case aion::LoopBank::ProjectSnapshotStatus::outOfMemory:reason="Project save failed: out of memory";break;
            default:reason="Project save failed: snapshot unavailable";break;
        }
        return false;
    }
    if(job.snapshot.requestId!=job.request||job.snapshot.generation!=job.generation
        ||job.snapshot.sampleRate!=job.expectedView.sampleRate){
        reason="Project save refused: the audio snapshot changed; retry";return false;
    }
    for(unsigned id=0;id<aion::LoopBank::trackCount;++id){
        const auto& want=job.expectedView.tracks[id];
        const auto& got=job.snapshot.tracks[id];
        const bool same=got.clearEpoch==want.clearEpoch&&got.waveformId==want.waveformId
            &&got.sourceRevision==want.sourceRevision&&got.afxEpoch==want.afxEpoch
            &&got.fxSerial==want.fxScalarSerial&&got.arpRevision==want.arpSettingsRevision
            &&got.delayRevision==want.delaySettingsRevision&&got.reverbRevision==want.reverbSettingsRevision
            &&got.duskRevision==want.duskSettingsRevision&&got.zigZRevision==want.zigZSettingsRevision
            &&got.grizRevision==want.grizSettingsRevision
            &&got.eqRequest==want.eqRequest&&got.compressorRequest==want.compressorRequest
            &&got.driveRequest==want.driveRequest&&got.chainRequest==want.chainRequest
            &&got.arpRequest==want.arpRequest&&got.delayRequest==want.delayRequest
            &&got.reverbRequest==want.reverbRequest&&got.duskRequest==want.duskRequest
            &&got.zigZRequest==want.zigZRequest&&got.grizRequest==want.grizRequest
            &&got.present==(want.waveformId!=0)&&got.sourceChannels==want.sourceChannels
            &&got.length==want.length&&got.volume==want.volume&&got.feedback==want.feedback
            &&got.pan==want.pan&&got.playbackRate==want.playbackRate&&got.startDelay==want.startDelay
            &&got.originalBpm==want.originalBpm&&got.muted==want.muted&&got.reverse==want.reverse
            &&got.dynamicRecorded==want.dynamicRecorded;
        if(!same){reason="Project save refused: loop state changed during capture; retry";return false;}
    }
    juce::MemoryBlock after;
    std::array<juce::String,aion::LoopBank::trackCount> names{};
    std::array<std::uint64_t,aion::LoopBank::trackCount> serials{};
    if(!captureProjectMessageState(after,names,serials)){reason="Project state changed during capture; retry";return false;}
    if(after.getSize()!=job.state.getSize()
        ||(after.getSize()&&std::memcmp(after.getData(),job.state.getData(),after.getSize())!=0)
        ||names!=job.names||serials!=job.nameSerials){
        reason="Project save refused: names or native state changed during capture; retry";return false;
    }
    // Sampler clips are immutable once published, so their identity (not a PCM
    // copy) proves the archive still matches the session it was captured from.
    // The message-owner metadata view is enough; copying up to 320 MiB of clip
    // audio here would only add memory pressure without strengthening the check.
    {
        std::lock_guard guard(midiSettingsMutex);
        for(unsigned id=0;id<aion::samplerCapacity;++id){
            const auto& want=job.samplerClips[id];
            std::uint32_t frames=0;double clipRate=0;std::uint64_t clipId=0;
            const bool present=engine.samplerBank().adoptedClipInfo(id,frames,clipRate,clipId);
            if(want.present!=present||want.clipId!=clipId||want.sampleRate!=clipRate
                ||want.left.size()!=frames){
                reason="Project save refused: sampler state changed during capture; retry";return false;
            }
        }
    }
    if(engine.generation()!=job.generation){reason="Project save refused: audio configuration changed; retry";return false;}
    juce::String pending;if(projectSavePendingReason(pending)){reason=pending;return false;}
    reason={};return true;
}
void AionProcessor::runProjectSaveWorker(std::shared_ptr<ProjectSaveJob> job) noexcept {
    try {
        if(job->cancel.load(std::memory_order_acquire)){
            job->writeError=job->recovery?"Project autosave cancelled":"Project save cancelled";
            job->writeResult.store(3,std::memory_order_release);return;
        }
        if(job->createdUtc.isEmpty())job->createdUtc=juce::Time::getCurrentTime().toISO8601(true);
        std::vector<ProjectArchiveEntry> audio;
        audio.reserve(aion::LoopBank::trackCount+aion::samplerCapacity);
        for(unsigned id=0;id<aion::LoopBank::trackCount;++id){
            if(!job->snapshot.tracks[id].present)continue;
            ProjectArchiveEntry entry;projectWaveform(*job,id,entry);audio.push_back(std::move(entry));
        }
        for(unsigned id=0;id<aion::samplerCapacity;++id){
            if(!job->samplerClips[id].present)continue;
            ProjectArchiveEntry entry;projectSamplerWaveform(*job,id,entry);audio.push_back(std::move(entry));
        }
        ProjectArchiveEntry stateEntry;
        stateEntry.path="state.bin";
        stateEntry.bytes.assign(static_cast<const std::uint8_t*>(job->state.getData()),
                                static_cast<const std::uint8_t*>(job->state.getData())+job->state.getSize());
        stateEntry.sha256=sha256Hex(stateEntry.bytes);
        auto manifest=projectManifest(*job,audio,stateEntry.sha256);
        const auto manifestText=juce::JSON::toString(manifest,false);
        ProjectArchiveEntry manifestEntry;
        manifestEntry.path="manifest.json";
        const auto* utf8=manifestText.toRawUTF8();
        const auto bytes=static_cast<std::size_t>(manifestText.getNumBytesAsUTF8());
        manifestEntry.bytes.assign(reinterpret_cast<const std::uint8_t*>(utf8),
                                   reinterpret_cast<const std::uint8_t*>(utf8)+bytes);
        manifestEntry.sha256=sha256Hex(manifestEntry.bytes);
        std::vector<ProjectArchiveEntry> entries;
        entries.reserve(audio.size()+2);
        entries.push_back(std::move(manifestEntry));
        entries.push_back(std::move(stateEntry));
        for(auto& entry:audio)entries.push_back(std::move(entry));
        // Deterministic test gate: the snapshot PCM is already owned by this job,
        // so STOP ALL/DEL/re-prepare during this hold cannot free it.
        if(job->holdForTest.load(std::memory_order_acquire)){
            job->holdReached.store(true,std::memory_order_release);
            while(job->holdForTest.load(std::memory_order_acquire)
                  &&!job->cancel.load(std::memory_order_acquire))
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        juce::String error;
        if(job->cancel.load(std::memory_order_acquire)){
            job->writeError=job->recovery?"Project autosave cancelled":"Project save cancelled";
            job->writeResult.store(3,std::memory_order_release);return;
        }
        const auto validateRecovery=[owner=job->owner](const juce::File& file,juce::String& reason){
            return owner!=nullptr&&owner->validateProjectArchiveFile(file,reason);
        };
        if(!writeProjectArchive(*job,entries,validateRecovery,error)){
            job->writeError=error;
            job->writeResult.store(job->cancel.load(std::memory_order_acquire)?3:2,std::memory_order_release);
            return;
        }
        job->writeResult.store(1,std::memory_order_release);
    } catch(const std::bad_alloc&) {
        job->writeError=job->recovery?"Project autosave failed: out of memory":"Project save failed: out of memory";
        job->writeResult.store(2,std::memory_order_release);
    } catch(...) {
        job->writeError=job->recovery?"Project autosave failed: archive worker error":"Project save failed: archive worker error";
        job->writeResult.store(2,std::memory_order_release);
    }
}
void AionProcessor::serviceProjectSave(){
    if(!projectSaveJob)return;
    if(projectSaveState==ProjectSaveState::capturing){
        auto& job=*projectSaveJob;
        const bool cancelled=projectSaveCancelRequested
            ||job.cancel.load(std::memory_order_acquire);
        if(job.waitingForAutosave){
            if(cancelled){
                finishProjectSave(ProjectSaveState::cancelled,"Project save cancelled");return;
            }
            if(projectAutosaveState==ProjectAutosaveState::capturing
                ||projectAutosaveState==ProjectAutosaveState::writing){
                yieldProjectAutosaveForForeground();return;
            }
            std::array<aion::LoopBank::ProjectSnapshotPin,aion::LoopBank::trackCount> pins{};
            for(unsigned id=0;id<aion::LoopBank::trackCount;++id){
                pins[id].clearEpoch=job.expectedView.tracks[id].clearEpoch;
                pins[id].waveformId=job.expectedView.tracks[id].waveformId;
            }
            if(!engine.requestProjectSnapshot(job.request,pins)){
                finishProjectSave(ProjectSaveState::failed,
                    "Project save unavailable: snapshot request was refused; retry when settled");return;
            }
            job.waitingForAutosave=false;
            projectSaveStatus="Capturing project snapshot";
        }
        if(cancelled)engine.requestProjectSnapshotCancellation();
        // Always consume an S0 terminal receipt, including a ready result that an
        // earlier cancel raced. The response request id is the transaction
        // identity; a mismatch is never adopted.
        if(!job.validationPending){
            aion::LoopBank::ProjectSnapshotResult snapshot;
            if(engine.popProjectSnapshot(snapshot)){
                if(snapshot.requestId!=job.request){
                    finishProjectSave(ProjectSaveState::failed,
                        "Project save failed: snapshot request identity mismatch");return;
                }
                job.snapshot=std::move(snapshot);
                job.validationPending=true;
            }
        }
        if(!job.validationPending){
            // Prepare/destruction may retire a ready receipt or cancel in-flight
            // work before this job consumes it. Only settle once no S0 result can
            // strand the next save; otherwise wait for that result's identity.
            if(engine.generation()!=job.generation){
                engine.requestProjectSnapshotCancellation();
                if(engine.projectSnapshotIdle()){
                    finishProjectSave(ProjectSaveState::failed,
                        "Project save cancelled: audio configuration changed");return;
                }
            }
            return;
        }
        // The snapshot is now job-owned. Cancellation just drops those buffers;
        // S0 is already idle, so a fresh save can be admitted immediately.
        if(cancelled){
            finishProjectSave(ProjectSaveState::cancelled,"Project save cancelled");return;
        }
        if(engine.generation()!=job.generation){
            finishProjectSave(ProjectSaveState::failed,
                "Project save cancelled: audio configuration changed");return;
        }
        if(projectSaveValidationPause.load(std::memory_order_acquire)){
            projectSaveValidationReached.store(true,std::memory_order_release);return;
        }
        projectSaveValidationReached.store(false,std::memory_order_release);
        juce::String reason;
        if(!validateProjectSnapshot(job,reason)){
            finishProjectSave(job.snapshot.status==aion::LoopBank::ProjectSnapshotStatus::cancelled
                                  ?ProjectSaveState::cancelled:ProjectSaveState::failed,reason);
            return;
        }
        projectSaveState=ProjectSaveState::writing;
        projectSaveStatus="Writing project archive";
        job.holdForTest.store(projectSaveHoldForTest.load(std::memory_order_acquire),
                              std::memory_order_release);
        auto writerJob=projectSaveJob;
        try {
            projectWriter.addJob([writerJob]{AionProcessor::runProjectSaveWorker(writerJob);});
        } catch(...) {
            finishProjectSave(ProjectSaveState::failed,"Project save failed: could not start the writer");
        }
        return;
    }
    if(projectSaveState==ProjectSaveState::writing){
        const auto result=projectSaveJob->writeResult.load(std::memory_order_acquire);
        if(result==0)return;
        if(result==1){
            // D2b35: only an archive that actually published is remembered. A
            // cancelled/failed/older completion never reaches this point.
            rememberProjectRecent(projectSaveJob->target,projectSaveJob->recentIntent);
            // An explicit save is an intended owner update only while the revision
            // pinned at admission (including chooser admission) is still current.
            // The archive always keeps the admitted name.
            if(projectSaveJob->projectNameExplicit
                &&projectNameRevision==projectSaveJob->projectNameRevision
                &&projectName!=projectSaveJob->projectName){
                projectName=projectSaveJob->projectName;
                ++projectNameRevision;
            }
            const auto cleanupWarning=projectSaveJob->writeWarning.isNotEmpty()
                ?"; backup cleanup recovery required: could not remove staged backup file(s): "
                    +projectSaveJob->writeWarning
                :juce::String();
            finishProjectSave(ProjectSaveState::saved,
                "Project saved: "+projectSaveJob->target.getFileName()+cleanupWarning);
        }
        else if(result==3)finishProjectSave(ProjectSaveState::cancelled,"Project save cancelled");
        else finishProjectSave(ProjectSaveState::failed,
            projectSaveJob->writeError.isNotEmpty()?projectSaveJob->writeError:"Project save failed");
    }
}
const char* AionProcessor::projectSaveStateName(ProjectSaveState state) noexcept {
    switch(state){
        case ProjectSaveState::idle:return "idle";
        case ProjectSaveState::choosing:return "choosing";
        case ProjectSaveState::capturing:return "capturing";
        case ProjectSaveState::writing:return "writing";
        case ProjectSaveState::saved:return "saved";
        case ProjectSaveState::cancelled:return "cancelled";
        case ProjectSaveState::failed:return "failed";
    }
    return "failed";
}
bool AionProcessor::projectSaveAvailable(ProjectSaveState state) noexcept {
    return state==ProjectSaveState::choosing||state==ProjectSaveState::capturing
        ||state==ProjectSaveState::writing;
}
const char* AionProcessor::projectAutosaveStateName(ProjectAutosaveState state) noexcept {
    switch(state){
        case ProjectAutosaveState::idle:return "idle";
        case ProjectAutosaveState::capturing:return "capturing";
        case ProjectAutosaveState::writing:return "writing";
        case ProjectAutosaveState::published:return "published";
        case ProjectAutosaveState::deferred:return "deferred";
        case ProjectAutosaveState::failed:return "failed";
    }
    return "failed";
}
void AionProcessor::noteProjectAutosaveDirty() noexcept {
    ++projectAutosaveEditRevision;
    projectAutosaveNotBefore=juce::Time::getMillisecondCounterHiRes()+projectAutosaveDebounceMs;
    if(projectAutosaveState==ProjectAutosaveState::failed)
        projectAutosaveState=ProjectAutosaveState::idle;
}
void AionProcessor::cancelProjectAutosave(){
    if(!projectAutosaveJob)return;
    projectAutosaveJob->cancel.store(true,std::memory_order_release);
    if(projectAutosaveState==ProjectAutosaveState::capturing)
        engine.requestProjectSnapshotCancellation();
    if(projectAutosaveState==ProjectAutosaveState::capturing
        ||projectAutosaveState==ProjectAutosaveState::writing)
        projectAutosaveStatus="Cancelling project autosave";
}
void AionProcessor::yieldProjectAutosaveForForeground(){
    if(projectAutosaveState==ProjectAutosaveState::capturing
        ||projectAutosaveState==ProjectAutosaveState::writing)
        cancelProjectAutosave();
}
void AionProcessor::finishProjectAutosave(ProjectAutosaveState state,const juce::String& status){
    projectAutosaveState=state;
    projectAutosaveStatus=status.substring(0,240);
    projectAutosaveJob.reset();
    const auto now=juce::Time::getMillisecondCounterHiRes();
    // Busy/cancel is retried automatically; a terminal I/O failure waits for a
    // newer accepted edit instead of hammering the filesystem.
    projectAutosaveNotBefore=now+(state==ProjectAutosaveState::failed
        ?60000.0:static_cast<double>(projectAutosaveRetryDelayMs));
}
bool AionProcessor::projectAutosaveSessionSettled(){
    if(!engine.projectSnapshotIdle())return false;
    if(!engine.generation()||engine.sampleRate()<=0)return false;
    {
        std::lock_guard guard(midiSettingsMutex);
        for(unsigned n=0;n<8&&engine.popView(latest);++n){}
        if(latest.generation!=engine.generation())return false;
        for(unsigned id=0;id<aion::LoopBank::trackCount;++id){
            const auto state=latest.tracks[id].state;
            if(state==aion::LoopState::recording||state==aion::LoopState::overdubbing
                ||state==aion::LoopState::substituting||state==aion::LoopState::multiplying
                ||state==aion::LoopState::finalizing||state==aion::LoopState::armed
                ||state==aion::LoopState::queued)return false;
        }
    }
    return true;
}
void AionProcessor::serviceProjectRecoveryInspection(){
    // The project writer validates/publishes a recovery temporary while this
    // state is active; do not start a competing reader on the old target.
    if(projectAutosaveState==ProjectAutosaveState::capturing
        ||projectAutosaveState==ProjectAutosaveState::writing)return;
    if(projectRecoveryCheck){
        const auto result=projectRecoveryCheck->result.load(std::memory_order_acquire);
        if(result==0)return;
        const auto job=projectRecoveryCheck;
        if(result==1){
            projectRecoveryAvailable=true;
            projectRecoveryDisplayName=job->projectName.trim();
            if(projectRecoveryDisplayName.isEmpty())
                projectRecoveryDisplayName=job->target.getFileName();
            if(projectRecoveryDisplayName.getNumBytesAsUTF8()>256)
                projectRecoveryDisplayName=projectRecoveryDisplayName.substring(0,120);
            projectRecoveryCreatedUtc=job->createdUtc;
            projectRecoveryBytes=job->archiveBytes;
            projectRecoveryStatus="Autosave recovery is available";
            projectRecoveryNextCheck=0;
        }else{
            projectRecoveryAvailable=false;
            projectRecoveryDisplayName={};
            projectRecoveryCreatedUtc={};
            projectRecoveryBytes=0;
            projectRecoveryStatus=result==3
                ?"Autosave recovery check was interrupted"
                :"No valid autosave recovery is available";
            projectRecoveryNextCheck=juce::Time::getMillisecondCounterHiRes()+5000.0;
        }
        projectRecoveryCheck.reset();
        projectRecoveryCheckReading=false;
        return;
    }
    if(projectRecoveryAvailable)return;
    const auto now=juce::Time::getMillisecondCounterHiRes();
    if(now<projectRecoveryNextCheck)return;
    // Missing/invalid archives remain a safe no-recovery state. A bounded
    // existence recheck lets an archive that appears later become available
    // without ever auto-loading it.
    projectRecoveryNextCheck=now+1000.0;
    if(!projectRecoveryFile.existsAsFile()){
        projectRecoveryAvailable=false;
        projectRecoveryStatus="No autosave recovery is available";
        return;
    }
    const auto size=projectRecoveryFile.getSize();
    if(size<=0||static_cast<std::uint64_t>(size)>projectArchiveLimit){
        projectRecoveryAvailable=false;
        projectRecoveryStatus="No valid autosave recovery is available";
        projectRecoveryNextCheck=now+5000.0;
        return;
    }
    auto job=std::make_shared<ProjectInspectJob>();
    job->target=projectRecoveryFile;
    job->request=++projectRecoveryCheckRequest;
    job->forOpen=false;
    job->archiveBytes=static_cast<std::uint64_t>(size);
    projectRecoveryCheck=job;
    projectRecoveryCheckReading=true;
    try{
        projectReader.addJob([this,job]{AionProcessor::runProjectInspectWorker(this,job);});
    }catch(...){
        projectRecoveryCheck.reset();
        projectRecoveryCheckReading=false;
        projectRecoveryAvailable=false;
        projectRecoveryStatus="Autosave recovery check could not start";
        projectRecoveryNextCheck=now+5000.0;
    }
}
void AionProcessor::serviceProjectAutosave(){
    serviceProjectRecoveryInspection();
    if(projectAutosaveState==ProjectAutosaveState::capturing&&projectAutosaveJob){
        auto& job=*projectAutosaveJob;
        const bool cancelled=job.cancel.load(std::memory_order_acquire);
        if(cancelled)engine.requestProjectSnapshotCancellation();
        if(!job.validationPending){
            aion::LoopBank::ProjectSnapshotResult snapshot;
            if(engine.popProjectSnapshot(snapshot)){
                if(snapshot.requestId!=job.request){
                    finishProjectAutosave(ProjectAutosaveState::failed,
                        "Project autosave failed: snapshot request identity mismatch");return;
                }
                job.snapshot=std::move(snapshot);
                job.validationPending=true;
            }
        }
        if(!job.validationPending){
            if(engine.generation()!=job.generation&&engine.projectSnapshotIdle()){
                ++projectAutosaveDeferred;
                finishProjectAutosave(ProjectAutosaveState::deferred,
                    "Project autosave deferred: audio configuration changed");
            }
            return;
        }
        if(cancelled){
            ++projectAutosaveDeferred;
            finishProjectAutosave(ProjectAutosaveState::deferred,"Project autosave cancelled");
            return;
        }
        if(engine.generation()!=job.generation){
            ++projectAutosaveDeferred;
            finishProjectAutosave(ProjectAutosaveState::deferred,
                "Project autosave deferred: audio configuration changed");
            return;
        }
        juce::String reason;
        if(!validateProjectSnapshot(job,reason)){
            const auto status=job.snapshot.status;
            const bool retry=status==aion::LoopBank::ProjectSnapshotStatus::busy
                ||status==aion::LoopBank::ProjectSnapshotStatus::stale
                ||status==aion::LoopBank::ProjectSnapshotStatus::cancelled;
            if(retry){
                ++projectAutosaveDeferred;
                finishProjectAutosave(ProjectAutosaveState::deferred,reason);
            }else{
                finishProjectAutosave(ProjectAutosaveState::failed,reason);
            }
            return;
        }
        projectAutosaveState=ProjectAutosaveState::writing;
        projectAutosaveStatus="Writing autosave recovery";
        job.holdForTest.store(projectSaveHoldForTest.load(std::memory_order_acquire),
                              std::memory_order_release);
        job.commitHoldForTest.store(projectSaveCommitHold.load(std::memory_order_acquire),
                                    std::memory_order_release);
        job.publicationHoldForTest.store(projectSavePublicationHold.load(std::memory_order_acquire),
                                         std::memory_order_release);
        auto writerJob=projectAutosaveJob;
        try{
            projectWriter.addJob([writerJob]{AionProcessor::runProjectSaveWorker(writerJob);});
        }catch(...){
            finishProjectAutosave(ProjectAutosaveState::failed,
                "Project autosave failed: could not start the writer");
        }
        return;
    }
    if(projectAutosaveState==ProjectAutosaveState::writing&&projectAutosaveJob){
        const auto& job=*projectAutosaveJob;
        const auto result=job.writeResult.load(std::memory_order_acquire);
        if(result==0)return;
        if(result==1){
            projectRecoveryAvailable=true;
            projectRecoveryDisplayName=job.projectName.trim();
            if(projectRecoveryDisplayName.isEmpty())
                projectRecoveryDisplayName=job.target.getFileName();
            if(projectRecoveryDisplayName.getNumBytesAsUTF8()>256)
                projectRecoveryDisplayName=projectRecoveryDisplayName.substring(0,120);
            projectRecoveryCreatedUtc=job.createdUtc;
            projectRecoveryBytes=static_cast<std::uint64_t>(std::max<juce::int64>(0,job.target.getSize()));
            projectRecoveryStatus="Autosave recovery is available";
            projectRecoveryNextCheck=0;
            projectAutosavePublishedRevision=projectAutosaveAttemptRevision;
            const bool newer=projectAutosaveEditRevision!=projectAutosaveAttemptRevision;
            const auto cleanupWarning=job.writeWarning.isNotEmpty()
                ?"; backup cleanup recovery required: could not remove staged backup file(s): "
                    +job.writeWarning
                :juce::String();
            if(newer){
                projectAutosaveState=ProjectAutosaveState::idle;
                projectAutosaveStatus="Autosave recovery saved; newer edits are pending"
                    +cleanupWarning;
                projectAutosaveNotBefore=juce::Time::getMillisecondCounterHiRes()
                    +projectAutosaveDebounceMs;
                projectAutosaveJob.reset();
            }else{
                projectAutosaveState=ProjectAutosaveState::published;
                projectAutosaveStatus="Autosave recovery saved"+cleanupWarning;
                projectAutosaveJob.reset();
            }
        }else{
            const bool cancelled=result==3||job.cancel.load(std::memory_order_acquire);
            const auto message=job.writeError.isNotEmpty()
                ?job.writeError:juce::String("Project autosave failed");
            if(cancelled){
                ++projectAutosaveDeferred;
                finishProjectAutosave(ProjectAutosaveState::deferred,message);
            }else{
                finishProjectAutosave(ProjectAutosaveState::failed,message);
            }
        }
        return;
    }
    if(projectAutosaveEditRevision<=projectAutosavePublishedRevision)return;
    const auto now=juce::Time::getMillisecondCounterHiRes();
    if(now<projectAutosaveNotBefore)return;
    if(projectRecoveryCheckReading)return;
    if(projectSaveAvailable(projectSaveState)||projectSaveState==ProjectSaveState::choosing
        ||projectInspectAvailable(projectInspectState)
        ||projectOpenAvailable(projectOpenState)||projectOpenState==ProjectOpenState::choosing
        ||hasPendingProjectOpenBarriers()
        ||projectOpenCommitFence.load(std::memory_order_acquire)){
        if(projectAutosaveState!=ProjectAutosaveState::deferred){
            projectAutosaveState=ProjectAutosaveState::deferred;
            projectAutosaveStatus="Project autosave deferred: another project transaction is active";
            ++projectAutosaveDeferred;
        }
        // Refresh on every deferral pass, not just the first: a long SAVE/INSPECT/
        // OPEN keeps moving the retry to one configured delay after its latest
        // service pass, so autosave cannot race the pass that ends the transaction.
        // A foreground SAVE/OPEN remains the owner even when it is that pass.
        projectAutosaveNotBefore=now+static_cast<double>(projectAutosaveRetryDelayMs);
        return;
    }
    juce::String pending;
    if(projectSavePendingReason(pending)){
        ++projectAutosaveDeferred;
        finishProjectAutosave(ProjectAutosaveState::deferred,"Project autosave deferred: "+pending);
        return;
    }
    if(!projectAutosaveSessionSettled()){
        ++projectAutosaveDeferred;
        finishProjectAutosave(ProjectAutosaveState::deferred,
            "Project autosave deferred: capture or finalization is active");
        return;
    }
    if(!engine.projectSnapshotIdle()){
        ++projectAutosaveDeferred;
        finishProjectAutosave(ProjectAutosaveState::deferred,
            "Project autosave deferred: a project snapshot is still pending");
        return;
    }
    const auto parent=projectRecoveryFile.getParentDirectory();
    if(!parent.isDirectory()&&!parent.createDirectory().wasOk()){
        finishProjectAutosave(ProjectAutosaveState::failed,
            "Project autosave failed: the recovery folder is unavailable");
        return;
    }
    auto job=std::make_shared<ProjectSaveJob>();
    job->recovery=true;
    job->owner=this;
    job->target=projectRecoveryFile;
    job->overwriteAuthorized=true;
    job->projectName=projectName;
    job->projectNameExplicit=false;
    job->projectNameRevision=projectNameRevision;
    job->createdUtc=juce::Time::getCurrentTime().toISO8601(true);
    try{
        if(!captureProjectMessageState(job->state,job->names,job->nameSerials)){
            finishProjectAutosave(ProjectAutosaveState::failed,
                "Project autosave failed: project state is unavailable");return;
        }
        captureSamplerArchive(job->samplerClips);
    }catch(...){
        finishProjectAutosave(ProjectAutosaveState::failed,
            "Project autosave failed: out of memory while capturing state");return;
    }
    {
        std::lock_guard guard(midiSettingsMutex);
        for(unsigned n=0;n<8&&engine.popView(latest);++n){}
    }
    if(!latest.generation||latest.generation!=engine.generation()
        ||!std::isfinite(latest.sampleRate)||latest.sampleRate<=0){
        ++projectAutosaveDeferred;
        finishProjectAutosave(ProjectAutosaveState::deferred,
            "Project autosave deferred: audio snapshot is not ready");
        return;
    }
    job->expectedView=latest;
    job->generation=engine.generation();
    job->request=++projectAutosaveRequest;
    if(!job->request)job->request=++projectAutosaveRequest;
    job->sequence=++projectSaveSequence;
    projectAutosaveAttemptRevision=projectAutosaveEditRevision;
    job->injectedFailure.store(projectSaveFailureInjection.exchange(0,std::memory_order_acq_rel),
                               std::memory_order_release);
    job->holdForTest.store(projectSaveHoldForTest.load(std::memory_order_acquire),
                           std::memory_order_release);
    job->commitHoldForTest.store(projectSaveCommitHold.load(std::memory_order_acquire),
                                 std::memory_order_release);
    job->publicationHoldForTest.store(projectSavePublicationHold.load(std::memory_order_acquire),
                                      std::memory_order_release);
    std::array<aion::LoopBank::ProjectSnapshotPin,aion::LoopBank::trackCount> pins{};
    for(unsigned id=0;id<aion::LoopBank::trackCount;++id){
        pins[id].clearEpoch=latest.tracks[id].clearEpoch;
        pins[id].waveformId=latest.tracks[id].waveformId;
    }
    if(!engine.requestProjectSnapshot(job->request,pins)){
        ++projectAutosaveDeferred;
        finishProjectAutosave(ProjectAutosaveState::deferred,
            "Project autosave deferred: the snapshot request was refused");
        return;
    }
    projectAutosaveJob=std::move(job);
    projectAutosaveState=ProjectAutosaveState::capturing;
    projectAutosaveStatus="Capturing autosave recovery";
    ++projectAutosaveAttempts;
    startTimer(25);
}
bool AionProcessor::projectRequest(const juce::var& request,juce::DynamicObject& result){
    const auto action=request.getProperty("action",{}).toString();
    const auto publish=[&]{publishProjectStatus(result);};
    if(action=="status"){publish();return true;}
    if(action=="cancel"){
        cancelProjectSave();cancelProjectInspect();cancelProjectOpen();publish();return true;
    }
    if(action=="forget"){
        // D2b35: an explicit forget supersedes every already-admitted save/open
        // completion. Only a save/open admitted after this point may remember a
        // new choice again. The archive, PCM, history, APVTS and MIDI are never
        // touched; a metadata write failure is reported without reviving it.
        projectRecentAcceptedIntent=std::max(projectRecentAcceptedIntent,projectRecentIntent);
        const bool forgotten=projectRecent.forget();
        projectReopenForgetSucceeded=forgotten;
        projectReopenForgetStatus=forgotten
            ?"Forgot the recently saved or opened project"
            :"Could not clear the recent project metadata";
        if(!forgotten){
            result.setProperty("error",projectReopenForgetStatus);
            publish();
            return false;
        }
        result.setProperty("forgotten",true);
        publish();
        return true;
    }
    if(action=="open"){
        if(hasPendingProjectOpenBarriers()){
            result.setProperty("error","A priority clear is still pending; wait for it to be applied and retry");
            return false;
        }
        bool replace=false;
        const auto replaceValue=request.getProperty("replace",{});
        if(!replaceValue.isVoid()){
            if(!replaceValue.isBool()){
                result.setProperty("error","Expected a boolean replace flag");return false;
            }
            replace=static_cast<bool>(replaceValue);
        }
        const auto path=request.getProperty("path",{});
        if(path.isVoid()){
            juce::String pending;
            if(projectOpenPendingReason(pending,false,replace)){
                result.setProperty("error",pending);return false;
            }
            const auto token=beginProjectOpenChooser(replace);
            if(!token){
                result.setProperty("error",projectOpenStatus.isNotEmpty()
                    ?projectOpenStatus:"Project open refused: the current session could not be pinned");
                return false;
            }
            launchProjectOpenChooser(token);
            result.setProperty("queued",true);
            result.setProperty("requestId",static_cast<juce::int64>(projectOpenRequest));
            publish();return true;
        }
        if(!path.isString()||path.toString().getNumBytesAsUTF8()>4096){
            result.setProperty("error","Expected a project file path");return false;
        }
        const juce::File target(path.toString());
        if(!target.hasFileExtension("aionp")){
            result.setProperty("error","Project path must end in .aionp");return false;
        }
        const auto generation=request.getProperty("generation",{});
        if(!generation.isVoid()){
            juce::int64 value=0;
            if(!projectInteger(generation,value)
                ||value!=static_cast<juce::int64>(engine.generation())||engine.generation()==0){
                result.setProperty("error","Audio configuration changed; refresh state before retrying");
                return false;
            }
        }
        projectOpenRecovery=false;
        if(!admitProjectOpen(target,result,replace,false))return false;
        publish();return true;
    }
    if(action=="reopen"){
        // D2b35: reuse the ordinary project admission/transaction. There is no
        // picker fallback and no automatic loading at startup. A GUI reopen of a
        // nonempty stopped session asks for the same explicit filename
        // confirmation; the CLI stays opt-in through its --replace flag.
        if(hasPendingProjectOpenBarriers()){
            result.setProperty("error","A priority clear is still pending; wait for it to be applied and retry");
            return false;
        }
        bool replace=false;
        const auto replaceValue=request.getProperty("replace",{});
        if(!replaceValue.isVoid()){
            if(!replaceValue.isBool()){
                result.setProperty("error","Expected a boolean replace flag");return false;
            }
            replace=static_cast<bool>(replaceValue);
        }
        bool gui=false;
        const auto guiValue=request.getProperty("gui",{});
        if(!guiValue.isVoid()){
            if(!guiValue.isBool()){
                result.setProperty("error","Expected a boolean gui flag");return false;
            }
            gui=static_cast<bool>(guiValue);
        }
        if(!projectRecent.available()){
            result.setProperty("error","No recently saved or opened project is available");
            return false;
        }
        const juce::File target(projectRecent.getPath());
        if(!target.hasFileExtension("aionp")){
            result.setProperty("error","The remembered project path is not a .aionp archive");
            return false;
        }
        const auto generation=request.getProperty("generation",{});
        if(!generation.isVoid()){
            juce::int64 value=0;
            if(!projectInteger(generation,value)
                ||value!=static_cast<juce::int64>(engine.generation())||engine.generation()==0){
                result.setProperty("error","Audio configuration changed; refresh state before retrying");
                return false;
            }
        }
        projectOpenRecovery=false;
        if(!admitProjectOpen(target,result,replace,gui))return false;
        publish();return true;
    }
    if(action=="recover"){
        // D2b36: explicit crash recovery reuses the ordinary project admission
        // and reader transaction. The fixed recovery archive is never a recent
        // choice and is never opened at startup.
        if(hasPendingProjectOpenBarriers()){
            result.setProperty("error","A priority clear is still pending; wait for it to be applied and retry");
            return false;
        }
        yieldProjectAutosaveForForeground();
        serviceProjectRecoveryInspection();
        if(projectRecoveryCheckReading){
            result.setProperty("error","The autosave recovery archive is still being validated; retry");
            return false;
        }
        if(!projectRecoveryAvailable||!projectRecoveryFile.existsAsFile()){
            result.setProperty("error","No autosave recovery is available");
            return false;
        }
        bool replace=false;
        const auto replaceValue=request.getProperty("replace",{});
        if(!replaceValue.isVoid()){
            if(!replaceValue.isBool()){
                result.setProperty("error","Expected a boolean replace flag");return false;
            }
            replace=static_cast<bool>(replaceValue);
        }
        bool gui=false;
        const auto guiValue=request.getProperty("gui",{});
        if(!guiValue.isVoid()){
            if(!guiValue.isBool()){
                result.setProperty("error","Expected a boolean gui flag");return false;
            }
            gui=static_cast<bool>(guiValue);
        }
        const auto generation=request.getProperty("generation",{});
        if(!generation.isVoid()){
            juce::int64 value=0;
            if(!projectInteger(generation,value)
                ||value!=static_cast<juce::int64>(engine.generation())||engine.generation()==0){
                result.setProperty("error","Audio configuration changed; refresh state before retrying");
                return false;
            }
        }
        projectOpenRecovery=true;
        if(!admitProjectOpen(projectRecoveryFile,result,replace,gui)){
            projectOpenRecovery=false;
            return false;
        }
        publish();return true;
    }
    if(action=="confirmOpen"){
        // D2b33: the explicit GUI confirmation for a pinned stopped-session
        // replacement. It never retargets a newer session and a stale request
        // identity is a harmless refusal, not a cancellation of current work.
        juce::int64 wanted=0;
        const auto requested = request.getProperty("requestId",{});
        if(!projectInteger(requested,wanted)||wanted<=0){
            result.setProperty("error","Expected the pending project open request id");return false;
        }
        if(projectOpenState!=ProjectOpenState::awaitingReplace||!projectOpenJob
            ||wanted!=static_cast<juce::int64>(projectOpenJob->request)){
            result.setProperty("error","Project open confirmation is not pending for this request");
            return false;
        }
        const auto generation=request.getProperty("generation",{});
        if(!generation.isVoid()){
            juce::int64 value=0;
            if(!projectInteger(generation,value)
                ||value!=static_cast<juce::int64>(engine.generation())||engine.generation()==0){
                result.setProperty("error","Audio configuration changed; project open confirmation ignored");
                return false;
            }
        }
        if(engine.generation()!=projectOpenGeneration||engine.sampleRate()!=projectOpenRate){
            abortProjectOpen("Project open cancelled: audio configuration changed before confirmation");
            result.setProperty("error","Project open cancelled: audio configuration changed before confirmation");
            return false;
        }
        juce::String pending;
        if(projectOpenPendingReason(pending,true,projectOpenReplace)){
            abortProjectOpen(pending);
            result.setProperty("error",pending);
            return false;
        }
        ProjectOpenWitness current;
        juce::String changed;
        if(!captureProjectOpenWitness(current)
            ||!projectOpenWitnessesMatch(projectOpenAdmissionWitness,current,changed)){
            const auto reason=changed.isNotEmpty()?changed:
                juce::String("Project open cancelled: session changed before confirmation");
            abortProjectOpen(reason);
            result.setProperty("error",reason);
            return false;
        }
        if(!projectOpenStaged||!projectOpenJob){
            abortProjectOpen("Project open cancelled: prepared state is unavailable");
            result.setProperty("error","Project open cancelled: prepared state is unavailable");
            return false;
        }
        projectOpenNeedsConfirmation=false;
        projectOpenState=ProjectOpenState::preparing;
        projectOpenStatus="Preparing project effects";
        projectOpenDeadline=juce::Time::getMillisecondCounterHiRes()+120000.0;
        projectOpenStageReached.store(0,std::memory_order_release);
        result.setProperty("ok",true);
        publish();return true;
    }
    if(action=="inspect"){
        const auto path=request.getProperty("path",{});
        if(!path.isString()||path.toString().getNumBytesAsUTF8()>4096){
            result.setProperty("error","Expected a project file path");return false;
        }
        const juce::File target(path.toString());
        if(!target.hasFileExtension("aionp")){
            result.setProperty("error","Project path must end in .aionp");return false;
        }
        if(!admitProjectInspect(target,result))return false;
        publish();return true;
    }
    if(action=="name"){
        const auto value=request.getProperty("projectName",{});
        if(!value.isString()){
            result.setProperty("error","Expected a project name string");return false;
        }
        juce::String nameError;
        if(!validProjectName(value.toString(),nameError)){
            result.setProperty("error",nameError);return false;
        }
        if(projectName!=value.toString()){
            projectName=value.toString();
            ++projectNameRevision;
            noteProjectAutosaveDirty();
        }
        result.setProperty("projectName",projectName);
        result.setProperty("projectNameRevision",static_cast<juce::int64>(projectNameRevision));
        publish();return true;
    }
    if(action!="save"){
        result.setProperty("error","Unknown project action");
        return false;
    }
    const auto generation=request.getProperty("generation",{});
    const auto expiration=request.getProperty("expiresAt",{});
    const auto now=static_cast<double>(juce::Time::currentTimeMillis());
    if(!generation.isInt()||static_cast<int>(generation)!=static_cast<int>(engine.generation())
        ||engine.generation()==0){
        result.setProperty("error","Audio snapshot is not ready");return false;
    }
    if(!(expiration.isInt()||expiration.isInt64()||expiration.isDouble())
        ||!std::isfinite(static_cast<double>(expiration))||static_cast<double>(expiration)<now
        ||static_cast<double>(expiration)>now+5000.0){
        result.setProperty("error","Command expired; refresh state before retrying");return false;
    }
    const auto path=request.getProperty("path",{});
    const auto nameValue=request.getProperty("projectName",{});
    if(!nameValue.isVoid()&&!nameValue.isString()){
        result.setProperty("error","Project name must be a string");return false;
    }
    // An omitted name saves the current native owner; explicit text (including
    // empty) is the admitted manifest value for this save.
    const bool projectNameExplicit=!nameValue.isVoid();
    const auto saveName=projectNameExplicit?nameValue.toString():projectName;
    juce::String nameError;
    if(!validProjectName(saveName,nameError)){
        result.setProperty("error",nameError);return false;
    }
    if(!path.isVoid()){
        if(!path.isString()||path.toString().getNumBytesAsUTF8()>4096)
            {result.setProperty("error","Expected a project file path");return false;}
        const juce::File target(path.toString());
        if(!target.hasFileExtension("aionp"))
            {result.setProperty("error","Project path must end in .aionp");return false;}
        bool overwrite=false;
        const auto overwriteValue=request.getProperty("overwrite",{});
        if(!overwriteValue.isVoid()){
            if(!overwriteValue.isBool()){result.setProperty("error","Invalid overwrite flag");return false;}
            overwrite=static_cast<bool>(overwriteValue);
        }
        if(!admitProjectSave(target,overwrite,saveName,projectNameExplicit,projectNameRevision,result))return false;
    } else {
        if(projectSaveAvailable(projectSaveState)){
            result.setProperty("error","A project save is already in progress");return false;
        }
        if(projectOpenAvailable(projectOpenState)||projectOpenState==ProjectOpenState::choosing){
            result.setProperty("error","A project open is already in progress");return false;
        }
        if(projectSaveState==ProjectSaveState::choosing){
            result.setProperty("error","A project save dialog is already open");return false;
        }
        const auto token=beginProjectSaveChooser(saveName,projectNameExplicit);
        launchProjectSaveChooser(token,saveName);
    }
    publish();
    return true;
}
bool AionProcessor::parseProjectStateBlock(const void* data,int size,ProjectOpenStaged* staged,juce::String& reason){
    if(size<=0||size>static_cast<int>(projectStateLimit)){
        reason="Project state block is empty or exceeds 1 MiB";return false;
    }
    const auto* stateBytes=static_cast<const std::uint8_t*>(data);
    if(size<9||projectRead32(stateBytes)!=0x21324356u){
        reason="Project state block is not native AionState XML";return false;
    }
    const auto xmlLength=projectRead32(stateBytes+4);
    if(xmlLength==0||xmlLength>static_cast<std::uint32_t>(size-8)){
        reason="Project state block has an invalid native XML length";return false;
    }
    // Bound nesting and refuse DTD/entity declarations before any recursive XML
    // or ValueTree parse of archive bytes.
    if(!projectXmlNestingBounded(reinterpret_cast<const char*>(stateBytes+8),
                                 static_cast<int>(xmlLength))){
        reason="Project state XML nesting or declarations are unsupported";return false;
    }
    std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(data,size));
    if(!xml||!xml->hasTagName("AionState")){
        reason="Project state block is not native AionState XML";return false;
    }
    auto state=juce::ValueTree::fromXml(*xml);
    if(!state.isValid()||!state.hasType("AionState")){
        reason="Project state block is not a valid native tree";return false;
    }
    // Reuse the exact host-state validators. They parse into local staged
    // structures only; nothing here is applied to the live processor or APVTS.
    AfxRestored restoredAfx;
    EqBank restoredEq;
    CompressorBank restoredCompressor;
    ChainBank restoredChains;
    DriveBanks restoredDrives;
    aion::ArpSettingsOwner::Bank restoredArps;
    aion::DelaySettingsOwner::Bank restoredDelays;
    aion::ReverbSettingsOwner::Bank restoredReverbs;
    DuskBank restoredDusks;
    ZigZBank restoredZigZs;
    GrizBank restoredGriz;
    if(!readAfx(state,restoredAfx)){reason="Project state has an invalid AFX registry";return false;}
    if(!readEqualizers(state,restoredEq)){reason="Project state has an invalid equalizer bank";return false;}
    if(!readCompressors(state,restoredCompressor)){reason="Project state has an invalid compressor bank";return false;}
    if(!readChains(state,restoredChains,restoredAfx.letterMask)){
        reason="Project state has an invalid signal-chain bank";return false;
    }
    if(!readArps(state,restoredArps)){reason="Project state has an invalid arpeggiator bank";return false;}
    if(!readDrives(state,restoredDrives)){reason="Project state has an invalid drive bank";return false;}
    if(!readDelays(state,restoredDelays)){reason="Project state has an invalid Delay bank";return false;}
    if(!readReverbs(state,restoredReverbs)){reason="Project state has an invalid Reverb bank";return false;}
    if(!readDusks(state,restoredDusks)){reason="Project state has an invalid Dusk bank";return false;}
    if(!readZigZs(state,restoredZigZs)){reason="Project state has an invalid ZigZ bank";return false;}
    if(!readGriz(state,restoredGriz)){reason="Project state has an invalid Griz bank";return false;}
    RestoredFullPreset restoredIntent;
    if(!parseFullPresetIntent(state,restoredIntent)){
        reason="Project state has an invalid deferred full-preset intent";return false;
    }
    aion::MidiSettings midi;
    if(!parseMidiSettingsState(state,midi,true,reason))return false;
    aion::MixerSettings mixer;
    aion::InputFxLibrary inputFxLibrary;
    if(!parseMixerSettingsState(state,mixer,inputFxLibrary,reason))return false;
    aion::HostedInstrumentState hostedInstrument;
    if(!parseHostedInstrumentStateTree(state,hostedInstrument,reason))return false;
    if(mixer.input.sourceMode==aion::InputSourceMode::hostedInstrument
        &&hostedInstrument.plugin.identifier.empty()){
        reason="Project selects a hosted instrument without a persisted plugin identity";return false;
    }
    aion::PluginLibraryState pluginLibrary;
    if(!parsePluginLibraryStateTree(state,pluginLibrary,reason))return false;
    aion::HostedEffectChainState hostedEffect;
    bool hostedEffectLegacyMode=false;
    if(!readRestoredHostedChain(state,pluginLibrary,mixer.input.fx,hostedEffect,
            hostedEffectLegacyMode,reason))return false;
    if(!attachHostedOrderToMixer(hostedEffect,mixer,reason))return false;
    DroneSession restoredDrones;
    if(!readDrones(state,restoredDrones)){reason="Project state has an invalid drone bank";return false;}
    SamplerSession restoredSamplers;
    if(!readSamplers(state,restoredSamplers)){reason="Project state has an invalid sampler bank";return false;}
    TrackerSession restoredTracker;
    if(!readTracker(state,restoredTracker)){reason="Project state has an invalid tracker song";return false;}
    // APVTS parameter values are real required state, not an XML tag check: every
    // PARAM node must name one existing parameter exactly once and carry a
    // finite denormalized value inside that parameter's immutable range. Check
    // the double against start/end before any float narrowing or range mapping;
    // NormalisableRange::convertTo0to1 clamps and therefore cannot validate.
    std::vector<juce::String> expectedParameters;
    for(const auto* parameter:getParameters())
        if(const auto* withId=dynamic_cast<const juce::AudioProcessorParameterWithID*>(parameter))
            expectedParameters.push_back(withId->paramID);
    if(expectedParameters.empty()){reason="Project state has no native APVTS parameters";return false;}
    std::vector<juce::String> parameterIds;
    for(const auto& child:state){
        const auto type=child.getType().toString();
        if(type=="PARAM"){
            const auto idValue=child.getProperty("id");
            if(!idValue.isString()||idValue.toString().isEmpty()){
                reason="Project state has a parameter without a string ID";return false;
            }
            const auto id=idValue.toString();
            if(child.getNumProperties()!=2||!child.hasProperty("id")||!child.hasProperty("value")
                ||child.getNumChildren()!=0){
                reason="Project parameter '"+id+"' has unsupported properties or child nodes";return false;
            }
            for(const auto& seen:parameterIds)if(seen==id){
                reason="Project state has duplicate parameter '"+id+"'";return false;
            }
            parameterIds.push_back(id);
            auto* parameter=parameters.getParameter(id);
            if(parameter==nullptr){
                reason="Project state contains unsupported parameter '"+id+"'";return false;
            }
            double numeric=0;
            if(!projectStrictNumber(child.getProperty("value"),numeric)){
                reason="Project parameter '"+id+"' has a nonnumeric value";return false;
            }
            if(!std::isfinite(static_cast<float>(numeric))){
                reason="Project parameter '"+id+"' overflows its supported range";return false;
            }
            const auto range=parameter->getNormalisableRange();
            if(numeric<static_cast<double>(range.start)||numeric>static_cast<double>(range.end)){
                reason="Project parameter '"+id+"' is outside its supported range";return false;
            }
            if(range.interval>0.0f){
                const auto step=(numeric-static_cast<double>(range.start))
                    /static_cast<double>(range.interval);
                if(std::abs(step-std::round(step))>1e-9){
                    reason="Project parameter '"+id+"' is not a legal discrete value";return false;
                }
            }
        }else if(type=="MidiSettings"||type=="LoopEqualizers"||type=="LoopCompressors"
            ||type=="LoopDrives"||type=="LoopSignalChains"||type=="AfxRegistry"||type=="LoopArps"
            ||type=="LoopDelays"||type=="LoopReverbs"||type=="LoopDusks"||type=="LoopZigZs"
            ||type=="LoopGriz"||type=="FullPresetIntent"||type=="MixerState"||type=="HostedInstrumentState"
            ||type=="HostedEffectState"||type=="HostedEffectChain"||type=="PluginLibrary"
            ||type=="DroneState"||type=="SamplerState"||type=="TrackerState"){
            // Validated above by the shared section readers.
        }else{
            reason="Project state contains unsupported section '"+type+"'";return false;
        }
    }
    if(parameterIds.size()!=expectedParameters.size()){
        reason="Project state must contain every native APVTS parameter exactly once";return false;
    }
    for(const auto& id:expectedParameters){
        if(std::find(parameterIds.begin(),parameterIds.end(),id)==parameterIds.end()){
            reason="Project state is missing parameter '"+id+"'";return false;
        }
    }
    // Version-1 native saves always write these banks. The legacy host readers
    // still tolerate their absence; a project archive may not rely on that.
    const char* const requiredBanks[]={"LoopEqualizers","LoopCompressors","LoopDrives",
        "LoopSignalChains","AfxRegistry","LoopArps","LoopDelays","LoopReverbs",
        "LoopDusks","LoopZigZs","LoopGriz"};
    for(const auto* bank:requiredBanks){
        unsigned count=0;
        for(const auto& child:state)if(child.hasType(bank))++count;
        if(count!=1){
            reason=juce::String("Project state requires exactly one ")+bank+" section";
            return false;
        }
    }
    if(staged){
        staged->eq=restoredEq;
        staged->compressors=restoredCompressor;
        staged->chains=restoredChains;
        staged->drives=restoredDrives;
        staged->arps=restoredArps;
        staged->delays=restoredDelays;
        staged->reverbs=restoredReverbs;
        staged->dusks=restoredDusks;
        staged->zigZs=restoredZigZs;
        staged->grizs=restoredGriz;
        staged->afx=restoredAfx;
        staged->midi=midi;
        staged->mixer=mixer;
        staged->inputFxLibrary=inputFxLibrary;
        staged->hostedInstrument=hostedInstrument;
        staged->hostedEffect=hostedEffect;
        staged->hostedEffectLegacyMode=hostedEffectLegacyMode;
        staged->pluginLibrary=pluginLibrary;
        staged->drone=restoredDrones;
        staged->sampler=restoredSamplers;
        staged->tracker=restoredTracker;
        staged->intent=restoredIntent;
        // Compile the Arp originals into the exact render bank the prepared
        // storage owner will build. This is detached arithmetic only.
        for(unsigned id=0;id<staged->arps.size();++id)
            if(!aion::compileArpSettings(staged->arps[id].controls,staged->arps[id].bpm,
                                          staged->arps[id].seed,staged->arpRender[id])){
                reason="Project state has an invalid compiled Arp bank";return false;
            }
        staged->effects=aion::LoopBank::EffectsBank{staged->eq,staged->compressors,
            staged->chains,staged->drives};
        staged->effects.delays=staged->delays;staged->effects.restoreDelays=true;
        staged->effects.reverbs=staged->reverbs;staged->effects.restoreReverbs=true;
        staged->effects.dusks=staged->dusks;staged->effects.restoreDusks=true;
        staged->effects.zigZs=staged->zigZs;staged->effects.restoreZigZs=true;
        staged->effects.grizs=staged->grizs;staged->effects.restoreGrizs=true;
        staged->effects.restoreMask=aion::allLoopTracks;
        staged->effects.chainLetters=staged->afx.letterMask;
        // APVTS values are precomputed in getParameters() order so the message
        // commit never has to parse or allocate.
        staged->parameterNormalized.clear();
        staged->parameterNormalized.reserve(expectedParameters.size());
        for(const auto* parameter:getParameters()){
            const auto* withId=dynamic_cast<const juce::AudioProcessorParameterWithID*>(parameter);
            const auto* ranged=dynamic_cast<const juce::RangedAudioParameter*>(parameter);
            if(withId==nullptr||ranged==nullptr){reason="Project state lost a native parameter identity";return false;}
            const auto child=state.getChildWithProperty("id",withId->paramID);
            double numeric=0;
            if(!projectStrictNumber(child.getProperty("value"),numeric)){
                reason="Project parameter '"+withId->paramID+"' has a nonnumeric value";return false;
            }
            staged->parameterNormalized.push_back(ranged->convertTo0to1(static_cast<float>(numeric)));
        }
    }
    reason={};return true;
}
const char* AionProcessor::projectInspectStateName(ProjectInspectState state) noexcept {
    switch(state){
        case ProjectInspectState::idle:return "idle";
        case ProjectInspectState::reading:return "reading";
        case ProjectInspectState::validated:return "validated";
        case ProjectInspectState::failed:return "failed";
        case ProjectInspectState::cancelled:return "cancelled";
    }
    return "failed";
}
bool AionProcessor::projectInspectAvailable(ProjectInspectState state) noexcept {
    return state==ProjectInspectState::reading;
}
void AionProcessor::publishProjectStatus(juce::DynamicObject& result){
    result.setProperty("projectName",projectName);
    result.setProperty("projectNameRevision",static_cast<juce::int64>(projectNameRevision));
    result.setProperty("projectSaveState",projectSaveStateName(projectSaveState));
    result.setProperty("projectSaveStatus",projectSaveStatus);
    result.setProperty("projectSaveBusy",projectSaveAvailable(projectSaveState));
    result.setProperty("projectSaveRequest",static_cast<juce::int64>(projectSaveRequest));
    if(projectSaveJob&&projectSaveState==ProjectSaveState::writing)
        result.setProperty("projectSaveFilename",projectSaveJob->target.getFileName());
    result.setProperty("projectAutosaveState",projectAutosaveStateName(projectAutosaveState));
    result.setProperty("projectAutosaveStatus",projectAutosaveStatus);
    result.setProperty("projectAutosaveBusy",
        projectAutosaveState==ProjectAutosaveState::capturing
        ||projectAutosaveState==ProjectAutosaveState::writing);
    result.setProperty("projectAutosaveAttempts",static_cast<int>(projectAutosaveAttempts));
    result.setProperty("projectAutosaveDeferred",static_cast<int>(projectAutosaveDeferred));
    result.setProperty("projectRecoveryAvailable",projectRecoveryAvailable);
    result.setProperty("projectRecoveryStatus",projectRecoveryStatus);
    if(projectRecoveryAvailable){
        result.setProperty("projectRecoveryFilename",projectRecoveryFile.getFileName());
        result.setProperty("projectRecoveryDisplayName",projectRecoveryDisplayName);
        result.setProperty("projectRecoveryCreatedUtc",projectRecoveryCreatedUtc);
        result.setProperty("projectRecoveryBytes",static_cast<juce::int64>(projectRecoveryBytes));
    }
    result.setProperty("projectInspectState",projectInspectStateName(projectInspectState));
    result.setProperty("projectInspectStatus",projectInspectStatus);
    result.setProperty("projectInspectBusy",projectInspectAvailable(projectInspectState));
    result.setProperty("projectInspectRequest",static_cast<juce::int64>(projectInspectRequest));
    if(projectInspectState==ProjectInspectState::reading&&projectInspectJob)
        result.setProperty("projectInspectFilename",projectInspectPath);
    if(projectInspectSummary.isObject())result.setProperty("projectInspectSummary",projectInspectSummary);
    result.setProperty("projectOpenState",projectOpenStateName(projectOpenState));
    result.setProperty("projectOpenStatus",projectOpenStatus);
    result.setProperty("projectOpenBusy",projectOpenAvailable(projectOpenState));
    result.setProperty("projectOpenReplace",projectOpenReplace);
    result.setProperty("projectOpenRequest",static_cast<juce::int64>(projectOpenRequest));
    if(projectOpenAvailable(projectOpenState)&&projectOpenPath.isNotEmpty())
        result.setProperty("projectOpenFilename",projectOpenPath);
    result.setProperty("projectReopenAvailable",projectRecent.available());
    if(projectRecent.available())result.setProperty("projectReopenFilename",projectRecent.getFileName());
    if(projectReopenForgetStatus.isNotEmpty()){
        result.setProperty("projectReopenForgetOk",projectReopenForgetSucceeded);
        result.setProperty("projectReopenForgetStatus",projectReopenForgetStatus);
    }
}
void AionProcessor::cancelProjectInspect(){
    if(projectInspectState!=ProjectInspectState::reading)return;
    projectInspectCancelRequested.store(true,std::memory_order_release);
    if(projectInspectJob)projectInspectJob->cancel.store(true,std::memory_order_release);
    projectInspectStatus="Cancelling project inspect";
}
bool AionProcessor::admitProjectInspect(const juce::File& target,juce::DynamicObject& result){
    const auto fail=[&](const char* reason){result.setProperty("error",reason);return false;};
    if(projectInspectAvailable(projectInspectState))
        return fail("A project inspect is already in progress");
    if(projectSaveAvailable(projectSaveState)||projectSaveState==ProjectSaveState::choosing)
        return fail("A project save is already in progress");
    if(projectOpenAvailable(projectOpenState)||projectOpenState==ProjectOpenState::choosing)
        return fail("A project open is already in progress");
    if(reaperExportBusy)return fail("A REAPER export is already in progress");
    if(!juce::File::isAbsolutePath(target.getFullPathName())||target.getFileName().isEmpty())
        return fail("Project path must be absolute and name a file");
    if(!target.existsAsFile())return fail("Project archive does not exist or is not a file");
    const auto size=target.getSize();
    if(size<=0||static_cast<std::uint64_t>(size)>projectArchiveLimit)
        return fail("Project archive size is outside the supported bound");
    // INSPECT is read-only but still takes the project boundary: cancel the
    // background recovery and admit the explicit archive read without a retry
    // refusal. The cancelled recovery preserves the previous archive.
    yieldProjectAutosaveForForeground();
    auto job=std::make_shared<ProjectInspectJob>();
    job->target=target;
    job->request=++projectInspectRequest;
    job->archiveBytes=static_cast<std::uint64_t>(size);
    job->injectedFailure.store(projectInspectFailureInjection.exchange(0,std::memory_order_acq_rel),
                               std::memory_order_release);
    job->holdForTest.store(projectInspectHoldForTest.load(std::memory_order_acquire),
                           std::memory_order_release);
    projectInspectJob=job;
    projectInspectState=ProjectInspectState::reading;
    projectInspectStatus="Inspecting project archive";
    projectInspectPath=target.getFileName();
    projectInspectCancelRequested.store(false,std::memory_order_release);
    projectInspectSummary=juce::var();
    try{
        projectReader.addJob([this,job]{AionProcessor::runProjectInspectWorker(this,job);});
    }catch(...){
        projectInspectJob.reset();
        projectInspectState=ProjectInspectState::failed;
        projectInspectStatus="Project inspect failed: could not start the reader";
        return fail("Project inspect failed: could not start the reader");
    }
    startTimer(25);
    result.setProperty("queued",true);
    result.setProperty("requestId",static_cast<juce::int64>(job->request));
    return true;
}
void AionProcessor::finishProjectInspect(ProjectInspectState state,const juce::String& status){
    projectInspectState=state;
    projectInspectStatus=status;
    projectInspectCancelRequested.store(false,std::memory_order_release);
    if(state!=ProjectInspectState::reading)projectInspectJob.reset();
}
void AionProcessor::serviceProjectInspect(){
    if(!projectInspectJob||projectInspectState!=ProjectInspectState::reading)return;
    auto& job=*projectInspectJob;
    if(projectInspectCancelRequested.load(std::memory_order_acquire))
        job.cancel.store(true,std::memory_order_release);
    const auto result=job.result.load(std::memory_order_acquire);
    if(result==0)return;
    if(result==1){
        projectInspectSummary=projectInspectSummaryValue(job);
        finishProjectInspect(ProjectInspectState::validated,
            "Project validated: "+juce::String(static_cast<int>(job.presentTracks))+" of "
            +juce::String(static_cast<int>(job.trackCount))+" tracks, "+juce::String(job.sampleRate)+" Hz");
    }else if(result==3){
        projectInspectSummary=juce::var();
        finishProjectInspect(ProjectInspectState::cancelled,
            job.error.isNotEmpty()?job.error:"Project inspect cancelled");
    }else{
        projectInspectSummary=juce::var();
        finishProjectInspect(ProjectInspectState::failed,
            job.error.isNotEmpty()?job.error:"Project inspect failed");
    }
}
const char* AionProcessor::projectOpenStateName(ProjectOpenState state) noexcept {
    switch(state){
        case ProjectOpenState::idle:return "idle";
        case ProjectOpenState::choosing:return "choosing";
        case ProjectOpenState::reading:return "reading";
        case ProjectOpenState::awaitingReplace:return "awaitingReplace";
        case ProjectOpenState::preparing:return "preparing";
        case ProjectOpenState::committing:return "committing";
        case ProjectOpenState::adopting:return "adopting";
        case ProjectOpenState::confirming:return "confirming";
        case ProjectOpenState::restoring:return "restoring";
        case ProjectOpenState::opened:return "opened";
        case ProjectOpenState::cancelled:return "cancelled";
        case ProjectOpenState::failed:return "failed";
    }
    return "failed";
}
bool AionProcessor::projectOpenAvailable(ProjectOpenState state) noexcept {
    return state==ProjectOpenState::choosing||state==ProjectOpenState::reading
        ||state==ProjectOpenState::awaitingReplace
        ||state==ProjectOpenState::preparing||state==ProjectOpenState::committing
        ||state==ProjectOpenState::adopting||state==ProjectOpenState::confirming
        ||state==ProjectOpenState::restoring;
}
bool AionProcessor::projectOpenEffectsSettled() const noexcept {
    return !eqRestorePending&&!compressorRestorePending&&!chainRestorePending
        &&!arpRestorePending&&!driveRestorePending&&!delayRestorePending
        &&!reverbRestorePending&&!duskRestorePending&&!zigZRestorePending
        &&!grizRestorePending&&!effectsRestore.active&&!afxRestorePending
        &&!afxOwner.pending()&&!arpOwner.restoring()&&!fullPreset.active
        &&!restoredFullPreset.present;
}
bool AionProcessor::projectOpenSessionEmpty(const aion::EngineView& view) noexcept {
    for(unsigned id=0;id<aion::LoopBank::trackCount;++id)
        if(view.tracks[id].state!=aion::LoopState::empty||view.tracks[id].length
            ||view.tracks[id].waveformId)return false;
    return true;
}
bool AionProcessor::captureProjectOpenWitness(ProjectOpenWitness& witness){
    if(projectOpenWitnessFailureInjection.exchange(false,std::memory_order_acq_rel)){
        witness=ProjectOpenWitness{};return false;
    }
    try{getStateInformation(witness.state);}catch(...){witness=ProjectOpenWitness{};return false;}
    if(witness.state.getSize()==0)return false;
    std::lock_guard guard(midiSettingsMutex);
    for(unsigned n=0;n<8&&engine.popView(latest);++n){}
    witness.view=latest;
    witness.nameSerials=nameSerials;
    witness.projectName=projectName;
    witness.projectNameRevision=projectNameRevision;
    witness.generation=engine.generation();
    witness.sampleRate=engine.sampleRate();
    witness.cancellation=engine.loadCancellation();
    return witness.generation!=0;
}
bool AionProcessor::projectOpenWitnessesMatch(const ProjectOpenWitness& a,const ProjectOpenWitness& b,
                                              juce::String& reason){
    const auto changed=[&](const char* what){
        reason=juce::String("Project open cancelled: session ")+what+" changed";return false;
    };
    if(a.generation!=b.generation)return changed("audio generation");
    if(a.sampleRate!=b.sampleRate)return changed("sample rate");
    if(a.cancellation!=b.cancellation)return changed("clear revision");
    if(a.projectNameRevision!=b.projectNameRevision||a.projectName!=b.projectName)
        return changed("project name");
    if(a.state!=b.state)return changed("settings");
    for(unsigned id=0;id<aion::LoopBank::trackCount;++id){
        const auto& x=a.view.tracks[id];const auto& y=b.view.tracks[id];
        if(x.state!=y.state||x.length!=y.length||x.waveformId!=y.waveformId
            ||x.clearEpoch!=y.clearEpoch||x.sourceRevision!=y.sourceRevision
            ||x.undoCount!=y.undoCount||x.redoCount!=y.redoCount
            ||x.volume!=y.volume||x.feedback!=y.feedback||x.pan!=y.pan
            ||x.playbackRate!=y.playbackRate||x.startDelay!=y.startDelay
            ||x.originalBpm!=y.originalBpm||x.muted!=y.muted||x.reverse!=y.reverse
            ||x.dynamicRecorded!=y.dynamicRecorded
            ||x.stopPending!=y.stopPending||x.stuttering!=y.stuttering
            ||x.arpSettingsRevision!=y.arpSettingsRevision
            ||x.delaySettingsRevision!=y.delaySettingsRevision
            ||x.reverbSettingsRevision!=y.reverbSettingsRevision
            ||x.duskSettingsRevision!=y.duskSettingsRevision
            ||x.zigZSettingsRevision!=y.zigZSettingsRevision
            ||x.grizSettingsRevision!=y.grizSettingsRevision
            ||x.fxScalarSerial!=y.fxScalarSerial
            ||a.nameSerials[id]!=b.nameSerials[id])return changed("content");
    }
    return true;
}
bool AionProcessor::projectOpenPendingReason(juce::String& reason,bool ignoreCurrentOpen,bool replace){
    if(!ignoreCurrentOpen
        &&(projectOpenState==ProjectOpenState::choosing||projectOpenAvailable(projectOpenState))){
        reason="A project open is already in progress";return true;
    }
    if(projectInspectAvailable(projectInspectState)){
        reason="A project inspect is already in progress";return true;
    }
    if(projectSaveAvailable(projectSaveState)||projectSaveState==ProjectSaveState::choosing){
        reason="A project save is already in progress";return true;
    }
    if(loadBusy||loadWorkerState.load(std::memory_order_acquire)!=0){
        reason="Project open refused: a WAV load is still in progress";return true;
    }
    if(exportBusy){reason="Project open refused: a WAV export is still in progress";return true;}
    if(reaperExportBusy){reason="Project open refused: a REAPER export is still in progress";return true;}
    if(!engine.generation()||engine.sampleRate()<=0){
        reason="Project open refused: audio is not ready";return true;
    }
    if(!engine.projectOpenIdle()){
        reason="Project open refused: an earlier project transaction is still settling";return true;
    }
    if(!projectOpenEffectsSettled()){
        reason="Project open refused: effects are still settling; retry";return true;
    }
    {
        std::lock_guard guard(midiSettingsMutex);
        for(unsigned n=0;n<8&&engine.popView(latest);++n){}
        if(latest.generation!=engine.generation()){
            reason="Project open refused: audio state is not ready";return true;
        }
        bool anyStopped=false;
        for(unsigned id=0;id<aion::LoopBank::trackCount;++id){
            const auto& track=latest.tracks[id];
            if(track.state==aion::LoopState::empty){
                if(track.length||track.waveformId){
                    reason="Project open refused: an empty track has inconsistent stored audio";
                    return true;
                }
            }else if(track.state==aion::LoopState::stopped&&track.length&&track.waveformId){
                anyStopped=true;
            }else{
                reason="Project open requires an entirely empty or idle stopped session; stop playback and retry";
                return true;
            }
            if(track.stopPending||track.stuttering||track.finalizationFailed){
                reason="Project open requires an entirely empty or idle stopped session; finish pending work and retry";
                return true;
            }
        }
        if(anyStopped&&!replace){
            reason="Project open requires an entirely empty, idle session; pass --replace to replace a stopped session";
            return true;
        }
    }
    reason={};return false;
}
bool AionProcessor::admitProjectOpen(const juce::File& target,juce::DynamicObject& result,
                                     bool replace,bool fromChooser){
    const auto fail=[&](const char* reason){result.setProperty("error",reason);return false;};
    // A newer open must not overtake an accepted clear that is still waiting for
    // room in the audio FIFO; otherwise its late retry would erase the new open.
    if(hasPendingProjectOpenBarriers())
        return fail("A priority clear is still pending; wait for it to be applied and retry");
    juce::String pending;
    if(projectOpenPendingReason(pending,false,replace))return fail(pending.toRawUTF8());
    if(!juce::File::isAbsolutePath(target.getFullPathName())||target.getFileName().isEmpty())
        return fail("Project path must be absolute and name a file");
    if(!target.existsAsFile())return fail("Project archive does not exist or is not a file");
    if(!target.hasFileExtension("aionp"))return fail("Project path must end in .aionp");
    const auto size=target.getSize();
    if(size<=0||static_cast<std::uint64_t>(size)>projectArchiveLimit)
        return fail("Project archive size is outside the supported bound");
    // OPEN owns the boundary: cancel an in-flight recovery before pinning the
    // session. Its writer/capture settles through the ordinary service path and
    // the previous recovery archive remains byte-identical on cancellation.
    yieldProjectAutosaveForForeground();
    // Opening a project is a session boundary: fence any active or queued
    // tracker playback before pinning/reading the session so old rows cannot
    // race the read or mutate the incoming project.
    engine.stopTracker();
    // D2b33: pin the exact session once. A GUI chooser captured its own witness
    // before launching the picker, so any edit during the picker rejects here
    // instead of silently replacing a newer session. Admission then captures the
    // same message/audio witness that the later replacement confirmation uses.
    ProjectOpenWitness witness;
    if(!captureProjectOpenWitness(witness))
        return fail("Project open unavailable: the current session state could not be pinned");
    if(projectOpenChooserWitnessActive){
        juce::String changed;
        const bool same=projectOpenWitnessesMatch(projectOpenChooserWitness,witness,changed);
        projectOpenChooserWitnessActive=false;
        if(!same)return fail(changed.toRawUTF8());
    }
    projectOpenReplace=!projectOpenSessionEmpty(witness.view);
    projectOpenNeedsConfirmation=projectOpenReplace&&fromChooser;
    projectOpenGui=fromChooser;
    projectOpenAdmissionWitness=witness;
    projectOpenAdmissionState=witness.state;
    for(unsigned id=0;id<aion::LoopBank::trackCount;++id){
        const auto& track=witness.view.tracks[id];
        projectOpenPins[id].clearEpoch=track.clearEpoch;
        projectOpenPins[id].waveformId=track.waveformId;
        projectOpenPins[id].undoCount=track.undoCount;
        projectOpenPins[id].redoCount=track.redoCount;
        auto& control=projectOpenAdmissionControls[id];
        control.volume=track.volume;control.feedback=track.feedback;control.pan=track.pan;
        control.playbackRate=track.playbackRate;control.startDelay=track.startDelay;
        control.originalBpm=track.originalBpm;control.muted=track.muted;
        control.reverse=track.reverse;control.dynamicRecorded=track.dynamicRecorded;
        projectOpenAdmissionNameSerials[id]=witness.nameSerials[id];
        projectOpenAdmissionClearEpochs[id]=track.clearEpoch;
        projectOpenAdmissionArpRevisions[id]=track.arpSettingsRevision;
        projectOpenAdmissionDelayRevisions[id]=track.delaySettingsRevision;
        projectOpenAdmissionReverbRevisions[id]=track.reverbSettingsRevision;
        projectOpenAdmissionDuskRevisions[id]=track.duskSettingsRevision;
        projectOpenAdmissionZigZRevisions[id]=track.zigZSettingsRevision;
        projectOpenAdmissionGrizRevisions[id]=track.grizSettingsRevision;
        projectOpenAdmissionFxSerials[id]=track.fxScalarSerial;
    }
    auto job=std::make_shared<ProjectInspectJob>();
    job->forOpen=true;
    job->target=target;
    job->request=++projectOpenRequest;
    job->recentIntent=++projectRecentIntent;
    job->generation=witness.generation;
    job->cancellation=witness.cancellation;
    job->projectNameRevision=projectNameRevision;
    job->editRevision=engine.projectOpenEditRevision();
    job->archiveBytes=static_cast<std::uint64_t>(size);
    job->injectedFailure.store(projectOpenFailureInjection.exchange(0,std::memory_order_acq_rel),
                               std::memory_order_release);
    job->holdForTest.store(projectOpenHoldForTest.load(std::memory_order_acquire),
                           std::memory_order_release);
    for(unsigned id=0;id<aion::LoopBank::trackCount;++id)job->openPins[id]=projectOpenPins[id];
    projectOpenRate=witness.sampleRate;
    projectOpenGeneration=witness.generation;
    projectOpenCancellation=witness.cancellation;
    projectOpenCancelRequested=false;
    projectOpenStaged.reset();
    projectOpenInstalled=false;
    projectOpenInstalledResult={};
    projectOpenBankSubmitted=false;
    projectOpenStageReached.store(0,std::memory_order_release);
    projectOpenJob=job;
    projectOpenState=ProjectOpenState::reading;
    projectOpenStatus=projectOpenReplace?"Reading replacement project":"Reading project archive";
    projectOpenPath=target.getFileName();
    projectOpenDeadline=0;
    try{
        projectReader.addJob([this,job]{AionProcessor::runProjectInspectWorker(this,job);});
    }catch(...){
        projectOpenJob.reset();
        projectOpenState=ProjectOpenState::failed;
        projectOpenStatus="Project open failed: could not start the reader";
        return fail("Project open failed: could not start the reader");
    }
    startTimer(25);
    result.setProperty("queued",true);
    result.setProperty("requestId",static_cast<juce::int64>(job->request));
    return true;
}
unsigned AionProcessor::beginProjectOpenChooser(bool replace){
    // The chooser is a foreground open gesture; a background recovery must yield
    // before the picker pins its replacement witness.
    yieldProjectAutosaveForForeground();
    // Fail closed: a replacement chooser must never launch without the exact
    // session witness it is authorized to replace. Leave the live session and
    // its pending/terminal state untouched; the caller reports the refusal.
    ProjectOpenWitness witness;
    if(replace&&!captureProjectOpenWitness(witness)){
        projectOpenStatus="Project open refused: the current session could not be pinned";
        return 0;
    }
    const auto token=++projectOpenChooserToken;
    projectOpenGeneration=engine.generation();
    projectOpenState=ProjectOpenState::choosing;
    projectOpenStatus="Choose a project archive";
    projectOpenPath={};
    projectOpenCancelRequested=false;
    projectOpenChooserReplace=replace;
    projectOpenGui=true;
    projectOpenChooserWitnessActive=false;
    if(replace){
        projectOpenChooserWitness=witness;
        projectOpenChooserWitnessActive=true;
    }
    startTimer(25);
    return token;
}
void AionProcessor::launchProjectOpenChooser(unsigned token){
    const auto choose=[this,token,generation=projectOpenGeneration](juce::File file){
        if(projectOpenState!=ProjectOpenState::choosing||token!=projectOpenChooserToken
            ||engine.generation()!=generation)return;
        completeProjectOpenChooser(token,file);
    };
    if(projectOpenDestination){
        const std::weak_ptr<int> lifetime=projectOpenLifetime;
        projectOpenDestination("Project archive",[this,lifetime,token,generation=projectOpenGeneration,choose](juce::File file){
            if(lifetime.expired()||projectOpenState!=ProjectOpenState::choosing
                ||token!=projectOpenChooserToken)return;
            if(engine.generation()!=generation){
                finishProjectOpen(ProjectOpenState::failed,
                    "Project open cancelled: audio configuration changed while choosing");
                return;
            }
            choose(file);
        });
        return;
    }
    if(!juce::MessageManager::getInstance()->isThisTheMessageThread()){return;}
    projectOpenChooser=std::make_unique<juce::FileChooser>(
        "Open Aion project",juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),"*.aionp");
    const std::weak_ptr<int> lifetime=projectOpenLifetime;
    projectOpenChooser->launchAsync(juce::FileBrowserComponent::openMode
            |juce::FileBrowserComponent::canSelectFiles,
        [this,lifetime,token,generation=projectOpenGeneration](const juce::FileChooser& chooser){
            if(lifetime.expired()||projectOpenState!=ProjectOpenState::choosing
                ||token!=projectOpenChooserToken)return;
            if(engine.generation()!=generation){
                finishProjectOpen(ProjectOpenState::failed,
                    "Project open cancelled: audio configuration changed while choosing");
                return;
            }
            completeProjectOpenChooser(token,chooser.getResult());
        });
}
void AionProcessor::completeProjectOpenChooser(unsigned token,const juce::File& selected){
    if(projectOpenState!=ProjectOpenState::choosing||token!=projectOpenChooserToken)return;
    projectOpenChooser.reset();
    if(selected==juce::File{}){
        finishProjectOpen(ProjectOpenState::cancelled,"Project open cancelled");
        return;
    }
    projectOpenState=ProjectOpenState::idle;projectOpenStatus={};
    projectOpenRecovery=false;
    juce::DynamicObject result;
    if(!admitProjectOpen(selected,result,projectOpenChooserReplace,true))
        finishProjectOpen(ProjectOpenState::failed,result.getProperty("error").toString());
}
void AionProcessor::finishProjectOpen(ProjectOpenState state,const juce::String& status){
    projectOpenState=state;
    projectOpenStatus=status;
    projectOpenCancelRequested=false;
    projectOpenAdmissionState.reset();
    projectOpenAdmissionWitness=ProjectOpenWitness{};
    projectOpenChooserWitness=ProjectOpenWitness{};
    projectOpenChooserWitnessActive=false;
    projectOpenChooserReplace=false;
    projectOpenReplace=false;
    projectOpenNeedsConfirmation=false;
    projectOpenGui=false;
    projectOpenCommitFence.store(false,std::memory_order_release);
    projectOpenCommitParameterNormalized.clear();
    projectOpenHostedRuntime.reset();
    if(hostedEffect&&projectOpenHostedEffectPublished&&!projectOpenHostedEffectCommitted){
        for(std::size_t slot=0;slot<aion::HostedEffectChainHost::maxSlots;++slot)
            hostedEffect->discardSlotPendingEpoch(slot,projectOpenHostedEffectEpoch);
    }
    projectOpenHostedEffectStage=HostedChainStage{};
    projectOpenHostedEffectEpoch=0;
    projectOpenHostedEffectPublished=false;
    projectOpenHostedEffectCommitted=false;
    projectOpenStaged.reset();
    projectOpenInstalled=false;
    projectOpenMessageAdopted=false;
    projectOpenInstalledResult={};
    projectOpenBankSubmitted=false;
    projectOpenStageReached.store(0,std::memory_order_release);
    projectOpenJob.reset();
    projectOpenChooser.reset();
    // A terminal transaction always releases the owner's priority barriers. This
    // is the one point where a barrier held across an accepted install is safe to
    // apply to the installed session; a rejected/cancelled install leaves the old
    // session in place and gets the same barrier.
    flushProjectOpenBarriers(true);
    // A successful open/replacement is a durable session edit. The recovery
    // archive itself is never a recent-project choice and never auto-loads.
    if(state==ProjectOpenState::opened)noteProjectAutosaveDirty();
    projectOpenRecovery=false;
}
bool AionProcessor::dispatchLoopBarrier(aion::LoopAction action,std::uint32_t track,
                                        std::uint32_t requestId,std::uint32_t generation,float value,
                                        bool preserveTracker){
    if(projectOpenBarrierDispatchHook)projectOpenBarrierDispatchHook();
    aion::LoopCommand command{action,track,requestId,generation,0,static_cast<double>(value)};
    command.preserveTracker=preserveTracker;
    if(!engine.enqueueLoop(command))
        return false;
    lastOrdinaryRequest=requestId;
    if(action==aion::LoopAction::stopAll){
        if(!effectsRestore.active)engine.cancelDelayEdit();
        // Like D, B participates in the joint state bank. Do not cancel that
        // bank ahead of this FIFO barrier; audio owns its ordering.
        if(!effectsRestore.active)engine.cancelReverbEdit();
        clearPendingReverbShapes(0,true);
    } else {
        const bool clearAll=action==aion::LoopAction::clearAll;
        const unsigned id=track;
        delayCleared(id,clearAll,requestId);
        // A DEL supersedes a still-undelivered restored intent for that target; a
        // later admission would revive obsolete pre-clear factory settings.
        if(clearAll)restoredFullPreset={};
        else if(id==restoredFullPreset.track)restoredFullPreset={};
        reverbCleared(id,clearAll,requestId);
        duskCleared(id,clearAll,requestId);
        zigZCleared(id,clearAll,requestId);
        grizCleared(id,clearAll,requestId);
        equalizerCleared(id,clearAll,requestId);
        compressorCleared(id,clearAll,requestId);
        driveCleared(id,clearAll,requestId);
        chainCleared(id,clearAll,requestId);
    }
    return true;
}
bool AionProcessor::dispatchAndOwnProjectOpenBarrier(ProjectOpenBarrier barrier){
    // A retained clear must have a slot before audio takes ownership; otherwise a
    // successful FIFO admission would become an unguarded handoff.
    if(barrier.action!=aion::LoopAction::stopAll
        &&projectOpenBarrierCount>=projectOpenBarrierCapacity)return false;
    // A durable clear never leapfrogs an older retained clear: that command may
    // still be waiting for FIFO room. Queue in admitted order so the audio
    // receipts stay an ordered proof of this command, not an inference.
    if(barrier.action!=aion::LoopAction::stopAll&&projectOpenBarrierCount!=0){
        projectOpenBarriers[projectOpenBarrierCount++]=barrier;
        return true;
    }
    if(!dispatchLoopBarrier(barrier.action,barrier.track,barrier.requestId,
            barrier.generation,barrier.value))return false;
    if(barrier.action==aion::LoopAction::stopAll)return true;
    barrier.dispatched=true;
    projectOpenBarriers[projectOpenBarrierCount++]=barrier;
    return true;
}
bool AionProcessor::queueProjectOpenBarrier(const ProjectOpenBarrier& barrier){
    if(projectOpenBarrierCount>=projectOpenBarrierCapacity)return false;
    projectOpenBarriers[projectOpenBarrierCount++]=barrier;
    return true;
}
bool AionProcessor::projectOpenBarrierAppliedLocked(const ProjectOpenBarrier& barrier) const noexcept {
    if(!barrier.dispatched||barrier.generation==0||latest.generation!=barrier.generation
        ||!barrier.requestId)return false;
    const auto applied=[&](std::size_t track) noexcept {
        return track<latest.clearRequestReceipts.size()
            &&latest.clearRequestReceipts[track]>=barrier.requestId;
    };
    // Clear requests are dispatched to the audio FIFO in admitted order and only
    // an applied command advances the receipt, so a receipt at or beyond this
    // request proves this exact command ran. Per-track for DEL; every track for
    // DEL ALL. MIDI/internal clears and STOP ALL never advance the receipt.
    if(barrier.action==aion::LoopAction::clear)
        return applied(static_cast<std::size_t>(barrier.track));
    if(barrier.action==aion::LoopAction::clearAll){
        for(std::size_t track=0;track<latest.clearRequestReceipts.size();++track)
            if(!applied(track))return false;
        return true;
    }
    return false;
}
void AionProcessor::retireAcknowledgedProjectOpenBarriersLocked(){
    if(projectOpenBarrierCount==0)return;
    std::size_t kept=0;
    for(std::size_t read=0;read<projectOpenBarrierCount;++read){
        const auto barrier=projectOpenBarriers[read];
        // A barrier accepted for another audio generation can never be applied to
        // this session. Retire it explicitly instead of retargeting or blocking the
        // newer session forever.
        if(barrier.generation!=engine.generation())continue;
        if(projectOpenBarrierAppliedLocked(barrier))continue;
        projectOpenBarriers[kept++]=barrier;
    }
    projectOpenBarrierCount=kept;
}
void AionProcessor::serviceProjectOpenBarrierReceipts(){
    if(projectOpenBarrierCount==0)return;
    // The same bounded view that updates names carries the audio-owned exact
    // clear receipt. Never release the guard from FIFO admission, a generic epoch
    // change or terminal project state alone.
    std::lock_guard guard(midiSettingsMutex);
    aion::EngineView view{};
    for(unsigned n=0;n<8&&engine.popView(view);++n)latest=view;
    reconcileLoopNamesLocked();
    retireAcknowledgedProjectOpenBarriersLocked();
}
bool AionProcessor::flushProjectOpenBarriers(bool includeAfterAdoption){
    std::size_t kept=0;
    bool allDispatched=true;
    for(std::size_t read=0;read<projectOpenBarrierCount;++read){
        auto barrier=projectOpenBarriers[read];
        // A barrier accepted for another audio generation can never be applied to
        // this session. Retire it explicitly instead of retargeting or retrying it
        // forever; the newer session must remain free to re-prepare.
        if(barrier.generation!=engine.generation())continue;
        if(barrier.dispatched){
            // STOP ALL is a panic, not a durable clear: it is complete once audio
            // owns it. A clear is released only by the reconciled-view receipt
            // service below, never by a view that skipped name reconciliation.
            if(barrier.action==aion::LoopAction::stopAll)continue;
            projectOpenBarriers[kept++]=barrier;
            continue;
        }
        if(!includeAfterAdoption&&barrier.afterAdoption){
            projectOpenBarriers[kept++]=barrier;
            continue;
        }
        // Pin the exact admitted command only: the request id, generation and
        // action are already fixed for this barrier. A pre-command snapshot is
        // no longer used as acknowledgement evidence.
        if(allDispatched&&dispatchLoopBarrier(barrier.action,barrier.track,barrier.requestId,
                barrier.generation,barrier.value)){
            if(barrier.action==aion::LoopAction::stopAll)continue;
            barrier.dispatched=true;
            projectOpenBarriers[kept++]=barrier;
            continue;
        }
        // Keep this and every later barrier in accepted order. A full FIFO is
        // backpressure to retry, never permission to drop an acknowledged clear.
        allDispatched=false;
        projectOpenBarriers[kept++]=barrier;
    }
    projectOpenBarrierCount=kept;
    return allDispatched;
}
void AionProcessor::serviceProjectOpenBarriers(){
    if(projectOpenBarrierCount==0)return;
    // Clears admitted after the audio boundary wait for adoption so archived
    // names/settings cannot revive over them. Once the transaction is terminal
    // adoption is final, so every retained barrier may run.
    const bool terminal=!projectOpenAvailable(projectOpenState);
    flushProjectOpenBarriers(terminal||projectOpenMessageAdopted);
}
void AionProcessor::cancelProjectOpenForBarrier(){
    // No install has been accepted yet. Retire the pending chooser/reader/bank and
    // preserve the old session; the caller then executes the barrier on it.
    projectOpenCancelRequested=true;
    if(projectOpenJob)projectOpenJob->cancel.store(true,std::memory_order_release);
    if(projectOpenState==ProjectOpenState::committing)engine.cancelProjectOpen();
    abortProjectOpen("Project open cancelled by priority barrier");
}
void AionProcessor::drainProjectOpenBank(){
    if(!projectOpenBankDrain)return;
    aion::ArpBankResult discarded;
    if(engine.popProjectArpBank(discarded))projectOpenBankDrain=false;
}
bool AionProcessor::submitProjectOpenEffects(){
    auto& staged=*projectOpenStaged;
    // A cancelled/failed previous project bank may still be finishing its
    // terminal receipt. Drain it before claiming the sole Engine bank slot; if
    // it is not available yet, retry from the preparing state on the next tick.
    if(projectOpenBankDrain)drainProjectOpenBank();
    aion::ArpBankRequest bank;
    bank.settings=staged.arpRender;
    bank.effects=staged.effects;
    bank.restoreEffects=true;
    bank.deferCommit=true;
    bank.trackMask=aion::allLoopTracks;
    bank.generation=engine.generation();
    if(!bank.generation)return false;
    bank.requestId=++projectOpenBankRequest;
    if(!bank.requestId)bank.requestId=++projectOpenBankRequest;
    for(unsigned id=0;id<aion::LoopBank::trackCount;++id){
        bank.clearEpochs[id]=projectOpenAdmissionClearEpochs[id];
        bank.settingsRevisions[id]=projectOpenAdmissionArpRevisions[id];
        bank.effects.delayRevisions[id]=projectOpenAdmissionDelayRevisions[id];
        bank.effects.reverbRevisions[id]=projectOpenAdmissionReverbRevisions[id];
        bank.effects.duskRevisions[id]=projectOpenAdmissionDuskRevisions[id];
        bank.effects.zigZRevisions[id]=projectOpenAdmissionZigZRevisions[id];
        bank.effects.grizRevisions[id]=projectOpenAdmissionGrizRevisions[id];
        bank.effects.scalarSerials[id]=projectOpenAdmissionFxSerials[id];
    }
    bank.effects.scalarFence=true;
    if(!engine.enqueueArpBank(bank)){
        if(projectOpenBankDrain)return true; // Retry once the stale receipt arrives.
        return false;
    }
    projectOpenBankSubmitted=true;
    return true;
}
bool AionProcessor::adoptProjectOpenMessageState(){
    if(!projectOpenStaged)return false;
    auto& staged=*projectOpenStaged;
    // Every value below was validated before audio admission and committed by
    // the single audio boundary; these assignments cannot fail or create effect
    // resources. Do not call the capacity-limited MIDI path here.
    const auto& nativeParameters=getParameters();
    if(staged.parameterNormalized.size()!=static_cast<std::size_t>(nativeParameters.size())
        ||!projectOpenInstalledResult.midiRevision)return false;
    {
        std::lock_guard guard(midiSettingsMutex);
        // Prove the sampler archive can be installed before mutating any other
        // message state. The audio loop/FX boundary has already committed by this
        // stage, so a late sampler refusal would otherwise leave a hybrid session
        // (new loops/mixer/drone with the old sampler or a half-published one).
        juce::String samplerPreflightError;
        if(!preflightSamplerArchive(staged.samplerClips,samplerPreflightError))return false;
        aion::MidiSettings next=staged.midi;
        next.revision=projectOpenInstalledResult.midiRevision;
        next.learnToken=projectOpenInstalledResult.midiLearnToken;
        next.learnTarget=-1;
        next.learnGeneration=0;
        next.learnChannel=0;
        next.modeOverride=-1;
        next.susToggle=false;
        bool replacedShapeBinding=false;
        for(unsigned id=aion::MidiSettings::reverbBase;id<aion::MidiSettings::duskBase;++id)
            replacedShapeBinding|=midiSettings.bindings[id]&&midiSettings.bindings[id]!=next.bindings[id];
        const bool cancelShapes=!next.enabled||replacedShapeBinding
            ||next.eqTrack!=midiSettings.eqTrack;
        midiSettings=next;
        if(cancelShapes)engine.cancelReverbMidiShapes();
        tapTempo.reset();
        if(!isTimerRunning())startTimer(25);
        auto& job=projectOpenJob;
        if(job){
            for(std::size_t id=0;id<aion::LoopBank::trackCount;++id){
                trackNames[id]=std::move(job->openNames[id]);
                ++nameSerials[id];
                latest.tracks[id].clearEpoch=projectOpenInstalledResult.clearEpochs[id];
                latest.tracks[id].waveformId=projectOpenInstalledResult.waveformIds[id];
                nameClearEpochs[id]=projectOpenInstalledResult.clearEpochs[id];
            }
            // The accepted open owns the manifest name for the session it just
            // installed. A newer accepted name edit (captured by revision) wins.
            if(projectNameRevision==job->projectNameRevision && projectName!=job->projectName){
                projectName=job->projectName;
                ++projectNameRevision;
            }
        }
        mixerSettings=staged.mixer;
        inputFxLibrary=staged.inputFxLibrary;
        hostedInstrument->publish(std::move(projectOpenHostedRuntime));
        std::swap(hostedInstrumentState,staged.hostedInstrument);
        if(!hostedInstrumentError.isEmpty())
            std::swap(hostedInstrumentError,staged.retiredHostedInstrumentError);
        hostedInstrumentRecaptureStatus=hostedInstrumentState.plugin.identifier.empty()
            ?HostedInstrumentRecaptureState::none:HostedInstrumentRecaptureState::idle;
        hostedInstrumentRecaptureErrorText[0]='\0';
        hostedPlacements=std::move(projectOpenHostedEffectStage.placements);
        hostedNextPlacementId=projectOpenHostedEffectStage.nextPlacementId;
        hostedLegacyViewId=projectOpenHostedEffectStage.legacyViewId;
        hostedChainMode=!hostedPlacements.empty()&&!projectOpenHostedEffectStage.legacyMode;
        projectOpenHostedEffectCommitted=true;
        projectOpenHostedEffectPublished=false;
        if(hostedEffect)
            for(std::size_t slot=0;slot<aion::HostedEffectChainHost::maxSlots;++slot)
                hostedEffect->commitSlotStaged(slot,projectOpenHostedEffectEpoch);
        pluginLibrary=std::move(staged.pluginLibrary);
        pluginLibraryStatus={};
        const auto droneChainRevision=droneSession.chainRevision;
        const auto droneParamRevision=droneSession.paramRevision;
        const auto samplerChainRevision=samplerSession.chainRevision;
        discardDroneFxReplacements();
        reconcileRestoredDroneEffects(staged.drone);
        droneSession=std::move(staged.drone);assignDroneFxRevisions(droneSession,droneChainRevision);assignDroneParamRevisions(droneSession,droneParamRevision);afterDroneSessionRestoreLocked();
        // Install the immutable PCM before publishing the restored model. A
        // failed install leaves the previous sampler session intact.
        juce::String samplerError;
        if(!installSamplerArchive(staged.samplerClips,samplerError))return false;
        samplerPickerRestoreEpoch.fetch_add(1,std::memory_order_release);
        samplerSession=std::move(staged.sampler);
        publishSamplerControls();
        restoreSamplerFx(samplerChainRevision);
        engine.stopTracker();
        // Swap ownership instead of move-assigning: the old tracker buffers are
        // released with the staged state later, keeping this post-commit
        // adoption boundary free of heap deletions as well as allocations.
        const auto nextTrackerEpoch=trackerSession.contentEpoch+1;
        std::swap(trackerSession,staged.tracker);
        trackerSession.contentEpoch=nextTrackerEpoch;
        (void)publishTrackers();
        eqSettings=staged.eq;eqRestorePending=false;eqPending.fill(0);eqClearing.fill(false);
        compressorSettings=staged.compressors;compressorRestorePending=false;compressorPending.fill(0);compressorClearing.fill(false);
        chainSettings=staged.chains;chainRestorePending=false;chainPending.fill(0);chainClearing.fill(false);
        driveSettings=staged.drives;driveRestorePending=false;drivePending.fill(0);driveClearing.fill(false);
        duskSettings=staged.dusks;duskRestorePending=false;duskPending.fill({});duskLastRequest.fill(0);
        zigZSettings=staged.zigZs;zigZRestorePending=false;zigZPending.fill({});zigZLastRequest.fill(0);
        grizSettings=staged.grizs;grizRestorePending=false;grizPending.fill({});grizLastRequest.fill(0);
        arpSettings=staged.arps;arpRestorePending=false;
        delaySettings=staged.delays;delayRestorePending=false;delayRestoreFailed=false;pendingDelayClears.fill({});
        reverbSettings=staged.reverbs;reverbRestorePending=false;reverbRestoreFailed=false;lastReverbRequest=0;pendingReverbClears.fill({});clearPendingReverbShapes(0,true);
        effectsRestore={};
        afxOwner.adoptCommitted(staged.afx.specs,staged.afx.count,
            projectOpenInstalledResult.afxRevision,projectOpenInstalledResult.afxLetterMask);
        delayOwner.adoptCommitted(staged.delays,projectOpenInstalledResult.clearEpochs,
            projectOpenInstalledResult.delayRevisions);
        reverbOwner.adoptCommitted(staged.reverbs,projectOpenInstalledResult.clearEpochs,
            projectOpenInstalledResult.reverbRevisions);
        arpOwner.adoptCommitted(staged.arps,projectOpenInstalledResult.clearEpochs,
            projectOpenInstalledResult.arpRevisions);
        restoredFullPreset=staged.intent;
        restoredFullPreset.intentSerial=targetIntentSerials[restoredFullPreset.track];
        ++effectsIntent;
        arpTiming=readArpTiming();arpTempoSeen=++arpTempoIntent;
    }
    // A host/automation parameter edit accepted after submission must survive
    // adoption. Compare each current normalized value with the coherent snapshot
    // taken at submission; only values the host actually changed are retained.
    for(int i=0;i<nativeParameters.size();++i){
        const auto index=static_cast<std::size_t>(i);
        auto value=staged.parameterNormalized[index];
        if(index<projectOpenCommitParameterNormalized.size()
            &&std::abs(nativeParameters[i]->getValue()-projectOpenCommitParameterNormalized[index])>1e-9f)
            value=nativeParameters[i]->getValue();
        nativeParameters[i]->setValueNotifyingHost(value);
    }
    projectOpenCommitParameterNormalized.clear();
    updateHostDisplay(juce::AudioProcessorListener::ChangeDetails{}.withParameterInfoChanged(true));
    return true;
}
bool AionProcessor::adoptProjectOpenMessageStateForTest(){
    if(projectOpenMessageAdopted||!projectOpenStaged)return false;
    if(!adoptProjectOpenMessageState())return false;
    projectOpenMessageAdopted=true;
    return true;
}
void AionProcessor::abortProjectOpen(const juce::String& status){
    const bool cancelled=projectOpenCancelRequested
        ||status.containsIgnoreCase("cancel");
    if(projectOpenState==ProjectOpenState::committing)engine.cancelProjectOpen();
    if(projectOpenJob)projectOpenJob->cancel.store(true,std::memory_order_release);
    if(projectOpenBankSubmitted){
        engine.cancelArpBank();
        projectOpenBankDrain=true;
        projectOpenBankSubmitted=false;
    }
    finishProjectOpen(cancelled?ProjectOpenState::cancelled:ProjectOpenState::failed,status);
}
void AionProcessor::serviceProjectOpen(){
    // Accepted priority barriers are retried here while their audio FIFO is
    // saturated, including after the open job has become terminal.
    serviceProjectOpenBarriers();
    drainProjectOpenBank();
    if(projectOpenState==ProjectOpenState::confirming){serviceProjectOpenConfirming();return;}
    auto& job=projectOpenJob;
    if(!job){
        if(projectOpenBankDrain)drainProjectOpenBank();
        return;
    }
    if(projectOpenCancelRequested)job->cancel.store(true,std::memory_order_release);
    if(projectOpenState==ProjectOpenState::awaitingReplace){
        // Only the identity-validated confirmOpen request may resume; Cancel,
        // STOP ALL/DEL and editor/navigation teardown abort this state.
        if(projectOpenCancelRequested)abortProjectOpen("Project open cancelled");
        return;
    }
    if(projectOpenState==ProjectOpenState::reading){
        const auto result=job->result.load(std::memory_order_acquire);
        if(result==0)return;
        if(result!=1||projectOpenCancelRequested){
            const auto cancelled=result==3||projectOpenCancelRequested;
            finishProjectOpen(cancelled?ProjectOpenState::cancelled:ProjectOpenState::failed,
                cancelled?"Project open cancelled":(job->error.isNotEmpty()?job->error:"Project open failed"));
            return;
        }
        if(engine.generation()!=projectOpenGeneration||engine.sampleRate()!=projectOpenRate){
            finishProjectOpen(ProjectOpenState::failed,
                "Project open cancelled: audio configuration changed");
            return;
        }
        juce::String pending;
        if(projectOpenPendingReason(pending,true,projectOpenReplace)){
            finishProjectOpen(ProjectOpenState::failed,pending);
            return;
        }
        // The archive's rate is an exact admission requirement; this slice never
        // resamples and every replacement remains same-rate.
        if(job->sampleRate!=projectOpenRate){
            finishProjectOpen(ProjectOpenState::failed,
                "Project open refused: project sample rate does not match the engine");
            return;
        }
        {
            std::lock_guard guard(midiSettingsMutex);
            for(std::size_t id=0;id<aion::LoopBank::trackCount;++id){
                const auto& track=latest.tracks[id];
                const auto& control=projectOpenAdmissionControls[id];
                if(nameSerials[id]!=projectOpenAdmissionNameSerials[id]
                    ||track.volume!=control.volume||track.feedback!=control.feedback
                    ||track.pan!=control.pan||track.playbackRate!=control.playbackRate
                    ||track.startDelay!=control.startDelay||track.originalBpm!=control.originalBpm
                    ||track.muted!=control.muted||track.reverse!=control.reverse
                    ||track.dynamicRecorded!=control.dynamicRecorded){
                    finishProjectOpen(ProjectOpenState::failed,
                        "Project open cancelled: session metadata changed during the read");
                    return;
                }
            }
        }
        if(projectOpenAdmissionState.getSize()==0){
            finishProjectOpen(ProjectOpenState::failed,
                "Project open failed: the previous session state could not be pinned");
            return;
        }
        try{
            juce::MemoryBlock current;
            getStateInformation(current);
            if(current!=projectOpenAdmissionState){
                finishProjectOpen(ProjectOpenState::failed,
                    "Project open cancelled: session settings changed during the read");
                return;
            }
        }catch(...){
            finishProjectOpen(ProjectOpenState::failed,
                "Project open failed: the current session state could not be checked");
            return;
        }
        if(!job->openStaged||job->openState.getSize()==0){
            finishProjectOpen(ProjectOpenState::failed,"Project open failed: the saved state is empty");
            return;
        }
        projectOpenStaged=std::move(job->openStaged);
        projectOpenHostedRuntime.reset();
        projectOpenHostedEffectStage=HostedChainStage{};
        projectOpenHostedEffectEpoch=0;
        projectOpenHostedEffectPublished=false;
        projectOpenHostedEffectCommitted=false;
        // Normalize and validate every resource the post-commit message adoption
        // will touch. These checks must pass BEFORE the audio transaction so no
        // fallible state work remains after PCM/FX become audible.
        projectOpenStaged->midi.learnTarget=-1;
        projectOpenStaged->midi.modeOverride=-1;
        projectOpenStaged->midi.susToggle=false;
        projectOpenStaged->midi.learnGeneration=0;
        projectOpenStaged->midi.learnChannel=0;
        if(!aion::MidiController::valid(projectOpenStaged->midi)){
            finishProjectOpen(ProjectOpenState::failed,
                "Project open failed: saved MIDI configuration is invalid");
            return;
        }
        if(projectOpenStaged->parameterNormalized.size()
            !=static_cast<std::size_t>(getParameters().size())){
            finishProjectOpen(ProjectOpenState::failed,
                "Project open failed: the native parameter set changed");
            return;
        }
        if(!projectOpenEffectsSettled()){
            finishProjectOpen(ProjectOpenState::failed,
                "Project open refused: effect preparation is still active");
            return;
        }
        if(projectOpenReplace){
            // The state/name fences above cover message state; this witness also
            // fixes stored-take identities and owner revisions. A clear, edit or
            // replacement while the read was pending must never retarget another
            // session, even one that became idle again in the meantime.
            ProjectOpenWitness current;
            juce::String changed;
            if(!captureProjectOpenWitness(current)
                ||!projectOpenWitnessesMatch(projectOpenAdmissionWitness,current,changed)){
                finishProjectOpen(ProjectOpenState::failed,
                    changed.isNotEmpty()?changed:"Project open cancelled: session changed during the read");
                return;
            }
        }
        if(projectOpenNeedsConfirmation){
            // Nothing has been prepared or committed yet. The GUI must confirm
            // discarding this exact pinned session; Cancel leaves it untouched.
            projectOpenState=ProjectOpenState::awaitingReplace;
            projectOpenStatus="Confirm replacing the current session with "+juce::String(job->target.getFileName());
            projectOpenDeadline=0;
            return;
        }
        projectOpenState=ProjectOpenState::preparing;
        projectOpenStatus="Preparing project effects";
        projectOpenDeadline=juce::Time::getMillisecondCounterHiRes()+120000.0;
        projectOpenStageReached.store(0,std::memory_order_release);
        return;
    }
    if(projectOpenState==ProjectOpenState::preparing){
        if(projectOpenCancelRequested){abortProjectOpen("Project open cancelled");return;}
        if(!projectOpenBankSubmitted){
            if(projectOpenStageHold.load(std::memory_order_acquire)==1){
                projectOpenStageReached.store(1,std::memory_order_release);
                return;
            }
            // Retire transient MIDI/learn ownership only. Committed PCM, names,
            // mappings, APVTS and effect settings are still untouched.
            engine.cancelMidi();
            engine.cancelMidiLearn();
            if(!submitProjectOpenEffects()){
                finishProjectOpen(ProjectOpenState::failed,
                    "Project open failed: project effects could not be prepared");
                return;
            }
            projectOpenDeadline=juce::Time::getMillisecondCounterHiRes()+120000.0;
            return;
        }
        aion::ArpBankResult failed;
        if(engine.popProjectArpBank(failed)){
            projectOpenBankSubmitted=false;
            abortProjectOpen("Project open failed: project effects could not be prepared");
            return;
        }
        if(!engine.projectBankPrepared()){
            if(juce::Time::getMillisecondCounterHiRes()>projectOpenDeadline)
                abortProjectOpen("Project open failed: project effects could not be prepared");
            return;
        }
        if(projectOpenStageHold.load(std::memory_order_acquire)==2){
            projectOpenStageReached.store(2,std::memory_order_release);
            return;
        }
        if(job->injectedFailure.load(std::memory_order_acquire)
            ==static_cast<int>(ProjectOpenInjectedFailure::prepare)){
            abortProjectOpen("Project open failed: injected prepare failure");
            return;
        }
        if(engine.generation()!=projectOpenGeneration||engine.sampleRate()!=projectOpenRate){
            abortProjectOpen("Project open cancelled: audio configuration changed");
            return;
        }
        juce::String pending;
        if(projectOpenPendingReason(pending,true,projectOpenReplace)){abortProjectOpen(pending);return;}
        // Revision fence: every accepted name/parameter/MIDI/FX/loop edit bumps
        // this counter. A change anywhere from admission through the worker
        // prepare aborts before any install is submitted. The same expected value
        // travels with the request, so audio also rejects an edit that races the
        // submission-to-install window.
        if(job->editRevision!=engine.projectOpenEditRevision()){
            abortProjectOpen("Project open cancelled: session changed during preparation");
            return;
        }
        // Durable APVTS/MIDI/name state can also change through a host parameter
        // edit or a state restore that never passes the message command guard.
        // Recheck the exact admitted block once more at the commit boundary.
        try{
            juce::MemoryBlock current;
            getStateInformation(current);
            if(current!=projectOpenAdmissionState){
                abortProjectOpen("Project open cancelled: session changed during preparation");
                return;
            }
        }catch(...){
            abortProjectOpen("Project open cancelled: session state could not be rechecked");
            return;
        }
        if(job->injectedFailure.load(std::memory_order_acquire)
            ==static_cast<int>(ProjectOpenInjectedFailure::commit)){
            abortProjectOpen("Project open failed: injected commit failure");
            return;
        }
        // The sampler install runs on the message thread during adoption, after
        // the loop/FX boundary. Prove now, before the commit boundary, that the
        // archive fits the sampler bank; the commit fence then refuses further
        // sampler mutations until adoption, so this reservation stays valid.
        {
            std::lock_guard guard(midiSettingsMutex);
            juce::String samplerPreflightError;
            if(!preflightSamplerArchive(projectOpenStaged->samplerClips,samplerPreflightError)){
                abortProjectOpen("Project open refused: "+samplerPreflightError);
                return;
            }
        }
        projectOpenHostedRuntime.reset();
        if(projectOpenStaged->hostedInstrument.plugin.identifier.empty()
            &&projectOpenStaged->mixer.input.sourceMode==aion::InputSourceMode::hostedInstrument){
            abortProjectOpen("Project open failed: hosted instrument is unavailable");
            return;
        }
        if(!projectOpenStaged->hostedInstrument.plugin.identifier.empty()){
            juce::String hostedError;
            projectOpenHostedRuntime=hostedInstrument->createRuntime(
                projectOpenStaged->hostedInstrument.plugin,projectOpenStaged->hostedInstrument.state,
                !projectOpenStaged->hostedInstrument.state.empty(),job->sampleRate,nullptr,hostedError);
            if(!projectOpenHostedRuntime){
                abortProjectOpen("Project open failed: hosted instrument is unavailable");
                return;
            }
        }
        projectOpenHostedEffectStage=HostedChainStage{};
        projectOpenHostedEffectEpoch=nextHostedChainEpochLocked();
        projectOpenHostedEffectPublished=false;
        projectOpenHostedEffectCommitted=false;
        {
            HostedChainStage prepared;
            juce::String effectStageError;
            if(!prepareHostedChainRestore(projectOpenStaged->hostedEffect,
                    projectOpenStaged->hostedEffectLegacyMode,job->sampleRate,prepared,effectStageError)){
                abortProjectOpen("Project open failed: "+(effectStageError.isNotEmpty()
                    ?effectStageError:juce::String("hosted effect chain is unavailable")));
                return;
            }
            projectOpenStaged->mixer.input.order=prepared.order;
            projectOpenStaged->mixer.input.chainEpoch=projectOpenHostedEffectEpoch;
            if(!aion::validMixerSettings(projectOpenStaged->mixer)){
                abortProjectOpen("Project open failed: hosted effect chain is invalid");
                return;
            }
            {
                const int stageLatency=hostedStageReportedLatencyLocked(prepared);
                const int instrumentLatency=projectOpenStaged->mixer.input.sourceMode==aion::InputSourceMode::hostedInstrument
                    &&projectOpenHostedRuntime
                    ?std::max(0,projectOpenHostedRuntime->latencySamples.load(std::memory_order_relaxed)):0;
                if(stageLatency>aion::hostedInputMaxLatencySamples
                    ||instrumentLatency>aion::hostedInputMaxLatencySamples
                    ||static_cast<std::int64_t>(stageLatency)+instrumentLatency>aion::hostedInputMaxLatencySamples){
                    abortProjectOpen("Project open failed: hosted input latency exceeds the supported bound");
                    return;
                }
            }
            if(hostedEffect){
                for(std::size_t slot=0;slot<aion::HostedEffectChainHost::maxSlots;++slot){
                    if(slot<prepared.placements.size()&&slot<prepared.runtimes.size()
                        &&prepared.runtimes[slot]){
                        hostedEffect->publishSlotRuntime(slot,std::move(prepared.runtimes[slot]),
                            prepared.placements[slot].state.bypass,projectOpenHostedEffectEpoch);
                    }else{
                        hostedEffect->publishSlotClear(slot,projectOpenHostedEffectEpoch);
                    }
                }
            }
            projectOpenHostedEffectStage=std::move(prepared);
            projectOpenHostedEffectPublished=true;
        }
        if(job->injectedFailure.load(std::memory_order_acquire)
            ==static_cast<int>(ProjectOpenInjectedFailure::publication)){
            abortProjectOpen("Project open failed: injected publication failure");
            return;
        }
        // From here through adoption, ordinary mutation commands are refused at
        // the request boundary. This is the explicit commit boundary: no accepted
        // edit can be overwritten by the archived names/settings.
        projectOpenCommitParameterNormalized.clear();
        for(const auto* parameter:getParameters())
            projectOpenCommitParameterNormalized.push_back(parameter->getValue());
        projectOpenCommitFence.store(true,std::memory_order_release);
        aion::LoopBank::ProjectOpenEffects effects;
        effects.bankRequest=projectOpenBankRequest;
        effects.commitAfx=true;
        if(!aion::afx::validSnapshot(aion::afx::snapshotOf(projectOpenStaged->afx.specs,
                projectOpenStaged->afx.count,1))){
            abortProjectOpen("Project open failed: saved AFX state could not be prepared");
            return;
        }
        effects.afx=aion::afx::snapshotOf(projectOpenStaged->afx.specs,projectOpenStaged->afx.count,1);
        // A tracker play admitted during preparation (unchanged mode/selection
        // is non-durable) is fenced here before the audio install boundary so
        // old-song rows can never start or mutate newly installed project clips
        // before message adoption.
        engine.stopTracker();
        projectOpenInstalledResult={};
        if(!engine.requestProjectOpen(job->request,job->generation,job->sampleRate,
                job->cancellation,projectOpenPins,std::move(job->openTracks),&effects,
                &projectOpenStaged->midi,
                projectOpenReplace?aion::LoopBank::ProjectOpenPolicy::replaceStopped
                                  :aion::LoopBank::ProjectOpenPolicy::emptySession,
                job->editRevision,true,&projectOpenStaged->mixer)){
            abortProjectOpen("Project open failed: the install transaction was refused");
            return;
        }
        projectOpenState=ProjectOpenState::committing;
        projectOpenStatus="Installing project";
        if(projectOpenStageHold.load(std::memory_order_acquire)==4)
            projectOpenStageReached.store(4,std::memory_order_release);
        return;
    }
    if(projectOpenState==ProjectOpenState::committing){
        if(projectOpenStageHold.load(std::memory_order_acquire)==4){
            projectOpenStageReached.store(4,std::memory_order_release);
            return;
        }
        aion::LoopBank::ProjectOpenResult installed{};
        if(!engine.popProjectOpen(installed)){
            if(projectOpenCancelRequested)engine.cancelProjectOpen();
            return;
        }
        if(installed.status==aion::LoopBank::ProjectOpenStatus::accepted){
            projectOpenInstalledResult=installed;
            projectOpenInstalled=true;
            projectOpenState=ProjectOpenState::adopting;
            // STOP ALL is a priority panic and can act on the installed session
            // immediately. Clears wait for adoption below so archived names and
            // settings cannot revive over them.
            flushProjectOpenBarriers(false);
            return;
        }
        juce::String reason;
        switch(installed.status){
            case aion::LoopBank::ProjectOpenStatus::nonempty:reason="Project open refused: the session is not empty";break;
            case aion::LoopBank::ProjectOpenStatus::busy:reason="Project open refused: capture/finalization is active";break;
            case aion::LoopBank::ProjectOpenStatus::stale:reason="Project open cancelled: the session changed";break;
            case aion::LoopBank::ProjectOpenStatus::cancelled:reason="Project open cancelled";break;
            case aion::LoopBank::ProjectOpenStatus::outOfMemory:reason="Project open failed: out of memory";break;
            case aion::LoopBank::ProjectOpenStatus::invalid:reason="Project open failed: invalid project audio";break;
            default:reason="Project open failed: install transaction failed";break;
        }
        abortProjectOpen(reason);
        return;
    }
    if(projectOpenState!=ProjectOpenState::adopting)return;
    if(projectOpenInstalledResult.effectsRequest){
        aion::ArpBankResult receipt;
        if(!engine.popProjectArpBank(receipt)){
            if(juce::Time::getMillisecondCounterHiRes()>projectOpenDeadline){
                projectOpenStatus="Project open failed: effect receipt was not acknowledged";
                finishProjectOpen(ProjectOpenState::failed,projectOpenStatus);
            }
            return;
        }
        projectOpenBankSubmitted=false;
        if(receipt.requestId!=projectOpenInstalledResult.effectsRequest
            ||receipt.status!=aion::ArpPreparationStatus::ready){
            // The audio boundary committed PCM and FX together; a mismatch here
            // is a programming error, never a reason to fabricate a rollback.
            jassert(false);
        }
        // The one receipt is consumed; later adopting polls must not look for it
        // again (notably when a deterministic hold pauses before adoption).
        projectOpenInstalledResult.effectsRequest=0;
    }
    if(projectOpenStageHold.load(std::memory_order_acquire)==3){
        projectOpenStageReached.store(3,std::memory_order_release);
        return;
    }
    if(!projectOpenMessageAdopted){
        if(!adoptProjectOpenMessageState()){
            // Every fallible resource was validated before audio admission. This
            // is a programming-error guard, never a partial opened report.
            finishProjectOpen(ProjectOpenState::failed,
                "Project open failed: adopted state could not be applied");
            return;
        }
        projectOpenMessageAdopted=true;
        // The archived message state now owns every name/settings/history slot;
        // clears admitted after the audio boundary execute against that state.
        flushProjectOpenBarriers(true);
    }
    auto& currentJob=projectOpenJob;
    projectOpenStatus="Project opened: "+juce::String(static_cast<int>(currentJob?currentJob->presentTracks:0))
        +" of "+juce::String(static_cast<int>(aion::LoopBank::trackCount))+" tracks";
    if(droneDelayRestoreRefused||droneReverbRestoreRefused)
        projectOpenStatus+="; drone D/B kept audio-prepared settings where saved storage was unavailable";
    if(droneArpRestoreRefused)
        projectOpenStatus+="; drone A disabled where saved Arp storage was unavailable";
    // Wait for one audio view carrying the adopted MIDI revision before
    // publishing the terminal state. This is the small, explicit message
    // acknowledgement window; it touches no PCM or effect resource.
    projectOpenState=ProjectOpenState::confirming;
    projectOpenDeadline=juce::Time::getMillisecondCounterHiRes()+5000.0;
    return;
}
void AionProcessor::serviceProjectOpenConfirming(){
    for(unsigned n=0;n<8&&engine.popView(latest);++n){}
    std::uint32_t adoptedRevision=0;
    {std::lock_guard guard(midiSettingsMutex);adoptedRevision=midiSettings.revision;}
    const bool confirmed=latest.generation==engine.generation()
        &&latest.midi.revision>=adoptedRevision;
    if(confirmed||juce::Time::getMillisecondCounterHiRes()>projectOpenDeadline){
        // D2b35: the archive became the accepted session, so it is the one path
        // REOPEN LAST may use. A cancelled/failed open never reaches this point.
        // D2b36: the fixed recovery archive is never remembered as a project
        // choice even though it opened through the same transaction.
        if(projectOpenJob&&!projectOpenRecovery)
            rememberProjectRecent(projectOpenJob->target,projectOpenJob->recentIntent);
        finishProjectOpen(ProjectOpenState::opened,projectOpenStatus);
    }
}
bool AionProcessor::rememberProjectRecent(const juce::File& target,std::uint64_t intent){
    if(target==juce::File{}||intent==0)return false;
    // Ordering is by admitted intent identity, not completion wall-clock: an
    // older asynchronous save/open finishing later is a harmless refusal.
    if(projectRecentAcceptedIntent!=0&&intent<=projectRecentAcceptedIntent)return false;
    projectRecentAcceptedIntent=intent;
    projectRecent.remember(target.getFullPathName());
    return true;
}
void AionProcessor::cancelProjectOpen(){
    if(projectOpenState==ProjectOpenState::choosing){
        ++projectOpenChooserToken;projectOpenChooser.reset();
        finishProjectOpen(ProjectOpenState::cancelled,"Project open cancelled");
        return;
    }
    if(!projectOpenAvailable(projectOpenState))return;
    if(projectOpenState==ProjectOpenState::restoring)return;
    if(projectOpenState==ProjectOpenState::adopting
        ||projectOpenState==ProjectOpenState::confirming)return; // The one audio boundary already committed.
    if(projectOpenState==ProjectOpenState::awaitingReplace){
        projectOpenCancelRequested=true;
        abortProjectOpen("Project open cancelled");
        return;
    }
    projectOpenCancelRequested=true;
    if(projectOpenJob)projectOpenJob->cancel.store(true,std::memory_order_release);
    if(projectOpenState==ProjectOpenState::committing)engine.cancelProjectOpen();
    if(projectOpenState==ProjectOpenState::preparing)
        abortProjectOpen("Project open cancelled");
    else
        projectOpenStatus="Cancelling project open";
}
void AionProcessor::cancelProjectOpenChooser(){
    // Editor/navigation teardown retires a GUI-owned chooser or confirmation.
    // A CLI-owned path open is independent of any editor and keeps running.
    if(projectOpenState==ProjectOpenState::choosing){cancelProjectOpen();return;}
    if(projectOpenGui&&projectOpenAvailable(projectOpenState))cancelProjectOpen();
}
void AionProcessor::runProjectInspectWorker(AionProcessor* self,std::shared_ptr<ProjectInspectJob> job) noexcept {
    const auto cancelled=[&]{return job->cancel.load(std::memory_order_acquire);};
    const auto checkCancelled=[&]{if(cancelled())throw ProjectInspectCancelled{};};
    try {
        if(job->injectedFailure.load(std::memory_order_acquire)
            ==static_cast<int>(ProjectInspectInjectedFailure::outOfMemory))
            throw std::bad_alloc();
        if(cancelled())throw ProjectInspectCancelled{};
        if(job->holdForTest.load(std::memory_order_acquire)){
            job->holdReached.store(true,std::memory_order_release);
            while(job->holdForTest.load(std::memory_order_acquire)&&!cancelled())
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        checkCancelled();
        juce::FileInputStream stream(job->target);
        if(!stream.openedOk())throw ProjectInspectError{"Project archive could not be opened"};
        const auto fileSize=stream.getTotalLength();
        if(fileSize<=0||static_cast<std::uint64_t>(fileSize)>projectArchiveLimit)
            throw ProjectInspectError{"Project archive size is outside the supported bound"};
        job->archiveBytes=static_cast<std::uint64_t>(fileSize);
        std::vector<ProjectZipEntry> entries;
        juce::String structError;
        if(!projectReadCentralDirectory(stream,static_cast<std::uint64_t>(fileSize),entries,structError)){
            checkCancelled();
            throw ProjectInspectError{structError};
        }
        checkCancelled();
        const ProjectZipEntry* manifestEntry=nullptr;
        if(!projectEntryNamed(entries,"manifest.json",manifestEntry))
            throw ProjectInspectError{"Project archive is missing manifest.json"};
        const ProjectZipEntry* stateEntry=nullptr;
        if(!projectEntryNamed(entries,"state.bin",stateEntry))
            throw ProjectInspectError{"Project archive is missing state.bin"};
        std::vector<std::uint8_t> manifestBytes;
        juce::String readError;
        if(!projectReadEntry(stream,*manifestEntry,projectManifestLimit,manifestBytes,job->cancel,readError)){
            checkCancelled();
            throw ProjectInspectError{readError};
        }
        checkCancelled();
        if(!juce::CharPointer_UTF8::isValidString(
            reinterpret_cast<const char*>(manifestBytes.data()),static_cast<int>(manifestBytes.size())))
            throw ProjectInspectError{"Project manifest is not valid UTF-8"};
        if(!projectJsonNestingBounded(reinterpret_cast<const char*>(manifestBytes.data()),
                                      static_cast<int>(manifestBytes.size())))
            throw ProjectInspectError{"Project manifest JSON nesting exceeds the supported bound"};
        juce::var manifest;
        try {
            manifest=juce::JSON::parse(juce::String::fromUTF8(
                reinterpret_cast<const char*>(manifestBytes.data()),static_cast<int>(manifestBytes.size())));
        } catch(...) {
            throw ProjectInspectError{"Project manifest is not valid JSON"};
        }
        if(!manifest.isObject())throw ProjectInspectError{"Project manifest is not a JSON object"};
        auto* root=manifest.getDynamicObject();
        juce::String extra;
        if(!projectOnlyProperties(*root,{"format","formatVersion","appVersion","createdUtc",
            "projectName","sampleRate","snapshotFrame","state","stateSha256","tracks","samplers"},extra))
            throw ProjectInspectError{"Project manifest has unsupported field '"+extra+"'"};
        const auto format=root->getProperty("format");
        if(!format.isString()||format.toString()!="aion-project")
            throw ProjectInspectError{"Project manifest format is not aion-project"};
        const auto version=root->getProperty("formatVersion");
        juce::int64 versionValue=0;
        if(!projectInteger(version,versionValue))
            throw ProjectInspectError{"Project manifest formatVersion must be an integer"};
        if(versionValue!=1)
            throw ProjectInspectError{"Unsupported project format version "
                +juce::String(static_cast<int>(versionValue))+"; this build reads version 1"};
        job->formatVersion=1;
        const auto appVersion=root->getProperty("appVersion");
        if(!appVersion.isString()||!projectTextValid(appVersion.toString(),256))
            throw ProjectInspectError{"Project manifest appVersion is not bounded UTF-8 text"};
        job->appVersion=appVersion.toString();
        const auto createdUtc=root->getProperty("createdUtc");
        if(!createdUtc.isString()||!projectTextValid(createdUtc.toString(),128))
            throw ProjectInspectError{"Project manifest createdUtc is not bounded UTF-8 text"};
        job->createdUtc=createdUtc.toString();
        const auto projectName=root->getProperty("projectName");
        if(!projectName.isString()||!projectTextValid(projectName.toString(),4096))
            throw ProjectInspectError{"Project manifest projectName is not bounded UTF-8 text"};
        job->projectName=projectName.toString();
        double sampleRate=0;
        if(!projectNumber(root->getProperty("sampleRate"),sampleRate)
            ||sampleRate<8000.0||sampleRate>384000.0||std::floor(sampleRate)!=sampleRate)
            throw ProjectInspectError{"Project manifest sampleRate is invalid"};
        job->sampleRate=sampleRate;
        juce::int64 snapshotFrame=0;
        if(!projectInteger(root->getProperty("snapshotFrame"),snapshotFrame)||snapshotFrame<0)
            throw ProjectInspectError{"Project manifest snapshotFrame is invalid"};
        job->snapshotFrame=static_cast<std::int64_t>(snapshotFrame);
        const auto stateName=root->getProperty("state");
        if(!stateName.isString()||stateName.toString()!="state.bin")
            throw ProjectInspectError{"Project manifest state filename is unsupported"};
        const auto stateSha=root->getProperty("stateSha256");
        if(!stateSha.isString()||!projectShaValid(stateSha.toString()))
            throw ProjectInspectError{"Project manifest stateSha256 is invalid"};
        const auto tracks=root->getProperty("tracks");
        if(!tracks.isArray()||tracks.getArray()==nullptr
            ||tracks.getArray()->size()!=static_cast<int>(aion::LoopBank::trackCount))
            throw ProjectInspectError{"Project manifest must contain exactly 20 tracks"};
        std::vector<std::string> expected{"manifest.json","state.bin"};
        job->trackCount=aion::LoopBank::trackCount;
        std::array<bool,aion::samplerCapacity> samplerPresent{};
        std::array<std::uint32_t,aion::samplerCapacity> samplerLengths{};
        std::array<unsigned,aion::samplerCapacity> samplerChannels{};
        std::array<double,aion::samplerCapacity> samplerRates{};
        std::array<juce::String,aion::samplerCapacity> samplerSha{};
        for(int index=0;index<static_cast<int>(aion::LoopBank::trackCount);++index){
            const auto& trackValue=(*tracks.getArray())[index];
            if(!trackValue.isObject())
                throw ProjectInspectError{"Project track "+juce::String(index)+" is not an object"};
            auto* track=trackValue.getDynamicObject();
            if(!projectOnlyProperties(*track,{"id","name","sourceChannels","length","volume","pan",
                "muted","feedback","playbackRate","startDelay","reverse","originalBpm",
                "dynamicRecorded","audio","audioSha256"},extra))
                throw ProjectInspectError{"Project track "+juce::String(index)
                    +" has unsupported field '"+extra+"'"};
            juce::int64 id=0;
            if(!projectInteger(track->getProperty("id"),id)||id!=index)
                throw ProjectInspectError{"Project track ID/order mismatch at "+juce::String(index)};
            auto& summary=job->tracks[static_cast<unsigned>(index)];
            summary.id=static_cast<unsigned>(index);
            const auto name=track->getProperty("name");
            if(!name.isString()||!projectTextValid(name.toString(),4096))
                throw ProjectInspectError{"Project track "+juce::String(index)+" name is invalid"};
            summary.name=name.toString();
            if(job->forOpen)job->openNames[static_cast<unsigned>(index)]=summary.name;
            juce::int64 channels=0;
            if(!projectInteger(track->getProperty("sourceChannels"),channels)
                ||(channels!=1&&channels!=2))
                throw ProjectInspectError{"Project track "+juce::String(index)+" channel count is invalid"};
            juce::int64 length=0;
            if(!projectInteger(track->getProperty("length"),length)||length<0
                ||length>static_cast<juce::int64>(aion::LoopBank::defaultFrames))
                throw ProjectInspectError{"Project track "+juce::String(index)+" length is invalid"};
            double volume=0,pan=0,feedback=0,playbackRate=0,startDelay=0;
            if(!projectNumber(track->getProperty("volume"),volume)||volume<0||volume>2)
                throw ProjectInspectError{"Project track "+juce::String(index)+" volume is invalid"};
            if(!projectNumber(track->getProperty("pan"),pan)||pan<0||pan>10)
                throw ProjectInspectError{"Project track "+juce::String(index)+" pan is invalid"};
            if(!projectNumber(track->getProperty("feedback"),feedback)||feedback<0||feedback>1)
                throw ProjectInspectError{"Project track "+juce::String(index)+" feedback is invalid"};
            if(!projectNumber(track->getProperty("playbackRate"),playbackRate)
                ||playbackRate<0.25||playbackRate>2)
                throw ProjectInspectError{"Project track "+juce::String(index)+" playbackRate is invalid"};
            if(!projectNumber(track->getProperty("startDelay"),startDelay)||startDelay<0
                ||startDelay>static_cast<double>(aion::LoopBank::defaultFrames))
                throw ProjectInspectError{"Project track "+juce::String(index)+" startDelay is invalid"};
            if(!track->getProperty("muted").isBool()||!track->getProperty("reverse").isBool()
                ||!track->getProperty("dynamicRecorded").isBool())
                throw ProjectInspectError{"Project track "+juce::String(index)+" flags are invalid"};
            const auto originalBpm=track->getProperty("originalBpm");
            double bpm=0;
            if(!originalBpm.isVoid()){
                if(!projectNumber(originalBpm,bpm)||bpm<=0||bpm>999)
                    throw ProjectInspectError{"Project track "+juce::String(index)+" originalBpm is invalid"};
            }
            if(job->forOpen){
                // Staged controls travel with the same validated manifest strings.
                // Float narrowing happens once here; the core transaction revalidates
                // the exact values before adopting any clip.
                auto& open=job->openTracks[static_cast<unsigned>(index)];
                open.volume=static_cast<float>(volume);
                open.pan=static_cast<float>(pan);
                open.feedback=static_cast<float>(feedback);
                open.playbackRate=static_cast<float>(playbackRate);
                open.startDelay=startDelay;
                open.originalBpm=bpm;
                open.muted=static_cast<bool>(track->getProperty("muted"));
                open.reverse=static_cast<bool>(track->getProperty("reverse"));
                open.dynamicRecorded=static_cast<bool>(track->getProperty("dynamicRecorded"));
                open.length=static_cast<std::uint32_t>(length);
                open.sourceChannels=static_cast<std::uint8_t>(channels);
            }
            const auto audio=track->getProperty("audio");
            const auto audioSha=track->getProperty("audioSha256");
            if(audio.isVoid()!=audioSha.isVoid())
                throw ProjectInspectError{"Project track "+juce::String(index)+" audio identity is incomplete"};
            if(audio.isVoid()){
                if(length!=0)
                    throw ProjectInspectError{"Project empty track "+juce::String(index)+" has a nonzero length"};
                summary.present=false;
                summary.length=0;
                summary.channels=static_cast<unsigned>(channels);
            }else{
                const auto expectedPath=juce::String("audio/loop-")
                    +juce::String(index).paddedLeft('0',2)+".wav";
                if(!audio.isString()||audio.toString()!=expectedPath)
                    throw ProjectInspectError{"Project track "+juce::String(index)+" audio path is unsupported"};
                if(!audioSha.isString()||!projectShaValid(audioSha.toString()))
                    throw ProjectInspectError{"Project track "+juce::String(index)+" audioSha256 is invalid"};
                if(length<=0)
                    throw ProjectInspectError{"Project track "+juce::String(index)+" has no audio length"};
                summary.present=true;
                summary.length=static_cast<std::uint32_t>(length);
                summary.channels=static_cast<unsigned>(channels);
                summary.sampleRate=sampleRate;
                expected.push_back(expectedPath.toStdString());
                ++job->presentTracks;
            }
        }
        const auto samplersValue=root->getProperty("samplers");
        if(!samplersValue.isVoid()){
            if(!samplersValue.isArray()||samplersValue.getArray()==nullptr)
                throw ProjectInspectError{"Project manifest samplers is not an array"};
            for(const auto& samplerValue:*samplersValue.getArray()){
                if(!samplerValue.isObject())
                    throw ProjectInspectError{"Project sampler entry is not an object"};
                auto* sampler=samplerValue.getDynamicObject();
                if(!projectOnlyProperties(*sampler,{"id","sourceChannels","length","sampleRate",
                    "audio","audioSha256"},extra))
                    throw ProjectInspectError{"Project sampler entry has unsupported field '"+extra+"'"};
                juce::int64 id=0;
                if(!projectInteger(sampler->getProperty("id"),id)||id<0
                    ||id>=static_cast<juce::int64>(aion::samplerCapacity))
                    throw ProjectInspectError{"Project sampler ID is invalid"};
                if(samplerPresent[static_cast<std::size_t>(id)])
                    throw ProjectInspectError{"Project manifest has duplicate sampler IDs"};
                juce::int64 channels=0,length=0;
                if(!projectInteger(sampler->getProperty("sourceChannels"),channels)
                    ||(channels!=1&&channels!=2))
                    throw ProjectInspectError{"Project sampler channel count is invalid"};
                if(!projectInteger(sampler->getProperty("length"),length)||length<=0
                    ||length>static_cast<juce::int64>(aion::samplerMaxFrames))
                    throw ProjectInspectError{"Project sampler length is invalid"};
                double samplerRate=0;
                if(!projectNumber(sampler->getProperty("sampleRate"),samplerRate)
                    ||samplerRate<8000.0||samplerRate>384000.0||std::floor(samplerRate)!=samplerRate)
                    throw ProjectInspectError{"Project sampler sample rate is invalid"};
                const auto audio=sampler->getProperty("audio");
                const auto audioSha=sampler->getProperty("audioSha256");
                const auto expectedPath=juce::String("audio/sampler-")
                    +juce::String(id).paddedLeft('0',2)+".wav";
                if(!audio.isString()||audio.toString()!=expectedPath)
                    throw ProjectInspectError{"Project sampler audio path is unsupported"};
                if(!audioSha.isString()||!projectShaValid(audioSha.toString()))
                    throw ProjectInspectError{"Project sampler audioSha256 is invalid"};
                samplerPresent[static_cast<std::size_t>(id)]=true;
                samplerLengths[static_cast<std::size_t>(id)]=static_cast<std::uint32_t>(length);
                samplerChannels[static_cast<std::size_t>(id)]=static_cast<unsigned>(channels);
                samplerRates[static_cast<std::size_t>(id)]=samplerRate;
                samplerSha[static_cast<std::size_t>(id)]=audioSha.toString();
                expected.push_back(expectedPath.toStdString());
            }
        }
        if(entries.size()!=expected.size())
            throw ProjectInspectError{"Project archive contains unexpected or missing entries"};
        for(const auto& name:expected){
            const ProjectZipEntry* entry=nullptr;
            if(!projectEntryNamed(entries,name,entry))
                throw ProjectInspectError{juce::String("Project archive is missing entry '")
                    +juce::String(name)+"'"};
        }
        std::vector<std::uint8_t> stateBytes;
        if(!projectReadEntry(stream,*stateEntry,projectStateLimit,stateBytes,job->cancel,readError)){
            checkCancelled();
            throw ProjectInspectError{readError};
        }
        if(hexString(sha256Hex(stateBytes))!=stateSha.toString())
            throw ProjectInspectError{"Project state SHA-256 does not match the manifest"};
        juce::String stateError;
        if(job->forOpen)job->openStaged=std::make_unique<ProjectOpenStaged>();
        if(!self->parseProjectStateBlock(stateBytes.data(),static_cast<int>(stateBytes.size()),
                                         job->forOpen?job->openStaged.get():nullptr,stateError))
            throw ProjectInspectError{stateError};
        job->stateBytes=stateBytes.size();
        job->stateSha256=stateSha.toString();
        job->audioBytes=0;
        for(unsigned index=0;index<aion::LoopBank::trackCount;++index){
            checkCancelled();
            auto& summary=job->tracks[index];
            if(!summary.present)continue;
            const auto path=juce::String("audio/loop-")+juce::String(index).paddedLeft('0',2)+".wav";
            const ProjectZipEntry* entry=nullptr;
            if(!projectEntryNamed(entries,path.toStdString(),entry))
                throw ProjectInspectError{"Project archive is missing audio for track "+juce::String(index)};
            std::vector<std::uint8_t> bytes;
            if(!projectReadEntry(stream,*entry,projectAudioLimit,bytes,job->cancel,readError)){
                checkCancelled();
                throw ProjectInspectError{readError};
            }
            job->audioBytes+=bytes.size();
            const auto& trackEntry=(*tracks.getArray())[static_cast<int>(index)];
            const auto expectedSha=trackEntry["audioSha256"].toString();
            if(hexString(sha256Hex(bytes))!=expectedSha)
                throw ProjectInspectError{"Project track "+juce::String(index)
                    +" audio SHA-256 does not match the manifest"};
            aion::WavData decoded;
            const auto status=aion::decodeWavProjectFloat32(bytes,static_cast<double>(sampleRate),
                aion::LoopBank::defaultFrames,decoded,&job->cancel);
            if(status!=aion::WavDecodeStatus::ok){
                checkCancelled();
                throw ProjectInspectError{"Project track "+juce::String(index)
                    +" audio rejected: "+juce::String(aion::wavDecodeStatusName(status))};
            }
            // The S1 writer emits one canonical float32 layout with a fact frame
            // count. Validate every header field, declared length and rate before
            // accepting the decoded frames.
            const bool canonical=bytes.size()>=56
                &&std::memcmp(bytes.data(),"RIFF",4)==0&&std::memcmp(bytes.data()+8,"WAVE",4)==0
                &&projectRead32(bytes.data()+4)==bytes.size()-8
                &&std::memcmp(bytes.data()+12,"fmt ",4)==0&&projectRead32(bytes.data()+16)==16
                &&projectRead16(bytes.data()+20)==3
                &&projectRead16(bytes.data()+22)==summary.channels
                &&projectRead32(bytes.data()+24)==static_cast<std::uint32_t>(sampleRate)
                &&projectRead32(bytes.data()+28)==static_cast<std::uint32_t>(sampleRate)*summary.channels*4u
                &&projectRead16(bytes.data()+32)==summary.channels*4u
                &&projectRead16(bytes.data()+34)==32
                &&std::memcmp(bytes.data()+36,"fact",4)==0&&projectRead32(bytes.data()+40)==4
                &&projectRead32(bytes.data()+44)==summary.length
                &&std::memcmp(bytes.data()+48,"data",4)==0
                &&projectRead32(bytes.data()+52)==summary.length*summary.channels*4u
                &&projectRead32(bytes.data()+52)==bytes.size()-56;
            if(!canonical)
                throw ProjectInspectError{"Project track "+juce::String(index)
                    +" WAV header/length/channel/rate is inconsistent"};
            if(decoded.length()!=summary.length||decoded.channels!=summary.channels
                ||decoded.sampleRate!=static_cast<double>(sampleRate))
                throw ProjectInspectError{"Project track "+juce::String(index)
                    +" audio length/channel/rate does not match the manifest"};
            // Hash the canonical little-endian float bits so signed zero,
            // subnormals and >1.0 headroom are proven preserved exactly.
            Sha256 pcmHash;
            std::uint8_t bits[4];
            for(std::uint32_t frame=0;frame<decoded.length();++frame){
                for(unsigned channel=0;channel<decoded.channels;++channel){
                    const auto sample=channel==0?decoded.left[frame]:decoded.right[frame];
                    const auto raw=std::bit_cast<std::uint32_t>(sample);
                    bits[0]=static_cast<std::uint8_t>(raw);
                    bits[1]=static_cast<std::uint8_t>(raw>>8);
                    bits[2]=static_cast<std::uint8_t>(raw>>16);
                    bits[3]=static_cast<std::uint8_t>(raw>>24);
                    pcmHash.update(bits,sizeof bits);
                }
            }
            summary.pcmSha256=hexString(pcmHash.hex());
            if(job->forOpen){
                auto& open=job->openTracks[index];
                open.present=true;
                open.length=summary.length;
                open.sourceChannels=static_cast<std::uint8_t>(summary.channels);
                open.left=std::move(decoded.left);
                open.right=std::move(decoded.right);
            }
        }
        for(unsigned id=0;id<aion::samplerCapacity;++id){
            if(!samplerPresent[id])continue;
            checkCancelled();
            const auto path=juce::String("audio/sampler-")+juce::String(id).paddedLeft('0',2)+".wav";
            const ProjectZipEntry* entry=nullptr;
            if(!projectEntryNamed(entries,path.toStdString(),entry))
                throw ProjectInspectError{"Project archive is missing audio for sampler "+juce::String(id)};
            std::vector<std::uint8_t> bytes;
            if(!projectReadEntry(stream,*entry,projectSamplerAudioLimit,bytes,job->cancel,readError)){
                checkCancelled();
                throw ProjectInspectError{readError};
            }
            job->audioBytes+=bytes.size();
            if(hexString(sha256Hex(bytes))!=samplerSha[id])
                throw ProjectInspectError{"Project sampler "+juce::String(id)
                    +" audio SHA-256 does not match the manifest"};
            aion::WavData decoded;
            const auto status=aion::decodeWavProjectFloat32(bytes,samplerRates[id],
                aion::samplerMaxFrames,decoded,&job->cancel);
            if(status!=aion::WavDecodeStatus::ok){
                checkCancelled();
                throw ProjectInspectError{"Project sampler "+juce::String(id)
                    +" audio rejected: "+juce::String(aion::wavDecodeStatusName(status))};
            }
            const auto expectedRate=static_cast<std::uint32_t>(samplerRates[id]);
            const auto expectedChannels=samplerChannels[id];
            const bool canonical=bytes.size()>=56
                &&std::memcmp(bytes.data(),"RIFF",4)==0&&std::memcmp(bytes.data()+8,"WAVE",4)==0
                &&projectRead32(bytes.data()+4)==bytes.size()-8
                &&std::memcmp(bytes.data()+12,"fmt ",4)==0&&projectRead32(bytes.data()+16)==16
                &&projectRead16(bytes.data()+20)==3
                &&projectRead16(bytes.data()+22)==expectedChannels
                &&projectRead32(bytes.data()+24)==expectedRate
                &&projectRead32(bytes.data()+28)==expectedRate*expectedChannels*4u
                &&projectRead16(bytes.data()+32)==expectedChannels*4u
                &&projectRead16(bytes.data()+34)==32
                &&std::memcmp(bytes.data()+36,"fact",4)==0&&projectRead32(bytes.data()+40)==4
                &&projectRead32(bytes.data()+44)==samplerLengths[id]
                &&std::memcmp(bytes.data()+48,"data",4)==0
                &&projectRead32(bytes.data()+52)==samplerLengths[id]*expectedChannels*4u
                &&projectRead32(bytes.data()+52)==bytes.size()-56;
            if(!canonical)
                throw ProjectInspectError{"Project sampler "+juce::String(id)
                    +" WAV header/length/channel/rate is inconsistent"};
            if(decoded.length()!=samplerLengths[id]||decoded.channels!=expectedChannels
                ||decoded.sampleRate!=samplerRates[id])
                throw ProjectInspectError{"Project sampler "+juce::String(id)
                    +" audio length/channel/rate does not match the manifest"};
            if(job->forOpen){
                auto& open=job->openStaged->samplerClips[id];
                open.present=true;
                open.mono=expectedChannels==1;
                open.sampleRate=samplerRates[id];
                open.left=std::move(decoded.left);
                if(expectedChannels==2)open.right=std::move(decoded.right);
            }
        }
        if(job->forOpen){
            job->openState.setSize(stateBytes.size());
            if(stateBytes.size())std::memcpy(job->openState.getData(),stateBytes.data(),stateBytes.size());
        }
        job->status="Project validated";
        job->result.store(1,std::memory_order_release);
    } catch(const ProjectInspectCancelled&) {
        job->error="Project inspect cancelled";
        job->result.store(3,std::memory_order_release);
    } catch(const ProjectInspectError& failure) {
        job->error=failure.message;
        job->result.store(2,std::memory_order_release);
    } catch(const std::bad_alloc&) {
        job->error="Project inspect failed: out of memory";
        job->result.store(2,std::memory_order_release);
    } catch(...) {
        job->error="Project inspect failed: archive reader error";
        job->result.store(2,std::memory_order_release);
    }
}
// D2b36 synchronous validation of a just-written sibling temporary. This runs on
// the single project writer (never audio) and reuses the exact accepted reader.
bool AionProcessor::validateProjectArchiveFile(const juce::File& file,juce::String& error){
    auto job=std::make_shared<ProjectInspectJob>();
    job->target=file;
    job->request=1;
    job->forOpen=false;
    runProjectInspectWorker(this,job);
    const auto result=job->result.load(std::memory_order_acquire);
    if(result!=1){
        error=job->error.isNotEmpty()?job->error:juce::String("Project archive did not validate");
        return false;
    }
    error={};return true;
}
void AionProcessor::serviceWavExport(){
    const auto written=exportWriteResult->load(std::memory_order_acquire);
    if(written>0){
        juce::String cleanupFailures;
        if(written==1&&exportWriteWarning)cleanupFailures=*exportWriteWarning;
        if(exportWriteWarning)exportWriteWarning->clear();
        exportWriteResult->store(0,std::memory_order_release);
        exportBusy=false;exportOwner=WavExportOwner::none;
        exportStatus=written==1
            ?(cleanupFailures.isNotEmpty()
                ?juce::String("WAV saved; backup cleanup recovery required: could not remove staged backup file(s): ")
                    +cleanupFailures
                :juce::String("WAV saved"))
            :"WAV export failed: could not write the selected file";
        if(written!=1){exportDryPath.clear();exportWetPath.clear();}
    }
    if(exportOwner==WavExportOwner::drone){
        if(!droneExportPreparing){
            if(exportBusy&&exportWriteResult->load()==0&&!exportAbandoned
                &&engine.generation()!=exportGeneration){
                ++exportSequence;exportAbandoned=true;exportChooser.reset();
                exportBusy=false;exportOwner=WavExportOwner::none;
                exportDryPath.clear();exportWetPath.clear();exportStatus="WAV export cancelled";
            }
            return;
        }
        if(exportAbandoned||engine.generation()!=exportGeneration||!droneExportJob){
            if(droneExportCancel)droneExportCancel->store(true,std::memory_order_release);
            droneExportCancel.reset();droneExportJob.reset();droneExportPreparing=false;
            exportEncoding=false;exportBusy=false;exportOwner=WavExportOwner::none;
            exportDryPath.clear();exportWetPath.clear();exportStatus="WAV export cancelled";
            return;
        }
        auto job=droneExportJob;
        const auto state=job->state.load(std::memory_order_acquire);
        if(state==0)return;
        droneExportPreparing=false;exportEncoding=false;droneExportCancel.reset();
        if(state==1){
            droneExportJob.reset();
            exportStatus="Choose a WAV destination";
            auto dryData=std::make_shared<std::vector<std::uint8_t>>(std::move(job->dryBytes));
            auto wetData=std::make_shared<std::vector<std::uint8_t>>(std::move(job->wetBytes));
            const std::weak_ptr<int> lifetime=exportLifetime;
            auto choose=[this,lifetime,sequence=exportSequence,dryData,wetData](juce::File file){
                if(lifetime.expired()||exportAbandoned||sequence!=exportSequence
                    ||exportOwner!=WavExportOwner::drone)return;
                if(engine.generation()!=exportGeneration){
                    ++exportSequence;exportAbandoned=true;exportChooser.reset();
                    exportBusy=false;exportOwner=WavExportOwner::none;
                    exportDryPath.clear();exportWetPath.clear();exportStatus="WAV export cancelled";
                    return;
                }
                if(file==juce::File{}){
                    exportBusy=false;exportOwner=WavExportOwner::none;
                    exportDryPath.clear();exportWetPath.clear();exportStatus="WAV export cancelled";return;
                }
                auto wet=file;if(!wet.hasFileExtension("wav"))wet=wet.withFileExtension("wav");
                if(wet.getFileName().isEmpty()||wet.isDirectory()||!wet.getParentDirectory().isDirectory()){
                    exportBusy=false;exportOwner=WavExportOwner::none;
                    exportDryPath.clear();exportWetPath.clear();
                    exportStatus="WAV export failed: could not write the selected file";return;
                }
                const auto dry=wet.getParentDirectory().getChildFile(wet.getFileNameWithoutExtension()+".dry.wav");
                if(dry==wet||dry.isDirectory()){
                    exportBusy=false;exportOwner=WavExportOwner::none;
                    exportDryPath.clear();exportWetPath.clear();
                    exportStatus="WAV export failed: could not write the selected file";return;
                }
                if(dry.exists()&&!wet.exists()){
                    exportBusy=false;exportOwner=WavExportOwner::none;
                    exportDryPath.clear();exportWetPath.clear();
                    exportStatus="WAV export failed: dry destination exists; choose another filename";return;
                }
                exportDryPath=dry.getFullPathName();exportWetPath=wet.getFullPathName();
                exportStatus="Saving WAV";exportWriteWarning->clear();
                exportWriteResult->store(-1,std::memory_order_release);
                const bool injectBackupCleanup=droneExportFailureInjection.exchange(
                    0,std::memory_order_acq_rel)==1;
                try {
                    exportWriter.addJob([wet,dry,dryData,wetData,state=exportWriteResult,
                                         warning=exportWriteWarning,injectBackupCleanup]{
                        juce::String cleanupFailures;
                        bool ok=false;
                        try{ok=writeDroneWavPair(wet,dry,wetData,dryData,
                            injectBackupCleanup,cleanupFailures);}
                        catch(...){ok=false;cleanupFailures.clear();}
                        *warning=ok?cleanupFailures:juce::String();
                        state->store(ok?1:2,std::memory_order_release);
                    });
                }catch(...){exportWriteResult->store(2,std::memory_order_release);}
            };
            try {
                if(exportDestination)exportDestination(exportFilename,std::move(choose));
                else {
                    exportChooser=std::make_unique<juce::FileChooser>("Save Drone Dry/Wet WAV",
                        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile(exportFilename),"*.wav");
                    exportChooser->launchAsync(juce::FileBrowserComponent::saveMode|juce::FileBrowserComponent::canSelectFiles
                        |juce::FileBrowserComponent::warnAboutOverwriting,
                        [choose=std::move(choose)](const juce::FileChooser& chooser){choose(chooser.getResult());});
                }
            }catch(...){
                exportChooser.reset();exportBusy=false;exportOwner=WavExportOwner::none;
                exportDryPath.clear();exportWetPath.clear();
                exportStatus="WAV export failed: could not open the save dialog";
            }
            return;
        }
        droneExportJob.reset();exportBusy=false;exportOwner=WavExportOwner::none;
        exportDryPath.clear();exportWetPath.clear();
        if(state==3)exportStatus="WAV export cancelled";
        else {
            auto why=juce::String::fromUTF8(job->error.data(),static_cast<int>(job->error.size()));
            if(why.isEmpty())why="could not render drone";
            exportStatus="WAV export failed: "+why;
        }
        return;
    }
    // This shared service also owns meter generations. Keep it scheduled until
    // destruction: an idle stop could race the first host prepare wakeup.
    if(!exportEncoding)return;
    aion::WavExport output;if(!engine.popExport(output))return;
    exportEncoding=false;
    if(exportAbandoned||engine.generation()!=exportGeneration){
        exportBusy=false;exportOwner=WavExportOwner::none;exportStatus="WAV export cancelled";return;
    }
    if(output.bytes.empty()){
        exportBusy=false;exportOwner=WavExportOwner::none;
        exportStatus="WAV export failed: loop changed or encoding ran out of memory";return;
    }
    exportStatus="Choose a WAV destination";
    const std::weak_ptr<int> lifetime=exportLifetime;
    try {
    auto choose=[this,lifetime,sequence=exportSequence,data=std::make_shared<std::vector<std::uint8_t>>(std::move(output.bytes))](juce::File file){
        if(lifetime.expired()||exportAbandoned||sequence!=exportSequence||exportOwner==WavExportOwner::drone)return;
        if(file==juce::File{}){
            exportBusy=false;exportOwner=WavExportOwner::none;exportStatus="WAV export cancelled";return;
        }
        exportStatus="Saving WAV";if(exportWriteWarning)exportWriteWarning->clear();
        const auto injectedFailure=loopExportFailureInjection.exchange(0,std::memory_order_acq_rel);
        const bool injectBackupCleanup=injectedFailure==1;
        const bool injectPublishFailure=injectedFailure==2;
        exportWriteResult->store(-1,std::memory_order_release);
        try {exportWriter.addJob([file,data,state=exportWriteResult,warning=exportWriteWarning,
                injectBackupCleanup,injectPublishFailure]{
            bool ok=false;
            juce::String cleanupFailures;
            try{ok=writeLoopClipWav(file,data,injectBackupCleanup,injectPublishFailure,
                cleanupFailures);}catch(...){ok=false;cleanupFailures.clear();}
            *warning=ok?cleanupFailures:juce::String();
            state->store(ok?1:2,std::memory_order_release);
        });}catch(...){exportWriteResult->store(2,std::memory_order_release);}
    };
    if(exportDestination)exportDestination(exportFilename,std::move(choose));
    else {
        exportChooser=std::make_unique<juce::FileChooser>("Export Loop WAV",juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile(exportFilename),"*.wav");
        exportChooser->launchAsync(juce::FileBrowserComponent::saveMode|juce::FileBrowserComponent::canSelectFiles|juce::FileBrowserComponent::warnAboutOverwriting,
            [choose=std::move(choose)](const juce::FileChooser& chooser){choose(chooser.getResult());});
    }
    }catch(...){exportChooser.reset();exportBusy=false;exportOwner=WavExportOwner::none;exportStatus="WAV export failed: could not open the save dialog";}
}
void AionProcessor::timerCallback(){
   #if JucePlugin_Build_Standalone && ! JUCE_IOS && ! JUCE_ANDROID
    if(!cliServer)if(auto* holder=juce::StandalonePluginHolder::getInstance())if(holder->processor.get()==this)
        cliServer=std::make_unique<aion::LocalCommandServer>([this](const juce::var& command){return request({command});});
   #endif
    serviceMidi();
    serviceSamplers();
    serviceHostedInstrument();
    serviceMeters(true);
    serviceEqualizer();
    serviceLoadResult();
    serviceReaperExport();
    serviceMasterRecord();
    serviceLoadNaming();
    serviceProjectSave();
    serviceProjectAutosave();
    serviceProjectInspect();
    serviceProjectOpen();
    serviceProjectOpenBarrierReceipts();
    {std::lock_guard guard(midiSettingsMutex);
     if(droneFxServicePending.load(std::memory_order_acquire))serviceDroneFxReplacements();
     if(droneSession.freeze.active||droneFreezePending||droneFreezeRestoreAwaitingPrepare
         ||engine.droneBank().spectralFreezeActive()||engine.droneBank().spectralFreezePending()
         ||engine.droneBank().spectralFreezeWorkerServiceRequested()){
         aion::EngineView view{};
         for(unsigned n=0;n<8&&engine.popView(view);++n)latest=view;
         serviceDroneFreezeLocked();
     }}
    serviceWavExport();
}
void AionProcessor::invalidateDeviceClock() noexcept {
    activeDeviceClockEpoch.store(0,std::memory_order_release);
    if(deviceClockOwner)deviceClockOwner->advance();
    deviceClockOwner=nullptr;deviceClockEpoch=0;
}
void AionProcessor::releaseResources(){
    preparedGeneration.store(0,std::memory_order_release);
    engine.cancelDelayEdit();
    invalidateDeviceClock();
    // A released device stops producing the master tap. Retire the current
    // chooser token atomically so no late completion can start a take, then hand
    // chooser/temporary-file cleanup to the message timer. This path must not
    // touch the chooser, files, strings or buffers on the audio/host thread.
    masterRecordChooserToken.fetch_add(1,std::memory_order_acq_rel);
    masterRecordReleaseRequested.store(true,std::memory_order_release);
}
void AionProcessor::prepareToPlay(double rate, int) {
    preparedGeneration.store(0,std::memory_order_release);
    droneFreezeWorkerStopping.store(true,std::memory_order_release);
    droneFreezeWorker.removeAllJobs(true,-1);
    droneFreezeWorkerQueued.store(false,std::memory_order_release);
    // Prepare may run on a host/device thread. Retire chooser tokens atomically
    // and hand all save/take cleanup to the message owner timer; touching
    // message-owned vectors/temporary files here would race an active save.
    masterRecordChooserToken.fetch_add(1,std::memory_order_acq_rel);
    masterRecordPrepareRequested.store(true,std::memory_order_release);
    // A prepare request supersedes an unconsumed release request: both cancel
    // active work, and the message owner still owns the actual cleanup.
    masterRecordReleaseRequested.store(false,std::memory_order_release);
    // The read-only reader has no audio dependency. A reconfigure publishes only
    // this lock-free cancellation request; the message owner retires the job and
    // publishes its terminal status, so reconfigure/destruction cannot race the
    // job's shared ownership.
    projectInspectCancelRequested.store(true,std::memory_order_release);
    projectOpenCancelRequested.store(true,std::memory_order_release);
    invalidateDeviceClock();
    (void)processorClockReader(); // Warm platform counter paths after invalidating old observations.
    auto* nextDeviceClockOwner=controlledDeviceClockOwner;
#if JucePlugin_Build_Standalone
    if(auto* holder=juce::StandalonePluginHolder::getInstance())
        nextDeviceClockOwner=holder->processor.get()==this?&holder->aionDeviceClockBinding:nullptr;
#endif
    vst3ProgramOverflow.store(false,std::memory_order_relaxed);midiInputReady.store(inputAvailable(*this),std::memory_order_release);
    aion::DeviceOutputLatency latency;
    try{latency=outputLatencyReader?outputLatencyReader():standaloneOutputLatency(*this);}catch(...){latency={};}
    {std::lock_guard guard(midiSettingsMutex);
     // Stopped lifecycle only. Keep native reset and accepted FX intent atomic
     // to the message Timer, including a device-thread prepare with no editor.
     tapTempo.reset();
     for(unsigned n=0;n<8&&engine.popView(latest);++n){}
     // Loop-name strings remain message-owned. Its next service observes the
     // new generation and retires any unmatched pending load-name intent.
     (void)serviceEffectsRestore(); // Retire unread joint facts before changing generation; preparedGeneration=0 prevents new submission.
     // Latch an admitted full preset against the audio fact it actually reached
     // before the generation is replaced: a ready completion is adopted here (so
     // the new generation restores it from the confirmed caches) and an
     // uncommitted admission is left to the generation guard's bounded terminal.
     serviceFullPreset();
     if(arpOwner.bound()&&!arpRestorePending&&!effectsRestore.active)for(unsigned id=0;id<arpSettings.size();++id)if(!arpOwner.track(id)->pending)arpSettings[id]=arpOwner.track(id)->committed;
     // A single-track Delay/Reverb edit candidate is accepted intent, not a
     // confirmed audio fact. Never re-arm the new generation's retained restore
     // from it: keep the owner's last confirmed values instead. A whole-bank
     // restore (or a host load not yet submitted) keeps its retained intent.
     if(!delayRestorePending&&!delayOwner.restoring())
      for(unsigned id=0;id<aion::LoopBank::trackCount;++id)
       if(delayOwner.track(id)->pending)delaySettings[id]=delayOwner.track(id)->committed;
     if(!reverbRestorePending&&!reverbOwner.restoring())
      for(unsigned id=0;id<aion::LoopBank::trackCount;++id)
       if(reverbOwner.track(id)->pending)reverbSettings[id]=reverbOwner.track(id)->committed;
     discardSamplerFxReplacements();
     publishSamplerFx();
     engine.prepare(rate,aion::LoopBank::defaultFrames,latency);
     // Reprepare the off-audio hosted instrument at the stopped lifecycle
     // boundary. Failure latches its runtime failed so audio stays silent.
     { juce::String hostedError; if(!hostedInstrument->prepare(rate,hostedError))hostedInstrumentError=hostedError; }
     {
         juce::String effectError;
         if(!hostedEffect||!hostedEffect->prepare(rate,effectError)){
             for(auto& record:hostedPlacements)
                 if(effectError.isNotEmpty()&&record.error.isEmpty())record.error=effectError;
         }
     }
     // prepare rebuilds every D ring from the published state, so an unfinished
     // live replacement is retired with it instead of committing into the new
     // generation. Deferred restore work belongs to the old ring/graph generation too.
     discardDroneFxReplacements();
     reconcilePreparedDroneArpLocked();
     prepareDroneFreezeForPrepareLocked(rate);
     (void)engine.configureMixer(mixerSettings);
     // A reconfigure retires preparation/admission with the old generation. An
     // open chooser stays message-owned and its completion will fail the
     // generation check; the worker observes cancellation at its next check.
     loadWorkerStale.store(true,std::memory_order_release);
     loadWorkerCancel.store(true,std::memory_order_release);
     if(loadBusy&&!loadChooserOpen){loadBusy=false;loadRequest=0;loadWaveformId=0;loadLength=0;
         loadStatus="WAV load cancelled: audio configuration changed";}
     engine.prepareDuskBank(duskSettings);duskPending.fill({});duskLastRequest.fill(0);duskAccepted.fill(true);duskRestorePending=duskRestoreFailed=false;
     bool pendingZigZ=zigZRestorePending;for(const auto& edit:zigZPending)pendingZigZ|=edit.request!=0;
     zigZPending.fill({});zigZLastRequest.fill(0);zigZAccepted.fill(true);
     // prepare resets the render bank. Retain accepted Z controls for the
     // coordinated restore, including a host load not yet adopted by audio.
     zigZRestorePending=pendingZigZ||zigZSettings!=ZigZBank{};zigZRestoreFailed=false;
     bool pendingGriz=grizRestorePending;for(const auto& edit:grizPending)pendingGriz|=edit.request!=0;
     grizPending.fill({});grizLastRequest.fill(0);grizAccepted.fill(true);
     grizRestorePending=pendingGriz||grizSettings!=GrizBank{};grizRestoreFailed=false;
     bool delayedClear=false;for(auto& clear:pendingDelayClears){delayedClear|=clear.request!=0;clear={};}
     delayRestorePending=delayedClear||delaySettings!=aion::DelaySettingsOwner::Bank{};delayRestoreFailed=false;
     reverbRestorePending=reverbSettings!=aion::ReverbSettingsOwner::Bank{};reverbRestoreFailed=false;lastReverbRequest=0;pendingReverbClears.fill({});clearPendingReverbShapes(0,true);
     engine.prepareEqBank(eqSettings);engine.prepareCompressorBank(compressorSettings);engine.prepareDriveBank(driveSettings);driveRestorePending=false;drivePending.fill(0);driveClearing.fill(false);engine.prepareChainBank(chainSettings);chainRestorePending=afxRestorePending;chainPending.fill(0);chainClearing.fill(false);eqRestorePending=compressorRestorePending=false;eqPending.fill(0);eqClearing.fill(false);compressorPending.fill(0);compressorClearing.fill(false);
     auto renderIntent=arpSettings;for(auto& s:renderIntent)s.fresh=false;
     // Fresh classification alone needs no audio bank at first prepare. Keep a
     // previously accepted restore even for all-default legacy banks: their
     // explicit fresh=false must not be replaced by new-instance policy.
     arpRestorePending=arpRestorePending||renderIntent!=aion::ArpSettingsOwner::Bank{};++effectsIntent;lastEffectsRequest=nextRequest;lastOrdinaryRequest=0;}
    deviceClockOwner=nextDeviceClockOwner;
    deviceClockEpoch=deviceClockOwner?deviceClockOwner->advance():0;
    activeDeviceClockEpoch.store(deviceClockEpoch,std::memory_order_release);
    preparedGeneration.store(engine.generation(),std::memory_order_release);
    droneFreezeWorkerStopping.store(false,std::memory_order_release);
    // JUCE permits scheduling this existing Timer from a host prepare thread.
    // Only its message callback touches owners; no timer scheduling in processBlock.
    startTimer(25);
}
bool AionProcessor::meterPrepared() const noexcept {
    const auto prepared=preparedGeneration.load(std::memory_order_acquire);
    return prepared&&prepared==engine.generation()&&preparedGeneration.load(std::memory_order_acquire)==prepared;
}
void AionProcessor::serviceMeters(bool deliverQueued) noexcept {
    JUCE_ASSERT_MESSAGE_THREAD
    meterServiceStatus.current=false;
    const auto generation=preparedGeneration.load(std::memory_order_acquire);
    if(!generation||engine.generation()!=generation)return;
    for(auto& owner:*meterOwners)owner->reset(generation);
    if(preparedGeneration.load(std::memory_order_acquire)!=generation||engine.generation()!=generation)return;
    if(!(*meterTimers)[0]){
        for(unsigned id=0;id<meterTimers->size();++id)(*meterTimers)[id].emplace(*(*meterOwners)[id],&preparedGeneration,processorClockReader);
    }
    for(auto& timer:*meterTimers)timer->synchronise(); // Cancel obsolete prepare receipts without rearming deadlines.
    if(!meterDispatcher){
        aion::LoopMeterClearDispatcher::Routes routes{};
        for(unsigned id=0;id<routes.size();++id)routes[id]=&*(*meterTimers)[id];
        meterDispatcher.emplace(engine,routes);
    }else meterDispatcher->reset();
    if(meterServiceStatus.generation!=generation){meterServiceStatus={};meterServiceStatus.generation=generation;}
    const auto drained=meterDispatcher->drain(32); // Raw budget includes stale/lost discards.
    ++meterServiceStatus.passes;
    meterServiceStatus.examined+=drained.examined;meterServiceStatus.started+=drained.started;
    meterServiceStatus.cleared+=drained.cleared;meterServiceStatus.applied+=drained.applied;meterServiceStatus.rejected+=drained.rejected;
    meterServiceStatus.buffers+=drained.buffers;meterServiceStatus.bufferApplied+=drained.bufferApplied;
    meterServiceStatus.plays+=drained.plays;meterServiceStatus.playApplied+=drained.playApplied;
    meterServiceStatus.stops+=drained.stops;meterServiceStatus.stopApplied+=drained.stopApplied;
    meterServiceStatus.queued+=drained.queued;meterServiceStatus.queueApplied+=drained.queueApplied;
    meterServiceStatus.windows+=drained.windows;meterServiceStatus.windowApplied+=drained.windowApplied;meterServiceStatus.windowIgnored+=drained.windowIgnored;
    meterServiceStatus.current=drained.current&&meterPrepared()&&engine.generation()==generation;
    // Only the autonomous message tick delivers callbacks. RPC/readout service
    // must not fire them synchronously. A full raw budget may hide a cancellation
    // later in the FIFO: defer until a subsequent bounded drain reaches its end.
    // The retained command fact is the timer record; never infer a birth from
    // audio playing, a newer view, or a bare-track manual request.
    if(deliverQueued&&meterServiceStatus.current){
        if(drained.examined==32){++meterServiceStatus.queuedDeferredPasses;return;}
        const double now=processorClockReader();
        for(unsigned id=0;id<meterOwners->size();++id){
            if(!meterPrepared()||engine.generation()!=generation)break;
            aion::QueuedMeterCallbackTime due;
            if((*meterOwners)[id]->readQueuedCallbackTime(1,{1,now},due)&&due.remainingSeconds==0)
                (*meterTimers)[id]->requestQueuedGraphDue(due,1,{1,now});
            // Successful enqueue consumes this exact event once. FIFO failure
            // leaves it retryable on the next tick; no spin or deadline rearm.
        }
    }
}
bool AionProcessor::requestQueuedMeterWindowMessageThread(unsigned track) noexcept {
    JUCE_ASSERT_MESSAGE_THREAD
    if(!meterPrepared()||track>=aion::LoopBank::trackCount)return false;
    serviceMeters();
    if(!meterPrepared()||!meterTimers||!(*meterTimers)[track]||!meterOwners)return false;
    const auto& owner=*(*meterOwners)[track];
    return (*meterTimers)[track]->requestQueuedWindow(owner.queuedIntentId(),owner.queuedCallbackBuffer());
}
bool AionProcessor::requestQueuedMeterGraphMessageThread(unsigned track) noexcept {
    JUCE_ASSERT_MESSAGE_THREAD
    if(!meterPrepared()||track>=aion::LoopBank::trackCount)return false;
    serviceMeters();
    if(!meterPrepared()||!meterTimers||!(*meterTimers)[track]||!meterOwners)return false;
    const auto& owner=*(*meterOwners)[track];
    return (*meterTimers)[track]->requestQueuedGraph(owner.queuedIntentId(),owner.queuedCallbackBuffer());
}
bool AionProcessor::readQueuedMeterCallbackTimeMessageThread(unsigned track,aion::QueuedMeterCallbackTime& output) noexcept {
    JUCE_ASSERT_MESSAGE_THREAD
    if(!meterPrepared()||track>=aion::LoopBank::trackCount)return false;
    serviceMeters();
    if(!meterPrepared()||!meterOwners)return false;
    constexpr std::uint64_t counterOrigin=1; // Same configured reader as processBlock, never a host/DAC clock.
    aion::QueuedMeterCallbackTime candidate;
    if(!(*meterOwners)[track]->readQueuedCallbackTime(counterOrigin,{counterOrigin,processorClockReader()},candidate)
        ||!meterPrepared()||candidate.generation!=preparedGeneration.load(std::memory_order_acquire))return false;
    output=candidate;return true;
}
bool AionProcessor::requestQueuedMeterGraphDueMessageThread(const aion::QueuedMeterCallbackTime& expected) noexcept {
    JUCE_ASSERT_MESSAGE_THREAD
    if(!meterPrepared()||expected.track>=aion::LoopBank::trackCount)return false;
    serviceMeters();
    if(!meterPrepared()||!meterTimers||!(*meterTimers)[expected.track])return false;
    constexpr std::uint64_t counterOrigin=1;
    return (*meterTimers)[expected.track]->requestQueuedGraphDue(expected,counterOrigin,{counterOrigin,processorClockReader()});
}
bool AionProcessor::readMeterCleanupCallbackTimeMessageThread(unsigned track,aion::MeterStopCallbackTime& output) noexcept {
    JUCE_ASSERT_MESSAGE_THREAD
    if(!meterPrepared()||track>=aion::LoopBank::trackCount)return false;
    serviceMeters();
    if(!meterPrepared()||!meterOwners)return false;
    constexpr std::uint64_t counterOrigin=1;
    aion::MeterStopCallbackTime candidate;
    if(!(*meterOwners)[track]->readCleanupCallbackTime(counterOrigin,{counterOrigin,processorClockReader()},candidate)
        ||!meterPrepared()||candidate.generation!=preparedGeneration.load(std::memory_order_acquire))return false;
    output=candidate;return true;
}
MeterServiceStatus AionProcessor::inspectMeterServiceMessageThread() const noexcept {
    JUCE_ASSERT_MESSAGE_THREAD
    auto result=meterServiceStatus;
    if(meterOwners)for(const auto& owner:*meterOwners)if(owner){
        if(owner->inspect().present)++result.attachedGraphs;
        if(owner->queuedWindowTransaction().status==aion::QueuedWindowStatus::pending)++result.pendingWindows;
        if(owner->queuedWindowReady())++result.readyWindows;
    }
    if(meterTimers)for(const auto& timer:*meterTimers){
        if(timer){++result.cleanupRoutes;if(timer->pending())++result.pendingCleanups;}
    }
    result.current=result.current&&meterPrepared()&&result.generation==engine.generation()&&engine.meterGraphEventsCurrent();
    result.timerRunning=isTimerRunning();return result;
}
bool AionProcessor::readDevicePlayback(DevicePlaybackObservation& output) noexcept {
    JUCE_ASSERT_MESSAGE_THREAD
    const auto prepared=preparedGeneration.load(std::memory_order_acquire);
    if(!prepared)return false;
    const auto session=activeDeviceClockEpoch.load(std::memory_order_acquire);
    if(!session)return false;
    // Bound consumption even if audio publishes while the message owner reads.
    // Views carry their own complete callback stamp; do not query audio-owned
    // engine.clock() or accept another processor's caller-supplied metadata.
    {std::lock_guard latestGuard(midiSettingsMutex);for(unsigned n=0;n<8&&engine.popView(latest);++n){}}
    const auto generation=engine.generation();
    if(generation!=prepared||latest.generation!=generation)return false;
    DevicePlaybackObservation candidate;
    candidate.callback=latest.callbackClock;
    // This private origin identifies the configured native counter reader,
    // shared with processor capture. It is not a device epoch or host clock.
    constexpr std::uint64_t counterOrigin=1;
    const aion::MonotonicClockPoint wall{counterOrigin,processorClockReader()};
    if(!aion::capturedDeviceAudibleTime(candidate.callback,counterOrigin,wall,generation,candidate.time)
        ||activeDeviceClockEpoch.load(std::memory_order_acquire)!=session
        ||preparedGeneration.load(std::memory_order_acquire)!=prepared
        ||engine.generation()!=generation)return false;
    output=candidate;
    return true;
}
bool AionProcessor::isBusesLayoutSupported(const BusesLayout& b) const {
    return b.getMainOutputChannelSet() == juce::AudioChannelSet::stereo()
        && (b.getMainInputChannelSet().isDisabled() || b.getMainInputChannelSet() == juce::AudioChannelSet::mono()
            || b.getMainInputChannelSet() == juce::AudioChannelSet::stereo());
}
void AionProcessor::processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer& incomingMidi) {
    const aion::ProcessorClockObservation entry{processorClockReader(),true};
    const auto deviceEntry=aion::DeviceCallbackScope::take(deviceClockOwner,audio.getNumSamples(),deviceClockEpoch);
    const juce::ScopedNoDenormals noDenormals;
    for (int c = getTotalNumInputChannels(); c < audio.getNumChannels(); ++c) audio.clear(c, 0, audio.getNumSamples());
    if (getTotalNumInputChannels() == 1 && audio.getNumChannels() >= 2)
        audio.copyFrom(1, 0, audio, 0, 0, audio.getNumSamples());
    engine.setTarget(master->load(std::memory_order_relaxed));
    engine.setMonitoring(monitor->load(std::memory_order_relaxed) >= 0.5f);
    engine.setMetronome(metroEnabled->load()>=0.5f,metroVolume->load());
    engine.setAutoPlay(autoPlay->load(std::memory_order_relaxed) >= 0.5f);
    engine.configureSync({static_cast<aion::SyncMode>(static_cast<unsigned>(syncMode->load())),syncBpm->load(),
        static_cast<unsigned>(syncBars->load()),static_cast<unsigned>(syncNum->load()),static_cast<unsigned>(syncDen->load()),countIn->load()>=0.5f,countInAudio->load()>=0.5f});
    aion::Transport host;host.callbackFrame=engine.clock();
    if (auto* head = getPlayHead()) if (auto position = head->getPosition()) {
        host.hostValid=true;host.playing=position->getIsPlaying();host.recording=position->getIsRecording();host.looping=position->getIsLooping();
        if(auto value=position->getHostTimeNs()){host.hasHostTimeNs=true;host.hostTimeNs=*value;}
        if(auto value=position->getBpm()){host.hasBpm=true;host.bpm=*value;}
        if(auto value=position->getPpqPosition()){host.hasPpq=true;host.ppq=*value;}
        if(auto value=position->getTimeInSamples()){host.hasSamples=true;host.samplePosition=*value;}
        if(auto value=position->getTimeInSeconds()){host.hasSeconds=true;host.seconds=*value;}
        if(auto value=position->getTimeSignature()){host.hasTimeSignature=true;host.numerator=value->numerator;host.denominator=value->denominator;}
        if(auto value=position->getPpqPositionOfLastBarStart()){host.hasBarStart=true;host.barStartPpq=*value;}
        if(auto value=position->getLoopPoints()){host.hasLoopPoints=true;host.loopStartPpq=value->ppqStart;host.loopEndPpq=value->ppqEnd;}
    }
    engine.transport=aion::validatedTransport(host);
    std::size_t midiCount=0,inspected=0;bool midiOverflow=vst3ProgramOverflow.exchange(false,std::memory_order_acq_rel);
    engine.setMidiInputAvailable(getTotalNumInputChannels()>0&&midiInputReady.load(std::memory_order_acquire));
    for(const auto metadata:incomingMidi){
        if(++inspected>256){midiOverflow=true;break;}
        const auto* bytes=metadata.data;const int size=metadata.numBytes;
        if(size<1||size>3||bytes[0]<128||bytes[0]==240)continue;
        if(metadata.samplePosition<0||(audio.getNumSamples()==0?metadata.samplePosition!=0:metadata.samplePosition>=audio.getNumSamples())){midiOverflow=true;break;}
        midiEvents[midiCount++]={static_cast<std::uint32_t>(metadata.samplePosition),bytes[0],static_cast<std::uint8_t>(size>1?bytes[1]:0),static_cast<std::uint8_t>(size>2?bytes[2]:0),static_cast<std::uint8_t>(size)};
    }
    if(midiOverflow){engine.midiOverflow();midiCount=0;}
    engine.process(audio.getArrayOfWritePointers(), audio.getNumChannels(), audio.getNumSamples(),std::span(midiEvents.data(),midiCount),isNonRealtime(),entry,deviceEntry);
}
juce::AudioProcessorEditor* AionProcessor::createEditor() { return new AionWebEditor(*this); }
void AionProcessor::getStateInformation(juce::MemoryBlock& data) {
    std::lock_guard stateGuard(midiSettingsMutex);
    // Refresh the cached audio snapshot first. A host save can arrive after audio
    // committed accepted work but before any Timer service consumed its published
    // view; without this the confirmed banks (and therefore the saved base under a
    // newer accepted edit) could lag the audio fact. Bounded fixed storage only.
    for(unsigned n=0;n<8&&engine.popView(latest);++n){}
    // One coherent accepted-intent view before encoding. Each per-effect save only
    // services its own owner, so an unread ready full-preset receipt would leave the
    // scalar caches and the D/B/Arp bases from different states (a hybrid save).
    // This consumes only already-published receipts and never waits for audio.
    serviceEqualizer();
    recaptureHostedInstrumentForSave();
    auto state=parameters.copyState();juce::ValueTree stored("MidiSettings");
    {std::lock_guard guard(midiSettingsMutex);stored.setProperty("enabled",midiSettings.enabled,nullptr);
     stored.setProperty("version",14,nullptr);stored.setProperty("eqTrack",static_cast<int>(midiSettings.eqTrack),nullptr);
     for(unsigned i=0;i<aion::MidiSettings::bindingCount;++i)stored.setProperty("binding"+juce::String(i),static_cast<int>(midiSettings.bindings[i]),nullptr);}
    state.removeChild(state.getChildWithName("MidiSettings"),nullptr);state.appendChild(stored,nullptr);
    saveEqualizers(state);
    saveCompressors(state);
    saveDrives(state);
    saveChains(state);
    saveAfx(state);
    saveArps(state);
    saveDelays(state);
    saveReverbs(state);
    saveDusks(state);
    saveZigZs(state);
    saveGriz(state);
    saveDrones(state);
    saveSamplers(state);
    {std::lock_guard guard(midiSettingsMutex);saveTracker(state);}
    // Never inherit a previously loaded intent through the APVTS tree: only the
    // currently active, still-valid request may publish one.
    state.removeChild(state.getChildWithName("FullPresetIntent"),nullptr);
    saveFullPresetIntent(state); // Still-valid accepted intent only; never adoption.
    state.removeChild(state.getChildWithName("MixerState"),nullptr);
    state.appendChild(makeMixerStateTree(mixerSettings,inputFxLibrary),nullptr);
    state.removeChild(state.getChildWithName("HostedInstrumentState"),nullptr);
    state.appendChild(makeHostedInstrumentStateTree(hostedInstrumentState),nullptr);
    saveHostedEffect(state);
    savePluginLibrary(state);
    if (auto xml = state.createXml()) copyXmlToBinary(*xml, data);
}
void AionProcessor::setStateInformation(const void* data, int size) {
    if (size <= 0 || size > 1024 * 1024) return;
    // A host restore is a whole-session edit. Refuse it explicitly while the
    // replacement commit owns the boundary; it cannot be reported accepted and
    // then be erased by adoption because it is never applied.
    if(projectOpenCommitFence.load(std::memory_order_acquire))return;
    if (auto xml = getXmlFromBinary(data, size); xml && xml->hasTagName("AionState")) {
        auto state=juce::ValueTree::fromXml(*xml);EqBank restoredEq;CompressorBank restoredCompressor;ChainBank restoredChains;DriveBanks restoredDrives;aion::ArpSettingsOwner::Bank restoredArps;aion::DelaySettingsOwner::Bank restoredDelays;aion::ReverbSettingsOwner::Bank restoredReverbs;DuskBank restoredDusks;ZigZBank restoredZigZs;GrizBank restoredGriz;AfxRestored restoredAfx;
        // The file-defined registry is validated first: a restored chain may name
        // a registered letter, so its mask is the only admissible alphabet.
        if(!readAfx(state,restoredAfx)||!readEqualizers(state,restoredEq)||!readCompressors(state,restoredCompressor)||!readChains(state,restoredChains,restoredAfx.letterMask)||!readArps(state,restoredArps)||!readDrives(state,restoredDrives)||!readDelays(state,restoredDelays)||!readReverbs(state,restoredReverbs)||!readDusks(state,restoredDusks)||!readZigZs(state,restoredZigZs)||!readGriz(state,restoredGriz))return;
        // Versioned deferred intent is validated with everything else before any
        // APVTS/mapping/effect/metadata state is mutated.
        RestoredFullPreset restoredIntent;
        if(!parseFullPresetIntent(state,restoredIntent))return;
        aion::MidiSettings next;
        juce::String midiReason;
        // Shared staged parser: host load still tolerates a legacy tree with no
        // MIDI settings, while project inspect requires the complete v1 block.
        if(!parseMidiSettingsState(state,next,false,midiReason))return;
        aion::MixerSettings restoredMixer;
        aion::InputFxLibrary restoredLibrary;
        juce::String mixerReason;
        if(!parseMixerSettingsState(state,restoredMixer,restoredLibrary,mixerReason))return;
        aion::HostedInstrumentState restoredHosted;
        juce::String hostedReason;
        if(!parseHostedInstrumentStateTree(state,restoredHosted,hostedReason))return;
        if(restoredMixer.input.sourceMode==aion::InputSourceMode::hostedInstrument
            &&restoredHosted.plugin.identifier.empty())return;
        aion::PluginLibraryState restoredPluginLibrary;
        juce::String pluginLibraryReason;
        if(!parsePluginLibraryStateTree(state,restoredPluginLibrary,pluginLibraryReason))return;
        aion::HostedEffectChainState restoredHostedEffect;
        bool restoredHostedEffectLegacyMode=false;
        juce::String hostedEffectReason;
        if(!readRestoredHostedChain(state,restoredPluginLibrary,restoredMixer.input.fx,
                restoredHostedEffect,restoredHostedEffectLegacyMode,hostedEffectReason))return;
        if(!attachHostedOrderToMixer(restoredHostedEffect,restoredMixer,hostedEffectReason))return;
        DroneSession restoredDrones;
        if(!readDrones(state,restoredDrones))return;
        SamplerSession restoredSamplers;
        if(!readSamplers(state,restoredSamplers))return;
        TrackerSession restoredTracker;
        if(!readTracker(state,restoredTracker))return;
        {
            std::lock_guard guard(midiSettingsMutex);
            const auto restoredHostedEpoch=nextHostedChainEpochLocked();
            restoredMixer.input.chainEpoch=restoredHostedEpoch;
            // Reject before any live mutation when either bounded queue is full
            // or the staged pair is invalid. Both queues have one message-side
            // producer, so preflight remains valid through the paired push.
            if(!engine.canConfigureMidiAndMixer(next,restoredMixer))return;
            HostedChainStage restoredStage;
            juce::String effectStageError;
            const double hostedRate=engine.sampleRate()>0.0?engine.sampleRate():48000.0;
            if(!prepareHostedChainRestore(restoredHostedEffect,restoredHostedEffectLegacyMode,
                    hostedRate,restoredStage,effectStageError))return;
            restoredMixer.input.order=restoredStage.order;
            if(!aion::validMixerSettings(restoredMixer))return;
            std::unique_ptr<aion::HostedRuntime> preparedHosted;
            if(!restoredHosted.plugin.identifier.empty()){
                juce::String hostedError;
                preparedHosted=hostedInstrument->createRuntime(restoredHosted.plugin,restoredHosted.state,
                    !restoredHosted.state.empty(),hostedRate,nullptr,hostedError);
                if(!preparedHosted)return;
            }
            {
                const int stageLatency=hostedStageReportedLatencyLocked(restoredStage);
                const int instrumentLatency=restoredMixer.input.sourceMode==aion::InputSourceMode::hostedInstrument
                    &&preparedHosted
                    ?std::max(0,preparedHosted->latencySamples.load(std::memory_order_relaxed)):0;
                if(stageLatency>aion::hostedInputMaxLatencySamples
                    ||instrumentLatency>aion::hostedInputMaxLatencySamples
                    ||static_cast<std::int64_t>(stageLatency)+instrumentLatency>aion::hostedInputMaxLatencySamples)
                    return;
            }
            next.learnToken=midiSettings.learnToken+1;
            const bool duskMidiWasEnabled=engine.duskMidiEnabled();engine.enableDuskMidi(false);
            const bool zigZMidiWasEnabled=engine.zigZMidiEnabled();engine.enableZigZMidi(false);
            const bool grizMidiWasEnabled=engine.grizMidiEnabled();engine.enableGrizMidi(false);
            if(hostedEffect){
                for(std::size_t slot=0;slot<aion::HostedEffectChainHost::maxSlots;++slot){
                    if(slot<restoredStage.placements.size()&&slot<restoredStage.runtimes.size()
                        &&restoredStage.runtimes[slot]){
                        hostedEffect->publishSlotRuntime(slot,std::move(restoredStage.runtimes[slot]),
                            restoredStage.placements[slot].state.bypass,restoredHostedEpoch);
                    }else{
                        hostedEffect->publishSlotClear(slot,restoredHostedEpoch);
                    }
                }
            }
            const bool injectedStatePublicationFailure=hostedStatePublicationFailureForTest;
            hostedStatePublicationFailureForTest=false;
            if(injectedStatePublicationFailure||!updateMidi(next,&restoredMixer)){
                engine.enableDuskMidi(duskMidiWasEnabled);engine.enableZigZMidi(zigZMidiWasEnabled);engine.enableGrizMidi(grizMidiWasEnabled);
                if(hostedEffect)
                    for(std::size_t slot=0;slot<aion::HostedEffectChainHost::maxSlots;++slot)
                        hostedEffect->discardSlotPendingEpoch(slot,restoredHostedEpoch);
                return;
            }
            if(hostedEffect)
                for(std::size_t slot=0;slot<aion::HostedEffectChainHost::maxSlots;++slot)
                    hostedEffect->commitSlotStaged(slot,restoredHostedEpoch);
            tapTempo.reset(); // A host state load replaces the tempo authority too.
            mixerSettings=restoredMixer;
            inputFxLibrary=restoredLibrary;
            hostedInstrument->publish(std::move(preparedHosted));
            hostedInstrumentState=restoredHosted;
            hostedInstrumentError={};
            setHostedInstrumentRecaptureState(restoredHosted.plugin.identifier.empty()
                ?HostedInstrumentRecaptureState::none:HostedInstrumentRecaptureState::idle,{});
            hostedPlacements=std::move(restoredStage.placements);
            hostedNextPlacementId=restoredStage.nextPlacementId;
            hostedLegacyViewId=restoredStage.legacyViewId;
            hostedChainMode=!hostedPlacements.empty()&&!restoredStage.legacyMode;
            pluginLibrary=std::move(restoredPluginLibrary);
            pluginLibraryStatus={};
            const auto droneChainRevision=droneSession.chainRevision;
            const auto droneParamRevision=droneSession.paramRevision;
            const auto samplerChainRevision=samplerSession.chainRevision;
            discardDroneFxReplacements();
            reconcileRestoredDroneEffects(restoredDrones);
            droneSession=restoredDrones;assignDroneFxRevisions(droneSession,droneChainRevision);assignDroneParamRevisions(droneSession,droneParamRevision);afterDroneSessionRestoreLocked();
            samplerSession=restoredSamplers;samplerPickerRestoreEpoch.fetch_add(1,std::memory_order_release);requestSamplerRetireLocked();publishSamplerControls();restoreSamplerFx(samplerChainRevision);
            engine.stopTracker();
            const auto nextTrackerEpoch=trackerSession.contentEpoch+1;
            trackerSession=std::move(restoredTracker);
            trackerSession.contentEpoch=nextTrackerEpoch;
            (void)publishTrackers();
            duskSettings=restoredDusks;duskRestorePending=true;duskRestoreFailed=false;duskPending.fill({});duskLastRequest.fill(0);duskAccepted.fill(false);
            bool zigZDirty=false;for(unsigned id=0;id<restoredZigZs.size();++id)zigZDirty|=restoredZigZs[id]!=latest.tracks[id].zigZ;
            zigZSettings=restoredZigZs;zigZRestorePending=zigZDirty;zigZRestoreFailed=false;zigZPending.fill({});zigZLastRequest.fill(0);zigZAccepted.fill(!zigZDirty);
            bool grizDirty=false;for(unsigned id=0;id<restoredGriz.size();++id)grizDirty|=restoredGriz[id]!=latest.tracks[id].griz;
            grizSettings=restoredGriz;grizRestorePending=grizDirty;grizRestoreFailed=false;grizPending.fill({});grizLastRequest.fill(0);grizAccepted.fill(!grizDirty);
            delayOwner.suspendMidi(true); // Keep joint revision proof exclusive until its enclosing owner confirms.
            reverbOwner.suspendMidi(true); // Same exclusivity for B until the joint receipt is adopted.
            eqSettings=restoredEq;eqRestorePending=true;eqPending.fill(0);eqClearing.fill(false);
            compressorSettings=restoredCompressor;compressorRestorePending=true;compressorPending.fill(0);compressorClearing.fill(false);
            chainSettings=restoredChains;chainRestorePending=true;chainPending.fill(0);chainClearing.fill(false);
            // Retire any in-flight registry work before publishing the restored
            // intent; the joint chain restore waits for its audio acknowledgement.
            afxOwner.cancel();
            // A host load is the new presentation authority: an older import
            // caption, a pending chain-letter decision and any late receipt must
            // not revive into this session.
            retireAfxImportFeedbackLocked();
            retireAfxDecisionLocked();
            // A host state load supersedes a picker intent opened before it; the
            // message service retires the actual dialog and discards its path.
            ++afxPickerRestoreEpoch;
            afxSettings=restoredAfx;
            afxRestorePending=true;afxRestoreSubmitted=false;afxRestoreFailed=false;
            arpSettings=restoredArps;arpRestorePending=true;
            driveSettings=restoredDrives;driveRestorePending=true;drivePending.fill(0);driveClearing.fill(false);
            delaySettings=restoredDelays;delayRestorePending=delayRestoreFailed=false;pendingDelayClears.fill({});
            reverbSettings=restoredReverbs;reverbRestorePending=true;reverbRestoreFailed=false;lastReverbRequest=0;pendingReverbClears.fill({});clearPendingReverbShapes(0,true);
            restoredFullPreset=restoredIntent; // Admitted later by the ordinary service as a NEW request.
            // Accepted command order at load time: a later accepted same-target edit
            // or clear supersedes this record instead of letting it replay over it.
            restoredFullPreset.intentSerial=targetIntentSerials[restoredFullPreset.track];
            // The deferred intent is a load-time record only; it must not become
            // part of the APVTS tree that would be re-saved as an adoption claim.
            state.removeChild(state.getChildWithName("FullPresetIntent"),nullptr);
            ++effectsIntent;engine.cancelArpPreparation(); // Host thread publishes cancellation only, never consumes or enqueues.
            engine.cancelDelayEdit(); // Cancel obsolete D work; the sole joint owner submits the validated bank.
            engine.cancelReverbEdit(); // Retire older B work before the sole owner submits the new load.
            parameters.replaceState(state);
            arpTiming=readArpTiming();arpTempoSeen=++arpTempoIntent; // Restore explicit original BPMs, not an incidental APVTS notification.
        }
        // Preset restoration changes values without automation events. Ask wrappers
        // to refresh their cached parameter values after committing, outside our lock.
        updateHostDisplay(juce::AudioProcessorListener::ChangeDetails{}.withParameterInfoChanged(true));
        noteProjectOpenEdit();
    }
}
void AionProcessor::applySyncBpmLocked(double value) {
    // Caller holds midiSettingsMutex. This is the existing validated BPM setter:
    // APVTS gesture/ordering first, then the shared Arp tempo service.
    if(!std::isfinite(value)||value<10.0||value>999.0)return;
    auto* parameter=parameters.getParameter("syncBpm");
    jassert(parameter!=nullptr);
    parameter->beginChangeGesture();
    parameter->setValueNotifyingHost(parameter->convertTo0to1(static_cast<float>(value)));
    parameter->endChangeGesture();
    observeArpTempo(true);serviceArpTempo(true);
}
bool AionProcessor::projectOpenReadOnlyRequest(const juce::String& operation,const juce::String& action){
    if(operation.isEmpty())return false;
    // Requests that never carry a durable session edit. They are fixed
    // operations, not an action-string inference: export/load-picker/stutter and
    // device traffic is transient or read-only.
    if(operation=="hello"||operation=="snapshot"||operation=="cancelExport"
        ||operation=="exportLoop"||operation=="cancelLoad"||operation=="chooseLoopFile"
        ||operation=="releaseStutter"||operation=="midiDevices"||operation=="setMidiDevice")return true;
    // Only the state query is read-only. Device set/restart are app-level
    // configuration, not durable project content, but must still respect the
    // project-open commit fence like other live-owner mutations.
    if(operation=="audioConfig")return action=="get"||action.isEmpty();
    if(operation=="fullPreset")return action=="list"||action=="get";
    if(operation=="midiConfig")return action=="save"||action=="cancelLearn";
    if(operation=="afx")return action.isEmpty()||action=="status"||action=="list"
        ||action=="cancel"||action=="choose";
    // Project actions own their own open/save transaction boundary and none is a
    // durable session edit, so none may bump the replacement revision fence.
    if(operation=="project")return action=="status"||action=="cancel"||action=="open"
        ||action=="reopen"||action=="confirmOpen"||action=="inspect"||action=="save"
        ||action=="forget"||action=="recover";
    // Read-only projections are recognized only for the exact operation that
    // implements them. An ignored action field on a mutating operation
    // (renameLoop, loop, setParameter, loadLoop, ...) must stay a durable edit:
    // otherwise it would bypass both the commit/pending-clear barrier and the
    // revision fence, letting the opened archive overwrite the accepted edit.
    if(operation=="delay"||operation=="reverb"||operation=="arp"||operation=="drive"
        ||operation=="dusk"||operation=="zigZ"||operation=="griz")return action=="get";
    if(operation=="equalizer"||operation=="compressor")return action=="get"||action=="curve";
    if(operation=="signalChain")return action=="get"||action=="presets";
    if(operation=="drone")return action=="get"||action=="status"||action=="chainGet"||action=="userPresetList"||action=="export"||action=="freezeStatus";
    if(operation=="sampler")return action=="get"||action=="status";
    if(operation=="tracker")return action.isEmpty()||action=="get"||action=="status"||action=="save";
    if(operation=="mixer")return action=="presets";
    if(operation=="hostedInstrument")return action=="formats"||action=="discover"||action=="get";
    if(operation=="hostedEffect")return action=="get";
    if(operation=="pluginLibrary")return action=="get"||action=="list"||action=="getPaths"||action=="paths"||action=="scanState"||action=="scanResult"||action=="cancelScan";
    // Unknown or mutating operations default to guarded/revision-tracked.
    return false;
}
namespace { bool droneInteger(const juce::var&,double&); }
bool AionProcessor::projectOpenRevisionEditRequest(const juce::String& operation,const juce::String& action,const juce::var& request){
    if(operation=="panic")return false; // Non-destructive live panic is not a session edit.
    if(projectOpenReadOnlyRequest(operation,action))return false;
    // App-level audio device and plugin scan-folder operations persist in
    // device/config storage, never in the durable project or autosave revision.
    if(operation=="audioConfig")return false;
    if(operation=="pluginLibrary")
        return action!="addPath"&&action!="removePath"&&action!="browsePath"
            &&action!="scan"&&action!="scanFolders";
    // Learn arming, performance-mode override and explicit learn cancellation are
    // transient ownership, not saved MIDI mappings. The existing adoption retires
    // them deliberately; treating them as durable edits would break that contract.
    if(operation=="midiConfig")
        return action!="learn"&&action!="mode"&&action!="sus"&&action!="cancelLearn"&&action!="save";
    if(operation=="tracker"){
        if(action=="stop"||action=="pause")return false;
        if(action!="play")return true;
        // Play is runtime transport unless it changes the persisted mode/pattern
        // selection stored in TrackerState. In that case it is a durable edit.
        // Hosts may call setStateInformation from another thread, so the session
        // read must use the same recursive mutex as restore/save/handlers.
        std::lock_guard trackerGuard(midiSettingsMutex);
        bool nextSongMode=trackerSession.songMode;
        const auto mode=request.getProperty("mode",{});
        if(mode.isString()){
            const auto text=mode.toString();
            if(text=="song")nextSongMode=true;
            else if(text=="pattern")nextSongMode=false;
            else return false; // Invalid mode rejects in the handler.
        }else if(mode.isBool())nextSongMode=static_cast<bool>(mode);
        else if(!mode.isVoid())return false;
        unsigned nextSelected=trackerSession.selectedPattern;
        const auto pattern=request.getProperty("pattern",{});
        if(!pattern.isVoid()){
            double number=0;
            if(!droneInteger(pattern,number)||number<0
                ||number>static_cast<double>(aion::trackerMaxPatterns-1))return false;
            nextSelected=static_cast<unsigned>(number);
        }
        return nextSongMode!=trackerSession.songMode||nextSelected!=trackerSession.selectedPattern;
    }
    return true;
}
juce::var AionProcessor::request(const juce::Array<juce::var>& args) {
    jassert(juce::MessageManager::getInstance()->isThisTheMessageThread());
    serviceMidi();
    serviceSamplers();
    serviceHostedInstrument();
    servicePluginScan();
    serviceMeters();
    serviceLoadResult();
    serviceReaperExport();
    serviceMasterRecord();
    serviceWavExport();
    serviceProjectSave();
    // A foreground project SAVE/INSPECT/OPEN transaction owns the boundary. Do
    // not start a background recovery from this preamble; the transaction's own
    // admission cancels and settles an already-active one without refusing.
    juce::String operation,requestAction;
    const bool validEnvelope=args.size()==1&&args[0].getDynamicObject()!=nullptr;
    if(validEnvelope){
        operation=args[0].getProperty("operation",{}).toString();
        requestAction=args[0].getProperty("action",{}).toString();
    }
    const bool foregroundProjectTransaction=validEnvelope&&operation=="project"
        &&(requestAction=="save"||requestAction=="inspect"||requestAction=="open"
           ||requestAction=="reopen"||requestAction=="recover"
           ||requestAction=="confirmOpen"||requestAction=="cancel");
    if(!foregroundProjectTransaction)serviceProjectAutosave();
    serviceProjectInspect();
    serviceProjectOpen();
    // Release a retained priority clear only from a consumed audio view whose
    // exact clear request receipt proves execution, after its name was reconciled.
    serviceProjectOpenBarrierReceipts();
    auto* result = new juce::DynamicObject(); juce::var reply(result);
    result->setProperty("protocol", 1); result->setProperty("ok", false);
    const auto fail = [result, &reply](const juce::String& reason) { result->setProperty("error", reason); return reply; };
    if (!validEnvelope) return fail("Expected one request object");
    const auto& request = args[0];
    const auto session=request.getProperty("_aionSession",{});
    if(!session.isVoid()){
        if(!session.isString()||session.toString().isEmpty()||session.toString().length()>128)return fail("Invalid bridge session");
        result->setProperty("_aionSession",session); // Echo on success AND failure, message thread only.
    }
    const bool projectOpenReadOnly=projectOpenReadOnlyRequest(operation,requestAction);
    // Priority owner barriers are never durable edits: STOP ALL/DEL/DEL ALL must
    // remain available while an open owns the commit boundary. They are routed
    // below against the exact transaction stage instead of being rejected here.
    const bool projectOpenPriorityBarrier=operation=="panic"
        ||(operation=="loop"&&(requestAction=="stopAll"||requestAction=="clear"||requestAction=="clearAll"));
    if((projectOpenCommitFence.load(std::memory_order_acquire)||hasPendingProjectOpenBarriers())
        &&!projectOpenReadOnly&&!projectOpenPriorityBarrier)
        return fail("A priority clear is still pending or the project open is committing; wait and retry");
    // Count every accepted durable edit for the replacement revision fence. The
    // destructor runs on every return path and only observes an ok reply.
    struct ProjectOpenEditNote {
        AionProcessor& owner; const juce::DynamicObject& reply; bool active;
        ~ProjectOpenEditNote(){
            if(active&&static_cast<bool>(reply.getProperty("ok"))){
                owner.noteProjectOpenEdit();
                owner.noteProjectAutosaveDirty();
            }
        }
    } projectOpenEditNote{*this,*result,projectOpenRevisionEditRequest(operation,requestAction,request)};
    // Cancel owns the boundary before ordinary service can read/import a
    // completed picker selection. Validate the envelope/session first so an
    // invalid request cannot retire a live dialog. This is an explicit user
    // cancellation, so it publishes the cancelled import stage.
    const bool afxCancel = operation == "afx" && requestAction == "cancel";
    // A decision-specific gesture is scoped: validate and cancel that exact
    // serial/token/generation BEFORE ordinary service can consume a newer
    // selected path. A stale gesture can never touch a newer decision. The
    // legacy no-serial afx cancel stays global for CLI callers.
    const bool scopedDecisionCancel = afxCancel &&
        (request.getDynamicObject()->hasProperty("decision") || request.getDynamicObject()->hasProperty("token"));
    if (afxCancel && !scopedDecisionCancel) cancelAfxChooser(true);
    if (scopedDecisionCancel) {
        cancelAfxDecisionScoped(request, *result);
        return reply;
    }
    // Other requests consume ready file-defined receipts before answering.
    serviceAfx();
    // Consume acknowledged clears before reading/editing labels. Only fixed-size
    // epochs cross from audio; string allocation and destruction stay here.
    aion::EngineView view{};
    {
        std::lock_guard latestGuard(midiSettingsMutex);
        while (engine.popView(view)) latest = view;
        reconcileLoopNamesLocked();
        serviceLoadNameLocked();
    }
    serviceEqualizer();
    aion::WaveformEvent waveform{};
    while(engine.popWaveform(waveform))waveformCache[waveform.track]=waveform;
    aion::LiveInputEvent live{};while(engine.popLiveInput(live))latestLiveInput=live;
    {std::lock_guard freezeGuard(midiSettingsMutex);serviceDroneFreezeLocked();}
    if (operation == "hello" || operation == "snapshot") {
        result->setProperty("ok", true); result->setProperty("stage", "native-loop-preview");
        result->setProperty("legacyAudioEnabled", false);
        afxSnapshot(*result);
        const auto& host=latest.hostTransport;auto* hostData=new juce::DynamicObject();juce::var hostReply(hostData);
        hostData->setProperty("available",host.hostValid);hostData->setProperty("callbackFrame",static_cast<juce::int64>(host.callbackFrame));
        hostData->setProperty("playing",host.playing);hostData->setProperty("recording",host.recording);hostData->setProperty("looping",host.looping);
        hostData->setProperty("bpm",host.hasBpm?juce::var(host.bpm):juce::var());hostData->setProperty("ppq",host.hasPpq?juce::var(host.ppq):juce::var());
        hostData->setProperty("samplePosition",host.hasSamples?juce::var(static_cast<juce::int64>(host.samplePosition)):juce::var());
        hostData->setProperty("seconds",host.hasSeconds?juce::var(host.seconds):juce::var());
        hostData->setProperty("numerator",host.hasTimeSignature?juce::var(host.numerator):juce::var());hostData->setProperty("denominator",host.hasTimeSignature?juce::var(host.denominator):juce::var());
        hostData->setProperty("loopStartPpq",host.hasLoopPoints?juce::var(host.loopStartPpq):juce::var());hostData->setProperty("loopEndPpq",host.hasLoopPoints?juce::var(host.loopEndPpq):juce::var());
        hostData->setProperty("barStartPpq",host.hasBarStart?juce::var(host.barStartPpq):juce::var());result->setProperty("hostTransport",hostReply);

        auto* midiView=new juce::DynamicObject();juce::var midiReply(midiView);juce::Array<juce::var> bindings;
        for(const auto binding:latest.midi.bindings)bindings.add(static_cast<int>(binding));
        juce::Array<juce::var> recentMidi;
        const auto observed=latest.midi.observed;
        for(unsigned n=0,count=std::min(observed,8u);n<count;++n){const auto& item=latest.midi.recent[(observed-count+n)%8];auto* event=new juce::DynamicObject();
            event->setProperty("frame",static_cast<juce::int64>(item.frame));event->setProperty("status",item.event.status);event->setProperty("data1",item.event.data1);event->setProperty("data2",item.event.data2);event->setProperty("size",item.event.size);recentMidi.add(juce::var(event));}
        midiView->setProperty("recent",recentMidi);
        midiView->setProperty("bindings",bindings);midiView->setProperty("enabled",latest.midi.enabled);midiView->setProperty("revision",static_cast<int>(latest.midi.revision));
        midiView->setProperty("eqTrack",static_cast<int>(latest.midi.eqTrack));
        midiView->setProperty("mode",latest.midi.mode);midiView->setProperty("modeRevision",static_cast<int>(latest.midi.modeRevision));midiView->setProperty("sustain",latest.midi.sustain);midiView->setProperty("held",static_cast<int>(latest.midi.held));
        {std::lock_guard guard(midiSettingsMutex);midiView->setProperty("learnTarget",midiSettings.learnTarget);midiView->setProperty("learnChannel",static_cast<int>(midiSettings.learnChannel));}
        midiView->setProperty("messages",static_cast<int>(latest.midi.messages));midiView->setProperty("overflows",static_cast<int>(latest.midi.overflows));midiView->setProperty("rejected",static_cast<int>(latest.midi.rejected));midiView->setProperty("actions",static_cast<int>(latest.midi.actions));
        midiView->setProperty("status",midiStatus);result->setProperty("midi",midiReply);
        const float masterValue = master->load();
        result->setProperty("masterGain", std::isfinite(masterValue) ? juce::jlimit(0.0f, 2.0f, masterValue) : 0.0f);
        result->setProperty("inputAvailable",effectiveInputAvailable());
        droneSnapshot(*result);
        samplerSnapshot(*result);
        {std::lock_guard guard(midiSettingsMutex);result->setProperty("tracker",trackerStatusValue(latest.tracker));}
        const bool metroOn=metroEnabled->load()>=0.5f;
        const float metroLevel=metroVolume->load();
        result->setProperty("metronomeEnabled",metroOn);
        result->setProperty("metronomeVolume",std::isfinite(metroLevel)?juce::jlimit(0.0f,2.0f,metroLevel):0.0f);
        result->setProperty("metronomeFlash",metroOn&&latest.metronomeFlash);
        result->setProperty("inputMonitor", monitor->load() >= 0.5f);
        result->setProperty("autoPlayAfterRecord", autoPlay->load() >= 0.5f);
        result->setProperty("generation", static_cast<int>(latest.generation));
        result->setProperty("audioReady", latest.generation != 0 && latest.generation == engine.generation()
            &&preparedGeneration.load(std::memory_order_acquire)==latest.generation);
        result->setProperty("frame", static_cast<juce::int64>(latest.frame));
        result->setProperty("sampleRate", latest.sampleRate);
        result->setProperty("freeFrames", static_cast<int>(latest.freeFrames));
        result->setProperty("inputPeak", latest.inputPeak); result->setProperty("outputPeak", latest.outputPeak);result->setProperty("masterPeak",latest.masterPeak);result->setProperty("preClampPeak",latest.preClampPeak);
        {
            {
                std::lock_guard guard(midiSettingsMutex);
                result->setProperty("mixer",mixerSnapshotValueLocked(effectiveInputAvailable()));
                result->setProperty("hostedEffectChain",hostedEffectChainSnapshotLocked(false));
                juce::Array<juce::var> folders;
                for(const auto& folder:pluginScanFolders)folders.add(folder);
                result->setProperty("pluginScanFolders",folders);
                result->setProperty("pluginScan",pluginScanStateValue());
            }
            result->setProperty("hostedInstrument",hostedInstrumentSnapshot(false));
            result->setProperty("hostedEffect",hostedEffectSnapshot(false));
            result->setProperty("pluginLibrary",pluginLibrarySnapshot());
            result->setProperty("inputMeter",meterReadingValue(latest.inputMeter));
            result->setProperty("recordMeter",meterReadingValue(latest.recordMeter));
        }
        result->setProperty("lastRequestId", static_cast<juce::int64>(latest.lastRequestId));
        result->setProperty("lastAppliedAction", static_cast<int>(latest.lastAppliedAction));
        result->setProperty("lastAppliedTrack", static_cast<int>(latest.lastAppliedTrack));
        result->setProperty("lastAppliedFrame", static_cast<juce::int64>(latest.lastAppliedFrame));
        result->setProperty("rejected", latest.rejected); result->setProperty("poolFull", latest.poolFull);
        result->setProperty("audioReset", latest.audioReset);
        result->setProperty("exportBusy",exportBusy);result->setProperty("exportStatus",exportStatus);result->setProperty("exportFilename",exportFilename);
        result->setProperty("exportDryPath",exportDryPath);result->setProperty("exportWetPath",exportWetPath);
        result->setProperty("reaperExportBusy",reaperExportBusy);
        result->setProperty("reaperExportState",reaperExportState);
        result->setProperty("reaperExportStatus",reaperExportStatus);
        result->setProperty("reaperExportRequest",static_cast<juce::int64>(reaperExportRequest));
        result->setProperty("reaperExportTrack",static_cast<int>(reaperExportTrack));
        result->setProperty("reaperExportProjectPath",reaperExportProjectPath);
        result->setProperty("reaperExportMediaPath",reaperExportMediaPath);
        {
            juce::Array<juce::var> mediaPaths;
            for(const auto& path:reaperExportMediaPaths)mediaPaths.add(path);
            result->setProperty("reaperExportMediaPaths",mediaPaths);
        }
        {
            const char* names[]={"idle","choosing","starting","recording","stopping","saved","failed","cancelled"};
            const auto index=static_cast<unsigned>(masterRecordState);
            result->setProperty("masterRecordState",names[index<8?index:0]);
            result->setProperty("masterRecordStatus",masterRecordStatus);
            result->setProperty("masterRecordPath",masterRecordOutputs[masterOutput].path);
            result->setProperty("masterRecordStems",juce::var(masterRecordStemSnapshot()));
            result->setProperty("masterRecordFrames",static_cast<juce::int64>(masterRecordFrames));
            result->setProperty("masterRecordSeconds",masterRecordCaptureRate>0
                ?static_cast<double>(masterRecordFrames)/masterRecordCaptureRate
                :(latest.sampleRate>0?static_cast<double>(masterRecordFrames)/latest.sampleRate:0.0));
            const bool active=masterRecordState==MasterRecordState::recording||masterRecordState==MasterRecordState::stopping;
            result->setProperty("masterRecordActive",active);
            result->setProperty("masterRecordBusy",active||masterRecordState==MasterRecordState::choosing
                ||masterRecordState==MasterRecordState::starting||masterRecordSaving);
            result->setProperty("masterRecordUnmastered",true);
            result->setProperty("masterRecordLocal",masterRecordLocalTake);
            result->setProperty("masterRecordLocalDirectory",masterRecordLocalDirectory.getFullPathName());
            result->setProperty("masterRecordLocalFinalized",masterRecordLocalFinalized);
            result->setProperty("masterRecordSaving",masterRecordSaving);
            result->setProperty("masterRecordSaveBusy",masterRecordSaving);
            result->setProperty("masterRecordSaveId",static_cast<juce::int64>(masterRecordSaveId));
            result->setProperty("masterRecordSaveOutcome",masterRecordSaveOutcome);
            result->setProperty("masterRecordExportPath",masterRecordExportPath);
            result->setProperty("masterRecordExportStems",juce::var(masterRecordExportStems));
        }
        publishProjectStatus(*result);
        result->setProperty("loadBusy",loadBusy);result->setProperty("loadStatus",loadStatus);
        result->setProperty("loadRequest",static_cast<juce::int64>(loadRequest));
        result->setProperty("loadTrack",static_cast<int>(loadTrack));
        result->setProperty("loadWaveformId",static_cast<juce::int64>(loadWaveformId));
        result->setProperty("loadLength",static_cast<int>(loadLength));
        result->setProperty("loadSourceChannels",static_cast<int>(loadSourceChannels));
        result->setProperty("nextUndo",latest.nextUndo);result->setProperty("nextRedo",latest.nextRedo);
        const char* names[] = {"empty", "recording", "playing", "stopped", "overdubbing", "substituting", "finalizing", "multiplying", "armed", "queued", "stopping"};
        const auto& timing=latest.sync;
        result->setProperty("syncMode",static_cast<int>(timing.settings.mode));result->setProperty("syncBpm",timing.settings.bpm);
        {std::lock_guard guard(midiSettingsMutex);result->setProperty("arpTempoSeen",juce::String(arpTempoSeen));}
        result->setProperty("syncBars",static_cast<int>(timing.settings.bars));result->setProperty("syncNum",static_cast<int>(timing.settings.numerator));
        result->setProperty("syncDen",static_cast<int>(timing.settings.denominator));result->setProperty("countInVisual",timing.settings.countIn);
        result->setProperty("countInAudio",timing.settings.countInAudio);result->setProperty("countInFlash",static_cast<int>(latest.countInFlash));
        result->setProperty("gridLength",timing.loopSeconds);result->setProperty("barLength",timing.barSeconds);
        result->setProperty("gridPosition",timing.position);result->setProperty("syncFrame",static_cast<juce::int64>(timing.frame));
        const auto& live=latestLiveInput;
        if(live.generation==latest.generation&&live.track<aion::LoopBank::trackCount){
            const auto& track=latest.tracks[live.track];
            if(track.state==aion::LoopState::recording&&track.dynamicRecorded&&track.captureStartFrame==live.startFrame){
                auto* input=new juce::DynamicObject();input->setProperty("track",static_cast<int>(live.track));input->setProperty("startFrame",static_cast<juce::int64>(live.startFrame));input->setProperty("frame",static_cast<juce::int64>(live.frame));
                juce::Array<juce::var> samples;samples.ensureStorageAllocated(512);for(const auto sample:live.samples)samples.add(sample);input->setProperty("samples",samples);result->setProperty("liveInput",juce::var(input));
            }
        }
        const auto known=request.getProperty("knownWaveforms",{});
        const bool sameGeneration=static_cast<int>(request.getProperty("knownGeneration",0))==static_cast<int>(latest.generation);
        juce::Array<juce::var> tracks;
        for (const auto& t : latest.tracks) {
            auto* object = new juce::DynamicObject();
            object->setProperty("state", names[static_cast<unsigned>(t.state)]);
            object->setProperty("name", trackNames[static_cast<std::size_t>(&t-latest.tracks.data())]);
            object->setProperty("length", static_cast<int>(t.length)); object->setProperty("position", static_cast<int>(t.position));
            object->setProperty("sourceChannels", static_cast<int>(t.sourceChannels));
            object->setProperty("undoCount",static_cast<int>(t.undoCount));object->setProperty("redoCount",static_cast<int>(t.redoCount));
            object->setProperty("reverse", t.reverse);
            object->setProperty("captureStartFrame",static_cast<juce::int64>(t.captureStartFrame));
            object->setProperty("waveformId",static_cast<juce::int64>(t.waveformId));
            object->setProperty("mergeSerial",static_cast<juce::int64>(t.mergeSerial));
            object->setProperty("mergeSource",static_cast<int>(t.mergeSource));
            object->setProperty("mergeSourceWaveform",static_cast<juce::int64>(t.mergeSourceWaveform));
            object->setProperty("mergeSourceClearEpoch",static_cast<juce::int64>(t.mergeSourceClearEpoch));
            const auto trackIndex=static_cast<int>(&t-latest.tracks.data());
            const bool alreadyKnown=sameGeneration&&known.isArray()&&known.size()==static_cast<int>(aion::LoopBank::trackCount)&&static_cast<juce::int64>(known[trackIndex])==static_cast<juce::int64>(t.waveformId);
            const auto& cached=waveformCache[static_cast<unsigned>(trackIndex)];
            if(!alreadyKnown){
                if(!t.waveformId)object->setProperty("wavePeaks",juce::var());
                else if(cached.generation==latest.generation&&cached.id==t.waveformId){
                    juce::Array<juce::var> peaks;peaks.ensureStorageAllocated(aion::LoopBank::waveformWidth);
                    for(const auto peak:cached.peaks)peaks.add(peak);
                    object->setProperty("wavePeaks",peaks);
                }
            }
            object->setProperty("clearEpoch",static_cast<juce::int64>(t.clearEpoch));object->setProperty("afxEpoch",static_cast<juce::int64>(t.afxEpoch));object->setProperty("stuttering",t.stuttering);object->setProperty("stutterClock",t.stutterClock);object->setProperty("clockProgress",t.clockProgress);object->setProperty("stutterStart",t.stutterStart);object->setProperty("stutterEnd",t.stutterEnd);
            object->setProperty("startDelay",t.startDelay);object->setProperty("phaseApplyFrame",static_cast<juce::int64>(t.phaseApplyFrame));
            object->setProperty("scheduledFrame",static_cast<juce::int64>(t.scheduledFrame));object->setProperty("stopPending",t.stopPending);object->setProperty("queuedSourceReady",t.queuedSourceReady);
            object->setProperty("effectiveRate",t.effectiveRate);object->setProperty("dynamicRecorded",t.dynamicRecorded);
            object->setProperty("stopTailLeft",t.stopTailLeft);object->setProperty("stopTailRight",t.stopTailRight);
            object->setProperty("stopTailRemaining",static_cast<int>(t.stopTailRemaining));
            // Audio-owned member request identities. A full-preset transaction
            // commits its EQ/compressor/drive/chain members together; publishing
            // these transient requests lets acceptance correlate each member edit
            // with the exact admitted full-preset request and receipt frame.
            object->setProperty("eqRequest",static_cast<juce::int64>(t.eqRequest));
            object->setProperty("compressorRequest",static_cast<juce::int64>(t.compressorRequest));
            object->setProperty("driveRequest",static_cast<juce::int64>(t.driveRequest));
            object->setProperty("chainRequest",static_cast<juce::int64>(t.chainRequest));
            // Audio-owned live C insertion/removal receipts for exact GUI/CLI
            // transition capture correlation. [0] is current/last, [1] the one it
            // interrupted/replaced; transient evidence, never session state.
            {
                juce::Array<juce::var> compressorTransitions;
                for (const auto& transition : t.compressorTransitions) {
                    auto* receipt = new juce::DynamicObject();
                    receipt->setProperty("request", static_cast<juce::int64>(transition.request));
                    receipt->setProperty("startFrame", static_cast<juce::int64>(transition.startFrame));
                    receipt->setProperty("endFrame", static_cast<juce::int64>(transition.endFrame));
                    receipt->setProperty("nominalTotal", static_cast<int>(transition.nominalTotal));
                    receipt->setProperty("total", static_cast<int>(transition.total));
                    receipt->setProperty("remaining", static_cast<int>(transition.remaining));
                    receipt->setProperty("direction", transition.direction);
                    receipt->setProperty("active", transition.active);
                    receipt->setProperty("removal", transition.removal);
                    receipt->setProperty("cancelled", transition.cancelled);
                    receipt->setProperty("completed", transition.completed);
                    compressorTransitions.add(juce::var(receipt));
                }
                object->setProperty("compressorTransitions", juce::var(compressorTransitions));
            }
            object->setProperty("pan", t.pan); object->setProperty("playbackRate", t.playbackRate);
            object->setProperty("volume", t.volume); object->setProperty("feedback", t.feedback);
            equalizerSnapshot(*object,static_cast<unsigned>(trackIndex));
            compressorSnapshot(*object,static_cast<unsigned>(trackIndex));
            driveSnapshot(*object,static_cast<unsigned>(trackIndex));
            chainSnapshot(*object,static_cast<unsigned>(trackIndex));
            arpSnapshot(*object,static_cast<unsigned>(trackIndex));
            delaySnapshot(*object,static_cast<unsigned>(trackIndex));
            reverbSnapshot(*object,static_cast<unsigned>(trackIndex));
            duskSnapshot(*object,static_cast<unsigned>(trackIndex));
            zigZSnapshot(*object,static_cast<unsigned>(trackIndex));
            grizSnapshot(*object,static_cast<unsigned>(trackIndex));
            object->setProperty("finalizationFailed", t.finalizationFailed); object->setProperty("solo", t.solo); object->setProperty("muted", t.muted); object->setProperty("peak", t.peak);
            // Transient native strip meter, measured on the actual loop output
            // after gain/pan and before MASTER/monitor/click. Stereo values are
            // linear; the GUI maps them to dB/percent and the CLI reads the same
            // snapshot fields. Never part of saved project/parameter state.
            object->setProperty("meterRmsLeft", t.meterRmsLeft);object->setProperty("meterRmsRight", t.meterRmsRight);
            object->setProperty("meterPeakLeft", t.meterPeakLeft);object->setProperty("meterPeakRight", t.meterPeakRight);
            object->setProperty("meterClipped", t.meterClipped);
            tracks.add(juce::var(object));
        }
        result->setProperty("tracks", juce::var(tracks));
        {juce::Array<juce::var> presets;for(const auto& p:aion::factoryChainPresets){auto* o=new juce::DynamicObject;o->setProperty("kind","factory");o->setProperty("name",juce::String::fromUTF8(p.name.data(),static_cast<int>(p.name.size())));o->setProperty("order",juce::String::fromUTF8(p.order.data(),static_cast<int>(p.order.size())));presets.add(juce::var(o));}
         {std::lock_guard guard(midiSettingsMutex);
          for(std::size_t i=0;i<inputFxLibrary.chainPresetCount;++i){const auto& p=inputFxLibrary.chainPresets[i];auto* o=new juce::DynamicObject;o->setProperty("kind","user");o->setProperty("id",static_cast<juce::int64>(p.id));o->setProperty("name",juce::String::fromUTF8(p.name.data(),static_cast<int>(p.name.size())));o->setProperty("order",juce::String::fromUTF8(p.order.data(),static_cast<int>(p.order.size())));presets.add(juce::var(o));}}
         result->setProperty("chainPresets",juce::var(presets));}
        {
            const auto bpm=(std::isfinite(latest.sync.settings.bpm)&&latest.sync.settings.bpm>=30.0
                &&latest.sync.settings.bpm<=300.0)?latest.sync.settings.bpm:120.0;
            if(bpm!=musicalPresetCatalogBpm||musicalPresetCatalogJson.isVoid()){
            musicalPresetCatalogBpm=bpm;
            auto inputFull=juce::Array<juce::var>{};
            auto samplerFull=juce::Array<juce::var>{};
            auto droneFull=juce::Array<juce::var>{};
            for(std::size_t i=0;i<aion::fullPresetCount();++i){
                const auto& record=aion::fullPresetAt(i);
                const auto group=aion::fullPresetGroup(record.name);
                const auto groupText=juce::String::fromUTF8(group.data(),static_cast<int>(group.size()));
                const auto nameText=juce::String::fromUTF8(record.name.data(),static_cast<int>(record.name.size()));
                // Input full preset availability/order.
                {
                    aion::InputFxChain chain{};
                    juce::String reason;
                    const bool available=buildInputFxFromFactoryFullPreset(record.name,bpm,chain,reason);
                    auto* e=new juce::DynamicObject();e->setProperty("name",nameText);e->setProperty("group",groupText);
                    e->setProperty("available",available);e->setProperty("reason",reason);
                    e->setProperty("order",inputFxChainOrderText(chain));
                    inputFull.add(juce::var(e));
                }
                // Sampler full preset availability/order.
                {
                    bool available=false;std::string_view reason{};
                    juce::String order;
                    if(aion::isMusicalPreset(record.name)){
                        aion::SamplerFxSettings adapted{};
                        available=aion::buildMusicalPresetSampler(record.name,adapted);
                        if(available)order=juce::String::fromUTF8(adapted.chain.text().data(),static_cast<int>(adapted.chain.text().size()));
                        reason=available?"curated preset adapted to sampler-supported effects":"preset cannot be represented on samplers";
                    }else{
                        const aion::FullPresetCompileInput input{bpm,1u,aion::ArpVoicing::original};
                        const auto compiled=aion::compileFullPreset(record.name,input);
                        available=compiled.status==aion::FullPresetStatus::ready;reason=compiled.reason;
                        if(available&&compiled.settings.arp.enabled){available=false;reason="Arp Delay is not supported by samplers";}
                        if(available&&compiled.settings.reverb.enabled&&compiled.settings.reverb.engine!=aion::ReverbEngine::convolution){available=false;reason="Machine Reverb is not supported by samplers";}
                        if(available){
                            aion::SignalChain filtered{};filtered.codes={};filtered.size=0;
                            for(const char code:compiled.settings.chain.text())
                                if(aion::samplerEffectSupported(code)&&filtered.size<filtered.codes.size())filtered.codes[filtered.size++]=code;
                            order=juce::String::fromUTF8(filtered.text().data(),static_cast<int>(filtered.text().size()));
                        }
                    }
                    auto* e=new juce::DynamicObject();e->setProperty("name",nameText);e->setProperty("group",groupText);
                    e->setProperty("available",available);
                    e->setProperty("reason",juce::String::fromUTF8(reason.data(),static_cast<int>(reason.size())));
                    e->setProperty("order",order);samplerFull.add(juce::var(e));
                }
                // Drone full preset availability/order.
                {
                    aion::DroneFxSettings adapted{};
                    const bool available=droneFxFromFactoryFullPreset(record.name,adapted);
                    auto* e=new juce::DynamicObject();e->setProperty("name",nameText);e->setProperty("group",groupText);
                    e->setProperty("available",available);
                    e->setProperty("reason",available?"preset adapted to drone-supported effects":"preset needs effects unavailable on drones");
                    e->setProperty("order",available?juce::String::fromUTF8(adapted.chain.text().data(),static_cast<int>(adapted.chain.text().size())):juce::String{});
                    droneFull.add(juce::var(e));
                }
            }
            inputFullPresetCache=inputFull;
            auto* catalog=new juce::DynamicObject();
            auto* chainTargets=new juce::DynamicObject();
            auto* fullTargets=new juce::DynamicObject();
            const auto addChainTarget=[&](const char* targetName,aion::MusicalPresetTarget target){
                juce::Array<juce::var> items;
                const auto* infos=aion::musicalPresets();
                for(std::size_t i=0;i<aion::musicalPresetCount();++i){
                    const auto order=aion::musicalPresetOrder(infos[i].name,target);
                    auto* e=new juce::DynamicObject();
                    e->setProperty("name",juce::String::fromUTF8(infos[i].name.data(),static_cast<int>(infos[i].name.size())));
                    e->setProperty("group",juce::String::fromUTF8(infos[i].group.data(),static_cast<int>(infos[i].group.size())));
                    e->setProperty("order",juce::String::fromUTF8(order.text().data(),static_cast<int>(order.text().size())));
                    items.add(juce::var(e));
                }
                chainTargets->setProperty(targetName,juce::var(items));
            };
            addChainTarget("loop",aion::MusicalPresetTarget::loop);
            addChainTarget("input",aion::MusicalPresetTarget::input);
            addChainTarget("drone",aion::MusicalPresetTarget::drone);
            addChainTarget("sampler",aion::MusicalPresetTarget::sampler);
            fullTargets->setProperty("loop",fullPresetCatalogArray());
            fullTargets->setProperty("input",inputFull);
            fullTargets->setProperty("sampler",samplerFull);
            fullTargets->setProperty("drone",droneFull);
            catalog->setProperty("chain",juce::var(chainTargets));
            catalog->setProperty("full",juce::var(fullTargets));
            musicalPresetCatalogJson=juce::var(catalog);
            }
            result->setProperty("inputFullPresets",inputFullPresetCache);
            result->setProperty("presetCatalog",musicalPresetCatalogJson);
        }
        {result->setProperty("fullPresets",fullPresetCatalogArray());const bool presetActive=fullPreset.active;const auto presetRequest=presetActive?fullPreset.request:fullPresetCompletion.request;const unsigned presetTarget=presetActive?fullPreset.track:fullPresetCompletion.track;const auto presetGeneration=presetActive?fullPreset.generation:fullPresetCompletion.generation;const bool presetAccepted=presetActive?false:fullPresetCompletion.accepted;const bool presetAudioReady=presetActive?false:fullPresetCompletion.audioReady;const auto presetCallback=presetActive?std::uint64_t{}:fullPresetCompletion.callbackSerial;const auto& presetStatus=presetActive?fullPresetStatus:fullPresetCompletion.status;result->setProperty("fullPresetStatus",juce::String::fromUTF8(presetStatus.c_str(),static_cast<int>(presetStatus.size())));result->setProperty("fullPresetRequest",static_cast<juce::int64>(presetRequest));result->setProperty("fullPresetAccepted",presetAccepted);result->setProperty("fullPresetPending",presetActive);result->setProperty("fullPresetTarget",static_cast<int>(presetTarget));result->setProperty("fullPresetGeneration",static_cast<juce::int64>(presetGeneration));result->setProperty("fullPresetAudioReady",presetAudioReady);result->setProperty("fullPresetCallbackSerial",static_cast<juce::int64>(presetCallback));auto* presetTerminal=new juce::DynamicObject;presetTerminal->setProperty("present",fullPresetCompletion.present);presetTerminal->setProperty("request",static_cast<juce::int64>(fullPresetCompletion.request));presetTerminal->setProperty("target",static_cast<int>(fullPresetCompletion.track));presetTerminal->setProperty("generation",static_cast<juce::int64>(fullPresetCompletion.generation));presetTerminal->setProperty("status",juce::String::fromUTF8(fullPresetCompletion.status.c_str(),static_cast<int>(fullPresetCompletion.status.size())));presetTerminal->setProperty("accepted",fullPresetCompletion.accepted);presetTerminal->setProperty("audioReady",fullPresetCompletion.audioReady);presetTerminal->setProperty("callbackSerial",static_cast<juce::int64>(fullPresetCompletion.callbackSerial));const bool presetSettingsMatch=fullPresetCompletion.settingsRemembered&&fullPresetSettingsMatchCurrent();presetTerminal->setProperty("settingsMatch",presetSettingsMatch);if(presetSettingsMatch&&fullPresetCompletion.status=="ready"&&fullPresetCompletion.accepted&&fullPresetCompletion.track<static_cast<unsigned>(tracks.size())){if(auto* adopted=tracks.getReference(static_cast<int>(fullPresetCompletion.track)).getDynamicObject()){auto* settings=new juce::DynamicObject;for(const auto* key:{"signalChain","equalizer","compressor","drives","delay","reverb","dusk","zigZ","griz","arp"})settings->setProperty(key,adopted->getProperty(key));presetTerminal->setProperty("settings",juce::var(settings));}}result->setProperty("fullPresetTerminal",juce::var(presetTerminal));}
    } else if(operation=="fullPreset") {
        const auto trackValue=request.getProperty("track",{});
        const auto name=request.getProperty("name",{});
        const auto action=request.getProperty("action","apply").toString();
        if(action=="list"){result->setProperty("presets",fullPresetCatalogArray());result->setProperty("ok",true);return reply;}
        if(action=="get"){
            // Read-only projection of the target's CURRENT FX state plus the exact
            // retained full-preset evidence. It reuses the same per-track serializers
            // as snapshot(), so GUI/CLI truth for the controls cannot drift. No
            // request is admitted, no serial/request id advances, no bank is prepared
            // and no name/PCM/history/transport is mutated.
            if(!trackValue.isInt()||static_cast<int>(trackValue)<0||static_cast<int>(trackValue)>=static_cast<int>(aion::LoopBank::trackCount))return fail("Invalid full preset track");
            const auto track=static_cast<unsigned>(static_cast<int>(trackValue));
            const auto& target=latest.tracks[track];
            const char* stateNames[]={"empty","recording","playing","stopped","overdubbing","substituting","finalizing","multiplying","armed","queued","stopping"};
            auto* settings=new juce::DynamicObject();juce::var settingsReply(settings);
            settings->setProperty("state",stateNames[static_cast<unsigned>(target.state)]);
            settings->setProperty("name",trackNames[track]);
            settings->setProperty("clearEpoch",static_cast<juce::int64>(target.clearEpoch));
            settings->setProperty("waveformId",static_cast<juce::int64>(target.waveformId));
            equalizerSnapshot(*settings,track);compressorSnapshot(*settings,track);chainSnapshot(*settings,track);
            driveSnapshot(*settings,track);delaySnapshot(*settings,track);reverbSnapshot(*settings,track);
            duskSnapshot(*settings,track);zigZSnapshot(*settings,track);grizSnapshot(*settings,track);arpSnapshot(*settings,track);
            result->setProperty("ok",true);
            result->setProperty("track",static_cast<int>(track));
            result->setProperty("generation",static_cast<int>(latest.generation));
            result->setProperty("clearEpoch",static_cast<juce::int64>(target.clearEpoch));
            result->setProperty("name",trackNames[track]);
            result->setProperty("settings",settingsReply);
            auto* scope=new juce::DynamicObject();juce::var scopeReply(scope);
            scope->setProperty("pending",fullPreset.active);
            scope->setProperty("pendingRequest",static_cast<juce::int64>(fullPreset.active?fullPreset.request:0));
            scope->setProperty("pendingTarget",fullPreset.active?static_cast<int>(fullPreset.track):-1);
            const auto statusText=[](const std::string& value){return juce::String::fromUTF8(value.c_str(),static_cast<int>(value.size()));};
            // "outcome" is scoped to THIS track only. A terminal owned by another
            // target is never presented as this track's result; it is reported
            // separately in latestTerminal with its own explicit target.
            auto* outcome=new juce::DynamicObject();juce::var outcomeReply(outcome);
            bool owned=false;
            if(fullPreset.active&&fullPreset.track==track){
                owned=true;
                outcome->setProperty("present",true);outcome->setProperty("phase","pending");
                outcome->setProperty("request",static_cast<juce::int64>(fullPreset.request));
                outcome->setProperty("target",static_cast<int>(fullPreset.track));
                outcome->setProperty("generation",static_cast<juce::int64>(fullPreset.generation));
                outcome->setProperty("status","queued");outcome->setProperty("accepted",false);
                outcome->setProperty("audioReady",false);outcome->setProperty("callbackSerial",static_cast<juce::int64>(0));
                outcome->setProperty("settingsMatch",false);
                outcome->setProperty("lifecycle",fullPreset.generation==latest.generation?"pending":"reconfigured");
            }else if(fullPresetCompletion.present&&fullPresetCompletion.track==track){
                owned=true;
                const bool settingsMatch=fullPresetCompletion.settingsRemembered&&fullPresetSettingsMatchCurrent();
                const bool currentGeneration=fullPresetCompletion.generation==latest.generation;
                outcome->setProperty("present",true);outcome->setProperty("phase","terminal");
                outcome->setProperty("request",static_cast<juce::int64>(fullPresetCompletion.request));
                outcome->setProperty("target",static_cast<int>(fullPresetCompletion.track));
                outcome->setProperty("generation",static_cast<juce::int64>(fullPresetCompletion.generation));
                outcome->setProperty("status",statusText(fullPresetCompletion.status));
                outcome->setProperty("accepted",fullPresetCompletion.accepted);
                outcome->setProperty("audioReady",fullPresetCompletion.audioReady);
                outcome->setProperty("callbackSerial",static_cast<juce::int64>(fullPresetCompletion.callbackSerial));
                outcome->setProperty("settingsMatch",settingsMatch);
                outcome->setProperty("lifecycle",currentGeneration?(fullPresetCompletion.accepted?(settingsMatch?"current":"modified"):"notAdopted"):"reconfigured");
            }else{
                outcome->setProperty("present",false);outcome->setProperty("phase","none");
                outcome->setProperty("request",static_cast<juce::int64>(0));outcome->setProperty("target",static_cast<int>(track));
                outcome->setProperty("generation",static_cast<juce::int64>(0));outcome->setProperty("status","idle");
                outcome->setProperty("accepted",false);outcome->setProperty("audioReady",false);
                outcome->setProperty("callbackSerial",static_cast<juce::int64>(0));outcome->setProperty("settingsMatch",false);
                outcome->setProperty("lifecycle","none");
            }
            scope->setProperty("owned",owned);scope->setProperty("outcome",outcomeReply);
            auto* latestTerminal=new juce::DynamicObject();juce::var latestReply(latestTerminal);
            latestTerminal->setProperty("present",fullPresetCompletion.present);
            latestTerminal->setProperty("request",static_cast<juce::int64>(fullPresetCompletion.request));
            latestTerminal->setProperty("target",static_cast<int>(fullPresetCompletion.track));
            latestTerminal->setProperty("generation",static_cast<juce::int64>(fullPresetCompletion.generation));
            latestTerminal->setProperty("status",statusText(fullPresetCompletion.status));
            latestTerminal->setProperty("accepted",fullPresetCompletion.accepted);
            latestTerminal->setProperty("audioReady",fullPresetCompletion.audioReady);
            latestTerminal->setProperty("owned",fullPresetCompletion.present&&fullPresetCompletion.track==track);
            scope->setProperty("latestTerminal",latestReply);
            result->setProperty("fullPreset",scopeReply);
            return reply;
        }
        if(action!="apply")return fail("Unknown full preset action");
        if(!trackValue.isInt()||static_cast<int>(trackValue)<0||static_cast<int>(trackValue)>=static_cast<int>(aion::LoopBank::trackCount))return fail("Invalid full preset track");
        if(!name.isString()||name.toString().isEmpty()||name.toString().getNumBytesAsUTF8()>128)return fail("Expected factory full preset name");
        const auto generation=request.getProperty("generation",{});if(!generation.isInt()||static_cast<int>(generation)!=static_cast<int>(engine.generation()))return fail("Audio generation changed");
        if(!applyFullPresetTrack(static_cast<unsigned>(static_cast<int>(trackValue)),name.toString().toStdString()))return fail("Full preset unavailable or busy");
        result->setProperty("queued",true);result->setProperty("requestId",static_cast<juce::int64>(fullPreset.request));result->setProperty("name",name);result->setProperty("status","queued");result->setProperty("ok",true);
    } else if(operation=="delay") {
        result->setProperty("ok",delayRequest(request,*result));
    } else if(operation=="dusk") {
        result->setProperty("ok",duskRequest(request,*result));
    } else if(operation=="zigZ") {
        result->setProperty("ok",zigZRequest(request,*result));
    } else if(operation=="griz") {
        result->setProperty("ok",grizRequest(request,*result));
    } else if(operation=="reverb") {
        result->setProperty("ok",reverbRequest(request,*result));
    } else if(operation=="arp") {
        result->setProperty("ok",arpRequest(request,*result));
    } else if(operation=="signalChain") {
        result->setProperty("ok",chainRequest(request,*result));
    } else if(operation=="afx") {
        result->setProperty("ok",afxRequest(request,*result));
    } else if(operation=="equalizer") {
        const auto inputId=request.getProperty("inputId",{});
        if(inputId.isVoid()){
            result->setProperty("ok",equalizerRequest(request,*result));
        }else{
            const auto action=request.getProperty("action","get").toString();
            const auto slotValue=request.getProperty("slot",{});
            if(!inputId.isInt()||static_cast<int>(inputId)!=0||!slotValue.isInt()
                ||static_cast<int>(slotValue)<0||static_cast<int>(slotValue)>=static_cast<int>(aion::inputFxCapacity))
                return fail("Unsupported input FX equalizer slot");
            if(action!="curve")return fail("Unsupported input FX equalizer action");
            std::lock_guard guard(midiSettingsMutex);
            const auto& effect=mixerSettings.input.fx[static_cast<std::size_t>(static_cast<int>(slotValue))];
            if(effect.backend!=aion::InputFxBackend::equalizer)return fail("Input FX slot is not native:eq");
            aion::Equalizer curve;
            if(!curve.prepare(latest.sampleRate,effect.parameters))return fail("EQ curve unavailable");
            constexpr unsigned count=256;
            const double maximum=std::min(22000.0,latest.sampleRate*.5*(1-1e-6));
            juce::Array<juce::var> points,ranges;
            points.ensureStorageAllocated(count);
            for(unsigned n=0;n<count;++n){
                const double frequency=10*std::pow(maximum/10,static_cast<double>(n)/(count-1));
                double magnitude=0;
                if(!curve.magnitude(frequency,magnitude))return fail("EQ curve unavailable");
                points.add(20*std::log10(std::max(magnitude,1e-12)));
            }
            for(unsigned p=0;p<6;++p){
                double low=0,high=0;
                (void)aion::eqPeakRange(effect.parameters[3+p*3],effect.parameters[5+p*3],latest.sampleRate,low,high);
                juce::Array<juce::var> range;range.add(low);range.add(high);ranges.add(range);
            }
            result->setProperty("points",points);result->setProperty("ranges",ranges);
            result->setProperty("maximum",maximum);result->setProperty("sampleRate",latest.sampleRate);
            auto* settings=new juce::DynamicObject;
            settings->setProperty("enabled",effect.enabled);settings->setProperty("preset",inputFxPresetName(effect.backend,effect.equalizerPreset));
            auto* values=new juce::DynamicObject;
            for(unsigned p=0;p<24;++p)values->setProperty(juce::String(aion::eqParameters[p].name.data(),static_cast<int>(aion::eqParameters[p].name.size())),effect.parameters[p]);
            settings->setProperty("values",juce::var(values));
            result->setProperty("equalizer",juce::var(settings));
            result->setProperty("ok",true);
        }
    } else if(operation=="compressor") {
        const auto inputId=request.getProperty("inputId",{});
        if(inputId.isVoid()){
            result->setProperty("ok",compressorRequest(request,*result));
        }else{
            const auto action=request.getProperty("action","get").toString();
            const auto slotValue=request.getProperty("slot",{});
            if(!inputId.isInt()||static_cast<int>(inputId)!=0||!slotValue.isInt()
                ||static_cast<int>(slotValue)<0||static_cast<int>(slotValue)>=static_cast<int>(aion::inputFxCapacity))
                return fail("Unsupported input FX Compressor slot");
            if(action!="curve")return fail("Unsupported input FX Compressor action");
            std::lock_guard guard(midiSettingsMutex);
            const auto& effect=mixerSettings.input.fx[static_cast<std::size_t>(static_cast<int>(slotValue))];
            if(effect.backend!=aion::InputFxBackend::compressor)return fail("Input FX slot is not native:compressor");
            juce::Array<juce::var> points;
            points.ensureStorageAllocated(321);
            for(unsigned x=0;x<=320;++x)
                points.add(aion::compressorDisplayCurveDb(-60+(x/320.0)*60,effect.compressor));
            result->setProperty("points",points);
            result->setProperty("ok",true);
        }
    } else if(operation=="drive") {
        result->setProperty("ok",driveRequest(request,*result));
    } else if (operation == "project") {
        result->setProperty("ok",projectRequest(request,*result));
    } else if (operation == "cancelExport") {
        cancelExport();cancelReaperExportChooser();result->setProperty("ok",true);
    } else if (operation == "masterRecord") {
        const auto action=request.getProperty("action",{}).toString();
        const auto generation=request.getProperty("generation",{});
        if(action=="start"){
            if(!generation.isInt()||static_cast<int>(generation)!=static_cast<int>(engine.generation()))
                return fail("RECORD MASTER unavailable: audio configuration changed");
            const auto choose=request.getProperty("choose",{});
            if(!choose.isVoid()&&!choose.isBool())return fail("Expected a boolean RECORD MASTER chooser flag");
            const auto local=request.getProperty("local",{});
            if(!local.isVoid()&&!local.isBool())return fail("Expected a boolean RECORD MASTER local flag");
            if(local.isBool()&&static_cast<bool>(local)){
                if(choose.isBool()&&static_cast<bool>(choose))
                    return fail("A RECORD MASTER local take request cannot open a chooser");
                const auto output=request.getProperty("output",{});
                if(!output.isVoid()&&!output.toString().isEmpty())
                    return fail("A RECORD MASTER local take request does not take an output path");
                juce::String error;
                if(!beginMasterRecordLocal(static_cast<std::uint32_t>(static_cast<int>(generation)),error)){
                    result->setProperty("status",masterRecordStatus);
                    const auto message=error.isNotEmpty()?error
                        :(masterRecordStatus.isNotEmpty()?masterRecordStatus:juce::String("RECORD MASTER unavailable"));
                    return fail(message.toRawUTF8());
                }
                result->setProperty("ok",true);result->setProperty("state","starting");
                result->setProperty("status",masterRecordStatus);
                result->setProperty("path",masterRecordOutputs[masterOutput].path);
                result->setProperty("stems",juce::var(masterRecordStemSnapshot()));
                result->setProperty("local",true);
                return reply;
            }
            if(choose.isBool()&&static_cast<bool>(choose)){
                const auto output=request.getProperty("output",{});
                if(!output.isVoid()&&!output.toString().isEmpty())
                    return fail("A RECORD MASTER chooser request does not take an output path");
                juce::String error;
                if(!beginMasterRecordChooser(static_cast<std::uint32_t>(static_cast<int>(generation)),error))
                    return fail(error.toRawUTF8());
                result->setProperty("ok",true);result->setProperty("state","choosing");
                result->setProperty("status",masterRecordStatus);
                return reply;
            }
            const auto output=request.getProperty("output",{});
            const auto overwrite=request.getProperty("overwrite",{});
            if(!overwrite.isVoid()&&!overwrite.isBool())return fail("Expected a boolean RECORD MASTER overwrite flag");
            if(!output.isString()||output.toString().isEmpty()||output.toString().getNumBytesAsUTF8()>4096)
                return fail("Expected an absolute .wav destination for RECORD MASTER");
            const auto path=output.toString();
            if(!juce::File::isAbsolutePath(path)||!path.endsWithIgnoreCase(".wav"))
                return fail("RECORD MASTER destination must be an absolute .wav path");
            juce::String error;
            const bool overwriteBoth=overwrite.isBool()&&static_cast<bool>(overwrite);
            if(!beginMasterRecord(juce::File(path),overwriteBoth,overwriteBoth,
                    static_cast<std::uint32_t>(static_cast<int>(generation)),error)){
                result->setProperty("status",masterRecordStatus);
                const auto message=error.isNotEmpty()?error
                    :(masterRecordStatus.isNotEmpty()?masterRecordStatus:juce::String("RECORD MASTER unavailable"));
                return fail(message.toRawUTF8());
            }
            result->setProperty("ok",true);result->setProperty("state","starting");
            result->setProperty("status",masterRecordStatus);
            result->setProperty("path",masterRecordOutputs[masterOutput].path);
            result->setProperty("stems",juce::var(masterRecordStemSnapshot()));
            return reply;
        }
        if(action=="save"){
            const auto failSave=[&](const juce::String& why){
                failMasterRecordSaveAdmission(why);
                result->setProperty("status",masterRecordStatus);
                return fail(why.toRawUTF8());
            };
            const auto choose=request.getProperty("choose",{});
            if(!choose.isVoid()&&!choose.isBool())return failSave("Expected a boolean RECORD MASTER save chooser flag");
            const auto output=request.getProperty("output",{});
            if(choose.isBool()&&static_cast<bool>(choose)){
                if(!output.isVoid()&&!output.toString().isEmpty())
                    return fail("A RECORD MASTER save chooser request does not take an output path");
                juce::String error;
                if(!beginMasterRecordSaveChooser(error)){
                    result->setProperty("status",masterRecordStatus);
                    return fail(error.toRawUTF8());
                }
                result->setProperty("ok",true);result->setProperty("state","choosing");
                result->setProperty("status",masterRecordStatus);
                return reply;
            }
            const auto overwrite=request.getProperty("overwrite",{});
            if(!overwrite.isVoid()&&!overwrite.isBool())return failSave("Expected a boolean RECORD MASTER overwrite flag");
            if(!output.isString()||output.toString().isEmpty()||output.toString().getNumBytesAsUTF8()>4096)
                return failSave("Expected an absolute .wav destination for RECORD MASTER save");
            const auto path=output.toString();
            if(!juce::File::isAbsolutePath(path)||!path.endsWithIgnoreCase(".wav"))
                return failSave("RECORD MASTER save destination must be an absolute .wav path");
            juce::String error;
            const bool overwriteBoth=overwrite.isBool()&&static_cast<bool>(overwrite);
            if(!beginMasterRecordSave(juce::File(path),overwriteBoth,overwriteBoth,error)){
                result->setProperty("status",masterRecordStatus);
                const auto message=error.isNotEmpty()?error
                    :(masterRecordStatus.isNotEmpty()?masterRecordStatus:juce::String("RECORD MASTER save failed"));
                return fail(message.toRawUTF8());
            }
            result->setProperty("ok",true);result->setProperty("state","saved");
            result->setProperty("saveBusy",true);
            result->setProperty("saveId",static_cast<juce::int64>(masterRecordSaveId));
            result->setProperty("saveOutcome",masterRecordSaveOutcome);
            result->setProperty("status",masterRecordStatus);
            result->setProperty("localPath",masterRecordOutputs[masterOutput].path);
            result->setProperty("localStems",juce::var(masterRecordStemSnapshot()));
            return reply;
        }
        if(action=="stop"){
            juce::String error;
            if(!stopMasterRecord(error))return fail(error.toRawUTF8());
            result->setProperty("ok",true);result->setProperty("state","stopping");
            result->setProperty("status",masterRecordStatus);
            return reply;
        }
        if(action=="cancel"){
            cancelMasterRecord(true);
            result->setProperty("ok",true);
            result->setProperty("state",masterRecordState==MasterRecordState::saved?"saved":"cancelled");
            result->setProperty("status",masterRecordStatus);
            return reply;
        }
        if(action=="status"){
            const char* names[]={"idle","choosing","starting","recording","stopping","saved","failed","cancelled"};
            const auto index=static_cast<unsigned>(masterRecordState);
            result->setProperty("ok",true);
            result->setProperty("state",names[index<8?index:0]);
            result->setProperty("status",masterRecordStatus);
            result->setProperty("path",masterRecordOutputs[masterOutput].path);
            result->setProperty("stems",juce::var(masterRecordStemSnapshot()));
            result->setProperty("frames",static_cast<juce::int64>(masterRecordFrames));
            result->setProperty("seconds",masterRecordCaptureRate>0
                ?static_cast<double>(masterRecordFrames)/masterRecordCaptureRate:0.0);
            result->setProperty("local",masterRecordLocalTake);
            result->setProperty("localDirectory",masterRecordLocalDirectory.getFullPathName());
            result->setProperty("saveBusy",masterRecordSaving);
            result->setProperty("saveId",static_cast<juce::int64>(masterRecordSaveId));
            result->setProperty("saveOutcome",masterRecordSaveOutcome);
            result->setProperty("exportPath",masterRecordExportPath);
            result->setProperty("exportStems",juce::var(masterRecordExportStems));
            return reply;
        }
        return fail("Unknown RECORD MASTER action");
    } else if (operation == "exportLoop") {
        const auto id=request.getProperty("track",{}),generation=request.getProperty("generation",{}),waveform=request.getProperty("waveformId",{});
        const auto filename=request.getProperty("filename",{}),format=request.getProperty("format",{});
        if(!id.isInt()||static_cast<int>(id)<0||static_cast<int>(id)>=static_cast<int>(aion::LoopBank::trackCount))return fail("Invalid export track");
        if(!generation.isInt()||static_cast<int>(generation)!=static_cast<int>(engine.generation()))return fail("Audio generation changed");
        if(!(waveform.isInt()||waveform.isInt64()||waveform.isDouble())||!std::isfinite(static_cast<double>(waveform))||static_cast<double>(waveform)<1||static_cast<double>(waveform)>9007199254740991.0||std::floor(static_cast<double>(waveform))!=static_cast<double>(waveform))return fail("Invalid clip identity");
        aion::WavEncoding encoding=aion::WavEncoding::pcm16;
        if(!format.isVoid()){
            if(!format.isString())return fail("Invalid WAV format");
            const auto value=format.toString();
            if(value=="float32")encoding=aion::WavEncoding::float32;
            else if(value!="pcm16")return fail("Invalid WAV format");
        }
        const auto name=filename.toString();
        if(!filename.isString()||name.length()>4096||!name.endsWith(".wav")||!name.dropLastCharacters(4).containsOnly("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")||name.length()<=4)return fail("Invalid WAV filename");
        if(exportBusy){result->setProperty("exportBusy",true);return fail("A WAV export is already in progress");}
        if(reaperExportBusy)return fail("A REAPER export is already in progress");
        if(!engine.enqueueExport({static_cast<unsigned>(static_cast<int>(id)),static_cast<unsigned>(static_cast<int>(generation)),static_cast<std::uint64_t>(static_cast<double>(waveform)),false,encoding}))return fail("WAV export unavailable");
        ++exportSequence;exportFilename=name;exportGeneration=engine.generation();exportAbandoned=false;
        exportOwner=WavExportOwner::loopClip;exportDryPath.clear();exportWetPath.clear();
        exportBusy=exportEncoding=true;exportStatus="Preparing WAV";startTimer(25);
        result->setProperty("ok",true);
    } else if (operation == "reaperExport") {
        const auto id=request.getProperty("track",{}),output=request.getProperty("output",{});
        const auto generation=request.getProperty("generation",{});
        if(!id.isInt()||static_cast<int>(id)<0||static_cast<int>(id)>=static_cast<int>(aion::LoopBank::trackCount))
            return fail("Invalid REAPER export track");
        if(!generation.isInt()||static_cast<int>(generation)!=static_cast<int>(engine.generation()))
            return fail("Audio generation changed");
        if(!output.isString()||output.toString().isEmpty()||output.toString().getNumBytesAsUTF8()>4096)
            return fail("Expected an absolute output directory or .rpp path");
        if(reaperExportBusy)return fail("A REAPER export is already in progress");
        if(exportBusy)return fail("A WAV export is already in progress");
        if(projectSaveAvailable(projectSaveState)||projectInspectAvailable(projectInspectState)
            ||projectOpenAvailable(projectOpenState)||projectOpenState==ProjectOpenState::choosing)
            return fail("A project transaction is in progress; wait and retry");
        if(loadBusy||loadWorkerState.load(std::memory_order_acquire)!=0)
            return fail("A WAV load is in progress; wait and retry");
        const auto trackIndex=static_cast<unsigned>(static_cast<int>(id));
        aion::EngineView view{};
        juce::String name;
        aion::LoopView loop{};
        double bpm=0,rate=0;
        {
            std::lock_guard guard(midiSettingsMutex);
            for(unsigned n=0;n<8&&engine.popView(view);++n)latest=view;
            if(latest.generation!=engine.generation())
                return fail("REAPER export unavailable: audio snapshot is not ready");
            loop=latest.tracks[trackIndex];
            name=trackNames[trackIndex];
            bpm=latest.sync.settings.bpm;rate=latest.sampleRate;
        }
        std::string refusal;
        if(!aion::reaper::loopExportable(static_cast<int>(loop.state),loop.length,loop.waveformId,
            loop.stopPending,loop.stuttering,loop.finalizationFailed,loop.startDelay,refusal)){
            const auto message=juce::String("REAPER export refused: ")+juce::String(refusal);
            return fail(message.toRawUTF8());
        }
        if(!std::isfinite(rate)||rate<=0)
            return fail("REAPER export unavailable: session sample rate is invalid");
        if(!std::isfinite(bpm)||bpm<=0)
            return fail("REAPER export unavailable: session tempo is invalid");
        const auto requestedPath=output.toString();
        if(!juce::File::isAbsolutePath(requestedPath))
            return fail("REAPER output must be an absolute directory or .rpp path");
        const juce::File requested(requestedPath);
        juce::File projectFile,mediaFile;
        if(requested.isDirectory()){
            const auto stem=juce::String(aion::reaper::mediaStem(trackIndex,name.toStdString()));
            projectFile=requested.getChildFile(stem+".rpp");
            mediaFile=requested.getChildFile(stem+".wav");
        }else if(requested.getFileExtension().equalsIgnoreCase(".rpp")
            &&requested.getParentDirectory().isDirectory()){
            const auto stem=requested.getFileNameWithoutExtension();
            if(stem.isEmpty())return fail("REAPER output .rpp path has no file name");
            projectFile=requested;
            mediaFile=requested.getParentDirectory().getChildFile(stem+".wav");
        }else{
            return fail("REAPER output must be an existing directory or a .rpp path in an existing directory");
        }
        if(projectFile==mediaFile||projectFile.getFileName().isEmpty()||mediaFile.getFileName().isEmpty())
            return fail("REAPER export could not derive distinct project and media paths");
        if(!aion::reaper::safeMediaFilename(mediaFile.getFileName().toStdString()))
            return fail("REAPER export could not derive a safe media filename");
        if(!projectFile.getParentDirectory().isDirectory())
            return fail("REAPER output directory does not exist");
        if(projectFile.exists()||mediaFile.exists()||projectFile.isDirectory()||mediaFile.isDirectory())
            return fail("REAPER export refused: destination already exists");
        // Preserve the committed Start phase as the take source offset. Frame
        // rounding is deterministic and the full committed length stays intact.
        const auto offsetFrames=static_cast<std::uint64_t>(std::llround(
            std::clamp(loop.startDelay,0.0,1.0)*static_cast<double>(loop.length)));
        reaperExportMode=ReaperExportMode::singleLoop;
        clearReaperPerformanceState();
        clearReaperMasterState();
        reaperExportMediaPaths.clear();
        reaperExportMediaPaths.add(mediaFile.getFullPathName());
        reaperExportBpm=bpm;reaperExportRate=rate;
        reaperExportLengthFrames=loop.length;
        reaperExportOffsetFrames=std::min<std::uint64_t>(offsetFrames,loop.length);
        reaperExportTrack=trackIndex;
        reaperExportGeneration=static_cast<std::uint32_t>(static_cast<int>(generation));
        reaperExportWaveform=loop.waveformId;
        reaperExportName=name;
        reaperExportProject=projectFile;reaperExportMedia=mediaFile;
        reaperExportProjectPath=projectFile.getFullPathName();
        reaperExportMediaPath=mediaFile.getFullPathName();
        if(!engine.enqueueExport({trackIndex,reaperExportGeneration,loop.waveformId,false,aion::WavEncoding::pcm16}))
            return fail("REAPER export unavailable: audio is not ready");
        ++reaperExportRequest;
        reaperExportState="preparing";reaperExportStatus="Preparing REAPER project";
        reaperExportBusy=true;startTimer(25);
        result->setProperty("ok",true);result->setProperty("queued",true);
        result->setProperty("requestId",static_cast<juce::int64>(reaperExportRequest));
        result->setProperty("state","preparing");result->setProperty("status",reaperExportStatus);
        result->setProperty("track",static_cast<int>(trackIndex));
        result->setProperty("projectPath",reaperExportProjectPath);
        result->setProperty("mediaPath",reaperExportMediaPath);
    } else if (operation == "reaperExportPerformance") {
        const auto output=request.getProperty("output",{});
        const auto generation=request.getProperty("generation",{});
        const auto choose=request.getProperty("choose",{});
        if(!generation.isInt()||static_cast<int>(generation)!=static_cast<int>(engine.generation()))
            return fail("Audio generation changed");
        if(!choose.isVoid()&&!choose.isBool())
            return fail("Expected a boolean REAPER chooser flag");
        if(choose.isBool()&&static_cast<bool>(choose)){
            if(!output.isVoid()&&!output.toString().isEmpty())
                return fail("A REAPER chooser request does not take an output path");
            juce::String error;
            if(!beginReaperPerformanceChooser(generation,error,*result))
                return fail(error.toRawUTF8());
            result->setProperty("ok",true);
            return reply;
        }
        if(!output.isString()||output.toString().isEmpty()||output.toString().getNumBytesAsUTF8()>4096)
            return fail("Expected an absolute output directory or .rpp path");
        const auto requestedPath=output.toString();
        if(!juce::File::isAbsolutePath(requestedPath))
            return fail("REAPER output must be an absolute directory or .rpp path");
        juce::String error;
        if(!admitReaperPerformanceExport(juce::File(requestedPath),
                static_cast<std::uint32_t>(static_cast<int>(generation)),error,*result))
            return fail(error.toRawUTF8());
        result->setProperty("ok",true);
        return reply;
    } else if (operation == "reaperExportMaster") {
        const auto output=request.getProperty("output",{});
        const auto generation=request.getProperty("generation",{});
        const auto choose=request.getProperty("choose",{});
        const auto overwrite=request.getProperty("overwrite",{});
        if(!generation.isInt()||static_cast<int>(generation)!=static_cast<int>(engine.generation()))
            return fail("Audio generation changed");
        if(!choose.isVoid()&&!choose.isBool())
            return fail("Expected a boolean REAPER chooser flag");
        if(!overwrite.isVoid()&&!overwrite.isBool())
            return fail("Expected a boolean REAPER overwrite flag");
        const bool overwriteAuthorized=overwrite.isBool()&&static_cast<bool>(overwrite);
        if(choose.isBool()&&static_cast<bool>(choose)){
            if(!output.isVoid()&&!output.toString().isEmpty())
                return fail("A REAPER chooser request does not take an output path");
            juce::String error;
            if(!beginReaperMasterChooser(generation,overwriteAuthorized,error,*result))
                return fail(error.toRawUTF8());
            result->setProperty("ok",true);
            return reply;
        }
        if(!output.isString()||output.toString().isEmpty()
            ||output.toString().getNumBytesAsUTF8()>4096)
            return fail("Expected an absolute output directory or .rpp path");
        const auto requestedPath=output.toString();
        if(!juce::File::isAbsolutePath(requestedPath))
            return fail("REAPER output must be an absolute directory or .rpp path");
        juce::String error;
        if(!admitReaperMasterExport(juce::File(requestedPath),
                static_cast<std::uint32_t>(static_cast<int>(generation)),
                overwriteAuthorized,error,*result))
            return fail(error.toRawUTF8());
        result->setProperty("ok",true);
        return reply;
    } else if (operation == "chooseLoopFile") {
        const auto id=request.getProperty("track",{}),generation=request.getProperty("generation",{}),epoch=request.getProperty("clearEpoch",{});
        if(!id.isInt()||static_cast<int>(id)<0||static_cast<int>(id)>=static_cast<int>(aion::LoopBank::trackCount))return fail("Invalid load track");
        if(!generation.isInt()||static_cast<int>(generation)!=static_cast<int>(engine.generation()))return fail("Audio generation changed");
        if(!(epoch.isInt()||epoch.isInt64()||epoch.isDouble())||!std::isfinite(static_cast<double>(epoch))
            ||static_cast<double>(epoch)<0||static_cast<double>(epoch)>9007199254740991.0
            ||std::floor(static_cast<double>(epoch))!=static_cast<double>(epoch))return fail("Invalid clear epoch");
        const auto token=beginLoadChooserInternal(static_cast<unsigned>(static_cast<int>(id)),
            static_cast<std::uint64_t>(static_cast<double>(epoch)),static_cast<std::uint32_t>(static_cast<int>(generation)),true);
        if(!token)return fail(loadWorkerState.load(std::memory_order_acquire)!=0
            ?"WAV load unavailable: previous preparation is still finishing"
            :"WAV load unavailable: target is not empty, changed, or busy");
        result->setProperty("ok",true);result->setProperty("chooserToken",static_cast<juce::int64>(token));
        result->setProperty("loadBusy",loadBusy);result->setProperty("loadStatus",loadStatus);
    } else if (operation == "loadLoop") {
        const auto id=request.getProperty("track",{}),generation=request.getProperty("generation",{}),epoch=request.getProperty("clearEpoch",{});
        const auto path=request.getProperty("path",{});
        const auto expiration=request.getProperty("expiresAt",{});
        if(!id.isInt()||static_cast<int>(id)<0||static_cast<int>(id)>=static_cast<int>(aion::LoopBank::trackCount))return fail("Invalid load track");
        if(!generation.isInt()||static_cast<int>(generation)!=static_cast<int>(engine.generation()))return fail("Audio generation changed");
        if(!(epoch.isInt()||epoch.isInt64()||epoch.isDouble())||!std::isfinite(static_cast<double>(epoch))
            ||static_cast<double>(epoch)<0||static_cast<double>(epoch)>9007199254740991.0
            ||std::floor(static_cast<double>(epoch))!=static_cast<double>(epoch))return fail("Invalid clear epoch");
        if(!path.isString()||path.toString().isEmpty()||path.toString().getNumBytesAsUTF8()>4096)return fail("Expected a WAV file path");
        const auto now=static_cast<double>(juce::Time::currentTimeMillis());
        if(!(expiration.isInt()||expiration.isInt64()||expiration.isDouble())||!std::isfinite(static_cast<double>(expiration))
            ||static_cast<double>(expiration)<now||static_cast<double>(expiration)>now+5000.0)return fail("Command expired; refresh state before retrying");
        if(loadBusy)return fail("A WAV load is already in progress");
        const auto track=static_cast<unsigned>(static_cast<int>(id));
        const auto clearEpoch=static_cast<std::uint64_t>(static_cast<double>(epoch));
        if(latest.generation!=engine.generation()||latest.tracks[track].clearEpoch!=clearEpoch
            ||latest.tracks[track].state!=aion::LoopState::empty||latest.tracks[track].length)
            return fail("Loop is not empty or changed");
        if(!beginLoadFile(track,clearEpoch,static_cast<std::uint32_t>(static_cast<int>(generation)),path.toString()))
            return fail(loadStatus.toRawUTF8());
        result->setProperty("ok",true);result->setProperty("queued",true);
        result->setProperty("requestId",static_cast<juce::int64>(loadRequest));
        result->setProperty("status","loading");result->setProperty("loadStatus",loadStatus);
    } else if (operation == "cancelLoad") {
        cancelLoadChooser();result->setProperty("ok",true);
        result->setProperty("loadBusy",loadBusy);result->setProperty("loadStatus",loadStatus);
    } else if (operation == "renameLoop") {
        const auto id = request.getProperty("track", {});
        const auto name = request.getProperty("name", {});
        if (!id.isInt() || static_cast<int>(id)<0 || static_cast<int>(id)>=static_cast<int>(trackNames.size())) return fail("Invalid track");
        if (!name.isString() || name.toString().getNumBytesAsUTF8()>4096) return fail("Expected a loop name of at most 4096 UTF-8 bytes");
        const auto nameTrack=static_cast<std::size_t>(static_cast<int>(id));trackNames[nameTrack]=name.toString();++nameSerials[nameTrack];
        result->setProperty("ok", true);
    } else if (operation == "toggleMetronome") {
        // Serialize rapid button/key toggles against the native value, not a stale UI snapshot.
        const bool next=metroEnabled->load()<0.5f;
        auto* parameter=parameters.getParameter("metronomeEnabled");
        parameter->beginChangeGesture();parameter->setValueNotifyingHost(next?1.0f:0.0f);parameter->endChangeGesture();
        result->setProperty("ok",true);result->setProperty("enabled",next);
    } else if (operation == "mixer") {
        const auto action=request.getProperty("action","").toString();
        if(action=="presets"||action=="chainPresets"){
            std::lock_guard guard(midiSettingsMutex);
            juce::Array<juce::var> presets;
            if(action=="presets"){
                for(std::size_t i=0;i<inputFxLibrary.count;++i)
                    presets.add(inputFxPresetValue(inputFxLibrary.presets[i]));
            }else{
                for(std::size_t i=0;i<inputFxLibrary.chainPresetCount;++i)
                    presets.add(userChainPresetValue(inputFxLibrary.chainPresets[i]));
            }
            result->setProperty("ok",true);
            result->setProperty(action=="presets"?"presets":"chainPresets",presets);
            return reply;
        }
        const auto generation=request.getProperty("generation",{});
        if(!generation.isInt()||static_cast<int>(generation)<=0
            ||static_cast<int>(generation)!=static_cast<int>(engine.generation()))
            return fail("Audio generation changed");
        std::lock_guard guard(midiSettingsMutex);
        auto next=mixerSettings;
        if(action=="set"){
            const auto inputId=request.getProperty("inputId",{});
            if(!inputId.isInt()||static_cast<int>(inputId)!=0)return fail("Unsupported input ID");
            const auto* fields=request.getDynamicObject();
            const auto numberField=[&](const char* name,double& out)->bool{
                if(!fields->hasProperty(name))return true;
                const auto value=request.getProperty(name,{});
                if(!(value.isDouble()||value.isInt()||value.isInt64()))return false;
                out=static_cast<double>(value);
                return std::isfinite(out);
            };
            if(fields->hasProperty("sourceMode")){
                const auto value=request.getProperty("sourceMode",{});
                if(!value.isString())return fail("Expected input source mode");
                const auto mode=value.toString();
                if(mode=="stereo")next.input.sourceMode=aion::InputSourceMode::stereo;
                else if(mode=="mono-left")next.input.sourceMode=aion::InputSourceMode::monoLeft;
                else if(mode=="mono-right")next.input.sourceMode=aion::InputSourceMode::monoRight;
                else if(mode=="hosted-instrument")next.input.sourceMode=aion::InputSourceMode::hostedInstrument;
                else return fail("Unsupported input source mode");
            }
            double trim=0;
            if(!numberField("trim",trim))return fail("Invalid input trim");
            if(fields->hasProperty("trim")){
                if(trim<0.0||trim>2.0)return fail("Input trim outside range");
                next.input.trim=static_cast<float>(trim);
            }
            double fader=0;
            if(!numberField("fader",fader))return fail("Invalid input fader");
            if(fields->hasProperty("fader")){
                if(fader<0.0||fader>2.0)return fail("Input fader outside range");
                next.input.fader=static_cast<float>(fader);
            }
            double pan=0;
            if(!numberField("pan",pan))return fail("Invalid input pan");
            if(fields->hasProperty("pan")){
                if(pan<0.0||pan>10.0)return fail("Input pan outside range");
                next.input.pan=static_cast<float>(pan);
            }
            const auto boolField=[&](const char* name,bool& out)->int{
                if(!fields->hasProperty(name))return 0;
                const auto value=request.getProperty(name,{});
                if(!value.isBool())return -1;
                out=static_cast<bool>(value);
                return 1;
            };
            bool mute=false,solo=false;
            const auto muteState=boolField("mute",mute);
            if(muteState<0)return fail("Expected boolean input mute");
            if(muteState>0)next.input.mute=mute;
            const auto soloState=boolField("solo",solo);
            if(soloState<0)return fail("Expected boolean input solo");
            if(soloState>0)next.input.solo=solo;
            if(fields->hasProperty("loopCaptureTap")){
                const auto value=request.getProperty("loopCaptureTap",{});
                if(!value.isString())return fail("Expected loop capture tap");
                const auto tap=value.toString();
                if(tap=="dry")next.input.loopCaptureTap=aion::LoopCaptureTap::dry;
                else if(tap=="wet")next.input.loopCaptureTap=aion::LoopCaptureTap::wet;
                else return fail("Unsupported loop capture tap");
            }
            if(!aion::validMixerSettings(next))return fail("Invalid mixer settings");
            if(next.input.sourceMode==aion::InputSourceMode::hostedInstrument
                &&hostedInstrumentState.plugin.identifier.empty())
                return fail("No hosted instrument loaded");
        }else if(action=="chain"){
            const auto inputId=request.getProperty("inputId",{}),order=request.getProperty("order",{});
            if(!inputId.isInt()||static_cast<int>(inputId)!=0)return fail("Unsupported input ID");
            if(!order.isString())return fail("Expected input FX chain letters");
            const auto text=order.toString();
            const auto utf8=text.toRawUTF8();
            const std::string orderText(utf8,static_cast<std::size_t>(text.getNumBytesAsUTF8()));
            const bool bracketOrder=orderText.find('[')!=std::string::npos||orderText.find(']')!=std::string::npos;
            if(bracketOrder||!hostedPlacements.empty()){
                juce::String envelopeError;
                if(!hostedInstrumentEnvelope(request,envelopeError))return fail(envelopeError);
            }
            HostedChainStage stage;
            juce::String stageError;
            const bool factoryChainPreset=!bracketOrder&&aion::isFactoryInputChainOrder(orderText);
            if(!(factoryChainPreset
                    ?stagePreservingNativeOrderLocked(orderText,next,stage,stageError)
                    :stageInputChainOrderLocked(orderText,nullptr,next,stage,stageError)))
                return fail(stageError.isNotEmpty()?stageError:juce::String("Invalid input FX chain"));
            if(!commitHostedChainStageLocked(stage,next,stageError))
                return fail(stageError.isNotEmpty()?stageError:juce::String("Invalid input FX chain"));
            result->setProperty("ok",true);
            result->setProperty("mixer",mixerSnapshotValueLocked(effectiveInputAvailable()));
            result->setProperty("hostedEffectChain",hostedEffectChainSnapshot(false));
            result->setProperty("hostedEffect",hostedEffectSnapshot(false));
            return reply;
        }else if(action=="fx"){
            const auto inputId=request.getProperty("inputId",{}),slotValue=request.getProperty("slot",{});
            if(!inputId.isInt()||static_cast<int>(inputId)!=0)return fail("Unsupported input ID");
            if(!slotValue.isInt()||static_cast<int>(slotValue)<0
                ||static_cast<int>(slotValue)>=static_cast<int>(aion::inputFxCapacity))return fail("Unsupported input FX slot");
            const auto slotIndex=static_cast<std::size_t>(static_cast<int>(slotValue));
            auto& effect=next.input.fx[slotIndex];
            const auto oldBackend=effect.backend;
            const auto* fields=request.getDynamicObject();
            if(!fields)return fail("Expected input FX object");
            bool changed=false;
            const bool hasReset=fields->hasProperty("reset"),hasWidth=fields->hasProperty("width");
            if(hasReset){
                const auto reset=request.getProperty("reset",{});
                if(!reset.isBool())return fail("Expected boolean input FX reset");
                if(static_cast<bool>(reset)){
                    if(fields->hasProperty("parameters")||fields->hasProperty("preset")||hasWidth)
                        return fail("Input FX reset cannot be combined with preset, parameters or width");
                    if(effect.backend==aion::InputFxBackend::empty)return fail("No input effect to reset");
                    if(effect.backend==aion::InputFxBackend::equalizer){effect.parameters=aion::eqDefaults();effect.equalizerPreset=0;}
                    else if(effect.backend==aion::InputFxBackend::compressor){effect.compressor=aion::compressorDefaults();effect.compressorPreset=0;}
                    else if(effect.backend==aion::InputFxBackend::delay){effect.delay=aion::delayDefaults();effect.delayPreset=0;}
                    else if(effect.backend==aion::InputFxBackend::drive){effect.drive=aion::inputDriveDefaults();effect.drivePreset=0;}
                    else if(effect.backend==aion::InputFxBackend::reverb){effect.reverb=aion::reverbDefaults();effect.reverbPreset=0;}
                    else if(effect.backend==aion::InputFxBackend::dusk){effect.dusk=aion::duskDefaults();effect.duskPreset=0;}
                    else if(effect.backend==aion::InputFxBackend::zigZ){effect.zigZ=aion::zigZDefaults();effect.zigZPreset=0;}
                    else if(effect.backend==aion::InputFxBackend::fuzz){effect.fuzz=aion::inputFuzzDefaults();effect.fuzzPreset=0;}
                    else if(effect.backend==aion::InputFxBackend::griz){effect.griz=aion::grizDefaults();effect.grizPreset=0;}
                    else if(effect.backend==aion::InputFxBackend::arpDelay){effect.arp.values=aion::arpControlDefaults();effect.arp.preset=0;effect.arp.voicing=aion::ArpVoicing::original;}
                    else if(effect.backend==aion::InputFxBackend::overdrive){effect.overdrive=aion::inputOverdriveDefaults();effect.overdrivePreset=0;}
                    changed=true;
                }
            }
            if(hasWidth){
                if(fields->hasProperty("parameters")||fields->hasProperty("preset")||hasReset)
                    return fail("Input EQ bandwidth cannot be combined with reset, preset or parameters");
                if(effect.backend!=aion::InputFxBackend::equalizer)return fail("Input EQ bandwidth requires native:eq");
                const auto width=request.getProperty("width",{});
                const auto* values=width.getDynamicObject();
                if(!values)return fail("Expected input EQ bandwidth object");
                const auto band=width.getProperty("band",{});
                const auto edge=width.getProperty("edge",{});
                if(!band.isInt()||static_cast<int>(band)<1||static_cast<int>(band)>6)
                    return fail("Invalid input EQ bandwidth band");
                if(!(edge.isDouble()||edge.isInt()||edge.isInt64())||!std::isfinite(static_cast<double>(edge)))
                    return fail("Invalid input EQ bandwidth edge");
                const auto p=3+3*static_cast<std::size_t>(static_cast<int>(band)-1);
                float q=0;
                if(!aion::eqPeakQ(effect.parameters[p],static_cast<double>(edge),latest.sampleRate,q))
                    return fail("Invalid input EQ bandwidth edge");
                effect.parameters[p+2]=q;effect.equalizerPreset=0;
                changed=true;
            }
            if(fields->hasProperty("expectedBackend")){
                const auto expected=request.getProperty("expectedBackend",{});
                const auto requested=request.getProperty("backend",{});
                // Rapid enable + parameter gestures may share the same empty
                // snapshot. Once the first creates this backend, later edits
                // can still update it; a different occupant must never be replaced.
                const bool sameNewBackend=expected.isString()&&expected.toString()=="empty"
                    &&requested.isString()&&requested.toString()==inputFxBackendName(effect.backend);
                if(!expected.isString()||(expected.toString()!=inputFxBackendName(effect.backend)&&!sameNewBackend))
                    return fail("Input effect placement changed; retry with current chain");
            }
            if(fields->hasProperty("backend")){
                const auto backend=request.getProperty("backend",{});
                if(!backend.isString())return fail("Expected input FX backend");
                const auto name=backend.toString();
                if(name=="empty")effect={};
                else{
                    aion::InputFxBackend nextBackend;
                    if(name=="native:eq")nextBackend=aion::InputFxBackend::equalizer;
                    else if(name=="native:compressor")nextBackend=aion::InputFxBackend::compressor;
                    else if(name=="native:delay")nextBackend=aion::InputFxBackend::delay;
                    else if(name=="native:drive")nextBackend=aion::InputFxBackend::drive;
                    else if(name=="native:reverb")nextBackend=aion::InputFxBackend::reverb;
                    else if(name=="native:dusk")nextBackend=aion::InputFxBackend::dusk;
                    else if(name=="native:zigZ")nextBackend=aion::InputFxBackend::zigZ;
                    else if(name=="native:fuzz")nextBackend=aion::InputFxBackend::fuzz;
                    else if(name=="native:griz")nextBackend=aion::InputFxBackend::griz;
                    else if(name=="native:arpDelay")nextBackend=aion::InputFxBackend::arpDelay;
                    else if(name=="native:overdrive")nextBackend=aion::InputFxBackend::overdrive;
                    else return fail("Unsupported input FX backend");
                    if(effect.backend!=nextBackend){
                        const bool keepEnabled=effect.enabled;
                        effect={};effect.backend=nextBackend;effect.enabled=keepEnabled;
                        aion::normalizeInputFxEnabled(effect);
                    }
                }
                changed=true;
            }
            if(fields->hasProperty("enabled")){
                const auto enabled=request.getProperty("enabled",{});
                if(!enabled.isBool())return fail("Expected boolean input FX enable");
                effect.enabled=static_cast<bool>(enabled);changed=true;
            }
            const bool hasParameters=fields->hasProperty("parameters");
            const bool hasPreset=fields->hasProperty("preset");
            const bool hasVoicing=fields->hasProperty("voicing");
            if(hasParameters&&hasPreset)return fail("Expected either input effect preset or parameters");
            if(hasVoicing){
                if(effect.backend!=aion::InputFxBackend::arpDelay||hasParameters||hasPreset)
                    return fail("Input Arp Delay voicing cannot be combined with parameters or preset");
                const auto voicing=request.getProperty("voicing",{});
                if(!voicing.isString())return fail("Expected input Arp Delay voicing");
                const auto text=voicing.toString();
                if(text=="loose")effect.arp.voicing=aion::ArpVoicing::loose;
                else if(text=="original")effect.arp.voicing=aion::ArpVoicing::original;
                else return fail("Unknown input Arp Delay voicing");
                changed=true;
            }
            if(hasParameters){
                const auto values=request.getProperty("parameters",{});const auto* params=values.getDynamicObject();
                if(effect.backend==aion::InputFxBackend::equalizer){
                    if(!params)return fail("Expected native EQ parameter object");
                    if(params->getProperties().size()==0)return fail("Expected at least one EQ parameter");
                    for(const auto& item:params->getProperties()){
                        const auto name=item.name.toString();std::size_t n=0;
                        for(;n<aion::eqParameters.size();++n)if(name==aion::eqParameters[n].name.data())break;
                        if(n==aion::eqParameters.size())return fail("Unknown input EQ parameter");
                        const auto value=item.value;
                        if(!(value.isDouble()||value.isInt()||value.isInt64()))return fail("Expected numeric input EQ parameter");
                        const double number=static_cast<double>(value);const auto& spec=aion::eqParameters[n];
                        if(!std::isfinite(number)||number<spec.minimum||number>spec.maximum)return fail("Input EQ parameter outside range");
                        effect.parameters[n]=static_cast<float>(number);
                    }
                    effect.equalizerPreset=0;
                }else if(effect.backend==aion::InputFxBackend::compressor){
                    if(!params)return fail("Expected native Compressor parameter object");
                    const auto count=params->getProperties().size();
                    if(count==0||count>static_cast<int>(aion::compressorParameters.size()))
                        return fail("Expected bounded input Compressor parameters");
                    for(const auto& item:params->getProperties()){
                        const auto name=item.name.toString();std::size_t n=0;
                        for(;n<aion::compressorParameters.size();++n)
                            if(name==juce::String(aion::compressorParameters[n].name.data(),static_cast<int>(aion::compressorParameters[n].name.size())))break;
                        if(n==aion::compressorParameters.size())return fail("Unknown input Compressor parameter");
                        const auto value=item.value;
                        if(!(value.isDouble()||value.isInt()||value.isInt64()))
                            return fail("Expected numeric input Compressor parameter");
                        const double number=static_cast<double>(value);const auto& spec=aion::compressorParameters[n];
                        if(!std::isfinite(number)||number<aion::compressorMidiRanges[n][0]
                            ||number>static_cast<double>(spec.maximum))
                            return fail("Input Compressor parameter outside range");
                        effect.compressor[n]=static_cast<float>(number);
                    }
                    effect.compressorPreset=0;
                }else if(effect.backend==aion::InputFxBackend::delay){
                    if(!params)return fail("Expected native Delay parameter object");
                    const auto count=params->getProperties().size();
                    if(count==0||count>static_cast<int>(aion::delayControls.size()))
                        return fail("Expected bounded input Delay parameters");
                    for(const auto& item:params->getProperties()){
                        const auto name=item.name.toString();std::size_t n=0;
                        for(;n<aion::delayControls.size();++n)
                            if(name==juce::String(aion::delayControls[n].name.data(),static_cast<int>(aion::delayControls[n].name.size())))break;
                        if(n==aion::delayControls.size())return fail("Unknown input Delay parameter");
                        const auto value=item.value;
                        if(!(value.isDouble()||value.isInt()||value.isInt64()))
                            return fail("Expected numeric input Delay parameter");
                        const double number=static_cast<double>(value);const auto& spec=aion::delayControls[n];
                        if(!std::isfinite(number)||number<spec.minimum||number>spec.maximum
                            ||(n==6&&number!=0.0&&number!=1.0))
                            return fail("Input Delay parameter outside range");
                        effect.delay[n]=number;
                    }
                    effect.delayPreset=0;
                }else if(effect.backend==aion::InputFxBackend::drive){
                    if(!params)return fail("Expected native Drive parameter object");
                    const auto controls=aion::driveControls(aion::inputDriveKind);
                    const auto count=params->getProperties().size();
                    if(count==0||count>static_cast<int>(controls.size()))
                        return fail("Expected bounded input Drive parameters");
                    for(const auto& item:params->getProperties()){
                        const auto name=item.name.toString();std::size_t n=0;
                        for(;n<controls.size();++n)
                            if(name==juce::String(controls[n].name.data(),static_cast<int>(controls[n].name.size())))break;
                        if(n==controls.size())return fail("Unknown input Drive parameter");
                        const auto value=item.value;
                        if(!(value.isDouble()||value.isInt()||value.isInt64()))
                            return fail("Expected numeric input Drive parameter");
                        const double number=static_cast<double>(value);const auto& spec=controls[n];
                        if(!std::isfinite(number)||number<spec.minimum||number>spec.maximum)
                            return fail("Input Drive parameter outside range");
                        effect.drive[n]=number;
                    }
                    effect.drivePreset=0;
                }else if(effect.backend==aion::InputFxBackend::reverb){
                    if(!params)return fail("Expected native Reverb parameter object");
                    const auto count=params->getProperties().size();
                    if(count==0||count>static_cast<int>(aion::reverbControls.size()))
                        return fail("Expected bounded input Reverb parameters");
                    for(const auto& item:params->getProperties()){
                        const auto name=item.name.toString();std::size_t n=0;
                        for(;n<aion::reverbControls.size();++n)
                            if(name==juce::String(aion::reverbControls[n].name.data(),static_cast<int>(aion::reverbControls[n].name.size())))break;
                        if(n==aion::reverbControls.size())return fail("Unknown input Reverb parameter");
                        const auto value=item.value;
                        if(!(value.isDouble()||value.isInt()||value.isInt64()))
                            return fail("Expected numeric input Reverb parameter");
                        const double number=static_cast<double>(value);const auto& spec=aion::reverbControls[n];
                        if(!std::isfinite(number)||number<spec.minimum||number>spec.maximum)
                            return fail("Input Reverb parameter outside range");
                        effect.reverb[n]=number;
                    }
                    effect.reverbPreset=0;
                }else if(effect.backend==aion::InputFxBackend::dusk){
                    if(!params)return fail("Expected native Dusk parameter object");
                    const auto count=params->getProperties().size();
                    if(count==0||count>static_cast<int>(aion::duskControls.size()))
                        return fail("Expected bounded input Dusk parameters");
                    for(const auto& item:params->getProperties()){
                        const auto name=item.name.toString();std::size_t n=0;
                        for(;n<aion::duskControls.size();++n)
                            if(name==juce::String(aion::duskControls[n].name.data(),static_cast<int>(aion::duskControls[n].name.size())))break;
                        if(n==aion::duskControls.size())return fail("Unknown input Dusk parameter");
                        const auto value=item.value;
                        if(!(value.isDouble()||value.isInt()||value.isInt64()))
                            return fail("Expected numeric input Dusk parameter");
                        const double number=static_cast<double>(value);const auto& spec=aion::duskControls[n];
                        if(!std::isfinite(number)||number<spec.minimum||number>spec.maximum)
                            return fail("Input Dusk parameter outside range");
                        effect.dusk[n]=number;
                    }
                    effect.duskPreset=0;
                }else if(effect.backend==aion::InputFxBackend::zigZ){
                    if(!params)return fail("Expected native ZigZ parameter object");
                    const auto count=params->getProperties().size();
                    if(count==0||count>static_cast<int>(aion::zigZControls.size()))
                        return fail("Expected bounded input ZigZ parameters");
                    for(const auto& item:params->getProperties()){
                        const auto name=item.name.toString();std::size_t n=0;
                        for(;n<aion::zigZControls.size();++n)
                            if(name==juce::String(aion::zigZControls[n].name.data(),static_cast<int>(aion::zigZControls[n].name.size())))break;
                        if(n==aion::zigZControls.size())return fail("Unknown input ZigZ parameter");
                        const auto value=item.value;
                        if(!(value.isDouble()||value.isInt()||value.isInt64()))
                            return fail("Expected numeric input ZigZ parameter");
                        const double number=static_cast<double>(value);const auto& spec=aion::zigZControls[n];
                        if(!std::isfinite(number)||number<spec.minimum||number>spec.maximum)
                            return fail("Input ZigZ parameter outside range");
                        effect.zigZ[n]=number;
                    }
                    effect.zigZPreset=0;
                }else if(effect.backend==aion::InputFxBackend::fuzz){
                    if(!params)return fail("Expected native Fuzz parameter object");
                    const auto controls=aion::driveControls(aion::inputFuzzKind);
                    const auto count=params->getProperties().size();
                    if(count==0||count>static_cast<int>(controls.size()))
                        return fail("Expected bounded input Fuzz parameters");
                    for(const auto& item:params->getProperties()){
                        const auto name=item.name.toString();std::size_t n=0;
                        for(;n<controls.size();++n)
                            if(name==juce::String(controls[n].name.data(),static_cast<int>(controls[n].name.size())))break;
                        if(n==controls.size())return fail("Unknown input Fuzz parameter");
                        const auto value=item.value;
                        if(!(value.isDouble()||value.isInt()||value.isInt64()))
                            return fail("Expected numeric input Fuzz parameter");
                        const double number=static_cast<double>(value);const auto& spec=controls[n];
                        if(!std::isfinite(number)||number<spec.minimum||number>spec.maximum)
                            return fail("Input Fuzz parameter outside range");
                        effect.fuzz[n]=number;
                    }
                    effect.fuzzPreset=0;
                }else if(effect.backend==aion::InputFxBackend::griz){
                    if(!params)return fail("Expected native Griz parameter object");
                    const auto count=params->getProperties().size();
                    if(count==0||count>static_cast<int>(aion::grizControls.size()))
                        return fail("Expected bounded input Griz parameters");
                    for(const auto& item:params->getProperties()){
                        const auto name=item.name.toString();std::size_t n=0;
                        for(;n<aion::grizControls.size();++n)
                            if(name==juce::String(aion::grizControls[n].name.data(),static_cast<int>(aion::grizControls[n].name.size())))break;
                        if(n==aion::grizControls.size())return fail("Unknown input Griz parameter");
                        const auto value=item.value;
                        if(!(value.isDouble()||value.isInt()||value.isInt64()))
                            return fail("Expected numeric input Griz parameter");
                        const double number=static_cast<double>(value);const auto& spec=aion::grizControls[n];
                        if(!std::isfinite(number)||number<spec.minimum||number>spec.maximum
                            ||((n==1||n==5)&&number!=std::floor(number)))
                            return fail("Input Griz parameter outside range");
                        effect.griz[n]=number;
                    }
                    effect.grizPreset=0;
                }else if(effect.backend==aion::InputFxBackend::overdrive){
                    if(!params)return fail("Expected native Overdrive parameter object");
                    const auto controls=aion::driveControls(aion::inputOverdriveKind);
                    const auto count=params->getProperties().size();
                    if(count==0||count>static_cast<int>(controls.size()))
                        return fail("Expected bounded input Overdrive parameters");
                    for(const auto& item:params->getProperties()){
                        const auto name=item.name.toString();std::size_t n=0;
                        for(;n<controls.size();++n)
                            if(name==juce::String(controls[n].name.data(),static_cast<int>(controls[n].name.size())))break;
                        if(n==controls.size())return fail("Unknown input Overdrive parameter");
                        const auto value=item.value;
                        if(!(value.isDouble()||value.isInt()||value.isInt64()))
                            return fail("Expected numeric input Overdrive parameter");
                        const double number=static_cast<double>(value);const auto& spec=controls[n];
                        if(!std::isfinite(number)||number<spec.minimum||number>spec.maximum)
                            return fail("Input Overdrive parameter outside range");
                        effect.overdrive[n]=number;
                    }
                    effect.overdrivePreset=0;
                }else if(effect.backend==aion::InputFxBackend::arpDelay){
                    if(!params)return fail("Expected native Arp Delay parameter object");
                    const auto count=params->getProperties().size();
                    if(count==0||count>static_cast<int>(aion::arpControls.size()))
                        return fail("Expected bounded input Arp Delay parameters");
                    for(const auto& item:params->getProperties()){
                        const auto name=item.name.toString();std::size_t n=0;
                        for(;n<aion::arpControls.size();++n)
                            if(name==juce::String(aion::arpControls[n].name.data(),static_cast<int>(aion::arpControls[n].name.size())))break;
                        if(n==aion::arpControls.size())return fail("Unknown input Arp Delay parameter");
                        const auto value=item.value;
                        if(!(value.isDouble()||value.isInt()||value.isInt64()))
                            return fail("Expected numeric input Arp Delay parameter");
                        const double number=static_cast<double>(value);const auto& spec=aion::arpControls[n];
                        if(!std::isfinite(number)||number<spec.minimum||number>spec.maximum)
                            return fail("Input Arp Delay parameter outside range");
                        effect.arp.values[n]=number;
                    }
                    effect.arp.preset=0;
                    effect.arp.voicing=aion::ArpVoicing::original;
                }else return fail("Expected native EQ parameter object");
                changed=true;
            }
            if(hasPreset){
                const auto preset=request.getProperty("preset",{});
                if(!preset.isString())return fail("Expected input effect preset name");
                if(effect.backend==aion::InputFxBackend::equalizer){
                    unsigned which=0;
                    for(;which<aion::eqPresetNames.size();++which){
                        const auto& spec=aion::eqPresetNames[which];
                        if(preset.toString()==juce::String::fromUTF8(spec.data(),static_cast<int>(spec.size())))break;
                    }
                    if(which==aion::eqPresetNames.size())return fail("Unknown input EQ preset");
                    effect.equalizerPreset=static_cast<std::uint8_t>(which+1);
                    effect.parameters=aion::eqPresetValues(which+1);
                }else if(effect.backend==aion::InputFxBackend::compressor){
                    unsigned which=0;
                    for(;which<aion::compressorPresetNames.size();++which){
                        const auto& spec=aion::compressorPresetNames[which];
                        if(preset.toString()==juce::String::fromUTF8(spec.data(),static_cast<int>(spec.size())))break;
                    }
                    if(which==aion::compressorPresetNames.size())return fail("Unknown input Compressor preset");
                    effect.compressorPreset=static_cast<std::uint8_t>(which+1);
                    effect.compressor=aion::compressorPresetValues(which+1);
                }else if(effect.backend==aion::InputFxBackend::delay){
                    unsigned which=0;
                    for(;which<aion::delayPresetNames.size();++which){
                        const auto& spec=aion::delayPresetNames[which];
                        if(preset.toString()==juce::String::fromUTF8(spec.data(),static_cast<int>(spec.size())))break;
                    }
                    if(which==aion::delayPresetNames.size())return fail("Unknown input Delay preset");
                    effect.delayPreset=static_cast<std::uint8_t>(which+1);
                    effect.delay=aion::delayPresetValues(which+1);
                }else if(effect.backend==aion::InputFxBackend::drive){
                    const auto presets=aion::drivePresets(aion::inputDriveKind);
                    unsigned which=0;
                    for(;which<presets.size();++which){
                        const auto& spec=presets[which].name;
                        if(preset.toString()==juce::String::fromUTF8(spec.data(),static_cast<int>(spec.size())))break;
                    }
                    if(which==presets.size())return fail("Unknown input Drive preset");
                    effect.drivePreset=static_cast<std::uint8_t>(which+1);
                    effect.drive=presets[which].values;
                }else if(effect.backend==aion::InputFxBackend::reverb){
                    unsigned which=0;
                    for(;which<aion::reverbPresetNames.size();++which){
                        const auto& spec=aion::reverbPresetNames[which];
                        if(preset.toString()==juce::String::fromUTF8(spec.data(),static_cast<int>(spec.size())))break;
                    }
                    if(which==aion::reverbPresetNames.size())return fail("Unknown input Reverb preset");
                    aion::ReverbSettings presetState{};
                    if(!aion::applyReverbPreset(presetState,which+1))
                        return fail("Unknown input Reverb preset");
                    effect.reverbPreset=static_cast<std::uint8_t>(which+1);
                    effect.reverb=presetState.values;
                }else if(effect.backend==aion::InputFxBackend::dusk){
                    unsigned which=0;
                    for(;which<aion::duskPresetNames.size();++which){
                        const auto& spec=aion::duskPresetNames[which];
                        if(preset.toString()==juce::String::fromUTF8(spec.data(),static_cast<int>(spec.size())))break;
                    }
                    if(which==aion::duskPresetNames.size())return fail("Unknown input Dusk preset");
                    aion::DuskSettings presetState{};
                    if(!aion::applyDuskPreset(presetState,which+1))
                        return fail("Unknown input Dusk preset");
                    effect.duskPreset=static_cast<std::uint8_t>(which+1);
                    effect.dusk=presetState.values;
                }else if(effect.backend==aion::InputFxBackend::zigZ){
                    unsigned which=0;
                    for(;which<aion::zigZPresetNames.size();++which){
                        const auto& spec=aion::zigZPresetNames[which];
                        if(preset.toString()==juce::String::fromUTF8(spec.data(),static_cast<int>(spec.size())))break;
                    }
                    if(which==aion::zigZPresetNames.size())return fail("Unknown input ZigZ preset");
                    aion::ZigZSettings presetState{};
                    if(!aion::applyZigZPreset(presetState,which+1))
                        return fail("Unknown input ZigZ preset");
                    effect.zigZPreset=static_cast<std::uint8_t>(which+1);
                    effect.zigZ=presetState.values;
                }else if(effect.backend==aion::InputFxBackend::fuzz){
                    const auto presets=aion::drivePresets(aion::inputFuzzKind);
                    unsigned which=0;
                    for(;which<presets.size();++which){
                        const auto& spec=presets[which].name;
                        if(preset.toString()==juce::String::fromUTF8(spec.data(),static_cast<int>(spec.size())))break;
                    }
                    if(which==presets.size())return fail("Unknown input Fuzz preset");
                    effect.fuzzPreset=static_cast<std::uint8_t>(which+1);
                    effect.fuzz=presets[which].values;
                }else if(effect.backend==aion::InputFxBackend::griz){
                    unsigned which=0;
                    for(;which<aion::grizPresetNames.size();++which){
                        const auto& spec=aion::grizPresetNames[which];
                        if(preset.toString()==juce::String::fromUTF8(spec.data(),static_cast<int>(spec.size())))break;
                    }
                    if(which==aion::grizPresetNames.size())return fail("Unknown input Griz preset");
                    aion::GrizSettings presetState{};
                    if(!aion::applyGrizPreset(presetState,which+1))
                        return fail("Unknown input Griz preset");
                    effect.grizPreset=static_cast<std::uint8_t>(which+1);
                    effect.griz=presetState.values;
                }else if(effect.backend==aion::InputFxBackend::overdrive){
                    const auto presets=aion::drivePresets(aion::inputOverdriveKind);
                    unsigned which=0;
                    for(;which<presets.size();++which){
                        const auto& spec=presets[which].name;
                        if(preset.toString()==juce::String::fromUTF8(spec.data(),static_cast<int>(spec.size())))break;
                    }
                    if(which==presets.size())return fail("Unknown input Overdrive preset");
                    effect.overdrivePreset=static_cast<std::uint8_t>(which+1);
                    effect.overdrive=presets[which].values;
                }else if(effect.backend==aion::InputFxBackend::arpDelay){
                    unsigned which=0;
                    for(;which<aion::arpPresetNames.size();++which){
                        const auto& spec=aion::arpPresetNames[which];
                        if(preset.toString()==juce::String::fromUTF8(spec.data(),static_cast<int>(spec.size())))break;
                    }
                    if(which==aion::arpPresetNames.size())return fail("Unknown input Arp Delay preset");
                    aion::ArpSettings presetState{};
                    presetState.enabled=effect.enabled;
                    if(!aion::applyArpPreset(presetState,which+1))
                        return fail("Unknown input Arp Delay preset");
                    effect.arp=presetState;
                }else return fail("Expected native Compressor, Delay, Drive, Fuzz, Overdrive, Reverb, Dusk, ZigZ, Griz or Arp Delay backend");
                changed=true;
            }
            if(changed&&next.input.order.size>0){
                aion::InputChainOrder rewritten{};
                for(std::size_t i=0;i<next.input.order.size;++i){
                    const auto step=next.input.order.steps[i];
                    if(!step.hosted&&step.nativeSlot==slotIndex&&effect.backend==aion::InputFxBackend::empty)
                        continue;
                    if(rewritten.size>=rewritten.steps.size())return fail("Invalid input FX settings");
                    rewritten.steps[rewritten.size++]=step;
                }
                if(oldBackend==aion::InputFxBackend::empty&&effect.backend!=aion::InputFxBackend::empty){
                    if(rewritten.size>=rewritten.steps.size())return fail("Invalid input FX settings");
                    aion::InputChainStep step;
                    step.hosted=false;step.nativeSlot=static_cast<std::uint8_t>(slotIndex);
                    rewritten.steps[rewritten.size++]=step;
                }
                next.input.order=rewritten;
            }
            aion::normalizeInputFxEnabled(effect);
            if(!changed||!aion::validMixerSettings(next))return fail("Invalid input FX settings");
        }else if(action=="monitor"){
            const auto value=request.getProperty("monitorLevel",{});
            if(!(value.isDouble()||value.isInt()||value.isInt64()))return fail("Expected monitor level");
            const double level=static_cast<double>(value);
            if(!std::isfinite(level)||level<0.0||level>2.0)return fail("Monitor level outside range");
            next.monitorLevel=static_cast<float>(level);
        }else if(action=="saveChainPreset"||action=="renameChainPreset"||action=="duplicateChainPreset"||action=="moveChainPreset"||action=="deleteChainPreset"||action=="applyUserChainPreset"){
            // Shared order-only chain preset library. CRUD is message-only and
            // mutates the staged library only after every field validates; recall
            // stages the target chain and never loads effect settings.
            const auto presetIdValue=request.getProperty("presetId",{});
            std::uint32_t presetId=0;
            if(action!="saveChainPreset"){
                if(!(presetIdValue.isInt()||presetIdValue.isInt64()))return fail("Expected chain preset ID");
                const auto number=static_cast<juce::int64>(presetIdValue);
                if(number<1||number>0xfffffffeLL)return fail("Invalid chain preset ID");
                presetId=static_cast<std::uint32_t>(number);
            }
            if(action=="saveChainPreset"){
                const auto name=request.getProperty("name",{});
                if(!name.isString())return fail("Expected chain preset name");
                const auto utf8=name.toString().toStdString();
                if(!aion::validInputFxPresetName(utf8))return fail("Invalid chain preset name");
                if(inputFxLibrary.chainPresetCount>=aion::userChainPresetCapacity)return fail("Chain preset library is full");
                if(inputFxLibrary.nextChainPresetId>=0xffffffffu)return fail("Chain preset IDs are exhausted");
                for(std::size_t i=0;i<inputFxLibrary.chainPresetCount;++i)
                    if(inputFxLibrary.chainPresets[i].name==utf8)return fail("Chain preset name already exists");
                const auto target=request.getProperty("target","input").toString();
                std::string order;
                std::vector<aion::InputChainBinding> chainBindings;
                if(target=="input"){
                    const auto inputId=request.getProperty("inputId",{});
                    if(!inputId.isInt()||static_cast<int>(inputId)!=0)return fail("Unsupported input ID");
                    if(mixerSettings.input.order.size>0){
                        std::string built;
                        for(std::size_t i=0;i<mixerSettings.input.order.size;++i){
                            const auto& step=mixerSettings.input.order.steps[i];
                            if(step.hosted){
                                const HostedPlacementRecord* record=nullptr;
                                for(const auto& candidate:hostedPlacements)
                                    if(candidate.slot==static_cast<int>(step.hostSlot)){record=&candidate;break;}
                                if(!record)return fail("Input FX chain contains an unrepresentable placement");
                                auto reference=record->state.reference;
                                if(const auto* entry=aion::findPluginLibraryEntry(pluginLibrary,record->state.libraryKey))
                                    if(aion::validPluginLibraryReference(entry->reference))reference=entry->reference;
                                if(!aion::validPluginLibraryReference(reference)||
                                    !aion::validHostedPluginIdentity(record->state.plugin))
                                    return fail("Input FX chain contains an unrepresentable placement");
                                built+='[';built.append(reference.text());built+=']';
                                aion::InputChainBinding binding;
                                binding.libraryKey=record->state.libraryKey;
                                binding.reference=reference;
                                chainBindings.push_back(binding);
                            }else{
                                const char letter=aion::inputFxLetter(mixerSettings.input.fx[step.nativeSlot].backend);
                                if(!letter)return fail("Input FX chain contains an unrepresentable placement");
                                built+=letter;
                            }
                        }
                        order=built;
                    }else{
                        for(const auto& effect:mixerSettings.input.fx){
                            if(effect.backend==aion::InputFxBackend::empty)continue;
                            const char letter=aion::inputFxLetter(effect.backend);
                            if(!letter)return fail("Input FX chain contains an unrepresentable placement");
                            order+=letter;
                        }
                    }
                }else if(target=="loop"){
                    const auto trackValue=request.getProperty("track",{});
                    if(!trackValue.isInt()||static_cast<int>(trackValue)<0
                        ||static_cast<int>(trackValue)>=static_cast<int>(chainSettings.size()))return fail("Invalid chain preset track");
                    order=std::string(chainSettings[static_cast<unsigned>(static_cast<int>(trackValue))].text());
                }else if(target=="sampler"){
                    const auto samplerValue=request.getProperty("samplerId",{});
                    if(!samplerValue.isInt()||static_cast<int>(samplerValue)<0
                        ||static_cast<int>(samplerValue)>=static_cast<int>(aion::samplerCapacity))return fail("Invalid chain preset sampler");
                    order=std::string(samplerSession.samplers[static_cast<unsigned>(static_cast<int>(samplerValue))].fx.chain.text());
                }else return fail("Unsupported chain preset source");
                if(order.empty())return fail("Current chain is empty");
                if(!aion::validUserChainOrder(order))return fail("Current chain is not a bounded unique order");
                auto& preset=inputFxLibrary.chainPresets[inputFxLibrary.chainPresetCount];
                preset.id=inputFxLibrary.nextChainPresetId++;
                preset.name=utf8;
                preset.order=order;
                preset.bindings=std::move(chainBindings);
                ++inputFxLibrary.chainPresetCount;
                result->setProperty("ok",true);
                result->setProperty("chainPreset",userChainPresetValue(preset));
                result->setProperty("mixer",mixerSnapshotValueLocked(effectiveInputAvailable()));
                return reply;
            }
            if(action=="applyUserChainPreset"){
                const auto inputId=request.getProperty("inputId",{});
                if(!inputId.isInt()||static_cast<int>(inputId)!=0)return fail("Unsupported input ID");
                const auto* preset=aion::findUserChainPreset(inputFxLibrary,presetId);
                if(!preset)return fail("Unknown chain preset");
                const bool hostedOrder=!hostedPlacements.empty()||!preset->bindings.empty()
                    ||preset->order.find('[')!=std::string::npos||preset->order.find(']')!=std::string::npos;
                if(hostedOrder){
                    juce::String envelopeError;
                    if(!hostedInstrumentEnvelope(request,envelopeError))return fail(envelopeError);
                }
                HostedChainStage stage;
                juce::String stageError;
                const bool nativeOnlyPreset=preset->bindings.empty()
                    &&preset->order.find('[')==std::string::npos&&preset->order.find(']')==std::string::npos;
                if(!(nativeOnlyPreset
                        ?stagePreservingNativeOrderLocked(preset->order,next,stage,stageError)
                        :stageInputChainOrderLocked(preset->order,
                            preset->bindings.empty()?nullptr:&preset->bindings,next,stage,stageError)))
                    return fail(stageError.isNotEmpty()?stageError:juce::String("Invalid input chain preset"));
                if(!commitHostedChainStageLocked(stage,next,stageError))
                    return fail(stageError.isNotEmpty()?stageError:juce::String("Invalid input chain preset"));
                result->setProperty("ok",true);
                result->setProperty("mixer",mixerSnapshotValueLocked(effectiveInputAvailable()));
                result->setProperty("hostedEffectChain",hostedEffectChainSnapshot(false));
                result->setProperty("hostedEffect",hostedEffectSnapshot(false));
                return reply;
            }
            if(action=="renameChainPreset"){
                if(!aion::findUserChainPreset(inputFxLibrary,presetId))return fail("Unknown chain preset");
                const auto name=request.getProperty("name",{});
                if(!name.isString())return fail("Expected chain preset name");
                const auto utf8=name.toString().toStdString();
                if(!aion::validInputFxPresetName(utf8))return fail("Invalid chain preset name");
                for(std::size_t i=0;i<inputFxLibrary.chainPresetCount;++i)
                    if(inputFxLibrary.chainPresets[i].id!=presetId&&inputFxLibrary.chainPresets[i].name==utf8)
                        return fail("Chain preset name already exists");
                for(std::size_t i=0;i<inputFxLibrary.chainPresetCount;++i){
                    if(inputFxLibrary.chainPresets[i].id!=presetId)continue;
                    inputFxLibrary.chainPresets[i].name=utf8;
                    result->setProperty("ok",true);
                    result->setProperty("chainPreset",userChainPresetValue(inputFxLibrary.chainPresets[i]));
                    result->setProperty("mixer",mixerSnapshotValueLocked(effectiveInputAvailable()));
                    return reply;
                }
                return fail("Unknown chain preset");
            }
            if(action=="duplicateChainPreset"){
                const auto* source=aion::findUserChainPreset(inputFxLibrary,presetId);
                if(!source)return fail("Unknown chain preset");
                const auto name=request.getProperty("name",{});
                if(!name.isString())return fail("Expected chain preset name");
                const auto utf8=name.toString().toStdString();
                if(!aion::validInputFxPresetName(utf8))return fail("Invalid chain preset name");
                if(inputFxLibrary.chainPresetCount>=aion::userChainPresetCapacity)return fail("Chain preset library is full");
                if(inputFxLibrary.nextChainPresetId>=0xffffffffu)return fail("Chain preset IDs are exhausted");
                for(std::size_t i=0;i<inputFxLibrary.chainPresetCount;++i)
                    if(inputFxLibrary.chainPresets[i].name==utf8)return fail("Chain preset name already exists");
                auto& preset=inputFxLibrary.chainPresets[inputFxLibrary.chainPresetCount];
                preset.id=inputFxLibrary.nextChainPresetId++;
                preset.name=utf8;
                preset.order=source->order;
                preset.bindings=source->bindings;
                ++inputFxLibrary.chainPresetCount;
                result->setProperty("ok",true);
                result->setProperty("chainPreset",userChainPresetValue(preset));
                result->setProperty("mixer",mixerSnapshotValueLocked(effectiveInputAvailable()));
                return reply;
            }
            if(action=="moveChainPreset"){
                if(!aion::findUserChainPreset(inputFxLibrary,presetId))return fail("Unknown chain preset");
                const auto directionValue=request.getProperty("direction",{});
                if(!directionValue.isString())return fail("Expected chain preset direction");
                const auto direction=directionValue.toString();
                if(direction!="up"&&direction!="down")return fail("Unsupported chain preset direction");
                std::size_t index=0;
                for(;index<inputFxLibrary.chainPresetCount;++index)
                    if(inputFxLibrary.chainPresets[index].id==presetId)break;
                if(index>=inputFxLibrary.chainPresetCount)return fail("Unknown chain preset");
                const bool up=direction=="up";
                if(up&&index==0)return fail("Chain preset is already first");
                if(!up&&index+1>=inputFxLibrary.chainPresetCount)return fail("Chain preset is already last");
                const auto target=up?index-1:index+1;
                std::swap(inputFxLibrary.chainPresets[index],inputFxLibrary.chainPresets[target]);
                result->setProperty("ok",true);
                result->setProperty("chainPreset",userChainPresetValue(inputFxLibrary.chainPresets[target]));
                result->setProperty("mixer",mixerSnapshotValueLocked(effectiveInputAvailable()));
                return reply;
            }
            if(action=="deleteChainPreset"){
                for(std::size_t i=0;i<inputFxLibrary.chainPresetCount;++i){
                    if(inputFxLibrary.chainPresets[i].id!=presetId)continue;
                    for(std::size_t j=i+1;j<inputFxLibrary.chainPresetCount;++j)
                        inputFxLibrary.chainPresets[j-1]=inputFxLibrary.chainPresets[j];
                    inputFxLibrary.chainPresets[inputFxLibrary.chainPresetCount-1]=aion::UserChainPreset{};
                    --inputFxLibrary.chainPresetCount;
                    result->setProperty("ok",true);
                    result->setProperty("mixer",mixerSnapshotValueLocked(effectiveInputAvailable()));
                    return reply;
                }
                return fail("Unknown chain preset");
            }
            return fail("Unknown chain preset action");
        }else if(action=="applyFactoryPreset"){
            const auto inputId=request.getProperty("inputId",{});
            if(!inputId.isInt()||static_cast<int>(inputId)!=0)return fail("Unsupported input ID");
            const auto nameValue=request.getProperty("name",{});
            const auto presetValue=request.getProperty("preset",{});
            const auto chosen=nameValue.isString()?nameValue:presetValue;
            if(!chosen.isString())return fail("Expected factory input FX preset name");
            const auto utf8=chosen.toString().toStdString();
            if(utf8.empty()||utf8.size()>128)return fail("Invalid factory input FX preset name");
            aion::InputFxChain chain{};
            juce::String reason;
            if(!buildInputFxFromFactoryFullPreset(utf8,latest.sync.settings.bpm,chain,reason))
                return fail(reason.isNotEmpty()?reason:juce::String("Factory input FX preset is unavailable"));
            if(!hostedPlacements.empty()){
                juce::String envelopeError;
                if(!hostedInstrumentEnvelope(request,envelopeError))return fail(envelopeError);
            }
            HostedChainStage stage;
            juce::String stageError;
            if(!stageFactoryInputPresetLocked(chain,next,stage,stageError))
                return fail(stageError.isNotEmpty()?stageError:juce::String("Invalid input FX settings"));
            if(!commitHostedChainStageLocked(stage,next,stageError))
                return fail(stageError.isNotEmpty()?stageError:juce::String("Invalid input FX settings"));
            result->setProperty("ok",true);
            result->setProperty("mixer",mixerSnapshotValueLocked(effectiveInputAvailable()));
            result->setProperty("hostedEffectChain",hostedEffectChainSnapshot(false));
            result->setProperty("hostedEffect",hostedEffectSnapshot(false));
            return reply;
        }else if(action=="savePreset"||action=="deletePreset"||action=="applyPreset"||action=="applyChainPreset"||action=="renamePreset"||action=="duplicatePreset"||action=="movePreset"){
            const auto inputId=request.getProperty("inputId",{});
            if(!inputId.isInt()||static_cast<int>(inputId)!=0)return fail("Unsupported input ID");
            if(action=="savePreset"){
                const auto name=request.getProperty("name",{});
                if(!name.isString())return fail("Expected input FX preset name");
                const auto utf8=name.toString().toStdString();
                if(!aion::validInputFxPresetName(utf8))return fail("Invalid input FX preset name");
                if(inputFxLibrary.count>=aion::inputFxPresetCapacity)return fail("Input FX preset library is full");
                if(inputFxLibrary.nextPresetId>=0xffffffffu)return fail("Input FX preset IDs are exhausted");
                for(std::size_t i=0;i<inputFxLibrary.count;++i)
                    if(inputFxLibrary.presets[i].name==utf8)return fail("Input FX preset name already exists");
                auto& preset=inputFxLibrary.presets[inputFxLibrary.count];
                preset.id=inputFxLibrary.nextPresetId++;
                preset.name=utf8;
                preset.chain=mixerSettings.input.fx;
                preset.hosted=hostedChainStateLocked();
                ++inputFxLibrary.count;
                result->setProperty("ok",true);
                result->setProperty("preset",inputFxPresetValue(preset));
                result->setProperty("mixer",mixerSnapshotValueLocked(effectiveInputAvailable()));
                return reply;
            }
            const auto presetIdValue=request.getProperty("presetId",{});
            if(!(presetIdValue.isInt()||presetIdValue.isInt64()))return fail("Expected input FX preset ID");
            const auto presetIdNumber=static_cast<juce::int64>(presetIdValue);
            if(presetIdNumber<1||presetIdNumber>0xfffffffeLL)return fail("Invalid input FX preset ID");
            const auto presetId=static_cast<std::uint32_t>(presetIdNumber);
            if(action=="renamePreset"){
                if(!aion::findInputFxPreset(inputFxLibrary,presetId))return fail("Unknown input FX preset");
                const auto name=request.getProperty("name",{});
                if(!name.isString())return fail("Expected input FX preset name");
                const auto utf8=name.toString().toStdString();
                if(!aion::validInputFxPresetName(utf8))return fail("Invalid input FX preset name");
                for(std::size_t i=0;i<inputFxLibrary.count;++i)
                    if(inputFxLibrary.presets[i].id!=presetId&&inputFxLibrary.presets[i].name==utf8)
                        return fail("Input FX preset name already exists");
                for(std::size_t i=0;i<inputFxLibrary.count;++i){
                    if(inputFxLibrary.presets[i].id!=presetId)continue;
                    inputFxLibrary.presets[i].name=utf8;
                    result->setProperty("ok",true);
                    result->setProperty("preset",inputFxPresetValue(inputFxLibrary.presets[i]));
                    result->setProperty("mixer",mixerSnapshotValueLocked(effectiveInputAvailable()));
                    return reply;
                }
                return fail("Unknown input FX preset");
            }
            if(action=="duplicatePreset"){
                const auto* source=aion::findInputFxPreset(inputFxLibrary,presetId);
                if(!source)return fail("Unknown input FX preset");
                const auto name=request.getProperty("name",{});
                if(!name.isString())return fail("Expected input FX preset name");
                const auto utf8=name.toString().toStdString();
                if(!aion::validInputFxPresetName(utf8))return fail("Invalid input FX preset name");
                if(inputFxLibrary.count>=aion::inputFxPresetCapacity)return fail("Input FX preset library is full");
                if(inputFxLibrary.nextPresetId>=0xffffffffu)return fail("Input FX preset IDs are exhausted");
                for(std::size_t i=0;i<inputFxLibrary.count;++i)
                    if(inputFxLibrary.presets[i].name==utf8)
                        return fail("Input FX preset name already exists");
                auto& preset=inputFxLibrary.presets[inputFxLibrary.count];
                preset.id=inputFxLibrary.nextPresetId++;
                preset.name=utf8;
                preset.chain=source->chain;
                preset.hosted=source->hosted;
                ++inputFxLibrary.count;
                result->setProperty("ok",true);
                result->setProperty("preset",inputFxPresetValue(preset));
                result->setProperty("mixer",mixerSnapshotValueLocked(effectiveInputAvailable()));
                return reply;
            }
            if(action=="movePreset"){
                const auto* source=aion::findInputFxPreset(inputFxLibrary,presetId);
                if(!source)return fail("Unknown input FX preset");
                const auto directionValue=request.getProperty("direction",{});
                if(!directionValue.isString())return fail("Expected input FX preset direction");
                const auto direction=directionValue.toString();
                if(direction!="up"&&direction!="down")return fail("Unsupported input FX preset direction");
                std::size_t index=0;
                for(;index<inputFxLibrary.count;++index)
                    if(inputFxLibrary.presets[index].id==presetId)break;
                if(index>=inputFxLibrary.count)return fail("Unknown input FX preset");
                const bool up=direction=="up";
                if(up&&index==0)return fail("Input FX preset is already first");
                if(!up&&index+1>=inputFxLibrary.count)return fail("Input FX preset is already last");
                const auto target=up?index-1:index+1;
                std::swap(inputFxLibrary.presets[index],inputFxLibrary.presets[target]);
                result->setProperty("ok",true);
                result->setProperty("preset",inputFxPresetValue(inputFxLibrary.presets[target]));
                result->setProperty("mixer",mixerSnapshotValueLocked(effectiveInputAvailable()));
                return reply;
            }
            if(action=="deletePreset"){
                for(std::size_t i=0;i<inputFxLibrary.count;++i){
                    if(inputFxLibrary.presets[i].id!=presetId)continue;
                    for(std::size_t j=i+1;j<inputFxLibrary.count;++j)
                        inputFxLibrary.presets[j-1]=inputFxLibrary.presets[j];
                    inputFxLibrary.presets[inputFxLibrary.count-1]=aion::InputFxPreset{};
                    --inputFxLibrary.count;
                    result->setProperty("ok",true);
                    result->setProperty("mixer",mixerSnapshotValueLocked(effectiveInputAvailable()));
                    return reply;
                }
                return fail("Unknown input FX preset");
            }
            const auto* preset=aion::findInputFxPreset(inputFxLibrary,presetId);
            if(!preset)return fail("Unknown input FX preset");
            if(action=="applyChainPreset"){
                std::string order;
                std::vector<aion::InputChainBinding> bindings;
                if(preset->hosted.placements.empty()){
                    for(const auto& effect:preset->chain)
                        if(const char letter=aion::inputFxLetter(effect.backend))order+=letter;
                }else{
                    if(!aion::validHostedEffectChainState(preset->hosted)
                        ||preset->hosted.orderSize==0)return fail("Invalid input chain preset");
                    for(std::size_t i=0;i<preset->hosted.orderSize;++i){
                        const auto& source=preset->hosted.order[i];
                        if(source.hosted){
                            const aion::HostedEffectPlacementState* placement=nullptr;
                            for(const auto& candidate:preset->hosted.placements)
                                if(candidate.placementId==source.placementId){placement=&candidate;break;}
                            if(!placement)return fail("Invalid input chain preset");
                            auto reference=placement->reference;
                            if(const auto* entry=aion::findPluginLibraryEntry(pluginLibrary,placement->libraryKey))
                                if(entry->key==placement->libraryKey
                                    &&aion::sameHostedPluginIdentity(entry->plugin,placement->plugin)
                                    &&aion::validPluginLibraryReference(entry->reference))
                                    reference=entry->reference;
                            if(!aion::validPluginLibraryReference(reference))
                                return fail("Input chain preset needs a plugin reference");
                            order+='[';order.append(reference.text());order+=']';
                            aion::InputChainBinding binding;
                            binding.libraryKey=placement->libraryKey;
                            binding.reference=reference;
                            bindings.push_back(binding);
                        }else{
                            if(source.nativeSlot>=aion::inputFxCapacity)
                                return fail("Invalid input chain preset");
                            const char letter=aion::inputFxLetter(preset->chain[source.nativeSlot].backend);
                            if(!letter)return fail("Invalid input chain preset");
                            order+=letter;
                        }
                    }
                }
                const bool hostedOrder=!hostedPlacements.empty()||!bindings.empty()
                    ||order.find('[')!=std::string::npos||order.find(']')!=std::string::npos;
                if(hostedOrder){
                    juce::String envelopeError;
                    if(!hostedInstrumentEnvelope(request,envelopeError))return fail(envelopeError);
                }
                HostedChainStage stage;
                juce::String stageError;
                const bool nativeOnlyPreset=bindings.empty()
                    &&order.find('[')==std::string::npos&&order.find(']')==std::string::npos;
                if(!(nativeOnlyPreset
                        ?stagePreservingNativeOrderLocked(order,next,stage,stageError)
                        :stageInputChainOrderLocked(order,
                            bindings.empty()?nullptr:&bindings,next,stage,stageError)))
                    return fail(stageError.isNotEmpty()?stageError:juce::String("Invalid input chain preset"));
                if(!commitHostedChainStageLocked(stage,next,stageError))
                    return fail(stageError.isNotEmpty()?stageError:juce::String("Invalid input chain preset"));
                result->setProperty("ok",true);
                result->setProperty("mixer",mixerSnapshotValueLocked(effectiveInputAvailable()));
                result->setProperty("hostedEffectChain",hostedEffectChainSnapshot(false));
                result->setProperty("hostedEffect",hostedEffectSnapshot(false));
                return reply;
            }
            const bool hostedPreset=!preset->hosted.placements.empty();
            if(hostedPreset||!hostedPlacements.empty()){
                juce::String envelopeError;
                if(!hostedInstrumentEnvelope(request,envelopeError))return fail(envelopeError);
            }
            HostedChainStage stage;
            juce::String stageError;
            if(!stageFullInputPresetLocked(*preset,next,stage,stageError))
                return fail(stageError.isNotEmpty()?stageError:juce::String("Invalid input FX settings"));
            if(!commitHostedChainStageLocked(stage,next,stageError))
                return fail(stageError.isNotEmpty()?stageError:juce::String("Invalid input FX settings"));
            result->setProperty("ok",true);
            result->setProperty("mixer",mixerSnapshotValueLocked(effectiveInputAvailable()));
            result->setProperty("hostedEffectChain",hostedEffectChainSnapshot(false));
            result->setProperty("hostedEffect",hostedEffectSnapshot(false));
            return reply;
        }else return fail("Unknown mixer action");
        if(!engine.configureMixer(next))return fail("Mixer queue is full or audio is unavailable");
        mixerSettings=next;midiMixerRetry=false;
        result->setProperty("ok",true);
        result->setProperty("mixer",mixerSnapshotValueLocked(effectiveInputAvailable()));
    } else if(operation == "hostedInstrument") {
        if(!hostedInstrumentRequest(request,*result))return reply;
        result->setProperty("ok",true);
    } else if(operation == "hostedEffect") {
        if(!hostedEffectRequest(request,*result))return reply;
        result->setProperty("ok",true);
    } else if(operation == "pluginLibrary") {
        if(!pluginLibraryRequest(request,*result))return reply;
        result->setProperty("ok",true);
    } else if (operation == "setParameter") {
        const auto id = request.getProperty("id", {}).toString();
        const bool boolean=id=="inputMonitor"||id=="autoPlayAfterRecord"||id=="countInVisual"||id=="countInAudio"||id=="metronomeEnabled";
        const bool integral=id=="syncMode"||id=="syncBars"||id=="syncNum"||id=="syncDen";
        if(!boolean&&!integral&&id!="masterGain"&&id!="syncBpm"&&id!="metronomeVolume")return fail("Unknown parameter");
        const auto value = request.getProperty("value", {});
        if (!(value.isDouble() || value.isInt())) return fail("Expected numeric parameter value");
        const double number = static_cast<double>(value);
        const double maximum=id=="syncBpm"?999:(id=="syncBars"?64:(id=="syncNum"||id=="syncDen"?32:(id=="masterGain"||id=="syncMode"||id=="metronomeVolume"?2:1)));
        const double minimum=id=="syncBpm"?10:(id=="syncBars"||id=="syncNum"||id=="syncDen"?1:0);
        if(!std::isfinite(number)||number<minimum||number>maximum||(boolean&&number!=0&&number!=1)||(integral&&number!=std::floor(number)))return fail("Parameter outside range");
        if(id=="syncBpm"){
            // An explicit GUI/CLI tempo edit owns a new tap sequence. The accepted
            // tap tempo itself uses the same setter without clearing its own set.
            std::lock_guard guard(midiSettingsMutex);
            tapTempo.reset();
            applySyncBpmLocked(number);
            result->setProperty("arpTempoIntent",juce::String(arpTempoIntent));
        }else{
            auto* parameter = parameters.getParameter(id);
            parameter->beginChangeGesture(); parameter->setValueNotifyingHost(parameter->convertTo0to1(static_cast<float>(number))); parameter->endChangeGesture();
            if(id=="syncMode"||id=="syncBars"||id=="syncNum"||id=="syncDen"||id=="countInVisual"||id=="countInAudio"||id=="autoPlayAfterRecord"){
                std::lock_guard guard(midiSettingsMutex);observeArpTempo(true);serviceArpTempo(true);
                result->setProperty("arpTempoIntent",juce::String(arpTempoIntent));
            }
        }
        result->setProperty("ok", true);
    } else if (operation == "tapTempo") {
        // The running app's native message owner stamps each tap with its own
        // monotonic clock. GUI/CLI requests carry no browser time, and an accepted
        // tempo travels through the exact same validated BPM setter above.
        const auto now=juce::Time::getMillisecondCounterHiRes();
        std::lock_guard guard(midiSettingsMutex);
        const auto tap=tapTempo.tap(now,static_cast<double>(syncBpm->load()));
        if(tap.status==aion::TapTempoStatus::applied)applySyncBpmLocked(tap.bpm);
        const auto nativeBpm=static_cast<double>(syncBpm->load());
        result->setProperty("ok",true);
        result->setProperty("status",aion::tapTempoStatusName(tap.status));
        result->setProperty("reason",aion::tapTempoReasonName(tap.reason));
        result->setProperty("bpm",nativeBpm);
        result->setProperty("syncBpm",nativeBpm);
        result->setProperty("intervalMs",tap.intervalMs);
        result->setProperty("intervals",static_cast<int>(tapTempo.intervalCount()));
        result->setProperty("arpTempoIntent",juce::String(arpTempoIntent));
    } else if (operation == "releaseStutter") {
        const auto id=request.getProperty("track",{}),generation=request.getProperty("generation",{});
        if(!id.isInt()||static_cast<int>(id)<0||static_cast<int>(id)>static_cast<int>(aion::LoopBank::trackCount))return fail("Invalid stutter track");
        if(!generation.isInt()||static_cast<int>(generation)!=static_cast<int>(engine.generation()))return fail("Audio generation changed");
        engine.cancelStutter(static_cast<unsigned>(static_cast<int>(id)));result->setProperty("ok",true);
    } else if(operation=="tracker"){
        std::lock_guard guard(midiSettingsMutex);
        if(!trackerRequest(request,*result,latest.tracker))return reply;
        result->setProperty("ok",true);
    } else if (operation == "loop") {
        // Keep validated admission and clear intent atomic to stopped host
        // prepare. This is the existing non-audio recursive owner mutex.
        std::lock_guard loopGuard(midiSettingsMutex);
        {std::lock_guard guard(midiSettingsMutex);const auto cleanup=request.getProperty("action",{}).toString();
         if((eqRestorePending||compressorRestorePending||chainRestorePending||arpRestorePending||driveRestorePending)&&cleanup!="stopAll"&&cleanup!="clear"&&cleanup!="clearAll")return fail("Wait for pending EQ state restore");}
        const auto expiration = request.getProperty("expiresAt", {});
        if (!(expiration.isInt() || expiration.isInt64() || expiration.isDouble())) return fail("Missing command expiration");
        const double expiresAt = static_cast<double>(expiration);
        const auto now = static_cast<double>(juce::Time::currentTimeMillis());
        if (!std::isfinite(expiresAt) || expiresAt < now || expiresAt > now + 5000.0) return fail("Command expired; refresh state before retrying");
        const auto id = request.getProperty("track", {});
        const auto generation = request.getProperty("generation", {});
        if (!id.isInt() || static_cast<int>(id) < 0 || static_cast<int>(id) >= static_cast<int>(aion::LoopBank::trackCount)
            || !generation.isInt() || static_cast<int>(generation) <= 0) return fail("Invalid track or audio generation");
        const auto actionName = request.getProperty("action", {}).toString();
        const char* names[] = {"record", "finish", "play", "stop", "overdub", "substitute", "clear", "stopAll", "volume", "feedback", "mute", "clearAll", "solo", "retrigger", "pan", "speed", "normalize", "reverse", "undo", "redo", "undoGlobal", "redoGlobal", "multiply", "stopImmediate", "startDelay", "applyStart", "quantizeStart", "nudgeStart", "stutterStart", "stutterStop", "merge", "clearMergedSource"};
        unsigned action = 0;
        for (; action < std::size(names) && actionName != names[action]; ++action) {}
        if (action == std::size(names)) return fail("Unknown looper action");
        const auto value = request.getProperty("value", 0);
        if (!(value.isDouble() || value.isInt())) return fail("Expected numeric action value");
        const double number = static_cast<double>(value);
        if (!std::isfinite(number) || number < (actionName == "nudgeStart" ? -1.0 : actionName == "speed" ? 0.25 : 0.0) || number > (actionName=="clearMergedSource"?9007199254740991.0:actionName=="merge"?19:actionName == "pan" ? 10 : (actionName == "volume" || actionName == "speed" ? 2 : 1))
            || ((actionName=="merge"||actionName=="clearMergedSource")&&number!=std::floor(number))
            || (actionName == "nudgeStart" && number != -1 && number != 1)
            || ((actionName == "mute" || actionName == "reverse") && number != 0 && number != 1)) return fail("Action value outside range");
        if(actionName=="record"&&!effectiveInputAvailable())return fail("No native input: enable an input device and Unmute Input in Options, or route audio from the host.");
        const auto requestId = nextRequest + 1;
        const bool priorityBarrier=actionName=="stopAll"||actionName=="clear"||actionName=="clearAll";
        const bool projectOpenActive=projectOpenCommitFence.load(std::memory_order_acquire)
            ||projectOpenAvailable(projectOpenState);
        if(priorityBarrier&&(projectOpenActive
            ||(actionName!="stopAll"&&hasPendingProjectOpenBarriers()))){
            ProjectOpenBarrier barrier{static_cast<aion::LoopAction>(action),
                static_cast<std::uint32_t>(static_cast<int>(id)),requestId,
                static_cast<std::uint32_t>(static_cast<int>(generation)),
                static_cast<float>(number),false};
            if(projectOpenState==ProjectOpenState::committing){
                // The install request is already with audio, but the commit is not
                // accepted yet: cancel it and hold the barrier until the exact
                // result arrives. If cancellation loses the race, the accepted
                // install adopts first and the barrier then applies to it.
                projectOpenCancelRequested=true;
                if(projectOpenJob)projectOpenJob->cancel.store(true,std::memory_order_release);
                engine.cancelProjectOpen();
                barrier.afterAdoption=actionName!="stopAll";
                if(!queueProjectOpenBarrier(barrier))
                    return fail("Project open is committing; priority barrier capacity is full");
                nextRequest=requestId;
            } else if(projectOpenState==ProjectOpenState::adopting
                ||projectOpenState==ProjectOpenState::confirming){
                // Audio already owns the installed session. STOP ALL is a panic and
                // executes now; a clear waits for the archived message state so
                // adoption cannot revive the names/settings it is clearing.
                if(actionName!="stopAll"&&!projectOpenMessageAdopted){
                    barrier.afterAdoption=true;
                    if(!queueProjectOpenBarrier(barrier))
                        return fail("Project open is committing; priority barrier capacity is full");
                    nextRequest=requestId;
                } else {
                    if(!dispatchAndOwnProjectOpenBarrier(barrier))
                        return fail("Audio generation changed or priority barrier capacity is full");
                    nextRequest=requestId;
                }
            } else {
                // Nothing has been installed. Retire the pending open first, then
                // execute the barrier against the unaffected old session. When the
                // open is already terminal the newer clear only queues behind the
                // older retained clear, never ahead of it.
                if(projectOpenActive)cancelProjectOpenForBarrier();
                if(!dispatchAndOwnProjectOpenBarrier(barrier))
                    return fail("Audio generation changed or priority barrier capacity is full");
                nextRequest=requestId;
            }
            result->setProperty("ok", true); result->setProperty("queued", true);
            result->setProperty("requestId", static_cast<juce::int64>(requestId));
            return reply;
        }
        if (actionName=="clear"||actionName=="clearAll"){
            // An ordinary DEL is a priority barrier too: it must invalidate older
            // per-target effect work exactly like the project-open clear path.
            if (!dispatchLoopBarrier(static_cast<aion::LoopAction>(action), static_cast<std::uint32_t>(static_cast<int>(id)),
                                     requestId, static_cast<std::uint32_t>(static_cast<int>(generation)), static_cast<float>(number)))
                return fail("Audio generation changed or command queue is full");
        } else if (!engine.enqueueLoop({static_cast<aion::LoopAction>(action), static_cast<std::uint32_t>(static_cast<int>(id)), requestId,
                                static_cast<std::uint32_t>(static_cast<int>(generation)), 0, actionName=="multiply"?(effectiveInputAvailable()?1.0f:0.0f):(actionName=="startDelay"||actionName=="clearMergedSource")?number:static_cast<double>(static_cast<float>(number))}))
            return fail("Audio generation changed or command queue is full");
        if(actionName=="solo"){
            // Reference SoloManager.startSolo clears any active drone solo when
            // this loop solo becomes/remains active (toggle-off keeps nothing).
            const auto track=static_cast<unsigned>(static_cast<int>(id));
            if(!latest.tracks[track].solo&&droneSession.soloId>=0){
                droneSession.soloId=-1;
                publishDroneSettings();
            }
        }
        lastOrdinaryRequest = nextRequest = requestId;
        result->setProperty("ok", true); result->setProperty("queued", true);
        result->setProperty("requestId", static_cast<juce::int64>(requestId));
    } else if(operation=="panic"){
        // Immediate non-destructive live panic through the shared message/audio
        // ownership path. It never waits for ordinary FIFO capacity, cancels all
        // held performance intent and preserves clips, projects, presets and
        // user settings. The audio owner consumes the priority latch before any
        // ordinary queued work in its next callback.
        const auto generation=engine.generation();
        const auto panicRequestId=++nextRequest;
        lastOrdinaryRequest=panicRequestId;
        {
            std::lock_guard guard(midiSettingsMutex);
            // Drones: reuse the exact Stop All message intent, then publish the
            // coherent snapshot. Hard stop also retires spectral freeze.
            juce::DynamicObject droneResult;
            auto droneRequestVar=juce::var(new juce::DynamicObject());
            droneRequestVar.getDynamicObject()->setProperty("action","stopAll");
            droneRequestVar.getDynamicObject()->setProperty("id",0);
            if(!droneRequest(droneRequestVar,droneResult)){
                const auto error=droneResult.getProperty("error").toString();
                return fail(error.isEmpty()?"Drone panic failed":error.toRawUTF8());
            }
            // Samplers: reserve a monotonic boundary serial atomically; stale
            // pre-panic play/toggle commands can no longer start voices, while
            // loaded clips and settings remain untouched.
            const auto samplerPanicSerial=engine.samplerBank().requestPriorityPanic();
            for(auto& entry:samplerSession.samplers){
                entry.playing=false;
                entry.transportSerial=samplerPanicSerial;
            }
            // Tracker: reject queued rows and stop the current playback at the
            // next audio boundary without changing the saved song/position state.
            engine.stopTracker();
            engine.cancelStutter();
            if(!effectsRestore.active){engine.cancelDelayEdit();engine.cancelReverbEdit();}
            clearPendingReverbShapes(0,true);
        }
        // Master recording: finalize the active take rather than discarding it;
        // an unchosen picker is cancelled cleanly, and an in-progress save of an
        // already completed local take continues.
        juce::String masterError;
        if(masterRecordState==MasterRecordState::choosing)cancelMasterRecord(true);
        else if(masterRecordState==MasterRecordState::starting||masterRecordState==MasterRecordState::recording){
            if(!stopMasterRecord(masterError)&&masterError.isNotEmpty())masterRecordStatus=masterError;
        }
        // Optional project-open barrier ordering mirrors STOP ALL: audio panic
        // runs now, and a pending open/commit is cancelled or ordered so it
        // cannot install stale playback after the panic.
        const bool projectOpenActive=projectOpenCommitFence.load(std::memory_order_acquire)
            ||projectOpenAvailable(projectOpenState);
        bool barrierOk=true;
        if(projectOpenActive){
            const auto barrierRequestId=++nextRequest;
            ProjectOpenBarrier barrier{aion::LoopAction::stopAll,0,barrierRequestId,
                static_cast<std::uint32_t>(generation),0,false};
            if(projectOpenCommitFence.load(std::memory_order_acquire)||projectOpenState==ProjectOpenState::committing){
                projectOpenCancelRequested=true;
                if(projectOpenJob)projectOpenJob->cancel.store(true,std::memory_order_release);
                engine.cancelProjectOpen();
                barrier.afterAdoption=false;
                barrierOk=queueProjectOpenBarrier(barrier);
            }else if(projectOpenState==ProjectOpenState::adopting||projectOpenState==ProjectOpenState::confirming){
                if(!projectOpenMessageAdopted){
                    barrier.afterAdoption=true;
                    barrierOk=queueProjectOpenBarrier(barrier);
                }else{
                    barrierOk=dispatchAndOwnProjectOpenBarrier(barrier);
                }
            }else{
                cancelProjectOpenForBarrier();
                barrierOk=dispatchAndOwnProjectOpenBarrier(barrier);
                if(barrierOk)barrier.afterAdoption=false;
            }
        }
        engine.requestPanic(panicRequestId);
        result->setProperty("ok",true);
        result->setProperty("panic",true);
        result->setProperty("requestId",static_cast<juce::int64>(panicRequestId));
        result->setProperty("generation",static_cast<juce::int64>(generation));
        result->setProperty("priorityBarrier",barrierOk);
        if(masterError.isNotEmpty())result->setProperty("masterRecordError",masterError);
    } else if(operation=="midiConfig"){
        std::lock_guard guard(midiSettingsMutex);auto next=midiSettings;
        const auto action=request.getProperty("action",{}).toString();
        if(action=="enable"||action=="toggle"){
            if(action=="toggle")next.enabled=!midiSettings.enabled;
            else {const auto value=request.getProperty("enabled",{});if(!value.isBool())return fail("Expected MIDI enable flag");next.enabled=static_cast<bool>(value);}
            next.learnTarget=-1;++next.learnToken;
        }else if(action=="learn"||action=="clear"){
            const auto target=request.getProperty("target",{});if(!target.isInt())return fail("Expected MIDI target");const int id=target;
            if(id<0||id>=static_cast<int>(aion::MidiSettings::bindingCount)||(id>=20&&id<30))return fail("MIDI target unavailable");
            if(action=="learn"){
                const auto channel=request.getProperty("channel",juce::var(0));
                if(!channel.isInt()||static_cast<int>(channel)<0||static_cast<int>(channel)>16)return fail("Expected MIDI Learn channel 0 (any) or 1..16");
                next.learnChannel=static_cast<unsigned>(static_cast<int>(channel));
            }
            ++next.learnToken;next.learnGeneration=engine.generation();next.learnTarget=action=="learn"?id:-1;
            if(action=="learn")next.enabled=true;else next.bindings[static_cast<unsigned>(id)]=0;
        }else if(action=="cancelLearn"){
            const auto target=request.getProperty("target",{});
            if(!target.isVoid()&&(!target.isInt()||static_cast<int>(target)<0||static_cast<int>(target)>=static_cast<int>(aion::MidiSettings::bindingCount)||(static_cast<int>(target)>=20&&static_cast<int>(target)<30)))return fail("Invalid MIDI cancellation target");
            // A delayed blur of one field must not cancel another field/slider.
            if(target.isVoid()||static_cast<int>(target)==midiSettings.learnTarget)cancelMidiLearn();
            result->setProperty("ok",true);result->setProperty("revision",static_cast<int>(midiSettings.revision));return reply;
        }
        else if(action=="eqTrack"){
            const auto value=request.getProperty("track",{});if(!value.isInt()||static_cast<int>(value)<0||static_cast<int>(value)>=static_cast<int>(aion::LoopBank::trackCount))return fail("Invalid EQ MIDI track");next.eqTrack=static_cast<unsigned>(static_cast<int>(value));
        }else if(action=="mode"){
            const auto value=request.getProperty("mode",{});if(!value.isInt()||static_cast<int>(value)<0||static_cast<int>(value)>2)return fail("Invalid performance mode");next.modeOverride=static_cast<int>(value);
        }else if(action=="sus"){
            // Toggle the existing shared sustain owner; the UI never keeps a
            // second SUS flag. Audio applies it once in MidiController::begin.
            next.susToggle=true;
        }else if(action=="save"){
           #if JucePlugin_Build_Standalone
            if(auto* holder=juce::StandalonePluginHolder::getInstance()){holder->savePluginState();holder->saveAudioDeviceState();}
           #endif
            midiStatus="Mappings saved with native app/plugin state";result->setProperty("ok",true);return reply;
        }else return fail("Unknown MIDI configuration action");
        const bool enableDevices=!midiSettings.enabled&&next.enabled;
        if(!updateMidi(next))return fail("MIDI configuration is invalid or queue is full");
        if(action=="learn")midiLearnDeadline=aion::MidiSettings::continuous(next.learnTarget)?juce::Time::getMillisecondCounterHiRes()+10000:0;
        else if(action=="clear"||action=="enable"||action=="toggle")midiLearnDeadline=0;
        midiStatus=action=="learn"?(aion::MidiSettings::continuous(next.learnTarget)?"Waiting for MIDI CC...":"Waiting for MIDI Note, CC or Program Change..."):"MIDI configuration queued";
        if(action=="learn"&&next.learnChannel)midiStatus+=" Channel "+juce::String(next.learnChannel);
       #if JucePlugin_Build_Standalone
        if(enableDevices)if(auto* holder=juce::StandalonePluginHolder::getInstance())
            for(const auto& device:juce::MidiInput::getAvailableDevices())holder->deviceManager.setMidiInputDeviceEnabled(device.identifier,true);
       #else
        juce::ignoreUnused(enableDevices);
       #endif
        result->setProperty("ok",true);result->setProperty("revision",static_cast<int>(midiSettings.revision));
    }else if(operation=="audioConfig"){
        const auto action=request.getProperty("action","get").toString();
       #if JucePlugin_Build_Standalone
        auto* holder=juce::StandalonePluginHolder::getInstance();
        if(!holder)return fail("Audio device configuration is available only in Standalone");
        auto& manager=holder->deviceManager;
        const auto buildState=[&](){
            auto* state=new juce::DynamicObject();
            state->setProperty("standalone",true);
           #if defined(JUCE_ASIO) && JUCE_ASIO
            state->setProperty("asioEnabled",true);
           #else
            state->setProperty("asioEnabled",false);
           #endif
            const auto currentType=manager.getCurrentAudioDeviceType();
            state->setProperty("currentType",currentType);
            const auto& types=manager.getAvailableDeviceTypes();
            juce::Array<juce::var> typeArray;
            for(auto* type:types){
                if(!type)continue;
                auto* entry=new juce::DynamicObject();
                entry->setProperty("name",type->getTypeName());
                entry->setProperty("asio",type->getTypeName().equalsIgnoreCase("ASIO"));
                juce::Array<juce::var> inputs,outputs;
                try{
                    type->scanForDevices();
                    for(const auto& name:type->getDeviceNames(true))inputs.add(name);
                    for(const auto& name:type->getDeviceNames(false))outputs.add(name);
                }catch(...){}
                entry->setProperty("inputs",inputs);
                entry->setProperty("outputs",outputs);
                typeArray.add(juce::var(entry));
            }
            state->setProperty("types",typeArray);
            const auto setup=manager.getAudioDeviceSetup();
            auto* setupObject=new juce::DynamicObject();
            setupObject->setProperty("outputDeviceName",setup.outputDeviceName);
            setupObject->setProperty("inputDeviceName",setup.inputDeviceName);
            setupObject->setProperty("sampleRate",setup.sampleRate);
            setupObject->setProperty("bufferSize",setup.bufferSize);
            state->setProperty("setup",juce::var(setupObject));
            auto* device=manager.getCurrentAudioDevice();
            state->setProperty("deviceOpen",device!=nullptr);
            if(device){
                state->setProperty("currentRate",device->getCurrentSampleRate());
                state->setProperty("currentBufferSize",device->getCurrentBufferSizeSamples());
                juce::Array<juce::var> rates,buffers;
                for(const auto rate:device->getAvailableSampleRates())rates.add(rate);
                for(const auto size:device->getAvailableBufferSizes())buffers.add(size);
                state->setProperty("sampleRates",rates);
                state->setProperty("bufferSizes",buffers);
            }
            state->setProperty("status",audioConfigStatus);
            return juce::var(state);
        };
        const auto succeed=[&](){
            result->setProperty("audioConfig",buildState());
            result->setProperty("ok",true);
            return reply;
        };
        const auto failAudio=[&](const juce::String& message){
            audioConfigStatus=message;
            result->setProperty("audioConfig",buildState());
            return fail(message);
        };
        if(action=="get"){
            return succeed();
        }
        if(action=="set"){
            const auto previousType=manager.getCurrentAudioDeviceType();
            const auto previousSetup=manager.getAudioDeviceSetup();
            auto newType=previousType;
            const auto typeValue=request.getProperty("type",{});
            if(!typeValue.isVoid()){
                if(!typeValue.isString())return failAudio("Expected audio device type");
                const auto requested=typeValue.toString();
                bool found=false;
                for(auto* type:manager.getAvailableDeviceTypes())
                    if(type&&type->getTypeName()==requested)found=true;
                if(!found)return failAudio("Audio device type unavailable: "+requested);
                newType=requested;
            }
            const auto outputValue=request.getProperty("outputDeviceName",{});
            juce::String outputName;
            bool changeOutput=false;
            if(!outputValue.isVoid()){
                if(!outputValue.isString()||outputValue.toString().getNumBytesAsUTF8()>512)
                    return failAudio("Invalid audio output device name");
                changeOutput=true;outputName=outputValue.toString();
            }
            const auto inputValue=request.getProperty("inputDeviceName",{});
            juce::String inputName;
            bool changeInput=false;
            if(!inputValue.isVoid()){
                if(!inputValue.isString()||inputValue.toString().getNumBytesAsUTF8()>512)
                    return failAudio("Invalid audio input device name");
                changeInput=true;inputName=inputValue.toString();
            }
            double requestedRate=0.0;bool changeRate=false;
            const auto rateValue=request.getProperty("sampleRate",{});
            if(!rateValue.isVoid()){
                if(!(rateValue.isDouble()||rateValue.isInt()||rateValue.isInt64()))
                    return failAudio("Expected numeric sample rate");
                requestedRate=static_cast<double>(rateValue);
                if(!std::isfinite(requestedRate)||requestedRate<8000.0||requestedRate>384000.0)
                    return failAudio("Sample rate outside range");
                changeRate=true;
            }
            int requestedBuffer=0;bool changeBuffer=false;
            const auto bufferValue=request.getProperty("bufferSize",{});
            if(!bufferValue.isVoid()){
                if(!bufferValue.isInt())return failAudio("Expected integer buffer size");
                requestedBuffer=static_cast<int>(bufferValue);
                if(requestedBuffer<16||requestedBuffer>8192)
                    return failAudio("Buffer size outside range");
                changeBuffer=true;
            }
            if(newType!=previousType){
                manager.setCurrentAudioDeviceType(newType,true);
                if(manager.getCurrentAudioDeviceType()!=newType){
                    manager.setCurrentAudioDeviceType(previousType,true);
                    return failAudio("Audio device type could not be selected: "+newType);
                }
            }
            auto setup=manager.getAudioDeviceSetup();
            if(changeOutput)setup.outputDeviceName=outputName;
            if(changeInput)setup.inputDeviceName=inputName;
            if(changeRate)setup.sampleRate=requestedRate;
            if(changeBuffer)setup.bufferSize=requestedBuffer;
            const auto error=manager.setAudioDeviceSetup(setup,true);
            if(error.isNotEmpty()){
                // Restore the prior working device; failures leave the honest JUCE
                // error as the reply.
                if(newType!=previousType)manager.setCurrentAudioDeviceType(previousType,true);
                (void)manager.setAudioDeviceSetup(previousSetup,true);
                return failAudio(error);
            }
            const auto current=manager.getAudioDeviceSetup();
            const bool expectedDevice=current.inputDeviceName.isNotEmpty()||current.outputDeviceName.isNotEmpty();
            if(expectedDevice&&manager.getCurrentAudioDevice()==nullptr){
                if(newType!=previousType)manager.setCurrentAudioDeviceType(previousType,true);
                (void)manager.setAudioDeviceSetup(previousSetup,true);
                return failAudio("Audio device could not be opened");
            }
            holder->saveAudioDeviceState();
            audioConfigStatus="Audio settings saved";
            return succeed();
        }
        if(action=="restart"){
            manager.restartLastAudioDevice();
            if(manager.getCurrentAudioDevice()==nullptr){
                juce::String error;
                try{manager.initialise(2,2,nullptr,true);}catch(...){error="Audio device restart failed";}
                if(manager.getCurrentAudioDevice()==nullptr)
                    return failAudio(error.isNotEmpty()?error:juce::String("Audio device restart failed"));
            }
            holder->saveAudioDeviceState();
            audioConfigStatus="Audio device restarted";
            return succeed();
        }
        return fail("Unknown audio configuration action");
       #else
        return fail("Audio device configuration is available only in Standalone");
       #endif
    }else if(operation=="midiDevices"){
        juce::Array<juce::var> devices;bool standalone=false;
       #if JucePlugin_Build_Standalone
        if(auto* holder=juce::StandalonePluginHolder::getInstance()){
            standalone=true;for(const auto& info:juce::MidiInput::getAvailableDevices()){
                auto* device=new juce::DynamicObject();device->setProperty("id",info.identifier);device->setProperty("name",info.name);device->setProperty("enabled",holder->deviceManager.isMidiInputDeviceEnabled(info.identifier));devices.add(juce::var(device));
            }
        }
       #endif
        result->setProperty("ok",true);result->setProperty("standalone",standalone);result->setProperty("deviceWatchRequested",midiDeviceWatchRequested);result->setProperty("devices",devices);
    }else if(operation=="setMidiDevice"){
       #if JucePlugin_Build_Standalone
        if(auto* holder=juce::StandalonePluginHolder::getInstance()){
            const auto id=request.getProperty("id",{}),enabled=request.getProperty("enabled",{});if(!id.isString()||!enabled.isBool())return fail("Invalid MIDI device selection");
            bool found=false;for(const auto& device:juce::MidiInput::getAvailableDevices())if(device.identifier==id.toString())found=true;if(!found)return fail("MIDI input disconnected");
            holder->deviceManager.setMidiInputDeviceEnabled(id.toString(),static_cast<bool>(enabled));engine.cancelMidi();result->setProperty("ok",true);return reply;
        }
       #endif
        return fail("Route MIDI inputs through the plugin host");
    }else if(operation=="drone"){
        if(!droneRequest(request,*result)){
            const auto error=result->getProperty("error").toString();
            return fail(error.isEmpty()?"Invalid drone request":error.toRawUTF8());
        }
        result->setProperty("ok",true);
        return reply;
    }else if(operation=="sampler"){
        if(!samplerRequest(request,*result)){
            const auto error=result->getProperty("error").toString();
            return fail(error.isEmpty()?"Invalid sampler request":error.toRawUTF8());
        }
        result->setProperty("ok",true);
        return reply;
    }else return fail("Unknown operation");
    return reply;
}
// ---------------------------------------------------------------------------
// Native drone session. The renderable subset is published to the audio owner;
// this message side owns the complete reference-derived model (notes, synth
// parameters, names and unported FX metadata) for copy and exact state.
// ---------------------------------------------------------------------------
namespace {
constexpr const char* droneParamNames[] = {
    "volume","detune","subMix","noiseMix","unison","osc1Type","osc2Type","subType","noiseType",
    "cutoff","res","envMod","drive","attack","decay","sustain","release","punch","fmAmt",
    "lfoRate","lfoDepth","vibratoRate","vibratoDepth","pan","glide","rate","stepsCount","scale",
    "filterType","muted",
    "model","strike","pitchAmount","pitchDecay","ampDecay","tone","brightness","variation","modal",
    "textureMorph","textureMotion","textureGrain"};
static_assert(sizeof(droneParamNames)/sizeof(droneParamNames[0])==aion::droneParamCount,"drone parameter names must cover the enum");
const char* const droneWaveNames[]={"sine","triangle","sawtooth","square","pulse"};
const char* const droneNoiseNames[]={"white","pink","brown"};
const char* const droneFilterNames[]={"lowpass","highpass","bandpass","notch"};
const char* const droneRhythmNames[]={"Harmonic","Dissonant","Random","Euclidean 4","Techno","Chaos","Fill"};

bool droneSetFloat(float& destination,double value,double minimum,double maximum) {
    if(!std::isfinite(value)||value<minimum||value>maximum)return false;
    destination=static_cast<float>(value);return true;
}
// Saved host state is XML, where every ValueTree property returns as text.
// Accept real numbers and their exact textual form without accepting garbage.
bool droneNumber(const juce::var& value,double& out) {
    if(value.isInt()||value.isInt64()||value.isDouble()){out=static_cast<double>(value);return std::isfinite(out);}
    if(!value.isString())return false;
    const auto text=value.toString().trim();
    if(text.isEmpty())return false;
    const char* start=text.toRawUTF8();
    char* end=nullptr;
    out=std::strtod(start,&end);
    return end!=start&&*end=='\0'&&std::isfinite(out);
}
bool droneInteger(const juce::var& value,double& out) {
    return droneNumber(value,out)&&out==std::floor(out)&&std::abs(out)<=9007199254740991.0;
}
bool droneBoolean(const juce::var& value,bool& out) {
    if(value.isBool()){out=static_cast<bool>(value);return true;}
    double number=0;
    if(droneNumber(value,number)&&(number==0||number==1)){out=number!=0;return true;}
    const auto text=value.toString();
    if(text=="true"){out=true;return true;}
    if(text=="false"){out=false;return true;}
    return false;
}
bool droneSetUnsigned(std::uint16_t& destination,double value,unsigned maximum) {
    if(!std::isfinite(value)||value<0||value>maximum||value!=std::floor(value))return false;
    destination=static_cast<std::uint16_t>(value);return true;
}
bool droneSetEnum(std::uint8_t& destination,double value,unsigned maximum) {
    if(!std::isfinite(value)||value<0||value>maximum||value!=std::floor(value))return false;
    destination=static_cast<std::uint8_t>(value);return true;
}
// Returns false for an unknown key or an out-of-range/non-finite value. A
// rejected edit never partially mutates the supplied settings.
bool droneSetParam(aion::DroneRenderSettings& settings,const juce::String& key,const juce::var& value) {
    int index=-1;
    for(int i=0;i<static_cast<int>(aion::droneParamCount);++i)if(key==droneParamNames[i]){index=i;break;}
    if(index<0)return false;
    const auto parameter=static_cast<aion::DroneParam>(index);
    if(parameter==aion::DroneParam::muted){bool muted=false;if(!droneBoolean(value,muted))return false;settings.muted=muted;return true;}
    if(parameter==aion::DroneParam::model){
        if(value.isString()){
            const auto name=value.toString();
            if(name=="analog"){settings.model=0;return true;}
            if(name=="kick"){settings.model=1;return true;}
            if(name=="snare"||name=="noise"){settings.model=2;return true;}
            if(name=="metallic"||name=="metal"||name=="modal"){settings.model=3;return true;}
            if(name=="texture"||name=="graintable"||name=="grain"||name=="wavetable"){settings.model=4;return true;}
            if(name=="natural"||name=="skin"||name=="wood"){settings.model=5;return true;}
        }
        double modelNumber=0;
        if(!droneNumber(value,modelNumber))return false;
        return droneSetEnum(settings.model,modelNumber,5);
    }
    double number=0;
    if(!droneNumber(value,number))return false;
    switch(parameter){
        case aion::DroneParam::volume:return droneSetFloat(settings.volume,number,0,2);
        case aion::DroneParam::detune:return droneSetFloat(settings.detune,number,-100,100);
        case aion::DroneParam::subMix:return droneSetFloat(settings.subMix,number,0,1);
        case aion::DroneParam::noiseMix:return droneSetFloat(settings.noiseMix,number,0,1);
        case aion::DroneParam::unison:return droneSetFloat(settings.unison,number,0,1);
        case aion::DroneParam::cutoff:return droneSetFloat(settings.cutoff,number,20,20000);
        case aion::DroneParam::resonance:return droneSetFloat(settings.resonance,number,0,30);
        case aion::DroneParam::envMod:return droneSetFloat(settings.envMod,number,-5000,10000);
        case aion::DroneParam::drive:return droneSetFloat(settings.drive,number,0,100);
        case aion::DroneParam::attack:return droneSetFloat(settings.attack,number,0.001,10);
        case aion::DroneParam::decay:return droneSetFloat(settings.decay,number,0.001,10);
        case aion::DroneParam::sustain:return droneSetFloat(settings.sustain,number,0,1);
        case aion::DroneParam::release:return droneSetFloat(settings.release,number,0.001,10);
        case aion::DroneParam::punch:return droneSetFloat(settings.punch,number,0,2000);
        case aion::DroneParam::fmAmount:return droneSetFloat(settings.fmAmount,number,0,5000);
        case aion::DroneParam::lfoRate:return droneSetFloat(settings.lfoRate,number,0,50);
        case aion::DroneParam::lfoDepth:return droneSetFloat(settings.lfoDepth,number,0,5000);
        case aion::DroneParam::vibratoRate:return droneSetFloat(settings.vibratoRate,number,0.1f,20);
        case aion::DroneParam::vibratoDepth:return droneSetFloat(settings.vibratoDepth,number,0,100);
        case aion::DroneParam::pan:return droneSetFloat(settings.pan,number,-1,1);
        case aion::DroneParam::glide:return droneSetFloat(settings.glide,number,0,1);
        case aion::DroneParam::rate:return droneSetFloat(settings.rate,number,0.25,64);
        case aion::DroneParam::osc1Type:return droneSetEnum(settings.osc1Type,number,4);
        case aion::DroneParam::osc2Type:return droneSetEnum(settings.osc2Type,number,4);
        case aion::DroneParam::subType:return droneSetEnum(settings.subType,number,4);
        case aion::DroneParam::noiseType:return droneSetEnum(settings.noiseType,number,2);
        case aion::DroneParam::filterType:return droneSetEnum(settings.filterType,number,3);
        case aion::DroneParam::stepsCount:return number>=1&&droneSetUnsigned(settings.stepsCount,number,aion::droneStepCapacity);
        case aion::DroneParam::scale:return droneSetUnsigned(settings.scale,number,aion::droneScaleTableCount-1);
        case aion::DroneParam::model:return false;
        case aion::DroneParam::strike:return droneSetFloat(settings.strike,number,0,1);
        case aion::DroneParam::pitchAmount:return droneSetFloat(settings.pitchAmount,number,0,48);
        case aion::DroneParam::pitchDecay:return droneSetFloat(settings.pitchDecay,number,0.001,2);
        case aion::DroneParam::ampDecay:return droneSetFloat(settings.ampDecay,number,0.005,5);
        case aion::DroneParam::tone:return droneSetFloat(settings.tone,number,0,1);
        case aion::DroneParam::brightness:return droneSetFloat(settings.brightness,number,0,1);
        case aion::DroneParam::variation:return droneSetFloat(settings.variation,number,0,1);
        case aion::DroneParam::modal:return droneSetFloat(settings.modal,number,0,1);
        case aion::DroneParam::textureMorph:return droneSetFloat(settings.textureMorph,number,0,1);
        case aion::DroneParam::textureMotion:return droneSetFloat(settings.textureMotion,number,0,1);
        case aion::DroneParam::textureGrain:return droneSetFloat(settings.textureGrain,number,0,1);
        default:return false;
    }
}
bool droneApplyFactoryPresetParams(aion::DroneRenderSettings& target,const aion::DroneFactoryPreset& preset) {
    // Callers pass a scratch copy: a failure on any later key must not
    // partially mutate the live drone settings.
    // The 23 original analog reference presets carry no model key. Recalling
    // one from a non-Analog model must return the native model to Analog
    // instead of applying the analog parameters to the old model engine.
    target.model=0;
    for(std::size_t i=0;i<preset.count;++i){
        const auto& param=preset.params[i];
        if(!param.key||!droneSetParam(target,juce::String(param.key),juce::var(param.number)))return false;
    }
    return true;
}
juce::String droneFactoryPresetUnavailableReason(const aion::DroneFactoryPreset& preset) {
    aion::DroneRenderSettings scratch;
    for(std::size_t i=0;i<preset.count;++i){
        const auto& param=preset.params[i];
        if(param.key&&droneSetParam(scratch,juce::String(param.key),juce::var(param.number)))continue;
        return juce::String("Unsupported factory preset parameter ")+(param.key?juce::String(param.key):juce::String("?"));
    }
    return {};
}
const char* droneModelName(unsigned model) {
    switch(model){
        case 1:return "Kick";
        case 2:return "Snare";
        case 3:return "Metal";
        case 4:return "Texture";
        case 5:return "Natural";
        default:return "Analog";
    }
}
juce::var droneFactoryPresetCatalogValue() {
    // The catalog is immutable reference data: build its JUCE projection once,
    // then reuse it across every snapshot poll (message thread only).
    static const juce::var catalog=[]{
        juce::Array<juce::var> list;
        for(std::size_t i=0;i<aion::droneFactoryPresetCount;++i){
            const auto& preset=aion::droneFactoryPresets[i];
            auto* entry=new juce::DynamicObject();
            entry->setProperty("name",juce::String::fromUTF8(preset.name));
            entry->setProperty("group",juce::String::fromUTF8(preset.group));
            aion::DroneRenderSettings modelScratch;
            unsigned presetModel=0;
            if(droneApplyFactoryPresetParams(modelScratch,preset))
                presetModel=modelScratch.model;
            entry->setProperty("model",static_cast<int>(presetModel));
            entry->setProperty("modelName",juce::String(droneModelName(presetModel)));
            auto* params=new juce::DynamicObject();
            for(std::size_t p=0;p<preset.count;++p){
                const auto& param=preset.params[p];
                if(param.text)params->setProperty(juce::String(param.key),juce::String::fromUTF8(param.text));
                else params->setProperty(juce::String(param.key),param.number);
            }
            entry->setProperty("params",juce::var(params));
            const auto reason=droneFactoryPresetUnavailableReason(preset);
            entry->setProperty("available",reason.isEmpty());
            if(reason.isNotEmpty())entry->setProperty("reason",reason);
            list.add(juce::var(entry));
        }
        return juce::var(list);
    }();
    return catalog;
}
juce::var droneParamValue(const aion::DroneRenderSettings& settings,unsigned index) {
    switch(static_cast<aion::DroneParam>(index)){
        case aion::DroneParam::volume:return settings.volume;
        case aion::DroneParam::detune:return settings.detune;
        case aion::DroneParam::subMix:return settings.subMix;
        case aion::DroneParam::noiseMix:return settings.noiseMix;
        case aion::DroneParam::unison:return settings.unison;
        case aion::DroneParam::osc1Type:return static_cast<int>(settings.osc1Type);
        case aion::DroneParam::osc2Type:return static_cast<int>(settings.osc2Type);
        case aion::DroneParam::subType:return static_cast<int>(settings.subType);
        case aion::DroneParam::noiseType:return static_cast<int>(settings.noiseType);
        case aion::DroneParam::cutoff:return settings.cutoff;
        case aion::DroneParam::resonance:return settings.resonance;
        case aion::DroneParam::envMod:return settings.envMod;
        case aion::DroneParam::drive:return settings.drive;
        case aion::DroneParam::attack:return settings.attack;
        case aion::DroneParam::decay:return settings.decay;
        case aion::DroneParam::sustain:return settings.sustain;
        case aion::DroneParam::release:return settings.release;
        case aion::DroneParam::punch:return settings.punch;
        case aion::DroneParam::fmAmount:return settings.fmAmount;
        case aion::DroneParam::lfoRate:return settings.lfoRate;
        case aion::DroneParam::lfoDepth:return settings.lfoDepth;
        case aion::DroneParam::vibratoRate:return settings.vibratoRate;
        case aion::DroneParam::vibratoDepth:return settings.vibratoDepth;
        case aion::DroneParam::pan:return settings.pan;
        case aion::DroneParam::glide:return settings.glide;
        case aion::DroneParam::rate:return settings.rate;
        case aion::DroneParam::stepsCount:return static_cast<int>(settings.stepsCount);
        case aion::DroneParam::scale:return static_cast<int>(settings.scale);
        case aion::DroneParam::filterType:return static_cast<int>(settings.filterType);
        case aion::DroneParam::muted:return settings.muted;
        case aion::DroneParam::model:return static_cast<int>(settings.model);
        case aion::DroneParam::strike:return settings.strike;
        case aion::DroneParam::pitchAmount:return settings.pitchAmount;
        case aion::DroneParam::pitchDecay:return settings.pitchDecay;
        case aion::DroneParam::ampDecay:return settings.ampDecay;
        case aion::DroneParam::tone:return settings.tone;
        case aion::DroneParam::brightness:return settings.brightness;
        case aion::DroneParam::variation:return settings.variation;
        case aion::DroneParam::modal:return settings.modal;
        case aion::DroneParam::textureMorph:return settings.textureMorph;
        case aion::DroneParam::textureMotion:return settings.textureMotion;
        case aion::DroneParam::textureGrain:return settings.textureGrain;
    }
    return {};
}
constexpr const char* droneSynthPresetParamKeys[]={
    "volume","detune","unison","subMix","noiseMix","osc1Type","osc2Type","subType","noiseType",
    "cutoff","res","envMod","drive","attack","decay","sustain","release","punch","fmAmt",
    "lfoRate","lfoDepth","vibratoRate","vibratoDepth","pan","glide","filterType",
    // Appended model-aware sound controls. The first 26 entries keep their exact
    // original order so legacy 26-value user presets load as Analog unchanged.
    "model","strike","pitchAmount","pitchDecay","ampDecay","tone","brightness","variation","modal",
    "textureMorph","textureMotion","textureGrain"
};
constexpr aion::DroneParam droneSynthPresetParams[]={
    aion::DroneParam::volume,aion::DroneParam::detune,aion::DroneParam::unison,aion::DroneParam::subMix,
    aion::DroneParam::noiseMix,aion::DroneParam::osc1Type,aion::DroneParam::osc2Type,aion::DroneParam::subType,
    aion::DroneParam::noiseType,aion::DroneParam::cutoff,aion::DroneParam::resonance,aion::DroneParam::envMod,
    aion::DroneParam::drive,aion::DroneParam::attack,aion::DroneParam::decay,aion::DroneParam::sustain,
    aion::DroneParam::release,aion::DroneParam::punch,aion::DroneParam::fmAmount,aion::DroneParam::lfoRate,
    aion::DroneParam::lfoDepth,aion::DroneParam::vibratoRate,aion::DroneParam::vibratoDepth,aion::DroneParam::pan,
    aion::DroneParam::glide,aion::DroneParam::filterType,
    aion::DroneParam::model,aion::DroneParam::strike,aion::DroneParam::pitchAmount,aion::DroneParam::pitchDecay,
    aion::DroneParam::ampDecay,aion::DroneParam::tone,aion::DroneParam::brightness,aion::DroneParam::variation,
    aion::DroneParam::modal,aion::DroneParam::textureMorph,aion::DroneParam::textureMotion,aion::DroneParam::textureGrain
};
static_assert(sizeof(droneSynthPresetParamKeys)/sizeof(droneSynthPresetParamKeys[0])==AionProcessor::droneSynthPresetParamCount,
    "user synth preset keys must cover the bounded parameter set");
static_assert(sizeof(droneSynthPresetParams)/sizeof(droneSynthPresetParams[0])==AionProcessor::droneSynthPresetParamCount,
    "user synth preset parameters must cover the bounded parameter set");
bool droneCaptureSynthPreset(const aion::DroneRenderSettings& settings,AionProcessor::DroneSynthPresetModel& preset){
    for(std::size_t i=0;i<AionProcessor::droneSynthPresetParamCount;++i){
        double number=0;
        if(!droneNumber(droneParamValue(settings,static_cast<unsigned>(droneSynthPresetParams[i])),number))
            return false;
        preset.values[i]=static_cast<float>(number);
    }
    return true;
}
bool droneApplySynthPresetValues(aion::DroneRenderSettings& settings,const AionProcessor::DroneSynthPresetModel& preset){
    // Callers pass a scratch copy: a failure must not partially mutate the live settings.
    for(std::size_t i=0;i<AionProcessor::droneSynthPresetParamCount;++i)
        if(!droneSetParam(settings,juce::String(droneSynthPresetParamKeys[i]),
                          juce::var(static_cast<double>(preset.values[i]))))return false;
    return true;
}
juce::var droneUserSynthPresetValue(const AionProcessor::DroneSynthPresetModel& preset){
    auto* object=new juce::DynamicObject();
    object->setProperty("id",static_cast<juce::int64>(preset.id));
    object->setProperty("name",juce::String::fromUTF8(preset.name.data(),static_cast<int>(preset.name.size())));
    auto* params=new juce::DynamicObject();
    aion::DroneRenderSettings scratch;
    const bool applied=droneApplySynthPresetValues(scratch,preset);
    object->setProperty("model",static_cast<int>(applied?scratch.model:0));
    if(applied){
        for(std::size_t i=0;i<AionProcessor::droneSynthPresetParamCount;++i)
            params->setProperty(juce::String(droneSynthPresetParamKeys[i]),
                droneParamValue(scratch,static_cast<unsigned>(droneSynthPresetParams[i])));
    }
    object->setProperty("params",juce::var(params));
    return juce::var(object);
}
juce::var droneUserSynthPresetListValue(const AionProcessor::DroneSynthPresetLibraryModel& library){
    juce::Array<juce::var> list;
    for(std::size_t i=0;i<library.count;++i)list.add(droneUserSynthPresetValue(library.presets[i]));
    return juce::var(list);
}
juce::ValueTree makeDroneSynthPresetLibraryTree(const AionProcessor::DroneSynthPresetLibraryModel& library){
    juce::ValueTree tree("DroneSynthPresetLibrary");
    tree.setProperty("nextPresetId",juce::String(static_cast<juce::int64>(library.nextPresetId)),nullptr);
    for(std::size_t i=0;i<library.count;++i){
        const auto& preset=library.presets[i];
        juce::ValueTree node("SynthPreset");
        node.setProperty("id",juce::String(static_cast<juce::int64>(preset.id)),nullptr);
        node.setProperty("name",juce::String::fromUTF8(preset.name.data(),static_cast<int>(preset.name.size())),nullptr);
        juce::String params;
        for(std::size_t p=0;p<AionProcessor::droneSynthPresetParamCount;++p){
            if(p)params+=' ';
            params+=juce::String(static_cast<double>(preset.values[p]),9);
        }
        node.setProperty("params",params,nullptr);
        tree.appendChild(node,nullptr);
    }
    return tree;
}
void droneDefaultSynthPresetValues(AionProcessor::DroneSynthPresetModel& preset){
    aion::DroneRenderSettings defaults;
    for(std::size_t i=0;i<AionProcessor::droneSynthPresetParamCount;++i){
        double number=0;
        if(droneNumber(droneParamValue(defaults,static_cast<unsigned>(droneSynthPresetParams[i])),number))
            preset.values[i]=static_cast<float>(number);
    }
}
bool parseDroneSynthPresetLibraryTree(const juce::ValueTree& stored,AionProcessor::DroneSynthPresetLibraryModel& library){
    library={};
    if(!stored.hasType("DroneSynthPresetLibrary")||stored.getNumProperties()!=1
       ||!stored.hasProperty("nextPresetId"))return false;
    double nextNumber=0;
    if(!droneInteger(stored.getProperty("nextPresetId"),nextNumber)
       ||nextNumber<1||nextNumber>4294967295.0)return false;
    library.nextPresetId=static_cast<std::uint32_t>(nextNumber);
    if(stored.getNumChildren()>static_cast<int>(AionProcessor::droneSynthPresetCapacity))return false;
    constexpr std::size_t legacyParamCount=26;
    for(const auto& node:stored){
        if(!node.hasType("SynthPreset")||node.getNumChildren()!=0||node.getNumProperties()!=3
           ||!node.hasProperty("id")||!node.hasProperty("name")||!node.hasProperty("params"))return false;
        double idNumber=0;
        if(!droneInteger(node.getProperty("id"),idNumber)||idNumber<1||idNumber>4294967294.0
           ||idNumber>=static_cast<double>(library.nextPresetId))return false;
        const auto id=static_cast<std::uint32_t>(idNumber);
        const auto nameValue=node.getProperty("name");
        const auto paramsValue=node.getProperty("params");
        if(!nameValue.isString()||!paramsValue.isString())return false;
        const auto name=nameValue.toString().toStdString();
        if(!aion::validInputFxPresetName(name)||name.size()>AionProcessor::droneSynthPresetNameBytes)return false;
        // Legacy DroneState v6 libraries predate the appended factory presets,
        // so a stored user name may now match a factory name (for example a
        // 26-value "Sub Kick"). Accept and preserve that collision on load;
        // new save/rename commands still reject factory names. Duplicate user
        // IDs/names below remain malformed.
        for(std::size_t i=0;i<library.count;++i)
            if(library.presets[i].id==id||library.presets[i].name==name)return false;
        const auto tokens=juce::StringArray::fromTokens(paramsValue.toString()," ","");
        const std::size_t paramCount=static_cast<std::size_t>(tokens.size());
        const bool legacy=paramCount==legacyParamCount&&paramCount!=AionProcessor::droneSynthPresetParamCount;
        if(paramCount!=AionProcessor::droneSynthPresetParamCount&&!legacy)return false;
        AionProcessor::DroneSynthPresetModel preset;
        preset.id=id;
        preset.name=name;
        droneDefaultSynthPresetValues(preset);
        aion::DroneRenderSettings scratch;
        const std::size_t parseCount=legacy?legacyParamCount:AionProcessor::droneSynthPresetParamCount;
        for(std::size_t p=0;p<parseCount;++p){
            double number=0;
            if(!droneNumber(juce::var(tokens[static_cast<int>(p)]),number)
               ||!droneSetParam(scratch,juce::String(droneSynthPresetParamKeys[p]),juce::var(number)))return false;
            preset.values[p]=static_cast<float>(number);
        }
        library.presets[library.count++]=std::move(preset);
    }
    return true;
}
juce::String droneFloatText(const float* data,std::size_t count) {
    juce::String text;
    for(std::size_t i=0;i<count;++i){if(i)text+=' ';text+=juce::String(static_cast<double>(data[i]),9);}
    return text;
}
bool droneReadFloatText(const juce::String& text,float* data,std::size_t count,double minimum,double maximum) {
    const auto tokens=juce::StringArray::fromTokens(text," ","");
    if(tokens.size()!=static_cast<int>(count))return false;
    for(std::size_t i=0;i<count;++i){
        // A malformed token must reject, not silently read as 0.
        const auto token=tokens[static_cast<int>(i)].trim();
        if(token.isEmpty())return false;
        const char* start=token.toRawUTF8();
        char* end=nullptr;
        const double value=std::strtod(start,&end);
        if(end==start||*end!='\0'||!std::isfinite(value)||value<minimum||value>maximum)return false;
        data[i]=static_cast<float>(value);
    }
    return true;
}
std::uint64_t droneNextSeed(std::uint64_t& state) {
    state^=state>>12;state^=state<<25;state^=state>>27;
    return state*2685821657736338717ull;
}
// Locale-independent, shortest round-trip text for the bounded drone FX state.
template <class Values>
juce::String droneValuesText(const Values& values) {
    juce::String text;
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i) text += ' ';
        char buffer[64]{};
        using Element = typename Values::value_type;
        const auto result = std::to_chars(buffer, buffer + sizeof(buffer), static_cast<Element>(values[i]));
        if (result.ec != std::errc{}) return {};
        text += juce::String::fromUTF8(buffer, static_cast<int>(result.ptr - buffer));
    }
    return text;
}
template <class Values>
bool droneReadValues(const juce::String& text, Values& values) {
    const auto utf8 = text.toStdString();
    std::size_t position = 0, index = 0;
    using Element = typename Values::value_type;
    while (position < utf8.size()) {
        while (position < utf8.size() && utf8[position] == ' ') ++position;
        if (position >= utf8.size()) break;
        if (index >= values.size()) return false;
        const char* begin = utf8.data() + position;
        Element value{};
        const auto result = std::from_chars(begin, utf8.data() + utf8.size(), value);
        if (result.ec != std::errc{} || result.ptr == begin) return false;
        if (!std::isfinite(static_cast<double>(value))) return false;
        values[index++] = value;
        position = static_cast<std::size_t>(result.ptr - utf8.data());
    }
    return index == values.size();
}
juce::var droneValuesValue(const auto& values) {
    juce::Array<juce::var> list;
    for (const auto value : values) list.add(static_cast<double>(value));
    return juce::var(list);
}
juce::var droneChainValue(const aion::DroneFxSettings& fx) {
    auto* object = new juce::DynamicObject();
    object->setProperty("order", juce::String::fromUTF8(fx.chain.codes.data(), static_cast<int>(fx.chain.size)));
    auto effect = [&](const char* name, const auto& settings) {
        auto* entry = new juce::DynamicObject();
        entry->setProperty("enabled", settings.enabled);
        entry->setProperty("preset", static_cast<int>(settings.preset));
        entry->setProperty("values", droneValuesValue(settings.values));
        object->setProperty(name, juce::var(entry));
    };
    effect("equalizer", fx.equalizer);
    effect("compressor", fx.compressor);
    effect("arp", fx.arp);
    {
        auto* entry = object->getProperty("arp").getDynamicObject();
        if (entry)
            entry->setProperty("voicing", fx.arp.voicing == aion::ArpVoicing::loose ? "loose" : "original");
    }
    effect("dusk", fx.dusk);
    effect("zigZ", fx.zigZ);
    effect("griz", fx.griz);
    effect("reverb", fx.reverb);
    {
        auto* entry = object->getProperty("reverb").getDynamicObject();
        if (entry) {
            entry->setProperty("engine", "convolution");
            const auto& room = aion::reverbRooms[static_cast<unsigned>(fx.reverb.room)];
            entry->setProperty("room", juce::String::fromUTF8(
                room.name.data(), static_cast<int>(room.name.size())));
        }
    }
    {
        auto* entry = new juce::DynamicObject();
        entry->setProperty("enabled", fx.delay.enabled);
        entry->setProperty("preset", static_cast<int>(fx.delay.preset));
        entry->setProperty("values", droneValuesValue(fx.delay.values));
        entry->setProperty("repeatMode", fx.delay.repeatMode == aion::DelayRepeatMode::exact ? "exact" : "feedback");
        entry->setProperty("repeatCount", static_cast<int>(fx.delay.repeatCount));
        object->setProperty("delay", juce::var(entry));
    }
    juce::Array<juce::var> drives;
    for (const auto& drive : fx.drives) {
        auto* entry = new juce::DynamicObject();
        entry->setProperty("enabled", drive.enabled);
        entry->setProperty("preset", static_cast<int>(drive.preset));
        entry->setProperty("values", droneValuesValue(drive.values));
        drives.add(juce::var(entry));
    }
    object->setProperty("drives", juce::var(drives));
    return juce::var(object);
}
// Strict Chain child reader: canonical order text, exact value counts and every
// existing per-effect validator. A single bad field rejects the whole bank.
bool droneReadChain(const juce::ValueTree& chain, aion::DroneFxSettings& fx) {
    if (!chain.hasType("Chain")) return false;
    const auto order = chain.getProperty("order");
    if (!order.isString()) return false;
    const auto text = order.toString().toStdString();
    if (text.size() > aion::SignalChain::capacity) return false;
    fx.chain = text.empty() ? aion::SignalChain{{}, 0} : aion::normalizedSignalChain(text);
    if (fx.chain.size != text.size()) return false;
    auto boolean = [&](const char* name, bool& target) {
        const auto value = chain.getProperty(name);
        if (value.isVoid()) return true;
        return droneBoolean(value, target);
    };
    auto preset = [&](const char* name, std::uint8_t& target) {
        const auto value = chain.getProperty(name);
        if (value.isVoid()) return true;
        double number = 0;
        if (!droneInteger(value, number) || number < 0 || number > 255) return false;
        target = static_cast<std::uint8_t>(number);
        return true;
    };
    auto values = [&](const char* name, auto& target) {
        const auto value = chain.getProperty(name);
        if (value.isVoid()) return true;
        return value.isString() && droneReadValues(value.toString(), target);
    };
    if (!values("eq", fx.equalizer.values) || !boolean("eqEnabled", fx.equalizer.enabled) || !preset("eqPreset", fx.equalizer.preset)) return false;
    if (!values("compressor", fx.compressor.values) || !boolean("compressorEnabled", fx.compressor.enabled) || !preset("compressorPreset", fx.compressor.preset)) return false;
    if (!values("arp", fx.arp.values) || !boolean("arpEnabled", fx.arp.enabled) || !preset("arpPreset", fx.arp.preset)) return false;
    {
        const auto voiceValue = chain.getProperty("arpVoicing");
        if (!voiceValue.isVoid()) {
            if (!voiceValue.isString()) return false;
            const auto voice = voiceValue.toString();
            if (voice == "original") fx.arp.voicing = aion::ArpVoicing::original;
            else if (voice == "loose") fx.arp.voicing = aion::ArpVoicing::loose;
            else return false;
        }
    }
    for (unsigned k = 0; k < 3; ++k) {
        const auto suffix = juce::String(k);
        if (!values(("drive" + suffix).toRawUTF8(), fx.drives[k].values)
            || !boolean(("driveEnabled" + suffix).toRawUTF8(), fx.drives[k].enabled)
            || !preset(("drivePreset" + suffix).toRawUTF8(), fx.drives[k].preset)) return false;
    }
    if (!values("dusk", fx.dusk.values) || !boolean("duskEnabled", fx.dusk.enabled) || !preset("duskPreset", fx.dusk.preset)) return false;
    if (!values("delay", fx.delay.values) || !boolean("delayEnabled", fx.delay.enabled) || !preset("delayPreset", fx.delay.preset)) return false;
    {
        const auto modeValue = chain.getProperty("delayRepeatMode");
        const auto countValue = chain.getProperty("delayRepeatCount");
        if (!modeValue.isVoid() || !countValue.isVoid()) {
            auto mode = fx.delay.repeatMode;
            unsigned count = fx.delay.repeatCount;
            if (!modeValue.isVoid()) {
                const auto text = modeValue.toString();
                if (text == "exact") mode = aion::DelayRepeatMode::exact;
                else if (text == "feedback") mode = aion::DelayRepeatMode::feedback;
                else return false;
            }
            if (!countValue.isVoid()) {
                double number = 0;
                if (!droneInteger(countValue, number) || number < 1 || number > aion::delayMaximumRepeats) return false;
                count = static_cast<unsigned>(number);
            }
            const auto savedPreset = fx.delay.preset;
            if (!aion::setDelayRepeats(fx.delay, mode, count)) return false;
            // setDelayRepeats is an edit helper that clears the preset; a restore
            // must keep the saved preset identity. The final validator still
            // rejects a preset that disagrees with these values.
            fx.delay.preset = savedPreset;
        }
    }
    {
        auto room = [&](const char* name, aion::ReverbRoom& target, bool& present) {
            const auto value = chain.getProperty(name);
            present = false;
            if (value.isVoid()) return true;
            if (!value.isString()) return false;
            const auto text = value.toString().toStdString();
            for (unsigned r = 0; r < aion::reverbRooms.size(); ++r)
                if (std::string_view(text) == aion::reverbRooms[r].name) {
                    target = static_cast<aion::ReverbRoom>(r);
                    present = true;
                    return true;
                }
            return false;
        };
        fx.reverb = aion::ReverbSettings{};
        if (!values("reverb", fx.reverb.values) || !boolean("reverbEnabled", fx.reverb.enabled)
            || !preset("reverbPreset", fx.reverb.preset)) return false;
        bool roomPresent = false;
        aion::ReverbRoom savedRoom = aion::ReverbRoom::studio;
        if (!room("reverbRoom", savedRoom, roomPresent)) return false;
        fx.reverb.engine = aion::ReverbEngine::convolution;
        fx.reverb.machinePreset = 0;
        fx.reverb.plate = aion::plateDefaults();
        if (fx.reverb.preset) {
            if (fx.reverb.preset > aion::reverbPresetNames.size()) return false;
            aion::ReverbSettings expected{};
            if (!aion::applyReverbPreset(expected, fx.reverb.preset)) return false;
            if (fx.reverb.values != expected.values) return false;
            if (roomPresent && savedRoom != expected.room) return false;
            fx.reverb.convolutionPreset = fx.reverb.preset;
            fx.reverb.room = expected.room;
        } else {
            fx.reverb.convolutionPreset = 0;
            fx.reverb.room = roomPresent ? savedRoom : aion::ReverbRoom::studio;
        }
    }
    if (!values("zigZ", fx.zigZ.values) || !boolean("zigZEnabled", fx.zigZ.enabled) || !preset("zigZPreset", fx.zigZ.preset)) return false;
    if (!values("griz", fx.griz.values) || !boolean("grizEnabled", fx.griz.enabled) || !preset("grizPreset", fx.griz.preset)) return false;
    return aion::validDroneFxSettings(fx);
}
void droneSaveChain(juce::ValueTree& drone, const aion::DroneFxSettings& fx) {
    juce::ValueTree chain("Chain");
    chain.setProperty("order", juce::String::fromUTF8(fx.chain.codes.data(), static_cast<int>(fx.chain.size)), nullptr);
    chain.setProperty("eq", droneValuesText(fx.equalizer.values), nullptr);
    chain.setProperty("eqEnabled", fx.equalizer.enabled, nullptr);
    chain.setProperty("eqPreset", static_cast<int>(fx.equalizer.preset), nullptr);
    chain.setProperty("compressor", droneValuesText(fx.compressor.values), nullptr);
    chain.setProperty("compressorEnabled", fx.compressor.enabled, nullptr);
    chain.setProperty("compressorPreset", static_cast<int>(fx.compressor.preset), nullptr);
    chain.setProperty("arp", droneValuesText(fx.arp.values), nullptr);
    chain.setProperty("arpEnabled", fx.arp.enabled, nullptr);
    chain.setProperty("arpPreset", static_cast<int>(fx.arp.preset), nullptr);
    chain.setProperty("arpVoicing", fx.arp.voicing == aion::ArpVoicing::loose ? "loose" : "original", nullptr);
    for (unsigned k = 0; k < 3; ++k) {
        const auto suffix = juce::String(k);
        chain.setProperty(("drive" + suffix).toRawUTF8(), droneValuesText(fx.drives[k].values), nullptr);
        chain.setProperty(("driveEnabled" + suffix).toRawUTF8(), fx.drives[k].enabled, nullptr);
        chain.setProperty(("drivePreset" + suffix).toRawUTF8(), static_cast<int>(fx.drives[k].preset), nullptr);
    }
    chain.setProperty("dusk", droneValuesText(fx.dusk.values), nullptr);
    chain.setProperty("duskEnabled", fx.dusk.enabled, nullptr);
    chain.setProperty("duskPreset", static_cast<int>(fx.dusk.preset), nullptr);
    chain.setProperty("delay", droneValuesText(fx.delay.values), nullptr);
    chain.setProperty("delayEnabled", fx.delay.enabled, nullptr);
    chain.setProperty("delayPreset", static_cast<int>(fx.delay.preset), nullptr);
    chain.setProperty("delayRepeatMode", fx.delay.repeatMode == aion::DelayRepeatMode::exact ? "exact" : "feedback", nullptr);
    chain.setProperty("delayRepeatCount", static_cast<int>(fx.delay.repeatCount), nullptr);
    chain.setProperty("reverb", droneValuesText(fx.reverb.values), nullptr);
    chain.setProperty("reverbEnabled", fx.reverb.enabled, nullptr);
    chain.setProperty("reverbPreset", static_cast<int>(fx.reverb.preset), nullptr);
    {
        const auto& room = aion::reverbRooms[static_cast<unsigned>(fx.reverb.room)];
        chain.setProperty("reverbRoom", juce::String::fromUTF8(
            room.name.data(), static_cast<int>(room.name.size())), nullptr);
    }
    chain.setProperty("zigZ", droneValuesText(fx.zigZ.values), nullptr);
    chain.setProperty("zigZEnabled", fx.zigZ.enabled, nullptr);
    chain.setProperty("zigZPreset", static_cast<int>(fx.zigZ.preset), nullptr);
    chain.setProperty("griz", droneValuesText(fx.griz.values), nullptr);
    chain.setProperty("grizEnabled", fx.griz.enabled, nullptr);
    chain.setProperty("grizPreset", static_cast<int>(fx.griz.preset), nullptr);
    drone.appendChild(chain, nullptr);
}
std::uint32_t droneFxMask(const aion::DroneFxSettings& fx) {
    std::uint32_t mask = 0;
    if (fx.equalizer.enabled) mask |= aion::signalChainLetterBit('Q');
    if (fx.compressor.enabled) mask |= aion::signalChainLetterBit('C');
    if (fx.arp.enabled) mask |= aion::signalChainLetterBit('A');
    if (fx.drives[0].enabled) mask |= aion::signalChainLetterBit('T');
    if (fx.drives[1].enabled) mask |= aion::signalChainLetterBit('O');
    if (fx.drives[2].enabled) mask |= aion::signalChainLetterBit('F');
    if (fx.delay.enabled) mask |= aion::signalChainLetterBit('D');
    if (fx.reverb.enabled) mask |= aion::signalChainLetterBit('B');
    if (fx.dusk.enabled) mask |= aion::signalChainLetterBit('K');
    if (fx.zigZ.enabled) mask |= aion::signalChainLetterBit('Z');
    if (fx.griz.enabled) mask |= aion::signalChainLetterBit('G');
    return mask;
}
} // namespace

void AionProcessor::publishDroneSettings() {
    if(droneSession.soloId< -1||droneSession.soloId>=static_cast<int>(droneSession.count))droneSession.soloId=-1;
    aion::DroneBank::Settings settings{};
    for(unsigned id=0;id<aion::droneCapacity;++id)
        if(id<droneSession.count)settings[id]=droneSession.drones[id].render;
    settings.soloId=droneSession.soloId;
    settings.freeze.valid=droneFreezeFenceValid;
    settings.freeze.detached=droneFreezeFenceDetached;
    settings.freeze.serial=droneFreezeFenceSerial;
    settings.freeze.source=droneFreezeFenceIdentity;
    engine.publishDroneSettings(settings);
}

bool AionProcessor::computeDroneFreezeSourceIdentity(unsigned kind,unsigned track,
    aion::DroneSpectralFreeze::SourceIdentity& out) {
    if(engine.generation()==0||preparedGeneration.load(std::memory_order_acquire)!=engine.generation())return false;
    const double rate=engine.sampleRate();
    if(!std::isfinite(rate)||rate<8000.0||rate>192000.0)return false;
    out=aion::DroneSpectralFreeze::SourceIdentity{};
    out.source=kind==1?aion::DroneSpectralFreeze::SourceKind::sampler
                     :aion::DroneSpectralFreeze::SourceKind::loop;
    out.track=track;
    out.projectEpoch=droneFreezeProjectEpoch;
    out.sampleRate=rate;
    if(kind==0){
        if(track>=aion::LoopBank::trackCount)return false;
        if(latest.generation!=engine.generation()||std::abs(latest.sampleRate-rate)>1e-6)return false;
        out.revision=latest.tracks[track].waveformId;
        out.clearEpoch=latest.tracks[track].clearEpoch;
        return true;
    }
    if(kind==1){
        if(track>=aion::samplerCapacity)return false;
        out.revision=engine.samplerBank().adoptedClipId(track);
        out.clearEpoch=0;
        return true;
    }
    return false;
}

void AionProcessor::cancelDroneFreezePendingLocked() {
    droneFreezePending.reset();
}

void AionProcessor::refreshDroneFreezeFenceLocked() {
    if(droneFreezeRestoreAwaitingPrepare)return;
    if(!droneFreezePending&&!droneSession.freeze.active)return;
    if(droneFreezePending){
        if(droneFreezePending->restore)return;
        aion::DroneSpectralFreeze::SourceIdentity actual;
        if(computeDroneFreezeSourceIdentity(droneFreezePending->desired.sourceKind,
                droneFreezePending->desired.sourceTrack,actual)){
            if(!(actual==droneFreezePending->identity)){
                droneFreezeError="Freeze source changed; capture rejected";
                droneFreezePending.reset();
            }else return;
        }else return;
    }
    unsigned kind=droneSession.freeze.sourceKind,track=droneSession.freeze.sourceTrack;
    if(kind>1||(kind==0&&track>=aion::LoopBank::trackCount)
        ||(kind==1&&track>=aion::samplerCapacity)){kind=0;track=0;}
    aion::DroneSpectralFreeze::SourceIdentity identity;
    if(!computeDroneFreezeSourceIdentity(kind,track,identity))return;
    if(!droneFreezeFenceValid||!(droneFreezeFenceIdentity==identity)){
        droneFreezeFenceIdentity=identity;
        droneFreezeFenceValid=true;
        droneFreezeFenceDetached=false;
        ++droneFreezeFenceSerial;
        if(!droneFreezeFenceSerial)++droneFreezeFenceSerial;
        publishDroneSettings();
    }
}

void AionProcessor::kickDroneFreezeWorker() {
    if(droneFreezeWorkerStopping.load(std::memory_order_acquire))return;
    if(droneFreezeManualWorkerForTest.load(std::memory_order_acquire))return;
    if(droneFreezeWorkerQueued.exchange(true,std::memory_order_acq_rel))return;
    try {
        droneFreezeWorker.addJob([this]{runDroneFreezeWorkerJob();});
    }catch(...){
        droneFreezeWorkerQueued.store(false,std::memory_order_release);
    }
}

void AionProcessor::runDroneFreezeWorkerJob() {
    for(;;){
        engine.droneBank().takeSpectralFreezeWorkerService();
        for(unsigned n=0;n<32;++n)
            if(!engine.droneBank().serviceSpectralFreezeWorkerOnce())break;
        if(!engine.droneBank().spectralFreezeWorkerServiceRequested())break;
    }
    droneFreezeWorkerQueued.store(false,std::memory_order_release);
}

void AionProcessor::scheduleDroneFreezeRestoreLocked() {
    auto& model=droneSession.freeze;
    if(!model.active){
        droneFreezeRestoreAwaitingPrepare=false;
        return;
    }
    const bool validPcm=model.left.size()==aion::DroneSpectralFreeze::frames
        &&(model.mono?model.right.empty():model.right.size()==aion::DroneSpectralFreeze::frames);
    const bool validPitch=aion::validSpectralPitchMap(aion::SpectralPitchMap{
        model.originalPitch,model.scale,model.midiNote});
    const bool validSource=(model.sourceKind==0&&model.sourceTrack<aion::LoopBank::trackCount)
        ||(model.sourceKind==1&&model.sourceTrack<aion::samplerCapacity);
    const double rate=engine.sampleRate();
    if(!validPcm||!validPitch||!validSource||!std::isfinite(rate)
        ||rate<8000.0||rate>192000.0||model.morphMs>4000){
        model.active=false;
        droneFreezeError="Restored freeze capture is not supported by this audio configuration";
        droneFreezeRestoreAwaitingPrepare=false;
        return;
    }
    auto pending=std::make_unique<PendingDroneFreeze>();
    pending->restore=true;
    pending->identity.source=model.sourceKind==1?aion::DroneSpectralFreeze::SourceKind::sampler
        :aion::DroneSpectralFreeze::SourceKind::loop;
    pending->identity.track=model.sourceTrack;
    pending->identity.revision=model.sourceRevision;
    pending->identity.clearEpoch=model.sourceClearEpoch;
    pending->identity.projectEpoch=droneFreezeProjectEpoch;
    pending->identity.sampleRate=rate;
    pending->control.pitch.originalPitch=model.originalPitch;
    pending->control.pitch.scale=model.scale;
    pending->control.pitch.midiNote=model.midiNote;
    pending->control.morphMs=model.morphMs;
    pending->desired=model;
    droneFreezeFenceIdentity=pending->identity;
    droneFreezeFenceValid=true;
    droneFreezeFenceDetached=true;
    ++droneFreezeFenceSerial;
    if(!droneFreezeFenceSerial)++droneFreezeFenceSerial;
    pending->fenceSerial=droneFreezeFenceSerial;
    droneFreezePending=std::move(pending);
    droneFreezeRestoreAwaitingPrepare=false;
    droneFreezeError.clear();
    publishDroneSettings();
    if(!isTimerRunning())startTimer(25);
}

void AionProcessor::afterDroneSessionRestoreLocked() {
    droneFreezePending.reset();
    droneFreezeError.clear();
    droneFreezeRestoreAwaitingPrepare=false;
    ++droneFreezeProjectEpoch;
    if(!droneFreezeProjectEpoch)++droneFreezeProjectEpoch;
    engine.droneBank().requestSpectralFreezeClear();
    droneFreezeFenceValid=false;
    droneFreezeFenceDetached=false;
    droneFreezeFenceIdentity={};
    auto& model=droneSession.freeze;
    const bool validPcm=model.left.size()==aion::DroneSpectralFreeze::frames
        &&(model.mono?model.right.empty():model.right.size()==aion::DroneSpectralFreeze::frames);
    const bool validSource=(model.sourceKind==0&&model.sourceTrack<aion::LoopBank::trackCount)
        ||(model.sourceKind==1&&model.sourceTrack<aion::samplerCapacity);
    const bool validPitch=aion::validSpectralPitchMap(aion::SpectralPitchMap{
        model.originalPitch,model.scale,model.midiNote});
    if(model.active&&(!validPcm||!validSource||!validPitch
        ||!std::isfinite(model.captureRate)||model.captureRate<8000.0||model.captureRate>192000.0
        ||model.morphMs>4000))model.active=false;
    if(model.active){
        const bool prepared=engine.generation()!=0
            &&preparedGeneration.load(std::memory_order_acquire)==engine.generation();
        if(prepared&&std::abs(engine.sampleRate()-model.captureRate)<=1e-6){
            scheduleDroneFreezeRestoreLocked();
        }else{
            droneFreezeRestoreAwaitingPrepare=true;
            publishDroneSettings();
        }
    }else{
        publishDroneSettings();
    }
    if((droneFreezePending||model.active)&&!isTimerRunning())startTimer(25);
}

void AionProcessor::prepareDroneFreezeForPrepareLocked(double sampleRate) {
    if(droneFreezePending){
        if(droneFreezePending->restore){
            droneSession.freeze=std::move(droneFreezePending->desired);
            droneFreezeRestoreAwaitingPrepare=true;
        }
        droneFreezePending.reset();
    }
    ++droneFreezeProjectEpoch;
    if(!droneFreezeProjectEpoch)++droneFreezeProjectEpoch;
    droneFreezeFenceValid=false;
    droneFreezeFenceDetached=false;
    droneFreezeFenceIdentity={};
    auto& model=droneSession.freeze;
    const bool wasRestore=droneFreezeRestoreAwaitingPrepare;
    droneFreezeRestoreAwaitingPrepare=false;
    if(model.active){
        const bool validPcm=model.left.size()==aion::DroneSpectralFreeze::frames
            &&(model.mono?model.right.empty():model.right.size()==aion::DroneSpectralFreeze::frames);
        const bool rateMatches=std::isfinite(model.captureRate)
            &&std::abs(model.captureRate-sampleRate)<=1e-6;
        if(wasRestore&&validPcm&&rateMatches){
            scheduleDroneFreezeRestoreLocked();
        }else{
            model.active=false;
            droneFreezeError=wasRestore&&!rateMatches
                ?"Freeze restore stopped: sample rate changed"
                :"Freeze stopped: audio configuration changed";
            if(!rateMatches){model.left.clear();model.right.clear();model.mono=false;}
        }
    }
    refreshDroneFreezeFenceLocked();
    publishDroneSettings();
    if((droneFreezePending||model.active)&&!isTimerRunning())startTimer(25);
}

bool AionProcessor::startDroneFreezeLocked(const juce::var& request,juce::DynamicObject& result) {
    const auto reject=[&](const char* message){result.setProperty("error",message);return false;};
    if(engine.generation()==0||preparedGeneration.load(std::memory_order_acquire)!=engine.generation())
        return reject("Audio is not ready for spectral freeze");
    const auto sourceValue=request.getProperty("source",{});
    if(!sourceValue.isString())return reject("Expected freeze source 'loop' or 'sampler'");
    const auto sourceText=sourceValue.toString();
    unsigned kind=0;
    if(sourceText=="loop")kind=0;
    else if(sourceText=="sampler")kind=1;
    else return reject("Expected freeze source 'loop' or 'sampler'");
    double trackNumber=0;
    if(!droneInteger(request.getProperty("sourceTrack",{}),trackNumber)||trackNumber<0
        ||(kind==0?trackNumber>=aion::LoopBank::trackCount:trackNumber>=aion::samplerCapacity))
        return reject("Freeze source track is outside the inventory");
    const auto sourceTrack=static_cast<unsigned>(trackNumber);
    double regionNumber=0;
    if(!droneInteger(request.getProperty("regionStart",0),regionNumber)||regionNumber<0
        ||regionNumber>static_cast<double>(0xffffffffu-aion::DroneSpectralFreeze::frames))
        return reject("Invalid freeze region start");
    const auto regionStart=static_cast<std::uint64_t>(regionNumber);
    bool originalPitch=true;
    const auto originalValue=request.getProperty("originalPitch",{});
    if(!originalValue.isVoid()&&!droneBoolean(originalValue,originalPitch))
        return reject("Expected originalPitch boolean");
    unsigned scale=0;
    const auto scaleValue=request.getProperty("scale",{});
    if(!scaleValue.isVoid()){
        double n=0;
        if(!droneInteger(scaleValue,n)||n<0||n>=static_cast<double>(aion::droneScaleTableCount))
            return reject("Freeze scale is outside the tuning table");
        scale=static_cast<unsigned>(n);
    }
    double midiNote=60.0;
    const auto midiValue=request.getProperty("midiNote",{});
    if(!midiValue.isVoid()&&(!droneNumber(midiValue,midiNote)||midiNote<0.0||midiNote>127.0))
        return reject("Invalid freeze midiNote");
    double morphNumber=0;
    if(!droneInteger(request.getProperty("morphMs",0),morphNumber)||morphNumber<0||morphNumber>4000)
        return reject("Invalid freeze morph duration");
    const auto morphMs=static_cast<unsigned>(morphNumber);
    aion::DroneSpectralFreeze::CaptureControl control{};
    control.pitch.originalPitch=originalPitch;
    control.pitch.scale=scale;
    control.pitch.midiNote=midiNote;
    control.morphMs=morphMs;
    if(!aion::validSpectralPitchMap(control.pitch))return reject("Invalid freeze pitch map");
    aion::DroneSpectralFreeze::SourceIdentity identity;
    if(!computeDroneFreezeSourceIdentity(kind,sourceTrack,identity))
        return reject("Audio state is not ready for spectral freeze");
    if(!identity.revision)return reject("Freeze source is empty");
    DroneFreezeModel desired{};
    desired.active=true;
    desired.originalPitch=originalPitch;
    desired.scale=scale;
    desired.midiNote=midiNote;
    desired.morphMs=morphMs;
    desired.sourceKind=kind;
    desired.sourceTrack=sourceTrack;
    desired.regionStart=regionStart;
    desired.sourceRevision=identity.revision;
    desired.sourceClearEpoch=identity.clearEpoch;
    desired.captureRate=identity.sampleRate;
    bool loopCapture=false;
    if(kind==0){
        const auto& view=latest.tracks[sourceTrack];
        if(view.waveformId==0)return reject("Freeze source loop is empty");
        if(view.state!=aion::LoopState::stopped&&view.state!=aion::LoopState::playing
            &&view.state!=aion::LoopState::stopping)
            return reject("Freeze source loop is busy");
        if(view.length==0||static_cast<std::uint64_t>(view.length)
            <regionStart+aion::DroneSpectralFreeze::frames)
            return reject("Freeze region is outside the source loop");
        loopCapture=true;
    }else{
        auto& bank=engine.samplerBank();
        const auto adopted=bank.adoptedClipId(sourceTrack);
        if(!adopted)return reject("Freeze source sampler has no adopted clip");
        std::uint32_t frames=0;
        double clipRate=0;
        std::uint64_t infoClipId=0;
        if(!bank.adoptedClipInfo(sourceTrack,frames,clipRate,infoClipId)
            ||infoClipId!=adopted
            ||static_cast<std::uint64_t>(frames)<regionStart+aion::DroneSpectralFreeze::frames)
            return reject("Freeze region is outside the source sampler clip");
        if(std::abs(clipRate-identity.sampleRate)>1e-6)
            return reject("Freeze source sampler rate does not match audio");
        bool mono=false;
        std::vector<float> left,right;
        if(!bank.copyAdoptedRegion(sourceTrack,identity.revision,regionStart,
                aion::DroneSpectralFreeze::frames,left,right,mono,clipRate)
            ||std::abs(clipRate-identity.sampleRate)>1e-6)
            return reject("Freeze source sampler region could not be copied");
        desired.mono=mono;
        desired.left=std::move(left);
        desired.right=std::move(right);
        if(desired.left.size()!=aion::DroneSpectralFreeze::frames
            ||(!desired.mono&&desired.right.size()!=aion::DroneSpectralFreeze::frames))
            return reject("Invalid freeze capture size");
    }
    auto pending=std::make_unique<PendingDroneFreeze>();
    pending->identity=identity;
    pending->control=control;
    pending->desired=std::move(desired);
    if(loopCapture){
        const auto requestId=++droneFreezeRequestCounter;
        if(!requestId||requestId>static_cast<std::uint64_t>(0xffffffffu))
            return reject("Freeze capture request IDs are exhausted");
        if(!engine.requestLoopFreezeRegion(static_cast<std::uint32_t>(requestId),sourceTrack,
                identity.revision,identity.clearEpoch,regionStart,aion::DroneSpectralFreeze::frames))
            return reject("A loop freeze capture is already in progress");
        pending->waitingLoopResult=true;
        pending->loopRequestId=static_cast<std::uint32_t>(requestId);
    }
    droneFreezeFenceIdentity=identity;
    droneFreezeFenceValid=true;
    droneFreezeFenceDetached=false;
    ++droneFreezeFenceSerial;
    if(!droneFreezeFenceSerial)++droneFreezeFenceSerial;
    pending->fenceSerial=droneFreezeFenceSerial;
    droneFreezePending=std::move(pending);
    droneFreezeError.clear();
    publishDroneSettings();
    if(!isTimerRunning())startTimer(25);
    result.setProperty("queued",true);
    result.setProperty("pending",true);
    result.setProperty("source",sourceText);
    result.setProperty("sourceTrack",static_cast<int>(sourceTrack));
    result.setProperty("regionStart",static_cast<juce::int64>(regionStart));
    result.setProperty("originalPitch",originalPitch);
    result.setProperty("scale",static_cast<int>(scale));
    result.setProperty("midiNote",midiNote);
    result.setProperty("morphMs",static_cast<int>(morphMs));
    return true;
}

bool AionProcessor::stopDroneFreezeLocked(juce::DynamicObject& result,bool clearModel) {
    engine.droneBank().requestSpectralFreezeClear();
    droneFreezePending.reset();
    droneFreezeRestoreAwaitingPrepare=false;
    droneFreezeError.clear();
    droneFreezeFenceDetached=false;
    if(clearModel){
        droneSession.freeze=DroneFreezeModel{};
        droneFreezeFenceValid=false;
        droneFreezeFenceIdentity={};
        refreshDroneFreezeFenceLocked();
        publishDroneSettings();
    }else{
        droneSession.freeze.active=false;
    }
    result.setProperty("active",false);
    result.setProperty("pending",false);
    if(!isTimerRunning())startTimer(25);
    return true;
}

void AionProcessor::serviceDroneFreezeLocked() {
    auto& bank=engine.droneBank();
    // Terminal outcomes are matched strictly to the pending pin token. Earlier
    // captures that were superseded, stopped, cleared or failed can keep
    // settling asynchronously without disturbing the current pending capture.
    const auto drainOutcomes=[&]{
        aion::DroneBank::SpectralFreezeOutcome outcome{};
        while(bank.popSpectralFreezeOutcome(outcome)){
            if(!droneFreezePending||droneFreezePending->fenceSerial!=outcome.token)continue;
            auto& pending=*droneFreezePending;
            if(outcome.kind==aion::DroneBank::SpectralFreezeOutcomeKind::installed){
                droneSession.freeze=std::move(pending.desired);
                droneSession.freeze.active=true;
                droneFreezeError.clear();
                droneFreezePending.reset();
            }else{
                droneFreezeError=outcome.kind==aion::DroneBank::SpectralFreezeOutcomeKind::failed
                    ?"Freeze preparation failed (silent or unsupported capture)"
                    :"Freeze capture was rejected (stale source or full queue)";
                if(pending.restore)droneSession.freeze.active=false;
                droneFreezePending.reset();
            }
        }
    };
    aion::LoopBank::FreezeRegionResult loopResult;
    while(engine.popLoopFreezeRegion(loopResult)){
        if(droneFreezePending&&droneFreezePending->waitingLoopResult
            &&droneFreezePending->loopRequestId==loopResult.requestId){
            auto& pending=*droneFreezePending;
            pending.waitingLoopResult=false;
            if(loopResult.status!=aion::LoopBank::FreezeRegionStatus::accepted){
                switch(loopResult.status){
                    case aion::LoopBank::FreezeRegionStatus::stale:
                        droneFreezeError="Freeze loop source changed; capture rejected";break;
                    case aion::LoopBank::FreezeRegionStatus::empty:
                        droneFreezeError="Freeze loop source is empty";break;
                    case aion::LoopBank::FreezeRegionStatus::busy:
                        droneFreezeError="Freeze loop source is busy";break;
                    case aion::LoopBank::FreezeRegionStatus::outOfMemory:
                        droneFreezeError="Freeze loop capture ran out of memory";break;
                    case aion::LoopBank::FreezeRegionStatus::cancelled:
                        droneFreezeError="Freeze loop capture was cancelled";break;
                    default:
                        droneFreezeError="Freeze loop region is invalid";break;
                }
                droneFreezePending.reset();
            }else if(loopResult.generation!=engine.generation()
                ||loopResult.track!=pending.desired.sourceTrack
                ||loopResult.waveformId!=pending.identity.revision
                ||loopResult.clearEpoch!=pending.identity.clearEpoch
                ||loopResult.frames!=aion::DroneSpectralFreeze::frames
                ||loopResult.left.size()!=aion::DroneSpectralFreeze::frames
                ||(loopResult.sourceChannels>1
                    &&loopResult.right.size()!=aion::DroneSpectralFreeze::frames)){
                droneFreezeError="Freeze loop capture changed before completion";
                droneFreezePending.reset();
            }else{
                pending.desired.left=std::move(loopResult.left);
                pending.desired.mono=loopResult.sourceChannels<=1;
                if(pending.desired.mono)pending.desired.right.clear();
                else pending.desired.right=std::move(loopResult.right);
            }
        }
    }
    drainOutcomes();
    refreshDroneFreezeFenceLocked();
    if(droneFreezePending){
        auto& pending=*droneFreezePending;
        if(!pending.pinQueued){
            const bool dataReady=pending.desired.left.size()==aion::DroneSpectralFreeze::frames
                &&(pending.desired.mono?pending.desired.right.empty()
                    :pending.desired.right.size()==aion::DroneSpectralFreeze::frames);
            if(!pending.waitingLoopResult&&dataReady
                &&bank.spectralFreezeFenceApplied()==pending.fenceSerial){
                const std::span<const float> left(pending.desired.left.data(),pending.desired.left.size());
                std::span<const float> right;
                if(!pending.desired.mono)
                    right=std::span<const float>(pending.desired.right.data(),pending.desired.right.size());
                if(!bank.pinSpectralFreeze(pending.identity,pending.desired.regionStart,
                        left,right,pending.control,pending.fenceSerial)){
                    droneFreezeError="Freeze capture could not be queued";
                    if(pending.restore)droneSession.freeze.active=false;
                    droneFreezePending.reset();
                }else{
                    pending.pinQueued=true;
                    if(droneFreezeAfterPinHookForTest){
                        auto hook=std::move(droneFreezeAfterPinHookForTest);
                        droneFreezeAfterPinHookForTest=nullptr;
                        hook();
                    }
                    drainOutcomes();
                }
            }
        }
    }
    if(droneFreezePending
        &&bank.spectralFreezeOutcomeLostToken()==droneFreezePending->fenceSerial){
        droneFreezeError="Freeze capture outcome was lost";
        if(droneFreezePending->restore)droneSession.freeze.active=false;
        droneFreezePending.reset();
    }
    if(bank.spectralFreezeWorkerServiceRequested())kickDroneFreezeWorker();
    if((droneFreezePending||droneSession.freeze.active||bank.spectralFreezeActive()
        ||bank.spectralFreezePending()||bank.spectralFreezeFading())&&!isTimerRunning())
        startTimer(25);
}

void AionProcessor::droneFreezeStatusValue(juce::DynamicObject& result) {
    auto& bank=engine.droneBank();
    result.setProperty("modelActive",droneSession.freeze.active);
    result.setProperty("active",bank.spectralFreezeActive());
    result.setProperty("pending",droneFreezePending!=nullptr||bank.spectralFreezePending());
    result.setProperty("fading",bank.spectralFreezeFading());
    result.setProperty("morphing",bank.spectralFreezeMorphing());
    result.setProperty("morphRemaining",static_cast<int>(bank.spectralFreezeMorphRemaining()));
    result.setProperty("failed",bank.spectralFreezeFailed());
    result.setProperty("installations",static_cast<juce::int64>(bank.spectralFreezeInstallations()));
    result.setProperty("adoptedFrame",static_cast<juce::int64>(bank.spectralFreezeAdoptedFrame()));
    result.setProperty("rejected",static_cast<juce::int64>(bank.spectralFreezeRejectedTotal()));
    result.setProperty("failedCount",static_cast<juce::int64>(bank.spectralFreezeFailedTotal()));
    result.setProperty("fenceSerial",static_cast<juce::int64>(droneFreezeFenceSerial));
    result.setProperty("fenceApplied",static_cast<juce::int64>(bank.spectralFreezeFenceApplied()));
    result.setProperty("error",droneFreezeError);
    result.setProperty("closed",false);
}

void AionProcessor::serviceDroneFxReplacements() {
    // Message owner, already under midiSettingsMutex. Commit only after the
    // audio owner adopted the prepared D ring / B Reverb graph; the old storage
    // is destroyed by commitDelayReplacement/commitReverbReplacement here.
    bool committed=false;
    for(unsigned id=0;id<droneSession.count;++id){
        auto& pending=pendingDroneFx[id];
        if(!pending.active){continue;}
        auto& bank=engine.droneBank();
        const bool delayReady=!pending.waitingDelay||bank.delayReplacementState(id)==3;
        const bool reverbReady=!pending.waitingReverb||bank.reverbReplacementState(id)==3;
        if(!delayReady||!reverbReady)continue;
        if(pending.waitingDelay){
            aion::DelaySettings adopted;
            if(!bank.commitDelayReplacement(id,adopted))continue;
            pending.desired.delay=adopted;
        }
        if(pending.waitingReverb){
            aion::ReverbSettings adopted;
            if(!bank.commitReverbReplacement(id,adopted))continue;
            pending.desired.reverb=adopted;
        }
        auto next=pending.desired;
        next.revision=++droneSession.chainRevision;
        auto& model=droneSession.drones[id];
        model.render.fx=next;
        model.signalChain=juce::String::fromUTF8(next.chain.codes.data(),static_cast<int>(next.chain.size));
        model.fxStateMask=static_cast<int>(droneFxMask(next));
        if(pending.waitingDelay)droneDelayRestoreRefused&=~(1u<<id);
        if(pending.waitingReverb)droneReverbRestoreRefused&=~(1u<<id);
        pending={};
        publishDroneSettings();
        committed=true;
    }
    // Restore reconciliation is driven by the commit completion: the bounded
    // candidate budget just became free, so promote the next saved exact D/B
    // through the same stage/adopt/commit path without a user chainSet.
    if(committed)(void)prepareDeferredDroneFx();
    bool anyPending=false;
    for(const auto& pending:pendingDroneFx)anyPending|=pending.active;
    for(const auto& deferred:deferredDroneFx)anyPending|=deferred.active;
    droneFxServicePending.store(anyPending,std::memory_order_release);
}

bool AionProcessor::prepareDeferredDroneFx() {
    // Message owner, already under midiSettingsMutex. Keep one pending restored
    // drone at a time so every saved D/B replacement adopts in a deterministic
    // order even though one drone may need both components together.
    for(const auto& pending:pendingDroneFx)if(pending.active)return false;
    auto& bank=engine.droneBank();
    for(unsigned id=0;id<aion::droneCapacity;++id){
        auto& deferred=deferredDroneFx[id];
        if(!deferred.active)continue;
        if(id>=droneSession.count||id>=pendingDroneFx.size()){
            // Keep the honest refused state instead of retrying on every tick.
            deferred.active=false;
            continue;
        }
        bool delayWait=false,reverbWait=false;
        if(deferred.delay){
            if(!bank.stageDelayReplacement(id,deferred.desired.delay)){
                deferred.active=false;
                continue;
            }
            delayWait=true;
        }
        if(deferred.reverb){
            if(!bank.stageReverbReplacement(id,deferred.desired.reverb)){
                if(delayWait)bank.discardDelayReplacement(id);
                deferred.active=false;
                continue;
            }
            reverbWait=true;
        }
        if((delayWait&&!bank.activateDelayReplacement(id))
            ||(reverbWait&&!bank.activateReverbReplacement(id))){
            if(delayWait)bank.discardDelayReplacement(id);
            if(reverbWait)bank.discardReverbReplacement(id);
            deferred.active=false;
            continue;
        }
        pendingDroneFx[id].active=true;
        pendingDroneFx[id].desired=deferred.desired;
        pendingDroneFx[id].waitingDelay=delayWait;
        pendingDroneFx[id].waitingReverb=reverbWait;
        deferred={};
        droneFxServicePending.store(true,std::memory_order_release);
        return true;
    }
    return false;
}

void AionProcessor::discardDroneFxReplacements() {
    engine.droneBank().discardDelayReplacements();
    engine.droneBank().discardReverbReplacements();
    for(auto& pending:pendingDroneFx)pending={};
    for(auto& deferred:deferredDroneFx)deferred={};
    // The saved D/B/A intent is gone with the candidates, so its refusal status
    // must not outlive it (a reload re-reconciles the restored state).
    droneDelayRestoreRefused=0;
    droneReverbRestoreRefused=0;
    droneArpRestoreRefused=0;
    droneFxServicePending.store(false,std::memory_order_release);
}

static bool droneFxFromFactoryFullPreset(std::string_view name,aion::DroneFxSettings& out){
    using namespace aion;
    DroneFxSettings next{};
    if(const auto* musical=musicalPresetSettings(name)){
        next.chain=musicalPresetOrder(name,MusicalPresetTarget::drone);
        if(!next.chain.size)return false;
        next.equalizer=musical->equalizer;next.compressor=musical->compressor;next.arp=musical->arp;next.arp.enabled=false;
        next.drives=musical->drives;next.delay=musical->delay;next.reverb=musical->reverb;
        next.reverb.engine=ReverbEngine::convolution;next.dusk=musical->dusk;next.zigZ=musical->zigZ;next.griz=musical->griz;
    }else{
        const FullPresetCompileInput input{120.0,1u,ArpVoicing::original};
        const auto compiled=compileFullPreset(name,input);
        if(compiled.status!=FullPresetStatus::ready||compiled.settings.arp.enabled)return false;
        if(compiled.settings.reverb.enabled&&compiled.settings.reverb.engine!=ReverbEngine::convolution)return false;
        SignalChain filtered{};filtered.codes={};filtered.size=0;
        for(const char code:compiled.settings.chain.text())
            if(std::string_view("QCTFODBKZG").find(code)!=std::string_view::npos&&filtered.size<filtered.codes.size())
                filtered.codes[filtered.size++]=code;
        next.chain=filtered;
        next.equalizer=compiled.settings.eq;next.compressor=compiled.settings.compressor;
        next.drives=compiled.settings.drives;next.delay=compiled.settings.delay;
        next.reverb=compiled.settings.reverb;next.reverb.engine=ReverbEngine::convolution;
        next.dusk=compiled.settings.dusk;next.zigZ=compiled.settings.zigZ;next.griz=compiled.settings.griz;
        next.arp=ArpSettings{};next.arp.enabled=false;
    }
    if(!next.chain.contains('Q'))next.equalizer.enabled=false;
    if(!next.chain.contains('C'))next.compressor.enabled=false;
    if(!next.chain.contains('D'))next.delay.enabled=false;
    if(!next.chain.contains('B'))next.reverb.enabled=false;
    if(!next.chain.contains('K'))next.dusk.enabled=false;
    if(!next.chain.contains('Z'))next.zigZ.enabled=false;
    if(!next.chain.contains('G'))next.griz.enabled=false;
    for(unsigned i=0;i<3;++i)if(!next.chain.contains(driveCodes[i]))next.drives[i].enabled=false;
    next.revision=0;
    if(!validDroneFxSettings(next))return false;
    out=next;return true;
}
void AionProcessor::droneSnapshot(juce::DynamicObject& result) {
    std::lock_guard guard(midiSettingsMutex);
    serviceDroneFxReplacements();
    serviceDroneFreezeLocked();
    result.setProperty("droneCount",static_cast<int>(droneSession.count));
    result.setProperty("droneSoloId",droneSession.soloId);
    result.setProperty("dronePresets",droneFactoryPresetCatalogValue());
    {
        if(droneFullPresetCatalogJson.isVoid()){
            juce::Array<juce::var> fullPresets;
            for(std::size_t i=0;i<aion::fullPresetCount();++i){
                const auto& record=aion::fullPresetAt(i);
                aion::DroneFxSettings adapted{};
                const bool available=droneFxFromFactoryFullPreset(record.name,adapted);
                auto* entry=new juce::DynamicObject();
                entry->setProperty("name",juce::String::fromUTF8(record.name.data(),static_cast<int>(record.name.size())));
                entry->setProperty("group",juce::String::fromUTF8(aion::fullPresetGroup(record.name).data(),
                    static_cast<int>(aion::fullPresetGroup(record.name).size())));
                entry->setProperty("available",available);
                entry->setProperty("status",available?"ready":"needsDecision");
                entry->setProperty("reason",available?"curated/factory preset adapted to drone-supported effects"
                    :"Preset needs effects or parameters unavailable on drones");
                fullPresets.add(juce::var(entry));
            }
            droneFullPresetCatalogJson=juce::var(fullPresets);
        }
        result.setProperty("droneFullPresets",droneFullPresetCatalogJson);
    }
    result.setProperty("droneUserPresetRevision",static_cast<juce::int64>(droneSession.userPresetRevision));
    juce::Array<juce::var> userPresets;
    for(std::size_t i=0;i<droneSession.synthPresets.count;++i){
        const auto& preset=droneSession.synthPresets.presets[i];
        auto* entry=new juce::DynamicObject();
        entry->setProperty("id",static_cast<juce::int64>(preset.id));
        entry->setProperty("name",juce::String::fromUTF8(preset.name.data(),static_cast<int>(preset.name.size())));
        constexpr int maximumDroneModel=static_cast<int>(aion::DroneSynthModel::natural);
        const float storedModel=preset.values.size()>26?preset.values[26]:0.0f;
        entry->setProperty("model",std::isfinite(storedModel)&&storedModel>=0.0f
            &&storedModel<=static_cast<float>(maximumDroneModel)
            ?static_cast<int>(storedModel):0);
        userPresets.add(juce::var(entry));
    }
    result.setProperty("droneUserPresets",userPresets);
    juce::Array<juce::var> paramRevisions;
    juce::Array<juce::var> list;
    for(unsigned id=0;id<droneSession.count;++id){
        const auto& model=droneSession.drones[id];
        const auto& settings=model.render;
        paramRevisions.add(static_cast<juce::int64>(model.paramRevision));
        auto* entry=new juce::DynamicObject();
        entry->setProperty("id",static_cast<int>(id));
        entry->setProperty("name",model.name);
        entry->setProperty("synthPreset",model.synthPreset);
        entry->setProperty("model",static_cast<int>(settings.model));
        entry->setProperty("playing",settings.playing);
        static const char* const stageNames[]={"stopped","armed","playing","stopping"};
        const unsigned stage=engine.droneBank().stage(id);
        entry->setProperty("stage",static_cast<int>(stage));
        entry->setProperty("state",stageNames[stage<4?stage:0]);
        entry->setProperty("muted",settings.muted);
        entry->setProperty("stepsCount",static_cast<int>(settings.stepsCount));
        entry->setProperty("scale",static_cast<int>(settings.scale));
        entry->setProperty("signalChain",model.signalChain);
        entry->setProperty("fxMask",model.fxStateMask);
        entry->setProperty("chain",droneChainValue(settings.fx));
        entry->setProperty("delayRestoreRefused",id<32&&((droneDelayRestoreRefused>>id)&1u)!=0);
        entry->setProperty("delayPending",pendingDroneFx[id].active&&pendingDroneFx[id].waitingDelay);
        entry->setProperty("reverbRestoreRefused",id<32&&((droneReverbRestoreRefused>>id)&1u)!=0);
        entry->setProperty("reverbPending",pendingDroneFx[id].active&&pendingDroneFx[id].waitingReverb);
        entry->setProperty("arpRestoreRefused",id<32&&((droneArpRestoreRefused>>id)&1u)!=0);
        entry->setProperty("midiEnabled",model.midiEnabled);
        entry->setProperty("solo",droneSession.soloId==static_cast<int>(id));
        if(id==0){
            auto* freeze=new juce::DynamicObject();
            const auto& f=droneSession.freeze;
            freeze->setProperty("active",f.active);
            freeze->setProperty("originalPitch",f.originalPitch);
            freeze->setProperty("scale",static_cast<int>(f.scale));
            freeze->setProperty("midiNote",f.midiNote);
            freeze->setProperty("morphMs",static_cast<int>(f.morphMs));
            freeze->setProperty("source",f.sourceKind==1?"sampler":"loop");
            freeze->setProperty("sourceTrack",static_cast<int>(f.sourceTrack));
            freeze->setProperty("regionStart",static_cast<juce::int64>(f.regionStart));
            freeze->setProperty("mono",f.mono);
            entry->setProperty("freeze",juce::var(freeze));
        }
        auto* params=new juce::DynamicObject();
        for(unsigned p=0;p<aion::droneParamCount;++p)
            params->setProperty(droneParamNames[p],droneParamValue(settings,p));
        entry->setProperty("params",juce::var(params));
        juce::Array<juce::var> steps,gates,vels;
        for(unsigned i=0;i<aion::droneStepCapacity;++i){
            steps.add(settings.steps[i]);gates.add(settings.gates[i]);vels.add(settings.vels[i]);
        }
        entry->setProperty("steps",steps);entry->setProperty("gates",gates);entry->setProperty("vels",vels);
        list.add(juce::var(entry));
    }
    result.setProperty("drones",list);
    result.setProperty("droneParamRevisions",paramRevisions);
    {
        auto* status=new juce::DynamicObject();
        droneFreezeStatusValue(*status);
        result.setProperty("droneFreezeStatus",juce::var(status));
    }
}

bool AionProcessor::droneRequest(const juce::var& request,juce::DynamicObject& result) {
    const auto action=request.getProperty("action","get").toString();
    if(action=="get"||action=="status"){droneSnapshot(result);return true;}
    if(action=="freezeStatus"){
        std::lock_guard guard(midiSettingsMutex);
        serviceDroneFxReplacements();
        serviceDroneFreezeLocked();
        auto* status=new juce::DynamicObject();
        droneFreezeStatusValue(*status);
        result.setProperty("droneFreezeStatus",juce::var(status));
        return true;
    }
    const auto validateCommandFence=[&]()->bool {
        const auto generation=request.getProperty("generation",{});
        if(!(generation.isInt()||generation.isInt64())
            ||static_cast<juce::int64>(generation)!=static_cast<juce::int64>(engine.generation())
            ||engine.generation()==0){
            result.setProperty("error","Audio generation changed; refresh state before retrying");return false;
        }
        const auto expiration=request.getProperty("expiresAt",{});
        const auto now=static_cast<double>(juce::Time::currentTimeMillis());
        if(!(expiration.isInt()||expiration.isInt64()||expiration.isDouble())
            ||!std::isfinite(static_cast<double>(expiration))
            ||static_cast<double>(expiration)<now||static_cast<double>(expiration)>now+5000.0){
            result.setProperty("error","Command expired; refresh state before retrying");return false;
        }
        return true;
    };
    if(action=="export"){
        if(!validateCommandFence())return false;
        const auto filename=request.getProperty("filename",{});
        const auto name=filename.toString();
        if(!filename.isString()||name.length()>4096||!name.endsWith(".wav")
            ||!name.dropLastCharacters(4).containsOnly("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")
            ||name.length()<=4){
            result.setProperty("error","Invalid WAV filename");return false;
        }
        const auto exportIdValue=request.getProperty("id",0);
        if(!exportIdValue.isInt()){result.setProperty("error","Expected integer drone id");return false;}
        const int exportId=static_cast<int>(exportIdValue);
        std::lock_guard exportGuard(midiSettingsMutex);
        serviceDroneFxReplacements();
        if(exportId<0||exportId>=static_cast<int>(droneSession.count)){
            result.setProperty("error","Drone id outside the current inventory");return false;
        }
        const auto id=static_cast<unsigned>(exportId);
        if(pendingDroneFx[id].active){
            result.setProperty("error",pendingDroneFx[id].waitingReverb&&!pendingDroneFx[id].waitingDelay
                ?"Wait for the drone reverb replacement":"Wait for the drone delay replacement");return false;
        }
        if(exportBusy){
            result.setProperty("exportBusy",true);
            result.setProperty("error","A WAV export is already in progress");return false;
        }
        if(reaperExportBusy)return [&]{result.setProperty("error","A REAPER export is in progress");return false;}();
        if(loadBusy||loadWorkerState.load(std::memory_order_acquire)!=0){
            result.setProperty("error","A WAV load is in progress; wait and retry");return false;
        }
        if(latest.generation==0||latest.generation!=engine.generation()
            ||preparedGeneration.load(std::memory_order_acquire)!=latest.generation
            ||!(latest.sampleRate>0)||!std::isfinite(latest.sampleRate)){
            result.setProperty("error","Drone WAV export unavailable: audio is not ready");return false;
        }
        const double bpm=latest.sync.settings.bpm;
        const double seconds=latest.sync.loopSeconds+3.0;
        const double frameCount=seconds*latest.sampleRate;
        if(!std::isfinite(bpm)||bpm<10.0||bpm>999.0||!std::isfinite(seconds)
            ||seconds<=0||!std::isfinite(frameCount)||frameCount<1
            ||frameCount>static_cast<double>(maxDroneExportFrames)){
            result.setProperty("error","Drone WAV export is too long; reduce session bars or tempo");
            return false;
        }
        auto job=std::make_shared<DroneExportJob>();
        job->frames=static_cast<std::uint64_t>(std::llround(frameCount));
        job->sampleRate=latest.sampleRate;job->generation=engine.generation();job->droneId=exportId;
        if(id==0&&droneSession.freeze.active
            &&droneSession.freeze.left.size()==aion::DroneSpectralFreeze::frames
            &&(droneSession.freeze.mono?droneSession.freeze.right.empty()
                :droneSession.freeze.right.size()==aion::DroneSpectralFreeze::frames)){
            job->freeze=true;
            job->freezeControl.pitch.originalPitch=droneSession.freeze.originalPitch;
            job->freezeControl.pitch.scale=droneSession.freeze.scale;
            job->freezeControl.pitch.midiNote=droneSession.freeze.midiNote;
            job->freezeControl.morphMs=droneSession.freeze.morphMs;
            job->freezeLeft=droneSession.freeze.left;
            job->freezeRight=droneSession.freeze.right;
        }
        const auto source=droneSession.drones[id].render;
        auto cancel=std::make_shared<std::atomic<bool>>(false);
        ++exportSequence;exportFilename=name;exportGeneration=engine.generation();exportAbandoned=false;
        exportOwner=WavExportOwner::drone;exportDryPath.clear();exportWetPath.clear();
        exportBusy=exportEncoding=true;exportStatus="Preparing WAV";
        droneExportJob=job;droneExportCancel=cancel;droneExportPreparing=true;
        try {
            droneExportWriter.addJob([this,job,source,id,rate=latest.sampleRate,bpm,cancel]{
                runDroneExportJob(job,source,id,rate,bpm,cancel);
            });
        }catch(...){
            droneExportJob.reset();droneExportCancel.reset();droneExportPreparing=false;
            exportEncoding=false;exportBusy=false;exportOwner=WavExportOwner::none;
            exportDryPath.clear();exportWetPath.clear();
            exportStatus="WAV export failed: could not start the export worker";
            result.setProperty("error",exportStatus);return false;
        }
        startTimer(25);
        return true;
    }
    if(action=="userPresetList"){
        std::lock_guard guard(midiSettingsMutex);
        result.setProperty("presets",droneUserSynthPresetListValue(droneSession.synthPresets));
        result.setProperty("libraryRevision",static_cast<juce::int64>(droneSession.userPresetRevision));
        return true;
    }
    if(action=="userPresetDelete"){
        if(!validateCommandFence())return false;
        std::lock_guard guard(midiSettingsMutex);
        const auto expectedLibrary=request.getProperty("expectedLibraryRevision",{});
        if(expectedLibrary.isVoid()||!(expectedLibrary.isInt()||expectedLibrary.isInt64())
            ||static_cast<juce::int64>(expectedLibrary)<0){
            result.setProperty("error","Expected user preset revision");return false;
        }
        if(static_cast<juce::int64>(expectedLibrary)!=static_cast<juce::int64>(droneSession.userPresetRevision)){
            result.setProperty("error","User presets changed; refresh state before retrying");return false;
        }
        const auto presetIdValue=request.getProperty("presetId",{});
        if(!(presetIdValue.isInt()||presetIdValue.isInt64())){
            result.setProperty("error","Expected user preset ID");return false;
        }
        const auto presetId=static_cast<juce::int64>(presetIdValue);
        if(presetId<1||presetId>0xfffffffeLL){
            result.setProperty("error","Invalid user preset ID");return false;
        }
        std::size_t index=droneSession.synthPresets.count;
        for(std::size_t i=0;i<droneSession.synthPresets.count;++i)
            if(droneSession.synthPresets.presets[i].id==static_cast<std::uint32_t>(presetId)){index=i;break;}
        if(index>=droneSession.synthPresets.count){
            result.setProperty("error","Unknown user preset");return false;
        }
        for(std::size_t i=index+1;i<droneSession.synthPresets.count;++i)
            droneSession.synthPresets.presets[i-1]=std::move(droneSession.synthPresets.presets[i]);
        droneSession.synthPresets.presets[droneSession.synthPresets.count-1]=DroneSynthPresetModel{};
        --droneSession.synthPresets.count;
        droneSession.userPresetRevision=++droneSession.paramRevision;
        result.setProperty("presetId",static_cast<juce::int64>(presetId));
        result.setProperty("libraryRevision",static_cast<juce::int64>(droneSession.userPresetRevision));
        return true;
    }
    if(action=="userPresetRename"){
        if(!validateCommandFence())return false;
        std::lock_guard guard(midiSettingsMutex);
        const auto expectedLibrary=request.getProperty("expectedLibraryRevision",{});
        if(expectedLibrary.isVoid()||!(expectedLibrary.isInt()||expectedLibrary.isInt64())
            ||static_cast<juce::int64>(expectedLibrary)<0){
            result.setProperty("error","Expected user preset revision");return false;
        }
        if(static_cast<juce::int64>(expectedLibrary)!=static_cast<juce::int64>(droneSession.userPresetRevision)){
            result.setProperty("error","User presets changed; refresh state before retrying");return false;
        }
        const auto presetIdValue=request.getProperty("presetId",{});
        if(!(presetIdValue.isInt()||presetIdValue.isInt64())){
            result.setProperty("error","Expected user preset ID");return false;
        }
        const auto presetId=static_cast<juce::int64>(presetIdValue);
        if(presetId<1||presetId>0xfffffffeLL){
            result.setProperty("error","Invalid user preset ID");return false;
        }
        std::size_t index=droneSession.synthPresets.count;
        for(std::size_t i=0;i<droneSession.synthPresets.count;++i)
            if(droneSession.synthPresets.presets[i].id==static_cast<std::uint32_t>(presetId)){index=i;break;}
        if(index>=droneSession.synthPresets.count){
            result.setProperty("error","Unknown user preset");return false;
        }
        const auto nameValue=request.getProperty("name",{});
        if(!nameValue.isString()){result.setProperty("error","Expected user drone preset name");return false;}
        const auto utf8=nameValue.toString().toStdString();
        if(!aion::validInputFxPresetName(utf8)||utf8.size()>droneSynthPresetNameBytes){
            result.setProperty("error","Invalid user drone preset name");return false;
        }
        auto& preset=droneSession.synthPresets.presets[index];
        if(preset.name==utf8){
            // Confirming the current name is a safe no-op like the existing
            // chain/input preset rename: keep IDs, labels, sound state and
            // revisions exactly unchanged. This also lets a loaded legacy
            // factory-colliding preset keep its remembered name; changing to
            // any factory name below is still rejected.
            result.setProperty("preset",droneUserSynthPresetValue(preset));
            result.setProperty("presetId",static_cast<juce::int64>(presetId));
            result.setProperty("libraryRevision",static_cast<juce::int64>(droneSession.userPresetRevision));
            return true;
        }
        if(aion::findDroneFactoryPreset(utf8)!=nullptr){
            result.setProperty("error","User drone preset name conflicts with a factory preset");return false;
        }
        for(std::size_t i=0;i<droneSession.synthPresets.count;++i)
            if(i!=index&&droneSession.synthPresets.presets[i].name==utf8){
                result.setProperty("error","User drone preset name already exists");return false;
            }
        const auto oldName=juce::String::fromUTF8(preset.name.data(),static_cast<int>(preset.name.size()));
        const auto newName=nameValue.toString();
        // A legacy user preset may share a factory preset name. Drones that
        // remember that label can hold either the user timbre or the factory
        // one, so only relabel when the model also matches the user preset.
        // Non-colliding names keep their existing unconditional relabel.
        const bool factoryNamed=aion::findDroneFactoryPreset(preset.name)!=nullptr;
        std::uint8_t presetModel=0;
        if(factoryNamed){
            aion::DroneRenderSettings scratch;
            if(!droneApplySynthPresetValues(scratch,preset)){
                result.setProperty("error","User drone preset is not supported by this build");return false;
            }
            presetModel=scratch.model;
        }
        preset.name=utf8;
        for(unsigned i=0;i<droneSession.count;++i)
            if(droneSession.drones[i].synthPreset==oldName
               &&(!factoryNamed||droneSession.drones[i].render.model==presetModel))
                droneSession.drones[i].synthPreset=newName;
        droneSession.userPresetRevision=++droneSession.paramRevision;
        result.setProperty("preset",droneUserSynthPresetValue(preset));
        result.setProperty("presetId",static_cast<juce::int64>(presetId));
        result.setProperty("libraryRevision",static_cast<juce::int64>(droneSession.userPresetRevision));
        return true;
    }
    const auto idValue=request.getProperty("id",0);
    if(!idValue.isInt()){result.setProperty("error","Expected integer drone id");return false;}
    const int requestedId=static_cast<int>(idValue);
    std::lock_guard guard(midiSettingsMutex);
    serviceDroneFxReplacements();
    if(action=="add"){
        if(droneSession.count>=aion::droneCapacity){result.setProperty("error","Drone capacity reached");return false;}
        droneSession.count=std::min<unsigned>(aion::droneCapacity,droneSession.count+5);
        publishDroneSettings();result.setProperty("droneCount",static_cast<int>(droneSession.count));return true;
    }
    if(action=="stopAll"||action=="clearAll"){
        // Clear All is the FX authority: drop unfinished D/B replacements first so
        // a late adoption cannot republish cleared chain settings.
        if(action=="clearAll"){discardDroneFxReplacements();droneSession.soloId=-1;}
        engine.droneBank().requestSpectralFreezeClear();
        droneFreezePending.reset();
        droneFreezeRestoreAwaitingPrepare=false;
        droneFreezeError.clear();
        if(action=="clearAll"){
            droneSession.freeze=DroneFreezeModel{};
            droneFreezeFenceValid=false;
            droneFreezeFenceIdentity={};
        }else droneSession.freeze.active=false;
        for(unsigned i=0;i<droneSession.count;++i){
            if(action=="stopAll"){droneSession.drones[i].render.playing=false;++droneSession.drones[i].render.stopEpoch;}
            else aion::droneClear(droneSession.drones[i].render,++droneSession.editEpoch);
        }
        if(action=="clearAll")refreshDroneFreezeFenceLocked();
        publishDroneSettings();return true;
    }
    if(requestedId<0||requestedId>=static_cast<int>(droneSession.count)){
        result.setProperty("error","Drone id outside the current inventory");return false;
    }
    const auto id=static_cast<unsigned>(requestedId);
    auto& model=droneSession.drones[id];
    auto& settings=model.render;
    if(action=="freezeStart"||action=="freezeStop"||action=="freezeClear"){
        if(!validateCommandFence())return false;
        if(id!=0){result.setProperty("error","Spectral freeze is available on DroneId 0 only");return false;}
        if(action=="freezeStart")return startDroneFreezeLocked(request,result);
        return stopDroneFreezeLocked(result,action=="freezeClear");
    }
    if((action=="synthPreset"||action=="synthPresetClear"||action=="userPresetSave"||action=="userPresetApply"||action=="solo")
        &&!validateCommandFence())return false;
    if(action=="solo"){
        if(engine.generation()==0||latest.generation==0||latest.generation!=engine.generation()
            ||preparedGeneration.load(std::memory_order_acquire)!=latest.generation
            ||!(latest.sampleRate>0)||!std::isfinite(latest.sampleRate)){
            result.setProperty("error","Drone solo unavailable: audio is not ready");return false;
        }
        const auto value=request.getProperty("value",{});
        int next=droneSession.soloId;
        if(value.isVoid())next=droneSession.soloId==static_cast<int>(id)?-1:static_cast<int>(id);
        else if(value.isBool()){
            if(static_cast<bool>(value))next=static_cast<int>(id);
            else if(droneSession.soloId==static_cast<int>(id)||droneSession.soloId<0)next=-1;
            else{result.setProperty("error","Another drone is soloed; clear that solo first");return false;}
        }else{result.setProperty("error","Expected boolean solo flag");return false;}
        droneSession.soloId=next;publishDroneSettings();
        result.setProperty("droneSoloId",next);result.setProperty("soloId",next);
        return true;
    }
    if(action=="chainGet"||action=="chainSet"||action=="chainPreset"||action=="chainPresetById"||action=="chainReset"||action=="fullPreset"){
        if(action=="chainGet"){result.setProperty("chainRevision",static_cast<juce::int64>(settings.fx.revision));result.setProperty("chain",droneChainValue(settings.fx));return true;}
        const auto expected=request.getProperty("expectedRevision",{});
        if(!expected.isVoid()&&(!(expected.isInt()||expected.isInt64())||static_cast<juce::int64>(expected)<0
            ||static_cast<juce::int64>(expected)!=static_cast<juce::int64>(settings.fx.revision))){
            result.setProperty("error","Drone FX changed; retry the edit");return false;
        }
        if(pendingDroneFx[id].active){
            result.setProperty("error",pendingDroneFx[id].waitingReverb&&!pendingDroneFx[id].waitingDelay
                ?"Wait for the drone reverb replacement":"Wait for the drone delay replacement");return false;
        }
        auto next=settings.fx;
        if(action=="fullPreset"){
            const auto nameValue=request.getProperty("preset",{});
            if(!nameValue.isString()){result.setProperty("error","Expected factory full preset name");return false;}
            const auto nameText=nameValue.toString().toStdString();
            if(nameText.empty()||nameText.size()>128){result.setProperty("error","Invalid factory full preset name");return false;}
            aion::DroneFxSettings adapted{};
            if(!droneFxFromFactoryFullPreset(nameText,adapted)){
                result.setProperty("error","Full preset is unavailable or unsupported on drones");return false;
            }
            next=adapted;
        }else if(action=="chainReset"){
            next=aion::DroneFxSettings{};
            // chainReset remains the explicit empty/bypass chain; the regular
            // default order is only seeded for new or legacy-missing chains.
            next.chain=aion::SignalChain{{}, 0};
            // Repeat mode/count select prepare-time D storage. Resetting them
            // could demand a ring this session does not have, so preserve that
            // pair and reset the rest of D with the chain.
            next.delay.repeatMode=settings.fx.delay.repeatMode;
            next.delay.repeatCount=settings.fx.delay.repeatCount;
        }else if(action=="chainSet"){
            const auto order=request.getProperty("order",{});
            if(!order.isVoid()){
                if(!order.isString()||order.toString().getNumBytesAsUTF8()>256){result.setProperty("error","Expected bounded chain text");return false;}
                const auto text=order.toString().toUpperCase().toStdString();
                next.chain=text.empty()?aion::SignalChain{{},0}:aion::normalizedSignalChain(text);
                if(next.chain.size!=text.size()){result.setProperty("error","Chain contains an unknown or duplicate letter");return false;}
            }
            const auto effectValue=request.getProperty("effect",{});
            if(!effectValue.isVoid()){
                if(!effectValue.isString()){result.setProperty("error","Expected effect name");return false;}
                const auto effect=effectValue.toString();
                auto enabled=[&](bool& target){
                    const auto value=request.getProperty("enabled",{});
                    if(value.isVoid())return true;
                    if(!value.isBool())return false;
                    target=static_cast<bool>(value);return true;
                };
                auto presetId=[&](int& target){
                    const auto value=request.getProperty("preset",{});
                    if(value.isVoid())return true;
                    if(!value.isInt()||static_cast<int>(value)<0){return false;}
                    target=static_cast<int>(value);return true;
                };
                auto values=[&](auto& target){
                    const auto value=request.getProperty("values",{});
                    if(value.isVoid())return true;
                    if(!value.isArray()||value.size()!=static_cast<int>(target.size()))return false;
                    for(int i=0;i<value.size();++i){
                        const auto element=value[i];
                        if(!(element.isInt()||element.isDouble()))return false;
                        const double number=static_cast<double>(element);
                        if(!std::isfinite(number))return false;
                        target[static_cast<std::size_t>(i)]=static_cast<typename std::decay_t<decltype(target)>::value_type>(number);
                    }
                    return true;
                };
                const auto resetValue=request.getProperty("reset",false);
                if(!resetValue.isBool()){result.setProperty("error","Expected effect reset boolean");return false;}
                const bool reset=static_cast<bool>(resetValue);
                int preset=0;
                if(effect=="equalizer"||effect=="eq"){
                    if(reset){next.equalizer.values=aion::eqDefaults();next.equalizer.preset=0;}
                    if(!enabled(next.equalizer.enabled)||!presetId(preset)||!values(next.equalizer.values)){result.setProperty("error","Invalid equalizer edit");return false;}
                    if(preset){if(preset>static_cast<int>(aion::eqPresetNames.size())){result.setProperty("error","Unknown equalizer preset");return false;}next.equalizer.values=aion::eqPresetValues(static_cast<unsigned>(preset));next.equalizer.preset=static_cast<std::uint8_t>(preset);}
                    else if(!request.getProperty("values",{}).isVoid())next.equalizer.preset=0;
                }else if(effect=="arp"||effect=="arpDelay"||effect=="arpdelay"){
                    if(reset){
                        next.arp.values=aion::arpControlDefaults();
                        next.arp.preset=0;
                        next.arp.voicing=aion::ArpVoicing::original;
                    }
                    if(!enabled(next.arp.enabled)){result.setProperty("error","Invalid arp edit");return false;}
                    const auto presetValue=request.getProperty("preset",{});
                    int arpPreset=0;
                    if(!presetValue.isVoid()){
                        if(presetValue.isInt()||presetValue.isInt64()){
                            const auto number=static_cast<juce::int64>(presetValue);
                            if(number<0||number>static_cast<juce::int64>(aion::arpPresetNames.size())){
                                result.setProperty("error","Unknown arp preset");return false;
                            }
                            arpPreset=static_cast<int>(number);
                        }else if(presetValue.isString()){
                            const auto text=presetValue.toString().toStdString();
                            for(std::size_t i=0;i<aion::arpPresetNames.size();++i)
                                if(aion::arpPresetNames[i]==text){arpPreset=static_cast<int>(i)+1;break;}
                            if(!arpPreset){result.setProperty("error","Unknown arp preset");return false;}
                        }else{result.setProperty("error","Unknown arp preset");return false;}
                    }
                    if(!values(next.arp.values)){result.setProperty("error","Invalid arp edit");return false;}
                    if(arpPreset){
                        if(!aion::applyArpPreset(next.arp,static_cast<unsigned>(arpPreset))){
                            result.setProperty("error","Unknown arp preset");return false;
                        }
                    }else if(!request.getProperty("values",{}).isVoid()){
                        next.arp.preset=0;
                    }
                    const auto voicingValue=request.getProperty("voicing",{});
                    if(!voicingValue.isVoid()){
                        if(!voicingValue.isString()){result.setProperty("error","Invalid arp edit");return false;}
                        const auto mode=voicingValue.toString();
                        if(mode=="original")next.arp.voicing=aion::ArpVoicing::original;
                        else if(mode=="loose")next.arp.voicing=aion::ArpVoicing::loose;
                        else{result.setProperty("error","Invalid arp edit");return false;}
                    }
                }else if(effect=="compressor"||effect=="comp"){
                    if(reset){next.compressor.values=aion::compressorDefaults();next.compressor.preset=0;}
                    if(!enabled(next.compressor.enabled)||!presetId(preset)||!values(next.compressor.values)){result.setProperty("error","Invalid compressor edit");return false;}
                    if(preset){if(!aion::compressorPreset(static_cast<unsigned>(preset),next.compressor.values)){result.setProperty("error","Unknown compressor preset");return false;}next.compressor.preset=static_cast<std::uint8_t>(preset);}
                    else if(!request.getProperty("values",{}).isVoid())next.compressor.preset=0;
                }else if(effect=="drive"||effect=="distortion"||effect=="overdrive"||effect=="fuzz"){
                    unsigned index=0;
                    if(effect=="overdrive")index=1;else if(effect=="fuzz")index=2;
                    else{
                        const auto indexValue=request.getProperty("index",0);
                        if(!indexValue.isInt()||static_cast<int>(indexValue)<0||static_cast<int>(indexValue)>2){result.setProperty("error","Invalid drive index");return false;}
                        index=static_cast<unsigned>(static_cast<int>(indexValue));
                    }
                    auto& drive=next.drives[index];
                    if(reset){drive.values=aion::driveDefaults(static_cast<aion::DriveKind>(index)).values;drive.preset=0;}
                    if(!enabled(drive.enabled)||!presetId(preset)||!values(drive.values)){result.setProperty("error","Invalid drive edit");return false;}
                    if(preset){if(!aion::applyDrivePreset(static_cast<aion::DriveKind>(index),drive,static_cast<unsigned>(preset))){result.setProperty("error","Unknown drive preset");return false;}}
                    else if(!request.getProperty("values",{}).isVoid())drive.preset=0;
                }else if(effect=="dusk"){
                    if(reset){next.dusk.values=aion::duskDefaults();next.dusk.preset=0;}
                    if(!enabled(next.dusk.enabled)||!presetId(preset)||!values(next.dusk.values)){result.setProperty("error","Invalid dusk edit");return false;}
                    if(preset){if(!aion::applyDuskPreset(next.dusk,static_cast<unsigned>(preset))){result.setProperty("error","Unknown dusk preset");return false;}}
                    else if(!request.getProperty("values",{}).isVoid())next.dusk.preset=0;
                }else if(effect=="zigZ"){
                    if(reset){next.zigZ.values=aion::zigZDefaults();next.zigZ.preset=0;}
                    if(!enabled(next.zigZ.enabled)||!presetId(preset)||!values(next.zigZ.values)){result.setProperty("error","Invalid zigZ edit");return false;}
                    if(preset){if(!aion::applyZigZPreset(next.zigZ,static_cast<unsigned>(preset))){result.setProperty("error","Unknown zigZ preset");return false;}}
                    else if(!request.getProperty("values",{}).isVoid())next.zigZ.preset=0;
                }else if(effect=="griz"){
                    if(reset){next.griz.values=aion::grizDefaults();next.griz.preset=0;}
                    if(!enabled(next.griz.enabled)||!presetId(preset)||!values(next.griz.values)){result.setProperty("error","Invalid griz edit");return false;}
                    if(preset){if(!aion::applyGrizPreset(next.griz,static_cast<unsigned>(preset))){result.setProperty("error","Unknown griz preset");return false;}}
                    else if(!request.getProperty("values",{}).isVoid())next.griz.preset=0;
                }else if(effect=="delay"){
                    if(reset){next.delay.values=aion::delayDefaults();next.delay.preset=0;}
                    if(!enabled(next.delay.enabled)||!presetId(preset)||!values(next.delay.values)){result.setProperty("error","Invalid delay edit");return false;}
                    if(preset){if(!aion::applyDelayPreset(next.delay,static_cast<unsigned>(preset))){result.setProperty("error","Unknown delay preset");return false;}}
                    else if(!request.getProperty("values",{}).isVoid())next.delay.preset=0;
                    const auto modeValue=request.getProperty("repeatMode",{});
                    const auto countValue=request.getProperty("repeatCount",{});
                    if(!modeValue.isVoid()||!countValue.isVoid()){
                        auto mode=next.delay.repeatMode;unsigned count=next.delay.repeatCount;
                        if(!modeValue.isVoid()){
                            if(modeValue.toString()=="exact")mode=aion::DelayRepeatMode::exact;
                            else if(modeValue.toString()=="feedback")mode=aion::DelayRepeatMode::feedback;
                            else{result.setProperty("error","Unknown delay repeat mode");return false;}
                        }
                        if(!countValue.isVoid()){
                            if(!countValue.isInt()||static_cast<int>(countValue)<1||static_cast<int>(countValue)>static_cast<int>(aion::delayMaximumRepeats)){result.setProperty("error","Invalid delay repeat count");return false;}
                            count=static_cast<unsigned>(static_cast<int>(countValue));
                        }
                        if(!aion::setDelayRepeats(next.delay,mode,count)){result.setProperty("error","Invalid delay repeat settings");return false;}
                    }
                }else if(effect=="reverb"){
                    if(reset){
                        next.reverb.values=aion::reverbDefaults();
                        next.reverb.room=aion::ReverbRoom::studio;
                        next.reverb.preset=0;
                        next.reverb.convolutionPreset=0;
                        next.reverb.machinePreset=0;
                        next.reverb.plate=aion::plateDefaults();
                        next.reverb.engine=aion::ReverbEngine::convolution;
                    }
                    if(!request.getProperty("engine",{}).isVoid()){
                        const auto engine=request.getProperty("engine",{});
                        if(!engine.isString()||engine.toString()!="convolution"){
                            result.setProperty("error","Drone reverb supports convolution engine only");return false;
                        }
                    }
                    const auto presetValue=request.getProperty("preset",{});
                    int reverbPreset=0;
                    if(!presetValue.isVoid()){
                        if(presetValue.isInt()){
                            reverbPreset=static_cast<int>(presetValue);
                            if(reverbPreset<1||reverbPreset>static_cast<int>(aion::reverbPresetNames.size())){
                                result.setProperty("error","Unknown reverb preset");return false;
                            }
                        }else if(presetValue.isString()){
                            const auto presetText=presetValue.toString().toStdString();
                            for(std::size_t i=0;i<aion::reverbPresetNames.size();++i)
                                if(aion::reverbPresetNames[i]==presetText){reverbPreset=static_cast<int>(i)+1;break;}
                            if(!reverbPreset){result.setProperty("error","Unknown reverb preset");return false;}
                        }else{result.setProperty("error","Unknown reverb preset");return false;}
                    }
                    if(!enabled(next.reverb.enabled)){result.setProperty("error","Invalid reverb edit");return false;}
                    aion::ReverbValues requestedValues{};
                    const bool valuesPresent=!request.getProperty("values",{}).isVoid();
                    if(valuesPresent&&!values(requestedValues)){result.setProperty("error","Invalid reverb edit");return false;}
                    if(reverbPreset){
                        // Preset selection owns values, room and both preset identities.
                        aion::ReverbSettings applied{};
                        applied.enabled=next.reverb.enabled;
                        if(!aion::applyReverbPreset(applied,static_cast<unsigned>(reverbPreset))){
                            result.setProperty("error","Unknown reverb preset");return false;
                        }
                        applied.preset=static_cast<std::uint8_t>(reverbPreset);
                        applied.convolutionPreset=static_cast<std::uint8_t>(reverbPreset);
                        applied.machinePreset=0;
                        applied.plate=aion::plateDefaults();
                        applied.engine=aion::ReverbEngine::convolution;
                        next.reverb=applied;
                    }else if(valuesPresent){
                        next.reverb.values=requestedValues;
                        next.reverb.preset=0;
                        next.reverb.convolutionPreset=0;
                    }
                    next.reverb.engine=aion::ReverbEngine::convolution;
                }else{result.setProperty("error","Unknown drone effect");return false;}
            }
        }else{
            std::string_view order;
            if(action=="chainPreset"){
                const auto name=request.getProperty("preset",{});
                if(!name.isString()){result.setProperty("error","Expected factory chain preset name");return false;}
                const auto curatedValue=request.getProperty("curated",{});
                if(!curatedValue.isVoid()&&!curatedValue.isBool()){
                    result.setProperty("error","Expected curated chain preset flag");return false;
                }
                const bool curatedRequested=!curatedValue.isVoid()&&static_cast<bool>(curatedValue);
                const auto text=name.toString().toStdString();
                const auto* legacy=curatedRequested?nullptr:aion::findChainPreset(text);
                if(legacy)order=legacy->order;
                else{
                    const auto musical=aion::musicalPresetOrder(text,aion::MusicalPresetTarget::drone);
                    if(!musical.size){result.setProperty("error","Unknown factory chain preset");return false;}
                    order=musical.text();
                }
            }else{
                const auto presetIdValue=request.getProperty("presetId",{});
                if(!(presetIdValue.isInt()||presetIdValue.isInt64())){result.setProperty("error","Expected chain preset ID");return false;}
                const auto number=static_cast<juce::int64>(presetIdValue);
                if(number<1||number>0xfffffffeLL){result.setProperty("error","Invalid chain preset ID");return false;}
                const auto* preset=aion::findUserChainPreset(inputFxLibrary,static_cast<std::uint32_t>(number));
                if(!preset){result.setProperty("error","Unknown chain preset");return false;}
                order=preset->order;
            }
            next.chain=aion::normalizedSignalChain(order);
            if(next.chain.text()!=order){result.setProperty("error","Chain preset needs letters this drone does not support");return false;}
        }
        if(!aion::validDroneFxSettings(next)){result.setProperty("error","Invalid drone chain settings");return false;}
        // A Arp uses prepare-time ring storage with no per-edit replacement
        // candidate. Enabling it without installed storage must reject atomically
        // rather than publish an enabled effect that cannot render.
        if(next.chain.contains('A')&&next.arp.enabled&&!engine.droneBank().canRenderArp(id)){
            result.setProperty("error","Drone arp needs a fresh audio prepare; reload the session");
            return false;
        }
        // The D ring and B convolution graph are prepare-time storage. If the
        // installed storage cannot render this edit, build complete candidate(s)
        // off audio and swap them in at the next safe audio boundary. Both are
        // staged before either is activated so a failed second candidate leaves
        // the accepted chain/audio untouched.
        const bool needDelayReplacement=!engine.droneBank().canRenderDelay(id,next.delay);
        const bool needReverbReplacement=next.chain.contains('B')&&next.reverb.enabled
            &&!engine.droneBank().canRenderReverb(id,next.reverb);
        if(needDelayReplacement||needReverbReplacement){
            bool delayStaged=false,reverbStaged=false;
            if(needDelayReplacement){
                if(!engine.droneBank().stageDelayReplacement(id,next.delay)){
                    result.setProperty("error","Delay repeat mode needs a fresh audio prepare; reduce exact repeats or reload the session");
                    return false;
                }
                delayStaged=true;
            }
            if(needReverbReplacement){
                if(!engine.droneBank().stageReverbReplacement(id,next.reverb)){
                    if(delayStaged)engine.droneBank().discardDelayReplacement(id);
                    result.setProperty("error","Drone reverb needs a fresh audio prepare or more memory");
                    return false;
                }
                reverbStaged=true;
            }
            if((delayStaged&&!engine.droneBank().activateDelayReplacement(id))
                ||(reverbStaged&&!engine.droneBank().activateReverbReplacement(id))){
                if(delayStaged)engine.droneBank().discardDelayReplacement(id);
                if(reverbStaged)engine.droneBank().discardReverbReplacement(id);
                result.setProperty("error","Drone effect replacement could not be activated");
                return false;
            }
            next.revision=0;
            pendingDroneFx[id]=PendingDroneFx{true,next,delayStaged,reverbStaged};
            deferredDroneFx[id]={}; // This edit supersedes a saved restore.
            droneDelayRestoreRefused&=~(1u<<id);
            droneReverbRestoreRefused&=~(1u<<id);
            droneArpRestoreRefused&=~(1u<<id);
            droneFxServicePending.store(true,std::memory_order_release);
            result.setProperty("queued",true);
            result.setProperty("chainRevision",static_cast<juce::int64>(settings.fx.revision));result.setProperty("chain",droneChainValue(settings.fx));
            return true;
        }
        next.revision=++droneSession.chainRevision;
        droneDelayRestoreRefused&=~(1u<<id);
        droneReverbRestoreRefused&=~(1u<<id);
        droneArpRestoreRefused&=~(1u<<id);
        deferredDroneFx[id]={}; // This edit supersedes a saved restore.
        settings.fx=next;
        model.signalChain=juce::String::fromUTF8(settings.fx.chain.codes.data(),static_cast<int>(settings.fx.chain.size));
        model.fxStateMask=static_cast<int>(droneFxMask(settings.fx));
        publishDroneSettings();
        result.setProperty("chainRevision",static_cast<juce::int64>(settings.fx.revision));result.setProperty("chain",droneChainValue(settings.fx));
        return true;
    }
    if(action=="synthPreset"){
        const auto expected=request.getProperty("expectedRevision",{});
        if(expected.isVoid()||!(expected.isInt()||expected.isInt64())
            ||static_cast<juce::int64>(expected)<0){
            result.setProperty("error","Expected drone parameter revision");return false;
        }
        if(static_cast<juce::int64>(expected)!=static_cast<juce::int64>(model.paramRevision)){
            result.setProperty("error","Drone parameters changed; refresh state before retrying");return false;
        }
        const auto presetValue=request.getProperty("preset",{});
        if(!presetValue.isString()){result.setProperty("error","Expected factory drone preset name");return false;}
        const auto name=presetValue.toString();
        if(name.isEmpty()||name.getNumBytesAsUTF8()>128){
            result.setProperty("error","Invalid factory drone preset name");return false;
        }
        const auto* preset=aion::findDroneFactoryPreset(name.toStdString());
        if(!preset){result.setProperty("error","Unknown factory drone preset");return false;}
        auto next=settings;
        if(!droneApplyFactoryPresetParams(next,*preset)){
            result.setProperty("error","Factory drone preset is not supported by this build");return false;
        }
        settings=next;
        model.synthPreset=name;
        model.paramRevision=++droneSession.paramRevision;
        publishDroneSettings();
        result.setProperty("preset",name);
        result.setProperty("paramRevision",static_cast<juce::int64>(model.paramRevision));
        return true;
    }
    if(action=="synthPresetClear"){
        const auto expected=request.getProperty("expectedRevision",{});
        if(expected.isVoid()||!(expected.isInt()||expected.isInt64())
            ||static_cast<juce::int64>(expected)<0){
            result.setProperty("error","Expected drone parameter revision");return false;
        }
        if(static_cast<juce::int64>(expected)!=static_cast<juce::int64>(model.paramRevision)){
            result.setProperty("error","Drone parameters changed; refresh state before retrying");return false;
        }
        model.synthPreset.clear();
        result.setProperty("preset",juce::String());
        result.setProperty("paramRevision",static_cast<juce::int64>(model.paramRevision));
        return true;
    }
    if(action=="userPresetSave"){
        const auto expectedLibrary=request.getProperty("expectedLibraryRevision",{});
        if(expectedLibrary.isVoid()||!(expectedLibrary.isInt()||expectedLibrary.isInt64())
            ||static_cast<juce::int64>(expectedLibrary)<0){
            result.setProperty("error","Expected user preset revision");return false;
        }
        if(static_cast<juce::int64>(expectedLibrary)!=static_cast<juce::int64>(droneSession.userPresetRevision)){
            result.setProperty("error","User presets changed; refresh state before retrying");return false;
        }
        const auto expected=request.getProperty("expectedRevision",{});
        if(expected.isVoid()||!(expected.isInt()||expected.isInt64())
            ||static_cast<juce::int64>(expected)<0){
            result.setProperty("error","Expected drone parameter revision");return false;
        }
        if(static_cast<juce::int64>(expected)!=static_cast<juce::int64>(model.paramRevision)){
            result.setProperty("error","Drone parameters changed; refresh state before retrying");return false;
        }
        const auto nameValue=request.getProperty("name",{});
        if(!nameValue.isString()){result.setProperty("error","Expected user drone preset name");return false;}
        const auto utf8=nameValue.toString().toStdString();
        if(!aion::validInputFxPresetName(utf8)||utf8.size()>droneSynthPresetNameBytes){
            result.setProperty("error","Invalid user drone preset name");return false;
        }
        if(aion::findDroneFactoryPreset(utf8)!=nullptr){
            result.setProperty("error","User drone preset name conflicts with a factory preset");return false;
        }
        for(std::size_t i=0;i<droneSession.synthPresets.count;++i)
            if(droneSession.synthPresets.presets[i].name==utf8){
                result.setProperty("error","User drone preset name already exists");return false;
            }
        if(droneSession.synthPresets.count>=droneSynthPresetCapacity){
            result.setProperty("error","User drone preset library is full");return false;
        }
        if(droneSession.synthPresets.nextPresetId>=0xffffffffu){
            result.setProperty("error","User drone preset IDs are exhausted");return false;
        }
        DroneSynthPresetModel nextPreset;
        nextPreset.id=droneSession.synthPresets.nextPresetId;
        nextPreset.name=utf8;
        if(!droneCaptureSynthPreset(settings,nextPreset)){
            result.setProperty("error","Drone synth parameters are unavailable");return false;
        }
        auto& slot=droneSession.synthPresets.presets[droneSession.synthPresets.count];
        slot=std::move(nextPreset);
        ++droneSession.synthPresets.count;
        ++droneSession.synthPresets.nextPresetId;
        droneSession.userPresetRevision=++droneSession.paramRevision;
        model.synthPreset=nameValue.toString();
        model.paramRevision=++droneSession.paramRevision;
        result.setProperty("preset",droneUserSynthPresetValue(slot));
        result.setProperty("libraryRevision",static_cast<juce::int64>(droneSession.userPresetRevision));
        result.setProperty("paramRevision",static_cast<juce::int64>(model.paramRevision));
        return true;
    }
    if(action=="userPresetApply"){
        const auto expectedLibrary=request.getProperty("expectedLibraryRevision",{});
        if(expectedLibrary.isVoid()||!(expectedLibrary.isInt()||expectedLibrary.isInt64())
            ||static_cast<juce::int64>(expectedLibrary)<0){
            result.setProperty("error","Expected user preset revision");return false;
        }
        if(static_cast<juce::int64>(expectedLibrary)!=static_cast<juce::int64>(droneSession.userPresetRevision)){
            result.setProperty("error","User presets changed; refresh state before retrying");return false;
        }
        const auto expected=request.getProperty("expectedRevision",{});
        if(expected.isVoid()||!(expected.isInt()||expected.isInt64())
            ||static_cast<juce::int64>(expected)<0){
            result.setProperty("error","Expected drone parameter revision");return false;
        }
        if(static_cast<juce::int64>(expected)!=static_cast<juce::int64>(model.paramRevision)){
            result.setProperty("error","Drone parameters changed; refresh state before retrying");return false;
        }
        const auto presetIdValue=request.getProperty("presetId",{});
        if(!(presetIdValue.isInt()||presetIdValue.isInt64())){
            result.setProperty("error","Expected user preset ID");return false;
        }
        const auto presetId=static_cast<juce::int64>(presetIdValue);
        if(presetId<1||presetId>0xfffffffeLL){
            result.setProperty("error","Invalid user preset ID");return false;
        }
        const DroneSynthPresetModel* preset=nullptr;
        for(std::size_t i=0;i<droneSession.synthPresets.count;++i)
            if(droneSession.synthPresets.presets[i].id==static_cast<std::uint32_t>(presetId)){
                preset=&droneSession.synthPresets.presets[i];break;
            }
        if(!preset){result.setProperty("error","Unknown user preset");return false;}
        auto next=settings;
        if(!droneApplySynthPresetValues(next,*preset)){
            result.setProperty("error","User drone preset is not supported by this build");return false;
        }
        settings=next;
        model.synthPreset=juce::String::fromUTF8(preset->name.data(),static_cast<int>(preset->name.size()));
        model.paramRevision=++droneSession.paramRevision;
        publishDroneSettings();
        result.setProperty("preset",droneUserSynthPresetValue(*preset));
        result.setProperty("paramRevision",static_cast<juce::int64>(model.paramRevision));
        result.setProperty("libraryRevision",static_cast<juce::int64>(droneSession.userPresetRevision));
        return true;
    }
    if(action=="param"){
        const auto key=request.getProperty("key",{}).toString();
        if(!droneSetParam(settings,key,request.getProperty("value",{}))){
            result.setProperty("error","Invalid drone parameter or value");return false;
        }
        model.paramRevision=++droneSession.paramRevision;
        publishDroneSettings();
        result.setProperty("paramRevision",static_cast<juce::int64>(model.paramRevision));
        return true;
    }
    if(action=="step"){
        const auto indexValue=request.getProperty("index",{});
        const auto field=request.getProperty("field","pitch").toString();
        const auto value=request.getProperty("value",{});
        if(!indexValue.isInt()){result.setProperty("error","Expected step index");return false;}
        const int index=static_cast<int>(indexValue);
        if(settings.stepsCount<1||index<0||index>=static_cast<int>(settings.stepsCount)||!(value.isInt()||value.isDouble())){
            result.setProperty("error","Invalid drone step edit");return false;
        }
        const double number=static_cast<double>(value);
        if(field=="pitch"||field=="velocity"){
            float& target=field=="pitch"?settings.steps[static_cast<unsigned>(index)]:settings.vels[static_cast<unsigned>(index)];
            if(!droneSetFloat(target,number,0,1)){result.setProperty("error","Invalid drone step value");return false;}
        }else if(field=="gate"){
            if(number!=0&&number!=1){result.setProperty("error","Invalid drone gate");return false;}
            settings.gates[static_cast<unsigned>(index)]=static_cast<float>(number);
        }else{result.setProperty("error","Unknown drone step field");return false;}
        publishDroneSettings();return true;
    }
    if(action=="play"||action=="stop"||action=="toggle"){
        settings.playing=action=="play"?true:(action=="stop"?false:!settings.playing);
        publishDroneSettings();result.setProperty("playing",settings.playing);return true;
    }
    if(action=="mute"){
        const auto value=request.getProperty("value",{});
        if(!value.isBool()){result.setProperty("error","Expected mute flag");return false;}
        settings.muted=static_cast<bool>(value);publishDroneSettings();return true;
    }
    if(action=="name"){
        const auto value=request.getProperty("value",{});
        if(!value.isString()){result.setProperty("error","Expected drone name");return false;}
        const auto name=value.toString().trim();
        if(name.getNumBytesAsUTF8()>256){result.setProperty("error","Drone name is too long");return false;}
        model.name=name;return true;
    }
    if(action=="clear"){
        if(pendingDroneFx[id].active){
            result.setProperty("error",pendingDroneFx[id].waitingReverb&&!pendingDroneFx[id].waitingDelay
                ?"Wait for the drone reverb replacement":"Wait for the drone delay replacement");return false;
        }
        aion::droneClear(settings,++droneSession.editEpoch);
        droneArpRestoreRefused&=~(1u<<id);
        publishDroneSettings();return true;
    }
    if(action=="copy"){
        const auto targetValue=request.getProperty("target",{});
        if(!targetValue.isInt()){result.setProperty("error","Expected copy target");return false;}
        const int target=static_cast<int>(targetValue);
        if(target<0||target>=static_cast<int>(droneSession.count)||target==requestedId){
            result.setProperty("error","Invalid drone copy target");return false;
        }
        const DroneModel source=model;
        auto& destination=droneSession.drones[static_cast<unsigned>(target)];
        if(pendingDroneFx[static_cast<unsigned>(target)].active){
            result.setProperty("error","Wait for the target drone effect replacement");
            return false;
        }
        // The destination's own D ring/B convolution graph must be able to
        // render the copied chain's enabled prepared effects.
        if(!engine.droneBank().canRenderDelay(static_cast<unsigned>(target),source.render.fx.delay)){
            result.setProperty("error","Copy needs a fresh audio prepare for the target delay; reload the session");
            return false;
        }
        if(source.render.fx.chain.contains('B')&&source.render.fx.reverb.enabled
            &&!engine.droneBank().canRenderReverb(static_cast<unsigned>(target),source.render.fx.reverb)){
            result.setProperty("error","Copy needs a fresh audio prepare for the target reverb; reload the session");
            return false;
        }
        if(source.render.fx.chain.contains('A')&&source.render.fx.arp.enabled
            &&!engine.droneBank().canRenderArp(static_cast<unsigned>(target))){
            result.setProperty("error","Copy needs a fresh audio prepare for the target arp; reload the session");
            return false;
        }
        // Complete copy of notes, synth parameters and FX/chain metadata. The
        // destination keeps its own name, MIDI enable and transport; a fresh
        // edit epoch releases voices that belonged to its old content.
        aion::droneCopyRender(destination.render,source.render,++droneSession.editEpoch);
        destination.synthPreset=source.synthPreset;
        destination.paramRevision=++droneSession.paramRevision;
        destination.signalChain=source.signalChain;
        destination.fxParams=source.fxParams;
        destination.activePresets=source.activePresets;
        destination.fxStateMask=source.fxStateMask;
        destination.render.fx.revision=++droneSession.chainRevision;
        droneDelayRestoreRefused&=~(1u<<static_cast<unsigned>(target));
        droneReverbRestoreRefused&=~(1u<<static_cast<unsigned>(target));
        droneArpRestoreRefused&=~(1u<<static_cast<unsigned>(target));
        deferredDroneFx[static_cast<unsigned>(target)]={}; // Copy supersedes a saved restore.
        publishDroneSettings();return true;
    }
    if(action=="generate"||action=="evolve"){
        std::uint64_t seed=droneNextSeed(droneRandomSeed);
        const auto supplied=request.getProperty("seed",{});
        if(!supplied.isVoid()){
            if(!(supplied.isInt()||supplied.isInt64()||supplied.isDouble())){result.setProperty("error","Invalid generation seed");return false;}
            const double value=static_cast<double>(supplied);
            if(!std::isfinite(value)||value<0||value>9007199254740991.0){result.setProperty("error","Invalid generation seed");return false;}
            seed=static_cast<std::uint64_t>(value);
        }
        if(action=="evolve")aion::droneEvolve(settings,seed);
        else{
            const auto rhythmValue=request.getProperty("rhythm",{});
            int rhythm=-1;
            if(rhythmValue.isInt())rhythm=static_cast<int>(rhythmValue);
            else if(rhythmValue.isString()){
                for(int i=0;i<7;++i)if(rhythmValue.toString().equalsIgnoreCase(droneRhythmNames[i])){rhythm=i;break;}
            }
            if(rhythm<0||rhythm>6){result.setProperty("error","Unknown drone rhythm");return false;}
            aion::droneGenerate(settings,static_cast<aion::DroneRhythm>(rhythm),seed);
        }
        publishDroneSettings();return true;
    }
    result.setProperty("error","Unknown drone action");return false;
}

static bool trackerUnsignedValue(const juce::var& value,unsigned maximum,unsigned& out) {
    double number=0;
    if(!droneInteger(value,number)||number<0||number>static_cast<double>(maximum))return false;
    out=static_cast<unsigned>(number);return true;
}
static bool trackerCellKey(const juce::String& key,unsigned& row,unsigned& column) {
    const int split=key.indexOfChar('_');
    if(split<=0||key.indexOfChar('_',split+1)>=0)return false;
    const auto parse=[](const juce::String& text,unsigned& value) {
        if(text.isEmpty()||(text.length()>1&&text[0]=='0'))return false;
        unsigned long long number=0;
        for(const auto character:text){
            if(character<'0'||character>'9')return false;
            number=number*10+static_cast<unsigned>(character-'0');
            if(number>0xffffu)return false;
        }
        value=static_cast<unsigned>(number);return true;
    };
    return parse(key.substring(0,split),row)&&parse(key.substring(split+1),column);
}
static bool trackerParseCommandString(const juce::String& text,aion::TrackerCommand& command) noexcept {
    if(text=="---"){command=aion::TrackerCommand::none;return true;}
    if(text=="ON"){command=aion::TrackerCommand::on;return true;}
    if(text=="OFF"){command=aion::TrackerCommand::off;return true;}
    if(text=="MUT"){command=aion::TrackerCommand::mut;return true;}
    if(text=="UNM"){command=aion::TrackerCommand::unm;return true;}
    if(text=="LOP"){command=aion::TrackerCommand::lop;return true;}
    return false;
}
static bool trackerParseAsciiCode(juce::juce_wchar code,aion::TrackerCommand& command) noexcept {
    // Full UTF-16/code-unit validation before narrowing: a high code unit such
    // as U+014E must not truncate to ASCII 'N' and become a valid ON cell.
    if(code<0||static_cast<unsigned long long>(code)>0x7full)return false;
    return aion::parseTrackerCommandCode(static_cast<char>(code),command);
}
static bool trackerNumericInteger(const juce::var& value,double& out) noexcept {
    if(!(value.isInt()||value.isInt64()||value.isDouble()))return false;
    out=static_cast<double>(value);
    return std::isfinite(out)&&out==std::floor(out)&&std::abs(out)<=9007199254740991.0;
}
static bool trackerParsePatternData(const juce::var& data,aion::TrackerPattern& pattern,juce::String& error) {
    if(data.isVoid())return true;
    if(data.isString()){
        const auto text=data.toString();
        if(text.length()!=static_cast<int>(pattern.rows)*static_cast<int>(aion::trackerLoopColumns)){
            error="Tracker pattern data length does not match its rows";return false;
        }
        for(unsigned row=0;row<pattern.rows;++row)
            for(unsigned column=0;column<aion::trackerLoopColumns;++column){
                aion::TrackerCommand command{};
                if(!trackerParseAsciiCode(text[static_cast<int>(row*aion::trackerLoopColumns+column)],command)){
                    error="Tracker pattern data has an unknown cell";return false;
                }
                if(!pattern.set(row,column,command)){error="Tracker pattern cell is out of range";return false;}
            }
        return true;
    }
    if(!data.isObject()){error="Expected tracker pattern data";return false;}
    for(const auto& property:data.getDynamicObject()->getProperties()){
        unsigned row=0,column=0;
        if(!trackerCellKey(property.name.toString(),row,column)||row>=pattern.rows
            ||column>=aion::trackerLoopColumns){
            error="Tracker pattern cell key is invalid";return false;
        }
        aion::TrackerCommand command{};
        if(!property.value.isString()||!trackerParseCommandString(property.value.toString(),command)){
            error="Tracker pattern command is unknown";return false;
        }
        if(!pattern.set(row,column,command)){error="Tracker pattern cell is out of range";return false;}
    }
    return true;
}
static bool trackerLoadCellKey(const juce::String& key,unsigned& row,unsigned long long& column) noexcept {
    const int split=key.indexOfChar('_');
    if(split<=0||key.indexOfChar('_',split+1)>=0)return false;
    const auto parse=[](const juce::String& text,unsigned long long maximum,unsigned long long& value) noexcept {
        if(text.isEmpty()||(text.length()>1&&text[0]=='0'))return false;
        unsigned long long number=0;
        for(const auto character:text){
            if(character<'0'||character>'9')return false;
            const auto digit=static_cast<unsigned long long>(character-'0');
            if(number>(maximum-digit)/10)return false;
            number=number*10+digit;
        }
        value=number;return true;
    };
    unsigned long long rowNumber=0,savedColumn=0;
    if(!parse(key.substring(0,split),0xffffu,rowNumber))return false;
    if(!parse(key.substring(split+1),9007199254740991ull,savedColumn))return false;
    row=static_cast<unsigned>(rowNumber);
    column=savedColumn;
    return true;
}
// Validate one original .trk JSON document and build the complete replacement
// tracker session. Unsupported drone/sampler columns are validated as cells but
// dropped: reference remapLoopColumns shifts columns >= saved loopColumns above
// the 20 native loop columns, and columns >= 20 are never loop targets.
static bool trackerParseLoadSong(const juce::var& document,bool currentSongMode,
                                 AionProcessor::TrackerSession& out,juce::String& error) {
    out=AionProcessor::TrackerSession{};
    out.songMode=currentSongMode;
    if(!document.isObject()){error="Expected tracker song document";return false;}
    const auto* root=document.getDynamicObject();
    if(root==nullptr){error="Expected tracker song document";return false;}
    if(root->hasProperty("type")){
        const auto type=root->getProperty("type");
        if(!type.isString()||type.toString()!="ascii_tracker_song"){error="Invalid tracker song type";return false;}
    }
    if(root->hasProperty("bpm")){
        const auto bpm=root->getProperty("bpm");
        double value=0;
        if(!(bpm.isInt()||bpm.isInt64()||bpm.isDouble())){error="Invalid song tempo";return false;}
        value=static_cast<double>(bpm);
        if(!std::isfinite(value)||value<10.0||value>999.0){error="Invalid song tempo";return false;}
    }
    if(root->hasProperty("timeSig")){
        const auto signature=root->getProperty("timeSig");
        if(!signature.isObject()){error="Invalid song time signature";return false;}
        const auto* fields=signature.getDynamicObject();
        double num=0,den=0;
        if(fields==nullptr||!trackerNumericInteger(fields->getProperty("num"),num)
            ||!trackerNumericInteger(fields->getProperty("den"),den)
            ||num<1.0||num>2147483647.0||den<1.0||den>2147483647.0){
            error="Invalid song time signature";return false;
        }
    }
    double savedLoops=static_cast<double>(aion::trackerLoopColumns);
    if(root->hasProperty("loopColumns")){
        double value=0;
        if(trackerNumericInteger(root->getProperty("loopColumns"),value)&&value>=1.0)
            savedLoops=value;
    }
    const auto keptColumns=static_cast<unsigned>(std::clamp(savedLoops,1.0,
        static_cast<double>(aion::trackerLoopColumns)));
    const auto patternsValue=root->getProperty("patterns");
    if(!patternsValue.isArray()){error="Invalid song patterns";return false;}
    const auto* patterns=patternsValue.getArray();
    if(patterns==nullptr||patterns->isEmpty()||patterns->size()>static_cast<int>(aion::trackerMaxPatterns)){
        error="Invalid song patterns";return false;
    }
    for(const auto& patternValue:*patterns){
        if(!patternValue.isObject()){error="Invalid song pattern";return false;}
        const auto* node=patternValue.getDynamicObject();
        if(node==nullptr){error="Invalid song pattern";return false;}
        double rowsValue=0;
        if(!trackerNumericInteger(node->getProperty("rows"),rowsValue)||rowsValue<1.0
            ||rowsValue>static_cast<double>(aion::trackerMaxRows)){
            error="Pattern rows must be between 1 and 512";return false;
        }
        const auto dataValue=node->getProperty("data");
        if(!dataValue.isObject()){error="Invalid song pattern data";return false;}
        const auto* data=dataValue.getDynamicObject();
        if(data==nullptr){error="Invalid song pattern data";return false;}
        const auto rows=static_cast<unsigned>(rowsValue);
        aion::TrackerPattern pattern;
        pattern.resize(static_cast<std::uint16_t>(rows));
        for(const auto& property:data->getProperties()){
            unsigned row=0;unsigned long long column=0;
            if(!trackerLoadCellKey(property.name.toString(),row,column)||row>=rows){
                error="Invalid song pattern cell";return false;
            }
            aion::TrackerCommand command{};
            if(!property.value.isString()||!trackerParseCommandString(property.value.toString(),command)){
                error="Invalid song pattern cell";return false;
            }
            if(column<keptColumns&&!pattern.set(row,static_cast<unsigned>(column),command)){
                error="Invalid song pattern cell";return false;
            }
        }
        out.song.patterns.push_back(std::move(pattern));
    }
    if(root->hasProperty("playlist")){
        const auto playlistValue=root->getProperty("playlist");
        if(playlistValue.isArray()){
            if(const auto* entries=playlistValue.getArray())for(const auto& entry:*entries){
                double value=0;
                if(!trackerNumericInteger(entry,value)||value<0.0
                    ||value>=static_cast<double>(out.song.patterns.size()))continue;
                out.song.playlist.push_back(static_cast<std::uint16_t>(value));
                if(out.song.playlist.size()>aion::trackerMaxPlaylist){
                    error="Tracker playlist is too long";return false;
                }
            }
        }
    }
    if(out.song.playlist.empty())out.song.playlist.push_back(0);
    if(root->hasProperty("mode")){
        const auto mode=root->getProperty("mode");
        if(mode.isString()){
            const auto text=mode.toString();
            if(text=="song")out.songMode=true;
            else if(text=="pattern")out.songMode=false;
            else {error="Expected tracker mode song or pattern";return false;}
        }else if(mode.isBool())out.songMode=static_cast<bool>(mode);
        else {error="Expected tracker mode song or pattern";return false;}
    }
    if(!out.song.valid()){error="Invalid song patterns";return false;}
    out.selectedPattern=0;
    return true;
}
bool AionProcessor::publishTrackers() {
    trackerSession.song.ensureDefaults();
    trackerSession.selectedPattern=std::min<unsigned>(trackerSession.selectedPattern,
        static_cast<unsigned>(trackerSession.song.patterns.size()-1));
    return engine.publishTrackerSong(trackerSession.song,trackerSession.songMode,
        trackerSession.selectedPattern,trackerSession.revision);
}
juce::var AionProcessor::trackerStatusValue(const aion::TrackerView& view) const {
    auto* object=new juce::DynamicObject();
    object->setProperty("playing",view.playing);
    // While stopped the editing selection is authoritative; the audio view only
    // describes the last played mode and may belong to a previous session.
    object->setProperty("mode",(view.playing?view.mode==0:trackerSession.songMode)?"song":"pattern");
    object->setProperty("pattern",static_cast<int>(view.pattern));
    object->setProperty("row",static_cast<int>(view.row));
    object->setProperty("rows",static_cast<int>(view.rows));
    object->setProperty("playlistIndex",static_cast<int>(view.playlistIndex));
    object->setProperty("audioRevision",static_cast<juce::int64>(view.revision));
    object->setProperty("revision",static_cast<juce::int64>(trackerSession.revision));
    object->setProperty("epoch",static_cast<juce::int64>(trackerSession.contentEpoch));
    object->setProperty("songMode",trackerSession.songMode);
    object->setProperty("selectedPattern",static_cast<int>(trackerSession.selectedPattern));
    object->setProperty("patternCount",static_cast<int>(trackerSession.song.patterns.size()));
    object->setProperty("playlistLength",static_cast<int>(trackerSession.song.playlist.size()));
    return juce::var(object);
}
juce::var AionProcessor::trackerSongValue() const {
    auto* root=new juce::DynamicObject();
    root->setProperty("version",1);
    root->setProperty("type","ascii_tracker_song");
    root->setProperty("loopColumns",static_cast<int>(aion::trackerLoopColumns));
    root->setProperty("droneColumns",0);
    root->setProperty("bpm",latest.sync.settings.bpm);
    auto* signature=new juce::DynamicObject();
    signature->setProperty("num",static_cast<int>(latest.sync.settings.numerator));
    signature->setProperty("den",static_cast<int>(latest.sync.settings.denominator));
    root->setProperty("timeSig",juce::var(signature));
    juce::Array<juce::var> playlist;
    for(const auto index:trackerSession.song.playlist)playlist.add(static_cast<int>(index));
    root->setProperty("playlist",playlist);
    juce::Array<juce::var> patterns;
    for(const auto& pattern:trackerSession.song.patterns){
        auto* node=new juce::DynamicObject();
        node->setProperty("rows",static_cast<int>(pattern.rows));
        auto* data=new juce::DynamicObject();
        for(unsigned row=0;row<pattern.rows;++row)
            for(unsigned column=0;column<aion::trackerLoopColumns;++column){
                const auto command=pattern.at(row,column);
                if(command!=aion::TrackerCommand::none)
                    data->setProperty(juce::String(row)+"_"+juce::String(column),aion::trackerCommandName(command));
            }
        node->setProperty("data",juce::var(data));
        patterns.add(juce::var(node));
    }
    root->setProperty("patterns",patterns);
    return juce::var(root);
}
bool AionProcessor::trackerRequest(const juce::var& request,juce::DynamicObject& result,
                                   const aion::TrackerView& view) {
    const auto action=request.getProperty("action",{}).toString();
    if(action.isEmpty()||action=="get"||action=="status"){
        result.setProperty("tracker",trackerStatusValue(view));
        if(action=="get")result.setProperty("song",trackerSongValue());
        return true;
    }
    if(action=="play"){
        bool nextSongMode=trackerSession.songMode;
        const auto mode=request.getProperty("mode",{});
        if(!mode.isVoid()){
            if(mode.isString()){
                const auto text=mode.toString();
                if(text=="song")nextSongMode=true;
                else if(text=="pattern")nextSongMode=false;
                else {result.setProperty("error","Expected tracker mode song or pattern");return false;}
            }else if(mode.isBool())nextSongMode=static_cast<bool>(mode);
            else {result.setProperty("error","Expected tracker mode song or pattern");return false;}
        }
        unsigned nextSelected=trackerSession.selectedPattern;
        unsigned number=0;
        if(request.getProperty("pattern",{}).isVoid()==false){
            if(!trackerUnsignedValue(request.getProperty("pattern",{}),aion::trackerMaxPatterns-1,number)
                ||number>=trackerSession.song.patterns.size()){
                result.setProperty("error","Invalid tracker pattern");return false;
            }
            nextSelected=number;
        }
        const bool hasRow=!request.getProperty("row",{}).isVoid();
        unsigned startRow=0;
        if(hasRow&&!trackerUnsignedValue(request.getProperty("row",{}),aion::trackerMaxRows-1,startRow)){
            result.setProperty("error","Invalid tracker row");return false;
        }
        const bool hasPlaylist=!request.getProperty("playlistIndex",{}).isVoid();
        unsigned startPlaylist=0;
        if(hasPlaylist&&!trackerUnsignedValue(request.getProperty("playlistIndex",{}),aion::trackerMaxPlaylist-1,startPlaylist)){
            result.setProperty("error","Invalid tracker playlist position");return false;
        }
        if(engine.generation()==0){result.setProperty("error","Audio is not prepared");return false;}
        const bool changed=nextSongMode!=trackerSession.songMode||nextSelected!=trackerSession.selectedPattern;
        const auto nextRevision=trackerSession.revision+(changed?1u:0u);
        // Queue admission and snapshot publication are one transaction: a
        // queue-full/song-too-large rejection leaves persisted mode/selection
        // and the live snapshot untouched.
        const auto admitted=engine.startTrackerSong(trackerSession.song,nextSongMode,nextSelected,
            nextRevision,nextSelected,startRow,startPlaylist,!hasRow,!hasPlaylist);
        if(admitted!=aion::Engine::TrackerStartResult::accepted){
            result.setProperty("error",admitted==aion::Engine::TrackerStartResult::queueFull
                ?"Tracker transport queue is full":"Tracker song is too large");
            return false;
        }
        trackerSession.songMode=nextSongMode;
        trackerSession.selectedPattern=nextSelected;
        trackerSession.revision=nextRevision;
        result.setProperty("started",true);
        result.setProperty("tracker",trackerStatusValue(view));
        return true;
    }
    if(action=="stop"){
        engine.stopTracker();
        result.setProperty("stopped",true);
        return true;
    }
    if(action=="pause"){
        engine.pauseTracker();
        result.setProperty("paused",true);
        return true;
    }
    if(action=="clear"){
        engine.stopTracker();
        trackerSession.song=aion::TrackerSong{};
        trackerSession.song.ensureDefaults();
        trackerSession.songMode=true;
        trackerSession.selectedPattern=0;
        ++trackerSession.revision;
        ++trackerSession.contentEpoch;
        if(!publishTrackers()){result.setProperty("error","Tracker song is too large");return false;}
        result.setProperty("tracker",trackerStatusValue(view));
        return true;
    }
    if(action=="setPattern"){
        unsigned index=0;
        if(!trackerUnsignedValue(request.getProperty("index",{}),aion::trackerMaxPatterns-1,index)){
            result.setProperty("error","Invalid tracker pattern index");return false;
        }
        if(index>trackerSession.song.patterns.size()){
            result.setProperty("error","Tracker patterns must be contiguous");return false;
        }
        aion::TrackerPattern pattern;
        unsigned rowCount=16;
        if(!request.getProperty("rows",{}).isVoid()
            &&(!trackerUnsignedValue(request.getProperty("rows",{}),aion::trackerMaxRows,rowCount)||rowCount<1)){
            result.setProperty("error","Pattern rows must be between 1 and 512");return false;
        }
        pattern.resize(static_cast<std::uint16_t>(rowCount));
        juce::String reason;
        if(!trackerParsePatternData(request.getProperty("data",{}),pattern,reason)){
            result.setProperty("error",reason);return false;
        }
        if(index==trackerSession.song.patterns.size())trackerSession.song.patterns.push_back(pattern);
        else trackerSession.song.patterns[index]=pattern;
        ++trackerSession.revision;
        if(!publishTrackers()){result.setProperty("error","Tracker song is too large");return false;}
        result.setProperty("tracker",trackerStatusValue(view));
        return true;
    }
    if(action=="addPattern"){
        if(trackerSession.song.patterns.size()>=aion::trackerMaxPatterns){
            result.setProperty("error","At most 64 tracker patterns are supported");return false;
        }
        aion::TrackerPattern pattern;pattern.resize(16);
        trackerSession.song.patterns.push_back(pattern);
        trackerSession.selectedPattern=static_cast<unsigned>(trackerSession.song.patterns.size()-1);
        ++trackerSession.revision;
        if(!publishTrackers()){result.setProperty("error","Tracker song is too large");return false;}
        result.setProperty("tracker",trackerStatusValue(view));
        return true;
    }
    if(action=="deletePattern"){
        if(trackerSession.song.patterns.size()<=1){
            result.setProperty("error","At least one tracker pattern is required");return false;
        }
        unsigned index=0;
        if(!trackerUnsignedValue(request.getProperty("index",{}),aion::trackerMaxPatterns-1,index)
            ||index>=trackerSession.song.patterns.size()){
            result.setProperty("error","Invalid tracker pattern index");return false;
        }
        trackerSession.song.patterns.erase(trackerSession.song.patterns.begin()+index);
        const auto replacement=std::min<unsigned>(index,static_cast<unsigned>(trackerSession.song.patterns.size()-1));
        for(auto& entry:trackerSession.song.playlist){
            if(entry<index)continue;
            if(entry>index)--entry;else entry=static_cast<std::uint16_t>(replacement);
        }
        trackerSession.song.ensureDefaults();
        trackerSession.selectedPattern=replacement;
        ++trackerSession.revision;
        if(!publishTrackers()){result.setProperty("error","Tracker song is too large");return false;}
        result.setProperty("tracker",trackerStatusValue(view));
        return true;
    }
    if(action=="clonePattern"){
        if(trackerSession.song.patterns.size()>=aion::trackerMaxPatterns){
            result.setProperty("error","At most 64 tracker patterns are supported");return false;
        }
        unsigned index=0;
        if(!trackerUnsignedValue(request.getProperty("index",{}),aion::trackerMaxPatterns-1,index)
            ||index>=trackerSession.song.patterns.size()){
            result.setProperty("error","Invalid tracker pattern index");return false;
        }
        trackerSession.song.patterns.push_back(trackerSession.song.patterns[index]);
        trackerSession.selectedPattern=static_cast<unsigned>(trackerSession.song.patterns.size()-1);
        ++trackerSession.revision;
        if(!publishTrackers()){result.setProperty("error","Tracker song is too large");return false;}
        result.setProperty("tracker",trackerStatusValue(view));
        return true;
    }
    if(action=="addRow"){
        unsigned index=0;
        if(!trackerUnsignedValue(request.getProperty("index",{}),aion::trackerMaxPatterns-1,index)
            ||index>=trackerSession.song.patterns.size()){
            result.setProperty("error","Invalid tracker pattern index");return false;
        }
        auto& pattern=trackerSession.song.patterns[index];
        if(pattern.rows>=aion::trackerMaxRows){
            result.setProperty("error","Maximum 512 rows per pattern");return false;
        }
        aion::TrackerPattern grown;grown.resize(static_cast<std::uint16_t>(pattern.rows+1));
        for(unsigned row=0;row<pattern.rows;++row)
            for(unsigned column=0;column<aion::trackerLoopColumns;++column)
                (void)grown.set(row,column,pattern.at(row,column));
        pattern=std::move(grown);
        ++trackerSession.revision;
        if(!publishTrackers()){result.setProperty("error","Tracker song is too large");return false;}
        result.setProperty("tracker",trackerStatusValue(view));
        return true;
    }
    if(action=="setPlaylist"){
        const auto value=request.getProperty("playlist",{});
        if(!value.isArray()){result.setProperty("error","Expected tracker playlist");return false;}
        std::vector<std::uint16_t> next;
        const auto* entries=value.getArray();
        if(entries==nullptr){result.setProperty("error","Expected tracker playlist");return false;}
        for(const auto& entry:*entries){
            double number=0;
            if(!droneInteger(entry,number))continue; // Original normalize filters nonnumbers.
            if(number<0||number>=static_cast<double>(trackerSession.song.patterns.size()))continue;
            next.push_back(static_cast<std::uint16_t>(number));
            if(next.size()>aion::trackerMaxPlaylist){result.setProperty("error","Tracker playlist is too long");return false;}
        }
        if(next.empty())next.push_back(0);
        trackerSession.song.playlist=std::move(next);
        ++trackerSession.revision;
        if(!publishTrackers()){result.setProperty("error","Tracker song is too large");return false;}
        result.setProperty("tracker",trackerStatusValue(view));
        return true;
    }
    if(action=="setMode"){
        const auto value=request.getProperty("mode",{});
        if(value.isString()){
            const auto text=value.toString();
            if(text=="song")trackerSession.songMode=true;
            else if(text=="pattern")trackerSession.songMode=false;
            else {result.setProperty("error","Expected tracker mode song or pattern");return false;}
        }else if(value.isBool())trackerSession.songMode=static_cast<bool>(value);
        else {result.setProperty("error","Expected tracker mode song or pattern");return false;}
        ++trackerSession.revision;
        if(!publishTrackers()){result.setProperty("error","Tracker song is too large");return false;}
        result.setProperty("tracker",trackerStatusValue(view));
        return true;
    }
    if(action=="selectPattern"){
        unsigned index=0;
        if(!trackerUnsignedValue(request.getProperty("index",{}),aion::trackerMaxPatterns-1,index)
            ||index>=trackerSession.song.patterns.size()){
            result.setProperty("error","Invalid tracker pattern index");return false;
        }
        trackerSession.selectedPattern=index;
        ++trackerSession.revision;
        if(!publishTrackers()){result.setProperty("error","Tracker song is too large");return false;}
        result.setProperty("tracker",trackerStatusValue(view));
        return true;
    }
    if(action=="setCell"||action=="clearCell"){
        unsigned patternIndex=0,row=0,column=0;
        if(!trackerUnsignedValue(request.getProperty("pattern",{}),aion::trackerMaxPatterns-1,patternIndex)
            ||patternIndex>=trackerSession.song.patterns.size()
            ||!trackerUnsignedValue(request.getProperty("row",{}),aion::trackerMaxRows-1,row)
            ||!trackerUnsignedValue(request.getProperty("column",{}),aion::trackerLoopColumns-1,column)){
            result.setProperty("error","Invalid tracker cell");return false;
        }
        auto& pattern=trackerSession.song.patterns[patternIndex];
        if(row>=pattern.rows){result.setProperty("error","Invalid tracker cell row");return false;}
        aion::TrackerCommand command=aion::TrackerCommand::none;
        if(action=="setCell"){
            const auto value=request.getProperty("command",{});
            if(!value.isString()||!trackerParseCommandString(value.toString(),command)){
                result.setProperty("error","Unknown tracker command");return false;
            }
        }
        (void)pattern.set(row,column,command);
        ++trackerSession.revision;
        if(!publishTrackers()){result.setProperty("error","Tracker song is too large");return false;}
        result.setProperty("tracker",trackerStatusValue(view));
        return true;
    }
    if(action=="load"){
        if(projectOpenAvailable(projectOpenState)){
            result.setProperty("error","Project open is active; wait and retry");return false;
        }
        TrackerSession next;
        juce::String reason;
        if(!trackerParseLoadSong(request.getProperty("song",{}),trackerSession.songMode,next,reason)){
            result.setProperty("error",reason);return false;
        }
        next.revision=trackerSession.revision+1;
        next.contentEpoch=trackerSession.contentEpoch+1;
        next.selectedPattern=0;
        if(!engine.stageTrackerSong(next.song,next.songMode,0,next.revision)){
            result.setProperty("error","Tracker song is too large");return false;
        }
        const bool prepared=engine.generation()!=0;
        if(prepared&&!engine.canEnqueueLoop()){
            result.setProperty("error","Audio command queue is full");return false;
        }
        // The whole document validated and staged before any live mutation.
        // Fence old tracker rows BEFORE the internal preserveTracker stopAll
        // barrier enters the audio FIFO: an interleaved callback must never
        // execute an old-song row after stopAll in the same or next callback.
        engine.stopTracker();
        if(prepared){
            const auto requestId=nextRequest+1;
            if(!dispatchLoopBarrier(aion::LoopAction::stopAll,0,requestId,engine.generation(),0.0f,true)){
                result.setProperty("error","Audio command queue is full");return false;
            }
            lastOrdinaryRequest=nextRequest=requestId;
        }
        if(trackerLoadDispatchHook)trackerLoadDispatchHook();
        // Stop loops/drones, reset/select pattern zero, publish once.
        trackerSession=std::move(next);
        engine.publishStagedTrackerSong();
        for(unsigned id=0;id<droneSession.count;++id){
            droneSession.drones[id].render.playing=false;
            ++droneSession.drones[id].render.stopEpoch;
        }
        publishDroneSettings();
        aion::TrackerView resetView{};
        resetView.pattern=0;resetView.row=0;resetView.playlistIndex=0;
        resetView.rows=trackerSession.song.patterns.empty()?0:trackerSession.song.patterns[0].rows;
        resetView.revision=trackerSession.revision;
        result.setProperty("tracker",trackerStatusValue(resetView));
        result.setProperty("song",trackerSongValue());
        return true;
    }
    if(action=="save"){
        result.setProperty("song",trackerSongValue());
        return true;
    }
    result.setProperty("error","Unknown tracker action");
    return false;
}
void AionProcessor::saveTracker(juce::ValueTree& state) {
    trackerSession.song.ensureDefaults();
    state.removeChild(state.getChildWithName("TrackerState"),nullptr);
    juce::ValueTree root("TrackerState");
    root.setProperty("version",1,nullptr);
    root.setProperty("mode",trackerSession.songMode?0:1,nullptr);
    root.setProperty("pattern",static_cast<int>(trackerSession.selectedPattern),nullptr);
    root.setProperty("revision",static_cast<juce::int64>(trackerSession.revision),nullptr);
    juce::String playlist;
    for(std::size_t i=0;i<trackerSession.song.playlist.size();++i){
        if(i)playlist+=",";
        playlist+=juce::String(static_cast<int>(trackerSession.song.playlist[i]));
    }
    juce::ValueTree sequence("Playlist");
    sequence.setProperty("data",playlist,nullptr);
    root.appendChild(sequence,nullptr);
    for(std::size_t index=0;index<trackerSession.song.patterns.size();++index){
        const auto& pattern=trackerSession.song.patterns[index];
        juce::ValueTree node("Pattern");
        node.setProperty("id",static_cast<int>(index),nullptr);
        node.setProperty("rows",static_cast<int>(pattern.rows),nullptr);
        juce::String data;
        data.preallocateBytes(static_cast<std::size_t>(pattern.rows)*aion::trackerLoopColumns);
        for(unsigned row=0;row<pattern.rows;++row)
            for(unsigned column=0;column<aion::trackerLoopColumns;++column)
                data+=aion::trackerCommandCode(pattern.at(row,column));
        node.setProperty("data",data,nullptr);
        root.appendChild(node,nullptr);
    }
    state.appendChild(root,nullptr);
}
bool AionProcessor::readTracker(const juce::ValueTree& state,TrackerSession& restored) {
    restored=TrackerSession{};
    restored.song.ensureDefaults();
    unsigned sections=0;
    for(const auto& child:state)if(child.hasType("TrackerState"))++sections;
    if(sections>1)return false;
    const auto root=state.getChildWithName("TrackerState");
    if(!root.isValid())return true; // Older session: empty tracker.
    double version=0;
    if(!droneInteger(root.getProperty("version"),version)||version!=1)return false;
    double mode=0,pattern=0,revision=0;
    if(!droneInteger(root.getProperty("mode"),mode)||(mode!=0&&mode!=1))return false;
    if(!droneInteger(root.getProperty("pattern"),pattern)||pattern<0||pattern>static_cast<double>(aion::trackerMaxPatterns-1))return false;
    if(!droneInteger(root.getProperty("revision"),revision)||revision<0||revision>4294967295.0)return false;
    TrackerSession next;
    next.songMode=mode==0;
    next.revision=static_cast<std::uint32_t>(revision);
    unsigned patternNodes=0,playlistNodes=0;
    for(const auto& child:root){
        if(child.hasType("Pattern")){
            ++patternNodes;
            if(patternNodes>aion::trackerMaxPatterns)return false;
            double id=0,rows=0;
            if(!droneInteger(child.getProperty("id"),id)||id<0||id!=static_cast<double>(patternNodes-1))return false;
            if(!droneInteger(child.getProperty("rows"),rows)||rows<1||rows>static_cast<double>(aion::trackerMaxRows))return false;
            const auto data=child.getProperty("data");
            if(!data.isString())return false;
            const auto text=data.toString();
            if(text.length()!=static_cast<int>(rows)*static_cast<int>(aion::trackerLoopColumns))return false;
            aion::TrackerPattern rowData;
            rowData.resize(static_cast<std::uint16_t>(rows));
            for(unsigned row=0;row<rowData.rows;++row)
                for(unsigned column=0;column<aion::trackerLoopColumns;++column){
                    aion::TrackerCommand command{};
                    if(!trackerParseAsciiCode(text[static_cast<int>(row*aion::trackerLoopColumns+column)],command))return false;
                    if(!rowData.set(row,column,command))return false;
                }
            next.song.patterns.push_back(std::move(rowData));
        }else if(child.hasType("Playlist")){
            if(++playlistNodes>1||child.getNumChildren()!=0)return false;
            const auto data=child.getProperty("data");
            if(!data.isString()||data.toString().length()>4096)return false;
            const auto text=data.toString().trim();
            next.song.playlist.clear();
            if(text.isNotEmpty()){
                int start=0;
                while(start<=text.length()){
                    const int comma=text.indexOfChar(start,',');
                    const auto part=(comma<0?text.substring(start):text.substring(start,comma)).trim();
                    if(part.isEmpty()||part.length()>5)return false;
                    for(const auto character:part)if(character<'0'||character>'9')return false;
                    const int index=part.getIntValue();
                    if(index<0||index>65535)return false;
                    next.song.playlist.push_back(static_cast<std::uint16_t>(index));
                    if(next.song.playlist.size()>aion::trackerMaxPlaylist)return false;
                    if(comma<0)break;
                    start=comma+1;
                }
            }
        }else return false;
    }
    if(next.song.patterns.empty()||next.song.playlist.empty())return false;
    next.selectedPattern=static_cast<unsigned>(pattern)<next.song.patterns.size()?static_cast<unsigned>(pattern):0;
    for(const auto index:next.song.playlist)if(index>=next.song.patterns.size())return false;
    restored=std::move(next);
    return true;
}
void AionProcessor::saveDroneFreeze(juce::ValueTree& drone,const DroneFreezeModel& model) {
    juce::ValueTree freeze("Freeze");
    freeze.setProperty("version",1,nullptr);
    freeze.setProperty("active",model.active,nullptr);
    freeze.setProperty("originalPitch",model.originalPitch,nullptr);
    freeze.setProperty("scale",static_cast<int>(model.scale),nullptr);
    freeze.setProperty("midiNote",model.midiNote,nullptr);
    freeze.setProperty("morphMs",static_cast<int>(model.morphMs),nullptr);
    freeze.setProperty("source",model.sourceKind==1?"sampler":"loop",nullptr);
    freeze.setProperty("sourceTrack",static_cast<int>(model.sourceTrack),nullptr);
    freeze.setProperty("regionStart",static_cast<juce::int64>(model.regionStart),nullptr);
    freeze.setProperty("sourceRevision",static_cast<juce::int64>(model.sourceRevision),nullptr);
    freeze.setProperty("sourceClearEpoch",static_cast<juce::int64>(model.sourceClearEpoch),nullptr);
    freeze.setProperty("captureRate",model.captureRate,nullptr);
    freeze.setProperty("mono",model.mono,nullptr);
    const auto encode=[](const std::vector<float>& values)->juce::String{
        if(values.empty())return {};
        const std::span<const std::uint8_t> bytes(
            reinterpret_cast<const std::uint8_t*>(values.data()),values.size()*sizeof(float));
        const auto text=aion::encodeHostedStateBase64(bytes);
        return juce::String::fromUTF8(text.data(),static_cast<int>(text.size()));
    };
    if(model.left.size()==aion::DroneSpectralFreeze::frames){
        freeze.setProperty("left",encode(model.left),nullptr);
        if(!model.mono&&model.right.size()==aion::DroneSpectralFreeze::frames)
            freeze.setProperty("right",encode(model.right),nullptr);
    }
    drone.appendChild(freeze,nullptr);
}

bool AionProcessor::readDroneFreeze(const juce::ValueTree& freeze,DroneFreezeModel& out) {
    if(!freeze.hasType("Freeze"))return false;
    double number=0;
    if(!droneInteger(freeze.getProperty("version"),number)||number!=1)return false;
    DroneFreezeModel next;
    bool flag=false;
    if(!droneBoolean(freeze.getProperty("active"),flag))return false;
    next.active=flag;
    if(!droneBoolean(freeze.getProperty("originalPitch"),flag))return false;
    next.originalPitch=flag;
    if(!droneInteger(freeze.getProperty("scale"),number)||number<0
        ||number>=static_cast<double>(aion::droneScaleTableCount))return false;
    next.scale=static_cast<unsigned>(number);
    if(!droneNumber(freeze.getProperty("midiNote"),number)||number<0.0||number>127.0)return false;
    next.midiNote=number;
    if(!droneInteger(freeze.getProperty("morphMs"),number)||number<0||number>4000)return false;
    next.morphMs=static_cast<unsigned>(number);
    const auto sourceValue=freeze.getProperty("source");
    if(!sourceValue.isString())return false;
    if(sourceValue.toString()=="loop")next.sourceKind=0;
    else if(sourceValue.toString()=="sampler")next.sourceKind=1;
    else return false;
    if(!droneInteger(freeze.getProperty("sourceTrack"),number)||number<0
        ||(next.sourceKind==0?number>=aion::LoopBank::trackCount:number>=aion::samplerCapacity))
        return false;
    next.sourceTrack=static_cast<unsigned>(number);
    if(!droneInteger(freeze.getProperty("regionStart"),number)||number<0
        ||number>static_cast<double>(0xffffffffu-aion::DroneSpectralFreeze::frames))return false;
    next.regionStart=static_cast<std::uint64_t>(number);
    if(!droneInteger(freeze.getProperty("sourceRevision"),number)||number<0)return false;
    next.sourceRevision=static_cast<std::uint64_t>(number);
    if(!droneInteger(freeze.getProperty("sourceClearEpoch"),number)||number<0)return false;
    next.sourceClearEpoch=static_cast<std::uint64_t>(number);
    if(!droneNumber(freeze.getProperty("captureRate"),number)||number<8000.0||number>192000.0)
        return false;
    next.captureRate=number;
    if(!droneBoolean(freeze.getProperty("mono"),flag))return false;
    next.mono=flag;
    const auto decodePcm=[&](const juce::var& value,std::vector<float>& target)->bool{
        if(value.isVoid())return false;
        const auto text=value.toString();
        if(text.isEmpty())return false;
        std::vector<std::uint8_t> bytes;
        if(!aion::decodeHostedStateBase64(text.toStdString(),bytes,
                aion::DroneSpectralFreeze::frames*sizeof(float)))return false;
        if(bytes.size()!=aion::DroneSpectralFreeze::frames*sizeof(float))return false;
        target.resize(aion::DroneSpectralFreeze::frames);
        std::memcpy(target.data(),bytes.data(),bytes.size());
        for(const float sample:target)
            if(!std::isfinite(sample)||std::abs(sample)>16.0f)return false;
        return true;
    };
    const auto leftValue=freeze.getProperty("left");
    const auto rightValue=freeze.getProperty("right");
    if(!leftValue.isVoid()){
        if(!decodePcm(leftValue,next.left))return false;
        if(!next.mono){
            if(rightValue.isVoid()||!decodePcm(rightValue,next.right))return false;
        }else if(!rightValue.isVoid()&&rightValue.toString().isNotEmpty())return false;
    }else if(!rightValue.isVoid()&&rightValue.toString().isNotEmpty())return false;
    if(next.active&&next.left.size()!=aion::DroneSpectralFreeze::frames)return false;
    out=std::move(next);
    return true;
}

void AionProcessor::saveDrones(juce::ValueTree& state) {
    state.removeChild(state.getChildWithName("DroneState"),nullptr);
    juce::ValueTree root("DroneState");
    root.setProperty("version",7,nullptr);
    root.setProperty("count",static_cast<int>(droneSession.count),nullptr);
    root.setProperty("editEpoch",static_cast<juce::int64>(droneSession.editEpoch),nullptr);
    for(unsigned id=0;id<droneSession.count;++id){
        const auto& model=droneSession.drones[id];
        const auto& settings=model.render;
        juce::ValueTree drone("Drone");
        drone.setProperty("id",static_cast<int>(id),nullptr);
        drone.setProperty("name",model.name,nullptr);
        if(model.synthPreset.isNotEmpty())drone.setProperty("synthPreset",model.synthPreset,nullptr);
        drone.setProperty("playing",settings.playing,nullptr);
        drone.setProperty("muted",settings.muted,nullptr);
        for(unsigned p=0;p<aion::droneParamCount;++p)
            drone.setProperty(droneParamNames[p],droneParamValue(settings,p),nullptr);
        drone.setProperty("steps",droneFloatText(settings.steps.data(),settings.steps.size()),nullptr);
        drone.setProperty("gates",droneFloatText(settings.gates.data(),settings.gates.size()),nullptr);
        drone.setProperty("vels",droneFloatText(settings.vels.data(),settings.vels.size()),nullptr);
        drone.setProperty("signalChain",model.signalChain,nullptr);
        drone.setProperty("fxStateMask",model.fxStateMask,nullptr);
        drone.setProperty("midiEnabled",model.midiEnabled,nullptr);
        drone.setProperty("fxParams",model.fxParams.isVoid()?juce::String():juce::JSON::toString(model.fxParams,false),nullptr);
        drone.setProperty("activePresets",model.activePresets.isVoid()?juce::String():juce::JSON::toString(model.activePresets,false),nullptr);
        droneSaveChain(drone,model.render.fx);
        if(id==0)saveDroneFreeze(drone,droneSession.freeze);
        root.appendChild(drone,nullptr);
    }
    root.appendChild(makeDroneSynthPresetLibraryTree(droneSession.synthPresets),nullptr);
    state.appendChild(root,nullptr);
}

bool AionProcessor::readDrones(const juce::ValueTree& state,DroneSession& restored) {
    unsigned sections=0;
    for(const auto& child:state)if(child.hasType("DroneState"))++sections;
    if(sections>1)return false;
    const auto root=state.getChildWithName("DroneState");
    restored=DroneSession{};
    if(!root.isValid())return true; // Older state has no native drone bank.
    double version=0;
    if(!droneInteger(root.getProperty("version"),version)
        ||(version<1||version>7))return false;
    double countNumber=0;
    if(!droneInteger(root.getProperty("count"),countNumber)||countNumber<1||countNumber>static_cast<double>(aion::droneCapacity))return false;
    const int count=static_cast<int>(countNumber);
    double epochNumber=0;
    if(!droneInteger(root.getProperty("editEpoch"),epochNumber)||epochNumber<0||epochNumber>4294967295.0)return false;
    DroneSession next;
    next.count=static_cast<unsigned>(count);
    next.editEpoch=static_cast<std::uint32_t>(epochNumber);
    if(version>=3){
        if(root.getNumChildren()!=count+1)return false;
        if(!parseDroneSynthPresetLibraryTree(root.getChild(root.getNumChildren()-1),next.synthPresets))return false;
    }else if(root.getNumChildren()!=count)return false;
    std::array<bool,aion::droneCapacity> seen{};
    for(int childIndex=0;childIndex<count;++childIndex){
        const auto& drone=root.getChild(childIndex);
        if(!drone.hasType("Drone"))return false;
        double idNumber=0;
        if(!droneInteger(drone.getProperty("id"),idNumber)||idNumber<0||idNumber>=count)return false;
        const int id=static_cast<int>(idNumber);
        if(seen[static_cast<unsigned>(id)])return false;
        seen[static_cast<unsigned>(id)]=true;
        auto& model=next.drones[static_cast<unsigned>(id)];
        auto& settings=model.render;
        const auto nameValue=drone.getProperty("name");
        if(!nameValue.isVoid()&&(!nameValue.isString()||nameValue.toString().getNumBytesAsUTF8()>256))return false;
        model.name=nameValue.toString();
        // Optional presentation metadata (older states omit it). Unknown/saved
        // preset names stay verbatim instead of being reinterpreted or erased.
        const auto presetValue=drone.getProperty("synthPreset");
        if(!presetValue.isVoid()&&(!presetValue.isString()||presetValue.toString().getNumBytesAsUTF8()>128))return false;
        model.synthPreset=presetValue.toString();
        // Transport is intentionally restored stopped; the reference does the same.
        settings.playing=false;
        bool muted=false;
        const auto mutedValue=drone.getProperty("muted");
        if(!mutedValue.isVoid()&&!droneBoolean(mutedValue,muted))return false;
        settings.muted=muted;
        for(unsigned p=0;p<aion::droneParamCount;++p){
            const auto key=droneParamNames[p];
            if(static_cast<aion::DroneParam>(p)==aion::DroneParam::muted)continue;
            if(!drone.hasProperty(key))continue; // Forward-compatible default for a new parameter.
            if(!droneSetParam(settings,key,drone.getProperty(key)))return false;
        }
        if(!droneReadFloatText(drone.getProperty("steps").toString(),settings.steps.data(),settings.steps.size(),0,1)
            ||!droneReadFloatText(drone.getProperty("gates").toString(),settings.gates.data(),settings.gates.size(),0,1)
            ||!droneReadFloatText(drone.getProperty("vels").toString(),settings.vels.data(),settings.vels.size(),0,1))return false;
        const auto chainValue=drone.getProperty("signalChain","QCATFODBVKZG");
        if(!chainValue.isString()||chainValue.toString().length()>32)return false;
        model.signalChain=chainValue.toString();
        double maskNumber=0;
        if(!droneInteger(drone.getProperty("fxStateMask",0),maskNumber)||maskNumber<0||maskNumber>0x7fffffff)return false;
        model.fxStateMask=static_cast<int>(maskNumber);
        bool midiEnabled=false;
        const auto midiValue=drone.getProperty("midiEnabled");
        if(!midiValue.isVoid()&&!droneBoolean(midiValue,midiEnabled))return false;
        model.midiEnabled=midiEnabled;
        for(const auto* key : {"fxParams","activePresets"}){
            const auto value=drone.getProperty(key);
            if(value.isVoid())continue;
            if(!value.isString())return false;
            const auto text=value.toString();
            if(text.isEmpty())continue;
            const auto parsed=juce::JSON::parse(text);
            if(parsed.isVoid())return false;
            if(juce::String(key)=="fxParams")model.fxParams=parsed;else model.activePresets=parsed;
        }
        // Version 2 adds the native chain; version 4 adds DroneId 0's bounded
        // spectral freeze model; version 5 appends the optional percussion model
        // parameters; version 6 appends the optional evolving-texture model
        // parameters; version 7 appends the natural model value over those same
        // percussion controls. Older entries keep neutral defaults and inactive freeze.
        const auto chain=drone.getChildWithName("Chain");
        if(version<4){
            if(chain.isValid()){
                if(drone.getNumChildren()!=1)return false;
                if(!droneReadChain(chain,settings.fx))return false;
            }else if(drone.getNumChildren()!=0)return false;
        }else{
            if(!chain.isValid()||!droneReadChain(chain,settings.fx))return false;
            const auto freezeNode=drone.getChildWithName("Freeze");
            if(id==0){
                if(!freezeNode.isValid()||drone.getNumChildren()!=2)return false;
                if(!readDroneFreeze(freezeNode,next.freeze))return false;
            }else{
                if(freezeNode.isValid()||drone.getNumChildren()!=1)return false;
            }
        }
        // Pre-repair v4 states saved an untouched default drone as
        // signalChain="QCATFODBVKZG" with an empty native Chain order. Reconcile
        // that legacy mismatch by adopting the displayed order into the native
        // chain; explicit empty (signalChain "" and order "") and custom matching
        // orders stay exact, while nonempty native orders stay authoritative.
        const auto nativeChainText=juce::String::fromUTF8(settings.fx.chain.codes.data(),
            static_cast<int>(settings.fx.chain.size));
        if(settings.fx.chain.size==0&&model.signalChain.isNotEmpty()){
            const auto text=model.signalChain.toStdString();
            if(text.size()<=aion::SignalChain::capacity){
                const auto healed=aion::normalizedSignalChain(text);
                if(healed.size==text.size()){
                    settings.fx.chain=healed;
                    model.signalChain=juce::String::fromUTF8(healed.codes.data(),
                        static_cast<int>(healed.size));
                }
            }
        }else{
            model.signalChain=nativeChainText;
        }
    }
    for(int id=0;id<count;++id)if(!seen[static_cast<unsigned>(id)])return false;
    restored=next;
    return true;
}

void AionProcessor::assignDroneFxRevisions(DroneSession& session,std::uint32_t baseRevision) {
    // Derive restored revisions from the live monotonic counter so they can never
    // collide with a revision the audio owner already applied. readDrones() alone
    // stages the values; the adopting message path assigns these after replacing
    // the session, keeping chainSet, copy and every restore strictly increasing.
    session.chainRevision=baseRevision;
    for(unsigned id=0;id<session.count;++id)
        session.drones[id].render.fx.revision=++session.chainRevision;
}

void AionProcessor::assignDroneParamRevisions(DroneSession& session,std::uint32_t baseRevision) {
    // Restored synth parameter revisions are freshly allocated above every live
    // value so an in-flight pre-restore preset/preset-revision request rejects.
    session.paramRevision=baseRevision;
    for(unsigned id=0;id<session.count;++id)
        session.drones[id].paramRevision=++session.paramRevision;
    session.userPresetRevision=++session.paramRevision;
}

void AionProcessor::reconcileRestoredDroneEffects(DroneSession& restored) {
    // Saved-state validation stays complete: readDrones() accepts every valid
    // saved D/B/A setting. A restored D ring or B Reverb convolution graph the
    // installed storage cannot render is prepared off audio as bounded
    // candidate(s). The saved effect is only published after the audio owner
    // adopts it; until then this drone keeps the storage it actually renders.
    // A Arp storage is fixed at prepare, so an unrenderable restored A is
    // honestly disabled and reported as refused instead of faking an enabled FX.
    droneDelayRestoreRefused=0;
    droneReverbRestoreRefused=0;
    droneArpRestoreRefused=0;
    auto& bank=engine.droneBank();
    bool pendingSlotUsed=false;
    // fxStateMask is derived UI/state metadata: whenever reconciliation keeps a
    // renderable fallback or disables an unrenderable restored effect, refresh
    // the mask from the same final settings that are published/saved.
    const auto syncMask=[&](unsigned id){
        restored.drones[id].fxStateMask=static_cast<int>(droneFxMask(restored.drones[id].render.fx));
    };
    for(unsigned id=0;id<restored.count&&id<aion::droneCapacity;++id){
        auto& fx=restored.drones[id].render.fx;
        const auto savedFx=fx;
        // Before the first prepare the restored D/B/A settings are kept verbatim
        // so prepare can build their storage; there is no installed generation
        // to compare against yet.
        const bool needArp=bank.effectsStoragePrepared()&&fx.chain.contains('A')&&fx.arp.enabled
            &&!bank.canRenderArp(id);
        const bool needDelay=bank.delayStorageReady(id)&&!bank.canRenderDelay(id,fx.delay);
        const bool needReverb=bank.effectsStoragePrepared()&&fx.chain.contains('B')&&fx.reverb.enabled
            &&!bank.canRenderReverb(id,fx.reverb);
        if(needArp){
            // No prepared Arp graph exists for this drone id: never publish an
            // enabled A that would fail closed or silently bypass; keep the
            // saved control metadata but report the refusal.
            fx.arp.enabled=false;
            droneArpRestoreRefused|=1u<<id;
        }
        if(!needDelay&&!needReverb){
            syncMask(id);
            continue;
        }
        auto desiredFx=savedFx;
        if(needArp)desiredFx.arp=fx.arp;
        auto delayFallback=[&]{
            bool kept=false;
            if(id<droneSession.count&&bank.canRenderDelay(id,droneSession.drones[id].render.fx.delay)){
                fx.delay=droneSession.drones[id].render.fx.delay;kept=true;
            }else if(bank.preparedDelaySettings(id,fx.delay))kept=true;
            // No valid ring at all: never publish an enabled D that cannot render.
            if(!kept)fx.delay.enabled=false;
        };
        auto reverbFallback=[&]{
            bool kept=false;
            if(id<droneSession.count&&bank.canRenderReverb(id,droneSession.drones[id].render.fx.reverb)){
                fx.reverb=droneSession.drones[id].render.fx.reverb;kept=true;
            }else if(bank.preparedReverbSettings(id,fx.reverb))kept=true;
            // No valid convolution graph: never publish an enabled B that cannot render.
            if(!kept)fx.reverb.enabled=false;
        };
        auto defer=[&](bool delay,bool reverb){
            deferredDroneFx[id].active=true;
            deferredDroneFx[id].delay|=delay;
            deferredDroneFx[id].reverb|=reverb;
            deferredDroneFx[id].desired=desiredFx;
        };
        if(!pendingSlotUsed){
            bool delayStaged=false,reverbStaged=false;
            if(needDelay)delayStaged=bank.stageDelayReplacement(id,savedFx.delay);
            if(needReverb)reverbStaged=bank.stageReverbReplacement(id,savedFx.reverb);
            if(delayStaged&&!bank.activateDelayReplacement(id)){
                bank.discardDelayReplacement(id);delayStaged=false;
            }
            if(reverbStaged&&!bank.activateReverbReplacement(id)){
                bank.discardReverbReplacement(id);reverbStaged=false;
            }
            if(delayStaged||reverbStaged){
                // One pending restored drone at a time; a failed component keeps
                // its honest fallback and queues behind this commit independently.
                pendingSlotUsed=true;
                auto pending=desiredFx;
                if(needDelay){
                    delayFallback();
                    if(delayStaged)pending.delay=savedFx.delay;
                    else{
                        pending.delay=fx.delay;
                        droneDelayRestoreRefused|=1u<<id;
                        defer(true,false);
                    }
                }
                if(needReverb){
                    reverbFallback();
                    if(reverbStaged)pending.reverb=savedFx.reverb;
                    else{
                        pending.reverb=fx.reverb;
                        droneReverbRestoreRefused|=1u<<id;
                        defer(false,true);
                    }
                }
                pendingDroneFx[id]=PendingDroneFx{true,pending,delayStaged,reverbStaged};
                droneFxServicePending.store(true,std::memory_order_release);
                syncMask(id);
                continue;
            }
        }
        // The single pending slot is busy or neither candidate could be staged:
        // keep renderable fallbacks, report the refusal and queue for promotion.
        if(needDelay){
            delayFallback();
            droneDelayRestoreRefused|=1u<<id;
            defer(true,false);
        }
        if(needReverb){
            reverbFallback();
            droneReverbRestoreRefused|=1u<<id;
            defer(false,true);
        }
        syncMask(id);
    }
}

void AionProcessor::reconcilePreparedDroneArpLocked() {
    // Audio prepare builds per-drone A storage from the published state. If a
    // drone's Arp storage is unavailable in this generation, never leave the
    // published chain claiming an enabled A that cannot render.
    droneArpRestoreRefused=0;
    auto& bank=engine.droneBank();
    bool changed=false;
    for(unsigned id=0;id<droneSession.count&&id<aion::droneCapacity;++id){
        auto& model=droneSession.drones[id];
        auto& fx=model.render.fx;
        if(fx.chain.contains('A')&&fx.arp.enabled&&!bank.canRenderArp(id)){
            fx.arp.enabled=false;
            fx.revision=++droneSession.chainRevision;
            model.fxStateMask=static_cast<int>(droneFxMask(fx));
            droneArpRestoreRefused|=1u<<id;
            changed=true;
        }
    }
    if(changed)publishDroneSettings();
}

// ---------------------------------------------------------------------------
// Native sampler FX chain state serialization shared by snapshot, project and
// host-state paths. Same strict field/value validation as drone FX.
// ---------------------------------------------------------------------------
juce::var samplerChainValue(const aion::SamplerFxSettings& fx) {
    auto* object = new juce::DynamicObject();
    object->setProperty("order", juce::String::fromUTF8(fx.chain.codes.data(), static_cast<int>(fx.chain.size)));
    object->setProperty("reverse", fx.reverse);
    auto effect = [&](const char* name, const auto& settings) {
        auto* entry = new juce::DynamicObject();
        entry->setProperty("enabled", settings.enabled);
        entry->setProperty("preset", static_cast<int>(settings.preset));
        entry->setProperty("values", droneValuesValue(settings.values));
        object->setProperty(name, juce::var(entry));
    };
    effect("equalizer", fx.equalizer);
    effect("compressor", fx.compressor);
    effect("dusk", fx.dusk);
    effect("zigZ", fx.zigZ);
    effect("griz", fx.griz);
    effect("reverb", fx.reverb);
    {
        auto* entry = object->getProperty("reverb").getDynamicObject();
        if (entry) {
            entry->setProperty("engine", "convolution");
            const auto& room = aion::reverbRooms[static_cast<unsigned>(fx.reverb.room)];
            entry->setProperty("room", juce::String::fromUTF8(
                room.name.data(), static_cast<int>(room.name.size())));
        }
    }
    {
        auto* entry = new juce::DynamicObject();
        entry->setProperty("enabled", fx.delay.enabled);
        entry->setProperty("preset", static_cast<int>(fx.delay.preset));
        entry->setProperty("values", droneValuesValue(fx.delay.values));
        entry->setProperty("repeatMode", fx.delay.repeatMode == aion::DelayRepeatMode::exact ? "exact" : "feedback");
        entry->setProperty("repeatCount", static_cast<int>(fx.delay.repeatCount));
        object->setProperty("delay", juce::var(entry));
    }
    juce::Array<juce::var> drives;
    for (const auto& drive : fx.drives) {
        auto* entry = new juce::DynamicObject();
        entry->setProperty("enabled", drive.enabled);
        entry->setProperty("preset", static_cast<int>(drive.preset));
        entry->setProperty("values", droneValuesValue(drive.values));
        drives.add(juce::var(entry));
    }
    object->setProperty("drives", juce::var(drives));
    return juce::var(object);
}
void samplerSaveChain(juce::ValueTree& sampler, const aion::SamplerFxSettings& fx) {
    juce::ValueTree chain("Chain");
    chain.setProperty("order", juce::String::fromUTF8(fx.chain.codes.data(), static_cast<int>(fx.chain.size)), nullptr);
    chain.setProperty("reverse", fx.reverse, nullptr);
    chain.setProperty("eq", droneValuesText(fx.equalizer.values), nullptr);
    chain.setProperty("eqEnabled", fx.equalizer.enabled, nullptr);
    chain.setProperty("eqPreset", static_cast<int>(fx.equalizer.preset), nullptr);
    chain.setProperty("compressor", droneValuesText(fx.compressor.values), nullptr);
    chain.setProperty("compressorEnabled", fx.compressor.enabled, nullptr);
    chain.setProperty("compressorPreset", static_cast<int>(fx.compressor.preset), nullptr);
    for (unsigned k = 0; k < 3; ++k) {
        const auto suffix = juce::String(k);
        chain.setProperty(("drive" + suffix).toRawUTF8(), droneValuesText(fx.drives[k].values), nullptr);
        chain.setProperty(("driveEnabled" + suffix).toRawUTF8(), fx.drives[k].enabled, nullptr);
        chain.setProperty(("drivePreset" + suffix).toRawUTF8(), static_cast<int>(fx.drives[k].preset), nullptr);
    }
    chain.setProperty("dusk", droneValuesText(fx.dusk.values), nullptr);
    chain.setProperty("duskEnabled", fx.dusk.enabled, nullptr);
    chain.setProperty("duskPreset", static_cast<int>(fx.dusk.preset), nullptr);
    chain.setProperty("delay", droneValuesText(fx.delay.values), nullptr);
    chain.setProperty("delayEnabled", fx.delay.enabled, nullptr);
    chain.setProperty("delayPreset", static_cast<int>(fx.delay.preset), nullptr);
    chain.setProperty("delayRepeatMode", fx.delay.repeatMode == aion::DelayRepeatMode::exact ? "exact" : "feedback", nullptr);
    chain.setProperty("delayRepeatCount", static_cast<int>(fx.delay.repeatCount), nullptr);
    chain.setProperty("reverb", droneValuesText(fx.reverb.values), nullptr);
    chain.setProperty("reverbEnabled", fx.reverb.enabled, nullptr);
    chain.setProperty("reverbPreset", static_cast<int>(fx.reverb.preset), nullptr);
    {
        const auto& room = aion::reverbRooms[static_cast<unsigned>(fx.reverb.room)];
        chain.setProperty("reverbRoom", juce::String::fromUTF8(
            room.name.data(), static_cast<int>(room.name.size())), nullptr);
    }
    chain.setProperty("zigZ", droneValuesText(fx.zigZ.values), nullptr);
    chain.setProperty("zigZEnabled", fx.zigZ.enabled, nullptr);
    chain.setProperty("zigZPreset", static_cast<int>(fx.zigZ.preset), nullptr);
    chain.setProperty("griz", droneValuesText(fx.griz.values), nullptr);
    chain.setProperty("grizEnabled", fx.griz.enabled, nullptr);
    chain.setProperty("grizPreset", static_cast<int>(fx.griz.preset), nullptr);
    sampler.appendChild(chain, nullptr);
}
bool samplerReadChain(const juce::ValueTree& chain, aion::SamplerFxSettings& fx) {
    if (!chain.hasType("Chain")) return false;
    const auto order = chain.getProperty("order");
    if (!order.isString()) return false;
    const auto text = order.toString().toStdString();
    if (text.size() > aion::SignalChain::capacity) return false;
    fx.chain = text.empty() ? aion::SignalChain{{}, 0} : aion::normalizedSignalChain(text);
    if (fx.chain.size != text.size()) return false;
    auto boolean = [&](const char* name, bool& target) {
        const auto value = chain.getProperty(name);
        if (value.isVoid()) return true;
        return droneBoolean(value, target);
    };
    auto preset = [&](const char* name, std::uint8_t& target) {
        const auto value = chain.getProperty(name);
        if (value.isVoid()) return true;
        double number = 0;
        if (!droneInteger(value, number) || number < 0 || number > 255) return false;
        target = static_cast<std::uint8_t>(number);
        return true;
    };
    auto values = [&](const char* name, auto& target) {
        const auto value = chain.getProperty(name);
        if (value.isVoid()) return true;
        return value.isString() && droneReadValues(value.toString(), target);
    };
    auto room = [&](const char* name, aion::ReverbRoom& target, bool& present) {
        const auto value = chain.getProperty(name);
        present = false;
        if (value.isVoid()) return true;
        if (!value.isString()) return false;
        const auto text = value.toString().toStdString();
        for (unsigned r = 0; r < aion::reverbRooms.size(); ++r)
            if (std::string_view(text) == aion::reverbRooms[r].name) {
                target = static_cast<aion::ReverbRoom>(r);
                present = true;
                return true;
            }
        return false;
    };
    fx.reverse = false;
    if (!boolean("reverse", fx.reverse)) return false;
    if (!values("eq", fx.equalizer.values) || !boolean("eqEnabled", fx.equalizer.enabled) || !preset("eqPreset", fx.equalizer.preset)) return false;
    if (!values("compressor", fx.compressor.values) || !boolean("compressorEnabled", fx.compressor.enabled) || !preset("compressorPreset", fx.compressor.preset)) return false;
    for (unsigned k = 0; k < 3; ++k) {
        const auto suffix = juce::String(k);
        if (!values(("drive" + suffix).toRawUTF8(), fx.drives[k].values)
            || !boolean(("driveEnabled" + suffix).toRawUTF8(), fx.drives[k].enabled)
            || !preset(("drivePreset" + suffix).toRawUTF8(), fx.drives[k].preset)) return false;
    }
    if (!values("dusk", fx.dusk.values) || !boolean("duskEnabled", fx.dusk.enabled) || !preset("duskPreset", fx.dusk.preset)) return false;
    if (!values("delay", fx.delay.values) || !boolean("delayEnabled", fx.delay.enabled) || !preset("delayPreset", fx.delay.preset)) return false;
    {
        const auto modeValue = chain.getProperty("delayRepeatMode");
        const auto countValue = chain.getProperty("delayRepeatCount");
        if (!modeValue.isVoid() || !countValue.isVoid()) {
            auto mode = fx.delay.repeatMode;
            unsigned count = fx.delay.repeatCount;
            if (!modeValue.isVoid()) {
                const auto text = modeValue.toString();
                if (text == "exact") mode = aion::DelayRepeatMode::exact;
                else if (text == "feedback") mode = aion::DelayRepeatMode::feedback;
                else return false;
            }
            if (!countValue.isVoid()) {
                double number = 0;
                if (!droneInteger(countValue, number) || number < 1 || number > aion::delayMaximumRepeats) return false;
                count = static_cast<unsigned>(number);
            }
            const auto savedPreset = fx.delay.preset;
            if (!aion::setDelayRepeats(fx.delay, mode, count)) return false;
            fx.delay.preset = savedPreset;
        }
    }
    fx.reverb = aion::ReverbSettings{};
    if (!values("reverb", fx.reverb.values) || !boolean("reverbEnabled", fx.reverb.enabled) || !preset("reverbPreset", fx.reverb.preset)) return false;
    {
        bool roomPresent = false;
        aion::ReverbRoom savedRoom = aion::ReverbRoom::studio;
        if (!room("reverbRoom", savedRoom, roomPresent)) return false;
        fx.reverb.engine = aion::ReverbEngine::convolution;
        fx.reverb.machinePreset = 0;
        fx.reverb.plate = aion::plateDefaults();
        if (fx.reverb.preset) {
            if (fx.reverb.preset > aion::reverbPresetNames.size()) return false;
            aion::ReverbSettings expected{};
            if (!aion::applyReverbPreset(expected, fx.reverb.preset)) return false;
            if (fx.reverb.values != expected.values) return false;
            if (roomPresent && savedRoom != expected.room) return false;
            fx.reverb.convolutionPreset = fx.reverb.preset;
            fx.reverb.room = expected.room;
        } else {
            fx.reverb.convolutionPreset = 0;
            fx.reverb.room = roomPresent ? savedRoom : aion::ReverbRoom::studio;
        }
    }
    if (!values("zigZ", fx.zigZ.values) || !boolean("zigZEnabled", fx.zigZ.enabled) || !preset("zigZPreset", fx.zigZ.preset)) return false;
    if (!values("griz", fx.griz.values) || !boolean("grizEnabled", fx.griz.enabled) || !preset("grizPreset", fx.griz.preset)) return false;
    return aion::validSamplerFxSettings(fx);
}

// ---------------------------------------------------------------------------
// Native sampler foundation. The message owner keeps the reference inventory
// (ten stable IDs), names and mixer parameters; immutable PCM lives in the
// audio-owned SamplerBank clip pool. No browser AudioContext is involved.
// ---------------------------------------------------------------------------
void AionProcessor::publishSamplerFx() {
    aion::SamplerBank::FxBank settings{};
    for (unsigned id = 0; id < aion::samplerCapacity; ++id)
        settings[id] = samplerSession.samplers[id].fx;
    engine.publishSamplerFx(settings);
}
void AionProcessor::discardSamplerFxReplacements() {
    for (auto& pending : pendingSamplerFx) pending = {};
    if (auto* bank = &engine.samplerBank()) {
        bank->discardDelayReplacements();
        bank->discardReverbReplacements();
    }
}
void AionProcessor::serviceSamplerFxReplacements() {
    auto& bank = engine.samplerBank();
    for (unsigned id = 0; id < aion::samplerCapacity; ++id) {
        auto& pending = pendingSamplerFx[id];
        if (!pending.active) continue;
        const bool delayReady = !pending.waitingDelay || bank.delayReplacementState(id) == 3;
        const bool reverbReady = !pending.waitingReverb || bank.reverbReplacementState(id) == 3;
        if (!delayReady || !reverbReady) continue;
        if (pending.waitingDelay) {
            aion::DelaySettings adopted;
            if (!bank.commitDelayReplacement(id, adopted)) continue;
            pending.desired.delay = adopted;
        }
        if (pending.waitingReverb) {
            aion::ReverbSettings adopted;
            if (!bank.commitReverbReplacement(id, adopted)) continue;
            pending.desired.reverb = adopted;
        }
        if (!pending.published) {
            auto next = pending.desired;
            next.revision = ++samplerSession.chainRevision;
            samplerSession.samplers[id].fx = next;
            publishSamplerFx();
        } else {
            samplerSession.samplers[id].fx = pending.desired;
        }
        pending = {};
    }
}
void AionProcessor::restoreSamplerFx(std::uint32_t baseRevision) {
    // Allocate restored revisions above the live monotonic counter so a restore
    // or project adoption can never collide with a revision the audio owner
    // already applied (readSamplers starts each staged session at zero).
    discardSamplerFxReplacements();
    samplerSession.chainRevision = baseRevision;
    auto& bank = engine.samplerBank();
    for (unsigned id = 0; id < aion::samplerCapacity; ++id) {
        auto& fx = samplerSession.samplers[id].fx;
        fx.revision = ++samplerSession.chainRevision;
        bool delayWait = false, reverbWait = false;
        if (fx.chain.contains('D') && fx.delay.enabled && !bank.canRenderDelay(id, fx.delay)) {
            if (bank.stageDelayReplacement(id, fx.delay)) delayWait = true;
            else fx.delay.enabled = false; // Never publish an enabled effect this generation cannot render.
        }
        if (fx.chain.contains('B') && fx.reverb.enabled && !bank.canRenderReverb(id, fx.reverb)) {
            if (bank.stageReverbReplacement(id, fx.reverb)) reverbWait = true;
            else fx.reverb.enabled = false;
        }
        if ((delayWait && !bank.activateDelayReplacement(id))
            || (reverbWait && !bank.activateReverbReplacement(id))) {
            if (delayWait) bank.discardDelayReplacement(id);
            if (reverbWait) bank.discardReverbReplacement(id);
            if (delayWait) fx.delay.enabled = false;
            if (reverbWait) fx.reverb.enabled = false;
            delayWait = reverbWait = false;
        }
        pendingSamplerFx[id] = {delayWait || reverbWait, fx, delayWait, reverbWait, true};
    }
    publishSamplerFx();
}
bool AionProcessor::applySamplerFxSettings(unsigned id, aion::SamplerFxSettings next,
                                          juce::DynamicObject& result) {
    auto& pending = pendingSamplerFx[id];
    auto& bank = engine.samplerBank();
    if (pending.active) {
        result.setProperty("error", "Wait for the sampler effect replacement");
        return false;
    }
    if (!aion::validSamplerFxSettings(next)) {
        result.setProperty("error", "Invalid sampler chain settings");
        return false;
    }
    bool delayWait = false, reverbWait = false;
    if (next.chain.contains('D') && next.delay.enabled && !bank.canRenderDelay(id, next.delay)) {
        if (!bank.stageDelayReplacement(id, next.delay)) {
            result.setProperty("error", "Sampler delay needs a fresh audio prepare or more memory");
            return false;
        }
        delayWait = true;
    }
    // Deterministic message-only interleave seam: simulates an audio block
    // running between Delay staging and Reverb staging. Staged candidates are
    // invisible to the audio owner.
    if (delayWait && samplerFxAfterDelayStageHook) {
        auto hook = std::move(samplerFxAfterDelayStageHook);
        samplerFxAfterDelayStageHook = {};
        hook();
    }
    if (next.chain.contains('B') && next.reverb.enabled && !bank.canRenderReverb(id, next.reverb)) {
        if (!bank.stageReverbReplacement(id, next.reverb)) {
            if (delayWait) bank.discardDelayReplacement(id);
            result.setProperty("error", "Sampler reverb needs a fresh audio prepare or more memory");
            return false;
        }
        reverbWait = true;
    }
    if ((delayWait && !bank.activateDelayReplacement(id))
        || (reverbWait && !bank.activateReverbReplacement(id))) {
        if (delayWait) bank.discardDelayReplacement(id);
        if (reverbWait) bank.discardReverbReplacement(id);
        result.setProperty("error", "Sampler effect replacement could not be activated");
        return false;
    }
    if (delayWait || reverbWait) {
        next.revision = 0;
        pending.active = true;
        pending.desired = next;
        pending.waitingDelay = delayWait;
        pending.waitingReverb = reverbWait;
        pending.published = false;
        result.setProperty("queued", true);
        result.setProperty("chainRevision", static_cast<juce::int64>(samplerSession.samplers[id].fx.revision));
        result.setProperty("chain", samplerChainValue(samplerSession.samplers[id].fx));
        return true;
    }
    next.revision = ++samplerSession.chainRevision;
    samplerSession.samplers[id].fx = next;
    publishSamplerFx();
    result.setProperty("chainRevision", static_cast<juce::int64>(next.revision));
    result.setProperty("chain", samplerChainValue(next));
    return true;
}

void AionProcessor::publishSamplerControls() {
    // Idempotent batch: every command states an absolute value, so a partial
    // batch is simply replayed by the next service instead of being lost.
    auto& bank = engine.samplerBank();
    bool complete = true;
    for (unsigned id = 0; id < aion::samplerCapacity; ++id) {
        const auto& model = samplerSession.samplers[id];
        complete &= bank.control(aion::SamplerCommandType::volume, id, model.volume);
        complete &= bank.control(aion::SamplerCommandType::pan, id, static_cast<float>(model.pan));
        complete &= bank.control(aion::SamplerCommandType::speed, id, model.speed);
        complete &= bank.control(aion::SamplerCommandType::mute, id, 0, model.muted);
        complete &= bank.control(aion::SamplerCommandType::loop, id, 0, model.looping);
    }
    // One explicit solo owner; -1 clears it.
    complete &= bank.control(aion::SamplerCommandType::solo, 0,
                             static_cast<float>(samplerSession.soloId), true);
    samplerControlsDirty = !complete;
}

void AionProcessor::serviceSamplerPicker() {
    // Message thread only (the timer and request preamble). A host restore or
    // project adoption supersedes an intent captured under the previous session
    // even when the audio generation did not change; a reconfigure invalidates
    // an open dialog. Close the UI object outside midiSettingsMutex because
    // native dialog teardown can dispatch nested messages.
    const auto epoch = samplerPickerRestoreEpoch.load(std::memory_order_acquire);
    if (samplerChooserRestoreEpoch != epoch) {
        const bool live = samplerChooserOpen || samplerChoicePath.isNotEmpty() || samplerChooser;
        if (live) {
            cancelSamplerChooser();
            samplerChooserStatus = "Sampler load cancelled: session state restored";
        } else {
            samplerChooserStatus.clear();
        }
        samplerChooserRestoreEpoch = epoch;
        return;
    }
    if ((samplerChooserOpen || samplerChoicePath.isNotEmpty() || samplerChooser)
        && samplerChooserGeneration != engine.generation()) {
        cancelSamplerChooser();
        samplerChooserStatus = "Sampler load cancelled: audio configuration changed";
    }
}

void AionProcessor::serviceSamplers() {
    serviceSamplerPicker();
    // Message-only deterministic interleave seam: tests may commit a host
    // restore between the unlocked picker pre-check and the locked install.
    if (samplerPickerBeforeLockHook) {
        auto hook = std::move(samplerPickerBeforeLockHook);
        samplerPickerBeforeLockHook = {};
        hook();
    }
    // Serialised with prepareToPlay, which holds this mutex while the Engine
    // resets the sampler bank. The audio callback itself never takes it.
    std::lock_guard guard(midiSettingsMutex);
    auto& bank = engine.samplerBank();
    bank.service();
    serviceSamplerFxReplacements();
    const auto generation = bank.generation();
    if (generation != samplerGeneration) {
        // Prepare retained the immutable clips but stopped every voice and
        // retired queued work. The session model survives, so republish it as
        // bounded commands and reconcile transport from the fresh bank.
        samplerGeneration = generation;
        for (auto& model : samplerSession.samplers) {
            model.playing = false;
            model.transportSerial = 0;
        }
        samplerControlsDirty = true;
    }
    // A project adoption owns the session between its preflight and install.
    // Publishing sampler controls or a retire batch there could fill the very
    // queue the install reserved, failing it after the audio boundary committed
    // other session state. Keep the dirty/retire intent; the next service after
    // the fence clears publishes it.
    const bool adoptionFenced = projectOpenCommitFence.load(std::memory_order_acquire);
    if (!adoptionFenced) serviceSamplerRetire();
    if (samplerControlsDirty && !adoptionFenced) publishSamplerControls();
    // A completed native picker selection is decoded and installed here, on the
    // message owner, through the same WAV decoder and clip pool as the CLI load.
    // A reconfigure owns the old intent: its generation no longer matches, so
    // the selection is retired instead of being installed into a fresh session.
    if (!adoptionFenced && samplerChoicePath.isNotEmpty()) {
        const auto path = samplerChoicePath;
        samplerChoicePath.clear();
        const auto id = samplerChooserId;
        // A host restore can commit after serviceSamplerPicker's unlocked check
        // but before this lock even when the audio generation is unchanged.
        // Re-check the restore epoch under the same mutex the restore uses;
        // retire the stale selection instead of loading it into the restored session.
        const auto restoreEpoch = samplerPickerRestoreEpoch.load(std::memory_order_acquire);
        if (restoreEpoch != samplerChooserRestoreEpoch) {
            samplerChooserRestoreEpoch = restoreEpoch;
            samplerChooserStatus = "Sampler load cancelled: session state restored";
        } else if (id < 0 || id >= static_cast<int>(aion::samplerCapacity)) {
            samplerChooserStatus = "Sampler id outside the current inventory";
        } else if (samplerChooserGeneration != engine.generation()) {
            samplerChooserStatus = "Sampler load cancelled: audio configuration changed";
        } else {
            juce::String loadError;
            samplerChooserStatus = loadSamplerFile(static_cast<unsigned>(id), path, loadError)
                ? "Sampler " + juce::String(id + 1) + " loaded" : loadError;
        }
    }
    for (unsigned id = 0; id < aion::samplerCapacity; ++id) {
        const auto stamp = bank.transportStamp(id);
        auto& model = samplerSession.samplers[id];
        // A completion keeps its take's serial; only the playing bit drops.
        // A newer command has a strictly higher serial, so it is never
        // overwritten by the previous take's completion.
        if ((stamp >> 1) >= model.transportSerial) model.playing = (stamp & 1) != 0;
    }
}

void AionProcessor::requestSamplerRetireLocked() {
    // Caller holds midiSettingsMutex. A host state carries sampler metadata
    // only, so the previous session's PCM must not stay loaded or audible.
    samplerRetirePending = true;
    auto& bank = engine.samplerBank();
    const auto applied = bank.appliedSerialValue();
    if (samplerRetireSerial != 0 && samplerRetireGeneration == bank.generation()
        && applied < samplerRetireSerial) {
        // An in-flight batch already retires every track; wait for it.
        return;
    }
    // Force a fresh reservation; a completed earlier batch must not satisfy
    // this new restore request.
    samplerRetireSerial = 0;
    samplerRetireObserved = applied;
    samplerRetireGeneration = bank.generation();
    serviceSamplerRetire();
}

void AionProcessor::serviceSamplerRetire() {
    // Caller holds midiSettingsMutex. Bounded retry: the full retire batch is
    // reserved before anything is queued, and is attempted again only when the
    // audio owner has consumed work or the bank was reprepared.
    if (!samplerRetirePending) return;
    auto& bank = engine.samplerBank();
    const auto generation = bank.generation();
    const auto applied = bank.appliedSerialValue();
    if (samplerRetireSerial != 0 && generation == samplerRetireGeneration
        && applied >= samplerRetireSerial) {
        // This batch is fully applied. Loads after it are newer intent.
        samplerRetirePending = false;
        return;
    }
    if (samplerRetireSerial != 0 && generation == samplerRetireGeneration
        && applied == samplerRetireObserved) return;
    samplerRetireObserved = applied;
    const auto serial = bank.retireAll();
    if (serial != 0) {
        samplerRetireSerial = serial;
        samplerRetireGeneration = generation;
        return;
    }
    // The batch cannot be reserved yet. Silencing the voices is still useful
    // and much smaller; the clears stay pending for a later service tick.
    (void) bank.control(aion::SamplerCommandType::stopAll, 0);
}


void AionProcessor::samplerSnapshot(juce::DynamicObject& result) {
    std::lock_guard guard(midiSettingsMutex);
    serviceSamplerFxReplacements();
    result.setProperty("samplerCount", static_cast<int>(aion::samplerCapacity));
    result.setProperty("soloId", samplerSession.soloId);
    {
        double bpm = latest.sync.settings.bpm;
        if (!std::isfinite(bpm) || bpm < 30.0 || bpm > 300.0) bpm = 120.0;
        if (bpm != samplerFullPresetBpm || !samplerFullPresetJson.isArray()) {
            samplerFullPresetBpm = bpm;
            const aion::FullPresetCompileInput input{bpm, 1u, aion::ArpVoicing::original};
            juce::Array<juce::var> entries;
            for (std::size_t i = 0; i < aion::fullPresetCount(); ++i) {
                const auto& record = aion::fullPresetAt(i);
                const auto compiled = aion::compileFullPreset(record.name, input);
                bool available = compiled.status == aion::FullPresetStatus::ready;
                std::string_view reason = compiled.reason;
                if (aion::isMusicalPreset(record.name)) {
                    aion::SamplerFxSettings adapted{};
                    available = aion::buildMusicalPresetSampler(record.name, adapted);
                    reason = available ? "curated musical preset adapted to sampler-supported effects"
                                       : "curated preset cannot be represented on this sampler";
                } else if (available && compiled.settings.arp.enabled) {
                    available = false; reason = "Arp Delay is not supported by samplers";
                } else if (available && compiled.settings.reverb.enabled
                    && compiled.settings.reverb.engine != aion::ReverbEngine::convolution) {
                    available = false; reason = "Machine Reverb is not supported by samplers";
                }
                auto* entry = new juce::DynamicObject();
                entry->setProperty("name", juce::String::fromUTF8(
                    record.name.data(), static_cast<int>(record.name.size())));
                entry->setProperty("available", available);
                entry->setProperty("status", available ? "ready"
                    : (compiled.status == aion::FullPresetStatus::needsDecision ? "needsDecision" : "invalid"));
                entry->setProperty("reason", juce::String::fromUTF8(
                    reason.data(), static_cast<int>(reason.size())));
                const auto group = aion::fullPresetGroup(record.name);
                entry->setProperty("group", juce::String::fromUTF8(group.data(), static_cast<int>(group.size())));
                entries.add(juce::var(entry));
            }
            samplerFullPresetJson = juce::var(entries);
        }
        result.setProperty("samplerFullPresets", samplerFullPresetJson);
    }
    juce::Array<juce::var> list;
    constexpr unsigned peakBins = 64;
    for (unsigned id = 0; id < aion::samplerCapacity; ++id) {
        const auto& model = samplerSession.samplers[id];
        std::uint32_t frames = 0;
        double clipRate = 0;
        std::uint64_t clipId = 0;
        const bool hasClip = engine.samplerBank().adoptedClipInfo(id, frames, clipRate, clipId);
        auto* entry = new juce::DynamicObject();
        // Presentation peaks are cached by immutable clip identity: the pad
        // waveform costs one bounded pass per new take, never per poll.
        if (hasClip) {
            if (samplerPeakClipId[id] != clipId || samplerPeaks[id].size() != peakBins) {
                std::vector<float> left, right;
                double copiedRate = 0;
                std::uint64_t copiedId = 0;
                bool mono = false;
                if (engine.samplerBank().copyAdoptedClip(id, left, right, copiedRate, copiedId, &mono)
                    && !left.empty()) {
                    std::vector<float> peaks(peakBins, 0.0f);
                    const auto count = left.size();
                    for (unsigned bin = 0; bin < peakBins; ++bin) {
                        const auto start = count * bin / peakBins;
                        const auto end = std::max<std::size_t>(start + 1, count * (bin + 1) / peakBins);
                        float peak = 0;
                        for (auto index = start; index < end && index < count; ++index)
                            peak = std::max({peak, std::abs(left[index]),
                                             index < right.size() ? std::abs(right[index]) : 0.0f});
                        peaks[bin] = peak;
                    }
                    samplerPeaks[id] = std::move(peaks);
                    samplerPeakClipId[id] = clipId;
                }
            }
            juce::Array<juce::var> peakValues;
            for (const auto value : samplerPeaks[id]) peakValues.add(value);
            entry->setProperty("waveformPeaks", juce::var(peakValues));
        } else {
            samplerPeakClipId[id] = 0;
            samplerPeaks[id].clear();
        }
        entry->setProperty("id", static_cast<int>(id));
        entry->setProperty("name", model.name);
        entry->setProperty("speed", model.speed);
        entry->setProperty("volume", model.volume);
        entry->setProperty("pan", model.pan);
        entry->setProperty("muted", model.muted);
        entry->setProperty("looping", model.looping);
        entry->setProperty("playing", model.playing);
        entry->setProperty("solo", samplerSession.soloId == static_cast<int>(id));
        entry->setProperty("hasClip", hasClip);
        entry->setProperty("clipFrames", static_cast<juce::int64>(frames));
        entry->setProperty("clipSampleRate", clipRate);
        entry->setProperty("clipId", static_cast<juce::int64>(clipId));
        entry->setProperty("state", !hasClip ? "empty" : (model.playing ? "playing" : "stopped"));
        entry->setProperty("signalChain", juce::String::fromUTF8(
            model.fx.chain.codes.data(), static_cast<int>(model.fx.chain.size)));
        entry->setProperty("chainRevision", static_cast<juce::int64>(model.fx.revision));
        entry->setProperty("chain", samplerChainValue(model.fx));
        list.add(juce::var(entry));
    }
    result.setProperty("samplers", list);
    result.setProperty("samplerChooserOpen", samplerChooserOpen);
    result.setProperty("samplerChooserId", samplerChooserId);
    result.setProperty("samplerChooserStatus", samplerChooserStatus);
}

bool AionProcessor::loadSamplerFile(unsigned id, const juce::String& path, juce::String& error) {
    const juce::File file(path);
    if (!file.existsAsFile()) { error = "Sample file not found"; return false; }
    const auto size = file.getSize();
    if (size <= 0) { error = "Sample file is empty"; return false; }
    if (size > 64ll * 1024ll * 1024ll) { error = "Sample file is too large"; return false; }
    juce::MemoryBlock bytes;
    if (!file.loadFileAsData(bytes) || bytes.getSize() == 0) { error = "Sample file could not be read"; return false; }
    const double rate = engine.sampleRate() > 0 ? engine.sampleRate() : 48000.0;
    aion::WavData decoded;
    const auto status = aion::decodeWavPcmForRate(
        std::span<const std::uint8_t>(static_cast<const std::uint8_t*>(bytes.getData()), bytes.getSize()),
        rate, aion::samplerMaxFrames, decoded);
    if (status != aion::WavDecodeStatus::ok) {
        error = juce::String("Sample rejected: ") + aion::wavDecodeStatusName(status);
        return false;
    }
    std::uint64_t clipId = 0;
    if (!engine.samplerBank().loadClip(id, std::move(decoded.left), std::move(decoded.right),
                                      decoded.sampleRate, clipId)) {
        error = "Sampler clip storage is full";
        return false;
    }
    (void)clipId;
    auto& model = samplerSession.samplers[id];
    // Preserved reference load semantics: the first ten file-name characters.
    model.name = file.getFileName().substring(0, 10);
    model.playing = false;
    // The load command is the latest transport fact for this take, and an
    // explicit new take supersedes an outstanding host-restore retire. Invalidate
    // the batch identity too: otherwise a later restore could consider an older
    // in-flight clear batch sufficient and leave this take loaded and audible.
    model.transportSerial = engine.samplerBank().lastQueuedSerial();
    samplerRetirePending = false;
    samplerRetireSerial = 0;
    samplerRetireObserved = 0;
    return true;
}

bool AionProcessor::beginSamplerChooser(unsigned id, juce::DynamicObject& result, bool launch) {
    // Message thread only. One picker at a time, like the loop WAV import; the
    // dialog and its callback are owned by this processor.
    if (samplerChooserOpen) {
        result.setProperty("error", "Sampler file chooser is already open");
        return false;
    }
    samplerChooserOpen = true;
    samplerChooserId = static_cast<int>(id);
    samplerChooserGeneration = engine.generation();
    samplerChooserRestoreEpoch = samplerPickerRestoreEpoch.load(std::memory_order_acquire);
    samplerChoicePath.clear();
    samplerChooserStatus = "Choose a WAV file for Sampler " + juce::String(id + 1);
    if (!++samplerChooserToken) ++samplerChooserToken;
    result.setProperty("chooserOpen", true);
    result.setProperty("chooserId", samplerChooserId);
    result.setProperty("chooserToken", static_cast<juce::int64>(samplerChooserToken));
    result.setProperty("chooserStatus", samplerChooserStatus);
    if (launch) launchSamplerChooser(samplerChooserToken);
    return true;
}

void AionProcessor::launchSamplerChooser(std::uint64_t token) {
    const std::weak_ptr<int> lifetime = samplerChooserLifetime;
    if (samplerPickerPathForTest.isNotEmpty()) {
        // Test-host injection delivers an explicit destination through the
        // same completion path after the choose reply is dispatched.
        const auto path = samplerPickerPathForTest;
        juce::MessageManager::callAsync([this, lifetime, token, path] {
            if (lifetime.expired()) return;
            completeSamplerChooser(token, juce::File(path));
        });
        return;
    }
    samplerChooser = std::make_unique<juce::FileChooser>(
        "Load WAV into Sampler " + juce::String(samplerChooserId + 1),
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory), "*.wav");
    samplerChooser->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this, lifetime, token](const juce::FileChooser& chooser) {
            if (lifetime.expired()) return;
            completeSamplerChooser(token, chooser.getResult());
        });
}

void AionProcessor::completeSamplerChooser(std::uint64_t token, const juce::File& selected) {
    // Message thread. A superseded or cancelled intent touches nothing; the
    // generation is re-checked when the service consumes the path.
    if (!token || token != samplerChooserToken || !samplerChooserOpen) return;
    samplerChooserOpen = false;
    samplerChooser.reset();
    const auto path = selected.getFullPathName();
    if (path.isEmpty() || !selected.existsAsFile()) {
        samplerChooserStatus = "Sampler file selection cancelled";
        return;
    }
    samplerChoicePath = path;
    samplerChooserStatus = "Loading " + selected.getFileName();
}

void AionProcessor::cancelSamplerChooser() {
    // Message thread only (editor close, explicit cancel, restore/reconfigure or
    // owner destruction).
    if (!samplerChooserOpen && samplerChoicePath.isEmpty()) return;
    samplerChooserOpen = false;
    if (!++samplerChooserToken) ++samplerChooserToken;
    samplerChoicePath.clear();
    samplerChooserStatus = "Sampler file selection cancelled";
    samplerChooser.reset();
}

std::uint64_t AionProcessor::beginSamplerChooserForTest(unsigned id) {
    juce::DynamicObject result;
    if (id >= aion::samplerCapacity || !beginSamplerChooser(id, result, false)) return 0;
    return samplerChooserToken;
}

void AionProcessor::completeSamplerChooserForTest(std::uint64_t token, const juce::String& path) {
    completeSamplerChooser(token, juce::File(path));
}

bool AionProcessor::samplerChooserOpenForTest() { return samplerChooserOpen; }

void AionProcessor::captureSamplerArchive(SamplerArchive& archive) {
    // Message owner only; the lock keeps a host reconfigure (which resets the
    // bank under the same mutex) from clearing storage during the copy.
    std::lock_guard guard(midiSettingsMutex);
    archive = SamplerArchive{};
    for (unsigned id = 0; id < aion::samplerCapacity; ++id) {
        auto& clip = archive[id];
        if (!engine.samplerBank().copyAdoptedClip(id, clip.left, clip.right, clip.sampleRate,
                                                 clip.clipId, &clip.mono))
            continue;
        clip.present = true;
    }
}

bool AionProcessor::preflightSamplerArchive(const SamplerArchive& archive, juce::String& error) {
    // Caller holds midiSettingsMutex and is the sole message-side sampler
    // producer. Success proves the following install can publish the complete
    // batch: no data rejection, no slot exhaustion and no queue/record overflow.
    auto& bank = engine.samplerBank();
    unsigned present = 0;
    for (const auto& clip : archive) {
        if (!clip.present) continue;
        ++present;
        if (clip.left.empty() || clip.left.size() > aion::samplerMaxFrames
            || (!clip.right.empty() && clip.right.size() != clip.left.size())
            || !(clip.sampleRate > 0) || !std::isfinite(clip.sampleRate)) {
            error = "Sampler archive contains invalid audio";
            return false;
        }
        for (const auto sample : clip.left)
            if (!std::isfinite(sample)) { error = "Sampler archive contains invalid audio"; return false; }
        for (const auto sample : clip.right)
            if (!std::isfinite(sample)) { error = "Sampler archive contains invalid audio"; return false; }
    }
    const unsigned clears = aion::samplerCapacity - present;
    // A replaced clip retires its old slot only after the audio owner adopts the
    // new one, so this transaction can use only currently free slots.
    if (present > bank.freeSlots()) { error = "Sampler storage is full"; return false; }
    // With one message-side producer a successful reservation makes every
    // following push infallible, so saturation rejects the whole install instead
    // of leaving stale or partially replaced takes.
    if (!bank.canQueue(present + clears, present + clears)) {
        error = "Sampler command queue is full";
        return false;
    }
    error = {};
    return true;
}

bool AionProcessor::installSamplerArchive(SamplerArchive& archive, juce::String& error) {
    auto& bank = engine.samplerBank();
    if (!preflightSamplerArchive(archive, error)) return false;
    for (unsigned id = 0; id < aion::samplerCapacity; ++id) {
        auto& clip = archive[id];
        if (!clip.present) continue;
        std::uint64_t installedId = 0;
        std::vector<float> right = clip.mono ? std::vector<float>{} : std::move(clip.right);
        if (!bank.loadClip(id, std::move(clip.left), std::move(right), clip.sampleRate, installedId)) {
            jassertfalse; // The preflight above reserves this complete batch.
            error = "Sampler archive could not be installed";
            return false;
        }
        (void)installedId;
    }
    // Retire the samplers this archive leaves empty only after every staged clip
    // is owned, and never ignore a rejected clear: the archive then says empty
    // while the old take would remain audible.
    for (unsigned id = 0; id < aion::samplerCapacity; ++id) {
        if (archive[id].present) continue;
        if (!bank.control(aion::SamplerCommandType::clear, id)) {
            jassertfalse; // The preflight above reserves this complete batch.
            error = "Sampler archive could not be installed";
            return false;
        }
    }
    // An accepted archive is the new audio authority. It also supersedes any
    // in-flight host-restore retire batch: its clears must never be considered
    // satisfied by an older batch while these new takes are queued behind it.
    samplerRetirePending = false;
    samplerRetireSerial = 0;
    samplerRetireObserved = 0;
    return true;
}

bool AionProcessor::samplerRequest(const juce::var& request, juce::DynamicObject& result) {
    const auto action = request.getProperty("action", "get").toString();
    if (action == "get" || action == "status") { samplerSnapshot(result); return true; }
    // reverse/normalize are accepted through this shared validated path; the
    // transform itself is staged as a bounded immutable-clip command.
    // A queued or stale bridge request must not mutate sampler state after an
    // audio reconfigure, and a direct request past its deadline must not apply.
    // Match the shared durable-command envelope used by the loop path.
    const auto generation = request.getProperty("generation", {});
    const auto validatedGeneration = engine.generation();
    if (!generation.isInt() || static_cast<int>(generation) != static_cast<int>(validatedGeneration)
        || validatedGeneration == 0) {
        result.setProperty("error", "Audio generation changed");
        return false;
    }
    const auto expiration = request.getProperty("expiresAt", {});
    if (!(expiration.isInt() || expiration.isInt64() || expiration.isDouble())) {
        result.setProperty("error", "Missing command expiration");
        return false;
    }
    const double expiresAt = static_cast<double>(expiration);
    const auto now = static_cast<double>(juce::Time::currentTimeMillis());
    if (!std::isfinite(expiresAt) || expiresAt < now || expiresAt > now + 5000.0) {
        result.setProperty("error", "Command expired; refresh state before retrying");
        return false;
    }
    const auto idValue = request.getProperty("id", 0);
    if (!idValue.isInt()) { result.setProperty("error", "Expected integer sampler id"); return false; }
    const int requestedId = static_cast<int>(idValue);
    if (requestedId < 0 || requestedId >= static_cast<int>(aion::samplerCapacity)) {
        result.setProperty("error", "Sampler id outside the current inventory");
        return false;
    }
    const auto id = static_cast<unsigned>(requestedId);
    // File-picker intent stays outside midiSettingsMutex: native dialog
    // teardown can dispatch nested messages, and its completion only stores a
    // path for the ordinary sampler service to install.
    if (action == "choose") return beginSamplerChooser(id, result);
    if (action == "chooserStatus" || action == "chooserCancel") {
        if (action == "chooserCancel") cancelSamplerChooser();
        result.setProperty("chooserOpen", samplerChooserOpen);
        result.setProperty("chooserId", samplerChooserId);
        result.setProperty("chooserStatus", samplerChooserStatus);
        return true;
    }
    std::lock_guard guard(midiSettingsMutex);
    // prepareToPlay can complete between the envelope check above and this lock,
    // holding the same mutex while the Engine resets the sampler bank. Re-check
    // the validated generation here: SamplerBank stamps commands with its
    // current generation, so a stale request must never mutate a fresh one.
    if (engine.generation() != validatedGeneration) {
        result.setProperty("error", "Audio generation changed");
        return false;
    }
    auto& model = samplerSession.samplers[id];
    auto& bank = engine.samplerBank();
    serviceSamplerFxReplacements();
    if (action == "chainGet" || action == "chainSet" || action == "chainPreset"
        || action == "chainPresetById" || action == "chainReset" || action == "fullPreset") {
        if (action == "chainGet") {
            result.setProperty("chainRevision", static_cast<juce::int64>(model.fx.revision));
            result.setProperty("chain", samplerChainValue(model.fx));
            result.setProperty("signalChain", juce::String::fromUTF8(
                model.fx.chain.codes.data(), static_cast<int>(model.fx.chain.size)));
            result.setProperty("queued", pendingSamplerFx[id].active);
            return true;
        }
        if (pendingSamplerFx[id].active) {
            result.setProperty("error", "Wait for the sampler effect replacement");
            return false;
        }
        const auto expected = request.getProperty("expectedRevision", {});
        if (!expected.isVoid() && (!(expected.isInt() || expected.isInt64())
                || static_cast<juce::int64>(expected) < 0
                || static_cast<juce::int64>(expected) != static_cast<juce::int64>(model.fx.revision))) {
            result.setProperty("error", "Sampler FX changed; retry the edit");
            return false;
        }
        auto next = model.fx;
        if (action == "chainReset") {
            next = aion::SamplerFxSettings{};
            // chainReset remains the explicit empty/bypass chain; the default
            // chain is only seeded for new or legacy-missing samplers.
            next.chain = aion::SignalChain{{}, 0};
        } else if (action == "fullPreset") {
            const auto nameValue = request.getProperty("name", {});
            if (!nameValue.isString()) {
                result.setProperty("error", "Expected factory full preset name"); return false;
            }
            const auto nameText = nameValue.toString().toStdString();
            if (nameText.empty() || nameText.size() > 128) {
                result.setProperty("error", "Invalid factory full preset name"); return false;
            }
            if (aion::isMusicalPreset(nameText)) {
                if (!aion::buildMusicalPresetSampler(nameText, next)) {
                    result.setProperty("error", "Curated full preset is not supported by samplers");
                    return false;
                }
            } else {
            double bpm = latest.sync.settings.bpm;
            if (!std::isfinite(bpm) || bpm < 30.0 || bpm > 300.0) bpm = 120.0;
            const aion::FullPresetCompileInput input{bpm, 1u, aion::ArpVoicing::original};
            const auto compiled = aion::compileFullPreset(nameText, input);
            if (compiled.status != aion::FullPresetStatus::ready) {
                result.setProperty("error", juce::String::fromUTF8(
                    compiled.reason.data(), static_cast<int>(compiled.reason.size())));
                return false;
            }
            if (compiled.settings.arp.enabled) {
                result.setProperty("error", "Full preset needs Arp Delay, which samplers do not support");
                return false;
            }
            if (compiled.settings.reverb.enabled
                && compiled.settings.reverb.engine != aion::ReverbEngine::convolution) {
                result.setProperty("error", "Full preset needs Machine Reverb, which samplers do not support");
                return false;
            }
            next = aion::SamplerFxSettings{};
            next.chain = compiled.settings.chain;
            next.equalizer = compiled.settings.eq;
            next.compressor = compiled.settings.compressor;
            next.drives = compiled.settings.drives;
            next.delay = compiled.settings.delay;
            next.reverb = compiled.settings.reverb;
            next.reverb.engine = aion::ReverbEngine::convolution;
            next.dusk = compiled.settings.dusk;
            next.zigZ = compiled.settings.zigZ;
            next.griz = compiled.settings.griz;
            next.reverse = false;
            }
        } else if (action == "chainSet") {
            const auto order = request.getProperty("order", {});
            if (!order.isVoid()) {
                if (!order.isString() || order.toString().getNumBytesAsUTF8() > 256) {
                    result.setProperty("error", "Expected bounded chain text"); return false;
                }
                const auto text = order.toString().toUpperCase().toStdString();
                next.chain = text.empty() ? aion::SignalChain{{}, 0} : aion::normalizedSignalChain(text);
                if (next.chain.size != text.size()) {
                    result.setProperty("error", "Chain contains an unknown or duplicate letter"); return false;
                }
            }
            const auto effectValue = request.getProperty("effect", {});
            if (!effectValue.isVoid()) {
                if (!effectValue.isString()) {
                    result.setProperty("error", "Expected effect name"); return false;
                }
                const auto effect = effectValue.toString();
                auto enabled = [&](bool& target) {
                    const auto value = request.getProperty("enabled", {});
                    if (value.isVoid()) return true;
                    if (!value.isBool()) return false;
                    target = static_cast<bool>(value);
                    return true;
                };
                auto presetId = [&](int& target) {
                    const auto value = request.getProperty("preset", {});
                    if (value.isVoid()) return true;
                    if (!value.isInt() || static_cast<int>(value) < 0) return false;
                    target = static_cast<int>(value);
                    return true;
                };
                auto values = [&](auto& target) {
                    const auto value = request.getProperty("values", {});
                    if (value.isVoid()) return true;
                    if (!value.isArray() || value.size() != static_cast<int>(target.size())) return false;
                    for (int i = 0; i < value.size(); ++i) {
                        const auto element = value[i];
                        if (!(element.isInt() || element.isDouble())) return false;
                        const double number = static_cast<double>(element);
                        if (!std::isfinite(number)) return false;
                        target[static_cast<std::size_t>(i)] =
                            static_cast<typename std::decay_t<decltype(target)>::value_type>(number);
                    }
                    return true;
                };
                const auto resetValue = request.getProperty("reset", false);
                if (!resetValue.isBool()) {
                    result.setProperty("error", "Expected effect reset boolean"); return false;
                }
                const bool reset = static_cast<bool>(resetValue);
                int preset = 0;
                if (effect == "reverse") {
                    if (reset) next.reverse = false;
                    if (!enabled(next.reverse)) {
                        result.setProperty("error", "Invalid sampler reverse edit"); return false;
                    }
                } else if (effect == "equalizer" || effect == "eq") {
                    if (reset) { next.equalizer.values = aion::eqDefaults(); next.equalizer.preset = 0; }
                    if (!enabled(next.equalizer.enabled) || !presetId(preset) || !values(next.equalizer.values)) {
                        result.setProperty("error", "Invalid equalizer edit"); return false;
                    }
                    if (preset) {
                        if (preset > static_cast<int>(aion::eqPresetNames.size())) {
                            result.setProperty("error", "Unknown equalizer preset"); return false;
                        }
                        next.equalizer.values = aion::eqPresetValues(static_cast<unsigned>(preset));
                        next.equalizer.preset = static_cast<std::uint8_t>(preset);
                    } else if (!request.getProperty("values", {}).isVoid()) next.equalizer.preset = 0;
                    const auto widthValue = request.getProperty("width", {});
                    if (!widthValue.isVoid()) {
                        const auto* width = widthValue.getDynamicObject();
                        if (!width) {
                            result.setProperty("error", "Expected sampler EQ bandwidth object"); return false;
                        }
                        double bandNumber = 0, edge = 0;
                        if (!droneInteger(width->getProperty("band"), bandNumber)
                            || bandNumber < 1 || bandNumber > 6
                            || !droneNumber(width->getProperty("edge"), edge)) {
                            result.setProperty("error", "Invalid sampler EQ bandwidth edit"); return false;
                        }
                        const auto band = static_cast<unsigned>(bandNumber);
                        const double rate = latest.sampleRate > 0 && std::isfinite(latest.sampleRate)
                            ? latest.sampleRate : 48000.0;
                        float q = 0;
                        if (!aion::eqPeakQ(next.equalizer.values[3 + 3 * (band - 1)], edge, rate, q)) {
                            result.setProperty("error", "Invalid sampler EQ bandwidth edge"); return false;
                        }
                        next.equalizer.values[3 + 3 * (band - 1) + 2] = q;
                        next.equalizer.preset = 0;
                    }
                } else if (effect == "compressor" || effect == "comp") {
                    if (reset) { next.compressor.values = aion::compressorDefaults(); next.compressor.preset = 0; }
                    if (!enabled(next.compressor.enabled) || !presetId(preset) || !values(next.compressor.values)) {
                        result.setProperty("error", "Invalid compressor edit"); return false;
                    }
                    if (preset) {
                        if (!aion::compressorPreset(static_cast<unsigned>(preset), next.compressor.values)) {
                            result.setProperty("error", "Unknown compressor preset"); return false;
                        }
                        next.compressor.preset = static_cast<std::uint8_t>(preset);
                    } else if (!request.getProperty("values", {}).isVoid()) next.compressor.preset = 0;
                } else if (effect == "drive" || effect == "distortion" || effect == "overdrive" || effect == "fuzz") {
                    unsigned index = 0;
                    if (effect == "overdrive") index = 1;
                    else if (effect == "fuzz") index = 2;
                    else {
                        const auto indexValue = request.getProperty("index", 0);
                        if (!indexValue.isInt() || static_cast<int>(indexValue) < 0
                            || static_cast<int>(indexValue) > 2) {
                            result.setProperty("error", "Invalid drive index"); return false;
                        }
                        index = static_cast<unsigned>(static_cast<int>(indexValue));
                    }
                    auto& drive = next.drives[index];
                    if (reset) {
                        drive.values = aion::driveDefaults(static_cast<aion::DriveKind>(index)).values;
                        drive.preset = 0;
                    }
                    if (!enabled(drive.enabled) || !presetId(preset) || !values(drive.values)) {
                        result.setProperty("error", "Invalid drive edit"); return false;
                    }
                    if (preset) {
                        if (!aion::applyDrivePreset(static_cast<aion::DriveKind>(index), drive,
                                static_cast<unsigned>(preset))) {
                            result.setProperty("error", "Unknown drive preset"); return false;
                        }
                    } else if (!request.getProperty("values", {}).isVoid()) drive.preset = 0;
                } else if (effect == "dusk") {
                    if (reset) { next.dusk.values = aion::duskDefaults(); next.dusk.preset = 0; }
                    if (!enabled(next.dusk.enabled) || !presetId(preset) || !values(next.dusk.values)) {
                        result.setProperty("error", "Invalid dusk edit"); return false;
                    }
                    if (preset) {
                        if (!aion::applyDuskPreset(next.dusk, static_cast<unsigned>(preset))) {
                            result.setProperty("error", "Unknown dusk preset"); return false;
                        }
                    } else if (!request.getProperty("values", {}).isVoid()) next.dusk.preset = 0;
                } else if (effect == "zigZ") {
                    if (reset) { next.zigZ.values = aion::zigZDefaults(); next.zigZ.preset = 0; }
                    if (!enabled(next.zigZ.enabled) || !presetId(preset) || !values(next.zigZ.values)) {
                        result.setProperty("error", "Invalid zigZ edit"); return false;
                    }
                    if (preset) {
                        if (!aion::applyZigZPreset(next.zigZ, static_cast<unsigned>(preset))) {
                            result.setProperty("error", "Unknown zigZ preset"); return false;
                        }
                    } else if (!request.getProperty("values", {}).isVoid()) next.zigZ.preset = 0;
                } else if (effect == "griz") {
                    if (reset) { next.griz.values = aion::grizDefaults(); next.griz.preset = 0; }
                    if (!enabled(next.griz.enabled) || !presetId(preset) || !values(next.griz.values)) {
                        result.setProperty("error", "Invalid griz edit"); return false;
                    }
                    if (preset) {
                        if (!aion::applyGrizPreset(next.griz, static_cast<unsigned>(preset))) {
                            result.setProperty("error", "Unknown griz preset"); return false;
                        }
                    } else if (!request.getProperty("values", {}).isVoid()) next.griz.preset = 0;
                } else if (effect == "delay") {
                    if (reset) { next.delay.values = aion::delayDefaults(); next.delay.preset = 0; }
                    if (!enabled(next.delay.enabled) || !presetId(preset) || !values(next.delay.values)) {
                        result.setProperty("error", "Invalid delay edit"); return false;
                    }
                    if (preset) {
                        if (!aion::applyDelayPreset(next.delay, static_cast<unsigned>(preset))) {
                            result.setProperty("error", "Unknown delay preset"); return false;
                        }
                    } else if (!request.getProperty("values", {}).isVoid()) next.delay.preset = 0;
                    const auto modeValue = request.getProperty("repeatMode", {});
                    const auto countValue = request.getProperty("repeatCount", {});
                    if (!modeValue.isVoid() || !countValue.isVoid()) {
                        auto mode = next.delay.repeatMode;
                        unsigned count = next.delay.repeatCount;
                        if (!modeValue.isVoid()) {
                            if (modeValue.toString() == "exact") mode = aion::DelayRepeatMode::exact;
                            else if (modeValue.toString() == "feedback") mode = aion::DelayRepeatMode::feedback;
                            else { result.setProperty("error", "Unknown delay repeat mode"); return false; }
                        }
                        if (!countValue.isVoid()) {
                            if (!countValue.isInt() || static_cast<int>(countValue) < 1
                                || static_cast<int>(countValue) > static_cast<int>(aion::delayMaximumRepeats)) {
                                result.setProperty("error", "Invalid delay repeat count"); return false;
                            }
                            count = static_cast<unsigned>(static_cast<int>(countValue));
                        }
                        if (!aion::setDelayRepeats(next.delay, mode, count)) {
                            result.setProperty("error", "Invalid delay repeat settings"); return false;
                        }
                    }
                } else if (effect == "reverb") {
                    if (reset) {
                        next.reverb.values = aion::reverbDefaults();
                        next.reverb.room = aion::ReverbRoom::studio;
                        next.reverb.preset = 0;
                        next.reverb.convolutionPreset = 0;
                        next.reverb.machinePreset = 0;
                        next.reverb.plate = aion::plateDefaults();
                        next.reverb.engine = aion::ReverbEngine::convolution;
                    }
                    if (!request.getProperty("engine", {}).isVoid()) {
                        const auto engine = request.getProperty("engine", {});
                        if (!engine.isString() || engine.toString() != "convolution") {
                            result.setProperty("error", "Sampler reverb supports convolution engine only");
                            return false;
                        }
                    }
                    const auto presetValue = request.getProperty("preset", {});
                    if (!presetValue.isVoid()) {
                        if (presetValue.isInt()) {
                            preset = static_cast<int>(presetValue);
                            if (preset < 1 || preset > static_cast<int>(aion::reverbPresetNames.size())) {
                                result.setProperty("error", "Unknown reverb preset"); return false;
                            }
                        } else if (presetValue.isString()) {
                            const auto presetText = presetValue.toString().toStdString();
                            preset = 0;
                            for (std::size_t i = 0; i < aion::reverbPresetNames.size(); ++i)
                                if (aion::reverbPresetNames[i] == presetText) {
                                    preset = static_cast<int>(i) + 1;
                                    break;
                                }
                            if (!preset) {
                                result.setProperty("error", "Unknown reverb preset"); return false;
                            }
                        } else {
                            result.setProperty("error", "Unknown reverb preset"); return false;
                        }
                    }
                    if (!enabled(next.reverb.enabled)) {
                        result.setProperty("error", "Invalid reverb edit"); return false;
                    }
                    aion::ReverbValues requestedValues{};
                    const bool valuesPresent = !request.getProperty("values", {}).isVoid();
                    if (valuesPresent && !values(requestedValues)) {
                        result.setProperty("error", "Invalid reverb edit"); return false;
                    }
                    if (preset) {
                        // Preset selection owns values, room and both preset identities.
                        aion::ReverbSettings applied{};
                        applied.enabled = next.reverb.enabled;
                        if (!aion::applyReverbPreset(applied, static_cast<unsigned>(preset))) {
                            result.setProperty("error", "Unknown reverb preset"); return false;
                        }
                        applied.preset = static_cast<std::uint8_t>(preset);
                        applied.convolutionPreset = static_cast<std::uint8_t>(preset);
                        applied.machinePreset = 0;
                        applied.plate = aion::plateDefaults();
                        applied.engine = aion::ReverbEngine::convolution;
                        next.reverb = applied;
                    } else if (valuesPresent) {
                        next.reverb.values = requestedValues;
                        next.reverb.preset = 0;
                        next.reverb.convolutionPreset = 0;
                    }
                    next.reverb.engine = aion::ReverbEngine::convolution;
                } else {
                    result.setProperty("error", "Unknown sampler effect"); return false;
                }
            }
        } else {
            std::string_view order;
            if (action == "chainPreset") {
                const auto name = request.getProperty("preset", {});
                if (!name.isString()) {
                    result.setProperty("error", "Expected factory chain preset name"); return false;
                }
                const auto curatedValue = request.getProperty("curated", {});
                if (!curatedValue.isVoid() && !curatedValue.isBool()) {
                    result.setProperty("error", "Expected curated chain preset flag"); return false;
                }
                const bool curatedRequested = !curatedValue.isVoid() && static_cast<bool>(curatedValue);
                const auto text = name.toString().toStdString();
                const auto* legacy = curatedRequested ? nullptr : aion::findChainPreset(text);
                if (legacy) order = legacy->order;
                else {
                    const auto musical = aion::musicalPresetOrder(text, aion::MusicalPresetTarget::sampler);
                    if (!musical.size) {
                        result.setProperty("error", "Unknown factory chain preset"); return false;
                    }
                    order = musical.text();
                }
            } else {
                const auto presetIdValue = request.getProperty("presetId", {});
                if (!(presetIdValue.isInt() || presetIdValue.isInt64())) {
                    result.setProperty("error", "Expected chain preset ID"); return false;
                }
                const auto number = static_cast<juce::int64>(presetIdValue);
                if (number < 1 || number > 0xfffffffeLL) {
                    result.setProperty("error", "Invalid chain preset ID"); return false;
                }
                const auto* preset = aion::findUserChainPreset(inputFxLibrary,
                    static_cast<std::uint32_t>(number));
                if (!preset) {
                    result.setProperty("error", "Unknown chain preset"); return false;
                }
                order = preset->order;
            }
            next.chain = aion::normalizedSignalChain(order);
            if (next.chain.size != order.size() || next.chain.text() != order) {
                result.setProperty("error", "Chain preset needs unsupported or duplicate letters");
                return false;
            }
        }
        if (!aion::validSamplerFxSettings(next)) {
            result.setProperty("error", "Invalid sampler chain settings"); return false;
        }
        return applySamplerFxSettings(id, next, result);
    }
    if (action == "load") {
        const auto pathValue = request.getProperty("path", {});
        if (!pathValue.isString() || pathValue.toString().isEmpty()) {
            result.setProperty("error", "Expected sample file path"); return false;
        }
        juce::String error;
        if (!loadSamplerFile(id, pathValue.toString(), error)) {
            result.setProperty("error", error); return false;
        }
        result.setProperty("id", requestedId);
        result.setProperty("name", model.name);
        return true;
    }
    if (action == "name") {
        const auto value = request.getProperty("value", {});
        if (!value.isString()) { result.setProperty("error", "Expected sampler name"); return false; }
        auto name = value.toString().trim();
        if (name.getNumBytesAsUTF8() > 48) { result.setProperty("error", "Sampler name is too long"); return false; }
        model.name = name.isEmpty() ? "Sampler " + juce::String(requestedId + 1) : name;
        result.setProperty("name", model.name);
        return true;
    }
    if (action == "speed" || action == "volume" || action == "pan") {
        double number = 0;
        if (!droneNumber(request.getProperty("value", {}), number)) {
            result.setProperty("error", "Expected numeric value"); return false;
        }
        if (action == "speed") {
            if (number < 0.1 || number > 4.0) { result.setProperty("error", "Sampler speed is out of range"); return false; }
            if (!bank.control(aion::SamplerCommandType::speed, id, static_cast<float>(number))) {
                result.setProperty("error", "Sampler command queue is full"); return false;
            }
            model.speed = static_cast<float>(number);
        } else if (action == "volume") {
            if (number < 0.0 || number > 2.0) { result.setProperty("error", "Sampler volume is out of range"); return false; }
            if (!bank.control(aion::SamplerCommandType::volume, id, static_cast<float>(number))) {
                result.setProperty("error", "Sampler command queue is full"); return false;
            }
            model.volume = static_cast<float>(number);
        } else {
            if (number < 0.0 || number > 10.0 || number != std::floor(number)) {
                result.setProperty("error", "Sampler pan must be an integer 0..10"); return false;
            }
            if (!bank.control(aion::SamplerCommandType::pan, id, static_cast<float>(number))) {
                result.setProperty("error", "Sampler command queue is full"); return false;
            }
            model.pan = static_cast<int>(number);
        }
        return true;
    }
    if (action == "mute" || action == "loop") {
        const auto value = request.getProperty("value", {});
        bool flag = false;
        if (value.isVoid()) flag = action == "mute" ? !model.muted : !model.looping;
        else if (!droneBoolean(value, flag)) { result.setProperty("error", "Expected boolean value"); return false; }
        const auto type = action == "mute" ? aion::SamplerCommandType::mute : aion::SamplerCommandType::loop;
        if (!bank.control(type, id, 0, flag)) { result.setProperty("error", "Sampler command queue is full"); return false; }
        if (action == "mute") model.muted = flag; else model.looping = flag;
        result.setProperty("value", flag);
        return true;
    }
    if (action == "solo") {
        const int next = samplerSession.soloId == requestedId ? -1 : requestedId;
        if (!bank.control(aion::SamplerCommandType::solo, 0, static_cast<float>(next), true)) {
            result.setProperty("error", "Sampler command queue is full"); return false;
        }
        samplerSession.soloId = next;
        result.setProperty("soloId", samplerSession.soloId);
        return true;
    }
    if (action == "reverse" || action == "normalize") {
        if (!bank.hasAdoptedClip(id)) {
            result.setProperty("error", "Sampler has no loaded clip"); return false;
        }
        const auto type = action == "reverse" ? aion::SamplerCommandType::reverse
                                              : aion::SamplerCommandType::normalize;
        std::uint64_t clipId = 0;
        const auto outcome = bank.transformClip(id, type, clipId);
        if (outcome == aion::SamplerTransformStatus::noClip) {
            result.setProperty("error", "Sampler has no loaded clip"); return false;
        }
        if (outcome == aion::SamplerTransformStatus::queueFull) {
            result.setProperty("error", "Sampler command queue is full"); return false;
        }
        if (outcome == aion::SamplerTransformStatus::storageFull) {
            result.setProperty("error", "Sampler clip storage is full"); return false;
        }
        if (outcome == aion::SamplerTransformStatus::unchanged) {
            // The reference stops a sounding sampler before applying normalize's
            // no-change guard; keep the same observable transport state while
            // leaving the immutable clip identity and PCM untouched. An already
            // stopped clip needs no command, slot or queue entry at all.
            if (model.playing) {
                if (!bank.control(aion::SamplerCommandType::stop, id)) {
                    result.setProperty("error", "Sampler command queue is full"); return false;
                }
                model.transportSerial = bank.lastQueuedSerial();
                model.playing = false;
            }
            result.setProperty("changed", false);
            result.setProperty("clipId", static_cast<juce::int64>(clipId));
            return true;
        }
        if (outcome != aion::SamplerTransformStatus::replaced) {
            result.setProperty("error", "Sampler transform was rejected"); return false;
        }
        // The staged transform command stops the voice at the audio boundary.
        model.transportSerial = bank.lastQueuedSerial();
        model.playing = false;
        result.setProperty("changed", true);
        result.setProperty("clipId", static_cast<juce::int64>(clipId));
        return true;
    }
    if (action == "play" || action == "stop" || action == "toggle") {
        if (action != "stop" && !bank.hasAdoptedClip(id)) {
            result.setProperty("error", "Sampler has no loaded clip"); return false;
        }
        const auto type = action == "play" ? aion::SamplerCommandType::play
            : action == "stop" ? aion::SamplerCommandType::stop : aion::SamplerCommandType::toggle;
        if (!bank.control(type, id)) { result.setProperty("error", "Sampler command queue is full"); return false; }
        model.transportSerial = bank.lastQueuedSerial();
        model.playing = action == "toggle" ? !model.playing : action == "play";
        result.setProperty("playing", model.playing);
        return true;
    }
    if (action == "clear") {
        if (!bank.control(aion::SamplerCommandType::clear, id)) { result.setProperty("error", "Sampler command queue is full"); return false; }
        model.transportSerial = bank.lastQueuedSerial();
        model.playing = false;
        return true;
    }
    if (action == "stopAll") {
        if (!bank.control(aion::SamplerCommandType::stopAll, 0)) {
            result.setProperty("error", "Sampler command queue is full"); return false;
        }
        const auto serial = bank.lastQueuedSerial();
        for (auto& entry : samplerSession.samplers) {
            entry.transportSerial = serial;
            entry.playing = false;
        }
        return true;
    }
    result.setProperty("error", "Unknown sampler action");
    return false;
}

void AionProcessor::saveSamplers(juce::ValueTree& state) {
    state.removeChild(state.getChildWithName("SamplerState"), nullptr);
    juce::ValueTree root("SamplerState");
    root.setProperty("version", 2, nullptr);
    root.setProperty("count", static_cast<int>(aion::samplerCapacity), nullptr);
    root.setProperty("soloId", samplerSession.soloId, nullptr);
    for (unsigned id = 0; id < aion::samplerCapacity; ++id) {
        const auto& model = samplerSession.samplers[id];
        juce::ValueTree sampler("Sampler");
        sampler.setProperty("id", static_cast<int>(id), nullptr);
        sampler.setProperty("name", model.name, nullptr);
        sampler.setProperty("speed", model.speed, nullptr);
        sampler.setProperty("volume", model.volume, nullptr);
        sampler.setProperty("pan", model.pan, nullptr);
        sampler.setProperty("muted", model.muted, nullptr);
        sampler.setProperty("looping", model.looping, nullptr);
        samplerSaveChain(sampler, model.fx);
        root.appendChild(sampler, nullptr);
    }
    state.appendChild(root, nullptr);
}

bool AionProcessor::readSamplers(const juce::ValueTree& state, SamplerSession& restored) {
    unsigned sections = 0;
    for (const auto& child : state) if (child.hasType("SamplerState")) ++sections;
    if (sections > 1) return false;
    const auto root = state.getChildWithName("SamplerState");
    restored = SamplerSession{};
    for (unsigned id = 0; id < aion::samplerCapacity; ++id)
        restored.samplers[id].name = "Sampler " + juce::String(id + 1);
    if (!root.isValid()) return true; // Older state has no native sampler bank.
    double version = 0;
    if (!droneInteger(root.getProperty("version"), version) || (version != 1 && version != 2)) return false;
    double countNumber = 0;
    if (!droneInteger(root.getProperty("count"), countNumber) || countNumber < 1
        || countNumber > static_cast<double>(aion::samplerCapacity)) return false;
    const int count = static_cast<int>(countNumber);
    double soloNumber = 0;
    if (!droneInteger(root.getProperty("soloId", -1), soloNumber) || soloNumber < -1
        || soloNumber >= static_cast<double>(aion::samplerCapacity)) return false;
    SamplerSession next;
    next.soloId = static_cast<int>(soloNumber);
    for (unsigned id = 0; id < aion::samplerCapacity; ++id)
        next.samplers[id].name = "Sampler " + juce::String(id + 1);
    std::array<bool, aion::samplerCapacity> seen{};
    for (const auto& sampler : root) {
        if (!sampler.hasType("Sampler")) return false;
        double idNumber = 0;
        if (!droneInteger(sampler.getProperty("id"), idNumber) || idNumber < 0 || idNumber >= count) return false;
        const int id = static_cast<int>(idNumber);
        if (seen[static_cast<unsigned>(id)]) return false;
        seen[static_cast<unsigned>(id)] = true;
        auto& model = next.samplers[static_cast<unsigned>(id)];
        const auto nameValue = sampler.getProperty("name");
        if (!nameValue.isVoid() && (!nameValue.isString() || nameValue.toString().getNumBytesAsUTF8() > 48)) return false;
        if (nameValue.isString() && nameValue.toString().isNotEmpty()) model.name = nameValue.toString();
        double number = 0;
        if (sampler.hasProperty("speed")) {
            if (!droneNumber(sampler.getProperty("speed"), number) || number < 0.1 || number > 4.0) return false;
            model.speed = static_cast<float>(number);
        }
        if (sampler.hasProperty("volume")) {
            if (!droneNumber(sampler.getProperty("volume"), number) || number < 0.0 || number > 2.0) return false;
            model.volume = static_cast<float>(number);
        }
        if (sampler.hasProperty("pan")) {
            if (!droneNumber(sampler.getProperty("pan"), number) || number < 0.0 || number > 10.0
                || number != std::floor(number)) return false;
            model.pan = static_cast<int>(number);
        }
        bool flag = false;
        if (sampler.hasProperty("muted")) {
            if (!droneBoolean(sampler.getProperty("muted"), flag)) return false;
            model.muted = flag;
        }
        if (sampler.hasProperty("looping")) {
            if (!droneBoolean(sampler.getProperty("looping"), flag)) return false;
            model.looping = flag;
        }
        // Version 2 adds the isolated native FX chain. Older v1 entries and v2
        // entries without Chain data receive the default sampler chain above;
        // any present Chain (including an explicit empty order) must be strict.
        if (version == 1) {
            if (sampler.getNumChildren() != 0) return false;
        } else {
            const auto chain = sampler.getChildWithName("Chain");
            if (chain.isValid()) {
                if (sampler.getNumChildren() != 1) return false;
                if (!samplerReadChain(chain, model.fx)) return false;
            } else if (sampler.getNumChildren() != 0) return false;
        }
        // Transport is never persisted; a restored sampler starts stopped.
        model.playing = false;
    }
    for (int id = 0; id < count; ++id) if (!seen[static_cast<unsigned>(id)]) return false;
    restored = next;
    return true;
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new AionProcessor(); }

#ifndef AION_SEPARATE_HOSTED_EFFECTS_UNIT
#include "plugin/ProcessorHostedEffects.cpp"
#endif
