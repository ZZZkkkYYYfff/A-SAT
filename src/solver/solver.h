#ifndef HEADER_85562F7A5CD74254
#define HEADER_85562F7A5CD74254

#pragma once

#include <string>
#include <vector>
#include <queue>
#include <unordered_map>
#include <set>
#include <cassert>
#include <chrono>

#include "libs/heap.h"
#include "conf/options.hpp"
#include "clause.hpp"
#include "libs/vec.h"
#include "libs/ra_queue.hpp"

#define VAR(x) (var_mem[x])
#define LIT(x) (lit_mem[x])

typedef int lit;
inline int lit2pvar(lit x) { return x >> 1; }
inline int lit2var (lit x) { return (x > 0) ? (x >> 1) : ((-x) >> 1); }
inline int var2lit (int x) { return (x > 0) ? (x << 1) : ((-x) << 1 | 1); }
inline int litsign (lit x) { return (x & 1) ? -1 : 1; }
inline int varsign (int x) { return x > 0 ? 1 : -1; }
inline int litval  (lit x) { return (x & 1) ? 0 : 1; }
inline int varval  (int x) { return x > 0 ? 1 : 0; }
inline int notlit  (lit x) { return x ^ 1; }
inline lit makelit (int x, int val) { return (val == 1 ? (x << 1) : (x << 1 | 1)); }

typedef unsigned VRef;
typedef unsigned CRef;

enum gate_type { UNUSE, AND, XOR, INPUT, LUT };
const std::string gate_type_str[5] = { "UNUSE", "AND", "XOR", "INPUT", "LUT" };

enum class BranchMode {
    VSIDS,
    JFRONTIER,
    VMTF
};

// 前向声明
struct Variable;

// 电路特征分析结构体
struct CircuitFeatures {
    // 基本特征
    int total_vars;
    int num_xors;
    int num_ands;
    int num_inputs;

    // 计算的特征值
    double xor_ratio;          // XOR比例
    double avg_fanin;         // 平均扇入
    double avg_fanout;        // 平均扇出
    double connectivity;      // 连接密度
    double and_xor_ratio;     // AND/XOR比例
    int max_fanin;           // 最大扇入
    int max_fanout;          // 最大扇出

    // 电路类型分类
    enum class Type {
        ARITHMETIC,     // 算术电路：XOR密集，规则
        CONTROL,        // 控制电路：AND为主，不规则
        MIXED,          // 混合电路
        SMALL,          // 小规模电路
        UNKNOWN
    };

    Type circuit_type;

    // 构造函数
    CircuitFeatures() :
        total_vars(0), num_xors(0), num_ands(0), num_inputs(0),
        xor_ratio(0.0), avg_fanin(0.0), avg_fanout(0.0),
        connectivity(0.0), and_xor_ratio(0.0),
        max_fanin(0), max_fanout(0),
        circuit_type(Type::UNKNOWN) {}

    // 计算所有特征
    void analyze(class CSat* solver);

    // 电路类型分类
    void classify_circuit();

    // 输出特征信息（调试用）
    void print() const;
};

// 门类型感知评分系统（仅用于非算术电路）
struct GateAwareBumping {
    double xor_factor = 0.3;      // XOR相邻因子
    double and_factor = 0.4;      // AND相邻因子
    double lut_factor = 0.5;      // LUT相邻因子
    double input_factor = 0.1;    // 输入相邻因子

    // 根据门类型返回因子
    double get_factor(int gate_type) const {
        switch (gate_type) {
            case XOR:   return xor_factor;
            case AND:   return and_factor;
            case LUT:   return lut_factor;
            case INPUT: return input_factor;
            default:    return 0.1;
        }
    }

    // 设置基于电路类型的预设
    void set_for_control() {
        xor_factor = 0.2;
        and_factor = 0.5;
        lut_factor = 0.6;
        input_factor = 0.1;
    }

    void set_for_mixed() {
        xor_factor = 0.3;
        and_factor = 0.4;
        lut_factor = 0.5;
        input_factor = 0.1;
    }

    void set_for_small() {
        xor_factor = 0.2;
        and_factor = 0.3;
        lut_factor = 0.4;
        input_factor = 0.1;
    }

    void print() const {
        printf("c GateAwareBumping: XOR=%.2f, AND=%.2f, LUT=%.2f, INPUT=%.2f\n",
               xor_factor, and_factor, lut_factor, input_factor);
    }
};

struct Variable {
    bool is_input;
    bool is_output;
    int type;
    int out;
    vec<int> fanin_lits;
    vec<int> fanout_vars;
    vec<CRef> clauses;
    vec<int> neighbors;           // 仅用于门类型感知（非算术电路）
    int is_delete;
    int decide_by;
    int value; // only for simulate
    int xor_edges;                // XOR连接数（原始XVSIDS用）
    double lut_phase;
    Variable ():is_delete(0),decide_by(0),value(0),xor_edges(0),lut_phase(0.5) {}
};

struct Literal {
    // and watch
    int *fanout_AND_start;
    int *fanout_AND_end;
    // direct
    int *direct_start;
    int *direct_end;
};

struct type_assigned {
    int level;
    std::pair<int, int> reason;
};

struct GreaterActivity {        // A compare function used to sort the activities.
    const double *activity;
    bool operator() (int a, int b) const { return activity[a] > activity[b]; }
    GreaterActivity(): activity(nullptr) {}
    GreaterActivity(const double *s): activity(s) {}
};

struct TBLessActivity {        // A compare function used to sort the activities.
    const int *activity;
    bool operator() (int a, int b) const { return activity[a] < activity[b]; }
    TBLessActivity(): activity(nullptr) {}
    TBLessActivity(const int *s): activity(s) {}
};

inline int generateBase3Value(Variable &var, const int* value) {
    int base3_value = (value[var.out] + 1);
    for (const auto &lit : var.fanin_lits) {
        int state = (value[lit] + 1);
        base3_value = 3 * base3_value + state;
    }
    return base3_value;
}

class CSat {
public:
    ~CSat();
    CSat();

    // statistics
    uint64_t num_analyze_loop = 0;
    uint64_t num_circuit_watches = 0;

    char* gmem;

    int num_inputs;
    int num_outputs;
    int num_ands;
    int num_xors;
    int num_vars;
    int num_gate_clauses;

    BranchMode branchMode;

    vec<int> inputs, outputs, tmp;

    std::vector<Variable> var_mem;
    std::vector<Literal> lit_mem;

    std::queue<int> que;
    int stamp = 0, *var_stamp;

    double *var_activity, *gate_activity;
    Heap<GreaterActivity> jheap;
    Heap<GreaterActivity> heap;
    int *injheap;

    vec<int> *assgined_vars_by_level;
    std::unordered_set<int> *cwatches;

    struct Watcher {
      CRef cref;
      int blocker;
    };

    ClauseDB clauseDB;

    double* simu_prop;

    vec<Watcher> *watches;
    vec<int> *watches_bin;
    vec<int> *watches_tri;

    vec<int> free_gates;

    type_assigned *assigned;
    int *value;
    vec<int> trail, conflict, learn, delay_watch, pos_in_trail, bump;  // pos_in_trail[i]: the pos of ((Level i)'s decision variable) in trail
    int propagated = 0;

    double var_inc = 1;
    double clause_inc = 1;
    int curRestart = 1;
    int reduce_limit = 8192;
    int reduces = 0;
    int *mark; // 计算 lbd 的辅助数组
    int time_stamp = 0;
    vec<int> reduce_map;

    int restarts = 0;
    int conflicts = 0;
    int rephases = 0, rephase_limit = 1024;
    int threshold = 0;
    int *saved, *local_best;
    int watches_cnt = 0;

    int lbd_queue[50] = {0},                              // circled queue saved the recent 50 LBDs.
        lbd_queue_size = 0,                             // The number of LBDs in this queue
        lbd_queue_pos = 0;                              // The position to save the next LBD.
    double fast_lbd_sum = 0, slow_lbd_sum = 0;              // Sum of the Global and recent 50 LBDs.

    Heap<TBLessActivity> tabu_heap;
    int *tabu_stamp_arr;
    int tabu_stamp = 0;

    RaQueue<int> raq;

    // 电路特征分析
    CircuitFeatures circuit_features;

    // 门类型感知系统（仅用于非算术电路）
    GateAwareBumping gate_bumping;

    // 当前策略模式
    bool using_xvsids = true;   // 默认使用XVSIDS
    bool using_gate_aware = false;

    // ========== 基础功能 ==========
    void add_watch(CRef cref);
    void show_circuit();
    void parse_aig(const char* filename);
    void alloc_memory(int maxvar);
    void build_data_structure();
    void build_watches();
    int  solve();
    void assign(int lit, int level, std::pair<int, int> reason);
    int  propagate();
    int  decide();
    int  analyze(int &lbd,int &cipher_cnt);
    void reduce();
    void restart();
    void rephase();
    void backtrack(int backtrack_level);
    CRef add_learning_clause(int lbd ,int cipher_cnt);
    void bump_var(int var, double coeff);
    void bump_clause(Clause &cls, double coeff);
    void heap_insert(int var);
    void heap_remove(int var);
    bool is_jnode(int var);
    bool is_jreason(int var);
    void resolve();
    int resolve_var(VRef vref, bool test = 1);
    void shrink_clauses();

    // ========== 拓扑和模拟 ==========
    std::vector<int> topo;
    void cal_topo();
    void simulate();
    void write_cnf();

    // ========== VMTF相关 ==========
    static int queue_index;
    static int queue_stamp;
    static int *vmtf_stamp;
    void bump_vmtf();

    // ========== 分支策略 ==========
    void initVsidsMode();
    void initJfontierMode();
    void initVmtfMode();
    void switchVsidsMode();
    void switchJfontierMode();
    void swtichVmtfMode();
    int  branchVsidsMode();
    int  branchJfontierMode();
    int  branchVmtfMode();

    // ========== LUT模拟 ==========
    void lut_simulate();

    // ========== 测试函数 ==========
    bool test_jheap_score();
    bool test_in_jheap();

    // ========== 智能θ计算系统 ==========
    void analyze_circuit_features();
    void classify_circuit_type();
    void print_circuit_features();
    int compute_smart_theta();
    int apply_solving_state_adjustment(int base_theta);
    int compute_theta();

    // ========== 策略选择系统 ==========
    void select_bumping_strategy();
    void init_gate_aware_system();
    void update_neighbors_for_gate_aware();

private:
    // 特征分析状态
    bool features_analyzed = false;
    bool first_resolve_call = true;

    // 求解状态调整相关
    int last_conflict_check = 0;
    int high_conflict_count = 0;
};

#endif // header guard
