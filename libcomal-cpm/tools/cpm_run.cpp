// cpm-run: run a CP/M-80 .COM program (or assemble and run a Z80 source
// file) from the command line, on the libcomal-cpm Z80/BDOS emulation.
//
//   cpm-run [options] [PROGRAM.COM [ARGUMENTS...]]
//
// The console is the terminal (raw, key by key), a pipe, or a string given
// with --input. See printUsage() for the options.

#include "comal_cpm_backend.h"

#include <QString>

#include <cctype>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <poll.h>
#include <termios.h>
#include <unistd.h>

using namespace comal::cpm;

namespace {

void printUsage(std::FILE* out)
{
    std::fputs(
        "Usage: cpm-run [options] [PROGRAM.COM [ARGUMENTS...]]\n"
        "Run a CP/M-80 program on the OpenCOMAL Z80/BDOS emulation.\n"
        "PROGRAM may also be Z80 source (.asm/.z80/.s), assembled with sjasmplus first.\n"
        "ARGUMENTS become the CP/M command tail and default FCBs, as at an A> prompt.\n"
        "Without PROGRAM, start the CP/M command prompt. EXIT leaves it, Ctrl-\\ kills cpm-run.\n"
        "\n"
        "Options:\n"
        "  -d, --drive DIR    host folder used as the CP/M drive (default: program's folder,\n"
        "                     or the current folder for the command prompt)\n"
        "  -i, --input TEXT   console input instead of the terminal; escapes \\r \\n \\t \\\\ \\xHH.\n"
        "                     Keys are offered when the program is idle at a prompt; the run\n"
        "                     ends when a program waits for input after TEXT is used up.\n"
        "  -m, --max N        stop after N Z80 instructions (default: no limit)\n"
        "  -t, --trace        log every BDOS and BIOS call to stderr\n"
        "  -3, --cpm3         report CP/M 3.1 instead of 2.2, for programs that require CP/M 3\n"
        "  -h, --help         show this help\n"
        "\n"
        "Exit status: 0 when the program ends normally, 1 on an emulation error, 2 on usage errors,\n"
        "3 when the program reports failure with a CP/M 3 return code (BDOS 108, FF00h-FFFEh).\n",
        out);
}

const char* bdosName(int fn)
{
    static const char* const names[] = {
        "system reset", "console input", "console output", "reader input", "punch output",
        "list output", "direct console I/O", "get I/O byte", "set I/O byte", "print string",
        "read console buffer", "console status", "version", "reset disk system", "select disk",
        "open file", "close file", "search first", "search next", "delete file",
        "read sequential", "write sequential", "make file", "rename file", "login vector",
        "current disk", "set DMA", "allocation vector", "write protect disk", "R/O vector",
        "set file attributes", "get DPB", "user code", "read random", "write random",
        "file size", "set random record", "reset drive", "", "", "write random zero fill",
    };
    if (fn >= 0 && fn < static_cast<int>(sizeof(names) / sizeof(names[0]))) {
        return names[fn];
    }
    switch (fn) {   // CP/M 3
    case 44: return "set multi-sector count (CP/M 3)";
    case 45: return "set error mode (CP/M 3)";
    case 46: return "disk free space (CP/M 3)";
    case 47: return "chain to program (CP/M 3)";
    case 48: return "flush buffers (CP/M 3)";
    case 49: return "system control block (CP/M 3)";
    case 50: return "direct BIOS call (CP/M 3)";
    case 59: return "load overlay (CP/M 3)";
    case 60: return "call RSX (CP/M 3)";
    case 99: return "truncate file (CP/M 3)";
    case 100: return "set directory label (CP/M 3)";
    case 101: return "directory label data (CP/M 3)";
    case 102: return "read file date stamps (CP/M 3)";
    case 104: return "set date and time (CP/M 3)";
    case 105: return "get date and time (CP/M 3)";
    case 108: return "program return code (CP/M 3)";
    case 109: return "console mode (CP/M 3)";
    case 110: return "output delimiter (CP/M 3)";
    case 111: return "print block (CP/M 3)";
    case 112: return "list block (CP/M 3)";
    case 152: return "parse filename (CP/M 3)";
    default: break;
    }
    if (fn == 248) {
        return "uptime ms (RunCPM)";
    }
    return "";
}

const char* biosName(int fn)
{
    static const char* const names[] = {
        "BOOT", "WBOOT", "CONST", "CONIN", "CONOUT", "LIST", "PUNCH", "READER", "HOME",
        "SELDSK", "SETTRK", "SETSEC", "SETDMA", "READ", "WRITE", "LISTST", "SECTRAN",
        // CP/M 3
        "CONOST", "AUXIST", "AUXOST", "DEVTBL", "DEVINI", "DRVTBL", "MULTIO", "FLUSH",
        "MOVE", "TIME", "SELMEM", "SETBNK", "XMOVE", "USERF", "RESERV1", "RESERV2",
    };
    return fn >= 0 && fn < static_cast<int>(sizeof(names) / sizeof(names[0])) ? names[fn] : "";
}

/// Turns host line endings into CP/M's: LF alone becomes CR, LF after CR is dropped.
class LineEndingFilter {
public:
    std::optional<std::uint8_t> filter(std::uint8_t ch)
    {
        const bool afterCr = lastWasCr_;
        lastWasCr_ = ch == '\r';
        if (ch == '\n') {
            if (afterCr) {
                return std::nullopt;
            }
            return static_cast<std::uint8_t>('\r');
        }
        return ch;
    }

private:
    bool lastWasCr_{false};
};

/// --input text, "typed" at a human pace. Many programs poll the keyboard
/// while printing (to catch ^C/Escape) and would swallow type-ahead, so a
/// key only shows as waiting once the program has polled several times
/// without printing anything, i.e. it is idle at a prompt. A blocking
/// read always gets the next key.
class StringConsole final : public IConsoleInput {
public:
    explicit StringConsole(std::string text)
    {
        LineEndingFilter filter;
        for (unsigned char ch : text) {
            if (const auto out = filter.filter(ch)) {
                text_.push_back(static_cast<char>(*out));
            }
        }
    }

    void noteOutput() { idlePolls_ = 0; }

    bool keyAvailable() override
    {
        if (pos_ >= text_.size()) {
            return false;
        }
        return ++idlePolls_ > kIdlePollsBeforeKey;
    }

    std::optional<std::uint8_t> readKey() override
    {
        idlePolls_ = 0;
        if (pos_ >= text_.size()) {
            return std::nullopt;
        }
        return static_cast<std::uint8_t>(text_[pos_++]);
    }

private:
    static constexpr int kIdlePollsBeforeKey = 16;
    std::string text_;
    std::size_t pos_{0};
    int idlePolls_{0};
};

/// Standard input: a terminal in raw mode, or a pipe/file.
class StdinConsole final : public IConsoleInput {
public:
    bool keyAvailable() override
    {
        if (pending_) {
            return true;
        }
        if (eof_) {
            return false;
        }
        // A key counts as waiting only if it survives line-ending filtering.
        while (pollStdin(0)) {
            const std::optional<std::uint8_t> raw = readRaw();
            if (!raw) {
                return false;
            }
            pending_ = filter_.filter(*raw);
            if (pending_) {
                return true;
            }
        }
        return false;
    }

    std::optional<std::uint8_t> readKey() override
    {
        if (pending_) {
            return std::exchange(pending_, std::nullopt);
        }
        while (!eof_) {
            const std::optional<std::uint8_t> raw = readRaw();
            if (!raw) {
                break;
            }
            if (const auto ch = filter_.filter(*raw)) {
                return ch;
            }
        }
        return std::nullopt;
    }

private:
    static bool pollStdin(int timeoutMs)
    {
        pollfd pfd{STDIN_FILENO, POLLIN, 0};
        return ::poll(&pfd, 1, timeoutMs) > 0;
    }

    std::optional<std::uint8_t> readRaw()
    {
        unsigned char ch = 0;
        for (;;) {
            const ssize_t n = ::read(STDIN_FILENO, &ch, 1);
            if (n == 1) {
                return ch;
            }
            if (n < 0 && errno == EINTR) {
                continue;
            }
            eof_ = true;
            return std::nullopt;
        }
    }

    LineEndingFilter filter_;
    std::optional<std::uint8_t> pending_;
    bool eof_{false};
};

termios gSavedTermios{};
bool gTermiosSaved = false;

void restoreTerminal()
{
    if (gTermiosSaved) {
        ::tcsetattr(STDIN_FILENO, TCSAFLUSH, &gSavedTermios);
        gTermiosSaved = false;
    }
}

void onSignal(int sig)
{
    restoreTerminal();
    if (sig == SIGQUIT) {
        _exit(128 + sig);   // no core dump for a deliberate kill
    }
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}

/// Key-by-key input without local echo: the BDOS echoes, as on CP/M.
/// Ctrl-C still interrupts cpm-run itself, except at the command prompt,
/// where Ctrl-C and Ctrl-Z belong to CP/M and Ctrl-\\ kills cpm-run.
void enterRawTerminal(bool commandPrompt)
{
    if (!::isatty(STDIN_FILENO) || ::tcgetattr(STDIN_FILENO, &gSavedTermios) != 0) {
        return;
    }
    gTermiosSaved = true;
    std::atexit(restoreTerminal);
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    std::signal(SIGHUP, onSignal);
    std::signal(SIGQUIT, onSignal);

    termios raw = gSavedTermios;
    raw.c_lflag &= static_cast<tcflag_t>(~(ICANON | ECHO));
    raw.c_iflag &= static_cast<tcflag_t>(~(ICRNL | INLCR | IXON));
    raw.c_oflag &= static_cast<tcflag_t>(~OPOST);   // CP/M programs send CR LF themselves
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    if (commandPrompt) {
        raw.c_cc[VINTR] = _POSIX_VDISABLE;
        raw.c_cc[VSUSP] = _POSIX_VDISABLE;
    }
    ::tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
}

std::string unescape(const char* text)
{
    std::string out;
    for (const char* p = text; *p; ++p) {
        if (*p != '\\' || !p[1]) {
            out.push_back(*p);
            continue;
        }
        ++p;
        switch (*p) {
        case 'r': out.push_back('\r'); break;
        case 'n': out.push_back('\n'); break;
        case 't': out.push_back('\t'); break;
        case 'e': out.push_back('\x1b'); break;
        case 'x':
            if (std::isxdigit(static_cast<unsigned char>(p[1])) && std::isxdigit(static_cast<unsigned char>(p[2]))) {
                const char hex[3] = {p[1], p[2], 0};
                out.push_back(static_cast<char>(std::strtol(hex, nullptr, 16)));
                p += 2;
            } else {
                out.push_back('x');
            }
            break;
        default: out.push_back(*p); break;
        }
    }
    return out;
}

} // namespace

int main(int argc, char** argv)
{
    QString driveDir;
    std::optional<std::string> inputText;
    std::size_t maxInstructions = 0;
    bool trace = false;
    bool cpm3 = false;

    int argi = 1;
    for (; argi < argc; ++argi) {
        const std::string arg = argv[argi];
        const auto needValue = [&](const char* option) -> const char* {
            if (argi + 1 >= argc) {
                std::fprintf(stderr, "cpm-run: %s needs a value\n", option);
                std::exit(2);
            }
            return argv[++argi];
        };
        if (arg == "-h" || arg == "--help") {
            printUsage(stdout);
            return 0;
        } else if (arg == "-d" || arg == "--drive") {
            driveDir = QString::fromLocal8Bit(needValue("--drive"));
        } else if (arg == "-i" || arg == "--input") {
            inputText = unescape(needValue("--input"));
        } else if (arg == "-m" || arg == "--max") {
            char* end = nullptr;
            const char* value = needValue("--max");
            maxInstructions = std::strtoull(value, &end, 10);
            if (!end || *end) {
                std::fprintf(stderr, "cpm-run: --max needs a number, got '%s'\n", value);
                return 2;
            }
        } else if (arg == "-t" || arg == "--trace") {
            trace = true;
        } else if (arg == "-3" || arg == "--cpm3") {
            cpm3 = true;
        } else if (arg == "--") {
            ++argi;
            break;
        } else if (!arg.empty() && arg[0] == '-') {
            std::fprintf(stderr, "cpm-run: unknown option %s\n", arg.c_str());
            printUsage(stderr);
            return 2;
        } else {
            break;
        }
    }
    const bool commandPrompt = argi >= argc;
    const QString programPath = commandPrompt ? QString() : QString::fromLocal8Bit(argv[argi++]);
    QString commandTail;
    for (; argi < argc; ++argi) {
        if (!commandTail.isEmpty()) {
            commandTail += ' ';
        }
        commandTail += QString::fromLocal8Bit(argv[argi]);
    }

    StringConsole stringConsole(inputText.value_or(std::string()));
    StdinConsole stdinConsole;

    RunRequest request;
    request.commandPrompt = commandPrompt;
    request.programPath = programPath;
    request.commandTail = commandTail;
    request.hostDirectory = driveDir;
    request.maxInstructions = maxInstructions;
    request.cpmVersion = cpm3 ? 0x31 : 0x22;
    request.consoleInputSource = inputText ? static_cast<IConsoleInput*>(&stringConsole) : &stdinConsole;
    request.consoleOutputSink = [&stringConsole](const std::string& text) {
        stringConsole.noteOutput();
        std::fwrite(text.data(), 1, text.size(), stdout);
        std::fflush(stdout);
    };
    if (trace) {
        request.bdosTrace = [](const BdosTraceEvent& ev) {
            std::fprintf(stderr, "\n[bdos %3d %-24s DE=%04X from %04X -> HL=%04X%s%s%s]\n",
                         ev.function, bdosName(ev.function), ev.de, ev.callerAddress, ev.result,
                         ev.supported ? "" : "  UNSUPPORTED", ev.detail.empty() ? "" : "  ",
                         ev.detail.c_str());
        };
        request.biosTrace = [](const BiosTraceEvent& ev) {
            std::fprintf(stderr, "\n[bios %3d %-24s BC=%04X from %04X -> A=%02X HL=%04X]\n",
                         ev.function, biosName(ev.function), ev.bc, ev.callerAddress, ev.a, ev.hl);
        };
    }

    if (!inputText) {
        enterRawTerminal(commandPrompt);
    }
    const RunResult result = Z80CpmBackend().run(request);
    restoreTerminal();
    if (commandPrompt) {
        std::printf("\n");   // the CCP leaves the cursor after the last command
    }

    if (result.assemblyAttempted && !result.assemblyOk) {
        std::fprintf(stderr, "cpm-run: assembly failed\n%s\n", result.assemblyConsoleOutput.toLocal8Bit().constData());
    }
    if (!result.ok) {
        std::fprintf(stderr, "\ncpm-run: %s\n", result.errorMessage.toLocal8Bit().constData());
    }
    if (trace || !result.ok) {
        std::fprintf(stderr, "cpm-run: ended by %s after %zu instructions\n",
                     result.exitDescription.toLocal8Bit().constData(), result.instructionCount);
    }
    if (!result.ok) {
        return 1;
    }
    if (result.programReturnCode >= 0xFF00 && result.programReturnCode != 0xFFFF) {
        if (trace) {
            std::fprintf(stderr, "cpm-run: program return code %04Xh\n", result.programReturnCode);
        }
        return 3;
    }
    return 0;
}
