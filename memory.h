#pragma once
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

struct Process;

struct FrameEntry {
    bool occupied = false;
    std::weak_ptr<Process> owner;
    std::uint64_t processId = 0;
    std::uint32_t pageNum = 0;
};

class MemoryManager {
public:
    MemoryManager(std::uint64_t maxOverallMem, std::uint64_t memPerFrame,
                  std::string backingStorePath = "csopesy-backing-store.txt");

    std::uint64_t numFrames() const { return frameTable_.size(); }
    std::uint64_t memPerFrame() const { return memPerFrame_; }
    std::uint64_t usedFrames() const { return frameTable_.size() - freeFrames_.size(); }
    std::uint64_t usedBytes() const { return usedFrames() * memPerFrame_; }
    std::uint64_t pagedIn() const { return pagedIn_; }
    std::uint64_t pagedOut() const { return pagedOut_; }

    // Handles a page fault for (proc, pageNum): allocates a free frame or evicts
    // a victim using FIFO, loading from backing store if previously swapped out.
    void handlePageFault(const std::shared_ptr<Process> &proc, std::uint32_t pageNum);

    // Frees all frames and backing store entries owned by proc.
    void freeProcessFrames(const std::shared_ptr<Process> &proc);

    // Reads/writes a 16-bit little-endian value at a virtual address.
    // Assumes required pages are resident; returns false on out-of-bounds or non-resident.
    bool readUint16(const Process &proc, std::uint32_t address, std::uint16_t &out) const;
    bool writeUint16(Process &proc, std::uint32_t address, std::uint16_t value);

private:
    std::uint64_t memPerFrame_;
    std::string backingStorePath_;
    std::vector<std::uint8_t> physMem_;
    std::vector<FrameEntry> frameTable_;
    std::deque<std::uint32_t> freeFrames_;
    std::deque<std::uint32_t> fifoQueue_;

    // Key: (processId << 32) | pageNum
    std::unordered_map<std::uint64_t, std::vector<std::uint8_t>> backingStore_;

    std::uint64_t pagedIn_ = 0;
    std::uint64_t pagedOut_ = 0;

    static std::uint64_t makeKey(std::uint64_t processId, std::uint32_t pageNum) {
        return (processId << 32) | static_cast<std::uint64_t>(pageNum);
    }

    void flushBackingStore() const;
    std::uint32_t allocateOrEvictFrame();
};
