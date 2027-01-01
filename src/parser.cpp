#include "daqn.hpp"
#include <fstream>
#include <limits.h>

Token& Parser::peek(size_t off) {
    if (pos + off >= toks.size()) return toks.back();
    return toks[pos + off];
}

Token& Parser::next() {
    Token& t = peek();
    if (pos < toks.size() - 1) pos++;
    return t;
}

bool Parser::at(TokKind k, size_t off) {
    return peek(off).kind == k;
}

bool Parser::at_ident(const char* s, size_t off) {
    Token& t = peek(off);
    return t.kind == TokKind::Ident && t.text == s;
}

bool Parser::accept(TokKind k) {
    if (at(k)) {
        next();
        return true;
    }
    return false;
}

bool Parser::accept_ident(const char* s) {
    if (at_ident(s)) {
        next();
        return true;
    }
    return false;
}

Token Parser::expect(TokKind k, const char* what) {
    if (!at(k)) {
        std::string got = peek().kind == TokKind::End ? "end of file" : "'" + peek().text + "'";
        error_here(std::string("expected ") + what + ", got " + got);
    }
    return next();
}

void Parser::expect_ident(const char* what) {
    if (!at(TokKind::Ident)) {
        std::string got = peek().kind == TokKind::End ? "end of file" : "'" + peek().text + "'";
        error_here(std::string("expected ") + what + ", got " + got);
    }
    next();
}

[[noreturn]] void Parser::error_here(const std::string& msg) {
    fail(peek().loc, msg);
}

std::string Parser::resolve_import_path(const std::string& spec, SourceLoc loc) {
    auto exists = [](const std::string& p) {
        std::ifstream f(p);
        return f.good();
    };
    if (!spec.empty() && spec[0] == '/') {
        if (exists(spec)) return spec;
        fail(loc, "cannot find imported file '" + spec + "'");
    }
    std::vector<std::string> candidates;
    if (loc.file >= 0 && loc.file < (int)g_files.size()) {
        const std::string& from = g_files[loc.file].path;
        size_t slash = from.find_last_of('/');
        std::string dir = slash == std::string::npos ? "." : from.substr(0, slash);
        candidates.push_back(dir + "/" + spec);
    }
    for (const auto& d : g_include_dirs) candidates.push_back(d + "/" + spec);
    candidates.push_back(spec);
    for (const auto& c : candidates) {
        if (exists(c)) return c;
    }
    fail(loc, "cannot find imported file '" + spec + "'");
}

void Parser::parse_file(const std::string& path, SourceLoc from) {
    bool ok = false;
    std::string text = read_text_file(path, &ok);
    if (!ok) fail(from, "cannot read file '" + path + "'");
    char resolved[PATH_MAX];
    std::string canonical = path;
    if (realpath(path.c_str(), resolved)) canonical = resolved;
    if (imported.count(canonical)) return;
    imported.insert(canonical);
    int idx = (int)g_files.size();
    g_files.push_back({canonical, text});
    Lexer lx(idx, g_files[idx].text);
    std::vector<Token> new_toks = lx.run();
    std::vector<Token> saved_toks = std::move(toks);
    size_t saved_pos = pos;
    toks = std::move(new_toks);
    pos = 0;
    while (!at(TokKind::End)) parse_item();
    toks = std::move(saved_toks);
    pos = saved_pos;
}

bool Parser::accept_gt() {
    if (pending_gt) {
        pending_gt = false;
        next();
        return true;
    }
    if (at(TokKind::Gt)) {
        next();
        return true;
    }
    if (at(TokKind::Shr)) {
        pending_gt = true;
        return true;
    }
    return false;
}

std::vector<TypeNode*> Parser::parse_type_arg_list() {
    expect(TokKind::Lt, "'<' before type arguments");
    std::vector<TypeNode*> args;
    if (at(TokKind::Gt) || at(TokKind::Shr)) {
        fail(peek().loc, "expected at least one type argument");
    }
    for (;;) {
        args.push_back(parse_type());
        if (accept(TokKind::Comma)) continue;
        break;
    }
    if (!accept_gt()) {
        fail(peek().loc, "expected '>' after type arguments");
    }
    return args;
}

void Parser::parse_import(SourceLoc loc) {
    Token spec = expect(TokKind::StrLit, "import path string");
    expect(TokKind::Semi, "';' after import");
    std::string path = resolve_import_path(spec.text, spec.loc);
    parse_file(path, loc);
}

void Parser::parse_struct(Token name, SourceLoc loc, bool packed, std::vector<std::string> type_params) {
    auto sd = std::make_unique<StructDef>();
    sd->name = name.text;
    sd->loc = name.loc;
    sd->packed = packed;
    sd->type_params = type_params;
    sd->is_generic = !type_params.empty();
    expect(TokKind::LBrace, "'{' to open struct body");
    while (!at(TokKind::RBrace)) {
        if (at(TokKind::End)) error_here("unterminated struct definition");
        Token fname = expect(TokKind::Ident, "field name");
        expect(TokKind::Colon, "':' after field name");
        Field f;
        f.name = fname.text;
        f.loc = fname.loc;
        f.type_node = parse_type();
        if (accept(TokKind::Eq)) f.default_expr = parse_expr();
        sd->fields.push_back(f);
        if (accept(TokKind::Comma) || accept(TokKind::Semi)) continue;
        if (at(TokKind::RBrace)) break;
        error_here("expected ',' or ';' after struct field");
    }
    expect(TokKind::RBrace, "'}' to close struct body");
    expect(TokKind::Semi, "';' after struct definition");
    if (prog.struct_map.count(sd->name) || prog.generic_struct_map.count(sd->name) || prog.alias_map.count(sd->name) || prog.generic_alias_map.count(sd->name) || prog.enum_map.count(sd->name)) fail(name.loc, "duplicate type name '" + sd->name + "'");
    if (sd->is_generic) prog.generic_struct_map[sd->name] = sd.get();
    else prog.struct_map[sd->name] = sd.get();
    Item it;
    it.kind = ItemKind::Struct;
    it.sdef = sd.get();
    it.loc = loc;
    prog.structs.push_back(std::move(sd));
    prog.items.push_back(it);
}

void Parser::parse_alias(Token name, SourceLoc loc) {
    TypeNode* tn = parse_type();
    expect(TokKind::Semi, "';' after type alias");
    if (prog.alias_map.count(name.text) || prog.struct_map.count(name.text) || prog.generic_struct_map.count(name.text) || prog.generic_alias_map.count(name.text) || prog.enum_map.count(name.text)) {
        fail(name.loc, "duplicate type name '" + name.text + "'");
    }
    prog.alias_map[name.text] = tn;
    Item it;
    it.kind = ItemKind::Alias;
    it.alias_name = name.text;
    it.alias_tn = tn;
    it.loc = loc;
    prog.items.push_back(it);
}

void Parser::parse_generic_alias(Token name, SourceLoc loc, std::vector<std::string> type_params) {
    TypeNode* tn = parse_type();
    expect(TokKind::Semi, "';' after type alias");
    if (prog.alias_map.count(name.text) || prog.struct_map.count(name.text) || prog.generic_struct_map.count(name.text) ||
        prog.generic_alias_map.count(name.text) || prog.enum_map.count(name.text)) {
        fail(name.loc, "duplicate type name '" + name.text + "'");
    }
    GenericAlias ga;
    ga.name = name.text;
    ga.loc = loc;
    ga.type_params = type_params;
    ga.tn = tn;
    prog.generic_alias_map[name.text] = ga;
}

void Parser::parse_global(SourceLoc loc, bool is_const, Expr* align_expr) {
    if (align_expr && is_const) fail(loc, "'aligned' is only allowed on variables, not on constants");
    bool mut = false;
    if (!is_const) mut = accept_ident("mut");
    Token name = expect(TokKind::Ident, "name");
    bool has_type = accept(TokKind::Colon);
    TypeNode* tn = nullptr;
    if (has_type) tn = parse_type();
    else if (is_const) fail(name.loc, "constant requires a type annotation");
    expect(TokKind::Eq, "'=' in declaration");
    Expr* init = parse_expr();
    expect(TokKind::Semi, "';' after declaration");
    auto v = std::make_unique<Var>();
    v->name = name.text;
    v->loc = name.loc;
    v->mutable_ = mut;
    v->is_global = true;
    v->is_const = is_const;
    v->init = init;
    v->type_node = tn;
    v->label = name.text;
    v->align_expr = align_expr;
    Var* ptr = v.get();
    prog.vars.push_back(std::move(v));
    Item it;
    it.kind = is_const ? ItemKind::Const : ItemKind::Global;
    it.var = ptr;
    it.loc = loc;
    prog.items.push_back(it);
    if (prog.global_map.count(ptr->name)) fail(name.loc, "duplicate global name '" + ptr->name + "'");
    prog.global_map[ptr->name] = ptr;
}

void Parser::parse_extern_var(SourceLoc loc) {
    bool mut = accept_ident("mut");
    Token name = expect(TokKind::Ident, "external variable name");
    expect(TokKind::Colon, "':' after external variable name");
    TypeNode* tn = parse_type();
    expect(TokKind::Semi, "';' after extern variable declaration");
    auto v = std::make_unique<Var>();
    v->name = name.text;
    v->loc = name.loc;
    v->mutable_ = mut;
    v->is_global = true;
    v->is_extern = true;
    v->type_node = tn;
    v->label = name.text;
    Var* ptr = v.get();
    prog.vars.push_back(std::move(v));
    Item it;
    it.kind = ItemKind::Global;
    it.var = ptr;
    it.loc = loc;
    prog.items.push_back(it);
    if (prog.global_map.count(ptr->name)) fail(name.loc, "duplicate global name '" + ptr->name + "'");
    prog.global_map[ptr->name] = ptr;
}

void Parser::parse_func(SourceLoc loc, bool is_extern, bool naked, bool no_inline) {
    Token name = expect(TokKind::Ident, "function name");
    auto f = std::make_unique<Func>();
    f->name = name.text;
    f->loc = name.loc;
    f->is_extern = is_extern;
    f->naked = naked;
    f->no_inline = no_inline;
    if (naked && !is_extern) f->is_defined = true;
    if (accept(TokKind::Lt)) {
        for (;;) {
            Token tp = expect(TokKind::Ident, "type parameter name");
            for (const auto& existing : f->type_params) {
                if (existing == tp.text) fail(tp.loc, "duplicate type parameter '" + tp.text + "'");
            }
            f->type_params.push_back(tp.text);
            if (!accept(TokKind::Comma)) break;
        }
        expect(TokKind::Gt, "'>' to close type parameter list");
        if (is_extern) fail(name.loc, "extern functions cannot be generic");
        if (naked) fail(name.loc, "naked functions cannot be generic");
        if (f->type_params.empty()) fail(name.loc, "empty type parameter list");
        f->is_generic = true;
    }
    expect(TokKind::LParen, "'(' after function name");
    if (!at(TokKind::RParen)) {
        for (;;) {
            if ((at(TokKind::DotDot) && at(TokKind::Dot, 1)) ||
                (at(TokKind::Dot) && at(TokKind::Dot, 1) && at(TokKind::Dot, 2))) {
                next();
                next();
                if (at(TokKind::Dot)) next();
                if (!f->is_extern) fail(name.loc, "only extern functions may be variadic");
                f->variadic = true;
                break;
            }
            Token pname = expect(TokKind::Ident, "parameter name");
            expect(TokKind::Colon, "':' after parameter name");
            Param p;
            p.name = pname.text;
            p.loc = pname.loc;
            p.type_node = parse_type();
            if (accept(TokKind::Eq)) p.default_expr = parse_expr();
            f->params.push_back(p);
            if (!accept(TokKind::Comma)) break;
            if (at(TokKind::RParen)) break;
        }
    }
    expect(TokKind::RParen, "')' after parameter list");
    if (accept(TokKind::Arrow)) {
        f->ret_tn = parse_type();
    }
    if (is_extern) {
        for (const auto& p : f->params) {
            if (p.default_expr) fail(p.loc, "extern functions cannot have default parameter values");
        }
        if (f->variadic) {
            for (const auto& p : f->params) {
                if (p.default_expr) fail(p.loc, "variadic functions cannot have default parameter values");
            }
        }
        expect(TokKind::Semi, "';' after extern declaration");
    } else {
        f->is_defined = true;
        f->body = parse_block();
    }
    Func* fp = f.get();
    prog.funcs.push_back(std::move(f));
    Item it;
    it.kind = ItemKind::Func;
    it.func = fp;
    it.loc = loc;
    prog.items.push_back(it);
}

void Parser::parse_class(SourceLoc loc) {
    Token name = expect(TokKind::Ident, "class name");
    std::vector<std::string> type_params;
    if (at(TokKind::Lt)) {
        next();
        for (;;) {
            Token p = expect(TokKind::Ident, "type parameter name");
            for (const auto& prev : type_params) {
                if (prev == p.text) fail(p.loc, "duplicate type parameter '" + p.text + "'");
            }
            type_params.push_back(p.text);
            if (accept(TokKind::Comma)) continue;
            break;
        }
        if (!accept_gt()) fail(peek().loc, "expected '>' after type parameters");
    }
    auto sd = std::make_unique<StructDef>();
    sd->name = name.text;
    sd->loc = name.loc;
    sd->is_class = true;
    sd->type_params = type_params;
    sd->is_generic = !type_params.empty();
    if (accept(TokKind::Colon)) {
        sd->base_tn = parse_type();
        while (accept(TokKind::Comma)) sd->iface_tns.push_back(parse_type());
    }
    expect(TokKind::LBrace, "'{' to open class body");
    auto method_mods_ahead = [&]() {
        size_t i = pos;
        while (i < toks.size() && toks[i].kind == TokKind::Ident && (toks[i].text == "virtual" || toks[i].text == "override")) i++;
        return i < toks.size() && toks[i].kind == TokKind::Ident && toks[i].text == "fn";
    };
    while (!at(TokKind::RBrace)) {
        if (at(TokKind::End)) error_here("unterminated class definition");
        bool mvirt = false;
        bool mover = false;
        if (method_mods_ahead()) {
            while (at_ident("virtual") || at_ident("override")) {
                if (accept_ident("virtual")) mvirt = true;
                else if (accept_ident("override")) mover = true;
            }
        }
        if (accept_ident("fn")) {
            Token mname = expect(TokKind::Ident, "method name");
            for (const auto& f : sd->fields) {
                if (f.name == mname.text) fail(mname.loc, "class '" + sd->name + "' already has a field named '" + mname.text + "'");
            }
            if (sd->methods.count(mname.text)) fail(mname.loc, "class '" + sd->name + "' already has a method named '" + mname.text + "'");
            auto f = std::make_unique<Func>();
            f->name = sd->name + "." + mname.text;
            f->loc = mname.loc;
            f->is_defined = true;
            f->owner = sd.get();
            f->is_method = true;
            f->is_virtual = mvirt;
            f->is_override = mover;
            if (mvirt) sd->declares_virtual = true;
            if (mover) sd->declares_override = true;
            if (at(TokKind::Lt)) {
                next();
                for (;;) {
                    Token tp = expect(TokKind::Ident, "method type parameter name");
                    for (const auto& existing : f->type_params) {
                        if (existing == tp.text) fail(tp.loc, "duplicate type parameter '" + tp.text + "'");
                    }
                    f->type_params.push_back(tp.text);
                    if (accept(TokKind::Comma)) continue;
                    break;
                }
                if (!accept_gt()) fail(peek().loc, "expected '>' after method type parameters");
                if (f->type_params.empty()) fail(mname.loc, "empty type parameter list");
                f->is_generic = true;
            }
            if ((mvirt || mover) && f->is_generic) fail(mname.loc, "virtual and override methods cannot be generic");
            f->naked = accept_ident("naked");
            expect(TokKind::LParen, "'(' after method name");
            if (!at(TokKind::RParen)) {
                for (;;) {
                    Token pname = expect(TokKind::Ident, "parameter name");
                    Param p;
                    p.name = pname.text;
                    p.loc = pname.loc;
                    if (p.name == "self") {
                        if (!f->params.empty()) fail(pname.loc, "'self' must be the first parameter");
                        if (!f->is_method) fail(pname.loc, "'self' is only allowed in class methods");
                        if (at(TokKind::Colon)) fail(pname.loc, "'self' has the implicit type *" + sd->name + "; no type annotation is allowed");
                        f->is_instance = true;
                        p.type_node = nullptr;
                    } else {
                        expect(TokKind::Colon, "':' after parameter name");
                        p.type_node = parse_type();
                        if (accept(TokKind::Eq)) p.default_expr = parse_expr();
                    }
                    if (p.name == "self" && p.default_expr) fail(pname.loc, "'self' cannot have a default value");
                    f->params.push_back(p);
                    if (!accept(TokKind::Comma)) break;
                    if (at(TokKind::RParen)) break;
                }
            }
            expect(TokKind::RParen, "')' after parameter list");
            if (accept_ident("const")) {
                if (!f->is_instance) fail(mname.loc, "'const' qualifier is only allowed on instance methods");
                f->is_const_method = true;
            }
            if ((mvirt || mover) && !f->is_instance) fail(mname.loc, "'virtual' and 'override' are only allowed on instance methods");
            if (accept(TokKind::Arrow)) f->ret_tn = parse_type();
            if (accept(TokKind::Semi)) {
                if (!f->is_virtual) fail(mname.loc, "method without body must be declared 'virtual'");
                if (sd->is_generic) fail(mname.loc, "abstract methods are not supported in generic classes");
                f->is_defined = false;
                f->body = nullptr;
            } else {
                f->body = parse_block();
            }
            Func* fp = f.get();
            sd->methods[mname.text] = fp;
            prog.funcs.push_back(std::move(f));
            Item it;
            it.kind = ItemKind::Func;
            it.func = fp;
            it.loc = mname.loc;
            prog.items.push_back(it);
            continue;
        }
        Token fname = expect(TokKind::Ident, "field or method name");
        if (sd->methods.count(fname.text)) fail(fname.loc, "class '" + sd->name + "' already has a method named '" + fname.text + "'");
        for (const auto& f : sd->fields) {
            if (f.name == fname.text) fail(fname.loc, "duplicate field '" + fname.text + "' in class '" + sd->name + "'");
        }
        expect(TokKind::Colon, "':' after field name");
        Field f;
        f.name = fname.text;
        f.loc = fname.loc;
        f.type_node = parse_type();
        if (accept(TokKind::Eq)) f.default_expr = parse_expr();
        sd->fields.push_back(f);
        if (accept(TokKind::Comma) || accept(TokKind::Semi)) continue;
        if (at(TokKind::RBrace)) break;
        error_here("expected ',' or ';' after class field");
    }
    expect(TokKind::RBrace, "'}' to close class body");
    accept(TokKind::Semi);
    if (prog.struct_map.count(sd->name) || prog.generic_struct_map.count(sd->name) || prog.alias_map.count(sd->name) || prog.generic_alias_map.count(sd->name) || prog.enum_map.count(sd->name)) fail(name.loc, "duplicate type name '" + sd->name + "'");
    if (sd->is_generic) prog.generic_struct_map[sd->name] = sd.get();
    else prog.struct_map[sd->name] = sd.get();
    Item it;
    it.kind = ItemKind::Struct;
    it.sdef = sd.get();
    it.loc = loc;
    prog.structs.push_back(std::move(sd));
    prog.items.push_back(it);
}

void Parser::parse_interface(SourceLoc loc) {
    Token name = expect(TokKind::Ident, "interface name");
    if (at(TokKind::Lt)) fail(peek().loc, "interfaces cannot be generic");
    auto sd = std::make_unique<StructDef>();
    sd->name = name.text;
    sd->loc = name.loc;
    sd->is_interface = true;
    if (accept(TokKind::Colon)) {
        sd->base_tn = parse_type();
        while (accept(TokKind::Comma)) sd->iface_tns.push_back(parse_type());
    }
    expect(TokKind::LBrace, "'{' to open interface body");
    while (!at(TokKind::RBrace)) {
        if (at(TokKind::End)) error_here("unterminated interface definition");
        if (!accept_ident("fn")) error_here("expected method declaration in interface");
        Token mname = expect(TokKind::Ident, "method name");
        if (sd->methods.count(mname.text)) fail(mname.loc, "interface '" + sd->name + "' already has a method named '" + mname.text + "'");
        auto f = std::make_unique<Func>();
        f->name = sd->name + "." + mname.text;
        f->loc = mname.loc;
        f->is_defined = false;
        f->owner = sd.get();
        f->is_method = true;
        expect(TokKind::LParen, "'(' after method name");
        if (!at(TokKind::RParen)) {
            Token pname = expect(TokKind::Ident, "parameter name");
            if (pname.text != "self") fail(pname.loc, "interface method must start with parameter 'self'");
            if (at(TokKind::Colon)) fail(pname.loc, "'self' has the implicit type *" + sd->name + "; no type annotation is allowed");
            Param p;
            p.name = pname.text;
            p.loc = pname.loc;
            f->is_instance = true;
            f->params.push_back(p);
            while (accept(TokKind::Comma)) {
                if (at(TokKind::RParen)) break;
                Token pn = expect(TokKind::Ident, "parameter name");
                if (pn.text == "self") fail(pn.loc, "'self' must be the first parameter");
                expect(TokKind::Colon, "':' after parameter name");
                Param q;
                q.name = pn.text;
                q.loc = pn.loc;
                q.type_node = parse_type();
                if (accept(TokKind::Eq)) q.default_expr = parse_expr();
                for (const auto& ex : f->params) {
                    if (ex.name == q.name) fail(pn.loc, "duplicate parameter '" + q.name + "'");
                }
                f->params.push_back(q);
            }
        }
        if (!f->is_instance) fail(mname.loc, "interface method '" + mname.text + "' must have 'self' as its first parameter");
        expect(TokKind::RParen, "')' after parameter list");
        if (accept_ident("const")) f->is_const_method = true;
        if (accept(TokKind::Arrow)) f->ret_tn = parse_type();
        expect(TokKind::Semi, "';' after interface method declaration");
        Func* fp = f.get();
        sd->methods[mname.text] = fp;
        sd->interface_methods.push_back(fp);
        prog.funcs.push_back(std::move(f));
        Item it;
        it.kind = ItemKind::Func;
        it.func = fp;
        it.loc = mname.loc;
        prog.items.push_back(it);
    }
    expect(TokKind::RBrace, "'}' to close interface body");
    accept(TokKind::Semi);
    if (prog.struct_map.count(sd->name) || prog.generic_struct_map.count(sd->name) || prog.alias_map.count(sd->name) || prog.generic_alias_map.count(sd->name) || prog.enum_map.count(sd->name)) fail(name.loc, "duplicate type name '" + sd->name + "'");
    prog.struct_map[sd->name] = sd.get();
    Item it;
    it.kind = ItemKind::Struct;
    it.sdef = sd.get();
    it.loc = loc;
    prog.structs.push_back(std::move(sd));
    prog.items.push_back(it);
}

void Parser::parse_enum(SourceLoc loc) {
    Token name = expect(TokKind::Ident, "enum name");
    auto ed = std::make_unique<EnumDef>();
    ed->name = name.text;
    ed->loc = name.loc;
    if (at(TokKind::Lt)) {
        next();
        for (;;) {
            Token tp = expect(TokKind::Ident, "type parameter name");
            for (const auto& existing : ed->type_params) {
                if (existing == tp.text) fail(tp.loc, "duplicate type parameter '" + tp.text + "'");
            }
            ed->type_params.push_back(tp.text);
            if (accept(TokKind::Comma)) continue;
            break;
        }
        if (!accept_gt()) fail(peek().loc, "expected '>' after type parameters");
        if (ed->type_params.empty()) fail(name.loc, "empty type parameter list");
        ed->is_generic = true;
    }
    if (accept(TokKind::Colon)) ed->type_node = parse_type();
    expect(TokKind::LBrace, "'{' to open enum body");
    std::unordered_set<std::string> seen;
    bool any_parens = false;
    while (!at(TokKind::RBrace)) {
        if (at(TokKind::End)) error_here("unterminated enum definition");
        Token iname = expect(TokKind::Ident, "enum member name");
        if (seen.count(iname.text)) fail(iname.loc, "duplicate enum member '" + iname.text + "'");
        seen.insert(iname.text);
        EnumDef::Item item;
        item.name = iname.text;
        item.loc = iname.loc;
        if (accept(TokKind::LParen)) {
            item.has_parens = true;
            any_parens = true;
            if (!at(TokKind::RParen)) {
                for (;;) {
                    item.field_tns.push_back(parse_type());
                    if (accept(TokKind::Comma)) continue;
                    break;
                }
            }
            expect(TokKind::RParen, "')' after variant payload types");
        }
        if (accept(TokKind::Eq)) {
            item.expr = parse_expr();
            item.has_value = true;
        }
        ed->items.push_back(item);
        if (accept(TokKind::Comma)) continue;
        if (at(TokKind::RBrace)) break;
        error_here("expected ',' or '}' in enum definition");
    }
    expect(TokKind::RBrace, "'}' to close enum body");
    accept(TokKind::Semi);
    if (ed->items.empty()) fail(name.loc, "enum '" + name.text + "' must have at least one member");
    ed->is_tagged = ed->is_generic || any_parens;
    if (ed->is_tagged) {
        if (ed->type_node) fail(name.loc, "tagged enum '" + ed->name + "' cannot have an integer underlying type");
        for (auto& item : ed->items) {
            if (item.has_value) fail(item.loc, "tagged enum variant '" + item.name + "' cannot have an explicit value");
        }
    } else if (ed->is_generic) {
        fail(name.loc, "generic enum '" + ed->name + "' must be tagged");
    }
    if (prog.struct_map.count(ed->name) || prog.generic_struct_map.count(ed->name) || prog.alias_map.count(ed->name) || prog.generic_alias_map.count(ed->name) || prog.enum_map.count(ed->name)) {
        fail(name.loc, "duplicate type name '" + ed->name + "'");
    }
    prog.enum_map[ed->name] = ed.get();
    Item it;
    it.kind = ItemKind::Enum;
    it.edef = ed.get();
    it.loc = loc;
    prog.enums.push_back(std::move(ed));
    prog.items.push_back(it);
}

TypeNode* Parser::parse_type() {
    SourceLoc loc = peek().loc;
    if ((at_ident("fn") || at_ident("closure")) && at(TokKind::LParen, 1)) {
        bool is_closure = at_ident("closure");
        next();
        next();
        TypeNode* tn = prog.new_tn(is_closure ? TypeNode::Kind::Closure : TypeNode::Kind::Func, loc);
        if (!at(TokKind::RParen)) {
            for (;;) {
                tn->params.push_back(parse_type());
                if (!accept(TokKind::Comma)) break;
                if (at(TokKind::RParen)) break;
            }
        }
        expect(TokKind::RParen, is_closure ? "')' in closure type" : "')' in function type");
        if (accept(TokKind::Arrow)) tn->ret = parse_type();
        return tn;
    }
    if (accept(TokKind::Star)) {
        TypeNode* tn = prog.new_tn(TypeNode::Kind::Ptr, loc);
        tn->base = parse_type();
        return tn;
    }
    if (accept(TokKind::LBracket)) {
        if (at(TokKind::RBracket)) {
            next();
            TypeNode* tn = prog.new_tn(TypeNode::Kind::Slice, loc);
            tn->base = parse_type();
            return tn;
        }
        TypeNode* tn = prog.new_tn(TypeNode::Kind::Array, loc);
        tn->base = parse_type();
        expect(TokKind::Semi, "';' in array type");
        tn->size_expr = parse_expr();
        expect(TokKind::RBracket, "']' in array type");
        return tn;
    }
    Token name = expect(TokKind::Ident, "type name");
    TypeNode* tn = prog.new_tn(TypeNode::Kind::Named, name.loc);
    tn->name = name.text;
    if (at(TokKind::Lt)) {
        size_t save = pos;
        bool saved_pending = pending_gt;
        try {
            tn->type_args = parse_type_arg_list();
        } catch (const CompileError&) {
            tn->type_args.clear();
            pos = save;
            pending_gt = saved_pending;
        }
    }
    return tn;
}

Stmt* Parser::parse_block() {
    SourceLoc loc = peek().loc;
    expect(TokKind::LBrace, "'{'");
    Stmt* s = prog.new_stmt(StmtKind::Block, loc);
    while (!at(TokKind::RBrace)) {
        if (at(TokKind::End)) error_here("unterminated block");
        s->stmts.push_back(parse_stmt());
    }
    expect(TokKind::RBrace, "'}'");
    return s;
}

Stmt* Parser::parse_if() {
    SourceLoc loc = peek().loc;
    next();
    Stmt* s = prog.new_stmt(StmtKind::If, loc);
    s->expr = parse_expr();
    s->then_s = parse_block();
    if (at_ident("else")) {
        next();
        if (at_ident("if")) s->else_s = parse_if();
        else s->else_s = parse_block();
    }
    return s;
}

Stmt* Parser::parse_while() {
    SourceLoc loc = peek().loc;
    next();
    Stmt* s = prog.new_stmt(StmtKind::While, loc);
    s->expr = parse_expr();
    s->body = parse_block();
    return s;
}

Stmt* Parser::parse_for() {
    SourceLoc loc = peek().loc;
    next();
    Stmt* s = prog.new_stmt(StmtKind::For, loc);
    Token name = expect(TokKind::Ident, "loop variable name");
    s->name = name.text;
    if (!accept_ident("in")) error_here("expected 'in' in for loop");
    s->expr = parse_expr();
    if (accept(TokKind::DotDot)) {
        s->expr2 = parse_expr();
    } else {
        s->foreach = true;
    }
    s->body = parse_block();
    return s;
}

Stmt* Parser::parse_let(bool is_const) {
    SourceLoc loc = peek().loc;
    next();
    bool mut = false;
    if (!is_const) mut = accept_ident("mut");
    Token name = expect(TokKind::Ident, "variable name");
    Stmt* s = prog.new_stmt(is_const ? StmtKind::Const : StmtKind::Let, loc);
    s->name = name.text;
    s->mutable_ = mut;
    if (accept(TokKind::Colon)) s->type_node = parse_type();
    if (is_const && !s->type_node) fail(name.loc, "constant requires a type annotation");
    expect(TokKind::Eq, "'=' in declaration");
    s->expr = parse_expr();
    expect(TokKind::Semi, "';' after declaration");
    return s;
}

Stmt* Parser::parse_stmt() {
    SourceLoc loc = peek().loc;
    if (at(TokKind::LBrace)) return parse_block();
    if (at_ident("reg")) {
        next();
        expect(TokKind::LParen, "'(' after reg");
        Token rname = expect(TokKind::Ident, "register name");
        expect(TokKind::RParen, "')' after register name");
        if (!at_ident("let")) error_here("expected 'let' after reg(...)");
        Stmt* s = parse_let(false);
        s->pinned_reg = rname.text;
        return s;
    }
    if (at_ident("let")) return parse_let(false);
    if (at_ident("const")) return parse_let(true);
    if (at_ident("static_assert")) {
        next();
        expect(TokKind::LParen, "'(' after static_assert");
        Stmt* s = prog.new_stmt(StmtKind::StaticAssert, loc);
        s->expr = parse_expr();
        if (accept(TokKind::Comma)) {
            Token m = expect(TokKind::StrLit, "static_assert message string");
            s->name = m.text;
        }
        expect(TokKind::RParen, "')' after static_assert");
        expect(TokKind::Semi, "';' after static_assert");
        return s;
    }
    if (at_ident("if")) return parse_if();
    if (at_ident("while")) return parse_while();
    if (at_ident("for")) return parse_for();
    if (at_ident("loop")) {
        next();
        Stmt* s = prog.new_stmt(StmtKind::Loop, loc);
        s->body = parse_block();
        return s;
    }
    if (at_ident("break")) {
        next();
        expect(TokKind::Semi, "';' after break");
        return prog.new_stmt(StmtKind::Break, loc);
    }
    if (at_ident("continue")) {
        next();
        expect(TokKind::Semi, "';' after continue");
        return prog.new_stmt(StmtKind::Continue, loc);
    }
    if (at_ident("defer")) {
        next();
        Stmt* s = prog.new_stmt(StmtKind::Defer, loc);
        s->expr = parse_expr();
        expect(TokKind::Semi, "';' after defer");
        return s;
    }
    if (at_ident("match")) {
        next();
        Stmt* s = prog.new_stmt(StmtKind::Match, loc);
        s->expr = parse_expr();
        expect(TokKind::LBrace, "'{' after match expression");
        bool saw_else = false;
        while (!at(TokKind::RBrace)) {
            if (at(TokKind::End)) error_here("unterminated match");
            if (saw_else) error_here("'else' arm must be the last arm of match");
            if (accept_ident("else")) {
                expect(TokKind::FatArrow, "'=>' after else");
                s->else_body = parse_block();
                saw_else = true;
                continue;
            }
            std::vector<Expr*> pats;
            std::vector<std::pair<Expr*, Expr*>> rngs;
            for (;;) {
                Expr* p = parse_expr();
                if (accept(TokKind::DotDot)) {
                    Expr* hi = parse_expr();
                    rngs.push_back({p, hi});
                } else {
                    pats.push_back(p);
                }
                if (!accept(TokKind::Comma)) break;
                if (at(TokKind::FatArrow)) break;
            }
            expect(TokKind::FatArrow, "'=>' after match pattern");
            Stmt* body = parse_block();
            s->patterns.push_back(pats);
            s->ranges.push_back(rngs);
            s->bodies.push_back(body);
        }
        expect(TokKind::RBrace, "'}' to close match");
        accept(TokKind::Semi);
        return s;
    }
    if (at_ident("asm") || at_ident("asm16") || at_ident("asm32")) {
        int bits = at_ident("asm16") ? 16 : (at_ident("asm32") ? 32 : 0);
        next();
        expect(TokKind::LParen, "'(' after asm");
        std::string text;
        if (!at(TokKind::RParen)) {
            for (;;) {
                Token part = expect(TokKind::StrLit, "asm instruction string");
                if (!text.empty()) text += "\n";
                text += part.text;
                if (accept(TokKind::Comma)) continue;
                break;
            }
        }
        expect(TokKind::RParen, "')' after asm");
        expect(TokKind::Semi, "';' after asm statement");
        Stmt* s = prog.new_stmt(StmtKind::Asm, loc);
        s->name = text;
        s->asm_bits = bits;
        return s;
    }
    if (at_ident("return")) {
        next();
        Stmt* s = prog.new_stmt(StmtKind::Return, loc);
        if (!at(TokKind::Semi)) s->expr = parse_expr();
        expect(TokKind::Semi, "';' after return");
        return s;
    }
    Stmt* s = prog.new_stmt(StmtKind::ExprStmt, loc);
    s->expr = parse_expr();
    expect(TokKind::Semi, "';' after expression");
    return s;
}

static bool is_assign_tok(TokKind k) {
    switch (k) {
        case TokKind::Eq:
        case TokKind::PlusEq:
        case TokKind::MinusEq:
        case TokKind::StarEq:
        case TokKind::SlashEq:
        case TokKind::PercentEq:
        case TokKind::AmpEq:
        case TokKind::PipeEq:
        case TokKind::CaretEq:
        case TokKind::ShlEq:
        case TokKind::ShrEq:
            return true;
        default:
            return false;
    }
}

static AssignOp assign_op_from_tok(TokKind k) {
    switch (k) {
        case TokKind::Eq: return AssignOp::Assign;
        case TokKind::PlusEq: return AssignOp::Add;
        case TokKind::MinusEq: return AssignOp::Sub;
        case TokKind::StarEq: return AssignOp::Mul;
        case TokKind::SlashEq: return AssignOp::Div;
        case TokKind::PercentEq: return AssignOp::Mod;
        case TokKind::AmpEq: return AssignOp::BitAnd;
        case TokKind::PipeEq: return AssignOp::BitOr;
        case TokKind::CaretEq: return AssignOp::BitXor;
        case TokKind::ShlEq: return AssignOp::Shl;
        case TokKind::ShrEq: return AssignOp::Shr;
        default: return AssignOp::Assign;
    }
}

Expr* Parser::parse_expr() {
    return parse_assign();
}

Expr* Parser::parse_assign() {
    Expr* lhs = parse_or();
    if (is_assign_tok(peek().kind)) {
        Token op = next();
        Expr* rhs = parse_assign();
        Expr* e = prog.new_expr(ExprKind::Assign, op.loc);
        e->lhs = lhs;
        e->rhs = rhs;
        e->aop = assign_op_from_tok(op.kind);
        return e;
    }
    return lhs;
}

Expr* Parser::parse_or() {
    Expr* e = parse_and();
    while (at(TokKind::OrOr)) {
        Token op = next();
        Expr* n = prog.new_expr(ExprKind::Binary, op.loc);
        n->bop = BinOp::LOr;
        n->lhs = e;
        n->rhs = parse_and();
        e = n;
    }
    return e;
}

Expr* Parser::parse_and() {
    Expr* e = parse_bitor();
    while (at(TokKind::AndAnd)) {
        Token op = next();
        Expr* n = prog.new_expr(ExprKind::Binary, op.loc);
        n->bop = BinOp::LAnd;
        n->lhs = e;
        n->rhs = parse_bitor();
        e = n;
    }
    return e;
}

Expr* Parser::parse_bitor() {
    Expr* e = parse_bitxor();
    while (at(TokKind::Pipe)) {
        Token op = next();
        Expr* n = prog.new_expr(ExprKind::Binary, op.loc);
        n->bop = BinOp::BitOr;
        n->lhs = e;
        n->rhs = parse_bitxor();
        e = n;
    }
    return e;
}

Expr* Parser::parse_bitxor() {
    Expr* e = parse_bitand();
    while (at(TokKind::Caret)) {
        Token op = next();
        Expr* n = prog.new_expr(ExprKind::Binary, op.loc);
        n->bop = BinOp::BitXor;
        n->lhs = e;
        n->rhs = parse_bitand();
        e = n;
    }
    return e;
}

Expr* Parser::parse_bitand() {
    Expr* e = parse_equality();
    while (at(TokKind::Amp)) {
        Token op = next();
        Expr* n = prog.new_expr(ExprKind::Binary, op.loc);
        n->bop = BinOp::BitAnd;
        n->lhs = e;
        n->rhs = parse_equality();
        e = n;
    }
    return e;
}

static BinOp binop_from_cmp(TokKind k) {
    switch (k) {
        case TokKind::EqEq: return BinOp::Eq;
        case TokKind::Ne: return BinOp::Ne;
        case TokKind::Lt: return BinOp::Lt;
        case TokKind::Le: return BinOp::Le;
        case TokKind::Gt: return BinOp::Gt;
        case TokKind::Ge: return BinOp::Ge;
        default: return BinOp::Eq;
    }
}

Expr* Parser::parse_equality() {
    Expr* e = parse_relational();
    while (at(TokKind::EqEq) || at(TokKind::Ne)) {
        Token op = next();
        Expr* n = prog.new_expr(ExprKind::Binary, op.loc);
        n->bop = binop_from_cmp(op.kind);
        n->lhs = e;
        n->rhs = parse_relational();
        e = n;
    }
    return e;
}

Expr* Parser::parse_relational() {
    Expr* e = parse_shift();
    while (at(TokKind::Lt) || at(TokKind::Le) || at(TokKind::Gt) || at(TokKind::Ge)) {
        Token op = next();
        Expr* n = prog.new_expr(ExprKind::Binary, op.loc);
        n->bop = binop_from_cmp(op.kind);
        n->lhs = e;
        n->rhs = parse_shift();
        e = n;
    }
    return e;
}

Expr* Parser::parse_shift() {
    Expr* e = parse_additive();
    while (at(TokKind::Shl) || at(TokKind::Shr)) {
        Token op = next();
        Expr* n = prog.new_expr(ExprKind::Binary, op.loc);
        n->bop = op.kind == TokKind::Shl ? BinOp::Shl : BinOp::Shr;
        n->lhs = e;
        n->rhs = parse_additive();
        e = n;
    }
    return e;
}

Expr* Parser::parse_additive() {
    Expr* e = parse_multiplicative();
    while (at(TokKind::Plus) || at(TokKind::Minus)) {
        Token op = next();
        Expr* n = prog.new_expr(ExprKind::Binary, op.loc);
        n->bop = op.kind == TokKind::Plus ? BinOp::Add : BinOp::Sub;
        n->lhs = e;
        n->rhs = parse_multiplicative();
        e = n;
    }
    return e;
}

Expr* Parser::parse_multiplicative() {
    Expr* e = parse_cast();
    while (at(TokKind::Star) || at(TokKind::Slash) || at(TokKind::Percent)) {
        Token op = next();
        Expr* n = prog.new_expr(ExprKind::Binary, op.loc);
        n->bop = op.kind == TokKind::Star ? BinOp::Mul : op.kind == TokKind::Slash ? BinOp::Div : BinOp::Mod;
        n->lhs = e;
        n->rhs = parse_cast();
        e = n;
    }
    return e;
}

Expr* Parser::parse_cast() {
    Expr* e = parse_unary();
    while (at_ident("as")) {
        Token op = next();
        Expr* n = prog.new_expr(ExprKind::Cast, op.loc);
        n->lhs = e;
        n->type_node = parse_type();
        e = n;
    }
    return e;
}

Expr* Parser::parse_unary() {
    SourceLoc loc = peek().loc;
    if (accept(TokKind::Minus)) {
        Expr* e = prog.new_expr(ExprKind::Unary, loc);
        e->uop = UnOp::Neg;
        e->lhs = parse_unary();
        return e;
    }
    if (accept(TokKind::Bang)) {
        Expr* e = prog.new_expr(ExprKind::Unary, loc);
        e->uop = UnOp::Not;
        e->lhs = parse_unary();
        return e;
    }
    if (accept(TokKind::Tilde)) {
        Expr* e = prog.new_expr(ExprKind::Unary, loc);
        e->uop = UnOp::BitNot;
        e->lhs = parse_unary();
        return e;
    }
    if (accept(TokKind::Star)) {
        Expr* e = prog.new_expr(ExprKind::Deref, loc);
        e->lhs = parse_unary();
        return e;
    }
    if (accept(TokKind::Amp)) {
        Expr* e = prog.new_expr(ExprKind::AddrOf, loc);
        e->lhs = parse_unary();
        return e;
    }
    return parse_postfix();
}

std::vector<Expr*> Parser::parse_arg_list(TokKind close, std::vector<std::string>* names) {
    std::vector<Expr*> args;
    if (at(close)) {
        next();
        return args;
    }
    bool seen_named = false;
    for (;;) {
        if (names) {
            if (at(TokKind::Ident) && at(TokKind::Colon, 1)) {
                Token nm = next();
                next();
                names->push_back(nm.text);
                seen_named = true;
            } else {
                if (seen_named) fail(peek().loc, "positional argument cannot follow a named argument");
                names->push_back("");
            }
        }
        args.push_back(parse_expr());
        if (accept(TokKind::Comma)) {
            if (at(close)) {
                next();
                break;
            }
            continue;
        }
        expect(close, "',' or closing delimiter");
        break;
    }
    return args;
}

Expr* Parser::parse_postfix() {
    Expr* e = parse_primary();
    for (;;) {
        if (at(TokKind::LParen)) {
            Token lp = next();
            Expr* n = prog.new_expr(ExprKind::Call, lp.loc);
            n->lhs = e;
            n->args = parse_arg_list(TokKind::RParen, &n->arg_names);
            e = n;
        } else if (at(TokKind::Lt)) {
            size_t save = pos;
            bool saved_pending = pending_gt;
            bool is_call = false;
            bool is_member = false;
            std::vector<TypeNode*> targs;
            try {
                targs = parse_type_arg_list();
                if (at(TokKind::LParen)) is_call = true;
                else if (at(TokKind::Dot)) is_member = true;
            } catch (const CompileError&) {
                is_call = false;
                is_member = false;
            }
            if (!is_call && !is_member) {
                pos = save;
                pending_gt = saved_pending;
                break;
            }
            if (is_call) {
                Token lp = next();
                Expr* n = prog.new_expr(ExprKind::Call, lp.loc);
                n->lhs = e;
                n->type_args = targs;
                n->args = parse_arg_list(TokKind::RParen, &n->arg_names);
                e = n;
            } else {
                Token dot = next();
                Token field = expect(TokKind::Ident, "method name after '.'");
                Expr* n = prog.new_expr(ExprKind::Member, dot.loc);
                n->lhs = e;
                n->name = field.text;
                n->type_args = targs;
                e = n;
            }
        } else if (at(TokKind::LBracket)) {
            Token lb = next();
            Expr* first = parse_expr();
            if (accept(TokKind::DotDot)) {
                Expr* n = prog.new_expr(ExprKind::SliceExpr, lb.loc);
                n->lhs = e;
                n->rhs = first;
                n->rhs2 = parse_expr();
                expect(TokKind::RBracket, "']' after slice range");
                e = n;
            } else {
                Expr* n = prog.new_expr(ExprKind::Index, lb.loc);
                n->lhs = e;
                n->rhs = first;
                expect(TokKind::RBracket, "']' after index");
                e = n;
            }
        } else if (at(TokKind::Dot)) {
            Token dot = next();
            Token field = expect(TokKind::Ident, "field name after '.'");
            Expr* n = prog.new_expr(ExprKind::Member, dot.loc);
            n->lhs = e;
            n->name = field.text;
            e = n;
        } else {
            break;
        }
    }
    return e;
}

Expr* Parser::parse_primary() {
    Token t = peek();
    SourceLoc loc = t.loc;
    if (t.kind == TokKind::IntLit) {
        next();
        Expr* e = prog.new_expr(ExprKind::IntLit, loc);
        e->uval = t.uval;
        return e;
    }
    if (t.kind == TokKind::FloatLit) {
        next();
        Expr* e = prog.new_expr(ExprKind::FloatLit, loc);
        e->fval = t.fval;
        return e;
    }
    if (t.kind == TokKind::CharLit) {
        next();
        Expr* e = prog.new_expr(ExprKind::CharLit, loc);
        e->uval = t.uval;
        return e;
    }
    if (t.kind == TokKind::StrLit) {
        next();
        Expr* e = prog.new_expr(ExprKind::StrLit, loc);
        e->sval = t.text;
        while (at(TokKind::StrLit)) e->sval += next().text;
        return e;
    }
    if (t.kind == TokKind::Ident && t.text == "fn" && at(TokKind::LParen, 1)) {
        next();
        auto f = std::make_unique<Func>();
        f->loc = loc;
        f->name = "__lambda_" + std::to_string(prog.lambda_counter++);
        f->is_defined = true;
        f->is_lambda = true;
        expect(TokKind::LParen, "'(' after lambda 'fn'");
        if (!at(TokKind::RParen)) {
            for (;;) {
                if (at(TokKind::Dot)) fail(peek().loc, "lambdas cannot be variadic");
                Token pname = expect(TokKind::Ident, "parameter name");
                expect(TokKind::Colon, "':' after parameter name");
                Param p;
                p.name = pname.text;
                p.loc = pname.loc;
                p.type_node = parse_type();
                if (at(TokKind::Eq)) fail(pname.loc, "default parameter values are not allowed in lambdas");
                f->params.push_back(p);
                if (!accept(TokKind::Comma)) break;
                if (at(TokKind::RParen)) break;
            }
        }
        expect(TokKind::RParen, "')' after lambda parameters");
        if (accept(TokKind::Arrow)) f->ret_tn = parse_type();
        f->body = parse_block();
        Func* fp = f.get();
        prog.funcs.push_back(std::move(f));
        Item it;
        it.kind = ItemKind::Func;
        it.func = fp;
        it.loc = loc;
        prog.items.push_back(it);
        Expr* e = prog.new_expr(ExprKind::Lambda, loc);
        e->func = fp;
        return e;
    }
    if (t.kind == TokKind::Ident) {
        if (t.text == "true" || t.text == "false") {
            next();
            Expr* e = prog.new_expr(ExprKind::BoolLit, loc);
            e->bval = t.text == "true";
            return e;
        }
        if (t.text == "null") {
            next();
            return prog.new_expr(ExprKind::NullLit, loc);
        }
        if (t.text == "offset_of") {
            next();
            expect(TokKind::LParen, "'(' after offset_of");
            Expr* e = prog.new_expr(ExprKind::OffsetOf, loc);
            e->type_node = parse_type();
            expect(TokKind::Comma, "',' in offset_of(type, field)");
            Token field = expect(TokKind::Ident, "field name in offset_of");
            e->name = field.text;
            expect(TokKind::RParen, "')' after offset_of");
            return e;
        }
        if (t.text == "sizeof") {
            next();
            expect(TokKind::LParen, "'(' after sizeof");
            Expr* e = prog.new_expr(ExprKind::Sizeof, loc);
            size_t save = pos;
            bool saved_pending = pending_gt;
            bool type_ok = false;
            TypeNode* tn = nullptr;
            try {
                tn = parse_type();
                if (at(TokKind::RParen)) {
                    next();
                    type_ok = true;
                }
            } catch (const CompileError&) {
                type_ok = false;
            }
            if (type_ok) {
                e->type_node = tn;
            } else {
                pos = save;
                pending_gt = saved_pending;
                e->lhs = parse_expr();
                expect(TokKind::RParen, "')' after sizeof operand");
            }
            return e;
        }
        if (at(TokKind::LBrace, 1) && ((peek(2).kind == TokKind::Ident && peek(3).kind == TokKind::Colon) || peek(2).kind == TokKind::RBrace)) {
            next();
            next();
            Expr* e = prog.new_expr(ExprKind::StructLit, loc);
            e->name = t.text;
            while (!at(TokKind::RBrace)) {
                Token fname = expect(TokKind::Ident, "field name in struct literal");
                expect(TokKind::Colon, "':' after field name");
                e->field_names.push_back(fname.text);
                e->args.push_back(parse_expr());
                if (accept(TokKind::Comma)) continue;
                break;
            }
            expect(TokKind::RBrace, "'}' to close struct literal");
            return e;
        }
        if (at(TokKind::Lt, 1)) {
            size_t save = pos;
            bool saved_pending = pending_gt;
            std::vector<TypeNode*> targs;
            bool is_struct_lit = false;
            try {
                next();
                targs = parse_type_arg_list();
                if (at(TokKind::LBrace) && ((peek(1).kind == TokKind::Ident && peek(2).kind == TokKind::Colon) || peek(1).kind == TokKind::RBrace)) {
                    is_struct_lit = true;
                }
            } catch (const CompileError&) {
                is_struct_lit = false;
            }
            if (is_struct_lit) {
                next();
                Expr* e = prog.new_expr(ExprKind::StructLit, loc);
                e->name = t.text;
                e->type_args = targs;
                while (!at(TokKind::RBrace)) {
                    Token fname = expect(TokKind::Ident, "field name in struct literal");
                    expect(TokKind::Colon, "':' after field name");
                    e->field_names.push_back(fname.text);
                    e->args.push_back(parse_expr());
                    if (accept(TokKind::Comma)) continue;
                    break;
                }
                expect(TokKind::RBrace, "'}' to close struct literal");
                return e;
            }
            pos = save;
            pending_gt = saved_pending;
        }
        next();
        Expr* e = prog.new_expr(ExprKind::Ident, loc);
        e->name = t.text;
        return e;
    }
    if (accept(TokKind::LParen)) {
        Expr* e = parse_expr();
        expect(TokKind::RParen, "')'");
        return e;
    }
    if (at(TokKind::LBracket)) {
        next();
        Expr* e = prog.new_expr(ExprKind::ArrayLit, loc);
        if (at(TokKind::RBracket)) error_here("empty array literal is not allowed");
        Expr* first = parse_expr();
        if (accept(TokKind::Semi)) {
            e->repeat = true;
            e->lhs = first;
            e->rhs = parse_expr();
            expect(TokKind::RBracket, "']' after repeat count");
        } else {
            e->args.push_back(first);
            while (accept(TokKind::Comma)) {
                if (at(TokKind::RBracket)) break;
                e->args.push_back(parse_expr());
            }
            expect(TokKind::RBracket, "']' to close array literal");
        }
        return e;
    }
    if (t.kind == TokKind::End) error_here("unexpected end of file in expression");
    error_here("expected expression, got '" + t.text + "'");
}

void Parser::parse_tokens(const std::vector<Token>& t) {
    toks = t;
    pos = 0;
    while (!at(TokKind::End)) parse_item();
}

void Parser::parse_item() {
    SourceLoc loc = peek().loc;
    if (accept_ident("import")) {
        parse_import(loc);
        return;
    }
    if (accept_ident("type")) {
        Token name = expect(TokKind::Ident, "type name");
        std::vector<std::string> type_params;
        if (at(TokKind::Lt)) {
            next();
            for (;;) {
                Token p = expect(TokKind::Ident, "type parameter name");
                for (const auto& prev : type_params) {
                    if (prev == p.text) fail(p.loc, "duplicate type parameter '" + p.text + "'");
                }
                type_params.push_back(p.text);
                if (accept(TokKind::Comma)) continue;
                break;
            }
            if (!accept_gt()) fail(peek().loc, "expected '>' after type parameters");
        }
        expect(TokKind::Eq, "'=' in type declaration");
        bool packed = accept_ident("packed");
        if (accept_ident("struct")) parse_struct(name, loc, packed, type_params);
        else if (packed) error_here("expected 'struct' after 'packed'");
        else if (!type_params.empty()) parse_generic_alias(name, loc, type_params);
        else parse_alias(name, loc);
        return;
    }
    if (accept_ident("class")) {
        parse_class(loc);
        return;
    }
    if (accept_ident("interface")) {
        parse_interface(loc);
        return;
    }
    if (accept_ident("enum")) {
        parse_enum(loc);
        return;
    }
    if (at_ident("static_assert")) {
        next();
        expect(TokKind::LParen, "'(' after static_assert");
        Stmt* s = prog.new_stmt(StmtKind::StaticAssert, loc);
        s->expr = parse_expr();
        if (accept(TokKind::Comma)) {
            Token m = expect(TokKind::StrLit, "static_assert message string");
            s->name = m.text;
        }
        expect(TokKind::RParen, "')' after static_assert");
        expect(TokKind::Semi, "';' after static_assert");
        prog.toplevel_asserts.push_back(s);
        return;
    }
    if (accept_ident("const")) {
        parse_global(loc, true);
        return;
    }
    if (accept_ident("let")) {
        parse_global(loc, false);
        return;
    }
    if (accept_ident("aligned")) {
        expect(TokKind::LParen, "'(' after aligned");
        Expr* align_expr = parse_expr();
        expect(TokKind::RParen, "')' after alignment");
        if (accept_ident("let")) {
            parse_global(loc, false, align_expr);
            return;
        }
        if (at_ident("const")) fail(loc, "'aligned' is only allowed on variables, not on constants");
        error_here("expected 'let' after aligned(...)");
    }
    if (accept_ident("extern")) {
        if (accept_ident("fn")) {
            parse_func(loc, true);
            return;
        }
        if (accept_ident("let")) {
            parse_extern_var(loc);
            return;
        }
        error_here("expected 'fn' or 'let' after 'extern'");
    }
    if (accept_ident("naked")) {
        if (!accept_ident("fn")) error_here("expected 'fn' after 'naked'");
        parse_func(loc, false, true);
        return;
    }
    if (accept_ident("noinline")) {
        if (!accept_ident("fn")) error_here("expected 'fn' after 'noinline'");
        parse_func(loc, false, false, true);
        return;
    }
    if (accept_ident("fn")) {
        parse_func(loc, false);
        return;
    }
    error_here("expected top-level declaration (fn, let, const, type, import, extern)");
}
