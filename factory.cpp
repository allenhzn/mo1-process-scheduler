#include "factory.h"
#include "instructions.h"
#include "process.h"
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <variant>
#include <thread>
#include <vector>

namespace {

std::mt19937 &rng() {
    static std::mt19937 gen{std::random_device{}()};
    return gen;
}

std::string randVarName() { return "var" + std::to_string(randInt(1, 32)); }

VarChoice randOperand() {
    if (randInt(0, 1) == 0)
        return VarChoice{randVarName()};
    return VarChoice{static_cast<std::uint16_t>(randInt(0, 100))};
}

std::vector<std::string_view> split(std::string_view str, char delim) {
    std::vector<std::string_view> result;
    size_t start = 0;
    size_t end = str.find(delim);

    while (end != std::string_view::npos) {
        result.push_back(str.substr(start, end - start));
        start = end + 1;
        end = str.find(delim, start);
    }

    result.push_back(str.substr(start));
    return result;
}

std::string trim(const std::string &s) {
    size_t start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) 
        return "";
    size_t end = s.find_last_not_of(" \t\r\n");
    return s.substr(start, end - start + 1);
}

bool parseU16(const std::string &s, std::uint16_t &out) {
    if (s.empty()) 
        return false;
    for (char c : s) {
        if (!std::isdigit(static_cast<unsigned char>(c))) 
            return false;
    }
    try {
        unsigned long val = std::stoul(s);
        if (val > 65535) 
            return false;
        out = static_cast<std::uint16_t>(val);
        return true;
    } catch (...) {
        return false;
    }
}

VarChoice parseVarChoice(const std::string &token) {
    std::uint16_t num = 0;
    if (parseU16(token, num)) 
        return VarChoice{num};
    return VarChoice{token};
}

bool parseHexAddress(const std::string &s, std::uint32_t &out) {
    if (s.size() < 3 || s.size() > 10 || s[0] != '0' || (s[1] != 'x' && s[1] != 'X'))
        return false;
    for (std::size_t i = 2; i < s.size(); i++)
        if (!std::isxdigit(static_cast<unsigned char>(s[i])))
            return false;
    out = static_cast<std::uint32_t>(std::stoul(s.substr(2), nullptr, 16));
    return true;
}

std::vector<std::string> splitStatements(const std::string &raw) {
    std::vector<std::string> statements;
    std::string current;
    bool inQuotes = false;

    for (char ch : raw) {
        if (ch == '"') {
            inQuotes = !inQuotes;
            current += ch;
        } else if (ch == ';' && !inQuotes) {
            std::string cleaned = trim(current);
            if (!cleaned.empty()) {
                statements.push_back(cleaned);
            }
            current.clear();
        } else {
            current += ch;
        }
    }

    // Check for an unclosed quote at the end of the string
    if (inQuotes) {
        return {}; // returning empty will fail statements.empty()
    }

    std::string cleaned = trim(current);
    if (!cleaned.empty()) {
        statements.push_back(cleaned);
    }
    return statements;
}

bool isValidVarName(const std::string &s) {
    if (s.empty())
        return false;

    if (s.find_first_of(" \t\r\n") != std::string::npos)
        return false;

    unsigned char first = static_cast<unsigned char>(s[0]);
    if (!std::isalpha(first) && s[0] != '_')
        return false;
    for (char ch : s) {
        unsigned char c = static_cast<unsigned char>(ch);
        if (!std::isalnum(c) && ch != '_')
            return false;
    }
    return true;
}

} // namespace

int randInt(int min, int max) {
    return std::uniform_int_distribution<int>(min, max)(rng());
}

bool parseCustomInstructions(
    std::weak_ptr<Process> process,
    const std::string &rawInstructions,
    std::vector<std::unique_ptr<Instruction>> &outInstructions) {

    std::vector<std::string> statements = splitStatements(rawInstructions);

    if (statements.empty() || statements.size() > 50) {
        return false;
    }

    for (const auto &stmt : statements) {
        // Handle PRINT("msg" + var) or PRINT("msg")
        if (stmt.rfind("PRINT", 0) == 0) {
            size_t openParen = stmt.find('(');
            size_t closeParen = stmt.rfind(')');
            if (openParen == std::string::npos || closeParen == std::string::npos || closeParen <= openParen)
                return false;

            std::string inner = trim(stmt.substr(openParen + 1, closeParen - openParen - 1));
            for (size_t pos = 0; (pos = inner.find("\\\"", pos)) != std::string::npos; pos++)
                inner.erase(pos, 1);
            size_t q1 = inner.find('"');
            size_t q2 = inner.find('"', q1 + 1);
            if (q1 == std::string::npos || q2 == std::string::npos)
                return false;

            std::string stringComponent = inner.substr(q1 + 1, q2 - q1 - 1);
            std::string plusWithVarComponent = trim(inner.substr(q2 + 1));

            if (plusWithVarComponent.empty()) {
                outInstructions.push_back(std::make_unique<PrintInstruction>(process, stringComponent));
            } else if (plusWithVarComponent[0] == '+') {
                std::string varName = trim(plusWithVarComponent.substr(1));
                if (!isValidVarName(varName)) 
                    return false;
                outInstructions.push_back(std::make_unique<PrintInstruction>(process, stringComponent, varName));
            } else {
                return false;
            }
            continue;
        }

        bool isWrite = stmt.rfind("WRITE", 0) == 0;
        bool isRead = stmt.rfind("READ", 0) == 0;
        if (isWrite || isRead) {
            std::string rest = trim(stmt.substr(isWrite ? 5 : 4));
            if (rest.empty())
                return false;
            if (rest.front() == '(') {
                if (rest.back() != ')')
                    return false;
                rest = rest.substr(1, rest.size() - 2);
            } else if (stmt[isWrite ? 5 : 4] != ' ' && stmt[isWrite ? 5 : 4] != '\t') {
                return false;
            }
            for (char &ch : rest)
                if (ch == ',')
                    ch = ' ';

            std::istringstream args(rest);
            std::vector<std::string> a;
            std::string tok;
            while (args >> tok)
                a.push_back(tok);
            if (a.size() != 2)
                return false;

            std::uint32_t addr = 0;
            if (isWrite) {
                if (!parseHexAddress(a[0], addr))
                    return false;
                VarChoice val = parseVarChoice(a[1]);
                if (std::holds_alternative<std::string>(val)
                    && !isValidVarName(std::get<std::string>(val)))
                    return false;
                outInstructions.push_back(std::make_unique<WriteInstruction>(process, addr, val));
            } else {
                if (!isValidVarName(a[0]) || !parseHexAddress(a[1], addr))
                    return false;
                outInstructions.push_back(std::make_unique<ReadInstruction>(process, a[0], addr));
            }
            continue;
        }

        // Tokenize space-separated instructions: DECLARE, ADD, SUB
        std::istringstream iss(stmt);
        std::vector<std::string> tokens;
        std::string t;
        while (iss >> t) 
            tokens.push_back(t);

        if (tokens.empty()) 
            return false;

        if (tokens[0] == "DECLARE" && tokens.size() == 3) {
            if (!isValidVarName(tokens[1]))
                return false;

            std::uint16_t val = 0;
            if (!parseU16(tokens[2], val)) 
                return false;

            outInstructions.push_back(
                std::make_unique<DeclareInstruction>(process, Variable(tokens[1], val)));
        } else if (tokens[0] == "ADD" && tokens.size() == 4) {
            if (!isValidVarName(tokens[1]))
                return false;

            outInstructions.push_back(
                std::make_unique<AddInstruction>(process, tokens[1], parseVarChoice(tokens[2]), parseVarChoice(tokens[3])));
        } else if (tokens[0] == "SUB" && tokens.size() == 4) {
            if (!isValidVarName(tokens[1]))
                return false;
                
            outInstructions.push_back(
                std::make_unique<SubInstruction>(process, tokens[1], parseVarChoice(tokens[2]), parseVarChoice(tokens[3])));
        } else {
            return false;
        }
    }

    return true;
}

std::unique_ptr<Instruction>
makeRandomInstruction(std::weak_ptr<Process> process, const std::string &name,
                      int maxDepth, std::uint64_t memorySize, std::uint64_t memPerFrame,
                      std::optional<std::string> customMsg) {
    int choice = randInt(0, maxDepth > 0 ? 7 : 6);
    // only generates FOR instructions up to the maximum recursion depth
    switch (choice) {
    case 0:
        return std::make_unique<PrintInstruction>(
            process,
            customMsg ? *customMsg : "Hello world from " + name + "!");
    case 1:
        return std::make_unique<DeclareInstruction>(
            process, Variable(randVarName(),
                              static_cast<std::uint16_t>(randInt(0, 100))));
    case 2:
        return std::make_unique<AddInstruction>(process, randVarName(),
                                                randOperand(), randOperand());
    case 3:
        return std::make_unique<SubInstruction>(process, randVarName(),
                                                randOperand(), randOperand());
    case 4:
        return std::make_unique<SleepInstruction>(
            process, static_cast<std::uint8_t>(randInt(1, 5)));
    case 5:
        return std::make_unique<WriteInstruction>(
            process, static_cast<std::uint32_t>(randInt(0, static_cast<int>(memorySize / 2) - 1) * 2),
            randOperand());
    case 6:
        return std::make_unique<ReadInstruction>(
            process, randVarName(),
            static_cast<std::uint32_t>(randInt(0, static_cast<int>(memorySize / 2) - 1) * 2));
    default: {
        std::vector<std::unique_ptr<Instruction>> body;
        int n = randInt(1, 3);
        for (int i = 0; i < n; ++i)
            body.push_back(
                makeRandomInstruction(process, name, maxDepth - 1, memorySize, memPerFrame, customMsg));
        return std::make_unique<ForInstruction>(
            process, std::move(body),
            static_cast<std::uint16_t>(randInt(2, 4)));
    }
    }
}

std::unique_ptr<Instruction>
makeAltPrintAdd(std::weak_ptr<Process> process, const std::string &name,
                int maxDepth, std::optional<std::string> customMsg, int *ctr) {

    if (auto p = process.lock()) {
        switch (*ctr % 2) {
        case 0:
            return std::make_unique<PrintInstruction>(process,
                                                      "Value from: ", "x");
        case 1:
            return std::make_unique<AddInstruction>(
                process, "x", "x", static_cast<uint16_t>(randInt(1, 10)));
        }
    }
    return nullptr;
}

std::shared_ptr<Process> makeProcess(std::uint64_t *nextProcessId,
                                     const std::string &name,
                                     std::uint64_t minInstructions,
                                     std::uint64_t maxInstructions,
                                     std::uint64_t memorySize,
                                     std::uint64_t memPerFrame,
                                     std::optional<std::string> customMsg) {
    auto process = std::make_shared<Process>(name, memorySize, memPerFrame);
    std::weak_ptr<Process> weak = process;

    std::uint64_t target = std::uniform_int_distribution<std::uint64_t>(
        minInstructions, maxInstructions)(rng());

    std::uint64_t total = 0;
    while (total < target) {
        auto i = makeRandomInstruction(
            weak, name, (target - total > 50) ? 2 : 0, memorySize, memPerFrame, customMsg);
        if (total + static_cast<std::uint64_t>(i->getLOC()) > target)
            i = makeRandomInstruction(weak, name, 0, memorySize, memPerFrame, customMsg);
        total += static_cast<std::uint64_t>(i->getLOC());
        // if we get close enough to the limit just start making non-for loop instructions so we guarantee
        // following the LOC constraints

        process->addInstruction(std::move(i));
    }

    // auto parts = split(name, '_');

    // if (parts.front() == "testCustomMsg" && parts.size() == 3) {
    //     auto name = std::string(parts[1]);
    //     auto valString = std::string(parts[2]);
    //     uint16_t val = 0;
    //     std::stringstream ss;

    //     ss << "The value of custom variable " << name
    //        << " is: " << std::to_string(val);

    //     auto [ptr, ec] = std::from_chars(
    //         valString.data(), valString.data() + valString.size(), val);
    //     if (ec == std::errc()) {
    //         process->addInstruction(std::make_unique<DeclareInstruction>(
    //             weak, Variable(name, val)));
    //         process->addInstruction(
    //             std::make_unique<PrintInstruction>(weak, ss.str(), name));
    //     }
    // }

    process->pushFrame(process->program, 1);
    process->id = (*nextProcessId)++;
    // process->vars.try_emplace("x", 0);

    auto now = std::chrono::system_clock::now();
    std::time_t now_time_t = std::chrono::system_clock::to_time_t(now);
    process->creationTime = *std::localtime(&now_time_t);
    return process;
}

std::shared_ptr<Process> makeCustomProcess(std::uint64_t *nextProcessId,
                                           const std::string &name,
                                           std::uint64_t memorySize,
                                           std::uint64_t memPerFrame,
                                           const std::string &rawInstructions) {
    auto process = std::make_shared<Process>(name, memorySize, memPerFrame);
    std::vector<std::unique_ptr<Instruction>> parsed;

    if (!parseCustomInstructions(process, rawInstructions, parsed)) {
        return nullptr;
    }

    for (auto &inst : parsed) {
        process->addInstruction(std::move(inst));
    }

    process->pushFrame(process->program, 1);
    process->id = (*nextProcessId)++;

    auto now = std::chrono::system_clock::now();
    std::time_t now_time_t = std::chrono::system_clock::to_time_t(now);
    process->creationTime = *std::localtime(&now_time_t);
    return process;
}