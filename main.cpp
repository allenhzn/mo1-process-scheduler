#include "core.h"
#include "factory.h"
#include "instructions.h"
#include "memory.h"
#include "process.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <list>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <vector>
#include <random>
#include <cmath>

struct Config {
    int num_cpu;                      // 1 - 128
    std::string scheduler;            // fcfs or rr
    std::uint64_t quantum_cycles;     // 1 - 2^32
    std::uint64_t batch_process_freq; // 1 - 2^32
    std::uint64_t min_ins;            // 1 - 2^32
    std::uint64_t max_ins;            // 1 - 2^32
    std::uint64_t delays_per_exec;    // 0 - 2^32
    std::uint64_t max_overall_mem;    // 2^6 - 2^16
    std::uint64_t mem_per_frame;      // 2^6 - 2^16
    std::uint64_t min_mem_per_proc;   // 2^6 - 2^16
    std::uint64_t max_mem_per_proc;   // 2^6 - 2^16
    std::uint64_t num_frames;         // max_overall_mem / mem_per_frame
    bool strict_quantum = false;
    // ok added this because of the quantum behavior with round robin and the instruction delay
    // strict means round robin can preempt during instruction delay, false means it only preempts after
    // actually executing an instruction
};

namespace {

constexpr std::uint64_t MAX_U32_PLUS = 4294967296ULL; // 2^32
constexpr std::uint64_t MIN_MEM = 64ULL; // 2^6
constexpr std::uint64_t MAX_MEM = 65536ULL; // 2^16

// digits only so that -1 doesnt wrap. overflow saturates to UINT64_MAX
bool parseUInt(const std::string &text, std::uint64_t &out) {
    if (text.empty())
        return false;
    for (char ch : text)
        if (!std::isdigit(static_cast<unsigned char>(ch)))
            return false;
    try {
        out = std::stoull(text);
    } catch (const std::out_of_range &) {
        out = UINT64_MAX;
    }
    return true;
}

std::uint64_t clampWarn(const std::string &key, std::uint64_t value,
                        std::uint64_t lo, std::uint64_t hi) {
    std::uint64_t clamped = std::min(std::max(value, lo), hi);
    if (clamped != value)
        std::cout << "Warning: " << key << " out of range [" << lo << ", " << hi
                  << "], using " << clamped << "\n";
    return clamped;
}

bool powerOfTwo(std::uint64_t configValue) { return configValue > 0 && (configValue & (configValue - 1)) == 0; }

bool validMemorySize(std::uint64_t configValue) { return configValue >= MIN_MEM && configValue <= MAX_MEM; }

std::uint64_t rollMemorySize(std::uint64_t minMem, std::uint64_t maxMem) {
    int minExp = std::log2(minMem);
    int maxExp = std::log2(maxMem);

    return 1ULL << randInt(minExp, maxExp);
}

} // namespace

// reads config.txt, ONLY lines in the form of "<key> <value>". returns nullopt if config is unusable
std::optional<Config> loadConfig(const std::string &path) {
    std::ifstream file(path);
    if (!file) {
        std::cout << "Could not open " << path << "\n";
        return std::nullopt;
    }

    Config cfg{};
    std::unordered_map<std::string, std::string> raw;
    const std::vector<std::string> keys = {
        "num-cpu", "scheduler", "quantum-cycles", "batch-process-freq",
        "min-ins", "max-ins",   "delays-per-exec", "max-overall-mem",
        "mem-per-frame", "min-mem-per-proc", "max-mem-per-proc"};

    std::string line;
    while (std::getline(file, line)) {
        std::istringstream iss(line);
        std::string key, value, extra;
        if (!(iss >> key >> value)) // blank line
            continue;
        if (std::find(keys.begin(), keys.end(), key)
            == keys.end()) // documentation text
            continue;
        if (iss >> extra)
            continue;
        raw[key] = value;
    }

    for (const auto &k : keys) {
        if (!raw.count(k)) {
            std::cout << "config.txt is missing '" << k << "'\n";
            return std::nullopt;
        }
    }

    std::string sched = raw["scheduler"];
    if (sched.size() >= 2 && sched.front() == '"' && sched.back() == '"')
        sched = sched.substr(1, sched.size() - 2);
    for (char &ch : sched)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (sched != "fcfs" && sched != "rr") {
        std::cout << "config.txt: scheduler must be \"fcfs\" or \"rr\"\n";
        return std::nullopt;
    }
    cfg.scheduler = sched;

    auto number = [&](const std::string &key, std::uint64_t lo,
                      std::uint64_t hi, std::uint64_t &out) {
        std::uint64_t v;
        if (!parseUInt(raw[key], v)) {
            std::cout << "config.txt: '" << key
                      << "' must be a non-negative integer\n";
            return false;
        }
        out = clampWarn(key, v, lo, hi);
        return true;
    };

    std::uint64_t cpus = 0;
    if (!number("num-cpu", 1, 128, cpus)
        || !number("quantum-cycles", 1, MAX_U32_PLUS, cfg.quantum_cycles)
        || !number("batch-process-freq", 1, MAX_U32_PLUS,
                   cfg.batch_process_freq)
        || !number("min-ins", 1, MAX_U32_PLUS, cfg.min_ins)
        || !number("max-ins", 1, MAX_U32_PLUS, cfg.max_ins)
        || !number("delays-per-exec", 0, MAX_U32_PLUS, cfg.delays_per_exec))
        return std::nullopt;

    auto parseMem = [&](const std::string &key, std::uint64_t &out) {
        std::uint64_t v;
        if (!parseUInt(raw[key], v)) {
            std::cout << "config.txt: '" << key
                        << "' must be a non-negative integer\n";
            return false;
        }
        out = v;
        return true;
    };

    if (!parseMem("max-overall-mem", cfg.max_overall_mem)
        || !parseMem("mem-per-frame", cfg.mem_per_frame)
        || !parseMem("min-mem-per-proc", cfg.min_mem_per_proc)
        || !parseMem("max-mem-per-proc", cfg.max_mem_per_proc))
        return std::nullopt;

    if (!powerOfTwo(cfg.max_overall_mem)
        || !powerOfTwo(cfg.mem_per_frame)
        || !powerOfTwo(cfg.min_mem_per_proc)
        || !powerOfTwo(cfg.max_mem_per_proc)) {

            std::cout << "Memory value in config.txt is not a power of 2\n";
            return std::nullopt;
        }
    
    if (!validMemorySize(cfg.max_overall_mem)
        || !validMemorySize(cfg.mem_per_frame)
        || !validMemorySize(cfg.min_mem_per_proc)
        || !validMemorySize(cfg.max_mem_per_proc)) {

            std::cout << "Memory value in config.txt is out of range [64, 65536]\n";
            return std::nullopt;
        }
        

    cfg.num_cpu = static_cast<int>(cpus);
    
    if (cfg.min_ins > cfg.max_ins) {
        std::cout << "Warning: min-ins > max-ins, swapping them\n";
        std::swap(cfg.min_ins, cfg.max_ins);
    }

    if (cfg.min_mem_per_proc > cfg.max_mem_per_proc) {
        std::cout << "Warning: min-mem-per-proc > max-mem-per-proc, swapping them\n";
        std::swap(cfg.min_mem_per_proc, cfg.max_mem_per_proc);
    }

    if (cfg.max_overall_mem < cfg.mem_per_frame) {
        std::cout << "config.txt: 'max-overall-mem' must be >= 'mem-per-frame'\n";
        return std::nullopt;
    }

    cfg.num_frames = cfg.max_overall_mem / cfg.mem_per_frame;

    return cfg;
}

struct SharedState {
    std::mutex m;
    std::unordered_map<std::string, std::shared_ptr<Process>> processes;
    std::deque<std::shared_ptr<Process>> ready;
    std::list<std::shared_ptr<Process>> sleeping;
    std::vector<std::shared_ptr<Process>> finished;
    // linked list for fast removes

    std::vector<Core> cores;
    Config config;
    MemoryManager mem;
    std::uint64_t tick = 0;
    std::uint64_t idleTicks = 0;
    std::uint64_t activeTicks = 0;
    std::uint64_t totalTicks = 0;
    std::uint64_t nextProcessId = 0;
    std::atomic<bool> running{true};
    std::atomic<bool> generating{false};

    explicit SharedState(Config cfg)
        : config(std::move(cfg)),
          mem(config.max_overall_mem, config.mem_per_frame) {}
};

void assignIdleCores(SharedState &s) {
    for (auto &core : s.cores) {
        if (!core.currentProcess && !s.ready.empty()) {
            core.currentProcess = std::move(s.ready.front());
            s.ready.pop_front();
            core.currentProcess->executingCore = core.id;
            core.quantumUsed = 0;
            core.executionDelay = 0;
        }
    }
}

void cpuTick(SharedState &s) {
    for (auto it = s.sleeping.begin(); it != s.sleeping.end();) {
        if (--(*it)->sleepTicks == 0) {
            s.ready.push_back(*it);
            it = s.sleeping.erase(it);
        } else {
            it++;
        }
    }
    // wake sleeping processes

    assignIdleCores(s);
    // assign processes to active cores

    for (auto &core : s.cores) {
        s.totalTicks++;
        if (!core.currentProcess) {
            s.idleTicks++;
            continue;
        }
        s.activeTicks++;

        bool release = false;
        bool didExecute = false;
        auto &p = core.currentProcess;
        if (core.executionDelay > 0) {
            core.executionDelay--;
            core.quantumUsed++;
            // final verdict uhhh yeah the delay burns a quantum why not lol
        } else {
            didExecute = true;
            ExecResult res = p->execInstruction(&s.mem);
            core.quantumUsed++;
            if (res == ExecResult::PageFault) {
                s.mem.handlePageFault(p, p->lastFaultPage);
            } else {
                core.executionDelay = s.config.delays_per_exec;
                if (p->accessedInvalidMemory) {
                    s.mem.freeProcessFrames(p);
                    release = true;
                } else if (p->finished()) {
                    s.mem.freeProcessFrames(p);
                    s.finished.push_back(p);
                    release = true;
                } else if (p->sleepTicks > 0) {
                    s.sleeping.push_back(p);
                    release = true;
                }
            }
        }

        if (!release && s.config.scheduler == "rr"
            && core.quantumUsed >= s.config.quantum_cycles
            && (s.config.strict_quantum || didExecute)) {
            s.ready.push_back(p);
            release = true;
        }

        if (release)
            core.currentProcess.reset();
    }

    if (s.generating && s.config.batch_process_freq > 0
        && s.tick % s.config.batch_process_freq == 0) {

        while (s.processes.count("p" + std::to_string(s.nextProcessId)))
            s.nextProcessId++;
        // skip ids whose p<id> name was already taken via screen -s
        std::string name = "p" + std::to_string(s.nextProcessId);
        
        std::uint64_t memSize = rollMemorySize(s.config.min_mem_per_proc, s.config.max_mem_per_proc);

        auto p = makeProcess(&s.nextProcessId, name, s.config.min_ins,
                             s.config.max_ins, memSize, s.config.mem_per_frame);
        // yes next process id is incremented inside makeProcess instead
        // because you can manually insert processes with specific names using screen -s

        s.processes[name] = p;
        s.ready.push_back(p);
    }
    // process gen comes at the end of the CPU cycle

    assignIdleCores(s);
    s.tick++;
}

void writeProcessInfo(std::ostream &out,
                      const std::shared_ptr<Process> process) {

    std::stringstream logs;

    size_t len = 0;
    for (const auto &s : process->logs) {
        len += s.length();
    }

    std::string logString;
    logString.reserve(len);

    for (const auto &s : process->logs) {
        logString.append(s + "\n");
    }

    out << "Process name: " << process->name << "\n"
        << "ID: " << process->id << "\nLogs:\n"
        << logString << "\n"
        << "Current instruction line: " << process->executedLOC << "\n"
        << "Lines of code: " << process->totalLOC << "\n";

    if (process->finished())
        out << "\nFinished!\n";
}

void writeReport(std::ostream &out, const SharedState &s) {

    std::stringstream running;
    std::stringstream finished;

    constexpr int NAME_WIDTH = 15;
    constexpr int TIME_WIDTH = 28;
    constexpr int STATUS_WIDTH = 15;
    constexpr int LOC_WIDTH = 12;

    std::size_t busy = 0;
    for (const auto &core : s.cores) {
        if (auto p = core.currentProcess) {
            busy++;
            std::stringstream timestamp;
            timestamp << std::put_time(&p->creationTime,
                                       "(%m/%d/%Y) %I:%M:%S %p");

            std::stringstream status;
            status << "Core: " << core.id;

            std::stringstream loc;
            loc << p->executedLOC << " / " << p->totalLOC;

            running << std::left << std::setw(NAME_WIDTH) << p->name
                    << std::left << std::setw(TIME_WIDTH) << timestamp.str()
                    << std::left << std::setw(STATUS_WIDTH) << status.str()
                    << std::left << std::setw(LOC_WIDTH) << loc.str() << "\n";
        }
    }

    for (const auto &p : s.finished) {
        std::stringstream timestamp;
        timestamp << std::put_time(&p->creationTime, "(%m/%d/%Y) %I:%M:%S %p");

        std::stringstream loc;
        loc << p->executedLOC << " / " << p->totalLOC;

        finished << std::left << std::setw(NAME_WIDTH) << p->name << std::left
                 << std::setw(TIME_WIDTH) << timestamp.str() << std::left
                 << std::setw(STATUS_WIDTH) << "Finished" << std::left
                 << std::setw(LOC_WIDTH) << loc.str() << "\n";
    }

    out << "CPU utilization: "
        << (busy / static_cast<float>(s.cores.size())) * 100 << "%\n"
        << "Cores used: " << busy << "\n"
        << "Cores available: " << s.cores.size() - busy << "\n"
        << "\n------------------------------------------------------------"
           "\n"
        << "Running processes:\n"
        << running.str() << "\n"
        << "Finished processes:\n"
        << finished.str()
        << "\n------------------------------------------------------------"
           "\n";
}

std::shared_ptr<Process> insertNewProcess(const std::string &name,
                                          std::uint64_t memorySize,
                                          SharedState &s) {
    auto p =
        makeProcess(&s.nextProcessId, name, s.config.min_ins, s.config.max_ins,
                        memorySize, s.config.mem_per_frame);
    s.processes[name] = p;
    s.ready.push_back(p);
    return p;
}

constexpr auto TICK_DURATION = std::chrono::milliseconds(1);

void schedulerLoop(SharedState &s) {
    while (s.running) {
        {
            std::lock_guard<std::mutex> lock(s.m);
            cpuTick(s);
        }
        // sleep OUTSIDE the lock so the console thread can grab the mutex
        std::this_thread::sleep_for(TICK_DURATION);
    }
}

void setGenerating(SharedState &s, bool on) {
    std::lock_guard<std::mutex> lock(s.m);
    s.generating = on;
}

std::uint64_t memoryUsedBytes(const SharedState &s) {
    return s.mem.usedBytes();
}

void writeProcessSmi(std::ostream &out, const SharedState &s) {
    const std::string thin(44, '-');
    const std::string thick(44, '=');

    std::size_t busy = 0;
    std::ostringstream procs;
    for (const auto &core : s.cores) {
        if (core.currentProcess)
            busy++;
    }
    for (const auto &kv : s.processes) {
        const auto &p = kv.second;
        std::size_t resPages = p->residentPages();
        if (resPages > 0) {
            procs << p->name << " " << (resPages * s.config.mem_per_frame) << "B\n";
        }
    }

    std::uint64_t used = memoryUsedBytes(s);
    std::uint64_t total = s.config.max_overall_mem;

    out << thin << "\n"
        << "| PROCESS-SMI V01.00 Driver Version: 01.00 |\n"
        << thin << "\n"
        << "CPU-Util: " << static_cast<int>(100.0 * busy / s.cores.size()) << "%\n"
        << "Memory Usage: " << used << "B / " << total << "B\n"
        << "Memory Util: " << static_cast<int>(100.0 * used / total) << "%\n"
        << "\n" << thick << "\n"
        << "Running processes and memory usage:\n"
        << thin << "\n"
        << procs.str()
        << thin << "\n";
}

std::string buildProcessSmi(SharedState &s) {
    std::ostringstream out;
    std::lock_guard<std::mutex> lock(s.m);
    writeProcessSmi(out, s);
    return out.str();
}

void writeVmstat(std::ostream &out, const SharedState &s) {
    std::uint64_t total = s.config.max_overall_mem;
    std::uint64_t used = memoryUsedBytes(s);
    std::uint64_t freeMem = total > used ? total - used : 0;

    out << "Total memory: " << total << " B\n"
        << "Used memory: " << used << " B\n"
        << "Free memory: " << freeMem << " B\n"
        << "Idle cpu ticks: " << s.idleTicks << "\n"
        << "Active cpu ticks: " << s.activeTicks << "\n"
        << "Total cpu ticks: " << s.totalTicks << "\n"
        << "Num paged in: " << s.mem.pagedIn() << "\n"
        << "Num paged out: " << s.mem.pagedOut() << "\n";
}

std::string buildVmstat(SharedState &s) {
    std::ostringstream out;
    std::lock_guard<std::mutex> lock(s.m);
    writeVmstat(out, s);
    return out.str();
}

std::string buildReport(SharedState &s) {
    std::ostringstream out;
    std::lock_guard<std::mutex> lock(s.m);
    writeReport(out, s);
    return out.str();
}

std::vector<std::string> splitTokens(const std::string &line) {
    std::istringstream iss(line);
    std::vector<std::string> tokens;
    std::string t;
    while (iss >> t)
        tokens.push_back(t);
    return tokens;
}

// 1-32 chars of letters, digits, '_' or '-'
bool isValidProcessName(const std::string &name) {
    if (name.empty() || name.size() > 32)
        return false;
    for (char ch : name)
        if (!std::isalnum(static_cast<unsigned char>(ch)) && ch != '_'
            && ch != '-')
            return false;
    return true;
}

// the per-process console. process-smi and exit
void screenSession(SharedState &s, const std::shared_ptr<Process> &p) {
    std::cout << "Attached to process '" << p->name
              << "'. Type 'process-smi' for info, 'exit' to return.\n";

    std::string line;
    while (true) {
        std::cout << "root:\\" << p->name << "> " << std::flush;
        if (!std::getline(std::cin, line))
            return; // EOF

        auto tokens = splitTokens(line);
        if (tokens.empty())
            continue;

        if (tokens[0] == "exit") {
            return;
        } else if (tokens[0] == "process-smi") {
            std::ostringstream out;
            {
                std::lock_guard<std::mutex> lock(s.m);
                writeProcessInfo(out, p);
            }
            std::cout << out.str();
        } else {
            std::cout << "Unknown command: " << tokens[0] << "\n";
        }
    }
}

// runs on its own thread. reads commands until "exit" or EOF
void consoleLoop() {
    std::unique_ptr<SharedState> state;
    std::thread scheduler;

    std::string line;
    while (true) {
        std::cout << "root:\\> " << std::flush;
        if (!std::getline(std::cin, line)) {
            std::cout << "\n"; // ctrl-d: treat as exit
            break;
        }

        auto tokens = splitTokens(line);
        if (tokens.empty())
            continue;
        const std::string &cmd = tokens[0];

        static const std::vector<std::string> noArgCommands = {
            "exit", "initialize", "scheduler-start", "scheduler-stop",
            "report-util", "process-smi", "vmstat"};
        if (tokens.size() > 1
            && std::find(noArgCommands.begin(), noArgCommands.end(), cmd)
                   != noArgCommands.end()) {
            std::cout << "'" << cmd << "' takes no arguments.\n";
            continue;
        }

        if (cmd == "exit") {
            break;
        }

        if (cmd == "initialize") {
            if (state) {
                std::cout << "Already initialized.\n";
                continue;
            }
            auto cfg = loadConfig("config.txt");
            if (!cfg)
                continue;
            state = std::make_unique<SharedState>(*cfg);
            state->cores.resize(static_cast<std::size_t>(cfg->num_cpu));
            for (std::size_t i = 0; i < state->cores.size(); i++)
                state->cores[i].id = static_cast<int>(i);
            scheduler = std::thread(schedulerLoop, std::ref(*state));
            std::cout << "Initialized with " << cfg->num_cpu << " CPUs ("
                      << cfg->scheduler << ").\n";
            continue;
        }

        if (!state) {
            std::cout << "Please run 'initialize' first.\n";
            continue;
        }

        if (cmd == "scheduler-start") {
            setGenerating(*state, true);
            std::cout << "Scheduler started: generating processes.\n";
            continue;
        }

        if (cmd == "scheduler-stop") {
            setGenerating(*state, false);
            std::cout << "Scheduler stopped: no longer generating processes.\n";
            continue;
        }

        if (cmd == "process-smi") {
            std::cout << buildProcessSmi(*state);
            continue;
        }

        if (cmd == "vmstat") {
            std::cout << buildVmstat(*state);
            continue;
        }

        if (cmd == "report-util") {
            std::string report = buildReport(*state);
            std::ofstream file("csopesy-log.txt"); // overwrites each time
            if (!file) {
                std::cout << "Could not write csopesy-log.txt\n";
                continue;
            }
            file << report;
            std::cout << "Report generated at csopesy-log.txt!\n";
            continue;
        }

        if (cmd == "screen" && tokens.size() >= 2 && tokens[1] == "-c") {
            size_t q1 = line.find('"');
            size_t q2 = line.rfind('"');

            if (q1 == std::string::npos || q2 == std::string::npos || q2 <= q1) {
                std::cout << "invalid command\n";
                continue;
            }

            std::string trailing = line.substr(q2 + 1);
            if (trailing.find_first_not_of(" \t\r\n") != std::string::npos) {
                std::cout << "invalid command\n";
                continue;
            }

            auto tokensBeforeInstructions = splitTokens(line.substr(0, q1));
            if (tokensBeforeInstructions.size() != 4) {
                std::cout << "invalid command\n";
                continue;
            }

            const std::string &name = tokensBeforeInstructions[2];
            if (!isValidProcessName(name)) {
                std::cout << "Invalid process name. Use 1-32 letters, digits, '_' or '-'.\n";
                continue;
            }

            std::uint64_t memSize = 0;
            if (!parseUInt(tokensBeforeInstructions[3], memSize) || !powerOfTwo(memSize)
                || !validMemorySize(memSize)) {
                std::cout << "invalid memory allocation\n";
                continue;
            }

            std::string rawInstructions = line.substr(q1 + 1, q2 - q1 - 1);

            std::shared_ptr<Process> p;
            bool alreadyExists = false;
            bool invalidInstructions = false;
            {
                std::lock_guard<std::mutex> lock(state->m);
                if (state->processes.find(name) != state->processes.end()) {
                    alreadyExists = true;
                } else {
                    p = makeCustomProcess(&state->nextProcessId, name, memSize,
                                        state->config.mem_per_frame, rawInstructions);
                    if (!p) {
                        invalidInstructions = true;
                    } else {
                        state->processes[name] = p;
                        state->ready.push_back(p);
                    }
                }
            }

            if (alreadyExists) {
                std::cout << "Process " << name << " already exists.\n";
                continue;
            }
            if (invalidInstructions) {
                std::cout << "invalid command\n";
                continue;
            }

            std::cout << "Created new process " << name << ".\n";
            screenSession(*state, p);
            continue;
        }

        if (cmd == "screen") {
            bool lsForm = tokens.size() == 2 && tokens[1] == "-ls";
            bool rForm = tokens.size() == 3 && tokens[1] == "-r";
            bool sForm = tokens.size() == 4 && tokens[1] == "-s";
            if (!lsForm && !rForm && !sForm) {                   
                std::cout << "Usage: screen -ls | screen -s <name> <mem_size> | screen -r <name>\n";
                continue;
            }
            if (sForm && !isValidProcessName(tokens[2])) {        
                std::cout << "Invalid process name. Use 1-32 letters, digits, '_' or '-'.\n";
                continue;
            }
        }

        if (cmd == "screen" && tokens.size() >= 2 && tokens[1] == "-ls") {
            std::cout << buildReport(*state);
            continue;
        }

        if (cmd == "screen" && tokens.size() == 4 && tokens[1] == "-s") {
            const std::string &name = tokens[2];

            std::uint64_t memSize = 0;
            if (!parseUInt(tokens[3], memSize) || !powerOfTwo(memSize)
                || !validMemorySize(memSize)) {
                std::cout << "invalid memory allocation\n";
                continue;
            }

            std::shared_ptr<Process> p;
            bool created = false;
            bool alreadyFinished = false;
            bool accessViolation = false;
            {
                std::lock_guard<std::mutex> lock(state->m);
                auto it = state->processes.find(name);
                if (it != state->processes.end()) 
                {
                    if (it->second->accessedInvalidMemory) {
                        std::cout << "Process " << it->second->name
                            << " shut down due to memory access violation error that occurred at "
                            << it->second->accessViolationTimestamp << ". "
                            << it->second->invalidMemoryAccessed << " invalid.\n";
                        
                        accessViolation = true;
                    } 
                    else if (it->second->finished()) 
                        alreadyFinished = true;
                    else 
                        p = it->second;
                } 
                else {
                    p = insertNewProcess(name, memSize, *state);
                    created = true;
                }
            }
            if (accessViolation)
                continue;
            if (alreadyFinished) {
                std::cout << "Process " << name << " has already finished.\n";
                continue;
            }
            if (created)
                std::cout << "Created new process " << name << ".\n";
            screenSession(*state, p);
            continue;
        }

        if (cmd == "screen" && tokens.size() >= 3 && tokens[1] == "-r") {
            const std::string &name = tokens[2];
            std::shared_ptr<Process> p;
            bool accessViolation = false;
            {
                std::lock_guard<std::mutex> lock(state->m);
                auto it = state->processes.find(name);
                if (it != state->processes.end()) { 
                    if (it->second->accessedInvalidMemory) {
                        std::cout << "Process " << it->second->name
                                  << " shut down due to memory access violation error that occurred at "
                                  << it->second->accessViolationTimestamp << ". "
                                  << it->second->invalidMemoryAccessed << " invalid.\n";
                        accessViolation = true;
                    } else if (!it->second->finished()) {
                        p = it->second;
                    }
                }
            }
            if (accessViolation)
                continue;
            if (!p) {
                std::cout << "Process " << name << " not found.\n";
                continue;
            }
            screenSession(*state, p);
            continue;
        }

        std::cout << "Unknown command: " << cmd << "\n";
    }

    if (state) {
        state->running = false;
        if (scheduler.joinable())
            scheduler.join();
    }
}

int main() {
    std::vector<std::string> developers = {"Hizon, Allen", "Infante, Charles",
                                           "Luna, Jacoba", "Marquez, Miguel"};
    const ::std::string DATE = "\nVersion date: 2026-11-05\n";

    std::cout << R"ascii(
  ____ ____   ___  ____  _____ ______   __
 / ___/ ___| / _ \|  _ \| ____/ ___\ \ / /
| |   \___ \| | | | |_) |  _| \___ \\ V / 
| |___ ___) | |_| |  __/| |___ ___) || |  
 \____|____/ \___/|_|   |_____|____/ |_|  
)ascii" << "----------------------------------------\n";
    std::cout << "Welcome to CSOPESY!" << "\n\n";
    std::cout << "Group developers:" << '\n';
    for (std::string dev : developers) {
        std::cout << dev << '\n';
    }

    std::cout << DATE << "\n";

    std::thread io(consoleLoop);
    io.join();
    return 0;
}

/* CPU scheduling design
    every tick {
        - check sleeping process list, decrement sleeps 
        - move non sleeping processes to ready queue
        - assign processes from ready queue to idle cores

        for (Core : Cores) {
            execute process
            ok also for print logs it should show the core # used to execute it 
        }
        no need for multithreading or anything since it's simulated CPU ticks
        edit 11/04 ok we need multithreading but like for a different thing ok 
    }
    */