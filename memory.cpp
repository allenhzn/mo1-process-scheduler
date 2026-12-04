#include "memory.h"
#include "process.h"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iomanip>

MemoryManager::MemoryManager(std::uint64_t maxOverallMem, std::uint64_t memPerFrame,
                             std::string backingStorePath)
    : memPerFrame_(memPerFrame),
      backingStorePath_(std::move(backingStorePath)),
      physMem_(maxOverallMem, 0) {
    std::size_t totalFrames = memPerFrame > 0 ? static_cast<std::size_t>(maxOverallMem / memPerFrame) : 0;
    frameTable_.resize(totalFrames);
    for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(totalFrames); i++) {
        freeFrames_.push_back(i);
    }
    flushBackingStore();
}

void MemoryManager::flushBackingStore() const {
    std::ofstream out(backingStorePath_, std::ios::trunc);
    if (!out)
        return;

    for (const auto &kv : backingStore_) {
        std::uint64_t pid = kv.first >> 32;
        std::uint32_t page = static_cast<std::uint32_t>(kv.first & 0xFFFFFFFFULL);
        out << "PID " << pid << " PAGE " << page << ":";
        out << std::hex << std::setfill('0');
        for (std::uint8_t b : kv.second) {
            out << " " << std::setw(2) << static_cast<unsigned int>(b);
        }
        out << std::dec << "\n";
    }
}

std::uint32_t MemoryManager::allocateOrEvictFrame() {
    if (!freeFrames_.empty()) {
        std::uint32_t f = freeFrames_.front();
        freeFrames_.pop_front();
        return f;
    }

    // FIFO victim selection
    while (!fifoQueue_.empty()) {
        std::uint32_t victimFrame = fifoQueue_.front();
        fifoQueue_.pop_front();

        FrameEntry &entry = frameTable_[victimFrame];
        if (!entry.occupied)
            continue;

        // Save victim page to backing store
        std::size_t offset = static_cast<std::size_t>(victimFrame) * memPerFrame_;
        std::vector<std::uint8_t> pageData(
            physMem_.begin() + offset,
            physMem_.begin() + offset + memPerFrame_);
        backingStore_[makeKey(entry.processId, entry.pageNum)] = std::move(pageData);

        if (auto victimProc = entry.owner.lock()) {
            if (entry.pageNum < victimProc->pageTable.size()) {
                victimProc->pageTable[entry.pageNum].valid = false;
                victimProc->pageTable[entry.pageNum].dirty = false;
                victimProc->pageTable[entry.pageNum].swapped = true;
            }
        }

        entry.occupied = false;
        entry.owner.reset();
        pagedOut_++;
        flushBackingStore();
        return victimFrame;
    }

    return 0;
}

void MemoryManager::handlePageFault(const std::shared_ptr<Process> &proc, std::uint32_t pageNum) {
    if (!proc || pageNum >= proc->pageTable.size() || frameTable_.empty())
        return;
    if (proc->pageTable[pageNum].valid)
        return;

    std::uint32_t frame = allocateOrEvictFrame();
    std::size_t offset = static_cast<std::size_t>(frame) * memPerFrame_;

    auto key = makeKey(proc->id, pageNum);
    auto it = backingStore_.find(key);
    if (it != backingStore_.end()) {
        std::size_t copyLen = std::min(it->second.size(), static_cast<std::size_t>(memPerFrame_));
        std::memcpy(physMem_.data() + offset, it->second.data(), copyLen);
        backingStore_.erase(it);
        flushBackingStore();
    } else {
        std::fill(physMem_.begin() + offset, physMem_.begin() + offset + memPerFrame_, 0);
    }

    proc->pageTable[pageNum].frame = frame;
    proc->pageTable[pageNum].valid = true;
    proc->pageTable[pageNum].dirty = false;

    frameTable_[frame].occupied = true;
    frameTable_[frame].owner = proc;
    frameTable_[frame].processId = proc->id;
    frameTable_[frame].pageNum = pageNum;

    fifoQueue_.push_back(frame);
    pagedIn_++;
}

void MemoryManager::freeProcessFrames(const std::shared_ptr<Process> &proc) {
    if (!proc)
        return;

    std::vector<std::uint32_t> freed;
    for (std::uint32_t f = 0; f < static_cast<std::uint32_t>(frameTable_.size()); f++) {
        if (frameTable_[f].occupied && frameTable_[f].processId == proc->id) {
            frameTable_[f].occupied = false;
            frameTable_[f].owner.reset();
            freeFrames_.push_back(f);
            freed.push_back(f);
        }
    }

    if (!freed.empty()) {
        fifoQueue_.erase(
            std::remove_if(fifoQueue_.begin(), fifoQueue_.end(),
                           [&](std::uint32_t f) {
                               return std::find(freed.begin(), freed.end(), f) != freed.end();
                           }),
            fifoQueue_.end());
    }

    for (auto &pte : proc->pageTable) {
        pte.valid = false;
        pte.dirty = false;
    }

    bool removedBacking = false;
    for (auto it = backingStore_.begin(); it != backingStore_.end();) {
        if ((it->first >> 32) == proc->id) {
            it = backingStore_.erase(it);
            removedBacking = true;
        } else {
            ++it;
        }
    }
    if (removedBacking) {
        flushBackingStore();
    }
}

bool MemoryManager::readUint16(const Process &proc, std::uint32_t address, std::uint16_t &out) const {
    if (static_cast<std::uint64_t>(address) + 2 > proc.memorySize)
        return false;

    std::uint8_t bytes[2] = {0, 0};
    for (std::uint32_t i = 0; i < 2; i++) {
        std::uint32_t addr = address + i;
        std::uint32_t page = addr / static_cast<std::uint32_t>(memPerFrame_);
        std::uint32_t off = addr % static_cast<std::uint32_t>(memPerFrame_);
        if (page >= proc.pageTable.size() || !proc.pageTable[page].valid)
            return false;
        std::size_t physAddr = static_cast<std::size_t>(proc.pageTable[page].frame) * memPerFrame_ + off;
        bytes[i] = physMem_[physAddr];
    }

    out = static_cast<std::uint16_t>(bytes[0] | (bytes[1] << 8));
    return true;
}

bool MemoryManager::writeUint16(Process &proc, std::uint32_t address, std::uint16_t value) {
    if (static_cast<std::uint64_t>(address) + 2 > proc.memorySize)
        return false;

    std::uint8_t bytes[2] = {
        static_cast<std::uint8_t>(value & 0xFF),
        static_cast<std::uint8_t>(value >> 8)
    };
    for (std::uint32_t i = 0; i < 2; i++) {
        std::uint32_t addr = address + i;
        std::uint32_t page = addr / static_cast<std::uint32_t>(memPerFrame_);
        std::uint32_t off = addr % static_cast<std::uint32_t>(memPerFrame_);
        if (page >= proc.pageTable.size() || !proc.pageTable[page].valid)
            return false;
        std::size_t physAddr = static_cast<std::size_t>(proc.pageTable[page].frame) * memPerFrame_ + off;
        physMem_[physAddr] = bytes[i];
        proc.pageTable[page].dirty = true;
    }

    return true;
}
