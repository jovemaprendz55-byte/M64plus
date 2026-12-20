#include "rdp_command_stream.h"

#include <cstring>

namespace n64vk { namespace rdp {
namespace {

constexpr uint8_t kWords64ByOpcode[64] = {
    1, 1, 1, 1, 1, 1, 1, 1,
    4, 6, 12, 14, 12, 14, 20, 22,
    1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1,
    2, 2, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1,
};

struct CallbackCounter {
    CommandCallback callback;
    void* user;
    size_t emitted;
};

bool count_callback(const CommandView& command, void* opaque) {
    auto& state = *static_cast<CallbackCounter*>(opaque);
    if (!state.callback(command, state.user)) return false;
    ++state.emitted;
    return true;
}

} // namespace

size_t command_word_count(uint8_t opcode) {
    if (opcode >= 64) return 0;
    return static_cast<size_t>(kWords64ByOpcode[opcode]) * 2u;
}

DecodeStatus decode_command_stream(
    const uint32_t* words,
    size_t word_count,
    CommandCallback callback,
    void* user,
    size_t* consumed_words) {
    if (consumed_words) *consumed_words = 0;
    if ((!words && word_count != 0) || !callback)
        return DecodeStatus::InvalidInput;

    size_t offset = 0;
    while (offset < word_count) {
        const uint8_t opcode =
            static_cast<uint8_t>((words[offset] >> 24u) & 0x3fu);
        const size_t packet_words = command_word_count(opcode);
        if (packet_words == 0)
            return DecodeStatus::InvalidInput;
        if (packet_words > word_count - offset) {
            if (consumed_words) *consumed_words = offset;
            return DecodeStatus::IncompleteCommand;
        }

        const CommandView view{opcode, words + offset, packet_words};
        if (!callback(view, user)) {
            if (consumed_words) *consumed_words = offset;
            return DecodeStatus::InvalidInput;
        }
        offset += packet_words;
    }

    if (consumed_words) *consumed_words = offset;
    return DecodeStatus::Complete;
}

CommandStreamAccumulator::CommandStreamAccumulator(
    uint32_t* storage, size_t capacity_words)
    : storage_(storage), capacity_words_(capacity_words), used_words_(0) {}

DecodeStatus CommandStreamAccumulator::append(
    const uint32_t* words, size_t word_count,
    CommandCallback callback, void* user, size_t* emitted_commands) {
    if (emitted_commands) *emitted_commands = 0;
    if (!storage_ || capacity_words_ == 0 || (!words && word_count != 0) ||
        !callback || used_words_ > capacity_words_ ||
        word_count > capacity_words_ - used_words_) {
        return DecodeStatus::InvalidInput;
    }

    if (word_count != 0) {
        std::memcpy(storage_ + used_words_, words, word_count * sizeof(uint32_t));
        used_words_ += word_count;
    }

    CallbackCounter counter{callback, user, 0};
    size_t consumed = 0;
    const DecodeStatus status = decode_command_stream(
        storage_, used_words_, count_callback, &counter, &consumed);

    if (consumed > used_words_) return DecodeStatus::InvalidInput;
    const size_t remaining = used_words_ - consumed;
    if (remaining != 0 && consumed != 0) {
        std::memmove(storage_, storage_ + consumed, remaining * sizeof(uint32_t));
    }
    used_words_ = remaining;
    if (emitted_commands) *emitted_commands = counter.emitted;
    return status;
}

} } // namespace n64vk::rdp
