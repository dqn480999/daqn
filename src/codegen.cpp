#include "daqn.hpp"
#include <sstream>
#include <chrono>
#include <fstream>
#include <unistd.h>

static const char* ARG_REGS[6] = {"%rdi", "%rsi", "%rdx", "%rcx", "%r8", "%r9"};

static int64_t align_up(int64_t v, int64_t a) {
    if (a <= 1) return v;
    return (v + a - 1) / a * a;
}

static bool is_pow2(int64_t v) {
    return v > 0 && (v & (v - 1)) == 0;
}

static int log2i(int64_t v) {
    int k = 0;
    while ((1LL << k) < v) k++;
    return k;
}

std::string Codegen::new_label(const char* tag) {
    return std::string(".Ldaqn_") + tag + "_" + std::to_string(label_counter++);
}

void Codegen::emit(const std::string& s) {
    out += s;
    out += "\n";
}

void Codegen::emit_ins(const std::string& s) {
    out += "\t";
    out += s;
    out += "\n";
}

void Codegen::emit_loc(SourceLoc loc) {
    if (!debug) return;
    if (loc.file < 0 || loc.line <= 0) return;
    if (loc.file == cur_debug_file && loc.line == cur_debug_line) return;
    cur_debug_file = loc.file;
    cur_debug_line = loc.line;
    std::string path = loc.file < (int)g_files.size() ? g_files[loc.file].path : "";
    emit(".loc " + std::to_string(loc.file) + " " + std::to_string(loc.line) + " # " + path + ":" + std::to_string(loc.line));
}

void Codegen::push_rax() {
    emit_ins("pushq %rax");
    depth++;
}

void Codegen::pop_reg(const char* reg) {
    emit_ins(std::string("popq ") + reg);
    depth--;
}

static uint64_t g_protect_seed = 0;

static uint64_t random_build_seed() {
    uint64_t s = 0;
    std::ifstream f("/dev/urandom", std::ios::binary);
    if (f) f.read((char*)&s, (std::streamsize)sizeof(s));
    if (s == 0) {
        s = (uint64_t)std::chrono::high_resolution_clock::now().time_since_epoch().count();
        s ^= ((uint64_t)getpid() << 32) ^ 0x9E3779B97F4A7C15ULL;
    }
    return s ? s : 0xD1B54A32D192ED03ULL;
}

static uint64_t protect_hash(const std::string& s, uint64_t seed) {
    uint64_t h = 1469598103934665603ULL ^ seed ^ g_protect_seed;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdULL;
    h ^= h >> 33;
    return h;
}

static std::string protect_ident(const std::string& prefix, const std::string& name) {
    uint64_t h = protect_hash(prefix + ":" + name, 0x9E3779B97F4A7C15ULL);
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%s_%016llx", prefix.c_str(), (unsigned long long)h);
    return std::string(buf);
}

static uint64_t protect_pool_state() {
    uint64_t h = protect_hash("protect-string-pool", 0x243F6A8885A308D3ULL);
    if (h == 0) h = 0x9E3779B97F4A7C15ULL;
    return h;
}

static int protect_decoy_len(const std::string& label) {
    return 9 + (int)(protect_hash("pool-decoy:" + label, 0x3C6EF372FE94F82BULL) % 53);
}

static uint64_t protect_next_state(uint64_t s) {
    s ^= s >> 12;
    s ^= s << 25;
    s ^= s >> 27;
    return s ? s : 0xD1B54A32D192ED03ULL;
}

static uint32_t protect_call_mask(Func* f) {
    return (uint32_t)protect_hash(std::string("call:") + (f ? f->name : ""), 0x6A09E667F3BCC909ULL);
}

static bool protect_call_neg(Func* f) {
    return (protect_hash(std::string("callneg:") + (f ? f->name : ""), 0x1F83D9ABFB41BD6BULL) & 1) != 0;
}

static uint32_t protect_slot_mask(const char* tag, int slot) {
    return (uint32_t)protect_hash(std::string(tag) + ":" + std::to_string(slot), 0xBB67AE8584CAA73BULL);
}

std::string Codegen::local_addr(Var* v) {
    return std::to_string(-v->offset) + "(%rbp)";
}

std::string Codegen::sym_of(Func* f) {
    if (!f || !protect || f->is_extern) return f ? f->name : "";
    if (f->name == "main" || f->name == "_start") return f->name;
    auto it = name_syms.find(f->name);
    if (it != name_syms.end()) return it->second;
    std::string sym = protect_ident("_dqn_f", f->name);
    name_syms[f->name] = sym;
    return sym;
}

std::string Codegen::sym_of(Var* v) {
    if (!v || !protect || v->is_extern) return v ? v->label : "";
    auto it = name_syms.find(v->label);
    if (it != name_syms.end()) return it->second;
    std::string sym = protect_ident("_dqn_v", v->label);
    name_syms[v->label] = sym;
    return sym;
}

std::string Codegen::func_asm_symbol(Func* f) {
    if (protect && f && !f->is_lambda && f->name == "main") return protect_main_body_sym;
    return sym_of(f);
}

void Codegen::emit_obfuscation_stub() {
    if (!protect) return;
    uint64_t h = protect_hash("stub:" + std::to_string(obfuscation_counter++), 0x3C6EF372FE94F82BULL);
    static const char* jregs[7] = {"%rax", "%rcx", "%rdx", "%r8", "%r9", "%r10", "%r11"};
    std::string skip = new_label("obfskip");
    if (h & 1) {
        int mask = 1 + (int)((h >> 12) % 7);
        emit_ins("testl $" + std::to_string(mask) + ", %esp");
        emit_ins("je " + skip);
    } else {
        int k = 3 + (int)((h >> 12) % 250);
        emit_ins("cmpl $" + std::to_string(k) + ", " + protect_flag_label + "(%rip)");
        emit_ins("jne " + skip);
    }
    int n = 3 + (int)((h >> 24) % 5);
    for (int i = 0; i < n; i++) {
        h = h * 6364136223846793005ULL + 1442695040888963407ULL;
        int kind = (int)((h >> 8) % 11);
        const char* rn = jregs[(h >> 16) % 7];
        const char* rm = jregs[(h >> 19) % 7];
        int imm = 1 + (int)((h >> 24) % 61);
        if (kind == 0) emit_ins(std::string("xorq ") + rn + ", " + rn);
        else if (kind == 1) emit_ins("movq $" + std::to_string(imm) + ", " + rn);
        else if (kind == 2) emit_ins("addq $" + std::to_string(imm) + ", " + rn);
        else if (kind == 3) emit_ins("imulq $" + std::to_string(imm) + ", " + rn);
        else if (kind == 4) emit_ins("rolq $" + std::to_string(imm) + ", " + rn);
        else if (kind == 5) emit_ins("rorq $" + std::to_string(imm) + ", " + rn);
        else if (kind == 6) emit_ins("subq $" + std::to_string(imm) + ", " + rn);
        else if (kind == 7) emit_ins("negq " + std::string(rn));
        else if (kind == 8) emit_ins("notq " + std::string(rn));
        else if (kind == 9) emit_ins(std::string("xorq ") + rn + ", " + rm);
        else emit_ins(std::string("addq ") + rn + ", " + rm);
    }
    emit(skip + ":");
}

std::string Codegen::map_symbol_name(const std::string& raw) {
    if (!protect) return raw;
    auto it = name_syms.find(raw);
    if (it != name_syms.end()) return it->second;
    return raw;
}

std::string Codegen::vtable_label(StructDef* sd) {
    if (!sd || sd->vtable_id < 0) return "";
    if (protect) return protect_ident("_dqn_vt", sd->name);
    return ".Ldaqn_vt_" + std::to_string(sd->vtable_id);
}

std::string Codegen::itable_label(StructDef* cls, StructDef* iface) {
    if (!cls || !iface) return "";
    for (const auto& im : cls->iface_impls) {
        if (im.iface == iface && im.table_id >= 0) {
            if (protect) return protect_ident("_dqn_it", cls->name + ":" + iface->name);
            return ".Ldaqn_it_" + std::to_string(im.table_id);
        }
    }
    return "";
}

static std::string array_base_of(Codegen& cg, Var* v) {
    for (const auto& kv : cg.array_base_regs) {
        if (kv.first == v) return kv.second;
    }
    return "";
}

std::string Codegen::global_addr(Var* v) {
    if (v->is_extern) return v->label + "(%rip)";
    return map_symbol_name(v->label) + "(%rip)";
}

static std::string reg32_name(const std::string& r) {
    if (r == "%rbx") return "%ebx";
    if (r == "%r12") return "%r12d";
    if (r == "%r13") return "%r13d";
    if (r == "%r14") return "%r14d";
    if (r == "%r15") return "%r15d";
    return "";
}

static std::string sized_suffix(int64_t size) {
    if (size == 1) return "b";
    if (size == 2) return "w";
    if (size == 4) return "l";
    return "q";
}

static bool is_aggregate_type(Type* t) {
    return t && (t->kind == TypeKind::Struct || t->kind == TypeKind::Array || t->kind == TypeKind::Slice || t->kind == TypeKind::Closure);
}

static bool is_ftype(Type* t) {
    return t && t->kind == TypeKind::Float;
}

static const char* fsfx(Type* t) {
    return t->bits == 32 ? "ss" : "sd";
}

static uint64_t double_bits(double v) {
    uint64_t b = 0;
    std::memcpy(&b, &v, 8);
    return b;
}

static uint32_t float_bits(float v) {
    uint32_t b = 0;
    std::memcpy(&b, &v, 4);
    return b;
}

void Codegen::normalize(Type* t) {
    if (!t || t->kind != TypeKind::Int) return;
    if (t->bits >= 64) return;
    if (t->bits == 8) emit_ins(t->is_signed ? "movsbq %al, %rax" : "movzbq %al, %rax");
    else if (t->bits == 16) emit_ins(t->is_signed ? "movswq %ax, %rax" : "movzwq %ax, %rax");
    else if (t->bits == 32) emit_ins(t->is_signed ? "movslq %eax, %rax" : "movl %eax, %eax");
}

void Codegen::load_from_rax(Type* t) {
    if (is_aggregate_type(t)) return;
    if (is_ftype(t)) {
        emit_ins(std::string("mov") + fsfx(t) + " (%rax), %xmm0");
        return;
    }
    int64_t size = type_size(t);
    if (size == 1) emit_ins((t->kind == TypeKind::Int && t->is_signed) ? "movsbq (%rax), %rax" : "movzbq (%rax), %rax");
    else if (size == 2) emit_ins((t->kind == TypeKind::Int && t->is_signed) ? "movswq (%rax), %rax" : "movzwq (%rax), %rax");
    else if (size == 4) emit_ins((t->kind == TypeKind::Int && t->is_signed) ? "movslq (%rax), %rax" : "movl (%rax), %eax");
    else emit_ins("movq (%rax), %rax");
}

static void emit_load_mem_ins(std::string& dst, Type* t, const std::string& mem) {
    if (t->kind == TypeKind::Float) {
        dst += std::string("\tmov") + (t->bits == 32 ? "ss " : "sd ") + mem + ", %xmm0\n";
        return;
    }
    if (t->kind == TypeKind::Int && t->is_signed) {
        if (t->bits == 8) dst += "\tmovsbq " + mem + ", %rax\n";
        else if (t->bits == 16) dst += "\tmovswq " + mem + ", %rax\n";
        else if (t->bits == 32) dst += "\tmovslq " + mem + ", %rax\n";
        else dst += "\tmovq " + mem + ", %rax\n";
    } else {
        if (t->kind == TypeKind::Bool || (t->kind == TypeKind::Int && t->bits == 8)) dst += "\tmovzbq " + mem + ", %rax\n";
        else if (t->kind == TypeKind::Int && t->bits == 16) dst += "\tmovzwq " + mem + ", %rax\n";
        else if (t->kind == TypeKind::Int && t->bits == 32) dst += "\tmovl " + mem + ", %eax\n";
        else dst += "\tmovq " + mem + ", %rax\n";
    }
}

void Codegen::store_to_rcx(Type* t) {
    if (is_ftype(t)) {
        emit_ins(std::string("mov") + fsfx(t) + " %xmm0, (%rcx)");
        return;
    }
    int64_t size = type_size(t);
    if (size == 1) emit_ins("movb %al, (%rcx)");
    else if (size == 2) emit_ins("movw %ax, (%rcx)");
    else if (size == 4) emit_ins("movl %eax, (%rcx)");
    else emit_ins("movq %rax, (%rcx)");
}

static void store_to_reg(Codegen& cg, Type* t, const char* reg) {
    int64_t size = type_size(t);
    std::string suffix = sized_suffix(size);
    const char* val = size == 1 ? "%al" : size == 2 ? "%ax" : size == 4 ? "%eax" : "%rax";
    cg.emit_ins(std::string("mov") + suffix + " " + val + ", (" + reg + ")");
}

int64_t Codegen::alloc_temp(int64_t size, int64_t align) {
    frame_used = align_up(frame_used + size, align);
    if (frame_used > frame_max) frame_max = frame_used;
    return frame_used;
}

std::string Codegen::simple_operand(Expr* e, bool* is_imm) {
    if (is_imm) *is_imm = false;
    if (e->cval.kind == ConstValue::Kind::Int) {
        int64_t v = (int64_t)e->cval.val;
        if (v >= INT32_MIN && v <= INT32_MAX) {
            if (is_imm) *is_imm = true;
            return "$" + std::to_string(v);
        }
        return "";
    }
    if (e->kind == ExprKind::Ident && e->var && !e->var->is_const) {
        Var* v = e->var;
        if (v->is_extern) return "";
        if (is_ftype(v->ty)) return "";
        if (!v->reg.empty()) return v->reg;
        if (type_size(v->ty) == 8 && !is_aggregate_type(v->ty)) {
            return v->is_global ? global_addr(v) : local_addr(v);
        }
    }
    return "";
}

bool Codegen::is_simple(Expr* e) {
    return !simple_operand(e).empty();
}

void Codegen::emit_op_rax_operand(BinOp op, const std::string& operand, bool is_imm, Type* t) {
    (void)is_imm;
    (void)t;
    switch (op) {
        case BinOp::Add: emit_ins("addq " + operand + ", %rax"); break;
        case BinOp::Sub: emit_ins("subq " + operand + ", %rax"); break;
        case BinOp::Mul: emit_ins("imulq " + operand + ", %rax"); break;
        case BinOp::BitAnd: emit_ins("andq " + operand + ", %rax"); break;
        case BinOp::BitOr: emit_ins("orq " + operand + ", %rax"); break;
        case BinOp::BitXor: emit_ins("xorq " + operand + ", %rax"); break;
        default: break;
    }
}

void Codegen::emit_op_rax_rcx(BinOp op, Type* t) {
    (void)t;
    switch (op) {
        case BinOp::Add: emit_ins("addq %rcx, %rax"); break;
        case BinOp::Sub: emit_ins("subq %rcx, %rax"); break;
        case BinOp::Mul: emit_ins("imulq %rcx, %rax"); break;
        case BinOp::BitAnd: emit_ins("andq %rcx, %rax"); break;
        case BinOp::BitOr: emit_ins("orq %rcx, %rax"); break;
        case BinOp::BitXor: emit_ins("xorq %rcx, %rax"); break;
        default: break;
    }
}

void Codegen::emit_cmp_set(BinOp op, Type* operand_ty) {
    bool sgn = operand_ty && operand_ty->kind == TypeKind::Int && operand_ty->is_signed;
    const char* cc = "e";
    switch (op) {
        case BinOp::Eq: cc = "e"; break;
        case BinOp::Ne: cc = "ne"; break;
        case BinOp::Lt: cc = sgn ? "l" : "b"; break;
        case BinOp::Le: cc = sgn ? "le" : "be"; break;
        case BinOp::Gt: cc = sgn ? "g" : "a"; break;
        case BinOp::Ge: cc = sgn ? "ge" : "ae"; break;
        default: cc = "e"; break;
    }
    emit_ins(std::string("set") + cc + " %al");
    emit_ins("movzbq %al, %rax");
}

void Codegen::gen_logical(Expr* e) {
    std::string lfalse = new_label("logic_false");
    std::string lend = new_label("logic_end");
    gen_branch(e, false, lfalse);
    emit_ins("movl $1, %eax");
    emit_ins("jmp " + lend);
    emit(lfalse + ":");
    emit_ins("xorl %eax, %eax");
    emit(lend + ":");
}

static void scale_rax(Codegen& cg, int64_t size) {
    if (size <= 1) return;
    if (is_pow2(size)) cg.emit_ins("shlq $" + std::to_string(log2i(size)) + ", %rax");
    else cg.emit_ins("imulq $" + std::to_string(size) + ", %rax, %rax");
}

static void gen_ptr_arith(Codegen& cg, Expr* e) {
    BinOp op = e->bop;
    Expr* l = e->lhs;
    Expr* r = e->rhs;
    bool lp = l->ty->kind == TypeKind::Ptr;
    bool rp = r->ty->kind == TypeKind::Ptr;
    if (op == BinOp::Sub && lp && rp) {
        int64_t size = type_size(l->ty->base);
        cg.gen_expr(l);
        cg.push_rax();
        cg.gen_expr(r);
        cg.emit_ins("movq %rax, %rcx");
        cg.pop_reg("%rax");
        cg.emit_ins("subq %rcx, %rax");
        if (size > 1) {
            if (is_pow2(size)) {
                cg.emit_ins("sarq $" + std::to_string(log2i(size)) + ", %rax");
            } else {
                cg.emit_ins("cqto");
                cg.emit_ins("movq $" + std::to_string(size) + ", %rcx");
                cg.emit_ins("idivq %rcx");
            }
        }
        return;
    }
    int64_t size = type_size(lp ? l->ty->base : r->ty->base);
    if (lp) {
        cg.gen_expr(l);
        cg.push_rax();
        cg.gen_expr(r);
        scale_rax(cg, size);
        cg.emit_ins("movq %rax, %rcx");
        cg.pop_reg("%rax");
        cg.emit_ins(std::string(op == BinOp::Add ? "addq" : "subq") + " %rcx, %rax");
    } else {
        cg.gen_expr(l);
        scale_rax(cg, size);
        cg.push_rax();
        cg.gen_expr(r);
        cg.emit_ins("movq %rax, %rcx");
        cg.pop_reg("%rax");
        cg.emit_ins("addq %rcx, %rax");
    }
}

static bool expr_simple_leaf(Expr* e) {
    if (e->cval.kind == ConstValue::Kind::Int) {
        int64_t v = (int64_t)e->cval.val;
        return v >= INT32_MIN && v <= INT32_MAX;
    }
    if (e->kind == ExprKind::Ident && e->var && !e->var->is_const) {
        Var* v = e->var;
        if (v->is_extern) return false;
        if (is_ftype(v->ty)) return false;
        if (!v->reg.empty()) return true;
        if (type_size(v->ty) == 8 && v->ty->kind != TypeKind::Struct && v->ty->kind != TypeKind::Array) return true;
    }
    return false;
}

static bool expr_has_call(Expr* e) {
    if (!e) return false;
    if (e->kind == ExprKind::Call) return true;
    if (expr_has_call(e->recv)) return true;
    if (expr_has_call(e->lhs)) return true;
    if (expr_has_call(e->rhs)) return true;
    if (expr_has_call(e->rhs2)) return true;
    for (Expr* a : e->args) if (expr_has_call(a)) return true;
    return false;
}

static int expr_scratch(Expr* e) {
    if (!e) return 0;
    switch (e->kind) {
        case ExprKind::Binary: {
            int l = expr_scratch(e->lhs);
            int r = expr_scratch(e->rhs);
            if (expr_has_call(e->rhs) && !expr_simple_leaf(e->lhs)) {
                return std::max(l, 1 + r);
            }
            return std::max(l, r);
        }
        case ExprKind::Unary:
        case ExprKind::Cast:
        case ExprKind::Deref:
        case ExprKind::AddrOf:
            return expr_scratch(e->lhs);
        case ExprKind::Assign:
            return std::max(expr_scratch(e->lhs), std::max(expr_scratch(e->rhs), expr_scratch(e->rhs2)));
        case ExprKind::Index:
            return std::max(expr_scratch(e->lhs), expr_scratch(e->rhs));
        case ExprKind::SliceExpr:
            return std::max(expr_scratch(e->lhs), std::max(expr_scratch(e->rhs), expr_scratch(e->rhs2)));
        case ExprKind::Member:
            return expr_scratch(e->lhs);
        case ExprKind::Call: {
            int m = expr_scratch(e->recv);
            for (Expr* a : e->args) m = std::max(m, expr_scratch(a));
            return m;
        }
        case ExprKind::StructLit:
        case ExprKind::ArrayLit: {
            int m = 0;
            for (Expr* a : e->args) m = std::max(m, expr_scratch(a));
            m = std::max(m, expr_scratch(e->lhs));
            m = std::max(m, expr_scratch(e->rhs));
            m = std::max(m, expr_scratch(e->rhs2));
            return m;
        }
        default:
            return 0;
    }
}

static void gen_float_compare(Codegen& cg, BinOp op, Type* t) {
    const char* sfx = fsfx(t);
    bool swap = (op == BinOp::Lt || op == BinOp::Le);
    if (swap) cg.emit_ins(std::string("ucomi") + sfx + " %xmm0, %xmm1");
    else cg.emit_ins(std::string("ucomi") + sfx + " %xmm1, %xmm0");
    switch (op) {
        case BinOp::Eq:
            cg.emit_ins("sete %al");
            cg.emit_ins("setnp %cl");
            cg.emit_ins("andb %cl, %al");
            cg.emit_ins("movzbq %al, %rax");
            break;
        case BinOp::Ne:
            cg.emit_ins("setne %al");
            cg.emit_ins("setp %cl");
            cg.emit_ins("orb %cl, %al");
            cg.emit_ins("movzbq %al, %rax");
            break;
        case BinOp::Gt:
        case BinOp::Lt:
            cg.emit_ins("seta %al");
            cg.emit_ins("movzbq %al, %rax");
            break;
        case BinOp::Ge:
        case BinOp::Le:
            cg.emit_ins("setae %al");
            cg.emit_ins("movzbq %al, %rax");
            break;
        default:
            break;
    }
}

static std::string simple_float_operand(Codegen& cg, Expr* e) {
    if (e && e->kind == ExprKind::Ident && e->var && !e->var->is_const && e->ty && e->ty->kind == TypeKind::Float) {
        Var* v = e->var;
        if (!v->xmm_reg.empty()) return v->xmm_reg;
        if (v->is_extern) return "";
        return v->is_global ? cg.global_addr(v) : cg.local_addr(v);
    }
    return "";
}

static void emit_float_bits(Codegen& cg, Type* t, uint64_t bits, const char* xmm) {
    if (bits == 0) {
        cg.emit_ins(std::string("xorps ") + xmm + ", " + xmm);
        return;
    }
    if (t && t->kind == TypeKind::Float && t->bits == 32) {
        cg.emit_ins("movl $" + std::to_string((int64_t)(uint32_t)bits) + ", %eax");
        cg.emit_ins(std::string("movd %eax, ") + xmm);
    } else {
        cg.emit_ins("movabsq $" + std::to_string((int64_t)bits) + ", %rax");
        cg.emit_ins(std::string("movq %rax, ") + xmm);
    }
}

static bool emit_float_literal_to(Codegen& cg, Expr* e, const char* xmm) {
    if (!e) return false;
    Expr* lit = e;
    bool neg = false;
    if (lit->kind == ExprKind::Unary && lit->uop == UnOp::Neg) {
        neg = true;
        lit = lit->lhs;
    }
    if (!lit || lit->kind != ExprKind::FloatLit) return false;
    double v = lit->fval;
    if (neg) v = -v;
    Type* t = e->ty ? e->ty : lit->ty;
    uint64_t bits = (t && t->kind == TypeKind::Float && t->bits == 32) ? (uint64_t)float_bits((float)v) : (uint64_t)double_bits(v);
    emit_float_bits(cg, t, bits, xmm);
    return true;
}

static void gen_float_binary(Codegen& cg, Expr* e) {
    Type* ft = e->lhs->ty;
    const char* sfx = fsfx(ft);
    BinOp op = e->bop;
    bool is_cmp = (op == BinOp::Eq || op == BinOp::Ne || op == BinOp::Lt || op == BinOp::Le || op == BinOp::Gt || op == BinOp::Ge);
    std::string rmem = simple_float_operand(cg, e->rhs);
    if (!rmem.empty()) {
        cg.gen_expr(e->lhs);
        if (is_cmp) {
            cg.emit_ins(std::string("mov") + sfx + " " + rmem + ", %xmm1");
            gen_float_compare(cg, op, ft);
            return;
        }
        const char* mn = "add";
        if (op == BinOp::Sub) mn = "sub";
        else if (op == BinOp::Mul) mn = "mul";
        else if (op == BinOp::Div) mn = "div";
        cg.emit_ins(std::string(mn) + sfx + " " + rmem + ", %xmm0");
        return;
    }
    if (e->rhs->kind == ExprKind::FloatLit || (e->rhs->kind == ExprKind::Unary && e->rhs->uop == UnOp::Neg && e->rhs->lhs && e->rhs->lhs->kind == ExprKind::FloatLit)) {
        cg.gen_expr(e->lhs);
        emit_float_literal_to(cg, e->rhs, "%xmm1");
        if (is_cmp) {
            gen_float_compare(cg, op, ft);
            return;
        }
        const char* mn = "add";
        if (op == BinOp::Sub) mn = "sub";
        else if (op == BinOp::Mul) mn = "mul";
        else if (op == BinOp::Div) mn = "div";
        cg.emit_ins(std::string(mn) + sfx + " %xmm1, %xmm0");
        return;
    }
    cg.gen_expr(e->lhs);
    cg.emit_ins("subq $8, %rsp");
    cg.emit_ins("movsd %xmm0, (%rsp)");
    cg.depth++;
    cg.gen_expr(e->rhs);
    cg.emit_ins(std::string("mov") + sfx + " %xmm0, %xmm1");
    cg.emit_ins("movsd (%rsp), %xmm0");
    cg.emit_ins("addq $8, %rsp");
    cg.depth--;
    if (is_cmp) {
        gen_float_compare(cg, op, ft);
        return;
    }
    const char* mn = "add";
    if (op == BinOp::Sub) mn = "sub";
    else if (op == BinOp::Mul) mn = "mul";
    else if (op == BinOp::Div) mn = "div";
    cg.emit_ins(std::string(mn) + sfx + " %xmm1, %xmm0");
}

void Codegen::gen_binary(Expr* e) {
    BinOp op = e->bop;
    if (op == BinOp::LAnd || op == BinOp::LOr) {
        gen_logical(e);
        return;
    }
    Expr* l = e->lhs;
    Expr* r = e->rhs;
    if (is_ftype(l->ty)) {
        gen_float_binary(*this, e);
        return;
    }
    if ((op == BinOp::Add || op == BinOp::Sub) && (l->ty->kind == TypeKind::Ptr || r->ty->kind == TypeKind::Ptr) && e->ty->kind == TypeKind::Ptr) {
        gen_ptr_arith(*this, e);
        return;
    }
    if (op == BinOp::Sub && l->ty->kind == TypeKind::Ptr && r->ty->kind == TypeKind::Ptr) {
        gen_ptr_arith(*this, e);
        return;
    }
    Type* t = e->ty;
    if (t->kind == TypeKind::Int && !expr_has_call(l) && !expr_has_call(r)) {
        bool lc = l->cval.kind == ConstValue::Kind::Int;
        bool rc = r->cval.kind == ConstValue::Kind::Int;
        uint64_t lv = lc ? l->cval.val : 0;
        uint64_t rv = rc ? r->cval.val : 0;
        uint64_t mask = t->bits >= 64 ? ~0ULL : ((1ULL << t->bits) - 1);
        bool identity = false;
        int keep = -1;
        if (op == BinOp::Add || op == BinOp::BitOr || op == BinOp::BitXor) {
            if (rc && rv == 0) { identity = true; keep = 0; }
            else if (lc && lv == 0) { identity = true; keep = 1; }
        } else if (op == BinOp::Sub || op == BinOp::Shl || op == BinOp::Shr) {
            if (rc && rv == 0) { identity = true; keep = 0; }
        } else if (op == BinOp::Mul || op == BinOp::Div) {
            if (rc && rv == 1) { identity = true; keep = 0; }
            else if (op == BinOp::Mul && lc && lv == 1) { identity = true; keep = 1; }
        } else if (op == BinOp::BitAnd) {
            if (rc && (rv & mask) == mask && lc == false) { identity = true; keep = 0; }
            else if (lc && (lv & mask) == mask && rc == false) { identity = true; keep = 1; }
        }
        if (identity) {
            gen_expr(keep == 0 ? l : r);
            normalize(t);
            return;
        }
    }
    {
        bool limm = false;
        std::string lop = simple_operand(l, &limm);
        if (!lop.empty() && (lop[0] == '%' || lop[0] == '$') && expr_has_call(r) &&
            (op == BinOp::Add || op == BinOp::Mul || op == BinOp::BitOr || op == BinOp::BitXor || op == BinOp::BitAnd)) {
            gen_expr(r);
            emit_op_rax_operand(op, lop, limm, t);
            normalize(t);
            return;
        }
    }
    if (e->ty && e->ty->kind == TypeKind::Int && r->cval.kind == ConstValue::Kind::Int) {
        uint64_t rv = r->cval.val;
        if (op == BinOp::Mul && rv == 0) {
            gen_expr(l);
            emit_ins("xorl %eax, %eax");
            return;
        }
        if (op == BinOp::Mul && rv >= 2 && (rv & (rv - 1)) == 0 && rv <= (1ULL << 63)) {
            unsigned shift = 0;
            uint64_t tmp = rv;
            while ((tmp & 1) == 0) {
                tmp >>= 1;
                shift++;
            }
            gen_expr(l);
            emit_ins("shlq $" + std::to_string(shift) + ", %rax");
            normalize(t);
            return;
        }
        if (op == BinOp::Mod && !e->ty->is_signed && rv >= 2 && (rv & (rv - 1)) == 0 && rv <= (1ULL << 63)) {
            gen_expr(l);
            emit_ins("andq $" + std::to_string(rv - 1) + ", %rax");
            normalize(t);
            return;
        }
    }
    auto save_left_temp = [&](std::string& treg) -> bool {
        if (expr_has_call(r) || cs_temp_depth >= 2) return false;
        treg = cs_temp_depth == 0 ? "%r10" : "%r11";
        cs_temp_depth++;
        emit_ins("movq %rax, " + treg);
        return true;
    };
    bool use_scratch = scratch_index < (int)scratch_regs.size() && !is_simple(l) && expr_has_call(r);
    std::string sreg = use_scratch ? scratch_regs[scratch_index] : "";
    if (op == BinOp::Eq || op == BinOp::Ne || op == BinOp::Lt || op == BinOp::Le || op == BinOp::Gt || op == BinOp::Ge) {
        Type* ot = l->ty;
        if (use_scratch) {
            gen_expr(l);
            emit_ins("movq %rax, " + sreg);
            scratch_index++;
            gen_expr(r);
            scratch_index--;
            emit_ins("cmpq %rax, " + sreg);
        } else {
            bool limm = false;
            bool rimm = false;
            std::string lop = simple_operand(l, &limm);
            std::string rop = simple_operand(r, &rimm);
            if (!lop.empty() && !rop.empty() && (lop[0] == '%' || (rimm && lop[0] != '$'))) {
                emit_ins("cmpq " + rop + ", " + lop);
            } else {
                gen_expr(l);
                if (!rop.empty()) {
                    emit_ins("cmpq " + rop + ", %rax");
                } else {
                    std::string treg;
                    if (save_left_temp(treg)) {
                        gen_expr(r);
                        emit_ins("cmpq %rax, " + treg);
                        cs_temp_depth--;
                    } else {
                        push_rax();
                        gen_expr(r);
                        emit_ins("movq %rax, %rcx");
                        pop_reg("%rax");
                        emit_ins("cmpq %rcx, %rax");
                    }
                }
            }
        }
        emit_cmp_set(op, ot);
        return;
    }
    if (op == BinOp::Div || op == BinOp::Mod) {
        if (use_scratch) {
            gen_expr(l);
            emit_ins("movq %rax, " + sreg);
            scratch_index++;
            gen_expr(r);
            scratch_index--;
            emit_ins("movq %rax, %rcx");
            emit_ins("movq " + sreg + ", %rax");
        } else {
            gen_expr(l);
            bool imm = false;
            std::string rop = simple_operand(r, &imm);
            if (!rop.empty()) {
                emit_ins("movq " + rop + ", %rcx");
            } else {
                std::string treg;
                if (save_left_temp(treg)) {
                    gen_expr(r);
                    emit_ins("movq %rax, %rcx");
                    emit_ins("movq " + treg + ", %rax");
                    cs_temp_depth--;
                } else {
                    push_rax();
                    gen_expr(r);
                    emit_ins("movq %rax, %rcx");
                    pop_reg("%rax");
                }
            }
        }
        if (t->is_signed) {
            emit_ins("cqto");
            emit_ins("idivq %rcx");
        } else {
            emit_ins("xorl %edx, %edx");
            emit_ins("divq %rcx");
        }
        if (op == BinOp::Mod) emit_ins("movq %rdx, %rax");
        normalize(t);
        return;
    }
    if (op == BinOp::Shl || op == BinOp::Shr) {
        bool imm = false;
        std::string rop = simple_operand(r, &imm);
        int64_t iv = (int64_t)r->cval.val;
        bool count_imm = imm && r->cval.kind == ConstValue::Kind::Int && iv >= 0 && iv <= 255;
        if (use_scratch) {
            gen_expr(l);
            emit_ins("movq %rax, " + sreg);
            scratch_index++;
            gen_expr(r);
            scratch_index--;
            emit_ins("movq %rax, %rcx");
            emit_ins("movq " + sreg + ", %rax");
        } else {
            gen_expr(l);
            if (count_imm) {
                std::string mn = op == BinOp::Shl ? "shlq" : (t->is_signed ? "sarq" : "shrq");
                emit_ins(mn + " $" + std::to_string(iv) + ", %rax");
                normalize(t);
                return;
            }
            if (!rop.empty()) {
                emit_ins("movq " + rop + ", %rcx");
            } else {
                std::string treg;
                if (save_left_temp(treg)) {
                    gen_expr(r);
                    emit_ins("movq %rax, %rcx");
                    emit_ins("movq " + treg + ", %rax");
                    cs_temp_depth--;
                } else {
                    push_rax();
                    gen_expr(r);
                    emit_ins("movq %rax, %rcx");
                    pop_reg("%rax");
                }
            }
        }
        std::string mn = op == BinOp::Shl ? "salq" : (t->is_signed ? "sarq" : "shrq");
        emit_ins(mn + " %cl, %rax");
        normalize(t);
        return;
    }
    if (use_scratch) {
        gen_expr(l);
        emit_ins("movq %rax, " + sreg);
        scratch_index++;
        gen_expr(r);
        scratch_index--;
        if (op == BinOp::Sub) {
            emit_ins("movq %rax, %rcx");
            emit_ins("movq " + sreg + ", %rax");
            emit_ins("subq %rcx, %rax");
        } else {
            emit_op_rax_operand(op, sreg, false, t);
        }
        normalize(t);
        return;
    }
    gen_expr(l);
    bool imm = false;
    std::string rop = simple_operand(r, &imm);
    if (!rop.empty()) {
        emit_op_rax_operand(op, rop, imm, t);
    } else {
        std::string treg;
        if (save_left_temp(treg)) {
            bool comm = (op == BinOp::Add || op == BinOp::Mul || op == BinOp::BitAnd || op == BinOp::BitOr || op == BinOp::BitXor);
            gen_expr(r);
            if (comm) {
                emit_op_rax_operand(op, treg, false, t);
            } else {
                emit_ins("movq %rax, %rcx");
                emit_ins("movq " + treg + ", %rax");
                emit_op_rax_rcx(op, t);
            }
            cs_temp_depth--;
        } else {
            push_rax();
            gen_expr(r);
            emit_ins("movq %rax, %rcx");
            pop_reg("%rax");
            emit_op_rax_rcx(op, t);
        }
    }
    normalize(t);
}

void Codegen::gen_cast(Expr* e) {
    Type* target = e->ty;
    Type* src = e->lhs->ty;
    gen_expr(e->lhs);
    if (target->kind == TypeKind::Bool) {
        if (src->kind == TypeKind::Bool) return;
        if (is_ftype(src)) {
            emit_ins("xorps %xmm1, %xmm1");
            emit_ins(std::string("ucomi") + fsfx(src) + " %xmm1, %xmm0");
            emit_ins("setne %al");
            emit_ins("setp %cl");
            emit_ins("orb %cl, %al");
            emit_ins("movzbq %al, %rax");
            return;
        }
        emit_ins("testq %rax, %rax");
        emit_ins("setne %al");
        emit_ins("movzbq %al, %rax");
        return;
    }
    if (target->kind == TypeKind::Float) {
        if (src->kind == TypeKind::Float) {
            if (src->bits == target->bits) return;
            if (target->bits == 64) emit_ins("cvtss2sd %xmm0, %xmm0");
            else emit_ins("cvtsd2ss %xmm0, %xmm0");
            return;
        }
        const char* cvt = target->bits == 64 ? "cvtsi2sdq" : "cvtsi2ssq";
        if (src->kind == TypeKind::Int && !src->is_signed && src->bits == 64) {
            std::string lpos = new_label("u2f_pos");
            std::string lend = new_label("u2f_end");
            emit_ins("testq %rax, %rax");
            emit_ins("jns " + lpos);
            emit_ins("movq %rax, %rcx");
            emit_ins("shrq $1, %rcx");
            emit_ins("andl $1, %eax");
            emit_ins("orq %rax, %rcx");
            emit_ins(std::string(cvt) + " %rcx, %xmm0");
            emit_ins(std::string(target->bits == 64 ? "addsd" : "addss") + " %xmm0, %xmm0");
            emit_ins("jmp " + lend);
            emit(lpos + ":");
            emit_ins(std::string(cvt) + " %rax, %xmm0");
            emit(lend + ":");
            return;
        }
        emit_ins(std::string(cvt) + " %rax, %xmm0");
        return;
    }
    if (target->kind == TypeKind::Int) {
        if (is_ftype(src)) {
            const char* cvt = src->bits == 64 ? "cvttsd2siq" : "cvttss2siq";
            if (!target->is_signed && target->bits == 64) {
                std::string lsmall = new_label("f2u_small");
                std::string lend = new_label("f2u_end");
                emit_ins(std::string("mov") + fsfx(src) + " %xmm0, %xmm1");
                if (src->bits == 64) {
                    uint64_t b = double_bits(9223372036854775808.0);
                    emit_ins("movabsq $" + std::to_string((int64_t)b) + ", %rcx");
                    emit_ins("movq %rcx, %xmm1");
                } else {
                    uint32_t b = float_bits(9223372036854775808.0f);
                    emit_ins("movl $" + std::to_string((int64_t)b) + ", %ecx");
                    emit_ins("movd %ecx, %xmm1");
                }
                emit_ins(std::string("ucomi") + fsfx(src) + " %xmm1, %xmm0");
                emit_ins("jb " + lsmall);
                emit_ins(std::string("sub") + fsfx(src) + " %xmm1, %xmm0");
                emit_ins(std::string(cvt) + " %xmm0, %rax");
                emit_ins("movabsq $-9223372036854775808, %rcx");
                emit_ins("orq %rcx, %rax");
                emit_ins("jmp " + lend);
                emit(lsmall + ":");
                emit_ins(std::string(cvt) + " %xmm0, %rax");
                emit(lend + ":");
                return;
            }
            emit_ins(std::string(cvt) + " %xmm0, %rax");
            normalize(target);
            return;
        }
        normalize(target);
        return;
    }
}

void Codegen::gen_syscall(Expr* e) {
    static const char* regs[7] = {"%rax", "%rdi", "%rsi", "%rdx", "%r10", "%r8", "%r9"};
    for (Expr* a : e->args) {
        gen_expr(a);
        push_rax();
    }
    for (int i = (int)e->args.size() - 1; i >= 0; i--) {
        pop_reg(regs[i]);
    }
    if (cur_func) {
        for (Var* v : cur_func->vars) {
            if (!v->xmm_reg.empty()) emit_ins(std::string("mov") + fsfx(v->ty) + " " + v->xmm_reg + ", " + local_addr(v));
        }
    }
    emit_ins("syscall");
    if (cur_func) {
        for (Var* v : cur_func->vars) {
            if (!v->xmm_reg.empty()) emit_ins(std::string("mov") + fsfx(v->ty) + " " + local_addr(v) + ", " + v->xmm_reg);
        }
    }
}

void Codegen::gen_tagged_init(Expr* e) {
    Type* t = e->ty;
    EnumDef* ed = e->edef;
    int64_t off = alloc_temp(type_size(t), type_align(t));
    int idx = e->variant;
    if (idx >= 0 && idx <= INT32_MAX) {
        emit_ins("movq $" + std::to_string(idx) + ", " + std::to_string(-off) + "(%rbp)");
    } else {
        emit_ins("movabsq $" + std::to_string(idx) + ", %rax");
        emit_ins("movq %rax, " + std::to_string(-off) + "(%rbp)");
    }
    EnumDef::Item& item = ed->items[(size_t)idx];
    for (size_t k = 0; k < e->args.size(); k++) {
        Type* ft = item.field_tys[k];
        int64_t foff = 8 + item.field_offsets[k];
        emit_ins("leaq " + std::to_string(foff - off) + "(%rbp), %rax");
        push_rax();
        gen_store_to(ft, e->args[k]);
    }
    emit_ins("leaq " + std::to_string(-off) + "(%rbp), %rax");
}

void Codegen::gen_tagged_match(Stmt* s) {
    Type* st = s->expr->ty;
    int64_t obj = alloc_temp(type_size(st), type_align(st));
    gen_expr(s->expr);
    emit_ins("movq %rax, %rsi");
    emit_ins("leaq " + std::to_string(-obj) + "(%rbp), %rdi");
    emit_ins("movq $" + std::to_string(type_size(st)) + ", %rcx");
    emit_ins("rep movsb");
    std::string lend = new_label("match_end");
    std::string lelse = new_label("match_else");
    std::vector<std::string> labels;
    for (size_t i = 0; i < s->bodies.size(); i++) labels.push_back(new_label("match_arm"));
    for (size_t i = 0; i < s->tagged_arms.size(); i++) {
        TaggedArm& arm = s->tagged_arms[i];
        if (!arm.tagged) continue;
        if (arm.wildcard) {
            emit_ins("jmp " + labels[i]);
        } else {
            emit_ins("cmpq $" + std::to_string(arm.variant) + ", " + std::to_string(-obj) + "(%rbp)");
            emit_ins("je " + labels[i]);
        }
    }
    emit_ins("jmp " + (s->else_body ? lelse : lend));
    for (size_t i = 0; i < s->bodies.size(); i++) {
        emit(labels[i] + ":");
        TaggedArm& arm = s->tagged_arms[i];
        if (arm.tagged && !arm.wildcard) {
            for (size_t k = 0; k < arm.binders.size(); k++) {
                Var* v = arm.binders[k];
                if (!v) continue;
                int64_t disp = (8 + arm.binder_offsets[k]) - obj;
                Type* ft = v->ty;
                if (is_aggregate_type(ft)) {
                    emit_ins("leaq " + std::to_string(disp) + "(%rbp), %rsi");
                    emit_ins("leaq " + std::to_string(-v->offset) + "(%rbp), %rdi");
                    emit_ins("movq $" + std::to_string(type_size(ft)) + ", %rcx");
                    emit_ins("rep movsb");
                } else if (is_ftype(ft)) {
                    emit_ins(std::string("mov") + fsfx(ft) + " " + std::to_string(disp) + "(%rbp), %xmm0");
                    emit_ins(std::string("mov") + fsfx(ft) + " %xmm0, " + local_addr(v));
                } else {
                    emit_load_mem_ins(out, ft, std::to_string(disp) + "(%rbp)");
                    if (!v->reg.empty()) {
                        emit_ins("movq %rax, " + v->reg);
                    } else {
                        int64_t sz = type_size(ft);
                        std::string mem = local_addr(v);
                        if (sz == 8) emit_ins("movq %rax, " + mem);
                        else if (sz == 4) emit_ins("movl %eax, " + mem);
                        else if (sz == 2) emit_ins("movw %ax, " + mem);
                        else emit_ins("movb %al, " + mem);
                    }
                }
            }
        }
        gen_stmt(s->bodies[i]);
        emit_ins("jmp " + lend);
    }
    if (s->else_body) {
        emit(lelse + ":");
        gen_stmt(s->else_body);
    }
    emit(lend + ":");
}

void Codegen::gen_call(Expr* e) {
    Func* f = e->func;
    Type* ret_ty = f ? f->ret : e->ty;
    bool ret_agg = f ? f->ret_agg : (ret_ty && is_aggregate_type(ret_ty));
    bool variadic = f ? f->variadic : false;
    bool is_extern = f ? f->is_extern : false;
    std::string cname = f ? sym_of(f) : "";
    bool is_closure_call = e->indirect && e->lhs && e->lhs->ty && e->lhs->ty->kind == TypeKind::Closure;
    int target_slot = 0;
    int env_slot = 0;
    if (e->indirect) {
        target_slot = alloc_temp(8, 8);
        if (is_closure_call) {
            env_slot = alloc_temp(8, 8);
            gen_expr(e->lhs);
            emit_ins("movq (%rax), %rcx");
            emit_ins("movq %rcx, " + std::to_string(-target_slot) + "(%rbp)");
            emit_ins("movq 8(%rax), %rcx");
            emit_ins("movq %rcx, " + std::to_string(-env_slot) + "(%rbp)");
        } else {
            gen_expr(e->lhs);
            emit_ins("movq %rax, " + std::to_string(-target_slot) + "(%rbp)");
        }
    }
    int vrecv_slot = 0;
    if (e->virtual_call) {
        vrecv_slot = alloc_temp(8, 8);
        if (e->recv_mode == 2) gen_addr(e->recv);
        else gen_expr(e->recv);
        emit_ins("movq %rax, " + std::to_string(-vrecv_slot) + "(%rbp)");
    }
    int idesc_slot = 0;
    if (e->iface_call) {
        idesc_slot = alloc_temp(8, 8);
        if (e->recv_mode == 1) gen_expr(e->recv);
        else if (e->recv_mode == 2) gen_addr(e->recv);
        else gen_expr(e->recv);
        emit_ins("movq %rax, " + std::to_string(-idesc_slot) + "(%rbp)");
    }
    auto spill_xmm = [&]() {
        if (!cur_func) return;
        for (Var* v : cur_func->vars) {
            if (!v->xmm_reg.empty()) emit_ins(std::string("mov") + fsfx(v->ty) + " " + v->xmm_reg + ", " + local_addr(v));
        }
    };
    auto restore_xmm = [&]() {
        if (!cur_func) return;
        for (Var* v : cur_func->vars) {
            if (!v->xmm_reg.empty()) emit_ins(std::string("mov") + fsfx(v->ty) + " " + local_addr(v) + ", " + v->xmm_reg);
        }
    };
    auto emit_call = [&]() {
        if (e->iface_call) {
            emit_ins("movq " + std::to_string(-idesc_slot) + "(%rbp), %r11");
            emit_ins("movq 8(%r11), %r11");
            if (protect) {
                uint32_t m = protect_slot_mask("itable", e->iface_slot);
                emit_ins("movl " + std::to_string(e->iface_slot * 4) + "(%r11), %r10d");
                if (protect_slot_mask("split-itable", e->iface_slot) & 1) {
                    uint32_t m1 = protect_slot_mask("imix", e->iface_slot);
                    uint32_t m2 = m ^ m1;
                    emit_ins("xorl $" + std::to_string((int64_t)(int32_t)m1) + ", %r10d");
                    emit_ins("xorl $" + std::to_string((int64_t)(int32_t)m2) + ", %r10d");
                } else {
                    emit_ins("xorl $" + std::to_string((int64_t)(int32_t)m) + ", %r10d");
                }
                emit_ins("xorl " + protect_rt_mask_label + "(%rip), %r10d");
                emit_ins("movslq %r10d, %r10");
                emit_ins("addq %r10, %r11");
            } else {
                emit_ins("movq " + std::to_string(e->iface_slot * 8) + "(%r11), %r11");
            }
            emit_ins("call *%r11");
        } else if (e->virtual_call) {
            emit_ins("movq " + std::to_string(-vrecv_slot) + "(%rbp), %r11");
            emit_ins("movq (%r11), %r11");
            if (protect) {
                uint32_t m = protect_slot_mask("vtable", e->virtual_slot);
                emit_ins("movl " + std::to_string(e->virtual_slot * 4) + "(%r11), %r10d");
                if (protect_slot_mask("split-vtable", e->virtual_slot) & 1) {
                    uint32_t m1 = protect_slot_mask("vmix", e->virtual_slot);
                    uint32_t m2 = m ^ m1;
                    emit_ins("xorl $" + std::to_string((int64_t)(int32_t)m1) + ", %r10d");
                    emit_ins("xorl $" + std::to_string((int64_t)(int32_t)m2) + ", %r10d");
                } else {
                    emit_ins("xorl $" + std::to_string((int64_t)(int32_t)m) + ", %r10d");
                }
                emit_ins("xorl " + protect_rt_mask_label + "(%rip), %r10d");
                emit_ins("movslq %r10d, %r10");
                emit_ins("addq %r10, %r11");
            } else {
                emit_ins("movq " + std::to_string(e->virtual_slot * 8) + "(%r11), %r11");
            }
            emit_ins("call *%r11");
        } else if (e->indirect) {
            if (is_closure_call) {
                emit_ins("movq " + std::to_string(-env_slot) + "(%rbp), %r10");
            }
            emit_ins("movq " + std::to_string(-target_slot) + "(%rbp), %r11");
            emit_ins("call *%r11");
        } else if (is_extern) {
            emit_ins("call " + cname + (freestanding ? "" : "@PLT"));
        } else {
            auto cit = f ? protect_call_slots.find(f) : protect_call_slots.end();
            if (protect && f && cit != protect_call_slots.end()) {
                emit_protected_call(f, false);
            } else {
                emit_ins("call " + cname);
            }
        }
    };
    int hidden = ret_agg ? 1 : 0;
    int recv_extra = e->recv_mode != 0 ? 1 : 0;
    size_t n = e->args.size();
    size_t total = n + (size_t)recv_extra + (size_t)hidden;
    int64_t ret_temp = 0;
    if (hidden) ret_temp = alloc_temp(type_size(ret_ty), type_align(ret_ty));
    auto gen_arg_value = [&](size_t j) {
        if (j == 0 && hidden) {
            emit_ins("leaq " + std::to_string(-ret_temp) + "(%rbp), %rax");
            return;
        }
        size_t k = j - (size_t)hidden;
        if (recv_extra && k == 0) {
            if (e->iface_call) {
                emit_ins("movq " + std::to_string(-idesc_slot) + "(%rbp), %rax");
                emit_ins("movq (%rax), %rax");
            } else if (e->virtual_call) emit_ins("movq " + std::to_string(-vrecv_slot) + "(%rbp), %rax");
            else if (e->recv_mode == 2) gen_addr(e->recv);
            else gen_expr(e->recv);
            return;
        }
        gen_expr(e->args[k - (size_t)recv_extra]);
    };
    auto arg_type_of = [&](size_t j) -> Type* {
        if (j == 0 && hidden) return make_ptr(ty_void());
        size_t k = j - (size_t)hidden;
        if (recv_extra && k == 0) return make_ptr(ty_int(true, 64));
        return e->args[k - (size_t)recv_extra]->ty;
    };
    bool has_float_arg = false;
    for (size_t j = 0; j < total; j++) {
        if (is_ftype(arg_type_of(j))) has_float_arg = true;
    }
    if (has_float_arg) {
        struct ArgPlan {
            bool fl;
            bool stk;
            int slot;
        };
        std::vector<ArgPlan> plan(total);
        int ni = 0;
        int nf = 0;
        int nstack_f = 0;
        for (size_t j = 0; j < total; j++) {
            bool fl = is_ftype(arg_type_of(j));
            if (fl) {
                if (nf < 8) {
                    plan[j] = {true, false, nf++};
                } else {
                    plan[j] = {true, true, nstack_f++};
                }
            } else {
                if (ni < 6) {
                    plan[j] = {false, false, ni++};
                } else {
                    plan[j] = {false, true, nstack_f++};
                }
            }
        }
        int used_xmm = nf;
        int S = nstack_f;
        int pad = (depth + S) & 1;
        if (pad) {
            emit_ins("subq $8, %rsp");
            depth++;
        }
        if (total > 0) {
            emit_ins("subq $" + std::to_string(8 * total) + ", %rsp");
            depth += (int)total;
        }
        int rslot = 0;
        int sslot = 0;
        for (size_t j = 0; j < total; j++) {
            gen_arg_value(j);
            int slot;
            if (plan[j].stk) slot = (int)(total - S) + (sslot++);
            else slot = rslot++;
            plan[j].slot = slot;
            if (plan[j].fl) {
                emit_ins(std::string("mov") + fsfx(arg_type_of(j)) + " %xmm0, " + std::to_string(8 * slot) + "(%rsp)");
            } else {
                emit_ins("movq %rax, " + std::to_string(8 * slot) + "(%rsp)");
            }
        }
        int gi = 0;
        int fi = 0;
        for (size_t j = 0; j < total; j++) {
            if (plan[j].stk) continue;
            if (plan[j].fl) {
                emit_ins(std::string("mov") + fsfx(arg_type_of(j)) + " " + std::to_string(8 * plan[j].slot) + "(%rsp), %xmm" + std::to_string(fi));
                fi++;
            } else {
                emit_ins("movq " + std::to_string(8 * plan[j].slot) + "(%rsp), " + ARG_REGS[gi]);
                gi++;
            }
        }
        if ((int)(total - S) > 0) {
            emit_ins("addq $" + std::to_string(8 * (total - S)) + ", %rsp");
            depth -= (int)(total - S);
        }
        emit_ins("movl $" + std::to_string(used_xmm) + ", %eax");
        spill_xmm();
        emit_call();
        int cleanup = S + pad;
        if (cleanup > 0) {
            emit_ins("addq $" + std::to_string(8 * cleanup) + ", %rsp");
            depth -= cleanup;
        }
        restore_xmm();
        if (hidden) emit_ins("leaq " + std::to_string(-ret_temp) + "(%rbp), %rax");
        else if (ret_ty->kind != TypeKind::Void) normalize(ret_ty);
        return;
    }
    if (total <= 6) {
        if (total == 1) {
            int pad = depth & 1;
            if (pad) {
                emit_ins("subq $8, %rsp");
                depth++;
            }
            gen_arg_value(0);
            emit_ins("movq %rax, %rdi");
            if (variadic) emit_ins("xorl %eax, %eax");
            spill_xmm();
            emit_call();
            if (pad) {
                emit_ins("addq $8, %rsp");
                depth--;
            }
            restore_xmm();
            if (hidden) emit_ins("leaq " + std::to_string(-ret_temp) + "(%rbp), %rax");
            else if (ret_ty->kind != TypeKind::Void) normalize(ret_ty);
            return;
        }
        size_t direct_count = 0;
        if (!recv_extra && !e->indirect) {
            while (direct_count < n && !simple_operand(e->args[n - 1 - direct_count]).empty()) direct_count++;
        }
        size_t push_count = total - direct_count;
        int pad = depth & 1;
        if (pad) {
            emit_ins("subq $8, %rsp");
            depth++;
        }
        for (size_t j = 0; j < total; j++) {
            gen_arg_value(j);
            if (j < push_count) push_rax();
            else emit_ins("movq %rax, " + std::string(ARG_REGS[j]));
        }
        for (int j = (int)push_count - 1; j >= 0; j--) pop_reg(ARG_REGS[j]);
        if (variadic) emit_ins("xorl %eax, %eax");
        spill_xmm();
        emit_call();
        if (pad) {
            emit_ins("addq $8, %rsp");
            depth--;
        }
        restore_xmm();
        if (hidden) emit_ins("leaq " + std::to_string(-ret_temp) + "(%rbp), %rax");
        else if (ret_ty->kind != TypeKind::Void) normalize(ret_ty);
        return;
    }
    size_t nreg = total < 6 ? total : 6;
    size_t nstack = total - nreg;
    int pad = (depth + (int)nstack) & 1;
    if (pad) {
        emit_ins("subq $8, %rsp");
        depth++;
    }
    emit_ins("subq $" + std::to_string(8 * total) + ", %rsp");
    depth += (int)total;
    for (size_t j = 0; j < total; j++) {
        gen_arg_value(j);
        emit_ins("movq %rax, " + std::to_string(8 * (total - 1 - j)) + "(%rsp)");
    }
    for (size_t i = 0; i + 1 < total - i; i++) {
        size_t j = total - 1 - i;
        emit_ins("movq " + std::to_string(8 * i) + "(%rsp), %rax");
        emit_ins("movq " + std::to_string(8 * j) + "(%rsp), %r10");
        emit_ins("movq %r10, " + std::to_string(8 * i) + "(%rsp)");
        emit_ins("movq %rax, " + std::to_string(8 * j) + "(%rsp)");
    }
    for (size_t i = 0; i < nreg; i++) {
        emit_ins("movq " + std::to_string(8 * i) + "(%rsp), " + ARG_REGS[i]);
    }
    if (nreg > 0) {
        emit_ins("addq $" + std::to_string(8 * nreg) + ", %rsp");
        depth -= (int)nreg;
    }
    if (variadic) emit_ins("xorl %eax, %eax");
    spill_xmm();
    emit_call();
    int cleanup = (int)(nstack + pad);
    if (cleanup > 0) {
        emit_ins("addq $" + std::to_string(8 * cleanup) + ", %rsp");
        depth -= cleanup;
    }
    restore_xmm();
    if (hidden) emit_ins("leaq " + std::to_string(-ret_temp) + "(%rbp), %rax");
    else if (ret_ty->kind != TypeKind::Void) normalize(ret_ty);
}

static bool emit_const_rax(Codegen& cg, uint64_t val) {
    int64_t sv = (int64_t)val;
    if (sv >= INT32_MIN && sv <= INT32_MAX) {
        if (sv == 0) cg.emit_ins("xorl %eax, %eax");
        else cg.emit_ins("movq $" + std::to_string(sv) + ", %rax");
    } else {
        cg.emit_ins("movabsq $" + std::to_string(sv) + ", %rax");
    }
    return true;
}

bool Codegen::gen_into_gpr(Expr* e, const std::string& dst) {
    if (!e || !e->ty || e->ty->kind != TypeKind::Int || e->ty->bits != 64) return false;
    if (e->cval.kind == ConstValue::Kind::Int) {
        int64_t sv = (int64_t)e->cval.val;
        if (sv >= INT32_MIN && sv <= INT32_MAX) emit_ins("movq $" + std::to_string(sv) + ", " + dst);
        else emit_ins("movabsq $" + std::to_string(sv) + ", " + dst);
        return true;
    }
    if (e->kind == ExprKind::Ident) {
        Var* v = e->var;
        if (!v) return false;
        if (!v->reg.empty()) {
            if (v->reg != dst) emit_ins("movq " + v->reg + ", " + dst);
            return true;
        }
        bool imm = false;
        std::string op = simple_operand(e, &imm);
        if (op.empty() || imm) return false;
        emit_ins("movq " + op + ", " + dst);
        return true;
    }
    if (e->kind == ExprKind::Unary) {
        if (e->uop == UnOp::Neg) {
            if (!gen_into_gpr(e->lhs, dst)) return false;
            emit_ins("negq " + dst);
            return true;
        }
        if (e->uop == UnOp::BitNot) {
            if (!gen_into_gpr(e->lhs, dst)) return false;
            emit_ins("notq " + dst);
            return true;
        }
        return false;
    }
    if (e->kind != ExprKind::Binary) return false;
    BinOp op = e->bop;
    Expr* lhs = e->lhs;
    Expr* rhs = e->rhs;
    if (op == BinOp::Shl || op == BinOp::Shr) {
        if (!gen_into_gpr(lhs, dst)) return false;
        bool rimm = false;
        std::string rop = simple_operand(rhs, &rimm);
        if (rop.empty()) return false;
        if (rimm && rhs->cval.kind == ConstValue::Kind::Int) {
            uint64_t cnt = rhs->cval.val & 63;
            const char* mn = op == BinOp::Shl ? "shlq" : (e->ty->is_signed ? "sarq" : "shrq");
            emit_ins(std::string(mn) + " $" + std::to_string(cnt) + ", " + dst);
            return true;
        }
        if (rop[0] == '%' || rop[0] == '(' || rop.find("(%") != std::string::npos) {
            if (rop != "%rcx") emit_ins("movq " + rop + ", %rcx");
            const char* mn = op == BinOp::Shl ? "salq" : (e->ty->is_signed ? "sarq" : "shrq");
            emit_ins(std::string(mn) + " %cl, " + dst);
            return true;
        }
        return false;
    }
    bool okop = (op == BinOp::Add || op == BinOp::Sub || op == BinOp::Mul ||
                 op == BinOp::BitAnd || op == BinOp::BitOr || op == BinOp::BitXor);
    if (!okop) return false;
    if (!lhs->ty || !rhs->ty || lhs->ty->kind != TypeKind::Int || rhs->ty->kind != TypeKind::Int ||
        lhs->ty->bits != 64 || rhs->ty->bits != 64) return false;
    bool comm = (op == BinOp::Add || op == BinOp::Mul || op == BinOp::BitAnd || op == BinOp::BitOr || op == BinOp::BitXor);
    auto emit_op = [&](const std::string& src, bool is_imm) -> bool {
        if (is_imm && (op == BinOp::Mul)) {
            emit_ins("imulq " + src + ", " + dst);
            return true;
        }
        const char* mn = "addq";
        if (op == BinOp::Sub) mn = "subq";
        else if (op == BinOp::Mul) mn = "imulq";
        else if (op == BinOp::BitAnd) mn = "andq";
        else if (op == BinOp::BitOr) mn = "orq";
        else if (op == BinOp::BitXor) mn = "xorq";
        emit_ins(std::string(mn) + " " + src + ", " + dst);
        return true;
    };
    bool limm = false, rimm = false;
    std::string ls = simple_operand(lhs, &limm);
    std::string rs = simple_operand(rhs, &rimm);
    if (comm && ls == dst) {
        if (rs.empty()) return false;
        return emit_op(rs, rimm);
    }
    if (comm && rs == dst) {
        if (ls.empty()) return false;
        return emit_op(ls, limm);
    }
    if (!comm && op == BinOp::Sub && ls == dst) {
        if (rs.empty()) return false;
        return emit_op(rs, rimm);
    }
    if (!ls.empty()) {
        if (rs == dst) return false;
        if (limm && lhs->cval.kind == ConstValue::Kind::Int) {
            int64_t sv = (int64_t)lhs->cval.val;
            if (sv >= INT32_MIN && sv <= INT32_MAX) emit_ins("movq $" + std::to_string(sv) + ", " + dst);
            else emit_ins("movabsq $" + std::to_string(sv) + ", " + dst);
        } else {
            emit_ins("movq " + ls + ", " + dst);
        }
        if (rs.empty()) return false;
        return emit_op(rs, rimm);
    }
    if (!rs.empty()) {
        if (rs == dst) return false;
        if (!gen_into_gpr(lhs, dst)) return false;
        return emit_op(rs, rimm);
    }
    return false;
}

void Codegen::gen_assign(Expr* e, bool want_value) {
    if (e->aop != AssignOp::Assign && is_ftype(e->lhs->ty) && e->lhs->kind == ExprKind::Ident &&
        e->lhs->var && !e->lhs->var->xmm_reg.empty()) {
        Type* lt = e->lhs->ty;
        const char* sfx = fsfx(lt);
        gen_expr(e->rhs);
        const char* mn = "add";
        if (e->aop == AssignOp::Sub) mn = "sub";
        else if (e->aop == AssignOp::Mul) mn = "mul";
        else if (e->aop == AssignOp::Div) mn = "div";
        emit_ins(std::string(mn) + sfx + " %xmm0, " + e->lhs->var->xmm_reg);
        if (want_value) emit_ins(std::string("mov") + sfx + " " + e->lhs->var->xmm_reg + ", %xmm0");
        return;
    }
    if (e->aop != AssignOp::Assign && is_ftype(e->lhs->ty)) {
        Type* lt = e->lhs->ty;
        const char* sfx = fsfx(lt);
        gen_addr(e->lhs);
        push_rax();
        load_from_rax(lt);
        emit_ins("subq $8, %rsp");
        emit_ins("movsd %xmm0, (%rsp)");
        depth++;
        gen_expr(e->rhs);
        emit_ins(std::string("mov") + sfx + " %xmm0, %xmm1");
        emit_ins("movsd (%rsp), %xmm0");
        emit_ins("addq $8, %rsp");
        depth--;
        const char* mn = "add";
        if (e->aop == AssignOp::Sub) mn = "sub";
        else if (e->aop == AssignOp::Mul) mn = "mul";
        else if (e->aop == AssignOp::Div) mn = "div";
        emit_ins(std::string(mn) + sfx + " %xmm1, %xmm0");
        pop_reg("%r8");
        emit_ins(std::string("mov") + sfx + " %xmm0, (%r8)");
        return;
    }
    if (e->aop == AssignOp::Assign && e->lhs->kind == ExprKind::Ident && e->lhs->var &&
        !e->lhs->var->is_global && is_ftype(e->lhs->ty)) {
        std::string rs = simple_float_operand(*this, e->rhs);
        if (!e->lhs->var->xmm_reg.empty() && !rs.empty()) {
            if (rs != e->lhs->var->xmm_reg) {
                emit_ins(std::string("mov") + fsfx(e->lhs->ty) + " " + rs + ", " + e->lhs->var->xmm_reg);
            }
            return;
        }
        gen_expr(e->rhs);
        if (!e->lhs->var->xmm_reg.empty()) {
            emit_ins(std::string("mov") + fsfx(e->lhs->ty) + " %xmm0, " + e->lhs->var->xmm_reg);
        } else {
            emit_ins(std::string("mov") + fsfx(e->lhs->ty) + " %xmm0, " + local_addr(e->lhs->var));
        }
        return;
    }
    if (e->aop == AssignOp::Assign && e->lhs->kind == ExprKind::Index) {
        Expr* idx = e->lhs;
        Expr* base = idx->lhs;
        if (base->kind == ExprKind::Ident && base->ty->kind == TypeKind::Array && base->var &&
            !base->var->is_global && !base->var->is_const && !is_aggregate_type(idx->ty) && !is_ftype(idx->ty)) {
            Var* v = base->var;
            int64_t esz = type_size(idx->ty);
            if (esz == 1 || esz == 2 || esz == 4 || esz == 8) {
                Expr* rhs = e->rhs;
                std::string rop;
                bool is_imm = false;
                uint64_t imm_val = 0;
                bool ok = false;
                if (rhs->cval.kind == ConstValue::Kind::Int) {
                    imm_val = rhs->cval.val;
                    int64_t sv = (int64_t)imm_val;
                    if (esz == 8) {
                        if (sv >= INT32_MIN && sv <= INT32_MAX) {
                            rop = "$" + std::to_string(sv);
                            is_imm = true;
                            ok = true;
                        }
                    } else {
                        rop = "$" + std::to_string((int64_t)(int32_t)(uint32_t)imm_val);
                        is_imm = true;
                        ok = true;
                    }
                } else if (rhs->cval.kind == ConstValue::Kind::Ptr && esz == 8 && rhs->cval.sym.empty()) {
                    int64_t sv = rhs->cval.addend;
                    if (sv >= INT32_MIN && sv <= INT32_MAX) {
                        imm_val = (uint64_t)sv;
                        rop = "$" + std::to_string(sv);
                        is_imm = true;
                        ok = true;
                    }
                } else if (esz == 8) {
                    bool imm = false;
                    rop = simple_operand(rhs, &imm);
                    if (!rop.empty() && !imm && rop[0] == '%') ok = true;
                }
                if (ok) {
                    std::string suffix = esz == 1 ? "b" : esz == 2 ? "w" : esz == 4 ? "l" : "q";
                    Expr* ix = idx->rhs;
                    std::string breg = array_base_of(*this, v);
                    if (ix->cval.kind == ConstValue::Kind::Int) {
                        if (!breg.empty()) {
                            int64_t disp = (int64_t)ix->cval.val * esz;
                            emit_ins("mov" + suffix + " " + rop + ", " + std::to_string(disp) + "(" + breg + ")");
                        } else {
                            int64_t disp = (int64_t)ix->cval.val * esz - v->offset;
                            emit_ins("mov" + suffix + " " + rop + ", " + std::to_string(disp) + "(%rbp)");
                        }
                    } else {
                        std::string idxreg = "%rax";
                        if (ix->kind == ExprKind::Ident && ix->var && !ix->var->reg.empty()) {
                            idxreg = ix->var->reg;
                        } else {
                            gen_expr(ix);
                        }
                        if (!breg.empty()) {
                            emit_ins("mov" + suffix + " " + rop + ", (" + breg + "," + idxreg + "," + std::to_string(esz) + ")");
                        } else {
                            emit_ins("mov" + suffix + " " + rop + ", " + std::to_string(-v->offset) + "(%rbp," + idxreg + "," + std::to_string(esz) + ")");
                        }
                    }
                    if (want_value) {
                        if (is_imm) {
                            emit_const_rax(*this, imm_val);
                        } else {
                            emit_ins("movq " + rop + ", %rax");
                        }
                    }
                    return;
                }
            }
        }
    }
    Var* rv = nullptr;
    if (e->lhs->kind == ExprKind::Ident && e->lhs->var && !e->lhs->var->reg.empty()) rv = e->lhs->var;
    if (rv && e->aop == AssignOp::Assign) {
        if (rv->ty->kind == TypeKind::Int && rv->ty->bits == 64 && gen_into_gpr(e->rhs, rv->reg)) {
            if (want_value) emit_ins("movq " + rv->reg + ", %rax");
            return;
        }
        bool did = false;
        if (e->rhs->kind == ExprKind::Binary && rv->ty->kind == TypeKind::Int && rv->ty->bits == 64 &&
            e->rhs->ty && e->rhs->ty->kind == TypeKind::Int && e->rhs->ty->bits == 64) {
            BinOp op = e->rhs->bop;
            bool okop = (op == BinOp::Add || op == BinOp::Sub || op == BinOp::Mul ||
                         op == BinOp::BitAnd || op == BinOp::BitOr || op == BinOp::BitXor);
            bool li = false, ri = false;
            std::string lop = simple_operand(e->rhs->lhs, &li);
            std::string rop = simple_operand(e->rhs->rhs, &ri);
            if (okop && !lop.empty() && !rop.empty()) {
                bool lop_is_dst = (lop == rv->reg);
                bool conflict = false;
                if (!lop_is_dst && (lop.find(rv->reg) != std::string::npos || rop.find(rv->reg) != std::string::npos)) conflict = true;
                if (lop_is_dst && rop.find(rv->reg) != std::string::npos && rop != rv->reg) conflict = true;
                if (!conflict) {
                    if (!lop_is_dst) emit_ins("movq " + lop + ", " + rv->reg);
                    if (op == BinOp::Add) emit_ins("addq " + rop + ", " + rv->reg);
                    else if (op == BinOp::Sub) emit_ins("subq " + rop + ", " + rv->reg);
                    else if (op == BinOp::Mul) emit_ins("imulq " + rop + ", " + rv->reg);
                    else if (op == BinOp::BitAnd) emit_ins("andq " + rop + ", " + rv->reg);
                    else if (op == BinOp::BitOr) emit_ins("orq " + rop + ", " + rv->reg);
                    else if (op == BinOp::BitXor) emit_ins("xorq " + rop + ", " + rv->reg);
                    if (want_value) emit_ins("movq " + rv->reg + ", %rax");
                    did = true;
                }
            }
        }
        if (!did) {
            gen_expr(e->rhs);
            emit_ins("movq %rax, " + rv->reg);
        }
        return;
    }
    if (rv && e->aop != AssignOp::Assign && e->aop != AssignOp::Div && e->aop != AssignOp::Mod &&
        e->aop != AssignOp::Shl && e->aop != AssignOp::Shr && e->aop != AssignOp::Assign &&
        type_size(rv->ty) == 8 && (rv->ty->kind == TypeKind::Int || rv->ty->kind == TypeKind::Ptr)) {
        bool ri = false;
        std::string rop = simple_operand(e->rhs, &ri);
        if (rop.empty()) {
            gen_expr(e->rhs);
            if (e->aop == AssignOp::Add) emit_ins("addq %rax, " + rv->reg);
            else if (e->aop == AssignOp::Sub) emit_ins("subq %rax, " + rv->reg);
            else if (e->aop == AssignOp::Mul) emit_ins("imulq %rax, " + rv->reg);
            else if (e->aop == AssignOp::BitAnd) emit_ins("andq %rax, " + rv->reg);
            else if (e->aop == AssignOp::BitOr) emit_ins("orq %rax, " + rv->reg);
            else if (e->aop == AssignOp::BitXor) emit_ins("xorq %rax, " + rv->reg);
            if (want_value) emit_ins("movq " + rv->reg + ", %rax");
            return;
        }
    }
    if (rv) {
        Type* lt = rv->ty;
        Expr* r = e->rhs;
        if (lt->kind == TypeKind::Ptr) {
            gen_expr(r);
            scale_rax(*this, type_size(lt->base));
            emit_ins("movq %rax, %rcx");
            emit_ins("movq " + rv->reg + ", %rax");
            emit_ins(std::string(e->aop == AssignOp::Add ? "addq" : "subq") + " %rcx, %rax");
            emit_ins("movq %rax, " + rv->reg);
            return;
        }
        if (e->aop == AssignOp::Shl || e->aop == AssignOp::Shr) {
            bool imm = false;
            std::string rop = simple_operand(r, &imm);
            if (!rop.empty()) {
                emit_ins("movq " + rop + ", %rcx");
            } else {
                gen_expr(r);
                emit_ins("movq %rax, %rcx");
            }
            emit_ins("movq " + rv->reg + ", %rax");
            std::string mn = e->aop == AssignOp::Shl ? "salq" : (lt->is_signed ? "sarq" : "shrq");
            emit_ins(mn + " %cl, %rax");
            normalize(lt);
            emit_ins("movq %rax, " + rv->reg);
            return;
        }
        int64_t lsz = type_size(lt);
        if (lsz == 8 && (lt->kind == TypeKind::Int || lt->kind == TypeKind::Ptr) &&
            (e->aop == AssignOp::Add || e->aop == AssignOp::Sub || e->aop == AssignOp::Mul ||
             e->aop == AssignOp::BitAnd || e->aop == AssignOp::BitOr || e->aop == AssignOp::BitXor)) {
            bool imm = false;
            std::string rop = simple_operand(r, &imm);
            if (!rop.empty()) {
                std::string mn = "addq";
                if (e->aop == AssignOp::Sub) mn = "subq";
                else if (e->aop == AssignOp::Mul) mn = "imulq";
                else if (e->aop == AssignOp::BitAnd) mn = "andq";
                else if (e->aop == AssignOp::BitOr) mn = "orq";
                else if (e->aop == AssignOp::BitXor) mn = "xorq";
                emit_ins(mn + " " + rop + ", " + rv->reg);
                if (want_value) emit_ins("movq " + rv->reg + ", %rax");
                return;
            }
        }
        gen_expr(r);
        emit_ins("movq %rax, %rcx");
        emit_ins("movq " + rv->reg + ", %rax");
        if (e->aop == AssignOp::Div || e->aop == AssignOp::Mod) {
            if (lt->is_signed) {
                emit_ins("cqto");
                emit_ins("idivq %rcx");
            } else {
                emit_ins("xorl %edx, %edx");
                emit_ins("divq %rcx");
            }
            if (e->aop == AssignOp::Mod) emit_ins("movq %rdx, %rax");
        } else {
            BinOp bo = BinOp::Add;
            switch (e->aop) {
                case AssignOp::Add: bo = BinOp::Add; break;
                case AssignOp::Sub: bo = BinOp::Sub; break;
                case AssignOp::Mul: bo = BinOp::Mul; break;
                case AssignOp::BitAnd: bo = BinOp::BitAnd; break;
                case AssignOp::BitOr: bo = BinOp::BitOr; break;
                case AssignOp::BitXor: bo = BinOp::BitXor; break;
                default: break;
            }
            emit_op_rax_rcx(bo, lt);
        }
        normalize(lt);
        emit_ins("movq %rax, " + rv->reg);
        return;
    }
    if (e->aop == AssignOp::Assign) {
        gen_addr(e->lhs);
        push_rax();
        gen_store_to(e->lhs->ty, e->rhs);
        return;
    }
    Type* lt = e->lhs->ty;
    gen_addr(e->lhs);
    push_rax();
    load_from_rax(lt);
    push_rax();
    Expr* r = e->rhs;
    if (lt->kind == TypeKind::Ptr) {
        gen_expr(r);
        scale_rax(*this, type_size(lt->base));
        emit_ins("movq %rax, %rcx");
        pop_reg("%rax");
        pop_reg("%r8");
        emit_ins(std::string(e->aop == AssignOp::Add ? "addq" : "subq") + " %rcx, %rax");
        store_to_reg(*this, lt, "%r8");
        return;
    }
    if (e->aop == AssignOp::Shl || e->aop == AssignOp::Shr) {
        bool imm = false;
        std::string rop = simple_operand(r, &imm);
        if (!rop.empty()) {
            emit_ins("movq " + rop + ", %rcx");
        } else {
            emit_ins("pushq %rax");
            depth++;
            gen_expr(r);
            emit_ins("movq %rax, %rcx");
            pop_reg("%rax");
        }
        pop_reg("%r9");
        pop_reg("%r8");
        std::string mn = e->aop == AssignOp::Shl ? "salq" : (lt->is_signed ? "sarq" : "shrq");
        emit_ins(mn + " %cl, %rax");
        normalize(lt);
        store_to_reg(*this, lt, "%r8");
        return;
    }
    gen_expr(r);
    emit_ins("movq %rax, %rcx");
    pop_reg("%rax");
    pop_reg("%r8");
    if (e->aop == AssignOp::Div || e->aop == AssignOp::Mod) {
        if (lt->is_signed) {
            emit_ins("cqto");
            emit_ins("idivq %rcx");
        } else {
            emit_ins("xorl %edx, %edx");
            emit_ins("divq %rcx");
        }
        if (e->aop == AssignOp::Mod) emit_ins("movq %rdx, %rax");
    } else {
        BinOp bo = BinOp::Add;
        switch (e->aop) {
            case AssignOp::Add: bo = BinOp::Add; break;
            case AssignOp::Sub: bo = BinOp::Sub; break;
            case AssignOp::Mul: bo = BinOp::Mul; break;
            case AssignOp::BitAnd: bo = BinOp::BitAnd; break;
            case AssignOp::BitOr: bo = BinOp::BitOr; break;
            case AssignOp::BitXor: bo = BinOp::BitXor; break;
            default: break;
        }
        emit_op_rax_rcx(bo, lt);
    }
    normalize(lt);
    store_to_reg(*this, lt, "%r8");
}

void Codegen::gen_aggregate_into_at(int64_t offset, Type* t, Expr* value) {
    (void)offset;
    (void)t;
    (void)value;
}

void Codegen::gen_store_to(Type* t, Expr* value) {
    if (t->kind == TypeKind::Array && value->kind == ExprKind::ArrayLit && value->repeat &&
        type_size(t->base) == 1 && value->lhs->cval.kind == ConstValue::Kind::Int) {
        pop_reg("%rdi");
        uint8_t bv = (uint8_t)value->lhs->cval.val;
        emit_ins("movb $" + std::to_string((int)bv) + ", %al");
        if (value->repeat_count <= INT32_MAX) {
            emit_ins("movq $" + std::to_string(value->repeat_count) + ", %rcx");
        } else {
            emit_ins("movabsq $" + std::to_string(value->repeat_count) + ", %rcx");
        }
        emit_ins("rep stosb");
        return;
    }
    if (t->kind == TypeKind::Array && value->kind == ExprKind::StrLit) {
        int64_t n = type_size(t);
        int64_t len = (int64_t)value->sval.size() + 1;
        pop_reg("%rdi");
        emit_ins("movq %rdi, %r8");
        emit_ins("xorl %eax, %eax");
        emit_ins("movq $" + std::to_string(n) + ", %rcx");
        emit_ins("rep stosb");
        emit_ins("movq %r8, %rdi");
        emit_ins("leaq " + value->label + "(%rip), %rsi");
        emit_ins("movq $" + std::to_string(len) + ", %rcx");
        emit_ins("rep movsb");
        emit_ins("movq %r8, %rax");
        return;
    }
    if (!is_aggregate_type(t)) {
        gen_expr(value);
        pop_reg("%rcx");
        store_to_rcx(t);
        return;
    }
    if (value->kind == ExprKind::StructLit || value->kind == ExprKind::ArrayLit) {
        pop_reg("%rax");
        int64_t slot = alloc_temp(8, 8);
        emit_ins("movq %rax, " + std::to_string(-slot) + "(%rbp)");
        std::string base = std::to_string(-slot) + "(%rbp)";
        std::function<void(int64_t, Type*, Expr*)> emit_leaf = [&](int64_t add, Type* ft, Expr* fv) {
            if (ft->kind == TypeKind::Array && fv->kind == ExprKind::StrLit) {
                emit_ins("movq " + base + ", %rax");
                if (add != 0) emit_ins("addq $" + std::to_string(add) + ", %rax");
                push_rax();
                gen_store_to(ft, fv);
                return;
            }
            if (!is_aggregate_type(ft)) {
                emit_ins("movq " + base + ", %rax");
                if (add != 0) emit_ins("addq $" + std::to_string(add) + ", %rax");
                push_rax();
                gen_store_to(ft, fv);
                return;
            }
            if (fv->kind == ExprKind::StructLit) {
                StructDef* sd = ft->sdef;
                if (sd->has_vtable) {
                    emit_ins("movq " + base + ", %rax");
                    if (add != 0) emit_ins("addq $" + std::to_string(add) + ", %rax");
                    emit_ins("leaq " + vtable_label(sd) + "(%rip), %rcx");
                    emit_ins("movq %rcx, (%rax)");
                }
                for (size_t i = 0; i < fv->args.size(); i++) {
                    emit_leaf(add + sd->fields[i].offset, sd->fields[i].ty, fv->args[i]);
                }
                return;
            }
            if (fv->kind == ExprKind::ArrayLit) {
                if (fv->repeat) {
                    int64_t esz = type_size(ft->base);
                    int64_t ptr_slot = alloc_temp(8, 8);
                    int64_t ctr_slot = alloc_temp(8, 8);
                    std::string ps = std::to_string(-ptr_slot) + "(%rbp)";
                    std::string cs = std::to_string(-ctr_slot) + "(%rbp)";
                    emit_ins("movq " + base + ", %rax");
                    if (add != 0) emit_ins("addq $" + std::to_string(add) + ", %rax");
                    emit_ins("movq %rax, " + ps);
                    emit_ins("movq $0, " + cs);
                    std::string lloop = new_label("rep");
                    std::string lend = new_label("rep_end");
                    emit(lloop + ":");
                    emit_ins("movq " + cs + ", %rax");
                    if (fv->repeat_count <= INT32_MAX) {
                        emit_ins("cmpq $" + std::to_string(fv->repeat_count) + ", %rax");
                    } else {
                        emit_ins("movabsq $" + std::to_string(fv->repeat_count) + ", %rcx");
                        emit_ins("cmpq %rcx, %rax");
                    }
                    emit_ins("jge " + lend);
                    if (is_aggregate_type(ft->base)) {
                        gen_expr(fv->lhs);
                        emit_ins("movq %rax, %rsi");
                        emit_ins("movq " + ps + ", %rdi");
                        emit_ins("movq $" + std::to_string(esz) + ", %rcx");
                        emit_ins("rep movsb");
                    } else {
                        gen_expr(fv->lhs);
                        emit_ins("movq " + ps + ", %rcx");
                        store_to_reg(*this, ft->base, "%rcx");
                    }
                    emit_ins("addq $" + std::to_string(esz) + ", " + ps);
                    emit_ins("incq " + cs);
                    emit_ins("jmp " + lloop);
                    emit(lend + ":");
                    return;
                }
                for (size_t i = 0; i < fv->args.size(); i++) {
                    emit_leaf(add + (int64_t)i * type_size(ft->base), ft->base, fv->args[i]);
                }
                return;
            }
            emit_ins("movq " + base + ", %rax");
            if (add != 0) emit_ins("addq $" + std::to_string(add) + ", %rax");
            push_rax();
            gen_store_to(ft, fv);
        };
        emit_leaf(0, t, value);
        return;
    }
    gen_expr(value);
    pop_reg("%rdi");
    emit_ins("movq %rdi, %r8");
    emit_ins("movq %rax, %rsi");
    emit_ins("movq $" + std::to_string(type_size(t)) + ", %rcx");
    emit_ins("rep movsb");
    emit_ins("movq %r8, %rax");
}

void Codegen::gen_addr(Expr* e) {
    switch (e->kind) {
        case ExprKind::Ident: {
            Var* v = e->var;
            if (v->is_global && v->is_extern) emit_ins("movq " + v->label + "@GOTPCREL(%rip), %rax");
            else if (v->is_global) emit_ins("leaq " + global_addr(v) + ", %rax");
            else emit_ins("leaq " + local_addr(v) + ", %rax");
            return;
        }
        case ExprKind::Deref:
        case ExprKind::AddrOf:
            gen_expr(e->lhs);
            return;
        case ExprKind::Index: {
            Expr* base = e->lhs;
            if (base->ty->kind == TypeKind::Slice) {
                gen_expr(base);
                emit_ins("movq (%rax), %rax");
                push_rax();
                gen_expr(e->rhs);
                scale_rax(*this, type_size(e->ty));
                emit_ins("popq %rcx");
                depth--;
                emit_ins("addq %rcx, %rax");
                return;
            }
            if (base->kind == ExprKind::Ident && base->ty->kind == TypeKind::Array && base->var && !base->var->is_global && !base->var->is_const) {
                Var* v = base->var;
                int64_t esz = type_size(e->ty);
                std::string breg = array_base_of(*this, v);
                if (e->rhs->cval.kind == ConstValue::Kind::Int) {
                    if (!breg.empty()) {
                        int64_t disp = (int64_t)e->rhs->cval.val * esz;
                        emit_ins("leaq " + std::to_string(disp) + "(" + breg + "), %rax");
                    } else {
                        int64_t disp = (int64_t)e->rhs->cval.val * esz - v->offset;
                        emit_ins("leaq " + std::to_string(disp) + "(%rbp), %rax");
                    }
                    return;
                }
                if (esz == 1 || esz == 2 || esz == 4 || esz == 8) {
                    gen_expr(e->rhs);
                    if (!breg.empty()) {
                        emit_ins("leaq (" + breg + ",%rax," + std::to_string(esz) + "), %rax");
                    } else {
                        emit_ins("leaq " + std::to_string(-v->offset) + "(%rbp,%rax," + std::to_string(esz) + "), %rax");
                    }
                    return;
                }
            }
            if (base->ty->kind == TypeKind::Array) {
                if (base->lvalue) gen_addr(base);
                else gen_expr(base);
            } else {
                gen_expr(base);
            }
            push_rax();
            gen_expr(e->rhs);
            scale_rax(*this, type_size(e->ty));
            emit_ins("popq %rcx");
            depth--;
            emit_ins("addq %rcx, %rax");
            return;
        }
        case ExprKind::Member: {
            Expr* base = e->lhs;
            if (base->ty->kind == TypeKind::Ptr) {
                gen_expr(base);
            } else if (base->lvalue) {
                gen_addr(base);
            } else {
                gen_expr(base);
            }
            if (e->mem_offset != 0) emit_ins("addq $" + std::to_string(e->mem_offset) + ", %rax");
            return;
        }
        default:
            fail(e->loc, "internal error: expression is not addressable");
    }
}

void Codegen::gen_expr(Expr* e) {
    emit_loc(e->loc);
    if (e->fn_as_closure) {
        int64_t off = alloc_temp(16, 8);
        Type* saved_ty = e->ty;
        if (e->fn_src_ty) e->ty = e->fn_src_ty;
        e->fn_as_closure = false;
        gen_expr(e);
        e->fn_as_closure = true;
        e->ty = saved_ty;
        emit_ins("movq %rax, " + std::to_string(-off) + "(%rbp)");
        emit_ins("movq $0, " + std::to_string(-(off - 8)) + "(%rbp)");
        emit_ins("leaq " + std::to_string(-off) + "(%rbp), %rax");
        return;
    }
    if (e->cval.kind == ConstValue::Kind::Float) {
        uint64_t b = (e->ty && e->ty->kind == TypeKind::Float && e->ty->bits == 32)
            ? (uint64_t)float_bits((float)e->cval.fval) : (uint64_t)double_bits(e->cval.fval);
        emit_float_bits(*this, e->ty, b, "%xmm0");
        return;
    }
    if (e->cval.kind == ConstValue::Kind::Int) {
        int64_t sv = (int64_t)e->cval.val;
        if (sv >= INT32_MIN && sv <= INT32_MAX) {
            if (sv == 0) emit_ins("xorl %eax, %eax");
            else emit_ins("movq $" + std::to_string(sv) + ", %rax");
        } else {
            emit_ins("movabsq $" + std::to_string(sv) + ", %rax");
        }
        return;
    }
    if (e->cval.kind == ConstValue::Kind::Ptr) {
        if (e->need_got && !e->cval.sym.empty()) {
            emit_ins("movq " + map_symbol_name(e->cval.sym) + "@GOTPCREL(%rip), %rax");
            if (e->cval.addend != 0) emit_ins("addq $" + std::to_string(e->cval.addend) + ", %rax");
            return;
        }
        if (e->cval.sym.empty()) {
            int64_t a = e->cval.addend;
            if (a == 0) emit_ins("xorl %eax, %eax");
            else if (a >= INT32_MIN && a <= INT32_MAX) emit_ins("movq $" + std::to_string(a) + ", %rax");
            else emit_ins("movabsq $" + std::to_string(a) + ", %rax");
        } else {
            emit_ins("leaq " + map_symbol_name(e->cval.sym) + (e->cval.addend != 0 ? (e->cval.addend > 0 ? "+" + std::to_string(e->cval.addend) : std::to_string(e->cval.addend)) : "") + "(%rip), %rax");
        }
        return;
    }
    switch (e->kind) {
        case ExprKind::FloatLit: {
            if (e->ty && e->ty->bits == 32) {
                uint32_t b = float_bits((float)e->fval);
                emit_ins("movl $" + std::to_string((int64_t)b) + ", %eax");
                emit_ins("movd %eax, %xmm0");
            } else {
                uint64_t b = double_bits(e->fval);
                emit_ins("movabsq $" + std::to_string((int64_t)b) + ", %rax");
                emit_ins("movq %rax, %xmm0");
            }
            return;
        }
        case ExprKind::Ident: {
            Var* v = e->var;
            if (is_ftype(v->ty)) {
                if (!v->xmm_reg.empty()) {
                    emit_ins(std::string("mov") + fsfx(v->ty) + " " + v->xmm_reg + ", %xmm0");
                } else if (v->is_global && v->is_extern) {
                    gen_addr(e);
                    emit_ins(std::string("mov") + fsfx(v->ty) + " (%rax), %xmm0");
                } else if (v->is_global) {
                    emit_ins(std::string("mov") + fsfx(v->ty) + " " + global_addr(v) + ", %xmm0");
                } else {
                    emit_ins(std::string("mov") + fsfx(v->ty) + " " + local_addr(v) + ", %xmm0");
                }
                return;
            }
            if (is_aggregate_type(v->ty)) {
                if (v->is_global && v->is_extern) emit_ins("movq " + v->label + "@GOTPCREL(%rip), %rax");
                else if (v->is_global) emit_ins("leaq " + global_addr(v) + ", %rax");
                else emit_ins("leaq " + local_addr(v) + ", %rax");
                return;
            }
            if (!v->reg.empty()) {
                if (v->reg == "%rax") {
                } else {
                    emit_ins("movq " + v->reg + ", %rax");
                }
                return;
            }
            if (v->is_global && v->is_extern) {
                gen_addr(e);
                load_from_rax(v->ty);
                return;
            }
            emit_load_mem_ins(out, v->ty, v->is_global ? global_addr(v) : local_addr(v));
            return;
        }
        case ExprKind::Deref:
            gen_expr(e->lhs);
            if (e->ty->kind != TypeKind::Func) load_from_rax(e->ty);
            return;
        case ExprKind::Index: {
            Expr* base = e->lhs;
            if (base->kind == ExprKind::Ident && base->ty->kind == TypeKind::Array && base->var && !base->var->is_global && !base->var->is_const) {
                Var* v = base->var;
                int64_t esz = type_size(e->ty);
                std::string breg = array_base_of(*this, v);
                if (!is_aggregate_type(e->ty) && !is_ftype(e->ty)) {
                    if (e->rhs->cval.kind == ConstValue::Kind::Int) {
                        if (!breg.empty()) {
                            int64_t disp = (int64_t)e->rhs->cval.val * esz;
                            emit_load_mem_ins(out, e->ty, std::to_string(disp) + "(" + breg + ")");
                        } else {
                            int64_t disp = (int64_t)e->rhs->cval.val * esz - v->offset;
                            emit_load_mem_ins(out, e->ty, std::to_string(disp) + "(%rbp)");
                        }
                        return;
                    }
                    if (esz == 1 || esz == 2 || esz == 4 || esz == 8) {
                        Expr* ix = e->rhs;
                        if (ix->kind == ExprKind::Ident && ix->var && !ix->var->reg.empty()) {
                            if (!breg.empty()) {
                                emit_load_mem_ins(out, e->ty, "(" + breg + "," + ix->var->reg + "," + std::to_string(esz) + ")");
                            } else {
                                emit_load_mem_ins(out, e->ty, std::to_string(-v->offset) + "(%rbp," + ix->var->reg + "," + std::to_string(esz) + ")");
                            }
                            return;
                        }
                        gen_expr(e->rhs);
                        if (!breg.empty()) {
                            emit_load_mem_ins(out, e->ty, "(" + breg + ",%rax," + std::to_string(esz) + ")");
                        } else {
                            emit_load_mem_ins(out, e->ty, std::to_string(-v->offset) + "(%rbp,%rax," + std::to_string(esz) + ")");
                        }
                        return;
                    }
                }
            }
            gen_addr(e);
            load_from_rax(e->ty);
            return;
        }
        case ExprKind::Member:
            if (e->edef) {
                gen_tagged_init(e);
                return;
            }
            gen_addr(e);
            load_from_rax(e->ty);
            return;
        case ExprKind::AddrOf:
            gen_addr(e->lhs);
            return;
        case ExprKind::Unary: {
            gen_expr(e->lhs);
            if (is_ftype(e->ty) && e->uop == UnOp::Neg) {
                if (e->ty->bits == 32) {
                    emit_ins("movd %xmm0, %eax");
                    emit_ins("xorl $-2147483648, %eax");
                    emit_ins("movd %eax, %xmm0");
                } else {
                    emit_ins("movq %xmm0, %rax");
                    emit_ins("movabsq $-9223372036854775808, %rcx");
                    emit_ins("xorq %rcx, %rax");
                    emit_ins("movq %rax, %xmm0");
                }
                return;
            }
            if (e->uop == UnOp::Neg) {
                emit_ins("negq %rax");
                normalize(e->ty);
            } else if (e->uop == UnOp::Not) {
                emit_ins("xorq $1, %rax");
            } else {
                emit_ins("notq %rax");
                normalize(e->ty);
            }
            return;
        }
        case ExprKind::Cast:
            gen_cast(e);
            return;
        case ExprKind::Binary:
            gen_binary(e);
            return;
        case ExprKind::Assign:
            gen_assign(e);
            return;
        case ExprKind::Call:
            if (e->edef) gen_tagged_init(e);
            else if (e->is_syscall) gen_syscall(e);
            else gen_call(e);
            return;
        case ExprKind::SliceExpr: {
            Type* bt = e->lhs->ty;
            int64_t esz = type_size(e->ty->base);
            int64_t desc = alloc_temp(16, 8);
            int64_t tptr = alloc_temp(8, 8);
            int64_t tlo = alloc_temp(8, 8);
            gen_expr(e->lhs);
            if (bt->kind == TypeKind::Slice) emit_ins("movq (%rax), %rax");
            emit_ins("movq %rax, " + std::to_string(-tptr) + "(%rbp)");
            gen_expr(e->rhs);
            emit_ins("movq %rax, " + std::to_string(-tlo) + "(%rbp)");
            gen_expr(e->rhs2);
            emit_ins("movq " + std::to_string(-tlo) + "(%rbp), %rcx");
            emit_ins("subq %rcx, %rax");
            emit_ins("movq %rax, " + std::to_string(-(desc - 8)) + "(%rbp)");
            emit_ins("movq " + std::to_string(-tlo) + "(%rbp), %rax");
            scale_rax(*this, esz);
            emit_ins("addq " + std::to_string(-tptr) + "(%rbp), %rax");
            emit_ins("movq %rax, " + std::to_string(-desc) + "(%rbp)");
            emit_ins("leaq " + std::to_string(-desc) + "(%rbp), %rax");
            return;
        }
        case ExprKind::InterfaceWrap: {
            int64_t off = alloc_temp(16, 8);
            Expr* inner = e->lhs;
            bool isnull = !inner || inner->kind == ExprKind::NullLit || (inner->ty && inner->ty->kind == TypeKind::Null);
            if (isnull) {
                emit_ins("movq $0, " + std::to_string(-off) + "(%rbp)");
                emit_ins("movq $0, " + std::to_string(-(off - 8)) + "(%rbp)");
            } else {
                gen_expr(inner);
                emit_ins("movq %rax, " + std::to_string(-off) + "(%rbp)");
                StructDef* cls = inner->ty->base->sdef;
                StructDef* iface = e->sdef;
                emit_ins("leaq " + itable_label(cls, iface) + "(%rip), %rax");
                emit_ins("movq %rax, " + std::to_string(-(off - 8)) + "(%rbp)");
            }
            emit_ins("leaq " + std::to_string(-off) + "(%rbp), %rax");
            return;
        }
        case ExprKind::Lambda: {
            Func* f = e->func;
            if (!f->captures.empty()) {
                int64_t esz = f->capture_size > 0 ? f->capture_size : 1;
                int64_t eal = f->capture_align > 0 ? f->capture_align : 8;
                int64_t env_off = alloc_temp(esz, eal);
                for (const auto& cap : f->captures) {
                    Var* outer = cap.outer;
                    Type* cty = outer->ty;
                    int64_t disp = -env_off + cap.offset;
                    if (is_aggregate_type(cty)) {
                        emit_ins("leaq " + local_addr(outer) + ", %rsi");
                        emit_ins("leaq " + std::to_string(disp) + "(%rbp), %rdi");
                        emit_ins("movq $" + std::to_string(type_size(cty)) + ", %rcx");
                        emit_ins("rep movsb");
                    } else if (is_ftype(cty)) {
                        if (!outer->xmm_reg.empty()) {
                            emit_ins(std::string("mov") + fsfx(cty) + " " + outer->xmm_reg + ", %xmm0");
                        } else {
                            emit_ins(std::string("mov") + fsfx(cty) + " " + local_addr(outer) + ", %xmm0");
                        }
                        emit_ins(std::string("mov") + fsfx(cty) + " %xmm0, " + std::to_string(disp) + "(%rbp)");
                    } else {
                        if (!outer->reg.empty()) {
                            emit_ins("movq " + outer->reg + ", %rax");
                        } else {
                            emit_load_mem_ins(out, cty, local_addr(outer));
                        }
                        int64_t sz = type_size(cty);
                        std::string mem = std::to_string(disp) + "(%rbp)";
                        if (sz == 8) emit_ins("movq %rax, " + mem);
                        else if (sz == 4) emit_ins("movl %eax, " + mem);
                        else if (sz == 2) emit_ins("movw %ax, " + mem);
                        else emit_ins("movb %al, " + mem);
                    }
                }
                int64_t clos_off = alloc_temp(16, 8);
                emit_ins("leaq " + map_symbol_name(sym_of(f)) + "(%rip), %rax");
                emit_ins("movq %rax, " + std::to_string(-clos_off) + "(%rbp)");
                emit_ins("leaq " + std::to_string(-env_off) + "(%rbp), %rax");
                emit_ins("movq %rax, " + std::to_string(-(clos_off - 8)) + "(%rbp)");
                emit_ins("leaq " + std::to_string(-clos_off) + "(%rbp), %rax");
                return;
            }
            emit_ins("leaq " + map_symbol_name(sym_of(f)) + "(%rip), %rax");
            return;
        }
        case ExprKind::StructLit:
        case ExprKind::ArrayLit: {
            int64_t off = alloc_temp(type_size(e->ty), type_align(e->ty));
            e->temp_offset = off;
            emit_ins("leaq " + std::to_string(-off) + "(%rbp), %rax");
            push_rax();
            gen_store_to(e->ty, e);
            emit_ins("leaq " + std::to_string(-off) + "(%rbp), %rax");
            return;
        }
        default:
            fail(e->loc, "internal error: cannot generate code for expression");
    }
}

std::string Codegen::var_operand(Var* v) {
    if (!v->reg.empty()) return v->reg;
    return v->is_global ? global_addr(v) : local_addr(v);
}

void Codegen::load_var_rax(Var* v) {
    if (!v->reg.empty()) {
        emit_ins("movq " + v->reg + ", %rax");
        return;
    }
    emit_load_mem_ins(out, v->ty, v->is_global ? global_addr(v) : local_addr(v));
}

void Codegen::store_rax_var(Var* v) {
    if (!v->reg.empty()) {
        emit_ins("movq %rax, " + v->reg);
        return;
    }
    emit_ins("movq %rax, " + (v->is_global ? global_addr(v) : local_addr(v)));
}

void Codegen::inc_var(Var* v) {
    if (!v->reg.empty()) emit_ins("incq " + v->reg);
    else emit_ins("incq " + local_addr(v));
}

std::string Codegen::loop_break_label() {
    return loop_labels.back().first;
}

std::string Codegen::loop_continue_label() {
    return loop_labels.back().second;
}

static const char* cmp_cc(BinOp op, bool sgn, bool invert) {
    if (invert) {
        switch (op) {
            case BinOp::Eq: op = BinOp::Ne; break;
            case BinOp::Ne: op = BinOp::Eq; break;
            case BinOp::Lt: op = BinOp::Ge; break;
            case BinOp::Le: op = BinOp::Gt; break;
            case BinOp::Gt: op = BinOp::Le; break;
            case BinOp::Ge: op = BinOp::Lt; break;
            default: break;
        }
    }
    switch (op) {
        case BinOp::Eq: return "e";
        case BinOp::Ne: return "ne";
        case BinOp::Lt: return sgn ? "l" : "b";
        case BinOp::Le: return sgn ? "le" : "be";
        case BinOp::Gt: return sgn ? "g" : "a";
        case BinOp::Ge: return sgn ? "ge" : "ae";
        default: return "e";
    }
}

void Codegen::gen_cmp_jump(Expr* e, bool jump_if_true, const std::string& label) {
    Expr* l = e->lhs;
    Expr* r = e->rhs;
    Type* ot = l->ty;
    bool limm = false;
    bool rimm = false;
    std::string lop = simple_operand(l, &limm);
    std::string rop = simple_operand(r, &rimm);
    if (e->bop == BinOp::Eq || e->bop == BinOp::Ne) {
        Expr* other = nullptr;
        Expr* ande = nullptr;
        if (r->cval.kind == ConstValue::Kind::Int && r->cval.val == 0) {
            other = r;
            if (l->kind == ExprKind::Binary && l->bop == BinOp::BitAnd) ande = l;
        } else if (l->cval.kind == ConstValue::Kind::Int && l->cval.val == 0) {
            other = l;
            if (r->kind == ExprKind::Binary && r->bop == BinOp::BitAnd) ande = r;
        }
        (void)other;
        if (ande) {
            Expr* m = nullptr;
            Expr* val = nullptr;
            if (ande->lhs->cval.kind == ConstValue::Kind::Int) { m = ande->lhs; val = ande->rhs; }
            else if (ande->rhs->cval.kind == ConstValue::Kind::Int) { m = ande->rhs; val = ande->lhs; }
            if (m && val && m->cval.val > 0 && m->cval.val <= 2147483647ULL) {
                bool vimm = false;
                std::string vop = simple_operand(val, &vimm);
                if (!vop.empty() && !vimm && val->ty && val->ty->kind == TypeKind::Int && val->ty->bits == 64) {
                    emit_ins("testq $" + std::to_string((int64_t)m->cval.val) + ", " + vop);
                    bool jump_nonzero = (e->bop == BinOp::Ne) ? jump_if_true : !jump_if_true;
                    emit_ins(std::string(jump_nonzero ? "jne " : "je ") + label);
                    return;
                }
            }
        }
    }
    bool use_scratch = scratch_index < (int)scratch_regs.size() && lop.empty() && expr_has_call(r);
    if (use_scratch) {
        std::string sreg = scratch_regs[scratch_index];
        gen_expr(l);
        emit_ins("movq %rax, " + sreg);
        scratch_index++;
        gen_expr(r);
        scratch_index--;
        emit_ins("cmpq %rax, " + sreg);
    } else if (!lop.empty() && !rop.empty() && (lop[0] == '%' || (rimm && lop[0] != '$'))) {
        emit_ins("cmpq " + rop + ", " + lop);
    } else {
        gen_expr(l);
        if (!rop.empty()) {
            emit_ins("cmpq " + rop + ", %rax");
        } else {
            push_rax();
            gen_expr(r);
            emit_ins("movq %rax, %rcx");
            pop_reg("%rax");
            emit_ins("cmpq %rcx, %rax");
        }
    }
    bool sgn = ot && ot->kind == TypeKind::Int && ot->is_signed;
    emit_ins(std::string("j") + cmp_cc(e->bop, sgn, !jump_if_true) + " " + label);
}

void Codegen::emit_defers_until(size_t depth) {
    for (size_t i = defer_stack.size(); i > depth; i--) {
        const auto& list = defer_stack[i - 1];
        for (size_t j = list.size(); j > 0; j--) gen_expr(list[j - 1]);
    }
}

void Codegen::emit_epilogue() {
    emit("\x02EPI\x02");
}

static bool tail_arg_safe(Expr* e) {
    if (!e) return true;
    if (e->kind == ExprKind::AddrOf) return false;
    if (is_aggregate_type(e->ty)) return false;
    if (!tail_arg_safe(e->recv)) return false;
    if (!tail_arg_safe(e->lhs)) return false;
    if (!tail_arg_safe(e->rhs)) return false;
    if (!tail_arg_safe(e->rhs2)) return false;
    for (Expr* a : e->args) if (!tail_arg_safe(a)) return false;
    return true;
}

bool Codegen::gen_tail_call(Expr* call) {
    if (!cur_can_tco || call->virtual_call || call->iface_call) return false;
    if (call->indirect && call->lhs && call->lhs->ty && call->lhs->ty->kind == TypeKind::Closure) return false;
    for (const auto& d : defer_stack) {
        if (!d.empty()) return false;
    }
    Func* f = call->func;
    Type* ret_ty = f ? f->ret : call->ty;
    if (ret_ty && is_aggregate_type(ret_ty)) return false;
    int recv_extra = call->recv_mode != 0 ? 1 : 0;
    if (call->recv_mode == 2 || call->recv_mode == 3) return false;
    size_t n = call->args.size();
    size_t total = n + (size_t)recv_extra;
    if (total > 6) return false;
    for (Expr* a : call->args) {
        if (is_ftype(a->ty)) return false;
        if (!tail_arg_safe(a)) return false;
    }
    if (call->recv && !tail_arg_safe(call->recv)) return false;
    int target_slot = 0;
    if (call->indirect) {
        target_slot = alloc_temp(8, 8);
        gen_expr(call->lhs);
        emit_ins("movq %rax, " + std::to_string(-target_slot) + "(%rbp)");
    }
    auto gen_arg_value = [&](size_t j) {
        if (recv_extra && j == 0) {
            gen_expr(call->recv);
            return;
        }
        gen_expr(call->args[j - (size_t)recv_extra]);
    };
    size_t direct_count = 0;
    if (!recv_extra && !call->indirect) {
        while (direct_count < n && !simple_operand(call->args[n - 1 - direct_count]).empty()) direct_count++;
    }
    size_t push_count = total - direct_count;
    for (size_t j = 0; j < total; j++) {
        gen_arg_value(j);
        if (j < push_count) push_rax();
        else emit_ins("movq %rax, " + std::string(ARG_REGS[j]));
    }
    for (int j = (int)push_count - 1; j >= 0; j--) pop_reg(ARG_REGS[j]);
    if (depth != 0) return false;
    bool variadic = f ? f->variadic : false;
    if (variadic) emit_ins("xorl %eax, %eax");
    if (call->indirect) emit_ins("movq " + std::to_string(-target_slot) + "(%rbp), %r11");
    emit_epilogue();
    if (call->indirect) {
        emit_ins("jmp *%r11");
    } else if (f->is_extern) {
        emit_ins("jmp " + sym_of(f) + (freestanding ? "" : "@PLT"));
    } else {
        auto cit = f ? protect_call_slots.find(f) : protect_call_slots.end();
        if (protect && f && cit != protect_call_slots.end()) {
            emit_protected_call(f, true);
        } else {
            emit_ins("jmp " + sym_of(f));
        }
    }
    return true;
}

void Codegen::gen_branch(Expr* e, bool jump_if_true, const std::string& label) {
    if (e->cval.kind == ConstValue::Kind::None) {
        if (e->kind == ExprKind::Unary && e->uop == UnOp::Not) {
            gen_branch(e->lhs, !jump_if_true, label);
            return;
        }
        if (e->kind == ExprKind::Binary) {
            BinOp op = e->bop;
            if (op == BinOp::LAnd) {
                if (!jump_if_true) {
                    gen_branch(e->lhs, false, label);
                    gen_branch(e->rhs, false, label);
                } else {
                    std::string skip = new_label("and_skip");
                    gen_branch(e->lhs, false, skip);
                    gen_branch(e->rhs, true, label);
                    emit(skip + ":");
                }
                return;
            }
            if (op == BinOp::LOr) {
                if (jump_if_true) {
                    gen_branch(e->lhs, true, label);
                    gen_branch(e->rhs, true, label);
                } else {
                    std::string skip = new_label("or_skip");
                    gen_branch(e->lhs, true, skip);
                    gen_branch(e->rhs, false, label);
                    emit(skip + ":");
                }
                return;
            }
            if ((op == BinOp::Eq || op == BinOp::Ne || op == BinOp::Lt || op == BinOp::Le || op == BinOp::Gt || op == BinOp::Ge) && !is_ftype(e->lhs->ty)) {
                gen_cmp_jump(e, jump_if_true, label);
                return;
            }
        }
    }
    if (e->kind == ExprKind::Index && e->ty && e->ty->kind == TypeKind::Bool && e->lhs->kind == ExprKind::Ident) {
        Expr* base = e->lhs;
        if (base->ty->kind == TypeKind::Array && base->var && !base->var->is_global && !base->var->is_const && type_size(e->ty) == 1) {
            Var* v = base->var;
            Expr* ix = e->rhs;
            std::string breg = array_base_of(*this, v);
            if (ix->cval.kind == ConstValue::Kind::Int) {
                if (!breg.empty()) {
                    emit_ins("cmpb $0, " + std::to_string((int64_t)ix->cval.val) + "(" + breg + ")");
                } else {
                    int64_t disp = (int64_t)ix->cval.val - v->offset;
                    emit_ins("cmpb $0, " + std::to_string(disp) + "(%rbp)");
                }
            } else if (ix->kind == ExprKind::Ident && ix->var && !ix->var->reg.empty()) {
                if (!breg.empty()) {
                    emit_ins("cmpb $0, (" + breg + "," + ix->var->reg + ",1)");
                } else {
                    emit_ins("cmpb $0, " + std::to_string(-v->offset) + "(%rbp," + ix->var->reg + ",1)");
                }
            } else {
                gen_expr(ix);
                if (!breg.empty()) {
                    emit_ins("cmpb $0, (" + breg + ",%rax,1)");
                } else {
                    emit_ins("cmpb $0, " + std::to_string(-v->offset) + "(%rbp,%rax,1)");
                }
            }
            emit_ins(std::string(jump_if_true ? "jne " : "je ") + label);
            return;
        }
    }
    gen_expr(e);
    emit_ins("testq %rax, %rax");
    emit_ins(std::string(jump_if_true ? "jne " : "je ") + label);
}

void Codegen::gen_stmt(Stmt* s) {
    emit_loc(s->loc);
    if (protect && s->kind != StmtKind::Block && s->kind != StmtKind::Defer &&
        s->kind != StmtKind::StaticAssert && s->kind != StmtKind::Asm) {
        emit_obfuscation_stub();
    }
    switch (s->kind) {
        case StmtKind::Block: {
            defer_stack.push_back({});
            for (Stmt* c : s->stmts) gen_stmt(c);
            std::vector<Expr*> list = defer_stack.back();
            defer_stack.pop_back();
            for (size_t j = list.size(); j > 0; j--) gen_expr(list[j - 1]);
            return;
        }
        case StmtKind::Defer:
            defer_stack.back().push_back(s->expr);
            return;
        case StmtKind::StaticAssert:
            return;
        case StmtKind::Let: {
            Var* v = s->var;
            if (v->reg.empty() && !v->is_global && is_ftype(v->ty)) {
                gen_expr(s->expr);
                if (!v->xmm_reg.empty()) {
                    emit_ins(std::string("mov") + fsfx(v->ty) + " %xmm0, " + v->xmm_reg);
                } else {
                    emit_ins(std::string("mov") + fsfx(v->ty) + " %xmm0, " + local_addr(v));
                }
                return;
            }
            if (!v->reg.empty()) {
                if (v->ty && v->ty->kind == TypeKind::Int && v->ty->bits == 64 && gen_into_gpr(s->expr, v->reg)) {
                    return;
                }
                if (s->expr->kind == ExprKind::Binary && v->ty && v->ty->kind == TypeKind::Int && v->ty->bits == 64 &&
                    s->expr->ty && s->expr->ty->kind == TypeKind::Int && s->expr->ty->bits == 64) {
                    BinOp op = s->expr->bop;
                    bool okop = (op == BinOp::Add || op == BinOp::Sub || op == BinOp::Mul ||
                                 op == BinOp::BitAnd || op == BinOp::BitOr || op == BinOp::BitXor);
                    bool li = false, ri = false;
                    std::string lop = simple_operand(s->expr->lhs, &li);
                    std::string rop = simple_operand(s->expr->rhs, &ri);
                    if (okop && !lop.empty() && !rop.empty() && lop.find(v->reg) == std::string::npos && rop.find(v->reg) == std::string::npos) {
                        emit_ins("movq " + lop + ", " + v->reg);
                        if (op == BinOp::Add) emit_ins("addq " + rop + ", " + v->reg);
                        else if (op == BinOp::Sub) emit_ins("subq " + rop + ", " + v->reg);
                        else if (op == BinOp::Mul) emit_ins("imulq " + rop + ", " + v->reg);
                        else if (op == BinOp::BitAnd) emit_ins("andq " + rop + ", " + v->reg);
                        else if (op == BinOp::BitOr) emit_ins("orq " + rop + ", " + v->reg);
                        else if (op == BinOp::BitXor) emit_ins("xorq " + rop + ", " + v->reg);
                        return;
                    }
                }
                if (s->expr->cval.kind == ConstValue::Kind::Int && v->ty && v->ty->kind == TypeKind::Int && v->ty->bits == 64) {
                    int64_t sv = (int64_t)s->expr->cval.val;
                    if (sv == 0) {
                        std::string r32 = reg32_name(v->reg);
                        if (!r32.empty()) {
                            emit_ins("xorl " + r32 + ", " + r32);
                            return;
                        }
                    } else if (sv >= INT32_MIN && sv <= INT32_MAX) {
                        emit_ins("movq $" + std::to_string(sv) + ", " + v->reg);
                        return;
                    } else {
                        emit_ins("movabsq $" + std::to_string(sv) + ", " + v->reg);
                        return;
                    }
                }
                gen_expr(s->expr);
                emit_ins("movq %rax, " + v->reg);
                return;
            }
            emit_ins("leaq " + local_addr(v) + ", %rax");
            push_rax();
            gen_store_to(v->ty, s->expr);
            return;
        }
        case StmtKind::Const:
            return;
        case StmtKind::ExprStmt:
            if (s->expr->kind == ExprKind::Assign) gen_assign(s->expr, false);
            else gen_expr(s->expr);
            return;
        case StmtKind::If: {
            std::string lelse = new_label("else");
            std::string lend = new_label("if_end");
            gen_branch(s->expr, false, s->else_s ? lelse : lend);
            gen_stmt(s->then_s);
            if (s->else_s) {
                emit_ins("jmp " + lend);
                emit(lelse + ":");
                gen_stmt(s->else_s);
            }
            emit(lend + ":");
            return;
        }
        case StmtKind::While: {
            std::string lbegin = new_label("while");
            std::string lcont = new_label("while_cont");
            std::string lcheck = new_label("while_check");
            std::string lend = new_label("while_end");
            bool always_true = s->expr && s->expr->kind == ExprKind::BoolLit && s->expr->bval;
            if (!always_true) gen_branch(s->expr, false, lend);
            emit(".p2align 2");
            emit(lbegin + ":");
            loop_labels.push_back({lend, lcont});
            loop_defer_depth.push_back(defer_stack.size());
            gen_stmt(s->body);
            loop_defer_depth.pop_back();
            loop_labels.pop_back();
            emit(lcont + ":");
            if (always_true) {
                emit_ins("jmp " + lbegin);
            } else {
                emit(lcheck + ":");
                gen_branch(s->expr, true, lbegin);
            }
            emit(lend + ":");
            return;
        }
        case StmtKind::Loop: {
            std::string lbegin = new_label("loop");
            std::string lend = new_label("loop_end");
            emit(lbegin + ":");
            loop_labels.push_back({lend, lbegin});
            loop_defer_depth.push_back(defer_stack.size());
            gen_stmt(s->body);
            loop_defer_depth.pop_back();
            loop_labels.pop_back();
            emit_ins("jmp " + lbegin);
            emit(lend + ":");
            return;
        }
        case StmtKind::For: {
            if (s->foreach) {
                std::string lbegin = new_label("foreach");
                std::string lcont = new_label("foreach_inc");
                std::string lcheck = new_label("foreach_check");
                std::string lend = new_label("foreach_end");
                Var* iv = s->var;
                Var* idx = s->var2;
                Var* ptr = s->var3;
                Var* cnt = s->var4;
                Type* elem = iv->ty;
                bool is_slice = s->expr->ty->kind == TypeKind::Slice;
                int64_t len = is_slice ? 0 : s->expr->ty->array_len;
                int64_t esz = type_size(elem);
                int scale = (esz == 1 || esz == 2 || esz == 4 || esz == 8) ? (int)esz : 1;
                gen_expr(s->expr);
                if (is_slice) {
                    emit_ins("movq (%rax), %rcx");
                    emit_ins("movq 8(%rax), %rdx");
                    emit_ins("movq %rcx, %rax");
                    store_rax_var(ptr);
                    emit_ins("movq %rdx, %rax");
                    store_rax_var(cnt);
                } else {
                    store_rax_var(ptr);
                    if (len >= INT32_MIN && len <= INT32_MAX) {
                        emit_ins("movq $" + std::to_string(len) + ", %rax");
                    } else {
                        emit_ins("movabsq $" + std::to_string(len) + ", %rax");
                    }
                    store_rax_var(cnt);
                }
                emit_ins("xorl %eax, %eax");
                store_rax_var(idx);
                if (!idx->reg.empty()) {
                    emit_ins("cmpq " + var_operand(cnt) + ", " + idx->reg);
                } else {
                    load_var_rax(idx);
                    emit_ins("cmpq " + var_operand(cnt) + ", %rax");
                }
                emit_ins("jge " + lend);
                emit(".p2align 2");
                emit(lbegin + ":");
                load_var_rax(ptr);
                emit_ins("movq " + var_operand(idx) + ", %rcx");
                if (scale != 1) emit_ins("imulq $" + std::to_string(scale) + ", %rcx, %rcx");
                std::string mem = "(%rax,%rcx)";
                if (is_ftype(elem)) {
                    emit_ins(std::string("mov") + fsfx(elem) + " " + mem + ", %xmm0");
                    emit_ins(std::string("mov") + fsfx(elem) + " %xmm0, " + local_addr(iv));
                } else {
                    if (elem->kind == TypeKind::Int && elem->is_signed) {
                        if (esz == 1) emit_ins("movsbq " + mem + ", %rax");
                        else if (esz == 2) emit_ins("movswq " + mem + ", %rax");
                        else if (esz == 4) emit_ins("movslq " + mem + ", %rax");
                        else emit_ins("movq " + mem + ", %rax");
                    } else {
                        if (elem->kind == TypeKind::Bool || esz == 1) emit_ins("movzbq " + mem + ", %rax");
                        else if (esz == 2) emit_ins("movzwq " + mem + ", %rax");
                        else if (esz == 4) emit_ins("movl " + mem + ", %eax");
                        else emit_ins("movq " + mem + ", %rax");
                    }
                    if (!iv->reg.empty()) {
                        emit_ins("movq %rax, " + iv->reg);
                    } else {
                        std::string im = local_addr(iv);
                        if (esz == 1) emit_ins("movb %al, " + im);
                        else if (esz == 2) emit_ins("movw %ax, " + im);
                        else if (esz == 4) emit_ins("movl %eax, " + im);
                        else emit_ins("movq %rax, " + im);
                    }
                }
                loop_labels.push_back({lend, lcont});
                loop_defer_depth.push_back(defer_stack.size());
                gen_stmt(s->body);
                loop_defer_depth.pop_back();
                loop_labels.pop_back();
                emit(lcont + ":");
                inc_var(idx);
                if (!idx->reg.empty()) {
                    emit_ins("cmpq " + var_operand(cnt) + ", " + idx->reg);
                } else {
                    load_var_rax(idx);
                    emit_ins("cmpq " + var_operand(cnt) + ", %rax");
                }
                emit_ins("jl " + lbegin);
                emit(lend + ":");
                return;
            }
            std::string lbegin = new_label("for");
            std::string lcont = new_label("for_inc");
            std::string lcheck = new_label("for_check");
            std::string lend = new_label("for_end");
            Var* iv = s->var;
            Var* en = s->var3;
            gen_expr(s->expr);
            store_rax_var(iv);
            gen_expr(s->expr2);
            store_rax_var(en);
            if (!iv->reg.empty()) {
                emit_ins("cmpq " + var_operand(en) + ", " + iv->reg);
            } else {
                load_var_rax(iv);
                emit_ins("cmpq " + var_operand(en) + ", %rax");
            }
            emit_ins("jge " + lend);
            emit(".p2align 2");
            emit(lbegin + ":");
            loop_labels.push_back({lend, lcont});
            loop_defer_depth.push_back(defer_stack.size());
            gen_stmt(s->body);
            loop_defer_depth.pop_back();
            loop_labels.pop_back();
            emit(lcont + ":");
            inc_var(iv);
            if (!iv->reg.empty()) {
                emit_ins("cmpq " + var_operand(en) + ", " + iv->reg);
            } else {
                load_var_rax(iv);
                emit_ins("cmpq " + var_operand(en) + ", %rax");
            }
            emit_ins("jl " + lbegin);
            emit(lend + ":");
            return;
        }
        case StmtKind::Break:
            emit_defers_until(loop_defer_depth.back());
            emit_ins("jmp " + loop_break_label());
            return;
        case StmtKind::Continue:
            emit_defers_until(loop_defer_depth.back());
            emit_ins("jmp " + loop_continue_label());
            return;
        case StmtKind::Match: {
            if (s->expr->ty && s->expr->ty->kind == TypeKind::Struct && s->expr->ty->sdef &&
                s->expr->ty->sdef->enum_def && s->expr->ty->sdef->enum_def->is_tagged) {
                gen_tagged_match(s);
                return;
            }
            gen_expr(s->expr);
            int64_t slot = alloc_temp(8, 8);
            emit_ins("movq %rax, " + std::to_string(-slot) + "(%rbp)");
            std::string lend = new_label("match_end");
            std::string lelse = new_label("match_else");
            std::vector<std::string> labels;
            for (size_t i = 0; i < s->patterns.size(); i++) labels.push_back(new_label("match_arm"));
            Type* stype = s->expr->ty;
            bool ssigned = stype && stype->kind == TypeKind::Int && stype->is_signed;
            for (size_t i = 0; i < s->patterns.size(); i++) {
                for (Expr* pat : s->patterns[i]) {
                    int64_t sv = (int64_t)pat->cval.val;
                    if (sv >= INT32_MIN && sv <= INT32_MAX) {
                        emit_ins("cmpq $" + std::to_string(sv) + ", " + std::to_string(-slot) + "(%rbp)");
                    } else {
                        emit_ins("movabsq $" + std::to_string(sv) + ", %rax");
                        emit_ins("cmpq %rax, " + std::to_string(-slot) + "(%rbp)");
                    }
                    emit_ins("je " + labels[i]);
                }
                if (i < s->ranges.size()) {
                    for (auto& rg : s->ranges[i]) {
                        std::string skip = new_label("match_rskip");
                        const char* lt = ssigned ? "jl " : "jb ";
                        for (int side = 0; side < 2; side++) {
                            uint64_t v = side == 0 ? rg.first->cval.val : rg.second->cval.val;
                            int64_t sv = (int64_t)v;
                            if (sv >= INT32_MIN && sv <= INT32_MAX) {
                                emit_ins("cmpq $" + std::to_string(sv) + ", " + std::to_string(-slot) + "(%rbp)");
                            } else {
                                emit_ins("movabsq $" + std::to_string(sv) + ", %rax");
                                emit_ins("cmpq %rax, " + std::to_string(-slot) + "(%rbp)");
                            }
                            emit_ins(std::string(lt) + (side == 0 ? skip : labels[i]));
                        }
                        emit(skip + ":");
                    }
                }
            }
            emit_ins("jmp " + (s->else_body ? lelse : lend));
            for (size_t i = 0; i < s->patterns.size(); i++) {
                emit(labels[i] + ":");
                gen_stmt(s->bodies[i]);
                emit_ins("jmp " + lend);
            }
            if (s->else_body) {
                emit(lelse + ":");
                gen_stmt(s->else_body);
            }
            emit(lend + ":");
            return;
        }
        case StmtKind::Asm: {
            if (s->asm_bits == 16) out += "\x01.code16\n";
            else if (s->asm_bits == 32) out += "\x01.code32\n";
            const std::string& text = s->name;
            std::string cur;
            auto flush = [&]() {
                size_t a = 0;
                size_t b = cur.size();
                while (a < b && (cur[a] == ' ' || cur[a] == '\t' || cur[a] == '\r' || cur[a] == '\n')) a++;
                while (b > a && (cur[b - 1] == ' ' || cur[b - 1] == '\t' || cur[b - 1] == '\r' || cur[b - 1] == '\n')) b--;
                if (b > a) {
                    out += "\x01";
                    out += cur.substr(a, b - a);
                    out += "\n";
                }
                cur.clear();
            };
            for (char c : text) {
                if (c == ';' || c == '\n') flush();
                else cur.push_back(c);
            }
            flush();
            if (s->asm_bits != 0) out += "\x01.code64\n";
            return;
        }
        case StmtKind::Return: {
            enum { DeferModeNone, DeferModeActive };
            int defer_mode = DeferModeNone;
            for (const auto& d : defer_stack) {
                if (!d.empty()) defer_mode = DeferModeActive;
            }
            if (s->expr && !cur_func->naked && s->expr->kind == ExprKind::Call && !s->expr->is_syscall && !cur_ret_agg && defer_mode == DeferModeNone) {
                if (gen_tail_call(s->expr)) {
                    emit_ins("jmp .Ldaqn_ret_" + func_asm_symbol(cur_func));
                    return;
                }
            }
            bool saved_rax = false;
            int64_t rax_slot = 0;
            if (s->expr) {
                gen_expr(s->expr);
                if (cur_ret_agg) {
                    emit_ins("movq %rax, %rsi");
                    emit_ins("movq " + std::to_string(-cur_sret_offset) + "(%rbp), %rdi");
                    emit_ins("movq $" + std::to_string(type_size(cur_ret_type)) + ", %rcx");
                    emit_ins("rep movsb");
                }
                if (defer_mode == DeferModeActive) {
                    rax_slot = alloc_temp(8, 8);
                    if (cur_ret_type && is_ftype(cur_ret_type)) {
                        emit_ins(std::string("mov") + fsfx(cur_ret_type) + " %xmm0, " + std::to_string(-rax_slot) + "(%rbp)");
                    } else {
                        emit_ins("movq %rax, " + std::to_string(-rax_slot) + "(%rbp)");
                    }
                    saved_rax = true;
                }
            }
            if (defer_mode == DeferModeActive) {
                emit_defers_until(0);
                if (saved_rax) {
                    if (cur_ret_type && is_ftype(cur_ret_type)) {
                        emit_ins(std::string("mov") + fsfx(cur_ret_type) + " " + std::to_string(-rax_slot) + "(%rbp), %xmm0");
                    } else {
                        emit_ins("movq " + std::to_string(-rax_slot) + "(%rbp), %rax");
                    }
                }
            }
            emit_ins("jmp .Ldaqn_ret_" + func_asm_symbol(cur_func));
            return;
        }
    }
}

static const char* ARG_REGS32[6] = {"%edi", "%esi", "%edx", "%ecx", "%r8d", "%r9d"};
static const char* ARG_REGS16[6] = {"%di", "%si", "%dx", "%cx", "%r8w", "%r9w"};
static const char* ARG_REGS8[6] = {"%dil", "%sil", "%dl", "%cl", "%r8b", "%r9b"};
static const char* CS_REGS64[5] = {"%rbx", "%r12", "%r13", "%r14", "%r15"};
static const char* CS_REGS32[5] = {"%ebx", "%r12d", "%r13d", "%r14d", "%r15d"};

static bool starts_with(const std::string& s, const std::string& p) {
    return s.size() >= p.size() && s.compare(0, p.size(), p) == 0;
}

static bool ends_with(const std::string& s, const std::string& p) {
    return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0;
}

static std::string negate_imm(const std::string& k) {
    if (!k.empty() && k[0] == '-') return k.substr(1);
    return "-" + k;
}

static std::string peephole(const std::string& body) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= body.size()) {
        size_t nl = body.find('\n', start);
        if (nl == std::string::npos) break;
        lines.push_back(body.substr(start, nl - start));
        start = nl + 1;
    }
    std::vector<std::string> outl;
    size_t i = 0;
    auto is_reg = [](const std::string& s) { return !s.empty() && s[0] == '%'; };
    while (i < lines.size()) {
        const std::string& a = lines[i];
        if (starts_with(a, "\tmovq ") && ends_with(a, ", %rax")) {
            std::string x = a.substr(6, a.size() - 6 - 6);
            if (i + 1 < lines.size()) {
                const std::string& b = lines[i + 1];
                bool is_add = starts_with(b, "\taddq $") && ends_with(b, ", %rax");
                bool is_sub = starts_with(b, "\tsubq $") && ends_with(b, ", %rax");
                if ((is_add || is_sub) && is_reg(x) && x != "%rax") {
                    std::string k = b.substr(7, b.size() - 7 - 6);
                    std::string off = is_add ? k : negate_imm(k);
                    if (i + 2 < lines.size() && starts_with(lines[i + 2], "\tmovq %rax, ")) {
                        std::string dst = lines[i + 2].substr(12);
                        if (is_reg(dst)) {
                            outl.push_back("\tleaq " + off + "(" + x + "), " + dst);
                            i += 3;
                            continue;
                        }
                    }
                    outl.push_back("\tleaq " + off + "(" + x + "), %rax");
                    i += 2;
                    continue;
                }
                if (starts_with(b, "\tmovq %rax, ") && is_reg(x) && x != "%rax") {
                    std::string dst = b.substr(12);
                    if (is_reg(dst) && dst != "%rax") {
                        outl.push_back("\tmovq " + x + ", " + dst);
                        i += 2;
                        continue;
                    }
                }
            }
        }
        if (starts_with(a, "\tjmp .L") && i + 1 < lines.size() && lines[i + 1] == a.substr(5) + ":") {
            i++;
            continue;
        }
        if (starts_with(a, "\tmovq ") && ends_with(a, ", %rax") && i + 1 < lines.size()) {
            std::string x = a.substr(6, a.size() - 6 - 6);
            std::string b = lines[i + 1];
            if (is_reg(x) && starts_with(b, "\taddq ") && ends_with(b, ", %rax")) {
                std::string y = b.substr(6, b.size() - 6 - 6);
                if (is_reg(y)) {
                    outl.push_back("\tleaq (" + x + "," + y + ",1), %rax");
                    i += 2;
                    continue;
                }
            }
        }
        outl.push_back(a);
        i++;
    }
    std::string r;
    for (const auto& l : outl) {
        if (!l.empty() && l[0] == '\x01') r += l.substr(1);
        else r += l;
        r += "\n";
    }
    return r;
}

static int stmt_scratch(Stmt* s) {
    if (!s) return 0;
    int m = std::max(expr_scratch(s->expr), expr_scratch(s->expr2));
    m = std::max(m, stmt_scratch(s->then_s));
    m = std::max(m, stmt_scratch(s->else_s));
    m = std::max(m, stmt_scratch(s->body));
    m = std::max(m, stmt_scratch(s->else_body));
    for (Stmt* c : s->stmts) m = std::max(m, stmt_scratch(c));
    for (Stmt* b : s->bodies) m = std::max(m, stmt_scratch(b));
    return m;
}

static void emit_arg_to_cs(Codegen& cg, int i, Type* ty, const std::string& dst) {
    int k = 0;
    for (int j = 0; j < 5; j++) if (dst == CS_REGS64[j]) k = j;
    int64_t sz = type_size(ty);
    bool sgn = ty->kind == TypeKind::Int && ty->is_signed;
    if (sz == 8) {
        cg.emit_ins(std::string("movq ") + ARG_REGS[i] + ", " + CS_REGS64[k]);
    } else if (sz == 1) {
        cg.emit_ins(std::string(sgn ? "movsbq " : "movzbq ") + ARG_REGS8[i] + ", " + CS_REGS64[k]);
    } else if (sz == 2) {
        cg.emit_ins(std::string(sgn ? "movswq " : "movzwq ") + ARG_REGS16[i] + ", " + CS_REGS64[k]);
    } else if (sz == 4) {
        if (sgn) cg.emit_ins(std::string("movslq ") + ARG_REGS32[i] + ", " + CS_REGS64[k]);
        else cg.emit_ins(std::string("movl ") + ARG_REGS32[i] + ", " + CS_REGS32[k]);
    }
}

void Codegen::gen_func(Func* f) {
    cur_func = f;
    depth = 0;
    frame_used = 0;
    frame_max = 0;
    out.clear();
    loop_labels.clear();
    defer_stack.clear();
    loop_defer_depth.clear();
    cur_can_tco = true;
    cur_debug_file = -1;
    cur_debug_line = -1;
    emit_loc(f->loc);
    for (Var* v : f->vars) {
        if (v->addr_taken) cur_can_tco = false;
    }
    if (f->naked) {
        cur_sret_offset = 0;
        cur_ret_agg = false;
        cur_ret_type = f->ret;
        gen_stmt(f->body);
        std::string body_text = peephole(out);
        out.clear();
        std::string fn;
        std::string fsym = sym_of(f);
        if (!f->is_lambda) {
            fn += std::string(f->is_instantiation ? ".weak " : ".globl ") + fsym + "\n";
            fn += ".type " + fsym + ", @function\n";
        }
        fn += fsym + ":\n";
        if (debug && f->loc.file >= 0) fn += ".loc " + std::to_string(f->loc.file) + " " + std::to_string(f->loc.line) + "\n";
        fn += body_text;
        fn += ".size " + fsym + ", .-" + fsym + "\n\n";
        listing += fn;
        x64.assemble(fn);
        cur_func = nullptr;
        return;
    }
    std::unordered_map<Var*, int64_t> uses;
    std::function<void(Expr*)> count_expr = [&](Expr* e) {
        if (!e) return;
        if (e->kind == ExprKind::Ident && e->var) uses[e->var]++;
        if (e->recv) count_expr(e->recv);
        if (e->lhs) count_expr(e->lhs);
        if (e->rhs) count_expr(e->rhs);
        if (e->rhs2) count_expr(e->rhs2);
        for (Expr* a : e->args) count_expr(a);
    };
    std::function<void(Stmt*)> count_stmt = [&](Stmt* s) {
        if (!s) return;
        if (s->expr) count_expr(s->expr);
        if (s->expr2) count_expr(s->expr2);
        if (s->then_s) count_stmt(s->then_s);
        if (s->else_s) count_stmt(s->else_s);
        if (s->body) count_stmt(s->body);
        if (s->else_body) count_stmt(s->else_body);
        for (Stmt* c : s->stmts) count_stmt(c);
        for (Stmt* b : s->bodies) count_stmt(b);
    };
    count_stmt(f->body);
    std::vector<std::pair<int64_t, Var*>> cands;
    for (Var* v : f->vars) {
        if (v->is_const || v->is_global) continue;
        if (v->pinned) continue;
        if (is_ftype(v->ty)) continue;
        if (is_aggregate_type(v->ty)) continue;
        if (v->ty->kind == TypeKind::Void) continue;
        if (v->addr_taken) continue;
        int64_t score = uses[v];
        for (auto& p : f->params) if (p.var == v) score += 4;
        if (v->name == "$for_end" || v->name == "$for_i") score += 2;
        if (score <= 0) continue;
        cands.push_back({score, v});
    }
    std::stable_sort(cands.begin(), cands.end(), [](const std::pair<int64_t, Var*>& a, const std::pair<int64_t, Var*>& b) {
        return a.first > b.first;
    });
    std::vector<std::string> pinned_regs;
    for (Var* v : f->vars) {
        if (v->pinned && !v->reg.empty()) pinned_regs.push_back(v->reg);
    }
    std::vector<std::string> available;
    for (int i = 0; i < 5; i++) {
        std::string r = CS_REGS64[i];
        bool taken = false;
        for (const auto& pr : pinned_regs) {
            if (pr == r) taken = true;
        }
        if (!taken) available.push_back(r);
    }
    int scratch_need = stmt_scratch(f->body);
    if (scratch_need > 3) scratch_need = 3;
    if (scratch_need > (int)available.size()) scratch_need = (int)available.size();
    scratch_regs.clear();
    scratch_index = 0;
    for (int i = (int)available.size() - scratch_need; i < (int)available.size(); i++) scratch_regs.push_back(available[i]);
    available.resize(available.size() - scratch_need);
    std::vector<Var*> regvars;
    for (auto& c : cands) {
        if (regvars.size() >= available.size()) break;
        Var* v = c.second;
        v->reg = available[regvars.size()];
        regvars.push_back(v);
    }
    array_base_regs.clear();
    cs_temp_depth = 0;
    int spare_index = (int)regvars.size();
    if (spare_index < (int)available.size()) {
        std::vector<std::pair<int64_t, Var*>> arr_cands;
        for (Var* v : f->vars) {
            if (v->is_global || v->is_const) continue;
            if (!v->ty || v->ty->kind != TypeKind::Array) continue;
            if (!v->reg.empty()) continue;
            int64_t sc = uses[v];
            if (sc > 0) arr_cands.push_back({sc, v});
        }
        std::stable_sort(arr_cands.begin(), arr_cands.end(), [](const std::pair<int64_t, Var*>& a, const std::pair<int64_t, Var*>& b) {
            return a.first > b.first;
        });
        for (auto& ac : arr_cands) {
            if (spare_index >= (int)available.size()) break;
            array_base_regs.push_back({ac.second, available[spare_index++]});
        }
    }
    for (Var* v : f->vars) v->xmm_reg.clear();
    {
        std::function<bool(Stmt*)> has_call_or_asm = [&](Stmt* st) -> bool {
            if (!st) return false;
            if (st->kind == StmtKind::Asm) return true;
            if (expr_has_call(st->expr) || expr_has_call(st->expr2)) return true;
            if (has_call_or_asm(st->then_s) || has_call_or_asm(st->else_s)) return true;
            if (has_call_or_asm(st->body) || has_call_or_asm(st->else_body)) return true;
            for (Stmt* c : st->stmts) if (has_call_or_asm(c)) return true;
            for (Stmt* b : st->bodies) if (has_call_or_asm(b)) return true;
            return false;
        };
        bool leaf_ok = f->body && !has_call_or_asm(f->body);
        cur_leaf = leaf_ok;
        {
            std::vector<Var*> params;
            for (auto& p : f->params) if (p.var) params.push_back(p.var);
            std::vector<std::pair<int64_t, Var*>> fcands;
            for (Var* v : f->vars) {
                if (v->is_global || v->is_const) continue;
                if (!v->ty || v->ty->kind != TypeKind::Float) continue;
                if (v->addr_taken) continue;
                if (!v->name.empty() && v->name[0] == '$') continue;
                bool is_param = false;
                for (Var* pv : params) if (pv == v) is_param = true;
                if (is_param) continue;
                fcands.push_back({uses[v], v});
            }
            std::stable_sort(fcands.begin(), fcands.end(), [](const std::pair<int64_t, Var*>& a, const std::pair<int64_t, Var*>& b) {
                return a.first > b.first;
            });
            int next_xmm = leaf_ok ? 2 : 8;
            for (auto& fc : fcands) {
                if (next_xmm > 15) break;
                fc.second->xmm_reg = "%xmm" + std::to_string(next_xmm++);
            }
        }
    }
    std::vector<std::string> saved_regs;
    for (const auto& r : pinned_regs) saved_regs.push_back(r);
    for (Var* v : regvars) saved_regs.push_back(v->reg);
    for (const auto& r : scratch_regs) saved_regs.push_back(r);
    for (const auto& kv : array_base_regs) saved_regs.push_back(kv.second);
    cur_saved_regs = saved_regs;
    int64_t saved_bytes = 8 * (int64_t)saved_regs.size();
    bool hidden = f->ret_agg;
    bool has_float_param = false;
    for (auto& pp : f->params) {
        if (is_ftype(pp.ty)) has_float_param = true;
    }
    bool need_save = f->has_agg_param || hidden || has_float_param || !f->captures.empty();
    int64_t save_base = saved_bytes;
    int64_t save_extra = need_save ? (48 + (has_float_param ? 64 : 0)) : 0;
    int64_t sret_off = saved_bytes + save_extra + 8;
    cur_sret_offset = sret_off;
    cur_ret_agg = hidden;
    cur_ret_type = f->ret;
    int64_t off = saved_bytes + save_extra + (hidden ? 8 : 0);
    for (Var* v : f->vars) {
        if (!v->reg.empty()) continue;
        if (!v->xmm_reg.empty() && cur_leaf) continue;
        int64_t sz = type_size(v->ty);
        int64_t al = type_align(v->ty);
        off = align_up(off + sz, al);
        v->offset = off;
    }
    frame_used = off;
    frame_max = off;
    bool fn_framed = true;
    std::string body;
    {
        if (f->env_var) emit_ins("movq %r10, " + local_addr(f->env_var));
        if (need_save) {
            for (int k = 0; k < 6; k++) {
                emit_ins(std::string("movq ") + ARG_REGS[k] + ", " + std::to_string(-(save_base + 8 * (k + 1))) + "(%rbp)");
            }
            if (has_float_param) {
                for (int k = 0; k < 8; k++) {
                    emit_ins("movsd %xmm" + std::to_string(k) + ", " + std::to_string(-(save_base + 48 + 8 * (k + 1))) + "(%rbp)");
                }
            }
            if (hidden) {
                emit_ins("movq " + std::to_string(-(save_base + 8)) + "(%rbp), %rax");
                emit_ins("movq %rax, " + std::to_string(-sret_off) + "(%rbp)");
            }
            int ni = hidden ? 1 : 0;
            int nf = 0;
            int stack_idx = 0;
            for (size_t i = 0; i < f->params.size(); i++) {
                Var* v = f->params[i].var;
                int64_t sz = type_size(v->ty);
                if (is_ftype(v->ty)) {
                    nf++;
                    const char* sfx = fsfx(v->ty);
                    if (nf <= 8) {
                        emit_ins(std::string("mov") + sfx + " " + std::to_string(-(save_base + 48 + 8 * nf)) + "(%rbp), %xmm0");
                    } else {
                        int k = stack_idx++;
                        emit_ins(std::string("mov") + sfx + " " + std::to_string(16 + 8 * k) + "(%rbp), %xmm0");
                    }
                    emit_ins(std::string("mov") + sfx + " %xmm0, " + local_addr(v));
                    continue;
                }
                ni++;
                std::string src;
                if (ni <= 6) {
                    src = std::to_string(-(save_base + 8 * ni)) + "(%rbp)";
                } else {
                    int k = stack_idx++;
                    src = std::to_string(16 + 8 * k) + "(%rbp)";
                }
                if (is_aggregate_type(v->ty)) {
                    emit_ins("movq " + src + ", %rsi");
                    emit_ins("leaq " + std::to_string(-v->offset) + "(%rbp), %rdi");
                    emit_ins("movq $" + std::to_string(sz) + ", %rcx");
                    emit_ins("rep movsb");
                    continue;
                }
                emit_ins("movq " + src + ", %rax");
                if (!v->reg.empty()) {
                    normalize(v->ty);
                    emit_ins("movq %rax, " + v->reg);
                    continue;
                }
                std::string mem = local_addr(v);
                if (sz == 8) emit_ins("movq %rax, " + mem);
                else if (sz == 4) emit_ins("movl %eax, " + mem);
                else if (sz == 2) emit_ins("movw %ax, " + mem);
                else emit_ins("movb %al, " + mem);
            }
        } else {
            for (size_t i = 0; i < f->params.size(); i++) {
                Var* v = f->params[i].var;
                std::string mem = local_addr(v);
                int64_t sz = type_size(v->ty);
                if (!v->reg.empty()) {
                    if (i < 6) {
                        emit_arg_to_cs(*this, (int)i, v->ty, v->reg);
                    } else {
                        emit_ins("movq " + std::to_string(16 + 8 * (int64_t)(i - 6)) + "(%rbp), %rax");
                        normalize(v->ty);
                        emit_ins("movq %rax, " + v->reg);
                    }
                    continue;
                }
                if (i < 6) {
                    if (sz == 8) emit_ins(std::string("movq ") + ARG_REGS[i] + ", " + mem);
                    else if (sz == 4) emit_ins(std::string("movl ") + ARG_REGS32[i] + ", " + mem);
                    else if (sz == 2) emit_ins(std::string("movw ") + ARG_REGS16[i] + ", " + mem);
                    else emit_ins(std::string("movb ") + ARG_REGS8[i] + ", " + mem);
                } else {
                    emit_ins("movq " + std::to_string(16 + 8 * (int64_t)(i - 6)) + "(%rbp), %rax");
                    if (sz == 8) emit_ins("movq %rax, " + mem);
                    else if (sz == 4) emit_ins("movl %eax, " + mem);
                    else if (sz == 2) emit_ins("movw %ax, " + mem);
                    else emit_ins("movb %al, " + mem);
                }
            }
        }
        for (const auto& kv : array_base_regs) {
            emit_ins("leaq " + local_addr(kv.first) + ", " + kv.second);
        }
        if (!f->captures.empty() && f->env_var) {
            for (const auto& cap : f->captures) {
                Var* inner = cap.inner;
                Type* cty = inner->ty;
                emit_ins("movq " + local_addr(f->env_var) + ", %r11");
                if (is_aggregate_type(cty)) {
                    emit_ins("leaq " + std::to_string(cap.offset) + "(%r11), %rsi");
                    emit_ins("leaq " + local_addr(inner) + ", %rdi");
                    emit_ins("movq $" + std::to_string(type_size(cty)) + ", %rcx");
                    emit_ins("rep movsb");
                } else if (is_ftype(cty)) {
                    emit_ins(std::string("mov") + fsfx(cty) + " " + std::to_string(cap.offset) + "(%r11), %xmm0");
                    emit_ins(std::string("mov") + fsfx(cty) + " %xmm0, " + local_addr(inner));
                } else {
                    emit_load_mem_ins(out, cty, std::to_string(cap.offset) + "(%r11)");
                    std::string mem = local_addr(inner);
                    int64_t sz = type_size(cty);
                    if (sz == 8) emit_ins("movq %rax, " + mem);
                    else if (sz == 4) emit_ins("movl %eax, " + mem);
                    else if (sz == 2) emit_ins("movw %ax, " + mem);
                    else emit_ins("movb %al, " + mem);
                }
            }
        }
        if (protect) {
            static const char* jregs[7] = {"%rax", "%rcx", "%rdx", "%r8", "%r9", "%r10", "%r11"};
            auto emit_junk_seq = [&](uint64_t& h, int n) {
                for (int ji = 0; ji < n; ji++) {
                    h = h * 6364136223846793005ULL + 1442695040888963407ULL;
                    int kind = (int)((h >> 8) % 11);
                    const char* rn = jregs[(h >> 16) % 7];
                    const char* rm = jregs[(h >> 19) % 7];
                    int imm = 1 + (int)((h >> 24) % 61);
                    if (kind == 0) emit_ins(std::string("xorq ") + rn + ", " + rn);
                    else if (kind == 1) emit_ins("movq $" + std::to_string(imm) + ", " + rn);
                    else if (kind == 2) emit_ins("addq $" + std::to_string(imm) + ", " + rn);
                    else if (kind == 3) emit_ins("imulq $" + std::to_string(imm) + ", " + rn);
                    else if (kind == 4) emit_ins("rolq $" + std::to_string(imm) + ", " + rn);
                    else if (kind == 5) emit_ins("rorq $" + std::to_string(imm) + ", " + rn);
                    else if (kind == 6) emit_ins("subq $" + std::to_string(imm) + ", " + rn);
                    else if (kind == 7) emit_ins("negq " + std::string(rn));
                    else if (kind == 8) emit_ins("notq " + std::string(rn));
                    else if (kind == 9) emit_ins(std::string("xorq ") + rn + ", " + rm);
                    else emit_ins(std::string("addq ") + rn + ", " + rm);
                }
            };
            std::string lskip = new_label("protect");
            emit_ins("cmpb $0, " + protect_junk_label + "(%rip)");
            emit_ins("je " + lskip);
            uint64_t h = protect_hash(f->name, 0x13198A2E03707344ULL);
            int n = 6 + (int)(h % 7);
            emit_junk_seq(h, n);
            emit(lskip + ":");
            std::string ldecoy = new_label("decoy");
            std::string lend = new_label("decoy_end");
            emit_ins("cmpl $1, " + protect_flag_label + "(%rip)");
            emit_ins("jne " + lend);
            emit(ldecoy + ":");
            uint64_t hd = protect_hash(std::string("decoy:") + f->name, 0xA4093822299F31D0ULL);
            emit_junk_seq(hd, 8 + (int)(hd % 9));
            emit(lend + ":");
            if (f->name == "main" || f->name == "_start") emit_ins("call " + protect_init_label);
        }
        gen_stmt(f->body);
        if (f->ret->kind == TypeKind::Void) emit_ins("xorl %eax, %eax");
        emit(".Ldaqn_ret_" + func_asm_symbol(f) + ":");
        emit_epilogue();
        emit_ins("ret");
        fn_framed = out.find("%rbp") != std::string::npos;
        body = peephole(out);
        out.clear();
        std::string epi;
        if (fn_framed) {
            if (!saved_regs.empty()) {
                epi += "\tleaq " + std::to_string(-8 * (int64_t)saved_regs.size()) + "(%rbp), %rsp\n";
                for (int i = (int)saved_regs.size() - 1; i >= 0; i--) epi += "\tpopq " + saved_regs[i] + "\n";
            }
            epi += "\tleave\n";
        } else {
            if (saved_regs.size() % 2 == 0) epi += "\taddq $8, %rsp\n";
            for (int i = (int)saved_regs.size() - 1; i >= 0; i--) epi += "\tpopq " + saved_regs[i] + "\n";
        }
        const std::string marker = "\x02EPI\x02\n";
        size_t at = 0;
        while ((at = body.find(marker, at)) != std::string::npos) {
            body.replace(at, marker.size(), epi);
            at += epi.size();
        }
    }
    int64_t frame = align_up(frame_max - saved_bytes, 16);
    if (saved_regs.size() % 2 == 1) frame += 8;
    std::string fn;
    bool protect_main_body = protect && !f->is_lambda && f->name == "main";
    std::string fsym = func_asm_symbol(f);
    if (!f->is_lambda) {
        if (protect_main_body) {
            fn += ".type " + fsym + ", @function\n";
        } else {
            fn += std::string(f->is_instantiation ? ".weak " : ".globl ") + fsym + "\n";
            fn += ".type " + fsym + ", @function\n";
        }
    }
    fn += fsym + ":\n";
    if (debug && f->loc.file >= 0) fn += ".loc " + std::to_string(f->loc.file) + " " + std::to_string(f->loc.line) + "\n";
    if (protect) {
        for (int ni = 0; ni < 8; ni++) fn += "\tnop\n";
    }
    if (fn_framed) {
        fn += "\tpushq %rbp\n";
        fn += "\tmovq %rsp, %rbp\n";
        for (const auto& r : saved_regs) fn += "\tpushq " + r + "\n";
        if (frame > 0) fn += "\tsubq $" + std::to_string(frame) + ", %rsp\n";
    } else {
        for (const auto& r : saved_regs) fn += "\tpushq " + r + "\n";
        if (saved_regs.size() % 2 == 0) fn += "\tpushq %rax\n";
    }
    fn += body;
    fn += ".size " + fsym + ", .-" + fsym + "\n\n";
    listing += fn;
    x64.assemble(fn);
    if (protect_main_body) {
        auto it = protect_call_slots.find(f);
        if (it != protect_call_slots.end()) {
            int slot = it->second;
            uint32_t mask = protect_call_mask(f);
            bool neg = protect_call_neg(f);
            std::string wr = ".text\n.globl main\n.type main, @function\nmain:\n";
            wr += "\tleaq " + protect_call_table_label + "(%rip), %r11\n";
            wr += "\tmovl " + std::to_string(slot * 4) + "(%r11), %r10d\n";
            wr += "\txorl $" + std::to_string((int64_t)(int32_t)mask) + ", %r10d\n";
            wr += "\txorl " + protect_rt_mask_label + "(%rip), %r10d\n";
            wr += "\tmovslq %r10d, %r10\n";
            wr += std::string(neg ? "\tsubq " : "\taddq ") + "%r10, %r11\n";
            wr += "\tjmp *%r11\n";
            wr += ".size main, .-main\n\n";
            listing += wr;
            x64.assemble(wr);
        }
    }
    cur_func = nullptr;
}

void Codegen::emit_data_value(Type* t, Expr* e) {
    if (t->kind == TypeKind::Array) {
        if (e->kind == ExprKind::StrLit) {
            size_t len = e->sval.size() + 1;
            for (size_t i = 0; i < len; i++) {
                unsigned char c = i < e->sval.size() ? (unsigned char)e->sval[i] : 0;
                x64.emit8(c);
            }
            if ((size_t)t->array_len > len) x64.zero((int64_t)((size_t)t->array_len - len));
            return;
        }
        if (e->repeat) {
            for (int64_t i = 0; i < e->repeat_count; i++) emit_data_value(t->base, e->lhs);
            return;
        }
        for (Expr* a : e->args) emit_data_value(t->base, a);
        return;
    }
    if (t->kind == TypeKind::Struct) {
        StructDef* sd = t->sdef;
        if (sd->enum_def && sd->enum_def->is_tagged) {
            EnumDef* ed = sd->enum_def;
            if (!e->edef || e->edef != ed || e->variant < 0) fail(e->loc, "invalid tagged enum global initializer");
            x64.emit64((uint64_t)e->variant);
            int64_t cur = 8;
            EnumDef::Item& item = ed->items[(size_t)e->variant];
            for (size_t k = 0; k < e->args.size(); k++) {
                int64_t foff = 8 + item.field_offsets[k];
                if (foff > cur) x64.zero(foff - cur);
                emit_data_value(item.field_tys[k], e->args[k]);
                cur = foff + type_size(item.field_tys[k]);
            }
            if (sd->size > cur) x64.zero(sd->size - cur);
            return;
        }
        if (sd->is_interface) {
            Expr* inner = (e->kind == ExprKind::InterfaceWrap) ? e->lhs : nullptr;
            bool zero = !inner || inner->kind == ExprKind::NullLit || (inner->ty && inner->ty->kind == TypeKind::Null);
            if (!zero && inner->cval.kind == ConstValue::Kind::Ptr && !inner->cval.sym.empty()) {
                x64.quad_ref(map_symbol_name(inner->cval.sym), inner->cval.addend);
                StructDef* cls = (inner->ty && inner->ty->kind == TypeKind::Ptr && inner->ty->base) ? inner->ty->base->sdef : nullptr;
                x64.quad_ref(itable_label(cls, sd), 0);
                return;
            }
            x64.emit64(0);
            x64.emit64(0);
            return;
        }
        int64_t cur = 0;
        if (sd->has_vtable) {
            x64.quad_ref(vtable_label(sd), 0);
            cur = 8;
        }
        for (size_t i = 0; i < sd->fields.size(); i++) {
            Field& f = sd->fields[i];
            if (f.offset > cur) x64.zero(f.offset - cur);
            emit_data_value(f.ty, e->args[i]);
            cur = f.offset + type_size(f.ty);
        }
        if (sd->size > cur) x64.zero(sd->size - cur);
        return;
    }
    if (t->kind == TypeKind::Float) {
        Expr* lit = e;
        bool neg = false;
        if (lit->kind == ExprKind::Unary && lit->uop == UnOp::Neg) {
            neg = true;
            lit = lit->lhs;
        }
        double v = e->cval.kind == ConstValue::Kind::Float ? e->cval.fval
                    : (lit->kind == ExprKind::FloatLit ? lit->fval : 0.0);
        if (neg && e->cval.kind != ConstValue::Kind::Float) v = -v;
        if (t->bits == 32) x64.emit32(float_bits((float)v));
        else x64.emit64(double_bits(v));
        return;
    }
    ConstValue cv = e->cval;
    int64_t size = type_size(t);
    if (cv.kind == ConstValue::Kind::Ptr && (t->kind == TypeKind::Ptr || t->kind == TypeKind::Func)) {
        x64.quad_ref(map_symbol_name(cv.sym), cv.addend);
        return;
    }
    uint64_t v = cv.val;
    if (size == 1) x64.emit8((uint8_t)v);
    else if (size == 2) x64.emit16((uint16_t)v);
    else if (size == 4) x64.emit32((uint32_t)v);
    else x64.emit64(v);
}

static bool is_zero_value(Expr* e) {
    if (!e) return false;
    if (e->ty && is_aggregate_type(e->ty)) {
        if (e->kind == ExprKind::StrLit) {
            for (char c : e->sval) if (c != 0) return false;
            return true;
        }
        if (e->kind == ExprKind::StructLit) {
            if (e->sdef && e->sdef->has_vtable) return false;
            for (Expr* a : e->args) if (!is_zero_value(a)) return false;
            return true;
        }
        if (e->kind == ExprKind::InterfaceWrap) {
            Expr* inner = e->lhs;
            if (!inner || inner->kind == ExprKind::NullLit || (inner->ty && inner->ty->kind == TypeKind::Null)) return true;
            return inner->cval.kind == ConstValue::Kind::Ptr && inner->cval.sym.empty() && inner->cval.addend == 0;
        }
        if (e->kind == ExprKind::ArrayLit) {
            if (e->repeat) return is_zero_value(e->lhs);
            for (Expr* a : e->args) if (!is_zero_value(a)) return false;
            return true;
        }
        return false;
    }
    if (e->cval.kind == ConstValue::Kind::Int) return e->cval.val == 0;
    if (e->cval.kind == ConstValue::Kind::Ptr) return e->cval.sym.empty() && e->cval.addend == 0;
    return false;
}

void Codegen::emit_global_var(Var* v) {
    int64_t al = std::max<int64_t>(1, type_align(v->ty));
    if (v->align_override > al) al = v->align_override;
    if (v->mutable_ && is_zero_value(v->init)) {
        x64.select(X64::SEC_BSS);
        x64.align_to(al);
        x64.define_label(sym_of(v));
        x64.mark_hidden(sym_of(v));
        x64.reserve_nobits((uint64_t)type_size(v->ty));
        return;
    }
    x64.select(v->mutable_ ? X64::SEC_DATA : X64::SEC_DATA_RELRO);
    x64.align_to(al);
    x64.define_label(sym_of(v));
    x64.mark_hidden(sym_of(v));
    emit_data_value(v->ty, v->init);
}

void Codegen::emit_vtable(StructDef* sd) {
    x64.select(protect ? X64::SEC_TEXT : X64::SEC_DATA_RELRO);
    x64.align_to(8);
    x64.define_label(vtable_label(sd));
    for (size_t i = 0; i < sd->vtable_funcs.size(); i++) {
        Func* f = sd->vtable_funcs[i];
        if (protect) x64.rel_diff32(map_symbol_name(sym_of(f)), vtable_label(sd), protect_slot_mask("vtable", (int)i));
        else x64.quad_ref(map_symbol_name(sym_of(f)), 0);
    }
}

void Codegen::emit_itable(StructDef* cls, IfaceImpl& impl) {
    x64.select(protect ? X64::SEC_TEXT : X64::SEC_DATA_RELRO);
    x64.align_to(8);
    x64.define_label(itable_label(cls, impl.iface));
    for (size_t i = 0; i < impl.funcs.size(); i++) {
        Func* f = impl.funcs[i];
        if (protect) x64.rel_diff32(map_symbol_name(sym_of(f)), itable_label(cls, impl.iface), protect_slot_mask("itable", (int)i));
        else x64.quad_ref(map_symbol_name(sym_of(f)), 0);
    }
}

void Codegen::emit_protected_call(Func* f, bool as_jmp) {
    auto it = protect_call_slots.find(f);
    if (it == protect_call_slots.end()) return;
    int slot = it->second;
    uint32_t mask = protect_call_mask(f);
    bool neg = protect_call_neg(f);
    uint64_t h = protect_hash(std::string("callsite:") + f->name, 0x5BE0CD19137E2179ULL);
    static const char* r64[3] = {"%r10", "%r11", "%rax"};
    static const char* r32[3] = {"%r10d", "%r11d", "%eax"};
    int base_i = (int)(h % 3);
    int tmp_i = (base_i + 1 + (int)((h >> 8) % 2)) % 3;
    if (tmp_i == base_i) tmp_i = (tmp_i + 1) % 3;
    const char* base = r64[base_i];
    const char* tmp = r64[tmp_i];
    const char* tmp32 = r32[tmp_i];
    emit_ins("leaq " + protect_call_table_label + "(%rip), " + base);
    emit_ins("movl " + std::to_string(slot * 4) + "(" + base + "), " + tmp32);
    if ((h >> 16) & 1) {
        uint32_t m1 = (uint32_t)protect_hash(std::string("split:") + f->name, 0x9B05688C2B3E6C1FULL);
        uint32_t m2 = mask ^ m1;
        emit_ins("xorl $" + std::to_string((int64_t)(int32_t)m1) + ", " + tmp32);
        emit_ins("xorl $" + std::to_string((int64_t)(int32_t)m2) + ", " + tmp32);
    } else {
        emit_ins("xorl $" + std::to_string((int64_t)(int32_t)mask) + ", " + tmp32);
    }
    emit_ins("xorl " + protect_rt_mask_label + "(%rip), " + tmp32);
    emit_ins(std::string("movslq ") + tmp32 + ", " + tmp);
    emit_ins(std::string(neg ? "subq " : "addq ") + tmp + ", " + base);
    emit_ins(std::string(as_jmp ? "jmp *" : "call *") + base);
}

void Codegen::emit_protect_call_table() {
    x64.select(X64::SEC_TEXT);
    x64.align_to(8);
    x64.define_label(protect_call_table_label);
    for (Func* f : protect_call_funcs) {
        std::string target = (protect && !f->is_lambda && f->name == "main") ? protect_main_body_sym : map_symbol_name(sym_of(f));
        x64.rel_diff32(target, protect_call_table_label, protect_call_mask(f), protect_call_neg(f));
    }
}

void Codegen::emit_protect_tables() {
    if (!protect) return;
    x64.select(X64::SEC_TEXT);
    x64.align_to(8);
    x64.define_label(protect_tables_start_label);
    for (auto& up : prog.structs) {
        StructDef* sd = up.get();
        if (sd->is_class && !sd->is_generic && sd->has_vtable && sd->vtable_id >= 0) emit_vtable(sd);
    }
    for (auto& up : prog.structs) {
        StructDef* sd = up.get();
        if (!sd->is_class || sd->is_generic) continue;
        for (auto& impl : sd->iface_impls) {
            if (impl.table_id >= 0) emit_itable(sd, impl);
        }
    }
    emit_protect_call_table();
    x64.align_to(8);
    x64.define_label(protect_tables_end_label);
}

void Codegen::emit_protect_entry_table() {
    if (!protect || protect_call_funcs.empty()) return;
    x64.select(X64::SEC_TEXT);
    x64.align_to(8);
    x64.define_label(protect_entry_table_label);
    for (Func* f : protect_call_funcs) {
        std::string target = (!f->is_lambda && f->name == "main") ? protect_main_body_sym : map_symbol_name(sym_of(f));
        x64.rel_diff32(target, protect_entry_table_label, 0, false);
    }
}

void Codegen::emit_protect_decoys() {
    if (!protect || protect_call_funcs.empty()) return;
    x64.select(X64::SEC_TEXT);
    uint64_t seed = protect_hash("decoy-functions", 0x7137449123EF65CDULL);
    int count = 7 + (int)(seed % 6);
    static const char* jregs[6] = {"%rax", "%rcx", "%rdx", "%r8", "%r9", "%r10"};
    for (int di = 0; di < count; di++) {
        seed = protect_next_state(seed);
        std::string a = ".Ldaqn_df_" + std::to_string(di) + ":\n";
        a += "\tpushq %rbp\n\tmovq %rsp, %rbp\n\tsubq $32, %rsp\n";
        int n = 4 + (int)(seed % 7);
        for (int j = 0; j < n; j++) {
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            int k = (int)((seed >> 8) % 9);
            const char* r = jregs[(seed >> 16) % 6];
            const char* r2 = jregs[(seed >> 20) % 6];
            int imm = 1 + (int)((seed >> 24) % 47);
            if (k == 0) a += "\txorq " + std::string(r) + ", " + r + "\n";
            else if (k == 1) a += "\tmovq $" + std::to_string(imm) + ", " + r + "\n";
            else if (k == 2) a += "\taddq $" + std::to_string(imm) + ", " + r + "\n";
            else if (k == 3) a += "\timulq $" + std::to_string(imm) + ", " + r + "\n";
            else if (k == 4) a += "\trolq $" + std::to_string(imm) + ", " + r + "\n";
            else if (k == 5) a += "\trorq $" + std::to_string(imm) + ", " + r + "\n";
            else if (k == 6) a += "\tsubq $" + std::to_string(imm) + ", " + r + "\n";
            else if (k == 7) a += "\txorq " + std::string(r) + ", " + r2 + "\n";
            else a += "\taddq " + std::string(r) + ", " + r2 + "\n";
        }
        seed = protect_next_state(seed);
        int slot = (int)(seed % protect_call_funcs.size());
        Func* tf = protect_call_funcs[slot];
        uint32_t mask = protect_call_mask(tf);
        bool neg = protect_call_neg(tf);
        a += "\tleaq " + protect_call_table_label + "(%rip), %r11\n";
        a += "\tmovl " + std::to_string(slot * 4) + "(%r11), %r10d\n";
        a += "\txorl $" + std::to_string((int64_t)(int32_t)mask) + ", %r10d\n";
        a += "\txorl " + protect_rt_mask_label + "(%rip), %r10d\n";
        a += "\tmovslq %r10d, %r10\n";
        a += std::string(neg ? "\tsubq " : "\taddq ") + "%r10, %r11\n";
        a += "\tcall *%r11\n";
        a += "\tleave\n\tret\n";
        x64.assemble(a);
    }
}

void Codegen::emit_global_data() {
    x64.select(protect_strings ? X64::SEC_DATA : X64::SEC_RODATA);
    if (protect_strings) {
        x64.align_to(8);
        x64.define_label(protect_string_pool_label);
        uint64_t st = protect_pool_state();
        for (size_t si = 0; si < prog.string_list.size(); si++) {
            auto& sp = prog.string_list[si];
            x64.define_label(sp.first);
            const std::string& s = sp.second;
            for (size_t i = 0; i <= s.size(); i++) {
                unsigned char c = i < s.size() ? (unsigned char)s[i] : 0;
                uint8_t key = (uint8_t)((st >> 32) & 0xFF);
                x64.emit8((uint8_t)(c ^ key));
                st = protect_next_state(st);
            }
            int dlen = protect_decoy_len(sp.first);
            uint64_t dp = protect_hash("pool-fill:" + sp.first, 0x510E527FADE682D1ULL);
            for (int j = 0; j < dlen; j++) {
                dp = protect_next_state(dp);
                unsigned char c = (unsigned char)(dp >> 24);
                uint8_t key = (uint8_t)((st >> 32) & 0xFF);
                x64.emit8((uint8_t)(c ^ key));
                st = protect_next_state(st);
            }
        }
    } else {
        for (size_t si = 0; si < prog.string_list.size(); si++) {
            auto& sp = prog.string_list[si];
            x64.define_label(sp.first);
            const std::string& s = sp.second;
            for (size_t i = 0; i <= s.size(); i++) {
                unsigned char c = i < s.size() ? (unsigned char)s[i] : 0;
                x64.emit8(c);
            }
        }
    }
    if (!protect) {
        for (auto& up : prog.structs) {
            StructDef* sd = up.get();
            if (sd->is_class && !sd->is_generic && sd->has_vtable && sd->vtable_id >= 0) emit_vtable(sd);
        }
        for (auto& up : prog.structs) {
            StructDef* sd = up.get();
            if (!sd->is_class || sd->is_generic) continue;
            for (auto& impl : sd->iface_impls) {
                if (impl.table_id >= 0) emit_itable(sd, impl);
            }
        }
    }
    for (Var* v : prog.globals) {
        if (!v->mutable_) emit_global_var(v);
    }
    for (Var* v : prog.globals) {
        if (v->mutable_) emit_global_var(v);
    }
}

void Codegen::emit_protect_decoder() {
    x64.select(X64::SEC_DATA);
    x64.align_to(4);
    x64.define_label(protect_flag_label);
    x64.emit32(0);
    x64.define_label(protect_junk_label);
    x64.emit8(1);
    x64.align_to(4);
    x64.define_label(protect_rt_mask_label);
    x64.emit32(0);
    x64.define_label(protect_poison_label);
    x64.emit32(0);
    x64.select(X64::SEC_TEXT);
    std::string ldecode = ".Ldaqn_pdecode";
    std::string lwait = ".Ldaqn_pwait";
    std::string ldone = ".Ldaqn_pdone";
    std::string a;
    auto emit_obf_imm = [&](uint64_t val, const char* reg, uint64_t salt) {
        uint64_t key = protect_hash("anti-debug-imm", salt);
        a += "\tmovabsq $" + std::to_string((int64_t)(val ^ key)) + ", " + reg + "\n";
        a += "\tmovabsq $" + std::to_string((int64_t)key) + ", %r10\n";
        a += "\txorq %r10, " + std::string(reg) + "\n";
    };
    auto emit_poison = [&](int idx) {
        uint32_t v = (uint32_t)protect_hash("poison-site:" + std::to_string(idx), 0x3C6EF372FE94F82BULL);
        v = (v & 0xFFFFFF00u) | (1u << idx);
        a += "\txorl $" + std::to_string((int64_t)(int32_t)v) + ", " + protect_poison_label + "(%rip)\n";
    };
    a += protect_init_label + ":\n";
    a += "\tmovl $157, %eax\n";
    a += "\tmovl $4, %edi\n";
    a += "\txorl %esi, %esi\n";
    a += "\txorl %edx, %edx\n";
    a += "\tsyscall\n";
    if (protect_has_main) {
        a += "\tcmpb $0x4c, main(%rip)\n";
        a += "\tje .Ldaqn_ad_main_ok\n";
        emit_poison(0);
        a += ".Ldaqn_ad_main_ok:\n";
    }
    a += "\tsubq $1024, %rsp\n";
    {
        const std::string path = "/proc/self/status";
        unsigned char buf[24] = {0};
        for (size_t i = 0; i < path.size(); i++) buf[i] = (unsigned char)path[i];
        for (int i = 0; i < 3; i++) {
            uint64_t q = 0;
            for (int j = 0; j < 8; j++) q |= ((uint64_t)buf[i * 8 + j]) << (8 * j);
            emit_obf_imm(q, "%rax", 0x100 + (uint64_t)i);
            a += "\tmovq %rax, " + std::to_string(i * 8) + "(%rsp)\n";
        }
    }
    a += "\tmovl $257, %eax\n";
    a += "\tmovl $-100, %edi\n";
    a += "\tmovq %rsp, %rsi\n";
    a += "\txorl %edx, %edx\n";
    a += "\txorl %r10d, %r10d\n";
    a += "\tsyscall\n";
    a += "\ttestq %rax, %rax\n";
    a += "\tjs .Ldaqn_ad_tamper_open\n";
    a += "\tmovq %rax, %rdi\n";
    a += "\txorl %eax, %eax\n";
    a += "\tleaq 64(%rsp), %rsi\n";
    a += "\tmovq $768, %rdx\n";
    a += "\tsyscall\n";
    a += "\tmovq %rax, %r8\n";
    a += "\tmovl $3, %eax\n";
    a += "\tsyscall\n";
    a += "\tcmpq $10, %r8\n";
    a += "\tjle .Ldaqn_ad_tamper_read\n";
    a += "\tleaq 64(%rsp), %rsi\n";
    a += "\tmovq %r8, %rcx\n";
    emit_obf_imm(0x6950726563617254ULL, "%r9", 0x200);
    a += ".Ldaqn_ad_search:\n";
    a += "\tcmpq $10, %rcx\n";
    a += "\tjl .Ldaqn_ad_tamper_search\n";
    a += "\tcmpq %r9, (%rsi)\n";
    a += "\tjne .Ldaqn_ad_next\n";
    a += "\tcmpb $0x64, 8(%rsi)\n";
    a += "\tjne .Ldaqn_ad_next\n";
    a += "\tcmpb $0x3a, 9(%rsi)\n";
    a += "\tjne .Ldaqn_ad_next\n";
    a += "\taddq $10, %rsi\n";
    a += "\tsubq $10, %rcx\n";
    a += ".Ldaqn_ad_ws:\n";
    a += "\ttestq %rcx, %rcx\n";
    a += "\tjle .Ldaqn_ad_tamper_search\n";
    a += "\tmovzbq (%rsi), %rax\n";
    a += "\tcmpb $32, %al\n";
    a += "\tje .Ldaqn_ad_ws_next\n";
    a += "\tcmpb $9, %al\n";
    a += "\tje .Ldaqn_ad_ws_next\n";
    a += "\tcmpb $48, %al\n";
    a += "\tjne .Ldaqn_ad_tamper_tracer\n";
    a += "\tincq %rsi\n";
    a += "\tdecq %rcx\n";
    a += "\tjle .Ldaqn_ad_tamper_search\n";
    a += "\tmovzbq (%rsi), %rax\n";
    a += "\tcmpb $10, %al\n";
    a += "\tje .Ldaqn_ad_done\n";
    a += "\tcmpb $13, %al\n";
    a += "\tje .Ldaqn_ad_done\n";
    a += "\tcmpb $32, %al\n";
    a += "\tje .Ldaqn_ad_done\n";
    a += "\tcmpb $9, %al\n";
    a += "\tjne .Ldaqn_ad_tamper_tracer\n";
    a += "\tjmp .Ldaqn_ad_done\n";
    a += ".Ldaqn_ad_ws_next:\n";
    a += "\tincq %rsi\n";
    a += "\tdecq %rcx\n";
    a += "\tjmp .Ldaqn_ad_ws\n";
    a += ".Ldaqn_ad_next:\n";
    a += "\tincq %rsi\n";
    a += "\tdecq %rcx\n";
    a += "\tjmp .Ldaqn_ad_search\n";
    a += ".Ldaqn_ad_tamper_open:\n";
    emit_poison(1);
    a += "\tjmp .Ldaqn_ad_done\n";
    a += ".Ldaqn_ad_tamper_read:\n";
    emit_poison(2);
    a += "\tjmp .Ldaqn_ad_done\n";
    a += ".Ldaqn_ad_tamper_search:\n";
    emit_poison(3);
    a += "\tjmp .Ldaqn_ad_done\n";
    a += ".Ldaqn_ad_tamper_tracer:\n";
    emit_poison(4);
    a += "\tjmp .Ldaqn_ad_done\n";
    a += ".Ldaqn_ad_done:\n";
    a += "\taddq $1024, %rsp\n";
    if (!protect_call_funcs.empty()) {
        a += "\tleaq " + protect_entry_table_label + "(%rip), %rdx\n";
        a += "\tmovq %rdx, %rsi\n";
        a += "\tmovq $" + std::to_string(protect_call_funcs.size()) + ", %rcx\n";
        emit_obf_imm(0x9090909090909090ULL, "%r8", 0x300);
        a += ".Ldaqn_ec_loop:\n";
        a += "\ttestq %rcx, %rcx\n";
        a += "\tjle .Ldaqn_ec_done\n";
        a += "\tmovslq (%rsi), %rax\n";
        a += "\taddq %rdx, %rax\n";
        a += "\tcmpq %r8, (%rax)\n";
        a += "\tjne .Ldaqn_ec_bad\n";
        a += "\taddq $4, %rsi\n";
        a += "\tdecq %rcx\n";
        a += "\tjmp .Ldaqn_ec_loop\n";
        a += ".Ldaqn_ec_bad:\n";
        emit_poison(5);
        a += ".Ldaqn_ec_done:\n";
    }
    a += "\trdtsc\n";
    a += "\tshlq $32, %rdx\n";
    a += "\torq %rdx, %rax\n";
    a += "\txorq %rsp, %rax\n";
    a += "\tmovl %eax, %r10d\n";
    a += "\ttestl %r10d, %r10d\n";
    a += "\tjnz .Ldaqn_tm_r\n";
    a += "\tmovl $0x9e3779b9, %r10d\n";
    a += ".Ldaqn_tm_r:\n";
    a += "\tmovl %r10d, " + protect_rt_mask_label + "(%rip)\n";
    a += "\tleaq " + protect_tables_start_label + "(%rip), %rdi\n";
    a += "\tandq $-4096, %rdi\n";
    a += "\tleaq " + protect_tables_end_label + "(%rip), %rdx\n";
    a += "\tsubq %rdi, %rdx\n";
    a += "\taddq $4095, %rdx\n";
    a += "\tandq $-4096, %rdx\n";
    a += "\tmovq %rdx, %rsi\n";
    a += "\tmovl $10, %eax\n";
    a += "\tmovl $7, %edx\n";
    a += "\tsyscall\n";
    a += "\ttestq %rax, %rax\n";
    a += "\tjne .Ldaqn_tm_fail\n";
    a += "\tmovl " + protect_rt_mask_label + "(%rip), %r10d\n";
    a += "\txorl " + protect_poison_label + "(%rip), %r10d\n";
    a += "\tleaq " + protect_tables_start_label + "(%rip), %rsi\n";
    a += "\tleaq " + protect_tables_end_label + "(%rip), %rdi\n";
    a += ".Ldaqn_tm_loop:\n";
    a += "\tcmpq %rdi, %rsi\n";
    a += "\tjae .Ldaqn_tm_mut_done\n";
    a += "\txorl %r10d, (%rsi)\n";
    a += "\taddq $4, %rsi\n";
    a += "\tjmp .Ldaqn_tm_loop\n";
    a += ".Ldaqn_tm_mut_done:\n";
    a += "\tleaq " + protect_tables_start_label + "(%rip), %rdi\n";
    a += "\tandq $-4096, %rdi\n";
    a += "\tleaq " + protect_tables_end_label + "(%rip), %rdx\n";
    a += "\tsubq %rdi, %rdx\n";
    a += "\taddq $4095, %rdx\n";
    a += "\tandq $-4096, %rdx\n";
    a += "\tmovq %rdx, %rsi\n";
    a += "\tmovl $10, %eax\n";
    a += "\tmovl $5, %edx\n";
    a += "\tsyscall\n";
    a += "\tjmp .Ldaqn_tm_skip\n";
    a += ".Ldaqn_tm_fail:\n";
    a += "\tmovl $0, " + protect_rt_mask_label + "(%rip)\n";
    a += ".Ldaqn_tm_skip:\n";
    a += "\tcmpl $2, " + protect_flag_label + "(%rip)\n";
    a += "\tje " + ldone + "\n";
    a += "\txorl %eax, %eax\n";
    a += "\tmovl $1, %ecx\n";
    a += "\tlock cmpxchgl %ecx, " + protect_flag_label + "(%rip)\n";
    a += "\tje " + ldecode + "\n";
    a += "\tcmpl $1, %eax\n";
    a += "\tje " + lwait + "\n";
    a += ldone + ":\n";
    a += "\tret\n";
    a += lwait + ":\n";
    a += "\tmovl " + protect_flag_label + "(%rip), %eax\n";
    a += "\tcmpl $1, %eax\n";
    a += "\tje " + lwait + "\n";
    a += "\tret\n";
    a += ldecode + ":\n";
    if (protect_strings) {
        uint64_t total = 0;
        for (auto& sp : prog.string_list) {
            total += (uint64_t)sp.second.size() + 1 + (uint64_t)protect_decoy_len(sp.first);
        }
        uint64_t st = protect_pool_state();
        std::string loop = ".Ldaqn_pd";
        a += "\tleaq " + protect_string_pool_label + "(%rip), %rdx\n";
        a += "\tmovabsq $" + std::to_string((int64_t)st) + ", %r8\n";
        a += "\tmovl " + protect_poison_label + "(%rip), %eax\n";
        a += "\tmovslq %eax, %rax\n";
        a += "\txorq %rax, %r8\n";
        a += "\tmovq $" + std::to_string(total) + ", %rcx\n";
        a += loop + ":\n";
        a += "\tmovq %r8, %rax\n";
        a += "\tshrq $32, %rax\n";
        a += "\txorb %al, (%rdx)\n";
        a += "\tmovq %r8, %rax\n";
        a += "\tshrq $12, %rax\n";
        a += "\txorq %rax, %r8\n";
        a += "\tmovq %r8, %rax\n";
        a += "\tshlq $25, %rax\n";
        a += "\txorq %rax, %r8\n";
        a += "\tmovq %r8, %rax\n";
        a += "\tshrq $27, %rax\n";
        a += "\txorq %rax, %r8\n";
        a += "\tincq %rdx\n";
        a += "\tdecq %rcx\n";
        a += "\tjnz " + loop + "\n";
    }
    a += "\tmovl $2, " + protect_flag_label + "(%rip)\n";
    a += "\tret\n";
    x64.assemble(a);
}

std::string Codegen::run() {
    if (protect) {
        g_protect_seed = random_build_seed();
        protect_init_label = protect_ident("_dqn_d", "init");
        protect_flag_label = protect_ident("_dqn_d", "flag");
        protect_junk_label = protect_ident("_dqn_d", "junk");
        protect_call_table_label = protect_ident("_dqn_ct", "table");
        protect_entry_table_label = protect_ident("_dqn_et", "entry");
        protect_tables_start_label = protect_ident("_dqn_ts", "start");
        protect_tables_end_label = protect_ident("_dqn_te", "end");
        protect_rt_mask_label = protect_ident("_dqn_d", "rtmask");
        protect_poison_label = protect_ident("_dqn_d", "poison");
        protect_string_pool_label = protect_ident("_dqn_sp", "pool");
        protect_main_body_sym = protect_ident("_dqn_b", "main");
        protect_has_main = false;
        protect_strings = !prog.string_list.empty();
        for (auto& up : prog.funcs) {
            Func* f = up.get();
            if (f->is_extern) continue;
            if (f->is_defined && f->name == "main" && !f->is_lambda) protect_has_main = true;
            if (f->name == "main" || f->name == "_start") continue;
            if (!name_syms.count(f->name)) name_syms[f->name] = protect_ident("_dqn_f", f->name);
        }
        for (Var* v : prog.globals) {
            if (v->is_extern) continue;
            if (!name_syms.count(v->label)) name_syms[v->label] = protect_ident("_dqn_v", v->label);
        }
        for (auto& up : prog.funcs) {
            Func* f = up.get();
            if (f->is_extern || f->naked || (!f->is_defined && !f->is_lambda)) continue;
            if (f->name == "_start") continue;
            if (protect_call_slots.count(f)) continue;
            int id = (int)protect_call_funcs.size();
            protect_call_slots[f] = id;
            protect_call_funcs.push_back(f);
        }
    }
    for (auto& f : prog.funcs) {
        if (f->is_defined) gen_func(f.get());
    }
    if (protect) emit_protect_decoys();
    emit_global_data();
    if (protect) {
        emit_protect_decoder();
        emit_protect_tables();
        emit_protect_entry_table();
    }
    bool has_user_start = false;
    for (auto& f : prog.funcs) {
        if (f->is_defined && f->name == "_start") has_user_start = true;
    }
    if (freestanding && !has_user_start) {
        std::string start;
        start += ".globl _start\n";
        start += "\t.text\n";
        start += ".type _start, @function\n";
        start += "_start:\n";
        start += "\txorl %ebp, %ebp\n";
        start += "\tmovq (%rsp), %rdi\n";
        start += "\tleaq 8(%rsp), %rsi\n";
        start += "\tandq $-16, %rsp\n";
        start += "\tcall main\n";
        start += "\tmovl %eax, %edi\n";
        start += "\tmovl $60, %eax\n";
        start += "\tsyscall\n";
        x64.select(X64::SEC_TEXT);
        x64.assemble(start);
    }
    return x64.finalize(freestanding, image_base, flat_bin, multiboot1);
}
