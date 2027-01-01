#include "daqn.hpp"
#include <fstream>
#include <sstream>
#include <unistd.h>
#include <sys/wait.h>
#include <cerrno>

static Type* g_int_types[2][4] = {{nullptr, nullptr, nullptr, nullptr}, {nullptr, nullptr, nullptr, nullptr}};

static Type* make_prim(TypeKind k, bool sgn, int bits) {
    static std::vector<std::unique_ptr<Type>> pool;
    auto t = std::make_unique<Type>();
    t->kind = k;
    t->is_signed = sgn;
    t->bits = bits;
    pool.push_back(std::move(t));
    return pool.back().get();
}

Type* ty_void() {
    static Type* t = make_prim(TypeKind::Void, false, 0);
    return t;
}

Type* ty_bool() {
    static Type* t = make_prim(TypeKind::Bool, false, 8);
    return t;
}

Type* ty_error() {
    static Type* t = make_prim(TypeKind::Error, false, 0);
    return t;
}

Type* ty_untyped() {
    static Type* t = make_prim(TypeKind::UntypedInt, false, 0);
    return t;
}

Type* ty_null() {
    static Type* t = make_prim(TypeKind::Null, false, 0);
    return t;
}

static std::map<std::pair<Type*, int64_t>, std::unique_ptr<Type>> g_array_types;
static std::map<Type*, std::unique_ptr<Type>> g_ptr_types;
static std::map<std::string, std::unique_ptr<Type>> g_fn_types;
static std::map<Type*, std::unique_ptr<Type>> g_slice_types;

Type* ty_float(int bits) {
    static Type* f32 = nullptr;
    static Type* f64 = nullptr;
    Type*& slot = bits == 32 ? f32 : f64;
    if (!slot) slot = make_prim(TypeKind::Float, true, bits);
    return slot;
}

Type* ty_int(bool is_signed, int bits) {
    int idx = bits == 8 ? 0 : bits == 16 ? 1 : bits == 32 ? 2 : 3;
    Type*& slot = g_int_types[is_signed ? 0 : 1][idx];
    if (!slot) slot = make_prim(TypeKind::Int, is_signed, bits);
    return slot;
}

Type* make_ptr(Type* base) {
    auto it = g_ptr_types.find(base);
    if (it != g_ptr_types.end()) return it->second.get();
    auto t = std::make_unique<Type>();
    t->kind = TypeKind::Ptr;
    t->base = base;
    Type* p = t.get();
    g_ptr_types[base] = std::move(t);
    return p;
}

Type* make_array(Type* base, int64_t len) {
    auto key = std::make_pair(base, len);
    auto it = g_array_types.find(key);
    if (it != g_array_types.end()) return it->second.get();
    auto t = std::make_unique<Type>();
    t->kind = TypeKind::Array;
    t->base = base;
    t->array_len = len;
    Type* p = t.get();
    g_array_types[key] = std::move(t);
    return p;
}

Type* make_fn_type(const std::vector<Type*>& params, Type* ret) {
    std::string key = "fn(";
    for (size_t i = 0; i < params.size(); i++) {
        if (i) key += ",";
        key += type_name(params[i]);
    }
    key += ")->";
    key += type_name(ret);
    auto it = g_fn_types.find(key);
    if (it != g_fn_types.end()) return it->second.get();
    auto t = std::make_unique<Type>();
    t->kind = TypeKind::Func;
    t->params = params;
    t->ret = ret;
    Type* p = t.get();
    g_fn_types[key] = std::move(t);
    return p;
}

Type* make_closure_type(const std::vector<Type*>& params, Type* ret) {
    std::string key = "closure(";
    for (size_t i = 0; i < params.size(); i++) {
        if (i) key += ",";
        key += type_name(params[i]);
    }
    key += ")->";
    key += type_name(ret);
    auto it = g_fn_types.find(key);
    if (it != g_fn_types.end()) return it->second.get();
    auto t = std::make_unique<Type>();
    t->kind = TypeKind::Closure;
    t->params = params;
    t->ret = ret;
    Type* p = t.get();
    g_fn_types[key] = std::move(t);
    return p;
}

Type* make_slice(Type* base) {
    auto it = g_slice_types.find(base);
    if (it != g_slice_types.end()) return it->second.get();
    auto t = std::make_unique<Type>();
    t->kind = TypeKind::Slice;
    t->base = base;
    Type* p = t.get();
    g_slice_types[base] = std::move(t);
    return p;
}

bool type_eq(Type* a, Type* b) {
    if (a == b) return true;
    if (!a || !b) return false;
    if (a->kind != b->kind) return false;
    switch (a->kind) {
        case TypeKind::Void:
        case TypeKind::Bool:
        case TypeKind::UntypedInt:
        case TypeKind::Null:
        case TypeKind::Error:
            return true;
        case TypeKind::Int:
            return a->is_signed == b->is_signed && a->bits == b->bits;
        case TypeKind::Float:
            return a->bits == b->bits;
        case TypeKind::Ptr:
        case TypeKind::Slice:
            return type_eq(a->base, b->base);
        case TypeKind::Array:
            return a->array_len == b->array_len && type_eq(a->base, b->base);
        case TypeKind::Struct:
            return a->sdef == b->sdef;
        case TypeKind::Func:
        case TypeKind::Closure: {
            if (!type_eq(a->ret, b->ret)) return false;
            if (a->params.size() != b->params.size()) return false;
            for (size_t i = 0; i < a->params.size(); i++) {
                if (!type_eq(a->params[i], b->params[i])) return false;
            }
            return true;
        }
    }
    return false;
}

int64_t type_size(Type* t) {
    if (!t) return 0;
    switch (t->kind) {
        case TypeKind::Void: return 0;
        case TypeKind::Bool: return 1;
        case TypeKind::Int: return t->bits / 8;
        case TypeKind::Float: return t->bits / 8;
        case TypeKind::Ptr: return 8;
        case TypeKind::Array: return t->array_len * type_size(t->base);
        case TypeKind::Slice: return 16;
        case TypeKind::Struct: return t->sdef->size;
        case TypeKind::Func: return 8;
        case TypeKind::Closure: return 16;
        default: return 8;
    }
}

int64_t type_align(Type* t) {
    if (!t) return 1;
    switch (t->kind) {
        case TypeKind::Void: return 1;
        case TypeKind::Bool: return 1;
        case TypeKind::Int: return t->bits / 8;
        case TypeKind::Float: return t->bits / 8;
        case TypeKind::Ptr: return 8;
        case TypeKind::Array: return type_align(t->base);
        case TypeKind::Slice: return 8;
        case TypeKind::Struct: return t->sdef->align;
        case TypeKind::Func: return 8;
        case TypeKind::Closure: return 8;
        default: return 8;
    }
}

std::string type_name(Type* t) {
    if (!t) return "<error>";
    switch (t->kind) {
        case TypeKind::Void: return "void";
        case TypeKind::Bool: return "bool";
        case TypeKind::Int: return std::string(t->is_signed ? "i" : "u") + std::to_string(t->bits);
        case TypeKind::Float: return std::string("f") + std::to_string(t->bits);
        case TypeKind::Ptr: return "*" + type_name(t->base);
        case TypeKind::Array: return "[" + type_name(t->base) + "; " + std::to_string(t->array_len) + "]";
        case TypeKind::Slice: return "[]" + type_name(t->base);
        case TypeKind::Struct: return t->sdef ? t->sdef->name : "<struct>";
        case TypeKind::Func:
        case TypeKind::Closure: {
            std::string r = t->kind == TypeKind::Closure ? "closure(" : "fn(";
            for (size_t i = 0; i < t->params.size(); i++) {
                if (i) r += ", ";
                r += type_name(t->params[i]);
            }
            r += ")";
            if (t->ret && t->ret->kind != TypeKind::Void) r += " -> " + type_name(t->ret);
            return r;
        }
        case TypeKind::UntypedInt: return "{integer}";
        case TypeKind::Null: return "null";
        case TypeKind::Error: return "<error>";
    }
    return "<error>";
}

bool type_is_aggregate(Type* t) {
    return t && (t->kind == TypeKind::Struct || t->kind == TypeKind::Array || t->kind == TypeKind::Slice || t->kind == TypeKind::Closure);
}

uint64_t sign_extend(uint64_t v, int bits) {
    if (bits >= 64) return v;
    uint64_t mask = (1ULL << bits) - 1;
    v &= mask;
    if (v & (1ULL << (bits - 1))) v |= ~mask;
    return v;
}

uint64_t canon_int(uint64_t v, Type* t) {
    if (!t || t->kind == TypeKind::Bool) return v ? 1 : 0;
    if (t->kind != TypeKind::Int) return v;
    if (t->bits >= 64) return v;
    uint64_t mask = (1ULL << t->bits) - 1;
    v &= mask;
    if (t->is_signed) return sign_extend(v, t->bits);
    return v;
}

int64_t trunc_div(int64_t a, int64_t b) {
    if (a == INT64_MIN && b == -1) return INT64_MIN;
    return a / b;
}

int64_t trunc_mod(int64_t a, int64_t b) {
    if (a == INT64_MIN && b == -1) return 0;
    return a % b;
}

std::string Program::intern_string(const std::string& value) {
    auto key = std::make_pair(value, (int64_t)0);
    auto it = strings.find(key);
    if (it != strings.end()) return it->second;
    std::string label = ".Ldaqn_str_" + std::to_string(string_list.size());
    strings[key] = label;
    string_list.push_back({label, value});
    return label;
}

std::string read_text_file(const std::string& path, bool* ok) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        if (ok) *ok = false;
        return "";
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    if (ok) *ok = true;
    return ss.str();
}

bool run_command(const std::vector<std::string>& args) {
    std::vector<char*> argv;
    for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        execvp(argv[0], argv.data());
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return false;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
