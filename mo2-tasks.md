0. Fix the MO1 base first

- [ ] Change the print message in factory.cpp to "Hello world from <name>!" (drop the word "process")
- [ ] Add a separate state for "shut down by access violation" on Process, so it isn't treated as finished()
- [x] Shrink the randVarName() pool (currently var1 to var256) so it fits the 32-variable cap

1. Config (main.cpp)

- [x] Add max-overall-mem, mem-per-frame, min-mem-per-proc and max-mem-per-proc to the keys list in loadConfig
- [x] Validate each one: power of 2, within 2^6 to 2^16
- [ ] Compute numFrames = max-overall-mem / mem-per-frame (place somewhere)
- [x] Update config.txt and its documentation text

2. Process data (process.h)

- [x] Add memorySize and numPages (memorySize / mem-per-frame)
- [x] Add shutdown fields: flag, time (HH:MM:SS) and the bad hex address
- [x] Enforce the 64-byte symbol table (max 32 variables) in every place variables get created: DECLARE, ADD, SUB and PRINT
- [x] Change Process constructor to take in its memory size
- [x] Make the code work with new constructor

3. Commands (main.cpp)

- [x] Change screen -s <name> <size> to require a size, and print invalid memory allocation when it's out of range or not a power of 2
- [ ] Add screen -c <name> <size> "<instructions>": extract the quoted string from the raw line (not from splitTokens), split on ;, accept 1 to 50 instructions, and print invalid command otherwise
- [x] Parse the user-typed instructions (DECLARE, ADD, and PRINT with + var) into Instruction objects
- [ ] Parse the user-typed instructions (WRITE and READ) into Instruction objects
- [ ] Update screen -r to print the access-violation message before the existing "not found" check
- [ ] Add a main-menu process-smi (CPU util, memory used/total, memory util, processes with their memory)

4. READ / WRITE without paging yet

- [ ] Create ReadInstruction and WriteInstruction in instructions.h/.cpp, including getLOC()
- [ ] Parse hex addresses (0x500)
- [ ] Back them with a simple per-process array so you can test them in isolation
- [ ] Out-of-range address → mark the process as shut down, record the time and address, release the core in cpuTick
- [ ] Add READ/WRITE to makeRandomInstruction (update the randInt range) so scheduler-start generates them

5. vmstat counters

- [ ] Add idle, active and total CPU tick counters to SharedState
- [ ] Update them in the cpuTick core loop (no process = idle, instruction executed = active). Decide whether delay ticks count as active
- [ ] Add paged-in and paged-out counters (they'll stay at 0 until step 6)
- [ ] Implement vmstat at the main menu

6. Memory manager (the hard part)

- [ ] Frame table: for each frame, free or owned by (process, page)
- [ ] Per-process page table: page → frame, plus valid and dirty flags
- [ ] Address translation: address → page number + offset → frame
- [ ] Page fault handler: take a free frame, or pick a victim if none
- [ ] Page replacement algorithm (FIFO is simplest)
- [ ] Backing store: write evicted pages to csopesy-backing-store.txt and read them back on a fault
- [ ] Free a process's frames when it finishes or is shut down
- [ ] Make READ/WRITE use the real paged memory instead of the plain array
- [ ] Make symbol-table accesses (DECLARE, etc.) also require page 0 to be resident

7. Scheduler integration (process.cpp / cpuTick)

- [ ] Check page residency before next_instruction++ in execInstruction, so a faulting instruction is retried instead of skipped
- [ ] Handle faults only while the process is on a core (inside cpuTick)
- [ ] Decide what a fault costs (a tick or more) and how it interacts with the quantum and delays-per-exec
- [ ] Give scheduler-start processes a random memory size between min-mem-per-proc and max-mem-per-proc
- [ ] Hook the real paging counters into vmstat and process-smi

8. Testing and submission

- [ ] Test: memory full, many processes, access violations, more than 32 variables, bad screen -c input, an invalid size in screen -s
- [ ] Re-test with different config values (the quiz changes parameters without recompiling)
- [ ] Update the README with the full build command (all four .cpp files) and a note that it needs C++17, threads, and config.txt in the working directory
- [ ] PPT: command recognition, process representation and memory addressing, scheduler, demand paging and backing store