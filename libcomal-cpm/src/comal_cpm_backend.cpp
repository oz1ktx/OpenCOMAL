#include "comal_cpm_backend.h"

#include <Z80.h>

#include <QByteArray>
#include <QFile>
#include <QDir>
#include <QFileInfo>
#include <QTemporaryFile>
#include <QStringList>

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace comal::cpm {
namespace {

constexpr std::uint16_t kCommandTailAddress = 0x0080;
constexpr std::uint16_t kDefaultFcb1Address = 0x005C;
constexpr std::uint16_t kDefaultFcb2Address = 0x006C;
#ifdef OPENCOMAL_SJASMPLUS_PATH
constexpr const char* kSjasmplusPath = OPENCOMAL_SJASMPLUS_PATH;
#else
constexpr const char* kSjasmplusPath = "sjasmplus";
#endif

/// Digital Research's CCP, assembled for kCcpAddress (see ccp/), and the
/// same assembled one page lower. The bytes that differ are the high bytes
/// of addresses, so the CCP can be loaded on any page, as MOVCPM did.
constexpr std::uint8_t kCcpImage[] = {
#include "ccp_image.inc"
};
constexpr std::uint8_t kCcpImageOnePageLower[] = {
#include "ccp_image_low.inc"
};
static_assert(sizeof(kCcpImage) <= Z80ComImage::kCcpSize);
static_assert(sizeof(kCcpImage) == sizeof(kCcpImageOnePageLower));

constexpr std::uint16_t kCurrentDiskAddress = 0x0004;   // user number (high nibble) and drive
constexpr std::uint16_t kCcpBufferOffset = 6;   // max length, then comlen and the text

enum class Z80ExitReason {
    Running,
    Halt,
    WarmBoot,
    BdosTerminate,
    UnsupportedBdos,
    UnsupportedBios,
    InstructionLimit,
    InputExhausted,
    InternalError,
    PromptExit,
};

/// Console input built from a pre-supplied string plus an optional
/// line-based provider (the original RunRequest input model).
class BufferedConsoleInput final : public IConsoleInput {
public:
    BufferedConsoleInput(std::string initial, std::function<std::string()> provider)
        : buffer_(std::move(initial)), provider_(std::move(provider))
    {
    }

    // Only input that has already arrived counts: polling must not block
    // on the line-based provider.
    bool keyAvailable() override { return pos_ < buffer_.size(); }

    std::optional<std::uint8_t> readKey() override
    {
        if (pos_ >= buffer_.size() && provider_) {
            buffer_.erase(0, pos_);
            pos_ = 0;
            buffer_ += provider_();
        }
        if (pos_ >= buffer_.size()) {
            return std::nullopt;
        }
        return static_cast<std::uint8_t>(buffer_[pos_++]);
    }

private:
    std::string buffer_;
    std::size_t pos_{0};
    std::function<std::string()> provider_;
};

/// CP/M 3 banked memory: stubs for now. There is only bank 0, the whole 64K,
/// so the BIOS bank calls (SELMEM, SETBNK, XMOVE) are remembered but every
/// bank number reaches the same memory. To give a CP/M 3 program more memory,
/// add banks here, switch the memory below a common area with SELMEM, and make
/// bankedByte() look in the bank it is given.
struct MemoryBanks {
    static constexpr int kBankCount = 1;
    std::uint8_t selected{0};     ///< SELMEM: the bank the CPU sees
    std::uint8_t dmaBank{0};      ///< SETBNK: the bank for the next sector READ/WRITE
    /// XMOVE: destination and source bank for the next MOVE only.
    std::optional<std::pair<std::uint8_t, std::uint8_t>> nextMove;
};

struct Z80Machine {
    std::array<std::uint8_t, Z80ComImage::kMemorySize> memory{};
    Z80* cpu{nullptr};
    Z80ExitReason exitReason{Z80ExitReason::Running};
    std::uint8_t unsupportedBdosFunction{0};
    int unsupportedBiosFunction{0};
    bool commandPrompt{false};
    /// Set when a program run without the prompt chains (BDOS 47): the CCP
    /// runs the chained command, and the run ends when it would prompt again.
    bool chainOnly{false};
    std::string internalError;
    std::string consoleOutput;
    IConsoleInput* consoleInput{nullptr};
    std::deque<std::uint8_t> unreadKeys;   // given back by a BDOS extension, read before consoleInput
    std::function<void(const std::string&)> consoleOutputSink;
    std::function<void(const BdosTraceEvent&)> bdosTrace;
    std::function<void(const BiosTraceEvent&)> biosTrace;
    int consoleColumn{0};
    std::filesystem::path hostBaseDir;
    std::uint16_t dmaAddress{Z80ComImage::kDefaultDmaAddress};
    std::uint8_t currentDrive{0};
    /// Where the CCP is loaded: E800h, or lower when RSXs are below the BDOS.
    std::uint16_t ccpAddress{Z80ComImage::kCcpAddress};
    std::uint8_t currentUser{0};
    std::vector<std::array<std::uint8_t, 32>> searchResults;   // BDOS 17/18
    std::size_t searchIndex{0};
    std::chrono::steady_clock::time_point startTime{std::chrono::steady_clock::now()};
    std::uint8_t cpmVersion{0x22};         // BDOS 12 and the SCB
    std::time_t scbClockTime{0};           // the second last written to the SCB clock
    bool rsxsLoaded{false};                // RSXs are linked in front of the BDOS
    bool rsxHeaderDone{false};             // the program at 0100h has been through loadRsxProgram
    bool loadCallDone{false};              // the RSXs have seen BDOS 59 for the program at 0100h
    bool inLoadCall{false};                // that BDOS 59 is on its way down the RSX chain
    MemoryBanks banks;
    std::vector<IBdosExtension*> bdosExtensions;   // BDOS functions from outside (GSX)
    IExecutionControl* executionControl{nullptr};  // for extensions that wait: Stop
    bool programStartNotified{false};      // the extensions have seen the program at 0100h
};

void bdosProgramOut(Z80Machine& machine, std::uint8_t ch);
std::optional<std::uint8_t> readConsoleKey(Z80Machine& machine);
bool consoleKeyAvailable(Z80Machine& machine);

/// Z80 memory and the console, for BDOS extensions.
class MachineMemory final : public IBdosServices {
public:
    explicit MachineMemory(Z80Machine& machine) : machine_(machine) {}
    std::uint8_t read(std::uint16_t address) const override { return machine_.memory[address]; }
    void write(std::uint16_t address, std::uint8_t value) override { machine_.memory[address] = value; }
    void consoleWrite(const std::string& text) override
    {
        for (const char ch : text) {
            bdosProgramOut(machine_, static_cast<std::uint8_t>(ch));
        }
    }
    bool consoleKeyAvailable() override { return comal::cpm::consoleKeyAvailable(machine_); }
    std::optional<std::uint8_t> consoleReadKey() override { return readConsoleKey(machine_); }
    void consoleUnreadKey(std::uint8_t key) override { machine_.unreadKeys.push_front(key); }
    bool stopRequested() override
    {
        return machine_.exitReason != Z80ExitReason::Running
            || (machine_.executionControl && machine_.executionControl->stopRequested());
    }

private:
    Z80Machine& machine_;
};

// ── CP/M 3 system control block ──
//
// The SCB is in Z80 memory, between the DPB and the allocation vector,
// because programs ask BDOS 49 for its address (offset 3Ah) and read it
// directly. The CP/M 3 settings (return code, console mode, delimiter,
// multi-sector count, error mode) live only here. DMA address, drive, user
// and cursor column are copied in after each BDOS and BIOS call (syncScb).
// Layout from Digital Research's RESBDOS.ASM.

// At page offset 9Ch, as in CP/M 3: RSXs such as GET and SUBMIT find SCB
// fields by putting a page offset in the low byte of the SCB's address.
constexpr std::uint16_t kScbAddress = Z80ComImage::kBdosEntryAddress + 0x9C;
namespace scb {
constexpr int kVersion = 0x05;
constexpr int kUtilityFlags = 0x06;      // 0Ch, low 2 bits: date format (SETDEF)
constexpr int kReturnCode = 0x10;        // word
constexpr int kCcpFlags2 = 0x18;         // bit 5: the CCP is running (GET and SUBMIT check it)
constexpr std::uint8_t kCcpResident = 0x20;
constexpr int kConsoleWidth = 0x1A;      // columns - 1
constexpr int kColumn = 0x1B;
constexpr int kPageLength = 0x1C;        // lines
constexpr int kPageMode = 0x2C;          // 0 = stop after each page
constexpr int kPageModeDefault = 0x2D;
constexpr int kConsoleMode = 0x33;       // word
constexpr int kOutputDelimiter = 0x37;
constexpr int kOwnAddress = 0x3A;        // word
constexpr int kDma = 0x3C;               // word
constexpr int kDisk = 0x3E;
constexpr int kUser = 0x44;
constexpr int kSearchPosition = 0x45;    // word: dcnt, the directory entry found
constexpr int kSearchFcb = 0x47;         // word: the FCB of the last search first
constexpr int kSearchLength = 0x49;      // bytes of the FCB matched: 15, or 1 for '?'
constexpr int kMultiSectorCount = 0x4A;
constexpr int kErrorMode = 0x4B;
constexpr int kSearchChain = 0x4C;       // 4 drives, FFh ends
constexpr int kBdosFlags = 0x57;
constexpr int kDate = 0x58;              // word: days since 31 Dec 1977
constexpr int kHour = 0x5A;              // BCD
constexpr int kMinute = 0x5B;
constexpr int kSecond = 0x5C;
constexpr int kCommonBase = 0x5D;        // word: 0 = not banked
constexpr int kErrorJump = 0x5F;         // JP to the BDOS error handler
constexpr int kTopOfTpa = 0x62;          // word
constexpr int kSize = 0x64;
}
static_assert((kScbAddress & 0xFF) + scb::kSize == 0x100, "the SCB ends its page");
// The error jump leads to a RET, kept after the DPB in the BDOS page.
constexpr std::uint16_t kScbErrorHandler = Z80ComImage::kBdosEntryAddress + 0x20;

std::uint8_t& scbByte(Z80Machine& machine, int offset)
{
    return machine.memory[kScbAddress + offset];
}

std::uint16_t scbWord(const Z80Machine& machine, int offset)
{
    return static_cast<std::uint16_t>(machine.memory[kScbAddress + offset]
                                      | (machine.memory[kScbAddress + offset + 1] << 8));
}

void setScbWord(Z80Machine& machine, int offset, std::uint16_t value)
{
    machine.memory[kScbAddress + offset] = static_cast<std::uint8_t>(value & 0xFF);
    machine.memory[kScbAddress + offset + 1] = static_cast<std::uint8_t>(value >> 8);
}

/// The SCB as CP/M 3 sets it up at a cold start: an 80x24 console, page mode on.
void initScb(Z80Machine& machine)
{
    std::fill_n(machine.memory.begin() + kScbAddress, scb::kSize, std::uint8_t{0});
    scbByte(machine, scb::kVersion) = machine.cpmVersion;
    scbByte(machine, scb::kConsoleWidth) = 79;
    scbByte(machine, scb::kPageLength) = 24;
    scbByte(machine, scb::kOutputDelimiter) = '$';
    setScbWord(machine, scb::kOwnAddress, kScbAddress);
    setScbWord(machine, scb::kDma, Z80ComImage::kDefaultDmaAddress);
    scbByte(machine, scb::kMultiSectorCount) = 1;
    scbByte(machine, scb::kSearchChain + 1) = 0xFF;
    scbByte(machine, scb::kSearchChain + 2) = 0xFF;
    scbByte(machine, scb::kSearchChain + 3) = 0xFF;
    scbByte(machine, scb::kBdosFlags) = 0x80;
    scbByte(machine, scb::kErrorJump) = 0xC3;
    setScbWord(machine, scb::kErrorJump + 1, kScbErrorHandler);
    machine.memory[kScbErrorHandler] = 0xC9;
    setScbWord(machine, scb::kTopOfTpa, Z80ComImage::kBdosEntryAddress);
    // Just before the SCB, RESBDOS keeps the real BDOS entry (page offset
    // 98h). GET and SUBMIT call it there to bypass the RSX chain.
    setScbWord(machine, -4, Z80ComImage::kBdosEntryAddress);
}

void refreshScbClock(Z80Machine& machine);

/// Copy the emulator's own state into the SCB, for programs that read it
/// directly. The clock is kept current too, as a BIOS clock interrupt would.
void syncScb(Z80Machine& machine)
{
    if (std::time(nullptr) != machine.scbClockTime) {
        refreshScbClock(machine);
    }
    setScbWord(machine, scb::kDma, machine.dmaAddress);
    scbByte(machine, scb::kDisk) = machine.currentDrive;
    scbByte(machine, scb::kUser) = machine.currentUser;
    scbByte(machine, scb::kColumn) = static_cast<std::uint8_t>(std::min(machine.consoleColumn, 255));
}

/// BDOS 44 count: 1 to 128, whatever a program has written into the SCB.
std::uint8_t multiSectorCount(Z80Machine& machine)
{
    const std::uint8_t count = scbByte(machine, scb::kMultiSectorCount);
    return count == 0 ? 1 : std::min<std::uint8_t>(count, 128);
}

/// A byte in a memory bank. Only bank 0 exists, so this is plain memory for
/// every bank; it is the one place to change when banks are added.
std::uint8_t& bankedByte(Z80Machine& machine, std::uint8_t /*bank*/, std::uint16_t address)
{
    return machine.memory[address];
}

void stopMachine(Z80Machine& machine, Z80ExitReason reason)
{
    if (machine.exitReason == Z80ExitReason::Running) {
        machine.exitReason = reason;
    }
    if (machine.cpu) {
        z80_break(machine.cpu);
    }
}

/// Raw console output: one byte to the sink, tracking the cursor column
/// the way the CP/M BDOS does (for TAB expansion and line editing).
void appendConsoleOutput(Z80Machine& machine, char ch)
{
    machine.consoleOutput.push_back(ch);
    if (machine.consoleOutputSink) {
        machine.consoleOutputSink(std::string(1, ch));
    }
    const auto byte = static_cast<unsigned char>(ch);
    if (byte == '\r') {
        machine.consoleColumn = 0;
    } else if (byte == '\b') {
        if (machine.consoleColumn > 0) {
            --machine.consoleColumn;
        }
    } else if (byte >= 0x20 && byte != 0x7F) {
        ++machine.consoleColumn;
    }
}

/// BDOS console output (functions 2 and 9): TAB expands to the next multiple of 8.
void bdosConsoleOut(Z80Machine& machine, std::uint8_t ch)
{
    if (ch == '\t') {
        do {
            appendConsoleOutput(machine, ' ');
        } while ((machine.consoleColumn & 7) != 0);
        return;
    }
    appendConsoleOutput(machine, static_cast<char>(ch));
}

/// Output from a program (BDOS 2, 9 and 111). In CP/M 3 raw console mode
/// (BDOS 109, bit 2) TAB is sent as it is.
void bdosProgramOut(Z80Machine& machine, std::uint8_t ch)
{
    if (scbWord(machine, scb::kConsoleMode) & 0x04) {
        appendConsoleOutput(machine, static_cast<char>(ch));
    } else {
        bdosConsoleOut(machine, ch);
    }
}

/// Echo a typed character; control characters other than CR/LF/TAB/BS
/// are shown as ^X, as the CP/M BDOS does.
void echoInputChar(Z80Machine& machine, std::uint8_t ch)
{
    if (ch < 0x20 && ch != '\r' && ch != '\n' && ch != '\t' && ch != '\b') {
        appendConsoleOutput(machine, '^');
        appendConsoleOutput(machine, static_cast<char>(ch + '@'));
        return;
    }
    bdosConsoleOut(machine, ch);
}

/// Blocking key read. When input has ended, stops the machine and
/// returns std::nullopt; callers just return.
std::optional<std::uint8_t> readConsoleKey(Z80Machine& machine)
{
    if (!machine.unreadKeys.empty()) {
        const std::uint8_t key = machine.unreadKeys.front();
        machine.unreadKeys.pop_front();
        return key;
    }
    if (!machine.consoleInput) {
        stopMachine(machine, Z80ExitReason::InputExhausted);
        return std::nullopt;
    }
    const std::optional<std::uint8_t> key = machine.consoleInput->readKey();
    if (!key) {
        stopMachine(machine, Z80ExitReason::InputExhausted);
    }
    return key;
}

bool consoleKeyAvailable(Z80Machine& machine)
{
    return !machine.unreadKeys.empty() || (machine.consoleInput && machine.consoleInput->keyAvailable());
}

std::string toUpperAscii(std::string text)
{
    for (char& ch : text) {
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    return text;
}

/// Fill one FCB name field from a command-line token, as the CCP does:
/// optional "d:" drive prefix, 8.3 name, '*' pads the field with '?'.
void fillFcbFromToken(Z80Machine& machine, std::uint16_t fcbAddr, const std::string& token)
{
    auto& mem = machine.memory;
    mem[fcbAddr] = 0;
    for (int i = 1; i <= 11; ++i) {
        mem[(fcbAddr + i) & 0xFFFFu] = ' ';
    }
    for (int i = 12; i < 16; ++i) {
        mem[(fcbAddr + i) & 0xFFFFu] = 0;
    }

    std::string rest = token;
    if (rest.size() >= 2 && rest[1] == ':' && rest[0] >= 'A' && rest[0] <= 'P') {
        mem[fcbAddr] = static_cast<std::uint8_t>(rest[0] - 'A' + 1);
        rest = rest.substr(2);
    }
    // The CCP stops a file name at these delimiters (e.g. PIP's "DEST=SRC").
    const std::size_t end = rest.find_first_of("=_;<>,");
    if (end != std::string::npos) {
        rest = rest.substr(0, end);
    }

    const std::size_t dot = rest.find('.');
    const std::string name = rest.substr(0, dot);
    const std::string ext = dot == std::string::npos ? std::string() : rest.substr(dot + 1);
    const auto fillField = [&](const std::string& part, int offset, int width) {
        for (int i = 0; i < width && i < static_cast<int>(part.size()); ++i) {
            if (part[static_cast<std::size_t>(i)] == '*') {
                for (int j = i; j < width; ++j) {
                    mem[(fcbAddr + offset + j) & 0xFFFFu] = '?';
                }
                return;
            }
            mem[(fcbAddr + offset + i) & 0xFFFFu] = static_cast<std::uint8_t>(part[static_cast<std::size_t>(i)]);
        }
    };
    fillField(name, 1, 8);
    fillField(ext, 9, 3);
}

/// Set up what the CCP leaves for a transient program: the command tail at
/// 0080h (length byte, text starting with a space, upper case) and the
/// default FCBs at 005Ch and 006Ch, filled from the first two arguments.
void setupCcpEnvironment(Z80Machine& machine, const std::string& commandTail)
{
    std::string tail = toUpperAscii(commandTail);
    while (!tail.empty() && std::isspace(static_cast<unsigned char>(tail.front()))) {
        tail.erase(tail.begin());
    }
    while (!tail.empty() && std::isspace(static_cast<unsigned char>(tail.back()))) {
        tail.pop_back();
    }

    std::istringstream tokens(tail);
    std::string first;
    std::string second;
    tokens >> first >> second;
    // FCB2 overlaps the second half of FCB1, so fill FCB1 first.
    fillFcbFromToken(machine, kDefaultFcb1Address, first);
    fillFcbFromToken(machine, kDefaultFcb2Address, second);
    machine.memory[kDefaultFcb1Address + 32] = 0;   // current record

    std::string stored = tail.empty() ? std::string() : " " + tail;
    if (stored.size() > 126) {
        stored.resize(126);
    }
    machine.memory[kCommandTailAddress] = static_cast<std::uint8_t>(stored.size());
    for (std::size_t i = 0; i < 127; ++i) {
        machine.memory[kCommandTailAddress + 1 + i] =
            i < stored.size() ? static_cast<std::uint8_t>(stored[i]) : 0;
    }
}

struct Z80SourceMap {
    struct Entry {
        int sourceLine{0};
        std::vector<std::uint8_t> bytes;
    };

    std::unordered_map<std::uint16_t, Entry> entries;
    std::vector<std::uint16_t> orderedAddresses;
    std::vector<std::string> sourceLines;

    int lineForAddress(std::uint16_t address) const
    {
        const auto it = entries.find(address);
        return it == entries.end() ? 0 : it->second.sourceLine;
    }

    const Entry* entryForAddress(std::uint16_t address) const
    {
        const auto it = entries.find(address);
        return it == entries.end() ? nullptr : &it->second;
    }

    std::string sourceTextForLine(int line) const
    {
        if (line <= 0 || static_cast<std::size_t>(line) > sourceLines.size()) {
            return std::string();
        }
        return sourceLines[static_cast<std::size_t>(line - 1)];
    }
};

bool isHexToken(const std::string& token, std::size_t expectedDigits)
{
    if (token.size() != expectedDigits) {
        return false;
    }
    return std::all_of(token.begin(), token.end(), [](unsigned char ch) {
        return std::isxdigit(ch) != 0;
    });
}

std::optional<Z80SourceMap> loadZ80SourceMap(const QString& listingPath,
                                             const QString& sourcePath,
                                             const QString& sourceText = {})
{
    std::ifstream input(listingPath.toStdString());
    if (!input) {
        return std::nullopt;
    }

    Z80SourceMap sourceMap;
    if (!sourceText.isEmpty()) {
        const bool hadTerminalNewline = sourceText.endsWith('\n');
        const QStringList lines = sourceText.split('\n', Qt::KeepEmptyParts);
        const int limit = hadTerminalNewline ? lines.size() - 1 : lines.size();
        sourceMap.sourceLines.reserve(static_cast<std::size_t>(limit));
        for (int i = 0; i < limit; ++i) {
            QString line = lines[i];
            if (line.endsWith('\r')) {
                line.chop(1);
            }
            sourceMap.sourceLines.push_back(line.toStdString());
        }
    } else if (!sourcePath.isEmpty()) {
        std::ifstream sourceInput(sourcePath.toStdString());
        std::string sourceLine;
        while (std::getline(sourceInput, sourceLine)) {
            sourceMap.sourceLines.push_back(sourceLine);
        }
    }

    std::string rawLine;
    while (std::getline(input, rawLine)) {
        std::istringstream stream(rawLine);
        std::string sourceLineToken;
        std::string addressToken;
        if (!(stream >> sourceLineToken >> addressToken)) {
            continue;
        }
        if (!std::all_of(sourceLineToken.begin(), sourceLineToken.end(), [](unsigned char ch) {
                return std::isdigit(ch) != 0;
            })) {
            continue;
        }
        if (!isHexToken(addressToken, 4)) {
            continue;
        }

        const int sourceLine = std::stoi(sourceLineToken);
        const std::uint16_t address =
            static_cast<std::uint16_t>(std::stoul(addressToken, nullptr, 16));
        std::vector<std::uint8_t> bytes;
        std::string token;
        while (stream >> token) {
            if (!isHexToken(token, 2)) {
                break;
            }
            bytes.push_back(static_cast<std::uint8_t>(std::stoul(token, nullptr, 16)));
        }

        auto [it, inserted] = sourceMap.entries.emplace(address, Z80SourceMap::Entry{sourceLine, bytes});
        if (!inserted) {
            if (!bytes.empty()) {
                it->second.bytes = bytes;
                it->second.sourceLine = sourceLine;
            }
            if (it->second.sourceLine == 0) {
                it->second.sourceLine = sourceLine;
            }
        } else {
            sourceMap.orderedAddresses.push_back(address);
        }
    }

    if (sourceMap.entries.empty()) {
        return std::nullopt;
    }
    std::sort(sourceMap.orderedAddresses.begin(), sourceMap.orderedAddresses.end());
    return sourceMap;
}

// ── CP/M file system on host folders ─────────────────────────────────
//
// Drive A: is the host drive folder; B: to P: are subfolders named B to P
// inside it, when they exist. Every FCB operation works on the host file
// named in the FCB, at the record given by the FCB's own position fields
// (s2, ex, cr, or r0-r2 for random access). No per-FCB state is kept, so
// programs may copy, move or never close FCBs, as CP/M programs do.

constexpr std::size_t kRecordSize = 128;
constexpr std::uint32_t kRecordsPerExtent = 128;   // 16K logical extents
constexpr int kFcbEx = 12;
constexpr int kFcbS2 = 14;
constexpr int kFcbRc = 15;
constexpr int kFcbAllocation = 16;
constexpr int kFcbCr = 32;
constexpr int kFcbR0 = 33;

// Disk parameters reported through BDOS 31/27, kept just above the BDOS
// entry (outside the TPA): 2K blocks, 4096 blocks (8 MB), 1024 directory entries.
constexpr std::uint16_t kDpbAddress = Z80ComImage::kBdosEntryAddress + 0x10;
constexpr std::uint16_t kAllocVectorAddress = Z80ComImage::kBdosEntryAddress + 0x100;
// After the BIOS traps (FA80h-FAA9h): an empty CP/M 3 character device
// table for BIOS DEVTBL, and the disk parameter header and directory buffer
// handed out by BIOS SELDSK.
constexpr std::uint16_t kDeviceTableAddress = Z80ComImage::kBiosAddress + 0xB0;
constexpr std::uint16_t kDphAddress = Z80ComImage::kBiosAddress + 0xC0;
static_assert(Z80ComImage::kBiosTrapAddress + Z80ComImage::kBiosTableSlots <= kDeviceTableAddress);
constexpr std::uint16_t kDirectoryBufferAddress = Z80ComImage::kBiosAddress + 0x100;
constexpr std::uint32_t kBlockSize = 2048;
constexpr std::uint32_t kDiskBlocks = 4096;
constexpr std::uint32_t kDirectoryEntries = 1024;
constexpr std::uint32_t kDirectoryBlocks = kDirectoryEntries * 32 / kBlockSize;

std::uint8_t& mem(Z80Machine& machine, std::uint32_t address)
{
    return machine.memory[address & 0xFFFFu];
}

std::uint8_t mem(const Z80Machine& machine, std::uint32_t address)
{
    return machine.memory[address & 0xFFFFu];
}

std::string trimRightSpaces(const std::string& s)
{
    std::size_t end = s.size();
    while (end > 0 && s[end - 1] == ' ') {
        --end;
    }
    return s.substr(0, end);
}

bool isCpmNameChar(char ch)
{
    return ch > ' ' && ch < 0x7F && std::strchr("?*/\\.<>,;:=[]|\"", ch) == nullptr;
}

/// The 11-byte name field at addr (8 name + 3 type), upper case, attribute bits stripped.
std::string fcbNameField(const Z80Machine& machine, std::uint32_t addr)
{
    std::string field(11, ' ');
    for (int i = 0; i < 11; ++i) {
        field[static_cast<std::size_t>(i)] = static_cast<char>(
            std::toupper(mem(machine, addr + static_cast<std::uint32_t>(i)) & 0x7F));
    }
    return field;
}

/// Host file name for the FCB name field at fcbAddr + 1, or "" when it is
/// not a plain 8.3 name (blank/uninitialised FCB, wildcards, bad characters).
std::string parseFcbFileName(const Z80Machine& machine, std::uint32_t fcbAddr)
{
    const std::string field = fcbNameField(machine, fcbAddr + 1);
    const std::string name = trimRightSpaces(field.substr(0, 8));
    const std::string ext = trimRightSpaces(field.substr(8, 3));
    const auto valid = [](const std::string& part) { return std::all_of(part.begin(), part.end(), isCpmNameChar); };
    if (name.empty() || !valid(name) || !valid(ext)) {
        return std::string();
    }
    return ext.empty() ? name : name + "." + ext;
}

/// The CP/M name field for a host file name, if it is a valid 8.3 name.
std::optional<std::string> hostNameToField(const std::string& hostName)
{
    const std::string upper = toUpperAscii(hostName);
    const std::size_t dot = upper.find('.');
    const std::string name = upper.substr(0, dot);
    const std::string ext = dot == std::string::npos ? std::string() : upper.substr(dot + 1);
    const auto valid = [](const std::string& part) { return std::all_of(part.begin(), part.end(), isCpmNameChar); };
    if (name.empty() || name.size() > 8 || ext.size() > 3 || !valid(name) || !valid(ext)) {
        return std::nullopt;
    }
    std::string field = name + std::string(8 - name.size(), ' ') + ext + std::string(3 - ext.size(), ' ');
    return field;
}

/// Host folder for drive 0..15 (A..P).
std::optional<std::filesystem::path> driveDirectory(const Z80Machine& machine, int drive)
{
    if (drive == 0) {
        return machine.hostBaseDir;
    }
    if (drive < 0 || drive > 15) {
        return std::nullopt;
    }
    const std::string letter(1, static_cast<char>('A' + drive));
    std::error_code ec;
    for (std::filesystem::directory_iterator it(machine.hostBaseDir, ec), end; !ec && it != end; it.increment(ec)) {
        if (toUpperAscii(it->path().filename().string()) == letter && it->is_directory(ec)) {
            return it->path();
        }
    }
    return std::nullopt;
}

int fcbDrive(const Z80Machine& machine, std::uint16_t fcbAddr)
{
    const std::uint8_t dr = mem(machine, fcbAddr);
    return (dr == 0 || dr == '?') ? machine.currentDrive : (dr & 0x1F) - 1;
}

/// Find a host file for an upper-case CP/M name: exact match first, then a
/// case-insensitive match, so "test.txt" on the host is found as TEST.TXT.
std::optional<std::filesystem::path> resolveHostFile(const std::filesystem::path& dir, const std::string& cpmName)
{
    std::error_code ec;
    const std::filesystem::path exact = dir / cpmName;
    if (std::filesystem::is_regular_file(exact, ec)) {
        return exact;
    }
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (toUpperAscii(it->path().filename().string()) == cpmName && it->is_regular_file(ec)) {
            return it->path();
        }
    }
    return std::nullopt;
}

/// The existing host file named in the FCB.
std::optional<std::filesystem::path> fcbHostFile(const Z80Machine& machine, std::uint16_t fcbAddr)
{
    const std::string name = parseFcbFileName(machine, fcbAddr);
    const std::optional<std::filesystem::path> dir = driveDirectory(machine, fcbDrive(machine, fcbAddr));
    if (name.empty() || !dir) {
        return std::nullopt;
    }
    return resolveHostFile(*dir, name);
}

/// Where the file named in the FCB is, or would be created (upper-case name).
std::optional<std::filesystem::path> fcbHostPathForWriting(const Z80Machine& machine, std::uint16_t fcbAddr)
{
    if (auto existing = fcbHostFile(machine, fcbAddr)) {
        return existing;
    }
    const std::string name = parseFcbFileName(machine, fcbAddr);
    const std::optional<std::filesystem::path> dir = driveDirectory(machine, fcbDrive(machine, fcbAddr));
    if (name.empty() || !dir) {
        return std::nullopt;
    }
    return *dir / name;
}

std::uint32_t fileRecordCount(const std::filesystem::path& path)
{
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    return ec ? 0 : static_cast<std::uint32_t>((size + kRecordSize - 1) / kRecordSize);
}

std::uint8_t recordsInExtent(std::uint32_t extent, std::uint32_t totalRecords)
{
    const std::uint32_t start = extent * kRecordsPerExtent;
    return totalRecords <= start ? 0 : static_cast<std::uint8_t>(std::min(kRecordsPerExtent, totalRecords - start));
}

/// Allocation map (d0-d15) for an extent: 16-bit block numbers, one per 2K
/// used. Programs only count the non-zero entries.
void fillAllocation(Z80Machine& machine, std::uint32_t addr, std::uint32_t extent, std::uint8_t records)
{
    const std::uint32_t blocks = (static_cast<std::uint32_t>(records) * kRecordSize + kBlockSize - 1) / kBlockSize;
    for (std::uint32_t i = 0; i < 8; ++i) {
        const std::uint32_t block = i < blocks ? kDirectoryBlocks + (extent * 8 + i) % (kDiskBlocks - kDirectoryBlocks) : 0;
        mem(machine, addr + i * 2) = static_cast<std::uint8_t>(block & 0xFF);
        mem(machine, addr + i * 2 + 1) = static_cast<std::uint8_t>(block >> 8);
    }
}

/// Record number given by the FCB's sequential position (s2, ex, cr).
std::uint32_t fcbSequentialRecord(const Z80Machine& machine, std::uint16_t fcbAddr)
{
    return (mem(machine, fcbAddr + kFcbS2) & 0x3Fu) * 4096u
         + (mem(machine, fcbAddr + kFcbEx) & 0x1Fu) * kRecordsPerExtent
         + mem(machine, fcbAddr + kFcbCr);
}

/// Point the FCB's sequential position at a record, with rc for that extent.
void setFcbSequentialRecord(Z80Machine& machine, std::uint16_t fcbAddr, std::uint32_t record, std::uint32_t totalRecords)
{
    const std::uint32_t extent = record / kRecordsPerExtent;
    mem(machine, fcbAddr + kFcbS2) = static_cast<std::uint8_t>((extent >> 5) & 0x3F);
    mem(machine, fcbAddr + kFcbEx) = static_cast<std::uint8_t>(extent & 0x1F);
    mem(machine, fcbAddr + kFcbCr) = static_cast<std::uint8_t>(record % kRecordsPerExtent);
    mem(machine, fcbAddr + kFcbRc) = recordsInExtent(extent, totalRecords);
}

std::uint32_t fcbRandomRecord(const Z80Machine& machine, std::uint16_t fcbAddr)
{
    return mem(machine, fcbAddr + kFcbR0) | (mem(machine, fcbAddr + kFcbR0 + 1) << 8)
         | (static_cast<std::uint32_t>(mem(machine, fcbAddr + kFcbR0 + 2)) << 16);
}

void setFcbRandomRecord(Z80Machine& machine, std::uint16_t fcbAddr, std::uint32_t record)
{
    mem(machine, fcbAddr + kFcbR0) = static_cast<std::uint8_t>(record & 0xFF);
    mem(machine, fcbAddr + kFcbR0 + 1) = static_cast<std::uint8_t>((record >> 8) & 0xFF);
    mem(machine, fcbAddr + kFcbR0 + 2) = static_cast<std::uint8_t>((record >> 16) & 0xFF);
}

/// Read one record into the DMA buffer; a short last record is padded with ^Z.
bool readRecordToDma(Z80Machine& machine, const std::filesystem::path& path, std::uint32_t record)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    std::array<char, kRecordSize> buffer{};
    in.seekg(static_cast<std::streamoff>(record) * static_cast<std::streamoff>(kRecordSize));
    in.read(buffer.data(), static_cast<std::streamsize>(kRecordSize));
    const std::streamsize got = in.gcount();
    if (got <= 0) {
        return false;
    }
    for (std::size_t i = 0; i < kRecordSize; ++i) {
        mem(machine, machine.dmaAddress + static_cast<std::uint32_t>(i)) =
            static_cast<std::streamsize>(i) < got ? static_cast<std::uint8_t>(buffer[i]) : 0x1A;
    }
    return true;
}

/// Write the DMA buffer as one record, extending the file (gaps read as zeros).
bool writeRecordFromDma(const Z80Machine& machine, const std::filesystem::path& path, std::uint32_t record)
{
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        std::ofstream create(path, std::ios::binary);
        if (!create) {
            return false;
        }
    }
    std::fstream out(path, std::ios::binary | std::ios::in | std::ios::out);
    if (!out) {
        return false;
    }
    std::array<char, kRecordSize> buffer{};
    for (std::size_t i = 0; i < kRecordSize; ++i) {
        buffer[i] = static_cast<char>(mem(machine, machine.dmaAddress + static_cast<std::uint32_t>(i)));
    }
    out.seekp(static_cast<std::streamoff>(record) * static_cast<std::streamoff>(kRecordSize));
    out.write(buffer.data(), static_cast<std::streamsize>(kRecordSize));
    out.flush();
    return static_cast<bool>(out);
}

struct DirectoryMatch {
    std::string field;               // 11-byte CP/M name
    std::filesystem::path path;
    std::uint32_t records{0};
};

/// Host files on the FCB's drive whose names match the FCB name field ('?' = any character).
std::vector<DirectoryMatch> matchDirectory(const Z80Machine& machine, std::uint16_t fcbAddr)
{
    std::vector<DirectoryMatch> matches;
    const std::optional<std::filesystem::path> dir = driveDirectory(machine, fcbDrive(machine, fcbAddr));
    if (!dir) {
        return matches;
    }
    const std::string pattern = mem(machine, fcbAddr) == '?' ? std::string(11, '?') : fcbNameField(machine, fcbAddr + 1);
    std::error_code ec;
    for (std::filesystem::directory_iterator it(*dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) {
            continue;
        }
        const std::optional<std::string> field = hostNameToField(it->path().filename().string());
        if (!field) {
            continue;
        }
        bool match = true;
        for (std::size_t i = 0; i < 11 && match; ++i) {
            match = pattern[i] == '?' || pattern[i] == (*field)[i];
        }
        if (match) {
            matches.push_back({*field, it->path(), fileRecordCount(it->path())});
        }
    }
    std::sort(matches.begin(), matches.end(), [](const DirectoryMatch& a, const DirectoryMatch& b) {
        return a.field != b.field ? a.field < b.field : a.path < b.path;
    });
    // "foo.txt" and "FOO.TXT" are the same CP/M file: keep one.
    matches.erase(std::unique(matches.begin(), matches.end(),
                              [](const DirectoryMatch& a, const DirectoryMatch& b) { return a.field == b.field; }),
                  matches.end());
    return matches;
}

// ── BDOS file functions ──

std::uint8_t bdosOpenFile(Z80Machine& machine, std::uint16_t fcbAddr)
{
    const std::vector<DirectoryMatch> matches = matchDirectory(machine, fcbAddr);
    if (matches.empty()) {
        return 0xFF;
    }
    const DirectoryMatch& file = matches.front();
    const std::uint32_t extent = (mem(machine, fcbAddr + kFcbS2) & 0x3Fu) * 32u + (mem(machine, fcbAddr + kFcbEx) & 0x1Fu);
    if (extent > 0 && extent * kRecordsPerExtent >= file.records) {
        return 0xFF;   // that extent does not exist
    }
    for (std::size_t i = 0; i < 11; ++i) {   // a wildcard open names the file found
        mem(machine, fcbAddr + 1 + static_cast<std::uint32_t>(i)) = static_cast<std::uint8_t>(file.field[i]);
    }
    const std::uint8_t records = recordsInExtent(extent, file.records);
    mem(machine, fcbAddr + kFcbRc) = records;
    fillAllocation(machine, fcbAddr + kFcbAllocation, extent, records);
    return 0x00;
}

std::uint8_t bdosCloseFile(Z80Machine& machine, std::uint16_t fcbAddr)
{
    const std::optional<std::filesystem::path> path = fcbHostFile(machine, fcbAddr);
    if (!path) {
        return 0xFF;
    }
    // On CP/M, close writes the FCB's record count to the directory, so a
    // program can shorten a file. Only the CCP and XSUB do that, to remove
    // each line of a SUBMIT job as it is read; other files are left alone.
    if (fcbNameField(machine, fcbAddr + 1) == "$$$     SUB") {
        const std::uintmax_t size =
            ((mem(machine, fcbAddr + kFcbEx) & 0x1Fu) * kRecordsPerExtent + mem(machine, fcbAddr + kFcbRc)) * kRecordSize;
        std::error_code ec;
        if (std::filesystem::file_size(*path, ec) > size && !ec) {
            std::filesystem::resize_file(*path, size, ec);
        }
    }
    return 0x00;
}

/// One 32-byte directory entry per file extent, as BDOS 17/18 return them.
void collectSearchResults(Z80Machine& machine, std::uint16_t fcbAddr)
{
    machine.searchResults.clear();
    machine.searchIndex = 0;
    const bool allExtents = mem(machine, fcbAddr) == '?' || mem(machine, fcbAddr + kFcbEx) == '?';
    const std::uint32_t wantedExtent =
        (mem(machine, fcbAddr + kFcbS2) & 0x3Fu) * 32u + (mem(machine, fcbAddr + kFcbEx) & 0x1Fu);

    for (const DirectoryMatch& file : matchDirectory(machine, fcbAddr)) {
        const std::uint32_t extents = std::max<std::uint32_t>(1, (file.records + kRecordsPerExtent - 1) / kRecordsPerExtent);
        for (std::uint32_t extent = 0; extent < extents; ++extent) {
            if (!allExtents && extent != wantedExtent) {
                continue;
            }
            std::array<std::uint8_t, 32> entry{};
            entry[0] = machine.currentUser;
            for (std::size_t i = 0; i < 11; ++i) {
                entry[1 + i] = static_cast<std::uint8_t>(file.field[i]);
            }
            entry[12] = static_cast<std::uint8_t>(extent & 0x1F);
            entry[14] = static_cast<std::uint8_t>((extent >> 5) & 0x3F);
            const std::uint8_t records = recordsInExtent(extent, file.records);
            entry[15] = records;
            const std::uint32_t blocks = (static_cast<std::uint32_t>(records) * kRecordSize + kBlockSize - 1) / kBlockSize;
            for (std::uint32_t i = 0; i < blocks && i < 8; ++i) {
                const std::uint32_t block = kDirectoryBlocks + (extent * 8 + i) % (kDiskBlocks - kDirectoryBlocks);
                entry[16 + i * 2] = static_cast<std::uint8_t>(block & 0xFF);
                entry[17 + i * 2] = static_cast<std::uint8_t>(block >> 8);
            }
            machine.searchResults.push_back(entry);
        }
    }
}

/// BDOS 18: the next entry goes to the start of the DMA buffer; A = 0 (its
/// index in the buffer), or FFh when there are no more.
std::uint8_t bdosSearchNext(Z80Machine& machine)
{
    if (machine.searchIndex >= machine.searchResults.size()) {
        return 0xFF;
    }
    const std::array<std::uint8_t, 32>& entry = machine.searchResults[machine.searchIndex++];
    for (std::size_t i = 0; i < kRecordSize; ++i) {
        mem(machine, machine.dmaAddress + static_cast<std::uint32_t>(i)) = i < entry.size() ? entry[i] : 0xE5;
    }
    return 0x00;
}

std::uint8_t bdosDeleteFile(Z80Machine& machine, std::uint16_t fcbAddr)
{
    bool deleted = false;
    for (const DirectoryMatch& file : matchDirectory(machine, fcbAddr)) {
        std::error_code ec;
        deleted = std::filesystem::remove(file.path, ec) || deleted;
    }
    return deleted ? 0x00 : 0xFF;
}

std::uint8_t bdosReadSequential(Z80Machine& machine, std::uint16_t fcbAddr)
{
    const std::optional<std::filesystem::path> path = fcbHostFile(machine, fcbAddr);
    if (!path) {
        return 0x01;
    }
    const std::uint32_t total = fileRecordCount(*path);
    const std::uint32_t record = fcbSequentialRecord(machine, fcbAddr);
    if (record >= total || !readRecordToDma(machine, *path, record)) {
        return 0x01;   // end of file
    }
    setFcbSequentialRecord(machine, fcbAddr, record + 1, total);
    return 0x00;
}

std::uint8_t bdosWriteSequential(Z80Machine& machine, std::uint16_t fcbAddr)
{
    const std::optional<std::filesystem::path> path = fcbHostPathForWriting(machine, fcbAddr);
    const std::uint32_t record = fcbSequentialRecord(machine, fcbAddr);
    if (!path || !writeRecordFromDma(machine, *path, record)) {
        return 0x02;   // "disk full": the host refused the write
    }
    setFcbSequentialRecord(machine, fcbAddr, record + 1, std::max(fileRecordCount(*path), record + 1));
    return 0x00;
}

std::uint8_t bdosMakeFile(Z80Machine& machine, std::uint16_t fcbAddr)
{
    const std::optional<std::filesystem::path> path = fcbHostPathForWriting(machine, fcbAddr);
    if (!path) {
        return 0xFF;
    }
    const bool firstExtent = (mem(machine, fcbAddr + kFcbEx) & 0x1F) == 0 && (mem(machine, fcbAddr + kFcbS2) & 0x3F) == 0;
    std::error_code ec;
    if (firstExtent || !std::filesystem::exists(*path, ec)) {
        std::ofstream create(*path, std::ios::binary | std::ios::trunc);
        if (!create) {
            return 0xFF;
        }
    }
    mem(machine, fcbAddr + kFcbRc) = 0;
    for (std::uint32_t i = 0; i < 16; ++i) {
        mem(machine, fcbAddr + kFcbAllocation + i) = 0;
    }
    return 0x00;
}

/// BDOS 23: old name at fcb+1, new name at fcb+17.
std::uint8_t bdosRenameFile(Z80Machine& machine, std::uint16_t fcbAddr)
{
    const std::optional<std::filesystem::path> from = fcbHostFile(machine, fcbAddr);
    const std::string newName = parseFcbFileName(machine, fcbAddr + 16);
    if (!from || newName.empty()) {
        return 0xFF;
    }
    std::error_code ec;
    if (const auto existing = resolveHostFile(from->parent_path(), newName); existing && *existing != *from) {
        std::filesystem::remove(*existing, ec);
    }
    std::filesystem::rename(*from, from->parent_path() / newName, ec);
    return ec ? 0xFF : 0x00;
}

std::uint8_t bdosReadRandom(Z80Machine& machine, std::uint16_t fcbAddr)
{
    const std::uint32_t record = fcbRandomRecord(machine, fcbAddr);
    if (record > 0xFFFF) {
        return 0x06;   // seek past end of disk
    }
    const std::optional<std::filesystem::path> path = fcbHostFile(machine, fcbAddr);
    if (!path) {
        return 0x01;
    }
    const std::uint32_t total = fileRecordCount(*path);
    if (record >= total || !readRecordToDma(machine, *path, record)) {
        return 0x01;   // reading unwritten data
    }
    // Random access sets the sequential position to the record, without advancing.
    setFcbSequentialRecord(machine, fcbAddr, record, total);
    return 0x00;
}

std::uint8_t bdosWriteRandom(Z80Machine& machine, std::uint16_t fcbAddr)
{
    const std::uint32_t record = fcbRandomRecord(machine, fcbAddr);
    if (record > 0xFFFF) {
        return 0x06;
    }
    const std::optional<std::filesystem::path> path = fcbHostPathForWriting(machine, fcbAddr);
    if (!path || !writeRecordFromDma(machine, *path, record)) {
        return 0x02;
    }
    setFcbSequentialRecord(machine, fcbAddr, record, std::max(fileRecordCount(*path), record + 1));
    return 0x00;
}

std::uint8_t bdosComputeFileSize(Z80Machine& machine, std::uint16_t fcbAddr)
{
    const std::optional<std::filesystem::path> path = fcbHostFile(machine, fcbAddr);
    setFcbRandomRecord(machine, fcbAddr, path ? fileRecordCount(*path) : 0);
    return path ? 0x00 : 0xFF;
}

// ── BDOS disk functions ──

std::uint16_t bdosLoginVector(const Z80Machine& machine)
{
    std::uint16_t vector = 0;
    for (int drive = 0; drive < 16; ++drive) {
        if (driveDirectory(machine, drive)) {
            vector = static_cast<std::uint16_t>(vector | (1u << drive));
        }
    }
    return vector;
}

std::uint16_t bdosDiskParameterBlock(Z80Machine& machine)
{
    const auto putWord = [&](std::uint32_t addr, std::uint32_t value) {
        mem(machine, addr) = static_cast<std::uint8_t>(value & 0xFF);
        mem(machine, addr + 1) = static_cast<std::uint8_t>((value >> 8) & 0xFF);
    };
    putWord(kDpbAddress + 0, 128);                    // SPT: 128-byte records per track
    mem(machine, kDpbAddress + 2) = 4;                // BSH: 2K blocks
    mem(machine, kDpbAddress + 3) = 15;               // BLM
    mem(machine, kDpbAddress + 4) = 0;                // EXM: one 16K extent per directory entry
    putWord(kDpbAddress + 5, kDiskBlocks - 1);        // DSM
    putWord(kDpbAddress + 7, kDirectoryEntries - 1);  // DRM
    mem(machine, kDpbAddress + 9) = 0xFF;             // AL0/AL1: 16 directory blocks
    mem(machine, kDpbAddress + 10) = 0xFF;
    putWord(kDpbAddress + 11, 0);                     // CKS: fixed disk
    putWord(kDpbAddress + 13, 0);                     // OFF: no reserved tracks
    return kDpbAddress;
}

/// Blocks in use on a drive's 8 MB disk: the directory, plus the host files
/// rounded up to whole blocks.
std::uint32_t usedBlocks(const Z80Machine& machine, int drive)
{
    std::uint32_t used = kDirectoryBlocks;
    if (const auto dir = driveDirectory(machine, drive)) {
        std::error_code ec;
        for (std::filesystem::directory_iterator it(*dir, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->is_regular_file(ec) && hostNameToField(it->path().filename().string())) {
                used += static_cast<std::uint32_t>((it->file_size(ec) + kBlockSize - 1) / kBlockSize);
            }
        }
    }
    return std::min(used, kDiskBlocks);
}

/// Allocation bit map (bit set = block used) for a drive, derived from the
/// host file sizes (BDOS 27 and BIOS SELDSK).
std::uint16_t bdosAllocationVector(Z80Machine& machine, int drive)
{
    const std::uint32_t used = usedBlocks(machine, drive);
    for (std::uint32_t block = 0; block < kDiskBlocks; ++block) {
        std::uint8_t& byte = mem(machine, kAllocVectorAddress + block / 8);
        const std::uint8_t bit = static_cast<std::uint8_t>(0x80u >> (block % 8));
        byte = static_cast<std::uint8_t>(block < used ? (byte | bit) : (byte & ~bit));
    }
    return kAllocVectorAddress;
}

/// BDOS 13 result: FFh when drive A: has a file whose name starts with '$'.
/// The CCP uses this to notice a pending SUBMIT job.
bool driveHasDollarFile(const Z80Machine& machine)
{
    std::error_code ec;
    for (std::filesystem::directory_iterator it(machine.hostBaseDir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (name.starts_with('$') && hostNameToField(name) && it->is_regular_file(ec)) {
            return true;
        }
    }
    return false;
}

// ── CP/M 3 RSXs (resident system extensions) ──
//
// A CP/M 3 program with RSXs (made with GENCOM) starts with a header page:
// RET, the program length, and from 0110h one 16-byte entry per RSX (offset
// in the file, length, a non-banked flag, a name). Each RSX is a page-
// relocatable image followed by its relocation bitmap. Like Digital
// Research's LOADER (LOADER3.ASM), loadRsxProgram puts each RSX at the top of
// memory, relocates it, links it in front of the BDOS, and moves the program
// down from 0200h to 0100h. An RSX module starts with this prefix:
constexpr int kRsxNextJump = 0x09;       // JP to the next module (low byte 06h)
constexpr int kRsxPrevious = 0x0C;       // word: high byte of the previous module's next jump (0007h at the bottom)
constexpr int kRsxRemove = 0x0E;         // FFh: remove at the next warm start
constexpr int kRsxLoaderFlag = 0x18;     // FFh in Digital Research's LOADER only
constexpr std::uint8_t kBdosPage = Z80ComImage::kBdosEntryAddress >> 8;

std::uint16_t memWordAt(const Z80Machine& machine, std::uint32_t address)
{
    return static_cast<std::uint16_t>(mem(machine, address) | (mem(machine, address + 1) << 8));
}

void setMemWord(Z80Machine& machine, std::uint32_t address, std::uint16_t value)
{
    mem(machine, address) = static_cast<std::uint8_t>(value & 0xFF);
    mem(machine, address + 1) = static_cast<std::uint8_t>(value >> 8);
}

/// Where a module in the BDOS chain is entered: an RSX at its page + 6, the
/// BDOS at its trap address.
std::uint16_t moduleEntry(std::uint8_t page)
{
    return page == kBdosPage ? Z80ComImage::kBdosEntryAddress : static_cast<std::uint16_t>((page << 8) | 0x06);
}

/// Point 0005h (and the SCB's top of TPA) at the module on this page.
void setBdosChainBottom(Z80Machine& machine, std::uint8_t page)
{
    setMemWord(machine, Z80ComImage::kBdosVectorAddress + 1, moduleEntry(page));
    setScbWord(machine, scb::kTopOfTpa, moduleEntry(page));
    machine.rsxsLoaded = page != kBdosPage;
}

/// The program at 0100h starts with a CP/M 3 RSX header.
bool hasRsxHeader(const Z80Machine& machine)
{
    return machine.memory[Z80ComImage::kLoadAddress] == 0xC9 && memWordAt(machine, 0x0110) != 0;
}

/// Load the RSXs of the program at 0100h and move the program into place.
/// False if they do not fit, as LOADER's "Cannot load Program".
bool loadRsxProgram(Z80Machine& machine)
{
    const std::uint16_t comSize = memWordAt(machine, 0x0101);
    // Pages the loaded file takes up, which RSXs must stay above.
    std::uint32_t fileEnd = 0x0200u + comSize;
    for (std::uint32_t entry = 0x0110; entry < 0x0200 && memWordAt(machine, entry) != 0; entry += 16) {
        const std::uint32_t length = memWordAt(machine, entry + 2);
        fileEnd = std::max(fileEnd, 0x0100u + memWordAt(machine, entry) + length + (length + 7) / 8);
    }

    for (std::uint32_t entry = 0x0110; entry < 0x0200 && memWordAt(machine, entry) != 0; entry += 16) {
        const std::uint16_t source = static_cast<std::uint16_t>(0x0100 + memWordAt(machine, entry));
        const std::uint16_t length = memWordAt(machine, entry + 2);
        if (length == 0) {
            continue;
        }
        // Directly below the module that 0005h leads to. The CCP is loaded
        // below the RSXs at the next warm start (enterCommandPrompt).
        const std::uint8_t top = mem(machine, Z80ComImage::kBdosVectorAddress + 2);
        const int destPage = top - 1 - ((length - 1) >> 8);
        if (destPage < 0x0F || static_cast<std::uint32_t>(destPage) * 256 < fileEnd) {
            return false;
        }
        const std::uint16_t dest = static_cast<std::uint16_t>(destPage << 8);

        // Copy and relocate: a set bit in the map marks a byte that holds the
        // high byte of an address, assembled for 0100h.
        const std::uint8_t bias = static_cast<std::uint8_t>(destPage - 1);
        for (std::uint32_t i = 0; i < length; ++i) {
            std::uint8_t byte = mem(machine, source + i);
            const std::uint8_t map = mem(machine, source + length + i / 8);
            if (map & (0x80 >> (i % 8))) {
                byte = static_cast<std::uint8_t>(byte + bias);
            }
            mem(machine, dest + i) = byte;
        }

        // Link it in front of the module that 0005h leads to.
        const std::uint8_t next = mem(machine, Z80ComImage::kBdosVectorAddress + 2);
        for (std::uint32_t i = 0; i < 6; ++i) {   // serial number
            mem(machine, dest + i) = mem(machine, (next << 8) + i);
        }
        mem(machine, dest + kRsxLoaderFlag) = 0;
        setMemWord(machine, dest + kRsxPrevious, Z80ComImage::kBdosVectorAddress + 2);
        if (next != kBdosPage) {
            setMemWord(machine, (next << 8) + kRsxPrevious, static_cast<std::uint16_t>(dest + kRsxNextJump + 2));
        }
        mem(machine, dest + kRsxNextJump) = 0xC3;
        setMemWord(machine, dest + kRsxNextJump + 1, moduleEntry(next));
        setBdosChainBottom(machine, static_cast<std::uint8_t>(destPage));
    }

    if (mem(machine, 0x0200) == 0xC9) {
        scbByte(machine, 0x17) |= 0x02;   // CCP flags: the file holds only RSXs
    }
    for (std::uint32_t i = 0; i < comSize; ++i) {   // forwards, as LOADER moves it
        mem(machine, Z80ComImage::kLoadAddress + i) = mem(machine, 0x0200 + i);
    }
    return true;
}

/// Take RSXs whose remove flag is set out of the BDOS chain, as CP/M 3 does
/// at each warm start (and for BDOS 59 with DE = 0).
void removeRsxs(Z80Machine& machine)
{
    std::uint8_t page = mem(machine, Z80ComImage::kBdosVectorAddress + 2);
    for (int guard = 0; guard < 64 && page != kBdosPage && page >= 0x0F; ++guard) {
        const std::uint16_t base = static_cast<std::uint16_t>(page << 8);
        if (mem(machine, base + kRsxLoaderFlag) == 0xFF) {
            break;
        }
        const std::uint8_t next = mem(machine, base + kRsxNextJump + 2);
        if (mem(machine, base + kRsxRemove) == 0xFF) {
            const std::uint16_t previous = memWordAt(machine, base + kRsxPrevious);
            setMemWord(machine, previous - 1u, moduleEntry(next));
            if (next != kBdosPage) {
                setMemWord(machine, (next << 8) + kRsxPrevious, previous);
            }
            if (previous == Z80ComImage::kBdosVectorAddress + 2) {
                setBdosChainBottom(machine, next);
            }
        }
        page = next;
    }
}

/// Load a fresh CCP and make the next RET jump to it, as the BIOS does on a
/// warm boot. The CCP takes the user number and drive to start with in C.
/// A command given here is put in the CCP's buffer, which it runs at once
/// instead of prompting (used by BDOS 47, chain to program).
void enterCommandPrompt(Z80Machine& machine, const std::string& command = {})
{
    Z80& cpu = *machine.cpu;
    const std::uint16_t chainBottom = memWordAt(machine, Z80ComImage::kBdosVectorAddress + 1);
    writeCpmVectors(machine.memory, false);
    machine.rsxHeaderDone = false;
    machine.loadCallDone = false;
    machine.programStartNotified = false;
    if (machine.rsxsLoaded) {   // RSXs stay linked in front of the BDOS
        setMemWord(machine, Z80ComImage::kBdosVectorAddress + 1, chainBottom);
        removeRsxs(machine);
    }
    // Directly below the BDOS, or below the lowest RSX: RSXs only see calls
    // from below them, and in CP/M 3 the CCP runs in the TPA.
    const int ccpPage = mem(machine, Z80ComImage::kBdosVectorAddress + 2) - (Z80ComImage::kCcpSize >> 8);
    machine.ccpAddress = static_cast<std::uint16_t>(std::max(ccpPage, 1) << 8);
    const auto ccp = machine.memory.begin() + machine.ccpAddress;
    std::fill(ccp, ccp + Z80ComImage::kCcpSize, std::uint8_t{0});
    const auto bias = static_cast<std::uint8_t>((machine.ccpAddress - Z80ComImage::kCcpAddress) >> 8);
    for (std::size_t i = 0; i < sizeof(kCcpImage); ++i) {
        const bool address = kCcpImage[i] != kCcpImageOnePageLower[i];
        ccp[static_cast<std::ptrdiff_t>(i)] = static_cast<std::uint8_t>(kCcpImage[i] + (address ? bias : 0));
    }
    // The CCP compares six serial number bytes with these.
    std::fill_n(machine.memory.begin() + Z80ComImage::kBdosEntryAddress, 6, std::uint8_t{0});
    if (!command.empty()) {
        // comlen at CCP+7, then the text, upper case and ending in a zero as
        // the CCP's own line reader leaves it.
        const std::string text = toUpperAscii(command.substr(0, 127));
        const std::uint16_t buffer = machine.ccpAddress + kCcpBufferOffset;
        machine.memory[buffer + 1] = static_cast<std::uint8_t>(text.size());
        std::copy(text.begin(), text.end(), machine.memory.begin() + buffer + 2);
        machine.memory[buffer + 2 + text.size()] = 0;
    }

    machine.dmaAddress = Z80ComImage::kDefaultDmaAddress;
    // A warm start resets the CP/M 3 settings; the return code is kept, so a
    // chained program can read it.
    scbByte(machine, scb::kMultiSectorCount) = 1;
    setScbWord(machine, scb::kConsoleMode, 0);
    scbByte(machine, scb::kOutputDelimiter) = '$';
    scbByte(machine, scb::kErrorMode) = 0;
    if (!driveDirectory(machine, machine.memory[kCurrentDiskAddress] & 0x0F)) {
        machine.memory[kCurrentDiskAddress] &= 0xF0;
    }
    Z80_C(cpu) = machine.memory[kCurrentDiskAddress];

    Z80_SP(cpu) = 0xFFFC;
    // The CP/M 3 CCP says it is running in the SCB; ours cannot, so set it
    // here and clear it when a program starts at 0100h (z80FetchOpcode).
    scbByte(machine, scb::kCcpFlags2) |= scb::kCcpResident;
    machine.memory[0xFFFC] = machine.ccpAddress & 0xFF;
    machine.memory[0xFFFD] = machine.ccpAddress >> 8;
}

/// A program has ended: back to the prompt if there is one, else end the run.
void warmBoot(Z80Machine& machine, Z80ExitReason reason)
{
    if (machine.commandPrompt && !machine.chainOnly) {
        enterCommandPrompt(machine);
    } else {
        stopMachine(machine, reason);
    }
}

/// The CCP ignores a failed drive selection: "ERA C:*.*" would go on and
/// erase the current drive. CP/M 2.2 never returns from that error, so
/// neither do we: report it, wait for a key, and warm boot.
bool isCcpCall(const Z80Machine& machine)
{
    const std::uint16_t sp = Z80_SP(*machine.cpu);
    const int caller = mem(machine, sp) | (mem(machine, sp + 1u) << 8);
    return machine.commandPrompt && caller >= machine.ccpAddress
        && caller < machine.ccpAddress + Z80ComImage::kCcpSize;
}

void reportSelectError(Z80Machine& machine, std::uint8_t drive)
{
    const std::string message = std::string("\r\nBdos Err On ") + static_cast<char>('A' + (drive & 0x1F)) + ": Select";
    for (const char ch : message) {
        appendConsoleOutput(machine, ch);
    }
    if (readConsoleKey(machine)) {
        warmBoot(machine, Z80ExitReason::WarmBoot);
    }
}

struct BdosOutcome {
    /// Set when the function returns a value: 8-bit results go to A and L
    /// (H = B = 0), 16-bit results to HL (A = L, B = H), as in CP/M 2.2.
    std::optional<std::uint16_t> result;
    bool wordResult{false};
    /// H (and B) for an 8-bit result: the records transferred before an
    /// error in a CP/M 3 multi-sector read or write.
    std::uint8_t high{0};
    bool supported{true};
};

/// BDOS 10: read a console line into the buffer at bufAddr
/// (byte 0 = capacity, byte 1 = count returned, then the text) with CP/M
/// line editing: BS/DEL erase, ^U/^X cancel the line, ^E physical new
/// line, ^C as first key warm boots. The line ends on CR/LF or when full;
/// only CR is echoed, as in CP/M.
void bdosReadConsoleBuffer(Z80Machine& machine, std::uint16_t bufAddr)
{
    auto& mem = machine.memory;
    const int capacity = mem[bufAddr];
    const int startColumn = machine.consoleColumn;
    const auto at = [&](int i) -> std::uint8_t& { return mem[(bufAddr + 2 + i) & 0xFFFFu]; };
    // Screen column after echoing the first n typed characters.
    const auto columnAfter = [&](int n) {
        int column = startColumn;
        for (int i = 0; i < n; ++i) {
            const std::uint8_t ch = at(i);
            if (ch == '\t') {
                column = (column | 7) + 1;
            } else {
                column += ch < 0x20 ? 2 : 1;
            }
        }
        return column;
    };
    const auto eraseTo = [&](int newCount, int count) {
        for (int width = columnAfter(count) - columnAfter(newCount); width > 0; --width) {
            appendConsoleOutput(machine, '\b');
            appendConsoleOutput(machine, ' ');
            appendConsoleOutput(machine, '\b');
        }
    };

    int count = 0;
    while (count < capacity) {
        const std::optional<std::uint8_t> key = readConsoleKey(machine);
        if (!key) {
            break;
        }
        const std::uint8_t ch = *key;
        if (ch == '\r' || ch == '\n') {
            break;
        }
        if (ch == 0x08 || ch == 0x7F) {
            if (count > 0) {
                eraseTo(count - 1, count);
                --count;
            }
        } else if (ch == 0x15 || ch == 0x18) {
            eraseTo(0, count);
            count = 0;
        } else if (ch == 0x05) {
            appendConsoleOutput(machine, '\r');
            appendConsoleOutput(machine, '\n');
        } else if (ch == 0x03 && count == 0) {
            echoInputChar(machine, ch);
            warmBoot(machine, Z80ExitReason::WarmBoot);
            return;
        } else if (ch == 0x10) {
            // ^P toggles printer echo; there is no printer.
        } else {
            at(count++) = ch;
            echoInputChar(machine, ch);
        }
    }
    mem[(bufAddr + 1) & 0xFFFFu] = static_cast<std::uint8_t>(count);
    if (machine.exitReason == Z80ExitReason::Running) {
        appendConsoleOutput(machine, '\r');
    }
}

// ── CP/M 3 BDOS functions ──

void dispatchBios(Z80Machine& machine, int function);

std::uint16_t memWord(const Z80Machine& machine, std::uint32_t address)
{
    return static_cast<std::uint16_t>(mem(machine, address) | (mem(machine, address + 1) << 8));
}

/// Read or write the multi-sector count (BDOS 44) of consecutive records,
/// to and from consecutive 128-byte DMA buffers. On an error, H holds the
/// records transferred. A random record number is left as it was, as in CP/M 3.
BdosOutcome transferRecords(Z80Machine& machine, std::uint16_t fcbAddr, bool random,
                            std::uint8_t (*transfer)(Z80Machine&, std::uint16_t))
{
    const std::uint16_t dma = machine.dmaAddress;
    const std::uint32_t randomRecord = fcbRandomRecord(machine, fcbAddr);
    std::uint8_t code = 0;
    std::uint8_t done = 0;
    const std::uint8_t count = multiSectorCount(machine);
    for (; done < count; ++done) {
        machine.dmaAddress = static_cast<std::uint16_t>(dma + done * kRecordSize);
        if (random) {
            setFcbRandomRecord(machine, fcbAddr, randomRecord + done);
        }
        code = transfer(machine, fcbAddr);
        if (code != 0) {
            break;
        }
    }
    machine.dmaAddress = dma;
    if (random) {
        setFcbRandomRecord(machine, fcbAddr, randomRecord);
    }
    BdosOutcome outcome;
    outcome.result = code;
    outcome.high = code != 0 ? done : 0;
    return outcome;
}

/// BDOS 46: free space on drive E as a 3-byte record count at the DMA
/// address, on the same 8 MB disk that the allocation vector describes.
std::uint8_t bdosDiskFreeSpace(Z80Machine& machine, std::uint8_t drive)
{
    if (!driveDirectory(machine, drive)) {
        return 0xFF;
    }
    const std::uint32_t records = (kDiskBlocks - usedBlocks(machine, drive)) * (kBlockSize / kRecordSize);
    mem(machine, machine.dmaAddress) = static_cast<std::uint8_t>(records & 0xFF);
    mem(machine, machine.dmaAddress + 1) = static_cast<std::uint8_t>((records >> 8) & 0xFF);
    mem(machine, machine.dmaAddress + 2) = static_cast<std::uint8_t>((records >> 16) & 0xFF);
    return 0x00;
}

/// BDOS 47: run the command line at the DMA address (ending in a zero) after
/// this program, through the CCP. E = FFh keeps this program's drive and user
/// number for the chained program.
void bdosChain(Z80Machine& machine, std::uint8_t e)
{
    std::string command;
    for (std::uint32_t i = 0; i < kRecordSize; ++i) {
        const std::uint8_t ch = mem(machine, machine.dmaAddress + i);
        if (ch == 0) {
            break;
        }
        command.push_back(static_cast<char>(ch));
    }
    if (e == 0xFF) {
        machine.memory[kCurrentDiskAddress] =
            static_cast<std::uint8_t>((machine.currentUser << 4) | (machine.currentDrive & 0x0F));
    }
    if (!machine.commandPrompt) {
        machine.commandPrompt = true;   // the CCP needs this to handle its errors
        machine.chainOnly = true;
    }
    enterCommandPrompt(machine, command);
}

/// BDOS 50: call BIOS function n through a parameter block at DE:
/// n, A, BC, DE, HL. A and HL come back as the BIOS function leaves them.
void bdosDirectBiosCall(Z80Machine& machine, std::uint16_t pb)
{
    Z80& cpu = *machine.cpu;
    Z80_A(cpu) = mem(machine, pb + 1);
    Z80_BC(cpu) = memWord(machine, pb + 2);
    Z80_DE(cpu) = memWord(machine, pb + 4);
    Z80_HL(cpu) = memWord(machine, pb + 6);
    dispatchBios(machine, mem(machine, pb));
}

/// BDOS 49: get or set an SCB field. DE points to the offset, then FFh (set
/// a byte), FEh (set a word) or anything else (get the word), then the value.
/// Offsets from 99 on are ignored, as in CP/M 3.
std::optional<std::uint16_t> bdosSystemControlBlock(Z80Machine& machine, std::uint16_t pb)
{
    const std::uint8_t offset = mem(machine, pb);
    if (offset >= 99) {
        return std::nullopt;
    }
    const std::uint8_t mode = mem(machine, pb + 1);
    if (mode == 0xFF) {
        scbByte(machine, offset) = mem(machine, pb + 2);
        return std::nullopt;
    }
    if (mode == 0xFE) {
        setScbWord(machine, offset, memWord(machine, pb + 2));
        return std::nullopt;
    }
    if (offset >= scb::kDate - 1 && offset <= scb::kSecond) {
        refreshScbClock(machine);
    }
    return scbWord(machine, offset);
}

/// BDOS 99: cut the file named in the FCB after its random record.
std::uint8_t bdosTruncateFile(Z80Machine& machine, std::uint16_t fcbAddr)
{
    const std::optional<std::filesystem::path> path = fcbHostFile(machine, fcbAddr);
    if (!path) {
        return 0xFF;
    }
    const std::uint32_t lastRecord = fcbRandomRecord(machine, fcbAddr);
    if (lastRecord >= fileRecordCount(*path)) {
        return 0xFF;   // past the end of the file
    }
    std::error_code ec;
    std::filesystem::resize_file(*path, (static_cast<std::uintmax_t>(lastRecord) + 1) * kRecordSize, ec);
    return ec ? 0xFF : 0x00;
}

std::uint8_t toBcd(int value)
{
    return static_cast<std::uint8_t>(((value / 10) << 4) | (value % 10));
}

/// The host's local time into the SCB as CP/M 3 keeps it: days since
/// 31 December 1977 (day 1 is 1 January 1978), then hour, minute and second in BCD.
void refreshScbClock(Z80Machine& machine)
{
    const std::time_t now = std::time(nullptr);
    machine.scbClockTime = now;
    std::tm local{};
    localtime_r(&now, &local);
    using namespace std::chrono;
    const sys_days today = year{local.tm_year + 1900} / month{static_cast<unsigned>(local.tm_mon + 1)}
                         / day{static_cast<unsigned>(local.tm_mday)};
    const auto days = (today - sys_days{year{1978} / January / 1}).count() + 1;
    setScbWord(machine, scb::kDate, static_cast<std::uint16_t>(days));
    scbByte(machine, scb::kHour) = toBcd(local.tm_hour);
    scbByte(machine, scb::kMinute) = toBcd(local.tm_min);
    scbByte(machine, scb::kSecond) = toBcd(std::min(local.tm_sec, 59));
}

/// CP/M 3 date stamp (days since 31 Dec 1977, BCD hour and minute) for a host time.
std::array<std::uint8_t, 4> cpmDateStamp(std::time_t when)
{
    std::tm local{};
    localtime_r(&when, &local);
    using namespace std::chrono;
    const sys_days date = year{local.tm_year + 1900} / month{static_cast<unsigned>(local.tm_mon + 1)}
                        / day{static_cast<unsigned>(local.tm_mday)};
    const auto days = (date - sys_days{year{1978} / January / 1}).count() + 1;
    if (days < 1 || days > 0xFFFF) {
        return {};
    }
    return {static_cast<std::uint8_t>(days & 0xFF), static_cast<std::uint8_t>(days >> 8),
            toBcd(local.tm_hour), toBcd(local.tm_min)};
}

/// BDOS 102: the file's date stamps and password mode into its FCB. There
/// are no passwords (byte 12 = 0) and no creation dates (bytes 24-27 = 0);
/// the update stamp (bytes 28-31) is the host file's modification time.
std::uint8_t bdosReadFileStamps(Z80Machine& machine, std::uint16_t fcbAddr)
{
    const std::optional<std::filesystem::path> path = fcbHostFile(machine, fcbAddr);
    if (!path) {
        return 0xFF;
    }
    mem(machine, fcbAddr + 12) = 0;
    for (std::uint32_t i = 24; i < 32; ++i) {
        mem(machine, fcbAddr + i) = 0;
    }
    std::error_code ec;
    const auto modified = std::filesystem::last_write_time(*path, ec);
    if (!ec) {
        const auto system = std::chrono::clock_cast<std::chrono::system_clock>(modified);
        const auto stamp = cpmDateStamp(std::chrono::system_clock::to_time_t(system));
        for (std::uint32_t i = 0; i < 4; ++i) {
            mem(machine, fcbAddr + 28 + i) = stamp[i];
        }
    }
    return 0x00;
}

/// BDOS 105: date, hour and minute at DE; returns the seconds. The SCB is
/// updated too: DATE.COM calls BDOS 105, then reads the time there.
std::uint8_t bdosGetDateTime(Z80Machine& machine, std::uint16_t addr)
{
    refreshScbClock(machine);
    for (int i = 0; i < 4; ++i) {
        mem(machine, addr + static_cast<std::uint32_t>(i)) = scbByte(machine, scb::kDate + i);
    }
    return scbByte(machine, scb::kSecond);
}

/// BDOS 152: parse "d:name.typ;password" from the text whose address is at
/// DE into the FCB whose address is at DE+2. Returns 0 when the text ends
/// after the name (zero or CR), FFFFh for an invalid name, or else the
/// address of the delimiter that ended it.
std::uint16_t bdosParseFilename(Z80Machine& machine, std::uint16_t pfcb)
{
    std::uint16_t p = memWord(machine, pfcb);
    const std::uint16_t fcb = memWord(machine, pfcb + 2);
    const auto at = [&] { return mem(machine, p); };
    const auto isEnd = [](std::uint8_t ch) { return ch == 0 || ch == '\r'; };
    const auto isDelimiter = [&](std::uint8_t ch) {
        return isEnd(ch) || ch == ' ' || ch == '\t' || std::strchr(";=<>.:,|[]/", ch) != nullptr;
    };
    const auto skipBlanks = [&] {
        while (at() == ' ' || at() == '\t') {
            ++p;
        }
    };

    mem(machine, fcb) = 0;
    for (std::uint32_t i = 1; i <= 11; ++i) {
        mem(machine, fcb + i) = ' ';
    }
    for (std::uint32_t i = 12; i < 16; ++i) {
        mem(machine, fcb + i) = 0;
    }
    for (std::uint32_t i = 16; i < 24; ++i) {
        mem(machine, fcb + i) = ' ';
    }
    mem(machine, fcb + 24) = 0;
    mem(machine, fcb + 25) = 0;
    mem(machine, fcb + 26) = 0;   // password length

    // Copy one field; '*' fills the rest of it with '?'. False if it is too long.
    const auto field = [&](std::uint32_t offset, std::uint32_t width, bool wildcards) {
        std::uint32_t n = 0;
        bool filled = false;
        while (!isDelimiter(at())) {
            const std::uint8_t ch = at();
            if (ch < 0x20 || ch >= 0x7F || (!wildcards && (ch == '*' || ch == '?'))) {
                return false;
            }
            if (ch == '*') {
                for (; n < width; ++n) {
                    mem(machine, fcb + offset + n) = '?';
                }
                filled = true;
            } else if (filled) {
                // characters after '*' change nothing
            } else if (n < width) {
                mem(machine, fcb + offset + n++) = static_cast<std::uint8_t>(std::toupper(ch));
            } else {
                return false;
            }
            ++p;
        }
        return true;
    };

    skipBlanks();
    if (isEnd(at())) {
        return 0;
    }
    const std::uint16_t nameStart = p;
    if (!field(1, 8, true)) {
        return 0xFFFF;
    }
    if (at() == ':') {   // the name was a drive letter
        const std::uint8_t letter = static_cast<std::uint8_t>(std::toupper(mem(machine, nameStart)));
        if (p != nameStart + 1 || letter < 'A' || letter > 'P') {
            return 0xFFFF;
        }
        mem(machine, fcb) = static_cast<std::uint8_t>(letter - 'A' + 1);
        mem(machine, fcb + 1) = ' ';
        ++p;
        if (!field(1, 8, true) || at() == ':') {
            return 0xFFFF;
        }
    }
    if (at() == '.') {
        ++p;
        if (!field(9, 3, true) || at() == ':' || at() == '.') {
            return 0xFFFF;
        }
    }
    if (at() == ';') {
        ++p;
        const std::uint16_t passwordStart = p;
        if (!field(16, 8, false) || at() == ':' || at() == '.' || at() == ';') {
            return 0xFFFF;
        }
        mem(machine, fcb + 26) = static_cast<std::uint8_t>(p - passwordStart);
    }
    skipBlanks();
    return isEnd(at()) ? 0 : p;
}

BdosOutcome handleBdos(Z80Machine& machine, std::uint8_t functionId)
{
    Z80& cpu = *machine.cpu;
    const std::uint16_t de = Z80_DE(cpu);
    const std::uint8_t e = Z80_E(cpu);
    BdosOutcome outcome;

    switch (functionId) {
    case 0: { // system reset: the BIOS warm boot, through its jump table entry
        constexpr std::uint16_t wbootEntry = Z80ComImage::kBiosAddress + 3;
        if (memWordAt(machine, wbootEntry + 1) != Z80ComImage::kBiosTrapAddress + 1) {
            // A program or RSX (SAVE) has hooked the warm boot: return into it.
            setMemWord(machine, Z80_SP(cpu), wbootEntry);
        } else {
            warmBoot(machine, Z80ExitReason::BdosTerminate);
        }
        break;
    }
    case 1: { // console input with echo
        const std::optional<std::uint8_t> key = readConsoleKey(machine);
        if (key) {
            echoInputChar(machine, *key);
            outcome.result = *key;
        }
        break;
    }
    case 2:   // console output
        bdosProgramOut(machine, e);
        break;
    case 3:   // reader input: no reader attached, report end of file
        outcome.result = 0x1A;
        break;
    case 4:   // punch output: no punch attached
    case 5:   // list output: no printer attached
        break;
    case 6:   // direct console I/O
        if (e == 0xFF) {          // input if available, else 0
            outcome.result = 0;
            if (consoleKeyAvailable(machine)) {
                const std::optional<std::uint8_t> key = readConsoleKey(machine);
                outcome.result = key.value_or(0);
            }
        } else if (e == 0xFE) {   // CP/M 3: status only
            outcome.result = consoleKeyAvailable(machine) ? 0xFF : 0x00;
        } else if (e == 0xFD) {   // CP/M 3: blocking input, no echo
            const std::optional<std::uint8_t> key = readConsoleKey(machine);
            outcome.result = key.value_or(0);
        } else {                  // raw output, no TAB expansion
            appendConsoleOutput(machine, static_cast<char>(e));
        }
        break;
    case 7:   // get IOBYTE (kept at 0003h)
        outcome.result = machine.memory[0x0003];
        break;
    case 8:   // set IOBYTE
        machine.memory[0x0003] = e;
        break;
    case 9: { // print string ending in '$' (or the delimiter set with BDOS 110)
        std::uint16_t addr = de;
        for (std::size_t i = 0; i < Z80ComImage::kMemorySize && machine.memory[addr] != scbByte(machine, scb::kOutputDelimiter); ++i) {
            bdosProgramOut(machine, machine.memory[addr]);
            addr = static_cast<std::uint16_t>(addr + 1);
        }
        break;
    }
    case 10:  // read console buffer
        if (machine.chainOnly && de == machine.ccpAddress + kCcpBufferOffset) {
            // The chained command has run (or failed): no prompt to return to.
            stopMachine(machine, Z80ExitReason::WarmBoot);
            break;
        }
        bdosReadConsoleBuffer(machine, de);
        if (machine.commandPrompt && de == machine.ccpAddress + kCcpBufferOffset) {
            std::string command;   // EXIT is our addition: CP/M had nowhere to exit to
            for (int i = 0; i < mem(machine, de + 1u); ++i) {
                command.push_back(static_cast<char>(mem(machine, de + 2u + static_cast<unsigned>(i))));
            }
            if (trimRightSpaces(toUpperAscii(command)) == "EXIT") {
                stopMachine(machine, Z80ExitReason::PromptExit);
            }
        }
        break;
    case 11:  // console status
        outcome.result = consoleKeyAvailable(machine) ? 0xFF : 0x00;
        break;
    case 12:  // version: 22h, or 31h when the run asks for CP/M 3
        outcome.result = machine.cpmVersion;
        outcome.wordResult = true;
        break;
    case 13:  // reset disk system
        machine.currentDrive = 0;
        machine.dmaAddress = Z80ComImage::kDefaultDmaAddress;
        outcome.result = driveHasDollarFile(machine) ? 0xFF : 0x00;
        break;
    case 14:  // select disk (FFh if the drive has no host folder)
        if (driveDirectory(machine, e)) {
            machine.currentDrive = e;
            outcome.result = 0x00;
        } else if (isCcpCall(machine)) {
            reportSelectError(machine, e);
        } else {
            outcome.result = 0xFF;
        }
        break;
    case 15:
        outcome.result = bdosOpenFile(machine, de);
        break;
    case 16:
        outcome.result = bdosCloseFile(machine, de);
        break;
    case 17:  // search first
        collectSearchResults(machine, de);
        outcome.result = bdosSearchNext(machine);
        // CP/M 3 keeps the search in the SCB; ERASE saves it and puts it back.
        setScbWord(machine, scb::kSearchFcb, de);
        scbByte(machine, scb::kSearchLength) = mem(machine, de) == '?' ? 1 : 15;
        setScbWord(machine, scb::kSearchPosition, static_cast<std::uint16_t>(machine.searchIndex - 1));
        break;
    case 18:  // search next
        outcome.result = bdosSearchNext(machine);
        setScbWord(machine, scb::kSearchPosition, static_cast<std::uint16_t>(machine.searchIndex - 1));
        break;
    case 19:
        outcome.result = bdosDeleteFile(machine, de);
        break;
    case 20:
        outcome = transferRecords(machine, de, false, bdosReadSequential);
        break;
    case 21:
        outcome = transferRecords(machine, de, false, bdosWriteSequential);
        break;
    case 22:
        outcome.result = bdosMakeFile(machine, de);
        break;
    case 23:
        outcome.result = bdosRenameFile(machine, de);
        break;
    case 24:  // login vector: drives that have a host folder
        outcome.result = bdosLoginVector(machine);
        outcome.wordResult = true;
        break;
    case 25:
        outcome.result = machine.currentDrive;
        break;
    case 26:
        machine.dmaAddress = de;
        break;
    case 27:
        outcome.result = bdosAllocationVector(machine, machine.currentDrive);
        outcome.wordResult = true;
        break;
    case 28:  // write protect disk: host folders stay writable
        outcome.result = 0x00;
        break;
    case 29:  // read-only vector: none
        outcome.result = 0x0000;
        outcome.wordResult = true;
        break;
    case 30:  // set file attributes: not kept on the host
        outcome.result = fcbHostFile(machine, de) ? 0x00 : 0xFF;
        break;
    case 31:
        outcome.result = bdosDiskParameterBlock(machine);
        outcome.wordResult = true;
        break;
    case 32:  // get (E = FFh) or set user number; all users share the folder
        if (e == 0xFF) {
            outcome.result = machine.currentUser;
        } else {
            machine.currentUser = static_cast<std::uint8_t>(e & 0x0F);
        }
        break;
    case 33:
        outcome = transferRecords(machine, de, true, bdosReadRandom);
        break;
    case 34:
    case 40:  // write random with zero fill: the host fills gaps with zeros anyway
        outcome = transferRecords(machine, de, true, bdosWriteRandom);
        break;
    case 35:
        outcome.result = bdosComputeFileSize(machine, de);
        break;
    case 36:  // set random record from the sequential position
        setFcbRandomRecord(machine, de, fcbSequentialRecord(machine, de));
        break;
    case 37:  // reset drive
        outcome.result = 0x00;
        break;
    // ── CP/M 3 functions. BDOS 12 still reports 2.2: these are for programs
    // that call them without checking the version.
    case 44:  // set multi-sector count: 1 to 128 records per read or write
        if (e >= 1 && e <= 128) {
            scbByte(machine, scb::kMultiSectorCount) = e;
            outcome.result = 0x00;
        } else {
            outcome.result = 0xFF;
        }
        break;
    case 45:  // set BDOS error mode: kept in the SCB; errors are always returned
        scbByte(machine, scb::kErrorMode) = e;
        break;
    case 46:
        outcome.result = bdosDiskFreeSpace(machine, e);
        break;
    case 47:
        bdosChain(machine, e);
        break;
    case 48:  // flush buffers: host writes are already done
        outcome.result = 0x00;
        break;
    case 49:
        if (const auto value = bdosSystemControlBlock(machine, de)) {
            outcome.result = *value;
            outcome.wordResult = true;
        }
        break;
    case 50:  // direct BIOS call: A and HL are the BIOS function's results
        bdosDirectBiosCall(machine, de);
        break;
    case 59:  // load overlay: only DE = 0 (remove RSXs whose remove flag is set)
        if (de == 0) {
            removeRsxs(machine);
            outcome.result = 0x0000;
        } else if (machine.inLoadCall) {
            // The load call made for a program the CCP has already loaded.
            machine.inLoadCall = false;
            outcome.result = 0x0000;
        } else {
            outcome.result = 0x00FF;
        }
        outcome.wordResult = true;
        break;
    case 60:  // call RSX: it reaches the BDOS only when no RSX took it
        outcome.result = 0x00FF;
        outcome.wordResult = true;
        break;
    case 99:
        outcome.result = bdosTruncateFile(machine, de);
        break;
    case 100: // set directory label: there is no disk directory to keep one in
        outcome.result = 0xFF;
        break;
    case 101: // directory label data: no label, so no date stamps or passwords
        outcome.result = 0x00;
        break;
    case 102:
        outcome.result = bdosReadFileStamps(machine, de);
        break;
    case 104: // set date and time: the host clock is left alone
        break;
    case 105:
        outcome.result = bdosGetDateTime(machine, de);
        break;
    case 108: // get (DE = FFFFh) or set the program return code
        if (de == 0xFFFF) {
            outcome.result = scbWord(machine, scb::kReturnCode);
            outcome.wordResult = true;
        } else {
            setScbWord(machine, scb::kReturnCode, de);
        }
        break;
    case 109: // get (DE = FFFFh) or set the console mode; only bit 2 (raw output) has an effect
        if (de == 0xFFFF) {
            outcome.result = scbWord(machine, scb::kConsoleMode);
            outcome.wordResult = true;
        } else {
            setScbWord(machine, scb::kConsoleMode, de);
        }
        break;
    case 110: // get (DE = FFFFh) or set the BDOS 9 string delimiter
        if (de == 0xFFFF) {
            outcome.result = scbByte(machine, scb::kOutputDelimiter);
        } else {
            scbByte(machine, scb::kOutputDelimiter) = e;
        }
        break;
    case 111: { // print block: DE points to the address and length of the text
        const std::uint16_t addr = memWord(machine, de);
        const std::uint16_t length = memWord(machine, de + 2);
        for (std::uint32_t i = 0; i < length; ++i) {
            bdosProgramOut(machine, mem(machine, addr + i));
        }
        break;
    }
    case 112: // list block: no printer attached
        break;
    case 152:
        outcome.result = bdosParseFilename(machine, de);
        outcome.wordResult = true;
        break;
    case 248: { // RunCPM extension: milliseconds since start, HL = low word, DE = high word
        const auto elapsed = std::chrono::steady_clock::now() - machine.startTime;
        const auto ms = static_cast<std::uint32_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
        Z80_DE(cpu) = static_cast<std::uint16_t>(ms >> 16);
        outcome.result = static_cast<std::uint16_t>(ms & 0xFFFFu);
        outcome.wordResult = true;
        break;
    }
    default:
        for (IBdosExtension* extension : machine.bdosExtensions) {
            if (extension->handlesBdosFunction(functionId)) {
                MachineMemory memory(machine);
                outcome.result = extension->bdosCall(functionId, de, memory);
                outcome.wordResult = true;
                return outcome;
            }
        }
        outcome.supported = false;
        machine.unsupportedBdosFunction = functionId;
        stopMachine(machine, Z80ExitReason::UnsupportedBdos);
        break;
    }
    return outcome;
}

/// Called when the CPU fetches the opcode at the BDOS entry point. The
/// vector at 0005h is a normal JP to this address, so programs that
/// redirect 0005h (DDT, resident extensions) still end up here.
void dispatchBdos(Z80Machine& machine)
{
    Z80& cpu = *machine.cpu;
    const std::uint8_t functionId = Z80_C(cpu);
    const std::uint16_t de = Z80_DE(cpu);
    const std::uint16_t sp = Z80_SP(cpu);
    const std::uint16_t caller = static_cast<std::uint16_t>(
        machine.memory[sp] | (machine.memory[(sp + 1) & 0xFFFFu] << 8));

    // Describe the FCB before the call changes it (trace only).
    std::string detail;
    const bool usesFcb = (functionId >= 15 && functionId <= 23) || functionId == 30
                      || (functionId >= 33 && functionId <= 36) || functionId == 40 || functionId == 99
                      || functionId == 102;
    if (machine.bdosTrace && usesFcb) {
        const std::uint8_t dr = mem(machine, de);
        std::ostringstream text;
        text << "FCB " << (dr == 0 ? std::string("@") : dr == '?' ? std::string("?")
                                    : std::string(1, static_cast<char>('A' + ((dr & 0x1F) - 1))))
             << ":'" << fcbNameField(machine, de + 1) << "' ex=" << int(mem(machine, de + kFcbEx))
             << " s2=" << int(mem(machine, de + kFcbS2)) << " cr=" << int(mem(machine, de + kFcbCr))
             << " r=" << fcbRandomRecord(machine, de);
        if (functionId == 23) {
            text << " -> '" << fcbNameField(machine, de + 17) << "'";
        }
        detail = text.str();
    }

    if (isCcpCall(machine)) {   // between programs: the next one at 0100h is new
        machine.rsxHeaderDone = false;
        machine.loadCallDone = false;
        machine.programStartNotified = false;
    }
    BdosOutcome outcome;
    // Exceptions must not unwind through the C Z80 core.
    try {
        outcome = handleBdos(machine, functionId);
    } catch (const std::exception& ex) {
        machine.internalError = ex.what();
        stopMachine(machine, Z80ExitReason::InternalError);
    } catch (...) {
        machine.internalError = "unknown exception";
        stopMachine(machine, Z80ExitReason::InternalError);
    }

    syncScb(machine);
    if (outcome.result) {
        const std::uint16_t value = *outcome.result;
        if (outcome.wordResult) {
            Z80_HL(cpu) = value;
            Z80_A(cpu) = static_cast<std::uint8_t>(value & 0xFFu);
            Z80_B(cpu) = static_cast<std::uint8_t>(value >> 8);
        } else {
            Z80_A(cpu) = static_cast<std::uint8_t>(value & 0xFFu);
            Z80_L(cpu) = Z80_A(cpu);
            Z80_H(cpu) = outcome.high;
            Z80_B(cpu) = outcome.high;
        }
    }

    if (machine.bdosTrace) {
        try {
            machine.bdosTrace(BdosTraceEvent{functionId, de, caller, Z80_HL(cpu), outcome.supported, detail});
        } catch (...) {
        }
    }
}

/// BIOS SELDSK: the disk parameter header for a drive, or 0 if it has no host folder.
std::uint16_t biosSelectDisk(Z80Machine& machine, std::uint8_t drive)
{
    if (!driveDirectory(machine, drive)) {
        return 0;
    }
    const auto putWord = [&](std::uint32_t addr, std::uint16_t value) {
        mem(machine, addr) = static_cast<std::uint8_t>(value & 0xFF);
        mem(machine, addr + 1) = static_cast<std::uint8_t>(value >> 8);
    };
    for (std::uint32_t i = 0; i < 16; ++i) {   // no sector translation, no checksum vector
        mem(machine, kDphAddress + i) = 0;
    }
    putWord(kDphAddress + 8, kDirectoryBufferAddress);
    putWord(kDphAddress + 10, bdosDiskParameterBlock(machine));
    putWord(kDphAddress + 14, bdosAllocationVector(machine, drive));
    return kDphAddress;
}

/// BIOS MOVE (CP/M 3): copy BC bytes from DE to HL, forwards like LDIR,
/// between the banks set by XMOVE if it was called just before. HL and DE
/// return pointing past the bytes moved.
void biosMove(Z80Machine& machine)
{
    Z80& cpu = *machine.cpu;
    const auto [destinationBank, sourceBank] =
        machine.banks.nextMove.value_or(std::pair{machine.banks.selected, machine.banks.selected});
    machine.banks.nextMove.reset();
    std::uint16_t source = Z80_DE(cpu);
    std::uint16_t destination = Z80_HL(cpu);
    for (std::uint32_t n = Z80_BC(cpu); n > 0; --n) {
        bankedByte(machine, destinationBank, destination++) = bankedByte(machine, sourceBank, source++);
    }
    Z80_DE(cpu) = source;
    Z80_HL(cpu) = destination;
    Z80_BC(cpu) = 0;
}

/// The BIOS functions, by jump table index: 0-16 from CP/M 2.2, 17-32 from
/// CP/M 3. Console, list, punch and reader work; raw sector access reports
/// an error, because the drives are host folders and have no sectors.
void handleBios(Z80Machine& machine, int function)
{
    Z80& cpu = *machine.cpu;
    const std::uint8_t c = Z80_C(cpu);

    switch (function) {
    case 0:   // BOOT
    case 1:   // WBOOT
        warmBoot(machine, Z80ExitReason::WarmBoot);
        break;
    case 2:   // CONST
        Z80_A(cpu) = consoleKeyAvailable(machine) ? 0xFF : 0x00;
        break;
    case 3:   // CONIN: waits, no echo
        Z80_A(cpu) = readConsoleKey(machine).value_or(0);
        break;
    case 4:   // CONOUT: no TAB expansion
        appendConsoleOutput(machine, static_cast<char>(c));
        break;
    case 5:   // LIST: no printer attached
    case 6:   // PUNCH: no punch attached
        break;
    case 7:   // READER: end of file
        Z80_A(cpu) = 0x1A;
        break;
    case 8:   // HOME
    case 10:  // SETTRK
    case 11:  // SETSEC
        break;
    case 9:   // SELDSK
        Z80_HL(cpu) = biosSelectDisk(machine, c);
        break;
    case 12:  // SETDMA
        machine.dmaAddress = Z80_BC(cpu);
        break;
    case 13:  // READ
    case 14:  // WRITE
        Z80_A(cpu) = 1;
        break;
    case 15:  // LISTST: always ready, output is discarded
        Z80_A(cpu) = 0xFF;
        break;
    case 16:  // SECTRAN: no translation
        Z80_HL(cpu) = Z80_BC(cpu);
        break;
    case 17:  // CONOST: the console is always ready
        Z80_A(cpu) = 0xFF;
        break;
    case 18:  // AUXIST: no auxiliary input
        Z80_A(cpu) = 0x00;
        break;
    case 19:  // AUXOST: auxiliary output is always ready, and discarded
        Z80_A(cpu) = 0xFF;
        break;
    case 20:  // DEVTBL: an empty character device table
        mem(machine, kDeviceTableAddress) = 0;
        Z80_HL(cpu) = kDeviceTableAddress;
        break;
    case 21:  // DEVINI: no devices to set up
        break;
    case 22:  // DRVTBL: no drive table, as the drives have no sectors
        Z80_HL(cpu) = 0xFFFF;
        break;
    case 23:  // MULTIO: sector counts do not matter, READ and WRITE always fail
        break;
    case 24:  // FLUSH: nothing is buffered
        Z80_A(cpu) = 0x00;
        break;
    case 25:  // MOVE
        biosMove(machine);
        break;
    case 26:  // TIME: BDOS 105 reads the host clock itself
        break;
    // Bank switching: stubs that remember the bank numbers (see MemoryBanks).
    case 27:  // SELMEM: A = bank
        if (Z80_A(cpu) < MemoryBanks::kBankCount) {
            machine.banks.selected = Z80_A(cpu);
        }
        break;
    case 28:  // SETBNK: A = bank for the next sector READ/WRITE
        machine.banks.dmaBank = Z80_A(cpu);
        break;
    case 29:  // XMOVE: B = destination bank, C = source bank for the next MOVE
        machine.banks.nextMove = std::pair{Z80_B(cpu), c};
        break;
    case 30:  // USERF: no machine-specific functions
    case 31:  // reserved
    case 32:  // reserved
        break;
    }
}

/// Called when the CPU fetches the opcode at a BIOS trap address.
void dispatchBios(Z80Machine& machine, int function)
{
    Z80& cpu = *machine.cpu;
    const std::uint16_t bc = Z80_BC(cpu);
    const std::uint16_t sp = Z80_SP(cpu);
    const auto caller = static_cast<std::uint16_t>(mem(machine, sp) | (mem(machine, sp + 1u) << 8));

    if (function >= Z80ComImage::kBiosFunctionCount) {
        machine.unsupportedBiosFunction = function;
        stopMachine(machine, Z80ExitReason::UnsupportedBios);
        return;
    }

    // Exceptions must not unwind through the C Z80 core.
    try {
        handleBios(machine, function);
        syncScb(machine);
        if (machine.biosTrace) {
            machine.biosTrace(BiosTraceEvent{function, bc, caller, Z80_A(cpu), Z80_HL(cpu)});
        }
    } catch (const std::exception& ex) {
        machine.internalError = ex.what();
        stopMachine(machine, Z80ExitReason::InternalError);
    } catch (...) {
        machine.internalError = "unknown exception";
        stopMachine(machine, Z80ExitReason::InternalError);
    }
}

std::uint8_t z80FetchOpcode(void* context, zuint16 address)
{
    auto* machine = static_cast<Z80Machine*>(context);
    if (!machine) {
        return Z80_NOP;
    }

    if (address == Z80ComImage::kBdosEntryAddress && machine->cpu) {
        dispatchBdos(*machine);
        return Z80_RET;
    }

    // A program starting at 0100h with a CP/M 3 RSX header, whether cpm-run
    // or the CCP loaded it: load its RSXs, then run it from its new 0100h.
    if (address == Z80ComImage::kLoadAddress && machine->cpu) {
        scbByte(*machine, scb::kCcpFlags2) &= static_cast<std::uint8_t>(~scb::kCcpResident);
        if (!machine->programStartNotified) {
            machine->programStartNotified = true;
            MachineMemory memory(*machine);
            for (IBdosExtension* extension : machine->bdosExtensions) {
                extension->programStarting(memory);
            }
        }
        // The CP/M 3 CCP loads each program with BDOS 59, and RSXs such as
        // SAVE act on it. Ours has loaded it already, so send the RSXs that
        // call now: BDOS 59 down the chain, returning to 0100h.
        if (!machine->loadCallDone && machine->rsxsLoaded && machine->commandPrompt) {
            machine->loadCallDone = true;
            machine->inLoadCall = true;
            Z80& cpu = *machine->cpu;
            Z80_C(cpu) = 59;
            Z80_DE(cpu) = kDefaultFcb1Address;
            Z80_SP(cpu) = static_cast<std::uint16_t>(Z80_SP(cpu) - 4);
            setMemWord(*machine, Z80_SP(cpu), memWordAt(*machine, Z80ComImage::kBdosVectorAddress + 1));
            setMemWord(*machine, Z80_SP(cpu) + 2u, Z80ComImage::kLoadAddress);
            return Z80_RET;
        }
        if (!machine->rsxHeaderDone && hasRsxHeader(*machine)) {
            machine->rsxHeaderDone = true;
            if (!loadRsxProgram(*machine)) {
                for (const char ch : std::string("\r\nCannot load Program")) {
                    appendConsoleOutput(*machine, ch);
                }
                warmBoot(*machine, Z80ExitReason::WarmBoot);
                return Z80_RET;   // to the CCP that the warm boot put on the stack
            }
        }
    }

    // 0000h is not special: its JP leads to the BIOS WBOOT entry, unless the
    // program has put its own warm boot handler there.
    if (address >= Z80ComImage::kBiosTrapAddress
        && address < Z80ComImage::kBiosTrapAddress + Z80ComImage::kBiosTableSlots && machine->cpu) {
        dispatchBios(*machine, address - Z80ComImage::kBiosTrapAddress);
        return Z80_RET;
    }

    return machine->memory[address];
}

std::uint8_t z80Read(void* context, zuint16 address)
{
    auto* machine = static_cast<Z80Machine*>(context);
    return machine ? machine->memory[address] : 0;
}

void z80Write(void* context, zuint16 address, zuint8 value)
{
    auto* machine = static_cast<Z80Machine*>(context);
    if (machine) {
        machine->memory[address] = value;
    }
}

std::uint8_t z80In(void*, zuint16)
{
    return 0xFF;
}

void z80Out(void*, zuint16, zuint8)
{
}

void z80Halt(void* context, zuint8 signal)
{
    auto* machine = static_cast<Z80Machine*>(context);
    if (!machine || !machine->cpu) {
        return;
    }

    if (signal != 0) {
        machine->exitReason = Z80ExitReason::Halt;
        z80_break(machine->cpu);
    }
}

QString shellQuote(const QString& value)
{
    QString escaped = value;
    escaped.replace("'", "'\"'\"'");
    return "'" + escaped + "'";
}

std::optional<int> parseLineNumberFromMessage(const QString& line)
{
    const int openParen = line.lastIndexOf('(');
    const int closeParen = line.indexOf(')', openParen + 1);
    if (openParen < 0 || closeParen < 0) {
        return std::nullopt;
    }
    bool ok = false;
    const int lineNumber = line.mid(openParen + 1, closeParen - openParen - 1).toInt(&ok);
    if (!ok) {
        return std::nullopt;
    }
    return lineNumber;
}

AssemblerDiagnostic parseAssemblerDiagnostic(const QString& rawLine)
{
    AssemblerDiagnostic diag;
    diag.message = rawLine.trimmed();
    diag.severity = DiagnosticSeverity::Error;

    if (const auto lineNum = parseLineNumberFromMessage(rawLine)) {
        diag.line = *lineNum;
    }

    const int colonAfterParen = rawLine.indexOf(':', rawLine.indexOf(')'));
    if (colonAfterParen > 0) {
        const int nextColon = rawLine.indexOf(':', colonAfterParen + 1);
        if (nextColon > colonAfterParen) {
            const QString severityPart = rawLine.mid(colonAfterParen + 1, nextColon - colonAfterParen - 1).trimmed();
            const QString messageOnly = rawLine.mid(nextColon + 1).trimmed();

            if (severityPart == "error") {
                diag.severity = DiagnosticSeverity::Error;
                diag.message = messageOnly;
            } else if (severityPart == "warning") {
                diag.severity = DiagnosticSeverity::Warning;
                diag.message = messageOnly;
            } else if (severityPart == "note" || severityPart == "info") {
                diag.severity = DiagnosticSeverity::Information;
                diag.message = messageOnly;
            } else {
                diag.message = messageOnly;
            }
        }
    }

    return diag;
}

std::string hexValue(std::uint32_t value, int width)
{
    std::ostringstream stream;
    stream << std::uppercase << std::hex << std::setw(width) << std::setfill('0') << value;
    return stream.str();
}

struct DecodedInstruction {
    std::string text;
    std::vector<std::uint8_t> bytes;
};

std::uint8_t memoryByte(const Z80Machine& machine, std::uint16_t address)
{
    return machine.memory[address];
}

std::uint16_t memoryWord(const Z80Machine& machine, std::uint16_t address)
{
    const std::uint16_t low = memoryByte(machine, address);
    const std::uint16_t high = memoryByte(machine, static_cast<std::uint16_t>(address + 1));
    return static_cast<std::uint16_t>(low | (high << 8));
}

DecodedInstruction decodeInstruction(const Z80Machine& machine, std::uint16_t address)
{
    static const std::array<const char*, 8> regs{"B", "C", "D", "E", "H", "L", "(HL)", "A"};

    const std::uint8_t op = memoryByte(machine, address);
    DecodedInstruction decoded;
    decoded.bytes.push_back(op);

    switch (op) {
    case 0x00:
        decoded.text = "NOP";
        return decoded;
    case 0x01:
        decoded.bytes.push_back(memoryByte(machine, address + 1));
        decoded.bytes.push_back(memoryByte(machine, address + 2));
        decoded.text = "LD BC," + hexValue(memoryWord(machine, address + 1), 4) + "h";
        return decoded;
    case 0x06:
    case 0x0E:
    case 0x16:
    case 0x1E:
    case 0x26:
    case 0x2E:
    case 0x3E: {
        const std::uint8_t imm = memoryByte(machine, address + 1);
        decoded.bytes.push_back(imm);
        const int regIndex = (op >> 3) & 0x07;
        decoded.text = std::string("LD ") + regs[regIndex] + "," + hexValue(imm, 2) + "h";
        return decoded;
    }
    case 0x10: {
        const std::int8_t offset = static_cast<std::int8_t>(memoryByte(machine, address + 1));
        decoded.bytes.push_back(static_cast<std::uint8_t>(offset));
        const std::uint16_t target = static_cast<std::uint16_t>(address + 2 + offset);
        decoded.text = "DJNZ " + hexValue(target, 4) + "h";
        return decoded;
    }
    case 0x11:
        decoded.bytes.push_back(memoryByte(machine, address + 1));
        decoded.bytes.push_back(memoryByte(machine, address + 2));
        decoded.text = "LD DE," + hexValue(memoryWord(machine, address + 1), 4) + "h";
        return decoded;
    case 0x1A:
        decoded.text = "LD A,(DE)";
        return decoded;
    case 0x21:
        decoded.bytes.push_back(memoryByte(machine, address + 1));
        decoded.bytes.push_back(memoryByte(machine, address + 2));
        decoded.text = "LD HL," + hexValue(memoryWord(machine, address + 1), 4) + "h";
        return decoded;
    case 0x23:
        decoded.text = "INC HL";
        return decoded;
    case 0x31:
        decoded.bytes.push_back(memoryByte(machine, address + 1));
        decoded.bytes.push_back(memoryByte(machine, address + 2));
        decoded.text = "LD SP," + hexValue(memoryWord(machine, address + 1), 4) + "h";
        return decoded;
    case 0x5F:
        decoded.text = "LD E,A";
        return decoded;
    case 0x76:
        decoded.text = "HALT";
        return decoded;
    case 0xAF:
        decoded.text = "XOR A";
        return decoded;
    case 0xC3:
        decoded.bytes.push_back(memoryByte(machine, address + 1));
        decoded.bytes.push_back(memoryByte(machine, address + 2));
        decoded.text = "JP " + hexValue(memoryWord(machine, address + 1), 4) + "h";
        return decoded;
    case 0xC6: {
        const std::uint8_t imm = memoryByte(machine, address + 1);
        decoded.bytes.push_back(imm);
        decoded.text = "ADD A," + hexValue(imm, 2) + "h";
        return decoded;
    }
    case 0xC9:
        decoded.text = "RET";
        return decoded;
    case 0xCD:
        decoded.bytes.push_back(memoryByte(machine, address + 1));
        decoded.bytes.push_back(memoryByte(machine, address + 2));
        decoded.text = "CALL " + hexValue(memoryWord(machine, address + 1), 4) + "h";
        return decoded;
    case 0xDD:
    case 0xFD: {
        const char* indexReg = (op == 0xDD) ? "IX" : "IY";
        const std::uint8_t op2 = memoryByte(machine, address + 1);
        decoded.bytes.push_back(op2);
        if (op2 == 0x21) {
            decoded.bytes.push_back(memoryByte(machine, address + 2));
            decoded.bytes.push_back(memoryByte(machine, address + 3));
            decoded.text = std::string("LD ") + indexReg + "," +
                           hexValue(memoryWord(machine, address + 2), 4) + "h";
            return decoded;
        }
        decoded.text = std::string("DB ") + hexValue(op, 2) + "h, " + hexValue(op2, 2) + "h";
        return decoded;
    }
    default:
        if (op >= 0x40 && op <= 0x7F && op != 0x76) {
            const char* dst = regs[(op >> 3) & 0x07];
            const char* src = regs[op & 0x07];
            decoded.text = std::string("LD ") + dst + "," + src;
            return decoded;
        }
        decoded.text = "DB " + hexValue(op, 2) + "h";
        return decoded;
    }
}

std::vector<Z80DisassemblyLine> buildDisassembly(const Z80Machine& machine,
                                                 std::uint16_t programCounter,
                                                 const Z80SourceMap* sourceMap)
{
    std::vector<Z80DisassemblyLine> lines;
    if (sourceMap && !sourceMap->orderedAddresses.empty()) {
        auto begin = sourceMap->orderedAddresses.begin();
        auto current = std::lower_bound(begin, sourceMap->orderedAddresses.end(), programCounter);
        std::size_t currentIndex = current == sourceMap->orderedAddresses.end()
            ? sourceMap->orderedAddresses.size() - 1
            : static_cast<std::size_t>(std::distance(begin, current));
        const std::size_t startIndex = currentIndex > 3 ? currentIndex - 3 : 0;
        const std::size_t endIndex = std::min(sourceMap->orderedAddresses.size(), startIndex + 8);
        for (std::size_t index = startIndex; index < endIndex; ++index) {
            const std::uint16_t address = sourceMap->orderedAddresses[index];
            const auto* entry = sourceMap->entryForAddress(address);
            if (!entry) {
                continue;
            }
            const DecodedInstruction fallback = decodeInstruction(machine, address);
            const std::vector<std::uint8_t>& bytes = entry->bytes.empty() ? fallback.bytes : entry->bytes;
            const int sourceLine = entry->sourceLine;
            const std::string sourceText = sourceMap->sourceTextForLine(sourceLine);
            lines.push_back(Z80DisassemblyLine{
                address,
                bytes,
                sourceText.empty() ? fallback.text : sourceText,
                sourceLine,
                address == programCounter
            });
        }
        return lines;
    }

    std::uint16_t address = programCounter;
    for (int i = 0; i < 8; ++i) {
        const DecodedInstruction decoded = decodeInstruction(machine, address);
        lines.push_back(Z80DisassemblyLine{address, decoded.bytes, decoded.text, 0, i == 0});
        address = static_cast<std::uint16_t>(address + decoded.bytes.size());
    }
    return lines;
}

Z80DebugSnapshot buildZ80DebugSnapshot(const Z80Machine& machine, const Z80SourceMap* sourceMap)
{
    const Z80& cpu = *machine.cpu;
    const std::uint16_t programCounter = Z80_PC(cpu);
    const std::uint8_t flags = Z80_F(cpu);

    Z80DebugSnapshot snapshot;
    snapshot.registers = {
        {"A", Z80_A(cpu), 2}, {"F", flags, 2}, {"B", Z80_B(cpu), 2}, {"C", Z80_C(cpu), 2},
        {"D", Z80_D(cpu), 2}, {"E", Z80_E(cpu), 2}, {"H", Z80_H(cpu), 2}, {"L", Z80_L(cpu), 2},
        {"AF", Z80_AF(cpu), 4}, {"BC", Z80_BC(cpu), 4}, {"DE", Z80_DE(cpu), 4}, {"HL", Z80_HL(cpu), 4},
        {"IX", Z80_IX(cpu), 4}, {"IY", Z80_IY(cpu), 4}, {"SP", Z80_SP(cpu), 4}, {"PC", programCounter, 4},
    };
    snapshot.flags = {
        {"S", (flags & 0x80) != 0},
        {"Z", (flags & 0x40) != 0},
        {"H", (flags & 0x10) != 0},
        {"P/V", (flags & 0x04) != 0},
        {"N", (flags & 0x02) != 0},
        {"C", (flags & 0x01) != 0},
    };

    snapshot.memoryStart = static_cast<std::uint16_t>((programCounter >= 0x20 ? programCounter - 0x20 : 0) & 0xFFF0);
    for (std::size_t i = 0; i < 0x40; ++i) {
        snapshot.memory.push_back(machine.memory[(snapshot.memoryStart + static_cast<std::uint16_t>(i)) & 0xFFFFu]);
    }
    snapshot.disassembly = buildDisassembly(machine, programCounter, sourceMap);
    return snapshot;
}

QString describeExit(const Z80Machine& machine)
{
    switch (machine.exitReason) {
    case Z80ExitReason::Halt:
        return QStringLiteral("HALT");
    case Z80ExitReason::WarmBoot:
        return QStringLiteral("warm boot");
    case Z80ExitReason::BdosTerminate:
        return QStringLiteral("BDOS function 0");
    case Z80ExitReason::UnsupportedBdos:
        return QStringLiteral("unsupported BDOS function %1").arg(machine.unsupportedBdosFunction);
    case Z80ExitReason::UnsupportedBios:
        return QStringLiteral("unsupported BIOS function %1").arg(machine.unsupportedBiosFunction);
    case Z80ExitReason::InstructionLimit:
        return QStringLiteral("instruction limit");
    case Z80ExitReason::InputExhausted:
        return QStringLiteral("console input ended");
    case Z80ExitReason::InternalError:
        return QStringLiteral("internal error");
    case Z80ExitReason::PromptExit:
        return QStringLiteral("EXIT command");
    case Z80ExitReason::Running:
        break;
    }
    return QStringLiteral("stopped");
}

RunResult runZ80ComProgram(const RunRequest& request,
                           const QString& programPath,
                           const Z80SourceMap* sourceMap)
{
    RunResult result;
    result.ok = true;
    result.finished = true;

    Z80ComImage image;
    std::string error;
    if (!request.commandPrompt && !loadZ80ComImage(programPath.toStdString(), image, error)) {
        result.ok = false;
        result.finished = false;
        result.errorMessage = QString::fromStdString(error);
        return result;
    }

    BufferedConsoleInput bufferedInput(request.consoleInput.toStdString(), request.consoleInputProvider);

    Z80Machine machine;
    machine.memory = image.memory;
    machine.commandPrompt = request.commandPrompt;
    machine.consoleInput = request.consoleInputSource ? request.consoleInputSource : &bufferedInput;
    machine.consoleOutputSink = request.consoleOutputSink;
    machine.bdosTrace = request.bdosTrace;
    machine.biosTrace = request.biosTrace;
    machine.bdosExtensions = request.bdosExtensions;
    machine.executionControl = request.executionControl;
    if (!request.hostDirectory.trimmed().isEmpty()) {
        machine.hostBaseDir = std::filesystem::path(request.hostDirectory.toStdString());
    } else {
        machine.hostBaseDir = std::filesystem::path(programPath.toStdString()).parent_path();
    }
    {   // A relative program path ("ASM.COM") has an empty parent: use the
        // working directory, and make the drive folder absolute.
        std::error_code ec;
        const std::filesystem::path absolute = std::filesystem::absolute(
            machine.hostBaseDir.empty() ? std::filesystem::path(".") : machine.hostBaseDir, ec);
        if (!ec) {
            machine.hostBaseDir = absolute.lexically_normal();
        }
    }
    machine.cpmVersion = request.cpmVersion;
    initScb(machine);
    syncScb(machine);
    setupCcpEnvironment(machine, request.commandTail.toStdString());

    Z80 cpu{};
    machine.cpu = &cpu;

    cpu.context = &machine;
    cpu.fetch_opcode = z80FetchOpcode;
    cpu.fetch = z80Read;
    cpu.read = z80Read;
    cpu.write = z80Write;
    cpu.in = z80In;
    cpu.out = z80Out;
    cpu.halt = z80Halt;

    z80_power(&cpu, Z_TRUE);
    z80_instant_reset(&cpu);
    Z80_PC(cpu) = image.entryPoint;
    // The stack starts above the BDOS, outside the TPA, holding zeros: a
    // program that ends with RET returns to 0000h (warm boot), as under the CCP.
    Z80_SP(cpu) = 0xFFFE;
    if (request.commandPrompt) {
        writeCpmVectors(machine.memory);
        enterCommandPrompt(machine);
        Z80_PC(cpu) = machine.ccpAddress;
    }

    const std::size_t maxInstructions = request.maxInstructions;
    IExecutionControl* executionControl = request.executionControl;
    std::size_t instructionCount = 0;
    while ((maxInstructions == 0 || instructionCount < maxInstructions)
           && machine.exitReason == Z80ExitReason::Running) {
        const std::uint16_t programCounter = Z80_PC(cpu);
        const int sourceLine = sourceMap ? sourceMap->lineForAddress(programCounter) : 0;
        if (executionControl) {
            if (executionControl->stopRequested()) {
                result.finished = true;
                result.exitDescription = QStringLiteral("stopped by user");
                result.instructionCount = instructionCount;
                return result;
            }
            if (executionControl->shouldPause(programCounter, sourceLine)) {
                const Z80DebugSnapshot snapshot = buildZ80DebugSnapshot(machine, sourceMap);
                executionControl->waitUntilResumed(programCounter, sourceLine, snapshot);
                if (executionControl->stopRequested()) {
                    result.finished = true;
                    result.exitDescription = QStringLiteral("stopped by user");
                    result.instructionCount = instructionCount;
                    return result;
                }
                continue;
            }
        }

        z80_execute(&cpu, 1);
        ++instructionCount;
    }

    if (machine.exitReason == Z80ExitReason::Running) {
        machine.exitReason = Z80ExitReason::InstructionLimit;
    }
    result.exitDescription = describeExit(machine);
    result.instructionCount = instructionCount;
    result.programReturnCode = scbWord(machine, scb::kReturnCode);
    if (!machine.consoleOutput.empty() && !request.consoleOutputSink) {
        result.z80RuntimeOutput = QString::fromStdString(machine.consoleOutput);
    }

    switch (machine.exitReason) {
    case Z80ExitReason::UnsupportedBdos:
        result.ok = false;
        result.finished = false;
        result.errorMessage = QStringLiteral("Unsupported BDOS function %1 requested via CALL 0005h.")
                                  .arg(machine.unsupportedBdosFunction);
        break;
    case Z80ExitReason::UnsupportedBios:
        result.ok = false;
        result.finished = false;
        result.errorMessage = QStringLiteral("Unsupported BIOS function %1 called through the jump table.")
                                  .arg(machine.unsupportedBiosFunction);
        break;
    case Z80ExitReason::InstructionLimit:
        result.ok = false;
        result.finished = false;
        result.errorMessage = QStringLiteral("Z80 execution stopped after reaching instruction limit (%1).")
                                  .arg(maxInstructions);
        break;
    case Z80ExitReason::InternalError:
        result.ok = false;
        result.finished = false;
        result.errorMessage = QStringLiteral("Internal error in CP/M emulation: %1")
                                  .arg(QString::fromStdString(machine.internalError));
        break;
    default:
        break;
    }
    return result;
}

/// Copy the assembled @p comPath next to @p sourcePath as NAME.COM. A file
/// whose name differs only in case is replaced under its own name, so the
/// folder never holds two files that the CP/M drive would see as one.
/// Returns the path written, or an empty string.
QString installComNextToSource(const QString &comPath, const QString &sourcePath)
{
    const QFileInfo source(sourcePath);
    const QDir dir = source.absoluteDir();
    QString name = source.completeBaseName().toUpper() + QStringLiteral(".COM");
    for (const QString &existing : dir.entryList(QDir::Files)) {
        if (existing.compare(name, Qt::CaseInsensitive) == 0) {
            name = existing;
            break;
        }
    }
    const QString target = dir.filePath(name);
    QFile::remove(target);
    return QFile::copy(comPath, target) ? target : QString();
}

} // namespace

AssemblerResult SjasmplusAssembler::assembleFile(const QString& sourcePath, const QString& outputDirectory)
{
    AssemblerResult result;

    const QFileInfo sourceInfo(sourcePath);
    if (!sourceInfo.exists()) {
        result.diagnostics.push_back({0, 0, "Assembly source file does not exist."});
        return result;
    }

    QDir().mkpath(outputDirectory);

    const QString baseName = sourceInfo.completeBaseName();
    const QString outputPath = QDir(outputDirectory).filePath(baseName + ".com");
    const QString listingPath = QDir(outputDirectory).filePath(baseName + ".lst");
    const QString command = QString("%1 --syntax=abfw --nologo --msg=err --lst=%2 --raw=%3 %4 2>&1")
        .arg(shellQuote(QString::fromUtf8(kSjasmplusPath)))
        .arg(shellQuote(listingPath))
        .arg(shellQuote(outputPath))
        .arg(shellQuote(sourcePath));

    FILE* pipe = popen(command.toUtf8().constData(), "r");
    if (!pipe) {
        result.diagnostics.push_back({0, 0, "Failed to launch sjasmplus assembler."});
        return result;
    }

    QByteArray buffer;
    char readBuf[4096];
    while (std::fgets(readBuf, sizeof(readBuf), pipe)) {
        buffer.append(readBuf);
    }
    const int exitCode = pclose(pipe);

    const QString output = QString::fromUtf8(buffer);
    result.consoleOutput = output;

    const QStringList lines = output.split('\n', Qt::SkipEmptyParts);
    for (const QString& rawLine : lines) {
        if (rawLine.isEmpty()) {
            continue;
        }
        if (rawLine.contains("SjASMPlus") || rawLine.contains("Cross-Assembler")) {
            continue;
        }
        result.diagnostics.push_back(parseAssemblerDiagnostic(rawLine));
    }

    if (exitCode == 0 && QFileInfo::exists(outputPath)) {
        result.ok = true;
        result.outputPath = outputPath;
        result.listingPath = listingPath;
        return result;
    }

    if (result.diagnostics.empty()) {
        result.diagnostics.push_back({0, 0, "sjasmplus failed without diagnostic output."});
    }
    return result;
}

RunResult Z80CpmBackend::run(const RunRequest& request) const
{
    if (request.commandPrompt) {
        return runZ80ComProgram(request, QString(), nullptr);
    }

    const QString lowerPath = request.programPath.toLower();
    if (lowerPath.endsWith(".com")) {
        return runZ80ComProgram(request, request.programPath, nullptr);
    }

    if (lowerPath.endsWith(".asm") || lowerPath.endsWith(".z80") || lowerPath.endsWith(".s")) {
        const auto assemblyStart = std::chrono::high_resolution_clock::now();

        SjasmplusAssembler assembler;
        const QString sourceDir = QFileInfo(request.programPath).absolutePath();
        const QString buildDir = QDir(sourceDir).filePath(".opencomal-build");
        QString sourcePathForAssembly = request.programPath;
        std::optional<QTemporaryFile> tempSource;
        if (request.hasSourceText) {
            const QFileInfo sourceInfo(request.programPath);
            const QString suffix = sourceInfo.suffix().isEmpty() ? QString() : "." + sourceInfo.suffix();
            const QString tempTemplate = QDir(sourceInfo.absolutePath()).filePath(
                sourceInfo.completeBaseName() + ".XXXXXX" + suffix);
            tempSource.emplace(tempTemplate);
            if (!tempSource->open()) {
                RunResult result;
                result.ok = false;
                result.finished = false;
                result.assemblyAttempted = true;
                result.errorMessage = "Failed to create temporary assembly source file.";
                return result;
            }
            const QByteArray sourceBytes = request.sourceText.toUtf8();
            if (tempSource->write(sourceBytes) != sourceBytes.size() || !tempSource->flush()) {
                RunResult result;
                result.ok = false;
                result.finished = false;
                result.assemblyAttempted = true;
                result.errorMessage = "Failed to write temporary assembly source file.";
                return result;
            }
            sourcePathForAssembly = tempSource->fileName();
        }

        const QFileInfo originalSourceInfo(request.programPath);
        const QString desiredOutputPath = QDir(buildDir).filePath(originalSourceInfo.completeBaseName() + ".com");
        const QString desiredListingPath = QDir(buildDir).filePath(originalSourceInfo.completeBaseName() + ".lst");
        const AssemblerResult assembled = assembler.assembleFile(sourcePathForAssembly, buildDir);

        const auto assemblyEnd = std::chrono::high_resolution_clock::now();
        const double assemblyElapsed = std::chrono::duration<double>(assemblyEnd - assemblyStart).count();

        if (!assembled.ok) {
            RunResult result;
            result.ok = false;
            result.finished = false;
            result.assemblyAttempted = true;
            result.assemblyOk = false;
            result.assemblyElapsedSeconds = assemblyElapsed;
            result.assemblyConsoleOutput = assembled.consoleOutput;
            result.assemblyDiagnostics = assembled.diagnostics;
            if (!assembled.diagnostics.empty()) {
                result.errorMessage = assembled.diagnostics.front().message;
                result.errorLine = assembled.diagnostics.front().line;
            } else {
                result.errorMessage = "Assembly failed.";
            }
            return result;
        }

        QString finalOutputPath = assembled.outputPath;
        QString finalListingPath = assembled.listingPath;
        if (request.hasSourceText) {
            QFile::remove(desiredOutputPath);
            QFile::remove(desiredListingPath);
            if (finalOutputPath != desiredOutputPath && !QFile::rename(finalOutputPath, desiredOutputPath)) {
                RunResult result;
                result.ok = false;
                result.finished = false;
                result.assemblyAttempted = true;
                result.assemblyOk = false;
                result.assemblyElapsedSeconds = assemblyElapsed;
                result.assemblyConsoleOutput = assembled.consoleOutput;
                result.errorMessage = "Failed to move assembled .COM output into the build directory.";
                return result;
            }
            if (finalListingPath != desiredListingPath && !QFile::rename(finalListingPath, desiredListingPath)) {
                RunResult result;
                result.ok = false;
                result.finished = false;
                result.assemblyAttempted = true;
                result.assemblyOk = false;
                result.assemblyElapsedSeconds = assemblyElapsed;
                result.assemblyConsoleOutput = assembled.consoleOutput;
                result.errorMessage = "Failed to move assembly listing into the build directory.";
                return result;
            }
            finalOutputPath = desiredOutputPath;
            finalListingPath = desiredListingPath;
        }

        if (request.assembleOnly) {
            RunResult result;
            result.assemblyAttempted = true;
            result.assemblyOk = true;
            result.assemblyListingPath = finalListingPath;
            result.assemblyElapsedSeconds = assemblyElapsed;
            result.assemblyConsoleOutput = assembled.consoleOutput;
            result.assemblyDiagnostics = assembled.diagnostics;
            const QString comPath = installComNextToSource(finalOutputPath, request.programPath);
            if (comPath.isEmpty()) {
                result.ok = false;
                result.finished = false;
                result.errorMessage = "Could not write the .COM file next to the source.";
                return result;
            }
            result.assemblyOutputPath = comPath;
            return result;
        }

        const std::optional<Z80SourceMap> sourceMap = loadZ80SourceMap(
            finalListingPath, request.programPath, request.hasSourceText ? request.sourceText : QString());
        RunResult execResult = runZ80ComProgram(request, finalOutputPath, sourceMap ? &*sourceMap : nullptr);
        execResult.assemblyAttempted = true;
        execResult.assemblyOk = true;
        execResult.assemblyOutputPath = finalOutputPath;
        execResult.assemblyListingPath = finalListingPath;
        execResult.assemblyElapsedSeconds = assemblyElapsed;
        execResult.assemblyConsoleOutput = assembled.consoleOutput;
        return execResult;
    }

    RunResult result;
    result.ok = false;
    result.finished = false;
    result.errorMessage =
        "Z80 backend currently supports .COM execution and .asm/.z80/.s assembly via sjasmplus.";
    return result;
}

} // namespace comal::cpm
