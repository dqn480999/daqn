#include "daqn.hpp"
#include <cerrno>
#include <cctype>

namespace {

struct RegDef {
    const char* name;
    int code;
    int size;
};

const RegDef REGS[] = {
    {"%rax", 0, 64}, {"%rcx", 1, 64}, {"%rdx", 2, 64}, {"%rbx", 3, 64},
    {"%rsp", 4, 64}, {"%rbp", 5, 64}, {"%rsi", 6, 64}, {"%rdi", 7, 64},
    {"%r8", 8, 64}, {"%r9", 9, 64}, {"%r10", 10, 64}, {"%r11", 11, 64},
    {"%r12", 12, 64}, {"%r13", 13, 64}, {"%r14", 14, 64}, {"%r15", 15, 64},
    {"%eax", 0, 32}, {"%ecx", 1, 32}, {"%edx", 2, 32}, {"%ebx", 3, 32},
    {"%esp", 4, 32}, {"%ebp", 5, 32}, {"%esi", 6, 32}, {"%edi", 7, 32},
    {"%r8d", 8, 32}, {"%r9d", 9, 32}, {"%r10d", 10, 32}, {"%r11d", 11, 32},
    {"%r12d", 12, 32}, {"%r13d", 13, 32}, {"%r14d", 14, 32}, {"%r15d", 15, 32},
    {"%ax", 0, 16}, {"%cx", 1, 16}, {"%dx", 2, 16}, {"%bx", 3, 16},
    {"%sp", 4, 16}, {"%bp", 5, 16}, {"%si", 6, 16}, {"%di", 7, 16},
    {"%r8w", 8, 16}, {"%r9w", 9, 16}, {"%r10w", 10, 16}, {"%r11w", 11, 16},
    {"%r12w", 12, 16}, {"%r13w", 13, 16}, {"%r14w", 14, 16}, {"%r15w", 15, 16},
    {"%al", 0, 8}, {"%cl", 1, 8}, {"%dl", 2, 8}, {"%bl", 3, 8},
    {"%spl", 4, 8}, {"%bpl", 5, 8}, {"%sil", 6, 8}, {"%dil", 7, 8},
    {"%r8b", 8, 8}, {"%r9b", 9, 8}, {"%r10b", 10, 8}, {"%r11b", 11, 8},
    {"%r12b", 12, 8}, {"%r13b", 13, 8}, {"%r14b", 14, 8}, {"%r15b", 15, 8},
    {"%xmm0", 0, 128}, {"%xmm1", 1, 128}, {"%xmm2", 2, 128}, {"%xmm3", 3, 128},
    {"%xmm4", 4, 128}, {"%xmm5", 5, 128}, {"%xmm6", 6, 128}, {"%xmm7", 7, 128},
    {"%xmm8", 8, 128}, {"%xmm9", 9, 128}, {"%xmm10", 10, 128}, {"%xmm11", 11, 128},
    {"%xmm12", 12, 128}, {"%xmm13", 13, 128}, {"%xmm14", 14, 128}, {"%xmm15", 15, 128},
};

bool find_reg(const std::string& name, int* code, int* size) {
    for (const auto& r : REGS) {
        if (name == r.name) {
            *code = r.code;
            *size = r.size;
            return true;
        }
    }
    return false;
}

std::string trim(const std::string& s) {
    size_t a = 0;
    size_t b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
    return s.substr(a, b - a);
}

bool parse_number(const std::string& s, int64_t* out) {
    if (s.empty()) return false;
    char* end = nullptr;
    errno = 0;
    long long v = strtoll(s.c_str(), &end, 0);
    if (end == s.c_str() || *end != '\0') return false;
    *out = (int64_t)v;
    return true;
}

struct Op {
    enum Kind { REG, IMM, MEM, LABEL, SPECIAL } kind = IMM;
    int special = 0;
    int specode = 0;
    int reg = -1;
    int regsize = 0;
    int64_t imm = 0;
    int base = -1;
    int index = -1;
    int scale = 1;
    int64_t disp = 0;
    int base_size = 0;
    int index_size = 0;
    bool rip = false;
    bool got = false;
    bool symbolic = false;
    std::string sym;
    int64_t sym_addend = 0;
};

Op parse_operand(const std::string& raw) {
    Op op;
    std::string s = trim(raw);
    if (s.empty()) return op;
    if (s[0] == '*') s = trim(s.substr(1));
    if (s[0] == '$') {
        op.kind = Op::IMM;
        std::string rest = trim(s.substr(1));
        if (parse_number(rest, &op.imm)) return op;
        op.symbolic = true;
        op.sym = rest;
        op.sym_addend = 0;
        size_t cut = rest.find_first_of("+", 1);
        if (cut != std::string::npos) {
            op.sym = rest.substr(0, cut);
            parse_number(rest.substr(cut), &op.sym_addend);
        }
        return op;
    }
    size_t lp = s.find('(');
    if (lp != std::string::npos) {
        op.kind = Op::MEM;
        size_t rp = s.rfind(')');
        std::string disp = trim(s.substr(0, lp));
        std::string inside = s.substr(lp + 1, rp - lp - 1);
        std::vector<std::string> parts;
        size_t start = 0;
        while (start <= inside.size()) {
            size_t c = inside.find(',', start);
            if (c == std::string::npos) c = inside.size();
            parts.push_back(trim(inside.substr(start, c - start)));
            start = c + 1;
        }
        if (parts.size() >= 1 && parts[0] == "%rip") {
            op.rip = true;
            op.sym = disp;
            op.sym_addend = 0;
            size_t cut = disp.find_first_of("+-", 1);
            if (cut != std::string::npos) {
                op.sym = disp.substr(0, cut);
                parse_number(disp.substr(cut), &op.sym_addend);
            }
            const std::string got_suffix = "@GOTPCREL";
            if (op.sym.size() > got_suffix.size() &&
                op.sym.compare(op.sym.size() - got_suffix.size(), got_suffix.size(), got_suffix) == 0) {
                op.sym = op.sym.substr(0, op.sym.size() - got_suffix.size());
                op.got = true;
            }
            return op;
        }
        int code = 0;
        int size = 0;
        if (parts.size() >= 1 && !parts[0].empty() && find_reg(parts[0], &code, &size)) {
            op.base = code;
            op.base_size = size;
        }
        if (parts.size() >= 2 && !parts[1].empty() && find_reg(parts[1], &code, &size)) {
            op.index = code;
            op.index_size = size;
        }
        if (parts.size() >= 3) op.scale = (int)strtol(parts[2].c_str(), nullptr, 10);
        if (!disp.empty()) parse_number(disp, &op.disp);
        return op;
    }
    if (s[0] == '%') {
        if (find_reg(s, &op.reg, &op.regsize)) {
            op.kind = Op::REG;
            return op;
        }
        if (s.size() >= 3 && s[1] == 'c' && s[2] == 'r' && isdigit((unsigned char)s[3])) {
            op.kind = Op::SPECIAL;
            op.special = 1;
            op.specode = atoi(s.c_str() + 3);
            return op;
        }
        if (s.size() >= 3 && s[1] == 'd' && s[2] == 'r' && isdigit((unsigned char)s[3])) {
            op.kind = Op::SPECIAL;
            op.special = 2;
            op.specode = atoi(s.c_str() + 3);
            return op;
        }
        if (s == "%es") { op.kind = Op::SPECIAL; op.special = 3; op.specode = 0; return op; }
        if (s == "%cs") { op.kind = Op::SPECIAL; op.special = 3; op.specode = 1; return op; }
        if (s == "%ss") { op.kind = Op::SPECIAL; op.special = 3; op.specode = 2; return op; }
        if (s == "%ds") { op.kind = Op::SPECIAL; op.special = 3; op.specode = 3; return op; }
        if (s == "%fs") { op.kind = Op::SPECIAL; op.special = 3; op.specode = 4; return op; }
        if (s == "%gs") { op.kind = Op::SPECIAL; op.special = 3; op.specode = 5; return op; }
        op.kind = Op::REG;
        return op;
    }
    op.kind = Op::LABEL;
    op.sym = s;
    return op;
}

std::vector<std::string> split_operands(const std::string& rest) {
    std::vector<std::string> out;
    if (trim(rest).empty()) return out;
    int depth = 0;
    size_t start = 0;
    for (size_t i = 0; i <= rest.size(); i++) {
        char c = i < rest.size() ? rest[i] : ',';
        if (c == '(') depth++;
        else if (c == ')') depth--;
        else if (c == ',' && depth == 0) {
            out.push_back(trim(rest.substr(start, i - start)));
            start = i + 1;
        }
    }
    return out;
}

void put_rex(X64& x, bool w, int reg, int rmcode, int idx, bool force) {
    if (reg < 0) reg = 0;
    if (rmcode < 0) rmcode = 0;
    if (x.code_bits != 64) {
        if (w) fail(SourceLoc{}, "x64: 64-bit instruction is not allowed in 16/32-bit mode");
        if (reg >= 8 || rmcode >= 8 || (idx >= 0 && idx >= 8)) {
            fail(SourceLoc{}, "x64: registers r8-r15 are not available in 16/32-bit mode");
        }
        return;
    }
    int rex = 0x40 | (w ? 8 : 0) | (((reg >> 3) & 1) << 2) | ((idx >= 0 ? ((idx >> 3) & 1) : 0) << 1) | ((rmcode >> 3) & 1);
    bool need = w || reg >= 8 || (idx >= 0 && idx >= 8) || rmcode >= 8 || force;
    if (need) x.emit8((uint8_t)rex);
}

void put_modrm_mem16(X64& x, int reg, const Op& m) {
    int base = m.base;
    int index = m.index;
    int rm = -1;
    bool has_disp16 = false;
    if (base == 3 && index == 6) rm = 0;
    else if (base == 3 && index == 7) rm = 1;
    else if (base == 5 && index == 6) rm = 2;
    else if (base == 5 && index == 7) rm = 3;
    else if (base == 6 && index < 0) rm = 4;
    else if (base == 7 && index < 0) rm = 5;
    else if (base == 3 && index < 0) rm = 7;
    else if (base == 5 && index < 0) {
        rm = 6;
    } else {
        fail(SourceLoc{}, "x64: unsupported 16-bit addressing mode");
    }
    if (base == 5 && index < 0) {
        bool fits8 = m.disp >= -128 && m.disp <= 127;
        int mod = fits8 ? 1 : 2;
        x.emit8((uint8_t)((mod << 6) | ((reg & 7) << 3) | rm));
        if (mod == 1) x.emit8((uint8_t)(int8_t)m.disp);
        else x.emit16((uint16_t)m.disp);
        return;
    }
    int mod = 0;
    if (m.disp == 0) mod = 0;
    else if (m.disp >= -128 && m.disp <= 127) mod = 1;
    else {
        mod = 2;
        has_disp16 = true;
    }
    x.emit8((uint8_t)((mod << 6) | ((reg & 7) << 3) | rm));
    if (mod == 1) x.emit8((uint8_t)(int8_t)m.disp);
    else if (mod == 2) {
        if (has_disp16) x.emit16((uint16_t)m.disp);
    }
}

void put_modrm_mem(X64& x, int reg, const Op& m) {
    if (x.code_bits == 16 && m.base_size != 32 && m.index_size != 32) {
        put_modrm_mem16(x, reg, m);
        return;
    }
    if (m.rip) {
        x.emit8((uint8_t)(((reg & 7) << 3) | 5));
        x.add_fixup(m.got ? 3 : 1, m.sym, m.sym_addend);
        return;
    }
    int base = m.base;
    int index = m.index;
    bool fits8 = m.disp >= -128 && m.disp <= 127;
    int mod = 0;
    bool need_sib = index >= 0 || ((base & 7) == 4);
    if ((base & 7) == 5 && m.disp == 0) mod = 1;
    else if (m.disp == 0) mod = 0;
    else if (fits8) mod = 1;
    else mod = 2;
    if (need_sib) {
        x.emit8((uint8_t)((mod << 6) | ((reg & 7) << 3) | 4));
        int ss = index >= 0 ? (m.scale == 8 ? 3 : m.scale == 4 ? 2 : m.scale == 2 ? 1 : 0) : 0;
        int idx = index >= 0 ? index : 4;
        x.emit8((uint8_t)((ss << 6) | ((idx & 7) << 3) | (base & 7)));
    } else {
        x.emit8((uint8_t)((mod << 6) | ((reg & 7) << 3) | (base & 7)));
    }
    if (mod == 1) x.emit8((uint8_t)(int8_t)m.disp);
    else if (mod == 2) x.emit32((uint32_t)(int32_t)m.disp);
}

void put_modrm_reg(X64& x, int reg, int rm) {
    x.emit8((uint8_t)(0xC0 | ((reg & 7) << 3) | (rm & 7)));
}

void put_modrm(X64& x, int reg, const Op& rm) {
    if (rm.kind == Op::REG) put_modrm_reg(x, reg, rm.reg);
    else put_modrm_mem(x, reg, rm);
}

int rm_code(const Op& rm) {
    return rm.kind == Op::REG ? rm.reg : rm.base;
}

int rm_index(const Op& rm) {
    return rm.kind == Op::MEM ? rm.index : -1;
}

bool byte_force(const Op& rm, int reg, bool reg_byte) {
    bool f = false;
    if (rm.kind == Op::REG && rm.regsize == 8 && rm.reg >= 4 && rm.reg < 8) f = true;
    if (reg_byte && reg >= 4 && reg < 8) f = true;
    return f;
}

int alu_ext(const std::string& base) {
    if (base == "add") return 0;
    if (base == "or") return 1;
    if (base == "and") return 4;
    if (base == "sub") return 5;
    if (base == "xor") return 6;
    if (base == "cmp") return 7;
    return -1;
}

int jcc_code(const std::string& mn) {
    if (mn == "je" || mn == "jz") return 0x84;
    if (mn == "jne" || mn == "jnz") return 0x85;
    if (mn == "jb" || mn == "jc") return 0x82;
    if (mn == "jae" || mn == "jnc") return 0x83;
    if (mn == "jbe") return 0x86;
    if (mn == "ja") return 0x87;
    if (mn == "js") return 0x88;
    if (mn == "jns") return 0x89;
    if (mn == "jl") return 0x8C;
    if (mn == "jge") return 0x8D;
    if (mn == "jle") return 0x8E;
    if (mn == "jg") return 0x8F;
    return -1;
}

int setcc_code(const std::string& mn) {
    if (mn == "sete") return 0x94;
    if (mn == "setne") return 0x95;
    if (mn == "setb") return 0x92;
    if (mn == "setae") return 0x93;
    if (mn == "setbe") return 0x96;
    if (mn == "seta") return 0x97;
    if (mn == "setp") return 0x9A;
    if (mn == "setnp") return 0x9B;
    if (mn == "setl") return 0x9C;
    if (mn == "setge") return 0x9D;
    if (mn == "setle") return 0x9E;
    if (mn == "setg") return 0x9F;
    return -1;
}

int suffix_size(const std::string& mn) {
    if (mn.empty()) return 0;
    char c = mn.back();
    if (c == 'b') return 8;
    if (c == 'w') return 16;
    if (c == 'l') return 32;
    if (c == 'q') return 64;
    return 0;
}

void encode_ins(X64& x, const std::string& mn, const std::vector<Op>& ops) {
    auto op = [&](size_t i) -> const Op& { return ops[i]; };
    int sz = suffix_size(mn);
    bool code16 = x.code_bits == 16;
    bool code32 = x.code_bits == 32;
    if (x.code_bits != 64 && sz == 64) {
        fail(SourceLoc{}, "x64: 64-bit instruction '" + mn + "' is not allowed in " + std::to_string(x.code_bits) + "-bit mode");
    }
    bool w = x.code_bits == 64 && sz == 64;
    bool p66 = code16 ? (sz == 32) : (sz == 16);
    if (x.code_bits != 64) {
        bool need67 = false;
        for (const auto& o : ops) {
            if (o.kind != Op::MEM) continue;
            if (code16 && ((o.base >= 0 && o.base_size == 32) || (o.index >= 0 && o.index_size == 32))) need67 = true;
            if (code32 && ((o.base >= 0 && o.base_size == 16) || (o.index >= 0 && o.index_size == 16))) need67 = true;
        }
        if (need67) x.emit8(0x67);
    }

    if (mn == "ret") { x.emit8(0xC3); return; }
    if (mn == "leave") { x.emit8(0xC9); return; }
    if (mn == "syscall") { x.emit8(0x0F); x.emit8(0x05); return; }
    if (mn == "cqto") { x.emit8(0x48); x.emit8(0x99); return; }
    if (mn == "nop") { x.emit8(0x90); return; }
    {
        struct SysIns { const char* name; const uint8_t* bytes; int len; };
        static const uint8_t b_cli[] = {0xFA};
        static const uint8_t b_sti[] = {0xFB};
        static const uint8_t b_hlt[] = {0xF4};
        static const uint8_t b_iretq[] = {0x48, 0xCF};
        static const uint8_t b_iret[] = {0xCF};
        static const uint8_t b_cld[] = {0xFC};
        static const uint8_t b_std[] = {0xFD};
        static const uint8_t b_clc[] = {0xF8};
        static const uint8_t b_stc[] = {0xF9};
        static const uint8_t b_cmc[] = {0xF5};
        static const uint8_t b_pause[] = {0xF3, 0x90};
        static const uint8_t b_rdtsc[] = {0x0F, 0x31};
        static const uint8_t b_rdtscp[] = {0x0F, 0x01, 0xF9};
        static const uint8_t b_rdpmc[] = {0x0F, 0x33};
        static const uint8_t b_cpuid[] = {0x0F, 0xA2};
        static const uint8_t b_rdmsr[] = {0x0F, 0x32};
        static const uint8_t b_wrmsr[] = {0x0F, 0x30};
        static const uint8_t b_swapgs[] = {0x0F, 0x01, 0xF8};
        static const uint8_t b_sysretq[] = {0x48, 0x0F, 0x07};
        static const uint8_t b_clts[] = {0x0F, 0x06};
        static const uint8_t b_invd[] = {0x0F, 0x08};
        static const uint8_t b_wbinvd[] = {0x0F, 0x09};
        static const uint8_t b_ud2[] = {0x0F, 0x0B};
        static const uint8_t b_mfence[] = {0x0F, 0xAE, 0xF0};
        static const uint8_t b_lfence[] = {0x0F, 0xAE, 0xE8};
        static const uint8_t b_sfence[] = {0x0F, 0xAE, 0xF8};
        static const uint8_t b_xgetbv[] = {0x0F, 0x01, 0xD0};
        static const uint8_t b_xsetbv[] = {0x0F, 0x01, 0xD1};
        static const uint8_t b_endbr64[] = {0xF3, 0x0F, 0x1E, 0xFA};
        static const uint8_t b_sysexitq[] = {0x48, 0x0F, 0x35};
        static const uint8_t b_int3[] = {0xCC};
        static const SysIns INS[] = {
            {"cli", b_cli, 1}, {"sti", b_sti, 1}, {"hlt", b_hlt, 1}, {"iretq", b_iretq, 2}, {"iret", b_iret, 1},
            {"cld", b_cld, 1}, {"std", b_std, 1}, {"clc", b_clc, 1}, {"stc", b_stc, 1}, {"cmc", b_cmc, 1},
            {"pause", b_pause, 2}, {"rdtsc", b_rdtsc, 2}, {"rdtscp", b_rdtscp, 3}, {"rdpmc", b_rdpmc, 2},
            {"cpuid", b_cpuid, 2}, {"rdmsr", b_rdmsr, 2}, {"wrmsr", b_wrmsr, 2}, {"swapgs", b_swapgs, 3},
            {"sysretq", b_sysretq, 3}, {"clts", b_clts, 2}, {"invd", b_invd, 2}, {"wbinvd", b_wbinvd, 2},
            {"ud2", b_ud2, 2}, {"mfence", b_mfence, 3}, {"lfence", b_lfence, 3}, {"sfence", b_sfence, 3},
            {"xgetbv", b_xgetbv, 3}, {"xsetbv", b_xsetbv, 3}, {"endbr64", b_endbr64, 4}, {"sysexitq", b_sysexitq, 3},
            {"int3", b_int3, 1}
        };
        for (const auto& si : INS) {
            if (mn == si.name) {
                for (int i = 0; i < si.len; i++) x.emit8(si.bytes[i]);
                return;
            }
        }
    }
    if (mn == "inb" || mn == "inw" || mn == "inl" || mn == "outb" || mn == "outw" || mn == "outl") {
        bool is_in = mn[0] == 'i';
        char szc = mn[is_in ? 2 : 3];
        bool is_byte = szc == 'b';
        bool is_word = szc == 'w';
        if (!is_byte) {
            bool need66 = code16 ? !is_word : is_word;
            if (need66) x.emit8(0x66);
        }
        const Op& a = op(0);
        const Op& b = op(1);
        if (is_in) {
            if (a.kind == Op::IMM) {
                x.emit8(is_byte ? 0xE4 : 0xE5);
                x.emit8((uint8_t)a.imm);
            } else {
                x.emit8(is_byte ? 0xEC : 0xED);
            }
            return;
        } else {
            if (b.kind == Op::IMM) {
                x.emit8(is_byte ? 0xE6 : 0xE7);
                x.emit8((uint8_t)b.imm);
            } else {
                x.emit8(is_byte ? 0xEE : 0xEF);
            }
            (void)is_word;
            return;
        }
    }
    {
        struct ExtIns { const char* name; uint8_t op2; uint8_t ext; };
        static const ExtIns EXT[] = {
            {"lgdt", 0x01, 2}, {"lidt", 0x01, 3}, {"sgdt", 0x01, 0}, {"sidt", 0x01, 1}, {"invlpg", 0x01, 7},
            {"lldt", 0x00, 2}, {"ltr", 0x00, 3}, {"sldt", 0x00, 0}, {"str", 0x00, 1}, {"lmsw", 0x01, 6}, {"smsw", 0x01, 4}
        };
        for (const auto& ei : EXT) {
            if (mn == ei.name) {
                const Op& m = op(0);
                put_rex(x, false, 0, rm_code(m), rm_index(m), false);
                x.emit8(0x0F);
                x.emit8(ei.op2);
                put_modrm(x, ei.ext, m);
                return;
            }
        }
    }

    if (mn == "rep") {
        const Op& a = op(0);
        struct RepIns { const char* name; uint8_t opc; bool word; };
        static const RepIns REPS[] = {
            {"movsb", 0xA4, false}, {"movsw", 0xA5, true}, {"stosb", 0xAA, false}, {"stosw", 0xAB, true},
            {"lodsb", 0xAC, false}, {"lodsw", 0xAD, true}, {"scasb", 0xAE, false}, {"scasw", 0xAF, true},
            {"cmpsb", 0xA6, false}, {"cmpsw", 0xA7, true}
        };
        for (const auto& ri : REPS) {
            if (a.sym == ri.name) {
                x.emit8(0xF3);
                if (ri.word && x.code_bits != 16) x.emit8(0x66);
                x.emit8(ri.opc);
                return;
            }
        }
        fail(SourceLoc{}, "x64: unsupported rep instruction '" + a.sym + "'");
    }
    {
        struct StrIns { const char* name; uint8_t opc; bool word; };
        static const StrIns STRS[] = {
            {"movsb", 0xA4, false}, {"movsw", 0xA5, true}, {"stosb", 0xAA, false}, {"stosw", 0xAB, true},
            {"lodsb", 0xAC, false}, {"lodsw", 0xAD, true}, {"scasb", 0xAE, false}, {"scasw", 0xAF, true},
            {"cmpsb", 0xA6, false}, {"cmpsw", 0xA7, true}
        };
        for (const auto& si : STRS) {
            if (mn == si.name) {
                if (si.word && x.code_bits != 16) x.emit8(0x66);
                x.emit8(si.opc);
                return;
            }
        }
    }

    if (mn == "jmp") {
        if (op(0).kind == Op::REG || op(0).kind == Op::MEM) {
            put_rex(x, false, 0, rm_code(op(0)), rm_index(op(0)), false);
            x.emit8(0xFF);
            put_modrm(x, 4, op(0));
            return;
        }
        if (code16) x.emit8(0x66);
        x.emit8(0xE9);
        std::string sym = op(0).sym;
        if (sym.size() > 4 && sym.compare(sym.size() - 4, 4, "@PLT") == 0) sym = sym.substr(0, sym.size() - 4);
        x.add_fixup(0, sym, 0);
        return;
    }
    int jc = jcc_code(mn);
    if (jc >= 0) {
        if (code16) x.emit8(0x66);
        x.emit8(0x0F);
        x.emit8((uint8_t)jc);
        x.add_fixup(0, op(0).sym, 0);
        return;
    }
    int sc = setcc_code(mn);
    if (sc >= 0) {
        int dst = ops.empty() ? 0 : op(0).reg;
        bool force = dst >= 4 && dst < 8;
        if (dst >= 8) x.emit8(0x41);
        else if (force) x.emit8(0x40);
        x.emit8(0x0F);
        x.emit8((uint8_t)sc);
        x.emit8((uint8_t)(0xC0 | (dst & 7)));
        return;
    }
    {
        auto is_xmm = [&](const Op& o) { return o.kind == Op::REG && o.regsize == 128; };
        auto sse_prefix = [&](bool dbl) { x.emit8(dbl ? 0xF2 : 0xF3); };
        if (mn == "movss" || mn == "movsd") {
            bool dbl = mn == "movsd";
            const Op& src = op(0);
            const Op& dst = op(1);
            if (is_xmm(dst)) {
                sse_prefix(dbl);
                put_rex(x, false, dst.reg, rm_code(src), rm_index(src), false);
                x.emit8(0x0F);
                x.emit8(0x10);
                if (src.kind == Op::REG) put_modrm_reg(x, dst.reg, src.reg);
                else put_modrm_mem(x, dst.reg, src);
                return;
            }
            if (is_xmm(src) && dst.kind == Op::MEM) {
                sse_prefix(dbl);
                put_rex(x, false, src.reg, dst.base, dst.index, false);
                x.emit8(0x0F);
                x.emit8(0x11);
                put_modrm_mem(x, src.reg, dst);
                return;
            }
            fail(SourceLoc{}, "x64: unsupported form '" + mn + "'");
        }
        if (mn == "addss" || mn == "addsd" || mn == "subss" || mn == "subsd" || mn == "mulss" || mn == "mulsd" || mn == "divss" || mn == "divsd") {
            bool dbl = mn.size() == 5 && mn[3] == 's' && mn[4] == 'd';
            if (mn.size() == 5 && mn[3] == 's' && mn[4] == 'd') dbl = true;
            if (mn.size() == 5 && mn[3] == 's' && mn[4] == 's') dbl = false;
            const Op& src = op(0);
            const Op& dst = op(1);
            sse_prefix(dbl);
            put_rex(x, false, dst.reg, rm_code(src), rm_index(src), false);
            x.emit8(0x0F);
            uint8_t opc = 0x58;
            if (mn[0] == 's') opc = 0x5C;
            else if (mn[0] == 'm') opc = 0x59;
            else if (mn[0] == 'd') opc = 0x5E;
            x.emit8(opc);
            put_modrm(x, dst.reg, src);
            return;
        }
        if (mn == "ucomiss" || mn == "ucomisd") {
            bool dbl = mn == "ucomisd";
            const Op& src = op(0);
            const Op& dst = op(1);
            if (dbl) x.emit8(0x66);
            put_rex(x, false, dst.reg, rm_code(src), rm_index(src), false);
            x.emit8(0x0F);
            x.emit8(0x2E);
            put_modrm(x, dst.reg, src);
            return;
        }
        if (mn == "cvtss2sd" || mn == "cvtsd2ss") {
            const Op& src = op(0);
            const Op& dst = op(1);
            sse_prefix(mn == "cvtsd2ss");
            put_rex(x, false, dst.reg, rm_code(src), rm_index(src), false);
            x.emit8(0x0F);
            x.emit8(0x5A);
            put_modrm(x, dst.reg, src);
            return;
        }
        if (mn == "cvtsi2ssq" || mn == "cvtsi2sdq") {
            const Op& src = op(0);
            const Op& dst = op(1);
            sse_prefix(mn == "cvtsi2sdq");
            put_rex(x, true, dst.reg, rm_code(src), rm_index(src), false);
            x.emit8(0x0F);
            x.emit8(0x2A);
            put_modrm(x, dst.reg, src);
            return;
        }
        if (mn == "cvttss2siq" || mn == "cvttsd2siq") {
            const Op& src = op(0);
            const Op& dst = op(1);
            sse_prefix(mn == "cvttsd2siq");
            put_rex(x, true, dst.reg, rm_code(src), rm_index(src), false);
            x.emit8(0x0F);
            x.emit8(0x2C);
            put_modrm(x, dst.reg, src);
            return;
        }
        if (mn == "xorps") {
            const Op& src = op(0);
            const Op& dst = op(1);
            put_rex(x, false, dst.reg, rm_code(src), rm_index(src), false);
            x.emit8(0x0F);
            x.emit8(0x57);
            put_modrm(x, dst.reg, src);
            return;
        }
        if (mn == "movd") {
            const Op& src = op(0);
            const Op& dst = op(1);
            if (is_xmm(dst)) {
                x.emit8(0x66);
                put_rex(x, false, dst.reg, rm_code(src), rm_index(src), false);
                x.emit8(0x0F);
                x.emit8(0x6E);
                put_modrm(x, dst.reg, src);
                return;
            }
            if (is_xmm(src)) {
                x.emit8(0x66);
                put_rex(x, false, src.reg, rm_code(dst), rm_index(dst), false);
                x.emit8(0x0F);
                x.emit8(0x7E);
                put_modrm(x, src.reg, dst);
                return;
            }
            fail(SourceLoc{}, "x64: unsupported movd form");
        }
        if (mn == "movq" && (is_xmm(op(0)) || is_xmm(op(1)))) {
            const Op& src = op(0);
            const Op& dst = op(1);
            if (is_xmm(dst)) {
                x.emit8(0x66);
                put_rex(x, true, dst.reg, rm_code(src), rm_index(src), false);
                x.emit8(0x0F);
                x.emit8(0x6E);
                put_modrm(x, dst.reg, src);
                return;
            }
            if (is_xmm(src)) {
                x.emit8(0x66);
                put_rex(x, true, src.reg, rm_code(dst), rm_index(dst), false);
                x.emit8(0x0F);
                x.emit8(0x7E);
                put_modrm(x, src.reg, dst);
                return;
            }
        }
    }
    if (mn == "call") {
        if (op(0).kind == Op::REG || op(0).kind == Op::MEM) {
            put_rex(x, false, 0, rm_code(op(0)), rm_index(op(0)), false);
            x.emit8(0xFF);
            put_modrm(x, 2, op(0));
            return;
        }
        if (code16) x.emit8(0x66);
        x.emit8(0xE8);
        std::string sym = op(0).sym;
        if (sym.size() > 4 && sym.compare(sym.size() - 4, 4, "@PLT") == 0) sym = sym.substr(0, sym.size() - 4);
        x.add_fixup(0, sym, 0);
        return;
    }
    if (mn == "pushq" || mn == "pushl" || mn == "pushw") {
        const Op& a = op(0);
        int psz = suffix_size(mn);
        bool pp66 = code16 ? psz == 32 : psz == 16;
        if (pp66) x.emit8(0x66);
        if (a.kind == Op::IMM) {
            if (psz == 16 && !a.symbolic) {
                x.emit8(0x68);
                x.emit16((uint16_t)a.imm);
            } else if (a.imm >= -128 && a.imm <= 127 && !a.symbolic) {
                x.emit8(0x6A);
                x.emit8((uint8_t)a.imm);
            } else {
                x.emit8(0x68);
                if (a.symbolic) x.abs_ref(psz == 16 ? 2 : 4, a.sym, a.sym_addend);
                else if (psz == 16) x.emit16((uint16_t)a.imm);
                else x.emit32((uint32_t)(int32_t)a.imm);
            }
            return;
        }
        if (a.reg >= 8) x.emit8(0x41);
        x.emit8((uint8_t)(0x50 + (a.reg & 7)));
        return;
    }
    if (mn == "popq" || mn == "popl" || mn == "popw") {
        int psz = suffix_size(mn);
        bool pp66 = code16 ? psz == 32 : psz == 16;
        if (pp66) x.emit8(0x66);
        const Op& a = op(0);
        if (a.reg >= 8) x.emit8(0x41);
        x.emit8((uint8_t)(0x58 + (a.reg & 7)));
        return;
    }
    if (mn == "lret" || mn == "lretl") { x.emit8(0xCB); return; }
    if (mn == "lretq") { x.emit8(0x48); x.emit8(0xCB); return; }
    if (mn == "movabsq") {
        const Op& dst = op(1);
        put_rex(x, true, 0, dst.reg, -1, false);
        x.emit8((uint8_t)(0xB8 + (dst.reg & 7)));
        if (op(0).symbolic) x.quad_ref(op(0).sym, op(0).sym_addend);
        else x.emit64((uint64_t)op(0).imm);
        return;
    }
    if (mn == "movq" || mn == "movl" || mn == "movw" || mn == "movb") {
        const Op& src = op(0);
        const Op& dst = op(1);
        if (src.kind == Op::SPECIAL || dst.kind == Op::SPECIAL) {
            if (src.kind == Op::SPECIAL && dst.kind == Op::REG) {
                if (src.special == 3) {
                    if (p66) x.emit8(0x66);
                    put_rex(x, w, src.specode, dst.reg, -1, false);
                    x.emit8(0x8C);
                    put_modrm_reg(x, src.specode, dst.reg);
                    return;
                }
                put_rex(x, x.code_bits == 64, src.specode, dst.reg, -1, false);
                x.emit8(0x0F);
                x.emit8(src.special == 1 ? 0x20 : 0x21);
                put_modrm_reg(x, src.specode, dst.reg);
                return;
            }
            if (dst.kind == Op::SPECIAL && src.kind == Op::REG) {
                if (dst.special == 3) {
                    if (p66) x.emit8(0x66);
                    put_rex(x, w, dst.specode, src.reg, -1, false);
                    x.emit8(0x8E);
                    put_modrm_reg(x, dst.specode, src.reg);
                    return;
                }
                put_rex(x, x.code_bits == 64, dst.specode, src.reg, -1, false);
                x.emit8(0x0F);
                x.emit8(dst.special == 1 ? 0x22 : 0x23);
                put_modrm_reg(x, dst.specode, src.reg);
                return;
            }
            fail(SourceLoc{}, "x64: unsupported special register move '" + mn + "'");
        }
        if (dst.kind == Op::REG && src.kind == Op::IMM) {
            if (src.symbolic) {
                if (sz == 64) {
                    put_rex(x, true, 0, dst.reg, -1, false);
                    x.emit8((uint8_t)(0xB8 + (dst.reg & 7)));
                    x.quad_ref(src.sym, src.sym_addend);
                } else if (sz == 32) {
                    if (p66) x.emit8(0x66);
                    put_rex(x, false, 0, dst.reg, -1, false);
                    x.emit8((uint8_t)(0xB8 + (dst.reg & 7)));
                    x.abs_ref(4, src.sym, src.sym_addend);
                } else if (sz == 16) {
                    if (p66) x.emit8(0x66);
                    put_rex(x, false, 0, dst.reg, -1, false);
                    x.emit8((uint8_t)(0xB8 + (dst.reg & 7)));
                    x.abs_ref(2, src.sym, src.sym_addend);
                } else {
                    fail(SourceLoc{}, "x64: symbolic immediate requires movw, movl, movq or movabsq");
                }
                return;
            }
            if (sz == 64 && src.imm >= INT32_MIN && src.imm <= INT32_MAX) {
                put_rex(x, true, 0, dst.reg, -1, false);
                x.emit8(0xC7);
                put_modrm_reg(x, 0, dst.reg);
                x.emit32((uint32_t)(int32_t)src.imm);
            } else if (sz == 64) {
                put_rex(x, true, 0, dst.reg, -1, false);
                x.emit8((uint8_t)(0xB8 + (dst.reg & 7)));
                x.emit64((uint64_t)src.imm);
            } else if (sz == 32) {
                if (p66) x.emit8(0x66);
                put_rex(x, false, 0, dst.reg, -1, false);
                x.emit8((uint8_t)(0xB8 + (dst.reg & 7)));
                x.emit32((uint32_t)src.imm);
            } else if (sz == 16) {
                if (p66) x.emit8(0x66);
                put_rex(x, false, 0, dst.reg, -1, false);
                x.emit8((uint8_t)(0xB8 + (dst.reg & 7)));
                x.emit16((uint16_t)src.imm);
            } else {
                bool force = dst.reg >= 4 && dst.reg < 8;
                put_rex(x, false, 0, dst.reg, -1, force);
                x.emit8((uint8_t)(0xB0 + (dst.reg & 7)));
                x.emit8((uint8_t)src.imm);
            }
            return;
        }
        if (src.kind == Op::REG && dst.kind != Op::IMM) {
            bool force = byte_force(dst, src.reg, sz == 8);
            if (p66) x.emit8(0x66);
            put_rex(x, w, src.reg, rm_code(dst), rm_index(dst), force);
            x.emit8(sz == 8 ? 0x88 : 0x89);
            put_modrm(x, src.reg, dst);
            return;
        }
        if (src.kind == Op::MEM && dst.kind == Op::REG) {
            if (p66) x.emit8(0x66);
            put_rex(x, w, dst.reg, src.base, src.index, false);
            x.emit8(sz == 8 ? 0x8A : 0x8B);
            put_modrm_mem(x, dst.reg, src);
            return;
        }
        if (src.kind == Op::IMM && dst.kind == Op::MEM) {
            if (p66) x.emit8(0x66);
            put_rex(x, w, 0, dst.base, dst.index, false);
            x.emit8(sz == 8 ? 0xC6 : 0xC7);
            put_modrm_mem(x, 0, dst);
            if (src.symbolic) {
                if (sz == 8) fail(SourceLoc{}, "x64: symbolic immediate requires movw, movl or movq");
                if (dst.rip) x.adjust_last_rip(sz == 16 ? 2 : (sz == 64 ? 8 : 4));
                x.abs_ref(sz == 16 ? 2 : (sz == 64 ? 8 : 4), src.sym, src.sym_addend);
            } else {
                if (dst.rip) x.adjust_last_rip(sz == 8 ? 1 : (sz == 16 ? 2 : 4));
                if (sz == 8) x.emit8((uint8_t)src.imm);
                else if (sz == 16) x.emit16((uint16_t)src.imm);
                else x.emit32((uint32_t)(int32_t)src.imm);
            }
            return;
        }
        fail(SourceLoc{}, "x64: unsupported mov form '" + mn + "'");
    }
    if (mn == "movzbq" || mn == "movzwq" || mn == "movsbq" || mn == "movswq" || mn == "movslq") {
        const Op& src = op(0);
        const Op& dst = op(1);
        bool force = byte_force(src, -1, false);
        put_rex(x, true, dst.reg, rm_code(src), rm_index(src), force);
        if (mn == "movslq") {
            x.emit8(0x63);
        } else {
            x.emit8(0x0F);
            if (mn == "movzbq") x.emit8(0xB6);
            else if (mn == "movzwq") x.emit8(0xB7);
            else if (mn == "movsbq") x.emit8(0xBE);
            else x.emit8(0xBF);
        }
        put_modrm(x, dst.reg, src);
        return;
    }
    if (mn == "leaq" || mn == "leal" || mn == "leaw" || mn == "leab") {
        const Op& src = op(0);
        const Op& dst = op(1);
            if (p66) x.emit8(0x66);
            put_rex(x, sz == 64, dst.reg, src.base, src.index, false);
        x.emit8(0x8D);
        put_modrm_mem(x, dst.reg, src);
        return;
    }
    std::string base = mn.size() > 1 ? mn.substr(0, mn.size() - 1) : mn;
    int ext = alu_ext(base);
    if (ext >= 0 && (base == "add" || base == "or" || base == "and" || base == "sub" || base == "xor" || base == "cmp")) {
        const Op& src = op(0);
        const Op& dst = op(1);
        static const int RM_REG[8] = {0x01, 0x09, 0, 0, 0x21, 0x29, 0x31, 0x39};
        static const int REG_RM[8] = {0x03, 0x0B, 0, 0, 0x23, 0x2B, 0x33, 0x3B};
        if (src.kind == Op::IMM) {
            if (p66) x.emit8(0x66);
            put_rex(x, w, 0, rm_code(dst), rm_index(dst), false);
            if (sz == 8) {
                x.emit8(0x80);
                put_modrm(x, ext, dst);
                if (dst.kind == Op::MEM && dst.rip) x.adjust_last_rip(1);
                x.emit8((uint8_t)src.imm);
            } else if (src.imm >= -128 && src.imm <= 127) {
                x.emit8(0x83);
                put_modrm(x, ext, dst);
                if (dst.kind == Op::MEM && dst.rip) x.adjust_last_rip(1);
                x.emit8((uint8_t)(int8_t)src.imm);
            } else {
                x.emit8(0x81);
                put_modrm(x, ext, dst);
                if (dst.kind == Op::MEM && dst.rip) x.adjust_last_rip(sz == 16 ? 2 : 4);
                if (sz == 16) x.emit16((uint16_t)src.imm);
                else x.emit32((uint32_t)(int32_t)src.imm);
            }
            return;
        }
        int rm_reg_op = RM_REG[ext] - (sz == 8 ? 1 : 0);
        int reg_rm_op = REG_RM[ext] - (sz == 8 ? 1 : 0);
        if (dst.kind == Op::REG && src.kind == Op::MEM) {
            if (p66) x.emit8(0x66);
            put_rex(x, w, dst.reg, src.base, src.index, false);
            x.emit8((uint8_t)reg_rm_op);
            put_modrm_mem(x, dst.reg, src);
            return;
        }
        if (dst.kind == Op::REG && src.kind == Op::REG) {
            bool force = byte_force(src, dst.reg, sz == 8);
            if (p66) x.emit8(0x66);
            put_rex(x, w, src.reg, dst.reg, -1, force);
            x.emit8((uint8_t)rm_reg_op);
            put_modrm_reg(x, src.reg, dst.reg);
            return;
        }
        if (dst.kind == Op::MEM && src.kind == Op::REG) {
            bool force = byte_force(dst, src.reg, sz == 8);
            if (p66) x.emit8(0x66);
            put_rex(x, w, src.reg, dst.base, dst.index, force);
            x.emit8((uint8_t)rm_reg_op);
            put_modrm_mem(x, src.reg, dst);
            return;
        }
        fail(SourceLoc{}, "x64: unsupported alu form '" + mn + "'");
    }
    if (mn == "testq" || mn == "testl" || mn == "testw" || mn == "testb") {
        const Op& src = op(0);
        const Op& dst = op(1);
        int tsz = suffix_size(mn);
        bool tw = !code16 && tsz == 64;
        bool tp66 = code16 ? tsz == 32 : tsz == 16;
        if (src.kind == Op::IMM) {
            if (tp66) x.emit8(0x66);
            put_rex(x, tw, 0, rm_code(dst), rm_index(dst), false);
            x.emit8(tsz == 8 ? 0xF6 : 0xF7);
            put_modrm(x, 0, dst);
            if (tsz == 8) x.emit8((uint8_t)src.imm);
            else if (tsz == 16) x.emit16((uint16_t)src.imm);
            else x.emit32((uint32_t)(int32_t)src.imm);
            return;
        }
        bool force = tsz == 8 ? byte_force(dst, src.reg, true) : false;
        if (tp66) x.emit8(0x66);
        put_rex(x, tw, src.reg, rm_code(dst), rm_index(dst), force);
        x.emit8(tsz == 8 ? 0x84 : 0x85);
        put_modrm(x, src.reg, dst);
        return;
    }
    if (mn == "imulq" || mn == "imull") {
        if (ops.size() == 3) {
            const Op& imm = op(0);
            const Op& src = op(1);
            const Op& dst = op(2);
            put_rex(x, w, dst.reg, rm_code(src), rm_index(src), false);
            if (imm.imm >= -128 && imm.imm <= 127) {
                x.emit8(0x6B);
                put_modrm(x, dst.reg, src);
                x.emit8((uint8_t)(int8_t)imm.imm);
            } else {
                x.emit8(0x69);
                put_modrm(x, dst.reg, src);
                x.emit32((uint32_t)(int32_t)imm.imm);
            }
            return;
        }
        const Op& src = op(0);
        const Op& dst = op(1);
        if (src.kind == Op::IMM) {
            put_rex(x, w, dst.reg, dst.reg, -1, false);
            if (src.imm >= -128 && src.imm <= 127) {
                x.emit8(0x6B);
                put_modrm_reg(x, dst.reg, dst.reg);
                x.emit8((uint8_t)(int8_t)src.imm);
            } else {
                x.emit8(0x69);
                put_modrm_reg(x, dst.reg, dst.reg);
                x.emit32((uint32_t)(int32_t)src.imm);
            }
            return;
        }
        put_rex(x, w, dst.reg, rm_code(src), rm_index(src), false);
        x.emit8(0x0F);
        x.emit8(0xAF);
        put_modrm(x, dst.reg, src);
        return;
    }
    if (mn == "popcntq" || mn == "popcntl" || mn == "lzcntq" || mn == "lzcntl" ||
        mn == "tzcntq" || mn == "tzcntl" || mn == "bsrq" || mn == "bsrl" || mn == "bsfq" || mn == "bsfl") {
        const Op& src = op(0);
        const Op& dst = op(1);
        bool w = mn.back() == 'q';
        std::string base = mn.substr(0, mn.size() - 1);
        bool cnt = (base == "popcnt" || base == "lzcnt" || base == "tzcnt");
        if (cnt) x.emit8(0xF3);
        put_rex(x, w, dst.reg, rm_code(src), rm_index(src), false);
        x.emit8(0x0F);
        uint8_t opc = 0xBC;
        if (base == "popcnt") opc = 0xB8;
        else if (base == "lzcnt" || base == "bsr") opc = 0xBD;
        x.emit8(opc);
        put_modrm(x, dst.reg, src);
        return;
    }
    if (mn == "bswapq" || mn == "bswapl") {
        const Op& dst = op(0);
        bool w = mn == "bswapq";
        put_rex(x, w, 0, dst.reg, -1, false);
        x.emit8(0x0F);
        x.emit8((uint8_t)(0xC8 + (dst.reg & 7)));
        return;
    }
    if (mn == "rdrandq" || mn == "rdrandl" || mn == "rdseedq" || mn == "rdseedl") {
        const Op& dst = op(0);
        bool w = mn.back() == 'q';
        int ext = mn.rfind("rdseed", 0) == 0 ? 7 : 6;
        put_rex(x, w, 0, dst.reg, -1, false);
        x.emit8(0x0F);
        x.emit8(0xC7);
        put_modrm(x, ext, dst);
        return;
    }
    if (mn == "clflush") {
        const Op& m = op(0);
        put_rex(x, false, 0, rm_code(m), rm_index(m), false);
        x.emit8(0x0F);
        x.emit8(0xAE);
        put_modrm(x, 7, m);
        return;
    }
    if (mn == "int") {
        const Op& a = op(0);
        x.emit8(0xCD);
        x.emit8((uint8_t)a.imm);
        return;
    }
    if (mn == "sysenter") {
        x.emit8(0x0F);
        x.emit8(0x34);
        return;
    }
    if (mn == "cmpxchgq" || mn == "cmpxchgl") {
        const Op& src = op(0);
        const Op& dst = op(1);
        bool w2 = mn == "cmpxchgq";
        put_rex(x, w2, src.reg, rm_code(dst), rm_index(dst), false);
        x.emit8(0x0F);
        x.emit8(0xB1);
        put_modrm(x, src.reg, dst);
        return;
    }
    if (mn == "xchgq" || mn == "xaddq" || mn == "cmpxchgq") {
        const Op& src = op(0);
        const Op& dst = op(1);
        put_rex(x, true, src.reg, rm_code(dst), rm_index(dst), false);
        if (mn == "xchgq") x.emit8(0x87);
        else {
            x.emit8(0x0F);
            x.emit8(mn == "xaddq" ? 0xC1 : 0xB1);
        }
        put_modrm(x, src.reg, dst);
        return;
    }
    if (mn == "incq" || mn == "decq" || mn == "negq" || mn == "notq") {
        const Op& dst = op(0);
        int e = mn == "incq" || mn == "decq" ? (mn == "incq" ? 0 : 1) : (mn == "notq" ? 2 : 3);
        put_rex(x, true, 0, rm_code(dst), rm_index(dst), false);
        x.emit8(mn == "incq" || mn == "decq" ? 0xFF : 0xF7);
        put_modrm(x, e, dst);
        return;
    }
    if (mn == "shlq" || mn == "salq" || mn == "shrq" || mn == "sarq") {
        int e = (mn == "shlq" || mn == "salq") ? 4 : (mn == "shrq" ? 5 : 7);
        const Op& cnt = op(0);
        const Op& dst = op(1);
        put_rex(x, true, 0, rm_code(dst), rm_index(dst), false);
        if (cnt.kind == Op::IMM) {
            x.emit8(0xC1);
            put_modrm(x, e, dst);
            x.emit8((uint8_t)cnt.imm);
        } else {
            x.emit8(0xD3);
            put_modrm(x, e, dst);
        }
        return;
    }
    if (mn == "rolq" || mn == "rorq" || mn == "roll" || mn == "rorl" || mn == "rolw" || mn == "rorw") {
        int e = (mn[2] == 'l') ? 0 : 1;
        bool w = mn.back() == 'q';
        bool p66 = mn.back() == 'w';
        const Op& cnt = op(0);
        const Op& dst = op(1);
        if (p66) x.emit8(0x66);
        put_rex(x, w, 0, rm_code(dst), rm_index(dst), false);
        if (cnt.kind == Op::IMM) {
            x.emit8(0xC1);
            put_modrm(x, e, dst);
            x.emit8((uint8_t)cnt.imm);
        } else {
            x.emit8(0xD3);
            put_modrm(x, e, dst);
        }
        return;
    }
    if (mn == "idivq" || mn == "divq" || mn == "idivl" || mn == "divl") {
        const Op& dst = op(0);
        int e = (mn == "idivq" || mn == "idivl") ? 7 : 6;
        put_rex(x, w, 0, rm_code(dst), rm_index(dst), false);
        x.emit8(0xF7);
        put_modrm(x, e, dst);
        return;
    }
    fail(SourceLoc{}, "x64: unsupported instruction '" + mn + "'");
}

}

X64::X64() {
    sections.resize(5);
    sections[SEC_TEXT].name = ".text";
    sections[SEC_TEXT].elf_flags = 0x6;
    sections[SEC_TEXT].align = 16;
    sections[SEC_RODATA].name = ".rodata";
    sections[SEC_RODATA].elf_flags = 0x2;
    sections[SEC_RODATA].align = 16;
    sections[SEC_DATA_RELRO].name = ".data.rel.ro";
    sections[SEC_DATA_RELRO].elf_flags = 0x3;
    sections[SEC_DATA_RELRO].align = 8;
    sections[SEC_DATA].name = ".data";
    sections[SEC_DATA].elf_flags = 0x3;
    sections[SEC_DATA].align = 8;
    sections[SEC_BSS].name = ".bss";
    sections[SEC_BSS].elf_type = 8;
    sections[SEC_BSS].elf_flags = 0x3;
    sections[SEC_BSS].align = 16;
}

void X64::select(int sec) {
    cur = sec;
}

void X64::align_to(int64_t a) {
    if (a <= 1) return;
    if (a > sections[cur].align) sections[cur].align = a;
    if (cur == SEC_BSS) {
        while (nobits_size % (uint64_t)a != 0) nobits_size++;
        return;
    }
    auto& d = sections[cur].data;
    while (d.size() % (size_t)a != 0) d.push_back(0);
}

void X64::reserve_nobits(uint64_t n) {
    nobits_size += n;
}

void X64::emit8(uint8_t v) {
    sections[cur].data.push_back(v);
}

void X64::emit16(uint16_t v) {
    emit8((uint8_t)(v & 0xff));
    emit8((uint8_t)((v >> 8) & 0xff));
}

void X64::emit32(uint32_t v) {
    emit8((uint8_t)(v & 0xff));
    emit8((uint8_t)((v >> 8) & 0xff));
    emit8((uint8_t)((v >> 16) & 0xff));
    emit8((uint8_t)((v >> 24) & 0xff));
}

void X64::emit64(uint64_t v) {
    emit32((uint32_t)(v & 0xffffffffULL));
    emit32((uint32_t)(v >> 32));
}

void X64::append(const void* p, size_t n) {
    const uint8_t* b = (const uint8_t*)p;
    auto& d = sections[cur].data;
    d.insert(d.end(), b, b + n);
}

void X64::zero(int64_t n) {
    for (int64_t i = 0; i < n; i++) emit8(0);
}

void X64::add_fixup(int kind, const std::string& sym, int64_t addend) {
    ObjFixup f;
    f.offset = sections[cur].data.size();
    f.kind = kind;
    f.section = cur;
    f.symbol = sym;
    f.addend = addend;
    fixups.push_back(f);
    emit32(0);
}

void X64::adjust_last_rip(int extra) {
    if (fixups.empty()) return;
    ObjFixup& f = fixups.back();
    if (f.section != cur) return;
    if (f.kind == 1 || f.kind == 3) f.addend -= extra;
}

void X64::quad_ref(const std::string& sym, int64_t addend) {
    if (sym.empty()) {
        emit64((uint64_t)addend);
        return;
    }
    ObjFixup f;
    f.offset = sections[cur].data.size();
    f.kind = 2;
    f.section = cur;
    f.symbol = sym;
    f.addend = addend;
    fixups.push_back(f);
    emit64(0);
}

void X64::rel_diff32(const std::string& sym, const std::string& base, uint32_t mask, bool negate) {
    ObjFixup f;
    f.offset = sections[cur].data.size();
    f.kind = 6;
    f.section = cur;
    f.symbol = sym;
    f.base_symbol = base;
    f.xor_mask = mask;
    f.negate = negate;
    fixups.push_back(f);
    emit32(0);
}

void X64::abs_ref(int bytes, const std::string& sym, int64_t addend) {
    if (sym.empty()) {
        for (int i = 0; i < bytes; i++) emit8(0);
        return;
    }
    ObjFixup f;
    f.offset = sections[cur].data.size();
    f.kind = bytes == 8 ? 2 : (bytes == 4 ? 4 : 5);
    f.section = cur;
    f.symbol = sym;
    f.addend = addend;
    fixups.push_back(f);
    for (int i = 0; i < bytes; i++) emit8(0);
}

void X64::define_label(const std::string& name) {
    LabelInfo& li = labels[name];
    li.section = cur;
    li.offset = cur == SEC_BSS ? nobits_size : sections[cur].data.size();
    li.defined = true;
}

void X64::mark_global(const std::string& name, int symtype) {
    LabelInfo& li = labels[name];
    li.global = true;
    if (symtype) li.symtype = symtype;
}

void X64::mark_hidden(const std::string& name) {
    LabelInfo& li = labels[name];
    li.global = true;
    li.hidden = true;
    if (!li.symtype) li.symtype = 1;
}

void X64::mark_weak(const std::string& name) {
    LabelInfo& li = labels[name];
    li.global = true;
    li.weak = true;
}

void X64::parse_instruction(const std::string& raw) {
    std::string s = trim(raw);
    if (s.empty()) return;
    if (s.back() == ':') {
        define_label(trim(s.substr(0, s.size() - 1)));
        return;
    }
    if (s[0] == '.') {
        if (s.compare(0, 4, ".loc") == 0 && (s.size() == 4 || isspace((unsigned char)s[4]))) {
            const char* p = s.c_str() + 4;
            while (*p && isspace((unsigned char)*p)) p++;
            char* end = nullptr;
            long file = strtol(p, &end, 10);
            if (end == p) fail(SourceLoc{}, "x64: .loc requires a file index");
            p = end;
            while (*p && isspace((unsigned char)*p)) p++;
            long line = strtol(p, &end, 10);
            if (end == p) fail(SourceLoc{}, "x64: .loc requires a line number");
            cur_loc_file = (int)file;
            cur_loc_line = (int)line;
            return;
        }
        if (s == ".code16") { code_bits = 16; return; }
        if (s == ".code32") { code_bits = 32; return; }
        if (s == ".code64") { code_bits = 64; return; }
        auto dir_arg = [&](const char* d) -> std::string {
            size_t n = strlen(d);
            if (s.size() > n && s.compare(0, n, d) == 0 && (s[n] == ' ' || s[n] == '\t')) return trim(s.substr(n));
            return std::string();
        };
        if (s.compare(0, 5, ".byte") == 0 || s.compare(0, 5, ".word") == 0 ||
            s.compare(0, 5, ".long") == 0 || s.compare(0, 5, ".quad") == 0) {
            int bytes = s[1] == 'b' ? 1 : s[1] == 'w' ? 2 : s[1] == 'l' ? 4 : 8;
            std::string rest = trim(s.substr(5));
            if (rest.empty()) fail(SourceLoc{}, "x64: '" + s.substr(0, 5) + "' requires operands");
            size_t start = 0;
            while (start <= rest.size()) {
                size_t comma = rest.find(',', start);
                if (comma == std::string::npos) comma = rest.size();
                std::string item = trim(rest.substr(start, comma - start));
                int64_t v = 0;
                if (parse_number(item, &v)) {
                    if (bytes == 1) emit8((uint8_t)v);
                    else if (bytes == 2) emit16((uint16_t)v);
                    else if (bytes == 4) emit32((uint32_t)v);
                    else emit64((uint64_t)v);
                } else {
                    std::string sym = item;
                    int64_t add = 0;
                    size_t cut = item.find_first_of("+-", 1);
                    if (cut != std::string::npos) {
                        sym = trim(item.substr(0, cut));
                        parse_number(trim(item.substr(cut)), &add);
                    }
                    if (bytes == 8) quad_ref(sym, add);
                    else if (bytes == 4 || bytes == 2) abs_ref(bytes, sym, add);
                    else fail(SourceLoc{}, "x64: .byte requires numeric operands");
                }
                start = comma + 1;
            }
            return;
        }
        if (s.compare(0, 8, ".asciiz ") == 0 || s.compare(0, 7, ".asciz ") == 0 || s.compare(0, 7, ".ascii ") == 0) {
            bool z = s.compare(0, 8, ".asciiz ") == 0 || s.compare(0, 7, ".asciz ") == 0;
            size_t q = s.find('"');
            if (q == std::string::npos || s.back() != '"') fail(SourceLoc{}, "x64: .ascii requires a quoted string");
            std::string raw = s.substr(q + 1, s.size() - q - 2);
            for (size_t i = 0; i < raw.size(); i++) {
                char c = raw[i];
                if (c == '\\' && i + 1 < raw.size()) {
                    char e = raw[++i];
                    if (e == 'n') c = '\n';
                    else if (e == 'r') c = '\r';
                    else if (e == 't') c = '\t';
                    else if (e == '0') c = '\0';
                    else if (e == '\\') c = '\\';
                    else if (e == '"') c = '"';
                    else if (e == 'x' && i + 2 < raw.size()) {
                        char hex[3] = {raw[i + 1], raw[i + 2], 0};
                        c = (char)strtol(hex, nullptr, 16);
                        i += 2;
                    } else c = e;
                }
                emit8((uint8_t)c);
            }
            if (z) emit8(0);
            return;
        }
        {
            std::string z = dir_arg(".zero");
            if (!z.empty()) {
                int64_t n = 0;
                if (!parse_number(z, &n) || n < 0) fail(SourceLoc{}, "x64: invalid .zero size");
                zero(n);
                return;
            }
            std::string o = dir_arg(".org");
            if (!o.empty()) {
                int64_t n = 0;
                if (!parse_number(o, &n) || n < 0) fail(SourceLoc{}, "x64: invalid .org offset");
                if ((int64_t)sections[cur].data.size() > n) fail(SourceLoc{}, "x64: .org moves backwards");
                while ((int64_t)sections[cur].data.size() < n) emit8(0);
                return;
            }
            std::string a = dir_arg(".align");
            if (!a.empty()) {
                int64_t n = 0;
                if (!parse_number(a, &n) || n <= 0) fail(SourceLoc{}, "x64: invalid .align value");
                align_to(n);
                return;
            }
            std::string pa = dir_arg(".p2align");
            if (!pa.empty()) {
                int64_t e = 0;
                if (!parse_number(pa, &e) || e < 0 || e > 16) fail(SourceLoc{}, "x64: invalid .p2align value");
                int64_t n = 1LL << e;
                if (cur == SEC_TEXT) {
                    if (n > sections[cur].align) sections[cur].align = n;
                    while (sections[cur].data.size() % (size_t)n != 0) emit8(0x90);
                } else {
                    align_to(n);
                }
                return;
            }
        }
        if (s.compare(0, 7, ".globl ") == 0 || s.compare(0, 8, ".global ") == 0) {
            std::string name = trim(s.substr(s.find(' ') + 1));
            mark_global(name, 2);
        } else if (s.compare(0, 6, ".weak ") == 0) {
            std::string name = trim(s.substr(s.find(' ') + 1));
            mark_weak(name);
        } else if (s.compare(0, 5, ".type") == 0) {
            size_t sp = s.find(' ');
            size_t comma = s.find(',');
            if (sp != std::string::npos) {
                std::string name = trim(s.substr(sp + 1, comma == std::string::npos ? std::string::npos : comma - sp - 1));
                if (s.find("@function") != std::string::npos) mark_global(name, 2);
            }
        }
        return;
    }
    size_t sp = s.find_first_of(" \t");
    std::string mn = sp == std::string::npos ? s : s.substr(0, sp);
    std::string rest = sp == std::string::npos ? "" : trim(s.substr(sp + 1));
    size_t ins_start = (debug && cur == SEC_TEXT) ? sections[cur].data.size() : 0;
    if (mn == "lock") {
        emit8(0xF0);
        size_t sp2 = rest.find_first_of(" \t");
        mn = sp2 == std::string::npos ? rest : rest.substr(0, sp2);
        rest = sp2 == std::string::npos ? "" : trim(rest.substr(sp2 + 1));
    }
    std::vector<std::string> parts = split_operands(rest);
    std::vector<Op> ops;
    if (mn == "rep") {
        Op a;
        a.kind = Op::LABEL;
        a.sym = rest;
        ops.push_back(a);
    } else {
        for (const auto& p : parts) ops.push_back(parse_operand(p));
    }
    encode_ins(*this, mn, ops);
    if (debug && cur == SEC_TEXT && cur_loc_file >= 0 && sections[cur].data.size() > ins_start) {
        DebugLineRow row;
        row.address = (uint64_t)ins_start;
        row.file = cur_loc_file;
        row.line = cur_loc_line;
        debug_lines.push_back(row);
    }
}

void X64::assemble(const std::string& text) {
    size_t start = 0;
    while (start <= text.size()) {
        size_t nl = text.find('\n', start);
        if (nl == std::string::npos) {
            std::string last = text.substr(start);
            if (!trim(last).empty()) parse_instruction(last);
            break;
        }
        parse_instruction(text.substr(start, nl - start));
        start = nl + 1;
    }
}

static void elf_write16(std::string& out, uint16_t v) {
    for (int i = 0; i < 2; i++) out.push_back((char)((v >> (8 * i)) & 0xff));
}

static void elf_write32(std::string& out, uint32_t v) {
    for (int i = 0; i < 4; i++) out.push_back((char)((v >> (8 * i)) & 0xff));
}

static void elf_write64(std::string& out, uint64_t v) {
    for (int i = 0; i < 8; i++) out.push_back((char)((v >> (8 * i)) & 0xff));
}

static std::string build_flat(X64& x, uint64_t base) {
    auto align_up64 = [](uint64_t v, uint64_t a) { return (v + a - 1) / a * a; };
    uint64_t text_off = 0;
    uint64_t ro_off = align_up64(text_off + x.sections[0].data.size(), (uint64_t)std::max<int64_t>(1, x.sections[1].align));
    uint64_t relro_off = align_up64(ro_off + x.sections[1].data.size(), (uint64_t)std::max<int64_t>(1, x.sections[2].align));
    uint64_t dat_off = align_up64(relro_off + x.sections[2].data.size(), (uint64_t)std::max<int64_t>(1, x.sections[3].align));
    uint64_t end = dat_off + x.sections[3].data.size();
    uint64_t sec_off[5] = {text_off, ro_off, relro_off, dat_off, end};
    auto sym_addr = [&](const std::string& name) -> uint64_t {
        auto it = x.labels.find(name);
        if (it == x.labels.end() || !it->second.defined) {
            fail(SourceLoc{}, "undefined symbol '" + name + "' in flat binary image");
        }
        if (it->second.section == X64::SEC_BSS) {
            uint64_t bss_off = align_up64(end, (uint64_t)std::max<int64_t>(1, x.sections[4].align));
            return base + bss_off + it->second.offset;
        }
        return base + sec_off[it->second.section] + it->second.offset;
    };
    auto entry_it = x.labels.find("_start");
    if (entry_it == x.labels.end() || !entry_it->second.defined) {
        fail(SourceLoc{}, "flat binary image requires an entry point (_start)");
    }
    if (entry_it->second.section != X64::SEC_TEXT || entry_it->second.offset != 0) {
        fail(SourceLoc{}, "flat binary requires '_start' at offset 0; declare _start before any other code");
    }
    for (const auto& f : x.fixups) {
        if (f.kind == 3) {
            fail(SourceLoc{}, "external symbol '" + f.symbol + "' cannot be used in a flat binary image");
        }
        if (f.kind == 6) {
            auto it1 = x.labels.find(f.symbol);
            auto it2 = x.labels.find(f.base_symbol);
            if (it1 == x.labels.end() || !it1->second.defined || it2 == x.labels.end() || !it2->second.defined || it1->second.section != it2->second.section) {
                fail(SourceLoc{}, "internal error: invalid relative reference in flat binary image");
            }
            int32_t diff = (int32_t)((int64_t)it1->second.offset - (int64_t)it2->second.offset);
            if (f.negate) diff = -diff;
            uint32_t enc = (uint32_t)diff ^ f.xor_mask;
            uint8_t* d = x.sections[f.section].data.data() + f.offset;
            for (int i = 0; i < 4; i++) d[i] = (uint8_t)((enc >> (8 * i)) & 0xff);
            continue;
        }
        uint64_t target = sym_addr(f.symbol);
        uint64_t at = base + sec_off[f.section] + f.offset;
        uint8_t* d = x.sections[f.section].data.data() + f.offset;
        if (f.kind == 2 || f.kind == 4 || f.kind == 5) {
            uint64_t val = target + (uint64_t)f.addend;
            int n = f.kind == 2 ? 8 : (f.kind == 4 ? 4 : 2);
            if (n == 2 && val > 0xFFFF) fail(SourceLoc{}, "16-bit absolute relocation overflow for symbol '" + f.symbol + "'");
            for (int i = 0; i < n; i++) d[i] = (uint8_t)((val >> (8 * i)) & 0xff);
        } else {
            int64_t rel = (int64_t)(target + (uint64_t)f.addend) - (int64_t)(at + 4);
            int32_t r32 = (int32_t)rel;
            for (int i = 0; i < 4; i++) d[i] = (uint8_t)((r32 >> (8 * i)) & 0xff);
        }
    }
    std::string out;
    auto append_sec = [&](int idx, uint64_t off) {
        if (out.size() < off) out.append((size_t)(off - out.size()), '\0');
        out.append((const char*)x.sections[idx].data.data(), x.sections[idx].data.size());
    };
    append_sec(0, text_off);
    append_sec(1, ro_off);
    append_sec(2, relro_off);
    append_sec(3, dat_off);
    return out;
}

static std::string build_standalone(X64& x, uint64_t base, bool multiboot1) {
    auto align_up64 = [](uint64_t v, uint64_t a) { return (v + a - 1) / a * a; };
    uint64_t text_off = 0x1000;
    uint64_t ro_off = align_up64(text_off + x.sections[0].data.size(), (uint64_t)std::max<int64_t>(16, x.sections[1].align));
    uint64_t relro_off = align_up64(ro_off + x.sections[1].data.size(), (uint64_t)std::max<int64_t>(0x1000, x.sections[2].align));
    uint64_t dat_off = align_up64(relro_off + x.sections[2].data.size(), (uint64_t)std::max<int64_t>(8, x.sections[3].align));
    uint64_t end = dat_off + x.sections[3].data.size();
    uint64_t bss_off = align_up64(end, (uint64_t)std::max<int64_t>(16, x.sections[4].align));
    uint64_t bss_end = bss_off + x.nobits_size;
    uint64_t sec_off[5] = {text_off, ro_off, relro_off, dat_off, bss_off};
    auto sym_addr = [&](const std::string& name) -> uint64_t {
        auto it = x.labels.find(name);
        if (it == x.labels.end() || !it->second.defined) {
            fail(SourceLoc{}, "undefined symbol '" + name + "' (a freestanding executable cannot use external libraries)");
        }
        return base + sec_off[it->second.section] + it->second.offset;
    };
    auto entry_it = x.labels.find("_start");
    if (entry_it == x.labels.end() || !entry_it->second.defined) {
        fail(SourceLoc{}, "freestanding executable requires an entry point (_start)");
    }
    uint64_t entry = base + sec_off[entry_it->second.section] + entry_it->second.offset;
    for (const auto& f : x.fixups) {
        if (f.kind == 3) {
            fail(SourceLoc{}, "external symbol '" + f.symbol + "' cannot be referenced in a freestanding executable");
        }
        if (f.kind == 6) {
            auto it1 = x.labels.find(f.symbol);
            auto it2 = x.labels.find(f.base_symbol);
            if (it1 == x.labels.end() || !it1->second.defined || it2 == x.labels.end() || !it2->second.defined || it1->second.section != it2->second.section) {
                fail(SourceLoc{}, "internal error: invalid relative reference in freestanding executable");
            }
            int32_t diff = (int32_t)((int64_t)it1->second.offset - (int64_t)it2->second.offset);
            if (f.negate) diff = -diff;
            uint32_t enc = (uint32_t)diff ^ f.xor_mask;
            uint8_t* d = x.sections[f.section].data.data() + f.offset;
            for (int i = 0; i < 4; i++) d[i] = (uint8_t)((enc >> (8 * i)) & 0xff);
            continue;
        }
        uint64_t target = sym_addr(f.symbol);
        uint64_t at = base + sec_off[f.section] + f.offset;
        uint8_t* d = x.sections[f.section].data.data() + f.offset;
        if (f.kind == 2 || f.kind == 4 || f.kind == 5) {
            uint64_t val = target + (uint64_t)f.addend;
            int n = f.kind == 2 ? 8 : (f.kind == 4 ? 4 : 2);
            if (n == 2 && val > 0xFFFF) fail(SourceLoc{}, "16-bit absolute relocation overflow for symbol '" + f.symbol + "'");
            for (int i = 0; i < n; i++) d[i] = (uint8_t)((val >> (8 * i)) & 0xff);
        } else {
            int64_t rel = (int64_t)(target + (uint64_t)f.addend) - (int64_t)(at + 4);
            int32_t r32 = (int32_t)rel;
            for (int i = 0; i < 4; i++) d[i] = (uint8_t)((r32 >> (8 * i)) & 0xff);
        }
    }
    std::string out;
    out.append(64 + 2 * 56, '\0');
    auto pad_to = [&](uint64_t target) {
        if (out.size() < target) out.append((size_t)(target - out.size()), '\0');
    };
    pad_to(text_off);
    out.append((const char*)x.sections[0].data.data(), x.sections[0].data.size());
    pad_to(ro_off);
    out.append((const char*)x.sections[1].data.data(), x.sections[1].data.size());
    pad_to(relro_off);
    out.append((const char*)x.sections[2].data.data(), x.sections[2].data.size());
    pad_to(dat_off);
    out.append((const char*)x.sections[3].data.data(), x.sections[3].data.size());
    std::string ehdr;
    ehdr.push_back(0x7f); ehdr.push_back('E'); ehdr.push_back('L'); ehdr.push_back('F');
    ehdr.push_back(2);
    ehdr.push_back(1);
    ehdr.push_back(1);
    ehdr.push_back(0);
    ehdr.append(8, '\0');
    elf_write16(ehdr, 2);
    elf_write16(ehdr, 62);
    elf_write32(ehdr, 1);
    elf_write64(ehdr, entry);
    elf_write64(ehdr, 64);
    elf_write64(ehdr, 0);
    elf_write32(ehdr, 0);
    elf_write16(ehdr, 64);
    elf_write16(ehdr, 56);
    elf_write16(ehdr, 2);
    elf_write16(ehdr, 0);
    elf_write16(ehdr, 0);
    elf_write16(ehdr, 0);
    std::memcpy(&out[0], ehdr.data(), 64);
    auto put_phdr = [&](size_t at, uint32_t type, uint32_t flags, uint64_t off, uint64_t vaddr, uint64_t filesz, uint64_t memsz, uint64_t align) {
        std::string p;
        elf_write32(p, type);
        elf_write32(p, flags);
        elf_write64(p, off);
        elf_write64(p, vaddr);
        elf_write64(p, vaddr);
        elf_write64(p, filesz);
        elf_write64(p, memsz);
        elf_write64(p, align);
        std::memcpy(&out[at], p.data(), 56);
    };
    put_phdr(64, 1, 5, 0, base, ro_off + x.sections[1].data.size(), ro_off + x.sections[1].data.size(), 0x1000);
    put_phdr(64 + 56, 1, 6, relro_off, base + relro_off, end - relro_off, bss_end - relro_off, 0x1000);
    if (multiboot1) {
        size_t hdr = 0x200;
        if (out.size() < hdr + 12) fail(SourceLoc{}, "internal error: ELF file too small for multiboot header");
        uint32_t magic = 0x1BADB002u;
        uint32_t flags = 0x00000003u;
        uint32_t checksum = (uint32_t)(-(int64_t)(magic + flags));
        uint32_t vals[3] = {magic, flags, checksum};
        for (int i = 0; i < 3; i++) {
            for (int b = 0; b < 4; b++) out[hdr + i * 4 + b] = (char)((vals[i] >> (8 * b)) & 0xff);
        }
    }
    return out;
}


static void elf_pad(std::string& out, size_t align) {
    while (out.size() % align != 0) out.push_back('\0');
}

static void dbg_uleb(std::string& out, uint64_t v) {
    do {
        uint8_t b = (uint8_t)(v & 0x7f);
        v >>= 7;
        if (v) b |= 0x80;
        out.push_back((char)b);
    } while (v);
}

static void dbg_sleb(std::string& out, int64_t v) {
    for (;;) {
        uint8_t b = (uint8_t)(v & 0x7f);
        v >>= 7;
        bool done = (v == 0 && !(b & 0x40)) || (v == -1 && (b & 0x40));
        if (!done) b |= 0x80;
        out.push_back((char)b);
        if (done) break;
    }
}

// Build a DWARF v4 .debug_line section for the instruction rows recorded in .text.
// The address in DW_LNE_set_address is left as zero and pointed at by a
// relocation against .Ldaqn_text_start (see X64::finalize).
static std::string build_debug_line(const std::vector<X64::DebugLineRow>& rows, uint64_t text_size, size_t* addr_off) {
    std::string hdr_rest;
    hdr_rest.push_back(1);              // minimum_instruction_length
    hdr_rest.push_back(1);              // maximum_operations_per_instruction (DWARF 4)
    hdr_rest.push_back(1);              // default_is_stmt
    hdr_rest.push_back((char)(int8_t)-5); // line_base
    hdr_rest.push_back(14);             // line_range
    hdr_rest.push_back(13);             // opcode_base
    static const uint8_t std_lens[12] = {0, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1};
    for (uint8_t l : std_lens) hdr_rest.push_back((char)l);
    hdr_rest.push_back('\0');           // empty include_directories
    for (const auto& f : g_files) {
        hdr_rest += f.path;
        hdr_rest.push_back('\0');
        dbg_uleb(hdr_rest, 0);          // directory index
        dbg_uleb(hdr_rest, 0);          // mtime
        dbg_uleb(hdr_rest, 0);          // size
    }
    hdr_rest.push_back('\0');           // end of file_names

    std::string prog;
    prog.push_back('\0');               // extended opcode
    dbg_uleb(prog, 9);
    prog.push_back(2);                  // DW_LNE_set_address
    size_t addr_rel = prog.size();
    prog.append(8, '\0');

    uint64_t cur_addr = 0;
    int cur_file = 1;
    int64_t cur_line = 1;
    int last_file = -1;
    int64_t last_line = -1;
    for (const auto& row : rows) {
        int f = row.file + 1;
        int64_t l = row.line;
        if (f == last_file && l == last_line) continue;
        if (row.address > cur_addr) {
            prog.push_back(2);          // DW_LNS_advance_pc
            dbg_uleb(prog, row.address - cur_addr);
            cur_addr = row.address;
        } else if (row.address < cur_addr) {
            continue;
        }
        if (f != cur_file) {
            prog.push_back(4);          // DW_LNS_set_file
            dbg_uleb(prog, (uint64_t)f);
            cur_file = f;
        }
        if (l != cur_line) {
            prog.push_back(3);          // DW_LNS_advance_line
            dbg_sleb(prog, l - cur_line);
            cur_line = l;
        }
        prog.push_back(1);              // DW_LNS_copy
        last_file = f;
        last_line = l;
    }
    if (text_size > cur_addr) {
        prog.push_back(2);              // DW_LNS_advance_pc
        dbg_uleb(prog, text_size - cur_addr);
    }
    prog.push_back('\0');               // DW_LNE_end_sequence
    prog.push_back(1);
    prog.push_back(1);

    std::string hdr;
    elf_write16(hdr, 4);                // version
    elf_write32(hdr, (uint32_t)hdr_rest.size()); // header_length
    hdr += hdr_rest;
    std::string out;
    elf_write32(out, (uint32_t)(hdr.size() + prog.size())); // unit_length
    out += hdr;
    *addr_off = out.size() + addr_rel;
    out += prog;
    return out;
}

std::string X64::finalize(bool standalone, uint64_t base, bool flat_bin, bool multiboot1) {
    if (flat_bin) return build_flat(*this, base);
    struct SymRec {
        std::string name;
        bool defined = false;
        bool global = false;
        bool hidden = false;
        bool weak = false;
        int section = -1;
        uint64_t value = 0;
        int type = 0;
        uint32_t str_off = 0;
        uint32_t index = 0;
    };
    std::map<std::string, SymRec> syms;
    for (auto& kv : labels) {
        SymRec r;
        r.name = kv.first;
        r.defined = kv.second.defined;
        r.global = kv.second.global;
        r.hidden = kv.second.hidden;
        r.weak = kv.second.weak;
        r.section = kv.second.section;
        r.value = kv.second.offset;
        r.type = kv.second.symtype;
        syms[kv.first] = r;
    }
    for (const auto& f : fixups) {
        if (!syms.count(f.symbol)) {
            SymRec r;
            r.name = f.symbol;
            r.defined = false;
            r.global = true;
            syms[f.symbol] = r;
        }
    }
    for (auto& kv : syms) {
        SymRec& r = kv.second;
        if (r.defined) {
            if (r.global) r.global = true;
        }
    }
    bool has_debug = debug && !debug_lines.empty();
    std::string debug_line_data;
    size_t debug_addr_off = 0;
    if (has_debug) {
        debug_line_data = build_debug_line(debug_lines, sections[SEC_TEXT].data.size(), &debug_addr_off);
        if (!syms.count(".Ldaqn_text_start")) {
            SymRec r;
            r.name = ".Ldaqn_text_start";
            r.defined = true;
            r.section = SEC_TEXT;
            r.value = 0;
            r.type = 0;
            syms[".Ldaqn_text_start"] = r;
        }
    }
    std::vector<SymRec*> locals_order;
    std::vector<SymRec*> globals_order;
    for (auto& kv : syms) {
        if (kv.second.global) globals_order.push_back(&kv.second);
        else locals_order.push_back(&kv.second);
    }
    std::vector<SymRec*> all;
    for (auto* s : locals_order) all.push_back(s);
    for (auto* s : globals_order) all.push_back(s);
    uint32_t idx = 1;
    for (auto* s : all) s->index = idx++;
    uint32_t first_global = 1 + (uint32_t)locals_order.size();
    std::string debug_rela_data;
    if (has_debug) {
        elf_write64(debug_rela_data, (uint64_t)debug_addr_off);
        uint64_t info = ((uint64_t)syms[".Ldaqn_text_start"].index << 32) | 1u; // R_X86_64_64
        elf_write64(debug_rela_data, info);
        elf_write64(debug_rela_data, 0);
    }

    struct Rel { uint64_t offset; std::string symbol; int type; int64_t addend; };
    std::vector<std::vector<Rel>> relocs(sections.size());
    for (const auto& f : fixups) {
        auto it = syms.find(f.symbol);
        SymRec* rec = &it->second;
        int fsec = f.section;
        auto& d = sections[fsec].data;
        if (f.kind == 6) {
            auto bit = syms.find(f.base_symbol);
            if (bit == syms.end() || !rec->defined || !bit->second.defined || rec->section != bit->second.section) {
                fail(SourceLoc{}, "internal error: cannot resolve relative reference");
            }
            int32_t diff = (int32_t)((int64_t)rec->value - (int64_t)bit->second.value);
            if (f.negate) diff = -diff;
            uint32_t enc = (uint32_t)diff ^ f.xor_mask;
            d[f.offset] = (uint8_t)(enc & 0xff);
            d[f.offset + 1] = (uint8_t)((enc >> 8) & 0xff);
            d[f.offset + 2] = (uint8_t)((enc >> 16) & 0xff);
            d[f.offset + 3] = (uint8_t)((enc >> 24) & 0xff);
            continue;
        }
        if (f.kind == 0) {
            if (rec->defined && rec->section == fsec) {
                int64_t target = (int64_t)rec->value + f.addend;
                int64_t rel = target - (int64_t)(f.offset + 4);
                int32_t rel32 = (int32_t)rel;
                d[f.offset] = (uint8_t)(rel32 & 0xff);
                d[f.offset + 1] = (uint8_t)((rel32 >> 8) & 0xff);
                d[f.offset + 2] = (uint8_t)((rel32 >> 16) & 0xff);
                d[f.offset + 3] = (uint8_t)((rel32 >> 24) & 0xff);
            } else {
                relocs[fsec].push_back({f.offset, f.symbol, 4, f.addend - 4});
            }
        } else if (f.kind == 3) {
            relocs[fsec].push_back({f.offset, f.symbol, 9, f.addend - 4});
        } else if (f.kind == 4) {
            relocs[fsec].push_back({f.offset, f.symbol, 10, f.addend});
        } else if (f.kind == 5) {
            relocs[fsec].push_back({f.offset, f.symbol, 14, f.addend});
        } else if (f.kind == 1) {
            if (rec->defined && rec->section == fsec) {
                int64_t rel = (int64_t)rec->value + f.addend - (int64_t)(f.offset + 4);
                int32_t rel32 = (int32_t)rel;
                d[f.offset] = (uint8_t)(rel32 & 0xff);
                d[f.offset + 1] = (uint8_t)((rel32 >> 8) & 0xff);
                d[f.offset + 2] = (uint8_t)((rel32 >> 16) & 0xff);
                d[f.offset + 3] = (uint8_t)((rel32 >> 24) & 0xff);
            } else {
                relocs[fsec].push_back({f.offset, f.symbol, 2, f.addend - 4});
            }
        } else {
            relocs[fsec].push_back({f.offset, f.symbol, 1, f.addend});
        }
    }

    std::string strtab;
    strtab.push_back('\0');
    for (auto* s : all) {
        s->str_off = (uint32_t)strtab.size();
        strtab += s->name;
        strtab.push_back('\0');
    }

    std::vector<std::string> sec_names = {
        "", ".text", ".rodata", ".data.rel.ro", ".data", ".bss",
        ".rela.text", ".rela.rodata", ".rela.data.rel.ro", ".rela.data",
        ".symtab", ".strtab", ".shstrtab", ".note.GNU-stack"
    };
    enum { S_NULL = 0, S_TEXT = 1, S_RODATA = 2, S_RELRO = 3, S_DATA = 4, S_BSS = 5, S_RELA_TEXT = 6, S_RELA_RODATA = 7, S_RELA_RELRO = 8, S_RELA_DATA = 9, S_SYMTAB = 10, S_STRTAB = 11, S_SHSTRTAB = 12, S_NOTE = 13 };
    int S_DEBUG_LINE = -1, S_RELA_DEBUG_LINE = -1, S_COUNT = 14;
    if (has_debug) {
        sec_names.push_back(".debug_line");
        sec_names.push_back(".rela.debug_line");
        S_DEBUG_LINE = 14;
        S_RELA_DEBUG_LINE = 15;
        S_COUNT = 16;
    }
    static const int RELA_OF_SEC[4] = {S_RELA_TEXT, S_RELA_RODATA, S_RELA_RELRO, S_RELA_DATA};

    std::string rela_data[4];
    for (int s = 0; s < 4; s++) {
        for (const auto& r : relocs[s]) {
            elf_write64(rela_data[s], r.offset);
            uint64_t info = ((uint64_t)syms[r.symbol].index << 32) | (uint32_t)r.type;
            elf_write64(rela_data[s], info);
            elf_write64(rela_data[s], (uint64_t)r.addend);
        }
    }

    std::string symtab;
    elf_write64(symtab, 0); elf_write64(symtab, 0); elf_write64(symtab, 0);
    for (auto* s : all) {
        uint8_t bind = s->weak ? 2 : (s->global ? 1 : 0);
        uint8_t info = (uint8_t)((bind << 4) | (s->type & 0xf));
        uint16_t shndx = 0;
        if (s->defined) shndx = (uint16_t)(1 + s->section);
        elf_write32(symtab, s->str_off);
        symtab.push_back((char)info);
        symtab.push_back((char)(s->hidden ? 2 : 0));
        symtab.push_back((char)(shndx & 0xff));
        symtab.push_back((char)((shndx >> 8) & 0xff));
        elf_write64(symtab, s->defined ? s->value : 0);
        elf_write64(symtab, 0);
    }

    std::string shstrtab;
    shstrtab.push_back('\0');
    std::vector<uint32_t> name_off(S_COUNT, 0);
    for (int i = 1; i < S_COUNT; i++) {
        name_off[i] = (uint32_t)shstrtab.size();
        shstrtab += sec_names[i];
        shstrtab.push_back('\0');
    }

    if (standalone) return build_standalone(*this, base, multiboot1);
    std::string out;
    out.append(64, '\0');
    std::vector<uint64_t> off(S_COUNT, 0);
    std::vector<uint64_t> size(S_COUNT, 0);
    auto place = [&](int sidx, const std::string& data, size_t align) {
        elf_pad(out, align);
        off[sidx] = out.size();
        size[sidx] = data.size();
        out += data;
    };
    place(S_TEXT, std::string((const char*)sections[0].data.data(), sections[0].data.size()), (size_t)std::max<int64_t>(1, sections[0].align));
    place(S_RODATA, std::string((const char*)sections[1].data.data(), sections[1].data.size()), (size_t)std::max<int64_t>(1, sections[1].align));
    place(S_RELRO, std::string((const char*)sections[2].data.data(), sections[2].data.size()), (size_t)std::max<int64_t>(1, sections[2].align));
    place(S_DATA, std::string((const char*)sections[3].data.data(), sections[3].data.size()), (size_t)std::max<int64_t>(1, sections[3].align));
    elf_pad(out, (size_t)std::max<int64_t>(1, sections[4].align));
    off[S_BSS] = out.size();
    size[S_BSS] = nobits_size;
    for (int s = 0; s < 4; s++) place(RELA_OF_SEC[s], rela_data[s], 8);
    place(S_SYMTAB, symtab, 8);
    place(S_STRTAB, strtab, 1);
    place(S_SHSTRTAB, shstrtab, 1);
    place(S_NOTE, "", 1);
    if (has_debug) {
        place(S_DEBUG_LINE, debug_line_data, 1);
        place(S_RELA_DEBUG_LINE, debug_rela_data, 8);
    }
    elf_pad(out, 8);
    uint64_t shoff = out.size();

    struct Shdr {
        uint32_t name;
        uint32_t type;
        uint64_t flags;
        uint64_t addr;
        uint64_t offset;
        uint64_t size;
        uint32_t link;
        uint32_t info;
        uint64_t addralign;
        uint64_t entsize;
    };
    std::vector<Shdr> sh(S_COUNT);
    sh[S_NULL] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    auto sa = [&](int s) -> uint64_t { return (uint64_t)std::max<int64_t>(1, sections[s].align); };
    sh[S_TEXT] = {name_off[S_TEXT], 1, 0x6, 0, off[S_TEXT], size[S_TEXT], 0, 0, sa(0), 0};
    sh[S_RODATA] = {name_off[S_RODATA], 1, 0x2, 0, off[S_RODATA], size[S_RODATA], 0, 0, sa(1), 0};
    sh[S_RELRO] = {name_off[S_RELRO], 1, 0x3, 0, off[S_RELRO], size[S_RELRO], 0, 0, sa(2), 0};
    sh[S_DATA] = {name_off[S_DATA], 1, 0x3, 0, off[S_DATA], size[S_DATA], 0, 0, sa(3), 0};
    sh[S_BSS] = {name_off[S_BSS], 8, 0x3, 0, off[S_BSS], size[S_BSS], 0, 0, sa(4), 0};
    for (int s = 0; s < 4; s++) {
        int rel = RELA_OF_SEC[s];
        sh[rel] = {name_off[rel], 4, 0x40, 0, off[rel], size[rel], (uint32_t)S_SYMTAB, (uint32_t)(1 + s), 8, 24};
    }
    sh[S_SYMTAB] = {name_off[S_SYMTAB], 2, 0, 0, off[S_SYMTAB], size[S_SYMTAB], (uint32_t)S_STRTAB, first_global, 8, 24};
    sh[S_STRTAB] = {name_off[S_STRTAB], 3, 0, 0, off[S_STRTAB], size[S_STRTAB], 0, 0, 1, 0};
    sh[S_SHSTRTAB] = {name_off[S_SHSTRTAB], 3, 0, 0, off[S_SHSTRTAB], size[S_SHSTRTAB], 0, 0, 1, 0};
    sh[S_NOTE] = {name_off[S_NOTE], 1, 0, 0, off[S_NOTE], 0, 0, 0, 1, 0};
    if (has_debug) {
        sh[S_DEBUG_LINE] = {name_off[S_DEBUG_LINE], 1, 0, 0, off[S_DEBUG_LINE], size[S_DEBUG_LINE], 0, 0, 1, 0};
        sh[S_RELA_DEBUG_LINE] = {name_off[S_RELA_DEBUG_LINE], 4, 0x40, 0, off[S_RELA_DEBUG_LINE], size[S_RELA_DEBUG_LINE], (uint32_t)S_SYMTAB, (uint32_t)S_DEBUG_LINE, 8, 24};
    }

    std::string ehdr;
    ehdr.push_back(0x7f); ehdr.push_back('E'); ehdr.push_back('L'); ehdr.push_back('F');
    ehdr.push_back(2);
    ehdr.push_back(1);
    ehdr.push_back(1);
    ehdr.push_back(0);
    ehdr.append(8, '\0');
    elf_write16(ehdr, 1);
    elf_write16(ehdr, 62);
    elf_write32(ehdr, 1);
    elf_write64(ehdr, 0);
    elf_write64(ehdr, 0);
    elf_write64(ehdr, shoff);
    elf_write32(ehdr, 0);
    elf_write16(ehdr, 64);
    elf_write16(ehdr, 0);
    elf_write16(ehdr, 0);
    elf_write16(ehdr, 64);
    elf_write16(ehdr, S_COUNT);
    elf_write16(ehdr, S_SHSTRTAB);
    std::memcpy(&out[0], ehdr.data(), 64);
    for (const auto& h : sh) {
        elf_write32(out, h.name);
        elf_write32(out, h.type);
        elf_write64(out, h.flags);
        elf_write64(out, h.addr);
        elf_write64(out, h.offset);
        elf_write64(out, h.size);
        elf_write32(out, h.link);
        elf_write32(out, h.info);
        elf_write64(out, h.addralign);
        elf_write64(out, h.entsize);
    }
    return out;
}
