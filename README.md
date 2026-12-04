# CSOPESY S02 Group Number 12

Hizon, Allen Conner

Infante, Charles Sebastian

Luna, Jacoba Ysabelle

Marquez, Jose Miguel


## How to Run

Build with `make`:
```sh
make main
./main
```

Or compile directly with `g++` (requires C++17, pthreads, and `config.txt` in the working directory):
```sh
g++ -std=c++17 -Wall -Wextra -g -pthread main.cpp core.cpp factory.cpp instructions.cpp memory.cpp process.cpp -o main
./main
```