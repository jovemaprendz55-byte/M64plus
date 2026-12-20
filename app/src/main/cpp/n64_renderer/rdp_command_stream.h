#pragma once

#include <cstddef>
#include <cstdint>

namespace n64vk { namespace rdp {

// A decoded view into the caller-owned RDP command buffer.
// The view is valid only for the duration of the callback.
struct CommandView {
    uint8_t opcode;
    const uint32_t* words;
    size_t word_count;
};

enum class DecodeStatus : uint8_t {
    Complete,
    IncompleteCommand,
    InvalidInput,
};

using CommandCallback = bool (*)(const CommandView& command, void* user);

// Returns the command size in 32-bit words for a valid six-bit RDP opcode.
// Zero means that the opcode is not recognized by this decoder.
size_t command_word_count(uint8_t opcode);

// Retains incomplete packets across DMA reads. Storage is owned by the caller.
class CommandStreamAccumulator {
public:
    CommandStreamAccumulator(uint32_t* storage, size_t capacity_words);
    DecodeStatus append(const uint32_t* words, size_t word_count,
                        CommandCallback callback, void* user,
                        size_t* emitted_commands = nullptr);
    size_t pending_words() const { return used_words_; }
    void reset() { used_words_ = 0; }

private:
    uint32_t* storage_;
    size_t capacity_words_;
    size_t used_words_;
};

// Walks a buffer containing complete RDP command words.
// If the last command is truncated, no callback is issued for that command.
// A callback returning false stops decoding and returns InvalidInput.
DecodeStatus decode_command_stream(
    const uint32_t* words,
    size_t word_count,
    CommandCallback callback,
    void* user,
    size_t* consumed_words = nullptr);

} } // namespace n64vk::rdp
