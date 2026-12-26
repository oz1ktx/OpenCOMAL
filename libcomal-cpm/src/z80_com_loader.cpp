#include "z80_com_loader.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <vector>

namespace comal::cpm {

void writeCpmVectors(std::array<std::uint8_t, Z80ComImage::kMemorySize>& memory, bool biosTable)
{
    const auto putJump = [&memory](std::size_t address, int target) {
        memory[address] = 0xC3;
        memory[address + 1] = static_cast<std::uint8_t>(target & 0xFF);
        memory[address + 2] = static_cast<std::uint8_t>((target >> 8) & 0xFF);
    };

    putJump(Z80ComImage::kWarmBootAddress, Z80ComImage::kBiosAddress + 3);   // BIOS WBOOT
    putJump(Z80ComImage::kBdosVectorAddress, Z80ComImage::kBdosEntryAddress);
    if (!biosTable) {
        return;
    }

    for (int function = 0; function < Z80ComImage::kBiosTableSlots; ++function) {
        putJump(static_cast<std::size_t>(Z80ComImage::kBiosAddress + 3 * function),
                Z80ComImage::kBiosTrapAddress + function);
        memory[static_cast<std::size_t>(Z80ComImage::kBiosTrapAddress + function)] = 0xC9;   // RET
    }
}

bool loadZ80ComImage(const std::string& filePath,
                     Z80ComImage& outImage,
                     std::string& error,
                     std::size_t maxProgramBytes)
{
    std::ifstream input(filePath, std::ios::binary);
    if (!input) {
        error = "Unable to open .COM file: " + filePath;
        return false;
    }

    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(input)),
                                          std::istreambuf_iterator<char>());
    if (!input.good() && !input.eof()) {
        error = "Failed while reading .COM file: " + filePath;
        return false;
    }

    if (bytes.empty()) {
        error = "Empty .COM file is not allowed";
        return false;
    }

    const std::size_t hardLimit = Z80ComImage::kBdosEntryAddress - Z80ComImage::kLoadAddress;
    const std::size_t allowedSize = std::min(maxProgramBytes, hardLimit);
    if (bytes.size() > allowedSize) {
        error = "Program exceeds allowed TPA size";
        return false;
    }

    outImage.memory.fill(0);
    writeCpmVectors(outImage.memory);
    outImage.entryPoint = Z80ComImage::kLoadAddress;
    outImage.dmaAddress = Z80ComImage::kDefaultDmaAddress;
    outImage.imageSize = bytes.size();

    std::copy(bytes.begin(),
              bytes.end(),
              outImage.memory.begin() + static_cast<std::size_t>(Z80ComImage::kLoadAddress));

    error.clear();
    return true;
}

} // namespace comal::cpm
