#include "daqn.hpp"
#include <fstream>
#include <unistd.h>
#include <sys/wait.h>
#include <cerrno>
#include <climits>
#include <sys/stat.h>

static const char* DAQN_VERSION = "0.52.0";

static std::string dir_of(const std::string& path) {
    size_t slash = path.find_last_of('/');
    if (slash == std::string::npos) return ".";
    return path.substr(0, slash);
}

static std::string exe_dir() {
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return ".";
    buf[n] = '\0';
    return dir_of(buf);
}

static void add_default_include_dirs() {
    const char* env = getenv("DAQN_PATH");
    if (env && *env) {
        std::string s = env;
        size_t start = 0;
        while (start <= s.size()) {
            size_t end = s.find(':', start);
            if (end == std::string::npos) end = s.size();
            if (end > start) g_include_dirs.push_back(s.substr(start, end - start));
            start = end + 1;
        }
    }
    std::string ed = exe_dir();
    g_include_dirs.push_back(ed + "/../share/daqn");
    g_include_dirs.push_back(ed + "/..");
}

static std::string temp_base() {
    const char* td = getenv("TMPDIR");
    std::string tmpl = std::string(td && *td ? td : "/tmp") + "/daqn_XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    int fd = mkstemp(buf.data());
    if (fd < 0) throw CompileError{SourceLoc{}, "cannot create temporary file"};
    close(fd);
    std::string base = buf.data();
    unlink(base.c_str());
    return base;
}

static void write_file_or_fail(const std::string& path, const std::string& content);

static std::string canonical_path(const std::string& path) {
    char buf[PATH_MAX];
    if (realpath(path.c_str(), buf)) return buf;
    return path;
}

static std::string compile_to_object(const std::vector<std::string>& paths, bool freestanding, uint64_t base, bool no_inline, std::string* listing = nullptr, bool flat_bin = false, bool multiboot1 = false, bool protect = false, bool debug = false, bool test_mode = false, const std::string& test_filter = "") {
    Program prog;
    Parser parser(prog);
    SourceLoc root{-1, 1, 1};
    std::unordered_set<std::string> root_paths;
    for (const auto& path : paths) root_paths.insert(canonical_path(path));
    for (const auto& path : paths) parser.parse_file(path, root);
    if (test_mode) {
        std::unordered_set<int> root_files;
        for (int i = 0; i < (int)g_files.size(); i++) {
            if (root_paths.count(g_files[i].path)) root_files.insert(i);
        }
        bool has_main = false;
        bool has_lib_failures = false;
        std::vector<Func*> tests;
        for (auto& it : prog.items) {
            if (it.kind != ItemKind::Func) continue;
            Func* f = it.func;
            if (!f || f->is_extern || !f->is_defined) continue;
            if (!f->owner && f->name == "main") has_main = true;
            if (f->name == "test_failures" && !f->owner && f->params.empty() &&
                f->ret_tn && f->ret_tn->kind == TypeNode::Kind::Named && f->ret_tn->name == "i64") {
                has_lib_failures = true;
            }
            if (!f->owner && !f->is_generic && !f->variadic && f->params.empty() &&
                root_files.count(f->loc.file) && f->name.compare(0, 5, "test_") == 0) {
                bool ret_ok = false;
                bool ret_i32 = false;
                if (!f->ret_tn) ret_ok = true;
                else if (f->ret_tn->kind == TypeNode::Kind::Named) {
                    if (f->ret_tn->name == "void") ret_ok = true;
                    else if (f->ret_tn->name == "i32") { ret_ok = true; ret_i32 = true; }
                }
                if (ret_ok && (test_filter.empty() || f->name.find(test_filter) != std::string::npos)) {
                    tests.push_back(f);
                    (void)ret_i32;
                }
            }
        }
        if (!has_main) {
            if (tests.empty()) {
                if (test_filter.empty()) fail(SourceLoc{}, "no main function and no test_* functions found");
                fail(SourceLoc{}, "no test_* functions match filter '" + test_filter + "'");
            }
            std::string src;
            src += "extern fn puts(s: *u8) -> i32;\n";
            src += "extern fn printf(fmt: *u8, ...) -> i32;\n";
            src += "fn main() -> i32 {\n";
            src += "    let mut __daqn_tests_passed: i64 = 0;\n";
            src += "    let mut __daqn_tests_failed: i64 = 0;\n";
            for (Func* f : tests) {
                bool ret_i32 = f->ret_tn && f->ret_tn->kind == TypeNode::Kind::Named && f->ret_tn->name == "i32";
                if (ret_i32) {
                    src += "    if " + f->name + "() != 0 {\n";
                    src += "        __daqn_tests_failed += 1;\n";
                    src += "        puts(\"FAIL " + f->name + "\");\n";
                    src += "    } else {\n";
                    src += "        __daqn_tests_passed += 1;\n";
                    src += "        puts(\"ok " + f->name + "\");\n";
                    src += "    }\n";
                } else {
                    src += "    " + f->name + "();\n";
                    src += "    __daqn_tests_passed += 1;\n";
                    src += "    puts(\"ok " + f->name + "\");\n";
                }
            }
            if (has_lib_failures) {
                src += "    let __daqn_lib_failed: i64 = test_failures();\n";
                src += "    if __daqn_lib_failed > 0 {\n";
                src += "        __daqn_tests_failed += __daqn_lib_failed;\n";
                src += "    }\n";
            }
            src += "    printf(\"%ld passed, %ld failed\\n\", __daqn_tests_passed, __daqn_tests_failed);\n";
            src += "    return __daqn_tests_failed as i32;\n";
            src += "}\n";
            std::string wrapper = temp_base() + ".dqn";
            write_file_or_fail(wrapper, src);
            try {
                parser.parse_file(wrapper, root);
            } catch (...) {
                unlink(wrapper.c_str());
                throw;
            }
            unlink(wrapper.c_str());
        }
    }
    Sema sema(parser.prog);
    sema.enable_inline = !no_inline;
    sema.run();
    Codegen cg(parser.prog, freestanding, base, flat_bin, multiboot1, protect, debug);
    std::string obj = cg.run();
    if (listing) *listing = cg.listing;
    return obj;
}

static void write_file_or_fail(const std::string& path, const std::string& content) {
    std::ofstream f(path, std::ios::binary);
    if (!f) throw CompileError{SourceLoc{}, "cannot write file '" + path + "'"};
    f << content;
    if (!f) throw CompileError{SourceLoc{}, "failed to write file '" + path + "'"};
}

static int run_program(const std::string& exe, const std::vector<std::string>& args) {
    std::vector<char*> argv;
    argv.push_back(const_cast<char*>(exe.c_str()));
    for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    pid_t pid = fork();
    if (pid < 0) return 127;
    if (pid == 0) {
        execv(exe.c_str(), argv.data());
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return 127;
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return 128 + WTERMSIG(status);
}

static void print_usage(FILE* f) {
    std::fprintf(f,
        "daqn %s - systems programming language, compiled directly to x86-64 machine code\n\n"
        "usage:\n"
        "  daqn build <file.dqn> [more.dqn ...] [-o <output>] [--freestanding [--base <addr>] [--format elf|bin] [--multiboot1]] [--emit-obj <file.o>] [-I <dir>] [--protect] [link inputs...]\n"
        "  daqn obj   <file.dqn> [-o <file.o>] [-I <dir>] [-O0] [--protect]\n"
        "  daqn check <file.dqn> [-I <dir>] [-O0]\n"
        "  daqn listing <file.dqn> [-o <file>] [-I <dir>] [-O0] [--protect]\n"
        "  daqn run   <file.dqn> [--freestanding [--base <addr>]] [-I <dir>] [-O0] [--protect] [-g] [-- <program args>]\n"
        "  daqn test  <file.dqn> [more.dqn ...] [-I <dir>] [-O0] [-g] [-- <test-name-filter>]\n"
        "  options: extra .dqn arguments are compiled together as one unit; -O0 / --no-inline\n"
        "           disables function inlining; -c / --emit-obj keeps the ELF object;\n"
        "           --format bin writes a flat binary image (requires --freestanding);\n"
        "           --protect obfuscates symbols, encrypts strings and adds code noise;\n"
        "           -g / --debug emits DWARF .debug_line source line information\n"
        "  daqn version\n"
        "  daqn help\n",
        DAQN_VERSION);
}

int main(int argc, char** argv) {
    if (argc < 2) {
        print_usage(stderr);
        return 1;
    }
    std::string cmd = argv[1];
    if (cmd == "help" || cmd == "--help" || cmd == "-h") {
        print_usage(stdout);
        return 0;
    }
    if (cmd == "version" || cmd == "--version") {
        std::printf("daqn %s\n", DAQN_VERSION);
        return 0;
    }
    add_default_include_dirs();
    std::string input;
    std::vector<std::string> extra_sources;
    std::string output;
    std::string obj_path;
    bool freestanding = false;
    bool flat_bin = false;
    bool multiboot1 = false;
    bool protect = false;
    bool keep_obj = false;
    bool no_inline = false;
    bool debug = false;
    uint64_t base = 0x400000;
    std::vector<std::string> program_args;
    std::vector<std::string> link_inputs;
    bool after_dashdash = false;
    for (int i = 2; i < argc; i++) {
        std::string a = argv[i];
        if (after_dashdash) {
            program_args.push_back(a);
            continue;
        }
        if (a == "--") {
            after_dashdash = true;
            continue;
        }
        if (a == "--freestanding") {
            freestanding = true;
        } else if (a == "--format") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "daqn: --format requires 'elf' or 'bin'\n");
                return 1;
            }
            std::string fmt = argv[++i];
            if (fmt == "bin") flat_bin = true;
            else if (fmt == "elf") flat_bin = false;
            else {
                std::fprintf(stderr, "daqn: unknown format '%s' (expected 'elf' or 'bin')\n", fmt.c_str());
                return 1;
            }
        } else if (a == "--multiboot1") {
            multiboot1 = true;
        } else if (a == "--protect") {
            protect = true;
        } else if (a == "-g" || a == "--debug") {
            debug = true;
        } else if (a == "--emit-obj") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "daqn: --emit-obj requires a file argument\n");
                return 1;
            }
            keep_obj = true;
            obj_path = argv[++i];
        } else if (a == "-c") {
            keep_obj = true;
        } else if (a == "-O0" || a == "--no-inline") {
            no_inline = true;
        } else if (a == "--base") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "daqn: --base requires an address argument\n");
                return 1;
            }
            base = strtoull(argv[++i], nullptr, 0);
        } else if (a == "-o") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "daqn: -o requires a file argument\n");
                return 1;
            }
            output = argv[++i];
        } else if (a == "-I") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "daqn: -I requires a directory argument\n");
                return 1;
            }
            g_include_dirs.push_back(argv[++i]);
        } else if (a == "-l" || a == "-L") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "daqn: %s requires an argument\n", a.c_str());
                return 1;
            }
            link_inputs.push_back(a + argv[++i]);
        } else if (!a.empty() && a[0] == '-' && a != "-") {
            std::fprintf(stderr, "daqn: unknown option '%s'\n", a.c_str());
            return 1;
        } else if (input.empty()) {
            input = a;
        } else if (a.size() > 4 && a.compare(a.size() - 4, 4, ".dqn") == 0) {
            extra_sources.push_back(a);
        } else {
            link_inputs.push_back(a);
        }
    }
    if (input.empty()) {
        std::fprintf(stderr, "daqn: no input file\n");
        return 1;
    }
    if (cmd != "build" && cmd != "obj" && cmd != "check" && cmd != "run" && cmd != "listing" && cmd != "test") {
        std::fprintf(stderr, "daqn: unknown command '%s'\n", cmd.c_str());
        return 1;
    }
    if (cmd == "test" && freestanding) {
        std::fprintf(stderr, "daqn: 'test' does not support --freestanding\n");
        return 1;
    }
    if (flat_bin && !freestanding) {
        std::fprintf(stderr, "daqn: --format bin requires --freestanding\n");
        return 1;
    }
    if (multiboot1 && (!freestanding || flat_bin)) {
        std::fprintf(stderr, "daqn: --multiboot1 requires --freestanding ELF output\n");
        return 1;
    }
    if (freestanding && !flat_bin && (base < 0x10000 || base % 0x1000 != 0)) {
        std::fprintf(stderr, "daqn: --base must be a page-aligned address >= 0x10000 for ELF output\n");
        return 1;
    }
    if (flat_bin && (cmd == "obj" || cmd == "run")) {
        std::fprintf(stderr, "daqn: --format bin is supported only by 'daqn build'\n");
        return 1;
    }
    try {
        bool standalone = freestanding && cmd != "obj";
        std::string listing;
        std::vector<std::string> sources;
        sources.push_back(input);
        for (const auto& es : extra_sources) sources.push_back(es);
        std::string test_filter;
        if (cmd == "test" && !program_args.empty()) test_filter = program_args[0];
        std::string obj_bytes = compile_to_object(sources, standalone, base, no_inline, cmd == "listing" ? &listing : nullptr, flat_bin, multiboot1, protect, debug, cmd == "test", test_filter);
        if (cmd == "check") {
            return 0;
        }
        if (cmd == "listing") {
            if (!output.empty()) write_file_or_fail(output, listing);
            else std::fwrite(listing.data(), 1, listing.size(), stdout);
            return 0;
        }
        if (cmd == "obj") {
            if (!output.empty()) write_file_or_fail(output, obj_bytes);
            else std::fwrite(obj_bytes.data(), 1, obj_bytes.size(), stdout);
            return 0;
        }
        bool is_run = cmd == "run" || cmd == "test";
        if (is_run) {
            if (output.empty()) output = temp_base();
        } else if (output.empty()) {
            output = "a.out";
        }
        if (standalone && !link_inputs.empty() && (cmd == "build" || cmd == "run")) {
            std::fprintf(stderr, "daqn: extra link inputs and -l/-L are not supported with --freestanding\n");
            return 1;
        }
        if (standalone) {
            write_file_or_fail(output, obj_bytes);
            if (!flat_bin && chmod(output.c_str(), 0755) != 0) {
                std::fprintf(stderr, "daqn: cannot mark '%s' executable\n", output.c_str());
                if (is_run) unlink(output.c_str());
                return 1;
            }
        } else {
            if (keep_obj) {
                if (obj_path.empty()) {
                    std::string base = input;
                    size_t dot = base.find_last_of('.');
                    size_t slash = base.find_last_of('/');
                    if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) base = base.substr(0, dot);
                    obj_path = base + ".o";
                }
                write_file_or_fail(obj_path, obj_bytes);
            }
            std::string obj_tmp = temp_base() + ".o";
            write_file_or_fail(obj_tmp, obj_bytes);
            std::vector<std::string> link_cmd = {"cc", "-o", output, obj_tmp};
            if (protect) link_cmd.push_back("-s");
            for (const auto& li : link_inputs) link_cmd.push_back(li);
            link_cmd.push_back("-lm");
            bool ok = run_command(link_cmd);
            unlink(obj_tmp.c_str());
            if (!ok) {
                std::fprintf(stderr, "daqn: linker failed\n");
                if (is_run) unlink(output.c_str());
                return 1;
            }
        }
        if (is_run) {
            int rc = run_program(output, program_args);
            unlink(output.c_str());
            return rc;
        }
        return 0;
    } catch (const CompileError& e) {
        std::fprintf(stderr, "%s\n", format_error(e).c_str());
        return 1;
    }
}
