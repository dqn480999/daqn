#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <string>
#include <vector>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <map>
#include <set>
#include <algorithm>
#include <functional>

struct SourceFile {
    std::string path;
    std::string text;
};

struct SourceLoc {
    int file = -1;
    int line = 1;
    int col = 1;
};

struct CompileError {
    SourceLoc loc;
    std::string msg;
};

extern std::vector<SourceFile> g_files;
extern std::vector<std::string> g_include_dirs;

[[noreturn]] void fail(SourceLoc loc, const std::string& msg);
std::string format_error(const CompileError& e);

enum class TokKind {
    End,
    Ident,
    IntLit,
    FloatLit,
    StrLit,
    CharLit,
    LParen, RParen, LBrace, RBrace, LBracket, RBracket,
    Comma, Semi, Colon, Dot, DotDot, Arrow,
    Plus, Minus, Star, Slash, Percent, Amp, Pipe, Caret, Tilde, Bang,
    Eq, EqEq, Ne, Lt, Le, Gt, Ge, Shl, Shr, FatArrow,
    PlusEq, MinusEq, StarEq, SlashEq, PercentEq, AmpEq, PipeEq, CaretEq, ShlEq, ShrEq,
    AndAnd, OrOr
};

struct Token {
    TokKind kind = TokKind::End;
    std::string text;
    uint64_t uval = 0;
    double fval = 0.0;
    SourceLoc loc;
};

struct Type;
struct StructDef;
struct EnumDef;
struct Func;
struct IfaceImpl {
    StructDef* iface = nullptr;
    int table_id = -1;
    std::vector<Func*> funcs;
};
struct Var;
struct Expr;
struct Stmt;
struct TypeNode;
struct Program;

enum class TypeKind {
    Void,
    Bool,
    Int,
    Ptr,
    Array,
    Slice,
    Struct,
    Func,
    Closure,
    Float,
    UntypedInt,
    Null,
    Error
};

struct Type {
    TypeKind kind = TypeKind::Error;
    bool is_signed = false;
    int bits = 0;
    Type* base = nullptr;
    int64_t array_len = 0;
    StructDef* sdef = nullptr;
    std::vector<Type*> params;
    Type* ret = nullptr;
    bool is_int() const { return kind == TypeKind::Int; }
    bool is_float() const { return kind == TypeKind::Float; }
    bool is_integer_like() const { return kind == TypeKind::Int || kind == TypeKind::Bool || kind == TypeKind::UntypedInt; }
};

enum class UnOp { Neg, Not, BitNot };

enum class BinOp {
    Add, Sub, Mul, Div, Mod, Shl, Shr, BitAnd, BitOr, BitXor,
    Eq, Ne, Lt, Le, Gt, Ge, LAnd, LOr
};

enum class AssignOp {
    Assign, Add, Sub, Mul, Div, Mod, Shl, Shr, BitAnd, BitOr, BitXor
};

struct TypeNode {
    enum class Kind { Named, Ptr, Array, Func, Closure, Slice };
    Kind kind = Kind::Named;
    SourceLoc loc;
    std::string name;
    TypeNode* base = nullptr;
    Expr* size_expr = nullptr;
    std::vector<TypeNode*> params;
    TypeNode* ret = nullptr;
    std::vector<TypeNode*> type_args;
};

struct ConstValue {
    enum class Kind { None, Int, Ptr, Float };
    Kind kind = Kind::None;
    uint64_t val = 0;
    double fval = 0.0;
    std::string sym;
    int64_t addend = 0;
};

enum class ExprKind {
    IntLit, FloatLit, BoolLit, CharLit, StrLit, NullLit,
    Ident, Unary, Binary, Assign, Cast, Call, Index, Member,
    StructLit, ArrayLit, Sizeof, AddrOf, Deref, SliceExpr, Lambda, OffsetOf, InterfaceWrap
};

struct Expr {
    ExprKind kind = ExprKind::IntLit;
    SourceLoc loc;
    uint64_t uval = 0;
    double fval = 0.0;
    bool bval = false;
    bool neg_lit = false;
    std::string sval;
    std::string name;
    UnOp uop = UnOp::Neg;
    BinOp bop = BinOp::Add;
    AssignOp aop = AssignOp::Assign;
    Expr* lhs = nullptr;
    Expr* rhs = nullptr;
    Expr* rhs2 = nullptr;
    std::vector<Expr*> args;
    std::vector<TypeNode*> type_args;
    std::vector<std::string> field_names;
    std::vector<std::string> arg_names;
    TypeNode* type_node = nullptr;
    bool repeat = false;
    int64_t repeat_count = 0;

    Type* ty = nullptr;
    Type* ty_hint = nullptr;
    Expr* recv = nullptr;
    int recv_mode = 0;
    bool need_got = false;
    bool indirect = false;
    bool virtual_call = false;
    int virtual_slot = -1;
    bool iface_call = false;
    int iface_slot = -1;
    bool super_recv = false;
    bool lvalue = false;
    bool mutable_ = false;
    Var* var = nullptr;
    Func* func = nullptr;
    StructDef* sdef = nullptr;
    bool is_syscall = false;
    ConstValue cval;
    std::string label;
    int64_t mem_offset = 0;
    int64_t temp_offset = 0;
    bool folded = false;
    bool fn_as_closure = false;
    bool closure_call = false;
    Type* fn_src_ty = nullptr;
    EnumDef* edef = nullptr;
    int variant = -1;
};

enum class StmtKind { Block, Let, Const, ExprStmt, If, While, Loop, For, Break, Continue, Return, Asm, Match, Defer, StaticAssert };

struct TaggedArm {
    bool tagged = false;
    bool wildcard = false;
    EnumDef* edef = nullptr;
    int variant = -1;
    std::vector<Var*> binders;
    std::vector<int64_t> binder_offsets;
};

struct Stmt {
    StmtKind kind = StmtKind::Block;
    SourceLoc loc;
    std::vector<Stmt*> stmts;
    Expr* expr = nullptr;
    Expr* expr2 = nullptr;
    Stmt* then_s = nullptr;
    Stmt* else_s = nullptr;
    Stmt* body = nullptr;
    std::string name;
    TypeNode* type_node = nullptr;
    bool mutable_ = false;
    bool foreach = false;
    int asm_bits = 0;
    std::string pinned_reg;
    Var* var = nullptr;
    Var* var2 = nullptr;
    Var* var3 = nullptr;
    Var* var4 = nullptr;
    std::vector<std::vector<Expr*>> patterns;
    std::vector<std::vector<std::pair<Expr*, Expr*>>> ranges;
    std::vector<Stmt*> bodies;
    Stmt* else_body = nullptr;
    std::vector<TaggedArm> tagged_arms;
};

struct Field {
    std::string name;
    SourceLoc loc;
    TypeNode* type_node = nullptr;
    Type* ty = nullptr;
    int64_t offset = 0;
    Expr* default_expr = nullptr;
};

struct EnumDef {
    std::string name;
    SourceLoc loc;
    TypeNode* type_node = nullptr;
    Type* ty = nullptr;
    struct Item {
        std::string name;
        SourceLoc loc;
        Expr* expr = nullptr;
        bool has_value = false;
        ConstValue val;
        bool has_parens = false;
        std::vector<TypeNode*> field_tns;
        std::vector<Type*> field_tys;
        std::vector<int64_t> field_offsets;
    };
    std::vector<Item> items;
    bool resolved = false;
    bool is_tagged = false;
    bool is_generic = false;
    std::vector<std::string> type_params;
    StructDef* sdef = nullptr;
    EnumDef* generic_origin = nullptr;
    std::vector<Type*> type_args;
    std::unordered_map<std::string, Type*> subst;
};

struct StructDef {
    std::string name;
    SourceLoc loc;
    bool resolved = false;
    bool resolving = false;
    std::vector<Field> fields;
    int64_t size = 0;
    int64_t align = 1;
    Type* ty = nullptr;
    bool packed = false;
    bool is_class = false;
    std::unordered_map<std::string, Func*> methods;
    std::vector<std::string> type_params;
    bool is_generic = false;
    bool is_instantiation = false;
    bool methods_instantiated = false;
    TypeNode* base_tn = nullptr;
    StructDef* base = nullptr;
    StructDef* generic_origin = nullptr;
    std::vector<Type*> type_args;
    std::unordered_map<std::string, Type*> subst;
    bool is_interface = false;
    std::vector<Func*> interface_methods;
    std::vector<StructDef*> interface_bases;
    std::vector<IfaceImpl> iface_impls;
    std::vector<TypeNode*> iface_tns;
    bool declares_virtual = false;
    bool declares_override = false;
    bool has_vtable = false;
    bool is_abstract = false;
    std::unordered_set<std::string> abstract_methods;
    bool vtable_ready = false;
    bool vtable_finalized = false;
    int vtable_id = -1;
    std::vector<std::string> vtable_names;
    std::unordered_map<std::string, int> vtable_index;
    std::vector<Func*> vtable_funcs;
    EnumDef* enum_def = nullptr;
};

struct Var {
    std::string name;
    SourceLoc loc;
    Type* ty = nullptr;
    bool mutable_ = false;
    bool is_global = false;
    bool is_const = false;
    bool resolved = false;
    ConstValue cval;
    int64_t offset = 0;
    std::string label;
    Expr* init = nullptr;
    TypeNode* type_node = nullptr;
    std::string reg;
    std::string xmm_reg;
    bool pinned = false;
    bool addr_taken = false;
    bool is_capture = false;
    Func* owner = nullptr;
    bool is_extern = false;
    Expr* align_expr = nullptr;
    int64_t align_override = 0;
};

struct Param {
    std::string name;
    SourceLoc loc;
    TypeNode* type_node = nullptr;
    Type* ty = nullptr;
    Var* var = nullptr;
    Expr* default_expr = nullptr;
};

struct Func {
    std::string name;
    SourceLoc loc;
    std::vector<Param> params;
    TypeNode* ret_tn = nullptr;
    Type* ret = nullptr;
    bool is_extern = false;
    bool variadic = false;
    bool is_defined = false;
    Stmt* body = nullptr;
    std::vector<Var*> vars;
    int64_t locals_size = 0;
    int top_level_index = -1;
    bool ret_agg = false;
    bool has_agg_param = false;
    bool naked = false;
    bool no_inline = false;
    bool is_lambda = false;
    bool is_instantiation = false;
    StructDef* owner = nullptr;
    std::vector<std::string> type_params;
    bool is_generic = false;
    bool is_method = false;
    bool is_instance = false;
    bool is_const_method = false;
    bool is_virtual = false;
    bool is_override = false;
    int virtual_slot = -1;
    bool sema_checked = false;
    struct Capture {
        Var* outer = nullptr;
        Var* inner = nullptr;
        int64_t offset = 0;
    };
    std::vector<Capture> captures;
    int64_t capture_size = 0;
    int64_t capture_align = 1;
    Var* env_var = nullptr;
};

enum class ItemKind { Func, Global, Const, Struct, Alias, Enum };

struct Item {
    ItemKind kind;
    Func* func = nullptr;
    Var* var = nullptr;
    StructDef* sdef = nullptr;
    EnumDef* edef = nullptr;
    std::string alias_name;
    TypeNode* alias_tn = nullptr;
    SourceLoc loc;
};

struct GenericAlias {
    std::string name;
    SourceLoc loc;
    std::vector<std::string> type_params;
    TypeNode* tn = nullptr;
};

struct Program {
    std::vector<Item> items;
    std::vector<std::unique_ptr<Func>> funcs;
    std::vector<std::unique_ptr<Var>> vars;
    std::vector<std::unique_ptr<StructDef>> structs;
    std::vector<std::unique_ptr<EnumDef>> enums;
    std::vector<std::unique_ptr<EnumDef>> enum_insts;
    std::vector<std::unique_ptr<TypeNode>> owned_tns;
    std::vector<std::unique_ptr<Expr>> owned_exprs;
    std::vector<std::unique_ptr<Stmt>> owned_stmts;
    int lambda_counter = 0;
    std::vector<Stmt*> toplevel_asserts;
    std::map<std::pair<std::string, int64_t>, std::string> strings;
    std::vector<std::pair<std::string, std::string>> string_list;
    std::unordered_map<std::string, Func*> func_map;
    std::unordered_map<std::string, Func*> generic_map;
    std::unordered_map<std::string, StructDef*> struct_map;
    std::unordered_map<std::string, StructDef*> generic_struct_map;
    std::unordered_map<std::string, EnumDef*> enum_map;
    std::unordered_map<std::string, TypeNode*> alias_map;
    std::unordered_map<std::string, GenericAlias> generic_alias_map;
    std::unordered_map<std::string, TypeNode*> type_node_map;
    std::unordered_map<std::string, Var*> global_map;
    std::vector<Var*> globals;
    std::vector<Var*> consts;

    Expr* new_expr(ExprKind k, SourceLoc loc) {
        owned_exprs.push_back(std::make_unique<Expr>());
        Expr* e = owned_exprs.back().get();
        e->kind = k;
        e->loc = loc;
        return e;
    }
    Stmt* new_stmt(StmtKind k, SourceLoc loc) {
        owned_stmts.push_back(std::make_unique<Stmt>());
        Stmt* s = owned_stmts.back().get();
        s->kind = k;
        s->loc = loc;
        return s;
    }
    TypeNode* new_tn(TypeNode::Kind k, SourceLoc loc) {
        owned_tns.push_back(std::make_unique<TypeNode>());
        TypeNode* t = owned_tns.back().get();
        t->kind = k;
        t->loc = loc;
        return t;
    }
    std::string intern_string(const std::string& value);
};

Type* ty_void();
Type* ty_bool();
Type* ty_error();
Type* ty_untyped();
Type* ty_null();
Type* ty_int(bool is_signed, int bits);
Type* ty_float(int bits);
Type* make_ptr(Type* base);
Type* make_array(Type* base, int64_t len);
Type* make_fn_type(const std::vector<Type*>& params, Type* ret);
Type* make_closure_type(const std::vector<Type*>& params, Type* ret);
Type* make_slice(Type* base);
bool type_eq(Type* a, Type* b);
int64_t type_size(Type* t);
int64_t type_align(Type* t);
std::string type_name(Type* t);
bool type_is_aggregate(Type* t);

uint64_t canon_int(uint64_t v, Type* t);
uint64_t sign_extend(uint64_t v, int bits);
int64_t trunc_div(int64_t a, int64_t b);
int64_t trunc_mod(int64_t a, int64_t b);

struct Lexer {
    int file_index;
    const std::string& src;
    size_t pos = 0;
    int line = 1;
    int col = 1;
    Lexer(int file_index, const std::string& src);
    std::vector<Token> run();
    char peek(size_t off = 0) const;
    char advance();
    void skip_ws();
    Token lex_number(SourceLoc loc);
    Token lex_float(SourceLoc loc);
    Token lex_ident(SourceLoc loc);
    Token lex_string(SourceLoc loc);
    Token lex_char(SourceLoc loc);
};

struct Parser {
    Program& prog;
    std::vector<Token> toks;
    size_t pos = 0;
    bool pending_gt = false;
    std::unordered_set<std::string> imported;

    explicit Parser(Program& prog) : prog(prog) {}
    void parse_file(const std::string& path, SourceLoc from);
    void parse_tokens(const std::vector<Token>& t);
    Token& peek(size_t off = 0);
    Token& next();
    bool at(TokKind k, size_t off = 0);
    bool at_ident(const char* s, size_t off = 0);
    bool accept(TokKind k);
    bool accept_ident(const char* s);
    bool accept_gt();
    std::vector<TypeNode*> parse_type_arg_list();
    Token expect(TokKind k, const char* what);
    void expect_ident(const char* what);
    [[noreturn]] void error_here(const std::string& msg);
    void parse_item();
    void parse_import(SourceLoc loc);
    void parse_struct(Token name, SourceLoc loc, bool packed = false, std::vector<std::string> type_params = {});
    void parse_alias(Token name, SourceLoc loc);
    void parse_generic_alias(Token name, SourceLoc loc, std::vector<std::string> type_params);
    void parse_class(SourceLoc loc);
    void parse_interface(SourceLoc loc);
    void parse_enum(SourceLoc loc);
    void parse_extern_var(SourceLoc loc);
    void parse_global(SourceLoc loc, bool is_const, Expr* align_expr = nullptr);
    void parse_func(SourceLoc loc, bool is_extern, bool naked = false, bool no_inline = false);
    TypeNode* parse_type();
    Stmt* parse_block();
    Stmt* parse_stmt();
    Stmt* parse_if();
    Stmt* parse_while();
    Stmt* parse_for();
    Stmt* parse_let(bool is_const);
    Expr* parse_expr();
    Expr* parse_assign();
    Expr* parse_or();
    Expr* parse_and();
    Expr* parse_bitor();
    Expr* parse_bitxor();
    Expr* parse_bitand();
    Expr* parse_equality();
    Expr* parse_relational();
    Expr* parse_shift();
    Expr* parse_additive();
    Expr* parse_multiplicative();
    Expr* parse_cast();
    Expr* parse_unary();
    Expr* parse_postfix();
    Expr* parse_primary();
    std::vector<Expr*> parse_arg_list(TokKind close, std::vector<std::string>* names = nullptr);
    std::string resolve_import_path(const std::string& spec, SourceLoc loc);
};

struct Sema {
    Program& prog;
    std::vector<std::unordered_map<std::string, Var*>> scopes;
    std::vector<std::unique_ptr<Var>> local_vars;
    Func* cur_func = nullptr;
    EnumDef* cur_enum = nullptr;
    int loop_depth = 0;
    std::vector<bool> loop_has_break;
    std::unordered_map<std::string, Type*> alias_resolved;
    std::unordered_set<std::string> alias_resolving;

    explicit Sema(Program& prog) : prog(prog) {}
    void run();
    void register_structs_and_aliases();
    Type* resolve_type(TypeNode* tn);
    Type* resolve_struct(StructDef* sd);
    StructDef* instantiate_struct(StructDef* gen, const std::vector<Type*>& args, SourceLoc loc);
    Func* instantiate_class_method(StructDef* inst, const std::string& mname);
    Func* lookup_method_template(StructDef* sd, const std::string& mname, StructDef** out_sd = nullptr);
    void prepare_vtable(StructDef* sd);
    void finalize_vtables();
    void finalize_interfaces();
    bool class_implements(StructDef* cls, StructDef* iface);
    bool try_interface_wrap(Expr* e, Type* target);
    Func* find_concrete_method(StructDef* sd, const std::string& name);
    Func* resolve_generic_method(StructDef* sd, Func* genm, Expr* call, size_t first_param, SourceLoc loc);
    Func* instantiate_generic_method(StructDef* sd, Func* genm, std::unordered_map<std::string, Type*>& msubst, SourceLoc loc);
    std::vector<std::unique_ptr<Type>> owned_struct_types;
    void resolve_enum_values(EnumDef* ed);
    void resolve_tagged_enum(EnumDef* ed, const std::unordered_map<std::string, Type*>& subst, SourceLoc loc);
    EnumDef* instantiate_enum(EnumDef* gen, const std::vector<Type*>& args, SourceLoc loc);
    EnumDef* resolve_enum_ref(const std::string& name, const std::vector<TypeNode*>& type_args, SourceLoc loc);
    void check_tagged_match(Stmt* s, Type* st);
    std::unordered_map<std::string, EnumDef*> enum_inst_cache;
    void collect_toplevel();
    void check_const_init(Expr* e, Type* expected, bool allow_struct_lit);
    void check_globals();
    void check_func(Func* f);
    void check_lambda(Func* f);
    Var* capture_var_if_needed(Var* v, SourceLoc loc);
    std::vector<std::pair<Func*, size_t>> lambda_scopes;
    int suppress_capture = 0;
    void optimize_tail_recursion(Func* f);
    void check_stmt(Stmt* s);
    void check_block(Stmt* s);
    Type* check_expr_raw(Expr* e);
    Type* check_expr(Expr* e, Type* expected, const std::string& ctx);
    void finalize_expr(Expr* e, Type* expected, const char* ctx);
    void coerce_to(Expr* e, Type* target, const char* ctx);
    void coerce_untyped(Expr* e, Type* target);
    Type* unify_ints(Expr* a, Expr* b, const char* ctx);
    void check_assign(Expr* e);
    void check_call(Expr* e);
    void check_call_args(Expr* e, Func* f);
    void check_indirect_call(Expr* e, Type* ft);
    std::unordered_map<std::string, Type*> type_subst;
    std::unordered_map<std::string, Func*> inst_cache;
    bool unify_type(TypeNode* tn, Type* actual, Func* gen, std::unordered_map<std::string, Type*>& subst, SourceLoc loc, bool fill_only = false);
    Func* resolve_generic_call(Expr* e, Func* gen);
    std::vector<Expr*> map_generic_args(Expr* e, Func* gen, size_t first, size_t nparams, SourceLoc loc);
    Func* instantiate_generic(Func* gen, std::unordered_map<std::string, Type*>& subst);
    Stmt* clone_stmt(Stmt* s);
    void check_binary(Expr* e);
    void check_cast(Expr* e);
    void fold(Expr* e);
    ConstValue eval_const_expr(Expr* e, const std::string& ctx);
    int64_t eval_const_size(Expr* e, const std::string& ctx);
    Var* lookup_var(const std::string& name);
    Var* new_local(const std::string& name, Type* ty, bool mut, SourceLoc loc, bool is_const, ConstValue cv);
    void push_scope();
    void pop_scope();
    bool stmt_returns(Stmt* s);
    Type* struct_type(StructDef* sd);
    bool is_pure_const(Expr* e);
    struct InlineInfo {
        Expr* body = nullptr;
        std::vector<Var*> params;
        std::vector<int> uses;
        bool instance = false;
    };
    bool enable_inline = true;
    std::unordered_map<Func*, InlineInfo> inline_candidates;
    void build_inline_candidates();
    bool expr_pure(Expr* e);
    Expr* clone_expr(Expr* e, std::unordered_map<Var*, Expr*>* subst);
    void refold(Expr* e);
    void inline_expr(Expr* e, int depth);
    void inline_stmt(Stmt* s, int depth);
    void run_inline();
};

struct ObjFixup {
    size_t offset = 0;
    int kind = 0;
    int section = 0;
    std::string symbol;
    std::string base_symbol;
    uint32_t xor_mask = 0;
    bool negate = false;
    int64_t addend = 0;
};

struct ObjReloc {
    size_t offset = 0;
    int type = 0;
    std::string symbol;
    int64_t addend = 0;
};

struct ObjSection {
    std::string name;
    std::vector<uint8_t> data;
    int64_t align = 1;
    uint32_t elf_type = 1;
    uint64_t elf_flags = 0;
    uint64_t entsize = 0;
    std::vector<ObjReloc> relocs;
};

class X64 {
public:
    static constexpr int SEC_TEXT = 0;
    static constexpr int SEC_RODATA = 1;
    static constexpr int SEC_DATA_RELRO = 2;
    static constexpr int SEC_DATA = 3;
    static constexpr int SEC_BSS = 4;
    struct LabelInfo {
        int section = -1;
        uint64_t offset = 0;
        bool defined = false;
        bool global = false;
        bool hidden = false;
        bool weak = false;
        int symtype = 0;
    };
    std::vector<ObjSection> sections;
    std::vector<ObjFixup> fixups;
    std::map<std::string, LabelInfo> labels;
    int cur = SEC_TEXT;
    uint64_t nobits_size = 0;
    struct DebugLineRow {
        uint64_t address = 0;
        int file = -1;
        int line = 1;
    };
    bool debug = false;
    std::vector<DebugLineRow> debug_lines;
    int cur_loc_file = -1;
    int cur_loc_line = 1;

    X64();
    void select(int sec);
    void align_to(int64_t a);
    void emit8(uint8_t v);
    void emit16(uint16_t v);
    void emit32(uint32_t v);
    void emit64(uint64_t v);
    void append(const void* p, size_t n);
    void zero(int64_t n);
    void reserve_nobits(uint64_t n);
    void define_label(const std::string& name);
    void mark_global(const std::string& name, int symtype);
    int code_bits = 64;
    void parse_instruction(const std::string& line);
    void assemble(const std::string& text);
    void add_fixup(int kind, const std::string& sym, int64_t addend);
    void adjust_last_rip(int extra);
    void quad_ref(const std::string& sym, int64_t addend);
    void abs_ref(int bytes, const std::string& sym, int64_t addend);
    void rel_diff32(const std::string& sym, const std::string& base, uint32_t mask, bool negate = false);
    void mark_hidden(const std::string& name);
    void mark_weak(const std::string& name);
    std::string finalize(bool standalone = false, uint64_t base = 0x400000, bool flat_bin = false, bool multiboot1 = false);
};

struct Codegen {
    Program& prog;
    bool freestanding = false;
    bool flat_bin = false;
    bool multiboot1 = false;
    X64 x64;
    std::string out;
    std::string listing;
    Func* cur_func = nullptr;
    uint64_t image_base = 0x400000;
    int label_counter = 0;
    int depth = 0;
    int64_t frame_used = 0;
    int64_t frame_max = 0;
    std::vector<std::pair<std::string, std::string>> loop_labels;
    std::vector<std::string> scratch_regs;
    int scratch_index = 0;
    int cs_temp_depth = 0;
    bool cur_leaf = false;
    bool protect = false;
    bool debug = false;
    int cur_debug_file = -1;
    int cur_debug_line = -1;
    bool protect_strings = false;
    std::unordered_map<std::string, std::string> name_syms;
    std::string protect_init_label;
    std::string protect_flag_label;
    std::string protect_junk_label;
    std::string protect_call_table_label;
    std::string protect_entry_table_label;
    std::string protect_tables_start_label;
    std::string protect_tables_end_label;
    std::string protect_rt_mask_label;
    std::string protect_poison_label;
    std::string protect_string_pool_label;
    std::string protect_main_body_sym;
    bool protect_has_main = false;
    uint64_t obfuscation_counter = 0;
    std::vector<Func*> protect_call_funcs;
    std::unordered_map<Func*, int> protect_call_slots;
    std::vector<std::pair<Var*, std::string>> array_base_regs;
    int64_t cur_sret_offset = 0;
    bool cur_ret_agg = false;
    Type* cur_ret_type = nullptr;
    std::vector<std::string> cur_saved_regs;
    std::vector<std::vector<Expr*>> defer_stack;
    std::vector<size_t> loop_defer_depth;
    bool cur_can_tco = true;

    explicit Codegen(Program& prog, bool freestanding, uint64_t base = 0x400000, bool flat_bin = false, bool multiboot1 = false, bool protect = false, bool debug = false) : prog(prog), freestanding(freestanding), flat_bin(flat_bin), multiboot1(multiboot1), image_base(base), protect(protect), debug(debug) { x64.debug = debug; }
    void emit_loc(SourceLoc loc);
    std::string run();
    void gen_program();
    void gen_func(Func* f);
    void gen_stmt(Stmt* s);
    void emit_epilogue();
    void emit_defers_until(size_t depth);
    bool gen_tail_call(Expr* e);
    void gen_expr(Expr* e);
    void gen_addr(Expr* e);
    void gen_binary(Expr* e);
    void gen_logical(Expr* e);
    void gen_call(Expr* e);
    void gen_tagged_init(Expr* e);
    void gen_tagged_match(Stmt* s);
    void gen_syscall(Expr* e);
    void gen_cast(Expr* e);
    void gen_assign(Expr* e, bool want_value = true);
    bool gen_into_gpr(Expr* e, const std::string& dst);
    void gen_store_to(Type* t, Expr* value);
    void gen_aggregate_into_at(int64_t offset, Type* t, Expr* value);
    void gen_branch(Expr* e, bool jump_if_true, const std::string& label);
    void gen_cmp_jump(Expr* e, bool jump_if_true, const std::string& label);
    std::string var_operand(Var* v);
    void load_var_rax(Var* v);
    void store_rax_var(Var* v);
    void inc_var(Var* v);
    void emit(const std::string& s);
    void emit_ins(const std::string& s);
    std::string new_label(const char* tag);
    std::string loop_break_label();
    std::string loop_continue_label();
    void push_rax();
    void pop_reg(const char* reg);
    void normalize(Type* t);
    void load_from_rax(Type* t);
    void store_to_rcx(Type* t);
    std::string local_addr(Var* v);
    std::string global_addr(Var* v);
    std::string sym_of(Func* f);
    std::string sym_of(Var* v);
    std::string func_asm_symbol(Func* f);
    void emit_obfuscation_stub();
    std::string vtable_label(StructDef* sd);
    void emit_vtable(StructDef* sd);
    std::string itable_label(StructDef* cls, StructDef* iface);
    void emit_itable(StructDef* cls, IfaceImpl& impl);
    void emit_protected_call(Func* f, bool as_jmp);
    void emit_protect_call_table();
    void emit_protect_entry_table();
    void emit_protect_tables();
    void emit_protect_decoys();
    std::string map_symbol_name(const std::string& raw);
    void emit_protect_decoder();
    std::string simple_operand(Expr* e, bool* is_imm = nullptr);
    bool is_simple(Expr* e);
    void emit_op_rax_operand(BinOp op, const std::string& operand, bool is_imm, Type* t);
    void emit_op_rax_rcx(BinOp op, Type* t);
    void emit_cmp_set(BinOp op, Type* operand_ty);
    int64_t alloc_temp(int64_t size, int64_t align);
    void emit_global_data();
    void emit_global_var(Var* v);
    void emit_data_value(Type* t, Expr* e);
};

bool run_command(const std::vector<std::string>& args);
std::string read_text_file(const std::string& path, bool* ok);
