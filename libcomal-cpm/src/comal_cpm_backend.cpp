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
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <unordered_map>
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

enum class Z80ExitReason {
    Running,
    Halt,
    WarmBoot,
    BdosTerminate,
    UnsupportedBdos,
    InstructionLimit,
    InputExhausted,
    InternalError,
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

struct Z80Machine {
    struct OpenFileState {
        std::vector<std::uint8_t> data;
        std::size_t nextRecord{0};
    };

    std::array<std::uint8_t, Z80ComImage::kMemorySize> memory{};
    Z80* cpu{nullptr};
    Z80ExitReason exitReason{Z80ExitReason::Running};
    std::uint8_t unsupportedBdosFunction{0};
    std::string internalError;
    std::string consoleOutput;
    IConsoleInput* consoleInput{nullptr};
    std::function<void(const std::string&)> consoleOutputSink;
    std::function<void(const BdosTraceEvent&)> bdosTrace;
    int consoleColumn{0};
    std::filesystem::path hostBaseDir;
    std::unordered_map<std::uint16_t, OpenFileState> openFiles;
    std::uint16_t dmaAddress{Z80ComImage::kDefaultDmaAddress};
    std::uint8_t currentDrive{0};
    std::chrono::steady_clock::time_point startTime{std::chrono::steady_clock::now()};
};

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
    return machine.consoleInput && machine.consoleInput->keyAvailable();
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

std::string trimRightSpaces(const std::string& s)
{
    std::size_t end = s.size();
    while (end > 0 && s[end - 1] == ' ') {
        --end;
    }
    return s.substr(0, end);
}

std::string parseFcbFileName(const Z80Machine& machine, std::uint16_t fcbAddr)
{
    std::string name;
    name.reserve(12);

    for (std::size_t i = 1; i <= 8; ++i) {
        char ch = static_cast<char>(machine.memory[(fcbAddr + i) & 0xFFFFu] & 0x7F);
        if (ch >= 'a' && ch <= 'z') {
            ch = static_cast<char>(ch - ('a' - 'A'));
        }
        name.push_back(ch);
    }

    std::string ext;
    ext.reserve(3);
    for (std::size_t i = 9; i <= 11; ++i) {
        char ch = static_cast<char>(machine.memory[(fcbAddr + i) & 0xFFFFu] & 0x7F);
        if (ch >= 'a' && ch <= 'z') {
            ch = static_cast<char>(ch - ('a' - 'A'));
        }
        ext.push_back(ch);
    }

    name = trimRightSpaces(name);
    ext = trimRightSpaces(ext);
    // An uninitialised FCB (NUL bytes), wildcards or path separators must
    // never reach the host file system.
    const auto validChars = [](const std::string& part) {
        return std::all_of(part.begin(), part.end(), [](char ch) {
            return ch > ' ' && ch != '?' && ch != '*' && ch != '/' && ch != '\\' && ch != '.' && ch != 0x7F;
        });
    };
    if (name.empty() || !validChars(name) || !validChars(ext)) {
        return std::string();
    }
    if (!ext.empty()) {
        return name + "." + ext;
    }
    return name;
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

bool openFcbFile(Z80Machine& machine, std::uint16_t fcbAddr)
{
    const std::string fileName = parseFcbFileName(machine, fcbAddr);
    if (fileName.empty()) {
        return false;
    }

    const std::optional<std::filesystem::path> filePath = resolveHostFile(machine.hostBaseDir, fileName);
    if (!filePath) {
        return false;
    }
    std::ifstream input(*filePath, std::ios::binary);
    if (!input) {
        return false;
    }

    Z80Machine::OpenFileState state;
    state.data.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    state.nextRecord = machine.memory[(fcbAddr + 32) & 0xFFFFu];
    machine.openFiles[fcbAddr] = std::move(state);
    return true;
}

bool closeFcbFile(Z80Machine& machine, std::uint16_t fcbAddr)
{
    return machine.openFiles.erase(fcbAddr) > 0;
}

std::uint8_t sequentialReadFcbFile(Z80Machine& machine, std::uint16_t fcbAddr)
{
    auto it = machine.openFiles.find(fcbAddr);
    if (it == machine.openFiles.end()) {
        return 0xFF;
    }

    constexpr std::size_t kRecordSize = 128;
    const std::size_t offset = it->second.nextRecord * kRecordSize;
    if (offset >= it->second.data.size()) {
        return 0x01;
    }

    for (std::size_t i = 0; i < kRecordSize; ++i) {
        machine.memory[(machine.dmaAddress + static_cast<std::uint16_t>(i)) & 0xFFFFu] = 0x1A;
    }
    const std::size_t available = std::min(kRecordSize, it->second.data.size() - offset);
    for (std::size_t i = 0; i < available; ++i) {
        machine.memory[(machine.dmaAddress + static_cast<std::uint16_t>(i)) & 0xFFFFu] =
            it->second.data[offset + i];
    }

    ++it->second.nextRecord;
    machine.memory[(fcbAddr + 32) & 0xFFFFu] = static_cast<std::uint8_t>(it->second.nextRecord & 0xFFu);
    return 0x00;
}

struct BdosOutcome {
    /// Set when the function returns a value: 8-bit results go to A and L
    /// (H = B = 0), 16-bit results to HL (A = L, B = H), as in CP/M 2.2.
    std::optional<std::uint16_t> result;
    bool wordResult{false};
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
            stopMachine(machine, Z80ExitReason::WarmBoot);
            break;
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

BdosOutcome handleBdos(Z80Machine& machine, std::uint8_t functionId)
{
    Z80& cpu = *machine.cpu;
    const std::uint16_t de = Z80_DE(cpu);
    const std::uint8_t e = Z80_E(cpu);
    BdosOutcome outcome;

    switch (functionId) {
    case 0:   // system reset
        stopMachine(machine, Z80ExitReason::BdosTerminate);
        break;
    case 1: { // console input with echo
        const std::optional<std::uint8_t> key = readConsoleKey(machine);
        if (key) {
            echoInputChar(machine, *key);
            outcome.result = *key;
        }
        break;
    }
    case 2:   // console output
        bdosConsoleOut(machine, e);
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
    case 9: { // print string terminated by '$'
        std::uint16_t addr = de;
        for (std::size_t i = 0; i < Z80ComImage::kMemorySize && machine.memory[addr] != '$'; ++i) {
            bdosConsoleOut(machine, machine.memory[addr]);
            addr = static_cast<std::uint16_t>(addr + 1);
        }
        break;
    }
    case 10:  // read console buffer
        bdosReadConsoleBuffer(machine, de);
        break;
    case 11:  // console status
        outcome.result = consoleKeyAvailable(machine) ? 0xFF : 0x00;
        break;
    case 12:  // version: CP/M 2.2
        outcome.result = 0x0022;
        outcome.wordResult = true;
        break;
    case 15:
        outcome.result = openFcbFile(machine, de) ? 0x00 : 0xFF;
        break;
    case 16:
        outcome.result = closeFcbFile(machine, de) ? 0x00 : 0xFF;
        break;
    case 20:
        outcome.result = sequentialReadFcbFile(machine, de);
        break;
    case 25:
        outcome.result = machine.currentDrive;
        break;
    case 26:
        machine.dmaAddress = de;
        break;
    case 45:  // CP/M 3 "set BDOS error mode": errors are always returned, nothing to do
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

    if (outcome.result) {
        const std::uint16_t value = *outcome.result;
        if (outcome.wordResult) {
            Z80_HL(cpu) = value;
            Z80_A(cpu) = static_cast<std::uint8_t>(value & 0xFFu);
            Z80_B(cpu) = static_cast<std::uint8_t>(value >> 8);
        } else {
            Z80_A(cpu) = static_cast<std::uint8_t>(value & 0xFFu);
            Z80_L(cpu) = Z80_A(cpu);
            Z80_H(cpu) = 0;
            Z80_B(cpu) = 0;
        }
    }

    if (machine.bdosTrace) {
        try {
            machine.bdosTrace(BdosTraceEvent{functionId, de, caller, Z80_HL(cpu), outcome.supported});
        } catch (...) {
        }
    }
}

std::uint8_t z80FetchOpcode(void* context, zuint16 address)
{
    auto* machine = static_cast<Z80Machine*>(context);
    if (!machine) {
        return Z80_NOP;
    }

    if (address == Z80ComImage::kWarmBootAddress) {
        stopMachine(*machine, Z80ExitReason::WarmBoot);
        return Z80_NOP;
    }

    if (address == Z80ComImage::kBdosEntryAddress && machine->cpu) {
        dispatchBdos(*machine);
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
        return QStringLiteral("warm boot (jump to 0000h)");
    case Z80ExitReason::BdosTerminate:
        return QStringLiteral("BDOS function 0");
    case Z80ExitReason::UnsupportedBdos:
        return QStringLiteral("unsupported BDOS function %1").arg(machine.unsupportedBdosFunction);
    case Z80ExitReason::InstructionLimit:
        return QStringLiteral("instruction limit");
    case Z80ExitReason::InputExhausted:
        return QStringLiteral("console input ended");
    case Z80ExitReason::InternalError:
        return QStringLiteral("internal error");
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
    if (!loadZ80ComImage(programPath.toStdString(), image, error)) {
        result.ok = false;
        result.finished = false;
        result.errorMessage = QString::fromStdString(error);
        return result;
    }

    BufferedConsoleInput bufferedInput(request.consoleInput.toStdString(), request.consoleInputProvider);

    Z80Machine machine;
    machine.memory = image.memory;
    machine.consoleInput = request.consoleInputSource ? request.consoleInputSource : &bufferedInput;
    machine.consoleOutputSink = request.consoleOutputSink;
    machine.bdosTrace = request.bdosTrace;
    if (!request.hostDirectory.trimmed().isEmpty()) {
        machine.hostBaseDir = std::filesystem::path(request.hostDirectory.toStdString());
    } else {
        machine.hostBaseDir = std::filesystem::path(programPath.toStdString()).parent_path();
    }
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
