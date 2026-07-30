#!/bin/bash
clear
rm -f rank_scaling.csv
rnkiter=1
while [ $rnkiter -le 40 ]
do
dpu-upmem-dpurte-clang -DNR_TASKLETS=16 -DSTACK_SIZE_DEFAULT=2400 -O2 dpu.c -o dpu
gcc --std=c11 -maes -DASYNCEXEC -DASYNCTRANS -DAESNI -DAEST -DNR_TASKLETS=16 -DRANKITER=$rnkiter -O2 ranks_scaling.c -o ranks_scaling `dpu-pkg-config --cflags --libs dpu`
./ranks_scaling
rnkiter=$(( $rnkiter +1 ))
done

rm -f dpu
rm -f all