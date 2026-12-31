/* A local optimization pass. Only accept a tree of scalar local loads,
   integer constants and the checked type's own modular operations. Calls,
   array loads, division, guards and other effects are never duplicated. */
typedef struct {
    Type *type;
    Local *variables[ALG_VARS];
    LLVMValueRef loads[ALG_VARS], generated[ALG_NODES], original[ALG_NODES];
    int ids[ALG_NODES], count, variables_used;
} Calculation;

static int read_algebra(Calculation *c, LLVMValueRef v, int level) {
    if (level > 48 || c->count >= ALG_NODES) return 0;
    if (LLVMIsAConstantInt(v)) return algebra_node(ALG_CONST,0,0,LLVMConstIntGetZExtValue(v));
    if (LLVMIsALoadInst(v) && !LLVMGetVolatile(v)) {
        LLVMValueRef slot = LLVMGetOperand(v,0);
        for (int i = 0; i < c->variables_used; i++)
            if (c->variables[i]->addr == slot) return algebra_node(ALG_VAR,0,0,i);
        if (c->variables_used == ALG_VARS) return 0;
        for (int i = 0; i < count; i++) {
            Local *l = &locals[i];
            if (l->addr != slot || l->view || l->type != c->type) continue;
            int k = c->variables_used++;
            c->loads[k] = v;
            c->variables[k] = l;
            return algebra_node(ALG_VAR,0,0,k);
        }
        return 0;
    }
    if (!LLVMIsACallInst(v)) return 0;
    for (int i = 0; i < c->count; i++)
        if (c->original[i] == v) return c->ids[i];
    int op = PLUS;
    while (op <= TIMES && LLVMGetCalledValue(v) != c->type->ops[op]) op++;
    if (op > TIMES) return 0;
    int a = read_algebra(c,LLVMGetOperand(v,0),level+1);
    if (!a) return 0;
    int b = read_algebra(c,LLVMGetOperand(v,1),level+1);
    if (!b || c->count == ALG_NODES) return 0;
    int id = algebra_node(op,a,b,0);
    c->original[c->count] = v;
    c->ids[c->count++] = id;
    return id;
}

static int cheapest(int i) { return arena.best[arena.group[i]]; }

static bool match_law(const Law *law, int pattern, int id, int *bindings) {
    AlgebraNode p = law->nodes[pattern], n = arena.nodes[id];
    if (p.op == ALG_VAR) {
        int *slot = &bindings[p.value];
        if (!*slot) *slot = id;
        return arena.group[*slot] == arena.group[id];
    }
    if (p.op != n.op) return false;
    if (p.op == ALG_CONST) return (p.value & arena.mask) == n.value;
    return match_law(law,p.left,n.left,bindings) && match_law(law,p.right,n.right,bindings);
}

static int substitute(const Law *law, int pattern, int *bindings, int *memo) {
    if (memo[pattern]) return memo[pattern];
    AlgebraNode n = law->nodes[pattern];
    if (n.op == ALG_VAR) return bindings[n.value];
    if (n.op == ALG_CONST) return algebra_node(ALG_CONST,0,0,n.value);
    int left = substitute(law,n.left,bindings,memo);
    if (!left) return 0;
    int right = substitute(law,n.right,bindings,memo);
    return memo[pattern] = algebra_node(n.op,left,right,0);
}

static int expand_poly(const Polynomial *p) {
    int sum = 0;
    for (unsigned i = 0; i < p->size; i++) {
        uint64_t powers = p->term[i].powers, k = p->term[i].coefficient;
        int term = 0;
        for (int v = 0; powers; v++, powers >>= 8) {
            for (unsigned j = 0; j < (powers & 255); j++) {
                int var = algebra_node(ALG_VAR,0,0,v);
                term = term ? algebra_node(TIMES,term,var,0) : var;
                if (!term) return 0;
            }
        }
        if (!term) term = algebra_node(ALG_CONST,0,0,k);
        else if (k != 1) term = algebra_node(TIMES,term,algebra_node(ALG_CONST,0,0,k),0);
        if (!term) return 0;
        sum = sum ? algebra_node(PLUS,sum,term,0) : term;
        if (!sum) return 0;
    }
    return sum ? sum : algebra_node(ALG_CONST,0,0,0);
}

static int reductions;
static void optimize_classes(Definition *d, int root, bool *matched) {
    expand_poly(&arena.keys[root]);
    for (int pass = 0, begin = 1; pass < 4; pass++) {
        int end = arena.used;
        for (int id = 1; id <= end && arena.used < ALG_NODES-1; id++) {
            AlgebraNode n = arena.nodes[id];
            if (n.op > TIMES) continue;
            /* Rebuild parents with equivalent cheaper children. */
            algebra_node(n.op,cheapest(n.left),cheapest(n.right),0);
            if (id < begin) continue;
            for (int i = 0; i < law_count; i++) {
                const Law *law = &laws[i];
                if (law->definition != d) continue;
                for (int dir = 0; dir < 2; dir++) {
                    int from = dir ? law->right : law->left;
                    int to = dir ? law->left : law->right;
                    if (law->nodes[from].op != n.op) continue;
                    int bindings[ALG_VARS] = {0}, memo[ALG_PATTERN] = {0};
                    if (match_law(law,from,id,bindings)) {
                        int candidate = substitute(law,to,bindings,memo);
                        if (candidate) matched[i] = true;
                        if (candidate && arena.group[id] != arena.group[candidate])
                            fail("internal error: non-equivalent axiom instantiation");
                    }
                }
            }
        }
        if (arena.used == end) break;
        begin = end+1;
    }
}

static int count_arithmetic(int id, bool *seen) {
    if (seen[id] || arena.nodes[id].op > TIMES) return 0;
    seen[id] = true;
    int left = count_arithmetic(arena.nodes[id].left,seen);
    return left + 1 + count_arithmetic(arena.nodes[id].right,seen);
}

static void describe(Calculation *c, int id, int *remaining) {
    if (*remaining <= 0) return;
    if (!--*remaining) { fputs("...",stderr); return; }
    AlgebraNode n = arena.nodes[id];
    if (n.op == ALG_VAR) fputs(c->variables[n.value]->id.text,stderr);
    else if (n.op == ALG_CONST) fprintf(stderr,"%llu",(unsigned long long)n.value);
    else {
        fputc('(',stderr);
        describe(c,n.left,remaining);
        fprintf(stderr," %c ","+-*"[n.op]);
        describe(c,n.right,remaining);
        fputc(')',stderr);
    }
}

static LLVMValueRef lower_algebra(Calculation *c, int id) {
    if (c->generated[id]) return c->generated[id];
    AlgebraNode n = arena.nodes[id];
    if (n.op == ALG_VAR) return c->loads[n.value];
    if (n.op == ALG_CONST) return LLVMConstInt(c->type->ir,n.value,0);
    LLVMValueRef args[2];
    args[0] = lower_algebra(c,n.left);
    args[1] = lower_algebra(c,n.right);
    return c->generated[id] = LLVMBuildCall2(builder,c->type->signature,
                                             c->type->ops[n.op],args,2,"reduced");
}

static Value optimize_value(Value value, Name at) {
    Type *t = value.type;
    if (no_algebra || t->refinement || !t->bits || !t->origin || !supports_polynomials(t->origin) ||
        !LLVMIsACallInst(value.ir)) return value;
    Calculation c = {.type=t};
    reset_arena(t->bits);
    int root = read_algebra(&c,value.ir,0);
    if (!root || !c.count) return value;
    bool matched[ALG_RULES] = {false};
    optimize_classes(t->origin, root, matched);
    int best = cheapest(root);
    bool seen[ALG_NODES] = {false};
    int after = count_arithmetic(best,seen);
    if (after >= c.count) return value;
    reductions++;
    if (explain) {
        int budget = 100;
        report("\n%s:%d  %s  [%s, mod 2^%u]\n  original  ",path,at.row,
                active ? active->id.text : "main",t->id.text,t->bits);
        describe(&c,root,&budget);
        for (int i = 0; i < law_count; i++)
            if (matched[i]) report("\n  matched   %s:%d  %s",
                                    laws[i].file, laws[i].row, laws[i].expression);
        fprintf(stderr,"\n  search    %d nodes, %u polynomial term%s\n  result    ",
                arena.used,arena.keys[root].size,arena.keys[root].size == 1 ? "" : "s");
        budget = 100;
        describe(&c,best,&budget);
        fprintf(stderr,"\n  operations  %d -> %d\n",c.count,after);
    }
    value.ir = lower_algebra(&c,best);
    for (int i = c.count-1; i >= 0; i--)
        if (!LLVMGetFirstUse(c.original[i])) LLVMInstructionEraseFromParent(c.original[i]);
    return value;
}
