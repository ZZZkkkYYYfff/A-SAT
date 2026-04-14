#include "solver.h"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <iostream>
#include <cmath>

// 静态成员定义
int CSat::queue_index = 0;
int CSat::queue_stamp = 0;
int* CSat::vmtf_stamp = nullptr;

CSat::~CSat() {
    delete[] var_stamp;
    delete[] watches;
    delete[] watches_bin;
    delete[] watches_tri;
    delete[] assigned;
    delete[] value;
    delete[] mark;
    delete[] injheap;
    delete[] var_activity;
    delete[] gate_activity;
    delete[] saved;
    delete[] local_best;
    delete[] assgined_vars_by_level;
    delete[] simu_prop;
    delete[] cwatches;
    delete[] tabu_stamp_arr;
    if (vmtf_stamp) delete[] vmtf_stamp;
}

CSat::CSat() {
    // 初始化成员变量
    num_inputs = 0;
    num_outputs = 0;
    num_ands = 0;
    num_xors = 0;
    num_vars = 0;
    num_gate_clauses = 0;
    branchMode = BranchMode::VSIDS;

    propagated = 0;
    var_inc = 1;
    clause_inc = 1;
    curRestart = 1;
    reduce_limit = 8192;
    reduces = 0;
    time_stamp = 0;

    restarts = 0;
    conflicts = 0;
    rephases = 0;
    rephase_limit = 1024;
    threshold = 0;
    watches_cnt = 0;

    lbd_queue_size = 0;
    lbd_queue_pos = 0;
    fast_lbd_sum = 0;
    slow_lbd_sum = 0;

    tabu_stamp = 0;

    // 初始化特征分析
    features_analyzed = false;
    first_resolve_call = true;

    // 初始化策略
    using_xvsids = true;   // 默认使用XVSIDS
    using_gate_aware = false;
}

void CircuitFeatures::analyze(CSat* solver) {
    total_vars = solver->num_vars;
    num_inputs = solver->num_inputs;

    // 统计XOR和AND数量
    num_xors = 0;
    num_ands = 0;
    int total_fanin = 0;
    int total_fanout = 0;
    max_fanin = 0;
    max_fanout = 0;

    for (int i = num_inputs + 1; i <= total_vars; i++) {
        if (i >= (int)solver->var_mem.size()) continue;

        // 直接引用，不使用类型限定
        auto& var = solver->var_mem[i];

        if (var.is_delete) continue;

        // 统计门类型 - 使用数值比较
        if (var.type == 2) num_xors++;           // XOR 对应值 2
        else if (var.type == 1 || var.type == 4) num_ands++;  // AND=1, LUT=4

        // 扇入统计
        int fanin_size = var.fanin_lits.size();
        total_fanin += fanin_size;
        if (fanin_size > max_fanin) max_fanin = fanin_size;

        // 扇出统计
        int fanout_size = var.fanout_vars.size();
        total_fanout += fanout_size;
        if (fanout_size > max_fanout) max_fanout = fanout_size;
    }

    // 计算比率
    int logic_gates = total_vars - num_inputs;
    xor_ratio = logic_gates > 0 ? (double)num_xors / logic_gates : 0;
    and_xor_ratio = num_xors > 0 ? (double)num_ands / num_xors : (num_ands > 0 ? 100 : 1);

    // 计算平均值
    avg_fanin = logic_gates > 0 ? (double)total_fanin / logic_gates : 0;
    avg_fanout = logic_gates > 0 ? (double)total_fanout / logic_gates : 0;

    // 连接密度：平均每个门的连接数
    connectivity = (avg_fanin + avg_fanout) / 2.0;

    // 电路类型分类
    classify_circuit();
}

void CircuitFeatures::classify_circuit() {
    // 规则1：小规模电路
    if (total_vars < 3000) {
        circuit_type = Type::SMALL;
        return;
    }

    // 规则2：算术电路（XOR密集 + 大规模）
    if (xor_ratio > 0.15 && total_vars > 5000) {
        circuit_type = Type::ARITHMETIC;
        return;
    }

    // 规则3：控制电路（AND为主，XOR很少）
    if (xor_ratio < 0.05 && and_xor_ratio > 10) {
        circuit_type = Type::CONTROL;
        return;
    }

    // 规则4：混合电路
    circuit_type = Type::MIXED;
}

void CircuitFeatures::print() const {

    printf("c =========== Circuit Features Analysis ===========\n");
    printf("c Total vars: %d, Inputs: %d, Logic gates: %d\n",
           total_vars, num_inputs, total_vars - num_inputs);
    printf("c XOR: %d (%.1f%%), AND/LUT: %d, XOR/AND ratio: %.2f\n",
           num_xors, xor_ratio * 100, num_ands, and_xor_ratio);
    printf("c Avg fanin: %.2f, Avg fanout: %.2f, Connectivity: %.2f\n",
           avg_fanin, avg_fanout, connectivity);
    printf("c Max fanin: %d, Max fanout: %d\n", max_fanin, max_fanout);

    const char* type_str = "Unknown";
    switch(circuit_type) {
        case Type::ARITHMETIC: type_str = "Arithmetic circuit"; break;
        case Type::CONTROL:    type_str = "Control circuit"; break;
        case Type::MIXED:      type_str = "Mixed circuit"; break;
        case Type::SMALL:      type_str = "Small circuit"; break;
        default:               type_str = "Unknown";
    }
    printf("c Circuit type: %s\n", type_str);
    printf("c ============================================\n");
}

int CSat::compute_smart_theta() {
    // 首次调用时分析电路特征
    if (!features_analyzed) {
        circuit_features.analyze(this);
        circuit_features.print();
        features_analyzed = true;
    }

    // 基础θ值
    int theta = 7;

    // 基于电路类型的策略
    switch (circuit_features.circuit_type) {
        case CircuitFeatures::Type::ARITHMETIC:
            // 算术电路：适度放宽
            theta = 8;

            // 根据XOR比例进一步调整
            if (circuit_features.xor_ratio > 0.25) {
                theta = 9;  // 高度算术化
            }

            // 超大电路稍微收紧
            if (circuit_features.total_vars > 20000) {
                theta = std::max(7, theta - 1);
            }
            break;

        case CircuitFeatures::Type::CONTROL:
            // 控制电路：保守策略
            theta = 6;

            // 连接密集的进一步收紧
            if (circuit_features.connectivity > 1.5) {
                theta = 5;
            }
            break;

        case CircuitFeatures::Type::SMALL:
            // 小电路：非常保守
            theta = 5;

            // 超小电路甚至更紧
            if (circuit_features.total_vars < 1000) {
                theta = 4;
            }
            break;

        case CircuitFeatures::Type::MIXED:
        default:
            // 混合电路：基准策略
            theta = 7;

            // 根据特征微调
            if (circuit_features.xor_ratio > 0.1) {
                theta = 8;  // 偏算术
            } else if (circuit_features.xor_ratio < 0.03) {
                theta = 6;  // 偏控制
            }
            break;
    }

    // 基于求解状态的动态调整
    theta = apply_solving_state_adjustment(theta);

    // 边界保护
    return std::max(4, std::min(12, theta));
}

int CSat::apply_solving_state_adjustment(int base_theta) {
    int theta = base_theta;

    // 冲突增长过快：收紧θ
    static int last_conflict_check = 0;
    static int high_conflict_count = 0;

    if (conflicts - last_conflict_check > 5000) {
        double conflict_growth = (double)(conflicts - last_conflict_check) / 5000.0;

        if (conflict_growth > 1.3) {  // 冲突增长过快
            high_conflict_count++;
            if (high_conflict_count >= 2) {
                theta = std::max(5, theta - 1);
                high_conflict_count = 0;
            }
        } else if (conflict_growth < 0.7) {  // 冲突增长缓慢
            high_conflict_count = 0;
            // 适当放宽
            if (base_theta < 8) {
                theta = std::min(10, theta + 1);
            }
        }

        last_conflict_check = conflicts;
    }

    // 深度搜索时收紧
    int decision_depth = pos_in_trail.size();
    if (decision_depth > 30) {
        theta = std::max(5, theta - 1);
    }

    return theta;
}

void CSat::alloc_memory(int maxvar) {
    int maxlit = maxvar << 1 | 1;

    var_mem.resize(maxvar + 1);
    lit_mem.resize(maxlit + 1);

    tabu_stamp_arr = new int[maxvar + 1];
    var_stamp = new int[maxvar + 1];
    simu_prop = new double[maxvar + 1];
    saved = new int[maxvar + 1];
    local_best = new int[maxvar + 1];
    assgined_vars_by_level = new vec<int>[maxvar + 1];
    mark = new int[maxvar + 1];
    injheap = new int[maxvar + 1];
    var_activity = new double[maxvar + 1];
    gate_activity = new double[maxvar + 1];
    cwatches = new std::unordered_set<int>[maxlit + 1];
    vmtf_stamp = new int[maxvar + 1];

    // 初始化数组
    for (int i = 1; i <= maxvar; i++) {
        var_stamp[i] = 0;
        saved[i] = 0;
        local_best[i] = 0;
        mark[i] = 0;
        injheap[i] = 0;
        var_activity[i] = 0.0;
        gate_activity[i] = 0.0;
        simu_prop[i] = 0.0;
        tabu_stamp_arr[i] = 0;
        vmtf_stamp[i] = 0;
    }

    watches = new vec<Watcher>[maxlit + 1];
    watches_bin = new vec<int>[maxlit + 1];
    watches_tri = new vec<int>[maxlit + 1];

    assigned = new type_assigned[maxvar + 1];
    value = new int[maxlit + 1];

    for (int i = 1; i <= maxlit; i++)
        value[i] = 0;
    for (int i = 1; i <= maxvar; i++)
        assigned[i].level = 0;

    heap.setComp(GreaterActivity(var_activity));
    jheap.setComp(GreaterActivity(gate_activity));
    tabu_heap.setComp(TBLessActivity(tabu_stamp_arr));

    // 初始化RA队列
    raq.value = value;
}

void CSat::bump_clause(Clause &cls, double coeff) {
    if ((cls.activity += clause_inc * coeff) > 1e100) {
        for (CRef cref = 0; cref < clauseDB.end();) {
            Clause& cls = clauseDB[cref];
            cref += sizeof(Clause) / 4 + cls.size;
            if (!cls.is_deleted)
                cls.activity *= 1e-100;
        }
        clause_inc *= 1e-100;
    }
}

void CSat::assign(int lit, int level, std::pair<int, int> reason) {
    assert(value[lit] == 0);

    int g = lit2pvar(lit);
    value[lit] = 1, value[notlit(lit)] = -1;
    assigned[g].level = level;
    assigned[g].reason = reason;
    trail.push(lit);

    if(branchMode == BranchMode::JFRONTIER) {
        if (!injheap[g]) {
            heap_insert(g);
        }
    }
}

void CSat::build_data_structure() {
    // 初始化扇出关系
    for (int i = num_inputs + 1; i <= num_vars; i++) {
        Variable &var = VAR(i);
        for (int fanin_lit : var.fanin_lits) {
            int fanin_var = lit2pvar(fanin_lit);
            VAR(fanin_var).fanout_vars.push(i);
        }
    }

    // 初始化门子句
    for (int i = num_inputs + 1; i <= num_vars; i++) {
        Variable &var = VAR(i);
        if (var.is_delete || var.fanin_lits.size() != 2) continue;

        int i0 = var.fanin_lits[0], i1 = var.fanin_lits[1], out = var.out;
        if(var.type == AND) {
            CRef cr0, cr1, cr2;
            Clause &c0 = clauseDB[cr0 = clauseDB.allocate(2)];
            Clause &c1 = clauseDB[cr1 = clauseDB.allocate(2)];
            Clause &c2 = clauseDB[cr2 = clauseDB.allocate(3)];
            c0[0] = (out ^ 1); c0[1] = i0;
            c1[0] = (out ^ 1); c1[1] = i1;
            c2[0] = out; c2[1] = (i0 ^ 1); c2[2] = (i1 ^ 1);
            var.clauses.push(cr0); var.clauses.push(cr1); var.clauses.push(cr2);
        } else if (var.type == XOR) {
            CRef cr0, cr1, cr2, cr3;
            Clause &c0 = clauseDB[cr0 = clauseDB.allocate(3)];
            Clause &c1 = clauseDB[cr1 = clauseDB.allocate(3)];
            Clause &c2 = clauseDB[cr2 = clauseDB.allocate(3)];
            Clause &c3 = clauseDB[cr3 = clauseDB.allocate(3)];
            c0[0] = (out ^ 1); c0[1] = i0; c0[2] = i1;
            c1[0] = out; c1[1] = (i0 ^ 1); c1[2] = i1;
            c2[0] = out; c2[1] = i0; c2[2] = (i1 ^ 1);
            c3[0] = (out ^ 1); c3[1] = (i0 ^ 1); c3[2] = (i1 ^ 1);
            var.clauses.push(cr0); var.clauses.push(cr1);
            var.clauses.push(cr2); var.clauses.push(cr3);
        }
    }
}

CRef CSat::add_learning_clause(int lbd, int cipher_cnt) {
    assert(learn.size() > 0);

    CRef cref = clauseDB.allocate(learn.size());
    Clause& clause = clauseDB[cref];
    clause.lbd = lbd;
    clause.size = learn.size();
    clause.activity = 0;
    clause.is_deleted = 0;
    clause.learn = 1;

    for (int i = 0; i < learn.size(); i++) {
        clause[i] = learn[i];
    }

    if(clause.size == 3) {
        watches_tri[notlit(clause[0])].push(cref);
        watches_tri[notlit(clause[1])].push(cref);
    } else {
        watches[notlit(clause[0])].push(Watcher{cref, clause[1]});
        watches[notlit(clause[1])].push(Watcher{cref, clause[0]});
    }

    return cref;
}

void CSat::restart() {
    fast_lbd_sum = lbd_queue_size = lbd_queue_pos = 0;
    backtrack(0);
    int phase_rand = rand() % 100; // 概率性重新相位
    if ((phase_rand -= 60) < 0)
        for (int i = 1; i <= num_vars; i++)
            saved[i] = local_best[i];
    else if ((phase_rand -= 5) < 0)
        for (int i = 1; i <= num_vars; i++)
            saved[i] = -local_best[i];
    else if ((phase_rand -= 10) < 0)
        for (int i = 1; i <= num_vars; i++)
            saved[i] = rand() % 2 ? 1 : -1;
}

void CSat::rephase() {
    rephases = 0, threshold *= 0.9, rephase_limit += 8192;
}

// 电路特征分析函数
void CSat::analyze_circuit_features() {
    circuit_features.analyze(this);
}

void CSat::classify_circuit_type() {
    circuit_features.classify_circuit();
}

void CSat::print_circuit_features() {
    circuit_features.print();
}

// ========== 策略选择系统 ==========

void CSat::select_bumping_strategy() {
    // 分析电路特征
    if (!features_analyzed) {
        analyze_circuit_features();
    }

    // 处理用户强制指定的模式
    if (OPT(gate_aware_mode) == 1) {
        // 强制算术电路模式
        using_xvsids = true;
        using_gate_aware = false;
        OPT(enable_xvsids) = 1;
        OPT(enable_gate_aware) = 0;
        printf("c Force mode: Arithmetic circuit -> XVSIDS\n");
        return;
    } else if (OPT(gate_aware_mode) == 2) {
        // 强制控制电路模式
        using_xvsids = false;
        using_gate_aware = true;
        OPT(enable_xvsids) = 0;
        OPT(enable_gate_aware) = 1;
        printf("c Force mode: Control circuit -> Gate-aware\n");
        return;
    }

    // 自动模式：根据电路特征选择
    if (circuit_features.circuit_type == CircuitFeatures::Type::ARITHMETIC) {
        // 算术电路：使用原始的XVSIDS
        using_xvsids = true;
        using_gate_aware = false;
        OPT(enable_xvsids) = 1;
        OPT(enable_gate_aware) = 0;
        printf("c Auto mode: Arithmetic circuit (XOR ratio=%.2f%%) -> XVSIDS\n",
               circuit_features.xor_ratio * 100);
    } else {
        // 非算术电路：使用门类型感知
        using_xvsids = false;
        using_gate_aware = true;
        OPT(enable_xvsids) = 0;
        OPT(enable_gate_aware) = 1;

        // 设置门类型感知参数
        if (circuit_features.circuit_type == CircuitFeatures::Type::CONTROL) {
            gate_bumping.set_for_control();
            printf("c Auto mode: Control circuit -> Gate-aware (control optimized)\n");
        } else if (circuit_features.circuit_type == CircuitFeatures::Type::SMALL) {
            gate_bumping.set_for_small();
            printf("c Auto mode: Small circuit -> Gate-aware (conservative)\n");
        } else {
            gate_bumping.set_for_mixed();
            printf("c Auto mode: Mixed circuit -> Gate-aware (balanced)\n");
        }
    }
}

void CSat::init_gate_aware_system() {
    // 根据电路类型设置门类型感知参数
    if (circuit_features.circuit_type == CircuitFeatures::Type::CONTROL) {
        gate_bumping.set_for_control();
    } else if (circuit_features.circuit_type == CircuitFeatures::Type::SMALL) {
        gate_bumping.set_for_small();
    } else {
        gate_bumping.set_for_mixed();
    }

    // 打印初始设置
    gate_bumping.print();
}

void CSat::update_neighbors_for_gate_aware() {
    // 更新所有变量的邻居关系（收集所有门类型）
    for (int i = 1; i <= num_vars; i++) {
        Variable &var = VAR(i);
        if (var.is_delete) continue;

        // 清空现有邻居
        var.neighbors.clear();

        // 添加输入邻居
        for (int fanin_lit : var.fanin_lits) {
            int fanin_var = lit2pvar(fanin_lit);
            if (!VAR(fanin_var).is_delete) {
                var.neighbors.push(fanin_var);
            }
        }

        // 添加输出邻居
        for (VRef fanout_vref : var.fanout_vars) {
            if (!VAR(fanout_vref).is_delete) {
                var.neighbors.push(fanout_vref);
            }
        }

        // 去重
        var.neighbors.unique();
    }
}
