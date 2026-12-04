#include "instructions.h"
#include "memory.h"
#include "process.h"
#include <algorithm>
#include <iostream>
#include <memory>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>

Process::Process(std::string name, std::uint64_t memorySize, std::uint64_t memPerFrame)
    : name(std::move(name)),
      memorySize(static_cast<std::uint32_t>(memorySize)),
      memPerFrame(static_cast<std::uint32_t>(memPerFrame)),
      numPages(memPerFrame > 0
                   ? static_cast<std::uint32_t>(
                         std::max<std::uint64_t>(1, (memorySize + memPerFrame - 1) / memPerFrame))
                   : 1),
      pageTable(numPages) {}

bool Process::readMem(std::uint32_t address, std::uint16_t &out) const {
    if (!memMgr)
        return false;
    return memMgr->readUint16(*this, address, out);
}

bool Process::writeMem(std::uint32_t address, std::uint16_t value) {
    if (!memMgr)
        return false;
    return memMgr->writeUint16(*this, address, value);
}

std::size_t Process::residentPages() const {
    std::size_t count = 0;
    for (const auto &pte : pageTable) {
        if (pte.valid)
            count++;
    }
    return count;
}

void Process::triggerAccessViolation(std::uint32_t address) {
    accessedInvalidMemory = true;

    std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm local = *std::localtime(&now);
    std::ostringstream time;
    time << std::put_time(&local, "%H:%M:%S");
    accessViolationTimestamp = time.str();

    std::ostringstream addr;
    addr << "0x" << std::hex << address;
    invalidMemoryAccessed = addr.str();
}

ExecResult Process::execInstruction(MemoryManager *mgr) {
    if (mgr)
        memMgr = mgr;
    if (accessedInvalidMemory)
        return ExecResult::AccessViolation;
    while (!frames.empty()) {
        Frame &f = frames.back();
        Instruction *i = (*f.body)[f.next_instruction].get();

        if (memMgr) {
            for (std::uint32_t page : i->requiredPages(*this)) {
                if (page < pageTable.size() && !pageTable[page].valid) {
                    lastFaultPage = page;
                    return ExecResult::PageFault;
                }
            }
        }

        f.next_instruction++;
        // increase before execution because the ForInstruction can add frames
        // and shift the frame list to make the index inaccurate

        bool control = i->isControl();
        i->execute();
        if (accessedInvalidMemory)
            return ExecResult::AccessViolation;
        if (!control) {
            executedLOC++;
        }
        cleanupFrames();
        if (!control) {
            return ExecResult::Executed;
        }
    }
    return ExecResult::Executed;
}

void Process::cleanupFrames() {
    while (!frames.empty()) {
        Frame &f = frames.back();
        if (f.next_instruction < f.body->size()) {
            return;
            // there's still remaining instructions in this pass, don't run cleanup yet
        }

        if (f.remaining > 1) {
            f.remaining--;
            f.next_instruction = 0;
            // move onto the next pass by decreasing remaining and resetting next instruction pointer
        } else {
            frames.pop_back();
            // final pass done, fully remove current frame
        }
    }
}

void Process::pushFrame(std::vector<std::unique_ptr<Instruction>> &body,
                        std::uint16_t repeats) {
    if (repeats == 0 || body.empty())
        return; // exit once no more instructions are there
    frames.push_back(Frame{&body, 0, repeats});
}

void Process::addInstruction(std::unique_ptr<Instruction> instruction) {
    totalLOC += instruction->getLOC();
    program.push_back(std::move(instruction));
}

bool Process::setVar(const std::string &name, std::uint16_t val) {
    auto it = vars.find(name);

    if (it != vars.end()) {
        it->second = val;
        return true;
    }

    if (vars.size() >= MAX_VARIABLES) {
        return false;
    }
    
    vars.emplace(name, val);
    return true;
}

std::uint16_t Process::getVar(const std::string &name) {
    auto it = vars.find(name);

    if (it != vars.end()) {
        return it->second;
    }

    setVar(name, 0);
    return 0; // if the var doesn't exist
}