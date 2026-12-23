# The kernel's GPU code, tested on a PC

`build.sh NAME TREE` compiles the real files of the GPU service (patches 0129 and 0130) with clang and the address and
undefined-behaviour sanitizers. `mock.cpp` stands in for the kernel, the SMMU's page tables and the command processor; time is
simulated, so a hang of three seconds costs nothing.

`test.cpp` checks who gets the GPU, that the programs' address windows never overlap, that the page tables match the buffers after
thousands of operations, the limit of waiting jobs, programs that end while the GPU works for them, and the restart of a hung GPU.

It says nothing about the real hardware: whether the core comes back from its reset can only be seen on the phone.
