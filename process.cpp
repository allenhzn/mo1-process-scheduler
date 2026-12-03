#include "instructions.h"
#include "process.h"
#include <iostream>
#include <memory>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>

Process::Process(std::string name, std::uint64_t memorySize, std::uint64_t memPerFrame)
    : name(std::move(name)),
      memorySize(memorySize),
      numPages(memPerFrame > 0 ? memorySize / memPerFrame : 0),
      memory(memorySize, 0) {}

bool Process::readMem(std::uint32_t address, std::uint16_t &out) const {
    if (static_cast<std::uint64_t>(address) + 2 > memory.size())
        return false;
    out = static_cast<std::uint16_t>(memory[address] | (memory[address + 1] << 8));
    return true;
}

bool Process::writeMem(std::uint32_t address, std::uint16_t value) {
    if (static_cast<std::uint64_t>(address) + 2 > memory.size())
        return false;
    memory[address] = static_cast<std::uint8_t>(value & 0xFF);
    memory[address + 1] = static_cast<std::uint8_t>(value >> 8);
    return true;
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

void Process::execInstruction() {
    if (accessedInvalidMemory)
        return;
    while (!frames.empty()) {
        Frame &f = frames.back();
        Instruction *i = (*f.body)[f.next_instruction].get();
        f.next_instruction++;
        // increase before execution because the ForInstruction can add frames
        // and shift the frame list to make the index inaccurate

        bool control = i->isControl();
        i->execute();
        if (accessedInvalidMemory)
            return;
        if (!control) {
            executedLOC++;
        }
        cleanupFrames();
        if (!control) {
            return;
        }
    }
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