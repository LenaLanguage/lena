/* Infer laws from the actual LLVM primitives, never from the spelling
   of a type or the presence of user-written equalities. */
static const char *primitive_name(Binary f) {
    if (f == LLVMBuildFAdd) return "fadd";
    if (f == LLVMBuildFSub) return "fsub";
    if (f == LLVMBuildFMul) return "fmul";
    if (f == LLVMBuildFDiv) return "fdiv";
    if (f == LLVMBuildAdd) return "add";
    if (f == LLVMBuildSub) return "sub";
    if (f == LLVMBuildMul) return "mul";
    if (f == LLVMBuildXor) return "xor";
    if (f == LLVMBuildAnd) return "and";
    if (f == LLVMBuildOr) return "or";
    if (f == LLVMBuildUDiv) return "udiv";
    if (f == LLVMBuildURem) return "urem";
    return "unknown";
}

static void inspect_operator(char symbol, Binary fn, uint64_t mask) {
    if (!fn) return;
    printf("  %c  @LLVM::%s",symbol,primitive_name(fn));
    if (fn == LLVMBuildAdd || fn == LLVMBuildMul || fn == LLVMBuildXor ||
        fn == LLVMBuildAnd || fn == LLVMBuildOr) {
        uint64_t neutral = fn == LLVMBuildMul ? 1 : fn == LLVMBuildAnd ? mask : 0;
        printf("  associative, commutative, identity = %llu",(unsigned long long)neutral);
        if (fn == LLVMBuildAdd) printf(", inverse = -x (modular)");
        if (fn == LLVMBuildXor) printf(", inverse = x");
        if (fn == LLVMBuildMul || fn == LLVMBuildAnd) printf(", absorbing = 0");
        if (fn == LLVMBuildAnd || fn == LLVMBuildOr) printf(", idempotent");
    }
    putchar('\n');
}

static int inspect_type(const char *query) {
    Name key = {0};
    if (!query[0] || strlen(query) >= NAME) goto unknown;
    strcpy(key.text,query);
    char *separator = strstr(key.text,"::");
    if (separator) {
        *separator = 0;
        for (int i = 0; i < naliases; i++)
            if (!aliases[i].owner && !strcmp(aliases[i].alias.text,key.text))
                key.unit = aliases[i].target;
        if (!key.unit) goto unknown;
        memmove(key.text,separator+2,strlen(separator+2)+1);
    }
    if (!*key.text) goto unknown;
    Type *type = lookup_type(key);
    Definition *d = NULL;
    unsigned bits = 0;
    if (type) {
        d = type->origin;
        bits = type->bits;
    } else {
        char *tilde = strchr(key.text,'~');
        if (!tilde || tilde == key.text || !isdigit((unsigned char)tilde[1])) goto unknown;
        *tilde++ = 0;
        char *end;
        unsigned long n = strtoul(tilde,&end,10);
        d = lookup_def(key);
        if (*end || !n || n > 64 || !d || d->bits || lookup_type(key)) goto unknown;
        bits = (unsigned)n;
        for (int i = 0; !d->floating && i < d->count; i++) if (!constant_fits(&d->constants[i],bits,d->is_signed)) {
            report("error: %s out of range for %s\n",d->constants[i].id.text,query);
            return 1;
        }
    }
    printf("Type: %s\n",query);
    for (int i = 0; type && i < nproc; i++) {
        Procedure *p = &procedures[i];
        if ((!p->conversion && !p->named_morphism) || (p->args[0] != type && p->result != type)) continue;
        if (p->id.unit != src.unit && !(opened[src.unit] & (1u << p->id.unit))) continue;
        printf("Morphism: %s -> %s via %s(x)\n",p->args[0]->id.text,p->result->id.text,
               p->conversion ? p->result->id.text : p->id.text);
        inspect_conversion(p);
    }
    if (type && type->sum) {
        printf("Representation: tagged union, %d variants\n",type->sum->count);
        for (int i = 0; i < type->sum->count; i++)
            printf("  %d: %s\n",i,type->sum->items[i]->id.text);
        if (type->default_ir) puts("DEFAULT: nil");
        return 0;
    }
    if (type && type->refinement) {
        printf("Refinement of %s: ",d->parent->id.text);
        for (int i = 0; i < type->refinement->count; i++) {
            Bound *b = &type->refinement->bounds[i];
            printf("%sx %s %s",i ? " and " : "",b->symbol,b->text);
        }
        printf("\nDEFAULT: %s\n",type->default_ir ?
               d->constants[constant_index(d,(Name){.text="DEFAULT"})].text : "none");
        puts("Arithmetic: checked\nPolynomial optimization: disabled");
        return 0;
    }
    inspect_builtin_casts(type);
    if (type && type->enumeration) {
        struct Enumeration *e = type->enumeration;
        printf("Representation: enum(%s)\n",e->base->id.text);
        for (int i = 0; i < e->count; i++)
            printf("  %s::%s = %llu\n",query,e->names[i].text,(unsigned long long)e->codes[i]);
        return 0;
    }
    if (type && type->record) {
        puts("Representation: struct");
        for (int i = 0; i < type->record->nf; i++)
            printf("  %s: %s\n",type->record->fields[i].text,type->record->types[i]->id.text);
        return 0;
    }
    if (d && d->parent) printf("Parent: %s\n",d->parent->id.text);
    for (int i = 0; d && i < d->count; i++)
        printf("  %s: %s\n",d->constants[i].id.text,d->constants[i].text);
    if (d && d->floating) {
        if (type) bits = type->real_bits;
        if (bits != 32 && bits != 64) goto unknown;
        printf("Representation: LLVM %s\n",bits == 32 ? "float" : "double");
        for (int op = 0; op < OPS; op++) inspect_operator("+-*/%"[op],d->ops[op],0);
        puts("Polynomial optimization: disabled");
        return 0;
    }
    if (!bits || !d) {
        puts("Representation: aggregate\nStructure: not inferred");
        return 0;
    }
    printf("Representation: LLVM i%u (%s)\n",bits,d->is_signed ? "signed" : "unsigned");
    if (!d->bits && d->id.text[0]) printf("Family: %s~%u\n",d->id.text,bits);
    uint64_t mask = UINT64_MAX >> (64-bits);
    puts("Operators:");
    bool any = false;
    for (int op = 0; op < OPS; op++) {
        if (d->ops[op]) any = true;
        inspect_operator("+-*/%"[op],d->ops[op],mask);
    }
    if (!any) puts("  none");
    bool modular = d->ops[PLUS] == LLVMBuildAdd && d->ops[TIMES] == LLVMBuildMul;
    bool boolean = d->ops[PLUS] == LLVMBuildXor && d->ops[TIMES] == LLVMBuildAnd;
    if (modular || boolean) {
        puts("Distributivity: both sides");
        if (boolean || bits == 1) {
            puts("Structure (+,*): Boolean ring with identity\nCharacteristic: 2");
            puts("Identities: x + x = 0, x * x = x");
        } else {
            puts("Structure (+,*): commutative ring with identity");
            if (bits == 64) puts("Characteristic: 18446744073709551616");
            else printf("Characteristic: %llu\n",(unsigned long long)(mask+1));
        }
        if (d->ops[MINUS] && d->ops[MINUS] != (modular ? LLVMBuildSub : LLVMBuildXor))
            puts("Note: declared - differs from ring subtraction");
    } else puts("Structure (+,*): not inferred");
    int n = 0;
    for (int i = 0; i < law_count; i++) if (laws[i].definition == d) n++;
    printf("Verified user identities: %d\n",n);
    printf("Polynomial optimization: %s\n",supports_polynomials(d) && !no_algebra ? "enabled" : "disabled");
    return 0;
unknown:
    report("error: unknown type '%s' (try u17, unsigned~17 or mask~17)\n",query);
    return 1;
}
