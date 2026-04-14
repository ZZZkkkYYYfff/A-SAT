## A-SAT

A‑SAT is a **circuit‑based SAT solver** built upon [X‑SAT](https://github.com/qianyh/x-sat) with two major improvements:

1. **Search‑aware dynamic elimination threshold (Dynamic θ)** – adjusts gate merging aggressiveness based on conflict growth rate and decision depth.  
2. **Structure‑aware variable scoring** – adapts neighbor propagation according to circuit type (arithmetic / control / mixed), with gate‑type weights and importance multipliers.


### Datasets

The circuits mentioned in the paper are stored in the `data` directory, divided into arithmetic circuits (22) and non‑arithmetic circuits (13). The dataset includes industrial datapath circuits (aa, ab, ac, ad series, b27) and ISCAS85/89/ITC99 control benchmarks (b14–b22, c3540, c5315, c7552, s15850, s35932, s38417, s38584).

### Usage

#### Compile

```bash
mkdir build
cd build
cmake ..
make -j
```

The executable file `csat` can be found in the current directory.

#### Run

Using structral elimination and XVSIDS you should run:

```
./csat -i XXXXXXXXXX.aiger
```

If you want to test other strategies, please refer to the help.

```
usage: ./csat --instance=string [options] ... 
options:
-i, --instance	string	(required)	Input file (.aig / .aag format)
-p, --pre_out	string	""	Write preprocessed CNF to file (debug)
--reduce_limit_inc	int	1024	Increment for reduce limit
--reduce_per	int	50	Percentage of clauses to keep during reduction
-b, --branchMode	int	1	0=VMTF, 1=VSIDS, 2=J‑frontier
-l, --max_lut_input	int	7	LUT input limit (θ) for elimination
-e, --enable_elim	int	1	Enable structural elimination (0/1)
-x, --enable_xvsids	int	1	Enable XOR neighbor propagation for VSIDS (0/1)
-g, --enable_gate_aware	int	1	Enable gate‑type aware scoring (0/1)
-m, --gate_aware_mode	int	0	0=auto, 1=force arithmetic, 2=force control
-?, --help	-	-	Print this help message