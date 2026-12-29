#include "z80_backend.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#ifndef OPENCOMAL_SOURCE_DIR
#error OPENCOMAL_SOURCE_DIR must be defined for test fixtures.
#endif

namespace {

int gPassed = 0;
int gFailed = 0;

#define TEST(name) do { std::cout << "  " #name "... "; std::cout.flush(); } while (0)
#define PASS() do { std::cout << "OK\n"; ++gPassed; } while (0)
#define FAIL(msg) do { std::cout << "FAIL: " << (msg) << "\n"; ++gFailed; } while (0)
#define ASSERT_TRUE(cond, msg) do { if (!(cond)) { FAIL(msg); return; } } while (0)

bool writeComFile(const std::filesystem::path& path, const std::vector<unsigned char>& bytes)
{
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        return false;
    }
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(out);
}

bool writeTextFile(const std::filesystem::path& path, const std::string& text)
{
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        return false;
    }
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(out);
}

class BreakpointCaptureControl final : public IBackendExecutionControl {
public:
    explicit BreakpointCaptureControl(int breakpointLine)
        : breakpointLine_(breakpointLine)
    {
    }

    bool stopRequested() const override
    {
        return false;
    }

    bool shouldPause(std::uint16_t, int sourceLine) override
    {
        return !paused_ && sourceLine == breakpointLine_;
    }

    void waitUntilResumed(std::uint16_t, int sourceLine, const Z80DebugSnapshot& snapshot) override
    {
        paused_ = true;
        pausedLine_ = sourceLine;
        snapshot_ = snapshot;
    }

    int pausedLine() const
    {
        return pausedLine_;
    }

    const Z80DebugSnapshot& snapshot() const
    {
        return snapshot_;
    }

private:
    int breakpointLine_{0};
    bool paused_{false};
    int pausedLine_{0};
    Z80DebugSnapshot snapshot_;
};

class StepCaptureControl final : public IBackendExecutionControl {
public:
    explicit StepCaptureControl(std::size_t maxPauses)
        : maxPauses_(maxPauses)
    {
    }

    bool stopRequested() const override
    {
        return false;
    }

    bool shouldPause(std::uint16_t, int sourceLine) override
    {
        if (pauseCount_ >= maxPauses_) {
            return false;
        }
        if (allowOneInstruction_) {
            allowOneInstruction_ = false;
            return false;
        }
        return sourceLine > 0;
    }

    void waitUntilResumed(std::uint16_t, int sourceLine, const Z80DebugSnapshot&) override
    {
        pausedLines_.push_back(sourceLine);
        ++pauseCount_;
        allowOneInstruction_ = true;
    }

    const std::vector<int>& pausedLines() const
    {
        return pausedLines_;
    }

private:
    std::size_t maxPauses_{0};
    std::size_t pauseCount_{0};
    bool allowOneInstruction_{false};
    std::vector<int> pausedLines_;
};

void test_assemble_source_and_run(const std::filesystem::path& dir)
{
    TEST(assemble_source_and_run);

    const std::filesystem::path fixturePath =
        std::filesystem::path(OPENCOMAL_SOURCE_DIR) / "tests" / "assembly" / "hello_loop.asm";
    ASSERT_TRUE(std::filesystem::exists(fixturePath), "repository assembly fixture is missing");

    const std::filesystem::path asmPath = dir / "hello_loop.asm";
    std::error_code copyEc;
    std::filesystem::copy_file(fixturePath, asmPath, std::filesystem::copy_options::overwrite_existing, copyEc);
    ASSERT_TRUE(!copyEc, "failed to copy hello_loop.asm fixture into temp directory");

    Z80Backend backend;
    BackendRunContext ctx;
    ctx.programPath = QString::fromStdString(asmPath.string());

    const BackendRunResult result = backend.run(ctx);
    ASSERT_TRUE(result.ok, "assembly-backed run failed unexpectedly");

    const std::filesystem::path comPath = dir / ".opencomal-build" / "hello_loop.com";
    ASSERT_TRUE(std::filesystem::exists(comPath), "expected assembled .COM output was not created");

    const std::string output = result.z80RuntimeOutput.toStdString();
    ASSERT_TRUE(output.find("HelloHelloHelloHello") != std::string::npos,
                "expected Hello output from assembled source not found");

    PASS();
}

void test_assemble_only_writes_com_next_to_source(const std::filesystem::path& base)
{
    TEST(assemble_only_writes_com_next_to_source);

    const std::filesystem::path dir = base / "assemble-only";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    const std::filesystem::path fixturePath =
        std::filesystem::path(OPENCOMAL_SOURCE_DIR) / "tests" / "assembly" / "hello_loop.asm";
    const std::filesystem::path asmPath = dir / "hello_loop.asm";
    std::filesystem::copy_file(fixturePath, asmPath, std::filesystem::copy_options::overwrite_existing, ec);
    ASSERT_TRUE(!ec, "failed to copy hello_loop.asm fixture into temp directory");

    Z80Backend backend;
    BackendRunContext ctx;
    ctx.programPath = QString::fromStdString(asmPath.string());
    ctx.assembleOnly = true;

    BackendRunResult result = backend.run(ctx);
    ASSERT_TRUE(result.ok, "assemble-only run failed");
    ASSERT_TRUE(result.z80RuntimeOutput.isEmpty(), "assemble-only must not run the program");
    const std::filesystem::path comPath = dir / "HELLO_LOOP.COM";
    ASSERT_TRUE(std::filesystem::exists(comPath), "HELLO_LOOP.COM was not written next to the source");
    ASSERT_TRUE(result.assemblyOutputPath == QString::fromStdString(comPath.string()),
                "assemblyOutputPath does not name the installed .COM");

    // An existing file whose name differs only in case is replaced, not duplicated.
    std::filesystem::remove(comPath, ec);
    const std::filesystem::path lower = dir / "hello_loop.com";
    { std::ofstream(lower) << "old"; }
    result = backend.run(ctx);
    ASSERT_TRUE(result.ok, "second assemble-only run failed");
    ASSERT_TRUE(!std::filesystem::exists(comPath), "a second, upper-case .COM was created");
    ASSERT_TRUE(std::filesystem::file_size(lower) > 3, "the existing .com was not overwritten");

    PASS();
}

void test_hello_prints_four_times(const std::filesystem::path& dir)
{
    TEST(hello_prints_four_times);

    const std::filesystem::path comPath = dir / "hello4.com";
    const std::vector<unsigned char> program = {
        0x06, 0x04,             // LD B,4
        0x0E, 0x09,             // LD C,9 (print string)
        0x11, 0x12, 0x01,       // LD DE,0x0112
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x10, 0xF6,             // DJNZ 0x0102
        0x0E, 0x00,             // LD C,0 (terminate)
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x76,                   // HALT
        'H', 'e', 'l', 'l', 'o', '$'
    };

    ASSERT_TRUE(writeComFile(comPath, program), "failed to write hello4.com test fixture");

    Z80Backend backend;
    BackendRunContext ctx;
    ctx.programPath = QString::fromStdString(comPath.string());

    const BackendRunResult result = backend.run(ctx);
    ASSERT_TRUE(result.ok, "backend run failed unexpectedly");
    const std::string output = result.z80RuntimeOutput.toStdString();
    ASSERT_TRUE(output.find("HelloHelloHelloHello") != std::string::npos,
                "expected repeated Hello output not found");

    PASS();
}

void test_load_checked_in_com_and_execute()
{
    TEST(load_checked_in_com_and_execute);

    const std::filesystem::path comPath =
        std::filesystem::path(OPENCOMAL_SOURCE_DIR) / "tests" / "assembly" / "demo.com";
    ASSERT_TRUE(std::filesystem::exists(comPath), "repository .COM fixture is missing");

    Z80Backend backend;
    BackendRunContext ctx;
    ctx.programPath = QString::fromStdString(comPath.string());

    const BackendRunResult result = backend.run(ctx);
    ASSERT_TRUE(result.ok, "raw .COM execution failed unexpectedly");
    ASSERT_TRUE(!result.assemblyAttempted, "raw .COM execution should not invoke the assembler");
    ASSERT_TRUE(result.z80RuntimeOutput.toStdString().find("HELLO F") != std::string::npos,
                "expected output from checked-in .COM fixture not found");

    PASS();
}

void test_bdos_console_read_uses_input_provider(const std::filesystem::path& dir)
{
    TEST(bdos_console_read_uses_input_provider);

    const std::filesystem::path comPath = dir / "console_read.com";
    const std::vector<unsigned char> program = {
        0x0E, 0x01,             // LD C,1 (console input with echo)
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x0E, 0x00,             // LD C,0 (terminate)
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x76                    // HALT
    };
    ASSERT_TRUE(writeComFile(comPath, program), "failed to write console_read.com test fixture");

    Z80Backend backend;
    BackendRunContext ctx;
    ctx.programPath = QString::fromStdString(comPath.string());
    ctx.z80InputProvider = [] { return std::string("Q\r"); };

    const BackendRunResult result = backend.run(ctx);
    ASSERT_TRUE(result.ok, "backend console-read run failed unexpectedly");
    ASSERT_TRUE(result.z80RuntimeOutput.toStdString().find("Q") != std::string::npos,
                "expected provider input to be echoed by BDOS function 1");

    PASS();
}

void test_assembly_breakpoint_hits_source_line(const std::filesystem::path& dir)
{
    TEST(assembly_breakpoint_hits_source_line);

    const std::filesystem::path fixturePath =
        std::filesystem::path(OPENCOMAL_SOURCE_DIR) / "tests" / "assembly" / "hello_loop.asm";
    ASSERT_TRUE(std::filesystem::exists(fixturePath), "repository assembly fixture is missing");

    const std::filesystem::path asmPath = dir / "hello_loop_breakpoint.asm";
    std::error_code copyEc;
    std::filesystem::copy_file(fixturePath, asmPath, std::filesystem::copy_options::overwrite_existing, copyEc);
    ASSERT_TRUE(!copyEc, "failed to copy hello_loop.asm fixture into temp directory");

    BreakpointCaptureControl control(/* ld c,9 */ 7);

    Z80Backend backend;
    BackendRunContext ctx;
    ctx.programPath = QString::fromStdString(asmPath.string());
    ctx.executionControl = &control;

    const BackendRunResult result = backend.run(ctx);
    ASSERT_TRUE(result.ok, "assembly-backed breakpoint run failed unexpectedly");
    ASSERT_TRUE(control.pausedLine() == 7, "expected breakpoint pause on source line 7");
    ASSERT_TRUE(!control.snapshot().registers.empty(), "expected register snapshot on breakpoint pause");
    ASSERT_TRUE(!control.snapshot().flags.empty(), "expected flag snapshot on breakpoint pause");
    ASSERT_TRUE(control.snapshot().memory.size() == 0x40, "expected 64-byte memory window on breakpoint pause");
    ASSERT_TRUE(!control.snapshot().disassembly.empty(), "expected disassembly snapshot on breakpoint pause");

    PASS();
}

void test_assembly_prefers_editor_buffer_over_disk_file(const std::filesystem::path& dir)
{
    TEST(assembly_prefers_editor_buffer_over_disk_file);

    const std::filesystem::path fixturePath =
        std::filesystem::path(OPENCOMAL_SOURCE_DIR) / "tests" / "assembly" / "hello_loop.asm";
    ASSERT_TRUE(std::filesystem::exists(fixturePath), "repository assembly fixture is missing");

    const std::filesystem::path asmPath = dir / "buffer_vs_disk.asm";
    std::error_code copyEc;
    std::filesystem::copy_file(fixturePath, asmPath, std::filesystem::copy_options::overwrite_existing, copyEc);
    ASSERT_TRUE(!copyEc, "failed to copy hello_loop.asm fixture into temp directory");

    Z80Backend backend;
    BackendRunContext ctx;
    ctx.programPath = QString::fromStdString(asmPath.string());
    ctx.hasSourceText = true;
    ctx.source = R"(    ORG $0100

start:
    ld b,1

loop:
    ld c,9
    ld de,msg
    call 5
    djnz loop

    ld c,0
    call 5
    halt

msg:
    db "Edited", '$'
)";

    const BackendRunResult result = backend.run(ctx);
    ASSERT_TRUE(result.ok,
                std::string("assembly-backed run using editor buffer failed unexpectedly: ") +
                    result.errorMessage.toStdString() + "\n" +
                    result.assemblyConsoleOutput.toStdString());

    const std::string output = result.z80RuntimeOutput.toStdString();
    ASSERT_TRUE(output.find("Edited") != std::string::npos,
                "expected assembly to use the editor buffer, not the on-disk file");
    ASSERT_TRUE(output.find("HelloHelloHelloHello") == std::string::npos,
                "unexpected on-disk assembly output was used");

    PASS();
}

void test_assembly_single_step_reports_instruction_lines(const std::filesystem::path& dir)
{
    TEST(assembly_single_step_reports_instruction_lines);

    const std::filesystem::path fixturePath =
        std::filesystem::path(OPENCOMAL_SOURCE_DIR) / "tests" / "assembly" / "hello_loop.asm";
    ASSERT_TRUE(std::filesystem::exists(fixturePath), "repository assembly fixture is missing");

    const std::filesystem::path asmPath = dir / "hello_loop_step.asm";
    std::error_code copyEc;
    std::filesystem::copy_file(fixturePath, asmPath, std::filesystem::copy_options::overwrite_existing, copyEc);
    ASSERT_TRUE(!copyEc, "failed to copy hello_loop.asm fixture into temp directory");

    StepCaptureControl control(3);

    Z80Backend backend;
    BackendRunContext ctx;
    ctx.programPath = QString::fromStdString(asmPath.string());
    ctx.executionControl = &control;

    const BackendRunResult result = backend.run(ctx);
    ASSERT_TRUE(result.ok, "assembly-backed single-step run failed unexpectedly");
    const std::vector<int> expectedLines{4, 7, 8};
    ASSERT_TRUE(control.pausedLines() == expectedLines,
                "expected first three stepped instruction lines to be 4, 7, 8");

    PASS();
}

void test_console_input_echo_roundtrip(const std::filesystem::path& dir)
{
    TEST(console_input_echo_roundtrip);

    const std::filesystem::path comPath = dir / "echo_input.com";
    const std::vector<unsigned char> program = {
        0x0E, 0x01,             // LD C,1 (console input with echo)
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x5F,                   // LD E,A
        0x0E, 0x02,             // LD C,2 (console char out)
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x0E, 0x00,             // LD C,0 (terminate)
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x76                    // HALT
    };

    ASSERT_TRUE(writeComFile(comPath, program), "failed to write echo_input.com test fixture");

    Z80Backend backend;
    BackendRunContext ctx;
    ctx.programPath = QString::fromStdString(comPath.string());
    ctx.directCommand = "Z";

    const BackendRunResult result = backend.run(ctx);
    ASSERT_TRUE(result.ok, "backend run failed unexpectedly");
    const std::string output = result.z80RuntimeOutput.toStdString();
    ASSERT_TRUE(output.find("ZZ") != std::string::npos,
                "expected echoed input output (ZZ) not found");

    PASS();
}

void test_bdos_file_and_misc_functions(const std::filesystem::path& dir)
{
    TEST(bdos_file_and_misc_functions);

    const std::filesystem::path dataPath = dir / "DATA.TXT";
    ASSERT_TRUE(writeTextFile(dataPath, "Hello"), "failed to write DATA.TXT fixture");

    const std::filesystem::path comPath = dir / "bdos_file_ops.com";
    std::vector<unsigned char> program = {
        0x11, 0x80, 0x01,       // LD DE,0x0180 (DMA buffer)
        0x0E, 0x1A,             // LD C,26 (set DMA)
        0xCD, 0x05, 0x00,       // CALL 0005h

        0x11, 0xA0, 0x01,       // LD DE,0x01A0 (FCB)
        0x0E, 0x0F,             // LD C,15 (open)
        0xCD, 0x05, 0x00,       // CALL 0005h

        0x11, 0xA0, 0x01,       // LD DE,0x01A0 (FCB)
        0x0E, 0x14,             // LD C,20 (sequential read)
        0xCD, 0x05, 0x00,       // CALL 0005h

        0x21, 0x80, 0x01,       // LD HL,0x0180
        0x06, 0x05,             // LD B,5
        0x5E,                   // loop: LD E,(HL)
        0x0E, 0x02,             // LD C,2 (console output)
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x23,                   // INC HL
        0x10, 0xF7,             // DJNZ loop

        0x0E, 0x19,             // LD C,25 (get current drive)
        0xCD, 0x05, 0x00,       // CALL 0005h
        0xC6, 0x30,             // ADD A,'0'
        0x5F,                   // LD E,A
        0x0E, 0x02,             // LD C,2
        0xCD, 0x05, 0x00,       // CALL 0005h

        0x0E, 0x0C,             // LD C,12 (version)
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x5F,                   // LD E,A (expected 0x22 = '"')
        0x0E, 0x02,             // LD C,2
        0xCD, 0x05, 0x00,       // CALL 0005h

        0x11, 0xA0, 0x01,       // LD DE,0x01A0 (FCB)
        0x0E, 0x10,             // LD C,16 (close)
        0xCD, 0x05, 0x00,       // CALL 0005h

        0x0E, 0x00,             // LD C,0 (terminate)
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x76                    // HALT
    };

    while (program.size() < (0x01A0 - 0x0100)) {
        program.push_back(0x00);
    }

    // FCB at 0x01A0 for DATA.TXT
    const std::vector<unsigned char> fcb = {
        0x00,
        'D', 'A', 'T', 'A', ' ', ' ', ' ', ' ',
        'T', 'X', 'T',
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00
    };
    program.insert(program.end(), fcb.begin(), fcb.end());

    ASSERT_TRUE(writeComFile(comPath, program), "failed to write bdos_file_ops.com test fixture");

    Z80Backend backend;
    BackendRunContext ctx;
    ctx.programPath = QString::fromStdString(comPath.string());

    const BackendRunResult result = backend.run(ctx);
    ASSERT_TRUE(result.ok, "backend run failed unexpectedly");
    const std::string output = result.z80RuntimeOutput.toStdString();
    ASSERT_TRUE(output.find("Hello0\"") != std::string::npos,
                "expected combined output from read/drive/version not found");

    PASS();
}

void test_bdos_uses_mapped_drive_folder(const std::filesystem::path& dir)
{
    TEST(bdos_uses_mapped_drive_folder);

    const std::filesystem::path driveDir = dir / "mapped-drive";
    std::error_code ec;
    std::filesystem::create_directories(driveDir, ec);
    ASSERT_TRUE(!ec, "failed to create mapped-drive test directory");

    const std::filesystem::path dataPath = driveDir / "DATA.TXT";
    ASSERT_TRUE(writeTextFile(dataPath, "Hello"), "failed to write DATA.TXT mapped fixture");

    const std::filesystem::path comDir = dir / "program-dir";
    std::filesystem::create_directories(comDir, ec);
    ASSERT_TRUE(!ec, "failed to create program-dir test directory");

    const std::filesystem::path comPath = comDir / "bdos_mapped_drive.com";
    std::vector<unsigned char> program = {
        0x11, 0x80, 0x01,
        0x0E, 0x1A,
        0xCD, 0x05, 0x00,
        0x11, 0xA0, 0x01,
        0x0E, 0x0F,
        0xCD, 0x05, 0x00,
        0x11, 0xA0, 0x01,
        0x0E, 0x14,
        0xCD, 0x05, 0x00,
        0x21, 0x80, 0x01,
        0x06, 0x05,
        0x5E,
        0x0E, 0x02,
        0xCD, 0x05, 0x00,
        0x23,
        0x10, 0xF7,
        0x0E, 0x00,
        0xCD, 0x05, 0x00,
        0x76
    };

    while (program.size() < (0x01A0 - 0x0100)) {
        program.push_back(0x00);
    }

    const std::vector<unsigned char> fcb = {
        0x00,
        'D', 'A', 'T', 'A', ' ', ' ', ' ', ' ',
        'T', 'X', 'T',
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00
    };
    program.insert(program.end(), fcb.begin(), fcb.end());

    ASSERT_TRUE(writeComFile(comPath, program), "failed to write mapped-drive .com fixture");

    Z80Backend backend;
    BackendRunContext ctx;
    ctx.programPath = QString::fromStdString(comPath.string());
    ctx.cpmDrivePath = QString::fromStdString(driveDir.string());

    const BackendRunResult result = backend.run(ctx);
    ASSERT_TRUE(result.ok, "backend run with mapped drive failed unexpectedly");
    const std::string output = result.z80RuntimeOutput.toStdString();
    ASSERT_TRUE(output.find("Hello") != std::string::npos,
                "expected output from mapped CP/M drive folder not found");

    PASS();
}

void test_bdos_sequential_read_reports_eof(const std::filesystem::path& dir)
{
    TEST(bdos_sequential_read_reports_eof);

    const std::filesystem::path dataPath = dir / "EOFTEST.TXT";
    ASSERT_TRUE(writeTextFile(dataPath, "HELLO"), "failed to write EOFTEST.TXT fixture");

    const std::filesystem::path comPath = dir / "bdos_eof_check.com";
    std::vector<unsigned char> program = {
        0x11, 0x80, 0x01,       // LD DE,0x0180 (DMA)
        0x0E, 0x1A,             // LD C,26 (set DMA)
        0xCD, 0x05, 0x00,       // CALL 0005h

        0x11, 0xA0, 0x01,       // LD DE,0x01A0 (FCB)
        0x0E, 0x0F,             // LD C,15 (open)
        0xCD, 0x05, 0x00,       // CALL 0005h

        0x11, 0xA0, 0x01,       // LD DE,0x01A0
        0x0E, 0x14,             // LD C,20 (read #1)
        0xCD, 0x05, 0x00,       // CALL 0005h

        0x1E, 0x80,             // LD E,0x80
        0x16, 0x01,             // LD D,0x01
        0x1A,                   // LD A,(DE)
        0x5F,                   // LD E,A
        0x0E, 0x02,             // LD C,2 (print first DMA byte, expect 'H')
        0xCD, 0x05, 0x00,       // CALL 0005h

        0x11, 0xA0, 0x01,       // LD DE,0x01A0
        0x0E, 0x14,             // LD C,20 (read #2 should be EOF)
        0xCD, 0x05, 0x00,       // CALL 0005h

        0xC6, 0x30,             // ADD A,'0'  (expect '1')
        0x5F,                   // LD E,A
        0x0E, 0x02,             // LD C,2
        0xCD, 0x05, 0x00,       // CALL 0005h

        0x11, 0xA0, 0x01,       // LD DE,0x01A0
        0x0E, 0x10,             // LD C,16 (close)
        0xCD, 0x05, 0x00,       // CALL 0005h

        0x0E, 0x00,             // LD C,0 (terminate)
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x76                    // HALT
    };

    while (program.size() < (0x01A0 - 0x0100)) {
        program.push_back(0x00);
    }

    // FCB at 0x01A0 for EOFTEST.TXT
    const std::vector<unsigned char> fcb = {
        0x00,
        'E', 'O', 'F', 'T', 'E', 'S', 'T', ' ',
        'T', 'X', 'T',
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00
    };
    program.insert(program.end(), fcb.begin(), fcb.end());

    ASSERT_TRUE(writeComFile(comPath, program), "failed to write bdos_eof_check.com test fixture");

    Z80Backend backend;
    BackendRunContext ctx;
    ctx.programPath = QString::fromStdString(comPath.string());

    const BackendRunResult result = backend.run(ctx);
    ASSERT_TRUE(result.ok, "backend run failed unexpectedly");
    const std::string output = result.z80RuntimeOutput.toStdString();
    ASSERT_TRUE(output.find("H1") != std::string::npos,
                "expected first DMA byte + EOF status output ('H1') not found");

    PASS();
}

// ── CP/M environment tests that drive comal::cpm::Z80CpmBackend directly ──

comal::cpm::RunResult runCom(const std::filesystem::path& comPath,
                             const std::vector<unsigned char>& program,
                             const std::string& input = std::string(),
                             const std::string& commandTail = std::string())
{
    if (!writeComFile(comPath, program)) {
        comal::cpm::RunResult failed;
        failed.ok = false;
        failed.errorMessage = "failed to write test fixture";
        return failed;
    }
    comal::cpm::RunRequest request;
    request.programPath = QString::fromStdString(comPath.string());
    request.consoleInput = QString::fromStdString(input);
    request.commandTail = QString::fromStdString(commandTail);
    return comal::cpm::Z80CpmBackend().run(request);
}

void test_bdos_reached_through_redirected_vector(const std::filesystem::path& dir)
{
    TEST(bdos_reached_through_redirected_vector);

    // Like DDT: point the BDOS vector at our own trampoline, which then
    // jumps to the real BDOS entry read from the original vector.
    std::vector<unsigned char> program = {
        0x2A, 0x06, 0x00,       // LD HL,(0006h)    original BDOS entry
        0x22, 0x34, 0x01,       // LD (0134h),HL    patch the trampoline's JP
        0x21, 0x30, 0x01,       // LD HL,0130h
        0x22, 0x06, 0x00,       // LD (0006h),HL    redirect CALL 0005h
        0x0E, 0x02,             // LD C,2
        0x1E, 0x58,             // LD E,'X'
        0xCD, 0x05, 0x00,       // CALL 0005h       goes via the trampoline
        0x0E, 0x00,             // LD C,0
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x76,                   // HALT
    };
    program.resize(0x30, 0x76);
    const std::vector<unsigned char> trampoline = {
        0x1E, 0x54,             // 0130: LD E,'T'
        0x00,                   // 0132: NOP
        0xC3, 0x00, 0x00,       // 0133: JP xxxx (patched with the BDOS entry)
    };
    program.insert(program.end(), trampoline.begin(), trampoline.end());

    const auto result = runCom(dir / "redirect.com", program);
    ASSERT_TRUE(result.ok, "run with redirected BDOS vector failed: " + result.errorMessage.toStdString());
    ASSERT_TRUE(result.z80RuntimeOutput.toStdString() == "T",
                "expected the trampoline to run before BDOS, got '" + result.z80RuntimeOutput.toStdString() + "'");
    PASS();
}

void test_command_tail_and_default_fcbs(const std::filesystem::path& dir)
{
    TEST(command_tail_and_default_fcbs);

    const std::vector<unsigned char> program = {
        0x3E, '$',              // LD A,'$'
        0x32, 0x68, 0x00,       // LD (0068h),A     terminate FCB1 name
        0x0E, 0x09,             // LD C,9
        0x11, 0x5D, 0x00,       // LD DE,005Dh
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x3E, '$',              // LD A,'$'
        0x32, 0x78, 0x00,       // LD (0078h),A     terminate FCB2 name
        0x3A, 0x6C, 0x00,       // LD A,(006Ch)     FCB2 drive
        0xC6, '0',              // ADD A,'0'
        0x5F,                   // LD E,A
        0x0E, 0x02,             // LD C,2
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x0E, 0x09,             // LD C,9
        0x11, 0x6D, 0x00,       // LD DE,006Dh
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x3A, 0x80, 0x00,       // LD A,(0080h)     tail length
        0x6F,                   // LD L,A
        0x26, 0x00,             // LD H,0
        0x11, 0x81, 0x00,       // LD DE,0081h
        0x19,                   // ADD HL,DE
        0x36, '$',              // LD (HL),'$'
        0x0E, 0x09,             // LD C,9
        0xCD, 0x05, 0x00,       // CALL 0005h       DE is still 0081h
        0x0E, 0x00,             // LD C,0
        0xCD, 0x05, 0x00,       // CALL 0005h
    };

    const auto result = runCom(dir / "tail.com", program, {}, "foo.txt b:bar*.c");
    ASSERT_TRUE(result.ok, "command tail run failed: " + result.errorMessage.toStdString());
    const std::string expected = "FOO     TXT" "2" "BAR?????C  " " FOO.TXT B:BAR*.C";
    ASSERT_TRUE(result.z80RuntimeOutput.toStdString() == expected,
                "unexpected FCB/tail contents: '" + result.z80RuntimeOutput.toStdString() + "'");

    // Without arguments the FCBs hold blanks, not NUL bytes, and the tail is empty.
    const auto empty = runCom(dir / "tail.com", program);
    ASSERT_TRUE(empty.ok, "empty command tail run failed");
    ASSERT_TRUE(empty.z80RuntimeOutput.toStdString() == std::string(11, ' ') + "0" + std::string(11, ' '),
                "unexpected blank FCB contents: '" + empty.z80RuntimeOutput.toStdString() + "'");
    PASS();
}

void test_read_console_buffer_line_editing(const std::filesystem::path& dir)
{
    TEST(read_console_buffer_line_editing);

    const std::vector<unsigned char> program = {
        0x3E, 0x0A,             // LD A,10
        0x32, 0x00, 0x02,       // LD (0200h),A     buffer capacity
        0x0E, 0x0A,             // LD C,10
        0x11, 0x00, 0x02,       // LD DE,0200h
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x3A, 0x01, 0x02,       // LD A,(0201h)     count
        0x6F,                   // LD L,A
        0x26, 0x00,             // LD H,0
        0x11, 0x02, 0x02,       // LD DE,0202h
        0x19,                   // ADD HL,DE
        0x36, '$',              // LD (HL),'$'
        0x0E, 0x09,             // LD C,9
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x0E, 0x00,             // LD C,0
        0xCD, 0x05, 0x00,       // CALL 0005h
    };

    // "AB", backspace, "C", ^U (cancel line), then "XYZ" and Return.
    const auto result = runCom(dir / "readbuf.com", program, "AB\x08" "C\x15XYZ\r");
    ASSERT_TRUE(result.ok, "read console buffer run failed: " + result.errorMessage.toStdString());
    const std::string output = result.z80RuntimeOutput.toStdString();
    ASSERT_TRUE(output.size() >= 7 && output.compare(output.size() - 7, 7, "XYZ\rXYZ") == 0,
                "expected edited line XYZ, got '" + output + "'");
    PASS();
}

void test_console_status_returns_in_a_and_l(const std::filesystem::path& dir)
{
    TEST(console_status_returns_in_a_and_l);

    const std::vector<unsigned char> program = {
        0x0E, 0x0B,             // LD C,11          console status
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x7D,                   // LD A,L           result must also be in L
        0xFE, 0xFF,             // CP 0FFh
        0x1E, 'N',              // LD E,'N'
        0x20, 0x02,             // JR NZ,+2
        0x1E, 'Y',              // LD E,'Y'
        0x0E, 0x02,             // LD C,2
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x0E, 0x00,             // LD C,0
        0xCD, 0x05, 0x00,       // CALL 0005h
    };

    const auto waiting = runCom(dir / "status.com", program, "K");
    ASSERT_TRUE(waiting.ok && waiting.z80RuntimeOutput.toStdString() == "Y",
                "expected status FFh in L with a key waiting");
    const auto idle = runCom(dir / "status.com", program);
    ASSERT_TRUE(idle.ok && idle.z80RuntimeOutput.toStdString() == "N",
                "expected status 00h with no key waiting");
    PASS();
}

void test_open_rejects_blank_fcb_and_ignores_case(const std::filesystem::path& dir)
{
    TEST(open_rejects_blank_fcb_and_ignores_case);

    const std::filesystem::path driveDir = dir / "case_drive";
    std::filesystem::create_directories(driveDir);
    ASSERT_TRUE(writeTextFile(driveDir / "lower.txt", "x"), "failed to write lower.txt");

    std::vector<unsigned char> program = {
        0x11, 0x00, 0x02,       // LD DE,0200h      all-zero FCB (used to crash)
        0x0E, 0x0F,             // LD C,15
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x3C,                   // INC A            FFh -> 0
        0xC6, '0',              // ADD A,'0'
        0x5F,                   // LD E,A
        0x0E, 0x02,             // LD C,2
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x11, 0x30, 0x01,       // LD DE,0130h      FCB for LOWER.TXT
        0x0E, 0x0F,             // LD C,15
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x3C,                   // INC A            00h -> 1
        0xC6, '0',              // ADD A,'0'
        0x5F,                   // LD E,A
        0x0E, 0x02,             // LD C,2
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x0E, 0x00,             // LD C,0
        0xCD, 0x05, 0x00,       // CALL 0005h
    };
    program.resize(0x30, 0x76);
    const std::string fcb = std::string(1, '\0') + "LOWER   TXT";
    program.insert(program.end(), fcb.begin(), fcb.end());
    program.resize(program.size() + 24, 0);

    const std::filesystem::path comPath = dir / "open_case.com";
    ASSERT_TRUE(writeComFile(comPath, program), "failed to write open_case.com");
    comal::cpm::RunRequest request;
    request.programPath = QString::fromStdString(comPath.string());
    request.hostDirectory = QString::fromStdString(driveDir.string());
    const auto result = comal::cpm::Z80CpmBackend().run(request);
    ASSERT_TRUE(result.ok, "open test run failed: " + result.errorMessage.toStdString());
    ASSERT_TRUE(result.z80RuntimeOutput.toStdString() == "01",
                "expected blank FCB open to fail and lower.txt to open, got '" +
                    result.z80RuntimeOutput.toStdString() + "'");
    PASS();
}

void test_run_ends_when_console_input_runs_out(const std::filesystem::path& dir)
{
    TEST(run_ends_when_console_input_runs_out);

    const std::vector<unsigned char> program = {
        0x0E, 0x01,             // LD C,1
        0xCD, 0x05, 0x00,       // CALL 0005h
        0x18, 0xF9,             // JR -7 (read forever)
    };
    const auto result = runCom(dir / "read_forever.com", program, "AB");
    ASSERT_TRUE(result.ok, "expected a clean end when input runs out: " + result.errorMessage.toStdString());
    ASSERT_TRUE(result.exitDescription == "console input ended",
                "unexpected exit: " + result.exitDescription.toStdString());
    ASSERT_TRUE(result.z80RuntimeOutput.toStdString() == "AB", "expected echoed AB");
    PASS();
}

// Assemble Z80 source with sjasmplus and run it with the given drive folder.
comal::cpm::RunResult runAsm(const std::filesystem::path& asmPath,
                             const std::string& source,
                             const std::filesystem::path& driveDir,
                             const std::string& consoleInput = {})
{
    if (!writeTextFile(asmPath, source)) {
        comal::cpm::RunResult failed;
        failed.ok = false;
        failed.errorMessage = "failed to write assembly fixture";
        return failed;
    }
    comal::cpm::RunRequest request;
    request.programPath = QString::fromStdString(asmPath.string());
    request.hostDirectory = QString::fromStdString(driveDir.string());
    request.consoleInput = QString::fromStdString(consoleInput);
    return comal::cpm::Z80CpmBackend().run(request);
}

void test_bdos_file_write_search_rename_delete(const std::filesystem::path& dir)
{
    TEST(bdos_file_write_search_rename_delete);

    const std::filesystem::path driveDir = dir / "fs_drive";
    std::error_code ec;
    std::filesystem::remove_all(driveDir, ec);
    std::filesystem::create_directories(driveDir, ec);
    ASSERT_TRUE(writeTextFile(driveDir / "keep.txt", "x"), "failed to write keep.txt");

    // Prints: file size in records, first byte of random record 1, the
    // name found by search, then open/delete results as '1' (ok) / '0' (failed).
    const std::string source = R"(
    ORG $0100
bdos    equ 5
    ; make NEW.DAT and write records 0 ('A') and 1 ('B') sequentially
    ld de,fcb : ld c,22 : call bdos
    ld a,'A' : call fill : ld de,fcb : ld c,21 : call bdos
    ld a,'B' : call fill : ld de,fcb : ld c,21 : call bdos
    ; random write of record 5 ('C'), leaving a gap
    ld hl,5 : ld (fcb+33),hl : xor a : ld (fcb+35),a
    ld a,'C' : call fill : ld de,fcb : ld c,34 : call bdos
    ld de,fcb : ld c,16 : call bdos
    ; compute file size -> 6 records
    ld de,fcb : ld c,35 : call bdos
    ld a,(fcb+33) : add a,'0' : call putc
    ; open, random read of record 1 -> 'B'
    xor a : ld (fcb+12),a : ld (fcb+32),a
    ld de,fcb : ld c,15 : call bdos
    ld hl,1 : ld (fcb+33),hl
    ld de,fcb : ld c,33 : call bdos
    ld a,(buf) : call putc
    ; search for *.DAT: the entry lands at the start of the DMA buffer
    ld de,pattern : ld c,17 : call bdos
    ld hl,buf+1 : ld b,8
name:   ld a,(hl) : push hl : push bc : call putc : pop bc : pop hl : inc hl : djnz name
    ld de,pattern : ld c,18 : call bdos     ; no second match -> FFh -> '0'
    call result
    ; rename NEW.DAT -> OLD.DAT, then open OLD.DAT
    ld de,renfcb : ld c,23 : call bdos : call result
    ld de,oldfcb : ld c,15 : call bdos : call result
    ; delete OLD.DAT, then opening it fails
    ld de,oldfcb : ld c,19 : call bdos : call result
    ld de,oldfcb : ld c,15 : call bdos : call result
    ld c,0 : call bdos

result: inc a : add a,'0'                   ; 00h -> '1', FFh -> '0'
putc:   ld e,a : ld c,2 : jp bdos
fill:   ld hl,buf : ld b,128
fill1:  ld (hl),a : inc hl : djnz fill1
        ld de,buf : ld c,26 : jp bdos

fcb:     db 0,"NEW     DAT" : ds 24,0
pattern: db 0,"????????DAT" : ds 24,0
renfcb:  db 0,"NEW     DAT",0,0,0,0, 0,"OLD     DAT" : ds 8,0
oldfcb:  db 0,"OLD     DAT" : ds 24,0
buf:     ds 128
)";

    const auto result = runAsm(dir / "filetest.asm", source, driveDir);
    ASSERT_TRUE(result.ok, "file test run failed: " + result.errorMessage.toStdString() + " " +
                               result.assemblyConsoleOutput.toStdString());
    const std::string output = result.z80RuntimeOutput.toStdString();
    ASSERT_TRUE(output == "6BNEW     01110",
                "unexpected file test output: '" + output + "'");
    ASSERT_TRUE(!std::filesystem::exists(driveDir / "NEW.DAT") && !std::filesystem::exists(driveDir / "OLD.DAT"),
                "expected NEW.DAT/OLD.DAT to be gone after rename and delete");
    ASSERT_TRUE(std::filesystem::exists(driveDir / "keep.txt"), "unrelated file must not be touched");
    PASS();
}

void test_bdos_disk_information(const std::filesystem::path& dir)
{
    TEST(bdos_disk_information);

    const std::filesystem::path driveDir = dir / "disk_drive";
    std::error_code ec;
    std::filesystem::remove_all(driveDir, ec);
    std::filesystem::create_directories(driveDir / "b", ec);   // lower-case folder is drive B:

    // Prints the login vector (drives A and B -> 3), the select result for
    // B: and for P: (no folder), and the DPB's block shift factor (4).
    const std::string source = R"(
    ORG $0100
bdos    equ 5
    ld c,24 : call bdos : ld a,l : add a,'0' : call putc
    ld e,1 : ld c,14 : call bdos : inc a : add a,'0' : call putc
    ld e,15 : ld c,14 : call bdos : inc a : add a,'0' : call putc
    ld c,25 : call bdos : add a,'A' : call putc     ; still on B:
    ld c,31 : call bdos : inc hl : inc hl : ld a,(hl) : add a,'0' : call putc
    ld c,0 : call bdos
putc:   ld e,a : ld c,2 : jp bdos
)";

    const auto result = runAsm(dir / "disktest.asm", source, driveDir);
    ASSERT_TRUE(result.ok, "disk test run failed: " + result.errorMessage.toStdString());
    ASSERT_TRUE(result.z80RuntimeOutput.toStdString() == "310B4",
                "unexpected disk test output: '" + result.z80RuntimeOutput.toStdString() + "'");
    PASS();
}

void test_bios_jump_table(const std::filesystem::path& dir)
{
    TEST(bios_jump_table);

    // Reaches the BIOS the two ways programs do: by replacing the low byte of
    // the address at 0001h, and by copying a JP target out of the table.
    const std::string source = R"(
    ORG $0100
    ld a,6 : call bios : or a : jr z,fail       ; CONST: a key is waiting
    ld a,9 : call bios : ld c,a                 ; CONIN: no echo
    ld a,12 : call bios                         ; CONOUT
    ld a,9 : call bios
    ld a,6 : call bios : or a : jr nz,fail      ; input used up
    ld hl,(1) : ld de,10 : add hl,de            ; target of CONOUT's JP
    ld e,(hl) : inc hl : ld d,(hl) : ex de,hl
    ld (conout+1),hl
    ld c,'!' : call conout
    ld c,0 : ld a,27 : call bios                ; SELDSK A: -> DPH
    ld de,10 : add hl,de
    ld e,(hl) : inc hl : ld d,(hl) : ex de,hl   ; DPB
    inc hl : inc hl : ld a,(hl) : add a,'0' : ld c,a : call conout
    ld c,15 : ld a,27 : call bios               ; SELDSK P: -> 0, no such drive
    ld a,h : or l : jr nz,fail
    ld a,39 : call bios : or a : jr z,fail      ; READ: no sectors on a host folder
    ld c,'K' : call conout
    jp 0
fail: ld c,'F' : ld a,12 : call bios : jp 0
conout: jp 0
bios:   ld hl,(1) : ld l,a : jp (hl)            ; A = offset in the table
)";

    const auto result = runAsm(dir / "biostest.asm", source, dir, "XY");
    ASSERT_TRUE(result.ok, "BIOS test run failed: " + result.errorMessage.toStdString());
    ASSERT_TRUE(result.z80RuntimeOutput.toStdString() == "X!4K",
                "unexpected BIOS test output: '" + result.z80RuntimeOutput.toStdString() + "'");
    PASS();
}

void test_program_can_intercept_warm_boot(const std::filesystem::path& dir)
{
    TEST(program_can_intercept_warm_boot);

    const std::string source = R"(
    ORG $0100
    ld hl,handler : ld (1),hl
    jp 0
handler:
    ld e,'W' : ld c,2 : call 5
    ld c,0 : call 5
)";

    const auto result = runAsm(dir / "wboottest.asm", source, dir);
    ASSERT_TRUE(result.ok, "warm boot test run failed: " + result.errorMessage.toStdString());
    ASSERT_TRUE(result.z80RuntimeOutput.toStdString() == "W",
                "unexpected warm boot output: '" + result.z80RuntimeOutput.toStdString() + "'");
    PASS();
}

void test_cpm3_console_and_return_code(const std::filesystem::path& dir)
{
    TEST(cpm3_console_and_return_code);

    // BDOS 110 changes the BDOS 9 delimiter, 111 prints a block, 112 discards
    // one, 109 raw mode stops TAB expansion, 108 keeps a return code.
    const std::string source = R"(
    ORG $0100
bdos    equ 5
    ld de,'#' : ld c,110 : call bdos
    ld de,str : ld c,9 : call bdos                  ; "A$B"
    ld de,$FFFF : ld c,110 : call bdos : call putc  ; '#'
    ld de,ccb : ld c,111 : call bdos                ; "CD"
    ld de,ccb : ld c,112 : call bdos                ; nothing
    ld de,4 : ld c,109 : call bdos
    ld e,9 : ld c,2 : call bdos                     ; raw TAB
    ld de,$FFFF : ld c,109 : call bdos : ld a,l : add a,'0' : call putc
    ld de,$1234 : ld c,108 : call bdos
    ld de,$FFFF : ld c,108 : call bdos
    ld de,$1234 : or a : sbc hl,de : jr nz,fail
    ld de,$FF00 : ld c,108 : call bdos              ; failure code for the host
    ld a,'K' : call putc
    jp 0
fail:   ld a,'F' : call putc : jp 0
putc:   ld e,a : ld c,2 : jp bdos
str:    db "A$B#"
ccb:    dw text, 2
text:   db "CDE"
)";

    const auto result = runAsm(dir / "cpm3console.asm", source, dir);
    ASSERT_TRUE(result.ok, "CP/M 3 console test run failed: " + result.errorMessage.toStdString());
    ASSERT_TRUE(result.z80RuntimeOutput.toStdString() == "A$B#CD\t4K",
                "unexpected CP/M 3 console output: '" + result.z80RuntimeOutput.toStdString() + "'");
    ASSERT_TRUE(result.programReturnCode == 0xFF00, "BDOS 108 return code not reported");
    PASS();
}

void test_cpm3_multi_sector_truncate_free_space(const std::filesystem::path& dir)
{
    TEST(cpm3_multi_sector_truncate_free_space);

    const std::filesystem::path driveDir = dir / "cpm3_drive";
    std::error_code ec;
    std::filesystem::remove_all(driveDir, ec);
    std::filesystem::create_directories(driveDir, ec);
    ASSERT_TRUE(writeTextFile(driveDir / "DATA.TXT",
                              std::string(128, 'A') + std::string(128, 'B') + std::string(128, 'C')),
                "failed to write DATA.TXT");

    const std::string source = R"(
    ORG $0100
bdos    equ 5
    ld de,fcb : ld c,15 : call bdos : or a : jp nz,fail
    ld e,2 : ld c,44 : call bdos : or a : jp nz,fail
    ld de,$1000 : ld c,26 : call bdos
    ld de,fcb : ld c,20 : call bdos : or a : jp nz,fail      ; records 0 and 1
    ld a,($1000) : call putc : ld a,($1080) : call putc      ; AB
    ld de,fcb : ld c,20 : call bdos                          ; record 2, then end of file
    ld (code),a : ld a,h : ld (done),a
    ld a,(code) : add a,'0' : call putc                      ; 1
    ld a,(done) : add a,'0' : call putc                      ; 1 record read
    ld a,($1000) : call putc                                 ; C
    ld hl,1 : ld (fcb+33),hl : xor a : ld (fcb+35),a
    ld de,fcb : ld c,33 : call bdos : or a : jp nz,fail      ; random records 1 and 2
    ld a,($1000) : call putc : ld a,($1080) : call putc      ; BC
    ld a,(fcb+33) : add a,'0' : call putc                    ; random record unchanged: 1
    ld de,out : ld c,22 : call bdos : or a : jp nz,fail
    ld de,out : ld c,21 : call bdos : or a : jp nz,fail      ; two records written
    ld de,out : ld c,16 : call bdos
    ld e,0 : ld c,44 : call bdos : inc a : jp nz,fail        ; 0 is not a valid count
    ld e,1 : ld c,44 : call bdos
    ld hl,0 : ld (fcb+33),hl
    ld de,fcb : ld c,99 : call bdos : or a : jp nz,fail      ; keep record 0 only
    ld hl,5 : ld (fcb+33),hl
    ld de,fcb : ld c,99 : call bdos : inc a : jp nz,fail     ; past the end
    ld c,48 : call bdos : or a : jp nz,fail
    ld e,0 : ld c,46 : call bdos : or a : jp nz,fail
    ld hl,($1000) : ld de,$FEE0 : or a : sbc hl,de : jp nz,fail   ; (4096-16-2) blocks * 16
    ld a,($1002) : or a : jp nz,fail
    ld e,15 : ld c,46 : call bdos : inc a : jp nz,fail       ; no drive P:
    ld a,'K' : call putc
    jp 0
fail:   ld a,'F' : call putc : jp 0
putc:   ld e,a : ld c,2 : jp bdos
code:   db 0
done:   db 0
fcb:    db 0,"DATA    TXT" : ds 24
out:    db 0,"OUT     DAT" : ds 24
)";

    const auto result = runAsm(dir / "cpm3files.asm", source, driveDir);
    ASSERT_TRUE(result.ok, "CP/M 3 file test run failed: " + result.errorMessage.toStdString());
    ASSERT_TRUE(result.z80RuntimeOutput.toStdString() == "AB11CBC1K",
                "unexpected CP/M 3 file output: '" + result.z80RuntimeOutput.toStdString() + "'");
    ASSERT_TRUE(std::filesystem::file_size(driveDir / "DATA.TXT", ec) == 128, "BDOS 99 did not truncate DATA.TXT");
    std::ifstream written(driveDir / "OUT.DAT", std::ios::binary);
    const std::string data((std::istreambuf_iterator<char>(written)), std::istreambuf_iterator<char>());
    ASSERT_TRUE(data == std::string(128, 'B') + std::string(128, 'C'), "multi-sector write wrote the wrong records");
    PASS();
}

void test_cpm3_parse_filename_and_date(const std::filesystem::path& dir)
{
    TEST(cpm3_parse_filename_and_date);

    const std::string source = R"(
    ORG $0100
bdos    equ 5
    ld de,pfcb1 : ld c,152 : call bdos
    ld a,(hl) : call putc                       ; stopped at ','
    ld a,(fcbp) : add a,'0' : call putc         ; drive B: = 2
    call name
    ld a,(fcbp+16) : call putc                  ; password "PW"
    ld a,(fcbp+26) : add a,'0' : call putc      ; length 2
    ld de,pfcb2 : ld c,152 : call bdos
    ld a,h : or l : jp nz,fail                  ; end of text: 0
    call name
    ld de,pfcb3 : ld c,152 : call bdos
    inc hl : ld a,h : or l : jp nz,fail         ; name too long: FFFFh
    ld de,dat : ld c,105 : call bdos
    cp $60 : jp nc,fail                         ; seconds in BCD
    ld hl,(dat) : ld de,17000 : or a : sbc hl,de : jp c,fail   ; after 2024
    ld a,(dat+2) : cp $24 : jp nc,fail          ; hour in BCD
    ld a,'K' : call putc
    jp 0
name:   ld hl,fcbp+1 : ld b,11
nm:     ld a,(hl) : push hl : push bc : call putc : pop bc : pop hl : inc hl : djnz nm
        ret
fail:   ld a,'F' : call putc : jp 0
putc:   ld e,a : ld c,2 : jp bdos
pfcb1:  dw text1, fcbp
pfcb2:  dw text2, fcbp
pfcb3:  dw text3, fcbp
text1:  db " b:foo.tx;pw ,rest",0
text2:  db "  *.com ",13
text3:  db "toolongname.x",0
dat:    ds 4
fcbp:   ds 36
)";

    const auto result = runAsm(dir / "cpm3parse.asm", source, dir);
    ASSERT_TRUE(result.ok, "CP/M 3 parse test run failed: " + result.errorMessage.toStdString());
    ASSERT_TRUE(result.z80RuntimeOutput.toStdString() == ",2FOO     TX P2????????COMK",
                "unexpected CP/M 3 parse output: '" + result.z80RuntimeOutput.toStdString() + "'");
    PASS();
}

void test_cpm3_chain_to_program(const std::filesystem::path& dir)
{
    TEST(cpm3_chain_to_program);

    const std::filesystem::path driveDir = dir / "chain_drive";
    std::error_code ec;
    std::filesystem::remove_all(driveDir, ec);
    std::filesystem::create_directories(driveDir, ec);
    // SECOND.COM prints 'S' and the first letter of its first argument (FCB1).
    ASSERT_TRUE(writeComFile(driveDir / "SECOND.COM", {
                    0x1E, 'S', 0x0E, 0x02, 0xCD, 0x05, 0x00,   // ld e,'S' : ld c,2 : call 5
                    0x3A, 0x5D, 0x00, 0x5F,                    // ld a,(005Dh) : ld e,a
                    0x0E, 0x02, 0xCD, 0x05, 0x00,              // ld c,2 : call 5
                    0xC3, 0x00, 0x00,                          // jp 0
                }),
                "failed to write SECOND.COM");

    const std::string source = R"(
    ORG $0100
bdos    equ 5
    ld hl,cmd : ld de,$80 : ld bc,cmdend-cmd : ldir
    ld e,'1' : ld c,2 : call bdos
    ld e,0 : ld c,47 : call bdos
    ld e,'X' : ld c,2 : call bdos               ; not reached
    jp 0
cmd:    db "second arg",0
cmdend:
)";

    const auto result = runAsm(dir / "cpm3chain.asm", source, driveDir);
    ASSERT_TRUE(result.ok, "chain test run failed: " + result.errorMessage.toStdString());
    // The CCP starts a new line before it runs a program.
    ASSERT_TRUE(result.z80RuntimeOutput.toStdString() == "1\r\nSA",
                "unexpected chain output: '" + result.z80RuntimeOutput.toStdString() + "'");
    PASS();
}

void test_cpm3_bios_entries(const std::filesystem::path& dir)
{
    TEST(cpm3_bios_entries);

    // The CP/M 3 BIOS entries, BDOS 50, and a call past the last entry.
    const std::string source = R"(
    ORG $0100
bdos    equ 5
    ld a,51 : call bios : inc a : jp nz,fail            ; CONOST: ready
    ld a,60 : call bios : ld a,(hl) : or a : jp nz,fail ; DEVTBL: empty table
    ld a,66 : call bios : inc hl : ld a,h : or l : jp nz,fail   ; DRVTBL: none
    xor a : ld b,a : ld c,a : ld a,87 : call bios       ; XMOVE bank 0 to bank 0
    xor a : ld a,81 : call bios                         ; SELMEM 0
    ld de,src : ld hl,dst : ld bc,3 : ld a,75 : call bios   ; MOVE
    ld de,dst+3 : or a : sbc hl,de : jp nz,fail
    ld de,dst : ld c,9 : call bdos                      ; "XYZ"
    ld de,pb : ld c,50 : call bdos                      ; BIOS CONOUT '!'
    ld a,99 : call bios                                 ; slot 33: stops the run
    ld e,'X' : ld c,2 : call bdos
    jp 0
fail:   ld e,'F' : ld c,2 : call bdos : jp 0
bios:   push hl : ld hl,(1) : ld l,a : ex (sp),hl : ret ; A = offset, HL kept
src:    db "XYZ"
dst:    db "...$"
pb:     db 4, 0 : dw '!', 0, 0
)";

    const auto result = runAsm(dir / "cpm3bios.asm", source, dir);
    ASSERT_TRUE(!result.ok, "a call past the BIOS table should stop the run");
    ASSERT_TRUE(result.errorMessage.contains("BIOS function 33"),
                "unexpected error: " + result.errorMessage.toStdString());
    ASSERT_TRUE(result.z80RuntimeOutput.toStdString() == "XYZ!",
                "unexpected CP/M 3 BIOS output: '" + result.z80RuntimeOutput.toStdString() + "'");
    PASS();
}

void test_cpm3_system_control_block(const std::filesystem::path& dir)
{
    TEST(cpm3_system_control_block);

    // BDOS 49 gets and sets SCB fields; the SCB is in memory, so the values
    // set through BDOS 108/110/44 show there, and direct writes reach the BDOS.
    // BDOS 102 reports no password and the host file's modification date.
    const std::string source = R"(
    ORG $0100
bdos    equ 5
    ld de,pbver : ld c,49 : call bdos : cp $22 : jp nz,fail   ; version byte
    ld de,pbscb : ld c,49 : call bdos : ld (scb),hl           ; SCB address
    ld e,'#' : ld c,110 : call bdos
    ld ix,(scb) : ld a,(ix+$37) : call putc                   ; '#', read directly
    ld (ix+$37),'%'                                           ; direct write...
    ld de,str : ld c,9 : call bdos                            ; ...ends BDOS 9 at '%'
    ld de,pbwid : ld c,49 : call bdos                         ; set width to 39
    ld de,pbgwid : ld c,49 : call bdos : cp 39 : jp nz,fail
    ld de,pbrc : ld c,49 : call bdos                          ; set return code word
    ld de,$FFFF : ld c,108 : call bdos
    ld de,$4321 : or a : sbc hl,de : jp nz,fail
    ld e,7 : ld c,44 : call bdos
    ld a,(ix+$4A) : cp 7 : jp nz,fail                         ; multi-sector count
    ld de,$4000 : ld c,26 : call bdos
    ld l,(ix+$3C) : ld h,(ix+$3D) : ld de,$4000 : or a : sbc hl,de : jp nz,fail   ; DMA
    ld de,pbbad : ld c,49 : call bdos                         ; offset 99: ignored
    ld de,fcb : ld c,102 : call bdos : or a : jp nz,fail
    ld a,(fcb+12) : or a : jp nz,fail                         ; no password
    ld hl,(fcb+28) : ld de,17000 : or a : sbc hl,de : jp c,fail   ; modified after 2024
    ld de,fcb2 : ld c,102 : call bdos : inc a : jp nz,fail    ; no such file
    ld a,'K' : call putc
    jp 0
fail:   ld a,'F' : call putc : jp 0
putc:   ld e,a : ld c,2 : jp bdos
scb:    dw 0
pbver:  db $05, 0
pbscb:  db $3A, 0
pbwid:  db $1A, $FF : dw 39
pbgwid: db $1A, 0
pbrc:   db $10, $FE : dw $4321
pbbad:  db 99, $FF : dw 0
str:    db "AB%C$"
fcb:    db 0,"SCBTEST ASM" : ds 24
fcb2:   db 0,"NOFILE  XYZ" : ds 24
)";

    const auto result = runAsm(dir / "scbtest.asm", source, dir);
    ASSERT_TRUE(result.ok, "SCB test run failed: " + result.errorMessage.toStdString());
    ASSERT_TRUE(result.z80RuntimeOutput.toStdString() == "#ABK",
                "unexpected SCB test output: '" + result.z80RuntimeOutput.toStdString() + "'");
    ASSERT_TRUE(result.programReturnCode == 0x4321, "return code set through the SCB not reported");
    PASS();
}

void test_ide_context_reports_cpm3(const std::filesystem::path& dir)
{
    TEST(ide_context_reports_cpm3);

    // Prints the low version digit from BDOS 12: '2' by default, '1' when the
    // IDE setting "Report CP/M 3.1" sets BackendRunContext::cpm3.
    const std::filesystem::path comPath = dir / "version.com";
    ASSERT_TRUE(writeComFile(comPath, {
                    0x0E, 0x0C, 0xCD, 0x05, 0x00,   // ld c,12 : call 5
                    0xE6, 0x0F, 0xC6, '0',          // and 0Fh : add a,'0'
                    0x5F, 0x0E, 0x02, 0xCD, 0x05, 0x00,   // ld e,a : ld c,2 : call 5
                    0xC3, 0x00, 0x00,               // jp 0
                }),
                "failed to write version.com");

    Z80Backend backend;
    BackendRunContext ctx;
    ctx.programPath = QString::fromStdString(comPath.string());
    const BackendRunResult cpm22 = backend.run(ctx);
    ctx.cpm3 = true;
    const BackendRunResult cpm3 = backend.run(ctx);
    ASSERT_TRUE(cpm22.ok && cpm3.ok, "version program failed");
    ASSERT_TRUE(cpm22.z80RuntimeOutput.toStdString() == "2", "default should report CP/M 2.2");
    ASSERT_TRUE(cpm3.z80RuntimeOutput.toStdString() == "1", "cpm3 should report CP/M 3.1");
    PASS();
}

void test_cpm3_rsx_calls_and_warm_boot_hook(const std::filesystem::path& dir)
{
    TEST(cpm3_rsx_calls_and_warm_boot_hook);

    // BDOS 59 with DE = 0 removes RSXs (none here), other loads fail; BDOS 60
    // reaches the BDOS only when no RSX took it; there are no directory labels.
    // BDOS 0 goes through the BIOS WBOOT entry when a program has hooked it.
    const std::string source = R"(
    ORG $0100
bdos    equ 5
    ld de,0 : ld c,59 : call bdos : or a : jp nz,fail
    ld de,$5C : ld c,59 : call bdos : inc a : jp nz,fail
    ld de,pb : ld c,60 : call bdos : inc a : jp nz,fail
    ld de,$5C : ld c,101 : call bdos : or a : jp nz,fail
    ld de,$5C : ld c,100 : call bdos : inc a : jp nz,fail
    ld hl,(1) : inc hl : ld de,hook : ld (hl),e : inc hl : ld (hl),d   ; hook WBOOT
    ld c,0 : call bdos
    ld e,'X' : ld c,2 : call bdos
hook:   ld e,'K' : ld c,2 : call bdos : halt
fail:   ld e,'F' : ld c,2 : call bdos : halt
pb:     db 128, 0
)";

    const auto result = runAsm(dir / "rsxcalls.asm", source, dir);
    ASSERT_TRUE(result.ok, "RSX call test run failed: " + result.errorMessage.toStdString());
    ASSERT_TRUE(result.z80RuntimeOutput.toStdString() == "K",
                "unexpected RSX call output: '" + result.z80RuntimeOutput.toStdString() + "'");
    PASS();
}

} // namespace

void test_language_detection_by_extension()
{
    TEST(language_detection_by_extension);
    ASSERT_TRUE(detectLanguageFromFilePath("x/HELLO.ASM") == LanguageId::Z80Assembly, ".ASM is not Z80");
    ASSERT_TRUE(detectLanguageFromFilePath("hello.com") == LanguageId::Z80Assembly, ".com is not Z80");
    ASSERT_TRUE(detectLanguageFromFilePath("aliens.lst") == LanguageId::Comal, ".lst is not COMAL");
    ASSERT_TRUE(detectLanguageFromFilePath("notes.txt") == LanguageId::Comal, "unknown files must be COMAL");
    ASSERT_TRUE(needsBuild("hello.s") && needsBuild("HELLO.Z80"), "assembly sources must be built");
    ASSERT_TRUE(!needsBuild("HELLO.COM") && !needsBuild("aliens.lst") && !needsBuild(""),
                "only assembly sources are built");
    ASSERT_TRUE(languageProfile(LanguageId::Z80Assembly).usesCpmSettings
                    && !languageProfile(LanguageId::Comal).usesCpmSettings,
                "only Z80 runs take the CP/M settings");
    PASS();
}

int main()
{
    const std::filesystem::path tmpDir = std::filesystem::temp_directory_path() / "opencomal-z80-tests";
    std::error_code ec;
    std::filesystem::create_directories(tmpDir, ec);

    std::cout << "Running Z80 backend BDOS tests\n";
    test_language_detection_by_extension();
    test_assemble_source_and_run(tmpDir);
    test_assembly_prefers_editor_buffer_over_disk_file(tmpDir);
    test_assemble_only_writes_com_next_to_source(tmpDir);
    test_hello_prints_four_times(tmpDir);
    test_load_checked_in_com_and_execute();
    test_bdos_console_read_uses_input_provider(tmpDir);
    test_assembly_breakpoint_hits_source_line(tmpDir);
    test_assembly_single_step_reports_instruction_lines(tmpDir);
    test_console_input_echo_roundtrip(tmpDir);
    test_bdos_file_and_misc_functions(tmpDir);
    test_bdos_uses_mapped_drive_folder(tmpDir);
    test_bdos_sequential_read_reports_eof(tmpDir);
    test_bdos_reached_through_redirected_vector(tmpDir);
    test_command_tail_and_default_fcbs(tmpDir);
    test_read_console_buffer_line_editing(tmpDir);
    test_console_status_returns_in_a_and_l(tmpDir);
    test_open_rejects_blank_fcb_and_ignores_case(tmpDir);
    test_run_ends_when_console_input_runs_out(tmpDir);
    test_bdos_file_write_search_rename_delete(tmpDir);
    test_bdos_disk_information(tmpDir);
    test_bios_jump_table(tmpDir);
    test_program_can_intercept_warm_boot(tmpDir);
    test_cpm3_console_and_return_code(tmpDir);
    test_cpm3_multi_sector_truncate_free_space(tmpDir);
    test_cpm3_parse_filename_and_date(tmpDir);
    test_cpm3_chain_to_program(tmpDir);
    test_cpm3_bios_entries(tmpDir);
    test_cpm3_system_control_block(tmpDir);
    test_ide_context_reports_cpm3(tmpDir);
    test_cpm3_rsx_calls_and_warm_boot_hook(tmpDir);

    std::cout << "Passed: " << gPassed << " Failed: " << gFailed << "\n";
    return gFailed == 0 ? 0 : 1;
}
