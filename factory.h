#pragma once
#include "instructions.h"
#include <memory>
#include <optional>

int randInt(int min, int max);

bool parseCustomInstructions(std::weak_ptr<Process> process, const std::string &rawInstructions,
                                std::vector<std::unique_ptr<Instruction>> &outInstructions);



std::unique_ptr<Instruction>
makeRandomInstruction(std::weak_ptr<Process> process, const std::string &name,
                      int maxDepth, std::uint64_t memorySize, std::uint64_t memPerFrame,
                      std::optional<std::string> customMsg = std::nullopt);

std::shared_ptr<Process>
makeProcess(std::uint64_t *nextProcessId, const std::string &name,
            std::uint64_t minInstructions, std::uint64_t maxInstructions,
            std::uint64_t memorySize, std::uint64_t memPerFrame,
            std::optional<std::string> customMsg = std::nullopt);

std::unique_ptr<Instruction>
makeAltPrintAdd(std::weak_ptr<Process> process, const std::string &name,
                int maxDepth, std::optional<std::string> customMsg, int *ctr);

std::shared_ptr<Process>
    makeCustomProcess(std::uint64_t *nextProcessId, const std::string &name,
                  std::uint64_t memorySize, std::uint64_t memPerFrame,
                  const std::string &rawInstructions);