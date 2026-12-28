// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "core/HostedInstrument.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <juce_audio_processors/juce_audio_processors.h>
namespace aion {
// One prepared plugin instance plus its fixed-capacity message/MIDI scratch.
// Constructed, prepared, published and destroyed only off the audio callback.
struct HostedRuntime {
    static constexpr int blockCapacity=4096;
    std::unique_ptr<juce::AudioPluginInstance> instance;
    juce::MidiBuffer midi;
    HostedPluginIdentity identity{};
    std::atomic<bool> failed{false};
    alignas(64) std::atomic<HostedRuntime*> nextRetired{nullptr};
    double sampleRate=48000.0;
    int capacity=blockCapacity;
    std::atomic<int> latencySamples{0};
    HostedRuntime(){midi.ensureSize(8192);}
    HostedRuntime(const HostedRuntime&)=delete;
    HostedRuntime& operator=(const HostedRuntime&)=delete;
};
class HostedInstrumentHost final : public HostedInstrumentSource, public HostedEffectSource {
public:
    enum class Mode : std::uint8_t {instrument=0,effect=1};
    using TestFactory=std::function<std::unique_ptr<juce::AudioPluginInstance>(const HostedPluginIdentity&,juce::String&)>;
    explicit HostedInstrumentHost(Mode hostMode=Mode::instrument) : mode(hostMode) {
        testFactory=nullptr;
    }
    ~HostedInstrumentHost() override {
        HostedRuntime* p=pending.exchange(nullptr,std::memory_order_acq_rel);
        if(p&&!isPendingClear(p))delete p;
        HostedRuntime* a=active.exchange(nullptr,std::memory_order_acq_rel);
        delete a;
        drainRetired();
    }
    HostedInstrumentHost(const HostedInstrumentHost&)=delete;
    HostedInstrumentHost& operator=(const HostedInstrumentHost&)=delete;
    void setTestFactory(TestFactory factory,std::vector<HostedPluginIdentity> identities={}){
        testFactory=std::move(factory);
        testIdentities=std::move(identities);
    }
    bool hasTestFactory() const noexcept {return static_cast<bool>(testFactory);}
    // Message owner: remove retired instances after audio has handed them back.
    void drainRetired() noexcept {
        HostedRuntime* list=retiredHead.exchange(nullptr,std::memory_order_acquire);
        while(list){
            HostedRuntime* next=list->nextRetired.load(std::memory_order_relaxed);
            delete list;
            list=next;
        }
    }
    void publish(std::unique_ptr<HostedRuntime> runtime) noexcept {
        HostedRuntime* next=runtime.release();
        // A null runtime is an explicit unload/clear handoff, not the absence of
        // a publication. Keep it distinct in the single pending handoff word.
        if(!next)next=clearPendingMarker();
        HostedRuntime* previous=pending.exchange(next,std::memory_order_acq_rel);
        if(previous&&!isPendingClear(previous))delete previous;
    }
    // Native test seam only; set before audio starts and never exposed through
    // IPC/state. Invoked on the audio owner immediately before the pending swap.
    using TestBeforePendingSwapHook=void(*)(void*) noexcept;
    void setBeforePendingSwapHookForTest(TestBeforePendingSwapHook hook,void* context=nullptr) noexcept {
        beforePendingSwapHook=hook;
        beforePendingSwapHookContext=context;
    }
    // Metadata reflects the newly published pending handoff even before the
    // next audio block swaps it into the active slot. An explicit clear marker
    // already means the runtime is gone for message-thread snapshots.
    const HostedRuntime* metadataRuntime() const noexcept {
        const HostedRuntime* waiting=pending.load(std::memory_order_acquire);
        if(waiting)return isPendingClear(waiting)?nullptr:waiting;
        return active.load(std::memory_order_acquire);
    }
    bool activeFailed() const noexcept {
        const auto* runtime=metadataRuntime();
        return runtime&&runtime->failed.load(std::memory_order_relaxed);
    }
    bool hasRuntime() const noexcept {
        return metadataRuntime()!=nullptr;
    }
    bool hasActiveEffect() const noexcept override {return active.load(std::memory_order_acquire)!=nullptr;}
    void setBypassTarget(bool bypass) noexcept {bypassTarget.store(bypass,std::memory_order_release);}
    bool bypassTargetValue() const noexcept {return bypassTarget.load(std::memory_order_acquire);}
    juce::String verifiedSourcePath(const std::string& format,const std::string& identifier,
                                    std::int32_t uniqueId) const {
        const auto* source=verifiedSourceFor(format,identifier,uniqueId);
        return source?source->path:juce::String{};
    }
    void rememberVerifiedSource(const HostedPluginIdentity& identity,const juce::String& path){
        if(!validHostedPluginIdentity(identity)||path.isEmpty())return;
        for(auto& source:verifiedSources){
            if(source.format==identity.format&&source.identifier==identity.identifier
                &&source.uniqueId==identity.uniqueId){source.path=path;return;}
        }
        VerifiedSource source;
        source.format=identity.format;source.identifier=identity.identifier;
        source.uniqueId=identity.uniqueId;source.path=path;
        source.instrument=mode==Mode::instrument;
        verifiedSources.push_back(std::move(source));
    }
    int reportedLatencySamples() const noexcept {
        const auto* runtime=metadataRuntime();
        return runtime?std::max(0,runtime->latencySamples.load(std::memory_order_relaxed)):0;
    }
    // Defined in Processor.cpp where the pinned headless JUCE VST3/LV2 format
    // implementations are compiled with the hosting flags enabled.
    static std::unique_ptr<juce::AudioPluginFormat> makeFormat(const std::string& format);
    static HostedPluginIdentity identityFromDescription(const juce::PluginDescription& description){
        HostedPluginIdentity identity;
        identity.format=description.pluginFormatName.toStdString();
        identity.identifier=description.fileOrIdentifier.toStdString();
        identity.name=description.name.toStdString();
        identity.manufacturer=description.manufacturerName.toStdString();
        identity.pluginVersion=description.version.toStdString();
        identity.uniqueId=static_cast<std::int32_t>(description.uniqueId);
        return identity;
    }
    bool describe(const std::string& format,const std::string& identifier,std::int32_t uniqueId,
                  HostedPluginIdentity& result,juce::String& error) const {
        for(const auto& identity:testIdentities){
            if(identity.format==format&&identity.identifier==identifier&&identity.uniqueId==uniqueId){
                result=identity;return true;
            }
        }
        auto pluginFormat=makeFormat(format);
        if(!pluginFormat){error="Unsupported hosted plugin format";return false;}
        juce::OwnedArray<juce::PluginDescription> descriptions;
        const VerifiedSource* verified=nullptr;
        try{
            const auto idText=juce::String::fromUTF8(identifier.data(),static_cast<int>(identifier.size()));
            verified=verifiedSourceFor(format,identifier,uniqueId);
            const auto sourcePath=verified?verified->path:juce::String{};
            pluginFormat->findAllTypesForFile(descriptions,sourcePath.isNotEmpty()?sourcePath:idText);
            if(descriptions.isEmpty()&&sourcePath.isNotEmpty())
                pluginFormat->findAllTypesForFile(descriptions,idText);
        }catch(...){error="Hosted plugin scan failed";return false;}
        bool foundAny=false;
        for(const auto* description:descriptions){
            if(!description)continue;
            if(description->uniqueId!=uniqueId)continue;
            foundAny=true;
            const bool instrument=description->isInstrument||(verified&&verified->instrument);
            if(mode==Mode::instrument&&!instrument){
                error="Hosted plugin is not an instrument";return false;
            }
            if(mode==Mode::effect&&instrument){
                error="Hosted plugin is not an effect";return false;
            }
            result=identityFromDescription(*description);
            if(!validHostedPluginIdentity(result)){error="Hosted plugin identity is invalid";return false;}
            return true;
        }
        if(foundAny){
            error=mode==Mode::instrument?"Hosted plugin is not an instrument":"Hosted plugin is not an effect";
        }else error=mode==Mode::instrument?"Hosted instrument unavailable":"Hosted effect unavailable";
        return false;
    }
    // Verify a discovered plugin identity on the message thread without creating
    // a hosted runtime. JUCE VST3/LV2 discovery is in-process and only C++
    // exception-isolated: a VST3 bundle without moduleinfo.json may load its
    // module and call its factory here, so untrusted native code can run and a
    // hard crash is not process-isolated. Instruments and effects are both
    // described so the library can keep their type distinct; failed or missing
    // files reject.
    bool inspect(const std::string& format,const std::string& identifier,std::int32_t uniqueId,
                 HostedPluginIdentity& result,bool& instrument,juce::String& error) const {
        instrument=false;
        for(const auto& identity:testIdentities){
            if(identity.format==format&&identity.identifier==identifier&&identity.uniqueId==uniqueId){
                result=identity;instrument=mode==Mode::instrument;return true;
            }
        }
        auto pluginFormat=makeFormat(format);
        if(!pluginFormat){error="Unsupported hosted plugin format";return false;}
        juce::OwnedArray<juce::PluginDescription> descriptions;
        const VerifiedSource* verified=nullptr;
        try{
            const auto idText=juce::String::fromUTF8(identifier.data(),static_cast<int>(identifier.size()));
            verified=verifiedSourceFor(format,identifier,uniqueId);
            const auto sourcePath=verified?verified->path:juce::String{};
            pluginFormat->findAllTypesForFile(descriptions,sourcePath.isNotEmpty()?sourcePath:idText);
            if(descriptions.isEmpty()&&sourcePath.isNotEmpty())
                pluginFormat->findAllTypesForFile(descriptions,idText);
        }catch(...){error="Hosted plugin scan failed";return false;}
        bool found=false;
        for(const auto* description:descriptions){
            if(!description||description->uniqueId!=uniqueId)continue;
            found=true;
            result=identityFromDescription(*description);
            if(!validHostedPluginIdentity(result)){error="Hosted plugin identity is invalid";return false;}
            instrument=description->isInstrument||(verified&&verified->instrument);return true;
        }
        error=found?"Hosted plugin identity is invalid":"Hosted plugin unavailable";
        return false;
    }
    bool discover(const juce::StringArray& explicitPaths,juce::Array<juce::var>& output,bool& truncated,
                  juce::String& error) const {
        output.clear();truncated=false;error={};
        struct Entry {
            HostedPluginIdentity identity{};
            bool instrument=false;
            juce::String sourcePath;
        };
        std::vector<Entry> found;
        constexpr std::size_t maxEntries=512;
        const auto start=juce::Time::getMillisecondCounterHiRes();
        const auto deadline=start+4000.0;
        for(const char* formatName:{"VST3","LV2"}){
            auto format=makeFormat(formatName);
            if(!format)continue;
            juce::FileSearchPath dirs;
            juce::StringArray candidates;
            std::vector<std::filesystem::path> explicitRoots;
            if(explicitPaths.isEmpty()){
                dirs=format->getDefaultLocationsToSearch();
            }else{
                for(const auto& path:explicitPaths){
                    const juce::File file(path);
                    if(path.isEmpty()||path.length()>1024)continue;
                    if(format->fileMightContainThisPluginType(file.getFullPathName()))
                        candidates.addIfNotAlreadyThere(file.getFullPathName());
                    else if(file.isDirectory()){
                        dirs.add(file);
                        // JUCE's LV2 format preloads its default locations into the
                        // lilv world and returns every plugin in that world from
                        // searchPathsForPlugins, even when explicit roots are supplied.
                        // Keep those results strictly inside the canonical explicit tree.
                        if(std::strcmp(formatName,"LV2")==0)
                            explicitRoots.push_back(canonicalDiscoveryPath(file.getFullPathName()));
                    }
                }
            }
            try{
                if(dirs.getNumPaths()>0){
                    const auto discovered=format->searchPathsForPlugins(dirs,true,false);
                    for(const auto& candidate:discovered){
                        if(!explicitRoots.empty()){
                            const auto candidatePath=canonicalDiscoveryPath(candidate);
                            bool withinRoot=false;
                            for(const auto& root:explicitRoots)
                                if(discoveryPathWithin(candidatePath,root)){withinRoot=true;break;}
                            if(!withinRoot)continue;
                        }
                        candidates.addIfNotAlreadyThere(candidate);
                    }
                }
            }catch(...){
                if(explicitPaths.isEmpty()){error="Hosted plugin discovery failed";return false;}
            }
            std::size_t examined=0;
            for(const auto& candidate:candidates){
                if(found.size()>=maxEntries||++examined>maxEntries
                    ||juce::Time::getMillisecondCounterHiRes()>deadline){truncated=true;break;}
                juce::OwnedArray<juce::PluginDescription> descriptions;
                try{
                    format->findAllTypesForFile(descriptions,candidate);
                }catch(...){continue;}
                for(const auto* description:descriptions){
                    if(!description)continue;
                    const auto identity=identityFromDescription(*description);
                    if(!validHostedPluginIdentity(identity))continue;
                    bool duplicate=false;
                    for(const auto& existing:found){
                        if(existing.identity.format==identity.format
                            &&existing.identity.identifier==identity.identifier
                            &&existing.identity.uniqueId==identity.uniqueId){duplicate=true;break;}
                    }
                    if(!duplicate)found.push_back({identity,description->isInstrument,candidate});
                    if(found.size()>=maxEntries){truncated=true;break;}
                }
                if(truncated)break;
            }
            if(truncated)break;
        }
        std::sort(found.begin(),found.end(),[](const Entry& a,const Entry& b){
            if(a.identity.format!=b.identity.format)return a.identity.format<b.identity.format;
            if(a.identity.name!=b.identity.name)return a.identity.name<b.identity.name;
            if(a.identity.identifier!=b.identity.identifier)return a.identity.identifier<b.identity.identifier;
            return a.identity.uniqueId<b.identity.uniqueId;
        });
        for(const auto& entry:found){
            auto* object=new juce::DynamicObject();
            juce::var value(object);
            object->setProperty("format",juce::String::fromUTF8(entry.identity.format.data(),
                static_cast<int>(entry.identity.format.size())));
            object->setProperty("identifier",juce::String::fromUTF8(entry.identity.identifier.data(),
                static_cast<int>(entry.identity.identifier.size())));
            object->setProperty("name",juce::String::fromUTF8(entry.identity.name.data(),
                static_cast<int>(entry.identity.name.size())));
            object->setProperty("manufacturer",juce::String::fromUTF8(entry.identity.manufacturer.data(),
                static_cast<int>(entry.identity.manufacturer.size())));
            object->setProperty("version",juce::String::fromUTF8(entry.identity.pluginVersion.data(),
                static_cast<int>(entry.identity.pluginVersion.size())));
            object->setProperty("uniqueId",static_cast<juce::int64>(entry.identity.uniqueId));
            object->setProperty("isInstrument",entry.instrument);
            output.add(value);
        }
        verifiedSources.clear();
        for(const auto& entry:found)
            verifiedSources.push_back({entry.identity.format,entry.identity.identifier,
                entry.identity.uniqueId,entry.sourcePath,entry.instrument});
        return true;
    }
    std::unique_ptr<HostedRuntime> createRuntime(const HostedPluginIdentity& identity,
            const std::vector<std::uint8_t>& state,bool applyState,double sampleRate,
            std::vector<std::uint8_t>* capturedState,juce::String& error) {
        const bool effect=mode==Mode::effect;
        if(!validHostedPluginIdentity(identity)||state.size()>hostedInstrumentStateMaxBytes){
            error=effect?"Hosted effect identity or state is invalid":"Hosted instrument identity or state is invalid";return {};
        }
        const double rate=std::isfinite(sampleRate)&&sampleRate>0.0?sampleRate:48000.0;
        std::unique_ptr<juce::AudioPluginInstance> instance;
        HostedPluginIdentity canonical=identity;
        try{
            if(testFactory){
                bool knownTest=testIdentities.empty();
                for(const auto& candidate:testIdentities)
                    if(candidate.format==identity.format&&candidate.identifier==identity.identifier
                        &&candidate.uniqueId==identity.uniqueId){knownTest=true;canonical=candidate;break;}
                if(!knownTest){error=effect?"Hosted effect unavailable":"Hosted instrument unavailable";return {};}
                instance=testFactory(canonical,error);
            }else{
                HostedPluginIdentity described;
                if(!describe(identity.format,identity.identifier,identity.uniqueId,described,error))return {};
                if(!sameHostedPluginIdentity(identity,described)){
                    error="Hosted plugin identity changed; refusing silent substitution";return {};
                }
                canonical=described;
                auto format=makeFormat(canonical.format);
                if(!format){error="Unsupported hosted plugin format";return {};}
                juce::OwnedArray<juce::PluginDescription> descriptions;
                const auto identifierText=juce::String::fromUTF8(canonical.identifier.data(),
                    static_cast<int>(canonical.identifier.size()));
                const VerifiedSource* verified=verifiedSourceFor(canonical.format,canonical.identifier,canonical.uniqueId);
                const auto sourcePath=verified?verified->path:juce::String{};
                format->findAllTypesForFile(descriptions,sourcePath.isNotEmpty()?sourcePath:identifierText);
                if(descriptions.isEmpty()&&sourcePath.isNotEmpty())
                    format->findAllTypesForFile(descriptions,identifierText);
                juce::PluginDescription* match=nullptr;
                for(auto* description:descriptions){
                    if(description&&description->uniqueId==canonical.uniqueId){
                        match=description;break;
                    }
                }
                const bool matchesMode=match&&(effect
                    ?(!match->isInstrument&&!(verified&&verified->instrument))
                    :(match->isInstrument||(verified&&verified->instrument)));
                if(!matchesMode){
                    error=effect?"Hosted effect unavailable":"Hosted instrument unavailable";return {};
                }
                instance=format->createInstanceFromDescription(*match,rate,HostedRuntime::blockCapacity,error);
            }
        }catch(const std::exception& exception){error=exception.what();return {};}
        catch(...){error=effect?"Hosted effect load failed":"Hosted instrument load failed";return {};}
        if(!instance){if(error.isEmpty())error=effect?"Hosted effect unavailable":"Hosted instrument unavailable";return {};}
        try{
            if(effect){
                if(instance->getTotalNumInputChannels()<2||instance->getTotalNumOutputChannels()<2){
                    error="Hosted effect must provide stereo input and output";return {};
                }
                instance->setPlayConfigDetails(2,2,rate,HostedRuntime::blockCapacity);
            }else{
                if(instance->getTotalNumOutputChannels()<2){
                    error="Hosted instrument must provide stereo output";return {};
                }
                instance->setPlayConfigDetails(0,2,rate,HostedRuntime::blockCapacity);
            }
            if(applyState&&!state.empty())
                instance->setStateInformation(state.data(),static_cast<int>(state.size()));
            instance->prepareToPlay(rate,HostedRuntime::blockCapacity);
            instance->reset();
        }catch(const std::exception& exception){error=exception.what();return {};}
        catch(...){error=effect?"Hosted effect prepare failed":"Hosted instrument prepare failed";return {};}
        if(capturedState){
            try{
                juce::MemoryBlock block;
                instance->getStateInformation(block);
                if(block.getSize()>hostedInstrumentStateMaxBytes){
                    error="Hosted plugin state exceeds the supported bound";return {};
                }
                const auto* data=static_cast<const std::uint8_t*>(block.getData());
                capturedState->assign(data,data+block.getSize());
            }catch(const std::exception& exception){error=exception.what();return {};}
            catch(...){error=effect?"Hosted effect state capture failed":"Hosted instrument state capture failed";return {};}
        }
        auto runtime=std::make_unique<HostedRuntime>();
        runtime->instance=std::move(instance);
        runtime->identity=canonical;
        runtime->sampleRate=rate;
        runtime->capacity=HostedRuntime::blockCapacity;
        try{runtime->latencySamples.store(std::max(0,runtime->instance->getLatencySamples()),std::memory_order_relaxed);}catch(...){runtime->latencySamples.store(0,std::memory_order_relaxed);}
        return runtime;
    }
    // Called only at the stopped prepare boundary.
    bool prepare(double sampleRate,juce::String& error) {
        error={};
        const bool effect=mode==Mode::effect;
        const double rate=std::isfinite(sampleRate)&&sampleRate>0.0?sampleRate:48000.0;
        preparedRate=rate;
        bypassRampStep=1.0f/static_cast<float>(std::max(1.0,rate*0.02));
        bypassMix=bypassTarget.load(std::memory_order_acquire)?0.0f:1.0f;
        HostedRuntime* pendingRuntime=pending.exchange(nullptr,std::memory_order_acq_rel);
        if(pendingRuntime&&!isPendingClear(pendingRuntime)){
            if(!reprepare(*pendingRuntime,rate))error=effect?"Hosted effect prepare failed":"Hosted instrument prepare failed";
            pending.store(pendingRuntime,std::memory_order_release);
        }else if(pendingRuntime){
            pending.store(pendingRuntime,std::memory_order_release);
        }
        HostedRuntime* activeRuntime=active.load(std::memory_order_acquire);
        if(activeRuntime&&!reprepare(*activeRuntime,rate)&&error.isEmpty())
            error=effect?"Hosted effect prepare failed":"Hosted instrument prepare failed";
        drainRetired();
        return error.isEmpty();
    }
    // HostedInstrumentSource: audio owner only. The pending exchange is never
    // gated by a separately sampled publish revision: a publish can arrive
    // between observation and swap, and using that stale observation on the next
    // block would retire the newest runtime. An empty exchange leaves the active
    // instance untouched; an explicit null publication carries the clear marker
    // and retires the active instance on the next block.
    void beginBlock() noexcept override {
        if(beforePendingSwapHook)beforePendingSwapHook(beforePendingSwapHookContext);
        HostedRuntime* incoming=pending.exchange(nullptr,std::memory_order_acq_rel);
        if(!incoming)return;
        HostedRuntime* next=isPendingClear(incoming)?nullptr:incoming;
        HostedRuntime* previous=active.exchange(next,std::memory_order_acq_rel);
        if(previous)pushRetired(previous);
        if(next)bypassMix=bypassTarget.load(std::memory_order_acquire)?0.0f:1.0f;
    }
    bool render(float* left,float* right,int frames,const MidiEvent* events,std::size_t eventCount,
                std::uint32_t frameOffset) noexcept override {
        if(!left||!right||frames<=0||frames>HostedRuntime::blockCapacity)return false;
        HostedRuntime* runtime=active.load(std::memory_order_acquire);
        if(!runtime||runtime->failed.load(std::memory_order_relaxed))return false;
        try{
            for(int i=0;i<frames;++i){left[i]=0.0f;right[i]=0.0f;}
            auto& midi=runtime->midi;
            midi.clear();
            if(events){
                for(std::size_t n=0;n<eventCount;++n){
                    const auto& event=events[n];
                    if(event.size<1||event.size>3)continue;
                    if(event.offset<frameOffset||event.offset>=frameOffset+static_cast<std::uint32_t>(frames))continue;
                    const std::uint8_t bytes[3]{event.status,event.data1,event.data2};
                    if(!midi.addEvent(bytes,static_cast<int>(event.size),static_cast<int>(event.offset-frameOffset)))
                        break;
                }
            }
            float* channels[2]{left,right};
            juce::AudioBuffer<float> buffer(channels,2,frames);
            runtime->instance->processBlock(buffer,midi);
            for(int i=0;i<frames;++i){
                if(!std::isfinite(left[i]))left[i]=0.0f;
                if(!std::isfinite(right[i]))right[i]=0.0f;
            }
            return true;
        }catch(...){
            runtime->failed.store(true,std::memory_order_release);
            for(int i=0;i<frames;++i){left[i]=0.0f;right[i]=0.0f;}
            return false;
        }
    }
    bool render(float* left,float* right,int frames) noexcept override {
        if(mode!=Mode::effect||!left||!right||frames<=0||frames>HostedRuntime::blockCapacity)return false;
        HostedRuntime* runtime=active.load(std::memory_order_acquire);
        if(!runtime||runtime->failed.load(std::memory_order_relaxed))return false;
        const bool bypass=bypassTarget.load(std::memory_order_acquire);
        if(bypass&&bypassMix<=0.0f)return false;
        for(int i=0;i<frames;++i){
            effectDryLeft[static_cast<std::size_t>(i)]=left[i];
            effectDryRight[static_cast<std::size_t>(i)]=right[i];
        }
        try{
            auto& midi=runtime->midi;
            midi.clear();
            float* channels[2]{left,right};
            juce::AudioBuffer<float> buffer(channels,2,frames);
            runtime->instance->processBlock(buffer,midi);
            if(!bypass&&bypassMix>=1.0f){
                for(int i=0;i<frames;++i){
                    if(!std::isfinite(left[i]))left[i]=effectDryLeft[static_cast<std::size_t>(i)];
                    if(!std::isfinite(right[i]))right[i]=effectDryRight[static_cast<std::size_t>(i)];
                }
                return true;
            }
            const float step=bypassRampStep>0.0f?bypassRampStep:1.0f;
            for(int i=0;i<frames;++i){
                if(bypass)bypassMix=std::max(0.0f,bypassMix-step);
                else bypassMix=std::min(1.0f,bypassMix+step);
                const float dryLeft=effectDryLeft[static_cast<std::size_t>(i)];
                const float dryRight=effectDryRight[static_cast<std::size_t>(i)];
                const float wetLeft=std::isfinite(left[i])?left[i]:dryLeft;
                const float wetRight=std::isfinite(right[i])?right[i]:dryRight;
                left[i]=dryLeft+(wetLeft-dryLeft)*bypassMix;
                right[i]=dryRight+(wetRight-dryRight)*bypassMix;
            }
            return true;
        }catch(...){
            runtime->failed.store(true,std::memory_order_release);
            for(int i=0;i<frames;++i){
                left[i]=effectDryLeft[static_cast<std::size_t>(i)];
                right[i]=effectDryRight[static_cast<std::size_t>(i)];
            }
            return false;
        }
    }
    void endBlock() noexcept override {}
private:
    struct VerifiedSource {
        std::string format,identifier;
        std::int32_t uniqueId=0;
        juce::String path;
        bool instrument=false;
    };
    const VerifiedSource* verifiedSourceFor(const std::string& format,const std::string& identifier,
                                            std::int32_t uniqueId) const {
        for(const auto& source:verifiedSources)
            if(source.format==format&&source.identifier==identifier&&source.uniqueId==uniqueId)
                return &source;
        return nullptr;
    }
    mutable std::vector<VerifiedSource> verifiedSources;
    static HostedRuntime* clearPendingMarker() noexcept {
        return reinterpret_cast<HostedRuntime*>(static_cast<std::uintptr_t>(1));
    }
    static bool isPendingClear(const HostedRuntime* runtime) noexcept {
        return reinterpret_cast<std::uintptr_t>(runtime)==1;
    }
    bool reprepare(HostedRuntime& runtime,double rate) noexcept {
        if(runtime.failed.load(std::memory_order_relaxed))return false;
        try{
            runtime.instance->releaseResources();
            runtime.instance->setPlayConfigDetails(mode==Mode::effect?2:0,2,rate,HostedRuntime::blockCapacity);
            runtime.instance->prepareToPlay(rate,HostedRuntime::blockCapacity);
            runtime.instance->reset();
            runtime.sampleRate=rate;
            runtime.latencySamples.store(std::max(0,runtime.instance->getLatencySamples()),std::memory_order_relaxed);
            return true;
        }catch(...){
            runtime.failed.store(true,std::memory_order_release);
            return false;
        }
    }
    void pushRetired(HostedRuntime* runtime) noexcept {
        HostedRuntime* head=retiredHead.load(std::memory_order_relaxed);
        do{
            runtime->nextRetired.store(head,std::memory_order_relaxed);
        }while(!retiredHead.compare_exchange_weak(head,runtime,std::memory_order_release,
            std::memory_order_relaxed));
    }
    static std::filesystem::path discoveryPathFromString(const juce::String& text){
#if JUCE_WINDOWS
        return std::filesystem::path(text.toWideCharPointer());
#else
        return std::filesystem::path(text.toRawUTF8());
#endif
    }
    static std::filesystem::path canonicalDiscoveryPath(const juce::String& text){
        std::error_code error;
        const auto path=discoveryPathFromString(text);
        auto result=std::filesystem::canonical(path,error);
        if(!error)return result;
        error.clear();
        result=std::filesystem::weakly_canonical(path,error);
        if(!error)return result;
        error.clear();
        result=std::filesystem::absolute(path,error);
        if(!error)return result.lexically_normal();
        return path.lexically_normal();
    }
    static juce::String discoveryPathComponent(const std::filesystem::path& path){
        const auto& native=path.native();
#if JUCE_WINDOWS
        return juce::String(native.c_str());
#else
        return juce::String::fromUTF8(native.c_str());
#endif
    }
    static bool discoveryPathWithin(const std::filesystem::path& candidate,
                                    const std::filesystem::path& root){
        auto rootPart=root.begin();
        auto candidatePart=candidate.begin();
        for(;rootPart!=root.end();++rootPart,++candidatePart){
            if(candidatePart==candidate.end())return false;
            const auto rootText=discoveryPathComponent(*rootPart);
            const auto candidateText=discoveryPathComponent(*candidatePart);
#if JUCE_WINDOWS
            if(!rootText.equalsIgnoreCase(candidateText))return false;
#else
            if(rootText!=candidateText)return false;
#endif
        }
        return true;
    }
    Mode mode=Mode::instrument;
    std::atomic<bool> bypassTarget{false};
    float bypassMix=1.0f,bypassRampStep=1.0f/960.0f;
    std::array<float,HostedRuntime::blockCapacity> effectDryLeft{},effectDryRight{};
    std::atomic<HostedRuntime*> pending{nullptr};
    std::atomic<HostedRuntime*> active{nullptr};
    TestBeforePendingSwapHook beforePendingSwapHook=nullptr;
    void* beforePendingSwapHookContext=nullptr;
    alignas(64) std::atomic<HostedRuntime*> retiredHead{nullptr};
    double preparedRate=48000.0;
    TestFactory testFactory;
    std::vector<HostedPluginIdentity> testIdentities;
};
} // namespace aion
