#pragma once
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

struct Instruction;
class MemoryManager;
using VarMap = std::unordered_map<std::string, std::uint16_t>;

struct PageTableEntry {
    std::uint32_t frame = 0;
    bool valid = false;
    bool dirty = false;
    bool swapped = false;
};

enum class ExecResult {
    Executed,
    PageFault,
    AccessViolation
};

struct Frame {
    std::vector<std::unique_ptr<Instruction>> *body; // for loop instructions
    std::size_t next_instruction = 0; // current index in the for loop
    std::uint16_t remaining;          // remaining loops
};

struct Process {
    std::string name;
    std::uint64_t id;
    std::uint16_t sleepTicks = 0;
    std::uint64_t totalLOC = 0;
    std::uint64_t executedLOC = 0;
    std::tm creationTime;
    std::uint32_t memorySize = 0;
    std::uint32_t memPerFrame = 0;
    std::uint32_t numPages = 0;
    bool accessedInvalidMemory = false;
    std::string accessViolationTimestamp; // <HH:MM:SS> format
    std::string invalidMemoryAccessed;    // hex format
    int executingCore = -1;
    std::vector<PageTableEntry> pageTable;
    std::uint32_t lastFaultPage = 0;
    MemoryManager *memMgr = nullptr;

    VarMap vars;
    std::vector<std::unique_ptr<Instruction>> program;
    std::vector<Frame> frames;
    std::vector<std::string> logs;

    Process(std::string name, std::uint64_t memorySize, std::uint64_t memPerFrame);
    ~Process() = default;

    void cleanupFrames();
    void pushFrame(std::vector<std::unique_ptr<Instruction>> &body,
                   std::uint16_t repeats);
    void addInstruction(std::unique_ptr<Instruction> instruction);
    ExecResult execInstruction(MemoryManager *mgr = nullptr);

    bool readMem(std::uint32_t address, std::uint16_t &out) const;
    bool writeMem(std::uint32_t address, std::uint16_t value);
    void triggerAccessViolation(std::uint32_t address);
    std::size_t residentPages() const;

    bool finished() const { return frames.empty() && !accessedInvalidMemory; }

    static constexpr std::size_t MAX_VARIABLES = 32;

    bool setVar(const std::string &name, std::uint16_t val);
    std::uint16_t getVar(const std::string &name);
};