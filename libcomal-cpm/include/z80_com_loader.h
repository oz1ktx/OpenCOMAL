#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace comal::cpm {

struct Z80ComImage {
    static constexpr std::size_t kMemorySize = 65536;
    static constexpr std::uint16_t kLoadAddress = 0x0100;
    static constexpr std::uint16_t kWarmBootAddress = 0x0000;
    static constexpr std::uint16_t kBdosVectorAddress = 0x0005;
    static constexpr std::uint16_t kBdosEntryAddress = 0xF000;
    static constexpr std::uint16_t kDefaultDmaAddress = 0x0080;
    static constexpr std::uint16_t kCcpAddress = 0xE800;   // only used by the command prompt
    static constexpr std::uint16_t kCcpSize = kBdosEntryAddress - kCcpAddress;

    // BIOS jump table on a page boundary, as programs that replace the low byte
    // of the word at 0001h expect: the 17 CP/M 2.2 entries, then the 16 added by
    // CP/M 3. Each JP leads to its own one-byte trap address, so programs may also
    // copy the targets out of the table. The table is filled with JPs up to the
    // traps (kBiosTableSlots); a call to a slot past the last function stops the
    // run with its number instead of running into other code.
    static constexpr std::uint16_t kBiosAddress = 0xFA00;
    static constexpr std::uint16_t kBiosTrapAddress = kBiosAddress + 0x80;
    static constexpr int kBiosFunctionCount = 33;
    static constexpr int kBiosTableSlots = 0x80 / 3;

    std::array<std::uint8_t, kMemorySize> memory{};
    std::uint16_t entryPoint{kLoadAddress};
    std::uint16_t dmaAddress{kDefaultDmaAddress};
    std::size_t imageSize{0};
};

/// Write the jumps at 0000h and 0005h and, unless biosTable is false, the
/// BIOS jump table. The rest of memory is left alone. A warm boot repairs
/// only the jumps: programs and RSXs may have patched the BIOS table, and
/// real CP/M does not reload it either.
void writeCpmVectors(std::array<std::uint8_t, Z80ComImage::kMemorySize>& memory, bool biosTable = true);

bool loadZ80ComImage(const std::string& filePath,
                     Z80ComImage& outImage,
                     std::string& error,
                     std::size_t maxProgramBytes = Z80ComImage::kBdosEntryAddress - Z80ComImage::kLoadAddress);

} // namespace comal::cpm
