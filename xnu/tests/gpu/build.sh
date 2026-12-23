#!/bin/bash
# build.sh NAME TREE: the real kernel GPU files (from TREE, an XNU source tree with ../../patches applied) with a pretend
# kernel, SMMU and GPU around them. Then run: ASAN_OPTIONS=detect_leaks=0 src-NAME/test
cd "$(dirname "$0")"; T=${2:?which XNU tree}; rm -rf src-$1; mkdir -p src-$1/unixnu src-$1/bsd/dev; S=src-$1
cp $T/iokit/Kernel/arm/unixnu/{ArmSmmu4K,NativeAdreno,AdrenoPM4}* $S/unixnu/; rm $S/unixnu/NativeAdrenoMemory.cpp $S/unixnu/NativeAdrenoCpu.cpp $S/unixnu/ArmSmmu4KMmio.*; cp $T/iokit/Kernel/arm/SweetNativeAdreno{,VM,Client}.cpp $S/; cp $T/bsd/dev/sweet_adreno{,_cp,_dma}.h $S/bsd/dev/; cp $T/bsd/dev/sweet_adreno{,_cp}.c $S/unixnu/
sed -i -E 's/__asm__ volatile ?\("(dsb|dmb|isb)[^;]*\);/;/g; s#"../../../bsd/dev/#"bsd/dev/#' $S/*.cpp $S/unixnu/*
for f in $S/unixnu/*.c; do clang -O1 -g -fsanitize=address,undefined -DARM64_BOARD_CONFIG_SWEET=1 -c -Iinc -I$S -I$S/bsd/dev -w $f -o $f.o || exit 1; done &
for f in $S/unixnu/*.cpp $S/SweetNativeAdreno.cpp $S/SweetNativeAdrenoVM.cpp mock.cpp test.cpp; do clang++ -std=c++17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -c -Iinc -I. -I$S -I$S/unixnu -w $f -o $S/$(basename $f).o & done; wait
clang++ -fsanitize=address,undefined $S/*.o $S/unixnu/*.o -o $S/test && echo built $S/test
