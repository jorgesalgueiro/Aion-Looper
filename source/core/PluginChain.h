// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "SignalChain.h"
#include <cstddef>
#include <span>
#include <string>

namespace aion::plugin_chain {

// Control-thread plan only. The existing SignalChain and project encodings
// remain unchanged. A reference is a library alias, never a path or a DSP ID.
struct Alias {
    std::array<char, 16> bytes{};
    std::uint8_t size = 0;
    constexpr std::string_view text() const noexcept { return size <= bytes.size() ? std::string_view(bytes.data(), size) : std::string_view{}; }
    bool operator==(const Alias&) const = default;
};

constexpr char upper(char c) noexcept {
    return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
}

constexpr bool parseAlias(std::string_view input, Alias& output) noexcept {
    Alias next;
    if (input.empty() || input.size() > next.bytes.size()) return false;
    for (char c : input) {
        c = upper(c);
        const bool letter = c >= 'A' && c <= 'Z';
        if (!letter && (!next.size || (!(c >= '0' && c <= '9') && c != '_' && c != '-')))
            return false;
        next.bytes[next.size++] = c;
    }
    output = next;
    return true;
}

struct Slot {
    char letter = 0;
    Alias alias{};
    constexpr bool external() const noexcept { return alias.size != 0; }
    bool operator==(const Slot&) const = default;
};

struct Plan {
    static constexpr unsigned maxExternal = 16;
    static constexpr unsigned maxText = 256;
    std::array<Slot, SignalChain::capacity + maxExternal> slots{};
    unsigned size = 0;
    bool operator==(const Plan&) const = default;

    std::string text() const {
        if (size > slots.size()) return {};
        std::string out;
        for (unsigned i = 0; i < size; ++i) {
            const auto& slot = slots[i];
            if (slot.external()) {
                out += '[';
                out += slot.alias.text();
                out += ']';
            } else out += slot.letter;
        }
        return out;
    }
};

enum class Error { none, tooLong, missingClose, invalidAlias, invalidLetter,
                   tooManyLetters, tooManyPlugins, unknownAlias, ambiguousAlias, instrument,
                   malformedPlan, libraryTooLarge };
struct Result {
    Error error = Error::none;
    std::size_t offset = 0; // zero-based byte offset into the original entry
    constexpr explicit operator bool() const noexcept { return error == Error::none; }
};

// Only call for the new bracket-aware editor. Legacy project readers retain
// their own normalization, empty-chain and unknown-slot policies.
constexpr Result parse(std::string_view input, Plan& output,
                       std::uint32_t customLetters = 0) noexcept {
    if (input.size() > Plan::maxText) return {Error::tooLong, Plan::maxText};
    Plan next;
    unsigned external = 0;
    std::uint32_t seen = 0;
    for (std::size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '[') {
            const auto close = input.find(']', i + 1);
            if (close == input.npos) return {Error::missingClose, i};
            Alias ref;
            if (!parseAlias(input.substr(i + 1, close - i - 1), ref))
                return {Error::invalidAlias, i};
            if (external == Plan::maxExternal) return {Error::tooManyPlugins, i};
            ++external;
            next.slots[next.size++].alias = ref;
            i = close;
            continue;
        }
        const char c = upper(input[i]);
        const auto bit = signalChainLetterBit(c);
        if (!bit || (signalChainCodes.find(c) == signalChainCodes.npos && !(customLetters & bit)))
            return {Error::invalidLetter, i};
        if (seen & bit) continue;
        if (next.size - external == SignalChain::capacity) return {Error::tooManyLetters, i};
        seen |= bit;
        next.slots[next.size++].letter = c;
    }
    output = next;
    return {};
}

// Input-track editor parse: repeated native letters are independent placements
// (for example TT on InputId 0), while bracketed aliases use the same syntax and
// limits as the loop editor. Native letters are restricted to the caller's
// allowed mask; maxNative/maxExternal bound the complete plan.
constexpr Result parseWithRepeatedLetters(std::string_view input, Plan& output,
        std::uint32_t allowedNativeLetters, unsigned maxNative, unsigned maxExternal) noexcept {
    if (input.size() > Plan::maxText) return {Error::tooLong, Plan::maxText};
    Plan next;
    unsigned native = 0, external = 0;
    for (std::size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '[') {
            const auto close = input.find(']', i + 1);
            if (close == input.npos) return {Error::missingClose, i};
            Alias ref;
            if (!parseAlias(input.substr(i + 1, close - i - 1), ref))
                return {Error::invalidAlias, i};
            if (external == maxExternal) return {Error::tooManyPlugins, i};
            if (next.size >= next.slots.size()) return {Error::malformedPlan, i};
            ++external;
            next.slots[next.size++].alias = ref;
            i = close;
            continue;
        }
        const char c = upper(input[i]);
        const auto bit = signalChainLetterBit(c);
        if (!bit || !(allowedNativeLetters & bit)) return {Error::invalidLetter, i};
        if (native == maxNative) return {Error::tooManyLetters, i};
        if (next.size >= next.slots.size()) return {Error::malformedPlan, i};
        ++native;
        next.slots[next.size++].letter = c;
    }
    output = next;
    return {};
}

// Resolve only trusted, already-scanned entries. The caller owns stable
// library IDs. Each position needs a separate runtime and saved instance.
struct LibraryEntry {
    Alias alias;
    std::uint64_t id;
    bool instrument;
};
using Bindings = std::array<std::uint64_t, SignalChain::capacity + Plan::maxExternal>;
struct Resolution {
    Error error = Error::none;
    unsigned slot = 0;
};
inline Resolution resolve(const Plan& plan, std::span<const LibraryEntry> library,
                          Bindings& output) noexcept {
    if (plan.size > plan.slots.size()) return {Error::malformedPlan, 0};
    if (library.size() > 4096) return {Error::libraryTooLarge, 0};
    Bindings next{};
    for (unsigned i = 0; i < plan.size; ++i) {
        const auto& slot = plan.slots[i];
        if (!slot.external()) {
            if (!signalChainLetterBit(slot.letter)) return {Error::malformedPlan, i};
            continue;
        }
        Alias validated;
        if (slot.letter || !parseAlias(slot.alias.text(), validated) || validated != slot.alias)
            return {Error::malformedPlan, i};
        const LibraryEntry* match = nullptr;
        for (const auto& entry : library) {
            if (entry.alias != slot.alias) continue;
            if (match) return {Error::ambiguousAlias, i};
            match = &entry;
        }
        if (!match || !match->id) return {Error::unknownAlias, i};
        if (match->instrument) return {Error::instrument, i};
        next[i] = match->id;
    }
    output = next;
    return {};
}
} // namespace aion::plugin_chain
