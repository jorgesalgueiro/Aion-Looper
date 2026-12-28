// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "HostedInstrument.h"
#include "PluginChain.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
namespace aion {
// Message-owner library for verified hosted VST3/LV2 plugins. Reference aliases
// are display/edit names only; the stable key and verified plugin identity are
// persisted independently. Runtime data never lives here and the audio callback
// never reads or mutates this model.
inline constexpr std::uint32_t pluginLibraryStateVersion=1;
inline constexpr std::size_t pluginLibraryCapacity=64;
inline constexpr std::size_t pluginLibraryErrorBytes=512;
enum class PluginLibraryStatus : std::uint8_t {unscanned=0,ready=1,missing=2,failed=3};
inline const char* pluginLibraryStatusName(PluginLibraryStatus status) noexcept {
    switch(status){
        case PluginLibraryStatus::unscanned:return "unscanned";
        case PluginLibraryStatus::ready:return "ready";
        case PluginLibraryStatus::missing:return "missing";
        case PluginLibraryStatus::failed:return "failed";
    }
    return "failed";
}
inline bool parsePluginLibraryStatus(std::string_view text,PluginLibraryStatus& output) noexcept {
    if(text=="unscanned"){output=PluginLibraryStatus::unscanned;return true;}
    if(text=="ready"){output=PluginLibraryStatus::ready;return true;}
    if(text=="missing"){output=PluginLibraryStatus::missing;return true;}
    if(text=="failed"){output=PluginLibraryStatus::failed;return true;}
    return false;
}
struct PluginLibraryEntry {
    std::uint64_t key=0;
    plugin_chain::Alias reference{};
    HostedPluginIdentity plugin{};
    bool instrument=false;
    PluginLibraryStatus status=PluginLibraryStatus::unscanned;
    std::string error;
};
struct PluginLibraryState {
    std::uint64_t nextKey=1;
    std::vector<PluginLibraryEntry> entries;
};
inline bool emptyPluginLibrary(const PluginLibraryState& state) noexcept {
    return state.nextKey==1&&state.entries.empty();
}
inline bool validPluginLibraryReference(const plugin_chain::Alias& reference) noexcept {
    plugin_chain::Alias validated;
    return plugin_chain::parseAlias(reference.text(),validated)&&validated==reference;
}
inline bool validPluginLibraryState(const PluginLibraryState& state) noexcept {
    if(state.nextKey==0||state.entries.size()>pluginLibraryCapacity)return false;
    for(std::size_t i=0;i<state.entries.size();++i){
        const auto& entry=state.entries[i];
        if(entry.key==0||entry.key>=state.nextKey)return false;
        if(!validPluginLibraryReference(entry.reference))return false;
        if(!validHostedPluginIdentity(entry.plugin))return false;
        if(static_cast<unsigned>(entry.status)>static_cast<unsigned>(PluginLibraryStatus::failed))return false;
        if(!validHostedUtf8Text(entry.error,0,pluginLibraryErrorBytes))return false;
        for(std::size_t j=0;j<i;++j){
            if(state.entries[j].key==entry.key)return false;
            if(state.entries[j].reference==entry.reference)return false;
        }
    }
    return true;
}
inline PluginLibraryEntry* findPluginLibraryEntry(PluginLibraryState& state,std::uint64_t key) noexcept {
    for(auto& entry:state.entries)if(entry.key==key)return &entry;
    return nullptr;
}
inline const PluginLibraryEntry* findPluginLibraryEntry(const PluginLibraryState& state,std::uint64_t key) noexcept {
    for(const auto& entry:state.entries)if(entry.key==key)return &entry;
    return nullptr;
}
inline bool pluginLibraryReferenceAvailable(const PluginLibraryState& state,
                                           const plugin_chain::Alias& reference,
                                           std::uint64_t ignoreKey=0) noexcept {
    for(const auto& entry:state.entries)
        if(entry.key!=ignoreKey&&entry.reference==reference)return false;
    return true;
}
inline bool pluginLibraryIdentityPresent(const PluginLibraryState& state,
                                         const HostedPluginIdentity& identity,
                                         std::uint64_t ignoreKey=0) noexcept {
    for(const auto& entry:state.entries){
        if(entry.key==ignoreKey)continue;
        if(entry.plugin.format==identity.format&&entry.plugin.identifier==identity.identifier
            &&entry.plugin.uniqueId==identity.uniqueId)return true;
    }
    return false;
}
} // namespace aion
