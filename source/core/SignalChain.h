// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <array>
#include <cstdint>
#include <string_view>
namespace aion {
inline constexpr std::string_view defaultSignalChain="QCATFODBVKZG";
inline constexpr std::string_view signalChainCodes="BVDTFOCKQAZGH";
// Original built-in codes, including effects not ported yet. No strings or
// dynamic routing storage on audio. A file-defined effect may occupy any other
// free ASCII letter: `codes` reserves room for the built-in set plus registered
// custom letters, and validity is checked against a caller-supplied letter mask
// instead of redefining the built-in catalog as a file-format whitelist.
struct SignalChain {
    static constexpr unsigned capacity=16;
    std::array<char,capacity> codes{'Q','C','A','T','F','O','D','B','V','K','Z','G'};
    std::uint8_t size=12;
    constexpr std::string_view text() const noexcept {return {codes.data(),size};}
    constexpr bool contains(char code) const noexcept {return text().find(code)!=std::string_view::npos;}
    bool operator==(const SignalChain&) const noexcept = default;
};
constexpr std::uint32_t signalChainLetterBit(char code) noexcept {
    return code<'A'||code>'Z'?0u:1u<<static_cast<unsigned>(code-'A');
}
// Built-in codes plus every letter whose bit is set in `customLetters`. The
// single-argument form keeps the historical built-in-only rule.
constexpr bool validSignalChain(const SignalChain& chain,std::uint32_t customLetters) noexcept {
    if(!chain.size||chain.size>chain.codes.size())return false;
    for(unsigned i=0;i<chain.codes.size();++i){
        if(i>=chain.size){if(chain.codes[i])return false;continue;}
        const char code=chain.codes[i];
        const bool known=signalChainCodes.find(code)!=std::string_view::npos
            ||(customLetters&signalChainLetterBit(code));
        if(!known)return false;
        for(unsigned j=0;j<i;++j)if(chain.codes[j]==code)return false;
    }
    return true;
}
constexpr bool validSignalChain(const SignalChain& chain) noexcept {
    return validSignalChain(chain,0);
}
struct ChainPreset {std::string_view name;std::string_view order;};
// Unchanged DEFAULT_FX_PRESETS from reference effects.js. Order only; names are
// UI/CLI identifiers, not effect-state or full-preset requests.
inline constexpr std::array<ChainPreset,27> factoryChainPresets{{
 {"Vocal Air","CQATFODBVKZG"},{"Vocal Crunch","CQOTFADBVKZG"},{"Vocal Space","KCQATFODBVGZ"},
 {"Guitar Clean","CQATFODBVKZG"},{"Guitar Crunch","OCQATFDBVKZG"},{"Guitar Lead","OCQDATFBVKZG"},
 {"Shoegaze","FDBKQCATVOZG"},{"Metal Lead","OTDQCAFBVKZG"},
 {"Bass Heavy","CQOATFDBVKZG"},{"Bass Fuzz","FCQOATDBVKZG"},
 {"Dub Echo","DQCATFBVKZG"},{"Slapback","DCQATFOBVKZG"},{"Arp Cascade","AKDQCTFOBVGZ"},
 {"Ethereal","KBAQCTFODVZG"},{"Drone Void","KVDQCATFOBZG"},{"Drone Grit","FTVQCAODBKZG"},{"Deep Space","KVDBQCATFOZG"},
 {"Lo-Fi Tape","ZGCQDATFOVBK"},{"Lo-Fi Vinyl","GZVQCATFODBK"},{"Tape Sludge","FOCQATDBVKZG"},
 {"Exp Granular","AKZQCTFODBVG"},{"Glitch Storm","ZAFQCTODBVGK"},{"Broken Radio","QTCAFODBVKZG"},
 {"Width","ZKQCATFODBVG"},{"Crystal Pluck","ACQKFTODBVZG"},{"Techno Kick","TQCAFODBVKZG"},
 {"Master Glue","QCG"}
}};
constexpr const ChainPreset* findChainPreset(std::string_view name) noexcept {
 for(const auto& p:factoryChainPresets)if(p.name==name)return &p;
 return nullptr;
}
// Message/test owner normalizer, mirroring the original built-in chain setter.
// Admission limits external input length before this function is called. Letters
// present in `customLetters` survive normalization; unknown letters are dropped
// exactly like the original ignored non-catalog characters.
constexpr SignalChain normalizedSignalChain(std::string_view input,std::uint32_t customLetters=0) noexcept {
    SignalChain chain;chain.codes={};chain.size=0;
    for(char c:input){
        if(c>='a'&&c<='z')c=static_cast<char>(c-'a'+'A');
        const bool known=signalChainCodes.find(c)!=std::string_view::npos
            ||(customLetters&signalChainLetterBit(c));
        if(known&&!chain.contains(c)&&chain.size<chain.codes.size())chain.codes[chain.size++]=c;
    }
    return chain.size?chain:SignalChain{};
}
}
