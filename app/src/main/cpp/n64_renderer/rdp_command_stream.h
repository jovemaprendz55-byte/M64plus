#pragma once

#include <cstddef>
#include <cstdint>

namespace n64vk::rdp {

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

// Walks a buffer containing complete RDP command words.
// If the last command is truncated, no callback is issued for that command.
// A callback returning false stops decoding and returns InvalidInput.
DecodeStatus decode_command_stream(
    const uint32_t* words,
    size_t word_count,
    CommandCallback callback,
    void* user,
    size_t* consumed_words = nullptr);

} // namespace n64vk::rdp
