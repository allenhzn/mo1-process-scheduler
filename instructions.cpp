#include "instructions.h"
#include "process.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <variant>
#include <vector>


std::uint64_t PrintInstruction::getLOC() { return 1; }
std::uint64_t DeclareInstruction::getLOC() { return 1; }
std::uint64_t AddInstruction::getLOC() { return 1; }
std::uint64_t SubInstruction::getLOC() { return 1; }
std::uint64_t SleepInstruction::getLOC() { return 1; }
std::uint64_t WriteInstruction::getLOC() { return 1; }
std::uint64_t ReadInstruction::getLOC() { return 1; }

namespace {
void addUniquePage(std::vector<std::uint32_t> &pages, std::uint32_t page) {
    if (std::find(pages.begin(), pages.end(), page) == pages.end())
        pages.push_back(page);
}
} // namespace

std::vector<std::uint32_t> PrintInstruction::requiredPages(const Process &) const {
    if (varName.has_value())
        return {0};
    return {};
}

std::vector<std::uint32_t> DeclareInstruction::requiredPages(const Process &) const {
    return {0};
}

std::vector<std::uint32_t> AddInstruction::requiredPages(const Process &) const {
    return {0};
}

std::vector<std::uint32_t> SubInstruction::requiredPages(const Process &) const {
    return {0};
}

std::vector<std::uint32_t> WriteInstruction::requiredPages(const Process &p) const {
    if (static_cast<std::uint64_t>(address) + 2 > p.memorySize || p.memPerFrame == 0)
        return {};
    std::vector<std::uint32_t> pages;
    if (std::holds_alternative<std::string>(value))
        addUniquePage(pages, 0);
    addUniquePage(pages, address / p.memPerFrame);
    addUniquePage(pages, (address + 1) / p.memPerFrame);
    return pages;
}

std::vector<std::uint32_t> ReadInstruction::requiredPages(const Process &p) const {
    if (static_cast<std::uint64_t>(address) + 2 > p.memorySize || p.memPerFrame == 0)
        return {};
    std::vector<std::uint32_t> pages;
    addUniquePage(pages, 0);
    addUniquePage(pages, address / p.memPerFrame);
    addUniquePage(pages, (address + 1) / p.memPerFrame);
    return pages;
}

PrintInstruction::PrintInstruction(std::weak_ptr<Process> process,
                                   std::string msg,
                                   std::optional<std::string> varName)
    : Instruction(std::move(process)), msg(std::move(msg)), varName(std::move(varName)) {}

void PrintInstruction::execute() {
    if (auto p = process.lock()) {
        auto now = std::chrono::system_clock::now();
        std::time_t now_time_t = std::chrono::system_clock::to_time_t(now);
        std::tm local_tm = *std::localtime(&now_time_t);
        std::ostringstream oss;
        std::string value;

        if (varName) {
            value = std::to_string(p->getVar(*varName));
        } else {
            value = "";
        }

        oss << std::put_time(&local_tm, "(%m/%d/%Y %I:%M:%S %p) ")
            << " Core:" << p->executingCore << "  " << '"' << msg << value
            << '"';
        p->logs.emplace_back(oss.str());
    } else {
        // process has been removed
    }
}

DeclareInstruction::DeclareInstruction(std::weak_ptr<Process> process,
                                       Variable var)
    : Instruction(std::move(process)), var(var) {}

void DeclareInstruction::execute() {
    if (auto p = process.lock()) {
        p->setVar(var.first, var.second);
    } else {
        // process has been removed
    }
};

AddInstruction::AddInstruction(std::weak_ptr<Process> process, std::string var1,
                               VarChoice val2, VarChoice val3)
    : Instruction(std::move(process)), var1(var1), val2(val2), val3(val3) {}

void AddInstruction::execute() {
    if (auto p = process.lock()) {
        uint16_t a = std::holds_alternative<std::string>(val2)
                         ? p->getVar(std::get<std::string>(val2))
                         : std::get<uint16_t>(val2);

        uint16_t b = std::holds_alternative<std::string>(val3)
                         ? p->getVar(std::get<std::string>(val3))
                         : std::get<uint16_t>(val3);

        auto result = static_cast<std::uint16_t>(
            std::min<int>(static_cast<int>(a) + static_cast<int>(b),
                          std::numeric_limits<std::uint16_t>::max()));

        p->setVar(var1, result);
    }
};

SubInstruction::SubInstruction(std::weak_ptr<Process> process, std::string var1,
                               VarChoice val2, VarChoice val3)
    : Instruction(std::move(process)), var1(var1), val2(val2), val3(val3) {}

void SubInstruction::execute() {
    if (auto p = process.lock()) {
        uint16_t a = std::holds_alternative<std::string>(val2)
                         ? p->getVar(std::get<std::string>(val2))
                         : std::get<uint16_t>(val2);

        uint16_t b = std::holds_alternative<std::string>(val3)
                         ? p->getVar(std::get<std::string>(val3))
                         : std::get<uint16_t>(val3);

        auto result = static_cast<std::uint16_t>(
            std::max(0, static_cast<int>(a) - static_cast<int>(b)));

        p->setVar(var1, result);
    }
}

SleepInstruction::SleepInstruction(std::weak_ptr<Process> process,
                                   std::uint8_t ticks)
    : Instruction(std::move(process)), ticks(ticks) {};

void SleepInstruction::execute() {
    if (auto p = process.lock()) {
        p->sleepTicks += ticks;
    } else {
        // process has been removed
    }
}

WriteInstruction::WriteInstruction(std::weak_ptr<Process> process,
                                   std::uint32_t address, VarChoice value)
    : Instruction(std::move(process)), address(address), value(std::move(value)) {}

void WriteInstruction::execute() {
    if (auto p = process.lock()) {
        std::uint16_t v = std::holds_alternative<std::string>(value)
                              ? p->getVar(std::get<std::string>(value))
                              : std::get<std::uint16_t>(value);
        if (!p->writeMem(address, v))
            p->triggerAccessViolation(address);
    }
}
ReadInstruction::ReadInstruction(std::weak_ptr<Process> process,
                                 std::string var, std::uint32_t address)
    : Instruction(std::move(process)), var(std::move(var)), address(address) {}

void ReadInstruction::execute() {
    if (auto p = process.lock()) {
        std::uint16_t v = 0;
        if (!p->readMem(address, v)) {
            p->triggerAccessViolation(address);
            return;
        }
        p->setVar(var, v);
    }
}

ForInstruction::ForInstruction(std::weak_ptr<Process> process,
                               std::vector<std::unique_ptr<Instruction>> body,
                               std::uint16_t repeats)
    : Instruction(std::move(process)), body(std::move(body)), repeats(repeats) {
}

void ForInstruction::execute() {
    if (auto p = process.lock()) {
        p->pushFrame(body, repeats);
    } else {
        // process has been removed
    }
}

std::uint64_t ForInstruction::getLOC() {
    int total = 0;
    for (auto &inst : body)
        total += inst->getLOC();
    return total * repeats;
}