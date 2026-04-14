#include <algorithm>
#include <unordered_set>

#include "solver.h"


struct LessActivity {
    const int *activity;
    const CSat *csat;
    bool operator() (int a, int b) const {
        if(activity[a] != activity[b]) {
            return activity[a] > activity[b];
        }

        auto &var_a = csat->var_mem[a];
        auto &var_b = csat->var_mem[b];

        return var_a.clauses.size() > var_b.clauses.size();
    }
    LessActivity(): csat(nullptr), activity(nullptr) {}
    LessActivity(const CSat *csat, const int *activity): csat(csat),activity(activity) {}
};

void CSat::resolve() {
    // 记录初始状态
    int initial_vars = num_vars;
    int initial_clauses = clauseDB.size();
    auto start_time = std::chrono::high_resolution_clock::now();

    int old_clauses = clauseDB.size();

    int *resolve_cost = new int[num_vars + 1];

    Heap<LessActivity> heap;
    heap.setComp(LessActivity(this, resolve_cost));

    // 计算每个单扇出变量的消元成本
    for(int i = num_inputs+1; i <= num_vars; i++) {
        if(VAR(i).fanout_vars.size() == 1) {
            resolve_cost[i] = resolve_var(i, 1);
        }
    }

    // 插入堆中
    for(int i = num_inputs+1; i <= num_vars; i++) {
        if(VAR(i).fanout_vars.size() == 1) {
            heap.insert(i);
        }
    }

    int num_resolved = 0;
    int merge_attempts = 0;
    int merge_success = 0;
    int merge_skipped_by_theta = 0;

    while(!heap.empty()) {
        VRef vref = heap.pop();
        Variable &var = VAR(vref);
        if(var.fanout_vars.size() != 1) continue;

        VRef fanout_vref = var.fanout_vars[0];
        Variable &fanout_var = VAR(fanout_vref);

        // XOR门不合并（保持原策略）
        if(var.type == XOR || fanout_var.type == XOR) {
            continue;
        }

        merge_attempts++;

        // 计算新LUT的输入数
        int new_inputs = fanout_var.fanin_lits.size() + var.fanin_lits.size() - 1;

        // 使用智能θ判断是否合并 - 调用CSat的成员函数
        int smart_theta = compute_smart_theta();

        // 调试输出：每50次合并检查输出一次

        static int debug_count = 0;
        if (debug_count++ % 50 == 0) {
            const char* var_type = (var.type == XOR) ? "XOR" :
                                  (var.type == AND) ? "AND" : "LUT";
            const char* fanout_type = (fanout_var.type == XOR) ? "XOR" :
                                     (fanout_var.type == AND) ? "AND" : "LUT";
           /* printf("c Merge check[%d]: var%d(%s)+fanout%d(%s)=%d inputs, theta=%d %s\n",
                   merge_attempts, vref, var_type,
                   fanout_vref, fanout_type, new_inputs, smart_theta,
                   (new_inputs > smart_theta) ? "skip" : "try");*/
        }

        if (new_inputs > smart_theta) {
            merge_skipped_by_theta++;
            continue;
        }

        // 执行消元
        int cost = resolve_var(vref, 0);
        merge_success++;

        var.is_delete = 1;
        num_resolved++;

        // 更新相关变量的消元成本
        for(int fanin_lit : fanout_var.fanin_lits) {
            VRef fanin_ref = (fanin_lit / 2);
            Variable &fanin_var = VAR(fanin_ref);
            if(heap.inHeap(fanin_ref) && fanin_var.fanout_vars.size() == 1) {
                resolve_cost[fanin_ref] = resolve_var(fanin_ref, 1);
                heap.update(fanin_ref);
            }
        }

        if(fanout_var.fanout_vars.size() == 1) {
            if(heap.inHeap(fanout_vref)) {
                resolve_cost[fanout_vref] = resolve_var(fanout_vref, 1);
                heap.update(fanout_vref);
            }
        }
    }

    // 收缩子句数据库
    shrink_clauses();

    // 输出消元统计信息
    auto end_time = std::chrono::high_resolution_clock::now();
    double elapsed = std::chrono::duration<double>(end_time - start_time).count();

    // 输出简化版本（只保留关键信息）
    printf("c num_resolved %d (%.2f%%) vars: %d -> %d clauses: %d -> %d\n",
           num_resolved,
           (double)num_resolved / initial_vars * 100,
           initial_vars, num_vars,
           initial_clauses, clauseDB.size());
    printf("c elimination time: %.2f s\n", elapsed);

    delete[] resolve_cost;
}

int CSat::resolve_var(VRef vref, bool test) {
    Variable &var = VAR(vref);
    assert(var.fanout_vars.size() == 1);

    double total_resolved_lits = 0;

    int pos_lit = var.out;
    int neg_lit = (var.out ^ 1);

    vec<CRef> pos_clauses;
    vec<CRef> neg_clauses;

    for(CRef cref : var.clauses) {
        if(clauseDB[cref].find_lit_swap_first(pos_lit)) pos_clauses.push(cref);
        else if(clauseDB[cref].find_lit_swap_first(neg_lit)) neg_clauses.push(cref);
        else assert(false); // 一个门的子句不可能不包含自己的输出变量

        total_resolved_lits -= clauseDB[cref].size;
    }

    VRef fanout_vref = var.fanout_vars[0];
    Variable &fanout_var = VAR(fanout_vref);

    int num_clauses = fanout_var.clauses.size();

    int clause_idx = 0;
    for(CRef cref : fanout_var.clauses) {
        Clause &cls = clauseDB[cref];
        if(cls.find_lit_swap_first(pos_lit)) pos_clauses.push(cref);
        else if(cls.find_lit_swap_first(neg_lit)) neg_clauses.push(cref);
        else if(!test) fanout_var.clauses[clause_idx++] = cref;
        total_resolved_lits -= cls.size;
    }
    if(!test) fanout_var.clauses.setsize(clause_idx);

    // 子句笛卡尔乘积
    for(CRef p_clause_ref : pos_clauses) {
        Clause &p_clause = clauseDB[p_clause_ref];
        for(CRef n_clause_ref : neg_clauses) {
            Clause &n_clause = clauseDB[n_clause_ref];

            std::unordered_set<int> resolved_lits;

            bool has_complementary = false;

            for(int i=1; i<p_clause.size; i++) {
                int lit = p_clause[i];
                if(resolved_lits.count(lit)) continue;
                if(resolved_lits.count(notlit(lit))) { has_complementary = true; break; };
                resolved_lits.insert(lit);
            }

            if(has_complementary) continue;

            for(int i=1; i<n_clause.size; i++) {
                int lit = n_clause[i];
                if(resolved_lits.count(lit)) continue;
                if(resolved_lits.count(notlit(lit))) { has_complementary = true; break; };
                resolved_lits.insert(lit);
            }

            if(has_complementary) continue;

            if(!test) {
                CRef resolved_cref = clauseDB.allocate(resolved_lits.size());
                Clause &resolved_clause = clauseDB[resolved_cref];
                int tmp_ptr = 0;

                for(int lit : resolved_lits) {
                    resolved_clause[tmp_ptr++] = lit;
                }
                assert(tmp_ptr >= 2);
                assert(tmp_ptr == resolved_clause.size);
                fanout_var.clauses.push(resolved_cref);
            }

            total_resolved_lits += resolved_lits.size();
        }
    }

    if(!test) {
        // 标记原始子句为删除
        for(CRef p_clause_ref : pos_clauses) { clauseDB[p_clause_ref].is_deleted = 1; }
        for(CRef n_clause_ref : neg_clauses) { clauseDB[n_clause_ref].is_deleted = 1; }

        fanout_var.type = LUT;

        // 从fanout_var的输入中移除被消元的变量
        assert(fanout_var.fanin_lits.erase(pos_lit) || fanout_var.fanin_lits.erase(neg_lit));

        // 将被消元变量的输入添加到fanout_var
        for(int fanin_lit : var.fanin_lits) {
            fanout_var.fanin_lits.push(fanin_lit);
            Variable &fanin_var = VAR(lit2pvar(fanin_lit));
            fanin_var.fanout_vars.push(fanout_vref);
            fanin_var.fanout_vars.erase(vref);
            fanin_var.fanout_vars.unique();
        }

        fanout_var.fanin_lits.unique();
    }

    return total_resolved_lits;
}
