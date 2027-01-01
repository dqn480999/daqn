#include "daqn.hpp"

static std::string mangle_type(Type* t);

static bool is_derived_from(Type* child, Type* anc) {
    if (!child || !anc || child->kind != TypeKind::Struct || anc->kind != TypeKind::Struct) return false;
    StructDef* c = child->sdef;
    StructDef* a = anc->sdef;
    if (!c || !a) return false;
    if (c == a) return true;
    StructDef* p = c->base;
    int guard = 0;
    while (p && guard++ < 1024) {
        if (p == a) return true;
        p = p->base;
    }
    return false;
}

static std::string exp_name(const char* ctx) {
    return std::string(ctx);
}

static std::string mismatch_msg(const char* ctx, Type* expected, Type* got) {
    return exp_name(ctx) + ": expected " + type_name(expected) + ", got " + type_name(got);
}

static bool is_int_type(Type* t) {
    return t && t->kind == TypeKind::Int;
}

static bool adopt_float_literal(Expr* e, Type* target) {
    if (!e || !target || target->kind != TypeKind::Float) return false;
    if (e->kind == ExprKind::FloatLit) {
        e->ty = target;
        return true;
    }
    if (e->kind == ExprKind::Unary && e->uop == UnOp::Neg && e->lhs && adopt_float_literal(e->lhs, target)) {
        e->ty = target;
        return true;
    }
    return false;
}

static bool is_float_const_lit(Expr* e) {
    if (!e) return false;
    if (e->kind == ExprKind::FloatLit) return true;
    if (e->kind == ExprKind::Unary && e->uop == UnOp::Neg) return is_float_const_lit(e->lhs);
    return false;
}

static bool is_cmp(BinOp op) {
    return op == BinOp::Eq || op == BinOp::Ne || op == BinOp::Lt || op == BinOp::Le || op == BinOp::Gt || op == BinOp::Ge;
}

void Sema::push_scope() {
    scopes.emplace_back();
}

void Sema::pop_scope() {
    scopes.pop_back();
}

Var* Sema::lookup_var(const std::string& name) {
    for (size_t i = scopes.size(); i > 0; i--) {
        auto it = scopes[i - 1].find(name);
        if (it != scopes[i - 1].end()) return it->second;
    }
    auto it = prog.global_map.find(name);
    if (it != prog.global_map.end()) return it->second;
    return nullptr;
}

Var* Sema::new_local(const std::string& name, Type* ty, bool mut, SourceLoc loc, bool is_const, ConstValue cv) {
    auto v = std::make_unique<Var>();
    v->name = name;
    v->loc = loc;
    v->ty = ty;
    v->mutable_ = mut;
    v->is_const = is_const;
    v->cval = cv;
    v->resolved = true;
    Var* p = v.get();
    p->owner = cur_func;
    local_vars.push_back(std::move(v));
    if (cur_func) cur_func->vars.push_back(p);
    return p;
}

static void gather_interface_tree(StructDef* iface, std::vector<StructDef*>& out) {
    if (!iface) return;
    for (StructDef* x : out) if (x == iface) return;
    out.push_back(iface);
    for (StructDef* b : iface->interface_bases) gather_interface_tree(b, out);
}

static std::string method_short_name(const std::string& full) {
    size_t dot = full.find('.');
    return dot == std::string::npos ? full : full.substr(dot + 1);
}

EnumDef* Sema::instantiate_enum(EnumDef* gen, const std::vector<Type*>& args, SourceLoc loc) {
    if (args.size() != gen->type_params.size()) {
        fail(loc, "generic enum '" + gen->name + "' expects " + std::to_string(gen->type_params.size()) + " type arguments, got " + std::to_string(args.size()));
    }
    std::string key = gen->name;
    for (Type* a : args) key += "$" + mangle_type(a);
    auto cit = enum_inst_cache.find(key);
    if (cit != enum_inst_cache.end()) return cit->second;
    auto up = std::make_unique<EnumDef>();
    EnumDef* inst = up.get();
    inst->name = key;
    inst->loc = gen->loc;
    inst->is_tagged = true;
    inst->is_generic = false;
    inst->type_params = gen->type_params;
    inst->generic_origin = gen;
    inst->type_args = args;
    for (size_t i = 0; i < args.size(); i++) inst->subst[gen->type_params[i]] = args[i];
    for (const auto& it : gen->items) {
        EnumDef::Item ni;
        ni.name = it.name;
        ni.loc = it.loc;
        ni.has_parens = it.has_parens;
        ni.field_tns = it.field_tns;
        inst->items.push_back(ni);
    }
    enum_inst_cache[key] = inst;
    prog.enum_insts.push_back(std::move(up));
    resolve_tagged_enum(inst, inst->subst, loc);
    return inst;
}

void Sema::resolve_tagged_enum(EnumDef* ed, const std::unordered_map<std::string, Type*>& subst, SourceLoc loc) {
    if (ed->sdef && ed->resolved) return;
    auto saved_subst = type_subst;
    type_subst = subst;
    if (!ed->sdef) {
        auto sd = std::make_unique<StructDef>();
        sd->name = ed->name;
        sd->loc = ed->loc;
        sd->enum_def = ed;
        sd->resolved = true;
        sd->align = 8;
        sd->size = 8;
        prog.structs.push_back(std::move(sd));
        ed->sdef = prog.structs.back().get();
        auto t = std::make_unique<Type>();
        t->kind = TypeKind::Struct;
        t->sdef = ed->sdef;
        ed->sdef->ty = t.get();
        owned_struct_types.push_back(std::move(t));
        ed->ty = ed->sdef->ty;
    }
    if (ed->sdef->resolving) {
        type_subst = saved_subst;
        fail(loc, "tagged enum '" + ed->name + "' contains itself by value");
    }
    ed->sdef->resolving = true;
    int64_t max_payload = 0;
    int64_t max_align = 1;
    for (auto& item : ed->items) {
        item.field_tys.clear();
        item.field_offsets.clear();
        int64_t off = 0;
        for (TypeNode* tn : item.field_tns) {
            Type* ft = resolve_type(tn);
            if (ft->kind == TypeKind::Void) {
                type_subst = saved_subst;
                fail(tn->loc, "variant '" + item.name + "' field cannot have type void");
            }
            int64_t fa = type_align(ft);
            int64_t fs = type_size(ft);
            off = (off + fa - 1) / fa * fa;
            item.field_tys.push_back(ft);
            item.field_offsets.push_back(off);
            off += fs;
            if (fa > max_align) max_align = fa;
        }
        if (off > max_payload) max_payload = off;
    }
    type_subst = saved_subst;
    int64_t align = max_align > 8 ? max_align : 8;
    int64_t size = 8 + max_payload;
    size = (size + align - 1) / align * align;
    StructDef* sd = ed->sdef;
    sd->fields.clear();
    Field tagf;
    tagf.name = "$tag";
    tagf.loc = ed->loc;
    tagf.ty = ty_int(true, 64);
    tagf.offset = 0;
    sd->fields.push_back(tagf);
    if (max_payload > 0) {
        Field pf;
        pf.name = "$payload";
        pf.loc = ed->loc;
        pf.ty = make_array(ty_int(false, 8), max_payload);
        pf.offset = 8;
        sd->fields.push_back(pf);
    }
    sd->align = align;
    sd->size = size;
    sd->resolved = true;
    sd->resolving = false;
    ed->resolved = true;
    ed->ty = sd->ty;
}

EnumDef* Sema::resolve_enum_ref(const std::string& name, const std::vector<TypeNode*>& type_args, SourceLoc loc) {
    auto it = prog.enum_map.find(name);
    if (it == prog.enum_map.end()) fail(loc, "unknown enum '" + name + "'");
    EnumDef* ed = it->second;
    if (ed->is_generic) {
        if (type_args.empty()) fail(loc, "generic enum '" + name + "' requires type arguments, use " + name + "<...>");
        if (type_args.size() != ed->type_params.size()) {
            fail(loc, "generic enum '" + name + "' expects " + std::to_string(ed->type_params.size()) + " type arguments, got " + std::to_string(type_args.size()));
        }
        std::vector<Type*> args;
        for (TypeNode* at : type_args) {
            Type* aty = resolve_type(at);
            if (aty->kind == TypeKind::Void) fail(at->loc, "generic enum argument cannot be void");
            args.push_back(aty);
        }
        return instantiate_enum(ed, args, loc);
    }
    if (!type_args.empty()) fail(loc, "enum '" + name + "' is not generic");
    if (ed->is_tagged) resolve_tagged_enum(ed, {}, ed->loc);
    return ed;
}

Type* Sema::resolve_struct(StructDef* sd) {
    if (sd->resolved) return sd->ty;
    if (!sd->ty) {
        auto t = std::make_unique<Type>();
        t->kind = TypeKind::Struct;
        t->sdef = sd;
        owned_struct_types.push_back(std::move(t));
        sd->ty = owned_struct_types.back().get();
    }
    if (sd->resolving) fail(sd->loc, "type '" + sd->name + "' contains itself by value or has cyclic inheritance");
    sd->resolving = true;
    auto saved_subst = type_subst;
    for (const auto& kv : sd->subst) type_subst[kv.first] = kv.second;
    if (sd->is_interface) {
        std::vector<StructDef*> ibases;
        if (sd->base_tn) {
            std::vector<TypeNode*> tnodes;
            tnodes.push_back(sd->base_tn);
            for (TypeNode* tn : sd->iface_tns) tnodes.push_back(tn);
            for (TypeNode* tn : tnodes) {
                Type* bt = resolve_type(tn);
                if (bt->kind != TypeKind::Struct || !bt->sdef || !bt->sdef->is_interface) {
                    fail(tn->loc, "interface '" + sd->name + "' can inherit only from interfaces");
                }
                StructDef* bs = bt->sdef;
                if (bs == sd) fail(sd->loc, "interface '" + sd->name + "' cannot inherit from itself");
                bool dup = false;
                for (StructDef* x : ibases) if (x == bs) dup = true;
                if (dup) fail(tn->loc, "interface '" + sd->name + "' lists base interface '" + bs->name + "' more than once");
                resolve_struct(bs);
                ibases.push_back(bs);
            }
        }
        auto own = std::move(sd->interface_methods);
        sd->interface_methods.clear();
        std::unordered_map<std::string, Func*> seen;
        for (StructDef* base : ibases) {
            for (Func* m : base->interface_methods) {
                std::string mn = method_short_name(m->name);
                auto it = seen.find(mn);
                if (it != seen.end()) {
                    if (it->second == m) continue;
                    fail(sd->loc, "interface '" + sd->name + "' inherits method '" + mn + "' more than once");
                }
                seen[mn] = m;
                sd->interface_methods.push_back(m);
            }
        }
        for (Func* m : own) {
            std::string mn = method_short_name(m->name);
            if (seen.count(mn)) fail(m->loc, "interface '" + sd->name + "' redeclares inherited method '" + mn + "'");
            seen[mn] = m;
            sd->interface_methods.push_back(m);
        }
        sd->interface_bases = ibases;
        sd->fields.clear();
        sd->size = 16;
        sd->align = 8;
        sd->resolved = true;
        sd->resolving = false;
        type_subst = saved_subst;
        return sd->ty;
    }
    StructDef* base = nullptr;
    std::vector<StructDef*> ifaces;
    if (sd->base_tn) {
        if (!sd->is_class) fail(sd->loc, "only classes can inherit from another class or implement interfaces");
        std::vector<TypeNode*> tnodes;
        tnodes.push_back(sd->base_tn);
        for (TypeNode* tn : sd->iface_tns) tnodes.push_back(tn);
        for (TypeNode* tn : tnodes) {
            Type* bt = resolve_type(tn);
            if (bt->kind != TypeKind::Struct || !bt->sdef) {
                fail(tn->loc, "base type of class '" + sd->name + "' must be a class or interface");
            }
            StructDef* bs = bt->sdef;
            if (bs->is_interface) {
                if (bs == sd) fail(sd->loc, "class '" + sd->name + "' cannot implement itself");
                bool dup = false;
                for (StructDef* x : ifaces) if (x == bs) dup = true;
                if (dup) fail(tn->loc, "class '" + sd->name + "' lists interface '" + bs->name + "' more than once");
                ifaces.push_back(bs);
                resolve_struct(bs);
            } else if (bs->is_class) {
                if (base) fail(tn->loc, "class '" + sd->name + "' can have only one base class");
                if (bs == sd) fail(sd->loc, "class '" + sd->name + "' cannot inherit from itself");
                for (StructDef* p = bs; p; p = p->base) {
                    if (p == sd) fail(sd->loc, "cyclic inheritance involving class '" + sd->name + "'");
                }
                if (bs->resolving) fail(sd->loc, "cyclic inheritance involving class '" + sd->name + "'");
                resolve_struct(bs);
                base = bs;
            } else {
                fail(tn->loc, "base type of class '" + sd->name + "' must be a class or interface");
            }
        }
        sd->base = base;
        if (base) {
            for (const auto& im : base->iface_impls) sd->iface_impls.push_back(IfaceImpl{im.iface, -1, {}});
        }
        std::vector<StructDef*> all_ifaces;
        for (StructDef* iface : ifaces) gather_interface_tree(iface, all_ifaces);
        for (StructDef* iface : all_ifaces) {
            bool exists = false;
            for (const auto& im : sd->iface_impls) if (im.iface == iface) exists = true;
            if (!exists) sd->iface_impls.push_back(IfaceImpl{iface, -1, {}});
        }
    }
    if (base) {
        if (sd->declares_virtual && !base->has_vtable) {
            fail(sd->loc, "class '" + sd->name + "' cannot declare virtual methods because base class '" + base->name + "' has no virtual methods");
        }
        if (sd->declares_override && !base->has_vtable) {
            fail(sd->loc, "class '" + sd->name + "' has override methods but base class '" + base->name + "' has no virtual methods");
        }
        sd->has_vtable = base->has_vtable || sd->declares_virtual;
        for (const auto& own : sd->fields) {
            for (const auto& bf : base->fields) {
                if (bf.name == own.name) {
                    fail(own.loc, "field '" + own.name + "' in class '" + sd->name + "' duplicates inherited field");
                }
            }
        }
        std::vector<Field> own = std::move(sd->fields);
        sd->fields.clear();
        for (const auto& bf : base->fields) sd->fields.push_back(bf);
        int64_t offset = base->size;
        int64_t max_align = base->align;
        for (auto& f : own) {
            Type* ft = resolve_type(f.type_node);
            if (ft->kind == TypeKind::Void) fail(f.loc, "struct field '" + f.name + "' cannot have type void");
            f.ty = ft;
            int64_t fa = type_align(ft);
            int64_t fs = type_size(ft);
            offset = (offset + fa - 1) / fa * fa;
            f.offset = offset;
            offset += fs;
            if (fa > max_align) max_align = fa;
            sd->fields.push_back(f);
        }
        sd->align = max_align;
        sd->size = (offset + max_align - 1) / max_align * max_align;
        if (sd->size == 0) sd->size = 1;
    } else {
        if (sd->declares_override) fail(sd->loc, "class '" + sd->name + "' has override methods but no base class");
        sd->has_vtable = sd->declares_virtual;
        int64_t offset = sd->has_vtable ? 8 : 0;
        int64_t max_align = sd->has_vtable ? 8 : 1;
        for (auto& f : sd->fields) {
            Type* ft = resolve_type(f.type_node);
            if (ft->kind == TypeKind::Void) fail(f.loc, "struct field '" + f.name + "' cannot have type void");
            f.ty = ft;
            int64_t fa = sd->packed ? 1 : type_align(ft);
            int64_t fs = type_size(ft);
            offset = (offset + fa - 1) / fa * fa;
            f.offset = offset;
            offset += fs;
            if (fa > max_align) max_align = fa;
        }
        sd->align = max_align;
        sd->size = sd->packed ? offset : (offset + max_align - 1) / max_align * max_align;
        if (sd->size == 0) sd->size = 1;
    }
    if (sd->has_vtable) {
        if (base) sd->abstract_methods = base->abstract_methods;
        StructDef* msrc = (sd->is_instantiation && sd->generic_origin) ? sd->generic_origin : sd;
        for (const auto& kv : msrc->methods) {
            Func* m = kv.second;
            if (!m->is_instance) continue;
            if (!m->body) sd->abstract_methods.insert(kv.first);
            else sd->abstract_methods.erase(kv.first);
        }
        sd->is_abstract = !sd->abstract_methods.empty();
    }
    sd->resolved = true;
    sd->resolving = false;
    if (sd->has_vtable) prepare_vtable(sd);
    type_subst = saved_subst;
    return sd->ty;
}

void Sema::prepare_vtable(StructDef* sd) {
    if (!sd || !sd->has_vtable || sd->vtable_ready) return;
    if (sd->base && sd->base->has_vtable) {
        prepare_vtable(sd->base);
        sd->vtable_names = sd->base->vtable_names;
        sd->vtable_index = sd->base->vtable_index;
    }
    StructDef* src = (sd->is_instantiation && sd->generic_origin) ? sd->generic_origin : sd;
    for (const auto& kv : src->methods) {
        Func* m = kv.second;
        if (!m->is_instance) {
            if (m->is_virtual || m->is_override) fail(m->loc, "associated function '" + m->name + "' cannot be virtual or override");
            continue;
        }
        if (m->is_generic) {
            if (m->is_virtual || m->is_override) fail(m->loc, "virtual and override methods cannot be generic");
            continue;
        }
        auto it = sd->vtable_index.find(kv.first);
        if (it == sd->vtable_index.end()) {
            if (m->is_override) fail(m->loc, "method '" + kv.first + "' is marked 'override' but does not override a virtual method of a base class");
            if (m->is_virtual) {
                int slot = (int)sd->vtable_names.size();
                sd->vtable_index[kv.first] = slot;
                sd->vtable_names.push_back(kv.first);
            }
        }
    }
    sd->vtable_ready = true;
}

Func* Sema::lookup_method_template(StructDef* sd, const std::string& mname, StructDef** out_sd) {
    if (!sd) return nullptr;
    auto it = sd->methods.find(mname);
    if (it != sd->methods.end()) {
        if (out_sd) *out_sd = sd;
        return it->second;
    }
    if (sd->is_instantiation && sd->generic_origin) {
        auto git = sd->generic_origin->methods.find(mname);
        if (git != sd->generic_origin->methods.end()) {
            if (out_sd) *out_sd = sd;
            return git->second;
        }
    }
    if (sd->base) return lookup_method_template(sd->base, mname, out_sd);
    return nullptr;
}

bool Sema::class_implements(StructDef* cls, StructDef* iface) {
    if (!cls || !iface) return false;
    for (const auto& im : cls->iface_impls) if (im.iface == iface) return true;
    return false;
}

Func* Sema::find_concrete_method(StructDef* sd, const std::string& name) {
    if (!sd) return nullptr;
    auto it = sd->methods.find(name);
    if (it != sd->methods.end() && it->second->is_defined) return it->second;
    if (sd->is_instantiation && sd->generic_origin) {
        auto git = sd->generic_origin->methods.find(name);
        if (git != sd->generic_origin->methods.end()) return instantiate_class_method(sd, name);
    }
    if (it != sd->methods.end() && !it->second->is_defined) return it->second;
    if (sd->base) return find_concrete_method(sd->base, name);
    return nullptr;
}

static bool interface_prefix_compatible(StructDef* src, StructDef* dst) {
    if (!src || !dst) return false;
    if (src == dst) return true;
    if (dst->interface_methods.size() > src->interface_methods.size()) return false;
    for (size_t i = 0; i < dst->interface_methods.size(); i++) {
        if (src->interface_methods[i] != dst->interface_methods[i]) return false;
    }
    return true;
}

bool Sema::try_interface_wrap(Expr* e, Type* target) {
    if (!target || target->kind != TypeKind::Struct || !target->sdef || !target->sdef->is_interface) return false;
    if (!e || !e->ty) return false;
    StructDef* iface = target->sdef;
    if (type_eq(e->ty, target)) return true;
    bool ok = false;
    if (e->ty->kind == TypeKind::Null) {
        ok = true;
    } else if (e->ty->kind == TypeKind::Struct && e->ty->sdef && e->ty->sdef->is_interface) {
        if (!interface_prefix_compatible(e->ty->sdef, iface)) {
            fail(e->loc, "interface '" + e->ty->sdef->name + "' is not derived from interface '" + iface->name + "'");
        }
        e->ty = target;
        return true;
    } else if (e->ty->kind == TypeKind::Ptr && e->ty->base && e->ty->base->kind == TypeKind::Struct && e->ty->base->sdef && e->ty->base->sdef->is_class) {
        StructDef* cls = e->ty->base->sdef;
        if (!class_implements(cls, iface)) {
            fail(e->loc, "class '" + cls->name + "' does not implement interface '" + iface->name + "'");
        }
        ok = true;
    }
    if (!ok) return false;
    Expr old = *e;
    Expr* inner = prog.new_expr(old.kind, old.loc);
    *inner = old;
    *e = Expr();
    e->kind = ExprKind::InterfaceWrap;
    e->loc = old.loc;
    e->lhs = inner;
    e->ty = target;
    e->sdef = iface;
    e->lvalue = false;
    return true;
}

Func* Sema::instantiate_generic_method(StructDef* sd, Func* genm, std::unordered_map<std::string, Type*>& msubst, SourceLoc loc) {
    (void)loc;
    std::string mname = genm->name;
    size_t dot = mname.find('.');
    if (dot != std::string::npos) mname = mname.substr(dot + 1);
    std::string sname = sd->name + "." + mname;
    for (const auto& tp : genm->type_params) sname += "$" + mangle_type(msubst.at(tp));
    auto cit = inst_cache.find(sname);
    if (cit != inst_cache.end()) return cit->second;
    auto up = std::make_unique<Func>();
    Func* f = up.get();
    f->name = sname;
    f->loc = genm->loc;
    f->is_defined = true;
    f->is_instantiation = true;
    f->owner = sd;
    f->is_method = true;
    f->is_instance = genm->is_instance;
    f->is_const_method = genm->is_const_method;
    f->is_virtual = genm->is_virtual;
    f->is_override = genm->is_override;
    f->naked = genm->naked;
    f->no_inline = genm->no_inline;
    std::unordered_map<std::string, Type*> combined;
    if (sd->is_instantiation && sd->generic_origin) combined = sd->subst;
    for (const auto& kv : msubst) combined[kv.first] = kv.second;
    auto saved_subst = type_subst;
    type_subst = combined;
    for (const auto& p : genm->params) {
        Param np;
        np.name = p.name;
        np.loc = p.loc;
        if (!p.type_node) {
            if (p.name != "self") fail(p.loc, "invalid parameter in generic method");
            np.type_node = nullptr;
            np.ty = make_ptr(sd->ty);
            if (p.default_expr) fail(p.loc, "'self' cannot have a default value");
        } else {
            np.type_node = p.type_node;
            np.ty = resolve_type(p.type_node);
            if (np.ty->kind == TypeKind::Void) fail(p.loc, "parameter '" + p.name + "' cannot have type void");
            if (p.default_expr) {
                np.default_expr = clone_expr(p.default_expr, nullptr);
                check_expr(np.default_expr, np.ty, "default parameter");
                if (np.default_expr->cval.kind == ConstValue::Kind::None && !is_float_const_lit(np.default_expr)) {
                    fail(p.loc, "default parameter value must be a compile-time constant");
                }
            }
        }
        f->params.push_back(np);
    }
    f->ret_tn = genm->ret_tn;
    f->ret = f->ret_tn ? resolve_type(f->ret_tn) : ty_void();
    f->ret_agg = type_is_aggregate(f->ret);
    f->has_agg_param = false;
    for (const auto& p : f->params) if (type_is_aggregate(p.ty)) f->has_agg_param = true;
    f->body = clone_stmt(genm->body);
    inst_cache[sname] = f;
    prog.func_map[f->name] = f;
    prog.funcs.push_back(std::move(up));
    type_subst = combined;
    check_func(f);
    type_subst = saved_subst;
    return f;
}

Func* Sema::resolve_generic_method(StructDef* sd, Func* genm, Expr* call, size_t first_param, SourceLoc loc) {
    size_t nparams = genm->params.size() - first_param;
    size_t required = 0;
    for (size_t i = 0; i < nparams; i++) {
        if (!genm->params[first_param + i].default_expr) required = i + 1;
    }
    if (call->args.size() < required || call->args.size() > nparams) {
        std::string exp = required == nparams ? std::to_string(nparams) : (std::to_string(required) + " to " + std::to_string(nparams));
        fail(call->loc, "generic method '" + genm->name + "' expects " + exp + " arguments, got " + std::to_string(call->args.size()));
    }
    std::unordered_map<std::string, Type*> subst;
    if (!call->type_args.empty()) {
        if (call->type_args.size() != genm->type_params.size()) {
            fail(call->loc, "generic method '" + genm->name + "' expects " + std::to_string(genm->type_params.size()) + " type arguments, got " + std::to_string(call->type_args.size()));
        }
        for (size_t i = 0; i < call->type_args.size(); i++) {
            Type* t = resolve_type(call->type_args[i]);
            if (t->kind == TypeKind::Void) fail(call->type_args[i]->loc, "type argument cannot be void");
            subst[genm->type_params[i]] = t;
        }
    } else {
        std::vector<Expr*> margs = map_generic_args(call, genm, first_param, nparams, loc);
        for (size_t i = 0; i < nparams; i++) {
            if (!margs[i]) continue;
            Type* at = check_expr_raw(margs[i]);
            if (at->kind == TypeKind::UntypedInt || at->kind == TypeKind::Null) continue;
            if (!unify_type(genm->params[first_param + i].type_node, at, genm, subst, margs[i]->loc)) {
                fail(margs[i]->loc, "cannot match argument type " + type_name(at) + " against parameter '" + genm->params[first_param + i].name + "' of generic method '" + genm->name + "'");
            }
        }
        for (size_t i = 0; i < nparams; i++) {
            if (!margs[i]) continue;
            if (margs[i]->ty->kind == TypeKind::UntypedInt && !unify_type(genm->params[first_param + i].type_node, ty_int(true, 64), genm, subst, margs[i]->loc, true)) {
                fail(margs[i]->loc, "cannot match integer literal against parameter '" + genm->params[first_param + i].name + "' of generic method '" + genm->name + "'");
            }
        }
        for (const auto& tp : genm->type_params) {
            if (!subst.count(tp)) {
                fail(loc, "cannot infer type parameter '" + tp + "' of generic method '" + genm->name + "'; use <...> after the method name");
            }
        }
    }
    return instantiate_generic_method(sd, genm, subst, loc);
}

Func* Sema::instantiate_class_method(StructDef* inst, const std::string& mname) {
    if (!inst || !inst->is_class) return nullptr;
    auto existing = inst->methods.find(mname);
    if (existing != inst->methods.end()) return existing->second;
    if (!inst->is_instantiation || !inst->generic_origin) return nullptr;
    StructDef* gen = inst->generic_origin;
    auto git = gen->methods.find(mname);
    if (git == gen->methods.end()) return nullptr;
    Func* genm = git->second;
    auto up = std::make_unique<Func>();
    Func* f = up.get();
    f->name = inst->name + "." + mname;
    f->loc = genm->loc;
    f->is_defined = true;
    f->is_instantiation = true;
    f->owner = inst;
    f->is_method = true;
    f->is_instance = genm->is_instance;
    f->is_const_method = genm->is_const_method;
    f->is_virtual = genm->is_virtual;
    f->is_override = genm->is_override;
    f->naked = genm->naked;
    f->no_inline = genm->no_inline;
    auto saved_subst = type_subst;
    type_subst = inst->subst;
    for (const auto& p : genm->params) {
        Param np;
        np.name = p.name;
        np.loc = p.loc;
        if (!p.type_node) {
            if (p.name != "self") fail(p.loc, "invalid parameter in generic class method");
            np.type_node = nullptr;
            np.ty = make_ptr(inst->ty);
            if (p.default_expr) fail(p.loc, "'self' cannot have a default value");
        } else {
            np.type_node = p.type_node;
            np.ty = resolve_type(p.type_node);
            if (np.ty->kind == TypeKind::Void) fail(p.loc, "parameter '" + p.name + "' cannot have type void");
            if (p.default_expr) {
                np.default_expr = clone_expr(p.default_expr, nullptr);
                check_expr(np.default_expr, np.ty, "default parameter");
                if (np.default_expr->cval.kind == ConstValue::Kind::None && !is_float_const_lit(np.default_expr)) {
                    fail(p.loc, "default parameter value must be a compile-time constant");
                }
            }
        }
        f->params.push_back(np);
    }
    f->ret_tn = genm->ret_tn;
    f->ret = f->ret_tn ? resolve_type(f->ret_tn) : ty_void();
    f->ret_agg = type_is_aggregate(f->ret);
    f->has_agg_param = false;
    for (const auto& p : f->params) if (type_is_aggregate(p.ty)) f->has_agg_param = true;
    f->body = clone_stmt(genm->body);
    inst->methods[mname] = f;
    prog.func_map[f->name] = f;
    prog.funcs.push_back(std::move(up));
    type_subst = inst->subst;
    check_func(f);
    type_subst = saved_subst;
    return f;
}

StructDef* Sema::instantiate_struct(StructDef* gen, const std::vector<Type*>& args, SourceLoc loc) {
    if (args.size() != gen->type_params.size()) {
        fail(loc, "generic struct '" + gen->name + "' expects " + std::to_string(gen->type_params.size()) + " type arguments, got " + std::to_string(args.size()));
    }
    std::string key = gen->name;
    for (Type* a : args) key += "$" + mangle_type(a);
    auto it = prog.struct_map.find(key);
    if (it != prog.struct_map.end()) return it->second;
    auto up = std::make_unique<StructDef>();
    StructDef* inst = up.get();
    inst->name = key;
    inst->loc = gen->loc;
    inst->packed = gen->packed;
    inst->is_class = gen->is_class;
    inst->declares_virtual = gen->declares_virtual;
    inst->declares_override = gen->declares_override;
    inst->is_instantiation = true;
    inst->generic_origin = gen;
    inst->base_tn = gen->base_tn;
    inst->iface_tns = gen->iface_tns;
    inst->type_args = args;
    for (size_t i = 0; i < args.size(); i++) inst->subst[gen->type_params[i]] = args[i];
    for (const auto& f : gen->fields) {
        Field nf = f;
        nf.ty = nullptr;
        nf.offset = 0;
        inst->fields.push_back(nf);
    }
    auto t = std::make_unique<Type>();
    t->kind = TypeKind::Struct;
    t->sdef = inst;
    inst->ty = t.get();
    owned_struct_types.push_back(std::move(t));
    prog.struct_map[key] = inst;
    prog.structs.push_back(std::move(up));
    return inst;
}

Type* Sema::struct_type(StructDef* sd) {
    return resolve_struct(sd);
}

Type* Sema::resolve_type(TypeNode* tn) {
    if (!tn) return ty_error();
    switch (tn->kind) {
        case TypeNode::Kind::Ptr: {
            if (tn->base->kind == TypeNode::Kind::Named) {
                const std::string& bn = tn->base->name;
                if (!tn->base->type_args.empty() && !type_subst.count(bn)) {
                    auto git = prog.generic_struct_map.find(bn);
                    if (git != prog.generic_struct_map.end()) {
                        StructDef* gen = git->second;
                        if (tn->base->type_args.size() != gen->type_params.size()) {
                            fail(tn->base->loc, "generic struct '" + bn + "' expects " + std::to_string(gen->type_params.size()) + " type arguments, got " + std::to_string(tn->base->type_args.size()));
                        }
                        std::vector<Type*> gargs;
                        for (TypeNode* at : tn->base->type_args) gargs.push_back(resolve_type(at));
                        StructDef* inst = instantiate_struct(gen, gargs, tn->base->loc);
                        if (inst->resolving && inst->ty) return make_ptr(inst->ty);
                        return make_ptr(resolve_struct(inst));
                    }
                }
                if (tn->base->type_args.empty()) {
                    auto sit = prog.struct_map.find(bn);
                    if (sit != prog.struct_map.end() && sit->second->resolving && sit->second->ty) {
                        return make_ptr(sit->second->ty);
                    }
                    auto eit = prog.enum_map.find(bn);
                    if (eit != prog.enum_map.end() && eit->second->is_tagged && eit->second->sdef &&
                        eit->second->sdef->resolving && eit->second->ty) {
                        return make_ptr(eit->second->ty);
                    }
                }
            }
            Type* b = resolve_type(tn->base);
            if (b->kind == TypeKind::Error) return b;
            return make_ptr(b);
        }
        case TypeNode::Kind::Func:
        case TypeNode::Kind::Closure: {
            std::vector<Type*> ps;
            for (TypeNode* ptn : tn->params) {
                Type* pt = resolve_type(ptn);
                if (pt->kind == TypeKind::Void) fail(tn->loc, std::string(tn->kind == TypeNode::Kind::Closure ? "closure" : "function") + " type parameter cannot have type void");
                ps.push_back(pt);
            }
            Type* rt = tn->ret ? resolve_type(tn->ret) : ty_void();
            if (tn->kind == TypeNode::Kind::Closure) return make_closure_type(ps, rt);
            return make_fn_type(ps, rt);
        }
        case TypeNode::Kind::Slice: {
            Type* b = resolve_type(tn->base);
            if (b->kind == TypeKind::Error) return b;
            if (b->kind == TypeKind::Void) fail(tn->loc, "slice of void is not allowed");
            return make_slice(b);
        }
        case TypeNode::Kind::Array: {
            Type* b = resolve_type(tn->base);
            if (b->kind == TypeKind::Error) return b;
            if (b->kind == TypeKind::Void) fail(tn->loc, "array of void is not allowed");
            int64_t n = eval_const_size(tn->size_expr, "array size");
            if ((uint64_t)n > (uint64_t)(INT64_MAX / type_size(b))) fail(tn->loc, "array is too large");
            return make_array(b, n);
        }
        case TypeNode::Kind::Named: {
            const std::string& n = tn->name;
            auto tsit = type_subst.find(n);
            if (tsit != type_subst.end()) return tsit->second;
            if (n == "void") return ty_void();
            if (n == "bool") return ty_bool();
            if (n == "f32") return ty_float(32);
            if (n == "f64") return ty_float(64);
            if (n == "i8") return ty_int(true, 8);
            if (n == "i16") return ty_int(true, 16);
            if (n == "i32") return ty_int(true, 32);
            if (n == "i64") return ty_int(true, 64);
            if (n == "u8") return ty_int(false, 8);
            if (n == "u16") return ty_int(false, 16);
            if (n == "u32") return ty_int(false, 32);
            if (n == "u64") return ty_int(false, 64);
            if (!tn->type_args.empty()) {
                auto geit = prog.enum_map.find(n);
                if (geit != prog.enum_map.end() && geit->second->is_generic) {
                    EnumDef* ed = resolve_enum_ref(n, tn->type_args, tn->loc);
                    return ed->ty;
                }
                auto git = prog.generic_struct_map.find(n);
                if (git == prog.generic_struct_map.end()) {
                    auto agit = prog.generic_alias_map.find(n);
                    if (agit != prog.generic_alias_map.end()) {
                        GenericAlias& ga = agit->second;
                        if (tn->type_args.size() != ga.type_params.size()) {
                            fail(tn->loc, "generic type alias '" + n + "' expects " + std::to_string(ga.type_params.size()) + " type arguments, got " + std::to_string(tn->type_args.size()));
                        }
                        std::vector<Type*> args;
                        for (TypeNode* at : tn->type_args) {
                            Type* aty = resolve_type(at);
                            if (aty->kind == TypeKind::Void) fail(at->loc, "generic type alias argument cannot be void");
                            args.push_back(aty);
                        }
                        std::string key = n;
                        for (Type* a : args) key += "$" + mangle_type(a);
                        auto rit = alias_resolved.find(key);
                        if (rit != alias_resolved.end()) return rit->second;
                        if (alias_resolving.count(key)) fail(tn->loc, "type alias '" + n + "' is recursive");
                        alias_resolving.insert(key);
                        auto saved_subst = type_subst;
                        for (size_t i = 0; i < args.size(); i++) type_subst[ga.type_params[i]] = args[i];
                        Type* resolved = resolve_type(ga.tn);
                        type_subst = saved_subst;
                        alias_resolving.erase(key);
                        alias_resolved[key] = resolved;
                        return resolved;
                    }
                    if (prog.struct_map.count(n) || prog.alias_map.count(n) || prog.enum_map.count(n)) {
                        fail(tn->loc, "type '" + n + "' is not generic");
                    }
                    fail(tn->loc, "unknown generic type '" + n + "'");
                }
                StructDef* gen = git->second;
                if (tn->type_args.size() != gen->type_params.size()) {
                    fail(tn->loc, "generic struct '" + n + "' expects " + std::to_string(gen->type_params.size()) + " type arguments, got " + std::to_string(tn->type_args.size()));
                }
                std::vector<Type*> args;
                for (TypeNode* at : tn->type_args) {
                    Type* aty = resolve_type(at);
                    if (aty->kind == TypeKind::Void) fail(at->loc, "generic struct argument cannot be void");
                    args.push_back(aty);
                }
                StructDef* inst = instantiate_struct(gen, args, tn->loc);
                return resolve_struct(inst);
            }
            if (prog.generic_struct_map.count(n)) {
                fail(tn->loc, "generic struct '" + n + "' requires type arguments, use " + n + "<...>");
            }
            if (prog.generic_alias_map.count(n)) {
                fail(tn->loc, "generic type alias '" + n + "' requires type arguments, use " + n + "<...>");
            }
            auto sit = prog.struct_map.find(n);
            if (sit != prog.struct_map.end()) return resolve_struct(sit->second);
            auto eit = prog.enum_map.find(n);
            if (eit != prog.enum_map.end()) {
                EnumDef* ed = eit->second;
                if (ed->is_generic) fail(tn->loc, "generic enum '" + n + "' requires type arguments, use " + n + "<...>");
                if (ed->is_tagged) {
                    resolve_tagged_enum(ed, {}, ed->loc);
                    return ed->ty;
                }
                if (!ed->ty) fail(tn->loc, "enum '" + n + "' is not resolved");
                return ed->ty;
            }
            auto ait = prog.alias_map.find(n);
            if (ait != prog.alias_map.end()) {
                auto rit = alias_resolved.find(n);
                if (rit != alias_resolved.end()) return rit->second;
                if (alias_resolving.count(n)) fail(tn->loc, "type alias '" + n + "' is recursive");
                alias_resolving.insert(n);
                Type* t = resolve_type(ait->second);
                alias_resolving.erase(n);
                alias_resolved[n] = t;
                return t;
            }
            fail(tn->loc, "unknown type '" + n + "'");
        }
    }
    return ty_error();
}

void Sema::resolve_enum_values(EnumDef* ed) {
    if (ed->resolved) return;
    EnumDef* saved_enum = cur_enum;
    cur_enum = ed;
    uint64_t next = 0;
    for (auto& item : ed->items) {
        uint64_t v = next;
        if (item.has_value) {
            check_expr(item.expr, ed->ty, "enum value");
            ConstValue cv = eval_const_expr(item.expr, "enum value");
            if (cv.kind != ConstValue::Kind::Int) fail(item.loc, "enum value must be an integer constant");
            v = cv.val;
        }
        item.val.kind = ConstValue::Kind::Int;
        item.val.val = canon_int(v, ed->ty);
        item.has_value = true;
        next = canon_int(item.val.val + 1, ed->ty);
    }
    cur_enum = saved_enum;
    ed->resolved = true;
}

void Sema::register_structs_and_aliases() {
    for (auto& it : prog.items) {
        if (it.kind == ItemKind::Enum) {
            EnumDef* ed = it.edef;
            if (ed->is_generic) continue;
            if (ed->is_tagged) {
                resolve_tagged_enum(ed, {}, ed->loc);
                continue;
            }
            ed->ty = ed->type_node ? resolve_type(ed->type_node) : ty_int(true, 64);
            if (ed->ty->kind != TypeKind::Int) {
                fail(ed->loc, "enum '" + ed->name + "' must have an integer underlying type, got " + type_name(ed->ty));
            }
        }
    }
    for (auto& it : prog.items) {
        if (it.kind == ItemKind::Struct && !it.sdef->is_generic) resolve_struct(it.sdef);
    }
    for (auto& it : prog.items) {
        if (it.kind == ItemKind::Alias) {
            if (!alias_resolved.count(it.alias_name)) {
                alias_resolving.insert(it.alias_name);
                Type* t = resolve_type(it.alias_tn);
                alias_resolving.erase(it.alias_name);
                alias_resolved[it.alias_name] = t;
            }
        }
    }
}

void Sema::collect_toplevel() {
    for (auto& it : prog.items) {
        if (it.kind != ItemKind::Func) continue;
        Func* f = it.func;
        if (f->owner && (f->owner->is_generic || f->is_generic)) {
            f->is_defined = false;
            continue;
        }
        if (f->is_generic) {
            if (prog.func_map.count(f->name) || prog.generic_map.count(f->name)) {
                fail(f->loc, "duplicate function '" + f->name + "'");
            }
            prog.generic_map[f->name] = f;
            f->is_defined = false;
            continue;
        }
        bool saw_default = false;
        for (size_t i = 0; i < f->params.size(); i++) {
            Param& p = f->params[i];
            for (size_t j = 0; j < i; j++) {
                if (f->params[j].name == p.name) fail(p.loc, "duplicate parameter '" + p.name + "'");
            }
            if (!p.type_node) {
                if (!f->is_method || !f->owner) fail(p.loc, "'self' is only allowed in class methods");
                p.ty = make_ptr(f->owner->ty);
            } else {
                p.ty = resolve_type(p.type_node);
            }
            if (p.ty->kind == TypeKind::Void) fail(p.loc, "parameter '" + p.name + "' cannot have type void");
            if (type_is_aggregate(p.ty)) {
                if (f->is_extern) {
                    fail(p.loc, "extern function '" + f->name + "' cannot take parameter '" + p.name + "' of aggregate type " + type_name(p.ty) + " by value; pass a pointer");
                }
            }
            if (p.default_expr) {
                saw_default = true;
            } else if (saw_default) {
                fail(p.loc, "parameter '" + p.name + "' without a default cannot follow a parameter with a default value");
            }
        }
        f->ret = f->ret_tn ? resolve_type(f->ret_tn) : ty_void();
        if (type_is_aggregate(f->ret) && f->is_extern) {
            fail(f->loc, "extern function '" + f->name + "' cannot return an aggregate by value; return a pointer or use an out pointer");
        }
        if (f->variadic && f->params.empty()) {
            fail(f->loc, "variadic extern function '" + f->name + "' requires at least one fixed parameter");
        }
        auto prev = prog.func_map.find(f->name);
        if (prev != prog.func_map.end()) {
            Func* old = prev->second;
            bool same = old->variadic == f->variadic && type_eq(old->ret, f->ret) && old->params.size() == f->params.size();
            if (same) {
                for (size_t i = 0; i < f->params.size(); i++) {
                    if (!type_eq(old->params[i].ty, f->params[i].ty)) same = false;
                }
            }
            if (!same) fail(f->loc, "function '" + f->name + "' is redeclared with a different signature");
            if (old->is_extern && f->is_defined) prog.func_map[f->name] = f;
            else if (old->is_extern && f->is_extern) {
                f->body = nullptr;
            } else if (old->is_defined && f->is_extern) {
            } else {
                fail(f->loc, "function '" + f->name + "' is defined more than once");
            }
        } else {
            if (prog.generic_map.count(f->name)) fail(f->loc, "duplicate function '" + f->name + "'");
            prog.func_map[f->name] = f;
        }
    }
    for (auto& it : prog.items) {
        if (it.kind != ItemKind::Func) continue;
        Func* f = it.func;
        auto m = prog.func_map.find(f->name);
        if (m != prog.func_map.end() && m->second != f) {
            f->is_defined = false;
            f->body = nullptr;
        }
    }
    for (auto& f : prog.funcs) {
        f->ret_agg = type_is_aggregate(f->ret);
        f->has_agg_param = false;
        if (f->is_defined) {
            for (auto& p : f->params) {
                if (type_is_aggregate(p.ty)) f->has_agg_param = true;
            }
        }
    }
    for (auto& it : prog.items) {
        if (it.kind == ItemKind::Const || it.kind == ItemKind::Global) {
            Var* v = it.var;
            if (prog.func_map.count(v->name)) {
                fail(v->loc, std::string(it.kind == ItemKind::Const ? "constant '" : "global variable '") + v->name + "' cannot share its name with a function");
            }
        }
        if (it.kind == ItemKind::Const) {
            Var* v = it.var;
            v->ty = resolve_type(v->type_node);
            if (type_is_aggregate(v->ty) || v->ty->kind == TypeKind::Void) {
                fail(v->loc, "constant '" + v->name + "' must have a scalar type");
            }
            check_expr(v->init, v->ty, "constant initializer");
            ConstValue cv = eval_const_expr(v->init, "constant '" + v->name + "'");
            v->cval = cv;
            v->resolved = true;
            prog.consts.push_back(v);
        } else if (it.kind == ItemKind::Enum) {
            if (it.edef->is_tagged || it.edef->is_generic) {
                // tagged enums have no integer member values
            } else {
                resolve_enum_values(it.edef);
            }
        } else if (it.kind == ItemKind::Global) {
            Var* v = it.var;
            if (v->is_extern) {
                v->ty = resolve_type(v->type_node);
                if (v->ty->kind == TypeKind::Void) fail(v->loc, "external variable '" + v->name + "' cannot have type void");
                v->resolved = true;
                continue;
            }
            if (v->type_node) {
                v->ty = resolve_type(v->type_node);
                if (v->ty->kind == TypeKind::Void) fail(v->loc, "variable '" + v->name + "' cannot have type void");
            }
            if (v->align_expr) {
                v->align_override = eval_const_size(v->align_expr, "alignment");
            }
            v->resolved = true;
            prog.globals.push_back(v);
        }
    }
    for (auto& up : prog.funcs) {
        Func* f = up.get();
        for (auto& p : f->params) {
            if (!p.default_expr) continue;
            check_expr(p.default_expr, p.ty, "default parameter");
            if (p.default_expr->cval.kind == ConstValue::Kind::None && !is_float_const_lit(p.default_expr)) {
                fail(p.loc, "default parameter value must be a compile-time constant");
            }
        }
    }
    for (Stmt* st : prog.toplevel_asserts) check_stmt(st);
}

void Sema::check_const_init(Expr* e, Type* expected, bool allow_struct_lit) {
    (void)allow_struct_lit;
    if (e->kind == ExprKind::StrLit && expected && expected->kind == TypeKind::Array && expected->base->kind == TypeKind::Int &&
        expected->base->bits == 8 && !expected->base->is_signed) {
        if ((int64_t)e->sval.size() + 1 > expected->array_len) {
            fail(e->loc, "string literal is too long for " + type_name(expected));
        }
        e->ty = expected;
        e->label = prog.intern_string(e->sval);
        e->cval.kind = ConstValue::Kind::Ptr;
        e->cval.sym = e->label;
        return;
    }
    if (expected && expected->kind == TypeKind::Closure) {
        fail(e->loc, "global initializer cannot have closure type; closures capture locals that do not exist at global scope");
    }
    check_expr(e, expected, "global initializer");
    if (type_is_aggregate(expected)) {
        if (expected->kind == TypeKind::Array) {
            if (e->kind != ExprKind::ArrayLit) {
                fail(e->loc, "array initializer must be an array literal");
            }
            if (e->repeat) {
                if (e->repeat_count != expected->array_len) {
                    fail(e->loc, "repeat count does not match array length " + std::to_string(expected->array_len));
                }
                check_const_init(e->lhs, expected->base, true);
            } else {
                if ((int64_t)e->args.size() != expected->array_len) {
                    fail(e->loc, "array literal has " + std::to_string(e->args.size()) + " elements, expected " + std::to_string(expected->array_len));
                }
                for (Expr* a : e->args) check_const_init(a, expected->base, true);
            }
            return;
        }
        if (expected->kind == TypeKind::Struct) {
            if (expected->sdef && expected->sdef->enum_def && expected->sdef->enum_def->is_tagged) {
                EnumDef* ed = expected->sdef->enum_def;
                if (!e->edef || e->edef != ed || e->variant < 0) {
                    fail(e->loc, "global initializer must be a tagged enum constructor of type " + type_name(expected));
                }
                EnumDef::Item& item = ed->items[(size_t)e->variant];
                if (e->args.size() != item.field_tys.size()) {
                    fail(e->loc, "tagged enum variant has wrong number of payload fields in global initializer");
                }
                for (size_t k = 0; k < e->args.size(); k++) check_const_init(e->args[k], item.field_tys[k], true);
                return;
            }
            if (expected->sdef && expected->sdef->is_interface) {
                if (e->kind != ExprKind::InterfaceWrap || !e->lhs) {
                    fail(e->loc, "global interface initializer must be null or the address of a global object");
                }
                Expr* inner = e->lhs;
                if (inner->ty && inner->ty->kind == TypeKind::Null) return;
                if (inner->cval.kind == ConstValue::Kind::Ptr && !inner->cval.sym.empty()) return;
                fail(e->loc, "global interface initializer must be null or the address of a global object");
            }
            if (e->kind != ExprKind::StructLit || e->sdef != expected->sdef) {
                fail(e->loc, "struct initializer must be a literal of type " + type_name(expected));
            }
            for (size_t i = 0; i < e->args.size(); i++) {
                check_const_init(e->args[i], expected->sdef->fields[i].ty, true);
            }
            return;
        }
        return;
    }
    if (expected->kind == TypeKind::Void) fail(e->loc, "global initializer cannot have type void");
    if (expected->kind == TypeKind::Float) {
        if (!is_float_const_lit(e) && e->cval.kind != ConstValue::Kind::Float) {
            fail(e->loc, "floating-point initializer must be a compile-time floating-point constant");
        }
        return;
    }
    if (e->cval.kind == ConstValue::Kind::None) {
        fail(e->loc, "global initializer is not a compile-time constant");
    }
}

void Sema::check_globals() {
    for (Var* v : prog.globals) {
        if (!v->type_node) {
            check_expr(v->init, nullptr, "global initializer");
            if (v->init->ty->kind == TypeKind::Void) fail(v->init->loc, "variable '" + v->name + "' cannot have type void");
            v->ty = v->init->ty;
            if (type_is_aggregate(v->ty)) {
                check_const_init(v->init, v->ty, true);
            } else if (v->init->cval.kind == ConstValue::Kind::None) {
                fail(v->init->loc, "global initializer is not a compile-time constant");
            }
        } else {
            check_const_init(v->init, v->ty, true);
        }
        if (v->ty->kind == TypeKind::Void) fail(v->loc, "variable '" + v->name + "' cannot have type void");
    }
}

void Sema::coerce_untyped(Expr* e, Type* target) {
    if (target->kind != TypeKind::Int) {
        fail(e->loc, "integer literal cannot be used where " + type_name(target) + " is expected");
    }
    int bits = target->bits;
    ConstValue cv = e->cval;
    if (!e->neg_lit) {
        uint64_t u = cv.val;
        uint64_t maxU = bits == 64 ? UINT64_MAX : ((1ULL << bits) - 1);
        uint64_t maxS = bits == 64 ? (uint64_t)INT64_MAX : ((1ULL << (bits - 1)) - 1);
        bool fits = target->is_signed ? (u <= maxS) : (u <= maxU);
        if (!fits) {
            fail(e->loc, "integer literal " + std::to_string(u) + " does not fit in " + type_name(target));
        }
        e->ty = target;
        e->cval.kind = ConstValue::Kind::Int;
        e->cval.val = u;
        e->cval.sym.clear();
        e->cval.addend = 0;
    } else {
        int64_t sv = (int64_t)cv.val;
        int64_t minS = bits == 64 ? INT64_MIN : -(1LL << (bits - 1));
        if (!target->is_signed || sv < minS) {
            fail(e->loc, "negative literal " + std::to_string(sv) + " does not fit in " + type_name(target));
        }
        e->ty = target;
        e->cval.kind = ConstValue::Kind::Int;
        e->cval.val = canon_int((uint64_t)sv, target);
        e->cval.sym.clear();
        e->cval.addend = 0;
    }
}

static bool func_matches_signature(Type* src, Type* target) {
    if (!src || !target || src->kind != TypeKind::Func || target->kind != TypeKind::Closure) return false;
    if (!type_eq(src->ret, target->ret)) return false;
    if (src->params.size() != target->params.size()) return false;
    for (size_t i = 0; i < src->params.size(); i++) {
        if (!type_eq(src->params[i], target->params[i])) return false;
    }
    return true;
}

static bool expr_is_global_lvalue(Expr* e) {
    if (!e) return false;
    if (e->kind == ExprKind::Ident) return e->var && e->var->is_global;
    if (e->kind == ExprKind::Member || e->kind == ExprKind::Index) return expr_is_global_lvalue(e->lhs);
    return false;
}

void Sema::coerce_to(Expr* e, Type* target, const char* ctx) {
    if (adopt_float_literal(e, target)) return;
    if (try_interface_wrap(e, target)) return;
    if (e->ty->kind == TypeKind::UntypedInt) {
        if (target->kind == TypeKind::Int) {
            coerce_untyped(e, target);
            return;
        }
        fail(e->loc, mismatch_msg(ctx, target, e->ty));
    }
    if (e->ty->kind == TypeKind::Null) {
        if (target->kind == TypeKind::Ptr || target->kind == TypeKind::Func) {
            e->ty = target;
            e->cval.kind = ConstValue::Kind::Ptr;
            return;
        }
        fail(e->loc, mismatch_msg(ctx, target, e->ty));
    }
    if (func_matches_signature(e->ty, target)) {
        if (!e->fn_as_closure) e->fn_src_ty = e->ty;
        e->fn_as_closure = true;
        e->ty = target;
        return;
    }
    if (!type_eq(e->ty, target)) {
        if (target->kind == TypeKind::Ptr && e->ty->kind == TypeKind::Ptr && is_derived_from(e->ty->base, target->base)) {
            e->ty = target;
            return;
        }
        fail(e->loc, mismatch_msg(ctx, target, e->ty));
    }
}

void Sema::finalize_expr(Expr* e, Type* expected, const char* ctx) {
    if (expected && adopt_float_literal(e, expected)) return;
    if (expected && try_interface_wrap(e, expected)) return;
    if (e->ty->kind == TypeKind::UntypedInt) {
        if (expected && expected->kind == TypeKind::Int) {
            coerce_untyped(e, expected);
        } else if (!expected) {
            coerce_untyped(e, ty_int(true, 64));
        } else {
            fail(e->loc, mismatch_msg(ctx, expected, e->ty));
        }
    } else if (e->ty->kind == TypeKind::Null) {
        if (expected && (expected->kind == TypeKind::Ptr || expected->kind == TypeKind::Func)) {
            e->ty = expected;
        } else if (!expected) {
            fail(e->loc, std::string(ctx) + ": cannot infer pointer type for null");
        } else {
            fail(e->loc, mismatch_msg(ctx, expected, e->ty));
        }
    } else if (expected && func_matches_signature(e->ty, expected)) {
        if (!e->fn_as_closure) e->fn_src_ty = e->ty;
        e->fn_as_closure = true;
        e->ty = expected;
    } else if (expected && !type_eq(e->ty, expected)) {
        if (expected->kind == TypeKind::Ptr && e->ty->kind == TypeKind::Ptr && is_derived_from(e->ty->base, expected->base)) {
            e->ty = expected;
        } else {
            fail(e->loc, mismatch_msg(ctx, expected, e->ty));
        }
    }
}

Type* Sema::unify_ints(Expr* a, Expr* b, const char* ctx) {
    if (a->ty->kind == TypeKind::Bool || b->ty->kind == TypeKind::Bool) {
        fail(a->ty->kind == TypeKind::Bool ? a->loc : b->loc, std::string(ctx) + ": arithmetic and bitwise operators do not accept bool; cast to an integer first");
    }
    if (a->ty->kind == TypeKind::UntypedInt && b->ty->kind == TypeKind::UntypedInt) {
        coerce_untyped(a, ty_int(true, 64));
        coerce_untyped(b, ty_int(true, 64));
        return a->ty;
    }
    if (a->ty->kind == TypeKind::UntypedInt) {
        if (!is_int_type(b->ty)) fail(b->loc, std::string(ctx) + ": expected an integer operand, got " + type_name(b->ty));
        coerce_untyped(a, b->ty);
        return b->ty;
    }
    if (b->ty->kind == TypeKind::UntypedInt) {
        if (!is_int_type(a->ty)) fail(a->loc, std::string(ctx) + ": expected an integer operand, got " + type_name(a->ty));
        coerce_untyped(b, a->ty);
        return a->ty;
    }
    if (!is_int_type(a->ty) || !is_int_type(b->ty)) {
        fail(a->loc, std::string(ctx) + ": expected integer operands, got " + type_name(a->ty) + " and " + type_name(b->ty));
    }
    if (!type_eq(a->ty, b->ty)) {
        fail(a->loc, std::string(ctx) + ": integer types must match: " + type_name(a->ty) + " and " + type_name(b->ty) + "; cast explicitly");
    }
    return a->ty;
}

void Sema::check_binary(Expr* e) {
    BinOp op = e->bop;
    if (op == BinOp::LAnd || op == BinOp::LOr) {
        check_expr(e->lhs, ty_bool(), "logical operator");
        check_expr(e->rhs, ty_bool(), "logical operator");
        e->ty = ty_bool();
        fold(e);
        return;
    }
    Type* lt = check_expr_raw(e->lhs);
    Type* rt = check_expr_raw(e->rhs);
    Expr* l = e->lhs;
    Expr* r = e->rhs;

    if (lt->kind == TypeKind::Float || rt->kind == TypeKind::Float) {
        if (!(lt->kind == TypeKind::Float && rt->kind == TypeKind::Float)) {
            fail(e->loc, "mixed floating-point and non-floating operands: " + type_name(lt) + " and " + type_name(rt) + "; cast explicitly");
        }
        Type* common = lt;
        if (!type_eq(lt, rt)) {
            if (adopt_float_literal(r, lt)) {
            } else if (adopt_float_literal(l, rt)) {
                common = rt;
            } else {
                fail(e->loc, "floating-point types must match: " + type_name(lt) + " and " + type_name(rt) + "; cast explicitly");
            }
        }
        if (is_cmp(op)) {
            e->ty = ty_bool();
            fold(e);
            return;
        }
        if (op == BinOp::Add || op == BinOp::Sub || op == BinOp::Mul || op == BinOp::Div) {
            e->ty = common;
            fold(e);
            return;
        }
        fail(e->loc, "operator is not defined for floating-point values");
    }

    if (is_cmp(op)) {
        auto ptr_like = [](Type* t) { return t->kind == TypeKind::Ptr || t->kind == TypeKind::Func; };
        if (ptr_like(lt) || ptr_like(rt) || lt->kind == TypeKind::Null || rt->kind == TypeKind::Null) {
            if (lt->kind == TypeKind::Null && rt->kind == TypeKind::Null) {
                if (op != BinOp::Eq && op != BinOp::Ne) fail(e->loc, "cannot order null pointers");
            } else if (ptr_like(lt) && rt->kind == TypeKind::Null) {
                if (op != BinOp::Eq && op != BinOp::Ne) fail(e->loc, "cannot order a pointer against null");
                r->ty = lt;
            } else if (ptr_like(rt) && lt->kind == TypeKind::Null) {
                if (op != BinOp::Eq && op != BinOp::Ne) fail(e->loc, "cannot order a pointer against null");
                l->ty = rt;
            } else if (ptr_like(lt) && ptr_like(rt) && lt->kind == rt->kind) {
                if (lt->kind == TypeKind::Func && op != BinOp::Eq && op != BinOp::Ne) fail(e->loc, "function pointers only support == and !=");
                if (!type_eq(lt, rt)) fail(e->loc, "cannot compare pointers of different types: " + type_name(lt) + " and " + type_name(rt));
            } else {
                fail(e->loc, "invalid pointer comparison: " + type_name(lt) + " and " + type_name(rt));
            }
            e->ty = ty_bool();
            fold(e);
            return;
        }
        if (lt->kind == TypeKind::Bool || rt->kind == TypeKind::Bool) {
            if (lt->kind != TypeKind::Bool || rt->kind != TypeKind::Bool) fail(e->loc, "cannot compare bool with " + type_name(lt->kind == TypeKind::Bool ? rt : lt));
            if (op != BinOp::Eq && op != BinOp::Ne) fail(e->loc, "bool values only support == and !=");
            e->ty = ty_bool();
            fold(e);
            return;
        }
        unify_ints(l, r, "comparison");
        e->ty = ty_bool();
        fold(e);
        return;
    }

    if (op == BinOp::Shl || op == BinOp::Shr) {
        if (lt->kind == TypeKind::UntypedInt) {
            if (is_int_type(rt)) coerce_untyped(l, rt);
            else if (rt->kind == TypeKind::UntypedInt) coerce_untyped(l, ty_int(true, 64));
            else fail(l->loc, "shift left operand must be an integer, got " + type_name(rt));
        }
        if (!is_int_type(l->ty)) fail(l->loc, "shift left operand must be an integer, got " + type_name(l->ty));
        if (rt->kind == TypeKind::UntypedInt) coerce_untyped(r, ty_int(true, 64));
        else if (!is_int_type(rt)) fail(r->loc, "shift count must be an integer, got " + type_name(rt));
        e->ty = l->ty;
        fold(e);
        return;
    }

    if (op == BinOp::Add || op == BinOp::Sub) {
        bool lp = lt->kind == TypeKind::Ptr;
        bool rp = rt->kind == TypeKind::Ptr;
        if (lp || rp) {
            if (op == BinOp::Add && lp && rp) fail(e->loc, "cannot add two pointers");
            if (lp) {
                if (l->ty->base->kind == TypeKind::Void) fail(e->loc, "pointer arithmetic on *void is not allowed");
            }
            if (lp && rp) {
                if (op != BinOp::Sub) fail(e->loc, "invalid pointer operation");
                if (!type_eq(l->ty, r->ty)) fail(e->loc, "cannot subtract pointers of different types: " + type_name(l->ty) + " and " + type_name(r->ty));
                e->ty = ty_int(true, 64);
                fold(e);
                return;
            }
            Expr* ptr = lp ? l : r;
            Expr* idx = lp ? r : l;
            if (op == BinOp::Sub && !lp) fail(e->loc, "cannot subtract a pointer from an integer");
            if (ptr->ty->base->kind == TypeKind::Void) fail(e->loc, "pointer arithmetic on *void is not allowed");
            if (idx->ty->kind == TypeKind::UntypedInt) coerce_untyped(idx, ty_int(true, 64));
            else if (!is_int_type(idx->ty)) fail(idx->loc, "pointer arithmetic requires an integer offset, got " + type_name(idx->ty));
            e->ty = ptr->ty;
            fold(e);
            return;
        }
    }

    if (lt->kind == TypeKind::Ptr || rt->kind == TypeKind::Ptr) {
        fail(e->loc, std::string("invalid operator for pointer type ") + type_name(lt->kind == TypeKind::Ptr ? lt : rt));
    }
    if (lt->kind == TypeKind::Void || rt->kind == TypeKind::Void || lt->kind == TypeKind::Null || rt->kind == TypeKind::Null ||
        type_is_aggregate(lt) || type_is_aggregate(rt)) {
        fail(e->loc, std::string("invalid operands for operator: ") + type_name(lt) + " and " + type_name(rt));
    }
    Type* common = unify_ints(l, r, "binary operator");
    e->ty = common;
    fold(e);
}

void Sema::check_cast(Expr* e) {
    Type* target = resolve_type(e->type_node);
    if (target->kind == TypeKind::Void) fail(e->loc, "cannot cast to void");
    if (target->kind == TypeKind::Struct && target->sdef && target->sdef->is_interface) {
        Type* src = check_expr_raw(e->lhs);
        if (src->kind == TypeKind::Null) {
            e->kind = ExprKind::InterfaceWrap;
            e->ty = target;
            e->sdef = target->sdef;
            e->type_node = nullptr;
            return;
        }
        if (src->kind == TypeKind::Struct && src->sdef && src->sdef->is_interface) {
            if (!interface_prefix_compatible(src->sdef, target->sdef)) {
                fail(e->loc, "interface '" + src->sdef->name + "' is not derived from interface '" + target->sdef->name + "'");
            }
            Expr copy = *e->lhs;
            *e = copy;
            e->ty = target;
            e->sdef = target->sdef;
            return;
        }
        if (src->kind == TypeKind::Ptr && src->base && src->base->kind == TypeKind::Struct && src->base->sdef && src->base->sdef->is_class) {
            StructDef* cls = src->base->sdef;
            if (!class_implements(cls, target->sdef)) {
                fail(e->loc, "class '" + cls->name + "' does not implement interface '" + target->sdef->name + "'");
            }
            e->kind = ExprKind::InterfaceWrap;
            e->ty = target;
            e->sdef = target->sdef;
            e->type_node = nullptr;
            return;
        }
        fail(e->loc, "cannot cast " + type_name(src) + " to interface '" + target->sdef->name + "'");
    }
    if (type_is_aggregate(target)) fail(e->loc, "cannot cast to aggregate type " + type_name(target));
    Type* src = check_expr_raw(e->lhs);
    Expr* s = e->lhs;
    if (src->kind == TypeKind::UntypedInt) {
        if (target->kind == TypeKind::Int) {
            coerce_untyped(s, ty_int(true, 64));
        } else if (target->kind == TypeKind::Bool) {
            coerce_untyped(s, ty_int(true, 64));
        } else if (target->kind == TypeKind::Ptr) {
            coerce_untyped(s, ty_int(false, 64));
        } else if (target->kind == TypeKind::Float) {
            coerce_untyped(s, ty_int(true, 64));
        } else {
            fail(e->loc, "cannot cast integer literal to " + type_name(target));
        }
        src = s->ty;
    } else if (src->kind == TypeKind::Null) {
        if (target->kind != TypeKind::Ptr) fail(e->loc, "cannot cast null to " + type_name(target));
        s->ty = target;
        src = target;
    }
    if (src->kind == TypeKind::Error) {
        e->ty = ty_error();
        return;
    }
    bool src_scalar = is_int_type(src) || src->kind == TypeKind::Bool;
    bool src_ptrish = src->kind == TypeKind::Ptr || src->kind == TypeKind::Func;
    bool dst_ptrish = target->kind == TypeKind::Ptr || target->kind == TypeKind::Func;
    if (src_scalar) {
        if (!(is_int_type(target) || target->kind == TypeKind::Bool || target->kind == TypeKind::Float || dst_ptrish)) {
            fail(e->loc, "cannot cast " + type_name(src) + " to " + type_name(target));
        }
        if (dst_ptrish) {
            if (src->kind != TypeKind::Int || src->bits != 64) {
                fail(e->loc, "only 64-bit integers can be cast to a pointer or function pointer, got " + type_name(src));
            }
        }
    } else if (src->kind == TypeKind::Float) {
        if (!(is_int_type(target) || target->kind == TypeKind::Bool || target->kind == TypeKind::Float)) {
            fail(e->loc, "cannot cast " + type_name(src) + " to " + type_name(target));
        }
    } else if (src_ptrish) {
        if (dst_ptrish) {
        } else if (target->kind == TypeKind::Int) {
            if (target->bits != 64) fail(e->loc, "a pointer can only be cast to a 64-bit integer, got " + type_name(target));
        } else if (target->kind == TypeKind::Bool) {
        } else {
            fail(e->loc, "cannot cast " + type_name(src) + " to " + type_name(target));
        }
    } else {
        fail(e->loc, "cannot cast " + type_name(src) + " to " + type_name(target));
    }
    e->ty = target;
    fold(e);
}

void Sema::check_assign(Expr* e) {
    Type* lt = check_expr_raw(e->lhs);
    if (!e->lhs->lvalue) fail(e->loc, "left side of assignment is not assignable");
    if (!e->lhs->mutable_) fail(e->loc, "cannot assign to an immutable binding; declare it with 'let mut'");
    if (e->aop == AssignOp::Assign) {
        if (lt->kind == TypeKind::Void) fail(e->loc, "cannot assign a void value");
        check_expr(e->rhs, lt, "assignment");
        if (lt->kind == TypeKind::Closure && expr_is_global_lvalue(e->lhs)) {
            fail(e->loc, "cannot store a closure in a global variable or field; it may outlive the captured locals");
        }
        e->ty = lt;
        return;
    }
    if (lt->kind == TypeKind::Ptr) {
        if (e->aop != AssignOp::Add && e->aop != AssignOp::Sub) fail(e->loc, "pointers only support += and -=");
        if (lt->base->kind == TypeKind::Void) fail(e->loc, "pointer arithmetic on *void is not allowed");
        Type* rt = check_expr_raw(e->rhs);
        if (rt->kind == TypeKind::UntypedInt) coerce_untyped(e->rhs, ty_int(true, 64));
        else if (!is_int_type(rt)) fail(e->rhs->loc, "pointer arithmetic requires an integer offset, got " + type_name(rt));
        e->ty = lt;
        return;
    }
    if (lt->kind == TypeKind::Float) {
        if (e->aop != AssignOp::Add && e->aop != AssignOp::Sub && e->aop != AssignOp::Mul && e->aop != AssignOp::Div) {
            fail(e->loc, "floating-point values only support +=, -=, *= and /=");
        }
        check_expr(e->rhs, lt, "assignment");
        e->ty = lt;
        return;
    }
    if (!is_int_type(lt)) {
        fail(e->loc, std::string("compound assignment requires an integer or pointer target, got ") + type_name(lt));
    }
    Type* rt = check_expr_raw(e->rhs);
    if (e->aop == AssignOp::Shl || e->aop == AssignOp::Shr) {
        if (rt->kind == TypeKind::UntypedInt) coerce_untyped(e->rhs, ty_int(true, 64));
        else if (!is_int_type(rt)) fail(e->rhs->loc, "shift count must be an integer, got " + type_name(rt));
        e->ty = lt;
        return;
    }
    if (rt->kind == TypeKind::UntypedInt) {
        coerce_untyped(e->rhs, lt);
    } else if (!type_eq(lt, rt)) {
        fail(e->rhs->loc, "compound assignment type mismatch: " + type_name(lt) + " and " + type_name(rt) + "; cast explicitly");
    }
    e->ty = lt;
}

static std::string mangle_type(Type* t) {
    if (!t) return "x";
    switch (t->kind) {
        case TypeKind::Void: return "v";
        case TypeKind::Bool: return "b";
        case TypeKind::Int: return std::string(t->is_signed ? "i" : "u") + std::to_string(t->bits);
        case TypeKind::Float: return "f" + std::to_string(t->bits);
        case TypeKind::Ptr: return "P_" + mangle_type(t->base);
        case TypeKind::Slice: return "S_" + mangle_type(t->base);
        case TypeKind::Array: return "A" + std::to_string(t->array_len) + "_" + mangle_type(t->base);
        case TypeKind::Struct: return "T_" + (t->sdef ? t->sdef->name : std::string("anon"));
        case TypeKind::Func:
        case TypeKind::Closure: {
            std::string r = t->kind == TypeKind::Closure ? "C_" : "F_";
            for (Type* p : t->params) r += mangle_type(p) + "_";
            r += "R_" + mangle_type(t->ret);
            return r;
        }
        default: return "x";
    }
}

Stmt* Sema::clone_stmt(Stmt* s) {
    if (!s) return nullptr;
    Stmt* c = prog.new_stmt(s->kind, s->loc);
    c->expr = clone_expr(s->expr, nullptr);
    c->expr2 = clone_expr(s->expr2, nullptr);
    c->then_s = clone_stmt(s->then_s);
    c->else_s = clone_stmt(s->else_s);
    c->body = clone_stmt(s->body);
    c->else_body = clone_stmt(s->else_body);
    c->name = s->name;
    c->type_node = s->type_node;
    c->mutable_ = s->mutable_;
    c->foreach = s->foreach;
    c->pinned_reg = s->pinned_reg;
    for (Stmt* ch : s->stmts) c->stmts.push_back(clone_stmt(ch));
    for (Stmt* b : s->bodies) c->bodies.push_back(clone_stmt(b));
    for (auto& pats : s->patterns) {
        std::vector<Expr*> np;
        for (Expr* p : pats) np.push_back(clone_expr(p, nullptr));
        c->patterns.push_back(np);
    }
    for (auto& rngs : s->ranges) {
        std::vector<std::pair<Expr*, Expr*>> nr;
        for (auto& rg : rngs) nr.push_back({clone_expr(rg.first, nullptr), clone_expr(rg.second, nullptr)});
        c->ranges.push_back(nr);
    }
    return c;
}

bool Sema::unify_type(TypeNode* tn, Type* actual, Func* gen, std::unordered_map<std::string, Type*>& subst, SourceLoc loc, bool fill_only) {
    if (!tn || !actual) return false;
    if (tn->kind == TypeNode::Kind::Named) {
        bool is_tp = false;
        for (const auto& tp : gen->type_params) {
            if (tp == tn->name) is_tp = true;
        }
        if (is_tp) {
            if (!tn->type_args.empty()) return false;
            auto it = subst.find(tn->name);
            if (it != subst.end()) {
                if (!fill_only && !type_eq(it->second, actual)) {
                    fail(loc, "type mismatch for type parameter '" + tn->name + "': " + type_name(it->second) + " vs " + type_name(actual));
                }
                return true;
            }
            subst[tn->name] = actual;
            return true;
        }
        if (!tn->type_args.empty()) {
            if (actual->kind != TypeKind::Struct || !actual->sdef) return false;
            std::string origin_name;
            const std::vector<Type*>* actual_args = nullptr;
            if (actual->sdef->generic_origin) {
                origin_name = actual->sdef->generic_origin->name;
                actual_args = &actual->sdef->type_args;
            } else if (actual->sdef->enum_def && actual->sdef->enum_def->generic_origin) {
                origin_name = actual->sdef->enum_def->generic_origin->name;
                actual_args = &actual->sdef->enum_def->type_args;
            } else {
                return false;
            }
            if (origin_name != tn->name) return false;
            if (actual_args->size() != tn->type_args.size()) return false;
            for (size_t i = 0; i < tn->type_args.size(); i++) {
                if (!unify_type(tn->type_args[i], (*actual_args)[i], gen, subst, loc, fill_only)) return false;
            }
            return true;
        }
        return true;
    }
    switch (tn->kind) {
        case TypeNode::Kind::Ptr:
            if (actual->kind != TypeKind::Ptr) return false;
            return unify_type(tn->base, actual->base, gen, subst, loc, fill_only);
        case TypeNode::Kind::Slice:
            if (actual->kind != TypeKind::Slice) return false;
            return unify_type(tn->base, actual->base, gen, subst, loc, fill_only);
        case TypeNode::Kind::Array:
            if (actual->kind != TypeKind::Array) return false;
            return unify_type(tn->base, actual->base, gen, subst, loc, fill_only);
        case TypeNode::Kind::Func:
        case TypeNode::Kind::Closure: {
            TypeKind want = tn->kind == TypeNode::Kind::Closure ? TypeKind::Closure : TypeKind::Func;
            if (actual->kind != want || actual->params.size() != tn->params.size()) return false;
            for (size_t i = 0; i < tn->params.size(); i++) {
                if (!unify_type(tn->params[i], actual->params[i], gen, subst, loc, fill_only)) return false;
            }
            if (tn->ret) {
                if (!unify_type(tn->ret, actual->ret, gen, subst, loc, fill_only)) return false;
            } else if (actual->ret->kind != TypeKind::Void) {
                return false;
            }
            return true;
        }
        default:
            return false;
    }
}

Func* Sema::instantiate_generic(Func* gen, std::unordered_map<std::string, Type*>& subst) {
    std::string sname = gen->name;
    for (const auto& tp : gen->type_params) sname += "$" + mangle_type(subst.at(tp));
    auto cit = inst_cache.find(sname);
    if (cit != inst_cache.end()) return cit->second;
    auto up = std::make_unique<Func>();
    Func* f = up.get();
    f->name = sname;
    f->loc = gen->loc;
    f->is_defined = true;
    f->is_generic = false;
    f->is_instantiation = true;
    auto saved = type_subst;
    type_subst = subst;
    for (const auto& p : gen->params) {
        for (const auto& prev : f->params) {
            if (prev.name == p.name) fail(p.loc, "duplicate parameter '" + p.name + "'");
        }
        Param np;
        np.name = p.name;
        np.loc = p.loc;
        np.type_node = p.type_node;
        np.ty = resolve_type(p.type_node);
        if (np.ty->kind == TypeKind::Void) fail(p.loc, "parameter '" + p.name + "' cannot have type void");
        if (type_is_aggregate(np.ty)) f->has_agg_param = true;
        if (p.default_expr) {
            np.default_expr = clone_expr(p.default_expr, nullptr);
            check_expr(np.default_expr, np.ty, "default parameter");
            if (np.default_expr->cval.kind == ConstValue::Kind::None && !is_float_const_lit(np.default_expr)) {
                fail(p.loc, "default parameter value must be a compile-time constant");
            }
        }
        f->params.push_back(np);
    }
    f->ret = gen->ret_tn ? resolve_type(gen->ret_tn) : ty_void();
    f->ret_agg = type_is_aggregate(f->ret);
    f->body = clone_stmt(gen->body);
    prog.func_map[f->name] = f;
    inst_cache[sname] = f;
    prog.funcs.push_back(std::move(up));
    check_func(f);
    type_subst = saved;
    return f;
}

std::vector<Expr*> Sema::map_generic_args(Expr* e, Func* gen, size_t first, size_t nparams, SourceLoc loc) {
    std::vector<Expr*> out(nparams, nullptr);
    std::vector<bool> used(nparams, false);
    bool has_named = false;
    for (const auto& nm : e->arg_names) if (!nm.empty()) has_named = true;
    if (!has_named) {
        if (e->args.size() > nparams) {
            fail(loc, std::string(gen->is_method ? "method '" : "function '") + gen->name + "' expects at most " + std::to_string(nparams) + " arguments, got " + std::to_string(e->args.size()));
        }
        for (size_t i = 0; i < e->args.size(); i++) {
            out[i] = e->args[i];
            used[i] = true;
        }
    } else {
        size_t pos = 0;
        bool saw_named = false;
        for (size_t i = 0; i < e->args.size(); i++) {
            std::string nm = i < e->arg_names.size() ? e->arg_names[i] : "";
            if (nm.empty()) {
                if (saw_named) fail(e->args[i]->loc, "positional argument cannot follow a named argument");
                if (pos >= nparams) fail(e->args[i]->loc, "too many positional arguments");
                out[pos] = e->args[i];
                used[pos] = true;
                pos++;
            } else {
                saw_named = true;
                int idx = -1;
                for (size_t j = 0; j < nparams; j++) {
                    if (gen->params[first + j].name == nm) idx = (int)j;
                }
                if (idx < 0) fail(e->args[i]->loc, "unknown named argument '" + nm + "' for " + std::string(gen->is_method ? "method '" : "function '") + gen->name + "'");
                if (used[idx]) fail(e->args[i]->loc, "argument for parameter '" + nm + "' is provided more than once");
                out[idx] = e->args[i];
                used[idx] = true;
            }
        }
    }
    for (size_t j = 0; j < nparams; j++) {
        if (!used[j] && !gen->params[first + j].default_expr) {
            fail(loc, "missing argument '" + gen->params[first + j].name + "' for " + std::string(gen->is_method ? "method '" : "function '") + gen->name + "'");
        }
    }
    return out;
}

Func* Sema::resolve_generic_call(Expr* e, Func* gen) {
    size_t nparams = gen->params.size();
    size_t required = 0;
    for (size_t i = 0; i < nparams; i++) {
        if (!gen->params[i].default_expr) required = i + 1;
    }
    if (e->args.size() < required || e->args.size() > nparams) {
        std::string exp = required == nparams ? std::to_string(nparams) : (std::to_string(required) + " to " + std::to_string(nparams));
        fail(e->loc, "generic function '" + gen->name + "' expects " + exp + " arguments, got " + std::to_string(e->args.size()));
    }
    std::unordered_map<std::string, Type*> subst;
    if (!e->type_args.empty()) {
        if (e->type_args.size() != gen->type_params.size()) {
            fail(e->loc, "generic function '" + gen->name + "' expects " + std::to_string(gen->type_params.size()) + " type arguments, got " + std::to_string(e->type_args.size()));
        }
        for (size_t i = 0; i < e->type_args.size(); i++) {
            subst[gen->type_params[i]] = resolve_type(e->type_args[i]);
        }
    } else {
        std::vector<Expr*> margs = map_generic_args(e, gen, 0, nparams, e->loc);
        for (size_t i = 0; i < nparams; i++) {
            if (!margs[i]) continue;
            Type* at = check_expr_raw(margs[i]);
            if (at->kind == TypeKind::UntypedInt || at->kind == TypeKind::Null) continue;
            if (!unify_type(gen->params[i].type_node, at, gen, subst, margs[i]->loc)) {
                fail(margs[i]->loc, "cannot match argument type " + type_name(at) + " against parameter '" + gen->params[i].name + "' of generic function '" + gen->name + "'");
            }
        }
        for (size_t i = 0; i < nparams; i++) {
            if (!margs[i]) continue;
            if (margs[i]->ty->kind == TypeKind::UntypedInt && !unify_type(gen->params[i].type_node, ty_int(true, 64), gen, subst, margs[i]->loc, true)) {
                fail(margs[i]->loc, "cannot match integer literal against parameter '" + gen->params[i].name + "' of generic function '" + gen->name + "'");
            }
        }
        for (const auto& tp : gen->type_params) {
            if (!subst.count(tp)) {
                fail(e->loc, "cannot infer type parameter '" + tp + "' of generic function '" + gen->name + "'; use " + gen->name + "<...>(...)");
            }
        }
    }
    Func* inst = instantiate_generic(gen, subst);
    check_call_args(e, inst);
    e->func = inst;
    e->indirect = false;
    e->recv = nullptr;
    e->recv_mode = 0;
    e->ty = inst->ret;
    return inst;
}

void Sema::check_call_args(Expr* e, Func* f) {
    size_t first = f->is_instance ? 1 : 0;
    size_t nparams = f->params.size() - first;
    if (f->variadic) {
        for (const auto& nm : e->arg_names) {
            if (!nm.empty()) fail(e->loc, std::string("named arguments are not supported for variadic ") + (f->is_method ? "methods" : "functions"));
        }
        if (e->args.size() < nparams) {
            fail(e->loc, "function '" + f->name + "' expects at least " + std::to_string(nparams) + " arguments, got " + std::to_string(e->args.size()));
        }
        for (size_t i = 0; i < nparams; i++) check_expr(e->args[i], f->params[i + first].ty, "argument");
        for (size_t i = nparams; i < e->args.size(); i++) {
            Expr* a = e->args[i];
            check_expr_raw(a);
            finalize_expr(a, nullptr, "variadic argument");
            if (type_is_aggregate(a->ty)) fail(a->loc, "aggregate values cannot be passed by value to a variadic function");
        }
        return;
    }
    bool has_named = false;
    for (const auto& nm : e->arg_names) if (!nm.empty()) has_named = true;
    if (has_named) {
        std::vector<Expr*> ordered(nparams, nullptr);
        std::vector<bool> used(nparams, false);
        size_t pos = 0;
        bool saw_named = false;
        for (size_t i = 0; i < e->args.size(); i++) {
            std::string nm = i < e->arg_names.size() ? e->arg_names[i] : "";
            if (nm.empty()) {
                if (saw_named) fail(e->args[i]->loc, "positional argument cannot follow a named argument");
                if (pos >= nparams) fail(e->args[i]->loc, std::string(f->is_method ? "method '" : "function '") + f->name + "' has too many positional arguments");
                ordered[pos] = e->args[i];
                used[pos] = true;
                pos++;
            } else {
                saw_named = true;
                int idx = -1;
                for (size_t j = 0; j < nparams; j++) {
                    if (f->params[first + j].name == nm) idx = (int)j;
                }
                if (idx < 0) fail(e->args[i]->loc, "unknown named argument '" + nm + "' for " + std::string(f->is_method ? "method '" : "function '") + f->name + "'");
                if (used[idx]) fail(e->args[i]->loc, "argument for parameter '" + nm + "' is provided more than once");
                ordered[idx] = e->args[i];
                used[idx] = true;
            }
        }
        for (size_t i = 0; i < nparams; i++) {
            if (!used[i]) {
                if (f->params[first + i].default_expr) {
                    ordered[i] = clone_expr(f->params[first + i].default_expr, nullptr);
                } else {
                    fail(e->loc, "missing argument '" + f->params[first + i].name + "' for " + std::string(f->is_method ? "method '" : "function '") + f->name + "'");
                }
            }
        }
        e->args = ordered;
        e->arg_names.clear();
    } else {
        size_t required = 0;
        for (size_t i = 0; i < nparams; i++) {
            if (!f->params[first + i].default_expr) required = i + 1;
        }
        size_t have = e->args.size();
        if (have < required || have > nparams) {
            std::string exp = required == nparams ? std::to_string(nparams) : (std::to_string(required) + " to " + std::to_string(nparams));
            fail(e->loc, std::string(f->is_method ? "method '" : "function '") + f->name + "' expects " + exp + " arguments, got " + std::to_string(have));
        }
        for (size_t i = have; i < nparams; i++) {
            Expr* d = clone_expr(f->params[first + i].default_expr, nullptr);
            e->args.push_back(d);
        }
        e->arg_names.clear();
    }
    for (size_t i = 0; i < nparams; i++) check_expr(e->args[i], f->params[first + i].ty, "argument");
}

void Sema::check_indirect_call(Expr* e, Type* ft) {
    for (const auto& nm : e->arg_names) {
        if (!nm.empty()) fail(e->loc, "named arguments require a direct call to a named function or method");
    }
    if (e->args.size() != ft->params.size()) {
        const char* what = ft->kind == TypeKind::Closure ? "closure" : "function pointer";
        fail(e->loc, std::string(what) + " expects " + std::to_string(ft->params.size()) + " arguments, got " + std::to_string(e->args.size()));
    }
    for (size_t i = 0; i < e->args.size(); i++) check_expr(e->args[i], ft->params[i], "argument");
    e->func = nullptr;
    e->indirect = true;
    e->closure_call = ft->kind == TypeKind::Closure;
    e->recv = nullptr;
    e->recv_mode = 0;
    e->ty = ft->ret;
}

void Sema::check_call(Expr* e) {
    if (!e->type_args.empty() && e->lhs->kind != ExprKind::Ident && e->lhs->kind != ExprKind::Member) {
        fail(e->loc, "type arguments are only allowed on generic function or method calls");
    }
    if (e->lhs->kind == ExprKind::Member) {
        Expr* m = e->lhs;
        if (m->lhs->kind == ExprKind::Ident && !lookup_var(m->lhs->name)) {
            auto teit = prog.enum_map.find(m->lhs->name);
            if (teit != prog.enum_map.end() && teit->second->is_tagged) {
                EnumDef* ed = resolve_enum_ref(m->lhs->name, m->type_args, m->loc);
                if (!e->type_args.empty()) fail(e->loc, "variant constructor cannot take type arguments");
                for (const auto& nm : e->arg_names) {
                    if (!nm.empty()) fail(e->loc, "named arguments are not supported for variant constructors");
                }
                int idx = -1;
                for (size_t i = 0; i < ed->items.size(); i++) {
                    if (ed->items[i].name == m->name) { idx = (int)i; break; }
                }
                std::string ename = ed->generic_origin ? ed->generic_origin->name : ed->name;
                if (idx < 0) fail(m->loc, "enum '" + ename + "' has no variant '" + m->name + "'");
                EnumDef::Item& item = ed->items[idx];
                if (e->args.size() != item.field_tys.size()) {
                    fail(e->loc, "variant '" + ename + "." + item.name + "' expects " + std::to_string(item.field_tys.size()) +
                                     " payload field(s), got " + std::to_string(e->args.size()));
                }
                for (size_t k = 0; k < e->args.size(); k++) {
                    check_expr(e->args[k], item.field_tys[k], "variant field");
                }
                e->edef = ed;
                e->variant = idx;
                e->ty = ed->ty;
                e->func = nullptr;
                e->indirect = false;
                e->recv = nullptr;
                e->recv_mode = 0;
                e->lvalue = false;
                return;
            }
            StructDef* sd = nullptr;
            if (!m->type_args.empty()) {
                auto git = prog.generic_struct_map.find(m->lhs->name);
                if (git != prog.generic_struct_map.end()) {
                    StructDef* gen = git->second;
                    if (!gen->is_class) fail(m->loc, "type '" + m->lhs->name + "' is not a class");
                    if (m->type_args.size() != gen->type_params.size()) {
                        fail(m->loc, "generic class '" + m->lhs->name + "' expects " + std::to_string(gen->type_params.size()) + " type arguments, got " + std::to_string(m->type_args.size()));
                    }
                    std::vector<Type*> args;
                    for (TypeNode* tn : m->type_args) {
                        Type* at = resolve_type(tn);
                        if (at->kind == TypeKind::Void) fail(tn->loc, "generic class argument cannot be void");
                        args.push_back(at);
                    }
                    sd = instantiate_struct(gen, args, m->loc);
                    resolve_struct(sd);
                } else if (prog.generic_alias_map.count(m->lhs->name)) {
                    TypeNode* tn = prog.new_tn(TypeNode::Kind::Named, m->lhs->loc);
                    tn->name = m->lhs->name;
                    tn->type_args = m->type_args;
                    Type* rt = resolve_type(tn);
                    if (rt->kind != TypeKind::Struct || !rt->sdef || !rt->sdef->is_class) {
                        fail(m->loc, "type '" + m->lhs->name + "' is not a class");
                    }
                    sd = rt->sdef;
                } else {
                    fail(m->lhs->loc, "unknown generic type '" + m->lhs->name + "'");
                }
            } else {
                auto sit = prog.struct_map.find(m->lhs->name);
                if (sit != prog.struct_map.end() && sit->second->is_class) sd = sit->second;
                else if (prog.alias_map.count(m->lhs->name)) {
                    TypeNode* tn = prog.new_tn(TypeNode::Kind::Named, m->lhs->loc);
                    tn->name = m->lhs->name;
                    Type* rt = resolve_type(tn);
                    if (rt->kind == TypeKind::Struct && rt->sdef && rt->sdef->is_class) sd = rt->sdef;
                    else fail(m->loc, "type '" + m->lhs->name + "' is not a class");
                } else if (prog.generic_struct_map.count(m->lhs->name)) {
                    StructDef* gen = prog.generic_struct_map[m->lhs->name];
                    if (gen->is_class) fail(m->lhs->loc, "generic class '" + m->lhs->name + "' requires type arguments, write " + m->lhs->name + "<...>." + m->name + "(...)");
                } else if (prog.generic_alias_map.count(m->lhs->name)) {
                    fail(m->lhs->loc, "generic type alias '" + m->lhs->name + "' requires type arguments, write " + m->lhs->name + "<...>." + m->name + "(...)");
                }
            }
            if (sd && sd->is_class) {
                StructDef* target = nullptr;
                Func* tpl = lookup_method_template(sd, m->name, &target);
                if (!tpl) {
                    fail(m->loc, "class '" + sd->name + "' has no method '" + m->name + "'");
                }
                if (tpl->is_instance) {
                    fail(m->loc, "method '" + m->name + "' is an instance method; call it on a value of type " + sd->name + " or *" + sd->name);
                }
                if (!tpl->is_generic && !e->type_args.empty()) {
                    fail(e->loc, "method '" + m->name + "' is not generic");
                }
                Func* f = nullptr;
                if (tpl->is_generic) {
                    f = resolve_generic_method(target ? target : sd, tpl, e, 0, m->loc);
                } else if (tpl->owner && tpl->owner->is_generic) {
                    f = instantiate_class_method(target ? target : sd, m->name);
                } else {
                    f = tpl;
                }
                if (!f) {
                    fail(m->loc, "class '" + sd->name + "' has no method '" + m->name + "'");
                }
                e->func = f;
                e->recv = nullptr;
                e->recv_mode = 0;
                check_call_args(e, f);
                e->ty = f->ret;
                return;
            }
        } else if (!m->type_args.empty()) {
            fail(m->loc, "type arguments on a member access require a generic class name");
        }
        Type* bt = check_expr_raw(m->lhs);
        StructDef* sd = nullptr;
        bool ptr_mode = false;
        if (bt->kind == TypeKind::Struct) {
            sd = bt->sdef;
        } else if (bt->kind == TypeKind::Ptr && bt->base->kind == TypeKind::Struct) {
            sd = bt->base->sdef;
            ptr_mode = true;
        }
        if (sd && sd->is_interface) {
            Func* f = nullptr;
            int slot = -1;
            for (size_t i = 0; i < sd->interface_methods.size(); i++) {
                Func* im = sd->interface_methods[i];
                std::string mn = im->name;
                size_t dot = mn.find('.');
                if (dot != std::string::npos) mn = mn.substr(dot + 1);
                if (mn == m->name) { f = im; slot = (int)i; break; }
            }
            if (!f) fail(m->loc, "interface '" + sd->name + "' has no method '" + m->name + "'");
            if (!e->type_args.empty()) fail(e->loc, "interface method '" + m->name + "' cannot be generic");
            e->func = f;
            e->recv = m->lhs;
            if (ptr_mode) e->recv_mode = 1;
            else e->recv_mode = m->lhs->lvalue ? 2 : 3;
            e->iface_call = true;
            e->iface_slot = slot;
            check_call_args(e, f);
            e->ty = f->ret;
            return;
        }
        if (sd && sd->is_class) {
            StructDef* target = nullptr;
            Func* tpl = lookup_method_template(sd, m->name, &target);
            if (tpl && !tpl->is_instance) {
                fail(m->loc, "'" + m->name + "' is an associated function of class '" + sd->name + "'; call it as " + sd->name + "." + m->name + "(...)");
            }
            if (tpl && !tpl->is_generic && !e->type_args.empty()) {
                fail(e->loc, "method '" + m->name + "' is not generic");
            }
            Func* f = nullptr;
            if (tpl) {
                if (tpl->is_generic) {
                    f = resolve_generic_method(target ? target : sd, tpl, e, 1, m->loc);
                } else if (tpl->owner && tpl->owner->is_generic) {
                    f = instantiate_class_method(target ? target : sd, m->name);
                } else {
                    f = tpl;
                }
            }
            if (f) {
                if (!f->is_instance) {
                    fail(m->loc, "'" + m->name + "' is an associated function of class '" + sd->name + "'; call it as " + sd->name + "." + m->name + "(...)");
                }
                if (ptr_mode) {
                    e->recv = m->lhs;
                    e->recv_mode = 1;
                } else {
                    if (!f->is_const_method) {
                        if (!m->lhs->lvalue) fail(m->loc, "cannot call mutating method '" + m->name + "' on a temporary value");
                        if (!m->lhs->mutable_) fail(m->loc, "cannot call mutating method '" + m->name + "' on an immutable binding; declare it with 'let mut'");
                        e->recv = m->lhs;
                        e->recv_mode = 2;
                    } else {
                        e->recv = m->lhs;
                        e->recv_mode = m->lhs->lvalue ? 2 : 3;
                    }
                }
                e->func = f;
                e->recv_mode = e->recv ? e->recv_mode : 0;
                bool from_super = m->lhs && m->lhs->kind == ExprKind::Cast && m->lhs->super_recv;
                if (from_super && !f->body) {
                    fail(m->loc, "cannot call abstract method '" + m->name + "' directly through super");
                }
                if (!from_super && sd->has_vtable) {
                    auto vit = sd->vtable_index.find(m->name);
                    if (vit != sd->vtable_index.end()) {
                        e->virtual_call = true;
                        e->virtual_slot = vit->second;
                    }
                }
                check_call_args(e, f);
                e->ty = f->ret;
                return;
            }
        }
        if (sd && sd->is_class) {
            bool has_field = false;
            for (const auto& fld : sd->fields) {
                if (fld.name == m->name) has_field = true;
            }
            if (!has_field) fail(m->loc, "class '" + sd->name + "' has no method '" + m->name + "'");
        }
        check_expr_raw(m);
        if (m->ty->kind == TypeKind::Func || m->ty->kind == TypeKind::Closure) {
            e->lhs = m;
            check_indirect_call(e, m->ty);
            return;
        }
        fail(m->loc, "cannot call member '" + m->name + "': it is neither a method nor a function pointer");
    }
    if (e->lhs->kind == ExprKind::Ident) {
        const std::string& name = e->lhs->name;
        if (!e->type_args.empty()) {
            auto git = prog.generic_map.find(name);
            if (git == prog.generic_map.end()) fail(e->lhs->loc, "function '" + name + "' is not generic");
            resolve_generic_call(e, git->second);
            return;
        }
        Var* v = lookup_var(name);
        if (v && (v->ty->kind == TypeKind::Func || v->ty->kind == TypeKind::Closure)) {
            check_expr_raw(e->lhs);
            check_indirect_call(e, e->lhs->ty);
            return;
        }
        auto fit = prog.func_map.find(name);
        if (fit == prog.func_map.end()) {
            auto git = prog.generic_map.find(name);
            if (git != prog.generic_map.end()) {
                resolve_generic_call(e, git->second);
                return;
            }
            if (name == "syscall" && !v) {
                for (const auto& nm : e->arg_names) if (!nm.empty()) fail(e->loc, "named arguments are not supported for syscall");
                if (e->args.empty() || e->args.size() > 7) fail(e->loc, "syscall expects between 1 and 7 arguments");
                for (Expr* a : e->args) check_expr(a, ty_int(true, 64), "syscall argument");
                e->is_syscall = true;
                e->ty = ty_int(true, 64);
                return;
            }
            if (v) fail(e->loc, "called object '" + name + "' has type " + type_name(v->ty) + ", which is not a function pointer");
            fail(e->loc, "undefined function '" + name + "'");
        }
        Func* f = fit->second;
        e->func = f;
        e->indirect = false;
        e->recv = nullptr;
        e->recv_mode = 0;
        check_call_args(e, f);
        e->ty = f->ret;
        return;
    }
    Type* ct = check_expr_raw(e->lhs);
    if (ct->kind == TypeKind::Func || ct->kind == TypeKind::Closure) {
        check_indirect_call(e, ct);
        return;
    }
    fail(e->loc, "call target must be a function, a method, or a function pointer, got " + type_name(ct));
}

Type* Sema::check_expr_raw(Expr* e) {
    if (e->ty) return e->ty;
    switch (e->kind) {
        case ExprKind::FloatLit: {
            e->ty = ty_float(64);
            e->cval.kind = ConstValue::Kind::Float;
            e->cval.fval = e->fval;
            e->folded = true;
            return e->ty;
        }
        case ExprKind::IntLit: {
            e->ty = ty_untyped();
            e->cval.kind = ConstValue::Kind::Int;
            e->cval.val = e->uval;
            e->neg_lit = false;
            e->folded = true;
            return e->ty;
        }
        case ExprKind::CharLit: {
            e->ty = ty_int(false, 8);
            e->cval.kind = ConstValue::Kind::Int;
            e->cval.val = e->uval & 0xff;
            e->folded = true;
            return e->ty;
        }
        case ExprKind::BoolLit: {
            e->ty = ty_bool();
            e->cval.kind = ConstValue::Kind::Int;
            e->cval.val = e->bval ? 1 : 0;
            e->folded = true;
            return e->ty;
        }
        case ExprKind::StrLit: {
            e->ty = make_ptr(ty_int(false, 8));
            e->label = prog.intern_string(e->sval);
            e->cval.kind = ConstValue::Kind::Ptr;
            e->cval.sym = e->label;
            e->folded = true;
            return e->ty;
        }
        case ExprKind::NullLit: {
            e->ty = ty_null();
            e->cval.kind = ConstValue::Kind::Ptr;
            e->cval.sym.clear();
            e->cval.addend = 0;
            e->folded = true;
            return e->ty;
        }
        case ExprKind::Sizeof: {
            Type* t = nullptr;
            std::function<Expr*(TypeNode*)> tn_as_expr = [&](TypeNode* tn) -> Expr* {
                if (!tn) return nullptr;
                if (tn->kind == TypeNode::Kind::Named) {
                    if (!tn->type_args.empty()) return nullptr;
                    const std::string& n = tn->name;
                    bool is_type = n == "void" || n == "bool" || n == "i8" || n == "i16" || n == "i32" || n == "i64" ||
                                   n == "u8" || n == "u16" || n == "u32" || n == "u64" || n == "f32" || n == "f64" ||
                                   prog.struct_map.count(n) || prog.generic_struct_map.count(n) || prog.alias_map.count(n);
                    if (is_type || !lookup_var(n)) return nullptr;
                    Expr* id = prog.new_expr(ExprKind::Ident, tn->loc);
                    id->name = n;
                    return id;
                }
                if (tn->kind == TypeNode::Kind::Ptr) {
                    Expr* inner = tn_as_expr(tn->base);
                    if (!inner) return nullptr;
                    Expr* d = prog.new_expr(ExprKind::Deref, tn->loc);
                    d->lhs = inner;
                    return d;
                }
                return nullptr;
            };
            if (!e->lhs && e->type_node) {
                Expr* as_expr = tn_as_expr(e->type_node);
                if (as_expr) e->lhs = as_expr;
            }
            if (e->lhs) {
                t = check_expr_raw(e->lhs);
            } else {
                t = resolve_type(e->type_node);
            }
            if (t->kind == TypeKind::Void) fail(e->loc, "sizeof(void) is not defined");
            e->uval = (uint64_t)type_size(t);
            e->ty = ty_int(false, 64);
            e->cval.kind = ConstValue::Kind::Int;
            e->cval.val = e->uval;
            e->folded = true;
            return e->ty;
        }
        case ExprKind::Ident: {
            if (e->name == "super") {
                if (!cur_func || !cur_func->is_method || !cur_func->owner || !cur_func->owner->base) {
                    fail(e->loc, "'super' is only allowed in methods of derived classes");
                }
                Var* self_var = lookup_var("self");
                if (!self_var) fail(e->loc, "'super' requires an instance method with 'self'");
                Expr* se = prog.new_expr(ExprKind::Ident, e->loc);
                se->name = "self";
                se->var = self_var;
                se->ty = self_var->ty;
                se->lvalue = true;
                se->mutable_ = true;
                e->kind = ExprKind::Cast;
                e->lhs = se;
                e->super_recv = true;
                e->ty = make_ptr(cur_func->owner->base->ty);
                return e->ty;
            }
            Var* v = lookup_var(e->name);
            if (v) v = capture_var_if_needed(v, e->loc);
            if (!v && cur_enum) {
                for (const auto& item : cur_enum->items) {
                    if (item.name == e->name) {
                        if (!item.has_value) fail(e->loc, "enum member '" + item.name + "' is used before it is defined");
                        e->ty = cur_enum->ty;
                        e->cval = item.val;
                        e->folded = true;
                        e->lvalue = false;
                        return e->ty;
                    }
                }
            }
            if (!v) {
                if (prog.generic_map.count(e->name)) fail(e->loc, "generic function '" + e->name + "' requires type arguments; call it as " + e->name + "<...>(...)");
                if (prog.func_map.count(e->name)) fail(e->loc, "function '" + e->name + "' cannot be used as a value directly; take its address with '&" + e->name + "'");
                if (prog.struct_map.count(e->name)) fail(e->loc, "type name '" + e->name + "' cannot be used as a value; did you mean a literal or " + e->name + ".method(...)?");
                fail(e->loc, "undefined identifier '" + e->name + "'");
            }
            e->var = v;
            e->ty = v->ty;
            if (v->is_const) {
                e->lvalue = false;
                e->cval = v->cval;
                e->folded = true;
            } else {
                e->lvalue = true;
                e->mutable_ = v->mutable_;
            }
            return e->ty;
        }
        case ExprKind::Unary: {
            Type* t = check_expr_raw(e->lhs);
            if (e->uop == UnOp::Neg) {
                if (t->kind == TypeKind::UntypedInt) {
                    uint64_t mag = e->lhs->cval.val;
                    uint64_t res = 0;
                    if (!e->lhs->neg_lit) {
                        if (mag > (1ULL << 63)) fail(e->loc, "integer literal is too large");
                        res = (uint64_t)(0ULL - mag);
                        e->neg_lit = true;
                    } else {
                        int64_t sv = (int64_t)e->lhs->cval.val;
                        res = (uint64_t)(-(sv + 1)) + 1;
                        e->neg_lit = false;
                    }
                    e->ty = ty_untyped();
                    e->cval.kind = ConstValue::Kind::Int;
                    e->cval.val = res;
                    e->folded = true;
                    return e->ty;
                }
                if (t->kind == TypeKind::Float) {
                    e->ty = t;
                    if (e->lhs->cval.kind == ConstValue::Kind::Float) {
                        e->cval.kind = ConstValue::Kind::Float;
                        e->cval.fval = -e->lhs->cval.fval;
                        e->folded = true;
                    }
                    return e->ty;
                }
                if (!is_int_type(t)) fail(e->loc, "unary '-' requires a signed integer, got " + type_name(t));
                if (!t->is_signed) fail(e->loc, "cannot negate unsigned type " + type_name(t));
                e->ty = t;
            } else if (e->uop == UnOp::Not) {
                if (t->kind != TypeKind::Bool) fail(e->loc, "unary '!' requires bool, got " + type_name(t));
                e->ty = ty_bool();
            } else {
                if (t->kind == TypeKind::UntypedInt) {
                    coerce_untyped(e->lhs, ty_int(true, 64));
                    t = e->lhs->ty;
                }
                if (!is_int_type(t)) fail(e->loc, "unary '~' requires an integer, got " + type_name(t));
                e->ty = t;
            }
            fold(e);
            return e->ty;
        }
        case ExprKind::Deref: {
            Type* t = check_expr_raw(e->lhs);
            if (t->kind == TypeKind::Func) {
                e->ty = t;
                e->lvalue = false;
                return e->ty;
            }
            if (t->kind != TypeKind::Ptr) fail(e->loc, "cannot dereference non-pointer type " + type_name(t));
            if (t->base->kind == TypeKind::Void) fail(e->loc, "cannot dereference *void");
            e->ty = t->base;
            e->lvalue = true;
            e->mutable_ = true;
            return e->ty;
        }
        case ExprKind::AddrOf: {
            if (e->lhs->kind == ExprKind::Ident && !lookup_var(e->lhs->name)) {
                auto fit = prog.func_map.find(e->lhs->name);
                if (fit != prog.func_map.end()) {
                    Func* f = fit->second;
                    if (f->variadic) fail(e->loc, "variadic function '" + f->name + "' cannot be used as a function pointer value");
                    std::vector<Type*> ps;
                    for (auto& p : f->params) ps.push_back(p.ty);
                    e->ty = make_fn_type(ps, f->ret);
                    e->cval.kind = ConstValue::Kind::Ptr;
                    e->cval.sym = f->name;
                    e->cval.addend = 0;
                    e->need_got = f->is_extern;
                    e->folded = true;
                    return e->ty;
                }
            }
            Type* t = check_expr_raw(e->lhs);
            if (!e->lhs->lvalue) fail(e->loc, "cannot take the address of a non-lvalue");
            if (t->kind == TypeKind::Void) fail(e->loc, "cannot take the address of a void value");
            if (e->lhs->kind == ExprKind::Ident && e->lhs->var && e->lhs->var->pinned) {
                fail(e->loc, "cannot take the address of register variable '" + e->lhs->var->name + "'");
            }
            if (e->lhs->kind == ExprKind::Ident && e->lhs->var) e->lhs->var->addr_taken = true;
            e->ty = make_ptr(t);
            fold(e);
            return e->ty;
        }
        case ExprKind::Index: {
            Type* bt = check_expr_raw(e->lhs);
            Type* elem = nullptr;
            bool ptr_mode = false;
            if (bt->kind == TypeKind::Ptr) {
                if (bt->base->kind == TypeKind::Void) fail(e->loc, "cannot index *void");
                elem = bt->base;
                ptr_mode = true;
            } else if (bt->kind == TypeKind::Slice) {
                elem = bt->base;
                ptr_mode = true;
            } else if (bt->kind == TypeKind::Array) {
                elem = bt->base;
            } else {
                fail(e->loc, "cannot index value of type " + type_name(bt));
            }
            Type* it = check_expr_raw(e->rhs);
            if (it->kind == TypeKind::UntypedInt) coerce_untyped(e->rhs, ty_int(true, 64));
            else if (!is_int_type(it)) fail(e->rhs->loc, "index must be an integer, got " + type_name(it));
            e->ty = elem;
            e->lvalue = true;
            e->mutable_ = ptr_mode ? true : (e->lhs->lvalue ? e->lhs->mutable_ : false);
            return e->ty;
        }
        case ExprKind::Member: {
            if (e->lhs->kind == ExprKind::Ident && !lookup_var(e->lhs->name)) {
                auto eit = prog.enum_map.find(e->lhs->name);
                if (eit != prog.enum_map.end() && eit->second->is_tagged) {
                    EnumDef* ed = resolve_enum_ref(e->lhs->name, e->type_args, e->loc);
                    int idx = -1;
                    for (size_t i = 0; i < ed->items.size(); i++) {
                        if (ed->items[i].name == e->name) { idx = (int)i; break; }
                    }
                    std::string ename = ed->generic_origin ? ed->generic_origin->name : ed->name;
                    if (idx < 0) fail(e->loc, "enum '" + ename + "' has no variant '" + e->name + "'");
                    EnumDef::Item& item = ed->items[idx];
                    if (!item.field_tys.empty()) {
                        fail(e->loc, "variant '" + ename + "." + item.name + "' requires " + std::to_string(item.field_tys.size()) +
                                         " payload field(s); construct it as " + ename + "." + item.name + "(...)");
                    }
                    e->edef = ed;
                    e->variant = idx;
                    e->ty = ed->ty;
                    e->lvalue = false;
                    return e->ty;
                }
                if (eit != prog.enum_map.end()) {
                    EnumDef* ed = eit->second;
                    if (!ed->resolved && ed != cur_enum) fail(e->loc, "values of enum '" + ed->name + "' are not available here; enums are evaluated in declaration order");
                    for (const auto& item : ed->items) {
                        if (item.name == e->name) {
                            if (!item.has_value) fail(e->loc, "enum member '" + ed->name + "." + item.name + "' is used before it is defined");
                            e->ty = ed->ty;
                            e->cval = item.val;
                            e->folded = true;
                            e->lvalue = false;
                            return e->ty;
                        }
                    }
                    fail(e->loc, "enum '" + ed->name + "' has no member '" + e->name + "'");
                }
            }
            Type* bt = check_expr_raw(e->lhs);
            if (bt->kind == TypeKind::Slice) {
                if (e->name == "ptr") {
                    e->ty = make_ptr(bt->base);
                    e->mem_offset = 0;
                } else if (e->name == "len") {
                    e->ty = ty_int(true, 64);
                    e->mem_offset = 8;
                } else {
                    fail(e->loc, "slice has no member '" + e->name + "' (available: ptr, len)");
                }
                e->lvalue = true;
                e->mutable_ = e->lhs->lvalue ? e->lhs->mutable_ : false;
                e->sdef = nullptr;
                return e->ty;
            }
            StructDef* sd = nullptr;
            bool ptr_mode = false;
            if (bt->kind == TypeKind::Struct) {
                sd = bt->sdef;
            } else if (bt->kind == TypeKind::Ptr && bt->base->kind == TypeKind::Struct) {
                sd = bt->base->sdef;
                ptr_mode = true;
            } else {
                fail(e->loc, "field access requires a struct or pointer to struct, got " + type_name(bt));
            }
            for (auto& f : sd->fields) {
                if (f.name == e->name) {
                    e->ty = f.ty;
                    e->sdef = sd;
                    e->mem_offset = f.offset;
                    e->lvalue = true;
                    e->mutable_ = ptr_mode ? true : (e->lhs->lvalue ? e->lhs->mutable_ : false);
                    return e->ty;
                }
            }
            fail(e->loc, "struct '" + sd->name + "' has no field '" + e->name + "'");
        }
        case ExprKind::InterfaceWrap: {
            if (e->ty) return e->ty;
            if (e->lhs) check_expr_raw(e->lhs);
            return e->ty ? e->ty : ty_error();
        }
        case ExprKind::StructLit: {
            StructDef* sd = nullptr;
            if (!e->type_args.empty()) {
                auto git = prog.generic_struct_map.find(e->name);
                if (git == prog.generic_struct_map.end()) {
                    if (prog.generic_alias_map.count(e->name)) {
                        TypeNode* tn = prog.new_tn(TypeNode::Kind::Named, e->loc);
                        tn->name = e->name;
                        tn->type_args = e->type_args;
                        Type* rt = resolve_type(tn);
                        if (rt->kind != TypeKind::Struct || !rt->sdef) fail(e->loc, "type '" + e->name + "' is not a struct");
                        sd = rt->sdef;
                    } else {
                        if (prog.struct_map.count(e->name)) fail(e->loc, "struct '" + e->name + "' is not generic");
                        fail(e->loc, "unknown generic struct '" + e->name + "'");
                    }
                } else {
                    StructDef* gen = git->second;
                    if (e->type_args.size() != gen->type_params.size()) {
                        fail(e->loc, "generic struct '" + e->name + "' expects " + std::to_string(gen->type_params.size()) + " type arguments, got " + std::to_string(e->type_args.size()));
                    }
                    std::vector<Type*> args;
                    for (TypeNode* at : e->type_args) {
                        Type* aty = resolve_type(at);
                        if (aty->kind == TypeKind::Void) fail(at->loc, "generic struct argument cannot be void");
                        args.push_back(aty);
                    }
                    sd = instantiate_struct(gen, args, e->loc);
                }
            } else {
                auto it = prog.struct_map.find(e->name);
                if (it == prog.struct_map.end()) {
                    if (prog.alias_map.count(e->name)) {
                        TypeNode* tn = prog.new_tn(TypeNode::Kind::Named, e->loc);
                        tn->name = e->name;
                        Type* rt = resolve_type(tn);
                        if (rt->kind == TypeKind::Struct && rt->sdef) sd = rt->sdef;
                        else fail(e->loc, "type '" + e->name + "' is not a struct");
                    } else if (prog.generic_struct_map.count(e->name)) {
                        fail(e->loc, "generic struct '" + e->name + "' requires type arguments, write " + e->name + "<...> { ... }");
                    } else if (prog.generic_alias_map.count(e->name)) {
                        fail(e->loc, "generic type alias '" + e->name + "' requires type arguments, write " + e->name + "<...> { ... }");
                    } else {
                        fail(e->loc, "unknown struct '" + e->name + "'");
                    }
                } else {
                    sd = it->second;
                }
            }
            resolve_struct(sd);
            if (sd->is_interface) fail(e->loc, "cannot create a literal of interface type '" + sd->name + "'");
            if (sd->is_class && sd->is_abstract) fail(e->loc, "cannot create a literal of abstract class '" + sd->name + "'");
            bool any_default = false;
            for (const auto& fld : sd->fields) if (fld.default_expr) any_default = true;
            if ((!any_default && e->args.size() != sd->fields.size()) || e->args.size() > sd->fields.size()) {
                fail(e->loc, "struct '" + sd->name + "' has " + std::to_string(sd->fields.size()) + " fields, literal provides " + std::to_string(e->args.size()));
            }
            std::vector<Expr*> ordered(sd->fields.size(), nullptr);
            for (size_t i = 0; i < e->args.size(); i++) {
                int idx = -1;
                for (size_t j = 0; j < sd->fields.size(); j++) {
                    if (sd->fields[j].name == e->field_names[i]) {
                        idx = (int)j;
                        break;
                    }
                }
                if (idx < 0) fail(e->loc, "struct '" + sd->name + "' has no field '" + e->field_names[i] + "'");
                if (ordered[idx]) fail(e->loc, "field '" + e->field_names[i] + "' is initialized more than once");
                ordered[idx] = e->args[i];
            }
            for (size_t j = 0; j < sd->fields.size(); j++) {
                if (!ordered[j]) {
                    if (sd->fields[j].default_expr) {
                        Expr* d = clone_expr(sd->fields[j].default_expr, nullptr);
                        check_const_init(d, sd->fields[j].ty, true);
                        ordered[j] = d;
                    } else {
                        fail(e->loc, "missing field '" + sd->fields[j].name + "' in literal of struct '" + sd->name + "'");
                    }
                }
                check_expr(ordered[j], sd->fields[j].ty, "struct field");
            }
            e->args = ordered;
            e->field_names.clear();
            e->sdef = sd;
            e->ty = sd->ty;
            return e->ty;
        }
        case ExprKind::ArrayLit: {
            Type* expected_arr = e->ty_hint;
            if (e->repeat) {
                Type* vt = check_expr_raw(e->lhs);
                int64_t n = eval_const_size(e->rhs, "array repeat count");
                Type* elem = nullptr;
                if (expected_arr && expected_arr->kind == TypeKind::Array) elem = expected_arr->base;
                if (elem) {
                    coerce_to(e->lhs, elem, "array element");
                } else {
                    finalize_expr(e->lhs, nullptr, "array element");
                }
                vt = e->lhs->ty;
                if (vt->kind == TypeKind::Void) fail(e->loc, "array element cannot have type void");
                e->repeat_count = n;
                e->ty = make_array(vt, n);
                if (expected_arr && expected_arr->kind == TypeKind::Array && !type_eq(e->ty, expected_arr)) {
                    fail(e->loc, mismatch_msg("array initializer", expected_arr, e->ty));
                }
                return e->ty;
            }
            Type* elem = nullptr;
            if (expected_arr && expected_arr->kind == TypeKind::Array) elem = expected_arr->base;
            if (elem) {
                for (Expr* a : e->args) {
                    check_expr_raw(a);
                    coerce_to(a, elem, "array element");
                }
            } else {
                for (Expr* a : e->args) check_expr_raw(a);
                for (Expr* a : e->args) {
                    if (a->ty->kind == TypeKind::Null) {
                        if (!elem) fail(a->loc, "cannot infer pointer type for null in array literal; annotate the variable");
                        coerce_to(a, elem, "array element");
                    } else if (a->ty->kind == TypeKind::UntypedInt) {
                        if (elem) coerce_untyped(a, elem);
                    } else {
                        if (!elem) {
                            elem = a->ty;
                        } else if (!type_eq(elem, a->ty)) {
                            fail(a->loc, "array elements must have the same type: " + type_name(elem) + " and " + type_name(a->ty));
                        }
                    }
                }
                if (!elem) elem = ty_int(true, 64);
                for (Expr* a : e->args) {
                    if (a->ty->kind == TypeKind::UntypedInt) coerce_untyped(a, elem);
                    else if (elem->kind == TypeKind::Float && adopt_float_literal(a, elem)) {
                    } else if (!type_eq(elem, a->ty)) fail(a->loc, "array elements must have the same type: " + type_name(elem) + " and " + type_name(a->ty));
                }
            }
            if (elem->kind == TypeKind::Void) fail(e->loc, "array element cannot have type void");
            e->ty = make_array(elem, (int64_t)e->args.size());
            if (expected_arr && expected_arr->kind == TypeKind::Array && !type_eq(e->ty, expected_arr)) {
                fail(e->loc, mismatch_msg("array initializer", expected_arr, e->ty));
            }
            return e->ty;
        }
        case ExprKind::SliceExpr: {
            Type* bt = check_expr_raw(e->lhs);
            Type* elem = nullptr;
            if (bt->kind == TypeKind::Array || bt->kind == TypeKind::Slice) {
                elem = bt->base;
            } else if (bt->kind == TypeKind::Ptr) {
                if (bt->base->kind == TypeKind::Void) fail(e->loc, "cannot slice *void");
                elem = bt->base;
            } else {
                fail(e->loc, "slice requires an array, pointer, or slice, got " + type_name(bt));
            }
            for (Expr* b : {e->rhs, e->rhs2}) {
                Type* t = check_expr_raw(b);
                if (t->kind == TypeKind::UntypedInt) coerce_untyped(b, ty_int(true, 64));
                else if (!is_int_type(t)) fail(b->loc, "slice bound must be an integer, got " + type_name(t));
            }
            e->ty = make_slice(elem);
            e->lvalue = false;
            return e->ty;
        }
        case ExprKind::OffsetOf: {
            Type* t = resolve_type(e->type_node);
            int64_t off = -1;
            if (t->kind == TypeKind::Struct) {
                for (const auto& f : t->sdef->fields) {
                    if (f.name == e->name) {
                        off = f.offset;
                        break;
                    }
                }
                if (off < 0) fail(e->loc, "struct '" + t->sdef->name + "' has no field '" + e->name + "'");
            } else if (t->kind == TypeKind::Slice) {
                if (e->name == "ptr") off = 0;
                else if (e->name == "len") off = 8;
                else fail(e->loc, "slice has no member '" + e->name + "' (available: ptr, len)");
            } else {
                fail(e->loc, "offset_of requires a struct or slice type, got " + type_name(t));
            }
            e->ty = ty_int(false, 64);
            e->cval.kind = ConstValue::Kind::Int;
            e->cval.val = (uint64_t)off;
            e->uval = (uint64_t)off;
            e->folded = true;
            return e->ty;
        }
        case ExprKind::Lambda: {
            Func* f = e->func;
            if (!f->sema_checked) check_lambda(f);
            std::vector<Type*> ps;
            for (auto& p : f->params) ps.push_back(p.ty);
            if (!f->captures.empty()) {
                e->ty = make_closure_type(ps, f->ret);
                e->cval = ConstValue{};
                e->folded = false;
                return e->ty;
            }
            e->ty = make_fn_type(ps, f->ret);
            e->cval.kind = ConstValue::Kind::Ptr;
            e->cval.sym = f->name;
            e->cval.addend = 0;
            e->need_got = false;
            e->folded = true;
            return e->ty;
        }
        case ExprKind::Cast: check_cast(e); return e->ty;
        case ExprKind::Call: check_call(e); return e->ty;
        case ExprKind::Binary: check_binary(e); return e->ty;
        case ExprKind::Assign: check_assign(e); return e->ty;
    }
    return ty_error();
}

Type* Sema::check_expr(Expr* e, Type* expected, const std::string& ctx) {
    if (expected && expected->kind == TypeKind::Array && expected->base->kind == TypeKind::Int && expected->base->bits == 8 &&
        !expected->base->is_signed && e->kind == ExprKind::StrLit) {
        if ((int64_t)e->sval.size() + 1 > expected->array_len) {
            fail(e->loc, "string literal is too long for " + type_name(expected));
        }
        e->ty = expected;
        e->label = prog.intern_string(e->sval);
        e->cval.kind = ConstValue::Kind::Ptr;
        e->cval.sym = e->label;
        e->folded = true;
        return e->ty;
    }
    if (expected && expected->kind == TypeKind::Array && e->ty_hint == nullptr && e->kind == ExprKind::ArrayLit) {
        e->ty_hint = expected;
    }
    bool suppress = expected && expected->kind == TypeKind::Func && e->kind == ExprKind::Lambda;
    if (suppress) suppress_capture++;
    check_expr_raw(e);
    if (suppress) suppress_capture--;
    finalize_expr(e, expected, ctx.c_str());
    return e->ty;
}

void Sema::fold(Expr* e) {
    if (e->folded) return;
    auto set_int = [&](uint64_t v) {
        e->cval.kind = ConstValue::Kind::Int;
        e->cval.val = v;
        e->cval.sym.clear();
        e->cval.addend = 0;
        e->folded = true;
    };
    switch (e->kind) {
        case ExprKind::Unary: {
            Expr* a = e->lhs;
            if (a->cval.kind == ConstValue::Kind::Float && e->uop == UnOp::Neg) {
                e->cval.kind = ConstValue::Kind::Float;
                e->cval.fval = -a->cval.fval;
                e->folded = true;
                return;
            }
            if (a->cval.kind != ConstValue::Kind::Int) return;
            if (e->uop == UnOp::Neg) {
                set_int(canon_int((uint64_t)(-(int64_t)a->cval.val), e->ty));
            } else if (e->uop == UnOp::Not) {
                set_int(a->cval.val ? 0 : 1);
            } else {
                set_int(canon_int(~a->cval.val, e->ty));
            }
            return;
        }
        case ExprKind::Binary: {
            Expr* l = e->lhs;
            Expr* r = e->rhs;
            BinOp op = e->bop;
            if (e->ty->kind == TypeKind::Float || (l->cval.kind == ConstValue::Kind::Float && r->cval.kind == ConstValue::Kind::Float)) {
                auto as_double = [](Expr* x) -> double {
                    if (x->cval.kind == ConstValue::Kind::Float) return x->cval.fval;
                    if (x->cval.kind == ConstValue::Kind::Int) {
                        if (x->ty && x->ty->kind == TypeKind::Int && x->ty->is_signed) return (double)(int64_t)x->cval.val;
                        return (double)x->cval.val;
                    }
                    return 0.0;
                };
                if ((l->cval.kind == ConstValue::Kind::Float || l->cval.kind == ConstValue::Kind::Int) &&
                    (r->cval.kind == ConstValue::Kind::Float || r->cval.kind == ConstValue::Kind::Int)) {
                    double x = as_double(l);
                    double y = as_double(r);
                    bool dbl = !(e->ty->kind == TypeKind::Float && e->ty->bits == 32);
                    if (is_cmp(op)) {
                        bool res = false;
                        switch (op) {
                            case BinOp::Eq: res = x == y; break;
                            case BinOp::Ne: res = x != y; break;
                            case BinOp::Lt: res = x < y; break;
                            case BinOp::Le: res = x <= y; break;
                            case BinOp::Gt: res = x > y; break;
                            case BinOp::Ge: res = x >= y; break;
                            default: return;
                        }
                        set_int(res ? 1 : 0);
                        return;
                    }
                    double z = 0.0;
                    if (op == BinOp::Add) z = x + y;
                    else if (op == BinOp::Sub) z = x - y;
                    else if (op == BinOp::Mul) z = x * y;
                    else if (op == BinOp::Div) z = x / y;
                    else return;
                    if (!dbl) z = (double)(float)z;
                    e->cval.kind = ConstValue::Kind::Float;
                    e->cval.fval = z;
                    e->folded = true;
                }
                return;
            }
            if (op == BinOp::LAnd || op == BinOp::LOr) {
                if (l->cval.kind == ConstValue::Kind::Int && r->cval.kind == ConstValue::Kind::Int) {
                    bool lv = l->cval.val != 0;
                    bool rv = r->cval.val != 0;
                    set_int(op == BinOp::LAnd ? (lv && rv) : (lv || rv));
                }
                return;
            }
            if (is_cmp(op)) {
                Type* ot = l->ty;
                if (ot->kind == TypeKind::Null || ot->kind == TypeKind::Bool) {
                    if (l->cval.kind == ConstValue::Kind::Ptr && r->cval.kind == ConstValue::Kind::Ptr) {
                        bool both_null = l->cval.sym.empty() && l->cval.addend == 0 && r->cval.sym.empty() && r->cval.addend == 0;
                        if (op == BinOp::Eq) set_int(both_null ? 1 : 0);
                        else if (op == BinOp::Ne) set_int(both_null ? 0 : 1);
                    } else if (ot->kind == TypeKind::Bool && l->cval.kind == ConstValue::Kind::Int && r->cval.kind == ConstValue::Kind::Int) {
                        bool res = false;
                        if (op == BinOp::Eq) res = l->cval.val == r->cval.val;
                        else if (op == BinOp::Ne) res = l->cval.val != r->cval.val;
                        else return;
                        set_int(res ? 1 : 0);
                    }
                    return;
                }
                if (ot->kind == TypeKind::Ptr || ot->kind == TypeKind::Func) {
                    if ((op == BinOp::Eq || op == BinOp::Ne) &&
                        l->cval.kind == ConstValue::Kind::Ptr && r->cval.kind == ConstValue::Kind::Ptr) {
                        bool ln = l->cval.sym.empty() && l->cval.addend == 0;
                        bool rn = r->cval.sym.empty() && r->cval.addend == 0;
                        bool can = false;
                        bool eq = false;
                        if (ln || rn) {
                            can = true;
                            eq = ln && rn;
                        } else if (l->cval.sym == r->cval.sym) {
                            can = true;
                            eq = l->cval.addend == r->cval.addend;
                        }
                        if (can) set_int((op == BinOp::Eq) ? (eq ? 1 : 0) : (eq ? 0 : 1));
                    }
                    return;
                }
                if (l->cval.kind != ConstValue::Kind::Int || r->cval.kind != ConstValue::Kind::Int) return;
                bool sgn = ot->is_signed;
                int64_t a = (int64_t)l->cval.val;
                int64_t b = (int64_t)r->cval.val;
                uint64_t ua = l->cval.val;
                uint64_t ub = r->cval.val;
                bool res = false;
                switch (op) {
                    case BinOp::Eq: res = ua == ub; break;
                    case BinOp::Ne: res = ua != ub; break;
                    case BinOp::Lt: res = sgn ? a < b : ua < ub; break;
                    case BinOp::Le: res = sgn ? a <= b : ua <= ub; break;
                    case BinOp::Gt: res = sgn ? a > b : ua > ub; break;
                    case BinOp::Ge: res = sgn ? a >= b : ua >= ub; break;
                    default: return;
                }
                set_int(res ? 1 : 0);
                return;
            }
            if (e->ty->kind == TypeKind::Ptr) {
                Expr* ptr = l->ty->kind == TypeKind::Ptr ? l : r;
                Expr* idx = ptr == l ? r : l;
                bool is_sub_int = (op == BinOp::Sub && ptr == l);
                if (ptr->cval.kind == ConstValue::Kind::Ptr && idx->cval.kind == ConstValue::Kind::Int) {
                    int64_t esz = type_size(e->ty->base);
                    int64_t n = (int64_t)idx->cval.val;
                    int64_t delta = is_sub_int ? -n * esz : n * esz;
                    e->cval.kind = ConstValue::Kind::Ptr;
                    e->cval.sym = ptr->cval.sym;
                    e->cval.addend = ptr->cval.addend + delta;
                    e->folded = true;
                }
                return;
            }
            if (op == BinOp::Sub && l->ty->kind == TypeKind::Ptr && r->ty->kind == TypeKind::Ptr) {
                if (l->cval.kind == ConstValue::Kind::Ptr && r->cval.kind == ConstValue::Kind::Ptr &&
                    l->cval.sym == r->cval.sym && !l->cval.sym.empty()) {
                    int64_t esz = type_size(l->ty->base);
                    set_int((uint64_t)((l->cval.addend - r->cval.addend) / esz));
                }
                return;
            }
            if (l->cval.kind != ConstValue::Kind::Int || r->cval.kind != ConstValue::Kind::Int) return;
            Type* t = e->ty;
            uint64_t a = l->cval.val;
            uint64_t b = r->cval.val;
            bool sgn = t->is_signed;
            switch (op) {
                case BinOp::Add: set_int(canon_int(a + b, t)); return;
                case BinOp::Sub: set_int(canon_int(a - b, t)); return;
                case BinOp::Mul: set_int(canon_int(a * b, t)); return;
                case BinOp::Div:
                    if (b == 0) fail(e->loc, "division by zero in constant expression");
                    if (sgn) {
                        if ((int64_t)a == INT64_MIN && (int64_t)b == -1) return;
                        set_int(canon_int((uint64_t)trunc_div((int64_t)a, (int64_t)b), t));
                    } else {
                        set_int(canon_int(a / b, t));
                    }
                    return;
                case BinOp::Mod:
                    if (b == 0) fail(e->loc, "remainder by zero in constant expression");
                    if (sgn) {
                        if ((int64_t)a == INT64_MIN && (int64_t)b == -1) return;
                        set_int(canon_int((uint64_t)trunc_mod((int64_t)a, (int64_t)b), t));
                    } else {
                        set_int(canon_int(a % b, t));
                    }
                    return;
                case BinOp::BitAnd: set_int(canon_int(a & b, t)); return;
                case BinOp::BitOr: set_int(canon_int(a | b, t)); return;
                case BinOp::BitXor: set_int(canon_int(a ^ b, t)); return;
                case BinOp::Shl: {
                    unsigned cnt = (unsigned)(b & 63);
                    set_int(canon_int(a << cnt, t));
                    return;
                }
                case BinOp::Shr: {
                    unsigned cnt = (unsigned)(b & 63);
                    if (sgn) set_int(canon_int((uint64_t)((int64_t)a >> cnt), t));
                    else set_int(canon_int(a >> cnt, t));
                    return;
                }
                default: return;
            }
        }
        case ExprKind::Cast: {
            Expr* s = e->lhs;
            Type* target = e->ty;
            if (s->cval.kind == ConstValue::Kind::Float) {
                double v = s->cval.fval;
                if (target->kind == TypeKind::Float) {
                    e->cval.kind = ConstValue::Kind::Float;
                    e->cval.fval = target->bits == 32 ? (double)(float)v : v;
                    e->folded = true;
                } else if (target->kind == TypeKind::Bool) {
                    set_int(v != 0.0 ? 1 : 0);
                } else if (target->kind == TypeKind::Int) {
                    uint64_t bits = 0;
                    if (target->is_signed) bits = (uint64_t)(int64_t)v;
                    else bits = (uint64_t)v;
                    set_int(canon_int(bits, target));
                }
                return;
            }
            if (s->cval.kind == ConstValue::Kind::Int && target->kind == TypeKind::Float) {
                double v = (s->ty->kind == TypeKind::Int && s->ty->is_signed) ? (double)(int64_t)s->cval.val : (double)s->cval.val;
                if (target->bits == 32) v = (double)(float)v;
                e->cval.kind = ConstValue::Kind::Float;
                e->cval.fval = v;
                e->folded = true;
                return;
            }
            if (s->cval.kind == ConstValue::Kind::Int) {
                uint64_t v = s->cval.val;
                if (target->kind == TypeKind::Bool) {
                    set_int(v != 0 ? 1 : 0);
                } else if (target->kind == TypeKind::Int) {
                    set_int(canon_int(v, target));
                } else if (target->kind == TypeKind::Ptr) {
                    e->cval.kind = ConstValue::Kind::Ptr;
                    e->cval.sym.clear();
                    e->cval.addend = (int64_t)v;
                    e->folded = true;
                }
            } else if (s->cval.kind == ConstValue::Kind::Ptr) {
                if (target->kind == TypeKind::Ptr) {
                    e->cval = s->cval;
                    e->folded = true;
                } else if (target->kind == TypeKind::Bool) {
                    set_int((s->cval.sym.empty() && s->cval.addend == 0) ? 0 : 1);
                } else if (target->kind == TypeKind::Int) {
                    if (s->cval.sym.empty()) set_int(canon_int((uint64_t)s->cval.addend, target));
                }
            }
            return;
        }
        case ExprKind::AddrOf: {
            Expr* a = e->lhs;
            if (a->kind == ExprKind::Ident && a->var && a->var->is_global && !a->var->is_const) {
                e->cval.kind = ConstValue::Kind::Ptr;
                e->cval.sym = a->var->label;
                e->cval.addend = 0;
                e->need_got = a->var->is_extern;
                e->folded = true;
            } else if (a->kind == ExprKind::Index && a->lhs->kind == ExprKind::Ident && a->lhs->var &&
                       a->lhs->var->is_global && a->lhs->ty && a->lhs->ty->kind == TypeKind::Array &&
                       a->rhs->cval.kind == ConstValue::Kind::Int) {
                e->cval.kind = ConstValue::Kind::Ptr;
                e->cval.sym = a->lhs->var->label;
                e->cval.addend = (int64_t)a->rhs->cval.val * type_size(a->lhs->ty->base);
                e->need_got = a->lhs->var->is_extern;
                e->folded = true;
            }
            return;
        }
        default:
            return;
    }
}

ConstValue Sema::eval_const_expr(Expr* e, const std::string& ctx) {
    if (e->cval.kind == ConstValue::Kind::None) {
        fail(e->loc, std::string(ctx) + ": expression is not a compile-time constant");
    }
    return e->cval;
}

int64_t Sema::eval_const_size(Expr* e, const std::string& ctx) {
    if (!e) fail(SourceLoc{}, std::string(ctx) + ": missing size expression");
    check_expr(e, ty_int(true, 64), ctx);
    ConstValue cv = eval_const_expr(e, ctx);
    if (cv.kind != ConstValue::Kind::Int) fail(e->loc, std::string(ctx) + ": expected an integer constant");
    int64_t n = (int64_t)cv.val;
    if (n <= 0) fail(e->loc, std::string(ctx) + ": value must be positive");
    return n;
}

bool Sema::is_pure_const(Expr* e) {
    return e->cval.kind != ConstValue::Kind::None;
}

void Sema::check_block(Stmt* s) {
    push_scope();
    for (Stmt* c : s->stmts) check_stmt(c);
    pop_scope();
}

static bool contains_break(Stmt* s) {
    if (!s) return false;
    switch (s->kind) {
        case StmtKind::Break: return true;
        case StmtKind::Block:
            for (Stmt* c : s->stmts) if (contains_break(c)) return true;
            return false;
        case StmtKind::If:
            return contains_break(s->then_s) || contains_break(s->else_s);
        case StmtKind::Match:
            for (Stmt* b : s->bodies) if (contains_break(b)) return true;
            return contains_break(s->else_body);
        case StmtKind::While:
        case StmtKind::Loop:
        case StmtKind::For:
            return false;
        default:
            return false;
    }
}

bool Sema::stmt_returns(Stmt* s) {
    if (!s) return false;
    switch (s->kind) {
        case StmtKind::Return: return true;
        case StmtKind::Block:
            for (Stmt* c : s->stmts) if (stmt_returns(c)) return true;
            return false;
        case StmtKind::If:
            return s->then_s && s->else_s && stmt_returns(s->then_s) && stmt_returns(s->else_s);
        case StmtKind::Match: {
            if (!s->tagged_arms.empty()) {
                if (s->else_body && !stmt_returns(s->else_body)) return false;
                for (Stmt* b : s->bodies) if (!stmt_returns(b)) return false;
                return true;
            }
            if (!s->else_body) return false;
            if (!stmt_returns(s->else_body)) return false;
            for (Stmt* b : s->bodies) if (!stmt_returns(b)) return false;
            return true;
        }
        case StmtKind::Loop:
            return !contains_break(s->body);
        case StmtKind::While:
            if (!contains_break(s->body) && s->expr->cval.kind == ConstValue::Kind::Int && s->expr->cval.val != 0) return true;
            return false;
        default:
            return false;
    }
}

void Sema::check_tagged_match(Stmt* s, Type* st) {
    EnumDef* ed = st->sdef->enum_def;
    std::string ename = ed->generic_origin ? ed->generic_origin->name : ed->name;
    s->tagged_arms.assign(s->patterns.size(), TaggedArm{});
    std::vector<bool> covered(ed->items.size(), false);
    bool has_wildcard = false;
    auto pattern_enum_matches = [&](const std::string& nm, const std::vector<TypeNode*>& targs, SourceLoc loc) -> bool {
        if (nm == ed->name) {
            if (!targs.empty()) fail(loc, "enum '" + nm + "' is not generic");
            return true;
        }
        if (ed->generic_origin && nm == ed->generic_origin->name) {
            if (targs.empty()) return true;
            EnumDef* ped = resolve_enum_ref(nm, targs, loc);
            if (!type_eq(ped->ty, st)) {
                fail(loc, "match pattern enum '" + nm + "' does not match matched enum type " + type_name(st));
            }
            return true;
        }
        return false;
    };
    for (size_t i = 0; i < s->patterns.size(); i++) {
        if (s->patterns[i].size() != 1 || (i < s->ranges.size() && !s->ranges[i].empty())) {
            fail(s->bodies[i]->loc, "tagged enum match arm must have exactly one variant pattern");
        }
        if (i < s->ranges.size() && !s->ranges[i].empty()) {
            fail(s->ranges[i][0].first->loc, "range patterns are not supported for tagged enums");
        }
        Expr* pat = s->patterns[i][0];
        TaggedArm& arm = s->tagged_arms[i];
        arm.edef = ed;
        if (pat->kind == ExprKind::Ident && pat->name == "_" && !lookup_var("_")) {
            arm.tagged = true;
            arm.wildcard = true;
            has_wildcard = true;
            push_scope();
            check_block(s->bodies[i]);
            pop_scope();
            continue;
        }
        Expr* base = nullptr;
        Expr* member = nullptr;
        std::vector<Expr*> binder_exprs;
        if (pat->kind == ExprKind::Member && pat->lhs->kind == ExprKind::Ident) {
            base = pat->lhs;
            member = pat;
        } else if (pat->kind == ExprKind::Call && pat->lhs->kind == ExprKind::Member && pat->lhs->lhs->kind == ExprKind::Ident) {
            base = pat->lhs->lhs;
            member = pat->lhs;
            binder_exprs = pat->args;
            if (!pat->type_args.empty()) fail(pat->loc, "unexpected type arguments on variant pattern");
        } else {
            fail(pat->loc, "invalid pattern for tagged enum '" + ename + "': expected Enum.Variant, Enum.Variant(...) or '_'");
        }
        if (!pattern_enum_matches(base->name, member->type_args, pat->loc)) {
            fail(pat->loc, "pattern enum '" + base->name + "' does not match matched enum type '" + ename + "'");
        }
        int idx = -1;
        for (size_t j = 0; j < ed->items.size(); j++) {
            if (ed->items[j].name == member->name) { idx = (int)j; break; }
        }
        if (idx < 0) fail(member->loc, "enum '" + ename + "' has no variant '" + member->name + "'");
        if (covered[idx]) fail(member->loc, "duplicate match variant '" + ename + "." + member->name + "'");
        covered[idx] = true;
        EnumDef::Item& item = ed->items[idx];
        if (binder_exprs.size() != item.field_tys.size()) {
            fail(member->loc, "variant '" + ename + "." + item.name + "' expects " + std::to_string(item.field_tys.size()) +
                                  " binding(s), got " + std::to_string(binder_exprs.size()));
        }
        arm.tagged = true;
        arm.variant = idx;
        arm.binder_offsets = item.field_offsets;
        push_scope();
        for (size_t k = 0; k < binder_exprs.size(); k++) {
            Expr* be = binder_exprs[k];
            if (be->kind != ExprKind::Ident) fail(be->loc, "variant binding must be an identifier or '_'");
            if (be->name == "_" && !lookup_var("_")) {
                arm.binders.push_back(nullptr);
                continue;
            }
            if (scopes.back().count(be->name)) fail(be->loc, "duplicate binding '" + be->name + "' in match arm");
            Var* v = new_local("$m_" + be->name, item.field_tys[k], false, be->loc, false, ConstValue{});
            scopes.back()[be->name] = v;
            arm.binders.push_back(v);
        }
        check_block(s->bodies[i]);
        pop_scope();
    }
    if (s->else_body) check_block(s->else_body);
    if (!has_wildcard && !s->else_body) {
        for (size_t j = 0; j < ed->items.size(); j++) {
            if (!covered[j]) {
                fail(s->loc, "non-exhaustive match on enum '" + ename + "': missing variant '" + ed->items[j].name + "'");
            }
        }
    }
}

void Sema::check_stmt(Stmt* s) {
    switch (s->kind) {
        case StmtKind::Block:
            check_block(s);
            return;
        case StmtKind::Let: {
            Type* ty = nullptr;
            if (s->type_node) {
                ty = resolve_type(s->type_node);
                if (ty->kind == TypeKind::Void) fail(s->loc, "variable '" + s->name + "' cannot have type void");
            }
            check_expr(s->expr, ty, "initializer");
            if (!ty) {
                ty = s->expr->ty;
                if (ty->kind == TypeKind::Void) fail(s->loc, "variable '" + s->name + "' cannot have type void");
            }
            if (scopes.back().count(s->name)) fail(s->loc, "variable '" + s->name + "' is already defined in this scope");
            std::string pinned_name;
            if (!s->pinned_reg.empty()) {
                const std::string& rn = s->pinned_reg;
                if (rn != "rbx" && rn != "r12" && rn != "r13" && rn != "r14" && rn != "r15") {
                    fail(s->loc, "register '" + rn + "' cannot be pinned; only callee-saved registers rbx, r12, r13, r14, r15 are allowed");
                }
                if (type_is_aggregate(ty) || ty->kind == TypeKind::Void || ty->kind == TypeKind::Float) {
                    fail(s->loc, "register variable '" + s->name + "' must have an integer, pointer or function-pointer type");
                }
                pinned_name = "%" + rn;
                for (Var* existing : cur_func->vars) {
                    if (existing->reg == pinned_name) {
                        fail(s->loc, "register " + rn + " is already pinned to '" + existing->name + "' in function '" + cur_func->name + "'");
                    }
                }
            }
            Var* v = new_local(s->name, ty, s->mutable_, s->loc, false, ConstValue{});
            if (!pinned_name.empty()) {
                v->pinned = true;
                v->reg = pinned_name;
            }
            s->var = v;
            scopes.back()[s->name] = v;
            return;
        }
        case StmtKind::Const: {
            Type* ty = resolve_type(s->type_node);
            if (type_is_aggregate(ty) || ty->kind == TypeKind::Void) fail(s->loc, "constant '" + s->name + "' must have a scalar type");
            check_expr(s->expr, ty, "constant initializer");
            ConstValue cv = eval_const_expr(s->expr, "constant '" + s->name + "'");
            if (scopes.back().count(s->name)) fail(s->loc, "name '" + s->name + "' is already defined in this scope");
            Var* v = new_local(s->name, ty, false, s->loc, true, cv);
            s->var = v;
            scopes.back()[s->name] = v;
            return;
        }
        case StmtKind::ExprStmt: {
            Type* t = check_expr_raw(s->expr);
            finalize_expr(s->expr, nullptr, "expression");
            (void)t;
            return;
        }
        case StmtKind::Asm:
            return;
        case StmtKind::StaticAssert: {
            check_expr(s->expr, ty_bool(), "static_assert");
            ConstValue cv = eval_const_expr(s->expr, "static_assert");
            if (cv.val == 0) {
                fail(s->loc, "static assertion failed" + (s->name.empty() ? std::string() : ": " + s->name));
            }
            return;
        }
        case StmtKind::Defer: {
            if (!cur_func) fail(s->loc, "'defer' outside of a function");
            if (cur_func->naked) fail(s->loc, "'defer' is not allowed in a naked function");
            check_expr_raw(s->expr);
            finalize_expr(s->expr, nullptr, "defer expression");
            return;
        }
        case StmtKind::Match: {
            Type* st = check_expr_raw(s->expr);
            if (st->kind == TypeKind::UntypedInt) {
                coerce_untyped(s->expr, ty_int(true, 64));
                st = s->expr->ty;
            }
            if (st->kind == TypeKind::Struct && st->sdef && st->sdef->enum_def && st->sdef->enum_def->is_tagged) {
                check_tagged_match(s, st);
                return;
            }
            if (st->kind != TypeKind::Int && st->kind != TypeKind::Bool) {
                fail(s->expr->loc, "match requires an integer, bool or tagged enum value, got " + type_name(st));
            }
            for (size_t i = 0; i < s->patterns.size(); i++) {
                for (Expr* pat : s->patterns[i]) {
                    check_expr(pat, st, "match pattern");
                    if (pat->cval.kind != ConstValue::Kind::Int) {
                        fail(pat->loc, "match pattern must be a compile-time constant");
                    }
                }
                if (i < s->ranges.size()) {
                    for (auto& rg : s->ranges[i]) {
                        if (st->kind != TypeKind::Int) fail(rg.first->loc, "range patterns require an integer match value");
                        check_expr(rg.first, st, "match pattern");
                        check_expr(rg.second, st, "match pattern");
                        if (rg.first->cval.kind != ConstValue::Kind::Int || rg.second->cval.kind != ConstValue::Kind::Int) {
                            fail(rg.first->loc, "match range bounds must be compile-time constants");
                        }
                        bool before = st->is_signed ? ((int64_t)rg.first->cval.val <= (int64_t)rg.second->cval.val)
                                                    : (rg.first->cval.val <= rg.second->cval.val);
                        if (!before) fail(rg.first->loc, "match range start exceeds its end");
                    }
                }
                check_block(s->bodies[i]);
            }
            if (s->else_body) check_block(s->else_body);
            return;
        }
        case StmtKind::If: {
            check_expr(s->expr, ty_bool(), "if condition");
            check_block(s->then_s);
            if (s->else_s) check_stmt(s->else_s);
            return;
        }
        case StmtKind::While: {
            check_expr(s->expr, ty_bool(), "while condition");
            loop_depth++;
            loop_has_break.push_back(false);
            check_block(s->body);
            loop_has_break.pop_back();
            loop_depth--;
            return;
        }
        case StmtKind::Loop: {
            loop_depth++;
            loop_has_break.push_back(false);
            check_block(s->body);
            loop_has_break.pop_back();
            loop_depth--;
            return;
        }
        case StmtKind::For: {
            if (s->foreach) {
                push_scope();
                Type* at = check_expr(s->expr, nullptr, "for-in expression");
                if (at->kind != TypeKind::Array && at->kind != TypeKind::Slice) {
                    fail(s->expr->loc, "for-in requires an array or slice, got " + type_name(at) + "; use 'a..b' for a numeric range");
                }
                Type* elem = at->base;
                if (type_is_aggregate(elem)) fail(s->expr->loc, "for-in does not support aggregate elements; iterate by index instead");
                Var* idx = new_local("$for_idx", ty_int(true, 64), true, s->loc, false, ConstValue{});
                Var* ptr = new_local("$for_ptr", make_ptr(elem), true, s->loc, false, ConstValue{});
                Var* cnt = new_local("$for_cnt", ty_int(true, 64), true, s->loc, false, ConstValue{});
                Var* iv = new_local(s->name, elem, false, s->loc, false, ConstValue{});
                s->var = iv;
                s->var2 = idx;
                s->var3 = ptr;
                s->var4 = cnt;
                scopes.back()[s->name] = iv;
                loop_depth++;
                loop_has_break.push_back(false);
                check_block(s->body);
                loop_has_break.pop_back();
                loop_depth--;
                pop_scope();
                return;
            }
            push_scope();
            check_expr(s->expr, ty_int(true, 64), "for range start");
            check_expr(s->expr2, ty_int(true, 64), "for range end");
            Var* start = new_local("$for_start", ty_int(true, 64), true, s->loc, false, ConstValue{});
            Var* end = new_local("$for_end", ty_int(true, 64), true, s->loc, false, ConstValue{});
            Var* iv = new_local(s->name, ty_int(true, 64), false, s->loc, false, ConstValue{});
            s->var = iv;
            s->var2 = start;
            s->var3 = end;
            scopes.back()[s->name] = iv;
            loop_depth++;
            loop_has_break.push_back(false);
            check_block(s->body);
            loop_has_break.pop_back();
            loop_depth--;
            pop_scope();
            return;
        }
        case StmtKind::Break:
            if (loop_depth == 0) fail(s->loc, "'break' outside of a loop");
            loop_has_break.back() = true;
            return;
        case StmtKind::Continue:
            if (loop_depth == 0) fail(s->loc, "'continue' outside of a loop");
            return;
        case StmtKind::Return: {
            if (!cur_func) fail(s->loc, "'return' outside of a function");
            if (cur_func->naked) fail(s->loc, "'return' is not allowed in a naked function; end it with asm(\"ret\") or asm(\"iretq\")");
            Type* rt = cur_func->ret;
            if (rt->kind == TypeKind::Void) {
                if (s->expr) check_expr(s->expr, ty_void(), "return value");
            } else {
                if (!s->expr) fail(s->loc, "function '" + cur_func->name + "' must return a value of type " + type_name(rt));
                if (rt->kind == TypeKind::Closure) {
                    fail(s->loc, "cannot return a closure from a function; closures capturing local variables cannot outlive their scope");
                }
                check_expr(s->expr, rt, "return value");
            }
            return;
        }
    }
}

static Expr* make_ident(Program& prog, Var* v, SourceLoc loc) {
    Expr* e = prog.new_expr(ExprKind::Ident, loc);
    e->name = v->name;
    e->var = v;
    e->ty = v->ty;
    e->lvalue = true;
    e->mutable_ = true;
    return e;
}

static Expr* make_int_const(Program& prog, Type* t, uint64_t v, SourceLoc loc) {
    Expr* e = prog.new_expr(ExprKind::IntLit, loc);
    e->uval = v;
    e->ty = t;
    e->cval.kind = ConstValue::Kind::Int;
    e->cval.val = v;
    e->folded = true;
    return e;
}

void Sema::optimize_tail_recursion(Func* f) {
    if (!f || f->naked || f->is_extern || f->is_lambda || !f->body) return;
    if (f->body->kind != StmtKind::Block || f->body->stmts.size() != 2) return;
    Stmt* first = f->body->stmts[0];
    Stmt* last = f->body->stmts[1];
    if (!first || first->kind != StmtKind::If || first->else_s || !first->then_s) return;
    if (first->then_s->kind != StmtKind::Block || first->then_s->stmts.size() != 1) return;
    Stmt* base_ret = first->then_s->stmts[0];
    if (!base_ret || base_ret->kind != StmtKind::Return || !base_ret->expr) return;
    if (!last || last->kind != StmtKind::Return || !last->expr) return;
    Expr* ret = last->expr;
    if (ret->kind != ExprKind::Binary) return;
    BinOp op = ret->bop;
    if (op != BinOp::Add && op != BinOp::Mul && op != BinOp::BitOr && op != BinOp::BitXor) return;
    if (!ret->ty || ret->ty->kind != TypeKind::Int || !f->ret || f->ret->kind != TypeKind::Int) return;
    if (!type_eq(ret->ty, f->ret)) return;
    auto is_self_call = [&](Expr* e) -> bool {
        if (!e || e->kind != ExprKind::Call || e->is_syscall || e->indirect || e->func != f) return false;
        if (e->recv != nullptr) return false;
        return e->args.size() == f->params.size();
    };
    Expr* tail_call = nullptr;
    Expr* accum_expr = nullptr;
    if (is_self_call(ret->rhs)) {
        tail_call = ret->rhs;
        accum_expr = ret->lhs;
    } else {
        return;
    }
    if (!accum_expr || !base_ret->expr || !first->expr) return;
    if (base_ret->expr->kind == ExprKind::Call && base_ret->expr->func == f) return;
    SourceLoc loc = f->loc;
    uint64_t ident = 0;
    if (op == BinOp::Add || op == BinOp::BitOr || op == BinOp::BitXor) ident = 0;
    else if (op == BinOp::Mul) ident = 1;
    Var* acc = new_local("$tco_acc", f->ret, true, loc, false, ConstValue{});
    Stmt* new_block = prog.new_stmt(StmtKind::Block, loc);
    Stmt* acc_init = prog.new_stmt(StmtKind::Let, loc);
    acc_init->var = acc;
    acc_init->expr = make_int_const(prog, f->ret, ident, loc);
    new_block->stmts.push_back(acc_init);
    Stmt* loop = prog.new_stmt(StmtKind::While, loc);
    Expr* cond_not = prog.new_expr(ExprKind::Unary, loc);
    cond_not->uop = UnOp::Not;
    cond_not->lhs = clone_expr(first->expr, nullptr);
    cond_not->ty = ty_bool();
    loop->expr = cond_not;
    Stmt* loop_body = prog.new_stmt(StmtKind::Block, loc);
    Expr* acc_assign = prog.new_expr(ExprKind::Assign, loc);
    if (op == BinOp::Add) acc_assign->aop = AssignOp::Add;
    else if (op == BinOp::Mul) acc_assign->aop = AssignOp::Mul;
    else if (op == BinOp::BitOr) acc_assign->aop = AssignOp::BitOr;
    else if (op == BinOp::BitXor) acc_assign->aop = AssignOp::BitXor;
    acc_assign->ty = f->ret;
    acc_assign->lhs = make_ident(prog, acc, loc);
    acc_assign->rhs = clone_expr(accum_expr, nullptr);
    Stmt* acc_stmt = prog.new_stmt(StmtKind::ExprStmt, loc);
    acc_stmt->expr = acc_assign;
    loop_body->stmts.push_back(acc_stmt);
    if (f->params.size() == 1) {
        Var* pv = f->params[0].var;
        pv->mutable_ = true;
        Expr* pa = prog.new_expr(ExprKind::Assign, loc);
        pa->aop = AssignOp::Assign;
        pa->ty = pv->ty;
        pa->lhs = make_ident(prog, pv, loc);
        pa->rhs = clone_expr(tail_call->args[0], nullptr);
        Stmt* ps = prog.new_stmt(StmtKind::ExprStmt, loc);
        ps->expr = pa;
        loop_body->stmts.push_back(ps);
    } else {
        std::vector<Var*> tmps;
        for (size_t i = 0; i < tail_call->args.size(); i++) {
            Expr* a = clone_expr(tail_call->args[i], nullptr);
            Var* tmp = new_local("$tco_arg_" + std::to_string(i), a->ty, true, loc, false, ConstValue{});
            Stmt* let_tmp = prog.new_stmt(StmtKind::Let, loc);
            let_tmp->var = tmp;
            let_tmp->expr = a;
            loop_body->stmts.push_back(let_tmp);
            tmps.push_back(tmp);
        }
        for (size_t i = 0; i < f->params.size(); i++) {
            Var* pv = f->params[i].var;
            pv->mutable_ = true;
            Expr* pa = prog.new_expr(ExprKind::Assign, loc);
            pa->aop = AssignOp::Assign;
            pa->ty = pv->ty;
            pa->lhs = make_ident(prog, pv, loc);
            pa->rhs = make_ident(prog, tmps[i], loc);
            Stmt* ps = prog.new_stmt(StmtKind::ExprStmt, loc);
            ps->expr = pa;
            loop_body->stmts.push_back(ps);
        }
    }
    loop->body = loop_body;
    new_block->stmts.push_back(loop);
    Stmt* final_ret = prog.new_stmt(StmtKind::Return, loc);
    Expr* final_comb = prog.new_expr(ExprKind::Binary, loc);
    final_comb->bop = op;
    final_comb->ty = f->ret;
    final_comb->lhs = make_ident(prog, acc, loc);
    final_comb->rhs = clone_expr(base_ret->expr, nullptr);
    final_ret->expr = final_comb;
    new_block->stmts.push_back(final_ret);
    f->body = new_block;
}

Var* Sema::capture_var_if_needed(Var* v, SourceLoc loc) {
    if (!v || v->is_global || v->is_const) return v;
    if (!cur_func || !cur_func->is_lambda) return v;
    if (v->owner == cur_func) return v;
    if (suppress_capture > 0) return nullptr;
    if (lambda_scopes.empty() || lambda_scopes.back().first != cur_func) return v;
    std::function<Var*(size_t, Var*)> ensure = [&](size_t idx, Var* src) -> Var* {
        Func* lambda = lambda_scopes[idx].first;
        if (src->owner == lambda) return src;
        for (auto& cap : lambda->captures) {
            if (cap.outer == src) return cap.inner;
        }
        Var* source = src;
        if (idx > 0) {
            Func* parent = lambda_scopes[idx - 1].first;
            if (source->owner != parent) source = ensure(idx - 1, source);
        }
        Func* saved = cur_func;
        cur_func = lambda;
        if (!lambda->env_var) {
            lambda->env_var = new_local("$closure_env", make_ptr(ty_int(false, 8)), false, loc, false, ConstValue{});
        }
        Var* inner = new_local(source->name, source->ty, source->mutable_, loc, false, ConstValue{});
        cur_func = saved;
        inner->is_capture = true;
        inner->addr_taken = true;
        Func::Capture cap;
        cap.outer = source;
        cap.inner = inner;
        int64_t al = type_align(source->ty);
        if (al < 1) al = 1;
        lambda->capture_size = (lambda->capture_size + al - 1) / al * al;
        cap.offset = lambda->capture_size;
        lambda->capture_size += type_size(source->ty);
        if (al > lambda->capture_align) lambda->capture_align = al;
        lambda->captures.push_back(cap);
        scopes[lambda_scopes[idx].second][source->name] = inner;
        return inner;
    };
    return ensure(lambda_scopes.size() - 1, v);
}

void Sema::check_lambda(Func* f) {
    if (f->sema_checked) return;
    f->sema_checked = true;
    Func* saved_func = cur_func;
    int saved_loop_depth = loop_depth;
    std::vector<bool> saved_loop_has_break = loop_has_break;
    cur_func = f;
    loop_depth = 0;
    loop_has_break.clear();
    push_scope();
    lambda_scopes.push_back({f, scopes.size() - 1});
    for (auto& p : f->params) {
        Var* v = new_local(p.name, p.ty, false, p.loc, false, ConstValue{});
        p.var = v;
        scopes.back()[p.name] = v;
    }
    check_block(f->body);
    pop_scope();
    if (f->ret->kind != TypeKind::Void && !stmt_returns(f->body)) {
        fail(f->loc, "lambda may reach the end without returning a value of type " + type_name(f->ret));
    }
    lambda_scopes.pop_back();
    cur_func = saved_func;
    loop_depth = saved_loop_depth;
    loop_has_break = saved_loop_has_break;
}

void Sema::check_func(Func* f) {
    if (f->sema_checked) return;
    f->sema_checked = true;
    Func* saved_func = cur_func;
    int saved_loop_depth = loop_depth;
    std::vector<bool> saved_loop_has_break = loop_has_break;
    cur_func = f;
    loop_depth = 0;
    loop_has_break.clear();
    push_scope();
    for (auto& p : f->params) {
        Var* v = new_local(p.name, p.ty, false, p.loc, false, ConstValue{});
        p.var = v;
        scopes.back()[p.name] = v;
    }
    if (f->naked) {
        std::function<void(Stmt*)> only_asm = [&](Stmt* s) {
            if (s->kind == StmtKind::Asm) return;
            if (s->kind == StmtKind::Block) {
                for (Stmt* c : s->stmts) only_asm(c);
                return;
            }
            fail(s->loc, "a naked function may only contain asm(...), asm16(...) or asm32(...) statements");
        };
        only_asm(f->body);
    }
    check_block(f->body);
    if (!f->naked) optimize_tail_recursion(f);
    pop_scope();
    if (!f->naked && f->ret->kind != TypeKind::Void && !stmt_returns(f->body)) {
        fail(f->loc, "function '" + f->name + "' may reach the end without returning a value of type " + type_name(f->ret));
    }
    cur_func = saved_func;
    loop_depth = saved_loop_depth;
    loop_has_break = saved_loop_has_break;
}

bool Sema::expr_pure(Expr* e) {
    if (!e) return true;
    switch (e->kind) {
        case ExprKind::Call:
        case ExprKind::Assign:
            return false;
        case ExprKind::Sizeof:
        case ExprKind::OffsetOf:
            return true;
        case ExprKind::Ident:
        case ExprKind::IntLit:
        case ExprKind::FloatLit:
        case ExprKind::BoolLit:
        case ExprKind::CharLit:
        case ExprKind::StrLit:
        case ExprKind::NullLit:
        case ExprKind::Lambda:
            return e->func && e->func->captures.empty();
        case ExprKind::Unary:
        case ExprKind::Cast:
        case ExprKind::Deref:
        case ExprKind::AddrOf:
        case ExprKind::Member:
        case ExprKind::InterfaceWrap:
            return expr_pure(e->lhs);
        case ExprKind::Index:
            return expr_pure(e->lhs) && expr_pure(e->rhs);
        case ExprKind::SliceExpr:
            return expr_pure(e->lhs) && expr_pure(e->rhs) && expr_pure(e->rhs2);
        case ExprKind::Binary:
            return expr_pure(e->lhs) && expr_pure(e->rhs);
        case ExprKind::ArrayLit:
        case ExprKind::StructLit: {
            if (!expr_pure(e->lhs) || !expr_pure(e->rhs)) return false;
            for (Expr* a : e->args) if (!expr_pure(a)) return false;
            return true;
        }
    }
    return false;
}

static int count_body_nodes(Expr* e) {
    if (!e) return 0;
    int n = 1 + count_body_nodes(e->lhs) + count_body_nodes(e->rhs) + count_body_nodes(e->recv) + count_body_nodes(e->rhs2);
    for (Expr* a : e->args) n += count_body_nodes(a);
    return n;
}

static bool body_has_call_to(Expr* e, Func* f, bool* has_call) {
    if (!e) return false;
    if (e->kind == ExprKind::Call) {
        if (has_call) *has_call = true;
        if (e->func == f && !e->indirect) return true;
    }
    if (body_has_call_to(e->lhs, f, has_call)) return true;
    if (body_has_call_to(e->rhs, f, has_call)) return true;
    if (body_has_call_to(e->rhs2, f, has_call)) return true;
    if (body_has_call_to(e->recv, f, has_call)) return true;
    for (Expr* a : e->args) if (body_has_call_to(a, f, has_call)) return true;
    return false;
}

static void count_param_uses(Expr* e, Var* v, int* count) {
    if (!e) return;
    if (e->kind == ExprKind::Ident && e->var == v) (*count)++;
    count_param_uses(e->lhs, v, count);
    count_param_uses(e->rhs, v, count);
    count_param_uses(e->rhs2, v, count);
    count_param_uses(e->recv, v, count);
    for (Expr* a : e->args) count_param_uses(a, v, count);
}

void Sema::build_inline_candidates() {
    inline_candidates.clear();
    for (auto& up : prog.funcs) {
        Func* f = up.get();
        if (!f->is_defined || f->naked || f->no_inline || f->body == nullptr) continue;
        if (f->body->kind != StmtKind::Block || f->body->stmts.size() != 1) continue;
        Stmt* only = f->body->stmts[0];
        if (only->kind != StmtKind::Return || !only->expr) continue;
        Expr* body = only->expr;
        if (count_body_nodes(body) > 24) continue;
        bool has_call = false;
        if (body_has_call_to(body, f, &has_call)) continue;
        InlineInfo info;
        info.body = body;
        info.instance = f->is_instance;
        info.uses.resize(f->params.size());
        for (size_t i = 0; i < f->params.size(); i++) {
            info.params.push_back(f->params[i].var);
            int c = 0;
            count_param_uses(body, f->params[i].var, &c);
            info.uses[i] = c;
        }
        inline_candidates[f] = info;
    }
}

Expr* Sema::clone_expr(Expr* e, std::unordered_map<Var*, Expr*>* subst) {
    if (!e) return nullptr;
    if (e->kind == ExprKind::Ident && e->var && subst) {
        auto it = subst->find(e->var);
        if (it != subst->end()) {
            return clone_expr(it->second, nullptr);
        }
    }
    Expr* c = prog.new_expr(e->kind, e->loc);
    *c = *e;
    c->recv = clone_expr(e->recv, subst);
    c->lhs = clone_expr(e->lhs, subst);
    c->rhs = clone_expr(e->rhs, subst);
    c->rhs2 = clone_expr(e->rhs2, subst);
    c->args.clear();
    for (Expr* a : e->args) c->args.push_back(clone_expr(a, subst));
    return c;
}

void Sema::refold(Expr* e) {
    if (!e) return;
    if (e->kind == ExprKind::AddrOf && e->lhs && e->lhs->kind == ExprKind::Ident && e->lhs->var == nullptr) return;
    switch (e->kind) {
        case ExprKind::IntLit:
        case ExprKind::FloatLit:
        case ExprKind::BoolLit:
        case ExprKind::CharLit:
        case ExprKind::StrLit:
        case ExprKind::NullLit:
        case ExprKind::Ident:
        case ExprKind::Sizeof:
        case ExprKind::OffsetOf:
        case ExprKind::Lambda:
            return;
        case ExprKind::Member:
            refold(e->lhs);
            return;
        case ExprKind::Unary:
        case ExprKind::Cast:
        case ExprKind::AddrOf:
            refold(e->lhs);
            break;
        case ExprKind::Deref:
        case ExprKind::InterfaceWrap:
            refold(e->lhs);
            break;
        case ExprKind::Binary:
        case ExprKind::Index:
        case ExprKind::Assign:
            refold(e->lhs);
            refold(e->rhs);
            refold(e->rhs2);
            break;
        case ExprKind::SliceExpr:
            refold(e->lhs);
            refold(e->rhs);
            refold(e->rhs2);
            return;
        case ExprKind::Call:
            refold(e->recv);
            refold(e->lhs);
            for (Expr* a : e->args) refold(a);
            return;
        case ExprKind::ArrayLit:
        case ExprKind::StructLit:
            refold(e->lhs);
            refold(e->rhs);
            refold(e->rhs2);
            for (Expr* a : e->args) refold(a);
            return;
    }
    e->folded = false;
    e->cval = ConstValue{};
    fold(e);
}

void Sema::inline_expr(Expr* e, int depth) {
    if (!e) return;
    if (e->kind == ExprKind::Call && e->func && !e->is_syscall && !e->indirect && !e->virtual_call && !e->iface_call && depth < 4) {
        auto it = inline_candidates.find(e->func);
        if (it != inline_candidates.end()) {
            InlineInfo& info = it->second;
            bool ok = true;
            bool body_pure = expr_pure(info.body);
            size_t arg_base = 0;
            Expr* recv_expr = nullptr;
            if (info.instance) {
                arg_base = 1;
                if (e->recv == nullptr || e->recv_mode == 3) {
                    ok = false;
                } else if (e->recv_mode == 1) {
                    recv_expr = clone_expr(e->recv, nullptr);
                } else if (e->recv_mode == 2) {
                    recv_expr = prog.new_expr(ExprKind::AddrOf, e->recv->loc);
                    recv_expr->lhs = clone_expr(e->recv, nullptr);
                    recv_expr->ty = make_ptr(e->recv->ty);
                } else {
                    ok = false;
                }
                if (ok && !expr_pure(e->recv)) ok = false;
                if (ok && !body_pure) {
                    Expr* r = e->recv;
                    if (!(r->kind == ExprKind::Ident && r->var && !r->var->is_global)) ok = false;
                }
            }
            if (ok && e->args.size() + arg_base != info.params.size()) ok = false;
            if (ok) {
                for (size_t i = 0; i < e->args.size(); i++) {
                    Expr* a = e->args[i];
                    if (!expr_pure(a)) {
                        ok = false;
                        break;
                    }
                    if (info.uses[i + arg_base] > 1 && a->cval.kind == ConstValue::Kind::None) {
                        ok = false;
                        break;
                    }
                    if (!body_pure && a->cval.kind == ConstValue::Kind::None) {
                        ok = false;
                        break;
                    }
                }
            }
            if (ok) {
                std::unordered_map<Var*, Expr*> subst;
                if (info.instance) subst[info.params[0]] = recv_expr;
                for (size_t i = 0; i < e->args.size(); i++) subst[info.params[i + arg_base]] = e->args[i];
                Expr* clone = clone_expr(info.body, &subst);
                refold(clone);
                clone->ty = e->ty;
                *e = *clone;
                inline_expr(e, depth + 1);
                return;
            }
        }
    }
    inline_expr(e->recv, depth);
    inline_expr(e->lhs, depth);
    inline_expr(e->rhs, depth);
    inline_expr(e->rhs2, depth);
    for (Expr* a : e->args) inline_expr(a, depth);
}

void Sema::inline_stmt(Stmt* s, int depth) {
    if (!s) return;
    inline_expr(s->expr, depth);
    inline_expr(s->expr2, depth);
    inline_stmt(s->then_s, depth);
    inline_stmt(s->else_s, depth);
    inline_stmt(s->body, depth);
    inline_stmt(s->else_body, depth);
    for (Stmt* c : s->stmts) inline_stmt(c, depth);
    for (Stmt* b : s->bodies) inline_stmt(b, depth);
    for (auto& pats : s->patterns) {
        for (Expr* p : pats) {
            (void)p;
        }
    }
}

void Sema::run_inline() {
    if (!enable_inline) return;
    build_inline_candidates();
    if (inline_candidates.empty()) return;
    for (auto& up : prog.funcs) {
        Func* f = up.get();
        if (f->is_defined && f->body) inline_stmt(f->body, 0);
    }
}

static bool virtual_signature_matches(Func* base, Func* over) {
    if (!base || !over) return false;
    if (base->is_instance != over->is_instance) return false;
    if (base->is_const_method != over->is_const_method) return false;
    if (!type_eq(base->ret, over->ret)) return false;
    if (base->params.size() != over->params.size()) return false;
    for (size_t i = 1; i < base->params.size(); i++) {
        if (!type_eq(base->params[i].ty, over->params[i].ty)) return false;
    }
    return true;
}

void Sema::finalize_vtables() {
    std::function<void(StructDef*)> fin = [&](StructDef* sd) {
        if (!sd || !sd->has_vtable || sd->vtable_finalized || sd->is_generic) return;
        if (sd->base && sd->base->has_vtable) fin(sd->base);
        prepare_vtable(sd);
        StructDef* src = (sd->is_instantiation && sd->generic_origin) ? sd->generic_origin : sd;
        sd->vtable_funcs.assign(sd->vtable_names.size(), nullptr);
        for (size_t i = 0; i < sd->vtable_names.size(); i++) {
            const std::string& name = sd->vtable_names[i];
            Func* own = nullptr;
            Func* decl = nullptr;
            auto mit = src->methods.find(name);
            if (mit != src->methods.end()) {
                decl = mit->second;
                if (decl->body) {
                    if (sd->is_instantiation && sd->generic_origin) own = instantiate_class_method(sd, name);
                    else own = decl;
                }
            }
            if (own) {
                if (sd->base) {
                    Func* bcheck = nullptr;
                    if (sd->base->has_vtable && i < sd->base->vtable_funcs.size() && sd->base->vtable_funcs[i]) {
                        bcheck = sd->base->vtable_funcs[i];
                    } else {
                        StructDef* btarget = nullptr;
                        bcheck = lookup_method_template(sd->base, name, &btarget);
                    }
                    if (bcheck && !virtual_signature_matches(bcheck, own)) {
                        fail(own->loc, "method '" + name + "' of class '" + sd->name + "' overrides a virtual method with an incompatible signature");
                    }
                }
                sd->vtable_funcs[i] = own;
            } else if (mit != src->methods.end()) {
                if (decl && sd->base) {
                    StructDef* btarget = nullptr;
                    Func* bdecl = lookup_method_template(sd->base, name, &btarget);
                    if (bdecl && !virtual_signature_matches(bdecl, decl)) {
                        fail(decl->loc, "method '" + name + "' of class '" + sd->name + "' overrides a virtual method with an incompatible signature");
                    }
                }
                sd->vtable_funcs[i] = nullptr;
            } else if (sd->base && sd->base->has_vtable && i < sd->base->vtable_funcs.size() && sd->base->vtable_funcs[i]) {
                sd->vtable_funcs[i] = sd->base->vtable_funcs[i];
            } else {
                sd->vtable_funcs[i] = nullptr;
            }
            if (!sd->vtable_funcs[i] && !sd->abstract_methods.count(name)) {
                fail(sd->loc, "virtual method '" + name + "' of class '" + sd->name + "' has no implementation");
            }
        }
        sd->vtable_finalized = true;
    };
    for (auto& up : prog.structs) {
        if (up->is_class && !up->is_generic && up->has_vtable) fin(up.get());
    }
    int next_id = 0;
    for (auto& up : prog.structs) {
        if (up->is_class && !up->is_generic && up->has_vtable && up->vtable_finalized && !up->is_abstract) up->vtable_id = next_id++;
    }
}

void Sema::finalize_interfaces() {
    int next_id = 0;
    for (auto& up : prog.structs) {
        StructDef* sd = up.get();
        if (!sd->is_class || sd->is_generic || sd->iface_impls.empty()) continue;
        for (auto& impl : sd->iface_impls) {
            if (!impl.iface) continue;
            impl.funcs.assign(impl.iface->interface_methods.size(), nullptr);
            for (size_t i = 0; i < impl.iface->interface_methods.size(); i++) {
                Func* im = impl.iface->interface_methods[i];
                std::string mname = im->name;
                size_t dot = mname.find('.');
                if (dot != std::string::npos) mname = mname.substr(dot + 1);
                Func* f = find_concrete_method(sd, mname);
                if (!f || !f->body) fail(sd->loc, "class '" + sd->name + "' does not implement method '" + mname + "' of interface '" + impl.iface->name + "'");
                if (!f->is_instance) fail(f->loc, "method '" + mname + "' of class '" + sd->name + "' must be an instance method to implement interface '" + impl.iface->name + "'");
                if (!virtual_signature_matches(im, f)) {
                    fail(f->loc, "method '" + mname + "' of class '" + sd->name + "' has an incompatible signature for interface '" + impl.iface->name + "'");
                }
                impl.funcs[i] = f;
            }
            impl.table_id = next_id++;
        }
    }
}

void Sema::run() {
    register_structs_and_aliases();
    collect_toplevel();
    check_globals();
    size_t nfuncs = prog.funcs.size();
    for (size_t i = 0; i < nfuncs; i++) {
        Func* f = prog.funcs[i].get();
        if (f->is_defined && !f->is_lambda) check_func(f);
    }
    finalize_vtables();
    finalize_interfaces();
    run_inline();
}
