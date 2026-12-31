/* Source numbers are stable when a generic body is replayed. A module is
   parsed once, but each importing source has its own set of bindings. */
typedef struct { Name alias; int owner, target; } ImportAlias;
static ImportAlias aliases[LIMIT];
static int naliases, prelude_unit, console_unit;
static unsigned opened[17];

static bool visible(Name declaration, Name reference) {
    if (strcmp(declaration.text, reference.text)) return false;
    int owner = declaration.unit;
    int scope = reference.unit ? reference.unit : src.unit;
    if (owner == scope) return true;
    if (!reference.unit && owner == prelude_unit && prelude_unit) return true;
    return (opened[scope] & (1u << owner)) != 0;
}

static bool has_type_members(Name id);

static Name qualified_name(void) {
    Name id = name();
    if (!is(":") || src.pos + 1 >= src.size || strcmp(src.items[src.pos+1].text, ":"))
        return id;
    for (int i = 0; i < naliases; i++) {
        ImportAlias a = aliases[i];
        if (a.owner == src.unit && !strcmp(a.alias.text, id.text)) {
            next(); next();
            Name member = name();
            member.unit = a.target;
            return member;
        }
    }
    if (has_type_members(id)) return id;
    fail_at(id, "unknown import alias");
}

static void bind_import(Name alias, int target) {
    if (!alias.text[0]) {
        opened[src.unit] |= (1u << target) | opened[target];
        return;
    }
    for (int i = 0; i < naliases; i++)
        if (aliases[i].owner == src.unit && !strcmp(aliases[i].alias.text, alias.text))
            fail_at(alias, "duplicate import alias");
    if (naliases == LIMIT) fail_at(alias, "too many import aliases");
    aliases[naliases++] = (ImportAlias){alias, src.unit, target};
}
