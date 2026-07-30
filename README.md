# Repository
This repository contains an implementation of AES-128 designed to run on multiple ranks of the UPMEM PIM architecture. The amount of data to encrypt per DPU is fixed, and a weak scaling is performed analyzing the time required to perform the entryption by the PIM architecture following two parallel scheme: Asynchronous Rank Transfer and Asynchronous Rank Execution.
Results are compared those obtained by AES_t (same AES-128 implementation used by the DPUs executed on the Host CPU) and AES_NI (Native Intel instruction).

## Single Run
Compile the DPU program

```
dpu-upmem-dpurte-clang -DNR_TASKLETS=16 -DSTACK_SIZE_DEFAULT=2400 -O2 dpu.c -o dpu
```

Compile the host program

```
gcc --std=c11 -maes -DASYNCEXEC -DASYNCTRANS -DAESNI -DAEST -DNR_TASKLETS=16 -DRANKITER=$rnkiter -O2 ranks_scaling.c -o ranks_scaling `dpu-pkg-config --cflags --libs dpu`
```

The following flags can be used to determine which algorithms are run:
* **DASYNCTRANS: Asynchronous rank transfer (PIM)
* **DASYNCEXEC: Asynchronous rank execution (PIM)
* **DAEST: Software encryption on Host CPU
* **DAESNI: Encryption using Intel Native Instructions.

Run the compiled file
```
./ranks_scaling
```

## One-shot run
It is possible to directly run the provided script ```run_ranks_scaling.sh``` to execute the same program multiple times increasing the number of ranks by 1 at every iteration. This will produce a ```rank_scaling.csv``` file that can be used by the plotting script described below.

## Plotting
Once ```rank_scaling.csv``` is generated, it is possible to plot the generate the plot using the provided python script:

```
python plot_ranks_scaling.py
```

![](Images/ranks_scaling_complete.png "Ranks scaling")

![](Images/ranks_scaling_no_AES_t_complete.png "Ranks scaling")


To simplify the plot, it is possible to generate a reduced version in which only certains values are plotted (With number of ranks equal to 1, 4, 8, 12, 16, 20, 24, 28, 32, 36, 40) using the following flag:
```
python plot_ranks_scaling.py --filter-by-ranks
```

![](Images/ranks_scaling.png "Ranks scaling")

![](Images/ranks_scaling_no_AES_T.png "Ranks scaling")