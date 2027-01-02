// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "core/HostedInstrument.h"
#include "core/HostedLatency.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <juce_audio_processors/juce_audio_processors.h>
#if JUCE_WINDOWS
extern "C" __declspec(dllimport) unsigned long __stdcall GetShortPathNameW(
    const wchar_t*,wchar_t*,unsigned long);
#endif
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
    std::atomic<HostedRuntime*> nextPanicReset{nullptr};
    double sampleRate=48000.0;
    int capacity=blockCapacity;
    std::atomic<int> latencySamples{0};
    // Immutable after message-thread publication. Zero preserves the historical
    // unguarded single-insert handoff; nonzero activates only when the audio
    // mixer has adopted the same chain epoch.
    std::uint64_t chainEpoch=0;
    std::uint64_t startBypassRevision=0;
    bool useStartBypass=false;
    bool startBypass=false;
    bool clearToken=false;
    std::atomic<bool> poolBusy{false};
    HostedRuntime()=default;
    explicit HostedRuntime(bool allocateMidi){if(allocateMidi)midi.ensureSize(8192);}
    HostedRuntime(const HostedRuntime&)=delete;
    HostedRuntime& operator=(const HostedRuntime&)=delete;
};
class HostedInstrumentHost final : public HostedInstrumentSource, public HostedEffectSource {
private:
    struct StateCaptureMailbox {
        enum RuntimeState : int {capturing=0,returned=1,superseded=2,adopted=3};
        std::uint64_t serial=0;
        std::uint64_t publicationEpoch=0;
        HostedRuntime* detachedRuntime=nullptr; // Handed to the owned off-audio worker.
        HostedRuntime* returnedRuntime=nullptr; // Owned after runtimeState becomes returned.
        std::atomic<int> runtimeState{capturing};
        std::atomic<bool> workerDone{false};
        std::atomic<bool> resultAbandoned{false};
        std::mutex resultMutex;
        std::condition_variable resultReady;
        bool captured=false;
        std::vector<std::uint8_t> bytes;
        juce::String error;
        ~StateCaptureMailbox(){
            if(runtimeState.load(std::memory_order_acquire)==returned&&returnedRuntime)
                delete returnedRuntime;
        }
    };
    struct StateCaptureWorker {
        std::mutex mutex;
        std::condition_variable ready;
        std::shared_ptr<StateCaptureMailbox> mailbox;
        bool stop=false;
    };
    struct AudioActivityGuard {
        std::atomic<int>* counter=nullptr;
        AudioActivityGuard(std::atomic<int>& value,bool enabled) noexcept {
            if(enabled){counter=&value;counter->fetch_add(1,std::memory_order_seq_cst);}
        }
        ~AudioActivityGuard(){
            if(counter)counter->fetch_sub(1,std::memory_order_seq_cst);
        }
        AudioActivityGuard(const AudioActivityGuard&)=delete;
        AudioActivityGuard& operator=(const AudioActivityGuard&)=delete;
    };
public:
    enum class Mode : std::uint8_t {instrument=0,effect=1};
    using TestFactory=std::function<std::unique_ptr<juce::AudioPluginInstance>(const HostedPluginIdentity&,juce::String&)>;
    struct StateCaptureResult {
        bool recaptured=false;
        bool timedOut=false;
        bool busy=false;
        bool stale=false;
        juce::String error;
        std::vector<std::uint8_t> state;
    };
    explicit HostedInstrumentHost(Mode hostMode=Mode::instrument) : mode(hostMode) {
        testFactory=nullptr;
        // Bounded, construction-time off-audio storage used only to keep the
        // bypassed dry path time-aligned with the plugin's reported latency.
        if(mode==Mode::effect)bypassDryDelay.prepare(hostedInputMaxLatencySamples);
    }
    ~HostedInstrumentHost() override {
        if(mode==Mode::instrument){
            std::lock_guard<std::recursive_mutex> lock(publicationMutex);
            abandonStateCaptureLocked();
            audioCaptureMailbox.store(nullptr,std::memory_order_seq_cst);
            captureMailbox.reset();
            for(auto& slot:retiredCaptureMailboxes)slot.reset();
            if(captureWorker){
                {std::lock_guard<std::mutex> workerLock(captureWorker->mutex);captureWorker->stop=true;}
                captureWorker->ready.notify_all();
                captureWorker.reset();
            }
        }
        disposeOwned(pending.exchange(nullptr,std::memory_order_acq_rel));
        disposeOwned(staged.exchange(nullptr,std::memory_order_acq_rel));
        HostedRuntime* panicked=panicResetHead.exchange(nullptr,std::memory_order_acq_rel);
        while(panicked){
            HostedRuntime* next=panicked->nextPanicReset.load(std::memory_order_relaxed);
            disposeOwned(panicked);panicked=next;
        }
        HostedRuntime* a=active.exchange(nullptr,std::memory_order_acq_rel);
        if(a)delete a;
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
            if(isPoolToken(list))list->poolBusy.store(false,std::memory_order_release);
            else delete list;
            list=next;
        }
        HostedRuntime* deferred=deferredHead;
        deferredHead=nullptr;
        while(deferred){
            HostedRuntime* next=deferred->nextRetired.load(std::memory_order_relaxed);
            if(stagedHazard.load(std::memory_order_seq_cst)==deferred){
                deferred->nextRetired.store(deferredHead,std::memory_order_relaxed);
                deferredHead=deferred;
            }else{
                deferred->nextRetired.store(nullptr,std::memory_order_relaxed);
                disposeOwned(deferred);
            }
            deferred=next;
        }
    }
    // Message owner: reset plugin instances detached by an audio-thread panic.
    // Arbitrary hosted reset() never runs in the audio callback; the detached
    // runtime is republished through the existing pending handoff so the next
    // audio block resumes it with its settings/identity intact. A newer pending
    // publication always wins over the older panic-reset runtime.
    void servicePanicReset() noexcept {
        if(mode==Mode::instrument&&!panicResetHead.load(std::memory_order_acquire))return;
        std::unique_lock<std::recursive_mutex> lock(publicationMutex,std::defer_lock);
        if(mode==Mode::instrument){
            lock.lock();
            supersedeStateCaptureLocked();
            ++publicationSerial;
        }
        HostedRuntime* list=panicResetHead.exchange(nullptr,std::memory_order_acq_rel);
        while(list){
            HostedRuntime* next=list->nextPanicReset.load(std::memory_order_relaxed);
            list->nextPanicReset.store(nullptr,std::memory_order_relaxed);
            if(list->instance){
                try{list->instance->reset();}
                catch(...){list->failed.store(true,std::memory_order_release);}
            }
            HostedRuntime* expected=nullptr;
            if(!pending.compare_exchange_strong(expected,list,std::memory_order_acq_rel,
                    std::memory_order_acquire)){
                disposeOwned(list);
            }
            list=next;
        }
    }
    void publish(std::unique_ptr<HostedRuntime> runtime) noexcept {
        if(mode==Mode::instrument){
            std::lock_guard<std::recursive_mutex> lock(publicationMutex);
            supersedeStateCaptureLocked();
            ++publicationSerial;
        }
        publishOwned(runtime.release());
    }
    // Native test seam only; never exposed through IPC/state. Forces the
    // preallocated clear-token fallback used when HostedRuntime allocation fails.
    void setClearAllocationFailureForTest(bool fail) noexcept {clearAllocationFailureForTest=fail;}
    // Epoch-fenced chain publication. A new runtime/clear is staged first and
    // committed only after the input mixer has accepted the matching chain epoch;
    // a failed/aborted transaction rolls back the staged handoff without touching
    // any earlier accepted pending publication.
    void publishRuntime(std::unique_ptr<HostedRuntime> runtime,bool bypass,std::uint64_t epoch) noexcept {
        std::unique_lock<std::recursive_mutex> lock(publicationMutex,std::defer_lock);
        if(mode==Mode::instrument){
            lock.lock();
            supersedeStateCaptureLocked();
            ++publicationSerial;
        }
        if(!runtime){publishClearImpl(epoch);return;}
        auto* next=runtime.release();
        next->chainEpoch=epoch;
        next->useStartBypass=true;
        next->startBypass=bypass;
        next->startBypassRevision=bypassRevision.load(std::memory_order_acquire);
        next->clearToken=false;
        stagePublication(next);
    }
    void publishClear(std::uint64_t epoch) noexcept {
        std::unique_lock<std::recursive_mutex> lock(publicationMutex,std::defer_lock);
        if(mode==Mode::instrument){
            lock.lock();
            supersedeStateCaptureLocked();
            ++publicationSerial;
        }
        publishClearImpl(epoch);
    }
    // Message owner only: promote the staged publication only after the mixer
    // configuration was accepted. If the audio owner already adopted the staged
    // publication (matching committed epoch), the old pending handoff is still
    // retired so it cannot revive behind the newer epoch.
    void commitStagedEpoch(std::uint64_t) noexcept {
        std::unique_lock<std::recursive_mutex> lock(publicationMutex,std::defer_lock);
        if(mode==Mode::instrument){
            lock.lock();
            supersedeStateCaptureLocked();
            ++publicationSerial;
        }
        HostedRuntime* token=staged.exchange(nullptr,std::memory_order_seq_cst);
        HostedRuntime* old=token?pending.exchange(token,std::memory_order_acq_rel)
                               :pending.exchange(nullptr,std::memory_order_acq_rel);
        disposeOwned(old);
    }
    // Message owner only: drop the uncommitted publication after a refused
    // configure/mixer transaction. The earlier accepted pending publication is
    // deliberately left in place for the next audio block.
    void rollbackStagedEpoch(std::uint64_t epoch) noexcept {
        std::unique_lock<std::recursive_mutex> lock(publicationMutex,std::defer_lock);
        if(mode==Mode::instrument){
            lock.lock();
            supersedeStateCaptureLocked();
            ++publicationSerial;
        }
        const auto previousCancelled=cancelledEpoch.load(std::memory_order_acquire);
        if(epoch>previousCancelled)cancelledEpoch.store(epoch,std::memory_order_release);
        HostedRuntime* token=staged.exchange(nullptr,std::memory_order_seq_cst);
        if(!token)return;
        const auto tokenEpoch=isLegacyMarker(token)?epoch:token->chainEpoch;
        if(tokenEpoch==epoch){disposeStagedOwned(token);return;}
        HostedRuntime* expected=nullptr;
        if(!staged.compare_exchange_strong(expected,token,std::memory_order_seq_cst))
            disposeStagedOwned(token);
    }
    void discardPendingEpoch(std::uint64_t epoch) noexcept {rollbackStagedEpoch(epoch);}
    bool hasPendingEpoch(std::uint64_t epoch) const noexcept {
        const HostedRuntime* p=pending.load(std::memory_order_acquire);
        if(p&&!isLegacyMarker(p)&&p->chainEpoch==epoch)return true;
        const HostedRuntime* s=staged.load(std::memory_order_acquire);
        return s&&!isLegacyMarker(s)&&s->chainEpoch==epoch;
    }
    // Native test seam only; set before audio starts and never exposed through
    // IPC/state. Invoked on the audio owner immediately before the pending swap.
    using TestBeforePendingSwapHook=void(*)(void*) noexcept;
    void setBeforePendingSwapHookForTest(TestBeforePendingSwapHook hook,void* context=nullptr) noexcept {
        beforePendingSwapHook=hook;
        beforePendingSwapHookContext=context;
    }
    // Native test seam only: runs after the audio owner has observed the staged
    // token and its epoch, before any claim/retirement decision, so a stale
    // audio observation can be interleaved deterministically with rollback and
    // fresh publication on the message owner.
    using TestAfterStagedObservationHook=void(*)(void*) noexcept;
    void setAfterStagedObservationHookForTest(TestAfterStagedObservationHook hook,void* context=nullptr) noexcept {
        afterStagedObservationHook=hook;
        afterStagedObservationHookContext=context;
    }
    // Metadata reflects the newly published pending handoff even before the
    // next audio block swaps it into the active slot. An explicit clear marker
    // already means the runtime is gone for message-thread snapshots.
    const HostedRuntime* metadataRuntime() const noexcept {
        const HostedRuntime* waiting=pending.load(std::memory_order_acquire);
        if(waiting)return isClearPublication(waiting)?nullptr:waiting;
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
    void setBypassTarget(bool bypass) noexcept {
        bypassTarget.store(bypass,std::memory_order_release);
        bypassRevision.fetch_add(1u,std::memory_order_release);
    }
    bool bypassTargetValue() const noexcept {return bypassTarget.load(std::memory_order_acquire);}
    juce::String verifiedSourcePath(const std::string& format,const std::string& identifier,
                                    std::int32_t uniqueId) const {
        const auto* source=verifiedSourceFor(format,identifier,uniqueId);
        return source?source->path:juce::String{};
    }
    void rememberVerifiedSource(const HostedPluginIdentity& identity,const juce::String& path,bool instrument){
        if(!validHostedPluginIdentity(identity)||path.isEmpty())return;
        for(auto& source:verifiedSources){
            if(source.format==identity.format&&source.identifier==identity.identifier
                &&source.uniqueId==identity.uniqueId){source.path=path;source.instrument=instrument;return;}
        }
        VerifiedSource source;
        source.format=identity.format;source.identifier=identity.identifier;
        source.uniqueId=identity.uniqueId;source.path=path;
        source.instrument=instrument;
        verifiedSources.push_back(std::move(source));
    }
    void rememberVerifiedSource(const HostedPluginIdentity& identity,const juce::String& path){
        rememberVerifiedSource(identity,path,mode==Mode::instrument);
    }
    int reportedLatencySamples() const noexcept {
        const auto* runtime=metadataRuntime();
        return runtime?std::max(0,runtime->latencySamples.load(std::memory_order_relaxed)):0;
    }
    // Audio-owner only: adopted active runtime latency, never pending metadata.
    // Failed/unavailable runtimes contribute zero so stale latency is not used.
    int adoptedLatencySamples() const noexcept {
        const auto* runtime=active.load(std::memory_order_acquire);
        if(!runtime||runtime->failed.load(std::memory_order_relaxed))return 0;
        return std::clamp(runtime->latencySamples.load(std::memory_order_relaxed),
            0,hostedInputMaxLatencySamples);
    }
    int activeLatencySamples() const noexcept override {
        return mode==Mode::instrument?adoptedLatencySamples():0;
    }
    int effectLatencySamples() const noexcept {
        return mode==Mode::effect?adoptedLatencySamples():0;
    }
    bool latencyHoldForStateCapture() const noexcept override {
        if(mode!=Mode::instrument)return false;
        return stateCaptureRequestSerial.load(std::memory_order_seq_cst)!=0
            ||audioCaptureMailbox.load(std::memory_order_acquire)!=nullptr;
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
                  juce::String& error,const std::atomic<bool>* cancel=nullptr,
                  double timeLimitMs=4000.0) const {
        output.clear();truncated=false;error={};
        struct Entry {
            HostedPluginIdentity identity{};
            bool instrument=false;
            juce::String sourcePath;
        };
        std::vector<Entry> found;
        constexpr std::size_t maxEntries=512;
        const auto start=juce::Time::getMillisecondCounterHiRes();
        const auto deadline=start+std::max(250.0,timeLimitMs);
        const auto cancelled=[&]() noexcept {return cancel&&cancel->load(std::memory_order_acquire);};
        for(const char* formatName:{"VST3","LV2"}){
            if(cancelled()){error="Plugin scan cancelled";return false;}
            auto format=makeFormat(formatName);
            if(!format)continue;
            juce::FileSearchPath dirs;
            juce::StringArray candidates;
            juce::StringArray warnings;
            bool explicitAny=false,explicitAccessible=false;
            std::vector<std::string> candidateKeys,visitedDirs;
            std::vector<std::filesystem::path> explicitRoots;
#if !JUCE_WINDOWS
            // lilv/JUCE require an ASCII local file path on Linux for bundle
            // description matching. Alias each explicit bundle parent through a
            // temporary ASCII symlink and resolve canonical paths at publication.
            struct AliasCleanup {
                std::filesystem::path root;
                ~AliasCleanup(){if(!root.empty()){std::error_code error;std::filesystem::remove_all(root,error);}}
            } aliasCleanup;
            std::vector<std::pair<std::filesystem::path,std::filesystem::path>> parentAliases;
#endif
            const auto pathKey=[](const std::filesystem::path& path)->std::string{
                auto text=discoveryPathComponent(path).toStdString();
#if JUCE_WINDOWS
                for(auto& c:text)if(c>='A'&&c<='Z')c=static_cast<char>(c-'A'+'a');
#endif
                return text;
            };
            const auto bundleDirectory=[&](const std::filesystem::path& original,
                                           const std::filesystem::path& canonical)->bool{
                const auto expected=std::strcmp(formatName,"LV2")==0?".lv2":".vst3";
                const auto check=[&](const std::filesystem::path& p){
                    auto ext=discoveryPathComponent(p.extension());
                    return ext.equalsIgnoreCase(expected);
                };
                return check(original)||check(canonical);
            };
            const auto addCandidate=[&](const std::filesystem::path& canonical,
                                        const juce::String& candidateText={}){
                const auto text=candidateText.isNotEmpty()?candidateText:discoveryPathComponent(canonical);
                const auto key=pathKey(canonical);
                for(const auto& existing:candidateKeys)if(existing==key)return;
                candidateKeys.push_back(key);
                candidates.addIfNotAlreadyThere(text);
            };
            const auto addBundle=[&](const std::filesystem::path& canonical){
                if(std::strcmp(formatName,"LV2")==0){
                    const auto parent=canonical.parent_path();
#if JUCE_WINDOWS
                    const auto parentText=windowsShortPathOrOriginal(parent);
                    if(parentText.isNotEmpty()){
                        bool present=false;
                        for(int n=0;n<dirs.getNumPaths();++n)
                            if(dirs[n]==parentText){present=true;break;}
                        if(!present)dirs.add(juce::File(parentText));
                    }
#else
                    std::filesystem::path aliasParent;
                    for(const auto& entry:parentAliases)
                        if(entry.first==parent){aliasParent=entry.second;break;}
                    if(aliasParent.empty()){
                        std::error_code aliasError;
                        if(aliasCleanup.root.empty()){
                            const auto temp=std::filesystem::temp_directory_path(aliasError);
                            if(!aliasError&&!temp.empty()){
                                const auto root=temp/("aion-lv2-scan-"+juce::Uuid().toString().toStdString());
                                if(std::filesystem::create_directory(root,aliasError)&&!aliasError)
                                    aliasCleanup.root=root;
                            }
                        }
                        if(!aliasCleanup.root.empty()){
                            const auto alias=aliasCleanup.root/("b"+std::to_string(parentAliases.size()));
                            aliasError.clear();
                            std::filesystem::create_directory_symlink(parent,alias,aliasError);
                            if(!aliasError){
                                parentAliases.push_back({parent,alias});
                                aliasParent=alias;
                            }
                        }
                    }
                    if(!aliasParent.empty()){
                        const auto parentText=discoveryPathComponent(aliasParent);
                        bool present=false;
                        for(int n=0;n<dirs.getNumPaths();++n)
                            if(dirs[n]==parentText){present=true;break;}
                        if(!present)dirs.add(juce::File(parentText));
                        const auto aliasBundle=aliasParent/canonical.filename();
                        addCandidate(canonical,discoveryPathComponent(aliasBundle));
                    }else{
                        addCandidate(canonical);
                        const auto parentText=discoveryPathComponent(parent);
                        if(parentText.isNotEmpty()){
                            bool present=false;
                            for(int n=0;n<dirs.getNumPaths();++n)
                                if(dirs[n]==parentText){present=true;break;}
                            if(!present)dirs.add(juce::File(parentText));
                        }
                    }
#endif
                }else addCandidate(canonical);
            };
            if(explicitPaths.isEmpty()){
                dirs=format->getDefaultLocationsToSearch();
            }else{
                explicitAny=true;
                for(const auto& path:explicitPaths){
                    if(cancelled()){error="Plugin scan cancelled";return false;}
                    if(path.isEmpty()||path.length()>1024)continue;
                    const juce::File file(path);
                    const auto full=file.getFullPathName();
                    const auto rawPath=discoveryPathFromString(full);
                    std::error_code ec;
                    const bool exists=std::filesystem::exists(rawPath,ec);
                    const bool isDirectory=!ec&&std::filesystem::is_directory(rawPath,ec);
                    const bool isFile=!ec&&std::filesystem::is_regular_file(rawPath,ec);
                    if(!exists||ec){
                        warnings.add("Unavailable scan path: "+path);
                        continue;
                    }
                    explicitAccessible=true;
                    const auto canonical=canonicalDiscoveryPath(full);
                    explicitRoots.push_back(canonical);
                    if(isDirectory){
                        if(bundleDirectory(rawPath,canonical)){
                            addBundle(canonical);
                        }else{
                            std::function<void(const std::filesystem::path&,int)> walk;
                            walk=[&](const std::filesystem::path& directory,int depth){
                                if(cancelled())return;
                                if(juce::Time::getMillisecondCounterHiRes()>deadline){truncated=true;return;}
                                if(depth>24||visitedDirs.size()>=4096){truncated=true;return;}
                                const auto key=pathKey(directory);
                                for(const auto& existing:visitedDirs)if(existing==key)return;
                                visitedDirs.push_back(key);
                                std::error_code directoryError;
                                std::filesystem::directory_iterator it(directory,
                                    std::filesystem::directory_options::skip_permission_denied,directoryError), finish;
                                if(directoryError){
                                    warnings.add("Inaccessible folder: "+discoveryPathComponent(directory));
                                    return;
                                }
                                for(;it!=finish;it.increment(directoryError)){
                                    if(directoryError||cancelled())break;
                                    if(juce::Time::getMillisecondCounterHiRes()>deadline||truncated){truncated=true;break;}
                                    const auto entryPath=it->path();
                                    std::error_code entryError;
                                    const auto entryCanonical=canonicalDiscoveryPath(discoveryPathComponent(entryPath));
                                    const bool entryIsDirectory=std::filesystem::is_directory(entryCanonical,entryError);
                                    if(entryError)continue;
                                    if(entryIsDirectory){
                                        if(bundleDirectory(entryPath,entryCanonical)){
                                            addBundle(entryCanonical);continue;
                                        }
                                        const auto entryKey=pathKey(entryCanonical);
                                        bool loop=false;
                                        for(const auto& existing:visitedDirs)if(existing==entryKey){loop=true;break;}
                                        if(loop)continue;
                                        walk(entryCanonical,depth+1);
                                    }else{
                                        std::error_code fileError;
                                        if(!std::filesystem::is_regular_file(entryCanonical,fileError))continue;
                                        const auto candidate=discoveryPathComponent(entryCanonical);
                                        if(format->fileMightContainThisPluginType(candidate))addCandidate(entryCanonical);
                                    }
                                }
                                if(directoryError&&!cancelled())
                                    warnings.add("Inaccessible folder: "+discoveryPathComponent(directory));
                            };
                            walk(canonical,0);
                        }
                    }else if(isFile){
                        const auto candidate=discoveryPathComponent(canonical);
                        if(format->fileMightContainThisPluginType(candidate)
                            ||bundleDirectory(rawPath,canonical))
                            addCandidate(canonical);
                    }else{
                        warnings.add("Unsupported scan path: "+path);
                    }
                    if(truncated)break;
                }
                if(cancelled()){error="Plugin scan cancelled";return false;}
                if(explicitAny&&!explicitAccessible&&!warnings.isEmpty()){
                    error=warnings.joinIntoString("; ");return false;
                }
            }
            try{
                if(dirs.getNumPaths()>0){
#if JUCE_WINDOWS
                    const bool exactExplicitLv2=false;
#else
                    const bool exactExplicitLv2=std::strcmp(formatName,"LV2")==0
                        &&!explicitPaths.isEmpty();
#endif
                    const bool recursiveSearch=explicitPaths.isEmpty()
                        ||std::strcmp(formatName,"LV2")!=0;
                    const auto discovered=format->searchPathsForPlugins(dirs,recursiveSearch,false);
                    if(!exactExplicitLv2){
                        for(const auto& candidate:discovered){
                            if(cancelled()){error="Plugin scan cancelled";return false;}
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
                }
            }catch(...){
                if(explicitPaths.isEmpty()){error="Hosted plugin discovery failed";return false;}
            }
            if(!warnings.isEmpty())error=warnings.joinIntoString("; ");
            std::size_t examined=0;
            for(const auto& candidate:candidates){
                if(cancelled()){error="Plugin scan cancelled";return false;}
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
                    if(!duplicate){
                        const auto canonicalSource=discoveryPathComponent(canonicalDiscoveryPath(candidate));
                        found.push_back({identity,description->isInstrument,
                            canonicalSource.isNotEmpty()?canonicalSource:candidate});
                    }
                    if(found.size()>=maxEntries){truncated=true;break;}
                }
                if(truncated)break;
            }
            if(truncated)break;
        }
        if(cancelled()){error="Plugin scan cancelled";return false;}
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
            object->setProperty("sourcePath",entry.sourcePath);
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
        int reportedLatency=0;
        try{reportedLatency=std::max(0,instance->getLatencySamples());}catch(...){reportedLatency=0;}
        if(reportedLatency>hostedInputMaxLatencySamples){
            error=effect?"Hosted effect latency exceeds the supported bound":"Hosted instrument latency exceeds the supported bound";
            return {};
        }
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
        try{runtime->midi.ensureSize(8192);}catch(...){error=effect?"Hosted effect prepare failed":"Hosted instrument prepare failed";return {};}
        runtime->instance=std::move(instance);
        runtime->identity=canonical;
        runtime->sampleRate=rate;
        runtime->capacity=HostedRuntime::blockCapacity;
        runtime->latencySamples.store(reportedLatency,std::memory_order_relaxed);
        return runtime;
    }
    // Called only at the stopped prepare boundary.
    bool prepare(double sampleRate,juce::String& error) {
        error={};
        std::unique_lock<std::recursive_mutex> publicationLock(publicationMutex,std::defer_lock);
        if(mode==Mode::instrument){
            publicationLock.lock();
            supersedeStateCaptureLocked();
            ++publicationSerial;
        }
        servicePanicReset();
        const bool effect=mode==Mode::effect;
        const double rate=std::isfinite(sampleRate)&&sampleRate>0.0?sampleRate:48000.0;
        preparedRate=rate;
        bypassDryDelay.resetHistory();
        bypassRampStep=1.0f/static_cast<float>(std::max(1.0,rate*0.02));
        bypassMix=bypassTarget.load(std::memory_order_acquire)?0.0f:1.0f;
        HostedRuntime* pendingRuntime=pending.exchange(nullptr,std::memory_order_acq_rel);
        if(pendingRuntime&&!isClearPublication(pendingRuntime)){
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
    // HostedInstrumentSource entry point: instrument mode is unguarded.
    void beginBlock() noexcept override {beginBlockEpoch(0);}
    // HostedEffectSource entry point: chain slots activate only when the audio
    // mixer has adopted the publication epoch. Staged tokens are observed under
    // a hazard slot and claimed only when their own epoch is eligible, keeping a
    // racing publish/rollback/commit off the audio callback and its ownership.
    void beginBlock(std::uint64_t chainEpoch) noexcept override {beginBlockEpoch(chainEpoch);}
    void beginBlockEpoch(std::uint64_t chainEpoch) noexcept {
        AudioActivityGuard activity(audioActivity,mode==Mode::instrument);
        if(mode==Mode::instrument){
            if(stateCaptureRequestSerial.load(std::memory_order_seq_cst)!=0)return;
            serviceAudioCaptureReturn();
        }
        if(beforePendingSwapHook)beforePendingSwapHook(beforePendingSwapHookContext);
        if(const auto observed=staged.load(std::memory_order_acquire);
           observed&&!isLegacyMarker(observed)){
            // Observe the token epoch under a hazard slot so the message owner
            // defers reclamation while audio inspects it; only the matching
            // token may be claimed below.
            HostedRuntime* candidate=protectStagedCandidate();
            if(!candidate)return;
            const auto tokenEpoch=candidate->chainEpoch;
            if(afterStagedObservationHook)afterStagedObservationHook(afterStagedObservationHookContext);
            if(tokenEpoch!=0){
                const auto cancelled=cancelledEpoch.load(std::memory_order_acquire);
                if(tokenEpoch==cancelled){
                    stagedHazard.store(nullptr,std::memory_order_seq_cst);
                    // The rollback owner removes the cancelled token; never
                    // consume a newer staged epoch from a stale observation.
                    return;
                }
                if(tokenEpoch<=chainEpoch){
                    HostedRuntime* expected=candidate;
                    const bool claimed=staged.compare_exchange_strong(expected,nullptr,
                        std::memory_order_seq_cst,std::memory_order_relaxed);
                    stagedHazard.store(nullptr,std::memory_order_seq_cst);
                    if(!claimed)return;
                    if(cancelledEpoch.load(std::memory_order_acquire)==tokenEpoch){
                        retireIncoming(candidate);
                        return;
                    }
                    HostedRuntime* oldPending=pending.exchange(nullptr,std::memory_order_acq_rel);
                    retireIncoming(oldPending);
                    adoptPublication(candidate,chainEpoch);
                    return;
                }
            }
            stagedHazard.store(nullptr,std::memory_order_seq_cst);
        }
        HostedRuntime* incoming=pending.exchange(nullptr,std::memory_order_acq_rel);
        if(!incoming)return;
        const bool clear=isClearPublication(incoming);
        const auto publishedEpoch=isLegacyMarker(incoming)?std::uint64_t{0}:incoming->chainEpoch;
        if(publishedEpoch!=0&&publishedEpoch>chainEpoch){
            // Not yet committed at the audio boundary: retain the pending
            // publication for a later committed epoch unless a newer publish
            // replaced the empty slot or the message owner refused that epoch.
            if(publishedEpoch==cancelledEpoch.load(std::memory_order_acquire)){
                retireIncoming(incoming);
                return;
            }
            HostedRuntime* expected=nullptr;
            if(!pending.compare_exchange_strong(expected,incoming,std::memory_order_acq_rel))
                retireIncoming(incoming);
            return;
        }
        if(publishedEpoch!=0&&publishedEpoch<=chainEpoch
            &&publishedEpoch==cancelledEpoch.load(std::memory_order_acquire)){
            retireIncoming(incoming);
            return;
        }
        (void)clear;
        adoptPublication(incoming,chainEpoch);
    }
    void adoptPublication(HostedRuntime* incoming,std::uint64_t) noexcept {
        const bool clear=isClearPublication(incoming);
        HostedRuntime* next=clear?nullptr:incoming;
        HostedRuntime* previous=active.exchange(next,std::memory_order_acq_rel);
        if(previous)pushRetired(previous);
        if(clear&&!isLegacyMarker(incoming))pushRetired(incoming);
        if(next){
            if(next->useStartBypass){
                const auto revision=bypassRevision.load(std::memory_order_acquire);
                const bool bypass=next->startBypassRevision==revision
                    ?next->startBypass:bypassTarget.load(std::memory_order_acquire);
                bypassTarget.store(bypass,std::memory_order_release);
                bypassMix=bypass?0.0f:1.0f;
            }else bypassMix=bypassTarget.load(std::memory_order_acquire)?0.0f:1.0f;
        }
    }
    bool render(float* left,float* right,int frames,const MidiEvent* events,std::size_t eventCount,
                std::uint32_t frameOffset) noexcept override {
        AudioActivityGuard activity(audioActivity,mode==Mode::instrument);
        if(mode==Mode::instrument
            &&stateCaptureRequestSerial.load(std::memory_order_seq_cst)!=0)return false;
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
    bool renderSlot(std::uint32_t slot,float* left,float* right,int frames) noexcept override {
        if(slot!=0)return false;
        return renderEffect(left,right,frames);
    }
    bool render(float* left,float* right,int frames) noexcept override {
        return renderEffect(left,right,frames);
    }
    bool renderEffect(float* left,float* right,int frames) noexcept {
        if(mode!=Mode::effect||!left||!right||frames<=0||frames>HostedRuntime::blockCapacity)return false;
        HostedRuntime* runtime=active.load(std::memory_order_acquire);
        if(!runtime||runtime->failed.load(std::memory_order_relaxed))return false;
        const auto latency=static_cast<std::uint32_t>(std::clamp(
            runtime->latencySamples.load(std::memory_order_relaxed),0,hostedInputMaxLatencySamples));
        const bool bypass=bypassTarget.load(std::memory_order_acquire);
        if(bypass&&bypassMix<=0.0f){
            // Fully bypassed: preserve the placement's reported latency on the
            // dry path so PDC stays constant and un-bypass crossfades stay
            // phase-aligned instead of stepping the whole timeline.
            for(int i=0;i<frames;++i){
                const auto delayed=bypassDryDelay.tick(left[i],right[i],latency);
                left[i]=delayed.left;right[i]=delayed.right;
                if(!std::isfinite(left[i]))left[i]=0.0f;
                if(!std::isfinite(right[i]))right[i]=0.0f;
            }
            return true;
        }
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
                    const auto dryLeft=effectDryLeft[static_cast<std::size_t>(i)];
                    const auto dryRight=effectDryRight[static_cast<std::size_t>(i)];
                    // Keep bypass pre-roll fresh even while fully wet.
                    (void)bypassDryDelay.tick(dryLeft,dryRight,latency);
                    if(!std::isfinite(left[i]))left[i]=dryLeft;
                    if(!std::isfinite(right[i]))right[i]=dryRight;
                }
                return true;
            }
            const float step=bypassRampStep>0.0f?bypassRampStep:1.0f;
            for(int i=0;i<frames;++i){
                if(bypass)bypassMix=std::max(0.0f,bypassMix-step);
                else bypassMix=std::min(1.0f,bypassMix+step);
                const float dryLeft=effectDryLeft[static_cast<std::size_t>(i)];
                const float dryRight=effectDryRight[static_cast<std::size_t>(i)];
                const auto delayed=bypassDryDelay.tick(dryLeft,dryRight,latency);
                const float wetLeft=std::isfinite(left[i])?left[i]:dryLeft;
                const float wetRight=std::isfinite(right[i])?right[i]:dryRight;
                left[i]=delayed.left+(wetLeft-delayed.left)*bypassMix;
                right[i]=delayed.right+(wetRight-delayed.right)*bypassMix;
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
    void panic() noexcept override {
        if(mode==Mode::instrument){
            AudioActivityGuard activity(audioActivity,true);
            if(stateCaptureRequestSerial.load(std::memory_order_seq_cst)!=0)return;
            panicDetach();
            return;
        }
        panicDetach();
    }
    // Off-audio host/project save recapture. The audio side is gated only by
    // lock-free atomics/hazard slots; the plugin's opaque getStateInformation is
    // called exclusively on the owned worker after the runtime is detached.
    void serviceStateCapture() noexcept {
        if(mode!=Mode::instrument)return;
        std::lock_guard<std::recursive_mutex> lock(publicationMutex);
        serviceCaptureMailboxLocked();
        drainRetiredCaptureMailboxesLocked();
    }
    StateCaptureResult recaptureState(double timeoutMs=hostedInstrumentRecaptureTimeoutMs) {
        StateCaptureResult result;
        if(mode!=Mode::instrument){
            result.error="Hosted instrument state recapture is only available for instruments";
            return result;
        }
        const double budget=std::isfinite(timeoutMs)&&timeoutMs>0.0
            ?timeoutMs:hostedInstrumentRecaptureTimeoutMs;
        const auto deadline=std::chrono::steady_clock::now()
            +std::chrono::milliseconds(static_cast<std::int64_t>(std::ceil(budget)));
        std::uint64_t requestSerial=0;
        {
            std::lock_guard<std::recursive_mutex> publicationLock(publicationMutex);
            serviceCaptureMailboxLocked();
            drainRetiredCaptureMailboxesLocked();
            if(captureMailbox||stateCaptureReservation){
                result.busy=true;
                result.error="Hosted instrument state recapture is already in progress; previous saved state retained";
                return result;
            }
            try{ensureStateCaptureWorkerLocked();}
            catch(...){
                result.error="Hosted instrument state recapture worker is unavailable; previous saved state retained";
                return result;
            }
            stateCaptureReservation=true;
            requestSerial=++captureSerialCounter;
            stateCaptureRequestSerial.store(requestSerial,std::memory_order_seq_cst);
        }
        bool quiescent=false;
        while(std::chrono::steady_clock::now()<deadline){
            if(audioActivity.load(std::memory_order_seq_cst)==0){quiescent=true;break;}
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if(!quiescent){
            stateCaptureRequestSerial.store(0,std::memory_order_seq_cst);
            std::lock_guard<std::recursive_mutex> publicationLock(publicationMutex);
            stateCaptureReservation=false;
            result.timedOut=true;
            result.error="Hosted instrument state recapture timed out waiting for the audio callback; previous saved state retained";
            return result;
        }
        std::shared_ptr<StateCaptureMailbox> mailbox;
        bool captureSubmitted=false;
        {
            std::lock_guard<std::recursive_mutex> publicationLock(publicationMutex);
            if(!stateCaptureReservation||stateCaptureRequestSerial.load(std::memory_order_seq_cst)!=requestSerial){
                stateCaptureReservation=false;
                stateCaptureRequestSerial.store(0,std::memory_order_seq_cst);
                result.stale=true;
                result.error="Hosted instrument state recapture was cancelled; previous saved state retained";
                return result;
            }
            HostedRuntime* pendingRuntime=pending.load(std::memory_order_acquire);
            HostedRuntime* activeRuntime=active.load(std::memory_order_acquire);
            HostedRuntime* source=nullptr;
            bool sourceIsPending=false;
            if(pendingRuntime&&!isLegacyMarker(pendingRuntime)&&!isClearPublication(pendingRuntime)){
                source=pendingRuntime;sourceIsPending=true;
            }else if(pendingRuntime&&(isLegacyMarker(pendingRuntime)||isClearPublication(pendingRuntime))){
                source=nullptr;
            }else if(activeRuntime){
                source=activeRuntime;
            }
            if(!source){
                stateCaptureReservation=false;
                stateCaptureRequestSerial.store(0,std::memory_order_seq_cst);
                result.error="Hosted instrument runtime is unavailable; previous saved state retained";
                return result;
            }
            if(source->failed.load(std::memory_order_relaxed)){
                stateCaptureReservation=false;
                stateCaptureRequestSerial.store(0,std::memory_order_seq_cst);
                result.error="Hosted instrument has failed; previous saved state retained";
                return result;
            }
            try{mailbox=std::make_shared<StateCaptureMailbox>();}
            catch(...){
                stateCaptureReservation=false;
                stateCaptureRequestSerial.store(0,std::memory_order_seq_cst);
                result.error="Hosted instrument state recapture out of memory; previous saved state retained";
                return result;
            }
            mailbox->serial=requestSerial;
            mailbox->publicationEpoch=publicationSerial;
            HostedRuntime* runtime=sourceIsPending
                ?pending.exchange(nullptr,std::memory_order_acq_rel)
                :active.exchange(nullptr,std::memory_order_acq_rel);
            if(runtime!=source||!runtime||runtime->failed.load(std::memory_order_relaxed)){
                if(runtime){
                    if(sourceIsPending){
                        HostedRuntime* old=pending.exchange(runtime,std::memory_order_acq_rel);
                        disposeOwned(old);
                    }else{
                        HostedRuntime* old=active.exchange(runtime,std::memory_order_acq_rel);
                        if(old)pushRetired(old);
                    }
                }
                stateCaptureReservation=false;
                stateCaptureRequestSerial.store(0,std::memory_order_seq_cst);
                result.error=runtime&&runtime->failed.load(std::memory_order_relaxed)
                    ?"Hosted instrument has failed; previous saved state retained"
                    :"Hosted instrument runtime is unavailable; previous saved state retained";
                return result;
            }
            mailbox->detachedRuntime=runtime;
            captureMailbox=mailbox;
            audioCaptureMailbox.store(mailbox.get(),std::memory_order_seq_cst);
            {
                std::lock_guard<std::mutex> workerLock(captureWorker->mutex);
                captureWorker->mailbox=mailbox;
            }
            stateCaptureRequestSerial.store(0,std::memory_order_seq_cst);
            stateCaptureReservation=false;
            captureWorker->ready.notify_one();
            captureSubmitted=true;
        }
        if(!captureSubmitted)return result;
        bool done=false;
        {
            std::unique_lock<std::mutex> resultLock(mailbox->resultMutex);
            done=mailbox->resultReady.wait_until(resultLock,deadline,
                [&]{return mailbox->workerDone.load(std::memory_order_acquire);});
        }
        if(!done){
            mailbox->resultAbandoned.store(true,std::memory_order_release);
            result.timedOut=true;
            result.error="Hosted instrument state recapture timed out; previous saved state retained";
            return result;
        }
        {
            std::lock_guard<std::mutex> resultLock(mailbox->resultMutex);
            result.recaptured=mailbox->captured;
            result.error=mailbox->error;
            if(result.recaptured){
                try{result.state=std::move(mailbox->bytes);}
                catch(...){
                    result.recaptured=false;
                    result.error="Hosted instrument state recapture out of memory; previous saved state retained";
                }
            }
        }
        std::lock_guard<std::recursive_mutex> publicationLock(publicationMutex);
        const bool superseded=mailbox->runtimeState.load(std::memory_order_acquire)==StateCaptureMailbox::superseded
            ||mailbox->publicationEpoch!=publicationSerial;
        serviceCaptureMailboxLocked();
        if(superseded){
            result.stale=true;
            result.recaptured=false;
            result.error="Hosted instrument state recapture was superseded; previous saved state retained";
        }
        return result;
    }
private:
    void publishOwned(HostedRuntime* next) noexcept {
        // A null runtime is an explicit unload/clear handoff, not the absence of
        // a publication. Keep it distinct in the single pending handoff word.
        if(next){next->chainEpoch=0;next->useStartBypass=false;next->clearToken=false;}
        else next=clearPendingMarker();
        HostedRuntime* previous=pending.exchange(next,std::memory_order_acq_rel);
        disposeOwned(previous);
    }
    void publishClearImpl(std::uint64_t epoch) noexcept {
        HostedRuntime* token=nullptr;
        if(!clearAllocationFailureForTest){
            try{
                auto owned=std::make_unique<HostedRuntime>(false);
                owned->clearToken=true;
                owned->chainEpoch=epoch;
                owned->useStartBypass=false;
                owned->startBypass=false;
                token=owned.release();
            }catch(...){}
        }
        if(!token)token=acquirePooledClearToken(epoch);
        if(!token)token=clearPendingMarker();
        stagePublication(token);
    }
    void panicDetach() noexcept {
        HostedRuntime* runtime=active.exchange(nullptr,std::memory_order_acq_rel);
        if(!runtime)return;
        HostedRuntime* head=panicResetHead.load(std::memory_order_relaxed);
        do{
            runtime->nextPanicReset.store(head,std::memory_order_relaxed);
        }while(!panicResetHead.compare_exchange_weak(head,runtime,
            std::memory_order_release,std::memory_order_relaxed));
    }
    static void runStateCaptureJob(std::shared_ptr<StateCaptureMailbox> job) noexcept {
        HostedRuntime* runtime=job->detachedRuntime;
        job->detachedRuntime=nullptr;
        bool ok=false;
        std::vector<std::uint8_t> bytes;
        juce::String error;
        if(job->runtimeState.load(std::memory_order_acquire)==StateCaptureMailbox::superseded){
            error="Hosted instrument state capture was superseded";
        }else if(!runtime||!runtime->instance){
            error="Hosted instrument runtime is unavailable";
        }else if(runtime->failed.load(std::memory_order_relaxed)){
            error="Hosted instrument has failed; previous saved state retained";
        }else{
            try{
                juce::MemoryBlock block;
                runtime->instance->getStateInformation(block);
                if(block.getSize()>hostedInstrumentStateMaxBytes){
                    error="Hosted instrument state exceeds the supported bound";
                }else{
                    const auto* data=static_cast<const std::uint8_t*>(block.getData());
                    bytes.assign(data,data+block.getSize());
                    ok=true;
                }
            }catch(const std::exception& exception){
                error=juce::String("Hosted instrument state capture failed: ")
                    +juce::String(exception.what());
            }catch(...){
                error="Hosted instrument state capture failed";
            }
        }
        {
            std::lock_guard<std::mutex> resultLock(job->resultMutex);
            job->captured=ok;
            job->bytes=std::move(bytes);
            job->error=error;
        }
        bool returned=false;
        job->returnedRuntime=runtime;
        int expected=StateCaptureMailbox::capturing;
        if(job->runtimeState.compare_exchange_strong(expected,StateCaptureMailbox::returned,
                std::memory_order_acq_rel,std::memory_order_acquire)){
            returned=true;
        }else{
            job->returnedRuntime=nullptr;
        }
        if(!returned&&runtime)delete runtime;
        {
            std::lock_guard<std::mutex> resultLock(job->resultMutex);
            job->workerDone.store(true,std::memory_order_release);
        }
        job->resultReady.notify_all();
    }
    static void stateCaptureWorkerLoop(std::shared_ptr<StateCaptureWorker> worker) noexcept {
        for(;;){
            std::shared_ptr<StateCaptureMailbox> job;
            {
                std::unique_lock<std::mutex> lock(worker->mutex);
                worker->ready.wait(lock,[&]{return worker->stop||worker->mailbox!=nullptr;});
                if(worker->stop&&!worker->mailbox)return;
                job=std::move(worker->mailbox);
            }
            if(job)runStateCaptureJob(std::move(job));
        }
    }
    void ensureStateCaptureWorkerLocked() {
        if(captureWorker)return;
        auto worker=std::make_shared<StateCaptureWorker>();
        std::thread thread([worker]{stateCaptureWorkerLoop(worker);});
        thread.detach();
        captureWorker=worker;
    }
    void abandonStateCaptureLocked() noexcept {
        if(!captureMailbox)return;
        auto& mailbox=*captureMailbox;
        int status=mailbox.runtimeState.load(std::memory_order_acquire);
        if(status==StateCaptureMailbox::capturing){
            int expected=StateCaptureMailbox::capturing;
            mailbox.runtimeState.compare_exchange_strong(expected,StateCaptureMailbox::superseded,
                std::memory_order_acq_rel,std::memory_order_acquire);
        }else if(status==StateCaptureMailbox::returned){
            int expected=StateCaptureMailbox::returned;
            if(mailbox.runtimeState.compare_exchange_strong(expected,StateCaptureMailbox::superseded,
                    std::memory_order_acq_rel,std::memory_order_acquire)){
                HostedRuntime* runtime=mailbox.returnedRuntime;
                mailbox.returnedRuntime=nullptr;
                disposeOwned(runtime);
            }
        }
    }
    void supersedeStateCaptureLocked() noexcept {
        if(!captureMailbox)return;
        auto& mailbox=*captureMailbox;
        for(int attempt=0;attempt<4;++attempt){
            const int status=mailbox.runtimeState.load(std::memory_order_acquire);
            if(status==StateCaptureMailbox::capturing){
                int expected=StateCaptureMailbox::capturing;
                if(mailbox.runtimeState.compare_exchange_strong(expected,StateCaptureMailbox::superseded,
                        std::memory_order_acq_rel,std::memory_order_acquire))break;
            }else if(status==StateCaptureMailbox::returned){
                int expected=StateCaptureMailbox::returned;
                if(mailbox.runtimeState.compare_exchange_strong(expected,StateCaptureMailbox::superseded,
                        std::memory_order_acq_rel,std::memory_order_acquire)){
                    HostedRuntime* runtime=mailbox.returnedRuntime;
                    mailbox.returnedRuntime=nullptr;
                    disposeOwned(runtime);
                    break;
                }
            }else break;
        }
        if(mailbox.workerDone.load(std::memory_order_acquire)){
            const int status=mailbox.runtimeState.load(std::memory_order_acquire);
            if(status==StateCaptureMailbox::superseded||status==StateCaptureMailbox::adopted)
                retireCaptureMailboxLocked();
        }
    }
    void drainRetiredCaptureMailboxesLocked() noexcept {
        const auto* hazard=captureMailboxHazard.load(std::memory_order_seq_cst);
        for(auto& slot:retiredCaptureMailboxes){
            if(slot&&slot.get()!=hazard)slot.reset();
        }
    }
    void retireCaptureMailboxLocked() noexcept {
        if(!captureMailbox)return;
        const auto* raw=captureMailbox.get();
        if(audioCaptureMailbox.load(std::memory_order_seq_cst)==raw)
            audioCaptureMailbox.store(nullptr,std::memory_order_seq_cst);
        if(captureMailboxHazard.load(std::memory_order_seq_cst)==raw){
            for(auto& slot:retiredCaptureMailboxes){
                if(!slot){slot=std::move(captureMailbox);return;}
            }
            return;
        }
        captureMailbox.reset();
    }
    void serviceCaptureMailboxLocked() noexcept {
        drainRetiredCaptureMailboxesLocked();
        if(!captureMailbox)return;
        auto& mailbox=*captureMailbox;
        if(!mailbox.workerDone.load(std::memory_order_acquire))return;
        int status=mailbox.runtimeState.load(std::memory_order_acquire);
        if(status==StateCaptureMailbox::returned){
            int expected=StateCaptureMailbox::returned;
            if(mailbox.runtimeState.compare_exchange_strong(expected,StateCaptureMailbox::adopted,
                    std::memory_order_acq_rel,std::memory_order_acquire)){
                HostedRuntime* runtime=mailbox.returnedRuntime;
                mailbox.returnedRuntime=nullptr;
                HostedRuntime* old=pending.exchange(runtime,std::memory_order_acq_rel);
                disposeOwned(old);
            }
            status=mailbox.runtimeState.load(std::memory_order_acquire);
        }
        if(status==StateCaptureMailbox::adopted||status==StateCaptureMailbox::superseded)
            retireCaptureMailboxLocked();
    }
    void serviceAudioCaptureReturn() noexcept {
        StateCaptureMailbox* candidate=nullptr;
        for(int attempt=0;attempt<2;++attempt){
            candidate=audioCaptureMailbox.load(std::memory_order_acquire);
            if(!candidate)return;
            captureMailboxHazard.store(candidate,std::memory_order_seq_cst);
            if(audioCaptureMailbox.load(std::memory_order_seq_cst)==candidate)break;
            captureMailboxHazard.store(nullptr,std::memory_order_seq_cst);
            candidate=nullptr;
        }
        if(!candidate)return;
        HostedRuntime* returned=nullptr;
        int expected=StateCaptureMailbox::returned;
        if(candidate->runtimeState.compare_exchange_strong(expected,StateCaptureMailbox::adopted,
                std::memory_order_acq_rel,std::memory_order_acquire)){
            returned=candidate->returnedRuntime;
        }
        captureMailboxHazard.store(nullptr,std::memory_order_seq_cst);
        if(returned)adoptPublication(returned,0);
    }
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
    static bool isLegacyMarker(const HostedRuntime* runtime) noexcept {
        return reinterpret_cast<std::uintptr_t>(runtime)==1;
    }
    bool isPoolToken(const HostedRuntime* runtime) const noexcept {
        if(!runtime||isLegacyMarker(runtime))return false;
        const auto value=reinterpret_cast<std::uintptr_t>(runtime);
        const auto begin=reinterpret_cast<std::uintptr_t>(clearPool.data());
        const auto end=begin+sizeof(clearPool);
        return value>=begin&&value<end&&(value-begin)%sizeof(HostedRuntime)==0;
    }
    HostedRuntime* acquirePooledClearToken(std::uint64_t epoch) noexcept {
        for(auto& token:clearPool){
            bool expected=false;
            if(!token.poolBusy.compare_exchange_strong(expected,true,std::memory_order_acq_rel,
                std::memory_order_relaxed))continue;
            token.instance.reset();
            token.failed.store(false,std::memory_order_relaxed);
            token.sampleRate=48000.0;token.capacity=HostedRuntime::blockCapacity;
            token.latencySamples.store(0,std::memory_order_relaxed);
            token.chainEpoch=epoch;token.startBypassRevision=0;
            token.useStartBypass=false;token.startBypass=false;token.clearToken=true;
            token.nextRetired.store(nullptr,std::memory_order_relaxed);
            return &token;
        }
        return nullptr;
    }
    void disposeOwned(HostedRuntime* runtime) noexcept {
        if(!runtime||isLegacyMarker(runtime))return;
        if(isPoolToken(runtime)){runtime->poolBusy.store(false,std::memory_order_release);return;}
        delete runtime;
    }
    // Message owner disposal for a token removed from staged. Pair the seq_cst
    // staged removal with the audio hazard publication; defer reclamation when
    // the audio owner is still inspecting the token.
    void disposeStagedOwned(HostedRuntime* runtime) noexcept {
        if(!runtime||isLegacyMarker(runtime))return;
        if(stagedHazard.load(std::memory_order_seq_cst)==runtime){
            runtime->nextRetired.store(deferredHead,std::memory_order_relaxed);
            deferredHead=runtime;
            return;
        }
        disposeOwned(runtime);
    }
    HostedRuntime* protectStagedCandidate() noexcept {
        for(int attempt=0;attempt<2;++attempt){
            HostedRuntime* candidate=staged.load(std::memory_order_acquire);
            if(!candidate||isLegacyMarker(candidate))return nullptr;
            stagedHazard.store(candidate,std::memory_order_seq_cst);
            if(staged.load(std::memory_order_seq_cst)==candidate)return candidate;
            stagedHazard.store(nullptr,std::memory_order_seq_cst);
        }
        return nullptr;
    }
    void retireIncoming(HostedRuntime* runtime) noexcept {
        if(!runtime||isLegacyMarker(runtime))return;
        pushRetired(runtime);
    }
    void stagePublication(HostedRuntime* token) noexcept {
        HostedRuntime* previous=staged.exchange(token,std::memory_order_seq_cst);
        if(previous&&previous!=token)disposeStagedOwned(previous);
    }
    bool isClearPublication(const HostedRuntime* runtime) const noexcept {
        return isLegacyMarker(runtime)||(runtime!=nullptr&&runtime->clearToken);
    }
    bool reprepare(HostedRuntime& runtime,double rate) noexcept {
        if(runtime.failed.load(std::memory_order_relaxed))return false;
        try{
            runtime.instance->releaseResources();
            runtime.instance->setPlayConfigDetails(mode==Mode::effect?2:0,2,rate,HostedRuntime::blockCapacity);
            runtime.instance->prepareToPlay(rate,HostedRuntime::blockCapacity);
            runtime.instance->reset();
            runtime.sampleRate=rate;
            const auto latency=std::max(0,runtime.instance->getLatencySamples());
            if(latency>hostedInputMaxLatencySamples){
                runtime.failed.store(true,std::memory_order_release);
                return false;
            }
            runtime.latencySamples.store(latency,std::memory_order_relaxed);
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
#if JUCE_WINDOWS
    static juce::String windowsShortPathOrOriginal(const std::filesystem::path& path){
        // lilv/serd on Windows expects the legacy narrow path for Unicode bundle
        // parents; the short path is an ASCII alias to the same directory.
        std::array<wchar_t,32768> buffer{};
        const auto length=GetShortPathNameW(path.native().c_str(),buffer.data(),
            static_cast<unsigned long>(buffer.size()));
        if(length>0&&length<buffer.size())return juce::String(buffer.data());
        return discoveryPathComponent(path);
    }
#endif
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
    std::atomic<std::uint64_t> bypassRevision{0};
    std::atomic<std::uint64_t> cancelledEpoch{0};
    float bypassMix=1.0f,bypassRampStep=1.0f/960.0f;
    StereoDelayRing bypassDryDelay;
    std::array<float,HostedRuntime::blockCapacity> effectDryLeft{},effectDryRight{};
    std::atomic<HostedRuntime*> pending{nullptr};
    std::atomic<HostedRuntime*> staged{nullptr};
    std::atomic<HostedRuntime*> stagedHazard{nullptr};
    std::atomic<HostedRuntime*> panicResetHead{nullptr};
    HostedRuntime* deferredHead=nullptr;
    std::array<HostedRuntime,8> clearPool{};
    bool clearAllocationFailureForTest=false;
    std::atomic<HostedRuntime*> active{nullptr};
    TestBeforePendingSwapHook beforePendingSwapHook=nullptr;
    void* beforePendingSwapHookContext=nullptr;
    TestAfterStagedObservationHook afterStagedObservationHook=nullptr;
    void* afterStagedObservationHookContext=nullptr;
    alignas(64) std::atomic<HostedRuntime*> retiredHead{nullptr};
    double preparedRate=48000.0;
    TestFactory testFactory;
    std::vector<HostedPluginIdentity> testIdentities;
    mutable std::recursive_mutex publicationMutex;
    std::uint64_t publicationSerial=0;
    std::uint64_t captureSerialCounter=0;
    std::atomic<std::uint64_t> stateCaptureRequestSerial{0};
    std::atomic<int> audioActivity{0};
    std::shared_ptr<StateCaptureMailbox> captureMailbox;
    bool stateCaptureReservation=false;
    std::atomic<StateCaptureMailbox*> audioCaptureMailbox{nullptr};
    std::atomic<StateCaptureMailbox*> captureMailboxHazard{nullptr};
    std::array<std::shared_ptr<StateCaptureMailbox>,8> retiredCaptureMailboxes{};
    std::shared_ptr<StateCaptureWorker> captureWorker;
};
// Bounded ordered-chain owner for InputId 0 hosted effect placements. All host
// slots and their fixed scratch are constructed off-audio; runtime ownership is
// handed off per slot with the same lock-free beginBlock swap. Message-side
// metadata/creation uses the first slot host; audio only touches active/pending
// atomics and callbacks, never allocations, locks or discovery.
class HostedEffectChainHost final : public HostedEffectSource {
public:
    static constexpr std::size_t maxSlots=hostedEffectChainMaxPlacements;
    HostedEffectChainHost() {
        for(auto& slot:slots)slot=std::make_unique<HostedInstrumentHost>(HostedInstrumentHost::Mode::effect);
    }
    HostedEffectChainHost(const HostedEffectChainHost&)=delete;
    HostedEffectChainHost& operator=(const HostedEffectChainHost&)=delete;
    HostedInstrumentHost& metadataHost() noexcept {return *slots[0];}
    const HostedInstrumentHost& metadataHost() const noexcept {return *slots[0];}
    void setTestFactory(HostedInstrumentHost::TestFactory factory,
                        std::vector<HostedPluginIdentity> identities={}){
        metadataHost().setTestFactory(std::move(factory),std::move(identities));
    }
    bool hasTestFactory() const noexcept {return metadataHost().hasTestFactory();}
    void rememberVerifiedSource(const HostedPluginIdentity& identity,const juce::String& path){
        metadataHost().rememberVerifiedSource(identity,path);
    }
    juce::String verifiedSourcePath(const std::string& format,const std::string& identifier,
                                    std::int32_t uniqueId) const {
        return metadataHost().verifiedSourcePath(format,identifier,uniqueId);
    }
    bool describe(const std::string& format,const std::string& identifier,std::int32_t uniqueId,
                  HostedPluginIdentity& result,juce::String& error) const {
        return metadataHost().describe(format,identifier,uniqueId,result,error);
    }
    bool inspect(const std::string& format,const std::string& identifier,std::int32_t uniqueId,
                 HostedPluginIdentity& result,bool& instrument,juce::String& error) const {
        return metadataHost().inspect(format,identifier,uniqueId,result,instrument,error);
    }
    bool discover(const juce::StringArray& explicitPaths,juce::Array<juce::var>& output,bool& truncated,
                  juce::String& error) const {
        return metadataHost().discover(explicitPaths,output,truncated,error);
    }
    std::unique_ptr<HostedRuntime> createRuntime(const HostedPluginIdentity& identity,
            const std::vector<std::uint8_t>& state,bool applyState,double sampleRate,
            std::vector<std::uint8_t>* capturedState,juce::String& error) {
        return metadataHost().createRuntime(identity,state,applyState,sampleRate,capturedState,error);
    }
    void drainRetired() noexcept {for(auto& slot:slots)slot->drainRetired();}
    void servicePanicReset() noexcept {for(auto& slot:slots)slot->servicePanicReset();}
    bool prepare(double sampleRate,juce::String& error) {
        error={};
        bool ok=true;
        for(auto& slot:slots){
            juce::String slotError;
            if(!slot->prepare(sampleRate,slotError)){
                ok=false;
                if(error.isEmpty())error=slotError.isNotEmpty()?slotError:juce::String("Hosted effect prepare failed");
            }
        }
        return ok;
    }
    void publishSlotRuntime(std::size_t slot,std::unique_ptr<HostedRuntime> runtime,bool bypass,
                            std::uint64_t epoch) noexcept {
        if(slot>=slots.size())return;
        slots[slot]->publishRuntime(std::move(runtime),bypass,epoch);
    }
    void publishSlotClear(std::size_t slot,std::uint64_t epoch) noexcept {
        if(slot>=slots.size())return;
        slots[slot]->publishClear(epoch);
    }
    void commitSlotStaged(std::size_t slot,std::uint64_t epoch) noexcept {
        if(slot>=slots.size())return;
        slots[slot]->commitStagedEpoch(epoch);
    }
    void discardSlotPendingEpoch(std::size_t slot,std::uint64_t epoch) noexcept {
        if(slot>=slots.size())return;
        slots[slot]->discardPendingEpoch(epoch);
    }
    bool slotHasPendingEpoch(std::size_t slot,std::uint64_t epoch) const noexcept {
        return slot<slots.size()&&slots[slot]->hasPendingEpoch(epoch);
    }
    void setSlotBypassTarget(std::size_t slot,bool bypass) noexcept {
        if(slot<slots.size())slots[slot]->setBypassTarget(bypass);
    }
    bool slotHasRuntime(std::size_t slot) const noexcept {
        return slot<slots.size()&&slots[slot]->hasRuntime();
    }
    bool slotActiveFailed(std::size_t slot) const noexcept {
        return slot<slots.size()&&slots[slot]->activeFailed();
    }
    int slotReportedLatency(std::size_t slot) const noexcept {
        return slot<slots.size()?slots[slot]->reportedLatencySamples():0;
    }
    void beginBlock(std::uint64_t chainEpoch) noexcept override {
        for(auto& slot:slots)slot->beginBlock(chainEpoch);
    }
    bool hasActiveEffect() const noexcept override {
        for(const auto& slot:slots)if(slot->hasActiveEffect())return true;
        return false;
    }
    bool renderSlot(std::uint32_t slot,float* left,float* right,int frames) noexcept override {
        if(slot>=slots.size())return false;
        return slots[slot]->render(left,right,frames);
    }
    int slotLatencySamples(std::uint32_t slot) const noexcept override {
        return slot<slots.size()?slots[slot]->effectLatencySamples():0;
    }
    bool render(float* left,float* right,int frames) noexcept override {return renderSlot(0,left,right,frames);}
    void endBlock() noexcept override {for(auto& slot:slots)slot->endBlock();}
    void panic() noexcept override {for(auto& slot:slots)slot->panic();}
private:
    std::array<std::unique_ptr<HostedInstrumentHost>,maxSlots> slots{};
};
} // namespace aion
